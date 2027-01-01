/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Defiant Core.
 *
 * Ghoti.io Defiant Core is free software: you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public License version
 * 3 as published by the Free Software Foundation.
 *
 * Ghoti.io Defiant Core is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser
 * General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file
 *
 * The access rules of a view run: the query gdefcore_viewdef_prepare() makes
 * and the step after the fetch, against a reference built one record and one
 * field at a time with gdefcore_access_read(), _read_saved() and _can(). The
 * reference does two things itself that those calls do not: a reference to a
 * record the reader may not see is empty, and filters and sorts run over the
 * values the reads gave.
 *
 * The store is memory and SQLite, or PostgreSQL alone when
 * GDEFCORE_TEST_VIEW=postgres (make test-view-postgres, through
 * defiant-storage-postgres's tools/pg-test.sh).
 */

#include "viewdef_fixture.h"

#include "../src/render/viewdraw.h"

#include "declare_languages.h"
#include "keystore_rig.h"

#include "../src/view/viewdef_query.h"

#include <set>
#include <ghoti.io/defiant-storage-sqlite/defiant-storage-sqlite.h>
#ifdef GDEFCORE_TEST_HAVE_PG
#include <ghoti.io/defiant-storage-postgres/model.h>
#include <unistd.h>
#endif

namespace {

using namespace gfx;
using vdfx::V;

enum { kMemory, kSqlite, kPostgres };

std::vector<int> Backends() {
  const char * v = getenv("GDEFCORE_TEST_VIEW");
  if (v != NULL && strcmp(v, "postgres") == 0) {
    return {kPostgres};
  }
  return {kMemory, kSqlite};
}

/* What the callbacks of the test module grant. */
extern "C" GDEFCORE_Result PaidCallback(GDEFCORE_Callback_Call *,
    GDEFCORE_Request *, const GDEFCORE_Callback_Question * q,
    GDEFCORE_Callback_Answer * a, void * user) {
  const std::set<std::string> * ids =
      static_cast<const std::set<std::string> *>(user);
  for (size_t i = 0; i < q->count; i++) {
    a->granted[i] = ids->count(q->entities[i]) ? 1 : 0;
  }
  snprintf(a->token, sizeof a->token, "t1");
  a->token_len = 2;
  return GDEFCORE_OK;
}

/* A value list by field name; "lines.qty" goes into the group's items. */
typedef std::map<std::string, std::vector<std::string>> Content;

/* ---- the reference's view of a view -------------------------------------- */

struct Spec;
struct Step {
  enum Kind { kFollow, kCreator, kRefs, kPlain, kLines, kReverse, kLink };
  Kind kind;
  std::string field; /* the reference or list field; for a list, its name */
  std::shared_ptr<Spec> spec;
};
struct Spec {
  std::string type;
  std::vector<std::pair<int, std::string>> columns; /* field index, field */
  std::vector<Step> steps;
};

std::shared_ptr<Spec> Of(const std::string & type,
    const std::vector<std::pair<int, std::string>> & columns,
    const std::vector<Step> & steps = {}) {
  auto s = std::make_shared<Spec>();
  s->type = type;
  s->columns = columns;
  s->steps = steps;
  return s;
}

struct Ran {
  GDEFCORE_Result prepared = GDEFCORE_OK;
  std::string why;
  GDEFSTOR_Result queried = GDEFSTOR_OK;
  GDEFCORE_Result fetched = GDEFCORE_OK;
  int64_t total = -1;
  std::vector<std::string> rows;
};

struct Ask {
  std::string who, acting, lang = "en", sort;
  std::vector<std::pair<std::string, std::string>> args;
  std::vector<std::string> actions;
  uint64_t page_cap = 100;
};

Ask As(const std::string & who, const std::string & acting = std::string()) {
  Ask a;
  a.who = who;
  a.acting = acting;
  return a;
}

class AccessRuns : public vdfx::ViewDefFixture,
                   public ::testing::WithParamInterface<int> {
 protected:
  int backend_ = kMemory;
  std::vector<std::string> * statements_ = NULL;
  std::vector<std::string> logged_;
  GDEFSTOR_KeyStore * keys_ = NULL;
  GDEFCORE_Subjects * subjects_ = NULL;
  ksrig::Counts counts_;
  std::string author_, other_, agent_, third_, subject_;
  std::vector<std::string> accounts_, tags_, posts_;
  std::map<std::string, std::string> creator_, account_principal_;
  std::vector<std::pair<std::string, std::string>> coauthors_;
  std::set<std::string> paid_;
  /* What the reference saw and what it left out, by node kind. */
  std::map<std::string, size_t> seen_, unseen_;
  /* When set, the reference also says what a template of the view's result
   * should find, one fact each, a row's place written `1 tags.2`. */
  std::set<std::string> * facts_ = NULL;

  void Fact(const std::string & fact) {
    if (facts_ != NULL) {
      facts_->insert(fact);
    }
  }

  virtual int Backend() {
    return GetParam();
  }

  static void OnStatement(void * ctx, const GDEFSSQLITE_StatementStats * s) {
    static_cast<std::vector<std::string> *>(ctx)->emplace_back(s->sql,
        s->sql_len);
  }

  void SetUp() override {
    Defs().clear();
    backend_ = Backend();
    if (backend_ == kPostgres) {
      OpenPostgres();
    } else {
      use_sqlite_ = backend_ == kSqlite;
      catalog_limits_ = Wider();
      Open();
    }
    if (HasFatalFailure()) {
      return;
    }
    DefineTypes();
    Keys();
    Data();
  }

  void TearDown() override {
    GrantsFixture::TearDown();
    gdefcore_subject_destroy(subjects_);
    gdefstor_keystore_destroy(keys_);
  }

  /* Room for a record with seventy values of one field. */
  GDEFCORE_Limits * Wider() {
    gdefcore_limits_default(&wider_);
    wider_.max_values = 100;
    return &wider_;
  }
  GDEFCORE_Limits wider_;

  void OpenPostgres() {
#ifdef GDEFCORE_TEST_HAVE_PG
    static unsigned n = 0;
    char prefix[32];
    const char * ci = getenv("GDEFSPG_TEST_CONNINFO");
    ASSERT_TRUE(ci != NULL && ci[0] != '\0');
    snprintf(prefix, sizeof prefix, "va%x_%u_",
        (unsigned)getpid() & 0xfffffu, ++n);
    GDEFSPG_Options o;
    gdefspg_options_default(&o);
    o.conninfo = ci;
    o.schema_prefix = prefix;
    ASSERT_EQ(GDEFSPG_OK,
        gdefspg_model_store_create(&o, NULL, NULL, &store_));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_catalog_open(store_,
                               (const uint8_t *)kTenant, 1, Wider(), NULL,
                               &catalog_));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_host_open(store_, NULL, &host_));
    gdefcore_catalog_bind_host(catalog_, host_);
#else
    FAIL() << "the PostgreSQL arm needs defiant-storage-postgres";
#endif
  }

  std::string without_; /* a field DefineTypes() leaves out */

  void Without(const char * field) {
    without_ = field;
    DefineTypes();
    without_.clear();
  }

  /* Instead of the fixture's types: restricted fields of every shape. */
  void DefineTypes() override {
    static const char * const account[] = {"core.account"};
    static const size_t account_len[] = {12};
    static const char * const tag[] = {"site.tag"};
    static const size_t tag_len[] = {8};
    static const char * const post[] = {"site.post"};
    static const size_t post_len[] = {9};
    if (without_.empty()) {
      DefineAccount();
      Define("site.tag", {gfx::Field("label")});
    }
    GDEFCORE_Field title = gfx::Field("title");
    title.translatable = 1;
    title.indexed = 1;
    GDEFCORE_Field secret = gfx::Field("secret", 1);
    secret.subject = "who";
    secret.subject_len = 3;
    GDEFCORE_Field motto = gfx::Field("motto");
    motto.translatable = 1;
    motto.indexed = 1;
    GDEFCORE_Field words = Typed("words", GDEFSTOR_FIELD_TEXT, 1);
    words.per_language = 1;
    GDEFCORE_Field lines[2] = {Typed("qty", GDEFSTOR_FIELD_INTEGER),
        Ref("product", tag, tag_len, 1)};
    GDEFCORE_Field group = Typed("lines", GDEFSTOR_FIELD_GROUP, 1);
    group.children = lines;
    group.child_count = 2;
    GDEFCORE_Field note[1] = {gfx::Field("note")};
    GDEFCORE_Field meta = Typed("meta", GDEFSTOR_FIELD_GROUP);
    meta.children = note;
    meta.child_count = 1;
    std::vector<GDEFCORE_Field> posted = {title, gfx::Field("teaser"), secret,
            Typed("who", GDEFSTOR_FIELD_REFERENCE),
            Ref("author", account, account_len, 1),
            Ref("tags", tag, tag_len, 1, 1),
            Ref("related", post, post_len, 1, 1),
            Typed("rating", GDEFSTOR_FIELD_INTEGER), motto, words, group,
            meta, Typed("marks", GDEFSTOR_FIELD_TEXT, 1)};
    static const char * const either[] = {"site.tag", "core.account"};
    static const size_t either_len[] = {8, 12};
    posted.push_back(Ref("either", either, either_len, 2));
    GDEFCORE_Field owner = Typed("owner", GDEFSTOR_FIELD_REFERENCE);
    owner.personal = 1;
    owner.subject = "who";
    owner.subject_len = 3;
    posted.push_back(owner);
    if (without_.empty()) {
      Define("site.post", posted);
      return;
    }
    for (size_t i = 0; i < posted.size(); i++) {
      if (without_ == posted[i].name) {
        posted.erase(posted.begin() + i);
        break;
      }
    }
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_define(cs, "site.post", 9, GDEFCORE_TYPE_CONTENT,
            posted.data(), posted.size()));
    Apply(cs, "site.post");
  }
  void Keys() {
    static const uint8_t root[32] = {7};
    GDEFCORE_Keyring * ring = NULL;
    ASSERT_EQ(GDEFSTOR_OK, ksrig::Open(ksrig::Chosen(), &counts_, &keys_));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_keyring_create(root, sizeof root, NULL, &ring));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_subject_open(keys_, store_, (const uint8_t *)kTenant, 1,
            root, sizeof root, ring, NULL, &subjects_));
    gdefcore_keyring_destroy(ring);
    gdefcore_catalog_bind_subjects(catalog_, subjects_);
    char subject[GDEFCORE_PUBLIC_ID_LEN + 1];
    ASSERT_EQ(GDEFCORE_OK, gdefcore_subject_create(subjects_, subject));
    subject_ = subject;
  }

  void Apply(GDEFCORE_Changeset * cs, const char * confirm) {
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, confirm,
                               confirm == NULL ? 0 : strlen(confirm)));
    gdefcore_changeset_destroy(cs);
  }

  /* A record of @p type by @p maker, published. */
  std::string Make(const char * type, const std::string & maker,
      const Content & content, const std::vector<Content> & lines = {},
      const std::string & note = std::string()) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Tree * tree = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, type, strlen(type), id, NULL));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_,
                               maker.empty() ? NULL : maker.data(),
                               maker.size(), &cs));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &tree));
    for (const auto & f : content) {
      const bool many = f.first == "tags" || f.first == "related" ||
                        f.first == "words" || f.first == "marks";
      for (const std::string & v : f.second) {
        size_t item = 0;
        if (many) {
          EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_add(tree, 0, f.first.data(),
                                     f.first.size(), 0, &item));
          EXPECT_EQ(GDEFCORE_OK,
              gdefcore_tree_set(tree, item, NULL, 0, v.data(), v.size()));
        } else {
          EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_set(tree, 0, f.first.data(),
                                     f.first.size(), v.data(), v.size()));
        }
      }
    }
    for (const Content & line : lines) {
      size_t item = 0;
      EXPECT_EQ(GDEFCORE_OK,
          gdefcore_tree_add(tree, 0, "lines", 5, 0, &item));
      for (const auto & f : line) {
        EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_set(tree, item, f.first.data(),
                                   f.first.size(), f.second[0].data(),
                                   f.second[0].size()));
      }
    }
    if (!note.empty()) {
      size_t item = 0;
      EXPECT_EQ(GDEFCORE_OK,
          gdefcore_tree_add(tree, 0, "meta", 4, 0, &item));
      EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_set(tree, item, "note", 4,
                                 note.data(), note.size()));
    }
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_tree_save(cs, id, strlen(id), "en", 2, tree))
        << type;
    gdefcore_tree_free(tree);
    Apply(cs, strcmp(type, "core.account") == 0 ? "core.account" : NULL);
    creator_[id] = maker;
    return id;
  }

  /* Another language's values of record @p id. */
  void Translate(const std::string & id, const Content & content) {
    GDEFCORE_Changeset * cs = NULL;
    std::vector<GDEFCORE_Value> values;
    std::list<std::vector<const char *>> texts;
    std::list<std::vector<size_t>> lens;
    for (const auto & f : content) {
      texts.emplace_back();
      lens.emplace_back();
      for (const std::string & v : f.second) {
        texts.back().push_back(v.data());
        lens.back().push_back(v.size());
      }
      GDEFCORE_Value value = {sizeof(GDEFCORE_Value), f.first.data(),
          f.first.size(), texts.back().data(), lens.back().data(),
          f.second.size()};
      values.push_back(value);
    }
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, id.data(), id.size(),
                               "fr", 2, values.data(), values.size()));
    Apply(cs, NULL);
  }

  void Unpublish(const std::string & id) {
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_unpublish(cs, id.data(), id.size()));
    Apply(cs, NULL);
  }

  void ForAnonymous(const char * label) {
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_grant(catalog_, "anonymous", 9, label, strlen(label),
            GDEFCORE_ACCESS_CONFIRM_ANONYMOUS,
            strlen(GDEFCORE_ACCESS_CONFIRM_ANONYMOUS)))
        << label;
  }

  void Permissions() {
    const struct {
      const char * label, * action;
      int condition;
      const char * type, * field, * text;
    } perms[] = {
        {"Posts open", "read", 0, kPost, NULL, "(= field.teaser \"open\")"},
        {"Posts own", "read", GDEFCORE_ACCESS_OWN, kPost, NULL, NULL},
        {"Posts any", "read", GDEFCORE_ACCESS_ANY, kPost, NULL, NULL},
        {"Tags", "read", 0, "site.tag", NULL,
            "(not (= field.label \"gray\"))"},
        {"Accounts", "read", 0, "core.account", NULL,
            "(not (= field.username \"carol\"))"},
        {"Rating own", "read", GDEFCORE_ACCESS_OWN, kPost, "rating", NULL},
        {"Motto open", "read", 0, kPost, "motto",
            "(= field.teaser \"open\")"},
        {"Words own", "read", GDEFCORE_ACCESS_OWN, kPost, "words", NULL},
        {"Words open", "read", 0, kPost, "words",
            "(= field.teaser \"open\")"},
        {"Qty own", "read", GDEFCORE_ACCESS_OWN, kPost, "lines.qty", NULL},
        {"Secret", "read", GDEFCORE_ACCESS_ANY, kPost, "secret", NULL},
        {"Edit own", "update", GDEFCORE_ACCESS_OWN, kPost, NULL, NULL},
        {"Meta own", "read", GDEFCORE_ACCESS_OWN, kPost, "meta", NULL},
        {"Meta open", "read", 0, kPost, "meta", "(= field.teaser \"open\")"},
        {"Related own", "read", GDEFCORE_ACCESS_OWN, kPost, "related", NULL},
        {"Related open", "read", 0, kPost, "related",
            "(= field.teaser \"open\")"},
        {"Principal ann", "read", 0, "core.account", "principal",
            "(= field.username \"ann\")"},
        {"Words titled", "read", 0, kPost, "words",
            "(= field.title \"p0\")"},
    };
    for (const auto & p : perms) {
      SCOPED_TRACE(p.label);
      Declare(Perm(p.label, p.action, p.condition, p.type, p.field, p.text));
    }
    for (const char * r : {"member", "reader", "narrow"}) {
      Role(r);
    }
    for (const char * l : {"Posts own", "Tags", "Accounts", "Rating own",
             "Words own", "Qty own", "Secret", "Edit own", "Meta own",
             "Related own", "Principal ann"}) {
      Grant("member", l);
    }
    for (const char * l : {"Posts any", "Accounts", "Words open", "Meta open",
             "Related open", "Principal ann"}) {
      Grant("reader", l);
    }
    /* A ceiling with no tags, no accounts and no update. */
    for (const char * l : {"Posts any", "Words open", "Meta open",
             "Related open", "Principal ann"}) {
      Grant("narrow", l);
    }
    for (const char * l : {"Posts open", "Tags", "Motto open", "Meta open",
             "Related open", "Principal ann", "Words titled"}) {
      ForAnonymous(l);
    }
  }

  /* A module's relation grant, and the relation a LINK node crosses. */
  void Modules() {
    ModDef * m = NewMod("t");
    m->Relation("t.editor", {{"who", GDEFCORE_RELATION_ENTITY, ""},
                                {"group", GDEFCORE_RELATION_TEXT, ""}});
    m->Relation("t.coauthor",
        {{"post", GDEFCORE_RELATION_ENTITY, "site.post"},
            {"user", GDEFCORE_RELATION_ENTITY, "core.account"}});
    m->Perm("t.see", "read", GDEFCORE_ACCESS_ANY, kPost);
    const std::string cond = "(related \"t.editor\" (principal field.teaser))";
    m->Grant("t.see", kPost, cond);
    m->Path("coauthors", kPost,
        {ModDef::Across("t.coauthor", "post", "user")});
    m->Path("rated", kPost,
        {ModDef::Reverse("site.post", "related",
            "(= (path \"rating\") 5)")});
    m->Filter("five", kPost, "(= field.rating 5)");
    /* The hop `author` makes, under another spelling. */
    m->Path("writer", kPost, {ModDef::Field_("author")});
    ASSERT_EQ(GDEFCORE_OK, Install(m));
    ASSERT_EQ(GDEFCORE_OK,
        Enable("t",
            {GrantLine("t", "t.see", "medium", cond) +
                " Its breadth depends on who may add rows to the relation "
                "t.editor: anyone who can add a row widens this grant."}))
        << last_error_;
  }

  void Relate(const char * relation, const std::string & a,
      const std::string & b) {
    const char * row[2] = {a.c_str(), b.c_str()};
    size_t lens[2] = {a.size(), b.size()};
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_relation_add(catalog_, "t", 1, relation, strlen(relation),
            row, lens, 2, NULL, 0, NULL));
  }

  std::string Account(const char * name, const std::string & principal) {
    std::string id = Make("core.account", "",
        {{"username", {name}}, {"principal", {principal}}});
    accounts_.push_back(id);
    account_principal_[id] = principal;
    return id;
  }

  void Secret(const std::string & post, const char * value) {
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_subject_save(subjects_, catalog_, subject_.data(),
            subject_.size(), post.data(), post.size(), "secret", 6, "en", 2,
            value, strlen(value)));
  }

  virtual void Data() {
    ASSERT_EQ(GDEFCORE_OK, DeclareLanguages(catalog_, "en fr"));
    Permissions();
    Modules();
    if (HasFatalFailure()) {
      return;
    }
    author_ = Principal("member");
    other_ = Principal("reader");
    agent_ = Principal("narrow");
    third_ = Principal();
    Account("ann", author_);
    Account("bob", other_);
    Account("carol", third_);
    for (const char * label : {"red", "blue", "gray", "teal"}) {
      tags_.push_back(Make("site.tag", "", {{"label", {label}}}));
    }
    const std::string people[] = {author_, author_, other_, third_, author_,
        other_};
    for (int i = 0; i < 6; i++) {
      Content c = {{"title", {"p" + std::to_string(i)}},
          {"teaser", {i % 2 == 0 ? "open" : "shut"}},
          {"author", {accounts_[i % 3]}},
          {"rating", {i % 3 == 0 ? "5" : "3"}},
          {"motto", {"m" + std::to_string(9 - i)}},
          {"words", {"w" + std::to_string(i), "x"}},
          {"tags", {tags_[i % 4], tags_[(i + 2) % 4]}},
          {"who", {subject_}}};
      if (i > 0) {
        c["related"] = {posts_[i - 1], posts_[0]};
      }
      std::vector<Content> lines;
      /* The unpublished post has none: the reference reads it from a tree. */
      const std::string note = i == 4 ? "" : "n" + std::to_string(i);
      if (i != 4) {
        lines = {{{"qty", {std::to_string(i + 1)}}, {"product", {tags_[i % 4]}}},
            {{"qty", {"7"}}, {"product", {tags_[2]}}}};
      }
      posts_.push_back(Make("site.post", people[i], c, lines, note));
      if (HasFatalFailure()) {
        return;
      }
    }
    Secret(posts_[0], "s0");
    Secret(posts_[1], "s1");
    Translate(posts_[0], {{"title", {"p0 fr"}}, {"motto", {"m0 fr"}},
                             {"words", {"mot"}}});
    Translate(posts_[3], {{"motto", {"m3 fr"}}});
    Unpublish(posts_[4]);
    Unpublish(tags_[3]);
    Relate("t.editor", other_, "shut");
    for (int i = 0; i < 6; i++) {
      Relate("t.coauthor", posts_[i], accounts_[i % 3]);
      coauthors_.push_back({posts_[i], accounts_[i % 3]});
    }
    Relate("t.coauthor", posts_[0], accounts_[2]);
    coauthors_.push_back({posts_[0], accounts_[2]});
  }

  /* ---- a run ------------------------------------------------------------- */

  Ran Run(const V & v, const Ask & ask) {
    Ran out;
    vdfx::Built b(v);
    std::vector<VdValue> values;
    std::vector<const char *> actions;
    for (const auto & a : ask.args) {
      values.push_back({a.first.data(), a.first.size(), a.second.data(),
          a.second.size()});
    }
    for (const std::string & a : ask.actions) {
      actions.push_back(a.c_str());
    }
    GDEFSTOR_QueryLanguage langs[2] = {{ask.lang.data(), ask.lang.size()},
        {"en", 2}};
    VdRequest q;
    memset(&q, 0, sizeof q);
    q.values = values.data();
    q.value_count = values.size();
    q.subjects = subjects_;
    q.sort = ask.sort.c_str();
    q.sort_len = ask.sort.size();
    q.default_cap = ask.page_cap;
    q.languages = langs;
    q.language_count = ask.lang == "en" ? 1 : 2;
    q.request = last_request_ = Req(ask.who, ask.acting);
    q.actions = actions.data();
    q.action_count = actions.size();
    VdQuery * query = NULL;
    char why[400] = "";
    out.prepared = gdefcore_viewdef_prepare(catalog_, &b.def, &q, &query, why,
        sizeof why);
    out.why = why;
    if (out.prepared != GDEFCORE_OK) {
      return out;
    }
    GDEFSTOR_NestedResult * r = NULL;
    out.queried = gdefstor_nested_query(store_, kTenant, 1, &query->query, &r);
    if (out.queried == GDEFSTOR_ERR_LIMIT) {
      out.why = gdefcore_viewdef_limit_reason(catalog_, &b.def, &q);
    }
    if (out.queried == GDEFSTOR_OK) {
      VdRows * rows = NULL;
      out.fetched = gdefcore_viewdef_fetched(catalog_, query, r, &rows);
      if (out.fetched == GDEFCORE_OK) {
        if (rows->has_total) {
          out.total = (int64_t)rows->total;
        }
        for (size_t i = 0; i < rows->count; i++) {
          out.rows.push_back(Line(query, rows->rows[i], v));
        }
      }
      gdefcore_viewdef_rows_free(catalog_, rows);
    }
    gdefcore_viewdef_query_free(query);
    return out;
  }
  GDEFCORE_Request * last_request_ = NULL;

  static std::string Line(const VdQuery * query, const VdRow & row,
      const V & v) {
    std::string s = std::to_string(row.position);
    for (size_t k = 0; k < row.pair_count; k++) {
      s += std::string(" ") + query->view->nodes[row.list_node[k]].field +
           "." + std::to_string(row.item[k]);
    }
    if (row.pair_count > 0) {
      s += "/" + std::to_string(row.list_total);
    }
    s += ":";
    for (size_t f = 0; f < query->view->field_count; f++) {
      const VdCell & c = row.cells[f];
      if (c.locked) {
        s += " " + std::to_string(f) + "=LOCKED";
      }
      if (c.value.type == 0) {
        continue;
      }
      s += " " + std::to_string(f) + "=";
      if (v.fields[f] == "secret") {
        s += "*";
      } else if (c.value.bytes != NULL) {
        s.append((const char *)c.value.bytes, c.value.len);
      } else {
        s += std::to_string(c.value.integer);
      }
    }
    if (row.has_actions) {
      s += " a=" + std::to_string(row.actions);
    }
    for (size_t i = 0; i < row.locked_count; i++) {
      s += std::string(" locked:") + query->view->nodes[row.locked[i]].field;
    }
    return s;
  }

  /* ---- the reference ----------------------------------------------------- */

  struct Reader {
    Ask ask;
    bool base;
  };

  /* The values of @p field of record @p id, as this reader reads them. */
  std::vector<std::string> Values(const Ask & ask, const std::string & id,
      const std::string & field, bool saved, int * locked = NULL) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t n = 0;
    std::vector<std::string> out;
    int refused = 0;
    auto read = saved ? gdefcore_access_read_saved : gdefcore_access_read;
    GDEFCORE_Result rc = read(catalog_, Req(ask.who, ask.acting), id.data(),
        id.size(), ask.lang.data(), ask.lang.size(), field.data(),
        field.size(), &texts, &lens, &n, &refused, NULL);
    if (rc == GDEFCORE_OK) {
      for (size_t i = 0; i < n; i++) {
        out.push_back(std::string(texts[i], lens[i]));
      }
      gdefcore_values_free(catalog_, texts, lens, n);
    }
    if (locked != NULL) {
      *locked = refused;
    }
    return out;
  }

  bool May(const Ask & ask, const char * action, const std::string & type,
      const std::string & id) {
    int allowed = 0;
    (void)gdefcore_access_can(catalog_, Req(ask.who, ask.acting), action,
        strlen(action), type.data(), type.size(), id.c_str(), &allowed);
    return allowed != 0;
  }

  void Saw(const std::string & kind, bool there) {
    (there ? seen_ : unseen_)[kind] += 1;
  }

  /* The group's items as the reader's tree holds them. */
  std::vector<std::pair<std::string, std::string>> Lines(const Ask & ask,
      const std::string & id) {
    std::vector<std::pair<std::string, std::string>> out;
    GDEFCORE_Tree * t = NULL;
    if (gdefcore_access_tree(catalog_, Req(ask.who, ask.acting), id.data(),
            id.size(), ask.lang.data(), ask.lang.size(), &t) != GDEFCORE_OK) {
      return out;
    }
    for (size_t i = 1; i < gdefcore_tree_item_count(t); i++) {
      GDEFCORE_TreeItem it;
      memset(&it, 0, sizeof it);
      it.size = sizeof it;
      EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_item(t, i, &it));
      if (std::string(it.field, it.field_len) != "lines") {
        continue;
      }
      std::string qty, product;
      for (size_t k = 0; k < it.value_count; k++) {
        const char * f = NULL;
        const char * text = NULL;
        size_t fn = 0;
        size_t len = 0;
        EXPECT_EQ(GDEFCORE_OK,
            gdefcore_tree_value(t, i, k, &f, &fn, &text, &len));
        (std::string(f, fn) == "qty" ? qty : product) =
            std::string(text, len);
      }
      out.push_back({qty, product});
    }
    gdefcore_tree_free(t);
    return out;
  }

  /* meta.note as the reader's tree holds it. */
  std::vector<std::string> Note(const Ask & ask, const std::string & id) {
    std::vector<std::string> out;
    GDEFCORE_Tree * t = NULL;
    if (gdefcore_access_tree(catalog_, Req(ask.who, ask.acting), id.data(),
            id.size(), ask.lang.data(), ask.lang.size(), &t) != GDEFCORE_OK) {
      return out;
    }
    for (size_t i = 1; i < gdefcore_tree_item_count(t); i++) {
      GDEFCORE_TreeItem it;
      memset(&it, 0, sizeof it);
      it.size = sizeof it;
      EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_item(t, i, &it));
      for (size_t k = 0; k < it.value_count; k++) {
        const char * f = NULL;
        const char * text = NULL;
        size_t fn = 0;
        size_t len = 0;
        if (std::string(it.field, it.field_len) == "meta" &&
            gdefcore_tree_value(t, i, k, &f, &fn, &text, &len) ==
                GDEFCORE_OK &&
            std::string(f, fn) == "note") {
          out.push_back(std::string(text, len));
        }
      }
    }
    gdefcore_tree_free(t);
    return out;
  }

  std::string Columns(const Ask & ask, const Spec & spec,
      const std::string & id, bool saved, const std::string & at) {
    std::string s;
    for (const auto & c : spec.columns) {
      int locked = 0;
      std::vector<std::string> v =
          c.second == "meta.note" ? Note(ask, id)
                                  : Values(ask, id, c.second, saved, &locked);
      Saw("field " + c.second, !v.empty());
      if (locked) {
        s += " " + std::to_string(c.first) + "=LOCKED";
        Fact(at + " cell " + std::to_string(c.first) + " LOCKED");
      }
      if (!v.empty()) {
        s += " " + std::to_string(c.first) + "=" +
             (c.second == "secret" ? "*" : v[0]);
        Fact(at + " cell " + std::to_string(c.first) + " =" + v[0]);
      }
    }
    return s;
  }

  /* The columns of record @p id and of the single records under it, and the
   * lists among its steps, as rows of their own. */
  void Record(const Ask & ask, const Spec & spec, const std::string & id,
      bool saved, const std::string & at, std::string & line,
      std::vector<std::string> & marks, std::vector<std::string> & below) {
    line += Columns(ask, spec, id, saved, at);
    for (const Step & step : spec.steps) {
      const Spec & under = *step.spec;
      if (step.kind == Step::kFollow || step.kind == Step::kCreator) {
        std::vector<std::string> targets;
        if (step.kind == Step::kFollow) {
          targets = Values(ask, id, step.field, saved);
        } else {
          for (const std::string & a : accounts_) {
            if (account_principal_[a] != creator_[id]) {
              continue;
            }
            if (Values(ask, a, "principal", false).empty()) {
              Saw("creator", false);
            } else {
              targets.push_back(a);
            }
          }
        }
        if (targets.empty()) {
          continue;
        }
        const bool there = May(ask, "read", under.type, targets[0]);
        Saw(step.kind == Step::kFollow ? "follow" : "creator", there);
        if (there) {
          Fact(at + " id " +
               (step.kind == Step::kFollow ? step.field : "creator") + " " +
               targets[0]);
          Record(ask, under, targets[0], false, at, line, marks, below);
        }
        continue;
      }
      List(ask, step, id, saved, at, marks, below);
    }
  }

  void List(const Ask & ask, const Step & step, const std::string & id,
      bool saved, const std::string & at, std::vector<std::string> & marks,
      std::vector<std::string> & below) {
    const Spec & under = *step.spec;
    std::vector<std::pair<std::string, std::string>> items;
    int locked = 0;
    std::string name = step.field;
    switch (step.kind) {
    case Step::kRefs:
    case Step::kPlain:
      for (const std::string & v :
          Values(ask, id, step.field, saved, &locked)) {
        const bool there = step.kind == Step::kPlain ||
                           May(ask, "read", under.type, v);
        Saw(step.kind == Step::kPlain ? "plain list" : "reference list",
            there);
        if (there) {
          items.push_back({v, ""});
        }
      }
      break;
    case Step::kLines:
      items = Lines(ask, id);
      Saw("group list", !items.empty());
      break;
    case Step::kReverse:
      for (const std::string & p : posts_) {
        std::vector<std::string> refers = Values(ask, p, step.field, false);
        if (std::find(refers.begin(), refers.end(), id) == refers.end()) {
          std::vector<std::string> held = Stored(p, step.field);
          if (std::find(held.begin(), held.end(), id) != held.end()) {
            Saw("reverse", false);
          }
          continue;
        }
        const bool there = May(ask, "read", under.type, p);
        Saw("reverse", there);
        if (there) {
          items.push_back({p, ""});
        }
      }
      break;
    default:
      for (const std::string & a : accounts_) {
        for (const auto & c : coauthors_) {
          if (c.first == id && c.second == a) {
            const bool there = May(ask, "read", under.type, a);
            Saw("link", there);
            if (there) {
              items.push_back({a, ""});
            }
            break;
          }
        }
      }
      break;
    }
    /* Marked where the refusal took something this reader would else see. */
    if (locked) {
      for (const std::string & v : Stored(id, step.field)) {
        if (May(ask, "read", under.type, v)) {
          marks.push_back(step.field);
          Fact(at + " locked " + step.field);
          break;
        }
      }
    }
    if (!items.empty()) {
      Fact(at + " total " + name + " " + std::to_string(items.size()));
    }
    for (size_t i = 0; i < items.size(); i++) {
      std::string line = at + " " + name + "." + std::to_string(i + 1);
      Fact(line + " item " +
           (step.kind == Step::kPlain || step.kind == Step::kLines
                   ? std::string()
                   : items[i].first));
      const std::string head = line + "/" + std::to_string(items.size()) + ":";
      std::string columns;
      std::vector<std::string> inner_marks, inner;
      std::string actions;
      if (step.kind == Step::kPlain) {
        for (const auto & c : under.columns) {
          columns += " " + std::to_string(c.first) + "=" + items[i].first;
          Fact(line + " cell " + std::to_string(c.first) + " =" +
               items[i].first);
        }
      } else if (step.kind == Step::kLines) {
        for (const auto & c : under.columns) {
          if (!items[i].first.empty()) {
            columns += " " + std::to_string(c.first) + "=" + items[i].first;
            Fact(line + " cell " + std::to_string(c.first) + " =" +
                 items[i].first);
          }
        }
        for (const Step & s : under.steps) {
          if (!items[i].second.empty() &&
              May(ask, "read", s.spec->type, items[i].second)) {
            Fact(line + " id " + s.field + " " + items[i].second);
            columns += Columns(ask, *s.spec, items[i].second, false, line);
          }
        }
      } else {
        Record(ask, under, items[i].first, false, line, columns, inner_marks,
            inner);
        actions = Actions(ask, under.type, items[i].first);
        if (!actions.empty()) {
          Fact(line + " can" + actions);
        }
      }
      std::string full = head + columns + actions;
      for (const std::string & m : inner_marks) {
        full += " locked:" + m;
      }
      below.push_back(full);
      below.insert(below.end(), inner.begin(), inner.end());
    }
  }
  /* What the record holds, whoever may read it. */
  std::vector<std::string> Stored(const std::string & id,
      const std::string & field) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t n = 0;
    std::vector<std::string> out;
    if (gdefcore_entity_values(catalog_, NULL, GDEFCORE_VIEW_PUBLISHED,
            id.data(), id.size(), "en", 2, field.data(), field.size(), &texts,
            &lens, &n) == GDEFCORE_OK) {
      for (size_t i = 0; i < n; i++) {
        out.push_back(std::string(texts[i], lens[i]));
      }
      gdefcore_values_free(catalog_, texts, lens, n);
    }
    return out;
  }

  std::string Actions(const Ask & ask, const std::string & type,
      const std::string & id) {
    if (ask.actions.empty()) {
      return "";
    }
    unsigned bits = 0;
    for (size_t a = 0; a < ask.actions.size(); a++) {
      const bool may = May(ask, ask.actions[a].c_str(), type, id);
      Saw("action " + ask.actions[a], may);
      bits |= may ? 1u << a : 0u;
    }
    return " a=" + std::to_string(bits);
  }

  /* The rows of the view @p spec says, over the posts in @p order. */
  std::vector<std::string> Expected(const Ask & ask, const Spec & spec,
      const std::vector<std::string> & order, int64_t * total) {
    std::vector<std::string> out;
    int64_t n = 0;
    for (const std::string & id : order) {
      /* The base has no publication rule. */
      const bool there = !Values(ask, id, "title", true).empty();
      Saw("base", there);
      if (!there) {
        continue;
      }
      n += 1;
      std::string at = std::to_string(n);
      std::string columns;
      std::vector<std::string> marks, below;
      Record(ask, spec, id, true, at, columns, marks, below);
      const std::string can = Actions(ask, spec.type, id);
      Fact(at + " row " + id);
      if (!can.empty()) {
        Fact(at + " can" + can);
      }
      std::string line = at + ":" + columns + can;
      for (const std::string & m : marks) {
        line += " locked:" + m;
      }
      out.push_back(line);
      out.insert(out.end(), below.begin(), below.end());
    }
    *total = n;
    return out;
  }

  static std::vector<std::string> Sorted(std::vector<std::string> v) {
    std::sort(v.begin(), v.end());
    return v;
  }

  /* The two views the sweep compares, with what the reference reads. */
  static V Wide() {
    V v;
    v.filters.clear();
    v.fields = {"title", "teaser", "rating", "motto", "secret", "meta.note",
        "author.username", "tags.label", "words.@value", "lines.qty",
        "lines.product.label", "@creator.username"};
    return v;
  }

  static std::shared_ptr<Spec> WideSpec() {
    return Of(kPost,
        {{0, "title"}, {1, "teaser"}, {2, "rating"}, {3, "motto"},
            {4, "secret"}, {5, "meta.note"}},
        {{Step::kFollow, "author", Of("core.account", {{6, "username"}})},
            {Step::kRefs, "tags", Of("site.tag", {{7, "label"}})},
            {Step::kPlain, "words", Of("", {{8, "words"}})},
            {Step::kLines, "lines",
                Of("", {{9, "lines.qty"}},
                    {{Step::kFollow, "product",
                        Of("site.tag", {{10, "label"}})}})},
            {Step::kCreator, "",
                Of("core.account", {{11, "username"}})}});
  }

  static V Across() {
    V v;
    v.filters.clear();
    v.fields = {"title", "<site.post:related>.title",
        "<site.post:related>.rating", "{t.coauthors}.username"};
    return v;
  }

  static std::shared_ptr<Spec> AcrossSpec() {
    return Of(kPost, {{0, "title"}},
        {{Step::kReverse, "related",
             Of(kPost, {{1, "title"}, {2, "rating"}})},
            {Step::kLink, "t.coauthor",
                Of("core.account", {{3, "username"}})}});
  }

  std::vector<std::pair<std::string, std::string>> Principals() {
    return {{"", ""}, {author_, ""}, {other_, ""}, {Admin(), ""},
        {author_, agent_}};
  }

  void Compare(const std::vector<std::string> & actions) {
    for (const auto & p : Principals()) {
      for (const char * lang : {"en", "fr"}) {
        Ask ask = As(p.first, p.second);
        ask.lang = lang;
        ask.actions = actions;
        SCOPED_TRACE("who " + p.first + " acting " + p.second + " " + lang);
        const struct {
          V view;
          std::shared_ptr<Spec> spec;
        } views[] = {{Wide(), WideSpec()}, {Across(), AcrossSpec()}};
        for (const auto & v : views) {
          int64_t total = 0;
          std::vector<std::string> want =
              Expected(ask, *v.spec, posts_, &total);
          Ran got = Run(v.view, ask);
          ASSERT_EQ(GDEFCORE_OK, got.prepared) << got.why;
          ASSERT_EQ(GDEFSTOR_OK, got.queried) << got.why;
          ASSERT_EQ(GDEFCORE_OK, got.fetched);
          EXPECT_EQ(total, got.total);
          ASSERT_EQ(Sorted(want), Sorted(got.rows));
        }
      }
    }
  }

  /* A template that knows nothing of any view: it walks `columns` and
   * `rows`, and prints a line for each cell, id, total and row. */
  static const char * Walker() {
    return "<% use view;\n"
           "function say(a, b, c, d, e, f) {\n"
           "  print(a); print(\"|\"); print(b); print(\"|\"); print(c);\n"
           "  print(\"|\"); print(d); print(\"|\"); print(e); print(\"|\");\n"
           "  print(f); print(\"\\n\");\n"
           "}\n"
           "function can(r) {\n"
           "  bits = 0;\n"
           "  if (r[\"#can\"].read) { bits = bits + 1; }\n"
           "  if (r[\"#can\"].update) { bits = bits + 2; }\n"
           "  if (r[\"#can\"].vanish) { bits = bits + 4; }\n"
           "  return bits;\n"
           "}\n"
           "function walk(pos, chain, node, column, i) {\n"
           "  step = column.steps[i];\n"
           "  here = node[step.key];\n"
           "  if (step.list) {\n"
           "    say(\"T\", pos, chain, step.key, here.total, here.locked);\n"
           "    n = 1;\n"
           "    for (item : here.items) {\n"
           "      under = chain + \"/\" + step.key + \".\" + (n as string);\n"
           "      say(\"E\", pos, under, item[\"#id\"], can(item), \"\");\n"
           "      walk(pos, under, item, column, i + 1);\n"
           "      n = n + 1;\n"
           "    }\n"
           "  } else if (i == column.steps.size - 1) {\n"
           "    say(\"C\", pos, chain, column.key, here.value, here.locked);\n"
           "  } else {\n"
           "    say(\"I\", pos, chain, step.key, here[\"#id\"], \"\");\n"
           "    walk(pos, chain, here, column, i + 1);\n"
           "  }\n"
           "}\n"
           "say(\"V\", view.total, \"\", \"\", \"\", \"\");\n"
           "n = 1;\n"
           "for (row : view.rows) {\n"
           "  say(\"R\", n, \"\", row[\"#id\"], can(row), \"\");\n"
           "  for (c : view.columns) { walk(n, \"\", row, c, 0); }\n"
           "  n = n + 1;\n"
           "}\n"
           "%>";
  }

  void StoreWalker() {
    vdfx::DeclareKind(catalog_, "core.viewresult",
        "view structure The result.");
    const std::string id = vdfx::NewTemplate(catalog_, "walker");
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    vdfx::StageTemplate(cs, id, "walker", Walker(), "core.viewresult");
    Apply(cs, "core.template");
  }

  /* The facts the walker finds in a draw of @p v, in the reference's words. */
  void Walked(const V & v, const Ask & ask, std::set<std::string> * out,
      std::string * total) {
    V drawn = v;
    drawn.template_name = "walker";
    vdfx::Built b(drawn);
    std::vector<const char *> actions;
    for (const std::string & a : ask.actions) {
      actions.push_back(a.c_str());
    }
    GDEFSTOR_QueryLanguage langs[2] = {{ask.lang.data(), ask.lang.size()},
        {"en", 2}};
    VdRequest q;
    memset(&q, 0, sizeof q);
    q.subjects = subjects_;
    q.default_cap = ask.page_cap;
    q.languages = langs;
    q.language_count = ask.lang == "en" ? 1 : 2;
    q.request = Req(ask.who, ask.acting);
    q.actions = actions.data();
    q.action_count = actions.size();
    VdQuery * query = NULL;
    char why[400] = "";
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_prepare(catalog_, &b.def, &q,
                               &query, why, sizeof why))
        << why;
    GDEFSTOR_NestedResult * r = NULL;
    ASSERT_EQ(GDEFSTOR_OK,
        gdefstor_nested_query(store_, kTenant, 1, &query->query, &r));
    VdRows * rows = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_viewdef_fetched(catalog_, query, r, &rows));
    char * html = NULL;
    size_t len = 0;
    int truncated = 1;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdraw(catalog_, query, rows, 0, &html,
                               &len, &truncated));
    EXPECT_EQ(0, truncated);
    /* What was printed, unescaped: the facts compare what was read. */
    std::string text(html, len);
    for (const auto & entity :
        std::initializer_list<std::pair<const char *, const char *>>{
            {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&#39;", "'"},
            {"&amp;", "&"}}) {
      for (size_t at = 0;
           (at = text.find(entity.first, at)) != std::string::npos; at++) {
        text.replace(at, strlen(entity.first), entity.second);
      }
    }
    std::istringstream in(text);
    gdefcore_text_free(catalog_, html);
    gdefcore_viewdef_rows_free(catalog_, rows);
    gdefcore_viewdef_query_free(query);
    static const std::map<std::string, std::string> spelled = {
        {"<site.post:related>", "related"}, {"{t.coauthors}", "t.coauthor"},
        {"@creator", "creator"}};
    const auto name = [&](const std::string & key) {
      return spelled.count(key) ? spelled.at(key) : key;
    };
    std::string line;
    while (std::getline(in, line)) {
      std::vector<std::string> w;
      size_t from = 0;
      for (size_t at; (at = line.find('|', from)) != std::string::npos;
          from = at + 1) {
        w.push_back(line.substr(from, at - from));
      }
      w.push_back(line.substr(from));
      ASSERT_EQ(6u, w.size()) << line;
      if (w[0] == "V") {
        *total = w[1];
        continue;
      }
      /* `/tags.2/x.1` is the chain of items. */
      std::string at = w[1];
      std::string last;
      std::istringstream chain(w[2]);
      for (std::string part; std::getline(chain, part, '/');) {
        if (!part.empty()) {
          const size_t dot = part.rfind('.');
          at += " " + name(part.substr(0, dot)) + part.substr(dot);
        }
      }
      if (w[0] == "R" || w[0] == "E") {
        out->insert(at + (w[0] == "R" ? " row " : " item ") + w[3]);
        if (!w[3].empty() && !ask.actions.empty()) {
          out->insert(at + " can a=" + w[4]);
        }
      } else if (w[0] == "I") {
        if (!w[4].empty()) {
          out->insert(at + " id " + name(w[3]) + " " + w[4]);
        }
      } else if (w[0] == "T") {
        if (w[4] != "0") {
          out->insert(at + " total " + name(w[3]) + " " + w[4]);
        }
        if (w[5] == "true") {
          out->insert(at + " locked " + name(w[3]));
        }
      } else {
        size_t f = 0;
        while (f < v.fields.size() && v.fields[f] != w[3]) {
          f++;
        }
        ASSERT_LT(f, v.fields.size()) << line;
        if (w[5] == "true") {
          out->insert(at + " cell " + std::to_string(f) + " LOCKED");
        }
        if (!w[4].empty()) {
          out->insert(at + " cell " + std::to_string(f) + " =" + w[4]);
        }
      }
    }
  }

  void BuildCopies() {
    int remaining = 1;
    for (int i = 0; remaining != 0; i++) {
      ASSERT_LT(i, 200);
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_language_copies_run(catalog_, 0, &remaining));
    }
  }

  void NoCopies() {
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_settings_stage(cs, GDEFCORE_SETTING_LANGUAGE_COPIES,
            strlen(GDEFCORE_SETTING_LANGUAGE_COPIES), "false", 5, NULL));
    Apply(cs, "core.setting");
    BuildCopies();
  }
};

/* ---- the sweep ------------------------------------------------------------ */

TEST_P(AccessRuns, EveryNodeKindIsTheOneAtATimeAnswer) {
  BuildCopies();
  Compare({"read", "update", "vanish"});
  for (const char * kind : {"base", "follow", "creator", "reference list",
           "plain list", "group list", "reverse", "link", "field rating",
           "field motto", "field secret", "field title", "field meta.note",
           "action read",
           "action update"}) {
    EXPECT_GT(seen_[kind], 0u) << kind;
  }
  for (const char * kind : {"base", "follow", "creator", "reference list",
           "group list", "reverse", "link", "field rating", "field motto",
           "field secret", "field meta.note", "action read",
           "action update"}) {
    EXPECT_GT(unseen_[kind], 0u) << kind;
  }
  NoCopies();
  Compare({});
}

/* A template that knows nothing of the view finds in the drawn value what the
 * one at a time reads give each reader: every cell, id and list total, through
 * a group, a named path and a reverse step (CAP-7). The personal `secret` is
 * left out: a value still sealed is not drawn. */
TEST_P(AccessRuns, ATemplateWalksWhatTheReaderReads) {
  BuildCopies();
  StoreWalker();
  ASSERT_FALSE(HasFatalFailure());
  V wide = Wide();
  wide.fields = {"title", "teaser", "rating", "motto", "meta.note",
      "author.username", "tags.label", "words.@value", "lines.qty",
      "lines.product.label", "@creator.username"};
  const std::shared_ptr<Spec> wide_spec = Of(kPost,
      {{0, "title"}, {1, "teaser"}, {2, "rating"}, {3, "motto"},
          {4, "meta.note"}},
      {{Step::kFollow, "author", Of("core.account", {{5, "username"}})},
          {Step::kRefs, "tags", Of("site.tag", {{6, "label"}})},
          {Step::kPlain, "words", Of("", {{7, "words"}})},
          {Step::kLines, "lines",
              Of("", {{8, "lines.qty"}},
                  {{Step::kFollow, "product",
                      Of("site.tag", {{9, "label"}})}})},
          {Step::kCreator, "", Of("core.account", {{10, "username"}})}});
  size_t facts = 0;
  for (const auto & p : Principals()) {
    for (const char * lang : {"en", "fr"}) {
      Ask ask = As(p.first, p.second);
      ask.lang = lang;
      ask.actions = {"read", "update", "vanish"};
      SCOPED_TRACE("who " + p.first + " acting " + p.second + " " + lang);
      const struct {
        V view;
        std::shared_ptr<Spec> spec;
      } views[] = {{wide, wide_spec}, {Across(), AcrossSpec()}};
      for (const auto & v : views) {
        std::set<std::string> want, got;
        std::string shown;
        int64_t total = 0;
        facts_ = &want;
        (void)Expected(ask, *v.spec, posts_, &total);
        facts_ = NULL;
        Walked(v.view, ask, &got, &shown);
        ASSERT_FALSE(HasFatalFailure());
        EXPECT_EQ(std::to_string(total), shown);
        ASSERT_EQ(want, got);
        facts += want.size();
      }
    }
  }
  EXPECT_GT(facts, 500u);
}

/* Filters and sorts see what the reads give, with and without copies. */
TEST_P(AccessRuns, FiltersAndSortsReadWhatTheReaderReads) {
  BuildCopies();
  for (int pass = 0; pass < 2; pass++) {
    for (const auto & p : Principals()) {
      for (const char * lang : {"en", "fr"}) {
        for (const char * field : {"motto", "rating", "title"}) {
          Ask ask = As(p.first, p.second);
          ask.lang = lang;
          SCOPED_TRACE("who " + p.first + " acting " + p.second + " " + lang +
                       " " + field);
          std::vector<std::pair<std::string, std::string>> keyed;
          bool any = false;
          for (const std::string & id : posts_) {
            std::vector<std::string> v = Values(ask, id, field, true);
            any = any || !v.empty();
            keyed.push_back({v.empty() ? "" : v[0], id});
          }
          /* The last post's value, to filter by. */
          std::string sought;
          for (const auto & k : keyed) {
            sought = k.first.empty() ? sought : k.first;
          }
          V v;
          v.filters.clear();
          v.fields = {"title", field};
          if (std::string(field) == "title") {
            v.fields = {"title"};
          }
          v.sorts = {{"by", "By", {{field, 0}}}};
          Ran got = Run(v, ask);
          if (!any && std::string(field) != "title") {
            /* Readable on no row: a field that is not there, unless the
             * reader may read it on some record that is not listed. */
            if (got.prepared == GDEFCORE_ERR_INVALID) {
              EXPECT_NE(std::string::npos, got.why.find("there is no field"));
              continue;
            }
          }
          ASSERT_EQ(GDEFCORE_OK, got.prepared) << got.why;
          std::stable_sort(keyed.begin(), keyed.end(),
              [](const std::pair<std::string, std::string> & a,
                  const std::pair<std::string, std::string> & b) {
                return a.first < b.first;
              });
          std::vector<std::string> order;
          for (const auto & k : keyed) {
            order.push_back(k.second);
          }
          const auto spec = std::string(field) == "title"
                                ? Of(kPost, {{0, "title"}})
                                : Of(kPost, {{0, "title"}, {1, field}});
          int64_t total = 0;
          EXPECT_EQ(Expected(ask, *spec, order, &total), got.rows);
          EXPECT_EQ(total, got.total);
          if (sought.empty()) {
            continue;
          }
          v.sorts.clear();
          v.Filter(std::string("(= field.") + field + " " +
                   (std::string(field) == "rating" ? sought
                                                   : "\"" + sought + "\"") +
                   ")");
          order.clear();
          for (const std::string & id : posts_) {
            std::vector<std::string> read = Values(ask, id, field, true);
            if (!read.empty() && read[0] == sought) {
              order.push_back(id);
            }
          }
          got = Run(v, ask);
          ASSERT_EQ(GDEFCORE_OK, got.prepared) << got.why;
          EXPECT_EQ(Expected(ask, *spec, order, &total), got.rows);
          EXPECT_EQ(total, got.total);
          EXPECT_GT(total, 0);
        }
      }
    }
    if (pass == 0) {
      NoCopies();
    }
  }
  /* A restricted personal field, by exact match. */
  V v;
  v.filters.clear();
  v.fields = {"title"};
  v.args = {{"s", GDEFCORE_VIEW_SOURCE_URL, ""}};
  v.Filter("(= field.secret $s)");
  Ask ask = As(author_);
  ask.args = {{"s", "s0"}};
  EXPECT_EQ(std::vector<std::string>({"1: 0=p0"}), Run(v, ask).rows);
  ask.who = other_;
  EXPECT_EQ(GDEFCORE_ERR_INVALID, Run(v, ask).prepared);
}

/* ---- the matrix ----------------------------------------------------------- */

bool Holds(const std::vector<std::string> & rows, const std::string & line) {
  return std::find(rows.begin(), rows.end(), line) != rows.end();
}

TEST_P(AccessRuns, WhatAReaderMayNotSeeIsEmptyOrAbsent) {
  V v;
  v.filters.clear();
  v.fields = {"title", "rating", "author.username", "tags.label"};
  /* Anonymous: the open posts; no account, so no author; no rating on any
   * row; the gray tag is not an item and is not counted. */
  Ran got = Run(v, As(""));
  ASSERT_EQ(GDEFCORE_OK, got.prepared) << got.why;
  /* The base has no publication rule: p4, unpublished, is open too. */
  EXPECT_EQ(3, got.total);
  EXPECT_EQ(std::vector<std::string>(
                {"1: 0=p0", "1 tags.1/1: 3=red", "2: 0=p2",
                    "2 tags.1/1: 3=red", "3: 0=p4", "3 tags.1/1: 3=red"}),
      got.rows);
  /* A value per row: the author, who now reads every post, rates their
   * own only. */
  Grant("member", "Posts any");
  got = Run(v, As(author_));
  EXPECT_TRUE(Holds(got.rows, "1: 0=p0 1=5 2=ann"));
  EXPECT_TRUE(Holds(got.rows, "3: 0=p2"));
  /* A reader of every post has every post. */
  EXPECT_EQ(6, Run(v, As(other_)).total);
  /* A ceiling without the grant is as no grant. */
  got = Run(v, As(author_, agent_));
  for (const std::string & row : got.rows) {
    EXPECT_EQ(std::string::npos, row.find(" 1=")) << row;
  }
  EXPECT_GT(got.total, 0);
}

/* A filter, trim or sort that names what no row may read answers as one that
 * names what is not there. */
TEST_P(AccessRuns, AHiddenFieldIsAMissingOneInEveryUse) {
  const auto twins = [&](const V & v, const std::string & field,
                         const Ask & ask) {
    std::string missing = field;
    missing[0] = 'z';
    V w = v;
    const auto swap = [&](std::string & s) {
      for (size_t at = s.find(field); at != std::string::npos;
           at = s.find(field, at + 1)) {
        s.replace(at, field.size(), missing);
      }
    };
    for (auto & f : w.filters) {
      swap(f.condition);
    }
    for (auto & l : w.lists) {
      swap(l.trim);
      for (auto & k : l.keys) {
        swap(k.path);
      }
    }
    for (auto & s : w.sorts) {
      for (auto & k : s.keys) {
        swap(k.path);
      }
    }
    Ran hidden = Run(v, ask);
    Ran absent = Run(w, ask);
    EXPECT_EQ(GDEFCORE_ERR_INVALID, hidden.prepared) << hidden.why;
    EXPECT_EQ(GDEFCORE_ERR_INVALID, absent.prepared);
    std::string said = hidden.why;
    for (size_t at = said.find(field); at != std::string::npos;
         at = said.find(field, at + 1)) {
      said.replace(at, field.size(), missing);
    }
    EXPECT_EQ(absent.why, said);
  };
  V base;
  base.filters.clear();
  base.fields = {"title"};
  /* Anonymous reads rating, words, lines.qty and secret on no row. */
  V v = base;
  v.Filter("(= field.rating 5)");
  twins(v, "rating", As(""));
  v = base;
  v.args = {{"n", GDEFCORE_VIEW_SOURCE_URL, ""}};
  v.Filter("(= field.rating $n)", 1);
  twins(v, "rating", As(""));
  {
    Ask ask = As("");
    ask.args = {{"n", "no number"}};
    twins(v, "rating", ask);
  }
  v = base;
  v.args = {{"s", GDEFCORE_VIEW_SOURCE_URL, ""}};
  v.Filter("(= field.secret $s)");
  twins(v, "secret", As(""));
  /* A comparison a personal field is refused for, on a hidden one. */
  v = base;
  v.Filter("(< field.secret \"x\")");
  twins(v, "secret", As(""));
  v = base;
  v.fields = {"title", "lines.product.label"};
  v.lists = {{"lines", 0, {}, "(= field.qty 7)", 0}};
  twins(v, "qty", As(""));
  v.lists = {{"lines", 0, {{"qty", 0}}, "", 0}};
  twins(v, "qty", As(""));
  v = base;
  v.sorts = {{"r", "R", {{"rating", 0}}}};
  twins(v, "rating", As(""));
  /* Not chosen: not checked. */
  v.sorts = {{"t", "T", {{"title", 0}}}, {"r", "R", {{"rating", 0}}}};
  EXPECT_EQ(GDEFCORE_OK, Run(v, As("")).prepared);
  Ask by = As("");
  by.sort = "r";
  EXPECT_EQ(GDEFCORE_ERR_INVALID, Run(v, by).prepared);
  /* A module's filter, and its hop's condition. */
  /* A module's filter, and its hop's condition. */
  V named = base;
  named.filters.push_back(vdfx::Filter());
  named.filters.back().named = "t.five";
  const Ran filtered = Run(named, As(""));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, filtered.prepared);
  EXPECT_EQ(GDEFCORE_OK, Run(named, As(author_)).prepared);
  V hopped = base;
  hopped.fields = {"title", "{t.rated}.title"};
  const Ran hop = Run(hopped, As(""));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, hop.prepared);
  /* Shown, not named by a predicate: only empty. */
  v = base;
  v.fields = {"title", "rating"};
  const Ran got = Run(v, As(""));
  EXPECT_EQ(std::vector<std::string>({"1: 0=p0", "2: 0=p2", "3: 0=p4"}),
      got.rows);
  /* A module cannot declare a filter or a hop over a field that does not
   * exist, so each one's twin is the same one once the field is gone: byte
   * for byte what the hidden field gave. */
  Without("rating");
  if (HasFatalFailure()) {
    return;
  }
  const Ran no_filter = Run(named, As(author_));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, no_filter.prepared);
  EXPECT_EQ(no_filter.why, filtered.why);
  const Ran no_hop = Run(hopped, As(author_));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, no_hop.prepared);
  EXPECT_EQ(no_hop.why, hop.why);
}

TEST_P(AccessRuns, TheRunPermissionComesFirstAndActionsAreAtMostEight) {
  V v;
  v.filters.clear();
  v.fields = {"title"};
  v.permission = "update";
  v.args = {{"n", GDEFCORE_VIEW_SOURCE_URL, ""}};
  v.Filter("(= field.rating $n)", 1);
  Ask ask = As("");
  ask.args = {{"n", "no number"}};
  Ran got = Run(v, ask);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, got.prepared);
  EXPECT_EQ("", got.why);
  ask = As(author_);
  EXPECT_EQ(GDEFCORE_OK, Run(v, ask).prepared);
  ask.actions = std::vector<std::string>(9, "read");
  EXPECT_EQ(GDEFCORE_ERR_INVALID, Run(v, ask).prepared);
}

TEST_P(AccessRuns, TheRequestIsToldWhatTheRunRead) {
  size_t len = 0;
  V v = Across();
  V without = v;
  without.fields.pop_back();
  ASSERT_EQ(GDEFCORE_OK, Run(without, As(other_)).fetched);
  const size_t before = gdefcore_request_dependency_count(last_request_);
  ASSERT_EQ(GDEFCORE_OK, Run(v, As(other_)).fetched);
  /* The relation the link crosses is one more, and the write count of the
   * type it reaches another. */
  EXPECT_EQ(before + 2, gdefcore_request_dependency_count(last_request_));
  EXPECT_TRUE(gdefcore_request_principal_dependent(last_request_));
  EXPECT_EQ(NULL, gdefcore_request_note(last_request_,
                      "defiant.condition.failed", 24, &len));
}

/* A grant that cannot be decided covers nothing, and says so. */
TEST_P(AccessRuns, AConditionThatFailsGrantsNothing) {
  /* A stored condition naming a field the type does not have. */
  char ** ids = NULL;
  size_t count = 0;
  bool done = false;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_ids(catalog_, "core.permission", 15, &ids, &count));
  for (size_t i = 0; i < count && !done; i++) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t n = 0;
    if (gdefcore_entity_values(catalog_, NULL, GDEFCORE_VIEW_PUBLISHED, ids[i],
            GDEFCORE_PUBLIC_ID_LEN, "en", 2, "label", 5, &texts, &lens,
            &n) != GDEFCORE_OK) {
      continue;
    }
    if (n > 0 && std::string(texts[0], lens[0]) == "Posts open") {
      Content c = {{"condition", {"(= field.nothing \"a\")"}}};
      GDEFCORE_Changeset * cs = NULL;
      const char * t = c["condition"][0].c_str();
      size_t tl = c["condition"][0].size();
      GDEFCORE_Value v = {sizeof(GDEFCORE_Value), "condition", 9, &t, &tl, 1};
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
      ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, ids[i],
                                 GDEFCORE_PUBLIC_ID_LEN, "en", 2, &v, 1));
      Apply(cs, "core.permission");
      done = true;
    }
    gdefcore_values_free(catalog_, texts, lens, n);
  }
  gdefcore_ids_free(catalog_, ids, count);
  ASSERT_TRUE(done);
  V v;
  v.filters.clear();
  v.fields = {"title"};
  Ran got = Run(v, As(""));
  ASSERT_EQ(GDEFCORE_OK, got.prepared) << got.why;
  EXPECT_TRUE(got.rows.empty()) << ::testing::PrintToString(got.rows);
  size_t len = 0;
  EXPECT_NE((const char *)NULL, gdefcore_request_note(last_request_,
                                    "defiant.condition.failed", 24, &len));
}

TEST_P(AccessRuns, AConditionReadsSeventyValues) {
  Content c = {{"title", {"many"}}};
  for (int i = 0; i < 70; i++) {
    c["marks"].push_back("v" + std::to_string(i));
  }
  const std::string id = Make("site.post", "", c);
  Declare(Perm("Last word", "read", 0, kPost, NULL,
      "(= field.marks \"v69\")"));
  Role("last");
  Grant("last", "Last word");
  const std::string who = Principal("last");
  EXPECT_TRUE(May(As(who), "read", kPost, id));
  V v;
  v.filters.clear();
  v.fields = {"title"};
  Ran got = Run(v, As(who));
  ASSERT_EQ(GDEFSTOR_OK, got.queried);
  EXPECT_TRUE(Holds(got.rows, "1: 0=many"))
      << ::testing::PrintToString(got.rows);
}

/* Grants that fit one at a time and not together. */
TEST_P(AccessRuns, AReadersGrantsTooLargeTogetherAreSaidSo) {
  Role("heavy");
  for (int i = 0; i < 30; i++) {
    const std::string label = "Heavy " + std::to_string(i);
    std::string text = "(or";
    for (int k = 0; k < 20; k++) {
      text += " (= field.teaser \"g" + std::to_string(i * 100 + k) + "\")";
    }
    text += ")";
    Declare(Perm(label.c_str(), "read", 0, kPost, NULL, text.c_str()));
    Grant("heavy", label.c_str());
  }
  Grant("heavy", "Related open");
  const std::string who = Principal("heavy");
  V v;
  v.filters.clear();
  v.fields = {"title", "<site.post:related>.title"};
  Ask ask = As(who);
  ask.actions = std::vector<std::string>(8, "read");
  Ran got = Run(v, ask);
  ASSERT_EQ(GDEFCORE_OK, got.prepared) << got.why;
  EXPECT_EQ(GDEFSTOR_ERR_LIMIT, got.queried);
  EXPECT_EQ("The reader's access rules make the view more than one query "
            "holds.",
      got.why);
}

/* ---- checks off ------------------------------------------------------------ */

TEST_P(AccessRuns, ARuleOnAPathShowsAndFiltersThatPathOnly) {
  V v;
  v.filters.clear();
  v.fields = {"title", "author.username"};
  Ran got = Run(v, As(""));
  EXPECT_EQ(std::vector<std::string>({"1: 0=p0", "2: 0=p2", "3: 0=p4"}),
      got.rows);
  v.Unchecked("author");
  got = Run(v, As(""));
  EXPECT_EQ(std::vector<std::string>(
                {"1: 0=p0 1=ann", "2: 0=p2 1=carol", "3: 0=p4 1=bob"}),
      got.rows);
  /* And filtered on, by someone who reads no account. */
  v.args = {{"u", GDEFCORE_VIEW_SOURCE_URL, ""}};
  v.Filter("(= (path \"author.username\") $u)", 1);
  Ask ask = As("");
  ask.args = {{"u", "carol"}};
  got = Run(v, ask);
  EXPECT_EQ(std::vector<std::string>({"1: 0=p2 1=carol"}), got.rows)
      << got.why;
  /* Accounts reached another way are still checked. */
  v = V();
  v.filters.clear();
  v.fields = {"title", "author.username", "{t.writer}.username"};
  v.Unchecked("author");
  got = Run(v, As(""));
  EXPECT_EQ(std::vector<std::string>(
                {"1: 0=p0 1=ann", "2: 0=p2 1=carol", "3: 0=p4 1=bob"}),
      got.rows);
}

TEST_P(AccessRuns, ARuleOnAValueLiftsThatFieldAndNotItsRecordsRules) {
  V v;
  v.fields = {"title", "rating"};
  v.Unchecked("rating");
  Ran got = Run(v, As(""));
  EXPECT_EQ(std::vector<std::string>({"1: 0=p0 1=5", "2: 0=p2 1=3"}),
      got.rows);
  v.Filter("(= field.rating 5)");
  got = Run(v, As(""));
  EXPECT_EQ(std::vector<std::string>({"1: 0=p0 1=5"}), got.rows) << got.why;
  /* A group's rule covers what is under it. */
  V group;
  group.fields = {"title", "meta.note"};
  got = Run(group, As(""));
  EXPECT_EQ(std::vector<std::string>({"1: 0=p0 1=n0", "2: 0=p2 1=n2"}),
      got.rows);
}

TEST_P(AccessRuns, AWholeViewUncheckedKeepsPublication) {
  V v;
  v.fields = {"title", "tags.label"};
  v.unchecked = true;
  /* Records, of which a row with a list item is one more line. */
  const auto records = [](const Ran & ran) {
    std::set<std::string> positions;
    for (const std::string & row : ran.rows) {
      positions.insert(row.substr(0, row.find_first_of(" :")));
    }
    return positions.size();
  };
  Ran got = Run(v, As(""));
  /* p4 is unpublished, and so is the tag teal. */
  EXPECT_EQ(5u, records(got)) << got.why;
  for (const std::string & row : got.rows) {
    EXPECT_EQ(std::string::npos, row.find("teal")) << row;
    EXPECT_EQ(std::string::npos, row.find("p4")) << row;
  }
  v.Unpublished("tags");
  got = Run(v, As(""));
  EXPECT_NE(std::string::npos,
      ::testing::PrintToString(got.rows).find("teal"))
      << ::testing::PrintToString(got.rows);
  /* The base's published rule is a filter, and can be removed. */
  v.filters.clear();
  got = Run(v, As(""));
  EXPECT_EQ(6u, records(got));
  /* With checks on, the rule shows an unpublished tag to who may read it. */
  V checked;
  checked.fields = {"title", "tags.label"};
  EXPECT_EQ(std::string::npos,
      ::testing::PrintToString(Run(checked, As(author_)).rows).find("teal"));
  checked.Unpublished("tags");
  EXPECT_NE(std::string::npos,
      ::testing::PrintToString(Run(checked, As(author_)).rows).find("teal"));
  EXPECT_EQ(std::string::npos,
      ::testing::PrintToString(Run(checked, As(third_)).rows).find("teal"));
}

/* With checks on, `unpublished` takes away publication only: a record is shown
 * under it to a reader whose grants cover that record, and to no other. */
TEST_P(AccessRuns, AnUnpublishedRuleKeepsTheReadersGrants) {
  /* p0 points at p4, which is unpublished already, and at p5. */
  const char * to[] = {posts_[4].data(), posts_[5].data()};
  const size_t lens[] = {posts_[4].size(), posts_[5].size()};
  GDEFCORE_Value value = {sizeof(GDEFCORE_Value), "related", 7, to, lens, 2};
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, posts_[0].data(),
                             posts_[0].size(), "en", 2, &value, 1));
  Apply(cs, NULL);
  Unpublish(posts_[5]);
  V v;
  v.fields = {"title", "related.title"};
  const auto rows = [&](const std::string & who) {
    return ::testing::PrintToString(Run(v, As(who)).rows);
  };
  for (const std::string & who : {std::string(), author_, other_}) {
    EXPECT_EQ(std::string::npos, rows(who).find("p4")) << who;
  }
  v.Unpublished("related");
  /* `any`: every saved post. */
  EXPECT_NE(std::string::npos, rows(other_).find("p4")) << rows(other_);
  EXPECT_NE(std::string::npos, rows(other_).find("p5")) << rows(other_);
  /* `own`: p4 is the reader's, p5 another's. */
  EXPECT_NE(std::string::npos, rows(author_).find("p4")) << rows(author_);
  EXPECT_EQ(std::string::npos, rows(author_).find("p5")) << rows(author_);
  /* An expression: it holds on p4 and fails on p5. */
  EXPECT_NE(std::string::npos, rows("").find("p4")) << rows("");
  EXPECT_EQ(std::string::npos, rows("").find("p5")) << rows("");

  /* No read grant on the type at all. */
  V tags;
  tags.fields = {"title", "tags.label"};
  tags.Unpublished("tags");
  EXPECT_NE(std::string::npos,
      ::testing::PrintToString(Run(tags, As(author_)).rows).find("teal"));
  for (const char * role : {"anonymous", "member"}) {
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_revoke(catalog_, role, strlen(role), "Tags", 4));
  }
  EXPECT_EQ(std::string::npos,
      ::testing::PrintToString(Run(tags, As(author_)).rows).find("teal"));
}

/* A reference that may name either of two types takes the rules of each. */
TEST_P(AccessRuns, AReferenceToTwoTypesIsReadByEachTypesRules) {
  const std::pair<std::string, std::string> set[] = {
      {posts_[0], tags_[0]}, {posts_[1], accounts_[0]}};
  for (const auto & s : set) {
    const char * text = s.second.data();
    const size_t len = s.second.size();
    GDEFCORE_Value value = {sizeof(GDEFCORE_Value), "either", 6, &text, &len,
        1};
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, s.first.data(),
                               s.first.size(), "en", 2, &value, 1));
    Apply(cs, NULL);
  }
  V v;
  v.fields = {"title", "either"};
  Ran got = Run(v, As(""));
  EXPECT_EQ(std::vector<std::string>({"1: 0=p0 1=" + tags_[0], "2: 0=p2"}),
      got.rows)
      << got.why;
  got = Run(v, As(author_));
  const std::string all = ::testing::PrintToString(got.rows);
  EXPECT_NE(std::string::npos, all.find(tags_[0])) << all;
  EXPECT_NE(std::string::npos, all.find(accounts_[0])) << all;
}

/* A personal value comes back sealed, with the subject that opens it. */
TEST_P(AccessRuns, APersonalCellNamesItsSubject) {
  V v;
  v.filters.clear();
  v.fields = {"title", "secret"};
  vdfx::Built built(v);
  VdRequest q;
  memset(&q, 0, sizeof q);
  static const GDEFSTOR_QueryLanguage en = {"en", 2};
  q.languages = &en;
  q.language_count = 1;
  q.subjects = subjects_;
  q.request = Req(author_, "");
  VdQuery * query = NULL;
  char why[400] = "";
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_viewdef_prepare(catalog_, &built.def, &q, &query, why,
          sizeof why))
      << why;
  GDEFSTOR_NestedResult * r = NULL;
  ASSERT_EQ(GDEFSTOR_OK,
      gdefstor_nested_query(store_, kTenant, 1, &query->query, &r));
  VdRows * rows = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_fetched(catalog_, query, r, &rows));
  size_t sealed = 0;
  for (size_t i = 0; i < rows->count; i++) {
    const GDEFSTOR_Value & value = rows->rows[i].cells[1].value;
    if (value.type != 0) {
      ASSERT_NE(nullptr, value.subject);
      EXPECT_EQ(subject_, std::string((const char *)value.subject,
                              value.subject_len));
      sealed += 1;
    }
  }
  EXPECT_GT(sealed, 0u);
  gdefcore_viewdef_rows_free(catalog_, rows);
  gdefcore_viewdef_query_free(query);
}

/* The creator's account is found by its principal, which the reader must be
 * able to read somewhere. */
TEST_P(AccessRuns, ACreatorStepNeedsThePrincipalFieldSomewhere) {
  V v;
  v.filters.clear();
  v.fields = {"title"};
  v.Filter("(= (path \"@creator.username\") \"ann\")");
  EXPECT_EQ(GDEFCORE_OK, Run(v, As(author_)).prepared);
  for (const char * role : {"anonymous", "member"}) {
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_revoke(catalog_, role,
                               strlen(role), "Principal ann", 13));
  }
  Ran got = Run(v, As(author_));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, got.prepared);
  EXPECT_NE(std::string::npos, got.why.find("there is no field `principal`"))
      << got.why;
}

/* The stored id of a reference no target's rules can be put on. */
TEST_P(AccessRuns, APersonalOrUntargetedReferenceIsNotGivenToACheckedReader) {
  Secret(posts_[0], "s0"); /* the subject key exists */
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_subject_save(subjects_, catalog_, subject_.data(),
          subject_.size(), posts_[0].data(), posts_[0].size(), "owner", 5,
          "en", 2, accounts_[2].data(), accounts_[2].size()));
  V v;
  v.fields = {"title", "who", "owner"};
  for (const std::string & who : {std::string(), author_}) {
    Ran got = Run(v, As(who));
    ASSERT_EQ(GDEFCORE_OK, got.fetched) << got.why;
    ASSERT_FALSE(got.rows.empty());
    for (const std::string & row : got.rows) {
      EXPECT_EQ(std::string::npos, row.find(" 1=")) << row;
      EXPECT_EQ(std::string::npos, row.find(" 2=")) << row;
    }
  }
  v.Unchecked("who");
  v.Unchecked("owner");
  Ran got = Run(v, As(""));
  ASSERT_FALSE(got.rows.empty()) << got.why;
  EXPECT_NE(std::string::npos, got.rows[0].find(" 1=" + subject_))
      << got.rows[0];
  EXPECT_NE(std::string::npos, got.rows[0].find(" 2=")) << got.rows[0];
}

TEST_P(AccessRuns, WhatARuleMayNotSayIsRefused) {
  V v;
  v.fields = {"title", "rating"};
  v.Unchecked("teaser");
  EXPECT_NE(std::string::npos, Why(v).find("does not use")) << Why(v);
  v.rules = {{"zating", 1, 0}};
  EXPECT_NE(std::string::npos, Why(v).find("A path rule")) << Why(v);
  v.rules = {{"rating", 0, 1}};
  EXPECT_NE(std::string::npos, Why(v).find("only records")) << Why(v);
  v.rules = {{"rating", 0, 0}};
  EXPECT_NE(std::string::npos, Why(v).find("says nothing")) << Why(v);
  v.rules = {{"rating", 1, 0}, {"rating", 1, 0}};
  EXPECT_NE(std::string::npos, Why(v).find("twice")) << Why(v);
  v.rules = {{"rating", 1, 0}};
  EXPECT_EQ("", Why(v));
  EXPECT_NE(std::string::npos, Explain(v).find("rule \"rating\" unchecked"))
      << Explain(v);
}

/* A grant the store would not take is refused where it is written, whether a
 * permission declares it or a module brings it, and the permission is named.
 * The store here takes no nested query at all: a condition's own limits are
 * reached long before a real store's. */
class SizeRuns : public AccessRuns {
 protected:
  int Backend() override {
    return kSqlite;
  }

  /* The store's own check, and whether to answer in its place. */
  static inline GDEFSTOR_Result (*check_)(
      void *, void *, const GDEFSTOR_ModelNestedPlan *) = NULL;
  static inline bool refuse_ = false;

  static GDEFSTOR_Result Check(
      void * ctx, void * txn, const GDEFSTOR_ModelNestedPlan * plan) {
    return refuse_ || (one_language_ && plan->query->language_count > 1)
               ? GDEFSTOR_ERR_LIMIT
               : check_(ctx, txn, plan);
  }
  static inline bool one_language_ = false;

  static void Wrap(GDEFSTOR_ModelBackend * backend) {
    check_ = backend->nested_check;
    backend->nested_check = Check;
  }

  void SetUp() override {
    refuse_ = false;
    one_language_ = false;
    wrap_ = Wrap;
    AccessRuns::SetUp();
    refuse_ = true;
  }
};

TEST_F(SizeRuns, AGrantTheStoreWouldNotTakeIsRefused) {
  const GDEFCORE_Permission large = Perm("Too large", "read", 0, kPost, NULL,
      "(= field.teaser \"open\")");
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_access_declare(catalog_, &large));
  refuse_ = false;
  EXPECT_EQ(GDEFCORE_OK, gdefcore_access_declare(catalog_, &large));
  refuse_ = true;
  /* One without a condition asks nothing of the store. */
  const GDEFCORE_Permission plain = Perm("Plain", "read",
      GDEFCORE_ACCESS_ANY, kPost);
  EXPECT_EQ(GDEFCORE_OK, gdefcore_access_declare(catalog_, &plain));
  const std::string cond = "(= field.teaser \"open\")";
  ModDef * m = NewMod("sized");
  m->Perm("sized.see", "read", GDEFCORE_ACCESS_ANY, kPost);
  m->Grant("sized.see", kPost, cond);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      Enable("sized",
          {GrantLine("sized", "sized.see", "low", cond)}));
  EXPECT_NE(std::string::npos,
      last_error_.find("its condition is too large to compile"))
      << last_error_;
}

TEST_F(SizeRuns, ALimitIsPutDownToTheViewOrTheLanguages) {
  V v;
  v.fields = {"title"};
  vdfx::Built built(v);
  const GDEFSTOR_QueryLanguage langs[2] = {{"fr", 2}, {"en", 2}};
  VdRequest q;
  memset(&q, 0, sizeof q);
  q.languages = langs;
  q.language_count = 2;
  q.request = Req(author_, "");
  EXPECT_STREQ("The view needs more than one query holds.",
      gdefcore_viewdef_limit_reason(catalog_, &built.def, &q));
  refuse_ = false;
  one_language_ = true;
  EXPECT_STREQ("The view in these languages needs more than one query holds.",
      gdefcore_viewdef_limit_reason(catalog_, &built.def, &q));
}

/* What takes something away, and the site's languages, are never refused. */
TEST_F(SizeRuns, RevokingDisablingAndLanguagesAreNeverRefused) {
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_access_revoke(catalog_, "anonymous", 9, "Posts open", 10));
  EXPECT_EQ(GDEFCORE_OK, Disable("t"));
  EXPECT_EQ(GDEFCORE_OK, DeclareLanguages(catalog_, "en fr de"));
}

/* A type's name may be 128 bytes, and a grant on it is sized like any. */
TEST_F(SizeRuns, AGrantOnTheLongestTypeNameIsSized) {
  const std::string name = "site." + std::string(123, 'a');
  ASSERT_EQ(128u, name.size());
  refuse_ = false;
  Define(name.c_str(), {gfx::Field("teaser")});
  refuse_ = true;
  const GDEFCORE_Permission large = Perm("Too large", "read", 0, name.c_str(),
      NULL, "(= field.teaser \"open\")");
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_access_declare(catalog_, &large));
}

/* ---- what a result carries ------------------------------------------------ */

/* The rows of one prepared run, kept with their query. */
struct Carried {
  GDEFCORE_Result prepared = GDEFCORE_OK;
  std::string why;
  VdQuery * query = NULL;
  VdRows * rows = NULL;
};

class CarriedRuns : public AccessRuns {
 protected:
  std::list<vdfx::Built> built_;

  void Carry(const V & v, const std::string & who,
      const std::vector<const char *> & actions, Carried * out) {
    built_.emplace_back(v);
    static const GDEFSTOR_QueryLanguage en = {"en", 2};
    VdRequest q;
    memset(&q, 0, sizeof q);
    q.subjects = subjects_;
    q.languages = &en;
    q.language_count = 1;
    q.request = Req(who, "");
    q.actions = actions.data();
    q.action_count = actions.size();
    char why[400] = "";
    out->prepared = gdefcore_viewdef_prepare(catalog_, &built_.back().def, &q,
        &out->query, why, sizeof why);
    out->why = why;
    if (out->prepared != GDEFCORE_OK) {
      return;
    }
    GDEFSTOR_NestedResult * r = NULL;
    ASSERT_EQ(GDEFSTOR_OK,
        gdefstor_nested_query(store_, kTenant, 1, &out->query->query, &r));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_viewdef_fetched(catalog_, out->query, r, &out->rows));
  }

  void Drop(Carried * c) {
    gdefcore_viewdef_rows_free(catalog_, c->rows);
    gdefcore_viewdef_query_free(c->query);
  }

  /* The record of step @p step of field @p field that @p row holds. */
  static const VdRowRecord * RecordOf(const Carried & c, const VdRow & row,
      size_t field, size_t step) {
    const size_t node = c.query->paths[field].steps[step].record;
    for (size_t i = 0; i < row.record_count; i++) {
      if (row.records[i].node == node) {
        return &row.records[i];
      }
    }
    return NULL;
  }

  static std::string Text(const char * s) {
    return s == NULL ? "-" : s;
  }

  /* The base row of record @p id. */
  static const VdRow * BaseRow(const Carried & c, const std::string & id) {
    for (size_t i = 0; c.rows != NULL && i < c.rows->count; i++) {
      const VdRow & row = c.rows->rows[i];
      if (row.node == 0 && row.record_count > 0 && row.records[0].id != NULL &&
          id == row.records[0].id) {
        return &row;
      }
    }
    return NULL;
  }

  static std::string Cell(const VdCell & c) {
    if (c.locked) {
      return c.value.type == 0 ? "LOCKED" : "LOCKED with a value";
    }
    if (c.value.type == 0) {
      return "";
    }
    return std::string((const char *)c.value.bytes, c.value.len);
  }

  void Point(const std::string & post, const char * field,
      const std::string & to) {
    const char * value[1] = {to.c_str()};
    const size_t len[1] = {to.size()};
    GDEFCORE_Value v = {sizeof(GDEFCORE_Value), field, strlen(field), value,
        len, 1};
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, post.data(), post.size(),
                               "en", 2, &v, 1));
    Apply(cs, NULL);
  }
};

TEST_P(CarriedRuns, EachRowCarriesTheIdsOfItsRecords) {
  Grant("reader", "Tags");
  V v;
  v.filters.clear();
  v.fields = {"title", "author.username", "tags.label"};
  Carried c;
  Carry(v, other_, {}, &c);
  ASSERT_EQ(GDEFCORE_OK, c.prepared) << c.why;
  const VdRow * row = BaseRow(c, posts_[0]);
  ASSERT_NE(nullptr, row);
  EXPECT_STREQ("site.post", row->records[0].type);
  const VdRowRecord * author = RecordOf(c, *row, 1, 0);
  ASSERT_NE(nullptr, author);
  EXPECT_EQ(accounts_[0], Text(author->id));
  EXPECT_STREQ("core.account", author->type);
  EXPECT_EQ(0, author->locked);
  /* carol's account is not the reader's to see: no id, and no type. */
  row = BaseRow(c, posts_[2]);
  ASSERT_NE(nullptr, row);
  author = RecordOf(c, *row, 1, 0);
  ASSERT_NE(nullptr, author);
  EXPECT_EQ(nullptr, author->id);
  EXPECT_EQ(nullptr, author->type);
  EXPECT_EQ(0, author->locked);
  /* A list's item carries the record it names. */
  size_t items = 0;
  for (size_t i = 0; i < c.rows->count; i++) {
    const VdRow & item = c.rows->rows[i];
    if (item.node == 0) {
      continue;
    }
    const VdRowRecord * tag = RecordOf(c, item, 2, 0);
    ASSERT_NE(nullptr, tag);
    ASSERT_EQ(1u, item.record_count);
    EXPECT_STREQ("site.tag", tag->type);
    EXPECT_NE(tags_.end(),
        std::find(tags_.begin(), tags_.end(), Text(tag->id)));
    items++;
  }
  EXPECT_GT(items, 0u);
  Drop(&c);
}

TEST_P(CarriedRuns, TheDefinitionsActionsAndTheCallersAreBothAsked) {
  V v;
  v.filters.clear();
  v.fields = {"title"};
  v.actions = {"update", "read"};
  Carried c;
  Carry(v, author_, {"read"}, &c);
  ASSERT_EQ(GDEFCORE_OK, c.prepared) << c.why;
  ASSERT_EQ(2u, c.query->action_count);
  EXPECT_STREQ("read", c.query->actions[0]);
  EXPECT_STREQ("update", c.query->actions[1]);
  const VdRow * row = BaseRow(c, posts_[0]);
  ASSERT_NE(nullptr, row);
  EXPECT_EQ(3u, row->actions);
  Drop(&c);
  Carried alone;
  Carry(v, author_, {}, &alone);
  ASSERT_EQ(GDEFCORE_OK, alone.prepared) << alone.why;
  ASSERT_EQ(2u, alone.query->action_count);
  row = BaseRow(alone, posts_[0]);
  ASSERT_NE(nullptr, row);
  EXPECT_EQ(3u, row->actions);
  Drop(&alone);
  v.actions = {"a", "b", "c", "d", "e"};
  Carried full;
  Carry(v, author_, {"e", "f", "g", "h"}, &full);
  ASSERT_EQ(GDEFCORE_OK, full.prepared) << full.why;
  EXPECT_EQ(8u, full.query->action_count);
  Drop(&full);
  Carried over;
  Carry(v, author_, {"f", "g", "h", "i"}, &over);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, over.prepared);
  EXPECT_EQ("A run asks about at most 8 actions.", over.why);
  Drop(&over);
}

/* A reference a callback refuses that had a value: no id, and every cell and
 * list under it locked, whatever the record's own fields hold. */
TEST_P(CarriedRuns, ARefusedReferenceLocksAllThatIsUnderIt) {
  Grant("reader", "Tags");
  const std::string lone = Make("site.tag", "", {{"label", {"lone"}}});
  Point(posts_[0], "either", tags_[0]);
  Point(posts_[1], "either", lone);
  Point(posts_[2], "either", tags_[0]);
  ModDef * m = NewMod("billing");
  m->Perm("Paid either", "read", GDEFCORE_ACCESS_ANY, kPost, "either");
  m->Callback("either", GDEFCORE_CALLBACK_FIELD, "Paid either", kPost,
      "either", PaidCallback, &paid_, GDEFCORE_CALLBACK_CACHE_TOKEN,
      GDEFCORE_CALLBACK_LOCKED);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK,
      Enable("billing",
          {"Module billing decides Paid either per entity with its callback "
           "either (field scope, high risk): its breadth cannot be judged."}))
      << last_error_;
  paid_.insert(posts_[2]);
  V v;
  v.filters.clear();
  /* `either.username` is empty for a tag. */
  v.fields = {"either.label", "either.username", "either",
      "either.<site.post:tags>.title"};
  Carried c;
  Carry(v, other_, {}, &c);
  ASSERT_EQ(GDEFCORE_OK, c.prepared) << c.why;
  for (int p : {0, 1}) {
    SCOPED_TRACE(p);
    const VdRow * row = BaseRow(c, posts_[p]);
    ASSERT_NE(nullptr, row);
    EXPECT_EQ("LOCKED", Cell(row->cells[0]));
    EXPECT_EQ("LOCKED", Cell(row->cells[1]));
    EXPECT_EQ("LOCKED", Cell(row->cells[2]));
    const VdRowRecord * record = RecordOf(c, *row, 0, 0);
    ASSERT_NE(nullptr, record);
    EXPECT_EQ(nullptr, record->id);
    EXPECT_EQ(nullptr, record->type);
    EXPECT_EQ(1, record->locked);
    /* The lone tag has no posts, and its list says no less. */
    EXPECT_EQ(1u, row->locked_count);
  }
  /* Allowed: the values, the id and which of its types it is. */
  const VdRow * row = BaseRow(c, posts_[2]);
  ASSERT_NE(nullptr, row);
  EXPECT_EQ("red", Cell(row->cells[0]));
  EXPECT_EQ("", Cell(row->cells[1]));
  const VdRowRecord * record = RecordOf(c, *row, 0, 0);
  ASSERT_NE(nullptr, record);
  EXPECT_EQ(tags_[0], Text(record->id));
  EXPECT_STREQ("site.tag", record->type);
  EXPECT_EQ(0u, row->locked_count);
  /* No reference: nothing was refused, so nothing is locked. */
  row = BaseRow(c, posts_[3]);
  ASSERT_NE(nullptr, row);
  EXPECT_EQ("", Cell(row->cells[0]));
  EXPECT_EQ("", Cell(row->cells[2]));
  record = RecordOf(c, *row, 0, 0);
  ASSERT_NE(nullptr, record);
  EXPECT_EQ(nullptr, record->id);
  EXPECT_EQ(0, record->locked);
  EXPECT_EQ(0u, row->locked_count);
  Drop(&c);
}

/* ---- callbacks ------------------------------------------------------------ */

class CallbackRuns : public AccessRuns {
 protected:
  /* Callbacks on a shown field of each shape, and on an operation. */
  void Billing() {
    ModDef * m = NewMod("billing");
    const struct {
      const char * name, * field, * perm;
      int flags;
    } fields[] = {{"rating", "rating", "Paid rating", GDEFCORE_CALLBACK_LOCKED},
        {"tags", "tags", "Paid tags", GDEFCORE_CALLBACK_LOCKED},
        {"motto", "motto", "Paid motto", 0},
        {"author", "author", "Paid author", 0}};
    std::vector<std::string> lines;
    for (const auto & f : fields) {
      m->Perm(f.perm, "read", GDEFCORE_ACCESS_ANY, kPost, f.field);
      m->Callback(f.name, GDEFCORE_CALLBACK_FIELD, f.perm, kPost, f.field,
          PaidCallback, &paid_, GDEFCORE_CALLBACK_CACHE_TOKEN, f.flags);
      lines.push_back(std::string("Module billing decides ") + f.perm +
                      " per entity with its callback " + f.name +
                      " (field scope, high risk): its breadth cannot be "
                      "judged.");
    }
    m->Perm("Paid edit", "update", GDEFCORE_ACCESS_ANY, kPost);
    m->Callback("edit", GDEFCORE_CALLBACK_OPERATION, "Paid edit", kPost, "",
        PaidCallback, &paid_);
    lines.push_back("Module billing decides Paid edit per entity with its "
                    "callback edit (operation scope, high risk): its breadth "
                    "cannot be judged.");
    ASSERT_EQ(GDEFCORE_OK, Install(m));
    ASSERT_EQ(GDEFCORE_OK, Enable("billing", lines)) << last_error_;
    for (size_t i = 0; i < posts_.size(); i += 2) {
      paid_.insert(posts_[i]);
    }
    paid_.insert(posts_[1]);
  }
};

TEST_P(CallbackRuns, CallbacksDecideCellsListsAndActions) {
  Grant("reader", "Tags");
  Billing();
  BuildCopies();
  Compare({"read", "update"});
  EXPECT_GT(seen_["field rating"], 0u);
  EXPECT_GT(unseen_["field rating"], 0u);
  EXPECT_GT(seen_["reference list"], 0u);
  NoCopies();
  Compare({});
  /* A refused value is empty, and locked where the field asked for it; a
   * refused list is gone and its row stays. */
  V v;
  v.filters.clear();
  v.fields = {"title", "rating", "tags.label"};
  Ran got = Run(v, As(other_));
  EXPECT_TRUE(Holds(got.rows, "4: 0=p3 1=LOCKED locked:tags"))
      << ::testing::PrintToString(got.rows);
  EXPECT_TRUE(Holds(got.rows, "1: 0=p0 1=5"));
  /* A callback's yes is within the acting principal's ceiling only. */
  got = Run(v, As(author_, agent_));
  for (const std::string & row : got.rows) {
    EXPECT_EQ(std::string::npos, row.find(" 1=5")) << row;
    EXPECT_EQ(std::string::npos, row.find(" tags.")) << row;
  }
}

TEST_P(CallbackRuns, AListIsNotChosenByAGovernedField) {
  V v;
  v.filters.clear();
  v.fields = {"username", "<site.post:author>.title"};
  v.base = "core.account";
  V filtered;
  filtered.filters.clear();
  filtered.fields = {"title"};
  filtered.Filter("(= field.rating 5)");
  EXPECT_EQ("", Why(v));
  EXPECT_EQ(GDEFCORE_OK, Run(v, As(author_)).prepared);
  EXPECT_EQ(GDEFCORE_OK, Run(filtered, As(author_)).prepared);
  Billing(); /* enabling it is not refused */
  EXPECT_NE(std::string::npos, Why(v).find("`author`")) << Why(v);
  Ran got = Run(v, As(author_));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, got.prepared);
  EXPECT_NE(std::string::npos, got.why.find("`author` of `site.post` is "
                                            "governed"))
      << got.why;
  got = Run(filtered, As(author_));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, got.prepared);
  EXPECT_NE(std::string::npos,
      got.why.find("decided by an access callback"))
      << got.why;
}

/* A callback on a group governs the reference inside it too. */
TEST_P(CallbackRuns, AListIsNotChosenByAFieldOfAGovernedGroup) {
  V v;
  v.filters.clear();
  v.base = "site.tag";
  v.fields = {"label", "<site.post:lines.product>.title"};
  EXPECT_EQ("", Why(v));
  EXPECT_EQ(GDEFCORE_OK, Run(v, As(author_)).prepared);
  ModDef * m = NewMod("billing");
  m->Perm("Paid lines", "read", GDEFCORE_ACCESS_ANY, kPost, "lines");
  m->Callback("lines", GDEFCORE_CALLBACK_FIELD, "Paid lines", kPost, "lines",
      PaidCallback, &paid_);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK,
      Enable("billing",
          {"Module billing decides Paid lines per entity with its callback "
           "lines (field scope, high risk): its breadth cannot be judged."}))
      << last_error_;
  EXPECT_NE(std::string::npos, Why(v).find("is governed")) << Why(v);
  Ran got = Run(v, As(author_));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, got.prepared);
  EXPECT_NE(std::string::npos, got.why.find("is governed")) << got.why;
}

TEST_P(CallbackRuns, TheConfirmationNamesAGovernedFieldReadUnchecked) {
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_declare(catalog_));
  vdfx::StoreViewTemplates(catalog_);
  Billing();
  V v;
  v.name = "open";
  v.filters.clear();
  v.fields = {"title", "rating"};
  v.unchecked = true;
  vdfx::Built built(v);
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &built.def));
  Apply(cs, "core.viewdef\nView `open`: access checks are off for the whole "
            "view. Governed fields it reads without asking their callback: "
            "`rating`.");
}

TEST_P(CallbackRuns, ACreatorIsNotFoundByAGovernedPrincipal) {
  V v;
  v.filters.clear();
  v.fields = {"title", "@creator.username"};
  EXPECT_EQ(GDEFCORE_OK, Run(v, As(author_)).prepared);
  ModDef * m = NewMod("billing");
  m->Perm("Paid principal", "read", GDEFCORE_ACCESS_ANY, "core.account",
      "principal");
  m->Callback("principal", GDEFCORE_CALLBACK_FIELD, "Paid principal",
      "core.account", "principal", PaidCallback, &paid_);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK,
      Enable("billing",
          {"Module billing decides Paid principal per entity with its "
           "callback principal (field scope, high risk): its breadth cannot "
           "be judged."}))
      << last_error_;
  Ran got = Run(v, As(author_));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, got.prepared);
  EXPECT_NE(std::string::npos,
      got.why.find("the creator's account cannot be found by it"))
      << got.why;
}

/* An enable is not refused for a stored view, so its confirmation names the
 * views whose runs it will stop. */
TEST_P(CallbackRuns, AnEnableNamesTheStoredViewsItWouldStop) {
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_declare(catalog_));
  vdfx::StoreViewTemplates(catalog_);
  V v;
  v.name = "bylines";
  v.base = "core.account";
  v.filters.clear();
  v.fields = {"username", "<site.post:author>.title"};
  vdfx::Built built(v);
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &built.def));
  Apply(cs, "core.viewdef");
  ModDef * m = NewMod("billing");
  m->Perm("Paid author", "read", GDEFCORE_ACCESS_ANY, kPost, "author");
  m->Callback("author", GDEFCORE_CALLBACK_FIELD, "Paid author", kPost,
      "author", PaidCallback, &paid_);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  const std::string governed =
      "Module billing decides Paid author per entity with its callback "
      "author (field scope, high risk): its breadth cannot be judged.";
  EXPECT_NE(GDEFCORE_OK, Enable("billing", {governed}));
  /* The view's line comes last, which is where it sorts too. */
  EXPECT_EQ(GDEFCORE_OK,
      Enable("billing",
          {governed,
              "View `bylines`: with this enabled, a run of it is refused: "
              "Path `<site.post:author>.title`: `author` of `site.post` is "
              "governed, and records cannot be listed by it."}))
      << last_error_;
  EXPECT_EQ(GDEFCORE_ERR_INVALID, Run(v, As(author_)).prepared);
}

/* A save measures the columns a run builds: a governed field's tests and ids,
 * and a callback's beside each action. */
TEST_P(CallbackRuns, AViewIsMeasuredAsARunIsBuilt) {
  Billing();
  V v;
  v.filters.clear();
  v.fields = {"title", "rating", "tags.label", "author.username"};
  vdfx::Built built(v);
  static const char * const actions[] = {"read", "update"};
  VdRequest q;
  memset(&q, 0, sizeof q);
  static const GDEFSTOR_QueryLanguage en = {"en", 2};
  q.languages = &en;
  q.language_count = 1;
  q.actions = actions;
  q.action_count = 2;
  q.request = Req(author_, "");
  VdQuery * run = NULL;
  char why[400] = "";
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_viewdef_prepare(catalog_, &built.def, &q, &run, why,
          sizeof why))
      << why;
  GDEFCORE_ViewDef_Resolved * resolved = Resolve(v);
  char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK, gdefcore_id_generate(principal));
  q.request = NULL;
  q.principal = principal;
  q.principal_len = GDEFCORE_PUBLIC_ID_LEN;
  q.measure = 1;
  VdQuery * measured = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_viewdef_lower(catalog_, resolved, &q, &measured));
  EXPECT_EQ(run->query.column_count, measured->query.column_count);
  EXPECT_EQ(run->guard_count, measured->guard_count);
  gdefcore_viewdef_query_free(measured);
  gdefcore_viewdef_query_free(run);
  gdefcore_viewdef_resolved_destroy(resolved);
}

TEST_P(CallbackRuns, ACallbackStillDecidesUnderAnUnpublishedRule) {
  const char * to[] = {posts_[4].data(), posts_[5].data()};
  const size_t lens[] = {posts_[4].size(), posts_[5].size()};
  GDEFCORE_Value value = {sizeof(GDEFCORE_Value), "related", 7, to, lens, 2};
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, posts_[0].data(),
                             posts_[0].size(), "en", 2, &value, 1));
  Apply(cs, NULL);
  Billing();
  paid_.clear();
  paid_.insert(posts_[4]);
  V v;
  v.fields = {"title", "related.rating", "related.title"};
  v.Unpublished("related");
  const Ran got = Run(v, As(other_));
  size_t seen = 0;
  for (const std::string & row : got.rows) {
    const bool p4 = row.find("p4") != std::string::npos;
    if (row.find("related.") == std::string::npos ||
        (!p4 && row.find("p5") == std::string::npos)) {
      continue;
    }
    EXPECT_EQ(p4, row.find("1=3") != std::string::npos) << row;
    seen += 1;
  }
  EXPECT_EQ(2u, seen) << ::testing::PrintToString(got.rows) << got.why;
}

TEST_P(CallbackRuns, ACallbackIsNotAskedWhereChecksAreOff) {
  Billing();
  V v;
  v.filters.clear();
  v.fields = {"title", "rating"};
  Ran got = Run(v, As(other_));
  EXPECT_TRUE(Holds(got.rows, "4: 0=p3 1=LOCKED"))
      << ::testing::PrintToString(got.rows);
  v.Unchecked("rating");
  got = Run(v, As(other_));
  EXPECT_TRUE(Holds(got.rows, "4: 0=p3 1=5"))
      << ::testing::PrintToString(got.rows);
  /* Filtering on a governed field stays refused. */
  v.Filter("(= field.rating 5)");
  EXPECT_EQ(GDEFCORE_ERR_INVALID, Run(v, As(other_)).prepared);
}

/* ---- the counts ----------------------------------------------------------- */

/* One data statement, and as many statements for 200 rows as for 10. */
class CountedRuns : public AccessRuns {
 protected:
  std::string dir_;

  int Backend() override {
    return kSqlite;
  }

  void SetUp() override {
    Defs().clear();
    std::random_device entropy;
    std::filesystem::path base = std::filesystem::temp_directory_path();
    for (int i = 0; i < 100 && dir_.empty(); i++) {
      std::filesystem::path p =
          base / ("gdefcore-viewaccess-" + std::to_string(entropy()));
      std::error_code ec;
      if (std::filesystem::create_directory(p, ec) && !ec) {
        dir_ = p.string();
      }
    }
    GDEFSSQLITE_ModelOptions o;
    gdefssqlite_model_options_default(&o);
    o.synchronous = GDEFSSQLITE_SYNC_OFF;
    o.on_statement = OnStatement;
    o.on_statement_ctx = &logged_;
    ASSERT_EQ(GDEFSSQLITE_OK, gdefssqlite_model_store_create(dir_.c_str(), &o,
                                  NULL, NULL, &store_));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_catalog_open(store_,
                               (const uint8_t *)kTenant, 1, NULL, NULL,
                               &catalog_));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_host_open(store_, NULL, &host_));
    gdefcore_catalog_bind_host(catalog_, host_);
    DefineTypes();
    Keys();
    Data();
  }

  void TearDown() override {
    AccessRuns::TearDown();
    std::error_code ec;
    std::filesystem::remove_all(dir_, ec);
  }

  void Data() override {
    Permissions();
    Modules();
    author_ = Principal("member");
    other_ = Principal("reader");
    agent_ = Principal("narrow");
    Account("ann", author_);
    for (int i = 0; i < 200; i++) {
      posts_.push_back(Make("site.post", author_,
          {{"title", {"p"}}, {"author", {accounts_[0]}}, {"rating", {"5"}}}));
    }
  }
};

TEST_F(CountedRuns, TenRowsAndTwoHundredCostTheSame) {
  ModDef * m = NewMod("billing");
  m->Perm("Paid rating", "read", GDEFCORE_ACCESS_ANY, kPost, "rating");
  m->Callback("rating", GDEFCORE_CALLBACK_FIELD, "Paid rating", kPost,
      "rating", PaidCallback, &paid_);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK,
      Enable("billing",
          {"Module billing decides Paid rating per entity with its callback "
           "rating (field scope, high risk): its breadth cannot be judged."}))
      << last_error_;
  paid_.insert(posts_[0]);
  V v;
  v.filters.clear();
  v.fields = {"title", "rating", "author.username"};
  Ask ask = As(other_);
  ask.actions = std::vector<std::string>(8, "update");
  ask.actions[0] = "read";
  size_t counts[2] = {0, 0};
  const uint64_t pages[2] = {10, 200};
  for (int round = 0; round < 2; round++) {
    for (int i = 0; i < 2; i++) {
      v.page = pages[i];
      logged_.clear();
      Ran got = Run(v, ask);
      ASSERT_EQ(GDEFCORE_OK, got.fetched);
      ASSERT_EQ(pages[i], got.rows.size());
      counts[i] = logged_.size();
      size_t data = 0;
      for (const std::string & s : logged_) {
        data += s.compare(0, 4, "WITH") == 0;
      }
      EXPECT_EQ(1u, data);
    }
  }
  EXPECT_EQ(counts[0], counts[1]);
  EXPECT_GT(counts[0], 0u);
}

/* What is held of a batch's versions for callback answers is read again by
 * the next run in the same request. */
TEST_F(CountedRuns, TheNextRunReadsTheVersionsAgain) {
  ModDef * m = NewMod("billing");
  m->Perm("Paid rating", "read", GDEFCORE_ACCESS_ANY, kPost, "rating");
  m->Callback("rating", GDEFCORE_CALLBACK_FIELD, "Paid rating", kPost,
      "rating", PaidCallback, &paid_);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK,
      Enable("billing",
          {"Module billing decides Paid rating per entity with its callback "
           "rating (field scope, high risk): its breadth cannot be judged."}))
      << last_error_;
  V v;
  v.filters.clear();
  v.fields = {"title", "rating"};
  vdfx::Built built(v);
  VdRequest q;
  memset(&q, 0, sizeof q);
  static const GDEFSTOR_QueryLanguage en = {"en", 2};
  q.languages = &en;
  q.language_count = 1;
  q.request = Req(other_, "");
  VdQuery * query = NULL;
  char why[400] = "";
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_viewdef_prepare(catalog_, &built.def, &q, &query, why,
          sizeof why))
      << why;
  size_t versions[2] = {0, 0};
  for (int i = 0; i < 2; i++) {
    GDEFSTOR_NestedResult * r = NULL;
    VdRows * rows = NULL;
    ASSERT_EQ(GDEFSTOR_OK,
        gdefstor_nested_query(store_, kTenant, 1, &query->query, &r));
    logged_.clear();
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_viewdef_fetched(catalog_, query, r, &rows));
    for (const std::string & s : logged_) {
      versions[i] += s.find("dss_seq") != std::string::npos;
    }
    gdefcore_viewdef_rows_free(catalog_, rows);
  }
  gdefcore_viewdef_query_free(query);
  EXPECT_GT(versions[0], 0u) << ::testing::PrintToString(logged_);
  EXPECT_EQ(versions[0], versions[1]) << ::testing::PrintToString(logged_);
}

INSTANTIATE_TEST_SUITE_P(Stores, AccessRuns,
    ::testing::ValuesIn(Backends()));
INSTANTIATE_TEST_SUITE_P(Stores, CallbackRuns,
    ::testing::ValuesIn(Backends()));
INSTANTIATE_TEST_SUITE_P(Stores, CarriedRuns,
    ::testing::ValuesIn(Backends()));

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
