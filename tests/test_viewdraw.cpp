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
 * A view's result as the Tang value `view`, and its draw (viewdraw.h): a
 * template that knows nothing of the view walks every node of the value and
 * prints one line for each.
 */

#include "viewdef_fixture.h"

#include "declare_languages.h"

#include "../src/render/render_internal.h"
#include "../src/render/viewdraw.h"

#include <ghoti.io/defiant-core/render.h>
#include <ghoti.io/defiant-core/template.h>
#include <ghoti.io/lang-tang/execution.h>

#include <algorithm>
#include <set>

namespace {

using namespace gfx;
using vdfx::V;

/* Every node of `view`, one per line, found through columns and steps. */
const char kWalker[] =
    "<% use view;\n"
    "function cell(p, c) {\n"
    "  print(p + \"=\"); print(c.value); print(\" lang=\"); print(c.lang);\n"
    "  print(\" locked=\"); print(c.locked); print(\"\\n\");\n"
    "}\n"
    "function head(p, r) {\n"
    "  print(p + \" #id=\"); print(r[\"#id\"]); print(\" #type=\");\n"
    "  print(r[\"#type\"]); print(\" #can=\"); print(r[\"#can\"].update);\n"
    "  print(\"\\n\");\n"
    "}\n"
    "function walk(p, node, steps, i) {\n"
    "  step = steps[i];\n"
    "  here = node[step.key];\n"
    "  q = p + \".\" + step.key;\n"
    "  if (step.list) {\n"
    "    print(q + \" total=\"); print(here.total); print(\" locked=\");\n"
    "    print(here.locked); print(\"\\n\");\n"
    "    n = 0;\n"
    "    for (item : here.items) {\n"
    "      r = q + \"[\" + (n as string) + \"]\";\n"
    "      head(r, item);\n"
    "      walk(r, item, steps, i + 1);\n"
    "      n = n + 1;\n"
    "    }\n"
    "  } else if (i == steps.size - 1) {\n"
    "    cell(q, here);\n"
    "  } else {\n"
    "    head(q, here);\n"
    "    walk(q, here, steps, i + 1);\n"
    "  }\n"
    "}\n"
    "print(\"view \" + view.name + \" total=\"); print(view.total);\n"
    "print(\" page=\"); print(view.page); print(\" page_size=\");\n"
    "print(view.page_size); print(\" sort=\" + view.sort + \"\\n\");\n"
    "for (s : view.sorts) { print(\"sort \" + s.name + \" \" + s.label + \"\\n\"); }\n"
    "for (c : view.columns) {\n"
    "  print(\"column \" + c.key + \" \" + c.label + \" \" + c.type);\n"
    "  for (s : c.steps) { print(\" \" + s.key); if (s.list) { print(\"*\"); } }\n"
    "  print(\"\\n\");\n"
    "}\n"
    "n = 0;\n"
    "for (row : view.rows) {\n"
    "  r = \"row\" + (n as string);\n"
    "  head(r, row);\n"
    "  for (c : view.columns) { walk(r, row, c.steps, 0); }\n"
    "  n = n + 1;\n"
    "}\n"
    "%>";

extern "C" GDEFCORE_Result OnlyListed(GDEFCORE_Callback_Call *,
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

typedef std::map<std::string, std::vector<std::string>> Content;

struct Drawn {
  GDEFCORE_Result prepared = GDEFCORE_OK;
  GDEFCORE_Result result = GDEFCORE_OK;
  std::string why, html;
  int truncated = -1;
  VdQuery * query = NULL;
  VdRows * rows = NULL;
  GDEFCORE_Request * request = NULL;
};

class ViewDraw : public vdfx::ViewDefFixture,
                 public ::testing::WithParamInterface<int> {
 protected:
  std::list<vdfx::Built> built_;
  std::string reader_, ann_, bob_, red_, blue_, p0_, p1_;
  std::set<std::string> allowed_;
  std::map<std::string, std::string> names_;
  std::vector<std::string> statements_;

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
    static const char * const tag[] = {"blog.tag"};
    static const size_t tag_len[] = {8};
    static const char * const person[] = {"blog.person"};
    static const size_t person_len[] = {11};
    static const char * const either[] = {"blog.tag", "blog.person"};
    static const size_t either_len[] = {8, 11};
    static const char * const post[] = {"blog.post"};
    static const size_t post_len[] = {9};
    DefineAccount();
    Define("blog.tag", {gfx::Field("label")});
    Define("blog.person",
        {gfx::Field("username"), Ref("tags", tag, tag_len, 1, 1)});
    GDEFCORE_Field title = gfx::Field("title");
    title.translatable = 1;
    title.indexed = 1;
    GDEFCORE_Field price = Typed("price", GDEFSTOR_FIELD_DECIMAL);
    price.scale = 2;
    Define("blog.post",
        {title, Typed("featured", GDEFSTOR_FIELD_BOOLEAN),
            Typed("count", GDEFSTOR_FIELD_INTEGER), price,
            Typed("ratio", GDEFSTOR_FIELD_FLOAT),
            Typed("day", GDEFSTOR_FIELD_DATE),
            Typed("at", GDEFSTOR_FIELD_DATETIME),
            Ref("author", person, person_len, 1),
            Ref("tags", tag, tag_len, 1, 1),
            Ref("coauthors", person, person_len, 1, 1),
            Typed("keywords", GDEFSTOR_FIELD_TEXT, 1),
            Ref("either", either, either_len, 2),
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
      const bool many = (f.first == "tags" || f.first == "coauthors" ||
                         f.first == "keywords" || f.first == "related");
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
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
    return std::string(id);
  }

  void Data() {
    for (const char * type :
        {"blog.tag", "blog.person", "blog.post"}) {
      const std::string label = std::string("Read ") + type;
      Declare(Perm(label.c_str(), "read", GDEFCORE_ACCESS_ANY, type, NULL,
          NULL));
    }
    Declare(Perm("Update posts", "update", GDEFCORE_ACCESS_ANY, "blog.post",
        NULL, NULL));
    Role("reader");
    for (const char * l : {"Read blog.tag", "Read blog.person",
             "Read blog.post", "Update posts"}) {
      Grant("reader", l);
    }
    reader_ = Principal("reader");
    red_ = Make("blog.tag", {{"label", {"red"}}});
    blue_ = Make("blog.tag", {{"label", {"blue"}}});
    ann_ = Make("blog.person", {{"username", {"ann"}}, {"tags", {red_}}});
    bob_ = Make("blog.person", {{"username", {"bob"}}});
    p0_ = Make("blog.post",
        {{"title", {"p0"}}, {"featured", {"true"}}, {"count", {"5"}},
            {"price", {"1.50"}}, {"ratio", {"0.5"}}, {"day", {"2026-01-02"}},
            {"at", {"2026-01-02T03:04:05Z"}}, {"author", {ann_}},
            {"tags", {red_, blue_}}, {"keywords", {"k1", "k2"}},
            {"coauthors", {bob_}}, {"either", {red_}}});
    p1_ = Make("blog.post",
        {{"title", {"p1"}}, {"featured", {"false"}}, {"either", {bob_}},
            {"related", {p0_}}});
    names_ = {{red_, "RED"}, {blue_, "BLUE"}, {ann_, "ANN"}, {bob_, "BOB"},
        {p0_, "P0"}, {p1_, "P1"}};
  }

  static V Posts(const std::vector<std::string> & fields) {
    V v;
    v.base = "blog.post";
    v.filters.clear();
    v.fields = fields;
    v.sorts = {{"title", "By title", {{"title", 0}}}};
    v.template_name = "walker";
    return v;
  }

  void Template(const char * name, const std::string & body,
      const char * kind = "core.viewresult") {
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
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_apply(cs, "core.template", 13))
        << name;
    gdefcore_changeset_destroy(cs);
  }

  /* Prepare, query and post-fetch, as a runner does. */
  void Fetch(const V & v, const std::vector<std::pair<std::string,
                              std::string>> & args,
      Drawn * out, uint64_t cap = 100, const std::string & lang = "en",
      uint64_t page = 1) {
    built_.emplace_back(v);
    std::vector<VdValue> values;
    for (const auto & a : args) {
      values.push_back({a.first.data(), a.first.size(), a.second.data(),
          a.second.size()});
    }
    static const char * const actions[] = {"update"};
    GDEFSTOR_QueryLanguage chain[2] = {{lang.c_str(), lang.size()},
        {"en", 2}};
    VdRequest q;
    memset(&q, 0, sizeof q);
    q.values = values.data();
    q.value_count = values.size();
    q.languages = chain;
    q.language_count = lang == "en" ? 1 : 2;
    q.request = out->request = Req(reader_);
    q.actions = actions;
    q.action_count = 1;
    q.cap = cap;
    q.page = page;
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

  void Draw(Drawn * out, const VdRows * rows = NULL, uint64_t fuel = 0) {
    char * html = NULL;
    size_t len = 0;
    ASSERT_EQ(GDEFCORE_OK, out->prepared) << out->why;
    out->result = gdefcore_viewdraw(catalog_, out->query,
        rows == NULL ? out->rows : rows, fuel, &html, &len, &out->truncated);
    if (out->result != GDEFCORE_OK) {
      EXPECT_EQ(nullptr, html);
      return;
    }
    out->html.assign(html, len);
    gdefcore_text_free(catalog_, html);
  }

  void Drop(Drawn * d) {
    gdefcore_viewdef_rows_free(catalog_, d->rows);
    gdefcore_viewdef_query_free(d->query);
    d->rows = NULL;
    d->query = NULL;
  }

  Drawn Run(const V & v,
      const std::vector<std::pair<std::string, std::string>> & args = {},
      uint64_t cap = 100, const std::string & lang = "en") {
    Drawn d;
    Fetch(v, args, &d, cap, lang);
    if (d.prepared == GDEFCORE_OK) {
      Draw(&d);
    }
    return d;
  }

  /* The output's lines, public ids spelled by name. */
  std::vector<std::string> Lines(std::string text) {
    for (const auto & n : names_) {
      size_t at = 0;
      while ((at = text.find(n.first, at)) != std::string::npos) {
        text.replace(at, n.first.size(), n.second);
      }
    }
    std::vector<std::string> out;
    size_t start = 0;
    for (size_t i = 0; i < text.size(); i++) {
      if (text[i] == '\n') {
        out.push_back(text.substr(start, i - start));
        start = i + 1;
      }
    }
    return out;
  }

  static size_t Count(const std::vector<std::string> & lines,
      const std::string & line) {
    return (size_t)std::count(lines.begin(), lines.end(), line);
  }

  /* The lines that start with @p head, in order. */
  static std::vector<std::string> Under(const std::vector<std::string> & lines,
      const std::string & head) {
    std::vector<std::string> out;
    for (const std::string & l : lines) {
      if (l.compare(0, head.size(), head) == 0) {
        out.push_back(l);
      }
    }
    return out;
  }
};

/* The blog case: the exact nesting, every node on every row. */
TEST_P(ViewDraw, TheWalkerPrintsEveryNodeOfTheBlog) {
  Template("walker", kWalker);
  V v = Posts({"title", "featured", "author.username", "tags.label",
      "keywords"});
  v.labels = {"Title"};
  Drawn d = Run(v);
  ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
  ASSERT_EQ(GDEFCORE_OK, d.result);
  EXPECT_EQ(0, d.truncated);
  const std::vector<std::string> want = {
      "view posts total=2 page=1 page_size=50 sort=title",
      "sort title By title",
      "column title Title text title",
      "column featured featured boolean featured",
      "column author.username author.username text author username",
      "column tags.label tags.label text tags* label",
      "column keywords keywords text keywords* @value",
      "row0 #id=P0 #type=blog.post #can=true",
      "row0.title=p0 lang=en locked=false",
      "row0.featured=true lang= locked=false",
      "row0.author #id=ANN #type=blog.person #can=false",
      "row0.author.username=ann lang= locked=false",
      "row0.tags total=2 locked=false",
      "row0.tags[0] #id=RED #type=blog.tag #can=false",
      "row0.tags[0].label=red lang= locked=false",
      "row0.tags[1] #id=BLUE #type=blog.tag #can=false",
      "row0.tags[1].label=blue lang= locked=false",
      "row0.keywords total=2 locked=false",
      "row0.keywords[0] #id= #type= #can=false",
      "row0.keywords[0].@value=k1 lang= locked=false",
      "row0.keywords[1] #id= #type= #can=false",
      "row0.keywords[1].@value=k2 lang= locked=false",
      "row1 #id=P1 #type=blog.post #can=true",
      "row1.title=p1 lang=en locked=false",
      "row1.featured=false lang= locked=false",
      "row1.author #id= #type= #can=false",
      "row1.author.username= lang= locked=false",
      "row1.tags total=0 locked=false",
      "row1.keywords total=0 locked=false",
  };
  EXPECT_EQ(want, Lines(d.html)) << d.html;
  Drop(&d);
}

/* Every leaf type: a boolean and an integer are Tang values, the rest the
 * canonical text. */
TEST_P(ViewDraw, EveryTypeHasItsValue) {
  Template("walker", kWalker);
  Template("kinds",
      "<% use view; row = view.rows[0]; %>"
      "<%= row.featured.value == true %> <%= row.count.value + 1 %> "
      "<%= row.price.value + \"!\" %> <%= row.ratio.value + \"!\" %> "
      "<%= row.day.value[0:4] %> "
      "<%= view.rows[1].featured.value ? \"yes\" : \"no\" %>");
  V v = Posts({"featured", "count", "price", "ratio", "day", "at"});
  Drawn d = Run(v);
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
  const std::vector<std::string> lines = Lines(d.html);
  for (const char * line :
      {"column featured featured boolean featured",
          "column count count integer count",
          "column price price decimal price",
          "column ratio ratio float ratio", "column day day date day",
          "column at at datetime at", "row0.count=5 lang= locked=false",
          "row0.price=1.50 lang= locked=false",
          "row0.ratio=0.5 lang= locked=false",
          "row0.day=2026-01-02 lang= locked=false",
          "row0.at=2026-01-02T03:04:05Z lang= locked=false",
          "row1.count= lang= locked=false"}) {
    EXPECT_EQ(1u, Count(lines, line)) << line << "\n" << d.html;
  }
  Drop(&d);
  v.template_name = "kinds";
  d = Run(v);
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
  EXPECT_EQ("true 6 1.50! 0.5! 2026 no", d.html);
  Drop(&d);
}

/* A reference and a field of it, `@creator`, several target types, a reverse
 * step and a fact: one key each, `@value` where a key is both. */
TEST_P(ViewDraw, AKeyThatCanBeSteppedIntoIsARecord) {
  Template("walker", kWalker);
  V v = Posts({"author", "author.username", "tags", "tags.label", "either",
      "either.label", "either.username", "@id", "@creator",
      "<blog.post:related>.title"});
  Drawn d = Run(v);
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why << d.prepared;
  const std::vector<std::string> lines = Lines(d.html);
  for (const char * line :
      {"column author author reference author @value",
          "row0.author.@value=ANN lang= locked=false",
          "row0.author.username=ann lang= locked=false",
          "row0.tags[0].@value=RED lang= locked=false",
          "row0.tags[0].label=red lang= locked=false",
          "row0.either #id=RED #type=blog.tag #can=false",
          "row1.either #id=BOB #type=blog.person #can=false",
          "row0.either.label=red lang= locked=false",
          "row1.either.label= lang= locked=false",
          "row1.either.username=bob lang= locked=false",
          "row0.@id=P0 lang= locked=false",
          "row0.&lt;blog.post:related&gt; total=1 locked=false",
          "row0.&lt;blog.post:related&gt;[0] #id=P1 #type=blog.post "
          "#can=true",
          "row0.&lt;blog.post:related&gt;[0].title=p1 lang=en locked=false",
          "row1.&lt;blog.post:related&gt; total=0 locked=false",
          "row0.@creator #id= #type= #can=false",
          "row0.@creator.@value= lang= locked=false"}) {
    /* A record two columns go through is walked for each. */
    EXPECT_NE(0u, Count(lines, line)) << line << "\n" << d.html;
  }
  Drop(&d);
}

/* A named path through two lists: two levels under the one key. */
TEST_P(ViewDraw, ANamedPathThroughTwoListsNestsTwice) {
  Template("walker", kWalker);
  ModDef * m = NewMod("t");
  m->Path("deep", "blog.post",
      {ModDef::Field_("related"), ModDef::Field_("tags")});
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Enable("t", {})) << last_error_;
  Drawn d = Run(Posts({"title", "{t.deep}.label"}));
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
  const std::vector<std::string> lines = Lines(d.html);
  EXPECT_EQ(1u,
      Count(lines, "column {t.deep}.label {t.deep}.label text {t.deep}* "
                   "{t.deep}* label"))
      << d.html;
  const std::vector<std::string> want = {
      "row1.{t.deep} total=1 locked=false",
      "row1.{t.deep}[0] #id=P0 #type=blog.post #can=true",
      "row1.{t.deep}[0].{t.deep} total=2 locked=false",
      "row1.{t.deep}[0].{t.deep}[0] #id=RED #type=blog.tag #can=false",
      "row1.{t.deep}[0].{t.deep}[0].label=red lang= locked=false",
      "row1.{t.deep}[0].{t.deep}[1] #id=BLUE #type=blog.tag #can=false",
      "row1.{t.deep}[0].{t.deep}[1].label=blue lang= locked=false",
  };
  EXPECT_EQ(want, Under(lines, "row1.{")) << d.html;
  EXPECT_EQ(1u, Count(lines, "row0.{t.deep} total=0 locked=false"));
  Drop(&d);
}

/* A cap, a page past the end and a fallback language. */
TEST_P(ViewDraw, CutListsEmptyPagesAndLanguages) {
  Template("walker", kWalker);
  V v = Posts({"title", "tags.label"});
  Drawn d = Run(v, {}, 1, "fr");
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
  std::vector<std::string> lines = Lines(d.html);
  EXPECT_EQ(1u, Count(lines, "row0.tags total=2 locked=false")) << d.html;
  EXPECT_EQ(1u, Under(lines, "row0.tags[0] ").size());
  EXPECT_EQ(0u, Under(lines, "row0.tags[1]").size());
  EXPECT_EQ(1u, Count(lines, "row0.title=p0 lang=en locked=false"));
  Drop(&d);
  Drawn empty;
  Fetch(v, {}, &empty, 100, "en", 9);
  Draw(&empty);
  ASSERT_EQ(GDEFCORE_OK, empty.result);
  lines = Lines(empty.html);
  EXPECT_EQ(1u, Count(lines, "view posts total=2 page=9 page_size=50 "
                             "sort=title"))
      << empty.html;
  EXPECT_EQ(0u, Under(lines, "row").size());
  Drop(&empty);
}

/* A callback that refuses: a locked cell, a locked list and every cell under
 * a locked record, with no value anywhere. An unreadable record is the same
 * bytes as none. */
TEST_P(ViewDraw, LockedAndHiddenShowNothing) {
  Template("walker", kWalker);
  ModDef * m = NewMod("billing");
  const struct {
    const char * name, * perm;
  } fields[] = {{"count", "Paid count"}, {"tags", "Paid tags"},
      {"author", "Paid author"}};
  std::vector<std::string> confirm;
  for (const auto & f : fields) {
    m->Perm(f.perm, "read", GDEFCORE_ACCESS_ANY, "blog.post", f.name);
    m->Callback(f.name, GDEFCORE_CALLBACK_FIELD, f.perm, "blog.post", f.name,
        OnlyListed, &allowed_, GDEFCORE_CALLBACK_CACHE_TOKEN,
        GDEFCORE_CALLBACK_LOCKED);
    confirm.push_back(std::string("Module billing decides ") + f.perm +
                      " per entity with its callback " + f.name +
                      " (field scope, high risk): its breadth cannot be "
                      "judged.");
  }
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Enable("billing", confirm)) << last_error_;
  Drawn d = Run(Posts({"title", "count", "author.username", "tags.label"}));
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
  const std::vector<std::string> lines = Lines(d.html);
  for (const char * line : {"row0.count= lang= locked=true",
           "row0.tags total=0 locked=true",
           "row0.author #id= #type= #can=false",
           "row0.author.username= lang= locked=true"}) {
    EXPECT_EQ(1u, Count(lines, line)) << line << "\n" << d.html;
  }
  EXPECT_EQ(std::string::npos, d.html.find("=5 "));
  EXPECT_EQ(std::string::npos, d.html.find("ann"));
  EXPECT_EQ(std::string::npos, d.html.find("red"));
  Drop(&d);
}

TEST_P(ViewDraw, NoAuthorAndAnUnreadableOneAreTheSameBytes) {
  Template("walker", kWalker);
  const std::string carol = Make("blog.person", {{"username", {"carol"}}});
  Declare(Perm("Read ann", "read", 0, "blog.person", NULL,
      "(= field.username \"ann\")"));
  Role("narrow");
  Grant("narrow", "Read blog.post");
  Grant("narrow", "Read ann");
  reader_ = Principal("narrow");
  V v = Posts({"author.username"});
  Make("blog.post", {{"title", {"p2"}}, {"author", {carol}}});
  Drawn d = Run(v);
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
  std::vector<std::string> one, two;
  for (const std::string & l : Lines(d.html)) {
    if (l.compare(0, 5, "row1.") == 0) {
      one.push_back(l.substr(5));
    } else if (l.compare(0, 5, "row2.") == 0) {
      two.push_back(l.substr(5));
    }
  }
  ASSERT_EQ(2u, one.size()) << d.html;
  EXPECT_EQ(one, two);
  EXPECT_EQ("author #id= #type= #can=false", one[0]);
  Drop(&d);
}

/* The hostile text: every value, label and argument, and a key that holds
 * `<>`, through every way a template has of printing them. */
TEST_P(ViewDraw, HostileTextIsInert) {
  const std::string bad = "<>\"'&</td><script>";
  Template("walker", kWalker);
  Template("hostile",
      "<% use view; use upper; use lower;\n"
      "row = view.rows[0];\n"
      "t = row.title.value;\n"
      "print(t); print(t[0:8]); print(t + t); print(t as string);\n"
      "print(t[0]); print(t[1]); print(upper(t)); print(lower(t));\n"
      "print(upper(t + \"<i>\", \"tr\")); print(upper(\"<u>\"));\n"
      "print(row); print(view); print(view.rows); print(view.columns);\n"
      "print(row.tags); print(row.tags.items); print(view.args);\n"
      "print(view.args.q); print(view.sorts);\n"
      "for (k : row) { print(k); }\n"
      "for (c : view.columns) { print(c.key); print(c.label); }\n"
      "print(row[\"<blog.post:related>\"]);\n"
      "%>");
  red_ = Make("blog.tag", {{"label", {bad}}});
  const std::string p = Make("blog.post",
      {{"title", {"a" + bad}}, {"tags", {red_}}, {"keywords", {bad}}});
  Make("blog.post", {{"title", {bad}}, {"related", {p}}});
  V v = Posts({"title", "tags.label", "keywords",
      "<blog.post:related>.title"});
  v.labels = {bad, bad, bad, bad};
  v.sorts = {{"title", bad, {{"title", 0}}}};
  v.args = {{"q", GDEFCORE_VIEW_SOURCE_EXPOSED, ""}};
  v.Filter("(!= (path \"title\") $q)", 1);
  for (const char * name : {"walker", "hostile"}) {
    SCOPED_TRACE(name);
    v.template_name = name;
    Drawn d = Run(v, {{"q", "z" + bad}});
    ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
    EXPECT_EQ(std::string::npos, d.html.find('<')) << d.html;
    EXPECT_EQ(std::string::npos, d.html.find('>')) << d.html;
    /* A container printed whole quotes its keys, so only the text's own
     * quote marks, which stand together, are looked for. */
    EXPECT_EQ(std::string::npos, d.html.find('\'')) << d.html;
    EXPECT_EQ(std::string::npos, d.html.find(">\"")) << d.html;
    for (size_t at = d.html.find('&'); at != std::string::npos;
        at = d.html.find('&', at + 1)) {
      const size_t end = d.html.find(';', at);
      ASSERT_NE(std::string::npos, end) << d.html.substr(at, 20);
      EXPECT_LE(end - at, 6u) << d.html.substr(at, 20);
    }
    /* CONTROL: the text is there, escaped. */
    EXPECT_NE(std::string::npos, d.html.find("&lt;/td&gt;")) << d.html;
    Drop(&d);
  }
}

TEST_P(ViewDraw, UpperAndLowerMapInFull) {
  Template("case",
      "<% use upper; use lower; %>"
      "<%= upper(\"stra\xc3\x9f" "e \xc3\xa9\") %>|"
      "<%= upper(\"i\", \"TR\") %>|<%= upper(\"i\", \"az-AZ\") %>|"
      "<%= upper(\"i\") %>|<%= upper(\"i\", \"trx\") %>|"
      "<%= lower(\"I\", \"tr_TR\") %>|<%= lower(\"I\", null) %>|"
      "<%= lower(\"\xc3\x8c\", \"lt\") %>|"
      "<%= upper(5) %>|<%= lower(null) %>|<%= upper(\"a<\") %>");
  V v = Posts({"title"});
  v.template_name = "case";
  Drawn d = Run(v);
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
  EXPECT_EQ("STRASSE \xc3\x89|\xc4\xb0|\xc4\xb0|I|I|\xc4\xb1|i|"
            "i\xcc\x87\xcc\x80|||A&lt;",
      d.html);
  Drop(&d);
}

TEST_P(ViewDraw, WhatCannotBeDrawnWritesNothing) {
  Template("walker", kWalker);
  Template("other", "<% use name; %>", "core.sitename");
  V v = Posts({"title"});
  v.template_name = "missing";
  Drawn d = Run(v);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, d.result);
  Drop(&d);
  v.template_name = "other";
  d = Run(v);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, d.result);
  Drop(&d);
  /* A sealed value, and text that is not UTF-8. */
  v.template_name = "walker";
  v.args = {{"q", GDEFCORE_VIEW_SOURCE_EXPOSED, ""}};
  v.Filter("(!= (path \"title\") $q)", 1);
  Drawn f;
  Fetch(v, {{"q", "zz"}}, &f);
  ASSERT_EQ(GDEFCORE_OK, f.prepared) << f.why;
  VdCell * cell = const_cast<VdCell *>(&f.rows->rows[0].cells[0]);
  cell->value.subject = (const uint8_t *)"s";
  cell->value.subject_len = 1;
  Draw(&f);
  EXPECT_EQ(GDEFCORE_ERR_INTERNAL, f.result);
  cell->value.subject = NULL;
  cell->value.subject_len = 0;
  const char * kept = f.query->arg_values[0];
  f.query->arg_values[0] = "\xff\xfe";
  Draw(&f);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, f.result);
  f.query->arg_values[0] = kept;
  Draw(&f);
  EXPECT_EQ(GDEFCORE_OK, f.result) << "control";
  Drop(&f);
}

/* A large page is drawn whole, a value past a description's ceiling is a
 * limit, and a budget that stops the template says so. */
TEST_P(ViewDraw, LargePagesLimitsAndTruncation) {
  Template("walker", kWalker);
  Drawn d;
  Fetch(Posts({"title", "tags.label"}), {}, &d);
  ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
  /* The first post and its two tags, a thousand times over. */
  std::vector<VdRow> many;
  ASSERT_EQ(4u, d.rows->count + 0u);
  for (int i = 0; i < 2000; i++) {
    for (size_t r = 0; r < 3; r++) {
      many.push_back(d.rows->rows[r]);
    }
  }
  VdRows rows = *d.rows;
  rows.rows = many.data();
  rows.count = many.size();
  Draw(&d, &rows);
  ASSERT_EQ(GDEFCORE_OK, d.result);
  EXPECT_EQ(0, d.truncated);
  EXPECT_EQ(1u, Count(Lines(d.html), "row1999.tags[1].label=blue lang= "
                                     "locked=false"));
  EXPECT_EQ(1, gdefcore_request_cacheable(d.request)) << "control";
  /* Past the bytes a description holds. */
  const std::string big((size_t)1 << 20, 'x');
  std::vector<VdCell> cells(d.rows->cell_count);
  cells[0] = d.rows->rows[0].cells[0];
  cells[0].value.bytes = (const uint8_t *)big.data();
  cells[0].value.len = big.size();
  std::vector<VdRow> heavy(257, d.rows->rows[0]);
  for (VdRow & row : heavy) {
    row.cells = cells.data();
  }
  rows.rows = heavy.data();
  rows.count = heavy.size();
  Draw(&d, &rows);
  EXPECT_EQ(GDEFCORE_ERR_LIMIT, d.result);
  /* A small budget: what was drawn, and no cache for it. */
  rows.rows = many.data();
  rows.count = many.size();
  Draw(&d, &rows, 200000);
  ASSERT_EQ(GDEFCORE_OK, d.result);
  EXPECT_EQ(1, d.truncated);
  EXPECT_EQ(0, gdefcore_request_cacheable(d.request));
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 4, &cache));
  EXPECT_NE(GDEFCORE_OK,
      gdefcore_fragment_put(cache, d.request, "k", 1, d.html.data(),
          d.html.size()));
  gdefcore_fragment_cache_destroy(cache);
  Drop(&d);
}

/* The same bytes whether the template is compiled or interpreted. */
TEST_P(ViewDraw, TheJitDrawsTheSame) {
  Template("walker", kWalker);
  const V v = Posts({"title", "author.username", "tags.label", "keywords"});
  std::string out[2];
  for (int i = 0; i < 2; i++) {
    gdefcore_render_jit_threshold(i);
    Drawn d = Run(v);
    EXPECT_EQ(GDEFCORE_OK, d.result);
    out[i] = d.html;
    Drop(&d);
  }
  gdefcore_render_jit_threshold(-1);
  EXPECT_FALSE(out[0].empty());
  EXPECT_EQ(out[0], out[1]);
}

/* A template of the kind previews over a made-up result of the same shape. */
TEST_P(ViewDraw, APreviewHasASampleResult) {
  char * out = NULL;
  size_t len = 0;
  Template("walker", kWalker);
  Role("editor");
  ASSERT_EQ(GDEFCORE_OK, GrantWhen("editor", "Edit templates",
                             "(= field.kind \"core.viewresult\")"));
  GDEFCORE_Request * request = Req(Principal("editor"));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_render_sample(catalog_, request, "core.viewresult", 15, kWalker,
          strlen(kWalker), "live", 4, 2000000, &out, &len, NULL));
  const std::vector<std::string> lines = Lines(std::string(out, len));
  gdefcore_text_free(catalog_, out);
  for (const char * line :
      {"row0 #id=sample-row #type=sample.type #can=true",
          "row0.title=Sample title lang= locked=false",
          "row0.tags[0].label=Sample tag lang= locked=false",
          "row0.summary= lang= locked=true"}) {
    EXPECT_EQ(1u, Count(lines, line)) << line;
  }
}

INSTANTIATE_TEST_SUITE_P(Stores, ViewDraw, ::testing::Values(0, 1));

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
