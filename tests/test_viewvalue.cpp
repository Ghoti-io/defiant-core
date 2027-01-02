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
 * A view's value templates, run over a fetched result (viewvalue.h): what
 * each is given, what it may write, and everything that stops a run.
 */

#include "alloc_probe.h"
#include "viewdef_fixture.h"

#include "declare_languages.h"

extern "C" {
#include "../src/entity/entity_internal.h"
}
#include "../src/render/render_internal.h"
#include "../src/render/viewvalue.h"

#include <ghoti.io/defiant-core/render.h>
#include <ghoti.io/defiant-core/template.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/lang-tang/execution.h>

#include <ghoti.io/defiant-storage/model.h>

#include <functional>
#include <map>
#include <set>
#include <string.h>
#include <string>
#include <vector>

namespace {

using namespace gfx;
using vdfx::V;

extern "C" GDEFCORE_Result OnlyNamed(GDEFCORE_Callback_Call *,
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

struct Said {
  int calls = 0;
  GDEFCORE_Result result = GDEFCORE_OK;
  const char * text = "someone";
  int kind = GDEFCORE_CONTRIBUTION_TEXT;
};

extern "C" GDEFCORE_Result Say(GDEFCORE_Request *, void * user,
    GDEFCORE_Contribution_Value * out) {
  Said * said = static_cast<Said *>(user);
  said->calls += 1;
  out->kind = said->kind;
  out->text = said->text;
  out->text_len = strlen(said->text);
  out->integer = 41;
  out->real = 1.5;
  return said->result;
}

extern "C" GDEFCORE_Result NoValue(GDEFCORE_Request *, void *,
    GLTANG_NativeCall *) {
  return GDEFCORE_OK;
}

typedef std::map<std::string, std::vector<std::string>> Content;
typedef std::vector<std::string> Texts;

struct Got {
  GDEFCORE_Result prepared = GDEFCORE_OK;
  GDEFCORE_Result rc = GDEFCORE_OK;
  std::string why;
  VdValueFailure failure = {};
  /* One list of results for each column of the view. */
  std::vector<Texts> columns;
};

class ViewValue : public vdfx::ViewDefFixture,
                  public ::testing::WithParamInterface<int> {
 protected:
  std::list<vdfx::Built> built_;
  std::string reader_, red_, blue_, p0_, p1_;
  std::set<std::string> allowed_;
  Said said_;
  uint64_t fuel_ = 0;
  int made_ = 0;
  /* Changes the fetched rows before the templates see them. */
  std::function<void(VdRows *)> alter_;
  /* Told true before the templates run, and their values are freed, and false
   * after each. */
  std::function<void(bool)> around_;

  void SetUp() override {
    use_sqlite_ = GetParam() == vdfx::kSqlite;
    if (GetParam() == vdfx::kPostgres) {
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

  void TearDown() override {
    gdefcore_viewvalue_test_limits(0, SIZE_MAX, 0);
    gdefcore_render_fail_allocations(-1);
    gdefcore_render_jit_threshold(-1);
    vdfx::ViewDefFixture::TearDown();
  }

  void DefineTypes() override {
    uint8_t * kit = NULL;
    size_t n = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_render_kit(catalog_, &kit, &n));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_render_install(catalog_, kit, n));
    gdefcore_text_free(catalog_, (char *)kit);
    ASSERT_EQ(GDEFCORE_OK, DeclareLanguages(catalog_, "en fr"));
    static const char * const tag[] = {"blog.tag"};
    static const size_t tag_len[] = {8};
    static const char * const post[] = {"blog.post"};
    static const size_t post_len[] = {9};
    DefineAccount();
    Define("blog.tag", {gfx::Field("label")});
    Define("blog.post",
        {gfx::Field("title"), Typed("rank", GDEFSTOR_FIELD_INTEGER),
            Typed("featured", GDEFSTOR_FIELD_BOOLEAN),
            Typed("keywords", GDEFSTOR_FIELD_TEXT, 1),
            Ref("tags", tag, tag_len, 1, 1),
            Ref("related", post, post_len, 1, 1)});
  }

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
      const bool many = f.first == "tags" || f.first == "keywords" ||
                        f.first == "related";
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
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_tree_save(cs, id, strlen(id), "en", 2, tree))
        << type;
    gdefcore_tree_free(tree);
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0)) << type;
    gdefcore_changeset_destroy(cs);
    return std::string(id);
  }

  void Data() {
    for (const char * type : {"blog.tag", "blog.post"}) {
      const std::string read = std::string("Read ") + type;
      Declare(Perm(read.c_str(), "read", GDEFCORE_ACCESS_ANY, type, NULL,
          NULL));
    }
    Declare(Perm("Export blog.post", "export", GDEFCORE_ACCESS_ANY,
        "blog.post", NULL, NULL));
    Role("reader");
    for (const char * l :
        {"Read blog.tag", "Read blog.post", "Export blog.post"}) {
      Grant("reader", l);
    }
    reader_ = Principal("reader");
    red_ = Make("blog.tag", {{"label", {"red"}}});
    blue_ = Make("blog.tag", {{"label", {"blue"}}});
    p0_ = Make("blog.post",
        {{"title", {"first"}}, {"rank", {"1"}}, {"featured", {"true"}},
            {"tags", {red_, blue_}},
            {"keywords", {"k1", "k2", "k3", "k4", "k5"}}});
    p1_ = Make("blog.post", {{"title", {"second"}}, {"rank", {"2"}}});
  }

  static V Posts(const std::vector<std::string> & fields,
      const std::vector<std::string> & values,
      const std::vector<int> & each = {}) {
    V v;
    v.base = "blog.post";
    v.filters.clear();
    v.fields = fields;
    v.values = values;
    v.each = each;
    v.sorts = {{"rank", "By rank", {{"rank", 0}}}};
    v.format = GDEFCORE_VIEWDEF_CSV;
    return v;
  }

  void Template(const char * name, const std::string & body,
      const char * kind = "core.viewvalue") {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    GDEFCORE_Changeset * cs = NULL;
    const char * texts[3] = {name, body.c_str(), kind};
    const size_t lens[3] = {strlen(name), body.size(), strlen(kind)};
    static const char * const fields[3] = {"name", "body", "kind"};
    GDEFCORE_Value values[3];
    memset(values, 0, sizeof values);
    for (int i = 0; i < 3; i++) {
      values[i].size = sizeof values[i];
      values[i].field = fields[i];
      values[i].field_len = strlen(fields[i]);
      values[i].texts = &texts[i];
      values[i].text_lens = &lens[i];
      values[i].count = 1;
    }
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, "core.template", 13, id, NULL));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_save(cs, id, strlen(id), "en", 2, values, 3));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.template", 13))
        << name;
    gdefcore_changeset_destroy(cs);
  }

  /* Prepare, query, post-fetch and open, as a file's run does, then the
   * templates. The view is not stored, so nothing vets its template names. */
  Got Run(const V & v, uint64_t cap = 100) {
    Got out;
    built_.emplace_back(v);
    GDEFSTOR_QueryLanguage chain[1] = {{"en", 2}};
    VdRequest q;
    memset(&q, 0, sizeof q);
    q.languages = chain;
    q.language_count = 1;
    q.request = Req(reader_);
    q.sort = "";
    q.default_cap = cap;
    q.page = 1;
    VdQuery * query = NULL;
    VdRows * rows = NULL;
    GDEFSTOR_NestedResult * r = NULL;
    char why[400] = "";
    out.prepared = gdefcore_viewdef_prepare(catalog_, &built_.back().def, &q,
        &query, why, sizeof why);
    out.why = why;
    if (out.prepared != GDEFCORE_OK) {
      return out;
    }
    EXPECT_EQ(GDEFSTOR_OK,
        gdefstor_nested_query(store_, kTenant, 1, &query->query, &r));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_viewdef_fetched(catalog_, query, r, &rows));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_viewdef_open(catalog_, query, rows));
    if (alter_) {
      alter_(rows);
    }
    VdValues * values = NULL;
    if (around_) {
      around_(true);
    }
    out.rc = gdefcore_viewvalue_run(catalog_, query, rows, fuel_, &values,
        &out.failure);
    if (around_) {
      around_(false);
    }
    if (out.rc != GDEFCORE_OK) {
      EXPECT_EQ(nullptr, values);
    } else {
      for (size_t f = 0; f < v.fields.size(); f++) {
        Texts column;
        const char * p = NULL;
        size_t n = 0;
        for (size_t i = 0; gdefcore_viewvalue_text(values, f, i, &p, &n);
            i++) {
          column.push_back(std::string(p, n));
        }
        EXPECT_EQ(column.size(), gdefcore_viewvalue_count(values, f));
        out.columns.push_back(column);
      }
    }
    if (around_) {
      around_(true);
    }
    gdefcore_viewvalue_free(values);
    if (around_) {
      around_(false);
    }
    gdefcore_viewdef_rows_free(catalog_, rows);
    gdefcore_viewdef_query_free(query);
    return out;
  }

  /* A template of @p body on @p field, and what it wrote. */
  Got One(const std::string & field, const std::string & body, int each = 0,
      uint64_t cap = 100) {
    const std::string name = "t" + std::to_string(++made_);
    Template(name.c_str(), body);
    return Run(Posts({field}, {name}, {each}), cap);
  }

  Texts Written(const std::string & field, const std::string & body,
      int each = 0, uint64_t cap = 100) {
    const Got g = One(field, body, each, cap);
    EXPECT_EQ(GDEFCORE_OK, g.prepared) << g.why;
    EXPECT_EQ(GDEFCORE_OK, g.rc) << body << " why " << g.failure.why;
    return g.columns.empty() ? Texts() : g.columns[0];
  }

  void Fails(const Got & g, int why) {
    EXPECT_EQ(GDEFCORE_OK, g.prepared) << g.why;
    EXPECT_EQ(why, g.failure.why);
    EXPECT_EQ(why == VD_VALUE_MISSING ? GDEFCORE_ERR_INVALID
              : why == VD_VALUE_FAILED ? GDEFCORE_ERR_FORMAT
                                       : GDEFCORE_ERR_LIMIT,
        g.rc);
    EXPECT_TRUE(g.columns.empty());
  }

  GDEFCORE_Result Contribute(const char * name, const char * type) {
    GDEFCORE_Module_Contribution c;
    memset(&c, 0, sizeof c);
    c.size = sizeof c;
    c.kind = "core.viewvalue";
    c.kind_len = 14;
    c.name = name;
    c.name_len = strlen(name);
    c.type = type;
    c.type_len = strlen(type);
    c.description = "who reads";
    c.description_len = 9;
    c.provider = Say;
    c.user = &said_;
    return gdefcore_module_contribute(host_, "side", 4, &c);
  }
};

const char kValue[] = "<% use cell; %><%= cell.value %>";
const char kJoin[] =
    "<% use cell; out = \"\"; n = 0;\n"
    "for (v : cell.values) {\n"
    "  if (n > 0) { out = out + \" | \"; }\n"
    "  out = out + v.value; n = n + 1;\n"
    "}\n"
    "%><%= out %>";

TEST_P(ViewValue, OneColumnIsWrittenAndTheOthersAreNot) {
  Template("up", "<% use cell; use upper; %><%= upper(cell.value) %>");
  const Got g = Run(Posts({"title", "rank"}, {"up", ""}));
  ASSERT_EQ(GDEFCORE_OK, g.rc) << g.failure.why;
  EXPECT_EQ((Texts{"FIRST", "SECOND"}), g.columns[0]);
  EXPECT_EQ(Texts(), g.columns[1]);
  EXPECT_EQ(2u, g.failure.calls);
}

/* Nothing is encoded for HTML, whatever a value or a function is tagged. */
TEST_P(ViewValue, TheResultIsPlainText) {
  Make("blog.post", {{"title", {"<b>&\"'"}}, {"rank", {"3"}}});
  const Texts got = Written("title",
      "<% use cell; use upper; %>=1+1 a\"b <b>&<%= \"\\r\\n\" %><%= "
      "cell.value %>|<%= upper(cell.value) %>|<%= cell.value.html %>");
  ASSERT_EQ(3u, got.size());
  EXPECT_EQ("=1+1 a\"b <b>&\r\n<b>&\"'|<B>&\"'|<b>&\"'", got[2]);
}

TEST_P(ViewValue, OnlyTheTemplatesOwnWhiteSpaceIsDropped) {
  Make("blog.post", {{"title", {"  a\n"}}, {"rank", {"3"}}});
  Texts got = Written("title", "\n  <% use cell; %> \n<%= cell.value %> \n\n");
  ASSERT_EQ(3u, got.size());
  EXPECT_EQ("first", got[0]) << "the template's own, both ends";
  EXPECT_EQ("  a\n", got[2]) << "the data's, byte for byte";
  got = Written("title", std::string(kValue) + "\n");
  EXPECT_EQ("first", got[0]) << "a stored body's last line break";
  got = Written("title", "a \n b\n");
  EXPECT_EQ("a \n b", got[0]) << "inside the text it stays";
}

TEST_P(ViewValue, APercentSegmentIsEncodedAsTheEngineEncodesIt) {
  Make("blog.post", {{"title", {"a b&c"}}, {"rank", {"3"}}});
  const Texts got = Written("title",
      "<% use cell; %>q=<%= cell.value.percent %>");
  ASSERT_EQ(3u, got.size());
  EXPECT_EQ("q=a+b%26c", got[2]);
}

TEST_P(ViewValue, AWholeListIsOneCall) {
  const std::string shape =
      "<% use cell; %>[<%= cell.value == null %> <%= cell.lang == null %> "
      "<%= cell.index == null %> <%= cell.total %> <%= cell.values.size %> "
      "<%= cell.column.key %> <%= cell.column.type %>]";
  EXPECT_EQ((Texts{"[true true true 2 2 tags.label text]",
                "[true true true 0 0 tags.label text]"}),
      Written("tags.label", shape));
  EXPECT_EQ((Texts{"red | blue", ""}), Written("tags.label", kJoin));
  /* A title in one language has none to name. */
  EXPECT_EQ((Texts{"[false true true 1 1 title text]",
                "[false true true 1 1 title text]"}),
      Written("title",
          "<% use cell; %>[<%= cell.value == null %> "
          "<%= cell.lang == null %> <%= cell.index == null %> "
          "<%= cell.total %> <%= cell.values.size %> "
          "<%= cell.column.key %> <%= cell.column.type %>]"));
}

/* A column of one empty value and a list of one are told apart. */
TEST_P(ViewValue, AColumnSaysWhetherItGoesThroughAList) {
  const char * body = "<% use cell; %><%= cell.column.list %>";
  EXPECT_EQ((Texts{"false", "false"}), Written("title", body));
  EXPECT_EQ((Texts{"true", "true"}), Written("tags.label", body));
}

TEST_P(ViewValue, EachItemIsACallAndAnEmptyListIsNone) {
  const Got g = One("tags.label",
      "<% use cell; use upper; %><%= cell.index %>:<%= upper(cell.value) %>"
      "/<%= cell.values.size %>",
      1);
  ASSERT_EQ(GDEFCORE_OK, g.rc) << g.failure.why;
  EXPECT_EQ((Texts{"0:RED/2", "1:BLUE/2"}), g.columns[0]);
  EXPECT_EQ(2u, g.failure.calls) << "the post with no tag is not called for";
}

/* A cap cuts the values, never the count. */
TEST_P(ViewValue, TheTotalIsBeforeTheCap) {
  EXPECT_EQ((Texts{"5 2", "0 0"}),
      Written("keywords",
          "<% use cell; %><%= cell.total %> <%= cell.values.size %>", 0, 2));
}

/* Two lists: the items in the file's order, counted over both. */
TEST_P(ViewValue, NestedListsAreOneSequence) {
  Make("blog.post",
      {{"title", {"third"}}, {"rank", {"3"}}, {"related", {p0_, p1_}}});
  const Texts got = Written("related.tags.label",
      "<% use cell; %><%= cell.total %>:<%= cell.index %>:<%= cell.value %>",
      1);
  const Texts all = Written("related.tags.label", kJoin);
  ASSERT_EQ(3u, all.size());
  EXPECT_EQ("red | blue", all[2]);
  EXPECT_EQ((Texts{"2:0:red", "2:1:blue"}), got);
}

TEST_P(ViewValue, RowIsTheRowTheValueIsIn) {
  Template("both",
      "<% use row; %><%= row.title.value %> <%= row.rank.value + 1 %>");
  const Got g = Run(Posts({"title", "rank"}, {"both", ""}));
  ASSERT_EQ(GDEFCORE_OK, g.rc) << g.failure.why;
  EXPECT_EQ((Texts{"first 2", "second 3"}), g.columns[0]);
}

/* What an empty value writes is the template's decision, so it is called. */
TEST_P(ViewValue, AnEmptyValueIsGivenAsNull) {
  EXPECT_EQ((Texts{"yes", "none"}),
      Written("featured",
          "<% use cell; %><%= cell.value == null ? \"none\" : "
          "(cell.value ? \"yes\" : \"no\") %>"));
}

TEST_P(ViewValue, WhatIsRefusedIsInNeitherCellNorRow) {
  ModDef * m = NewMod("billing");
  std::vector<std::string> confirm;
  const struct {
    const char * name, * perm;
  } fields[] = {{"rank", "Paid rank"}, {"tags", "Paid tags"}};
  for (const auto & f : fields) {
    m->Perm(f.perm, "read", GDEFCORE_ACCESS_ANY, "blog.post", f.name);
    m->Callback(f.name, GDEFCORE_CALLBACK_FIELD, f.perm, "blog.post", f.name,
        OnlyNamed, &allowed_, GDEFCORE_CALLBACK_CACHE_TOKEN,
        GDEFCORE_CALLBACK_LOCKED);
    confirm.push_back(std::string("Module billing decides ") + f.perm +
                      " per entity with its callback " + f.name +
                      " (field scope, high risk): its breadth cannot be "
                      "judged.");
  }
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Enable("billing", confirm)) << last_error_;
  Template("all",
      "<% use cell; use row; %><%= cell.locked %> <%= cell.value %>"
      "<% for (v : cell.values) { %><%= v.value %><%= v.locked %><% } %>"
      " <%= row.rank.value %><%= row.rank.locked %>"
      " <%= row.tags.locked %> <%= row.tags.items.size %>");
  V v = Posts({"rank", "tags.label", "title"}, {"all", "all", ""});
  v.sorts = {{"title", "By title", {{"title", 0}}}};
  Got g = Run(v);
  ASSERT_EQ(GDEFCORE_OK, g.rc) << g.failure.why << g.why;
  EXPECT_EQ("true true true true 0", g.columns[0][0]);
  EXPECT_EQ("true  true true 0", g.columns[1][0]);
  /* Taken item by item, a refused list has no item. */
  v.each = {0, 1, 0};
  v.values = {"", "all", ""};
  g = Run(v);
  ASSERT_EQ(GDEFCORE_OK, g.rc) << g.failure.why;
  EXPECT_EQ(Texts(), g.columns[1]);
  EXPECT_EQ(0u, g.failure.calls);
}

/* A locked cell that still held its value would not give it. */
TEST_P(ViewValue, ALockedCellsValueIsNotGiven) {
  alter_ = [](VdRows * rows) {
    for (size_t i = 0; i < rows->count; i++) {
      const_cast<VdCell *>(rows->rows[i].cells)[0].locked = 1;
    }
  };
  const Texts got = Written("title",
      "<% use cell; use row; %><%= cell.value %>|<%= cell.lang %>|"
      "<% for (v : cell.values) { %><%= v.value %><% } %>|"
      "<%= row.title.value %>|<%= cell.locked %>");
  EXPECT_EQ((Texts{"||||true", "||||true"}), got);
}

/* ---- what stops a run ----------------------------------------------------- */

TEST_P(ViewValue, AnErrorFailsTheRunAndNothingMoreIsCalled) {
  for (const char * body :
      {"<% use cell; x = 1 / 0; %>a", "<% x = 1 / 0; if (x) {} %>a",
          "<% x = null; %><%= x[0:1] %>"}) {
    const Got g = One("title", body);
    SCOPED_TRACE(body);
    Fails(g, VD_VALUE_FAILED);
    EXPECT_EQ(1u, g.failure.calls);
    EXPECT_EQ(0u, g.failure.field);
  }
}

TEST_P(ViewValue, AnErrorPastTheListsCapFailsToo) {
  gdefcore_viewvalue_test_limits(0, 0, 0);
  Fails(One("title", "<% x = 1 / 0; if (x) {} %>a"), VD_VALUE_FAILED);
}

TEST_P(ViewValue, ALoopPassesACallsBudget) {
  const Got g = One("title", "<% while (true) {} %>");
  Fails(g, VD_VALUE_TOO_LARGE);
  EXPECT_EQ(1u, g.failure.calls);
  Fails(One("title", "<% function f() { f(); } f(); %>"), VD_VALUE_TOO_LARGE);
}

TEST_P(ViewValue, TheRunHasABudgetOverAllItsCalls) {
  const std::string head = "<% for (i = 0; i < ";
  const std::string tail = "; i = i + 1) {} %>a";
  /* What an iteration costs, so that a call is sized to 6,000,000. */
  fuel_ = 100000000;
  const Got probe = One("title", head + "100000" + tail);
  ASSERT_EQ(GDEFCORE_OK, probe.rc) << probe.failure.why;
  const uint64_t each = probe.failure.fuel / 200000;
  ASSERT_GT(each, 0u);
  const std::string body = head + std::to_string(6000000 / each) + tail;
  fuel_ = 8000000;
  V one = Posts({"title"}, {"spin"});
  one.Filter("(= field.rank 1)");
  Template("spin", body);
  const Got alone = Run(one);
  ASSERT_EQ(GDEFCORE_OK, alone.rc) << alone.failure.why << " one call fits";
  Fails(Run(Posts({"title"}, {"spin"})), VD_VALUE_TOO_LARGE);
  /* Two columns share it. */
  Fails(Run(Posts({"title", "rank"}, {"spin", "spin"})), VD_VALUE_TOO_LARGE);
}

TEST_P(ViewValue, AResultHasASizeAndSoHasAFile) {
  const std::string head =
      "<% s = \"x\"; for (i = 0; i < ";
  const std::string tail = "; i = i + 1) { s = s + s; } %><%= s %>";
  const Texts half = Written("title", head + "19" + tail);
  ASSERT_EQ(2u, half.size());
  EXPECT_EQ((size_t)1 << 19, half[0].size());
  Fails(One("title", head + "21" + tail), VD_VALUE_TOO_LARGE);
}

TEST_P(ViewValue, AFilesTemplatedTextHasASize) {
  for (int i = 0; i < 68; i++) {
    Make("blog.post",
        {{"title", {"n"}}, {"rank", {std::to_string(10 + i)}}});
  }
  const std::string body =
      "<% s = \"x\"; for (i = 0; i < 20; i = i + 1) { s = s + s; } %><%= s %>";
  V v = Posts({"title"}, {"mega"});
  v.page = 100;
  v.Filter("(< field.rank 70)");
  Template("mega", body);
  const Got under = Run(v);
  ASSERT_EQ(GDEFCORE_OK, under.rc) << under.failure.why;
  ASSERT_LE(under.columns[0].size(), 64u);
  ASSERT_GT(under.columns[0].size(), 60u);
  Fails(Run(Posts({"title"}, {"mega"})), VD_VALUE_TOO_LARGE);
}

TEST_P(ViewValue, ATemplateThatIsNotThereIsMissingWithOrWithoutRows) {
  V v = Posts({"title"}, {"gone"});
  Fails(Run(v), VD_VALUE_MISSING);
  v.Filter("(= field.rank 99)");
  Fails(Run(v), VD_VALUE_MISSING);
  Template("table", "x", "core.viewresult");
  v.values = {"table"};
  Fails(Run(v), VD_VALUE_MISSING);
  /* A later column's is found before an earlier one's first call. */
  Template("fine", kValue);
  const Got g = Run(Posts({"title", "rank"}, {"fine", "gone"}));
  Fails(g, VD_VALUE_MISSING);
  EXPECT_EQ(1u, g.failure.field);
  EXPECT_EQ(0u, g.failure.calls);
}

/* Neither name is the kind's, so no stored template has them. */
TEST_P(ViewValue, ATemplateBodyCannotReachTheWrapper) {
  for (const char * body : {"<% use more; %>a", "<% use pane; %>a"}) {
    GDEFCORE_Template_Report * report = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_template_validate(catalog_, NULL, "core.viewvalue", 14, body,
            strlen(body), &report));
    EXPECT_GT(gdefcore_template_report_count(report), 0u) << body;
    gdefcore_template_report_free(report);
  }
}

TEST_P(ViewValue, ItIsNoPageAndNoPaneTemplate) {
  Template("v", kValue);
  char * html = NULL;
  size_t len = 0;
  GLTANG_ValueDescription * value = NULL;
  ASSERT_EQ(GLTANG_OK, gltang_value_description_create(NULL, &value));
  for (const char * kind : {"core.pane", "core.page", "core.viewresult"}) {
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        gdefcore_render_described(catalog_, Req(reader_), "v", 1, kind, "view",
            value, 1000000, &html, &len, NULL))
        << kind;
    EXPECT_EQ(nullptr, html);
  }
  gltang_value_description_release(value);
}

TEST_P(ViewValue, AContributionIsAskedOnceAndAFailingOneFailsTheRun) {
  ModDef * m = NewMod("side");
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Contribute("side.who", "text"));
  ASSERT_EQ(GDEFCORE_OK, Enable("side", {})) << last_error_;
  Template("who",
      "<% use side.who as a; %><% use side.who as b; %><%= a %> <%= b %>");
  const V v = Posts({"title", "rank"}, {"who", "who"});
  Got g = Run(v);
  ASSERT_EQ(GDEFCORE_OK, g.rc) << g.failure.why;
  EXPECT_EQ((Texts{"someone someone", "someone someone"}), g.columns[0]);
  EXPECT_EQ(g.columns[0], g.columns[1]);
  EXPECT_EQ(1, said_.calls);
  said_ = Said();
  said_.result = GDEFCORE_ERR_INTERNAL;
  g = Run(v);
  Fails(g, VD_VALUE_FAILED);
  EXPECT_EQ(1u, g.failure.calls);
  said_ = Said();
  said_.text = "\xff";
  Fails(Run(v), VD_VALUE_FAILED);
  /* A disabled module's variable is no longer the kind's. */
  said_ = Said();
  ASSERT_EQ(GDEFCORE_OK, Disable("side"));
  g = Run(v);
  Fails(g, VD_VALUE_FAILED);
  EXPECT_EQ(0u, g.failure.calls);
}

TEST_P(ViewValue, TheJitWritesTheSame) {
  Template("mix",
      "<% use cell; use row; use upper; n = 0;\n"
      "for (i = 0; i < 2000; i = i + 1) { n = n + i; }\n"
      "%> <%= upper(row.title.value) %>=<%= cell.value %> <%= n %>\n");
  const V v = Posts({"title", "rank"}, {"mix", "mix"});
  gdefcore_render_jit_threshold(0);
  const Got off = Run(v);
  ASSERT_EQ(GDEFCORE_OK, off.rc) << off.failure.why;
  EXPECT_EQ("FIRST=first 1999000", off.columns[0][0]);
  gdefcore_render_jit_threshold(1);
  const Got on = Run(v);
  ASSERT_EQ(GDEFCORE_OK, on.rc) << on.failure.why;
  EXPECT_EQ(off.columns, on.columns);
}

/* Refused memory is never a short or an empty cell. */
TEST_P(ViewValue, AFailedAllocationGivesNothing) {
  Template("all",
      "<% use cell; use row; %><%= cell.values[0].value %> "
      "<%= row.title.value + \"!\" %>");
  const V v = Posts({"title", "tags.label"}, {"all", "all"}, {0, 1});
  const Got whole = Run(v);
  ASSERT_EQ(GDEFCORE_OK, whole.rc) << whole.failure.why;
  int failed = 0;
  for (int64_t after = 0; after < 4000; after += after < 60 ? 1 : 7) {
    gdefcore_render_fail_allocations(after);
    const Got g = Run(v);
    gdefcore_render_fail_allocations(-1);
    if (g.rc == GDEFCORE_OK) {
      ASSERT_EQ(whole.columns, g.columns) << after;
    } else {
      EXPECT_EQ(GDEFCORE_ERR_OOM, g.rc) << after;
      failed += 1;
    }
  }
  EXPECT_GT(failed, 0);
}

/* The editor's preview of a body that is not stored. */
TEST_P(ViewValue, ASampleRunsEveryShapeAndSaysWhatWouldFail) {
  /* Editing a kind is judged over its stored templates. */
  Template("seed", "x");
  Role("editor");
  ASSERT_EQ(GDEFCORE_OK, GrantWhen("editor", "Edit templates",
                             "(= field.kind \"core.viewvalue\")"));
  const std::string editor = Principal("editor");
  const auto sample = [&](const std::string & body, std::string * out) {
    char * p = NULL;
    size_t n = 0;
    int shared = -1;
    const GDEFCORE_Result rc = gdefcore_render_sample(catalog_, Req(editor),
        "core.viewvalue", 14, body.data(), body.size(), "preview", 7, 100000,
        &p, &n, &shared);
    out->assign(p == NULL ? "" : std::string(p, n));
    gdefcore_text_free(catalog_, p);
    return rc;
  };
  std::string got;
  ASSERT_EQ(GDEFCORE_OK,
      sample("<% use cell; %><% for (v : cell.values) { %><%= v.value %>;<% } "
             "%><%= cell.locked %>",
          &got));
  const std::string head = got.substr(0, got.find('\n') + 1);
  EXPECT_NE(std::string::npos, head.find("made-up column")) << got;
  EXPECT_EQ(head +
          "text: Sample value;false\ninteger: 42;false\n"
          "boolean: true;false\ndate: 2024-10-04;false\nempty: ;false\n"
          "list: Sample item;Another item;false\n"
          "item by item: Sample item;Another item;false, "
          "Sample item;Another item;false\nlocked: ;true\n",
      got);
  /* A template for one type, or for items, is shown to work for its own. */
  ASSERT_EQ(GDEFCORE_OK, sample("<% use cell; %><%= cell.value + 1 %>", &got));
  EXPECT_NE(std::string::npos, got.find("integer: 43\n")) << got;
  ASSERT_EQ(GDEFCORE_OK, sample("<% use cell; %><%= cell.index + 1 %>", &got));
  EXPECT_NE(std::string::npos, got.find("item by item: 1, 2\n")) << got;
  ASSERT_EQ(GDEFCORE_OK,
      sample("<% use cell; %><%= cell.value[0:6] %>", &got));
  EXPECT_NE(std::string::npos, got.find("text: Sample\n")) << got;
  EXPECT_NE(std::string::npos,
      got.find("empty: (fails on this sample: the template failed)\n"))
      << got;
  ASSERT_EQ(GDEFCORE_OK, sample("<% while (true) {} %>", &got));
  EXPECT_NE(std::string::npos,
      got.find("text: (fails on this sample: it passes a limit)\n"))
      << got;
  ASSERT_EQ(GDEFCORE_OK, sample("<% use more; %>x", &got));
  EXPECT_NE(std::string::npos,
      got.find("text: x (an export would fail: the template does not "
               "validate)\n"))
      << got;
  EXPECT_EQ(GDEFCORE_ERR_FORMAT, sample("<% if %>", &got));
  EXPECT_EQ("", got);
  /* Offered to a shared cache under the live overlay and under no other. */
  for (const char * overlay : {"preview", "live"}) {
    const uint64_t before = gdefcore_render_shareable_count();
    char * p = NULL;
    size_t n = 0;
    int shared = -1;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_render_sample(catalog_, Req(editor), "core.viewvalue", 14,
            "x", 1, overlay, strlen(overlay), 100000, &p, &n, &shared));
    gdefcore_text_free(catalog_, p);
    const int live = strcmp(overlay, "live") == 0;
    EXPECT_EQ(live, shared) << overlay;
    EXPECT_EQ(before + live, gdefcore_render_shareable_count()) << overlay;
  }
}

/* A list whose values are each refused is as refused as the list would be;
 * with one to be read it is not. */
TEST_P(ViewValue, AWholeListOfRefusedValuesIsLocked) {
  ModDef * m = NewMod("billing");
  m->Perm("Paid label", "read", GDEFCORE_ACCESS_ANY, "blog.tag", "label");
  m->Callback("label", GDEFCORE_CALLBACK_FIELD, "Paid label", "blog.tag",
      "label", OnlyNamed, &allowed_, GDEFCORE_CALLBACK_CACHE_TOKEN,
      GDEFCORE_CALLBACK_LOCKED);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK,
      Enable("billing",
          {"Module billing decides Paid label per entity with its callback "
           "label (field scope, high risk): its breadth cannot be judged."}))
      << last_error_;
  allowed_ = {red_};
  Make("blog.post",
      {{"title", {"third"}}, {"rank", {"3"}}, {"tags", {blue_}}});
  const Texts got = Written("tags.label",
      "<% use cell; %><%= cell.locked %><% for (v : cell.values) { %>|"
      "<%= v.value %>,<%= v.locked %><% } %>");
  EXPECT_EQ((Texts{"false|red,false|,true", "false", "true|,true"}), got);
  /* A refused value writes nothing, and its list has nothing to count. */
  Got g = Run(Posts({"tags.label"}, {"value-count"}));
  ASSERT_EQ(GDEFCORE_OK, g.rc) << g.failure.why;
  EXPECT_EQ((Texts{"2", "0", ""}), g.columns[0]);
  g = Run(Posts({"tags.label"}, {"value-join"}));
  ASSERT_EQ(GDEFCORE_OK, g.rc) << g.failure.why;
  EXPECT_EQ((Texts{"red", "", ""}), g.columns[0]);
}

TEST_P(ViewValue, TheStoredFormattersTakeAListItemByItem) {
  const Texts keys = {"k1", "k2", "k3", "k4", "k5"};
  const struct {
    const char * name;
    Texts want;
  } cases[] = {{"value-upper", {"K1", "K2", "K3", "K4", "K5"}},
      {"value-lower", keys}, {"value-truncate", keys}, {"value-date", keys},
      {"value-yesno", keys}, {"value-join", keys},
      {"value-count", {"5", "5", "5", "5", "5"}}};
  for (const auto & c : cases) {
    SCOPED_TRACE(c.name);
    const Got g = Run(Posts({"keywords"}, {c.name}, {1}));
    ASSERT_EQ(GDEFCORE_OK, g.rc) << g.failure.why;
    EXPECT_EQ(c.want, g.columns[0]);
  }
}

/* The separator is the formatter's own, and stays before an empty text. */
TEST_P(ViewValue, AStoredFormattersSeparatorIsNotTrimmed) {
  alter_ = [](VdRows * rows) {
    int item = 0;
    for (size_t i = 0; i < rows->count; i++) {
      if (rows->rows[i].node != 0 && ++item == 5) {
        const_cast<VdCell *>(rows->rows[i].cells)[0].value.len = 0;
      }
    }
  };
  const Got g = Run(Posts({"keywords"}, {"value-join"}));
  ASSERT_EQ(GDEFCORE_OK, g.rc) << g.failure.why;
  EXPECT_EQ((Texts{"k1, k2, k3, k4, ", ""}), g.columns[0]);
}

/* `markup` is data here, whatever a page makes of it, and a `number` is one. */
TEST_P(ViewValue, AContributionsOwnWhiteSpaceAndNumbersAreWritten) {
  ModDef * m = NewMod("side");
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Contribute("side.who", "markup"));
  ASSERT_EQ(GDEFCORE_OK, Contribute("side.count", "number"));
  ASSERT_EQ(GDEFCORE_OK, Enable("side", {})) << last_error_;
  Template("m", "\n<% use side.who as w; %><%= w %>\n");
  said_.text = "  <b>\n";
  Got g = Run(Posts({"title"}, {"m"}));
  ASSERT_EQ(GDEFCORE_OK, g.rc) << g.failure.why;
  EXPECT_EQ((Texts{"  <b>\n", "  <b>\n"}), g.columns[0]);
  Template("n", "<% use side.count as n; %><%= n + 1 %>");
  said_.kind = GDEFCORE_CONTRIBUTION_INTEGER;
  g = Run(Posts({"title"}, {"n"}));
  ASSERT_EQ(GDEFCORE_OK, g.rc) << g.failure.why;
  EXPECT_EQ((Texts{"42", "42"}), g.columns[0]);
  said_.kind = GDEFCORE_CONTRIBUTION_FLOAT;
  g = Run(Posts({"title"}, {"n"}));
  ASSERT_EQ(GDEFCORE_OK, g.rc) << g.failure.why;
  ASSERT_EQ(2u, g.columns[0].size());
  EXPECT_EQ(0u, g.columns[0][0].find("2.5")) << g.columns[0][0];
  said_.kind = GDEFCORE_CONTRIBUTION_TEXT;
  Fails(Run(Posts({"title"}, {"n"})), VD_VALUE_FAILED);
}

/* What a `value` variable reads would grow with the rows of a file. */
TEST_P(ViewValue, AValueVariableIsNotContributedToTheKind) {
  ASSERT_EQ(GDEFCORE_OK, Install(NewMod("side")));
  GDEFCORE_Module_Contribution c;
  memset(&c, 0, sizeof c);
  c.size = sizeof c;
  c.kind = "core.viewvalue";
  c.kind_len = 14;
  c.name = "side.obj";
  c.name_len = 8;
  c.type = "value";
  c.type_len = 5;
  c.value_provider = NoValue;
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_module_contribute(host_, "side", 4, &c));
  c.kind = "core.pane";
  c.kind_len = 9;
  EXPECT_EQ(GDEFCORE_OK, gdefcore_module_contribute(host_, "side", 4, &c))
      << "another kind takes it";
}

/* Over two inner lists the total is of both, and nothing under an entry an
 * outer cap left out is fetched or counted. */
TEST_P(ViewValue, TheTotalOverInnerListsIsOfThoseFetched) {
  const std::string p2 = Make("blog.post",
      {{"title", {"third"}}, {"rank", {"3"}}, {"tags", {red_, blue_}}});
  Make("blog.post",
      {{"title", {"fourth"}}, {"rank", {"4"}}, {"related", {p0_, p2}}});
  const char * body =
      "<% use cell; %><%= cell.total %>:<%= cell.values.size %>";
  EXPECT_EQ((Texts{"0:0", "0:0", "0:0", "4:4"}),
      Written("related.tags.label", body));
  EXPECT_EQ((Texts{"0:0", "0:0", "0:0", "2:1"}),
      Written("related.tags.label", body, 0, 1));
}

/* The run's budget has a ceiling, whatever its calls would add up to. */
TEST_P(ViewValue, TheRunsFuelHasACeiling) {
  fuel_ = 100000000;
  Template("spin", "<% for (i = 0; i < 100000; i = i + 1) {} %>a");
  const V v = Posts({"title"}, {"spin"});
  const Got free_run = Run(v);
  ASSERT_EQ(GDEFCORE_OK, free_run.rc) << free_run.failure.why;
  gdefcore_viewvalue_test_limits(free_run.failure.fuel / 4, SIZE_MAX, 0);
  Fails(Run(v), VD_VALUE_TOO_LARGE);
}

TEST_P(ViewValue, AColumnsMemoryHasABudget) {
  Template("hold",
      "<% a = [1]; for (i = 0; i < 18; i = i + 1) { a = a + a; } %>x");
  const V v = Posts({"title"}, {"hold"});
  fuel_ = 100000000;
  const Got free_run = Run(v);
  ASSERT_EQ(GDEFCORE_OK, free_run.rc) << free_run.failure.why;
  ASSERT_GT(free_run.failure.memory, (uint64_t)1 << 20);
  gdefcore_viewvalue_test_limits(0, SIZE_MAX, free_run.failure.memory / 2);
  Fails(Run(v), VD_VALUE_TOO_LARGE);
}

/* A person's value goes through these: no block that held one is given back
 * with it still there. Each mark is text only the copy under test makes. */
TEST_P(ViewValue, NoCopyOfAValueIsFreedUnwiped) {
#ifndef GDEFCORE_ALLOC_PROBE
  GTEST_SKIP() << "the allocator cannot be watched in this build";
#else
  Make("blog.post", {{"title", {"zqxsecretvalue"}}, {"rank", {"3"}}});
  const struct {
    const char * body, * mark, * wrote;
  } cases[] = {
      {"<% use cell; %>mark[<%= cell.value %>", "mark[zqxsecret",
          "mark[zqxsecretvalue"},
      {"<% use cell; %><%= (\"pre \" + cell.value).percent %>",
          "pre zqxsecret", "pre+zqxsecretvalue"},
      {"<% use cell; use upper; %><%= upper(cell.value) %>", "ZQXSECRET",
          "ZQXSECRETVALUE"}};
  /* The watch sees what it is there to see. */
  allocprobe::mark = "zqxcontrol";
  allocprobe::found = 0;
  allocprobe::armed = 1;
  char * volatile block = (char *)malloc(64);
  strcpy(block, "zqxcontrol");
  free(block);
  allocprobe::armed = 0;
  ASSERT_EQ(1, allocprobe::found);
  for (const auto & c : cases) {
    SCOPED_TRACE(c.body);
    const std::string name = "w" + std::to_string(++made_);
    Template(name.c_str(), c.body);
    allocprobe::mark = c.mark;
    allocprobe::found = 0;
    around_ = [](bool on) { allocprobe::armed = on; };
    const Got g = Run(Posts({"title"}, {name}));
    around_ = nullptr;
    allocprobe::mark = NULL;
    ASSERT_EQ(GDEFCORE_OK, g.rc) << g.failure.why;
    ASSERT_EQ(3u, g.columns[0].size());
    EXPECT_EQ(c.wrote, g.columns[0][2]);
    EXPECT_EQ(0, allocprobe::found);
  }
#endif
}

/* Whichever allocation fails, the run is whole or it is out of memory: never a
 * template that failed, or one too large. */
TEST_P(ViewValue, AFailedAllocationIsNeverATemplatesFailure) {
#ifndef GDEFCORE_ALLOC_PROBE
  GTEST_SKIP() << "the allocator cannot be watched in this build";
#else
  if (GetParam() != vdfx::kMemory) {
    GTEST_SKIP() << "one store is enough: the run reads only templates";
  }
  ModDef * m = NewMod("side");
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Contribute("side.who", "text"));
  ASSERT_EQ(GDEFCORE_OK, Enable("side", {})) << last_error_;
  Template("all",
      "<% use cell; use side.who as w; use upper; use url; %>"
      "<%= upper(cell.value) %> <%= w %> <%= url(\"/a\") %>");
  const V v = Posts({"title"}, {"all"});
  const Got whole = Run(v);
  ASSERT_EQ(GDEFCORE_OK, whole.rc) << whole.failure.why;
  allocprobe::fail_at = -1;
  allocprobe::count = 0;
  around_ = [](bool on) { allocprobe::armed = on; };
  (void)Run(v);
  const long total = allocprobe::count;
  ASSERT_GT(total, 0);
  int out_of_memory = 0;
  for (long k = 0; k < total; k++) {
    allocprobe::fail_at = k;
    allocprobe::count = 0;
    allocprobe::fired = 0;
    const Got g = Run(v);
    allocprobe::armed = 0;
    if (!allocprobe::fired) {
      continue;
    }
    ASSERT_EQ(VD_VALUE_OK, g.failure.why) << "allocation " << k;
    if (g.rc == GDEFCORE_OK) {
      ASSERT_EQ(whole.columns, g.columns) << "allocation " << k;
    } else {
      out_of_memory += g.rc == GDEFCORE_ERR_OOM;
    }
  }
  around_ = nullptr;
  allocprobe::fail_at = -1;
  EXPECT_GT(out_of_memory, 0);
#endif
}

INSTANTIATE_TEST_SUITE_P(Backends, ViewValue,
    ::testing::ValuesIn(vdfx::Backends()));

} /* namespace */

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
