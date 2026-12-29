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
 * A resolved view lowered to one nested query (src/view/viewdef_query.c) and
 * run on the memory backend. Expected rows are built from what was written,
 * one record at a time.
 */

#include "viewdef_fixture.h"

#include "../src/view/viewdef_query.h"

#include "keystore_rig.h"

namespace {

using gfx::ModDef;
using vdfx::V;

/* The tests name a record, an account or a principal by eight characters;
 * the store holds the public id made from them. */
std::map<std::string, std::string> g_names; /* id to name */

std::string Real(const std::string & name) {
  static const char * const prefixes[] = {"acct", "tagx", "post", "page",
      "who0"};
  bool known = false;
  for (const char * p : prefixes) {
    known = known || (name.size() == 8 && name.compare(0, 4, p) == 0);
  }
  if (!known) {
    return name;
  }
  uint8_t raw[16] = {0};
  memcpy(raw + 8, name.data(), 8);
  char out[GDEFCORE_PUBLIC_ID_LEN + 1];
  EXPECT_EQ(GDEFCORE_OK, gdefcore_id_encode(raw, out));
  g_names[out] = name;
  return out;
}

std::string Named(std::string text) {
  for (const auto & n : g_names) {
    for (size_t at = text.find(n.first); at != std::string::npos;
         at = text.find(n.first)) {
      text.replace(at, n.first.size(), n.second);
    }
  }
  return text;
}

/* A value to write: a text, a number or a reference. */
struct W {
  int type;
  std::string text;
  int64_t number;
};
W T(const std::string & s) {
  return {GDEFSTOR_FIELD_TEXT, s, 0};
}
W I(int64_t n) {
  return {GDEFSTOR_FIELD_INTEGER, "", n};
}
W R(const std::string & id) {
  return {GDEFSTOR_FIELD_REFERENCE, Real(id), 0};
}

typedef std::vector<std::pair<std::string, W>> Fields;

/* What a record holds: fields, items of plain lists and of the `lines`
 * group. */
struct Content {
  Fields fields;
  std::vector<std::pair<std::string, std::vector<W>>> lists;
  std::vector<Fields> lines;
};

GDEFSTOR_Value Value(const W & w) {
  GDEFSTOR_Value v;
  memset(&v, 0, sizeof v);
  v.type = w.type;
  if (w.type == GDEFSTOR_FIELD_INTEGER) {
    v.integer = w.number;
  } else {
    v.bytes = reinterpret_cast<const uint8_t *>(w.text.data());
    v.len = w.text.size();
  }
  return v;
}

/* Rows: `pos node.item.../total: column=value ...`, a node written as the
 * resolved node it came from. */
typedef std::vector<std::string> Rows;

class ViewQueries : public vdfx::ViewDefFixture {
 protected:
  void SetUp() override {
    gfx::Defs().clear();
    ASSERT_EQ(GDEFSMEMORY_OK, gdefsmemory_store_create(NULL, NULL, &store_));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_catalog_open(store_, (const uint8_t *)gfx::kTenant, 1, NULL,
            NULL, &catalog_));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_host_open(store_, NULL, &host_));
    gdefcore_catalog_bind_host(catalog_, host_);
    DefineTypes();
  }

  void TearDown() override {
    vdfx::ViewDefFixture::TearDown();
    gdefcore_subject_destroy(subjects_);
    gdefstor_keystore_destroy(keys_);
  }

  GDEFSTOR_Store * store() {
    return store_;
  }

  template <typename F> void Write(F f) {
    GDEFSTOR_Write * w = NULL;
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_begin(store_, gfx::kTenant, 1, NULL, &w));
    f(w);
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_commit(w));
  }

  /* A published entity (@p published false: saved only). */
  void Put(const char * type, const std::string & name, const Content & c,
      const std::string & maker = "u1", bool published = true) {
    const std::string id = Real(name);
    const std::string creator = Real(maker);
    GDEFSTOR_Tree * t = NULL;
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_create(NULL, &t));
    for (const auto & f : c.fields) {
      GDEFSTOR_Value v = Value(f.second);
      ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_set(t, 0, f.first.data(),
                                 f.first.size(), &v));
    }
    for (const auto & l : c.lists) {
      for (const W & w : l.second) {
        size_t item = 0;
        GDEFSTOR_Value v = Value(w);
        ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_add(t, 0, l.first.data(),
                                   l.first.size(), 0, &item));
        ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_set(t, item, NULL, 0, &v));
      }
    }
    for (const Fields & line : c.lines) {
      size_t item = 0;
      ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_add(t, 0, "lines", 5, 0, &item));
      for (const auto & f : line) {
        GDEFSTOR_Value v = Value(f.second);
        ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_set(t, item, f.first.data(),
                                   f.first.size(), &v));
      }
    }
    Write([&](GDEFSTOR_Write * w) {
      GDEFSTOR_RevisionMeta m;
      memset(&m, 0, sizeof m);
      m.size = sizeof m;
      m.who = creator.data();
      m.who_len = creator.size();
      m.when_ms = ++clock_;
      m.why = "";
      m.schema = "core/1";
      m.schema_len = 6;
      ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_create(w, type, strlen(type),
                                 id.data(), id.size(), creator.data(),
                                 creator.size(), clock_, NULL));
      ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_save(w, id.data(), id.size(), 0,
                                 &m, "en", 2, t, NULL))
          << id;
      if (published) {
        ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_set_state(w, id.data(),
                                   id.size(), 1, 0, "u1", 2, clock_, NULL));
      }
    });
    gdefstor_tree_free(t);
  }

  void Delete(const std::string & name) {
    const std::string id = Real(name);
    Write([&](GDEFSTOR_Write * w) {
      ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_set_state(w, id.data(), id.size(),
                                 1, 1, "u1", 2, ++clock_, NULL));
    });
  }

  /* Ids are public ids of the store's form. */
  static std::string Id(const char * prefix, int n) {
    char out[64];
    snprintf(out, sizeof out, "%s%04d", prefix, n);
    return out;
  }

  void Account(const std::string & id, const std::string & name,
      const std::string & principal) {
    Put("core.account", id,
        {{{"username", T(name)}, {"principal", T(Real(principal))}}, {}, {}});
  }

  void Tag(const std::string & id, const std::string & label) {
    Put("site.tag", id, {{{"label", T(label)}}, {}, {}});
  }

  struct Ran {
    GDEFCORE_Result lowered = GDEFCORE_OK;
    GDEFSTOR_Result rc = GDEFSTOR_OK;
    int64_t total = -1;
    Rows rows;
  };

  /* The rows of @p v: a row's columns are the shown fields, by index. */
  Ran Query(const V & v,
      const std::vector<std::pair<std::string, std::string>> & args = {},
      const char * sort = "", uint64_t page = 1) {
    Ran out;
    GDEFCORE_ViewDef_Resolved * resolved = Resolve(v);
    if (resolved == NULL) {
      out.lowered = GDEFCORE_ERR_INTERNAL;
      return out;
    }
    std::vector<std::pair<std::string, std::string>> given;
    for (const auto & a : args) {
      given.push_back({a.first, Real(a.second)});
    }
    const std::string principal = Real(principal_);
    std::vector<VdValue> values;
    for (const auto & a : given) {
      values.push_back({a.first.data(), a.first.size(), a.second.data(),
          a.second.size()});
    }
    GDEFSTOR_QueryLanguage en = {"en", 2};
    VdRequest request;
    memset(&request, 0, sizeof request);
    request.values = values.data();
    request.value_count = values.size();
    request.principal = principal.empty() ? NULL : principal.data();
    request.principal_len = principal.size();
    request.now = 2000000000;
    request.subjects = subjects_;
    request.sort = sort;
    request.sort_len = strlen(sort);
    request.page = page;
    request.cap = 100;
    request.row_budget = budget_;
    request.languages = &en;
    request.language_count = 1;
    VdQuery * query = NULL;
    out.lowered =
        gdefcore_viewdef_lower(catalog_, resolved, &request, &query);
    if (out.lowered != GDEFCORE_OK) {
      gdefcore_viewdef_resolved_destroy(resolved);
      return out;
    }
    GDEFSTOR_NestedResult * r = NULL;
    out.rc = gdefstor_nested_query(store_, gfx::kTenant, 1, &query->query, &r);
    if (out.rc == GDEFSTOR_OK) {
      uint64_t total = 0;
      if (gdefstor_nested_result_total(r, &total)) {
        out.total = (int64_t)total;
      }
      for (size_t i = 0; i < gdefstor_nested_result_rows(r); i++) {
        GDEFSTOR_NestedRow row;
        memset(&row, 0, sizeof row);
        row.size = sizeof row;
        EXPECT_EQ(GDEFSTOR_OK, gdefstor_nested_result_row(r, i, &row));
        std::string s = std::to_string(row.position);
        for (size_t k = 0; k < row.pair_count; k++) {
          size_t node = 0;
          while (query->node_of[node] != row.list_node[k]) {
            node++;
          }
          s += " " + std::to_string(node) + "." + std::to_string(row.item[k]);
        }
        if (row.pair_count > 0) {
          s += "/" + std::to_string(row.list_total);
        }
        s += ":";
        for (size_t f = 0; f < resolved->field_count; f++) {
          GDEFSTOR_NestedValue value;
          memset(&value, 0, sizeof value);
          value.size = sizeof value;
          EXPECT_EQ(GDEFSTOR_OK, gdefstor_nested_result_value(r, i,
                                     query->column_of[f], &value));
          if (value.value.type == 0) {
            continue;
          }
          s += " " + std::to_string(f) + "=";
          if (value.value.type == GDEFSTOR_FIELD_TEXT ||
              value.value.type == GDEFSTOR_FIELD_REFERENCE) {
            s.append((const char *)value.value.bytes, value.value.len);
          } else {
            s += std::to_string(value.value.integer);
          }
        }
        out.rows.push_back(Named(s));
      }
      gdefstor_nested_result_free(r);
    }
    gdefcore_viewdef_query_free(query);
    gdefcore_viewdef_resolved_destroy(resolved);
    return out;
  }

  /* The ids of the base records of @p v with @p condition as its one filter,
   * in creation order. */
  Rows Ids(const std::string & condition,
      const std::vector<std::pair<std::string, std::string>> & args = {},
      const std::vector<vdfx::Arg> & declared = {}) {
    V v;
    v.filters.clear();
    v.Filter(condition);
    v.args = declared;
    v.fields = {"@id"};
    Ran ran = Query(v, args);
    EXPECT_EQ(GDEFCORE_OK, ran.lowered) << condition;
    EXPECT_EQ(GDEFSTOR_OK, ran.rc) << condition;
    Rows out;
    for (const std::string & row : ran.rows) {
      size_t at = row.find("0=");
      if (at != std::string::npos) {
        out.push_back(row.substr(at + 2));
      }
    }
    return out;
  }

  std::string principal_;
  GDEFCORE_Subjects * subjects_ = NULL;
  GDEFSTOR_KeyStore * keys_ = NULL;
  ksrig::Counts counts_;
  uint64_t budget_ = 0;
  int64_t clock_ = 1000;
};

struct Blog {
  struct Post {
    std::string id, title, author;
    std::vector<std::string> tags;
    bool published;
  };
  std::map<std::string, std::string> names, labels;
  std::string deleted_tag;
  std::vector<Post> posts;
};

class ViewBlog : public ViewQueries {
 protected:
  Blog Make(int count) {
    Blog b;
    for (int i = 0; i < 3; i++) {
      std::string id = Id("acct", i);
      b.names[id] = "writer" + std::to_string(i);
      Account(id, b.names[id], Id("who", i));
    }
    static const char * const labels[] = {"red", "green", "blue", "gray"};
    for (int i = 0; i < 4; i++) {
      std::string id = Id("tagx", i);
      b.labels[id] = labels[i];
      Tag(id, labels[i]);
    }
    b.deleted_tag = Id("tagx", 3);
    for (int i = 0; i < count; i++) {
      Blog::Post p;
      p.id = Id("post", i);
      p.title = Id("title", count - i);
      p.author = Id("acct", i % 3);
      for (int k = 0; k < i % 4; k++) {
        p.tags.push_back(Id("tagx", (i + k) % 4));
      }
      p.published = i % 7 != 3;
      b.posts.push_back(p);
      Content c;
      c.fields = {{"title", T(p.title)}, {"author", R(p.author)}};
      std::vector<W> tags;
      for (const std::string & t : p.tags) {
        tags.push_back(R(t));
      }
      c.lists = {{"tags", tags}};
      Put("site.post", p.id, c, Id("who", i % 3), p.published);
    }
    Delete(b.deleted_tag);
    return b;
  }

  /* title, author.username and tags.label of published posts, by title; the
   * posts @p keep takes, with the tags @p shows takes. */
  Rows Expected(const Blog & b,
      const std::function<bool(const std::vector<std::string> &)> & keep,
      const std::function<bool(const std::string &)> & shows,
      int64_t * total, size_t page = 50) {
    std::vector<const Blog::Post *> found;
    for (const Blog::Post & p : b.posts) {
      std::vector<std::string> labels;
      for (const std::string & t : p.tags) {
        if (t != b.deleted_tag) {
          labels.push_back(b.labels.at(t));
        }
      }
      if (p.published && keep(labels)) {
        found.push_back(&p);
      }
    }
    std::sort(found.begin(), found.end(),
        [](const Blog::Post * x, const Blog::Post * y) {
          return x->title < y->title;
        });
    *total = (int64_t)found.size();
    Rows out;
    for (size_t i = 0; i < found.size() && i < page; i++) {
      const Blog::Post & p = *found[i];
      std::string pos = std::to_string(i + 1);
      out.push_back(pos + ": 0=" + p.title + " 1=" + b.names.at(p.author));
      std::vector<std::string> labels;
      for (const std::string & t : p.tags) {
        if (t != b.deleted_tag && shows(b.labels.at(t))) {
          labels.push_back(b.labels.at(t));
        }
      }
      std::sort(labels.begin(), labels.end());
      for (size_t k = 0; k < labels.size(); k++) {
        /* Node 2 of the resolved view is the list of tags. */
        out.push_back(pos + " 2." + std::to_string(k + 1) + "/" +
                      std::to_string(labels.size()) + ": 2=" + labels[k]);
      }
    }
    return out;
  }

  static V View() {
    V v;
    v.fields = {"title", "author.username", "tags.label"};
    v.lists = {{"tags", 5, {{"label", 0}}, "", 0}};
    v.sorts = {{"title", "Title", {{"title", 0}}},
        {"reverse", "Reverse", {{"title", 1}}}};
    return v;
  }
};

/* Query() makes one call of the port for the whole page, and reads no record
 * beside it. */
TEST_F(ViewBlog, APageIsOneQueryAndTheRecordsReadOneAtATime) {
  Blog b = Make(10);
  auto all = [](const std::vector<std::string> &) { return true; };
  auto each = [](const std::string &) { return true; };
  int64_t total = 0;
  Rows want = Expected(b, all, each, &total);
  Ran got = Query(View());
  ASSERT_EQ(GDEFCORE_OK, got.lowered);
  ASSERT_EQ(GDEFSTOR_OK, got.rc);
  EXPECT_EQ(total, got.total);
  EXPECT_EQ(want, got.rows);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, Query(View(), {}, "nope").lowered);
  EXPECT_NE(got.rows, Query(View(), {}, "reverse").rows);
  budget_ = 3;
  EXPECT_EQ(GDEFSTOR_ERR_BUDGET, Query(View()).rc);
}

TEST_F(ViewBlog, TwoHundredPostsAreOneQueryToo) {
  Blog b = Make(200);
  int64_t total = 0;
  Rows want = Expected(b,
      [](const std::vector<std::string> &) { return true; },
      [](const std::string &) { return true; }, &total);
  Ran got = Query(View());
  EXPECT_EQ(total, got.total);
  EXPECT_EQ(want, got.rows);
}

TEST_F(ViewBlog, AFilterAndATrimOnATagLabel) {
  Blog b = Make(40);
  int64_t total = 0;
  V v = View();
  v.args = {{"label", GDEFCORE_VIEW_SOURCE_URL, ""}};
  v.Filter("(= (path \"tags.label\") $label)", 1);
  auto red = [](const std::vector<std::string> & labels) {
    return std::find(labels.begin(), labels.end(), "red") != labels.end();
  };
  auto each = [](const std::string &) { return true; };
  Rows want = Expected(b, red, each, &total);
  Ran got = Query(v, {{"label", "red"}});
  EXPECT_EQ(total, got.total);
  EXPECT_EQ(want, got.rows);
  /* Optional, and no value: the filter is left out. */
  want = Expected(b, [](const std::vector<std::string> &) { return true; },
      each, &total);
  EXPECT_EQ(want, Query(v).rows);
  /* The trim: the parent stays, with the matching items. */
  V trimmed = View();
  trimmed.lists[0].trim = "(= field.label \"red\")";
  want = Expected(b, [](const std::vector<std::string> &) { return true; },
      [](const std::string & l) { return l == "red"; }, &total);
  got = Query(trimmed);
  EXPECT_EQ(total, got.total);
  EXPECT_EQ(want, got.rows);
  /* A required filter whose value is missing gives nothing. */
  V required = View();
  required.args = v.args;
  required.Filter("(= (path \"tags.label\") $label)");
  got = Query(required);
  EXPECT_EQ(0, got.total);
  EXPECT_EQ(Rows{}, got.rows);
}

TEST_F(ViewQueries, ADeletedTargetsIdIsNowhere) {
  Account("acct0001", "ann", "who0001");
  Account("acct0002", "bob", "who0002");
  Tag("tagx0001", "red");
  Tag("tagx0002", "blue");
  Put("site.post", "post0001",
      {{{"title", T("one")}, {"author", R("acct0001")}},
          {{"tags", {R("tagx0001"), R("tagx0002")}}}, {}});
  Delete("acct0001");
  Delete("tagx0001");
  V v;
  v.fields = {"title", "author", "tags", "author.@id"};
  v.sorts = {{"a", "A", {{"author", 0}}}};
  Ran got = Query(v);
  EXPECT_EQ((Rows{"1: 0=one", "1 1.1/1: 2=tagx0002"}), got.rows);
  EXPECT_EQ(Rows{}, Ids("(= (path \"author\") $a)", {{"a", "acct0001"}},
                        {{"a", GDEFCORE_VIEW_SOURCE_URL, ""}}));
  EXPECT_EQ(Rows{}, Ids("(= (path \"tags\") $a)", {{"a", "tagx0001"}},
                        {{"a", GDEFCORE_VIEW_SOURCE_URL, ""}}));
  EXPECT_EQ(Rows{"post0001"}, Ids("(= (path \"tags\") $a)",
                                  {{"a", "tagx0002"}},
                                  {{"a", GDEFCORE_VIEW_SOURCE_URL, ""}}));
  v.lists = {{"tags", 0, {}, "(= (path \"@value\") $a)", 0}};
  v.args = {{"a", GDEFCORE_VIEW_SOURCE_URL, ""}};
  EXPECT_EQ((Rows{"1: 0=one"}), Query(v, {{"a", "tagx0001"}}).rows);
}

/* Each condition form, on three posts and two pages. */
class ViewConditions : public ViewQueries {
 protected:
  void Data() {
    Account("acct0001", "ann", "who0001");
    Account("acct0002", "bob", "who0002");
    Tag("tagx0001", "red");
    Put("site.page", "page0001",
        {{{"title", T("about")}, {"owner", R("acct0002")}}, {}, {}});
    Put("site.post", "post0001",
        {{{"title", T("Apple")}, {"score", I(1)}, {"rank", I(5)},
             {"author", R("acct0001")}, {"teaser", T("Apple")},
             {"related", R("page0001")}},
            {},
            {{{"qty", I(2)}, {"product", R("tagx0001")}}}},
        "who0001");
    Put("site.post", "post0002",
        {{{"title", T("banana")}, {"score", I(2)},
             {"related", R("post0001")}},
            {}, {}},
        "who0002");
    Put("site.post", "post0003", {{{"title", T("cherry")}}, {}, {}},
        "who0009", false);
  }
};

TEST_F(ViewConditions, EveryForm) {
  Data();
  const Rows p1 = {"post0001"};
  const Rows p2 = {"post0002"};
  const Rows p3 = {"post0003"};
  const Rows p12 = {"post0001", "post0002"};
  const Rows p13 = {"post0001", "post0003"};
  const Rows p23 = {"post0002", "post0003"};
  const Rows none = {};
  EXPECT_EQ(p12, Ids("(= state \"published\")"));
  EXPECT_EQ(p3, Ids("(= state \"draft\")"));
  EXPECT_EQ((Rows{"post0001", "post0002", "post0003"}),
      Ids("(in state (\"draft\" \"published\"))"));
  EXPECT_EQ(p1, Ids("(= field.title \"Apple\")"));
  EXPECT_EQ(p23, Ids("(!= field.title \"Apple\")"));
  EXPECT_EQ(p13, Ids("(in field.title (\"Apple\" \"cherry\"))"));
  EXPECT_EQ(p1, Ids("(contains field.title \"ppl\")"));
  EXPECT_EQ(p2, Ids("(starts-with field.title \"BAN\")"));
  EXPECT_EQ(p2, Ids("(> field.score 1)"));
  EXPECT_EQ(p3, Ids("(= field.score \"\")"));
  EXPECT_EQ(p3, Ids("(= field.score field.rank)"));
  EXPECT_EQ(p1, Ids("(= field.title (path \"teaser\"))"));
  EXPECT_EQ(p1, Ids("(and (= field.score 1) (< field.rank 6))"));
  EXPECT_EQ(p12, Ids("(or (= field.score 1) (= field.score 2))"));
  EXPECT_EQ(p23, Ids("(not (= (path \"author.username\") \"ann\"))"));
  EXPECT_EQ(p23, Ids("(= (path \"author.username\") \"\")"));
  EXPECT_EQ(p1, Ids("(= (path \"related.title\") \"about\")"));
  EXPECT_EQ(p2, Ids("(= (path \"related.title\") \"Apple\")"));
  EXPECT_EQ(p1, Ids("(= (path \"lines.qty\") 2)"));
  EXPECT_EQ(p1, Ids("(= (path \"lines.product.label\") \"red\")"));
  EXPECT_EQ(none, Ids("(= (path \"<site.post:related>.title\") \"cherry\")"));
  EXPECT_EQ(p1, Ids("(= (path \"<site.post:related>.title\") \"banana\")"));
  EXPECT_EQ(p1, Ids("(= (path \"@creator.username\") \"ann\")"));
  EXPECT_EQ(p12, Ids("(= (path \"@published\") \"true\")"));
  EXPECT_EQ((Rows{"post0001", "post0002", "post0003"}),
      Ids("(< created now)"));
  EXPECT_EQ(p1, Ids("(= creator \"" + Real("who0001") + "\")"));
  principal_ = "who0002";
  EXPECT_EQ(p2, Ids("(= creator principal)"));
  EXPECT_EQ(p2, Ids("(= revision.creator principal)"));
  EXPECT_EQ(p1, Ids("(< field.score $n)", {{"n", "2"}},
                    {{"n", GDEFCORE_VIEW_SOURCE_URL, ""}}));
}

TEST_F(ViewConditions, RelationsAndNamedPaths) {
  ModDef * m = NewMod("blog");
  m->Relation("blog.coauthor",
      {{"post", GDEFCORE_RELATION_ENTITY, "site.post"},
          {"user", GDEFCORE_RELATION_ENTITY, "core.account"},
          {"role", GDEFCORE_RELATION_TEXT, ""}});
  m->Path("coauthors", gfx::kPost,
      {ModDef::Across("blog.coauthor", "post", "user",
          {{"role", "author"}})});
  m->Path("replies", gfx::kPost,
      {ModDef::Reverse("site.post", "related",
          "(= (path \"title\") \"banana\")")});
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Enable("blog", {})) << last_error_;
  Data();
  V v;
  v.filters.clear();
  v.fields = {"@id", "{blog.coauthors}.username", "{blog.replies}.title"};
  /* No relation has a row yet. */
  EXPECT_EQ((Rows{"1: 0=post0001", "1 2.1/1: 2=banana", "2: 0=post0002",
                "3: 0=post0003"}),
      Query(v).rows);
  auto add = [&](const char * post, const char * user, const char * role) {
    const std::string p = Real(post), u = Real(user);
    const char * values[3] = {p.c_str(), u.c_str(), role};
    size_t lens[3] = {p.size(), u.size(), strlen(role)};
    ASSERT_EQ(GDEFCORE_OK, gdefcore_relation_add(catalog_, "blog", 4,
                               "blog.coauthor", 13, values, lens, 3, NULL, 0,
                               NULL));
  };
  add("post0001", "acct0002", "author");
  add("post0001", "acct0001", "editor");
  add("post0002", "acct0001", "author");
  EXPECT_EQ((Rows{"1: 0=post0001", "1 1.1/1: 1=bob", "1 2.1/1: 2=banana",
                "2: 0=post0002", "2 1.1/1: 1=ann", "3: 0=post0003"}),
      Query(v).rows);
  /* The record itself, and the record a reference names, as columns. */
  principal_ = "acct0002";
  EXPECT_EQ(Rows{"post0001"},
      Ids("(related \"blog.coauthor\" ((path \"@id\") principal "
          "\"author\"))"));
  EXPECT_EQ(Rows{"post0001"},
      Ids("(related \"blog.coauthor\" ((path \"@id\") (path \"author\") "
          "_))"));
  Delete("acct0001");
  EXPECT_EQ(Rows{},
      Ids("(related \"blog.coauthor\" ((path \"@id\") (path \"author\") "
          "_))"));
}

TEST_F(ViewQueries, APersonalValueIsFoundByItsBlindValueAndNeverWithoutKeys) {
  Account("acct0001", "ann", "who0001");
  static const uint8_t root[32] = {7};
  V v;
  v.filters.clear();
  v.fields = {"@id"};
  v.args = {{"s", GDEFCORE_VIEW_SOURCE_URL, ""}};
  v.Filter("(= field.secret $s)");
  EXPECT_EQ(GDEFCORE_ERR_INVALID, Query(v, {{"s", "x"}}).lowered);

  ASSERT_EQ(GDEFSTOR_OK, ksrig::Open(ksrig::Chosen(), &counts_, &keys_));
  GDEFCORE_Keyring * ring = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_keyring_create(root, sizeof root, NULL, &ring));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_subject_open(keys_, store_, (const uint8_t *)gfx::kTenant, 1,
          root, sizeof root, ring, NULL, &subjects_));
  gdefcore_keyring_destroy(ring);
  gdefcore_catalog_bind_subjects(catalog_, subjects_);
  char subject[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK, gdefcore_subject_create(subjects_, subject));
  char post[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_create(catalog_, gfx::kPost, strlen(gfx::kPost), post,
          NULL));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_subject_save(subjects_, catalog_, subject, strlen(subject),
          post, strlen(post), "secret", 6, "en", 2, "hidden", 6));
  Ran got = Query(v, {{"s", "hidden"}});
  EXPECT_EQ(GDEFSTOR_OK, got.rc);
  EXPECT_EQ((Rows{std::string("1: 0=") + post}), got.rows);
  EXPECT_EQ(Rows{}, Query(v, {{"s", "other"}}).rows);
}

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
