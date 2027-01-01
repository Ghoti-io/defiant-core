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
 * What the tests of a view run share: blog posts with their tags, and cards
 * that hold personal values (test_viewrun.cpp, test_viewexport.cpp).
 */

#ifndef GHOTI_DEFCORE_TEST_VIEWRUN_FIXTURE_H
#define GHOTI_DEFCORE_TEST_VIEWRUN_FIXTURE_H

#include "viewdef_fixture.h"

#include "declare_languages.h"
#include "keystore_rig.h"

#include <ghoti.io/defiant-core/viewrun.h>

namespace vrfx {

using namespace gfx;
using vdfx::V;

typedef std::map<std::string, std::vector<std::string>> Content;

/* What a run gave, as values. */
struct Out {
  GDEFCORE_Result rc = GDEFCORE_OK;
  int refusal = -1, truncated = -1, format = -1;
  std::string text, body, key;
  uint64_t rows = 0, total = 0;
};

struct Ask {
  std::string who;
  std::vector<std::pair<std::string, std::string>> args;
  std::string sort;
  uint64_t page = 0, list_cap = 0, row_budget = 0;
  GDEFCORE_FragmentCache * cache = NULL;
  GDEFCORE_Request * request = NULL; /* else one is made for who */
  std::vector<const char *> actions;
  std::string base; /* the path a page's links are under */
};

class ViewRun : public vdfx::ViewDefFixture,
                public ::testing::WithParamInterface<int> {
 protected:
  std::string reader_, boss_, red_, blue_, p0_, p1_;

  /* The data statements and all the others a store ran, where it says. */
  std::vector<std::string> logged_;

  static void OnSqlite(void * ctx, const GDEFSSQLITE_StatementStats * s) {
    static_cast<std::vector<std::string> *>(ctx)->emplace_back(s->sql,
        s->sql_len);
  }
#ifdef GDEFCORE_TEST_HAVE_PG
  static void OnPostgres(void * ctx, const GDEFSPG_StatementStats * s) {
    static_cast<std::vector<std::string> *>(ctx)->emplace_back(s->sql,
        s->sql_len);
  }
#endif

  void SetUp() override {
    observer_ = OnSqlite;
    observer_ctx_ = &logged_;
    use_sqlite_ = GetParam() == vdfx::kSqlite;
    if (GetParam() == vdfx::kPostgres) {
#ifdef GDEFCORE_TEST_HAVE_PG
      pg_observer_ = OnPostgres;
#endif
      Defs().clear();
      OpenPostgres();
      if (!HasFatalFailure()) {
        DefineTypes();
      }
    } else {
      vdfx::ViewDefFixture::SetUp();
    }
    if (HasFatalFailure()) {
      return;
    }
    Data();
  }

  void DefineTypes() override {
    uint8_t * kit = NULL;
    size_t n = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_render_kit(catalog_, &kit, &n));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_render_install(catalog_, kit, n));
    gdefcore_text_free(catalog_, (char *)kit);
    ASSERT_EQ(GDEFCORE_OK, DeclareLanguages(catalog_, "en fr"));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_declare(catalog_));
    static const char * const tag[] = {"blog.tag"};
    static const size_t tag_len[] = {8};
    static const char * const post[] = {"blog.post"};
    static const size_t post_len[] = {9};
    DefineAccount();
    GDEFCORE_Field label = gfx::Field("label");
    label.translatable = 1;
    Define("blog.tag", {label});
    Define("blog.post",
        {gfx::Field("title"), gfx::Field("hidden"),
            Typed("rank", GDEFSTOR_FIELD_INTEGER),
            Ref("tags", tag, tag_len, 1, 1),
            Ref("related", post, post_len, 1, 1)});
  }

  /* A published record of @p type, by @p maker or by nobody. */
  std::string Make(const char * type, const Content & content,
      const std::string & maker = std::string()) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Tree * tree = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, type, strlen(type), id, NULL));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_,
            maker.empty() ? NULL : maker.data(), maker.size(), &cs));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &tree));
    for (const auto & f : content) {
      for (const std::string & v : f.second) {
        size_t item = 0;
        if (f.first == "tags" || f.first == "related" ||
            f.first == "coauthors") {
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
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_tree_save(cs, id, strlen(id), "en", 2, tree))
        << type;
    gdefcore_tree_free(tree);
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0)) << type;
    gdefcore_changeset_destroy(cs);
    return std::string(id);
  }

  void Data() {
    Declare(Perm("Read blog.tag", "read", GDEFCORE_ACCESS_ANY, "blog.tag"));
    Declare(Perm("Read blog.post", "read", GDEFCORE_ACCESS_ANY, "blog.post"));
    Declare(Perm("Read blog.hidden", "read", GDEFCORE_ACCESS_ANY, "blog.post",
        "hidden"));
    Declare(Perm("See specials", "see.special", GDEFCORE_ACCESS_ANY,
        "blog.post"));
    Role("reader");
    Grant("reader", "Read blog.tag");
    Grant("reader", "Read blog.post");
    Role("boss");
    for (const char * l :
        {"Read blog.tag", "Read blog.post", "Read blog.hidden", "See specials"}) {
      Grant("boss", l);
    }
    reader_ = Principal("reader");
    boss_ = Principal("boss");
    red_ = Make("blog.tag", {{"label", {"red"}}});
    blue_ = Make("blog.tag", {{"label", {"blue"}}});
    p0_ = Make("blog.post",
        {{"title", {"first"}}, {"rank", {"1"}}, {"tags", {red_, blue_}}});
    p1_ = Make("blog.post",
        {{"title", {"second"}}, {"rank", {"2"}}, {"tags", {red_}}});
  }

  /* Two posts and their three tags: five rows of the query. */
  static V Posts() {
    V v;
    v.base = "blog.post";
    v.filters.clear();
    v.fields = {"title", "tags.label"};
    v.lists = {{"tags", 0, {{"label", 0}}, "", 0}};
    v.sorts = {{"title", "By title", {{"title", 0}}}};
    return v;
  }

  void Store(const V & v) {
    vdfx::Built b(v);
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &b.def));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.viewdef", 12));
    gdefcore_changeset_destroy(cs);
  }

  void Template(const char * name, const std::string & body,
      const char * kind) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, "core.template", 13, id, NULL));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    vdfx::StageTemplate(cs, id, name, body, kind);
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_apply(cs, "core.template", 13))
        << name;
    gdefcore_changeset_destroy(cs);
  }

  struct Options {
    GDEFCORE_ViewRun_Options o;
    std::vector<GDEFCORE_ViewRun_Value> values;
  };

  static void Fill(const Ask & a, Options * out) {
    for (const auto & v : a.args) {
      out->values.push_back({sizeof(GDEFCORE_ViewRun_Value), v.first.data(),
          v.first.size(), v.second.data(), v.second.size()});
    }
    memset(&out->o, 0, sizeof out->o);
    out->o.size = sizeof out->o;
    out->o.values = out->values.data();
    out->o.value_count = out->values.size();
    out->o.sort = a.sort.c_str();
    out->o.sort_len = a.sort.size();
    out->o.page = a.page;
    out->o.list_cap = a.list_cap;
    out->o.row_budget = a.row_budget;
    out->o.cache = a.cache;
    out->o.actions = a.actions.data();
    out->o.action_count = a.actions.size();
    out->o.base_path = a.base.data();
    out->o.base_path_len = a.base.size();
  }

  Out Take(GDEFCORE_Result rc, GDEFCORE_ViewRun_Result * r) {
    Out o;
    o.rc = rc;
    o.refusal = r->refusal;
    o.truncated = r->truncated;
    o.format = r->format;
    o.text = r->refusal_text;
    o.body.assign(r->body == NULL ? "" : r->body, r->body_len);
    o.key.assign(r->key == NULL ? "" : r->key, r->key_len);
    o.rows = r->rows;
    o.total = r->total;
    gdefcore_viewrun_result_free(catalog_, r);
    EXPECT_EQ(sizeof *r, r->size);
    EXPECT_EQ(nullptr, r->body);
    return o;
  }

  Out Run(const std::string & name, const Ask & a) {
    Options options;
    Fill(a, &options);
    GDEFCORE_ViewRun_Result r = {};
    r.size = sizeof r;
    GDEFCORE_Request * request =
        a.request != NULL ? a.request : Req(a.who);
    return Take(gdefcore_viewrun(catalog_, request, name.data(), name.size(),
                    &options.o, &r),
        &r);
  }

  Out RunDef(const V & v, const Ask & a) {
    vdfx::Built b(v);
    Options options;
    Fill(a, &options);
    GDEFCORE_ViewRun_Result r = {};
    r.size = sizeof r;
    GDEFCORE_Request * request =
        a.request != NULL ? a.request : Req(a.who);
    return Take(
        gdefcore_viewrun_def(catalog_, request, &b.def, &options.o, &r), &r);
  }

  Ask As(const std::string & who) {
    Ask a;
    a.who = who;
    return a;
  }

  static bool Has(const Out & o, const char * text) {
    return o.body.find(text) != std::string::npos;
  }

  static void IsNotFound(const Out & o) {
    EXPECT_EQ(GDEFCORE_ERR_INVALID, o.rc);
    EXPECT_EQ(GDEFCORE_VIEWRUN_NOT_FOUND, o.refusal);
    EXPECT_EQ("", o.text);
    EXPECT_EQ("", o.body);
    EXPECT_EQ("", o.key);
    EXPECT_EQ(0u, o.rows);
    EXPECT_EQ(0u, o.total);
  }

  static void IsOverBudget(const Out & o, const std::string & text) {
    EXPECT_EQ(GDEFCORE_ERR_LIMIT, o.rc);
    EXPECT_EQ(GDEFCORE_VIEWRUN_OVER_BUDGET, o.refusal);
    EXPECT_EQ(text, o.text);
    EXPECT_EQ("", o.body);
    EXPECT_EQ("", o.key);
    EXPECT_EQ(0u, o.rows);
  }

  static void IsDrawn(const Out & o) {
    EXPECT_EQ(GDEFCORE_OK, o.rc);
    EXPECT_EQ(GDEFCORE_VIEWRUN_REFUSED_NONE, o.refusal);
    EXPECT_EQ(GDEFCORE_VIEWRUN_PAGE, o.format);
    EXPECT_NE("", o.body);
    EXPECT_NE("", o.key);
  }

  GDEFCORE_Result Budget(const std::string & value) {
    GDEFCORE_Changeset * cs = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    GDEFCORE_Result rc = gdefcore_settings_stage(cs,
        GDEFCORE_SETTING_VIEW_ROW_BUDGET,
        strlen(GDEFCORE_SETTING_VIEW_ROW_BUDGET), value.data(), value.size(),
        NULL);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, "core.setting", 12);
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  static void Put(GDEFCORE_FragmentCache * cache, GDEFCORE_Request * request,
      const std::string & key, const std::string & bytes) {
    ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_put(cache, request, key.data(),
                               key.size(), bytes.data(), bytes.size()));
  }
};

/* A person's plaintext, and whose it is. */
struct Said {
  std::string subject, text;
};

struct Line {
  std::string subject, note;
};

/* Cards that hold personal values: on the record, in a list of plain values,
 * in a group, and reached from a pin. `blog.card.secret` is read only with a
 * grant of its own. */
class Personal : public ViewRun {
 protected:
  ksrig::Counts counts_;
  GDEFSTOR_KeyStore * keys_ = NULL;
  GDEFCORE_Subjects * subjects_ = NULL;
  std::string ann_, ann_card_, boss_card_;
  Said ann_secret_, ann_nick_, ann_line_, boss_secret_;

  void SetUp() override {
    ViewRun::SetUp();
    if (HasFatalFailure()) {
      return;
    }
    static const uint8_t root[32] = {9};
    GDEFCORE_Keyring * ring = NULL;
    ASSERT_EQ(GDEFSTOR_OK, ksrig::Open(ksrig::Chosen(), &counts_, &keys_));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_keyring_create(root, sizeof root, NULL, &ring));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_subject_open(keys_, store_, (const uint8_t *)kTenant, 1,
            root, sizeof root, ring, NULL, &subjects_));
    gdefcore_keyring_destroy(ring);
    gdefcore_catalog_bind_subjects(catalog_, subjects_);
    Cards();
  }

  void TearDown() override {
    if (catalog_ != NULL) {
      gdefcore_catalog_bind_subjects(catalog_, NULL);
    }
    gdefcore_subject_destroy(subjects_);
    gdefstor_keystore_destroy(keys_);
    ViewRun::TearDown();
  }

  void DefineTypes() override {
    ViewRun::DefineTypes();
    static const char * const card[] = {"blog.card"};
    static const size_t card_len[] = {9};
    GDEFCORE_Field secret = gfx::Field("secret");
    secret.personal = 1;
    secret.subject = "who";
    secret.subject_len = 3;
    GDEFCORE_Field nick = Typed("nick", GDEFSTOR_FIELD_TEXT, 1);
    nick.personal = 1;
    nick.subject = "who";
    nick.subject_len = 3;
    GDEFCORE_Field note = gfx::Field("note");
    note.personal = 1;
    note.subject = "of";
    note.subject_len = 2;
    static GDEFCORE_Field line[2];
    line[0] = Typed("of", GDEFSTOR_FIELD_REFERENCE);
    line[1] = note;
    GDEFCORE_Field lines = Typed("lines", GDEFSTOR_FIELD_GROUP, 1);
    lines.children = line;
    lines.child_count = 2;
    Define("blog.card", {gfx::Field("title"),
                            Typed("who", GDEFSTOR_FIELD_REFERENCE), secret,
                            nick, lines});
    Define("blog.pin",
        {gfx::Field("title"), Ref("card", card, card_len, 1)});
  }

  void Cards() {
    Declare(Perm("Read blog.card", "read", GDEFCORE_ACCESS_ANY, "blog.card"));
    Declare(Perm("Read blog.pin", "read", GDEFCORE_ACCESS_ANY, "blog.pin"));
    Declare(Perm("Read any secret", "read", GDEFCORE_ACCESS_ANY, "blog.card",
        "secret"));
    Declare(Perm("Read own secret", "read", GDEFCORE_ACCESS_OWN, "blog.card",
        "secret"));
    Role("owner");
    for (const char * l : {"Read blog.card", "Read own secret"}) {
      Grant("owner", l);
    }
    for (const char * l :
        {"Read blog.card", "Read blog.pin", "Read any secret"}) {
      Grant("boss", l);
    }
    Grant("reader", "Read blog.card");
    Grant("reader", "Read blog.pin");
    ann_ = Principal("owner");
    ann_nick_ = Someone("ann-nick-91bc");
    /* One person's value and the record's list of their other names. */
    ann_secret_ = Said{ann_nick_.subject, "ann-secret-7f3a"};
    ann_line_ = Someone("ann-line-55de");
    boss_secret_ = Someone("boss-secret-0c4e");
    ann_card_ = Card("a-card", ann_, ann_secret_, {ann_nick_.text},
        {{ann_line_.subject, ann_line_.text}});
    boss_card_ = Card("b-card", boss_, boss_secret_, {}, {});
  }

  Said Someone(const char * text) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    EXPECT_EQ(GDEFCORE_OK, gdefcore_subject_create(subjects_, id));
    return Said{id, text};
  }

  /* Seal @p plain for @p subject into item @p item of @p tree. */
  void Seal(GDEFCORE_Changeset * cs, GDEFCORE_Tree * tree, size_t item,
      const char * field, size_t field_len, const char * path,
      const std::string & subject, const std::string & plain) {
    char * text = NULL;
    size_t len = 0;
    uint8_t mac[GDEFCORE_SUBJECT_MAC_LEN];
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_subject_seal(subjects_, subject.data(), subject.size(), path,
            strlen(path), plain.data(), plain.size(), &text, &len, mac));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_changeset_note_sealed(cs, subjects_, text, len,
            subject.data(), subject.size(), mac));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_tree_set(tree, item, field, field_len, text, len));
    gdefcore_subject_free(subjects_, text);
  }

  /* A published card by @p maker. */
  std::string Card(const char * title, const std::string & maker,
      const Said & secret, const std::vector<std::string> & nicks,
      const std::vector<Line> & lines) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Tree * tree = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, "blog.card", 9, id, NULL));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, maker.data(),
                               maker.size(), &cs));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_accept_sealed(cs));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &tree));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_tree_set(tree, 0, "title", 5, title, strlen(title)));
    /* `who` is the subject of the record's own values, nicks included. */
    const std::string & who = secret.subject;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_tree_set(tree, 0, "who", 3, who.data(), who.size()));
    Seal(cs, tree, 0, "secret", 6, "secret", who, secret.text);
    for (const std::string & n : nicks) {
      size_t item = 0;
      EXPECT_EQ(GDEFCORE_OK,
          gdefcore_tree_add(tree, 0, "nick", 4, 0, &item));
      Seal(cs, tree, item, NULL, 0, "nick", who, n);
    }
    for (const Line & l : lines) {
      size_t item = 0;
      EXPECT_EQ(GDEFCORE_OK,
          gdefcore_tree_add(tree, 0, "lines", 5, 0, &item));
      EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_set(tree, item, "of", 2,
                                 l.subject.data(), l.subject.size()));
      Seal(cs, tree, item, "note", 4, "lines.note", l.subject, l.note);
    }
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_tree_save(cs, id, strlen(id), "en", 2, tree));
    gdefcore_tree_free(tree);
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0)) << title;
    gdefcore_changeset_destroy(cs);
    return std::string(id);
  }

  static V CardsView() {
    V v;
    v.name = "cards";
    v.base = "blog.card";
    v.filters.clear();
    v.fields = {"title", "secret"};
    v.sorts = {{"title", "By title", {{"title", 0}}}};
    return v;
  }

  /* Who a request decrypted for. */
  static std::set<std::string> Recorded(const GDEFCORE_Request * request) {
    std::set<std::string> out;
    const char * subject = NULL;
    size_t len = 0;
    for (size_t i = 0;
        gdefcore_request_subject_at(request, i, &subject, &len); i++) {
      out.insert(std::string(subject, len));
    }
    return out;
  }

  /* A run of @p v by @p who, and who it decrypted for. */
  Out Seen(const V & v, const std::string & who, std::set<std::string> * got,
      GDEFCORE_FragmentCache * cache = NULL) {
    Ask a = As(who);
    a.cache = cache;
    a.request = Req(who);
    const Out o = RunDef(v, a);
    if (got != NULL) {
      *got = Recorded(a.request);
    }
    return o;
  }

  void Erase(const std::string & subject) {
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_subject_erase(subjects_, subject.data(), subject.size(),
            subject.data(), subject.size()));
  }

  /* No stored ciphertext in a page. */
  static void NoCiphertext(const Out & o) {
    EXPECT_EQ(std::string::npos, o.body.find("s1:")) << o.body;
  }
};

}  // namespace vrfx

#endif
