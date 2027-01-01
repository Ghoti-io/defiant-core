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

extern "C" {
#include "../src/entity/entity_internal.h"
}
#include "../src/render/render_internal.h"
#include "../src/render/viewdraw.h"

#include <ghoti.io/defiant-core/render.h>
#include <ghoti.io/defiant-core/template.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-core/relation.h>
#include <ghoti.io/lang-tang/execution.h>

#include <ghoti.io/defiant-core/view.h>

#include <ghoti.io/defiant-storage/model.h>

#include <algorithm>
#include <functional>
#include <regex>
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

extern "C" GDEFCORE_Result Who(GDEFCORE_Request *, void *,
    GDEFCORE_Contribution_Value * out) {
  out->kind = GDEFCORE_CONTRIBUTION_TEXT;
  out->text = "someone";
  out->text_len = 7;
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
  /* What a run is asked beyond its arguments, cap, language and page. */
  std::string sort_;
  uint64_t row_budget_ = 0;
  std::vector<std::string> actions_ = {"update"};
  std::string chain_first_; /* a query language before the request's */
  std::function<void()> between_; /* after prepare, before the query */
  bool crowd_ = false; /* the request has all the dependencies it keeps */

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
    GDEFCORE_Field inner[2] = {Typed("qty", GDEFSTOR_FIELD_INTEGER),
        Ref("tag", tag, tag_len, 1)};
    GDEFCORE_Field group = Typed("lines", GDEFSTOR_FIELD_GROUP, 1);
    group.children = inner;
    group.child_count = 2;
    Define("blog.post",
        {title, group, Typed("featured", GDEFSTOR_FIELD_BOOLEAN),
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
    size_t line = 0;
    for (const auto & f : content) {
      if (f.first.compare(0, 6, "lines.") == 0) {
        if (line == 0) {
          EXPECT_EQ(GDEFCORE_OK,
              gdefcore_tree_add(tree, 0, "lines", 5, 0, &line));
        }
        EXPECT_EQ(GDEFCORE_OK,
            gdefcore_tree_set(tree, line, f.first.data() + 6,
                f.first.size() - 6, f.second[0].data(), f.second[0].size()));
        continue;
      }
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
    /* Accounts are configuration: writing one is confirmed by type name. */
    const bool account = strcmp(type, "core.account") == 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs,
                               account ? type : NULL,
                               account ? strlen(type) : 0));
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
    std::vector<const char *> actions;
    for (const std::string & a : actions_) {
      actions.push_back(a.c_str());
    }
    GDEFSTOR_QueryLanguage chain[3];
    size_t links = 0;
    if (!chain_first_.empty()) {
      chain[links++] = {chain_first_.c_str(), chain_first_.size()};
    }
    chain[links++] = {lang.c_str(), lang.size()};
    if (lang != "en") {
      chain[links++] = {"en", 2};
    }
    VdRequest q;
    memset(&q, 0, sizeof q);
    q.values = values.data();
    q.value_count = values.size();
    q.languages = chain;
    q.language_count = links;
    q.request = out->request = Req(reader_);
    q.actions = actions.data();
    q.action_count = actions.size();
    q.sort = sort_.c_str();
    q.sort_len = sort_.size();
    q.row_budget = row_budget_;
    for (int i = 0; crowd_ && i <= GDEFCORE_REQUEST_READS_MAX; i++) {
      ASSERT_EQ(GDEFCORE_OK, gdefcore_request_record_dependency(q.request,
                                 p0_.data(), p0_.size(), 1000 + i));
    }
    q.default_cap = cap;
    q.page = page;
    char why[400] = "";
    out->prepared = gdefcore_viewdef_prepare(catalog_, &built_.back().def, &q,
        &out->query, why, sizeof why);
    out->why = why;
    if (out->prepared != GDEFCORE_OK) {
      return;
    }
    if (between_) {
      std::function<void()> once;
      once.swap(between_);
      once();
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

  std::string KeyOf(const Drawn & d) {
    char * key = NULL;
    size_t len = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_viewdraw_key(catalog_, d.query, &key, &len));
    std::string out(key == NULL ? "" : std::string(key, len));
    gdefcore_text_free(catalog_, key);
    return out;
  }

  /* The key of one run of @p v, from prepare to after the fetch. */
  std::string Key(const V & v,
      const std::vector<std::pair<std::string, std::string>> & args = {},
      uint64_t cap = 100, const std::string & lang = "en",
      uint64_t page = 1) {
    Drawn d;
    Fetch(v, args, &d, cap, lang, page);
    EXPECT_EQ(GDEFCORE_OK, d.prepared) << d.why;
    if (d.prepared != GDEFCORE_OK) {
      return "";
    }
    const std::string out = KeyOf(d);
    Drop(&d);
    return out;
  }

  static std::string Mark(const char * type) {
    char mark[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_ent_type_mark(type, strlen(type), mark));
    return mark;
  }

  /* How many writes of @p type the store has counted. */
  uint64_t Writes(const char * type) {
    char marks[1][GDEFCORE_PUBLIC_ID_LEN + 1];
    uint64_t n = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_ent_type_mark(type, strlen(type), marks[0]));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_ent_type_writes(catalog_, marks, 1, &n));
    return n;
  }

  /* Move @p type's write counter by the store's port, which leaves the
   * config epoch where it is. */
  void CountWrite(const char * type) {
    const std::string name = "core.t:" + Mark(type);
    GDEFSTOR_Write * write = NULL;
    uint64_t value = 0;
    ASSERT_EQ(GDEFSTOR_OK,
        gdefstor_write_begin(store_, kTenant, 1, NULL, &write));
    ASSERT_EQ(GDEFSTOR_OK,
        gdefstor_counter_next(write, name.data(), name.size(), &value));
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_commit(write));
  }

  /* Apply what @p stage puts in a changeset of its own. */
  void Write(const std::function<GDEFCORE_Result(GDEFCORE_Changeset *)> &
                 stage) {
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, stage(cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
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
  V v = Posts({"title", "count", "author.username", "tags.label"});
  v.template_name = "";
  d = Run(v);
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
  const std::string mark = "<td><span class=\"locked\">[locked]</span></td>";
  EXPECT_NE(std::string::npos,
      d.html.find("</span></td>" + mark + mark + mark + "</tr>"))
      << d.html;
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

/* What is left of a default template's output once its own tags are out: the
 * text of the data, which must hold nothing that could end it. */
std::string Text(std::string html) {
  static const std::regex tag(
      "</?(table|thead|tbody|tr|th|td|ul|li|dl|dt|dd|span|p)"
      "( (class|lang)=\"[a-z-]*\")?>");
  return std::regex_replace(html, tag, " ");
}

/* The defaults, exactly: a flat table and list, with a boolean, a followed
 * reference, a list of records and a list of values, and nothing on the
 * second row. */
TEST_P(ViewDraw, TheDefaultsDrawTheBlog) {
  V v = Posts({"title", "featured", "author.username", "tags.label",
      "keywords"});
  v.labels = {"Title"};
  v.template_name = "";
  Drawn d = Run(v);
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
  EXPECT_EQ(0, d.truncated);
  const std::string cells[2][5] = {
      {"<span lang=\"en\">p0</span>", "true", "ann",
          "<ul><li>red</li><li>blue</li></ul>",
          "<ul><li>k1</li><li>k2</li></ul>"},
      {"<span lang=\"en\">p1</span>", "false", "", "", ""}};
  const std::string labels[5] = {
      "Title", "featured", "author.username", "tags.label", "keywords"};
  std::string table = "<table class=\"view\"><thead><tr>";
  for (const std::string & l : labels) {
    table += "<th>" + l + "</th>";
  }
  table += "</tr></thead><tbody>";
  std::string list = "<ul class=\"view\">";
  for (const auto & row : cells) {
    table += "<tr>";
    list += "<li><dl>";
    for (int c = 0; c < 5; c++) {
      table += "<td>" + row[c] + "</td>";
      list += "<dt>" + labels[c] + "</dt><dd>" + row[c] + "</dd>";
    }
    table += "</tr>";
    list += "</dl></li>";
  }
  EXPECT_EQ(table + "</tbody></table>", d.html);
  Drop(&d);
  v.template_name = "view-list";
  d = Run(v);
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
  EXPECT_EQ(list + "</ul>", d.html);
  Drop(&d);
  /* A cut list says how many more there are, and a fallback its language. */
  v.template_name = "";
  d = Run(v, {}, 1, "fr");
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
  EXPECT_NE(std::string::npos,
      d.html.find("<ul><li>red</li></ul><span class=\"more\">+1</span>"))
      << d.html;
  EXPECT_NE(std::string::npos, d.html.find("<span lang=\"en\">p0</span>"));
  Drop(&d);
  /* No rows: no body. */
  Drawn empty;
  Fetch(v, {}, &empty, 100, "en", 9);
  Draw(&empty);
  ASSERT_EQ(GDEFCORE_OK, empty.result);
  EXPECT_EQ(std::string::npos, empty.html.find("<tbody")) << empty.html;
  EXPECT_EQ(std::string::npos, empty.html.find("<td")) << empty.html;
  EXPECT_NE(std::string::npos, empty.html.find("<th>Title</th>"));
  const std::string none = "<p class=\"empty\">No results.</p>";
  EXPECT_NE(std::string::npos, empty.html.find("</table>" + none))
      << empty.html;
  Drop(&empty);
  v.template_name = "view-list";
  Drawn bare;
  Fetch(v, {}, &bare, 100, "en", 9);
  Draw(&bare);
  ASSERT_EQ(GDEFCORE_OK, bare.result);
  EXPECT_EQ(none, bare.html);
  Drop(&bare);
}

/* Every kind of step a column can take, four deep at the deepest, with the
 * hostile text in what they reach, the labels and the keys. */
TEST_P(ViewDraw, TheDefaultsDrawEveryShapeAndKeepTextInert) {
  const std::string bad = "zq<>\"'&</td><script>";
  ModDef * m = NewMod("t");
  m->Relation("t.editor", {{"post", GDEFCORE_RELATION_ENTITY, "blog.post"},
                              {"user", GDEFCORE_RELATION_ENTITY,
                                  "blog.person"}});
  m->Path("editors", "blog.post", {ModDef::Across("t.editor", "post", "user")});
  m->Path("deep", "blog.post",
      {ModDef::Field_("related"), ModDef::Field_("tags")});
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Enable("t", {})) << last_error_;
  const std::string tag = Make("blog.tag", {{"label", {bad}}});
  const std::string who =
      Make("blog.person", {{"username", {bad}}, {"tags", {tag}}});
  const std::string inner = Make("blog.post",
      {{"title", {"a" + bad}}, {"author", {who}}, {"tags", {tag}},
          {"coauthors", {who}}, {"keywords", {bad}}, {"lines.qty", {"7"}},
          {"lines.tag", {tag}}});
  const std::string outer =
      Make("blog.post", {{"title", {bad}}, {"related", {inner}}});
  const char * row[2] = {inner.c_str(), who.c_str()};
  const size_t lens[2] = {inner.size(), who.size()};
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_relation_add(catalog_, "t", 1, "t.editor", 8, row, lens, 2,
          NULL, 0, NULL));
  V v = Posts({"title", "author", "author.username", "tags.label", "keywords",
      "lines.qty", "lines.tag.label", "<blog.post:related>.title",
      "related.coauthors.tags.label", "{t.deep}.label", "{t.editors}.username",
      "@creator.username"});
  v.labels = std::vector<std::string>(v.fields.size(), bad);
  for (const char * name : {"", "view-list", "walker"}) {
    SCOPED_TRACE(name);
    if (std::string(name) == "walker") {
      Template("walker", kWalker);
    }
    v.template_name = name;
    Drawn d = Run(v);
    ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
    EXPECT_EQ(0, d.truncated);
    EXPECT_EQ(std::string::npos, d.html.find("lang=\"\"")) << d.html;
    const std::string text = Text(d.html);
    EXPECT_EQ(std::string::npos, text.find('<')) << d.html;
    EXPECT_EQ(std::string::npos, text.find('>')) << d.html;
    EXPECT_EQ(std::string::npos, text.find('\'')) << d.html;
    if (std::string(name) != "walker") {
      EXPECT_EQ(std::string::npos, text.find('"')) << d.html;
      /* The label of every column, and each shape's own value. */
      EXPECT_NE(std::string::npos, d.html.find("zq&lt;&gt;")) << d.html;
      EXPECT_NE(std::string::npos, d.html.find(">7<")) << d.html;
      EXPECT_NE(std::string::npos,
          d.html.find("<ul><li><ul><li><ul><li>zq&lt;"))
          << "four deep\n" << d.html;
      EXPECT_NE(std::string::npos, d.html.find("<span lang=\"en\">azq&lt;"))
          << d.html;
    } else {
      /* CAP-7: what knows nothing of the view prints the group's cells. */
      EXPECT_NE(std::string::npos, d.html.find(".lines[0].qty=7 "));
      EXPECT_NE(std::string::npos, d.html.find(".lines[0].tag.label=zq&lt;"));
      EXPECT_NE(std::string::npos,
          d.html.find(".{t.editors}[0].username=zq&lt;"))
          << d.html;
    }
    for (size_t at = d.html.find("zq"); at != std::string::npos;
        at = d.html.find("zq", at + 1)) {
      EXPECT_EQ("&lt;", d.html.substr(at + 2, 4)) << d.html.substr(at, 20);
    }
    Drop(&d);
  }
}

/* Each formatter of the old runner, written in Tang, gives the old runner's
 * cell for the same ASCII value, an empty one included. These are the examples
 * of documentation/templates.md. */
TEST_P(ViewDraw, EachOldFormatterIsWrittenInTang) {
  ASSERT_EQ(GDEFCORE_OK, gdefcore_view_declare(catalog_));
  Make("blog.post",
      {{"title", {"Alpha beta"}}, {"featured", {"true"}},
          {"day", {"2026-03-04"}}, {"at", {"2026-03-04T05:06:07Z"}},
          {"keywords", {"one", "two", "three"}}});
  Make("blog.post", {{"title", {"Cd"}}, {"featured", {"false"}}});
  Make("blog.post", {{"title", {"Ef"}}});
  static const struct {
    const char * field, * formatter;
  } kColumns[] = {{"title", "raw"}, {"title", "upper"}, {"title", "lower"},
      {"title", "truncate-3"}, {"featured", "raw"}, {"featured", "yesno"},
      {"day", "date"}, {"at", "date"}, {"keywords", "count"},
      {"keywords", "join"}};
  const size_t n = sizeof kColumns / sizeof kColumns[0];
  std::vector<GDEFCORE_View_Column> columns(n);
  /* Two columns may not share a heading. */
  std::vector<std::string> headings(n);
  for (size_t i = 0; i < n; i++) {
    headings[i] = "c" + std::to_string(i);
    memset(&columns[i], 0, sizeof columns[i]);
    columns[i].size = sizeof columns[i];
    columns[i].field = kColumns[i].field;
    columns[i].field_len = strlen(kColumns[i].field);
    columns[i].formatter = kColumns[i].formatter;
    columns[i].formatter_len = strlen(kColumns[i].formatter);
    columns[i].label = headings[i].data();
    columns[i].label_len = headings[i].size();
  }
  GDEFCORE_View_Def old;
  memset(&old, 0, sizeof old);
  old.size = sizeof old;
  old.name = "old";
  old.name_len = 3;
  old.type = "blog.post";
  old.type_len = 9;
  old.sort = "title";
  old.sort_len = 5;
  old.columns = columns.data();
  old.column_count = n;
  old.format = GDEFCORE_VIEW_FORMAT_TABLE;
  old.limit = 50;
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_view_stage(cs, &old));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_apply(cs, GDEFCORE_VIEW_TYPE,
          strlen(GDEFCORE_VIEW_TYPE)));
  gdefcore_changeset_destroy(cs);
  GDEFCORE_View_Result * r = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_view_run(catalog_, Req(reader_), "old", 3, NULL, 0, 0, &r));
  std::string want;
  ASSERT_EQ(5u, gdefcore_view_result_rows(r));
  for (size_t row = 0; row < gdefcore_view_result_rows(r); row++) {
    for (size_t c = 0; c < n; c++) {
      size_t len = 0;
      const char * cell = gdefcore_view_result_cell(r, row, c, &len);
      want += std::string(cell, len) + "|";
    }
    want += "\n";
  }
  gdefcore_view_result_free(r);
  Template("formats",
      "<% use view; use upper; use lower;\n"
      "for (row : view.rows) {\n"
      "  t = row.title.value;\n"
      "  print(t); print(\"|\");\n"
      "  print(upper(t)); print(\"|\");\n"
      "  print(lower(t)); print(\"|\");\n"
      "  if (t != null && t.length > 3) { print(t[0:3] + \"...\"); }\n"
      "  else { print(t); }\n"
      "  print(\"|\");\n"
      "  b = row.featured.value;\n"
      "  print(b); print(\"|\");\n"
      "  print(b == null ? \"\" : (b ? \"yes\" : \"no\")); print(\"|\");\n"
      "  d = row.day.value;\n"
      "  if (d != null) { print(d[0:10]); }\n"
      "  print(\"|\");\n"
      "  a = row.at.value;\n"
      "  if (a != null) { print(a[0:10]); }\n"
      "  print(\"|\");\n"
      "  print(row.keywords.total); print(\"|\");\n"
      "  sep = \"\";\n"
      "  for (item : row.keywords.items) {\n"
      "    print(sep); print(item[\"@value\"].value);\n"
      "    sep = \", \";\n"
      "  }\n"
      "  print(\"|\\n\");\n"
      "}\n"
      "%>");
  V v = Posts({"title", "featured", "day", "at", "keywords"});
  v.template_name = "formats";
  Drawn d = Run(v);
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
  EXPECT_EQ(want, d.html);
  /* CONTROL: the cut, the yes and the count are there to be compared. */
  EXPECT_NE(std::string::npos, want.find("Alp...|true|yes|2026-03-04|"));
  EXPECT_NE(std::string::npos, want.find("|3|one, two, three|"));
  EXPECT_NE(std::string::npos, want.find("Ef|EF|ef|Ef||||"));
  Drop(&d);
}

/* The stored defaults validate as the kind, and hold nothing that turns
 * escaping off or changes it. */
TEST_P(ViewDraw, TheDefaultsValidate) {
  for (const char * name : {"view-table", "view-list"}) {
    SCOPED_TRACE(name);
    const std::string id = vdfx::TemplateId(catalog_, name);
    ASSERT_FALSE(id.empty());
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t n = 0;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_values(catalog_, NULL, GDEFCORE_VIEW_CURRENT,
            id.data(), id.size(), "en", 2, "body", 4, &texts, &lens, &n));
    ASSERT_EQ(1u, n);
    const std::string body(texts[0], lens[0]);
    gdefcore_values_free(catalog_, texts, lens, n);
    GDEFCORE_Template_Report * report = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_template_validate(catalog_, NULL, "core.viewresult", 15,
            body.data(), body.size(), &report));
    EXPECT_EQ(0u, gdefcore_template_report_count(report));
    gdefcore_template_report_free(report);
    for (const char * no : {".raw", ".html", ".percent", ".javascript"}) {
      EXPECT_EQ(std::string::npos, body.find(no)) << no;
    }
  }
}

/* The budget the draw computes draws the blog case whole with either default,
 * at 200 posts and at 2,000. */
TEST_P(ViewDraw, TheDefaultsDrawALargeBlogWhole) {
  const std::string green = Make("blog.tag", {{"label", {"green"}}});
  const std::string cat = Make("blog.person",
      {{"username", {"catherine"}}, {"tags", {red_, blue_}}});
  const std::string dan = Make("blog.person",
      {{"username", {"dan"}}, {"tags", {green, red_}}});
  Make("blog.post",
      {{"title", {"A post with a title of a usual length"}}, {"author", {cat}},
          {"tags", {red_, blue_, green}}, {"coauthors", {cat, dan}}});
  V v = Posts({"title", "author.username", "tags.label", "coauthors.username",
      "coauthors.tags.label"});
  v.template_name = "";
  Drawn d;
  Fetch(v, {}, &d);
  ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
  /* The first post and everything under it, over and over. */
  size_t block = 1;
  while (block < d.rows->count && d.rows->rows[block].node != 0) {
    block++;
  }
  ASSERT_EQ(10u, block);
  d.query->base_path = "/v/posts";
  d.query->base_path_len = 8;
  for (const char * name : {"view-table", "view-list"}) {
    const_cast<GDEFCORE_ViewDef_Resolved *>(d.query->view)->template_name =
        const_cast<char *>(name);
    for (size_t posts : {200u, 2000u}) {
      SCOPED_TRACE(std::string(name) + " " + std::to_string(posts));
      std::vector<VdRow> many;
      for (size_t i = 0; i < posts; i++) {
        many.insert(many.end(), d.rows->rows, d.rows->rows + block);
      }
      VdRows rows = *d.rows;
      rows.rows = many.data();
      rows.count = many.size();
      Draw(&d, &rows);
      ASSERT_EQ(GDEFCORE_OK, d.result);
      EXPECT_EQ(0, d.truncated);
      size_t drawn = 0;
      for (size_t at = d.html.find("usual length"); at != std::string::npos;
          at = d.html.find("usual length", at + 1)) {
        drawn++;
      }
      EXPECT_EQ(posts, drawn);
    }
  }
  Drop(&d);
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
  /* Each thing a template may branch on is in the sample. */
  for (const char * line :
      {"view sample total=3 page=1 page_size=2 sort=title",
          "sort title By title", "sort newest Newest first",
          "row0 #id=sample-row #type=sample.type #can=true",
          "row0.title=Sample title lang= locked=false",
          "row0.tags total=3 locked=false",
          "row0.tags[0].label=Sample tag lang= locked=false",
          "row0.tags[1].label=Another tag lang= locked=false",
          "row0.summary= lang= locked=true",
          "row0.featured=true lang= locked=false",
          "row0.rating=5 lang= locked=false",
          "row0.author #id=sample-author #type=sample.person #can=false",
          "row0.author.username=Sample author lang= locked=false",
          "row1 #id=sample-row-2 #type=sample.type #can=false",
          "row1.title=Titre exemple lang=fr locked=false",
          "row1.tags total=0 locked=true",
          "row1.summary= lang= locked=false",
          "row1.featured= lang= locked=false",
          "row1.author #id= #type= #can=false"}) {
    EXPECT_EQ(1u, Count(lines, line)) << line;
  }
}

/* What a template may branch on in `view.nav` is in the sample too. */
TEST_P(ViewDraw, ASampleHasControls) {
  const char body[] =
      "<% use view; %><% n = view.nav; %>"
      "<% if (n.prev == null) { print(\"no-prev\"); } %>|<%= n.next %>|"
      "<% for (s : n.sorts) { print(s.name); print(\"=\"); print(s.href); "
      "print(\";\"); } %>|<%= n.form.action %>|"
      "<% for (h : n.form.hidden) { print(h.name); print(\",\"); } %>|"
      "<% for (f : n.form.fields) { print(f.name); } %>";
  char * out = NULL;
  size_t len = 0;
  Template("walker", kWalker);
  Role("editor");
  ASSERT_EQ(GDEFCORE_OK, GrantWhen("editor", "Edit templates",
                             "(= field.kind \"core.viewresult\")"));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_render_sample(catalog_, Req(Principal("editor")),
          "core.viewresult", 15, body, strlen(body), "live", 4, 2000000, &out,
          &len, NULL));
  const std::string text(out, len);
  gdefcore_text_free(catalog_, out);
  EXPECT_EQ(0u, text.find("no-prev|")) << text;
  for (const char * part :
      {"title=", "newest=", "page", "|q,|word", "sample"}) {
    EXPECT_NE(std::string::npos, text.find(part)) << part << " in " << text;
  }
}

/* ---- the render key and its dependencies ---------------------------------- */

/* Every kind of write of an entity counts its type, and no other type. */
TEST_P(ViewDraw, EveryKindOfWriteCountsItsType) {
  char made[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
  uint64_t tags = Writes("blog.tag");
  const uint64_t people = Writes("blog.person");
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_create(catalog_, "blog.tag", 8, made, NULL));
  const char * text = "green";
  size_t len = 5;
  GDEFCORE_Value label = {sizeof label, "label", 5, &text, &len, 1};
  const std::string id = made;
  const struct {
    const char * what;
    std::function<GDEFCORE_Result(GDEFCORE_Changeset *)> stage;
  } kinds[] = {
      {"first save as a draft",
          [&](GDEFCORE_Changeset * cs) {
            return gdefcore_entity_save_draft(cs, id.data(), id.size(), "en",
                2, &label, 1);
          }},
      {"publish",
          [&](GDEFCORE_Changeset * cs) {
            return gdefcore_entity_publish(cs, id.data(), id.size());
          }},
      {"save",
          [&](GDEFCORE_Changeset * cs) {
            text = "lime!";
            return gdefcore_entity_save(cs, id.data(), id.size(), "en", 2,
                &label, 1);
          }},
      {"draft",
          [&](GDEFCORE_Changeset * cs) {
            text = "olive";
            return gdefcore_entity_save_draft(cs, id.data(), id.size(), "en",
                2, &label, 1);
          }},
      {"unpublish",
          [&](GDEFCORE_Changeset * cs) {
            return gdefcore_entity_unpublish(cs, id.data(), id.size());
          }},
      {"clear",
          [&](GDEFCORE_Changeset * cs) {
            return gdefcore_entity_clear(cs, id.data(), id.size());
          }},
  };
  for (const auto & k : kinds) {
    SCOPED_TRACE(k.what);
    /* A revert, while there is a revision to go back to. */
    if (std::string(k.what) == "clear") {
      GDEFCORE_Changeset * cs = NULL;
      ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_revert(catalog_, id.data(),
                                 id.size(), NULL, 0, &cs));
      ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
      gdefcore_changeset_destroy(cs);
      EXPECT_EQ(tags + 1, Writes("blog.tag")) << "revert";
      tags = Writes("blog.tag");
    }
    Write(k.stage);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(tags + 1, Writes("blog.tag"));
    tags = Writes("blog.tag");
  }
  EXPECT_EQ(people, Writes("blog.person"));
}

/* The type of every node, those of a sort and of `@creator` with them, is a
 * dependency of the request, at its write count. */
TEST_P(ViewDraw, EveryNodesTypeIsADependency) {
  V v = Posts({"title", "@creator.username", "tags.label"});
  v.sorts = {{"writer", "By writer", {{"author.username", 0}}}};
  Drawn d;
  Fetch(v, {}, &d);
  ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
  std::map<std::string, uint64_t> got;
  for (size_t i = 0; i < gdefcore_request_dependency_count(d.request); i++) {
    const char * id = NULL;
    size_t n = 0;
    uint64_t revision = 0;
    ASSERT_EQ(1,
        gdefcore_request_dependency_at(d.request, i, &id, &n, &revision));
    got[std::string(id, n)] = revision;
  }
  for (const char * type :
      {"blog.post", "blog.tag", "blog.person", "core.account"}) {
    ASSERT_EQ(1u, got.count(Mark(type))) << type;
    EXPECT_EQ(Writes(type), got[Mark(type)]) << type;
  }
  EXPECT_GT(Writes("blog.post"), 0u);
  Drop(&d);
}

/* The config epoch moves on every apply, so a write alone would change the
 * key with no counters at all: a counter moved by the store's port, which
 * leaves the epoch, changes it too. */
TEST_P(ViewDraw, ACounterAloneChangesTheKey) {
  const V v = Posts({"title", "tags.label"});
  const std::string before = Key(v);
  EXPECT_EQ(before, Key(v)) << "the same request twice";
  uint64_t epoch = 0;
  uint64_t after = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_epoch(catalog_, &epoch));
  CountWrite("blog.tag");
  ASSERT_EQ(GDEFCORE_OK, gdefcore_epoch(catalog_, &after));
  ASSERT_EQ(epoch, after);
  EXPECT_NE(before, Key(v));
}

/* The counters and the epoch are read before the query: what is written
 * after that is filed under a key no later request computes. */
TEST_P(ViewDraw, AWriteDuringARunGivesAKeyNoLaterRequestHas) {
  const V v = Posts({"title", "tags.label"});
  Template("walker", kWalker);
  Drawn d;
  between_ = [&]() { Make("blog.tag", {{"label", {"late"}}}); };
  Fetch(v, {}, &d);
  ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
  const std::string during = KeyOf(d);
  Drop(&d);
  EXPECT_NE(during, Key(v));

  /* The template, edited between the fetch and the key. */
  Fetch(v, {}, &d);
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  vdfx::StageTemplate(cs, vdfx::TemplateId(catalog_, "walker"), "walker", "y",
      "core.viewresult");
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_apply(cs, "core.template", 13));
  gdefcore_changeset_destroy(cs);
  const std::string edited = KeyOf(d);
  Drop(&d);
  EXPECT_NE(edited, Key(v));
}

/* The counters are in the key itself, not only among the request's
 * dependencies, which keep no more than they keep. */
TEST_P(ViewDraw, TheCountersAreInTheKeyItself) {
  const V v = Posts({"title", "tags.label"});
  crowd_ = true;
  Drawn d;
  between_ = [&]() { CountWrite("blog.tag"); };
  Fetch(v, {}, &d);
  ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
  ASSERT_EQ(1, gdefcore_request_dependencies_overflowed(d.request));
  const std::string during = KeyOf(d);
  Drop(&d);
  EXPECT_NE(during, Key(v));
}

/* A locked cell is drawn with no value, whatever the result it came with
 * holds. */
TEST_P(ViewDraw, ALockedCellIsDrawnWithoutItsValue) {
  Template("walker", kWalker);
  Drawn d;
  Fetch(Posts({"title"}), {}, &d);
  ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
  const_cast<VdCell &>(d.rows->rows[0].cells[0]).locked = 1;
  Draw(&d);
  ASSERT_EQ(GDEFCORE_OK, d.result);
  EXPECT_EQ(1u, Count(Lines(d.html), "row0.title= lang= locked=true"))
      << d.html;
  Drop(&d);
}

/* Each thing a run is asked, and who asks, with everything else held. */
TEST_P(ViewDraw, EachInputOfARunChangesTheKey) {
  vdfx::StoreViewTemplates(catalog_, {"walker", "other"});
  V v = Posts({"title", "tags.label"});
  v.sorts = {{"title", "By title", {{"title", 0}}},
      {"back", "Backwards", {{"title", 1}}}};
  v.args = {{"q", GDEFCORE_VIEW_SOURCE_URL, ""}};
  v.Filter("(= field.title $q)", 1);
  const std::string base = Key(v);
  ASSERT_FALSE(base.empty());
  EXPECT_EQ(base, Key(v));
  EXPECT_NE(base, Key(v, {{"q", "p0"}})) << "argument";
  EXPECT_NE(base, Key(v, {}, 3)) << "cap";
  EXPECT_NE(base, Key(v, {}, 100, "en", 2)) << "page";
  {
    Drawn d;
    Fetch(v, {}, &d);
    ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
    d.query->base_path = "/v/one";
    d.query->base_path_len = 6;
    const std::string one_at = KeyOf(d);
    EXPECT_NE(base, one_at) << "base path";
    d.query->base_path = "/v/two";
    EXPECT_NE(one_at, KeyOf(d)) << "another base path";
    d.query->base_path = "/v/one";
    d.query->given = 1;
    EXPECT_NE(one_at, KeyOf(d)) << "which values were given";
    Drop(&d);
  }
  sort_ = "back";
  EXPECT_NE(base, Key(v)) << "sort";
  sort_.clear();
  row_budget_ = 1000;
  EXPECT_NE(base, Key(v)) << "row budget";
  row_budget_ = 0;
  actions_ = {"update", "vanish"};
  EXPECT_NE(base, Key(v)) << "actions";
  actions_ = {"update"};
  chain_first_ = "fr";
  EXPECT_NE(base, Key(v)) << "the query's languages, the request's the same";
  chain_first_.clear();
  V other = v;
  other.template_name = "other";
  EXPECT_NE(base, Key(other)) << "template";
  const std::string one = reader_;
  Role("narrow");
  Grant("narrow", "Read blog.post");
  reader_ = Principal("narrow");
  EXPECT_NE(base, Key(v)) << "permissions";
  reader_ = one;
}

/* A reader whose grants are all `any` changes nothing by who they are, unless
 * the definition reads it. */
TEST_P(ViewDraw, ADefinitionThatReadsThePrincipalOrTheTimeKeysThem) {
  vdfx::StoreViewTemplates(catalog_, {"walker"});
  const std::string one = reader_;
  const std::string two = Principal("reader");
  const V plain = Posts({"title"});
  V reads = plain;
  reads.Filter("(!= creator principal)");
  V times = plain;
  times.Filter("(< created now)");
  const std::string plain_one = Key(plain);
  const std::string reads_one = Key(reads);
  reader_ = two;
  EXPECT_EQ(plain_one, Key(plain));
  EXPECT_NE(reads_one, Key(reads));
  reader_ = one;
  Drawn d;
  Fetch(times, {}, &d);
  ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
  const std::string at = KeyOf(d);
  d.query->now += 1;
  EXPECT_NE(at, KeyOf(d)) << "the request's time";
  Drop(&d);
  Fetch(plain, {}, &d);
  const std::string still = KeyOf(d);
  d.query->now += 1;
  EXPECT_EQ(still, KeyOf(d));
  Drop(&d);
}

/* Every member of a definition that the run is of. */
TEST_P(ViewDraw, EachMemberOfADefinitionChangesTheKey) {
  vdfx::StoreViewTemplates(catalog_, {"walker"});
  V v = Posts({"title", "tags.label"});
  v.labels = {"Title", "Tags"};
  v.args = {{"q", GDEFCORE_VIEW_SOURCE_URL, "p0"}};
  v.Filter("(= field.title $q)", 1);
  v.lists = {{"tags", 5, {{"label", 0}}, "", 0}};
  const std::string base = Key(v);
  const std::vector<std::pair<const char *, std::function<void(V &)>>> edits =
      {{"name", [](V & e) { e.name = "others"; }},
          {"field", [](V & e) { e.fields.push_back("featured"); }},
          {"label", [](V & e) { e.labels[0] = "Heading"; }},
          {"page size", [](V & e) { e.page = 7; }},
          {"sort label", [](V & e) { e.sorts[0].label = "Title"; }},
          {"sort key", [](V & e) { e.sorts[0].keys[0].descending = 1; }},
          {"argument default", [](V & e) { e.args[0].value = "p1"; }},
          {"filter", [](V & e) { e.Filter("(= field.title \"p1\")"); }},
          {"list cap", [](V & e) { e.lists[0].cap = 4; }},
          {"list sort", [](V & e) { e.lists[0].keys[0].descending = 1; }},
          {"trim", [](V & e) { e.lists[0].trim = "(= (path \"label\") \"red\")"; }},
          {"action", [](V & e) { e.actions = {"update"}; }},
          {"unpublished", [](V & e) { e.Unpublished("tags"); }}};
  for (const auto & edit : edits) {
    SCOPED_TRACE(edit.first);
    V e = v;
    edit.second(e);
    const std::string key = Key(e);
    EXPECT_FALSE(key.empty());
    EXPECT_NE(base, key);
  }
}

/* A request that read more than its dependencies keep, and one that asked a
 * callback that says nothing of how long its answer holds, are not cached. */
TEST_P(ViewDraw, WhatCannotBeKeyedIsNotCached) {
  vdfx::StoreViewTemplates(catalog_, {"walker"});
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  const V v = Posts({"title", "count"});
  Drawn d;
  Fetch(v, {}, &d);
  ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
  std::string key = KeyOf(d);
  EXPECT_EQ(GDEFCORE_OK, gdefcore_fragment_put(cache, d.request, key.data(),
                             key.size(), "x", 1));
  for (int i = 0; i <= GDEFCORE_REQUEST_READS_MAX; i++) {
    ASSERT_EQ(GDEFCORE_OK, gdefcore_request_record_dependency(d.request,
                               p0_.data(), p0_.size(), 1000 + i));
  }
  ASSERT_EQ(1, gdefcore_request_dependencies_overflowed(d.request));
  key = KeyOf(d);
  EXPECT_EQ(GDEFCORE_ERR_LIMIT, gdefcore_fragment_put(cache, d.request,
                                    key.data(), key.size(), "x", 1));
  Drop(&d);

  ModDef * m = NewMod("billing");
  m->Perm("Paid count", "read", GDEFCORE_ACCESS_ANY, "blog.post", "count");
  m->Callback("count", GDEFCORE_CALLBACK_FIELD, "Paid count", "blog.post",
      "count", OnlyListed, &allowed_, GDEFCORE_CALLBACK_CACHE_NONE,
      GDEFCORE_CALLBACK_LOCKED);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK,
      Enable("billing",
          {"Module billing decides Paid count per entity with its callback "
           "count (field scope, high risk): its breadth cannot be judged."}))
      << last_error_;
  Fetch(v, {}, &d);
  ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
  key = KeyOf(d);
  EXPECT_EQ(GDEFCORE_ERR_LIMIT, gdefcore_fragment_put(cache, d.request,
                                    key.data(), key.size(), "x", 1));
  Drop(&d);
  gdefcore_fragment_cache_destroy(cache);
}

/* ---- what else a run reads, and what a key must not forget ---------------- */

/* A hop over a relation and a condition of `related` read the relation's
 * rows, and a row written as an entity moves no relation's own version: the
 * rows' count is a dependency, and in the key. */
TEST_P(ViewDraw, RelationRowsAreADependency) {
  ModDef * m = NewMod("t");
  m->Relation("t.coauthor", {{"post", GDEFCORE_RELATION_ENTITY, "blog.post"},
                                {"user", GDEFCORE_RELATION_ENTITY,
                                    "core.account"}});
  m->Path("coauthors", "blog.post",
      {ModDef::Across("t.coauthor", "post", "user")});
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Enable("t", {})) << last_error_;
  const std::string who = Make("core.account",
      {{"username", {"cy"}}, {"principal", {reader_}}});
  const char * row[2] = {p0_.c_str(), who.c_str()};
  const size_t lens[2] = {p0_.size(), who.size()};
  ASSERT_EQ(GDEFCORE_OK, gdefcore_relation_add(catalog_, "t", 1, "t.coauthor",
                             10, row, lens, 2, NULL, 0, NULL));
  vdfx::StoreViewTemplates(catalog_, {"walker"});
  const V plain = Posts({"title"});
  const V hop = Posts({"title", "{t.coauthors}.username"});
  V asks = plain;
  asks.Filter("(related \"t.coauthor\" ((path \"@id\") principal))");
  const struct {
    const char * what;
    const V * v;
    bool reads;
  } runs[] = {{"neither", &plain, false}, {"a hop", &hop, true},
      {"a condition", &asks, true}};
  for (const auto & run : runs) {
    SCOPED_TRACE(run.what);
    Drawn d;
    Fetch(*run.v, {}, &d);
    ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
    bool counted = false;
    for (size_t i = 0; i < d.query->type_count; i++) {
      counted |= std::string(d.query->type_names[i]) == "core.relation_row";
    }
    EXPECT_EQ(run.reads, counted);
    Drop(&d);
    const std::string before = Key(*run.v);
    CountWrite("core.relation_row");
    if (run.reads) {
      EXPECT_NE(before, Key(*run.v));
    } else {
      EXPECT_EQ(before, Key(*run.v));
    }
  }
}

/* A change that moves no counter writes a rewrite mark: the key carries it as
 * it was before the query, so what ran across one is filed apart. */
TEST_P(ViewDraw, ARewriteMarkChangesTheKey) {
  const V v = Posts({"title"});
  vdfx::StoreViewTemplates(catalog_, {"walker"});
  auto mark = [&]() {
    GDEFSTOR_Write * write = NULL;
    ASSERT_EQ(GDEFSTOR_OK,
        gdefstor_write_begin(store_, kTenant, 1, NULL, &write));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_ent_rewrite_mark_put(write));
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_commit(write));
  };
  const std::string before = Key(v);
  mark();
  const std::string after = Key(v);
  EXPECT_NE(before, after);
  Drawn d;
  between_ = mark;
  Fetch(v, {}, &d);
  ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
  const std::string during = KeyOf(d);
  Drop(&d);
  EXPECT_NE(during, Key(v));
}

/* The principal and the time, read by a trim, by a hop's condition and by an
 * argument, key the run as a filter's do. */
TEST_P(ViewDraw, ATrimAHopAndAnArgumentKeyTheReaderAndTheTime) {
  ModDef * m = NewMod("t");
  m->Path("mine", "blog.post",
      {ModDef::Reverse("blog.post", "related", "(!= creator principal)")});
  m->Path("old", "blog.post",
      {ModDef::Reverse("blog.post", "related", "(< created now)")});
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Enable("t", {})) << last_error_;
  vdfx::StoreViewTemplates(catalog_, {"walker"});
  const V plain = Posts({"title", "tags.label"});
  V trim_who = plain;
  trim_who.lists = {{"tags", 5, {}, "(!= creator principal)", 0}};
  V trim_when = plain;
  trim_when.lists = {{"tags", 5, {}, "(< created now)", 0}};
  const V hop_who = Posts({"title", "{t.mine}.title"});
  const V hop_when = Posts({"title", "{t.old}.title"});
  V arg_who = plain;
  arg_who.args = {{"me", GDEFCORE_VIEW_SOURCE_PRINCIPAL, ""}};
  arg_who.Filter("(!= (path \"title\") $me)");
  const struct {
    const char * what;
    const V * v;
    bool who, when;
  } runs[] = {{"nothing", &plain, false, false},
      {"a trim's principal", &trim_who, true, false},
      {"a trim's time", &trim_when, false, true},
      {"a hop's principal", &hop_who, true, false},
      {"a hop's time", &hop_when, false, true},
      {"a principal argument", &arg_who, true, false}};
  const std::string one = reader_;
  const std::string two = Principal("reader");
  for (const auto & run : runs) {
    SCOPED_TRACE(run.what);
    reader_ = one;
    Drawn d;
    Fetch(*run.v, {}, &d);
    ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
    const std::string first = KeyOf(d);
    d.query->now += 1;
    EXPECT_EQ(run.when, first != KeyOf(d)) << "the time";
    d.query->now -= 1;
    Drop(&d);
    reader_ = two;
    EXPECT_EQ(run.who, first != Key(*run.v)) << "the reader";
  }
  reader_ = one;
}

/* `view.args` holds what a visitor may give, with the value the run used, and
 * nothing of the principal or a fixed value. */
TEST_P(ViewDraw, ArgsHoldWhatAVisitorMayGiveAndNothingElse) {
  Template("args",
      "<% use view; print(view.args); %>");
  V v = Posts({"title"});
  v.args = {{"q", GDEFCORE_VIEW_SOURCE_URL, ""},
      {"e", GDEFCORE_VIEW_SOURCE_EXPOSED, ""},
      {"u", GDEFCORE_VIEW_SOURCE_URL, ""},
      {"me", GDEFCORE_VIEW_SOURCE_PRINCIPAL, ""},
      {"f", GDEFCORE_VIEW_SOURCE_FIXED, "fixed-value"}};
  v.Filter("(!= (path \"title\") $q)", 1);
  v.Filter("(!= (path \"title\") $e)", 1);
  v.Filter("(!= (path \"title\") $u)", 1);
  v.Filter("(!= (path \"title\") $me)");
  v.Filter("(!= (path \"title\") $f)");
  v.template_name = "args";
  Drawn d = Run(v, {{"q", "one"}, {"e", "two"}});
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
  std::string args = d.html;
  for (size_t at; (at = args.find("&quot;")) != std::string::npos;) {
    args.replace(at, 6, "\"");
  }
  /* A map prints its keys quoted and its strings bare. */
  EXPECT_EQ("{\"q\": one, \"e\": two, \"u\": }", args);
  Drop(&d);
}

/* A refusal of a field inside a list item, a followed record and a list under
 * one: marked where the field asks, and absent where it does not. */
TEST_P(ViewDraw, NestedRefusalsAreMarkedOnlyWhereAsked) {
  Template("walker", kWalker);
  for (const int flags : {GDEFCORE_CALLBACK_LOCKED, 0}) {
    SCOPED_TRACE(flags);
    const std::string name = flags != 0 ? "marked" : "quiet";
    ModDef * m = NewMod(name.c_str());
    const struct {
      const char * call, * type, * field, * perm;
    } fields[] = {{"label", "blog.tag", "label", "Paid label"},
        {"username", "blog.person", "username", "Paid name"},
        {"tags", "blog.person", "tags", "Paid person tags"},
        {"count", "blog.post", "count", "Paid count"}};
    std::vector<std::string> confirm;
    for (const auto & f : fields) {
      m->Perm(f.perm, "read", GDEFCORE_ACCESS_ANY, f.type, f.field);
      m->Callback(f.call, GDEFCORE_CALLBACK_FIELD, f.perm, f.type, f.field,
          OnlyListed, &allowed_, GDEFCORE_CALLBACK_CACHE_TOKEN, flags);
      confirm.push_back("Module " + name + " decides " + f.perm +
                        " per entity with its callback " + f.call +
                        " (field scope, high risk): its breadth cannot be "
                        "judged.");
    }
    ASSERT_EQ(GDEFCORE_OK, Install(m));
    ASSERT_EQ(GDEFCORE_OK, Enable(name, confirm)) << last_error_;
    Drawn d = Run(Posts({"title", "count", "tags.label", "author.username",
        "author.tags.label"}));
    ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
    const std::vector<std::string> lines = Lines(d.html);
    const std::string locked = flags != 0 ? "true" : "false";
    for (const std::string & line : {"row0.count= lang= locked=" + locked,
             "row0.tags[0].label= lang= locked=" + locked,
             "row0.tags[1].label= lang= locked=" + locked,
             "row0.author.username= lang= locked=" + locked,
             "row0.author.tags total=0 locked=" + locked}) {
      EXPECT_EQ(1u, Count(lines, line)) << line << "\n" << d.html;
    }
    EXPECT_EQ(std::string::npos, d.html.find("ann")) << d.html;
    EXPECT_EQ(std::string::npos, d.html.find("red")) << d.html;
    EXPECT_EQ(std::string::npos, d.html.find("=5 ")) << d.html;
    Drop(&d);
    ASSERT_EQ(GDEFCORE_OK, Disable(name));
  }
}

/* An error list that is full drops what comes after it, a scope limit with
 * it: the page counts as cut short. */
TEST_P(ViewDraw, AFullErrorListCountsAsCutShort) {
  const std::string errors =
      "<% for (i = 0; i < 1200; i = i + 1) { print(1 / 0); } %>";
  Template("full", errors + "end");
  Template("spin", errors + "<% while (true) { } %>end");
  for (const char * name : {"full", "spin"}) {
    SCOPED_TRACE(name);
    V v = Posts({"title"});
    v.template_name = name;
    Drawn d = Run(v);
    ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
    EXPECT_EQ(1, d.truncated);
    EXPECT_EQ(0, gdefcore_request_cacheable(d.request));
    Drop(&d);
  }
}

/* Memory the runtime is refused, at whichever allocation, is
 * ::GDEFCORE_ERR_OOM and never a page with a hole in it: with a full error
 * list too, which has no room to hear of it. */
TEST_P(ViewDraw, MemoryRefusedInADrawIsNeverAPage) {
  const std::string body =
      "<% use view; use upper; t = view.rows[0].title.value; s = t; "
      "for (i = 0; i < 12; i = i + 1) { s = s + s; } "
      "print(upper(s)); %>";
  Template("plain", body);
  Template("noisy",
      "<% for (i = 0; i < 1200; i = i + 1) { print(1 / 0); } %>" + body);
  for (const char * name : {"plain", "noisy"}) {
    SCOPED_TRACE(name);
    V v = Posts({"title"});
    v.template_name = name;
    Drawn d = Run(v);
    ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
    const std::string whole = d.html;
    int refused = 0;
    bool through = false;
    for (int64_t after = 0; after < 1000000 && !through;
        after += 1 + after / 128) {
      d.html.clear();
      gdefcore_render_fail_allocations(after);
      Draw(&d);
      gdefcore_render_fail_allocations(-1);
      if (d.result == GDEFCORE_OK) {
        EXPECT_EQ(whole, d.html) << "after " << after;
        through = d.html == whole;
        break;
      }
      ASSERT_EQ(GDEFCORE_ERR_OOM, d.result) << "after " << after;
      refused++;
    }
    EXPECT_TRUE(through);
    EXPECT_GT(refused, 10);
    Drop(&d);
  }
}

/* `upper` and `lower` are charged for what they map: a budget that a loop
 * passing the text along fits in does not fit the same loop mapping it. */
TEST_P(ViewDraw, MappingTheCaseOfALongTextIsCharged) {
  const std::string head =
      "<% use upper; use lower; s = \"aaaaaaaaaaaaaaaa\"; "
      "for (i = 0; i < 13; i = i + 1) { s = s + s; } "
      "for (i = 0; i < 200; i = i + 1) { x = ";
  Template("passes", head + "s; } %>done");
  Template("uppers", head + "upper(s); } %>done");
  Template("lowers", head + "lower(s); } %>done");
  for (const char * name : {"passes", "uppers", "lowers"}) {
    SCOPED_TRACE(name);
    V v = Posts({"title"});
    v.template_name = name;
    Drawn d;
    Fetch(v, {}, &d);
    ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
    Draw(&d, NULL, 200000);
    ASSERT_EQ(GDEFCORE_OK, d.result);
    EXPECT_EQ(std::string(name) != "passes" ? 1 : 0, d.truncated);
    Drop(&d);
  }
}

/* Two templates of one name: a draw takes the first made, which is the one
 * the view was judged on. */
TEST_P(ViewDraw, OfTwoTemplatesOfANameTheFirstDraws) {
  Template("twin", "first");
  Template("twin", "<% use title; %>", "core.pane");
  Template("pair", "<% use title; %>", "core.pane");
  Template("pair", "second");
  V v = Posts({"title"});
  v.template_name = "twin";
  Drawn d = Run(v);
  ASSERT_EQ(GDEFCORE_OK, d.result) << d.why;
  EXPECT_EQ("first", d.html);
  Drop(&d);
  v.template_name = "pair";
  d = Run(v);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, d.result);
  Drop(&d);
}

/* A module contributes a variable that may differ by reader, so a draw that
 * reads it finds out only then that the page depends on who asks: the key
 * taken before it names nobody, and nothing is kept under it. */
TEST_P(ViewDraw, AKeyTakenBeforeTheDrawKeepsNoReadersPage) {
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
  c.provider = Who;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_contribute(host_, "side", 4, &c));
  ASSERT_EQ(GDEFCORE_OK, Enable("side", {})) << last_error_;
  Template("who", "<% use side.who as who; %><%= who %>");
  GDEFCORE_FragmentCache * cache = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache));
  V v = Posts({"title"});
  v.template_name = "who";
  Drawn d;
  Fetch(v, {}, &d);
  ASSERT_EQ(GDEFCORE_OK, d.prepared) << d.why;
  const std::string before = KeyOf(d);
  EXPECT_EQ(GDEFCORE_OK, gdefcore_fragment_put(cache, d.request,
                             before.data(), before.size(), "x", 1))
      << "control: nothing read who asks yet";
  Draw(&d);
  ASSERT_EQ(GDEFCORE_OK, d.result);
  EXPECT_EQ("someone", d.html);
  EXPECT_EQ(1, gdefcore_request_principal_dependent(d.request));
  EXPECT_EQ(GDEFCORE_ERR_LIMIT, gdefcore_fragment_put(cache, d.request,
                                    before.data(), before.size(),
                                    d.html.data(), d.html.size()));
  const std::string after = KeyOf(d);
  EXPECT_NE(before, after);
  EXPECT_EQ(GDEFCORE_OK, gdefcore_fragment_put(cache, d.request, after.data(),
                             after.size(), d.html.data(), d.html.size()));
  Drop(&d);
  gdefcore_fragment_cache_destroy(cache);
}

/* The kit's archive names the config epoch of the catalog that built it: it
 * installs where the epoch is another. */
TEST_P(ViewDraw, AKitInstallsAtAnyConfigEpoch) {
  GDEFCORE_Catalog * fresh = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_catalog_open(store_,
                             (const uint8_t *)"u", 1, NULL, NULL, &fresh));
  uint8_t * kit = NULL;
  size_t n = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_render_kit(fresh, &kit, &n));
  GDEFCORE_Field f = gfx::Field("title");
  ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(fresh, "blog.note", 9,
                             GDEFCORE_TYPE_CONTENT, &f, 1));
  GDEFCORE_Changeset * cs = NULL;
  char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_create(fresh, "blog.note", 9, id, NULL));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(fresh, NULL, 0, &cs));
  const char * text = "t";
  size_t len = 1;
  GDEFCORE_Value value = {sizeof value, "title", 5, &text, &len, 1};
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_save(cs, id, strlen(id), "en", 2, &value, 1));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
  gdefcore_changeset_destroy(cs);
  uint64_t epoch = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_epoch(fresh, &epoch));
  ASSERT_GT(epoch, 0u);
  EXPECT_EQ(GDEFCORE_OK, gdefcore_render_install(fresh, kit, n));
  int kind = 0;
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_type_kind(fresh, "core.viewdef", 12, &kind));
  gdefcore_text_free(catalog_, (char *)kit);
  gdefcore_catalog_destroy(fresh);
}

INSTANTIATE_TEST_SUITE_P(Stores, ViewDraw, ::testing::Values(0, 1));

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
