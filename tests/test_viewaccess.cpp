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
 * The access rules of a view (src/access/access_view.h) and a plan over many
 * types (src/condition/condition_view.h). Each predicate is run as the
 * filter of an entity query and compared with what the one-record decisions
 * of access.h answer.
 */

#include "grants_fixture.h"

#include "../src/access/access_view.h"
#include "../src/condition/condition_view.h"

#include <set>

/* The library's default allocator is the C library's. Under glibc the program
 * may stand in front of it, and so fail the Nth of the allocations that no
 * catalog allocator sees. Not under a sanitizer, which stands there itself. */
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__) && \
    !defined(__SANITIZE_THREAD__)
#define GDEFCORE_TEST_FAIL_DEFAULT 1
static long g_default_fail_at = 0; /* 0: none */
static long g_default_seen = 0;

static bool DefaultFails() {
  return g_default_fail_at > 0 && ++g_default_seen == g_default_fail_at;
}

extern "C" {
void * __libc_malloc(size_t n);
void * __libc_calloc(size_t count, size_t n);
void * __libc_realloc(void * p, size_t n);
void * malloc(size_t n) noexcept {
  return DefaultFails() ? NULL : __libc_malloc(n);
}
void * calloc(size_t count, size_t n) noexcept {
  return DefaultFails() ? NULL : __libc_calloc(count, n);
}
void * realloc(void * p, size_t n) noexcept {
  return DefaultFails() ? NULL : __libc_realloc(p, n);
}
}
#endif

namespace {

using namespace gfx;

const char kPage[] = "site.page";

/* Grants the ids in the set it is given. */
extern "C" GDEFCORE_Result SetCallback(GDEFCORE_Callback_Call *,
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

class ViewAccess : public GrantsFixture {
 protected:
  std::vector<std::string> posts_, pages_;
  std::string author_, grouped_, wide_, narrow_;
  std::set<std::string> paid_;
  GDEFCORE_Plan * plan_ = NULL;
  GDEFCORE_View_Access * access_ = NULL;
  GDEFCORE_Request * request_ = NULL;

  void SetUp() override {
    GrantsFixture::SetUp();
    DefinePost();
    GDEFCORE_Field page[2] = {Field("title"), Field("kind")};
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog_, kPage, strlen(kPage),
                               GDEFCORE_TYPE_CONTENT, page, 2));
    Declare(Perm("Read all", "read", GDEFCORE_ACCESS_ANY));
    Declare(Perm("Read own", "read", GDEFCORE_ACCESS_OWN));
    Declare(Perm("Read a", "read", 0, kPost, NULL, "(= field.group \"a\")"));
    Declare(Perm("Read pages", "read", 0, kPage, NULL,
        "(= field.kind \"open\")"));
    Declare(Perm("Edit own", "update", GDEFCORE_ACCESS_OWN));
    Declare(Perm("Rank own", "read", GDEFCORE_ACCESS_OWN, kPost, "rank"));
    Declare(Perm("Title a", "read", 0, kPost, "title",
        "(= field.group \"a\")"));
    for (const char * r : {"author", "grouped", "wide", "narrow"}) {
      Role(r);
    }
    const char * const grants[][2] = {{"author", "Read own"},
        {"author", "Edit own"}, {"author", "Rank own"},
        {"grouped", "Read a"}, {"grouped", "Read pages"},
        {"wide", "Read all"}, {"wide", "Edit own"}, {"wide", "Title a"},
        {"narrow", "Read a"}};
    for (const auto & g : grants) {
      SCOPED_TRACE(std::string(g[0]) + " " + g[1]);
      Grant(g[0], g[1]);
    }
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_grant(catalog_, "anonymous", 9, "Read pages", 10,
            GDEFCORE_ACCESS_CONFIRM_ANONYMOUS,
            strlen(GDEFCORE_ACCESS_CONFIRM_ANONYMOUS)));
    author_ = Principal("author");
    grouped_ = Principal("grouped");
    wide_ = Principal("wide");
    narrow_ = Principal("narrow");
    posts_.push_back(Save(author_, "one", "a"));
    posts_.push_back(Save(author_, "two", "b"));
    posts_.push_back(Save(narrow_, "three", "a"));
    posts_.push_back(Save(narrow_, "four", "b"));
    pages_.push_back(Page("p1", "open"));
    pages_.push_back(Page("p2", "shut"));
  }

  void TearDown() override {
    Drop();
    GrantsFixture::TearDown();
  }

  std::string Page(const char * title, const char * kind) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Value values[2];
    const char * texts[2] = {title, kind};
    size_t lens[2] = {strlen(title), strlen(kind)};
    const char * names[2] = {"title", "kind"};
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, kPage, strlen(kPage), id, NULL));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    for (int i = 0; i < 2; i++) {
      memset(&values[i], 0, sizeof values[i]);
      values[i].size = sizeof values[i];
      values[i].field = names[i];
      values[i].field_len = strlen(names[i]);
      values[i].texts = &texts[i];
      values[i].text_lens = &lens[i];
      values[i].count = 1;
    }
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_save(cs, id, strlen(id), "en", 2, values, 2));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
    return id;
  }

  void Drop() {
    gdefcore_view_access_free(access_);
    gdefcore_plan_free(plan_);
    access_ = NULL;
    plan_ = NULL;
  }

  /* The access object of a request of @p who, over a plan of posts. */
  void Make(const std::string & who = std::string(),
      const std::string & acting = std::string(),
      const GDEFCORE_Changeset * projection = NULL) {
    Drop();
    request_ = Req(who, acting);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_plan_create(catalog_, kPost, strlen(kPost),
                               who.empty() ? NULL : who.data(), who.size(),
                               gdefcore_request_time(request_), &plan_));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_view_access_create(catalog_, request_,
                               projection, plan_, &access_));
  }

  const GDEFSTOR_QueryNode * Rows(const char * type) {
    const GDEFSTOR_QueryNode * out = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_view_access_rows(access_, type, strlen(type), &out));
    return out;
  }

  GDEFCORE_View_Field State(const char * type, const char * path) {
    GDEFCORE_View_Field f;
    memset(&f, 0, sizeof f);
    EXPECT_EQ(GDEFCORE_OK, gdefcore_view_access_field(access_, type,
                               strlen(type), path, strlen(path), &f));
    return f;
  }

  GDEFCORE_View_Action Action(const char * type, const char * action) {
    GDEFCORE_View_Action a;
    memset(&a, 0, sizeof a);
    EXPECT_EQ(GDEFCORE_OK, gdefcore_view_access_action(access_, type,
                               strlen(type), action, strlen(action), &a));
    return a;
  }

  std::set<std::string> Matching(const char * type,
      const GDEFSTOR_QueryNode * where) {
    std::set<std::string> out;
    GDEFSTOR_Query q;
    char ** ids = NULL;
    size_t n = 0;
    uint64_t total = 0;
    memset(&q, 0, sizeof q);
    q.size = sizeof q;
    q.where = where;
    EXPECT_TRUE(where != NULL);
    EXPECT_EQ(GDEFCORE_OK, gdefcore_entity_query_current(catalog_, type,
                               strlen(type), &q, &ids, &n, &total));
    for (size_t i = 0; i < n; i++) {
      out.insert(ids[i]);
    }
    gdefcore_ids_free(catalog_, ids, n);
    return out;
  }

  std::set<std::string> Can(const std::string & who, const std::string & acting,
      const char * type, const std::vector<std::string> & ids,
      const char * action) {
    std::set<std::string> out;
    for (const std::string & id : ids) {
      int allowed = 0;
      EXPECT_EQ(GDEFCORE_OK, gdefcore_access_can(catalog_, Req(who, acting),
                                 action, strlen(action), type, strlen(type),
                                 id.c_str(), &allowed));
      if (allowed) {
        out.insert(id);
      }
    }
    return out;
  }

  /* The posts whose @p field a read of @p who gives a value. */
  std::set<std::string> Reads(const std::string & who,
      const std::string & acting, const char * field) {
    std::set<std::string> out;
    for (const std::string & id : posts_) {
      char ** texts = NULL;
      size_t * lens = NULL;
      size_t n = 0;
      GDEFCORE_Result rc = gdefcore_access_read(catalog_, Req(who, acting),
          id.data(), id.size(), "en", 2, field, strlen(field), &texts, &lens,
          &n, NULL, NULL);
      if (rc == GDEFCORE_OK && n > 0) {
        out.insert(id);
      }
      gdefcore_values_free(catalog_, texts, lens, n);
    }
    return out;
  }
};

TEST_F(ViewAccess, RowsAndActionsAreTheOneRecordDecisionsOverTwoTypes) {
  struct {
    std::string who, acting;
  } cases[] = {{"", ""}, {author_, ""}, {grouped_, ""}, {wide_, ""},
      {narrow_, ""}, {wide_, narrow_}, {narrow_, wide_}, {wide_, author_},
      {Admin(), ""}};
  size_t seen = 0;
  size_t hidden = 0;
  for (const auto & c : cases) {
    SCOPED_TRACE(c.who + " acting " + c.acting);
    Make(c.who, c.acting);
    const GDEFSTOR_QueryNode * post = Rows(kPost);
    const GDEFSTOR_QueryNode * page = Rows(kPage);
    EXPECT_EQ(post, Rows(kPost));
    EXPECT_EQ(page, Rows(kPage));
    for (int pass = 0; pass < 2; pass++) {
      const char * type = pass == 0 ? kPost : kPage;
      const std::vector<std::string> & ids = pass == 0 ? posts_ : pages_;
      std::set<std::string> may = Can(c.who, c.acting, type, ids, "read");
      EXPECT_EQ(may, Matching(type, pass == 0 ? post : page)) << type;
      EXPECT_EQ(may, Matching(type, Action(type, "read").held)) << type;
      EXPECT_EQ(Can(c.who, c.acting, type, ids, "update"),
          Matching(type, Action(type, "update").held))
          << type;
      EXPECT_TRUE(Matching(type, Action(type, "vanish").held).empty());
      seen += may.size();
      hidden += ids.size() - may.size();
    }
    /* The plan is left over the type it had. */
    size_t len = 0;
    EXPECT_STREQ(kPost, gdefcore_plan_target(plan_, &len));
  }
  EXPECT_GT(seen, 0u);
  EXPECT_GT(hidden, 0u);
}

TEST_F(ViewAccess, AFieldIsAllNoneOrWhenAsAReadShowsIt) {
  Make(wide_);
  EXPECT_EQ(GDEFCORE_VIEW_FIELD_ALL, State(kPost, "group").state);
  EXPECT_EQ(NULL, State(kPost, "group").when);
  GDEFCORE_View_Field rank = State(kPost, "rank");
  EXPECT_EQ(GDEFCORE_VIEW_FIELD_NONE, rank.state);
  ASSERT_NE((const GDEFSTOR_QueryNode *)NULL, rank.when);
  EXPECT_EQ(GDEFSTOR_QUERY_FALSE, rank.when->op);
  EXPECT_TRUE(rank.never);
  GDEFCORE_View_Field title = State(kPost, "title");
  EXPECT_EQ(GDEFCORE_VIEW_FIELD_WHEN, title.state);
  EXPECT_FALSE(title.never);
  EXPECT_EQ(title.when, State(kPost, "title").when);
  EXPECT_EQ(Reads(wide_, "", "title"), Matching(kPost, title.when));
  EXPECT_EQ(2u, Matching(kPost, title.when).size());

  /* `own`: the author's posts, and nobody's for a ceiling without it. */
  Make(author_);
  EXPECT_EQ(Reads(author_, "", "rank").size(), 0u); /* none stored */
  EXPECT_EQ(GDEFCORE_VIEW_FIELD_WHEN, State(kPost, "rank").state);
  EXPECT_EQ(std::set<std::string>({posts_[0], posts_[1]}),
      Matching(kPost, State(kPost, "rank").when));
  Make("");
  EXPECT_EQ(GDEFCORE_VIEW_FIELD_NONE, State(kPost, "rank").state);
  Make(author_, narrow_);
  EXPECT_EQ(GDEFCORE_VIEW_FIELD_NONE, State(kPost, "rank").state);

  int never = -1;
  Make(wide_);
  EXPECT_EQ(GDEFCORE_OK, gdefcore_view_access_unreadable(access_, kPost,
                             strlen(kPost), "rank.part", 9, &never));
  EXPECT_EQ(1, never); /* a group no row may read hides what is in it */
  EXPECT_EQ(GDEFCORE_OK, gdefcore_view_access_unreadable(access_, kPost,
                             strlen(kPost), "title", 5, &never));
  EXPECT_EQ(0, never);
}

TEST_F(ViewAccess, AGovernedFieldHasTwoTestsAndIsAsked) {
  ModDef * m = NewMod("billing");
  m->Perm("Paid rank", "read", GDEFCORE_ACCESS_ANY, kPost, "rank");
  m->Perm("Paid edit", "update", GDEFCORE_ACCESS_ANY, kPost);
  m->Callback("rank", GDEFCORE_CALLBACK_FIELD, "Paid rank", kPost, "rank",
      SetCallback, &paid_, GDEFCORE_CALLBACK_CACHE_TOKEN,
      GDEFCORE_CALLBACK_LOCKED);
  m->Callback("edit", GDEFCORE_CALLBACK_OPERATION, "Paid edit", kPost, "",
      SetCallback, &paid_);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK,
      Enable("billing",
          {"Module billing decides Paid rank per entity with its callback "
           "rank (field scope, high risk): its breadth cannot be judged.",
              "Module billing decides Paid edit per entity with its callback "
              "edit (operation scope, high risk): its breadth cannot be "
              "judged."}))
      << last_error_;
  paid_.insert(posts_[1]);

  Make(author_);
  GDEFCORE_View_Field rank = State(kPost, "rank");
  ASSERT_EQ(GDEFCORE_VIEW_FIELD_GOVERNED, rank.state);
  EXPECT_EQ(NULL, rank.when);
  EXPECT_TRUE(rank.callback);
  EXPECT_TRUE(rank.locks);
  EXPECT_FALSE(rank.never);
  EXPECT_EQ(std::set<std::string>({posts_[0], posts_[1]}),
      Matching(kPost, rank.held));
  EXPECT_EQ(posts_.size(), Matching(kPost, rank.ceiling).size());
  EXPECT_TRUE(gdefcore_view_access_ask(access_, kPost, strlen(kPost), "read",
      4, "rank", 4, posts_[1].c_str()));
  EXPECT_FALSE(gdefcore_view_access_ask(access_, kPost, strlen(kPost), "read",
      4, "rank", 4, posts_[2].c_str()));

  GDEFCORE_View_Action edit = Action(kPost, "update");
  EXPECT_TRUE(edit.callback);
  EXPECT_EQ(std::set<std::string>({posts_[0], posts_[1]}),
      Matching(kPost, edit.held));
  EXPECT_TRUE(gdefcore_view_access_ask(access_, kPost, strlen(kPost), "update",
      6, NULL, 0, posts_[1].c_str()));

  /* A ceiling without the field grant: the callback's yes does not count. */
  Make(author_, narrow_);
  rank = State(kPost, "rank");
  EXPECT_TRUE(Matching(kPost, rank.held).empty());
  EXPECT_TRUE(Matching(kPost, rank.ceiling).empty());
  EXPECT_TRUE(rank.never);

  /* A grant whose condition names the governed field is suspended. */
  Make(wide_);
  const GDEFSTOR_QueryNode * node = NULL;
  const char * on_rank = "(= field.rank \"1\")";
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_view_access_condition(access_, kPost, strlen(kPost), on_rank,
          strlen(on_rank), &node));
  EXPECT_EQ(GDEFSTOR_QUERY_FALSE, node->op);
}

TEST_F(ViewAccess, AProjectedTypeIsCompiledAsTheChangesetLeavesIt) {
  GDEFCORE_Changeset * cs = NULL;
  GDEFCORE_Field note[1] = {Field("kind")};
  const char * text = "(= field.kind \"open\")";
  const GDEFSTOR_QueryNode * node = NULL;
  int kind = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_define(cs, "site.note", 9,
                             GDEFCORE_TYPE_CONTENT, note, 1));
  Make(wide_);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_view_access_condition(access_, "site.note",
                             9, text, strlen(text), &node));
  EXPECT_EQ(GDEFSTOR_QUERY_FALSE, node->op); /* no such type yet */
  EXPECT_NE(GDEFCORE_OK,
      gdefcore_plan_type_kind(plan_, "site.note", 9, &kind));
  Make(wide_, "", cs);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_view_access_condition(access_, "site.note",
                             9, text, strlen(text), &node));
  EXPECT_EQ(GDEFSTOR_QUERY_EQ, node->op);
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_plan_type_kind(plan_, "site.note", 9, &kind));
  EXPECT_EQ(GDEFCORE_TYPE_CONTENT, kind);
  Drop();
  gdefcore_changeset_destroy(cs);
}

TEST_F(ViewAccess, TheRequestIsToldWhatTheRulesRead) {
  size_t len = 0;
  Make(wide_);
  Rows(kPost); /* "Read all": nobody is read */
  ASSERT_EQ(GDEFCORE_OK, gdefcore_view_access_finish(access_));
  EXPECT_FALSE(gdefcore_request_principal_dependent(request_));
  Make(author_);
  Rows(kPost); /* `own` */
  ASSERT_EQ(GDEFCORE_OK, gdefcore_view_access_finish(access_));
  EXPECT_TRUE(gdefcore_request_principal_dependent(request_));
  EXPECT_EQ(NULL, gdefcore_request_note(request_, "defiant.condition.failed",
                      24, &len));
  /* A grant on a field the type does not have cannot be decided. */
  Make(wide_);
  const GDEFSTOR_QueryNode * node = NULL;
  const char * text = "(= field.nothing \"a\")";
  ASSERT_EQ(GDEFCORE_OK, gdefcore_view_access_condition(access_, kPost,
                             strlen(kPost), text, strlen(text), &node));
  EXPECT_EQ(GDEFSTOR_QUERY_FALSE, node->op);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_view_access_finish(access_));
  EXPECT_NE((const char *)NULL, gdefcore_request_note(request_,
                                    "defiant.condition.failed", 24, &len));
}

TEST_F(ViewAccess, ARelationAGrantReadsIsNotedAndIsTheReadersOwn) {
  ModDef * m = NewMod("t");
  m->Relation("t.editor", {{"who", GDEFCORE_RELATION_ENTITY, ""},
                              {"group", GDEFCORE_RELATION_TEXT, ""}});
  m->Perm("t.see", "read", GDEFCORE_ACCESS_ANY, kPost);
  const std::string cond = "(related \"t.editor\" (principal field.group))";
  m->Grant("t.see", kPost, cond);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK,
      Enable("t",
          {GrantLine("t", "t.see", "medium", cond) +
              " Its breadth depends on who may add rows to the relation "
              "t.editor: anyone who can add a row widens this grant."}))
      << last_error_;
  std::string editor = Principal();
  const char * row[2] = {editor.c_str(), "b"};
  size_t lens[2] = {editor.size(), 1};
  ASSERT_EQ(GDEFCORE_OK, gdefcore_relation_add(catalog_, "t", 1, "t.editor", 8,
                             row, lens, 2, NULL, 0, NULL));
  Make(editor);
  EXPECT_EQ(std::set<std::string>({posts_[1], posts_[3]}),
      Matching(kPost, Rows(kPost)));
  EXPECT_EQ(Can(editor, "", kPost, posts_, "read"),
      Matching(kPost, Rows(kPost)));
  size_t before = gdefcore_request_dependency_count(request_);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_view_access_finish(access_));
  EXPECT_EQ(before + 1, gdefcore_request_dependency_count(request_));
  EXPECT_TRUE(gdefcore_request_principal_dependent(request_));
}

#ifdef GDEFCORE_TEST_FAIL_DEFAULT
TEST_F(ViewAccess, RunningOutOfMemoryIsNeverToldAsALimit) {
  bool failed_one = true;
  int ooms = 0;
  for (long at = 1; failed_one; at++) {
    Make(wide_);
    const GDEFSTOR_QueryNode * out = NULL;
    g_default_seen = 0;
    g_default_fail_at = at;
    GDEFCORE_Result rc =
        gdefcore_view_access_rows(access_, kPost, strlen(kPost), &out);
    g_default_fail_at = 0;
    failed_one = g_default_seen >= at;
    ooms += rc == GDEFCORE_ERR_OOM;
    ASSERT_TRUE(rc == GDEFCORE_OK || rc == GDEFCORE_ERR_OOM)
        << "allocation " << at << " gave " << (int)rc;
  }
  EXPECT_GT(ooms, 0);
}
#endif

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
