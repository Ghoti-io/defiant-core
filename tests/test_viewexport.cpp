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
 * A view run that writes a file: who may, which rows leave, what a CSV and a
 * JSON file hold, and that no cell of a CSV file is a formula.
 * Real-source plants are in tools/check-viewrun.sh, and each names the test
 * here that fails.
 */

#include "viewrun_fixture.h"

namespace {

using namespace vrfx;

const char kOverBudget[] =
    "The view returns more rows than the site allows in one run.";

class ViewExport : public ViewRun {
 protected:
  std::string exporter_, taggy_, bare_, partial_;

  void SetUp() override {
    ViewRun::SetUp();
    if (HasFatalFailure()) {
      return;
    }
    Declare(Perm("Export blog.post", "export", GDEFCORE_ACCESS_ANY,
        "blog.post"));
    Declare(Perm("Export blog.tag", "export", GDEFCORE_ACCESS_ANY,
        "blog.tag"));
    Declare(Perm("Export first", "export", 0, "blog.post", NULL,
        "(= field.title \"first\")"));
    Role("exporter");
    Role("taggy");
    Role("bare");
    Role("partial");
    for (const char * who : {"exporter", "taggy", "partial"}) {
      Grant(who, "Read blog.tag");
      Grant(who, "Read blog.post");
    }
    Grant("exporter", "Export blog.post");
    Grant("taggy", "Export blog.tag");
    Grant("bare", "Export blog.post");
    Grant("partial", "Export first");
    Grant("boss", "Export blog.post");
    exporter_ = Principal("exporter");
    taggy_ = Principal("taggy");
    bare_ = Principal("bare");
    partial_ = Principal("partial");
  }

  /* The two posts and their tags, as a file. */
  static V File(int format = GDEFCORE_VIEWDEF_CSV) {
    V v = Posts();
    v.format = format;
    return v;
  }

  static void IsFile(const Out & o, int format) {
    EXPECT_EQ(GDEFCORE_OK, o.rc);
    EXPECT_EQ(GDEFCORE_VIEWRUN_REFUSED_NONE, o.refusal);
    EXPECT_EQ(format, o.format);
    EXPECT_EQ("", o.key);
  }

  static size_t Count(const std::string & body, const std::string & text) {
    size_t n = 0;
    for (size_t at = body.find(text); at != std::string::npos;
        at = body.find(text, at + text.size())) {
      n++;
    }
    return n;
  }
};

const char kBothCsv[] =
    "title,tags.label\r\n"
    "first,\"blue, red\"\r\n"
    "second,red\r\n";

TEST_P(ViewExport, ACsvAndAJsonFileHoldTheRowsAndTheirLists) {
  Store(File());
  const Out csv = Run("posts", As(exporter_));
  IsFile(csv, GDEFCORE_VIEWRUN_CSV);
  EXPECT_EQ(kBothCsv, csv.body);
  EXPECT_EQ(2u, csv.rows);
  EXPECT_EQ(2u, csv.total);
  const Out json = RunDef(File(GDEFCORE_VIEWDEF_JSON), As(exporter_));
  IsFile(json, GDEFCORE_VIEWRUN_JSON);
  EXPECT_EQ("[{\"title\":\"first\",\"tags.label\":[\"blue\",\"red\"]},"
            "{\"title\":\"second\",\"tags.label\":[\"red\"]}]",
      json.body);
  /* Nothing at all. */
  V none = File();
  none.args = {{"n", GDEFCORE_VIEW_SOURCE_URL, ""}};
  none.Filter("(= field.title $n)");
  EXPECT_EQ("title,tags.label\r\n", RunDef(none, As(exporter_)).body);
  none.format = GDEFCORE_VIEWDEF_JSON;
  EXPECT_EQ("[]", RunDef(none, As(exporter_)).body);
}

TEST_P(ViewExport, AnEmptyValueAloneOnItsRowIsStillARow) {
  Make("blog.post", {{"title", {"third"}}, {"hidden", {"h"}}});
  V one = File();
  one.fields = {"hidden"};
  one.lists.clear();
  one.sorts = {{"title", "", {{"title", 0}}}};
  Ask a = As(exporter_);
  const Out bare = RunDef(one, a);
  IsFile(bare, GDEFCORE_VIEWRUN_CSV);
  /* The exporter may not read `hidden`, so each of the three is empty. */
  EXPECT_EQ("hidden\r\n\"\"\r\n\"\"\r\n\"\"\r\n", bare.body);
  /* A list with no item, alone. */
  one.fields = {"tags.label"};
  one.lists = {{"tags", 0, {{"label", 0}}, "", 0}};
  EXPECT_EQ("tags.label\r\n\"blue, red\"\r\nred\r\n\"\"\r\n",
      RunDef(one, a).body);
  /* With a second column the comma says it, and nothing is quoted. */
  one.fields = {"title", "hidden"};
  one.lists.clear();
  EXPECT_EQ("title,hidden\r\nfirst,\r\nsecond,\r\nthird,\r\n",
      RunDef(one, a).body);
}

TEST_P(ViewExport, EveryMatchIsWrittenOnceAndTheFormulaGuardHolds) {
  /* What is stored, and the CSV field it is written as. */
  const std::vector<std::pair<std::string, std::string>> cases = {
      {"=1+1", "\"'=1+1\""},
      {"+1", "\"'+1\""},
      {"-1", "\"'-1\""},
      {"@x", "\"'@x\""},
      {"\tx", "\"'\tx\""},
      {"\rx", "\"'\rx\""},
      {"\n=1", "\"'\n'=1\""},
      {"\xef\xbc\x9d" "1", "\"'\xef\xbc\x9d" "1\""},
      {"\xef\xbc\x8b" "1", "\"'\xef\xbc\x8b" "1\""},
      {"\xef\xbc\x8d" "1", "\"'\xef\xbc\x8d" "1\""},
      {"\xef\xbc\xa0" "1", "\"'\xef\xbc\xa0" "1\""},
      {"\xef\xbb\xbf=1", "\"'\xef\xbb\xbf=1\""},
      /* Inside a field, for a reader that splits elsewhere. */
      {"x;=2", "\"x;'=2\""},
      {"x;\"=2\"", "\"x;'\"\"=2\"\"\""},
      {"a\t-3", "\"a\t'-3\""},
      {"a\n@4", "\"a\n'@4\""},
      {"a\r+5", "\"a\r'+5\""},
      {"a;\xef\xbc\x9d" "6", "\"a;'\xef\xbc\x9d" "6\""},
      /* Quoted, with nothing added. */
      {"a;b", "\"a;b\""},
      {"c\td", "\"c\td\""},
      {"comma, \"q\"", "\"comma, \"\"q\"\"\""},
      /* Left alone. */
      {"1=1", "1=1"},
      {" =1", " =1"},
      {"<b>&</b>", "<b>&</b>"},
  };
  std::string expected = "\"'-a\",rank\r\n";
  for (size_t i = 0; i < cases.size(); i++) {
    const std::string rank = std::to_string(10 + i);
    Make("blog.post", {{"title", {cases[i].first}}, {"rank", {rank}}});
    expected += cases[i].second + "," + rank + "\r\n";
  }
  V v;
  v.base = "blog.post";
  v.filters.clear();
  v.Filter("(>= field.rank 10)");
  v.fields = {"title", "rank"};
  v.labels = {"-a"};
  v.sorts = {{"rank", "By rank", {{"rank", 0}}}};
  v.format = GDEFCORE_VIEWDEF_CSV;
  v.page = 5;
  Ask third = As(exporter_);
  third.page = 3;
  const Out o = RunDef(v, third);
  IsFile(o, GDEFCORE_VIEWRUN_CSV);
  EXPECT_EQ(expected, o.body);
  EXPECT_EQ(cases.size(), o.rows);
  EXPECT_EQ(cases.size(), o.total);
  /* CONTROL: as a page it is paged. */
  GDEFCORE_ViewRun_Result r = {};
  r.size = sizeof r;
  vdfx::Built b(v);
  GDEFCORE_ViewRun_Options options = {};
  options.size = sizeof options;
  options.as_page = 1;
  options.page = 2;
  const Out page = Take(gdefcore_viewrun_def(catalog_, Req(reader_), &b.def,
                            &options, &r),
      &r);
  IsDrawn(page);
  EXPECT_EQ(5u, page.rows);
  EXPECT_EQ(cases.size(), page.total);
}

TEST_P(ViewExport, ALabelOrAJoinedListCannotStartAFormula) {
  const std::string a = Make("blog.tag", {{"label", {"=a"}}});
  const std::string b = Make("blog.tag", {{"label", {"b;=c"}}});
  Make("blog.post", {{"title", {"tagged"}}, {"tags", {a, b}}});
  V v;
  v.base = "blog.post";
  v.filters.clear();
  v.Filter("(= field.title \"tagged\")");
  v.fields = {"tags.label", "title"};
  v.labels = {"", "@head"};
  v.format = GDEFCORE_VIEWDEF_CSV;
  EXPECT_EQ("tags.label,\"'@head\"\r\n\"'=a, b;'=c\",tagged\r\n",
      RunDef(v, As(exporter_)).body);
}

TEST_P(ViewExport, AJsonFileEscapesWhatAPageCouldRead) {
  Make("blog.post", {{"title", {"q\"b\\<s>&\n\x7f" "e"}}, {"rank", {"9"}}});
  V v;
  v.base = "blog.post";
  v.filters.clear();
  v.Filter("(= field.rank 9)");
  v.fields = {"title", "tags.label", "hidden"};
  v.labels = {"<k>"};
  v.format = GDEFCORE_VIEWDEF_JSON;
  EXPECT_EQ("[{\"\\u003ck\\u003e\":"
            "\"q\\\"b\\\\\\u003cs\\u003e\\u0026\\u000a\\u007fe\","
            "\"tags.label\":[],\"hidden\":\"\"}]",
      RunDef(v, As(exporter_)).body);
}

TEST_P(ViewExport, AFieldTheReaderMayNotReadIsEmptyInTheFile) {
  Make("blog.post",
      {{"title", {"third"}}, {"hidden", {"s3cret"}}, {"rank", {"3"}}});
  V v;
  v.base = "blog.post";
  v.filters.clear();
  v.Filter("(= field.rank 3)");
  v.fields = {"title", "hidden"};
  v.format = GDEFCORE_VIEWDEF_CSV;
  EXPECT_EQ("title,hidden\r\nthird,\r\n", RunDef(v, As(exporter_)).body);
  EXPECT_EQ("title,hidden\r\nthird,s3cret\r\n", RunDef(v, As(boss_)).body);
}

TEST_P(ViewExport, OnlyACapThatIsStatedCutsAList) {
  /* More of them refer to the first post than a page's list shows. */
  for (int i = 0; i < 101; i++) {
    Make("blog.post",
        {{"title", {"t" + std::to_string(1000 + i)}}, {"related", {p0_}}});
  }
  V v;
  v.base = "blog.post";
  v.filters.clear();
  v.Filter("(= field.title \"first\")");
  v.fields = {"title", "<blog.post:related>.title"};
  v.format = GDEFCORE_VIEWDEF_CSV;
  const Out all = RunDef(v, As(exporter_));
  IsFile(all, GDEFCORE_VIEWRUN_CSV);
  EXPECT_EQ(101u, Count(all.body, "t1"));
  /* The budget counts the row and its 101 items, and refuses. */
  ASSERT_EQ(GDEFCORE_OK, Budget("102"));
  EXPECT_EQ(101u, Count(RunDef(v, As(exporter_)).body, "t1"));
  ASSERT_EQ(GDEFCORE_OK, Budget("101"));
  IsOverBudget(RunDef(v, As(exporter_)), kOverBudget);
  Ask less = As(exporter_);
  ASSERT_EQ(GDEFCORE_OK, Budget("10000"));
  less.row_budget = 50;
  IsOverBudget(RunDef(v, less), kOverBudget);
  v.lists = {{"<blog.post:related>", 2, {}, "", 0}};
  EXPECT_EQ(2u, Count(RunDef(v, As(exporter_)).body, "t1"));
  Ask three = As(exporter_);
  three.list_cap = 3;
  EXPECT_EQ(3u, Count(RunDef(v, three).body, "t1"));
}

TEST_P(ViewExport, AGrantOnAnotherTypeIsNoGrant) {
  Store(File());
  IsFile(Run("posts", As(exporter_)), GDEFCORE_VIEWRUN_CSV);
  /* CONTROL: this reader reads the view as a page. */
  Ask taggy = As(taggy_);
  const Out refused = Run("posts", taggy);
  IsNotFound(refused);
  Options options;
  Fill(taggy, &options);
  options.o.as_page = 1;
  GDEFCORE_ViewRun_Result r = {};
  r.size = sizeof r;
  IsDrawn(Take(gdefcore_viewrun(catalog_, Req(taggy_), "posts", 5,
                   &options.o, &r),
      &r));
  IsNotFound(RunDef(File(GDEFCORE_VIEWDEF_JSON), As(taggy_)));
}

TEST_P(ViewExport, WithoutTheGrantItIsAMissingViewWithChecksOnOrOff) {
  Store(File());
  for (const std::string & who : {reader_, std::string()}) {
    const Out denied = Run("posts", As(who));
    const Out missing = Run("postz", As(who));
    IsNotFound(denied);
    IsNotFound(missing);
    EXPECT_EQ(missing.rc, denied.rc);
    EXPECT_EQ(missing.refusal, denied.refusal);
    EXPECT_EQ(missing.text, denied.text);
    EXPECT_EQ(missing.format, denied.format);
  }
  V off = File();
  off.unchecked = true;
  IsNotFound(RunDef(off, As(reader_)));
  IsNotFound(RunDef(off, As(taggy_)));
  /* With checks off the grant alone opens every row. */
  EXPECT_EQ(kBothCsv, RunDef(off, As(bare_)).body);
  /* With checks on it reads nothing. */
  const Out checked = RunDef(File(), As(bare_));
  IsFile(checked, GDEFCORE_VIEWRUN_CSV);
  EXPECT_EQ("title,tags.label\r\n", checked.body);
  /* Nor does a budget tell who may not export that the view is there. */
  ASSERT_EQ(GDEFCORE_OK, Budget("1"));
  IsNotFound(Run("posts", As(reader_)));
  IsOverBudget(Run("posts", As(exporter_)), kOverBudget);
}

TEST_P(ViewExport, OnlyExportableRowsLeave) {
  const Out mine = RunDef(File(), As(partial_));
  IsFile(mine, GDEFCORE_VIEWRUN_CSV);
  /* The tags of an exported row are its cells, under `read` alone. */
  EXPECT_EQ("title,tags.label\r\nfirst,\"blue, red\"\r\n", mine.body);
  EXPECT_EQ(1u, mine.rows);
  EXPECT_EQ(1u, mine.total);
  V off = File();
  off.unchecked = true;
  EXPECT_EQ(kBothCsv, RunDef(off, As(partial_)).body);
  /* A page is under `read` alone. */
  const Out page = RunDef(Posts(), As(partial_));
  IsDrawn(page);
  EXPECT_EQ(2u, page.rows);
}

TEST_P(ViewExport, AFileIsNeverCached) {
  Store(File());
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  Ask a = As(exporter_);
  a.cache = cache;
  a.request = Req(exporter_);
  const Out first = Run("posts", a);
  IsFile(first, GDEFCORE_VIEWRUN_CSV);
  EXPECT_EQ(0u, gdefcore_fragment_count(cache));
  EXPECT_EQ(0, gdefcore_request_cacheable(a.request));
  gdefcore_fragment_cache_destroy(cache);
}

TEST_P(ViewExport, TheFormatIsStoredAndTwoJsonColumnsNeedTwoLabels) {
  Store(File(GDEFCORE_VIEWDEF_JSON));
  GDEFCORE_ViewDef * def = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_get(catalog_, "posts", 5, &def));
  EXPECT_EQ(GDEFCORE_VIEWDEF_JSON, def->format);
  gdefcore_viewdef_def_free(def);
  IsFile(Run("posts", As(exporter_)), GDEFCORE_VIEWRUN_JSON);

  std::set<std::string> explained;
  for (int format : {GDEFCORE_VIEWDEF_PAGE, GDEFCORE_VIEWDEF_CSV,
           GDEFCORE_VIEWDEF_JSON}) {
    const V v = File(format);
    vdfx::Built b(v);
    char * text = NULL;
    size_t len = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_explain(catalog_, &b.def, &text,
                               &len, NULL, 0));
    explained.insert(std::string(text, len));
    gdefcore_text_free(catalog_, text);
  }
  EXPECT_EQ(3u, explained.size());

  /* A label given twice, and one that is another column's path. */
  for (const std::vector<std::string> & labels :
      {std::vector<std::string>{"n", "n"},
          std::vector<std::string>{"", "title"}}) {
    V v;
    v.base = "blog.post";
    v.filters.clear();
    v.fields = {"title", "rank"};
    v.labels = labels;
    v.format = GDEFCORE_VIEWDEF_JSON;
    {
      vdfx::Built b(v);
      char why[200] = "";
      EXPECT_EQ(GDEFCORE_ERR_INVALID,
          gdefcore_viewdef_validate(catalog_, &b.def, why, sizeof why));
      EXPECT_NE(std::string::npos, std::string(why).find("JSON cannot hold"))
          << why;
      GDEFCORE_Changeset * cs = NULL;
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
      EXPECT_NE(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &b.def));
      gdefcore_changeset_destroy(cs);
    }
    IsNotFound(RunDef(v, As(exporter_)));
    /* CONTROL: a CSV header may repeat. */
    v.format = GDEFCORE_VIEWDEF_CSV;
    IsFile(RunDef(v, As(exporter_)), GDEFCORE_VIEWRUN_CSV);
  }
  V bad = File(3);
  vdfx::Built b(bad);
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_viewdef_validate(catalog_, &b.def, NULL, 0));
}

/* A value template is not run yet, and a column that names one is not written
 * without it. */
TEST_P(ViewExport, AColumnWithAValueTemplateIsNotWrittenWithoutIt) {
  for (int format : {GDEFCORE_VIEWDEF_CSV, GDEFCORE_VIEWDEF_JSON}) {
    V v = File(format);
    IsFile(RunDef(v, As(exporter_)), format == GDEFCORE_VIEWDEF_CSV
            ? GDEFCORE_VIEWRUN_CSV : GDEFCORE_VIEWRUN_JSON);
    v.values = {"", "up"};
    const Out o = RunDef(v, As(exporter_));
    EXPECT_EQ(GDEFCORE_ERR_UNSUPPORTED, o.rc);
    EXPECT_EQ("", o.body);
  }
}

TEST_P(ViewExport, TheKitGrantsTheAdministratorExportOfItsPosts) {
  Make("site.post", {{"title", {"kit post"}}, {"body", {"text"}}});
  V v;
  v.base = "site.post";
  v.fields = {"title"};
  v.format = GDEFCORE_VIEWDEF_CSV;
  const Out o = RunDef(v, As(Principal("admin")));
  IsFile(o, GDEFCORE_VIEWRUN_CSV);
  EXPECT_EQ("title\r\nkit post\r\n", o.body);
  /* A visitor reads posts and takes none. */
  IsNotFound(RunDef(v, As(std::string())));
}

INSTANTIATE_TEST_SUITE_P(Backends, ViewExport, ::testing::ValuesIn(vdfx::Backends()));

/* ---- personal values ------------------------------------------------------ */

class ViewExportPersonal : public Personal {
 protected:
  void SetUp() override {
    Personal::SetUp();
    if (HasFatalFailure()) {
      return;
    }
    Declare(Perm("Export blog.card", "export", GDEFCORE_ACCESS_ANY,
        "blog.card"));
    for (const char * who : {"owner", "boss", "reader"}) {
      Grant(who, "Export blog.card");
    }
  }

  static V CardsFile(int format = GDEFCORE_VIEWDEF_JSON) {
    V v = CardsView();
    v.format = format;
    return v;
  }

  static std::string Rows(const std::string & a, const std::string & b) {
    return "[{\"title\":\"a-card\",\"secret\":\"" + a +
           "\"},{\"title\":\"b-card\",\"secret\":\"" + b + "\"}]";
  }
};

TEST_P(ViewExportPersonal, AValueIsWrittenOnlyForWhoMayReadIt) {
  std::set<std::string> got;
  EXPECT_EQ(Rows("ann-secret-7f3a", "boss-secret-0c4e"),
      Seen(CardsFile(), boss_, &got).body);
  EXPECT_EQ((std::set<std::string>{ann_nick_.subject, boss_secret_.subject}),
      got);
  EXPECT_EQ(Rows("ann-secret-7f3a", ""), Seen(CardsFile(), ann_, &got).body);
  EXPECT_EQ((std::set<std::string>{ann_nick_.subject}), got);
  EXPECT_EQ(Rows("", ""), Seen(CardsFile(), reader_, &got).body);
  EXPECT_TRUE(got.empty());
  V v = CardsFile(GDEFCORE_VIEWDEF_CSV);
  v.fields = {"title", "nick.@value", "lines.note"};
  EXPECT_EQ("title,nick.@value,lines.note\r\n"
            "a-card,ann-nick-91bc,ann-line-55de\r\n"
            "b-card,,\r\n",
      Seen(v, boss_, &got).body);
  EXPECT_EQ((std::set<std::string>{ann_nick_.subject, ann_line_.subject}), got);
  Erase(ann_nick_.subject);
  EXPECT_EQ(Rows(GDEFCORE_SUBJECT_ERASED, "boss-secret-0c4e"),
      Seen(CardsFile(), boss_, &got).body);
  EXPECT_EQ((std::set<std::string>{boss_secret_.subject}), got);
  gdefcore_catalog_bind_subjects(catalog_, NULL);
  EXPECT_EQ(Rows("", ""), Seen(CardsFile(), boss_, &got).body);
  EXPECT_TRUE(got.empty());
}

TEST_P(ViewExportPersonal, APersonsValueIsGuardedAsAnyOther) {
  Card("c-card", boss_, Someone("=boss()"), {}, {});
  const Out o = Seen(CardsFile(GDEFCORE_VIEWDEF_CSV), boss_, NULL);
  EXPECT_NE(std::string::npos, o.body.find("c-card,\"'=boss()\"\r\n"))
      << o.body;
}

INSTANTIATE_TEST_SUITE_P(Backends, ViewExportPersonal,
    ::testing::ValuesIn(vdfx::Backends()));

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
