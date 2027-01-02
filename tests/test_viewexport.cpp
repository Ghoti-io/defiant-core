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

typedef std::vector<std::string> Strings;
typedef std::vector<Strings> Records;

/* RFC 4180, lines ending CR LF. */
Records ReadCsv(const std::string & s) {
  Records out;
  Strings record;
  std::string field;
  bool quoted = false;
  for (size_t i = 0; i < s.size(); i++) {
    const char c = s[i];
    if (quoted) {
      if (c != '"') {
        field += c;
      } else if (i + 1 < s.size() && s[i + 1] == '"') {
        field += '"';
        i++;
      } else {
        quoted = false;
      }
    } else if (c == '"' && field.empty()) {
      quoted = true;
    } else if (c == ',') {
      record.push_back(field);
      field.clear();
    } else if (c == '\r' && i + 1 < s.size() && s[i + 1] == '\n') {
      record.push_back(field);
      field.clear();
      out.push_back(record);
      record.clear();
      i++;
    } else {
      EXPECT_NE('"', c) << "a quote in an unquoted field";
      field += c;
    }
  }
  EXPECT_FALSE(quoted);
  EXPECT_TRUE(field.empty() && record.empty()) << "no final CR LF";
  return out;
}

/* Every string of a JSON text, keys and values, in order. */
Strings ReadJson(const std::string & s) {
  Strings out;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] != '"') {
      EXPECT_NE(std::string::npos, std::string("[]{},:").find(s[i])) << s[i];
      continue;
    }
    std::string text;
    for (i++; i < s.size() && s[i] != '"'; i++) {
      EXPECT_LE(0x20, (unsigned char)s[i] >= 0x80 ? 0x20 : s[i]);
      if (s[i] != '\\') {
        text += s[i];
      } else if (s[i + 1] == 'u') {
        text += (char)std::stoi(s.substr(i + 2, 4), nullptr, 16);
        i += 5;
      } else {
        text += s[++i];
      }
    }
    out.push_back(text);
  }
  return out;
}

/* A contributed variable. */
struct Said {
  GDEFCORE_Result result = GDEFCORE_OK;
};

extern "C" GDEFCORE_Result Say(GDEFCORE_Request *, void * user,
    GDEFCORE_Contribution_Value * out) {
  out->kind = GDEFCORE_CONTRIBUTION_TEXT;
  out->text = "someone";
  out->text_len = 7;
  return static_cast<Said *>(user)->result;
}

class ViewExport : public ViewRun {
 protected:
  std::string exporter_, taggy_, bare_, partial_;

  /* A type with a value of each kind the formats were for; `note` is read
   * only with a grant of its own. */
  void DefineTypes() override {
    ViewRun::DefineTypes();
    GDEFCORE_Field note = gfx::Field("note");
    note.translatable = 1;
    Define("blog.fmt",
        {gfx::Field("title"), Typed("rank", GDEFSTOR_FIELD_INTEGER),
            Typed("featured", GDEFSTOR_FIELD_BOOLEAN),
            Typed("at", GDEFSTOR_FIELD_DATETIME),
            Typed("words", GDEFSTOR_FIELD_TEXT, 1), note});
  }

  /* Published records of @p type, 500 to a changeset. */
  void MakeMany(const char * type, const std::vector<Content> & all) {
    for (size_t from = 0; from < all.size(); from += 500) {
      GDEFCORE_Changeset * cs = NULL;
      std::vector<GDEFCORE_Tree *> trees;
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
      for (size_t i = from; i < all.size() && i < from + 500; i++) {
        char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
        GDEFCORE_Tree * tree = NULL;
        ASSERT_EQ(GDEFCORE_OK,
            gdefcore_entity_create(catalog_, type, strlen(type), id, NULL));
        ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &tree));
        trees.push_back(tree);
        for (const auto & f : all[i]) {
          for (const std::string & value : f.second) {
            size_t item = 0;
            if (f.first == "words") {
              ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_add(tree, 0, f.first.data(),
                                         f.first.size(), 0, &item));
              ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_set(tree, item, NULL, 0,
                                         value.data(), value.size()));
            } else {
              ASSERT_EQ(GDEFCORE_OK,
                  gdefcore_tree_set(tree, 0, f.first.data(), f.first.size(),
                      value.data(), value.size()));
            }
          }
        }
        ASSERT_EQ(GDEFCORE_OK,
            gdefcore_tree_save(cs, id, strlen(id), "en", 2, tree));
      }
      ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
      for (GDEFCORE_Tree * tree : trees) {
        gdefcore_tree_free(tree);
      }
      gdefcore_changeset_destroy(cs);
    }
  }

  /* The French of @p field of the record @p id. */
  void Translate(const std::string & id, const char * field,
      const std::string & text) {
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Tree * tree = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &tree));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_set(tree, 0, field, strlen(field),
                               text.data(), text.size()));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_tree_save(cs, id.data(), id.size(), "fr", 2, tree));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_tree_free(tree);
    gdefcore_changeset_destroy(cs);
  }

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
    Declare(Perm("Read blog.fmt", "read", GDEFCORE_ACCESS_ANY, "blog.fmt"));
    Declare(Perm("Read blog.note", "read", GDEFCORE_ACCESS_ANY, "blog.fmt",
        "note"));
    Declare(Perm("Export blog.fmt", "export", GDEFCORE_ACCESS_ANY,
        "blog.fmt"));
    Role("exporter");
    Role("taggy");
    Role("bare");
    Role("partial");
    for (const char * who : {"exporter", "taggy", "partial"}) {
      Grant(who, "Read blog.tag");
      Grant(who, "Read blog.post");
    }
    for (const char * who : {"exporter", "boss"}) {
      Grant(who, "Read blog.fmt");
      Grant(who, "Export blog.fmt");
    }
    Grant("boss", "Read blog.note");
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

/* ---- value templates ------------------------------------------------------ */

/* What a file of one column per template gives back when it is read. */
TEST_P(ViewExport, ATemplateChangesOneColumnAndItsResultStaysInert) {
  const std::string hostile = "=1+1 a\"b\r\n<b>&";
  Template("hostile",
      "<% use cell; %>=1+1 a\"b<%= \"\\r\\n\" %><b>&", "core.viewvalue");
  V v = File();
  v.fields = {"title", "rank"};
  v.lists.clear();
  v.values = {"", "hostile"};
  const Out csv = RunDef(v, As(exporter_));
  IsFile(csv, GDEFCORE_VIEWRUN_CSV);
  EXPECT_EQ((Records{{"title", "rank"}, {"first", "'" + hostile},
                {"second", "'" + hostile}}),
      ReadCsv(csv.body));
  v.format = GDEFCORE_VIEWDEF_JSON;
  const Out json = RunDef(v, As(exporter_));
  IsFile(json, GDEFCORE_VIEWRUN_JSON);
  EXPECT_EQ((Strings{"title", "first", "rank", hostile, "title", "second",
                "rank", hostile}),
      ReadJson(json.body));
  EXPECT_EQ(std::string::npos, json.body.find('<')) << json.body;
  EXPECT_EQ(std::string::npos, json.body.find("&lt;")) << json.body;
}

/* A list keeps its shape item by item, and is one string taken whole. */
TEST_P(ViewExport, AListKeepsItsShapeOnlyTakenItemByItem) {
  Make("blog.post", {{"title", {"third"}}, {"rank", {"3"}}});
  Template("up", "<% use cell; use upper; %><%= upper(cell.value) %>",
      "core.viewvalue");
  V v = File(GDEFCORE_VIEWDEF_JSON);
  v.values = {"", "up"};
  v.each = {0, 1};
  EXPECT_EQ("[{\"title\":\"first\",\"tags.label\":[\"BLUE\",\"RED\"]},"
            "{\"title\":\"second\",\"tags.label\":[\"RED\"]},"
            "{\"title\":\"third\",\"tags.label\":[]}]",
      RunDef(v, As(exporter_)).body);
  v.format = GDEFCORE_VIEWDEF_CSV;
  EXPECT_EQ("title,tags.label\r\nfirst,\"BLUE, RED\"\r\nsecond,RED\r\n"
            "third,\r\n",
      RunDef(v, As(exporter_)).body);
  v.format = GDEFCORE_VIEWDEF_JSON;
  v.values = {"", "value-upper"};
  v.each.clear();
  EXPECT_EQ("[{\"title\":\"first\",\"tags.label\":\"BLUE, RED\"},"
            "{\"title\":\"second\",\"tags.label\":\"RED\"},"
            "{\"title\":\"third\",\"tags.label\":\"\"}]",
      RunDef(v, As(exporter_)).body);
}

TEST_P(ViewExport, EveryOldFormatIsAValueTemplate) {
  const std::string long_title = std::string(79, 'a') + "\xc3\xa9" + "tail";
  /* The last holds nothing but the rank: every other value is empty. */
  MakeMany("blog.fmt",
      {{{"title", {"MiXed \xc3\xa9"}}, {"rank", {"1"}}, {"featured", {"true"}},
           {"at", {"2026-03-04T05:06:07Z"}}, {"words", {"k1", "k2", "k3"}}},
          {{"title", {long_title}}, {"rank", {"2"}}, {"featured", {"false"}}},
          {{"rank", {"3"}}}});
  ASSERT_FALSE(HasFatalFailure());
  V v;
  v.base = "blog.fmt";
  v.filters.clear();
  v.sorts = {{"rank", "By rank", {{"rank", 0}}}};
  v.format = GDEFCORE_VIEWDEF_CSV;
  const auto written = [&](const std::string & field,
                           const std::string & name) {
    v.fields = {field};
    v.labels = {"h"};
    v.values = {name};
    const Out o = RunDef(v, As(exporter_));
    IsFile(o, GDEFCORE_VIEWRUN_CSV);
    const Records read = ReadCsv(o.body);
    Strings out;
    for (size_t i = 1; i < read.size(); i++) {
      EXPECT_EQ(1u, read[i].size());
      out.push_back(read[i][0]);
    }
    return out;
  };
  EXPECT_EQ((Strings{"MIXED \xc3\x89",
                std::string(79, 'A') + "\xc3\x89" "TAIL", ""}),
      written("title", "value-upper"));
  EXPECT_EQ((Strings{"mixed \xc3\xa9", long_title, ""}),
      written("title", "value-lower"));
  EXPECT_EQ((Strings{"MiXed \xc3\xa9",
                std::string(79, 'a') + "\xc3\xa9...", ""}),
      written("title", "value-truncate"));
  EXPECT_EQ((Strings{"2026-03-04", "", ""}), written("at", "value-date"));
  EXPECT_EQ((Strings{"yes", "no", ""}), written("featured", "value-yesno"));
  EXPECT_EQ((Strings{"k1, k2, k3", "", ""}), written("words", "value-join"));
  EXPECT_EQ((Strings{"3", "0", "0"}), written("words", "value-count"));
  /* A column that is not text is written, never left blank. */
  EXPECT_EQ((Strings{"1", "2", "3"}), written("rank", "value-upper"));
  EXPECT_EQ((Strings{"true", "false", ""}),
      written("featured", "value-lower"));
  EXPECT_EQ((Strings{"1", "2", "3"}), written("rank", "value-truncate"));
  /* A formatter that does not fit a column's type writes the value as it is,
   * and neither fails nor cuts. */
  EXPECT_EQ((Strings{"MiXed \xc3\xa9", long_title, ""}),
      written("title", "value-date"));
  EXPECT_EQ((Strings{"1", "2", "3"}), written("rank", "value-date"));
  EXPECT_EQ((Strings{"MiXed \xc3\xa9", long_title, ""}),
      written("title", "value-yesno"));
  EXPECT_EQ((Strings{"1", "2", "3"}), written("rank", "value-yesno"));
  /* A column of one value counts what it has, a false one included. */
  EXPECT_EQ((Strings{"1", "1", "0"}), written("title", "value-count"));
  EXPECT_EQ((Strings{"1", "1", "0"}), written("featured", "value-count"));
  /* The count is of what is there, however many are shown. */
  v.lists = {{"words", 2, {}, "", 0}};
  EXPECT_EQ((Strings{"k1, k2", "", ""}), written("words", "value-join"));
  EXPECT_EQ((Strings{"3", "0", "0"}), written("words", "value-count"));
}

/* A file is whole or there is none, and each failure says its own. */
TEST_P(ViewExport, AFailingTemplateWritesNothing) {
  ModDef * m = NewMod("side");
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  Said said;
  GDEFCORE_Module_Contribution c = {};
  c.size = sizeof c;
  c.kind = "core.viewvalue";
  c.kind_len = 14;
  c.name = "side.who";
  c.name_len = 8;
  c.type = "text";
  c.type_len = 4;
  c.description = "who reads";
  c.description_len = 9;
  c.provider = Say;
  c.user = &said;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_contribute(host_, "side", 4, &c));
  ASSERT_EQ(GDEFCORE_OK, Enable("side", {})) << last_error_;
  Template("fine", "<% use cell; %><%= cell.value %>", "core.viewvalue");
  Template("error", "<% use cell; x = 1 / 0; %>a", "core.viewvalue");
  Template("handled", "<% x = 1 / 0; if (x) {} %>a", "core.viewvalue");
  Template("spin", "<% while (true) {} %>", "core.viewvalue");
  Template("big",
      "<% s = \"x\"; for (i = 0; i < 21; i = i + 1) { s = s + s; } %>"
      "<%= s %>",
      "core.viewvalue");
  Template("module", "<% use side.who as w; %><%= w %>", "core.viewvalue");
  Template("loops", "<% for (i = 0; i < 1000; i = i + 1) {} %>a",
      "core.viewvalue");
  Template("page", "x", "core.viewresult");
  /* One with a label, which the refusal names the column by. */
  V v = File();
  v.labels = {"", "The tags"};
  const auto with = [&](const std::string & name) {
    v.values = {"", name};
    return RunDef(v, As(exporter_));
  };
  const auto nothing = [](const Out & o) {
    EXPECT_EQ("", o.body);
    EXPECT_EQ("", o.key);
    EXPECT_EQ(0u, o.rows);
    EXPECT_EQ(0u, o.total);
  };
  const auto failed = [&](const std::string & name) {
    SCOPED_TRACE(name);
    const Out o = with(name);
    EXPECT_EQ(GDEFCORE_ERR_INVALID, o.rc);
    EXPECT_EQ(GDEFCORE_VIEWRUN_TEMPLATE_FAILED, o.refusal);
    EXPECT_EQ("The template for column `The tags` failed.", o.text);
    nothing(o);
  };
  const auto too_large = [&](const std::string & name) {
    SCOPED_TRACE(name);
    const Out o = with(name);
    EXPECT_EQ(GDEFCORE_ERR_LIMIT, o.rc);
    EXPECT_EQ(GDEFCORE_VIEWRUN_TOO_LARGE, o.refusal);
    EXPECT_EQ("The view needs more than one run holds.", o.text);
    nothing(o);
  };
  /* CONTROL: a working template writes this view. */
  EXPECT_EQ("title,The tags\r\nfirst,\"blue, red\"\r\nsecond,red\r\n",
      with("value-join").body);
  IsFile(with("module"), GDEFCORE_VIEWRUN_CSV);
  failed("error");
  failed("handled");
  too_large("spin");
  too_large("big");
  for (const char * name : {"nowhere", "page"}) {
    SCOPED_TRACE(name);
    IsNotFound(with(name));
  }
  /* A heading of many bytes a character is named whole. */
  std::string heading;
  for (int i = 0; i < 40; i++) {
    heading += "\xe2\x82\xac";
  }
  v.labels = {"", heading};
  v.values = {"", "error"};
  EXPECT_EQ("The template for column `" + heading + "` failed.",
      RunDef(v, As(exporter_)).text);
  v.labels = {"", "The tags"};
  /* Found with no row to write. */
  v.args = {{"n", GDEFCORE_VIEW_SOURCE_URL, ""}};
  v.Filter("(= field.title $n)");
  IsNotFound(with("nowhere"));
  EXPECT_EQ("title,The tags\r\n", with("fine").body);
  v.args.clear();
  v.filters.pop_back();
  /* A caller's fuel is each call's. */
  IsFile(with("loops"), GDEFCORE_VIEWRUN_CSV);
  {
    v.values = {"", "loops"};
    Ask a = As(exporter_);
    a.fuel = 100;
    const Out o = RunDef(v, a);
    EXPECT_EQ(GDEFCORE_VIEWRUN_TOO_LARGE, o.refusal);
    nothing(o);
  }
  said.result = GDEFCORE_ERR_INTERNAL;
  failed("module");
  said.result = GDEFCORE_OK;
  ASSERT_EQ(GDEFCORE_OK, Disable("side"));
  failed("module");
}

/* A template is given what the file's reader may read and no more, through
 * `cell` and through `row`, in either language. */
TEST_P(ViewExport, ATemplateReadsOnlyWhatTheReaderMay) {
  const std::string id = Make("blog.fmt",
      {{"title", {"t"}}, {"rank", {"1"}}, {"note", {"en-s3cret"}}});
  ASSERT_FALSE(HasFatalFailure());
  Translate(id, "note", "fr-s3cret");
  Template("spy",
      "<% use cell; use row; %><%= cell.value %>|<%= cell.locked %>|"
      "<% for (x : cell.values) { %><%= x.value %><% } %>|"
      "<%= row.title.value %>|<%= row.note.value %>",
      "core.viewvalue");
  V v;
  v.base = "blog.fmt";
  v.filters.clear();
  v.fields = {"title", "note"};
  v.values = {"spy", "spy"};
  v.format = GDEFCORE_VIEWDEF_CSV;
  for (const std::string lang : {"en", "fr"}) {
    SCOPED_TRACE(lang);
    const std::string secret = lang + "-s3cret";
    for (const std::string & who : {exporter_, boss_}) {
      Ask a = As(who);
      a.request = Req(who);
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_request_set_language(a.request, lang.c_str(), 2));
      const Out o = RunDef(v, a);
      IsFile(o, GDEFCORE_VIEWRUN_CSV);
      if (who == boss_) {
        EXPECT_EQ("title,note\r\nt|false|t|t|" + secret + "," + secret +
                      "|false|" + secret + "|t|" + secret + "\r\n",
            o.body);
      } else {
        EXPECT_EQ(std::string::npos, o.body.find("s3cret")) << o.body;
        EXPECT_NE(std::string::npos, o.body.find("t|false|t|t|")) << o.body;
      }
    }
  }
}

/* What a template uses beside the values is read once, whatever the rows. */
TEST_P(ViewExport, RowsAddNoReadsToATemplatedFile) {
  ModDef * m = NewMod("side");
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  Said said;
  GDEFCORE_Module_Contribution c = {};
  c.size = sizeof c;
  c.kind = "core.viewvalue";
  c.kind_len = 14;
  c.name = "side.who";
  c.name_len = 8;
  c.type = "text";
  c.type_len = 4;
  c.description = "who reads";
  c.description_len = 9;
  c.provider = Say;
  c.user = &said;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_contribute(host_, "side", 4, &c));
  ASSERT_EQ(GDEFCORE_OK, Enable("side", {})) << last_error_;
  Template("linked",
      "<% use cell; use url; use side.who as w; %><%= url(\"/p\") %> "
      "<%= w %> <%= cell.value %>",
      "core.viewvalue");
  V v = File();
  v.fields = {"title", "tags.label"};
  v.filters.clear();
  v.values = {"linked", "value-join"};
  ASSERT_EQ(GDEFCORE_OK, Budget("10000"));
  size_t docs[2], statements[2];
  int made = 2;
  const int posts[2] = {10, 200};
  for (int i = 0; i < 2; i++) {
    SCOPED_TRACE(posts[i]);
    for (; made < posts[i]; made++) {
      Make("blog.post",
          {{"title", {"n" + std::to_string(made)}}, {"tags", {red_}}});
    }
    /* Once to read what is read once. */
    IsFile(RunDef(v, As(exporter_)), GDEFCORE_VIEWRUN_CSV);
    logged_.clear();
    const size_t before = gdefcore_catalog_doc_reads(catalog_);
    const Out o = RunDef(v, As(exporter_));
    IsFile(o, GDEFCORE_VIEWRUN_CSV);
    EXPECT_EQ((uint64_t)posts[i], o.rows);
    EXPECT_NE(std::string::npos, o.body.find("/p someone first")) << o.body;
    docs[i] = gdefcore_catalog_doc_reads(catalog_) - before;
    statements[i] = logged_.size();
    if (GetParam() != vdfx::kMemory) {
      EXPECT_LT(0u, statements[i]);
    }
  }
  EXPECT_EQ(docs[0], docs[1]);
  EXPECT_EQ(statements[0], statements[1]);
}

TEST_P(ViewExport, TenThousandRowsAreWritten) {
  const int rows = 10000;
  std::vector<Content> all;
  for (int i = 0; i < rows; i++) {
    all.push_back({{"title", {"r" + std::to_string(100000 + i)}},
        {"rank", {std::to_string(i)}}, {"featured", {"true"}},
        {"at", {"2026-03-04T05:06:07Z"}}, {"words", {"a", "b"}}});
  }
  MakeMany("blog.fmt", all);
  ASSERT_FALSE(HasFatalFailure());
  ASSERT_EQ(GDEFCORE_OK, Budget("100000"));
  V v;
  v.base = "blog.fmt";
  v.filters.clear();
  v.sorts = {{"rank", "By rank", {{"rank", 0}}}};
  v.format = GDEFCORE_VIEWDEF_CSV;
  /* A view shows a path once, so the seven formatters are two views. */
  const struct {
    std::vector<std::string> fields, values;
    std::string first;
  } runs[] = {
      {{"title", "featured", "at", "words"},
          {"value-upper", "value-yesno", "value-date", "value-join"},
          "R100000,yes,2026-03-04,\"a, b\""},
      {{"title", "words", "featured", "at"},
          {"value-lower", "value-count", "value-upper", "value-truncate"},
          "r100000,2,true,2026-03-04T05:06:07Z"},
  };
  for (const auto & r : runs) {
    v.fields = r.fields;
    v.values = r.values;
    const Out o = RunDef(v, As(exporter_));
    IsFile(o, GDEFCORE_VIEWRUN_CSV);
    EXPECT_EQ((uint64_t)rows, o.rows);
    EXPECT_EQ((size_t)rows + 1, Count(o.body, "\r\n"));
    EXPECT_NE(std::string::npos, o.body.find("\r\n" + r.first + "\r\n"))
        << o.body.substr(0, 200);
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

/* A template is given a person's value opened, never sealed, and what an
 * erased one reads as. */
TEST_P(ViewExportPersonal, ATemplateIsGivenAPersonsValueOpened) {
  Template("up",
      "<% use cell; use row; use upper; %><%= upper(cell.value) %>/"
      "<%= row.secret.value %>",
      "core.viewvalue");
  V v = CardsFile(GDEFCORE_VIEWDEF_CSV);
  v.values = {"", "up"};
  const Out o = Seen(v, boss_, NULL);
  EXPECT_EQ("title,secret\r\n"
            "a-card,ANN-SECRET-7F3A/ann-secret-7f3a\r\n"
            "b-card,BOSS-SECRET-0C4E/boss-secret-0c4e\r\n",
      o.body);
  NoCiphertext(o);
  /* One that may not be read is not in `cell` or `row`. */
  EXPECT_EQ("title,secret\r\na-card,/\r\nb-card,/\r\n",
      Seen(v, reader_, NULL).body);
  Erase(ann_nick_.subject);
  std::string erased = GDEFCORE_SUBJECT_ERASED;
  v.values = {"", "value-lower"};
  std::string lower = erased;
  for (char & ch : lower) {
    ch = (char)tolower((unsigned char)ch);
  }
  EXPECT_EQ("title,secret\r\na-card," + lower +
                "\r\nb-card,boss-secret-0c4e\r\n",
      Seen(v, boss_, NULL).body);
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
