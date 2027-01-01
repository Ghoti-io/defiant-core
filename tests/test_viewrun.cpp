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
 * A view run through its public call (viewrun.h): by name and by definition,
 * the refusals, the row budgets, the caller's list cap and the fragment cache.
 * Real-source plants are in tools/check-viewrun.sh, and each names the test
 * here that fails.
 */

#include "viewdef_fixture.h"

#include "declare_languages.h"
#include "keystore_rig.h"
#include "size_structs.h"

#include <ghoti.io/defiant-core/viewrun.h>

namespace {

using namespace gfx;
using vdfx::V;

typedef std::map<std::string, std::vector<std::string>> Content;

extern "C" GDEFCORE_Result WhoReads(GDEFCORE_Request *, void *,
    GDEFCORE_Contribution_Value * out) {
  out->kind = GDEFCORE_CONTRIBUTION_TEXT;
  out->text = "someone";
  out->text_len = 7;
  return GDEFCORE_OK;
}

/* A budget that records what it is told and refuses over @ref most rows. */
struct Budgeted {
  uint64_t most = UINT64_MAX;
  const char * text = "";
  GDEFCORE_Result other = GDEFCORE_OK;
  std::vector<std::string> seen;
};

extern "C" GDEFCORE_Result AtBudget(void * user, GDEFCORE_Request *,
    const char * view, size_t view_len, uint64_t rows, char * why,
    size_t why_cap) {
  Budgeted * b = static_cast<Budgeted *>(user);
  b->seen.push_back(std::string(view, view_len) + " " + std::to_string(rows));
  if (b->other != GDEFCORE_OK) {
    return b->other;
  }
  if (rows > b->most || b->most == 0) {
    snprintf(why, why_cap, "%s", b->text);
    return GDEFCORE_ERR_LIMIT;
  }
  return GDEFCORE_OK;
}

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
};

const char kOverBudget[] =
    "The view returns more rows than the site allows in one run.";

class ViewRun : public vdfx::ViewDefFixture,
                public ::testing::WithParamInterface<int> {
 protected:
  std::string reader_, boss_, red_, blue_, p0_, p1_;

  void SetUp() override {
    use_sqlite_ = GetParam() != 0;
    vdfx::ViewDefFixture::SetUp();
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
    Define("blog.tag", {gfx::Field("label")});
    Define("blog.post",
        {gfx::Field("title"), gfx::Field("hidden"),
            Typed("rank", GDEFSTOR_FIELD_INTEGER),
            Ref("tags", tag, tag_len, 1, 1),
            Ref("related", post, post_len, 1, 1)});
  }

  /* A published record of @p type. */
  std::string Make(const char * type, const Content & content) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Tree * tree = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, type, strlen(type), id, NULL));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &tree));
    for (const auto & f : content) {
      for (const std::string & v : f.second) {
        size_t item = 0;
        if (f.first == "tags" || f.first == "related") {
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

TEST_P(ViewRun, ARunByNameAndByDefinitionDrawTheSamePage) {
  Store(Posts());
  const Out by_name = Run("posts", As(reader_));
  IsDrawn(by_name);
  EXPECT_EQ(2u, by_name.rows);
  EXPECT_EQ(2u, by_name.total);
  EXPECT_EQ(0, by_name.truncated);
  EXPECT_TRUE(Has(by_name, "first") && Has(by_name, "second") &&
              Has(by_name, "blue"))
      << by_name.body;
  const Out by_def = RunDef(Posts(), As(reader_));
  IsDrawn(by_def);
  EXPECT_EQ(by_name.body, by_def.body);
  EXPECT_EQ(by_name.key, by_def.key);
  /* Options may be left out. */
  GDEFCORE_ViewRun_Result r = {};
  r.size = sizeof r;
  GDEFCORE_Request * request = Req(reader_);
  const Out bare = Take(
      gdefcore_viewrun(catalog_, request, "posts", 5, NULL, &r), &r);
  EXPECT_EQ(by_name.body, bare.body);
  /* A page past the end keeps the total. */
  V paged = Posts();
  paged.page = 1;
  Ask far = As(reader_);
  far.page = 9;
  const Out past = RunDef(paged, far);
  IsDrawn(past);
  EXPECT_EQ(0u, past.rows);
  EXPECT_EQ(2u, past.total);
  /* A wrong call is not a refusal. */
  r.size = sizeof r - 1;
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_viewrun(catalog_, request, "posts", 5, NULL, &r));
  r.size = sizeof r;
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_viewrun(catalog_, NULL, "posts", 5, NULL, &r));
  EXPECT_EQ(GDEFCORE_VIEWRUN_REFUSED_NONE, r.refusal);
}

TEST_P(ViewRun, AnUnpublishedViewIsNotServed) {
  Store(Posts());
  IsDrawn(Run("posts", As(reader_)));
  char ** ids = NULL;
  size_t count = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_ids(catalog_, "core.viewdef", 12, &ids, &count));
  ASSERT_EQ(1u, count);
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_unpublish(cs, ids[0], strlen(ids[0])));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.viewdef", 12));
  gdefcore_changeset_destroy(cs);
  gdefcore_ids_free(catalog_, ids, count);
  IsNotFound(Run("posts", As(reader_)));
  /* CONTROL: it is stored still, for the editor. */
  GDEFCORE_ViewDef * def = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_get(catalog_, "posts", 5, &def));
  gdefcore_viewdef_def_free(def);
}

TEST_P(ViewRun, EveryNotFoundIsTheSameAnswer) {
  Template("apane", "x", "core.pane");
  Store(Posts());
  {
    SCOPED_TRACE("no such view");
    IsDrawn(Run("posts", As(reader_)));
    IsNotFound(Run("postz", As(reader_)));
    IsNotFound(Run("", As(reader_)));
  }
  {
    SCOPED_TRACE("permission");
    V v = Posts();
    v.permission = "see.special";
    IsDrawn(RunDef(v, As(boss_)));
    IsNotFound(RunDef(v, As(reader_)));
  }
  {
    SCOPED_TRACE("hidden field");
    V v = Posts();
    v.Filter("(!= field.hidden \"x\")");
    IsDrawn(RunDef(v, As(boss_)));
    IsNotFound(RunDef(v, As(reader_)));
  }
  {
    SCOPED_TRACE("argument and sort");
    V v = Posts();
    v.args = {{"n", GDEFCORE_VIEW_SOURCE_URL, ""}};
    v.Filter("(>= field.rank $n)");
    Ask good = As(reader_);
    good.args = {{"n", "2"}};
    const Out one = RunDef(v, good);
    IsDrawn(one);
    EXPECT_EQ(1u, one.rows);
    Ask bad = good;
    bad.args = {{"n", "two"}};
    IsNotFound(RunDef(v, bad));
    bad = good;
    bad.sort = "rank";
    IsNotFound(RunDef(v, bad));
    good.sort = "title";
    IsDrawn(RunDef(v, good));
  }
  {
    SCOPED_TRACE("no longer resolves");
    V v = Posts();
    v.fields = {"title", "gone"};
    IsNotFound(RunDef(v, As(reader_)));
  }
  {
    SCOPED_TRACE("template gone or of another kind");
    V v = Posts();
    v.template_name = "no-such";
    IsNotFound(RunDef(v, As(reader_)));
    v.template_name = "apane";
    IsNotFound(RunDef(v, As(reader_)));
    v.template_name = "view-list";
    IsDrawn(RunDef(v, As(reader_)));
  }
}

TEST_P(ViewRun, OverTheRowBudgetIsRefusedAndNeverCut) {
  Store(Posts());
  char * value = NULL;
  size_t len = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_settings_get(catalog_, GDEFCORE_SETTING_VIEW_ROW_BUDGET,
          strlen(GDEFCORE_SETTING_VIEW_ROW_BUDGET), &value, &len, NULL));
  EXPECT_EQ("10000", std::string(value, len));
  gdefcore_text_free(catalog_, value);

  /* Two base rows and three items. */
  ASSERT_EQ(GDEFCORE_OK, Budget("5"));
  IsDrawn(Run("posts", As(reader_)));
  ASSERT_EQ(GDEFCORE_OK, Budget("4"));
  IsOverBudget(Run("posts", As(reader_)), kOverBudget);
  /* Nothing raises a run past it. */
  Ask more = As(reader_);
  more.row_budget = 1000000;
  more.list_cap = 1000;
  IsOverBudget(Run("posts", more), kOverBudget);
  IsOverBudget(RunDef(Posts(), more), kOverBudget);
  /* A caller lowers it. */
  ASSERT_EQ(GDEFCORE_OK, Budget("5"));
  Ask less = As(reader_);
  less.row_budget = 4;
  IsOverBudget(Run("posts", less), kOverBudget);
  less.row_budget = 5;
  IsDrawn(Run("posts", less));
  /* A fraction is dropped, and a number past 64 bits is the most there is. */
  ASSERT_EQ(GDEFCORE_OK, Budget("4.9"));
  IsOverBudget(Run("posts", As(reader_)), kOverBudget);
  ASSERT_EQ(GDEFCORE_OK, Budget("99999999999999999999999"));
  IsDrawn(Run("posts", As(reader_)));
  /* Nothing below 1 can be stored. */
  for (const char * bad : {"0", "0.5", "-1", "many", ""}) {
    EXPECT_NE(GDEFCORE_OK, Budget(bad)) << bad;
  }
}

TEST_P(ViewRun, ABudgetDoesNotTellAStrangerThatTheViewExists) {
  V v = Posts();
  v.permission = "see.special";
  Store(v);
  ASSERT_EQ(GDEFCORE_OK, Budget("1"));
  IsOverBudget(Run("posts", As(boss_)), kOverBudget);
  IsNotFound(Run("posts", As(reader_)));
}

TEST_P(ViewRun, AnAddedBudgetNeedsNoChangeToAView) {
  Store(Posts());
  Budgeted before, after;
  GDEFCORE_ViewRun_Budget b = {sizeof b, AtBudget, NULL, &before};
  GDEFCORE_ViewRun_Budget a = {sizeof a, NULL, AtBudget, &after};
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewrun_add_budget(host_, &b));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewrun_add_budget(host_, &a));
  IsDrawn(Run("posts", As(reader_)));
  IsDrawn(RunDef(Posts(), As(reader_)));
  EXPECT_EQ((std::vector<std::string>{"posts 0", "posts 0"}), before.seen);
  EXPECT_EQ((std::vector<std::string>{"posts 5", "posts 5"}), after.seen);
  after.most = 4;
  after.text = "Too many for this host.";
  IsOverBudget(Run("posts", As(reader_)), "Too many for this host.");
  IsOverBudget(RunDef(Posts(), As(reader_)), "Too many for this host.");
  after.most = 5;
  IsDrawn(Run("posts", As(reader_)));
  /* One that gives no text gets the library's. */
  before.most = 0;
  after.seen.clear();
  IsOverBudget(Run("posts", As(reader_)), kOverBudget);
  EXPECT_TRUE(after.seen.empty()) << "the query did not run";
  /* Any other answer fails the run, with no refusal. */
  before.most = UINT64_MAX;
  before.other = GDEFCORE_ERR_IO;
  const Out failed = Run("posts", As(reader_));
  EXPECT_EQ(GDEFCORE_ERR_IO, failed.rc);
  EXPECT_EQ(GDEFCORE_VIEWRUN_REFUSED_NONE, failed.refusal);
  EXPECT_EQ("", failed.body);
}

TEST_P(ViewRun, ABudgetIsAddedAtItsOwnSizeAndOnlySoMany) {
  Budgeted seen;
  GDEFCORE_ViewRun_Budget none = {sizeof none, NULL, NULL, NULL};
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_viewrun_add_budget(host_, &none));
  GDEFCORE_ViewRun_Budget one = {sizeof one, AtBudget, NULL, &seen};
  for (int i = 0; i < GDEFCORE_VIEWRUN_BUDGETS_MAX; i++) {
    EXPECT_EQ(GDEFCORE_OK, gdefcore_viewrun_add_budget(host_, &one));
  }
  EXPECT_EQ(GDEFCORE_ERR_LIMIT, gdefcore_viewrun_add_budget(host_, &one));
}

TEST_P(ViewRun, ACallersCapOverridesTheDefinitions) {
  V v = Posts();
  v.lists[0].cap = 1;
  Store(v);
  const Out capped = Run("posts", As(reader_));
  IsDrawn(capped);
  Ask raised = As(reader_);
  raised.list_cap = 5;
  const Out all = Run("posts", raised);
  IsDrawn(all);
  /* `red` is the second item of the first post, and the only one of the
   * second. */
  auto count = [](const std::string & body) {
    size_t n = 0;
    for (size_t at = body.find("red"); at != std::string::npos;
        at = body.find("red", at + 1)) {
      n++;
    }
    return n;
  };
  EXPECT_EQ(1u, count(capped.body)) << capped.body;
  EXPECT_EQ(2u, count(all.body)) << all.body;
  EXPECT_NE(capped.key, all.key);
}

TEST_P(ViewRun, AViewLargerThanOneQueryIsSaidToBeTooLarge) {
  Role("heavy");
  for (int i = 0; i < 30; i++) {
    const std::string label = "Heavy " + std::to_string(i);
    std::string text = "(or";
    for (int k = 0; k < 20; k++) {
      text += " (= field.title \"g" + std::to_string(i * 100 + k) + "\")";
    }
    text += ")";
    Declare(Perm(label.c_str(), "read", 0, "blog.post", NULL, text.c_str()));
    Grant("heavy", label.c_str());
  }
  V v;
  v.base = "blog.post";
  v.filters.clear();
  v.fields = {"title", "<blog.post:related>.title"};
  Ask heavy = As(Principal("heavy"));
  heavy.actions = std::vector<const char *>(8, "read");
  const Out o = RunDef(v, heavy);
  EXPECT_EQ(GDEFCORE_ERR_LIMIT, o.rc);
  EXPECT_EQ(GDEFCORE_VIEWRUN_TOO_LARGE, o.refusal);
  EXPECT_EQ("The reader's access rules make the view more than one query "
            "holds.",
      o.text);
  EXPECT_EQ("", o.body);
}

TEST_P(ViewRun, ADrawnPageIsKeptAndFoundUnderItsKey) {
  Store(Posts());
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  Ask a = As(reader_);
  a.cache = cache;
  const Out first = Run("posts", a);
  IsDrawn(first);
  EXPECT_EQ(1u, gdefcore_fragment_count(cache));
  /* What a hit gives is what the cache holds. */
  Put(cache, Req(reader_), first.key, "KEPT");
  const Out hit = Run("posts", a);
  IsDrawn(hit);
  EXPECT_EQ("KEPT", hit.body);
  EXPECT_EQ(first.key, hit.key);
  EXPECT_EQ(2u, hit.rows);
  EXPECT_EQ(2u, hit.total);
  /* Another question, and another state, are misses. */
  Ask other = a;
  other.page = 2;
  const Out paged = Run("posts", other);
  EXPECT_NE(first.key, paged.key);
  EXPECT_EQ(2u, gdefcore_fragment_count(cache));
  Make("blog.post", {{"title", {"third"}}});
  const Out after = Run("posts", a);
  EXPECT_NE(first.key, after.key);
  EXPECT_TRUE(Has(after, "third")) << after.body;
  /* The site's budget is part of the question: a lower one never finds an
   * older page. */
  Put(cache, Req(reader_), after.key, "KEPT");
  ASSERT_EQ(GDEFCORE_OK, Budget("1"));
  IsOverBudget(Run("posts", a), kOverBudget);
  ASSERT_EQ(GDEFCORE_OK, Budget("10000"));
  /* A request that may not be cached is not served from the cache. */
  const Out again = Run("posts", a);
  Put(cache, Req(reader_), again.key, "KEPT");
  Ask marked = a;
  marked.request = Req(reader_);
  gdefcore_request_mark_uncacheable(marked.request);
  const Out drawn = Run("posts", marked);
  EXPECT_TRUE(Has(drawn, "third")) << drawn.body;
  gdefcore_fragment_cache_destroy(cache);
}

TEST_P(ViewRun, AKeptPageRecordsItsSubjectsOnTheRequest) {
  Store(Posts());
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  Ask a = As(reader_);
  a.cache = cache;
  a.request = Req(reader_);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_request_record_subject(a.request,
                             p0_.data(), p0_.size()));
  const Out first = Run("posts", a);
  ASSERT_EQ(1u, gdefcore_fragment_count(cache));
  Ask b = a;
  b.request = Req(reader_);
  ASSERT_EQ(0u, gdefcore_request_subject_count(b.request));
  const Out hit = Run("posts", b);
  EXPECT_EQ(first.body, hit.body);
  ASSERT_EQ(1u, gdefcore_request_subject_count(b.request));
  const char * subject = NULL;
  size_t len = 0;
  ASSERT_EQ(1,
      gdefcore_request_subject_at(b.request, 0, &subject, &len));
  EXPECT_EQ(p0_, std::string(subject, len));
  gdefcore_fragment_cache_destroy(cache);
}

TEST_P(ViewRun, APageNamingAnErasedSubjectIsNotKept) {
  static const uint8_t root[32] = {9};
  ksrig::Counts counts;
  GDEFSTOR_KeyStore * keys = NULL;
  GDEFCORE_Keyring * ring = NULL;
  GDEFCORE_Subjects * subjects = NULL;
  ASSERT_EQ(GDEFSTOR_OK, ksrig::Open(ksrig::Chosen(), &counts, &keys));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_keyring_create(root, sizeof root, NULL, &ring));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_subject_open(keys, store_, (const uint8_t *)kTenant, 1, root,
          sizeof root, ring, NULL, &subjects));
  gdefcore_keyring_destroy(ring);
  gdefcore_catalog_bind_subjects(catalog_, subjects);
  char live[GDEFCORE_PUBLIC_ID_LEN + 1];
  char erased[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK, gdefcore_subject_create(subjects, live));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_subject_create(subjects, erased));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_subject_erase(subjects, erased,
                             strlen(erased), erased, strlen(erased)));
  Store(Posts());
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  for (const char * subject : {live, erased}) {
    SCOPED_TRACE(subject == live ? "live" : "erased");
    Ask a = As(reader_);
    a.cache = cache;
    a.page = subject == live ? 1 : 2; /* two keys */
    a.request = Req(reader_);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_request_record_subject(a.request, subject,
                               strlen(subject)));
    IsDrawn(Run("posts", a));
    EXPECT_EQ(1u, gdefcore_fragment_count(cache));
  }
  gdefcore_fragment_cache_destroy(cache);
  gdefcore_catalog_bind_subjects(catalog_, NULL);
  gdefcore_subject_destroy(subjects);
  gdefstor_keystore_destroy(keys);
}

/* A module's variable may differ by reader, and only the draw finds that out:
 * the page is kept under the key taken after it. */
TEST_P(ViewRun, APageThatDependsOnWhoAsksIsKeptUnderTheKeyAfterTheDraw) {
  ModDef * m = NewMod("side");
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  GDEFCORE_Module_Contribution c;
  memset(&c, 0, sizeof c);
  c.size = sizeof c;
  c.kind = "core.viewresult";
  c.kind_len = 15;
  c.name = "side.who";
  c.name_len = 8;
  c.type = "text";
  c.type_len = 4;
  c.description = "who reads";
  c.description_len = 9;
  c.provider = WhoReads;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_contribute(host_, "side", 4, &c));
  ASSERT_EQ(GDEFCORE_OK, Enable("side", {})) << last_error_;
  Template("who", "<% use side.who as who; %><%= who %>",
      "core.viewresult");
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  V v = Posts();
  v.template_name = "who";
  Ask a = As(reader_);
  a.cache = cache;
  const Out o = RunDef(v, a);
  IsDrawn(o);
  EXPECT_EQ("someone", o.body);
  EXPECT_EQ(1u, gdefcore_fragment_count(cache));
  EXPECT_NE(std::string::npos, o.key.find(reader_));
  gdefcore_fragment_cache_destroy(cache);
}

TEST_P(ViewRun, TheStructsAreAcceptedAtTheirOwnSize) {
  Store(Posts());
  const std::map<std::string, size_structs::Probe> probes = {
      {"GDEFCORE_ViewRun_Value",
          [&](size_t n) {
            GDEFCORE_ViewRun_Value v = {n, "x", 1, "y", 1};
            GDEFCORE_ViewRun_Options o = {};
            o.size = sizeof o;
            o.values = &v;
            o.value_count = 1;
            GDEFCORE_ViewRun_Result r = {};
            r.size = sizeof r;
            GDEFCORE_Result rc = gdefcore_viewrun(catalog_, Req(reader_),
                "posts", 5, &o, &r);
            const bool taken = rc != GDEFCORE_ERR_INVALID ||
                               r.refusal != GDEFCORE_VIEWRUN_REFUSED_NONE;
            gdefcore_viewrun_result_free(catalog_, &r);
            return taken;
          }},
      {"GDEFCORE_ViewRun_Options",
          [&](size_t n) {
            GDEFCORE_ViewRun_Options o = {};
            o.size = n;
            GDEFCORE_ViewRun_Result r = {};
            r.size = sizeof r;
            GDEFCORE_Result rc = gdefcore_viewrun(catalog_, Req(reader_),
                "posts", 5, &o, &r);
            gdefcore_viewrun_result_free(catalog_, &r);
            return rc == GDEFCORE_OK;
          }},
      {"GDEFCORE_ViewRun_Result",
          [&](size_t n) {
            GDEFCORE_ViewRun_Result r = {};
            r.size = n;
            GDEFCORE_Result rc = gdefcore_viewrun(catalog_, Req(reader_),
                "posts", 5, NULL, &r);
            gdefcore_viewrun_result_free(catalog_, &r);
            return rc == GDEFCORE_OK;
          }},
      {"GDEFCORE_ViewRun_Budget",
          [&](size_t n) {
            static Budgeted seen;
            GDEFCORE_ViewRun_Budget b = {n, AtBudget, NULL, &seen};
            return gdefcore_viewrun_add_budget(host_, &b) == GDEFCORE_OK;
          }},
  };
  size_structs::Run("tests/test_viewrun.cpp", probes);
}

INSTANTIATE_TEST_SUITE_P(Backends, ViewRun, ::testing::Values(0, 1));

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
