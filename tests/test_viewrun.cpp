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
 * the refusals, the row budgets, the caller's list cap, the fragment cache and
 * personal values.
 * Real-source plants are in tools/check-viewrun.sh, and each names the test
 * here that fails.
 */

#include "viewrun_fixture.h"

#include "size_structs.h"

#include "../src/entity/entity_internal.h"
#include "../src/view/viewdef_query.h"

#include <ghoti.io/cutil/allocator.h>

namespace {

using namespace vrfx;

extern "C" GDEFCORE_Result WhoReads(GDEFCORE_Request *, void *,
    GDEFCORE_Contribution_Value * out) {
  out->kind = GDEFCORE_CONTRIBUTION_TEXT;
  out->text = "someone";
  out->text_len = 7;
  return GDEFCORE_OK;
}

const char kOverBudget[] =
    "The view returns more rows than the site allows in one run.";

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

TEST_P(ViewRun, ARunByNameAndByDefinitionDrawTheSamePage) {
  Store(Posts());
  const Out by_name = Run("posts", As(reader_));
  IsDrawn(by_name);
  EXPECT_EQ(2u, by_name.rows);
  EXPECT_EQ(2u, by_name.total);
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
    /* A name that is no argument is not read. */
    Ask other = good;
    other.args = {{"n", "2"}, {"m", "two"}};
    EXPECT_EQ(one.body, RunDef(v, other).body);
    Ask bad = good;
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

TEST_P(ViewRun, AValueThatIsNotTheArgumentsKindIsSaidAndGivesNoRow) {
  Store(Posts());
  /* Optional, and negated: a value taken as absent would widen the result, and
   * one taken as matching nothing would too. */
  V v = Posts();
  v.args = {{"n", GDEFCORE_VIEW_SOURCE_EXPOSED, ""}};
  v.filters.clear();
  v.Filter("(not (>= field.rank $n))", true);
  Ask a = As(reader_);
  a.base = "/posts";
  const Out all = RunDef(v, a);
  IsDrawn(all);
  ASSERT_EQ(2u, all.total) << "CONTROL: with no value the filter is left off";
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  Ask bad = a;
  bad.cache = cache;
  bad.args = {{"n", "two\"><b>"}};
  bad.request = Req(reader_);
  const Out o = RunDef(v, bad);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, o.rc);
  EXPECT_EQ(GDEFCORE_VIEWRUN_BAD_ARGUMENT, o.refusal);
  EXPECT_EQ("The value given for `n` cannot be used.", o.text);
  EXPECT_EQ(0u, o.rows);
  EXPECT_EQ(0u, o.total);
  EXPECT_EQ("", o.key);
  EXPECT_FALSE(Has(o, "first")) << o.body;
  EXPECT_FALSE(Has(o, "second")) << o.body;
  /* The form gives the value back, as data, to be put right. */
  EXPECT_TRUE(Has(o, "class=\"view-args\"")) << o.body;
  EXPECT_TRUE(Has(o, "name=\"n\" value=\"two&quot;&gt;&lt;b&gt;\"")) << o.body;
  EXPECT_FALSE(Has(o, "<b>")) << o.body;
  EXPECT_EQ(0u, gdefcore_fragment_count(cache));
  EXPECT_EQ(0, gdefcore_request_cacheable(bad.request));
  gdefcore_fragment_cache_destroy(cache);
  /* Who may not run the view is not told that it has such an argument. */
  v.permission = "see.special";
  bad = a;
  bad.args = {{"n", "two"}};
  IsNotFound(RunDef(v, bad));
  bad.who = boss_;
  EXPECT_EQ(GDEFCORE_VIEWRUN_BAD_ARGUMENT, RunDef(v, bad).refusal);
}

TEST_P(ViewRun, APageItsTemplateCannotFinishIsRefusedAndNotKept) {
  Template("spin",
      "<% i = 0; while (i < 5000) { i = i + 1; } %>done",
      "core.viewresult");
  V v = Posts();
  v.template_name = "spin";
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  Ask a = As(reader_);
  a.cache = cache;
  const Out whole = RunDef(v, a);
  IsDrawn(whole);
  EXPECT_EQ("done", whole.body) << "CONTROL: the default budget finishes it";
  ASSERT_EQ(1u, gdefcore_fragment_count(cache));
  GDEFCORE_FragmentCache * empty = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &empty));
  a.cache = empty;
  a.fuel = 1000;
  a.request = Req(reader_);
  const Out cut = RunDef(v, a);
  EXPECT_EQ(GDEFCORE_ERR_LIMIT, cut.rc);
  EXPECT_EQ(GDEFCORE_VIEWRUN_TOO_LARGE, cut.refusal);
  EXPECT_EQ("The view's page is more than its template has the budget to draw.",
      cut.text);
  EXPECT_EQ("", cut.body);
  EXPECT_EQ("", cut.key);
  EXPECT_EQ(0u, gdefcore_fragment_count(empty));
  gdefcore_fragment_cache_destroy(empty);
  gdefcore_fragment_cache_destroy(cache);
}

TEST_P(ViewRun, MoreActionsThanARunHoldsIsNotAViewThatIsMissing) {
  Store(Posts());
  static const char * const names[] = {
      "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7", "a8"};
  Ask a = As(reader_);
  a.actions.assign(names, names + 8);
  IsDrawn(Run("posts", a));
  /* More than a run takes is a wrong call, not an answer about the view. */
  a.actions.assign(names, names + 9);
  Out o = Run("posts", a);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, o.rc);
  EXPECT_EQ(GDEFCORE_VIEWRUN_REFUSED_NONE, o.refusal);
  a.actions = {NULL};
  o = Run("posts", a);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, o.rc);
  EXPECT_EQ(GDEFCORE_VIEWRUN_REFUSED_NONE, o.refusal);
  /* The definition's and the caller's together are over. */
  V v = Posts();
  v.actions = {"own"};
  a.actions.assign(names, names + 8);
  o = RunDef(v, a);
  EXPECT_EQ(GDEFCORE_ERR_LIMIT, o.rc);
  EXPECT_EQ(GDEFCORE_VIEWRUN_TOO_LARGE, o.refusal);
  EXPECT_EQ("A run asks about at most 8 actions.", o.text);
  /* Who may not run it is told nothing of that. */
  v.permission = "see.special";
  IsNotFound(RunDef(v, a));
}

TEST_P(ViewRun, AnArgumentValueIsAValueAndNeverPartOfAFilter) {
  const std::string quoted = "has \"quote\" and \\ slash";
  Make("blog.post", {{"title", {quoted}}, {"rank", {"3"}}});
  V v = Posts();
  v.args = {{"t", GDEFCORE_VIEW_SOURCE_EXPOSED, "first"}};
  v.Filter("(= field.title $t)");
  /* The default is used when the caller gave none. */
  Out o = RunDef(v, As(reader_));
  IsDrawn(o);
  EXPECT_EQ(1u, o.total);
  /* A value that tries to close a constant and add a clause is only a title
   * nobody has. */
  for (const char * evil : {"x\") (or true", "x\" ) (= field.rank \"1",
           "first\" (= field.rank \"2\")", "\\", "\\\"", "a\\\"b", "$t"}) {
    Ask a = As(reader_);
    a.args = {{"t", evil}};
    o = RunDef(v, a);
    IsDrawn(o);
    EXPECT_EQ(0u, o.total) << evil;
  }
  /* A title that holds a quote and a backslash is matched exactly. */
  Ask a = As(reader_);
  a.args = {{"t", quoted}};
  o = RunDef(v, a);
  IsDrawn(o);
  EXPECT_EQ(1u, o.total);
  /* A `$` inside a quoted constant of the filter is that constant's own. */
  V literal = Posts();
  literal.Filter("(= field.title \"$t\")");
  o = RunDef(literal, As(reader_));
  IsDrawn(o);
  EXPECT_EQ(0u, o.total);
}

TEST_P(ViewRun, ThePrincipalArgumentIsTheRequestsOwnAndAnonymousIsNoRows) {
  for (const char * l : {"Read blog.tag", "Read blog.post"}) {
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_grant(catalog_, "anonymous", 9, l, strlen(l),
            GDEFCORE_ACCESS_CONFIRM_ANONYMOUS,
            strlen(GDEFCORE_ACCESS_CONFIRM_ANONYMOUS)));
  }
  Make("blog.post", {{"title", {"own"}}}, reader_);
  /* CONTROL: anyone may read the three posts. */
  Out o = RunDef(Posts(), As(""));
  IsDrawn(o);
  EXPECT_EQ(3u, o.total);
  V v = Posts();
  v.args = {{"me", GDEFCORE_VIEW_SOURCE_PRINCIPAL, ""}};
  v.Filter("(= creator $me)");
  o = RunDef(v, As(reader_));
  IsDrawn(o);
  EXPECT_EQ(1u, o.total);
  /* A caller cannot name the principal: a value of that name is not read. */
  for (const std::string & who : {boss_, std::string()}) {
    Ask a = As(who);
    a.args = {{"me", reader_}};
    o = RunDef(v, a);
    IsDrawn(o);
    EXPECT_EQ(0u, o.total) << who;
    /* Nor does no value at all, which for no principal is no rows. */
    o = RunDef(v, As(who));
    IsDrawn(o);
    EXPECT_EQ(0u, o.total) << who;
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

TEST_P(ViewRun, AReaderWithHundredsOfGrantsSeesWhatTheyAllow) {
  Role("many");
  Grant("many", "Read blog.tag");
  for (int i = 0; i < 150; i++) {
    const std::string label = "One " + std::to_string(i);
    /* Only one of them, and not among the first, holds on a post. */
    const std::string text = "(= field.title \"" +
        (i == 120 ? std::string("first") : "no" + std::to_string(i)) + "\")";
    Declare(Perm(label.c_str(), "read", 0, "blog.post", NULL, text.c_str()));
    Grant("many", label.c_str());
  }
  V v;
  v.base = "blog.post";
  v.filters.clear();
  v.fields = {"title"};
  const Out o = RunDef(v, As(Principal("many")));
  IsDrawn(o);
  EXPECT_TRUE(Has(o, "first")) << o.body;
  EXPECT_FALSE(Has(o, "second")) << o.body;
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

/* ---- the controls -------------------------------------------------------- */

/* The value of every `name="..."` in @p html, entities read back. */
std::vector<std::string> Attributes(const std::string & html,
    const std::string & name) {
  std::vector<std::string> out;
  const std::string open = " " + name + "=\"";
  for (size_t at = html.find(open); at != std::string::npos;
      at = html.find(open, at + 1)) {
    const size_t from = at + open.size();
    const std::string raw = html.substr(from, html.find('"', from) - from);
    std::string text;
    for (size_t i = 0; i < raw.size(); i++) {
      const size_t end = raw.find(';', i);
      if (raw[i] != '&' || end == std::string::npos) {
        text += raw[i];
        continue;
      }
      const std::string e = raw.substr(i + 1, end - i - 1);
      if (e.size() > 2 && e[0] == '#' && e[1] == 'x') {
        text += (char)std::stoul(e.substr(2), NULL, 16);
      } else if (e.size() > 1 && e[0] == '#') {
        text += (char)std::stoul(e.substr(1));
      } else {
        text += e == "amp" ? "&" : e == "lt" ? "<" : e == "gt" ? ">"
                : e == "quot" ? "\"" : e == "apos" ? "'" : "&" + e + ";";
      }
      i = end;
    }
    out.push_back(text);
  }
  return out;
}

typedef std::vector<std::string> Strings;

/* One post a page, two orders, a `url` argument and an `exposed` one, both
 * filtering when given. */
vdfx::V Controlled(vdfx::V v) {
  v.page = 1;
  v.sorts = {{"title", "By title", {{"title", 0}}},
      {"back", "", {{"title", 1}}}};
  v.args = {{"min", GDEFCORE_VIEW_SOURCE_URL, ""},
      {"q", GDEFCORE_VIEW_SOURCE_EXPOSED, ""}};
  v.Filter("(>= field.rank $min)", 1);
  v.Filter("(!= field.title $q)", 1);
  return v;
}

TEST_P(ViewRun, ThePageHasAPagerASortChoiceAndAFormForItsArguments) {
  Ask a = As(reader_);
  /* CONTROL: without a base path there are none. */
  const Out bare = RunDef(Controlled(Posts()), a);
  IsDrawn(bare);
  for (const char * none : {"<form", "<nav", "<a ", "class=\"sorts\""}) {
    EXPECT_FALSE(Has(bare, none)) << none << bare.body;
  }
  a.base = "/v/posts";
  const Out first = RunDef(Controlled(Posts()), a);
  IsDrawn(first);
  EXPECT_EQ((Strings{"/v/posts", "/v/posts?sort=back", "/v/posts?page=2"}),
      Attributes(first.body, "href"))
      << first.body;
  EXPECT_EQ(Strings{"next"}, Attributes(first.body, "rel"));
  EXPECT_EQ(Strings{"/v/posts"}, Attributes(first.body, "action"));
  EXPECT_EQ(Strings{"q"}, Attributes(first.body, "name"));
  EXPECT_EQ(Strings{""}, Attributes(first.body, "value"));
  EXPECT_EQ(Strings{"true"}, Attributes(first.body, "aria-current"));
  /* The label, and the name of a sort without one. */
  EXPECT_TRUE(Has(first, ">By title</a>") && Has(first, ">back</a>"))
      << first.body;
  /* What was given goes with every link, and what the form does not show goes
   * with the form. */
  a.args = {{"min", "1"}, {"q", "none"}};
  a.sort = "back";
  a.page = 2;
  const Out second = RunDef(Controlled(Posts()), a);
  IsDrawn(second);
  EXPECT_EQ((Strings{"/v/posts?min=1&q=none",
                "/v/posts?min=1&q=none&sort=back",
                "/v/posts?min=1&q=none&sort=back"}),
      Attributes(second.body, "href"))
      << second.body;
  EXPECT_EQ(Strings{"prev"}, Attributes(second.body, "rel"));
  EXPECT_EQ((Strings{"min", "sort", "q"}), Attributes(second.body, "name"));
  EXPECT_EQ((Strings{"1", "back", "none"}),
      Attributes(second.body, "value"));
  /* From past the end, back is the last page that has rows. */
  a.args.clear();
  a.sort.clear();
  a.page = 99;
  const Out past = RunDef(Controlled(Posts()), a);
  IsDrawn(past);
  EXPECT_TRUE(Has(past, "No results.")) << past.body;
  EXPECT_EQ(2u, past.total);
  EXPECT_EQ((Strings{"/v/posts", "/v/posts?sort=back", "/v/posts?page=2"}),
      Attributes(past.body, "href"));
  EXPECT_EQ(Strings{"prev"}, Attributes(past.body, "rel"));
  /* With nothing matching, it is the first. */
  a.args = {{"min", "900"}};
  a.page = 3;
  const Out nothing = RunDef(Controlled(Posts()), a);
  EXPECT_EQ("/v/posts?min=900", Attributes(nothing.body, "href").back());
  /* One order, no arguments and one page: nothing to choose. */
  Ask b = As(reader_);
  b.base = "/v/posts";
  const Out plain = RunDef(Posts(), b);
  IsDrawn(plain);
  for (const char * none : {"<form", "<nav", "<a ", "class=\"sorts\""}) {
    EXPECT_FALSE(Has(plain, none)) << none << plain.body;
  }
  /* The stored list has the same controls. */
  vdfx::V list = Controlled(Posts());
  list.template_name = "view-list";
  const Out listed = RunDef(list, b);
  IsDrawn(listed);
  EXPECT_EQ(Attributes(first.body, "href"), Attributes(listed.body, "href"));
  EXPECT_EQ(Strings{"/v/posts"}, Attributes(listed.body, "action"));
}

TEST_P(ViewRun, ControlsCarryOnlyWhatTheVisitorMayGive) {
  vdfx::V v = Controlled(Posts());
  v.args.push_back({"me", GDEFCORE_VIEW_SOURCE_PRINCIPAL, ""});
  v.args.push_back({"kept", GDEFCORE_VIEW_SOURCE_FIXED, "fixed-word-4d1a"});
  v.args.push_back({"usual", GDEFCORE_VIEW_SOURCE_URL, "usual-word-77c2"});
  v.Filter("(or (= creator $me) (!= field.title \"x\"))");
  v.Filter("(!= field.title $kept)");
  v.Filter("(!= field.title $usual)");
  Ask a = As(reader_);
  a.base = "/v/posts";
  /* A visitor can type any name into a URL. */
  a.args = {{"me", "typed"}, {"kept", "typed"}, {"stray", "typed"}};
  const Out o = RunDef(v, a);
  IsDrawn(o);
  EXPECT_EQ((Strings{"/v/posts", "/v/posts?sort=back", "/v/posts?page=2"}),
      Attributes(o.body, "href"))
      << o.body;
  EXPECT_EQ(Strings{"q"}, Attributes(o.body, "name"));
  for (const std::string & none :
      {reader_, std::string("fixed-word"), std::string("usual-word"),
          std::string("typed")}) {
    EXPECT_FALSE(Has(o, none.c_str())) << none << o.body;
  }
}

TEST_P(ViewRun, HostileValuesAreInertInTheControls) {
  vdfx::V v = Controlled(Posts());
  v.args = {{"u", GDEFCORE_VIEW_SOURCE_URL, ""},
      {"q", GDEFCORE_VIEW_SOURCE_EXPOSED, ""}};
  v.filters.clear();
  v.Filter("(!= field.title $u)", 1);
  v.Filter("(!= field.title $q)", 1);
  v.sorts[1].label = "<b>back</b>";
  const std::string bad = "\"><script>alert(1)</script>&page=9#x '";
  const std::string coded =
      "%22%3E%3Cscript%3Ealert%281%29%3C%2Fscript%3E%26page%3D9%23x%20%27";
  Ask a = As(reader_);
  a.base = "/v/posts";
  a.args = {{"u", bad}, {"q", bad}};
  const Out o = RunDef(v, a);
  IsDrawn(o);
  EXPECT_FALSE(Has(o, "<script")) << o.body;
  EXPECT_FALSE(Has(o, "<b>")) << o.body;
  const std::string given = "?u=" + coded + "&q=" + coded;
  EXPECT_EQ((Strings{"/v/posts" + given, "/v/posts" + given + "&sort=back",
                "/v/posts" + given + "&page=2"}),
      Attributes(o.body, "href"))
      << o.body;
  /* The inputs hold the text itself, escaped once. */
  EXPECT_EQ((Strings{bad, bad}), Attributes(o.body, "value"));
  /* A path that is no page of this site's is a wrong call. */
  for (const char * base : {"v/posts", "//elsewhere", "/v/p?x=1", "/v/p#x",
           "/v/a b", "javascript:alert(1)"}) {
    Ask wrong = As(reader_);
    wrong.base = base;
    const Out refused = RunDef(v, wrong);
    EXPECT_EQ(GDEFCORE_ERR_INVALID, refused.rc) << base;
    EXPECT_EQ(GDEFCORE_VIEWRUN_REFUSED_NONE, refused.refusal) << base;
    EXPECT_EQ("", refused.body) << base;
  }
}

TEST_P(ViewRun, ControlsKeepTheVisitorsLanguage) {
  const auto in = [&](const char * path, const char * query) {
    GDEFCORE_Request * request = Req(reader_);
    GDEFCORE_Language_Input input;
    memset(&input, 0, sizeof input);
    input.size = sizeof input;
    input.host = input.site_host = "site.example";
    input.host_len = input.site_host_len = 12;
    input.path = path;
    input.path_len = strlen(path);
    input.query = query;
    input.query_len = strlen(query);
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_language_negotiate(catalog_, request, &input, NULL));
    Ask a = As(reader_);
    a.base = "/v/posts";
    a.request = request;
    return RunDef(Controlled(Posts()), a);
  };
  const Out prefixed = in("/fr/v/posts", "");
  IsDrawn(prefixed);
  EXPECT_EQ((Strings{"/fr/v/posts", "/fr/v/posts?sort=back",
                "/fr/v/posts?page=2"}),
      Attributes(prefixed.body, "href"))
      << prefixed.body;
  EXPECT_EQ(Strings{"/fr/v/posts"}, Attributes(prefixed.body, "action"));
  EXPECT_EQ(Strings{"q"}, Attributes(prefixed.body, "name"));
  /* Where the language is in the query, the form says it with an input: a GET
   * form drops its action's query. */
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_settings_stage(cs, GDEFCORE_SETTING_LANGUAGE_METHODS,
          strlen(GDEFCORE_SETTING_LANGUAGE_METHODS), "core.query", 10, NULL));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.setting", 12));
  gdefcore_changeset_destroy(cs);
  const Out queried = in("/v/posts", "language=fr");
  IsDrawn(queried);
  EXPECT_EQ((Strings{"/v/posts?language=fr",
                "/v/posts?sort=back&language=fr",
                "/v/posts?page=2&language=fr"}),
      Attributes(queried.body, "href"))
      << queried.body;
  EXPECT_EQ(Strings{"/v/posts"}, Attributes(queried.body, "action"));
  EXPECT_EQ((Strings{"language", "q"}), Attributes(queried.body, "name"));
  EXPECT_EQ((Strings{"fr", ""}), Attributes(queried.body, "value"));
}

TEST_P(ViewRun, TheBasePathAndWhichValuesWereGivenKeyAKeptPage) {
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  vdfx::V v = Controlled(Posts());
  v.args[0].value = "1";
  Ask a = As(reader_);
  a.cache = cache;
  a.base = "/v/one";
  const Out one = RunDef(v, a);
  a.base = "/v/two";
  const Out two = RunDef(v, a);
  EXPECT_NE(one.key, two.key);
  EXPECT_EQ("/v/two", Attributes(two.body, "action").at(0));
  a.base.clear();
  const Out none = RunDef(v, a);
  EXPECT_NE(one.key, none.key);
  EXPECT_FALSE(Has(none, "<form")) << none.body;
  /* A value given and the same one by default run alike and link apart. */
  a.base = "/v/one";
  a.args = {{"min", "1"}};
  const Out given = RunDef(v, a);
  EXPECT_NE(one.key, given.key);
  EXPECT_EQ("/v/one?min=1", Attributes(given.body, "href").at(0))
      << given.body;
  /* CONTROL: the same run again is the kept page. */
  const Out again = RunDef(v, a);
  EXPECT_EQ(given.key, again.key);
  EXPECT_EQ(given.body, again.body);
  gdefcore_fragment_cache_destroy(cache);
}

/* ---- a deleted view ------------------------------------------------------ */

TEST_P(ViewRun, ADeletedViewIsNotServedAndOnlyAnEditorDeletesIt) {
  Store(Posts());
  ASSERT_EQ(GDEFCORE_OK, gdefcore_view_declare_edit(catalog_));
  Role("editor");
  Grant("editor", GDEFCORE_VIEW_EDIT_LABEL);
  const std::string editor = Principal("editor");
  GDEFCORE_Request * cached = Req(reader_);
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  Ask a = As(reader_);
  a.cache = cache;
  a.request = cached;
  IsDrawn(Run("posts", a));

  const auto begin = [&](const std::string & who) {
    GDEFCORE_Changeset * cs = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    gdefcore_changeset_set_request(cs, Req(who));
    return cs;
  };
  const auto why = [](const GDEFCORE_Changeset * cs) {
    size_t n = 0;
    const char * text = gdefcore_changeset_refusal(cs, &n);
    return std::string(text == NULL ? "" : text, n);
  };
  /* Refused before anything is said about the name. */
  for (const char * name : {"posts", "nowhere"}) {
    GDEFCORE_Changeset * cs = begin(reader_);
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        gdefcore_viewdef_delete(cs, name, strlen(name)));
    EXPECT_EQ("That edit is not allowed.", why(cs)) << name;
    EXPECT_EQ(0u, gdefcore_changeset_touched_count(cs)) << name;
    gdefcore_changeset_destroy(cs);
  }
  /* And the apply asks again of a clear staged around that. */
  char ** ids = NULL;
  size_t count = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_ids(catalog_, "core.viewdef", 12, &ids, &count));
  ASSERT_EQ(1u, count);
  GDEFCORE_Changeset * cs = begin(reader_);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_clear(cs, ids[0], strlen(ids[0])));
  EXPECT_NE(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.viewdef", 12));
  EXPECT_EQ("That edit is not allowed.", why(cs));
  gdefcore_changeset_destroy(cs);
  gdefcore_ids_free(catalog_, ids, count);
  IsDrawn(Run("posts", As(reader_)));

  cs = begin(editor);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_viewdef_delete(cs, "nowhere", 7));
  EXPECT_EQ("View `nowhere`: there is no view of that name.", why(cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_delete(cs, "posts", 5)) << why(cs);
  /* Staged, not done. */
  IsDrawn(Run("posts", As(reader_)));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.viewdef", 12))
      << why(cs);
  gdefcore_changeset_destroy(cs);

  IsNotFound(Run("posts", As(reader_)));
  IsNotFound(Run("posts", a));
  GDEFCORE_ViewDef * def = NULL;
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_viewdef_get(catalog_, "posts", 5, &def));
  char ** names = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_names(catalog_, &names, &count));
  EXPECT_EQ(0u, count);
  gdefcore_viewdef_names_free(catalog_, names, count);
  /* Its name is free. */
  Store(Posts());
  IsDrawn(Run("posts", As(reader_)));
  gdefcore_fragment_cache_destroy(cache);
}

INSTANTIATE_TEST_SUITE_P(Backends, ViewRun, ::testing::ValuesIn(vdfx::Backends()));

/* ---- the blog ------------------------------------------------------------ */

/* Articles with tags and co-authors, each co-author with tags of their own,
 * and two readers who may not see the same. */
class Blog : public ViewRun {
 protected:
  std::string editor_, limited_;
  std::vector<std::string> tags_, writers_, articles_;

  void DefineTypes() override {
    ViewRun::DefineTypes();
    static const char * const tag[] = {"blog.tag"};
    static const size_t tag_len[] = {8};
    static const char * const writer[] = {"blog.writer"};
    static const size_t writer_len[] = {11};
    Define("blog.writer",
        {gfx::Field("name"), Ref("tags", tag, tag_len, 1, 1)});
    GDEFCORE_Field title = gfx::Field("title");
    title.translatable = 1;
    title.indexed = 1;
    Define("blog.article",
        {title, Typed("rank", GDEFSTOR_FIELD_INTEGER), gfx::Field("note"),
            Ref("tags", tag, tag_len, 1, 1),
            Ref("coauthors", writer, writer_len, 1, 1)});
  }

  void SetUp() override {
    ViewRun::SetUp();
    if (HasFatalFailure()) {
      return;
    }
    Declare(Perm("Read blog.writer", "read", GDEFCORE_ACCESS_ANY,
        "blog.writer"));
    Declare(Perm("Read blog.article", "read", GDEFCORE_ACCESS_ANY,
        "blog.article"));
    Declare(Perm("Read note", "read", GDEFCORE_ACCESS_ANY, "blog.article",
        "note"));
    Declare(Perm("Read early notes", "read", 0, "blog.article", "note",
        "(< field.rank 3)"));
    Declare(Perm("Read articles but 4", "read", 0, "blog.article", NULL,
        "(not (= field.rank 4))"));
    Declare(Perm("Read tags but green", "read", 0, "blog.tag", NULL,
        "(not (= field.label \"green\"))"));
    Declare(Perm("Export blog.article", "export", GDEFCORE_ACCESS_ANY,
        "blog.article"));
    Role("editor");
    for (const char * l : {"Read blog.tag", "Read blog.writer",
             "Read blog.article", "Read note", "Export blog.article"}) {
      Grant("editor", l);
    }
    Role("limited");
    for (const char * l : {"Read tags but green", "Read blog.writer",
             "Read articles but 4", "Read early notes",
             "Export blog.article"}) {
      Grant("limited", l);
    }
    editor_ = Principal("editor");
    limited_ = Principal("limited");
    tags_ = {red_, blue_, Make("blog.tag", {{"label", {"green"}}})};
    writers_ = {Make("blog.writer", {{"name", {"ann"}}, {"tags", {red_}}}),
        Make("blog.writer",
            {{"name", {"bo"}}, {"tags", {blue_, tags_[2]}}}),
        Make("blog.writer", {{"name", {"cy"}}})};
  }

  static std::string Title(int i) {
    char text[16];
    snprintf(text, sizeof text, "a%03d", i);
    return text;
  }

  /* Article i has two of the three tags and two of the three writers. */
  void Articles(int to) {
    for (int i = (int)articles_.size(); i < to; i++) {
      articles_.push_back(Make("blog.article",
          {{"title", {Title(i)}}, {"rank", {std::to_string(i)}},
              {"note", {"n" + std::to_string(i)}},
              {"tags", {tags_[i % 3], tags_[(i + 1) % 3]}},
              {"coauthors", {writers_[i % 2], writers_[2]}}}));
      ASSERT_FALSE(HasFatalFailure());
    }
  }

  void Translate(const std::string & id, const char * field,
      const std::string & text) {
    const char * texts[1] = {text.data()};
    const size_t lens[1] = {text.size()};
    GDEFCORE_Value value = {sizeof(GDEFCORE_Value), field, strlen(field),
        texts, lens, 1};
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, id.data(), id.size(),
                               "fr", 2, &value, 1));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
  }

  /* Rank, title, tags, and each co-author with theirs. */
  static V Page() {
    V v;
    v.name = "blog";
    v.base = "blog.article";
    v.filters.clear();
    v.fields = {"title", "tags.label", "coauthors.name",
        "coauthors.tags.label"};
    v.sorts = {{"rank", "By rank", {{"rank", 0}}}};
    v.template_name = "blog-lines";
    v.page = 200;
    return v;
  }

  void Lines() {
    Template("blog-lines",
        "<% use view; for (row : view.rows) {\n"
        "  print(row.title.value); print(\" [\");\n"
        "  for (t : row.tags.items) { print(t.label.value); print(\",\"); }\n"
        "  print(\"]\");\n"
        "  for (c : row.coauthors.items) {\n"
        "    print(\" \"); print(c.name.value); print(\"(\");\n"
        "    for (t : c.tags.items) { print(t.label.value); print(\",\"); }\n"
        "    print(\")\");\n"
        "  }\n"
        "  print(\";\\n\");\n"
        "} %>",
        "core.viewresult");
  }

  /* What Lines() draws of articles 0 to n - 1. */
  static std::string Expected(int n) {
    static const char * const row[6] = {
        "[red,blue,] ann(red,) cy()",
        "[blue,green,] bo(blue,green,) cy()",
        "[green,red,] ann(red,) cy()",
        "[red,blue,] bo(blue,green,) cy()",
        "[blue,green,] ann(red,) cy()",
        "[green,red,] bo(blue,green,) cy()",
    };
    std::string out;
    for (int i = 0; i < n; i++) {
      out += Title(i) + " " + row[i % 6] + ";\n";
    }
    return out;
  }

  /* The statements of @p logged_ that fetch the result. */
  size_t DataStatements() const {
    size_t n = 0;
    for (const std::string & s : logged_) {
      n += s.compare(0, 4, "WITH") == 0;
    }
    return n;
  }
};

TEST_P(Blog, TheBlogPageRunsOneDataStatementAtTenAndTwoHundredPosts) {
  Lines();
  /* What a run reads as documents with no article at all: definitions, and
   * the reader's grants. No row may add to it. */
  Ask a = As(editor_);
  ASSERT_EQ(GDEFCORE_OK, RunDef(Page(), a).rc);
  size_t before = gdefcore_catalog_doc_reads(catalog_);
  ASSERT_EQ(GDEFCORE_OK, RunDef(Page(), a).rc);
  const size_t empty = gdefcore_catalog_doc_reads(catalog_) - before;
  size_t statements[2] = {0, 0};
  const int posts[2] = {10, 200};
  for (int i = 0; i < 2; i++) {
    SCOPED_TRACE(posts[i]);
    Articles(posts[i]);
    if (HasFatalFailure()) {
      return;
    }
    /* Once to read what is read once. */
    Out o = RunDef(Page(), As(editor_));
    IsDrawn(o);
    logged_.clear();
    before = gdefcore_catalog_doc_reads(catalog_);
    o = RunDef(Page(), As(editor_));
    EXPECT_EQ(empty, gdefcore_catalog_doc_reads(catalog_) - before);
    statements[i] = logged_.size();
    IsDrawn(o);
    EXPECT_EQ((uint64_t)posts[i], o.rows);
    EXPECT_EQ((uint64_t)posts[i], o.total);
    EXPECT_EQ(Expected(posts[i]), o.body);
    if (GetParam() != vdfx::kMemory) {
      EXPECT_EQ(1u, DataStatements()) << ::testing::PrintToString(logged_);
    }
  }
  EXPECT_EQ(statements[0], statements[1]);
}

/* ---- against one read at a time ------------------------------------------- */

class Reference : public Blog {
 protected:
  /* The values of @p field the tree holds, on the record or in its items. */
  static std::vector<std::string> Of(const GDEFCORE_Tree * tree,
      const std::string & field) {
    std::vector<std::string> out;
    for (size_t i = 0; i < gdefcore_tree_item_count(tree); i++) {
      GDEFCORE_TreeItem item;
      memset(&item, 0, sizeof item);
      item.size = sizeof item;
      EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_item(tree, i, &item));
      for (size_t k = 0; k < item.value_count; k++) {
        const char * f = NULL;
        const char * text = NULL;
        size_t fn = 0;
        size_t len = 0;
        EXPECT_EQ(GDEFCORE_OK,
            gdefcore_tree_value(tree, i, k, &f, &fn, &text, &len));
        const std::string name =
            i == 0 ? std::string(f, fn)
                   : std::string(item.field, item.field_len);
        if (name == field) {
          out.push_back(std::string(text, len));
        }
      }
    }
    return out;
  }

  /* The record @p id as @p who reads it in @p lang; NULL where not at all. */
  GDEFCORE_Tree * Read(const std::string & who, const std::string & lang,
      const std::string & id) {
    GDEFCORE_Tree * tree = NULL;
    if (gdefcore_access_tree(catalog_, Req(who), id.data(), id.size(),
            lang.data(), lang.size(), &tree) != GDEFCORE_OK) {
      return NULL;
    }
    return tree;
  }

  static std::string One(const GDEFCORE_Tree * tree,
      const std::string & field) {
    const std::vector<std::string> v = Of(tree, field);
    return v.empty() ? std::string() : v[0];
  }

  /* The labels of the tags @p tree names that @p who may read. */
  std::vector<std::string> Labels(const std::string & who,
      const std::string & lang, const GDEFCORE_Tree * tree) {
    std::vector<std::string> out;
    for (const std::string & id : Of(tree, "tags")) {
      GDEFCORE_Tree * tag = Read(who, lang, id);
      if (tag != NULL) {
        out.push_back(One(tag, "label"));
        gdefcore_tree_free(tag);
      }
    }
    return out;
  }

  static std::string Quoted(const std::vector<std::string> & v) {
    std::string out = "[";
    for (size_t i = 0; i < v.size(); i++) {
      out += (i > 0 ? ",\"" : "\"") + v[i] + "\"";
    }
    return out + "]";
  }
};

TEST_P(Reference, EachReaderSeesWhatTheOneAtATimeReferenceReads) {
  Articles(7);
  if (HasFatalFailure()) {
    return;
  }
  /* French titles that sort the other way round, on some. */
  Translate(articles_[0], "title", "z0");
  Translate(articles_[2], "title", "b2");
  Translate(articles_[5], "title", "a000");
  Translate(red_, "label", "rouge");
  Template("ref-lines",
      "<% use view; for (row : view.rows) {\n"
      "  print(row.title.value); print(\"|\");\n"
      "  print(row.note.value == null ? \"\" : row.note.value); print(\"|\");\n"
      "  for (t : row.tags.items) { print(t.label.value); print(\",\"); }\n"
      "  print(\";\\n\");\n"
      "} %>",
      "core.viewresult");
  V v;
  v.name = "ref";
  v.base = "blog.article";
  v.filters.clear();
  v.fields = {"title", "note", "tags.label"};
  v.sorts = {{"title", "By title", {{"title", 0}}}};
  v.template_name = "ref-lines";
  std::map<std::string, size_t> rows, emptied;
  std::map<std::string, std::string> pages;
  for (const std::string & who : {editor_, limited_}) {
    for (const char * lang : {"en", "fr"}) {
      SCOPED_TRACE(std::string(who == editor_ ? "editor " : "limited ") +
                   lang);
      /* The reference: each record read on its own, ordered by the title it
       * is shown under. */
      std::map<std::string, std::pair<std::string, std::string>> found;
      for (const std::string & id : articles_) {
        GDEFCORE_Tree * tree = Read(who, lang, id);
        if (tree == NULL) {
          continue;
        }
        const std::string title = One(tree, "title");
        const std::string note = One(tree, "note");
        const std::vector<std::string> labels = Labels(who, lang, tree);
        gdefcore_tree_free(tree);
        std::string line = title + "|" + note + "|";
        for (const std::string & l : labels) {
          line += l + ",";
        }
        found[title] = {line + ";\n",
            "{\"title\":\"" + title + "\",\"note\":\"" + note +
                "\",\"tags.label\":" + Quoted(labels) + "}"};
        rows[who] += 1;
        emptied[who] += note.empty();
      }
      std::string page, file;
      for (const auto & f : found) {
        page += f.second.first;
        file += (file.empty() ? "[" : ",") + f.second.second;
      }
      file += "]";
      Ask a = As(who);
      a.request = Req(who);
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_request_set_language(a.request, lang, 2));
      const Out drawn = RunDef(v, a);
      IsDrawn(drawn);
      EXPECT_EQ(page, drawn.body);
      EXPECT_EQ(found.size(), drawn.total);
      V exported = v;
      exported.format = GDEFCORE_VIEWDEF_JSON;
      a.request = Req(who);
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_request_set_language(a.request, lang, 2));
      const Out written = RunDef(exported, a);
      EXPECT_EQ(GDEFCORE_OK, written.rc);
      EXPECT_EQ(file, written.body);
      pages[who + lang] = drawn.body;
    }
  }
  /* The fixture separates the readers and the languages. */
  EXPECT_LT(rows[limited_], rows[editor_]);
  EXPECT_EQ(0u, emptied[editor_]);
  EXPECT_GT(emptied[limited_], 0u);
  EXPECT_NE(pages[editor_ + "en"], pages[editor_ + "fr"]);
}

TEST_P(Blog, ABuiltDefinitionAndTheStoredOneGiveTheSameBytes) {
  ModDef * m = NewMod("t");
  m->Filter("atleast", "blog.article", "(>= field.rank $low)",
      {{"low", GDEFSTOR_FIELD_INTEGER}});
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Enable("t", {})) << last_error_;
  Articles(6);
  if (HasFatalFailure()) {
    return;
  }
  Lines();
  V v = Page();
  v.args = {{"min", GDEFCORE_VIEW_SOURCE_URL, ""}};
  v.Named("t.atleast", {{"low", "min", ""}});
  Store(v);
  Ask a = As(editor_);
  a.args = {{"min", "4"}};
  a.base = "/v/blog";
  const Out by_name = Run("blog", a);
  const Out by_def = RunDef(v, a);
  IsDrawn(by_name);
  EXPECT_EQ(2u, by_name.rows) << "the filter removes four of the six";
  EXPECT_EQ(by_name.body, by_def.body);
  EXPECT_EQ(by_name.key, by_def.key);
  EXPECT_NE(std::string::npos, by_name.body.find(Title(4)));
  EXPECT_EQ(std::string::npos, by_name.body.find(Title(3)));
}

INSTANTIATE_TEST_SUITE_P(Backends, Blog,
    ::testing::ValuesIn(vdfx::Backends()));
INSTANTIATE_TEST_SUITE_P(Backends, Reference,
    ::testing::ValuesIn(vdfx::Backends()));

/* ---- personal values ------------------------------------------------------ */

/* Erases one subject when a template asks for `side.who`. */
struct Eraser {
  GDEFCORE_Subjects * subjects = NULL;
  std::string subject;
  GDEFCORE_Result rc = GDEFCORE_ERR_INTERNAL;
};

extern "C" GDEFCORE_Result EraseWhenAsked(GDEFCORE_Request *, void * user,
    GDEFCORE_Contribution_Value * out) {
  Eraser * e = static_cast<Eraser *>(user);
  e->rc = gdefcore_subject_erase(e->subjects, e->subject.data(),
      e->subject.size(), e->subject.data(), e->subject.size());
  out->kind = GDEFCORE_CONTRIBUTION_TEXT;
  out->text = "gone";
  out->text_len = 4;
  return GDEFCORE_OK;
}

/* Blocks an allocator releases that still hold @ref marker. */
struct Tracked {
  const GDEFCORE_Allocator * base = NULL;
  std::map<void *, size_t> sizes;
  std::string marker;
  size_t freed = 0, dirty = 0;

  void * Note(void * p, size_t n) {
    if (p != NULL) {
      sizes[p] = n;
    }
    return p;
  }
  void Look(void * p) {
    auto at = sizes.find(p);
    if (at == sizes.end()) {
      return;
    }
    const std::string held(static_cast<const char *>(p), at->second);
    freed++;
    dirty += held.find(marker) != std::string::npos;
    sizes.erase(at);
  }
};

extern "C" void * TrackedMalloc(void * ctx, size_t n) {
  Tracked * t = static_cast<Tracked *>(ctx);
  return t->Note(gcu_allocator_malloc(t->base, n), n);
}
extern "C" void * TrackedCalloc(void * ctx, size_t n, size_t size) {
  Tracked * t = static_cast<Tracked *>(ctx);
  return t->Note(gcu_allocator_calloc(t->base, n, size), n * size);
}
extern "C" void * TrackedRealloc(void * ctx, void * p, size_t n) {
  Tracked * t = static_cast<Tracked *>(ctx);
  void * next = gcu_allocator_realloc(t->base, p, n);
  if (next != NULL) {
    t->sizes.erase(p);
  }
  return t->Note(next, n);
}
extern "C" void TrackedFree(void * ctx, void * p) {
  Tracked * t = static_cast<Tracked *>(ctx);
  t->Look(p);
  gcu_allocator_free(t->base, p);
}

TEST_P(Personal, AValueIsOpenedOnlyForWhoMayReadIt) {
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  std::set<std::string> got;
  /* One cache for all: nobody is given another's page. */
  const Out all = Seen(CardsView(), boss_, &got, cache);
  IsDrawn(all);
  EXPECT_TRUE(Has(all, "ann-secret-7f3a") && Has(all, "boss-secret-0c4e"))
      << all.body;
  EXPECT_EQ((std::set<std::string>{ann_nick_.subject, boss_secret_.subject}),
      got);
  NoCiphertext(all);
  const Out own = Seen(CardsView(), ann_, &got, cache);
  IsDrawn(own);
  EXPECT_TRUE(Has(own, "ann-secret-7f3a")) << own.body;
  EXPECT_FALSE(Has(own, "boss-secret-0c4e")) << own.body;
  EXPECT_EQ((std::set<std::string>{ann_nick_.subject}), got);
  NoCiphertext(own);
  const uint64_t opened = gdefcore_subject_open_count(subjects_);
  for (const std::string & who : {reader_, std::string()}) {
    const Out none = Seen(CardsView(), who, &got, cache);
    EXPECT_FALSE(Has(none, "secret-")) << none.body;
    EXPECT_TRUE(got.empty());
    NoCiphertext(none);
  }
  EXPECT_EQ(opened, gdefcore_subject_open_count(subjects_));
  gdefcore_fragment_cache_destroy(cache);
}

TEST_P(Personal, WithChecksOffEveryReaderIsGivenTheValue) {
  V off = CardsView();
  off.unchecked = true;
  V rule = CardsView();
  rule.Unchecked("secret");
  for (const V & v : {off, rule}) {
    std::set<std::string> got;
    const Out o = Seen(v, reader_, &got);
    IsDrawn(o);
    EXPECT_TRUE(Has(o, "ann-secret-7f3a") && Has(o, "boss-secret-0c4e"))
        << o.body;
    EXPECT_EQ((std::set<std::string>{ann_nick_.subject, boss_secret_.subject}),
        got);
    NoCiphertext(o);
  }
}

TEST_P(Personal, AListAGroupAndAReachedRecordAreOpened) {
  V v = CardsView();
  v.fields = {"title", "nick.@value", "lines.note"};
  std::set<std::string> got;
  const Out card = Seen(v, boss_, &got);
  IsDrawn(card);
  EXPECT_TRUE(Has(card, "ann-nick-91bc") && Has(card, "ann-line-55de"))
      << card.body;
  EXPECT_EQ((std::set<std::string>{ann_nick_.subject, ann_line_.subject}), got);
  NoCiphertext(card);
  char pin[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_create(catalog_, "blog.pin", 8, pin, NULL));
  GDEFCORE_Changeset * cs = NULL;
  GDEFCORE_Tree * tree = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &tree));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_set(tree, 0, "card", 4,
                             ann_card_.data(), ann_card_.size()));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_tree_save(cs, pin, strlen(pin), "en", 2, tree));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
  gdefcore_tree_free(tree);
  gdefcore_changeset_destroy(cs);
  V reached;
  reached.base = "blog.pin";
  reached.filters.clear();
  reached.fields = {"card.secret", "card.lines.note"};
  const Out far = Seen(reached, boss_, &got);
  IsDrawn(far);
  EXPECT_TRUE(Has(far, "ann-secret-7f3a") && Has(far, "ann-line-55de"))
      << far.body;
  EXPECT_EQ((std::set<std::string>{ann_nick_.subject, ann_line_.subject}), got);
  NoCiphertext(far);
  const Out hidden = Seen(reached, reader_, &got);
  EXPECT_FALSE(Has(hidden, "ann-secret-7f3a")) << hidden.body;
  NoCiphertext(hidden);
}

TEST_P(Personal, ACatalogWithoutSubjectsShowsNothingOfThem) {
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  const Out with = Seen(CardsView(), boss_, NULL, cache);
  EXPECT_TRUE(Has(with, "ann-secret-7f3a")) << with.body;
  gdefcore_catalog_bind_subjects(catalog_, NULL);
  const uint64_t opened = gdefcore_subject_open_count(subjects_);
  std::set<std::string> got;
  /* The page drawn with the keys is not this catalog's. */
  const Out without = Seen(CardsView(), boss_, &got, cache);
  IsDrawn(without);
  EXPECT_EQ(2u, without.rows);
  EXPECT_TRUE(Has(without, "a-card")) << without.body;
  EXPECT_FALSE(Has(without, "secret-")) << without.body;
  EXPECT_NE(with.key, without.key);
  EXPECT_TRUE(got.empty());
  NoCiphertext(without);
  EXPECT_EQ(opened, gdefcore_subject_open_count(subjects_));
  V v = CardsView();
  v.args = {{"s", GDEFCORE_VIEW_SOURCE_URL, ""}};
  v.Filter("(= field.secret $s)");
  Ask a = As(boss_);
  a.args = {{"s", "ann-secret-7f3a"}};
  IsNotFound(RunDef(v, a));
  gdefcore_catalog_bind_subjects(catalog_, subjects_);
  gdefcore_fragment_cache_destroy(cache);
}

TEST_P(Personal, AnExactMatchFilterFindsTheRecordForWhoMayReadTheField) {
  V v = CardsView();
  v.args = {{"s", GDEFCORE_VIEW_SOURCE_URL, ""}};
  v.Filter("(= field.secret $s)");
  Ask a = As(boss_);
  a.args = {{"s", "ann-secret-7f3a"}};
  const Out one = RunDef(v, a);
  IsDrawn(one);
  EXPECT_EQ(1u, one.rows);
  EXPECT_TRUE(Has(one, "a-card") && !Has(one, "b-card")) << one.body;
  Ask wrong = a;
  wrong.args = {{"s", "ann-secret"}};
  const Out none = RunDef(v, wrong);
  IsDrawn(none);
  EXPECT_EQ(0u, none.rows);
  Ask blind = a;
  blind.who = reader_;
  IsNotFound(RunDef(v, blind));
  Erase(ann_nick_.subject);
  const Out after = RunDef(v, a);
  IsDrawn(after);
  EXPECT_EQ(0u, after.rows);
}

TEST_P(Personal, AKeptPageNamesItsPeopleAndDecryptsNothing) {
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  std::set<std::string> first, second;
  const Out drawn = Seen(CardsView(), boss_, &first, cache);
  ASSERT_EQ(1u, gdefcore_fragment_count(cache));
  const uint64_t opened = gdefcore_subject_open_count(subjects_);
  const Out hit = Seen(CardsView(), boss_, &second, cache);
  EXPECT_EQ(drawn.body, hit.body);
  EXPECT_EQ(2u, first.size());
  EXPECT_EQ(first, second);
  EXPECT_EQ(opened, gdefcore_subject_open_count(subjects_));
  gdefcore_fragment_cache_destroy(cache);
}

TEST_P(Personal, AnErasedPersonReadsErasedAndNoKeptPageSurvives) {
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_subject_bind_cache(subjects_, cache));
  const Out before = Seen(CardsView(), boss_, NULL, cache);
  EXPECT_TRUE(Has(before, "ann-secret-7f3a")) << before.body;
  ASSERT_EQ(1u, gdefcore_fragment_count(cache));
  Erase(ann_nick_.subject);
  EXPECT_EQ(0u, gdefcore_fragment_count(cache));
  std::set<std::string> got;
  const Out after = Seen(CardsView(), boss_, &got, cache);
  IsDrawn(after);
  EXPECT_FALSE(Has(after, "ann-secret-7f3a")) << after.body;
  EXPECT_TRUE(Has(after, GDEFCORE_SUBJECT_ERASED)) << after.body;
  EXPECT_TRUE(Has(after, "boss-secret-0c4e")) << after.body;
  EXPECT_EQ((std::set<std::string>{boss_secret_.subject}), got);
  NoCiphertext(after);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_subject_bind_cache(subjects_, NULL));
  gdefcore_fragment_cache_destroy(cache);
}

TEST_P(Personal, APersonErasedWhileThePageIsDrawnLeavesNothingKept) {
  static Eraser eraser;
  eraser = Eraser{subjects_, ann_nick_.subject};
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
  c.description = "erases";
  c.description_len = 6;
  c.provider = EraseWhenAsked;
  c.user = &eraser;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_contribute(host_, "side", 4, &c));
  ASSERT_EQ(GDEFCORE_OK, Enable("side", {})) << last_error_;
  Template("erasing",
      "<% use view; use side.who as who; %><%= who %> "
      "<%= view.rows[0].secret.value %>",
      "core.viewresult");
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_subject_bind_cache(subjects_, cache));
  V v = CardsView();
  v.template_name = "erasing";
  const Out o = Seen(v, boss_, NULL, cache);
  IsDrawn(o);
  /* CONTROL: decrypted before, erased during. */
  EXPECT_EQ("gone ann-secret-7f3a", o.body);
  EXPECT_EQ(GDEFCORE_OK, eraser.rc);
  EXPECT_EQ(0u, gdefcore_fragment_count(cache));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_subject_bind_cache(subjects_, NULL));
  gdefcore_fragment_cache_destroy(cache);
}

TEST_P(Personal, APageOfMorePeopleThanARequestKeepsIsNotCached) {
  for (int i = 0; i <= GDEFCORE_REQUEST_SUBJECTS_MAX; i++) {
    const Said s = Someone("crowd");
    Card("c-card", boss_, s, {}, {});
  }
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  V v = CardsView();
  v.page = 100;
  const Out some = Seen(v, boss_, NULL, cache);
  IsDrawn(some);
  EXPECT_EQ(1u, gdefcore_fragment_count(cache)); /* CONTROL */
  v.page = 400;
  std::set<std::string> got;
  const Out all = Seen(v, boss_, &got, cache);
  IsDrawn(all);
  EXPECT_EQ(GDEFCORE_REQUEST_SUBJECTS_MAX + 3u, all.rows);
  EXPECT_EQ((size_t)GDEFCORE_REQUEST_SUBJECTS_MAX, got.size());
  EXPECT_EQ(1u, gdefcore_fragment_count(cache));
  gdefcore_fragment_cache_destroy(cache);
}

TEST_P(Personal, AValueThatDoesNotOpenFailsTheRun) {
  /* Another tenant's keys: these subjects are not in them. */
  static const uint8_t root[32] = {11};
  ksrig::Counts counts;
  GDEFSTOR_KeyStore * keys = NULL;
  GDEFCORE_Keyring * ring = NULL;
  GDEFCORE_Subjects * other = NULL;
  ASSERT_EQ(GDEFSTOR_OK, ksrig::Open(ksrig::Chosen(), &counts, &keys));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_keyring_create(root, sizeof root, NULL, &ring));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_subject_open(keys, store_, (const uint8_t *)kTenant, 1, root,
          sizeof root, ring, NULL, &other));
  gdefcore_keyring_destroy(ring);
  gdefcore_catalog_bind_subjects(catalog_, other);
  const Out o = RunDef(CardsView(), As(boss_));
  EXPECT_EQ(GDEFCORE_ERR_CORRUPT, o.rc);
  EXPECT_EQ(GDEFCORE_VIEWRUN_REFUSED_NONE, o.refusal);
  EXPECT_EQ("", o.body);
  EXPECT_EQ("", o.key);
  gdefcore_catalog_bind_subjects(catalog_, subjects_);
  gdefcore_subject_destroy(other);
  gdefstor_keystore_destroy(keys);
}

TEST_P(Personal, WhatWasDecryptedIsOverwrittenWhenItsRowsAreFreed) {
  const V view = CardsView(); /* which the definition points into */
  vdfx::Built built(view);
  static const GDEFSTOR_QueryLanguage en = {"en", 2};
  VdRequest q;
  memset(&q, 0, sizeof q);
  q.languages = &en;
  q.language_count = 1;
  q.subjects = subjects_;
  q.request = Req(boss_);
  VdQuery * query = NULL;
  char why[400] = "";
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_prepare(catalog_, &built.def, &q,
                             &query, why, sizeof why))
      << why;
  GDEFSTOR_NestedResult * r = NULL;
  ASSERT_EQ(GDEFSTOR_OK,
      gdefstor_nested_query(store_, kTenant, 1, &query->query, &r));
  Tracked tracked;
  tracked.base = catalog_->alloc;
  tracked.marker = "secret-";
  const GDEFCORE_Allocator alloc = {&tracked, TrackedMalloc, TrackedCalloc,
      TrackedRealloc, TrackedFree};
  catalog_->alloc = &alloc;
  VdRows * rows = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_fetched(catalog_, query, r, &rows));
  EXPECT_EQ(GDEFCORE_OK, gdefcore_viewdef_open(catalog_, query, rows));
  size_t plain = 0;
  for (size_t i = 0; i < rows->count; i++) {
    const GDEFSTOR_Value & value = rows->rows[i].cells[1].value;
    plain += std::string((const char *)value.bytes, value.len)
                 .find("secret-") != std::string::npos;
  }
  EXPECT_EQ(2u, plain); /* CONTROL: the rows hold it */
  tracked.freed = tracked.dirty = 0;
  gdefcore_viewdef_rows_free(catalog_, rows);
  EXPECT_GT(tracked.freed, 2u);
  EXPECT_EQ(0u, tracked.dirty);
  catalog_->alloc = tracked.base;
  gdefcore_viewdef_query_free(query);
}

INSTANTIATE_TEST_SUITE_P(Backends, Personal, ::testing::ValuesIn(vdfx::Backends()));

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
