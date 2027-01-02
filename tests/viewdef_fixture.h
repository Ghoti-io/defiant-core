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
 * The types and a definition builder the view definition tests share.
 */

#ifndef GHOTI_DEFCORE_TEST_VIEWDEF_FIXTURE_H
#define GHOTI_DEFCORE_TEST_VIEWDEF_FIXTURE_H

#include "grants_fixture.h"
#include "view_templates.h"

#include <ghoti.io/defiant-core/viewdef.h>

#include "../src/view/viewdef_internal.h"

#ifdef GDEFCORE_TEST_HAVE_PG
#include <ghoti.io/defiant-storage-postgres/model.h>
#include <unistd.h>
#endif

#include <stdlib.h>

#include <list>
#include <string>
#include <vector>

namespace vdfx {

enum { kMemory, kSqlite, kPostgres };

/* The stores a suite runs on: memory and SQLite, or PostgreSQL alone when
 * GDEFCORE_TEST_VIEW=postgres (make test-view-postgres, through
 * defiant-storage-postgres's tools/pg-test.sh). */
inline std::vector<int> Backends() {
  const char * v = getenv("GDEFCORE_TEST_VIEW");
  if (v != NULL && strcmp(v, "postgres") == 0) {
    return {kPostgres};
  }
  return {kMemory, kSqlite};
}

struct Key {
  std::string path;
  int descending;
};

struct Arg {
  std::string name;
  int source;
  std::string value;
};

struct List {
  std::string path;
  uint64_t cap;
  std::vector<Key> keys;
  std::string trim;
  int optional;
};

struct Sort {
  std::string name, label;
  std::vector<Key> keys;
};

struct Binding {
  std::string param, arg, constant;
};

struct Filter {
  int optional = 0;
  std::string condition;
  std::string named;
  std::vector<Binding> bindings;
};

struct Rule {
  std::string path;
  int unchecked, unpublished;
};

/* A definition as strings. */
struct V {
  std::string name = "posts";
  std::string base = "site.post";
  std::vector<std::string> fields;
  std::vector<std::string> labels;
  std::vector<std::string> values; /* a value template by column, or empty */
  std::vector<int> each;           /* by column */
  std::vector<List> lists;
  std::vector<vdfx::Filter> filters;
  std::vector<Sort> sorts;
  std::vector<Arg> args;
  std::string permission;
  uint64_t page = 50;
  bool unchecked = false;
  std::vector<Rule> rules;
  std::string template_name;
  std::vector<std::string> actions;
  int format = GDEFCORE_VIEWDEF_PAGE;

  void Unchecked(const std::string & path) {
    rules.push_back({path, 1, 0});
  }

  void Unpublished(const std::string & path) {
    rules.push_back({path, 0, 1});
  }

  V() {
    vdfx::Filter published;
    published.condition = "(= state \"published\")";
    filters.push_back(published);
  }

  void Filter(const std::string & condition, int optional = 0) {
    vdfx::Filter f;
    f.condition = condition;
    f.optional = optional;
    filters.push_back(f);
  }

  void Named(const std::string & name_, const std::vector<Binding> & b,
      int optional = 0) {
    vdfx::Filter f;
    f.named = name_;
    f.bindings = b;
    f.optional = optional;
    filters.push_back(f);
  }
};

/* The structs of a V, which outlives them. */
struct Built {
  GDEFCORE_ViewDef def;
  std::vector<GDEFCORE_ViewDef_Field> fields;
  std::vector<GDEFCORE_ViewDef_List> lists;
  std::vector<GDEFCORE_ViewDef_Filter> filters;
  std::vector<GDEFCORE_ViewDef_Sort> sorts;
  std::vector<GDEFCORE_ViewDef_Arg> args;
  std::vector<GDEFCORE_ViewDef_PathRule> rules;
  std::vector<GDEFCORE_ViewDef_Action> actions;
  std::list<std::vector<GDEFCORE_ViewDef_SortKey> > list_keys, sort_keys;
  std::list<std::vector<GDEFCORE_ViewDef_Binding> > bindings;

  static std::vector<GDEFCORE_ViewDef_SortKey> Keys(
      const std::vector<Key> & in) {
    std::vector<GDEFCORE_ViewDef_SortKey> out(in.size());
    for (size_t i = 0; i < in.size(); i++) {
      out[i] = {sizeof out[i], in[i].path.data(), in[i].path.size(),
          in[i].descending};
    }
    return out;
  }

  explicit Built(const V & v) {
    gdefcore_viewdef_init(&def);
    def.name = v.name.data();
    def.name_len = v.name.size();
    def.base = v.base.data();
    def.base_len = v.base.size();
    for (size_t i = 0; i < v.fields.size(); i++) {
      const bool has = i < v.labels.size();
      const bool with = i < v.values.size() && !v.values[i].empty();
      fields.push_back({sizeof(GDEFCORE_ViewDef_Field), v.fields[i].data(),
          v.fields[i].size(), has ? v.labels[i].data() : NULL,
          has ? v.labels[i].size() : 0, with ? v.values[i].data() : NULL,
          with ? v.values[i].size() : 0, i < v.each.size() ? v.each[i] : 0});
    }
    for (const List & l : v.lists) {
      list_keys.push_back(Keys(l.keys));
      lists.push_back({sizeof(GDEFCORE_ViewDef_List), l.path.data(),
          l.path.size(), l.cap, list_keys.back().data(),
          list_keys.back().size(), l.trim.empty() ? NULL : l.trim.data(),
          l.trim.size(), l.optional});
    }
    for (const vdfx::Filter & f : v.filters) {
      GDEFCORE_ViewDef_Filter out = {};
      out.size = sizeof out;
      out.optional = f.optional;
      if (f.named.empty()) {
        out.condition = f.condition.data();
        out.condition_len = f.condition.size();
      } else {
        out.name = f.named.data();
        out.name_len = f.named.size();
        bindings.emplace_back();
        for (const Binding & b : f.bindings) {
          bindings.back().push_back({sizeof(GDEFCORE_ViewDef_Binding),
              b.param.data(), b.param.size(),
              b.arg.empty() ? NULL : b.arg.data(), b.arg.size(),
              b.constant.empty() ? NULL : b.constant.data(),
              b.constant.size()});
        }
        out.bindings = bindings.back().data();
        out.binding_count = bindings.back().size();
      }
      filters.push_back(out);
    }
    for (const Sort & s : v.sorts) {
      sort_keys.push_back(Keys(s.keys));
      sorts.push_back({sizeof(GDEFCORE_ViewDef_Sort), s.name.data(),
          s.name.size(), s.label.data(), s.label.size(),
          sort_keys.back().data(), sort_keys.back().size()});
    }
    for (const Arg & a : v.args) {
      args.push_back({sizeof(GDEFCORE_ViewDef_Arg), a.name.data(),
          a.name.size(), a.source, a.value.data(), a.value.size()});
    }
    for (const Rule & r : v.rules) {
      rules.push_back({sizeof(GDEFCORE_ViewDef_PathRule), r.path.data(),
          r.path.size(), r.unchecked, r.unpublished});
    }
    for (const std::string & a : v.actions) {
      actions.push_back({sizeof(GDEFCORE_ViewDef_Action), a.data(), a.size()});
    }
    def.template_name = v.template_name.data();
    def.template_name_len = v.template_name.size();
    def.actions = actions.data();
    def.action_count = actions.size();
    def.format = v.format;
    def.unchecked = v.unchecked;
    def.rules = rules.data();
    def.rule_count = rules.size();
    def.fields = fields.data();
    def.field_count = fields.size();
    def.lists = lists.data();
    def.list_count = lists.size();
    def.filters = filters.data();
    def.filter_count = filters.size();
    def.sorts = sorts.data();
    def.sort_count = sorts.size();
    def.args = args.data();
    def.arg_count = args.size();
    def.permission = v.permission.data();
    def.permission_len = v.permission.size();
    def.page_size = v.page;
  }

  Built(const Built &) = delete;
  Built & operator=(const Built &) = delete;
};

class ViewDefFixture : public gfx::GrantsFixture {
 protected:
  void SetUp() override {
    gfx::GrantsFixture::SetUp();
    DefineTypes();
  }

#ifdef GDEFCORE_TEST_HAVE_PG
  GDEFSPG_StatementObserver pg_observer_ = NULL;
#endif

  /* In place of Open(): the store on the PostgreSQL server that
   * GDEFSPG_TEST_CONNINFO names, in schemas of its own. */
  void OpenPostgres() {
#ifdef GDEFCORE_TEST_HAVE_PG
    static unsigned n = 0;
    char prefix[32];
    const char * ci = getenv("GDEFSPG_TEST_CONNINFO");
    ASSERT_TRUE(ci != NULL && ci[0] != '\0');
    snprintf(prefix, sizeof prefix, "va%x_%u_",
        (unsigned)getpid() & 0xfffffu, ++n);
    GDEFSPG_Options o;
    gdefspg_options_default(&o);
    o.conninfo = ci;
    o.schema_prefix = prefix;
    o.on_statement = pg_observer_;
    o.on_statement_ctx = observer_ctx_;
    ASSERT_EQ(GDEFSPG_OK,
        gdefspg_model_store_create(&o, NULL, NULL, &store_));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_catalog_open(store_, (const uint8_t *)gfx::kTenant, 1,
            catalog_limits_, NULL, &catalog_));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_host_open(store_, NULL, &host_));
    gdefcore_catalog_bind_host(catalog_, host_);
#else
    FAIL() << "the PostgreSQL arm needs defiant-storage-postgres";
#endif
  }

  static GDEFCORE_Field Typed(const char * name, int type, int many = 0) {
    GDEFCORE_Field f = gfx::Field(name);
    f.type = type;
    f.many = many;
    return f;
  }

  static GDEFCORE_Field Ref(const char * name, const char * const * targets,
      const size_t * lens, size_t count, int many = 0) {
    GDEFCORE_Field f = Typed(name, GDEFSTOR_FIELD_REFERENCE, many);
    f.targets = targets;
    f.target_lens = lens;
    f.target_count = count;
    return f;
  }

  void Define(const char * type, const std::vector<GDEFCORE_Field> & f,
      int kind = GDEFCORE_TYPE_CONTENT) {
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog_, type, strlen(type),
                               kind, f.data(), f.size()))
        << type;
  }

  void DefineAccount() {
    int kind = 0;
    if (gdefcore_type_kind(catalog_, "core.account", 12, &kind) !=
        GDEFCORE_OK) {
      Define("core.account",
          {gfx::Field("principal"), gfx::Field("username"),
              gfx::Field("password"), gfx::Field("epoch_id")},
          GDEFCORE_TYPE_CONFIG);
    }
  }

  virtual void DefineTypes() {
    static const char * const account[] = {"core.account"};
    static const size_t account_len[] = {12};
    static const char * const tag[] = {"site.tag"};
    static const size_t tag_len[] = {8};
    static const char * const post_page[] = {"site.page", "site.post"};
    static const size_t post_page_len[] = {9, 9};
    DefineAccount();
    Define("core.setting", {gfx::Field("name"), gfx::Field("value")},
        GDEFCORE_TYPE_CONFIG);
    Define("site.tag", {gfx::Field("label")});
    GDEFCORE_Field secret = gfx::Field("secret", 1);
    /* A personal value's subject is named by a reference with no targets. */
    secret.subject = "who";
    secret.subject_len = 3;
    GDEFCORE_Field lines[2] = {Typed("qty", GDEFSTOR_FIELD_INTEGER),
        Ref("product", tag, tag_len, 1)};
    GDEFCORE_Field group = Typed("lines", GDEFSTOR_FIELD_GROUP, 1);
    group.children = lines;
    group.child_count = 2;
    Define("site.page",
        {gfx::Field("title"), gfx::Field("rank"),
            Ref("owner", account, account_len, 1)});
    Define("site.post",
        {gfx::Field("title"), gfx::Field("teaser"), secret,
            Typed("who", GDEFSTOR_FIELD_REFERENCE),
            Ref("author", account, account_len, 1),
            Ref("tags", tag, tag_len, 1, 1),
            Ref("related", post_page, post_page_len, 2),
            Typed("score", GDEFSTOR_FIELD_INTEGER),
            Typed("rank", GDEFSTOR_FIELD_INTEGER), group});
    Define("site.review",
        {gfx::Field("note"), Ref("by", account, account_len, 1),
            Ref("about", account, account_len, 1)});
    std::vector<std::string> names;
    for (int i = 0; i <= GDEFCORE_VIEWDEF_MAX_LISTS; i++) {
      names.push_back("m" + std::to_string(i));
    }
    std::vector<GDEFCORE_Field> wide;
    for (const std::string & n : names) {
      wide.push_back(Typed(n.c_str(), GDEFSTOR_FIELD_TEXT, 1));
    }
    Define("site.wide", wide);
  }

  static V Example() {
    V v;
    v.fields = {"title", "author.username", "tags.label"};
    v.labels = {"Title"};
    v.lists = {{"tags", 5, {{"label", 0}}, "", 0}};
    v.args = {{"q", GDEFCORE_VIEW_SOURCE_URL, ""}};
    v.Filter("(contains (path \"tags.label\") $q)", 1);
    v.sorts = {{"newest", "Newest", {{"@created", 1}}}};
    return v;
  }

  /* The refusal, or "" when the definition resolves. */
  std::string Why(const V & v) {
    Built b(v);
    char why[400] = "";
    GDEFCORE_Result rc =
        gdefcore_viewdef_validate(catalog_, &b.def, why, sizeof why);
    if (rc == GDEFCORE_OK) {
      return "";
    }
    EXPECT_EQ(GDEFCORE_ERR_INVALID, rc);
    return why[0] == '\0' ? "(no reason)" : why;
  }

  std::string Explain(const V & v) {
    Built b(v);
    char * text = NULL;
    size_t len = 0;
    if (gdefcore_viewdef_explain(catalog_, &b.def, &text, &len, NULL, 0) !=
        GDEFCORE_OK) {
      return "";
    }
    std::string out(text, len);
    gdefcore_text_free(catalog_, text);
    return out;
  }

  GDEFCORE_ViewDef_Resolved * Resolve(const V & v) {
    Built b(v);
    char why[400] = "";
    GDEFCORE_ViewDef_Resolved * out = NULL;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_viewdef_resolve_from(catalog_, NULL,
                               &b.def, &out, why, sizeof why))
        << why;
    return out;
  }
};

}  // namespace vdfx

#endif /* GHOTI_DEFCORE_TEST_VIEWDEF_FIXTURE_H */
