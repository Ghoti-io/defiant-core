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
 * View definitions (viewdef.h): paths, list settings, filters, sorts and
 * arguments resolved against the schema, the explain text, and storing one as
 * `core.viewdef`.
 */

#include <algorithm>
#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/defiant-core.h>
#include <ghoti.io/defiant-core/viewdef.h>

#include <gtest/gtest.h>

#include "grants_fixture.h"
#include "size_structs.h"
#include "viewdef_fixture.h"

#include "declare_languages.h"

#include "../src/entity/entity_internal.h"
#include "../src/view/viewdef_query.h"

#include "../src/view/viewdef_internal.h"

#include <stdlib.h>
#include <string.h>

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace gfx;
using namespace vdfx;

namespace {

class ViewDefs : public ViewDefFixture {};

extern "C" GDEFCORE_Result NoAnswer(GDEFCORE_Callback_Call *,
    GDEFCORE_Request *, const GDEFCORE_Callback_Question *,
    GDEFCORE_Callback_Answer *, void *) {
  return GDEFCORE_OK;
}

TEST_F(ViewDefs, AViewOverReferencesAndAReverseStepResolves) {
  V v = Example();
  EXPECT_EQ("", Why(v));
  EXPECT_EQ(
      "viewdef \"posts\"\n"
      "base site.post\n"
      "page 50\n"
      "permission \"\"\n"
      "template \"view-table\"\n"
      "arg $q url text value \"\"\n"
      "node 0 root (site.post)\n"
      "node 1 ref of 0 \"author\" (core.account)\n"
      "node 2 items of 0 \"tags\" (site.post) reference list shown\n"
      "node 3 ref of 2 \"\" (site.tag)\n"
      "field \"title\" label \"Title\" -> 0.title text\n"
      "field \"author.username\" label \"\" -> 1.username text\n"
      "field \"tags.label\" label \"\" -> 3.label text\n"
      "list \"tags\" node 2 cap 5 required\n"
      "  key \"label\" asc -> 3.label text\n"
      "sort \"newest\" label \"Newest\"\n"
      "  key \"@created\" desc -> 0.@created datetime\n"
      "filter required (= state \"published\")\n"
      "filter optional (contains (path \"tags.label\") $q)\n"
      "    \"tags.label\" -> 3.label text\n",
      Explain(v));
}

TEST_F(ViewDefs, PathsThatResolve) {
  const char * paths[] = {"author.username", "related.author.username",
      "related.title", "related.teaser", "@creator.username", "@created",
      "@id", "author.@id", "tags", "tags.@value", "lines.qty",
      "lines.product.label", "<site.post:related>.title",
      "<site.post>.title", "author.<site.post:author>.tags.label"};
  for (const char * p : paths) {
    V v;
    v.fields = {p};
    EXPECT_EQ("", Why(v)) << p;
  }
  V v;
  v.base = "core.account";
  v.fields = {"<site.post:author>.title", "username"};
  EXPECT_EQ("", Why(v));
}

TEST_F(ViewDefs, AShortReverseStepIsSavedInFull) {
  V v;
  v.base = "core.account";
  v.fields = {"<site.page>.title"};
  EXPECT_NE(std::string::npos,
      Explain(v).find("field \"<site.page:owner>.title\""));
  v.fields = {"<site.review>.note"};
  std::string why = Why(v);
  EXPECT_NE(std::string::npos, why.find("`by`")) << why;
  EXPECT_NE(std::string::npos, why.find("`about`")) << why;
  v.fields = {"<site.review:by>.note"};
  EXPECT_EQ("", Why(v));
}

TEST_F(ViewDefs, ThePublishedFactIsABoolean) {
  V v = Example();
  v.Filter("(= (path \"@published\") \"true\")");
  EXPECT_EQ("", Why(v));
  /* It was a date and time, which has an order. */
  v = Example();
  v.Filter("(< (path \"@published\") \"2026-01-01T00:00:00Z\")");
  EXPECT_NE("", Why(v));
}

TEST_F(ViewDefs, PathsThatAreRefusedNameThePathAndTheReason) {
  const struct {
    const char * path;
    const char * says;
  } rows[] = {
      {"author.nope", "there is no field `nope`"},
      {"secret.x", "no step after `secret`"},
      {"title.x", "no step after `title`"},
      {"{x.y}", "there is no path `{x.y}`"},
      {"<site.post:title>.title", "has no field `title` that refers here"},
      {"<site.tag>.label", "no field of `site.tag` refers here"},
      {"<site.nothing:x>.label", "there is no type `site.nothing`"},
      {"<core.relation:x>.y", "there is no type `core.relation`"},
      {"author.password", "there is no field `password`"},
      {"author.epoch_id", "there is no field `epoch_id`"},
      {"author", nullptr},
      {"author.@nope", "no such record fact"},
      {"@created.title", "no step after a record fact"},
      {"title.@value", "`@value`"},
      {"lines", "at a record or a group"},
      {"<site.post:related>", "at a record or a group"},
      {"tags..label", "empty step"},
      {"", "it is empty"},
      {"a.b.c.d.e.f.g.h.i", "more steps"},
      {"related.rank", "not one kind of value"},
      {"<site.post:related>.lines.@id", "a group holds only its fields"},
  };
  for (const auto & row : rows) {
    V v;
    v.fields = {row.path};
    std::string why = Why(v);
    if (row.says == nullptr) {
      EXPECT_EQ("", why) << row.path;
      continue;
    }
    EXPECT_FALSE(why.empty()) << row.path;
    EXPECT_NE(std::string::npos, why.find(row.says))
        << row.path << ": " << why;
    if (row.path[0] != '\0') {
      EXPECT_NE(std::string::npos, why.find("Path `")) << why;
    }
  }
}

/* The table that tells an editor what a field of each kind may be compared with
 * is what a definition is accepted with. */
TEST_F(ViewDefs, TheOperatorTableIsWhatADefinitionMayCompare) {
  static const char * const tag[] = {"site.tag"};
  static const size_t tag_len[] = {8};
  const struct {
    const char * field;
    int type;
    const char * constant;
  } kinds[] = {
      {"t", GDEFSTOR_FIELD_TEXT, "\"a\""},
      {"i", GDEFSTOR_FIELD_INTEGER, "\"1\""},
      {"n", GDEFSTOR_FIELD_DECIMAL, "\"1.50\""},
      {"x", GDEFSTOR_FIELD_FLOAT, "\"1.5\""},
      {"b", GDEFSTOR_FIELD_BOOLEAN, "\"true\""},
      {"d", GDEFSTOR_FIELD_DATE, "\"2025-10-17\""},
      {"s", GDEFSTOR_FIELD_DATETIME, "\"2025-10-09T08:53:20Z\""},
      {"r", GDEFSTOR_FIELD_REFERENCE, "\"x\""},
  };
  std::vector<GDEFCORE_Field> fields;
  for (const auto & k : kinds) {
    GDEFCORE_Field f = k.type == GDEFSTOR_FIELD_REFERENCE
                           ? Ref(k.field, tag, tag_len, 1)
                           : Typed(k.field, k.type);
    if (k.type == GDEFSTOR_FIELD_DECIMAL) {
      f.scale = 2;
    }
    fields.push_back(f);
  }
  Define("site.kinds", fields);
  for (const auto & k : kinds) {
    size_t n = 0;
    const char * const * ops = gdefcore_view_operators(k.type, &n);
    ASSERT_NE(0u, n) << k.field;
    for (const char * op : {"=", "!=", "<", "<=", ">", ">=", "in", "contains",
             "starts-with"}) {
      bool listed = false;
      for (size_t i = 0; i < n; i++) {
        listed = listed || strcmp(ops[i], op) == 0;
      }
      const std::string path = std::string("(path \"") + k.field + "\")";
      V v;
      v.base = "site.kinds";
      v.fields = {k.field};
      v.filters.clear();
      v.Filter(strcmp(op, "in") == 0
                   ? "(in " + path + " (" + k.constant + "))"
                   : std::string("(") + op + " " + path + " " + k.constant + ")");
      const std::string why = Why(v);
      EXPECT_EQ(listed, why.empty()) << k.field << " " << op << ": " << why;
    }
  }
}

TEST_F(ViewDefs, ClosedTypesAndFieldsAreClosed) {
  V v;
  v.base = "core.relation_row";
  v.fields = {"@id"};
  EXPECT_EQ("There is no type `core.relation_row`.", Why(v));
  v.base = "site.absent";
  EXPECT_EQ("There is no type `site.absent`.", Why(v));
  for (const char * closed :
      {"core.changeset", "core.entity_type", "core.relation"}) {
    v.base = closed;
    EXPECT_NE("", Why(v)) << closed;
  }
  /* `field.x` and `(path ...)` are the same road. */
  for (const char * f : {"(starts-with field.password $p)",
           "(starts-with (path \"password\") $p)"}) {
    V a;
    a.base = "core.account";
    a.fields = {"username"};
    a.args = {{"p", GDEFCORE_VIEW_SOURCE_URL, ""}};
    a.Filter(f);
    std::string why = Why(a);
    EXPECT_NE(std::string::npos, why.find("password")) << why;
    EXPECT_NE(std::string::npos, why.find("Filter 2")) << why;
  }
  V s;
  s.base = "core.setting";
  s.fields = {"value"};
  EXPECT_NE(std::string::npos, Why(s).find("there is no field `value`"));
  s.fields = {"name"};
  EXPECT_EQ("", Why(s));
}

TEST_F(ViewDefs, ASortKeyHasOneValue) {
  V v;
  v.fields = {"title"};
  v.sorts = {{"by", "By", {{"tags.label", 0}}}};
  EXPECT_NE(std::string::npos, Why(v).find("has many values"));
  v.sorts = {{"by", "By", {{"author.username", 0}, {"@created", 1}}}};
  EXPECT_EQ("", Why(v));
  v.sorts = {{"by", "By", {{"secret", 0}}}};
  EXPECT_NE(std::string::npos, Why(v).find("is personal"));
  v.sorts = {{"by", "By", {{"title", 0}}}, {"by", "Again", {{"title", 0}}}};
  EXPECT_NE(std::string::npos, Why(v).find("offered twice"));
  v.sorts = {{"by", "By", {}}};
  EXPECT_NE(std::string::npos, Why(v).find("has no key"));
}

TEST_F(ViewDefs, ListSettingsNameAListThatIsShown) {
  V v;
  v.fields = {"tags.label", "author.username"};
  v.lists = {{"tags", 3, {{"label", 1}}, "(!= (path \"label\") \"x\")", 0}};
  EXPECT_EQ("", Why(v));
  v.lists = {{"tags", 0, {{"@value", 0}}, "", 0}};
  EXPECT_EQ("", Why(v));
  v.lists = {{"author", 3, {}, "", 0}};
  EXPECT_NE(std::string::npos, Why(v).find("it is not a list"));
  v.lists = {{"tags.label", 3, {}, "", 0}};
  EXPECT_NE(std::string::npos, Why(v).find("it is not a list"));
  v.lists = {{"lines", 3, {}, "", 0}};
  EXPECT_NE(std::string::npos, Why(v).find("no shown path"));
  v.lists = {{"tags", 3, {}, "", 0}, {"tags", 4, {}, "", 0}};
  EXPECT_NE(std::string::npos, Why(v).find("settings twice"));
  /* Items of a group and of a reverse step: paths are relative to them. */
  v.fields = {"lines.qty", "<site.post:related>.title"};
  v.lists = {{"lines", 1, {{"qty", 0}}, "(> (path \"qty\") 1)", 1},
      {"<site.post:related>", 1, {{"title", 0}}, "(= field.title \"a\")", 0}};
  EXPECT_EQ("", Why(v));
}

TEST_F(ViewDefs, ListsAreBoundedInDepthAndNumber) {
  const std::string up = "<site.post:related>.";
  V v;
  v.fields = {up + up + up + up + "title"};
  EXPECT_EQ("", Why(v));
  v.fields = {up + up + up + up + up + "title"};
  EXPECT_NE(std::string::npos, Why(v).find("more lists than one may"));
  V w;
  w.base = "site.wide";
  for (int i = 0; i < GDEFCORE_VIEWDEF_MAX_LISTS; i++) {
    w.fields.push_back("m" + std::to_string(i));
  }
  EXPECT_EQ("", Why(w));
  w.fields.push_back("m" + std::to_string(GDEFCORE_VIEWDEF_MAX_LISTS));
  EXPECT_NE(std::string::npos, Why(w).find("shows more lists"));
}

TEST_F(ViewDefs, FiltersReachThroughPathsAndKeepPersonalValues) {
  const char * ok[] = {"(contains (path \"tags.label\") $q)",
      "(= (path \"secret\") \"x\")", "(!= (path \"secret\") $q)",
      "(in (path \"secret\") (\"a\" \"b\"))",
      "(= (path \"author.principal\") principal)",
      "(= (path \"<site.post:related>.tags.label\") $q)"};
  for (const char * f : ok) {
    V v;
    v.fields = {"title"};
    if (std::string(f).find("$q") != std::string::npos) {
      v.args = {{"q", GDEFCORE_VIEW_SOURCE_EXPOSED, ""}};
    }
    v.Filter(f);
    EXPECT_EQ("", Why(v)) << f;
  }
  const char * bad[] = {"(< (path \"secret\") \"x\")",
      "(contains (path \"secret\") \"x\")",
      "(starts-with (path \"secret\") \"x\")",
      "(= (path \"secret\") (path \"title\"))",
      "(contains (path \"author\") \"x\")", "(contains creator \"x\")",
      "(contains (path \"score\") \"x\")", "(= (path \"nope\") \"x\")",
      "(= (path \"lines\") \"x\")", "(= (path \"title\") $none)", "(and"};
  for (const char * f : bad) {
    V v;
    v.fields = {"title"};
    v.Filter(f);
    std::string why = Why(v);
    EXPECT_EQ(0u, why.find("Filter 2")) << f << ": " << why;
  }
}

TEST_F(ViewDefs, EveryArgumentIsDeclaredUsedAndOfOneKind) {
  V v;
  v.fields = {"title"};
  v.args = {{"q", GDEFCORE_VIEW_SOURCE_URL, ""}};
  EXPECT_NE(std::string::npos, Why(v).find("used by nothing"));
  v.Filter("(= (path \"score\") $q)");
  EXPECT_EQ("", Why(v));
  v.args[0].value = "7";
  EXPECT_EQ("", Why(v));
  v.args[0].value = "seven";
  EXPECT_NE(std::string::npos, Why(v).find("`seven` is not a value"));
  v.args[0].value = "";
  v.Filter("(= (path \"title\") $q)");
  EXPECT_NE(std::string::npos, Why(v).find("two kinds"));
  for (const char * name : {"language", "sort", "page"}) {
    V r;
    r.fields = {"title"};
    r.args = {{name, GDEFCORE_VIEW_SOURCE_URL, ""}};
    r.Filter(std::string("(= (path \"title\") $") + name + ")");
    EXPECT_NE(std::string::npos, Why(r).find("reserved")) << name;
  }
  V f;
  f.fields = {"title"};
  f.args = {{"q", GDEFCORE_VIEW_SOURCE_FIXED, ""}};
  f.Filter("(= (path \"title\") $q)");
  EXPECT_NE(std::string::npos, Why(f).find("fixed and has no value"));
  f.args = {{"q", GDEFCORE_VIEW_SOURCE_PRINCIPAL, "x"}};
  EXPECT_NE(std::string::npos, Why(f).find("takes no value"));
  f.args = {{"q", GDEFCORE_VIEW_SOURCE_PRINCIPAL, ""}};
  EXPECT_EQ("", Why(f));
  f.filters.back().optional = 1;
  EXPECT_NE(std::string::npos, Why(f).find("is required"));
}

TEST_F(ViewDefs, ARequiredFilterWithoutAValueGivesNoRows) {
  V v;
  v.fields = {"tags.label"};
  v.args = {{"q", GDEFCORE_VIEW_SOURCE_URL, ""}};
  v.Filter("(contains (path \"tags.label\") $q)");
  v.lists = {{"tags", 0, {}, "(= (path \"label\") $q)", 0}};
  GDEFCORE_ViewDef_Resolved * r = Resolve(v);
  ASSERT_NE(nullptr, r);
  VdBound b;
  const VdValue empty[] = {{"q", 1, "", 0}};
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_bind(r, empty, 1, NULL, 0, &b));
  EXPECT_EQ(nullptr, b.value[0]) << "an empty text is no value";
  EXPECT_EQ(1, b.no_rows);
  EXPECT_EQ(kEntryEmpty, b.filter[1]);
  EXPECT_EQ(kEntryApply, b.filter[0]);
  EXPECT_EQ(kEntryEmpty, b.list[0]);
  const VdValue some[] = {{"q", 1, "a", 1}};
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_bind(r, some, 1, NULL, 0, &b));
  EXPECT_EQ(0, b.no_rows);
  EXPECT_EQ(kEntryApply, b.filter[1]);
  gdefcore_viewdef_resolved_destroy(r);
  v.filters.back().optional = 1;
  v.lists[0].optional = 1;
  r = Resolve(v);
  ASSERT_NE(nullptr, r);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_bind(r, NULL, 0, NULL, 0, &b));
  EXPECT_EQ(0, b.no_rows);
  EXPECT_EQ(kEntrySkip, b.filter[1]);
  EXPECT_EQ(kEntrySkip, b.list[0]);
  gdefcore_viewdef_resolved_destroy(r);
  /* A default stands in for an empty value, and a value must read. */
  v.args = {{"q", GDEFCORE_VIEW_SOURCE_URL, "3"}};
  v.filters.back().condition = "(= (path \"score\") $q)";
  v.lists.clear();
  r = Resolve(v);
  ASSERT_NE(nullptr, r);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_bind(r, empty, 1, NULL, 0, &b));
  EXPECT_EQ("3", std::string(b.value[0], b.len[0]));
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_viewdef_bind(r, some, 1, NULL, 0, &b));
  EXPECT_EQ(1u, b.bad) << "it says which";
  EXPECT_EQ(1, b.no_rows) << "and gives no row";
  gdefcore_viewdef_resolved_destroy(r);
}

/* A browser form cannot send a carriage return back as it was. */
TEST_F(ViewDefs, ACarriageReturnIsRefused) {
  ModDef * m = NewMod("cr");
  m->Filter("titled", kPost, "(= (path \"title\") $t)",
      {{"t", GDEFSTOR_FIELD_TEXT}});
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Enable(m->name, {})) << last_error_;
  V v = Example();
  v.args = {{"q", GDEFCORE_VIEW_SOURCE_URL, "a\nb"}};
  EXPECT_EQ("", Why(v)) << "a line break alone is a value";
  v.args = {{"q", GDEFCORE_VIEW_SOURCE_URL, "a\r\nb"}};
  EXPECT_EQ("Argument `q`: its value holds a carriage return.", Why(v));
  v.args = {{"q", GDEFCORE_VIEW_SOURCE_FIXED, "a\r"}};
  EXPECT_EQ("Argument `q`: its value holds a carriage return.", Why(v));

  V c;
  c.fields = {"title"};
  c.Named("cr.titled", {{"t", "", "a\nb"}});
  EXPECT_EQ("", Why(c));
  c.filters.back().bindings = {{"t", "", "a\rb"}};
  EXPECT_NE(std::string::npos,
      Why(c).find("the constant bound to `t` holds a carriage return."))
      << Why(c);
}

/* A cap of more digits than a stored number is read back with. */
TEST_F(ViewDefs, AListCapPastWhatIsReadBackIsRefused) {
  V v = Example();
  v.lists[0].cap = (uint64_t)INT64_MAX;
  EXPECT_EQ("", Why(v));
  v.lists[0].cap = (uint64_t)INT64_MAX + 1;
  EXPECT_EQ("List `tags`: its cap is too large.", Why(v));
  v.lists[0].cap = 10000000000000000000ull;
  EXPECT_EQ("List `tags`: its cap is too large.", Why(v));
}

TEST_F(ViewDefs, TwoDefinitionsAreComparedMemberByMember) {
  auto base = []() {
    V v;
    v.fields = {"title", "tags.label"};
    v.labels = {"Title"};
    v.lists = {{"tags", 3, {{"label", 0}}, "(= label \"x\")", 0}};
    v.sorts = {{"title", "By title", {{"title", 0}}}};
    v.args = {{"q", GDEFCORE_VIEW_SOURCE_URL, "1"}};
    v.Named("named", {{"p", "q", ""}});
    v.rules = {{"title", 1, 0}};
    v.actions = {"own"};
    v.permission = "see";
    v.template_name = "view-list";
    return v;
  };
  const V a = base();
  const vdfx::Built left(a);
  {
    const V b = base();
    const vdfx::Built right(b);
    EXPECT_EQ(1, gdefcore_viewdef_same(&left.def, &right.def));
  }
  const std::vector<std::function<void(V &)>> changes = {
      [](V & v) { v.name = "other"; },
      [](V & v) { v.base = "site.page"; },
      [](V & v) { v.fields[1] = "title"; },
      [](V & v) { v.fields.pop_back(); },
      [](V & v) { v.labels[0] = "T"; },
      [](V & v) { v.lists[0].path = "other"; },
      [](V & v) { v.lists[0].cap = 4; },
      [](V & v) { v.lists[0].keys[0].descending = 1; },
      [](V & v) { v.lists[0].keys[0].path = "name"; },
      [](V & v) { v.lists[0].trim = ""; },
      [](V & v) { v.lists[0].optional = 1; },
      [](V & v) { v.filters[0].condition = "(= state \"draft\")"; },
      [](V & v) { v.filters[0].optional = 1; },
      [](V & v) { v.filters[1].named = "else"; },
      [](V & v) { v.filters[1].bindings[0].param = "r"; },
      [](V & v) { v.filters[1].bindings[0].arg = "r"; },
      [](V & v) { v.filters[1].bindings[0].constant = "c"; },
      [](V & v) { v.sorts[0].name = "n"; },
      [](V & v) { v.sorts[0].label = "L"; },
      [](V & v) { v.sorts[0].keys[0].descending = 1; },
      [](V & v) { v.sorts.push_back({"two", "", {{"title", 0}}}); },
      [](V & v) { v.args[0].name = "r"; },
      [](V & v) { v.args[0].source = GDEFCORE_VIEW_SOURCE_EXPOSED; },
      [](V & v) { v.args[0].value = "2"; },
      [](V & v) { v.rules[0].path = "name"; },
      [](V & v) { v.rules[0].unchecked = 0; },
      [](V & v) { v.rules[0].unpublished = 1; },
      [](V & v) { v.actions[0] = "read"; },
      [](V & v) { v.permission = ""; },
      [](V & v) { v.template_name = ""; },
      [](V & v) { v.page = 7; },
      [](V & v) { v.unchecked = true; },
      [](V & v) { v.format = GDEFCORE_VIEWDEF_CSV; },
  };
  for (size_t i = 0; i < changes.size(); i++) {
    V b = base();
    changes[i](b);
    const vdfx::Built right(b);
    EXPECT_EQ(0, gdefcore_viewdef_same(&left.def, &right.def)) << i;
    EXPECT_EQ(0, gdefcore_viewdef_same(&right.def, &left.def)) << i;
  }
  EXPECT_EQ(0, gdefcore_viewdef_same(NULL, &left.def));
  EXPECT_EQ(0, gdefcore_viewdef_same(&left.def, NULL));
}

TEST_F(ViewDefs, TheCapsAreRefusedOnePast) {
  V v;
  v.fields.assign(GDEFCORE_VIEWDEF_MAX_FIELDS + 1, "title");
  EXPECT_NE(std::string::npos, Why(v).find("more fields"));
  V f;
  f.fields = {"title"};
  while (f.filters.size() <= GDEFCORE_VIEWDEF_MAX_FILTERS) {
    f.Filter("(= (path \"title\") \"a\")");
  }
  EXPECT_NE(std::string::npos, Why(f).find("more filters"));
  V s;
  s.fields = {"title"};
  for (int i = 0; i <= GDEFCORE_VIEWDEF_MAX_SORTS; i++) {
    s.sorts.push_back({"s" + std::to_string(i), "S", {{"title", 0}}});
  }
  EXPECT_NE(std::string::npos, Why(s).find("more sorts"));
  s.sorts = {{"a", "A",
      {{"title", 0}, {"score", 0}, {"rank", 0}, {"@id", 0}, {"@created", 0}}}};
  EXPECT_NE(std::string::npos, Why(s).find("more sort keys"));
  V a;
  a.fields = {"title"};
  for (int i = 0; i <= GDEFCORE_VIEWDEF_MAX_ARGS; i++) {
    a.args.push_back(
        {"a" + std::to_string(i), GDEFCORE_VIEW_SOURCE_URL, ""});
  }
  EXPECT_NE(std::string::npos, Why(a).find("more arguments"));
  V n;
  n.fields = {"title", "title"};
  EXPECT_NE(std::string::npos, Why(n).find("shown twice"));
  n.fields = {};
  EXPECT_NE(std::string::npos, Why(n).find("shows nothing"));
  n.fields = {"title"};
  n.page = 0;
  EXPECT_NE(std::string::npos, Why(n).find("at least one row"));
  n.page = 100000;
  EXPECT_EQ("", Why(n));
  n.name = "Bad Name";
  EXPECT_NE(std::string::npos, Why(n).find("A view's name"));
}

TEST_F(ViewDefs, APermissionIsADeclaredAction) {
  V v;
  v.fields = {"title"};
  v.permission = "report";
  EXPECT_EQ("No declared permission has the action `report`.", Why(v));
  Declare(Perm("Run reports", "report", GDEFCORE_ACCESS_ANY));
  EXPECT_EQ("", Why(v));
  Role("reporters");
  Grant("reporters", "Run reports");
  Built b(v);
  EXPECT_EQ(1, gdefcore_viewdef_may_run(catalog_, Req(Principal("reporters")),
                   &b.def));
  EXPECT_EQ(0, gdefcore_viewdef_may_run(catalog_, Req(Principal()), &b.def));
  v.permission = "gone";
  Built g(v);
  EXPECT_EQ(0, gdefcore_viewdef_may_run(catalog_, Req(Admin()), &g.def));
  v.permission = "";
  Built e(v);
  EXPECT_EQ(1, gdefcore_viewdef_may_run(catalog_, Req(), &e.def));
}

TEST_F(ViewDefs, AGovernedFieldIsShownButNeverFilteredOrSorted) {
  ModDef * m = NewMod("billing");
  m->Perm("billing.score", "read", GDEFCORE_ACCESS_ANY, kPost, "score");
  m->Callback("paid", GDEFCORE_CALLBACK_FIELD, "billing.score", kPost,
      "score", NoAnswer, NULL);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK,
      Enable("billing",
          {"Module billing decides billing.score per entity with its callback "
           "paid (field scope, high risk): its breadth cannot be judged."}))
      << last_error_;
  V v;
  v.fields = {"score"};
  EXPECT_NE(std::string::npos, Explain(v).find("integer governed"));
  v.sorts = {{"by", "By", {{"score", 0}}}};
  EXPECT_NE(std::string::npos, Why(v).find("is governed"));
  v.sorts.clear();
  for (const char * f : {"(> (path \"score\") 1)", "(> field.score 1)",
           "(> (path \"<site.post:related>.score\") 1)"}) {
    V w;
    w.fields = {"title"};
    w.Filter(f);
    EXPECT_NE(std::string::npos, Why(w).find("Filter 2")) << f;
  }
}

TEST_F(ViewDefs, AnOptionalConditionNeverHoldsTheRestrictionToThePrincipal) {
  V v;
  v.fields = {"title"};
  v.Filter("(= (path \"author.principal\") principal)");
  EXPECT_EQ("", Why(v));
  v.filters.back().optional = 1;
  EXPECT_NE(std::string::npos, Why(v).find("is required"));
  V w;
  w.fields = {"tags.label"};
  w.lists = {{"tags", 0, {}, "(= (path \"label\") principal)", 0}};
  EXPECT_EQ("", Why(w));
  w.lists[0].optional = 1;
  EXPECT_NE(std::string::npos, Why(w).find("is required"));
}

TEST_F(ViewDefs, ALostPathIsRefusedNotRead) {
  V v;
  v.fields = {"title"};
  v.sorts = {{"by", "By", {{"title", 0}}}};
  v.lists = {};
  Built b(v);
  char why[200] = "";
  b.fields[0].path = NULL;
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_viewdef_validate(catalog_, &b.def, why, sizeof why));
  EXPECT_STREQ("A path is not there.", why);
  b.fields[0].path = v.fields[0].data();
  b.sort_keys.back()[0].path = NULL;
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_viewdef_validate(catalog_, &b.def, why, sizeof why));
  EXPECT_STREQ("A path is not there.", why);
}

TEST_F(ViewDefs, AReasonFillsTheRoomGivenToIt) {
  const std::string name(240, 'a');
  V v;
  v.fields = {"title"};
  v.Filter("(= (path \"" + name + "\") \"x\")");
  Built b(v);
  char why[1024] = "";
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_viewdef_validate(catalog_, &b.def, why, sizeof why));
  EXPECT_EQ("Filter 2: Path `" + name + "`: there is no field `" + name +
                "`.",
      std::string(why));
}

TEST_F(ViewDefs, TheAccountEpochIsClosed) {
  Define("core.account_epoch", {gfx::Field("epoch")}, GDEFCORE_TYPE_CONFIG);
  V v;
  v.base = "core.account_epoch";
  v.fields = {"epoch"};
  EXPECT_EQ("There is no type `core.account_epoch`.", Why(v));
}

TEST_F(ViewDefs, AGovernedMarkReachesTheItemsOfAGroupAndAReverseStepIsRefused) {
  ModDef * m = NewMod("billing");
  m->Perm("billing.lines", "read", GDEFCORE_ACCESS_ANY, kPost, "lines");
  m->Perm("billing.related", "read", GDEFCORE_ACCESS_ANY, kPost, "related");
  m->Callback("lines", GDEFCORE_CALLBACK_FIELD, "billing.lines", kPost,
      "lines", NoAnswer, NULL);
  m->Callback("related", GDEFCORE_CALLBACK_FIELD, "billing.related", kPost,
      "related", NoAnswer, NULL);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK,
      Enable("billing",
          {"Module billing decides billing.lines per entity with its callback "
           "lines (field scope, high risk): its breadth cannot be judged.",
              "Module billing decides billing.related per entity with its "
              "callback related (field scope, high risk): its breadth cannot "
              "be judged."}))
      << last_error_;
  V v;
  /* A callback must not choose which records a list holds. */
  v.fields = {"lines.qty", "<site.post:related>.title"};
  EXPECT_NE(std::string::npos,
      Why(v).find("`related` of `site.post` is governed"))
      << Why(v);
  v.fields = {"lines.qty"};
  EXPECT_EQ("", Why(v));
  const struct {
    const char * list;
    const char * key;
  } rows[] = {{"lines", "qty"}};
  for (const auto & row : rows) {
    v.lists = {{row.list, 0, {{row.key, 0}}, "", 0}};
    EXPECT_NE(std::string::npos, Why(v).find("is governed")) << row.list;
    v.lists = {{row.list, 0, {},
        std::string("(= (path \"") + row.key + "\") \"1\")", 0}};
    EXPECT_NE(std::string::npos,
        Why(v).find("decided by an access callback"))
        << row.list << ": " << Why(v);
  }
}

/* Every member of every struct says something in the explain text. */
TEST_F(ViewDefs, ChangingAnyMemberChangesTheText) {
  Declare(Perm("Run reports", "report", GDEFCORE_ACCESS_ANY));
  Declare(Perm("Run audits", "audit", GDEFCORE_ACCESS_ANY));
  V base = Example();
  base.fields.push_back("<site.post:related>.title");
  base.lists = {{"tags", 5, {{"label", 0}}, "(!= (path \"label\") \"x\")", 0}};
  base.args.push_back({"n", GDEFCORE_VIEW_SOURCE_URL, "1"});
  base.Filter("(> (path \"score\") $n)");
  const std::string first = Explain(base);
  ASSERT_FALSE(first.empty());
  const std::function<void(V &)> changes[] = {
      [](V & v) { v.name = "other"; },
      [](V & v) { v.base = "site.page"; v.fields = {"title"}; v.lists.clear();
        v.filters.resize(1); v.sorts.clear(); v.args.clear(); },
      [](V & v) { v.page = 51; },
      [](V & v) { v.permission = "report"; },
      [](V & v) { v.template_name = "view-list"; },
      [](V & v) { v.actions = {"update"}; },
      [](V & v) { v.fields[0] = "teaser"; },
      [](V & v) { v.labels[0] = "Heading"; },
      [](V & v) { std::swap(v.fields[0], v.fields[1]); },
      [](V & v) { v.fields.pop_back(); },
      [](V & v) { v.lists[0].cap = 6; },
      [](V & v) { v.lists[0].keys[0].path = "@id"; },
      [](V & v) { v.lists[0].keys[0].descending = 1; },
      [](V & v) { v.lists[0].keys.clear(); },
      [](V & v) { v.lists[0].trim = "(!= (path \"label\") \"y\")"; },
      [](V & v) { v.lists[0].optional = 1; },
      [](V & v) { v.lists[0].trim = ""; },
      [](V & v) { v.sorts[0].name = "old"; },
      [](V & v) { v.sorts[0].label = "Oldest"; },
      [](V & v) { v.sorts[0].keys[0].path = "title"; },
      [](V & v) { v.sorts[0].keys[0].descending = 0; },
      [](V & v) { v.sorts.clear(); },
      [](V & v) { v.filters[0].optional = 1; },
      [](V & v) { v.filters[0].condition = "(= state \"draft\")"; },
      [](V & v) { v.filters.pop_back(); v.args.pop_back(); },
      [](V & v) { v.args[0].source = GDEFCORE_VIEW_SOURCE_EXPOSED; },
      [](V & v) { v.args[1].value = "2"; },
      [](V & v) { v.args[0].name = "r";
        v.filters[1].condition = "(contains (path \"tags.label\") $r)"; },
  };
  size_t i = 0;
  for (const auto & change : changes) {
    V v = base;
    change(v);
    std::string text = Explain(v);
    EXPECT_FALSE(text.empty()) << "change " << i << ": " << Why(v);
    EXPECT_NE(first, text) << "change " << i;
    i++;
  }
}

TEST_F(ViewDefs, AValueTemplateIsCheckedByItsFormAndItsColumn) {
  V v = Example();
  v.format = GDEFCORE_VIEWDEF_CSV;
  const std::string plain = Explain(v);
  v.values = {"up"};
  for (int format : {GDEFCORE_VIEWDEF_CSV, GDEFCORE_VIEWDEF_JSON}) {
    v.format = format;
    EXPECT_EQ("", Why(v));
  }
  v.format = GDEFCORE_VIEWDEF_CSV;
  /* Each member is in the explain text, and a view with neither reads as it
   * did. */
  const std::string one = Explain(v);
  EXPECT_NE(std::string::npos,
      one.find("\nfield \"title\" label \"Title\" -> 0.title text "
               "template \"up\"\n"))
      << one;
  EXPECT_NE(plain, one);
  v.values = {"down"};
  EXPECT_NE(one, Explain(v));
  v.values = {"", "", "up"};
  const std::string whole = Explain(v);
  v.each = {0, 0, 1};
  const std::string each = Explain(v);
  EXPECT_NE(whole, each);
  EXPECT_NE(std::string::npos,
      each.find("-> 3.label text template \"up\" each\n"))
      << each;

  V page = Example();
  page.values = {"up"};
  EXPECT_EQ("Path `title`: only a CSV or JSON view takes a value template.",
      Why(page));

  V bare = Example();
  bare.format = GDEFCORE_VIEWDEF_CSV;
  bare.each = {0, 0, 1};
  EXPECT_EQ("Path `tags.label`: each item is taken only by a value template.",
      Why(bare));

  /* A column through no list, direct or through a reference. */
  for (size_t at : {size_t{0}, size_t{1}}) {
    V single = Example();
    single.format = GDEFCORE_VIEWDEF_CSV;
    single.values.assign(3, "");
    single.each.assign(3, 0);
    single.values[at] = "up";
    single.each[at] = 1;
    EXPECT_EQ("Path `" + single.fields[at] +
                  "`: it has one value, so there are no items to take.",
        Why(single));
  }

  V bad = Example();
  bad.format = GDEFCORE_VIEWDEF_CSV;
  for (const std::string & name : {std::string("a\nb"),
           std::string(GDEFCORE_VIEWDEF_MAX_LABEL + 1, 't')}) {
    bad.values = {name};
    EXPECT_EQ("Field 1: its value template is not a template's name.",
        Why(bad));
  }

  /* A length of 0 is none, whatever the pointer holds, on a page too. */
  const V none = Example();
  Built built(none);
  built.fields[0].value_template = "a\nb";
  built.fields[0].value_template_len = 0;
  char why[200] = "";
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_viewdef_validate(catalog_, &built.def, why, sizeof why))
      << why;
  char * text = NULL;
  size_t len = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_explain(catalog_, &built.def, &text,
                             &len, NULL, 0));
  EXPECT_EQ(Explain(none), std::string(text, len));
  gdefcore_text_free(catalog_, text);
}

TEST_F(ViewDefs, ATemplateAndActionsAreCheckedByTheirForm) {
  V v = Example();
  /* None named, and the default named: the same view. */
  V table = v;
  table.template_name = GDEFCORE_VIEWDEF_DEFAULT_TEMPLATE;
  EXPECT_EQ(Explain(v), Explain(table));
  EXPECT_NE(std::string::npos,
      Explain(v).find("\ntemplate \"view-table\"\n"));
  v.template_name = "blog.calendar";
  v.actions = {"update", "delete"};
  EXPECT_EQ("", Why(v));
  EXPECT_NE(std::string::npos,
      Explain(v).find("\ntemplate \"blog.calendar\"\naction \"update\"\n"
                      "action \"delete\"\n"));
  V bad = v;
  bad.template_name = "a\nb";
  EXPECT_EQ("The view's template is not a template's name.", Why(bad));
  bad.template_name = std::string(GDEFCORE_VIEWDEF_MAX_LABEL + 1, 't');
  EXPECT_EQ("The view's template is not a template's name.", Why(bad));
  bad = v;
  bad.actions = {"update", ""};
  EXPECT_EQ("Action 2: that is not an action's name.", Why(bad));
  bad.actions = {std::string(GDEFCORE_VIEWDEF_MAX_ACTION + 1, 'a')};
  EXPECT_EQ("Action 1: that is not an action's name.", Why(bad));
  bad.actions = {"a\tb"};
  EXPECT_EQ("Action 1: that is not an action's name.", Why(bad));
  bad.actions = {"update", "read", "update"};
  EXPECT_EQ("Action `update` is named twice.", Why(bad));
  bad.actions = {"a", "b", "c", "d", "e", "f", "g", "h"};
  EXPECT_EQ("", Why(bad));
  bad.actions.push_back("i");
  EXPECT_NE(std::string::npos, Why(bad).find("more actions than one may"));
}

TEST_F(ViewDefs, ANewDefinitionListsPublishedRecords) {
  GDEFCORE_ViewDef d;
  gdefcore_viewdef_init(&d);
  EXPECT_EQ(sizeof d, d.size);
  ASSERT_EQ(1u, d.filter_count);
  EXPECT_EQ(0, d.filters[0].optional);
  EXPECT_EQ("(= state \"published\")",
      std::string(d.filters[0].condition, d.filters[0].condition_len));
  EXPECT_EQ(50u, d.page_size);
}

TEST_F(ViewDefs, ThePathTextSplitsOutsideBrackets) {
  VdStep steps[GDEFCORE_VIEWDEF_MAX_STEPS];
  size_t n = 0;
  const char * why = NULL;
  const char path[] = "a.<site.post:x.y>.{m.n}.@id";
  ASSERT_EQ(0, gdefcore_viewdef_path_parse(path, strlen(path), steps, &n,
                   &why));
  ASSERT_EQ(4u, n);
  EXPECT_EQ(kStepReverse, steps[1].kind);
  EXPECT_EQ("x.y", std::string(steps[1].field, steps[1].field_len));
  EXPECT_EQ(kStepNamed, steps[2].kind);
  EXPECT_EQ("m.n", std::string(steps[2].text, steps[2].len));
  EXPECT_EQ(kFactId, steps[3].fact);
  for (const char * bad : {"a.", ".a", "<a", "<>", "<a:>", "{a}", "{}", "a b",
           "a<b>", "@", "a.{m.n"}) {
    EXPECT_NE(0,
        gdefcore_viewdef_path_parse(bad, strlen(bad), steps, &n, &why))
        << bad;
  }
  std::string lengthy(GDEFCORE_VIEWDEF_MAX_PATH + 1, 'a');
  EXPECT_NE(0, gdefcore_viewdef_path_parse(lengthy.data(), lengthy.size(),
                   steps, &n, &why));
}

/* An allocator that fails one allocation. */
struct FailAlloc {
  GDEFCORE_Allocator alloc;
  bool armed = false;
  long target = 0;
  long seen = 0;
};

bool Hit(FailAlloc * f) {
  if (!f->armed) {
    return false;
  }
  f->seen += 1;
  return f->seen == f->target;
}

void * FaMalloc(void * c, size_t n) {
  return Hit((FailAlloc *)c) ? NULL : malloc(n == 0 ? 1 : n);
}

void * FaCalloc(void * c, size_t count, size_t n) {
  return Hit((FailAlloc *)c) ? NULL
                             : calloc(count == 0 ? 1 : count, n == 0 ? 1 : n);
}

void * FaRealloc(void * c, void * p, size_t n) {
  return Hit((FailAlloc *)c) ? NULL : realloc(p, n == 0 ? 1 : n);
}

void FaFree(void *, void * p) {
  free(p);
}

TEST_F(ViewDefs, AFailedAllocationIsReportedOrChangesNothing) {
  /* Static: the catalog keeps the allocator until TearDown closes it. */
  static FailAlloc fa;
  fa = FailAlloc();
  fa.alloc.ctx = &fa;
  fa.alloc.malloc_fn = FaMalloc;
  fa.alloc.calloc_fn = FaCalloc;
  fa.alloc.realloc_fn = FaRealloc;
  fa.alloc.free_fn = FaFree;
  Close();
  catalog_alloc_ = &fa.alloc;
  Open();
  DefineTypes();
  V v = Example();
  Built b(v);
  char * text = NULL;
  size_t len = 0;
  fa.armed = true;
  fa.target = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_viewdef_explain(catalog_, &b.def, &text, &len, NULL, 0));
  const std::string good(text, len);
  gdefcore_text_free(catalog_, text);
  const long total = fa.seen;
  ASSERT_GT(total, 10);
  int refused = 0;
  for (long n = 1; n <= total; n++) {
    fa.seen = 0;
    fa.target = n;
    text = NULL;
    GDEFCORE_Result rc =
        gdefcore_viewdef_explain(catalog_, &b.def, &text, &len, NULL, 0);
    if (rc == GDEFCORE_OK) {
      EXPECT_EQ(good, std::string(text, len)) << n << " of " << total;
      gdefcore_text_free(catalog_, text);
    } else {
      EXPECT_EQ(nullptr, text) << n;
      refused += 1;
    }
  }
  EXPECT_GT(refused, 0);
  fa.armed = false;
}

/* ---- what a module declares --------------------------------------------- */

typedef ModDef::Param Param;

const char kCoauthor[] = "blog.coauthor";

/* The provider's path, given while `*user` says so. */
struct Given {
  int kind = 0; /* 0: a path that holds; 1: nothing; 2: another's name */
  GDEFCORE_Module_Path path;
};

extern "C" GDEFCORE_Result GivePath(GDEFCORE_Catalog *, const char * name,
    size_t len, GDEFCORE_Module_Path_Emit_Fn emit, void * ctx, void * user) {
  Given * g = static_cast<Given *>(user);
  if (g->kind == 1 || std::string(name, len) != "blog.extra") {
    return GDEFCORE_OK;
  }
  GDEFCORE_Module_Path p = g->path;
  if (g->kind == 2) {
    p.name = "other.extra";
    p.name_len = 11;
  }
  return emit(ctx, &p);
}

extern "C" GDEFCORE_Result EachPath(GDEFCORE_Catalog *,
    GDEFCORE_Module_Path_Emit_Fn emit, void * ctx, void * user) {
  return emit(ctx, &static_cast<Given *>(user)->path);
}

class ViewModules : public ViewDefs {
 protected:
  ModDef * Blog() {
    ModDef * m = NewMod("blog");
    m->Relation(kCoauthor,
        {{"post", GDEFCORE_RELATION_ENTITY, "site.post"},
            {"user", GDEFCORE_RELATION_ENTITY, "core.account"},
            {"role", GDEFCORE_RELATION_TEXT, ""}});
    m->Path("coauthors", kPost,
        {ModDef::Across(kCoauthor, "post", "user", {{"role", "author"}})});
    m->Path("writer", kPost, {ModDef::Field_("author")});
    m->Path("replies", kPost,
        {ModDef::Reverse("site.post", "related",
            "(= (path \"author.username\") \"a\")")});
    m->Path("far", kPost,
        {ModDef::Reverse("site.post", "related"),
            ModDef::Reverse("site.post", "related"),
            ModDef::Reverse("site.post", "related"),
            ModDef::Reverse("site.post", "related")});
    m->Filter("viewer-is-author", kPost,
        "(= (path \"author.principal\") principal)");
    m->Filter("by", kPost, "(= (path \"author\") $who)",
        {{"who", GDEFSTOR_FIELD_REFERENCE}});
    return m;
  }

  void On(ModDef * m) {
    ASSERT_EQ(GDEFCORE_OK, Install(m));
    ASSERT_EQ(GDEFCORE_OK, Enable(m->name, {})) << last_error_;
  }

  /* The host again, with no module installed: what an update starts from. */
  void Restart() {
    gdefcore_catalog_bind_host(catalog_, NULL);
    gdefcore_host_destroy(host_);
    host_ = NULL;
    Defs().clear();
    ASSERT_EQ(GDEFCORE_OK, gdefcore_host_open(store_, NULL, &host_));
    gdefcore_catalog_bind_host(catalog_, host_);
  }

  static V Coauthored() {
    V v = Example();
    v.fields.push_back("{blog.coauthors}.username");
    v.Named("blog.viewer-is-author", {});
    return v;
  }
};

/* The steps of each shown path: `key` for a record or the value, `key[]` for
 * a list, and in braces the kind of the node a step stands for. */
static std::string Steps(const GDEFCORE_ViewDef_Resolved * r, size_t field) {
  static const char * const kinds[] = {
      "root", "items", "ref", "reverse", "relation", "creator"};
  std::string out;
  for (size_t i = 0; i < r->fields[field].step_count; i++) {
    const VdShownStep & s = r->fields[field].steps[i];
    out += (i > 0 ? " " : "") + std::string(s.key) + (s.list ? "[]" : "");
    if (s.node != SIZE_MAX) {
      out += std::string("{") + kinds[r->nodes[s.node].kind] + "}";
    }
  }
  return out;
}

TEST_F(ViewModules, EveryStepKindOfAShownPath) {
  ModDef * m = Blog();
  /* Two lists, a list then a single record, a single then a list, and two
   * single records. */
  m->Path("chain", kPost,
      {ModDef::Reverse("site.post", "related"),
          ModDef::Across(kCoauthor, "post", "user")});
  m->Path("wrote", kPost,
      {ModDef::Reverse("site.post", "related"), ModDef::Field_("author")});
  m->Path("also", kPost,
      {ModDef::Field_("author"), ModDef::Reverse("site.post", "author")});
  m->Path("tagged", kPost, {ModDef::Field_("tags")});
  On(m);
  const std::pair<const char *, const char *> cases[] = {
      {"title", "title"},
      {"@id", "@id"},
      {"@created", "@created"},
      {"@published", "@published"},
      {"@creator", "@creator @value"},
      {"@creator.username", "@creator{creator} username"},
      {"author", "author @value"},
      {"author.username", "author{ref} username"},
      {"author.@id", "author{ref} @id"},
      {"who", "who"},
      {"tags", "tags[]{items} @value"},
      {"tags.label", "tags[]{items} label"},
      {"lines.qty", "lines[]{items} qty"},
      {"lines.product", "lines[]{items} product @value"},
      {"lines.product.label", "lines[]{items} product{ref} label"},
      {"<site.post:related>.title",
          "<site.post:related>[]{reverse} title"},
      {"{blog.coauthors}.username",
          "{blog.coauthors}[]{relation} username"},
      {"{blog.writer}.username", "{blog.writer}{ref} username"},
      {"{blog.chain}.username",
          "{blog.chain}[]{reverse} {blog.chain}[]{relation} username"},
      {"{blog.wrote}.username",
          "{blog.wrote}[]{reverse} {blog.wrote}{ref} username"},
      {"{blog.also}.title", "{blog.also}[]{reverse} title"},
      {"{blog.tagged}.label", "{blog.tagged}[]{items} label"},
      {"{blog.writer}.@creator", "{blog.writer}{ref} @creator @value"},
  };
  for (const auto & c : cases) {
    V v;
    v.fields = {c.first};
    GDEFCORE_ViewDef_Resolved * r = Resolve(v);
    ASSERT_NE(nullptr, r) << c.first << ": " << Why(v);
    EXPECT_EQ(c.second, Steps(r, 0)) << c.first;
    gdefcore_viewdef_resolved_destroy(r);
  }
  /* `@value` written is the step implied. */
  V written;
  written.fields = {"tags.@value", "author.username"};
  GDEFCORE_ViewDef_Resolved * r = Resolve(written);
  ASSERT_NE(nullptr, r) << Why(written);
  EXPECT_EQ("tags[]{items} @value", Steps(r, 0));
  gdefcore_viewdef_resolved_destroy(r);
}

TEST_F(ViewModules, TheExampleViewResolvesAndSaysSo) {
  On(Blog());
  V v = Coauthored();
  EXPECT_EQ("", Why(v));
  const std::string text = Explain(v);
  for (const char * line :
      {"relation of 0 \"blog.coauthor\" near post far user where "
       "role \"author\" (core.account) list shown",
          "field \"{blog.coauthors}.username\" label \"\" -> ",
          "filter required named blog.viewer-is-author\n"
          "  (= (path \"author.principal\") principal)\n"}) {
    EXPECT_NE(std::string::npos, text.find(line)) << line << "\n" << text;
  }
  v.lists.push_back({"{blog.coauthors}", 2, {{"username", 0}}, "", 0});
  EXPECT_EQ("", Why(v));
}

TEST_F(ViewModules, ListsNestThroughANamedPathAndAReverseStep) {
  On(Blog());
  V v;
  const std::string three =
      "{blog.coauthors}.<site.post:author>.tags.label";
  v.fields = {three};
  v.lists = {{"{blog.coauthors}", 1, {}, "", 0},
      {"{blog.coauthors}.<site.post:author>", 2, {{"title", 0}}, "", 0},
      {"{blog.coauthors}.<site.post:author>.tags", 3, {}, "", 0}};
  EXPECT_EQ("", Why(v));
  v.lists.clear();
  v.fields = {"{blog.coauthors}.<site.post:author>.<site.post:related>."
              "<site.post:related>.tags.label"};
  EXPECT_NE(std::string::npos, Why(v).find("more lists than one may"));
}

TEST_F(ViewModules, ANamedPathIsAPathWithItsConditionAndItsHopsCount) {
  On(Blog());
  V v;
  v.fields = {"title", "{blog.writer}.username",
      "{blog.replies}.title", "<site.post:related>.title"};
  EXPECT_EQ("", Why(v));
  const std::string text = Explain(v);
  /* The hop's condition keeps its list apart from the plain reverse step. */
  EXPECT_NE(std::string::npos,
      text.find("  on (= (path \"author.username\") \"a\")"))
      << text;
  v.fields = {"{blog.writer}.username", "author.username"};
  EXPECT_NE(std::string::npos, Why(v).find("shown twice"));
  v.fields = {"author.{blog.coauthors}.username"};
  EXPECT_NE(std::string::npos, Why(v).find("starts at `site.post`"));
  v.fields = {"{blog.nothing}.username"};
  EXPECT_NE(std::string::npos, Why(v).find("there is no path"));
  V far;
  far.fields = {"title"};
  far.Filter("(= (path \"{blog.far}.{blog.far}.title\") \"a\")");
  EXPECT_EQ("", Why(far));
  far.Filter("(= (path \"{blog.far}.{blog.far}.author.username\") \"a\")");
  EXPECT_NE(std::string::npos, Why(far).find("more often than a path may"));
}

TEST_F(ViewModules, ANamedFilterTakesExactlyItsParameters) {
  On(Blog());
  V v;
  v.fields = {"title"};
  v.args = {{"u", GDEFCORE_VIEW_SOURCE_PRINCIPAL, ""}};
  v.Named("blog.by", {{"who", "u", ""}});
  EXPECT_EQ("", Why(v));
  EXPECT_NE(std::string::npos,
      Explain(v).find("  bind who reference = $u\n"));
  v.filters.back().optional = 1;
  EXPECT_NE(std::string::npos, Why(v).find("is required"));
  V c;
  c.fields = {"title"};
  c.Named("blog.by", {{"who", "", "0123456789abcdef0123456789abcdef"}});
  const std::string why = Why(c);
  EXPECT_TRUE(why.empty() || why.find("not a value") != std::string::npos)
      << why;
  c.filters.back().bindings = {{"who", "", "not an id"}};
  EXPECT_NE(std::string::npos, Why(c).find("not a value of its kind"));
  c.filters.back().bindings = {};
  EXPECT_NE(std::string::npos, Why(c).find("`who` is not bound"));
  c.filters.back().bindings = {{"why", "", "x"}};
  EXPECT_NE(std::string::npos, Why(c).find("takes no parameter `why`"));
  c.filters.back().bindings = {{"who", "gone", ""}};
  EXPECT_NE(std::string::npos, Why(c).find("not declared"));
  V t = v;
  t.filters.back().optional = 0;
  t.args = {{"u", GDEFCORE_VIEW_SOURCE_URL, ""}};
  t.Filter("(= (path \"title\") $u)");
  EXPECT_NE(std::string::npos, Why(t).find("two kinds"));
  V b;
  b.base = "site.tag";
  b.fields = {"label"};
  b.filters.clear();
  b.Named("blog.viewer-is-author", {});
  EXPECT_NE(std::string::npos, Why(b).find("it filters `site.post`"));
  b.filters.clear();
  b.Named("blog.nothing", {});
  EXPECT_NE(std::string::npos, Why(b).find("there is no filter"));
}

TEST_F(ViewModules, APathCrossesALinkRecordType) {
  static const char * const post[] = {"site.post"};
  static const size_t post_len[] = {9};
  static const char * const account[] = {"core.account"};
  static const size_t account_len[] = {12};
  Define("site.membership",
      {Ref("post", post, post_len, 1), Ref("user", account, account_len, 1),
          gfx::Field("role")});
  ModDef * m = NewMod("club");
  m->Path("members", kPost,
      {ModDef::Reverse("site.membership", "post",
           "(= (path \"role\") \"m\")"),
          ModDef::Field_("user")});
  On(m);
  V v;
  v.fields = {"{club.members}.username"};
  EXPECT_EQ("", Why(v));
  EXPECT_NE(std::string::npos, Explain(v).find("reverse of 0 site.membership"));
  v.lists = {{"{club.members}", 4, {{"username", 0}}, "", 0}};
  EXPECT_EQ("", Why(v));
}

TEST_F(ViewModules, ABadDeclarationRefusesTheEnable) {
  const struct {
    const char * name;
    std::function<void(ModDef *)> add;
    const char * says;
  } rows[] = {
      {"a",
          [](ModDef * m) {
            m->Path("p", kPost, {ModDef::Field_("nope")});
          },
          "there is no field `nope`"},
      {"b",
          [](ModDef * m) {
            m->Path("p", kPost, {ModDef::Field_("title")});
          },
          "names no record"},
      {"c",
          [](ModDef * m) {
            m->Path("p", kPost,
                {ModDef::Field_("author",
                    "(= (path \"{c.p}\") \"x\")")});
          },
          "uses no named path"},
      {"d",
          [](ModDef * m) {
            m->Path("p", kPost,
                {ModDef::Field_("author", "(= (path \"username\") $x)")});
          },
          "takes no argument"},
      {"e",
          [](ModDef * m) {
            m->Path("p", kPost,
                {ModDef::Across("other.rel", "post", "user")});
          },
          "no relation of its module"},
      {"f",
          [](ModDef * m) {
            m->Relation("f.r",
                {{"post", GDEFCORE_RELATION_ENTITY, "site.post"},
                    {"user", GDEFCORE_RELATION_TEXT, ""}});
            m->Path("p", kPost, {ModDef::Across("f.r", "post", "user")});
          },
          "two entity columns"},
      {"g",
          [](ModDef * m) {
            m->Relation("g.r",
                {{"post", GDEFCORE_RELATION_ENTITY, "site.post"},
                    {"user", GDEFCORE_RELATION_ENTITY, "core.account"}});
            m->Path("p", kPost,
                {ModDef::Across("g.r", "post", "user", {{"role", "x"}})});
          },
          "no other column `role`"},
      {"h",
          [](ModDef * m) {
            m->Path("p", "core.relation_row", {ModDef::Field_("x")});
          },
          "core.relation_row"},
      {"i",
          [](ModDef * m) {
            m->Filter("p", kPost, "(= (path \"title\") \"x\")",
                {{"v", GDEFSTOR_FIELD_TEXT}});
          },
          "`v` is used by nothing"},
      {"j",
          [](ModDef * m) {
            m->Filter("p", kPost, "(= (path \"score\") $v)",
                {{"v", GDEFSTOR_FIELD_TEXT}});
          },
          "its parameter is not"},
      {"k",
          [](ModDef * m) {
            m->Filter("p", kPost, "(= (path \"title\") $v)");
          },
          "not one of its parameters"},
  };
  for (const auto & row : rows) {
    Restart();
    ModDef * m = NewMod(row.name);
    row.add(m);
    ASSERT_EQ(GDEFCORE_OK, Install(m)) << row.name;
    EXPECT_NE(GDEFCORE_OK, Enable(row.name, {})) << row.name;
    EXPECT_NE(std::string::npos, last_error_.find(row.says))
        << row.name << ": " << last_error_;
  }
}

TEST_F(ViewModules, AMalformedDeclarationRefusesTheInstall) {
  ModDef * m = NewMod("z");
  m->Path("p", kPost, {ModDef::Field_("author")});
  m->paths.back().name = "other.p";
  m->paths.back().name_len = 7;
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  EXPECT_NE(GDEFCORE_OK, Enable("z", {}));
}

TEST_F(ViewModules, AnOwnTypeNotYetDefinedIsCheckedWhenResolved) {
  ModDef * m = NewMod("shop");
  m->Path("lines", kPost, {ModDef::Reverse("shop.line", "post")});
  On(m);
  V v;
  v.fields = {"{shop.lines}.@id"};
  EXPECT_NE(std::string::npos, Why(v).find("there is no type `shop.line`"));
  static const char * const post[] = {"site.post"};
  static const size_t post_len[] = {9};
  Define("shop.line", {Ref("post", post, post_len, 1)});
  EXPECT_EQ("", Why(v));
}

TEST_F(ViewModules, AProvidersPathIsCheckedEveryTime) {
  static Given given;
  given = Given();
  ModDef * m = NewMod("blog");
  given.path = m->MakePath("blog.extra", kPost, {ModDef::Field_("author")});
  m->Provider(GivePath, EachPath, &given);
  On(m);
  V v;
  v.fields = {"{blog.extra}.username"};
  EXPECT_EQ("", Why(v));
  given.kind = 1;
  EXPECT_NE(std::string::npos, Why(v).find("there is no path `{blog.extra}`"));
  given.kind = 2;
  EXPECT_NE(std::string::npos, Why(v).find("is refused"));
  given.kind = 0;
  given.path = m->MakePath("blog.extra", kPost, {ModDef::Field_("gone")});
  EXPECT_NE(std::string::npos, Why(v).find("there is no field `gone`"));
}

TEST_F(ViewModules, ADisabledOrUpdatedModuleTakesItsPathsAway) {
  On(Blog());
  V v = Coauthored();
  EXPECT_EQ("", Why(v));
  ASSERT_EQ(GDEFCORE_OK, Disable("blog"));
  EXPECT_NE(std::string::npos,
      Why(v).find("there is no path `{blog.coauthors}`"));
  V f = Example();
  f.Named("blog.viewer-is-author", {});
  EXPECT_NE(std::string::npos, Why(f).find("there is no filter"));
  Restart();
  ModDef * m = Blog();
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Enable("blog", {})) << last_error_;
  EXPECT_EQ("", Why(v));
  Restart();
  m = NewMod("blog");
  m->Path("writer", kPost, {ModDef::Field_("author")});
  ASSERT_EQ(GDEFCORE_OK, Install(m)) << "the update applies";
  EXPECT_NE(std::string::npos,
      Why(v).find("there is no path `{blog.coauthors}`"));
}

TEST_F(ViewModules, AStructOfAnotherSizeIsRefused) {
  V v = Example();
  v.lists = {{"tags", 5, {{"label", 0}}, "", 0}};
  v.Named("billing.none", {{"p", "q", ""}});
  v.actions = {"update"};
  v.rules = {{"title", 1, 0}};
  auto probe = [&](const std::function<size_t &(Built &)> & at) {
    return [this, v, at](size_t size) {
      V w = v;
      w.filters.pop_back();
      Built b(w);
      at(b) = size;
      char why[400];
      return gdefcore_viewdef_validate(catalog_, &b.def, why, sizeof why) ==
             GDEFCORE_OK;
    };
  };
  /* A module with one of everything, one struct of which is another size:
   * the install or the enable refuses it. */
  auto module_probe = [&](std::function<void(ModDef *, size_t)> set) {
    return [this, set](size_t size) {
      Restart();
      ModDef * m = NewMod("blog");
      m->Relation(kCoauthor,
          {{"post", GDEFCORE_RELATION_ENTITY, "site.post"},
              {"user", GDEFCORE_RELATION_ENTITY, "core.account"},
              {"role", GDEFCORE_RELATION_TEXT, ""}});
      m->Path("coauthors", kPost,
          {ModDef::Across(kCoauthor, "post", "user", {{"role", "author"}})});
      m->Filter("by", kPost, "(= (path \"author\") $who)",
          {{"who", GDEFSTOR_FIELD_REFERENCE}});
      set(m, size);
      return Install(m) == GDEFCORE_OK && Enable("blog", {}) == GDEFCORE_OK;
    };
  };
  const std::map<std::string, size_structs::Probe> probes = {
      {"GDEFCORE_ViewDef",
          probe([](Built & b) -> size_t & { return b.def.size; })},
      {"GDEFCORE_ViewDef_Field",
          probe([](Built & b) -> size_t & { return b.fields[0].size; })},
      {"GDEFCORE_ViewDef_List",
          probe([](Built & b) -> size_t & { return b.lists[0].size; })},
      {"GDEFCORE_ViewDef_Sort",
          probe([](Built & b) -> size_t & { return b.sorts[0].size; })},
      {"GDEFCORE_ViewDef_SortKey", probe([](Built & b) -> size_t & {
         return b.sort_keys.front()[0].size;
       })},
      {"GDEFCORE_ViewDef_Filter",
          probe([](Built & b) -> size_t & { return b.filters[0].size; })},
      {"GDEFCORE_ViewDef_Arg",
          probe([](Built & b) -> size_t & { return b.args[0].size; })},
      {"GDEFCORE_ViewDef_PathRule",
          probe([](Built & b) -> size_t & { return b.rules[0].size; })},
      {"GDEFCORE_ViewDef_Action",
          probe([](Built & b) -> size_t & { return b.actions[0].size; })},
      {"GDEFCORE_ViewDef_Binding", [&](size_t size) {
         /* The size is read before the filter it names is looked for. */
         V w = v;
         Built b(w);
         b.bindings.back()[0].size = size;
         char why[400] = "";
         (void)gdefcore_viewdef_validate(catalog_, &b.def, why, sizeof why);
         return std::string(why).find("whole struct") == std::string::npos;
       }},
      {"GDEFCORE_Module_Path", module_probe([](ModDef * m, size_t size) {
         m->paths[0].size = size;
       })},
      {"GDEFCORE_Module_Hop", module_probe([](ModDef * m, size_t size) {
         m->path_hops.front()[0].size = size;
       })},
      {"GDEFCORE_Module_Hop_Value", module_probe([](ModDef * m, size_t size) {
         m->hop_values.front()[0].size = size;
       })},
      {"GDEFCORE_Module_Filter", module_probe([](ModDef * m, size_t size) {
         m->filters[0].size = size;
       })},
      {"GDEFCORE_Module_Filter_Param",
          module_probe([](ModDef * m, size_t size) {
            m->filter_params.back()[0].size = size;
          })},
      {"GDEFCORE_Module_Path_Provider",
          [&](size_t size) {
            Restart();
            ModDef * m = NewMod("blog");
            m->Provider(GivePath, EachPath, NULL);
            m->path_providers.back().size = size;
            return Install(m) == GDEFCORE_OK &&
                   Enable("blog", {}) == GDEFCORE_OK;
          }},
  };
  size_structs::Run("tests/test_viewdef.cpp", probes);
}

TEST_F(ViewModules, AnOptionalFilterThroughAPrincipalsPathIsRefused) {
  ModDef * m = NewMod("blog");
  m->Path("mine", kPost,
      {ModDef::Field_("author", "(= (path \"principal\") principal)")});
  On(m);
  V v;
  v.fields = {"title"};
  v.args = {{"q", GDEFCORE_VIEW_SOURCE_URL, ""}};
  v.Filter("(= (path \"{blog.mine}.username\") $q)");
  EXPECT_EQ("", Why(v));
  v.filters.back().optional = 1;
  EXPECT_NE(std::string::npos, Why(v).find("is required"));
}

TEST_F(ViewModules, AMissingOwnTypeDefersOnlyItsOwnRefusal) {
  const char * const conditions[] = {
      "(and (= (path \"<shop.line:post>.@id\") \"x\") "
      "(= (path \"nope\") \"x\"))",
      "(and (= (path \"nope\") \"x\") "
      "(= (path \"<shop.line:post>.@id\") \"x\"))"};
  for (const char * c : conditions) {
    Restart();
    ModDef * m = NewMod("shop");
    m->Filter("f", kPost, c);
    ASSERT_EQ(GDEFCORE_OK, Install(m));
    EXPECT_NE(GDEFCORE_OK, Enable("shop", {})) << c;
    EXPECT_NE(std::string::npos, last_error_.find("there is no field `nope`"))
        << last_error_;
  }
  Restart();
  ModDef * m = NewMod("shop");
  m->Filter("f", kPost, "(= (path \"<shop.line:post>.@id\") \"x\")");
  On(m);
}

TEST_F(ViewModules, EveryPathAProviderGivesCanBeListed) {
  static Given given;
  given = Given();
  ModDef * m = NewMod("blog");
  given.path = m->MakePath("blog.extra", kPost, {ModDef::Field_("author")});
  m->Provider(GivePath, EachPath, &given);
  On(m);
  std::vector<std::string> names;
  auto take = [](void * ctx, const GDEFCORE_Module_Path * p) {
    static_cast<std::vector<std::string> *>(ctx)->emplace_back(
        p->name, p->name_len);
    return GDEFCORE_OK;
  };
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_module_paths_each(catalog_, NULL, take, &names));
  EXPECT_EQ(std::vector<std::string>{"blog.extra"}, names);
  /* One named in another module's namespace is left out. */
  given.path.name = "other.extra";
  given.path.name_len = 11;
  names.clear();
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_module_paths_each(catalog_, NULL, take, &names));
  EXPECT_TRUE(names.empty());
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_module_paths_each(catalog_, NULL, NULL, NULL));
}

/* ---- stored definitions ------------------------------------------------- */

const char kViewDef[] = "core.viewdef";

const char kTemplates[] = "core.template";
const char kTemplateAndView[] = "core.template\ncore.viewdef";

class StoredViews : public ViewModules {
 protected:
  /* A view that names no template draws with `view-table`, which has to be
   * there for it to be saved. */
  void SetUp() override {
    ViewModules::SetUp();
    if (!HasFatalFailure()) {
      vdfx::StoreViewTemplates(catalog_);
    }
  }

  GDEFCORE_Changeset * Changeset() {
    GDEFCORE_Changeset * cs = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    return cs;
  }

  static std::string Refusal(const GDEFCORE_Changeset * cs) {
    size_t n = 0;
    const char * text = gdefcore_changeset_refusal(cs, &n);
    return text == NULL ? std::string() : std::string(text, n);
  }

  /* Apply, then destroy: "" when it applied, else the refusal (or "refused"
   * when it gave none). */
  static std::string Apply(GDEFCORE_Changeset * cs,
      const std::string & confirmation = kViewDef) {
    std::string out;
    if (gdefcore_changeset_apply(cs, confirmation.data(),
            confirmation.size()) != GDEFCORE_OK) {
      out = Refusal(cs);
      if (out.empty()) {
        out = "refused";
      }
    }
    gdefcore_changeset_destroy(cs);
    return out;
  }

  /* "" when @p v was staged and applied. */
  std::string Store(const V & v, GDEFCORE_Request * req = NULL) {
    Built built(v);
    GDEFCORE_Changeset * cs = Changeset();
    if (req != NULL) {
      gdefcore_changeset_set_request(cs, req);
    }
    if (gdefcore_viewdef_stage(cs, &built.def) != GDEFCORE_OK) {
      std::string why = Refusal(cs);
      gdefcore_changeset_destroy(cs);
      return why.empty() ? "refused" : why;
    }
    return Apply(cs);
  }

  std::string ExplainStored(const std::string & name) {
    GDEFCORE_ViewDef_Resolved * resolved = NULL;
    char why[1024] = "";
    char * text = NULL;
    size_t len = 0;
    if (gdefcore_viewdef_resolve(catalog_, name.data(), name.size(),
            &resolved, why, sizeof why) != GDEFCORE_OK) {
      return std::string("refused: ") + why;
    }
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_viewdef_explain_of(resolved, &text, &len));
    std::string out(text == NULL ? "" : text, len);
    gdefcore_text_free(catalog_, text);
    gdefcore_viewdef_resolved_destroy(resolved);
    return out;
  }

  std::vector<std::string> Names() {
    char ** names = NULL;
    size_t count = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_viewdef_names(catalog_, &names, &count));
    std::vector<std::string> out(names, names + count);
    gdefcore_viewdef_names_free(catalog_, names, count);
    return out;
  }

  std::string IdOf(const std::string & name) {
    char ** ids = NULL;
    size_t count = 0;
    std::string out;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_ids(catalog_, kViewDef, 12, &ids, &count));
    for (size_t i = 0; i < count; i++) {
      char ** texts = NULL;
      size_t * lens = NULL;
      size_t n = 0;
      if (gdefcore_entity_values(catalog_, NULL, GDEFCORE_VIEW_CURRENT, ids[i],
              strlen(ids[i]), "en", 2, "name", 4, &texts, &lens,
              &n) == GDEFCORE_OK &&
          n == 1 && name == std::string(texts[0], lens[0])) {
        out = ids[i];
      }
      gdefcore_values_free(catalog_, texts, lens, n);
    }
    gdefcore_ids_free(catalog_, ids, count);
    return out;
  }

  /* The stored view @p name with one root value rewritten by a plain save of
   * the entity, not by the view's own call; published or as a draft. */
  std::string Rewrite(const std::string & name, const char * field,
      const std::string & value, bool draft = false) {
    const std::string id = IdOf(name);
    GDEFCORE_Changeset * cs = Changeset();
    GDEFCORE_Tree * tree = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_tree(catalog_, NULL, GDEFCORE_VIEW_CURRENT, id.data(),
            id.size(), "en", 2, &tree));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_tree_set(tree, 0, field, strlen(field), value.data(),
            value.size()));
    EXPECT_EQ(GDEFCORE_OK,
        draft ? gdefcore_tree_save_draft(cs, id.data(), id.size(), "en", 2,
                    tree)
              : gdefcore_tree_save(cs, id.data(), id.size(), "en", 2, tree));
    gdefcore_tree_free(tree);
    return Apply(cs);
  }

  static V Named_(const std::string & name, const V & from = Example()) {
    V v = from;
    v.name = name;
    return v;
  }

  static std::string Missing(const std::string & view,
      const std::string & tmpl) {
    return "View `" + view + "`: it needs the template `" + tmpl +
        "`, which would not be there.";
  }

  static std::string WrongKind(const std::string & view,
      const std::string & tmpl,
      const std::string & kind = "core.viewresult") {
    return "View `" + view + "`: it needs the template `" + tmpl +
        "`, which would not be of kind " + kind + ".";
  }

  /* The template @p id saved as @p name of @p kind, published or as a draft:
   * "" when it applied. */
  std::string Save(const std::string & id, const std::string & name,
      const std::string & kind = "core.viewresult", bool draft = false,
      const std::string & body = "x") {
    GDEFCORE_Changeset * cs = Changeset();
    vdfx::StageTemplate(cs, id, name, body, kind, draft);
    return Apply(cs, kTemplates);
  }

  std::string Clear(const std::string & id, const char * type = kTemplates) {
    GDEFCORE_Changeset * cs = Changeset();
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_clear(cs, id.data(), id.size()));
    return Apply(cs, type);
  }

  std::string Op(const std::string & id, int publish,
      const char * type = kTemplates) {
    GDEFCORE_Changeset * cs = Changeset();
    EXPECT_EQ(GDEFCORE_OK,
        (publish ? gdefcore_entity_publish : gdefcore_entity_unpublish)(cs,
            id.data(), id.size()));
    return Apply(cs, type);
  }

  std::string Revert(const std::string & id, const char * type = kTemplates,
      uint64_t seq = 0) {
    GDEFCORE_Changeset * cs = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        seq == 0
            ? gdefcore_changeset_revert(catalog_, id.data(), id.size(), NULL,
                  0, &cs)
            : gdefcore_changeset_revert_to(catalog_, id.data(), id.size(),
                  seq, NULL, 0, &cs));
    return cs == NULL ? "no changeset" : Apply(cs, type);
  }
};

TEST_F(StoredViews, AStoredViewReadsBackAsItWasAccepted) {
  On(Blog());
  V v = Coauthored();
  v.fields.push_back("<site.post>.title");
  v.lists.push_back({"<site.post>", 3, {{"title", 1}},
      "(= (path \"title\") \"a\")", 1});
  v.Filter("(= (path \"score\") \"5\")", 1);
  v.permission = "";
  v.template_name = "blog.calendar";
  vdfx::NewTemplate(catalog_, v.template_name);
  v.actions = {"update", "delete"};
  const std::string explained = Explain(v);
  ASSERT_EQ("", Why(v));
  EXPECT_EQ("", Store(v));
  EXPECT_EQ(explained, ExplainStored(v.name));
  EXPECT_EQ(std::vector<std::string>{v.name}, Names());
  GDEFCORE_ViewDef * got = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_viewdef_get(catalog_, v.name.data(), v.name.size(), &got));
  EXPECT_EQ(explained, [&] {
    char * text = NULL;
    size_t len = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_viewdef_explain(catalog_, got, &text, &len, NULL, 0));
    std::string out(text == NULL ? "" : text, len);
    gdefcore_text_free(catalog_, text);
    return out;
  }());
  EXPECT_EQ("blog.calendar",
      std::string(got->template_name, got->template_name_len));
  ASSERT_EQ(2u, got->action_count);
  EXPECT_EQ("delete",
      std::string(got->actions[1].name, got->actions[1].name_len));
  /* A reverse step is saved in full. */
  EXPECT_NE(std::string::npos,
      std::string(got->fields[got->field_count - 1].path).find(':'));
  gdefcore_viewdef_def_free(got);
  EXPECT_NE(GDEFCORE_OK,
      gdefcore_viewdef_get(catalog_, "none", 4, &got));
  /* Staging the name again replaces it. */
  V again = v;
  again.page = 7;
  EXPECT_EQ("", Store(again));
  EXPECT_EQ(Explain(again), ExplainStored(v.name));
  EXPECT_EQ(1u, Names().size());
}

TEST_F(StoredViews, MoreShownPathsThanOneSaveHoldsUnderAGroupAreKept) {
  V v;
  v.base = "site.wide";
  v.fields.clear();
  for (int i = 0; i < GDEFCORE_VIEWDEF_MAX_LISTS; i++) {
    v.fields.push_back("m" + std::to_string(i));
  }
  v.fields.push_back("@id");
  v.filters.clear();
  ASSERT_EQ("", Why(v));
  EXPECT_EQ("", Store(v));
  EXPECT_EQ(Explain(v), ExplainStored(v.name));
}

TEST_F(StoredViews, ARefusedDefinitionStoresNothingAndSaysWhy) {
  V v = Named_("broken");
  v.fields = {"nothing"};
  const std::string why = Store(v);
  EXPECT_NE(std::string::npos, why.find("View `broken`: ")) << why;
  EXPECT_NE(std::string::npos, why.find("there is no field `nothing`")) << why;
  EXPECT_TRUE(Names().empty());
}

TEST_F(StoredViews, ASaveNeedsTheTypedConfirmationOfAConfigurationChange) {
  const V v = Named_("plain");
  Built built(v);
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &built.def));
  EXPECT_NE(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
  EXPECT_TRUE(Names().empty());
  EXPECT_EQ("", Apply(cs));
  EXPECT_EQ(std::vector<std::string>{v.name}, Names());
}

TEST_F(StoredViews, OnlyARequestThatMayEditViewsWritesOne) {
  ASSERT_EQ(GDEFCORE_OK, gdefcore_view_declare_edit(catalog_));
  Role("viewmaker");
  Grant("viewmaker", "Edit views");
  V v = Named_("bad");
  v.fields = {"nothing"};
  EXPECT_EQ("That edit is not allowed.", Store(v, Req(Principal())))
      << "nothing is said about what was sent";
  EXPECT_EQ("", Store(Named_("ok"), Req(Principal("viewmaker"))));
  /* A plain save of the entity is asked at the apply. */
  GDEFCORE_Changeset * cs = Changeset();
  gdefcore_changeset_set_request(cs, Req(Principal()));
  const std::string id = IdOf("ok");
  GDEFCORE_Tree * tree = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_tree(catalog_, NULL, GDEFCORE_VIEW_CURRENT, id.data(),
          id.size(), "en", 2, &tree));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_set(tree, 0, "page_size", 9, "9", 1));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_tree_save(cs, id.data(), id.size(), "en", 2, tree));
  gdefcore_tree_free(tree);
  EXPECT_EQ("That edit is not allowed.", Apply(cs));
}

/* ---- access checks off --------------------------------------------------- */

const char kNotUnchecked[] =
    "View `open`: access checks off take the permission "
    "core.view.unchecked.";

class UncheckedViews : public StoredViews {
 protected:
  std::string editor_, opener_;

  void SetUp() override {
    StoredViews::SetUp();
    ASSERT_EQ(GDEFCORE_OK, gdefcore_view_declare_edit(catalog_));
    Role("editor");
    Grant("editor", "Edit views");
    Role("opener");
    Grant("opener", "Edit views");
    Grant("opener", "Turn off access checks in views");
    editor_ = Principal("editor");
    opener_ = Principal("opener");
  }

  V Open(bool unchecked = true) {
    V v = Named_("open");
    v.unchecked = unchecked;
    return v;
  }

  static std::string Line(const std::string & name,
      const std::string & what = "the whole view") {
    return std::string(kViewDef) + "\nView `" + name +
           "`: access checks are off for " + what + ".";
  }

  /* Stage @p v as @p who and apply it with @p confirm. */
  std::string Put(const V & v, const std::string & who,
      const std::string & confirm) {
    Built built(v);
    GDEFCORE_Changeset * cs = Changeset();
    gdefcore_changeset_set_request(cs, Req(who));
    if (gdefcore_viewdef_stage(cs, &built.def) != GDEFCORE_OK) {
      std::string why = Refusal(cs);
      gdefcore_changeset_destroy(cs);
      return why;
    }
    return Apply(cs, confirm);
  }

  std::string Publish(const std::string & who, const std::string & confirm) {
    const std::string id = IdOf("open");
    GDEFCORE_Changeset * cs = Changeset();
    gdefcore_changeset_set_request(cs, Req(who));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_publish(cs, id.data(), id.size()));
    return Apply(cs, confirm);
  }

  /* Staged on the stored view `open`, its values with checks off. */
  void Stored(GDEFCORE_Changeset * cs, int draft) {
    const std::string id = IdOf("open");
    GDEFCORE_Tree * tree = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_tree(catalog_, NULL, GDEFCORE_VIEW_CURRENT, id.data(),
            id.size(), "en", 2, &tree));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_tree_set(tree, 0, "unchecked", 9, "1", 1));
    ASSERT_EQ(GDEFCORE_OK,
        (draft ? gdefcore_tree_save_draft : gdefcore_tree_save)(cs, id.data(),
            id.size(), "en", 2, tree));
    gdefcore_tree_free(tree);
  }
};

TEST_F(UncheckedViews, WritingOneTakesItsOwnPermission) {
  EXPECT_EQ(kNotUnchecked, Put(Open(), editor_, Line("open")));
  EXPECT_TRUE(Names().empty());
  EXPECT_EQ("", Put(Open(false), editor_, kViewDef));
  EXPECT_EQ(kNotUnchecked, Put(Open(), editor_, Line("open")));
  EXPECT_EQ("", Put(Open(), opener_, Line("open")));
  /* One already unchecked is not saved again without it either. */
  V again = Open();
  again.page = 3;
  EXPECT_EQ(kNotUnchecked, Put(again, editor_, Line("open")));
  /* Turning checks on again asks only to edit views. */
  EXPECT_EQ("", Put(Open(false), editor_, kViewDef));
}

TEST_F(UncheckedViews, TheConfirmationNamesWhatIsUnchecked) {
  V v = Open();
  EXPECT_EQ("refused", Put(v, opener_, kViewDef));
  EXPECT_TRUE(Names().empty());
  v.unchecked = false;
  v.Unchecked("author");
  EXPECT_EQ("", Put(v, opener_, Line("open", "`author`")));
  /* A personal field is said to be one. */
  V secret = Open();
  secret.name = "secrets";
  secret.fields = {"secret"};
  secret.lists.clear();
  secret.sorts.clear();
  secret.args.clear();
  secret.filters.clear();
  EXPECT_EQ("", Put(secret, opener_,
                    Line("secrets") + " Personal values it reads: `secret`."));
}

TEST_F(UncheckedViews, APlainSaveIsAskedAndConfirmedToo) {
  ASSERT_EQ("", Put(Open(false), opener_, kViewDef));
  for (const std::string & who : {editor_, opener_}) {
    GDEFCORE_Changeset * cs = Changeset();
    gdefcore_changeset_set_request(cs, Req(who));
    Stored(cs, 0);
    EXPECT_EQ(who == editor_ ? kNotUnchecked : "",
        Apply(cs, Line("open")));
  }
}

TEST_F(UncheckedViews, PublishRevertAndScheduleAreAskedAsASaveIs) {
  ASSERT_EQ("", Put(Open(false), opener_, kViewDef));
  const std::string id = IdOf("open");
  /* A draft with checks off. */
  GDEFCORE_Changeset * cs = Changeset();
  gdefcore_changeset_set_request(cs, Req(opener_));
  Stored(cs, 1);
  ASSERT_EQ("", Apply(cs, Line("open")));
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_entity_schedule_publish(catalog_, editor_.data(),
          editor_.size(), id.data(), id.size(), 1000));
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_entity_schedule_publish(catalog_, opener_.data(),
          opener_.size(), id.data(), id.size(), 1000));
  EXPECT_EQ(kNotUnchecked, Publish(editor_, Line("open")));
  EXPECT_EQ("refused", Publish(opener_, kViewDef));
  EXPECT_EQ("", Publish(opener_, Line("open")));
  /* Back to checks, then a revert to the revision without them. */
  ASSERT_EQ("", Put(Open(false), opener_, kViewDef));
  uint64_t seq = 0;
  for (uint64_t s = 1; s < 8 && seq == 0; s++) {
    GDEFCORE_Changeset * back = NULL;
    if (gdefcore_changeset_revert_to(catalog_, id.data(), id.size(), s,
            NULL, 0, &back) != GDEFCORE_OK) {
      continue;
    }
    gdefcore_changeset_set_request(back, Req(editor_));
    if (Apply(back, Line("open")) == kNotUnchecked) {
      seq = s;
    }
  }
  ASSERT_NE(0u, seq);
  GDEFCORE_Changeset * back = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_revert_to(catalog_, id.data(), id.size(), seq, NULL,
          0, &back));
  gdefcore_changeset_set_request(back, Req(opener_));
  EXPECT_EQ("", Apply(back, Line("open")));
}

TEST_F(StoredViews, TheAdminSeedHoldsThePermissionForChecksOff) {
  ASSERT_EQ(GDEFCORE_OK, gdefcore_admin_seed(catalog_));
  const std::string admin = Principal("admin");
  EXPECT_NE(0, gdefcore_access_permits(catalog_, Req(admin),
                   GDEFCORE_VIEW_UNCHECKED, strlen(GDEFCORE_VIEW_UNCHECKED)));
}

class Changeset : public UncheckedViews {};

TEST_F(Changeset, TheConfirmationIsWhatApplyAsks) {
  auto text_of = [&](const GDEFCORE_Changeset * cs) {
    char * text = NULL;
    size_t len = 99;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_changeset_confirmation(cs, &text, &len));
    std::string out(text == NULL ? "" : text, len);
    EXPECT_TRUE(text != NULL && strlen(text) == len);
    gdefcore_text_free(catalog_, text);
    return out;
  };
  const V open = Open();
  Built built(open);
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  EXPECT_EQ("", text_of(cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &built.def));
  GDEFCORE_Field field = Typed("title", GDEFSTOR_FIELD_TEXT);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_define(cs, "site.note", 9,
      GDEFCORE_TYPE_CONTENT, &field, 1));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_add_confirm_line(cs, "One more thing.", 15));
  const std::string want = "core.viewdef\nsite.note\nOne more thing.\n"
      "View `open`: access checks are off for the whole view.";
  const std::string got = text_of(cs);
  EXPECT_EQ(want, got);
  char * none = NULL;
  size_t n = 0;
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_changeset_confirmation(NULL, &none, &n));
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_changeset_confirmation(cs, NULL, &n));
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_changeset_confirmation(cs, &none, NULL));
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_changeset_apply(cs, "core.viewdef\nsite.note", 22));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_apply(cs, got.data(), got.size()));
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_changeset_confirmation(cs, &none, &n));
  gdefcore_changeset_destroy(cs);
}

/* Unpublishing takes a view down whatever its draft says: the draft goes into
 * the history, and what is current stays as it was. */
TEST_F(UncheckedViews, UnpublishingIsNeverRefusedForTheDraft) {
  ASSERT_EQ("", Put(Open(false), opener_, kViewDef));
  const std::string id = IdOf("open");
  GDEFCORE_Changeset * cs = Changeset();
  gdefcore_changeset_set_request(cs, Req(opener_));
  Stored(cs, 1);
  ASSERT_EQ("", Apply(cs, Line("open")));
  cs = Changeset();
  gdefcore_changeset_set_request(cs, Req(editor_));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_unpublish(cs, id.data(), id.size()));
  ASSERT_EQ("", Apply(cs, kViewDef));
  /* What is stored, and runnable, still has its checks. */
  GDEFCORE_ViewDef * got = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_get(catalog_, "open", 4, &got));
  EXPECT_EQ(0, got->unchecked);
  gdefcore_viewdef_def_free(got);
  EXPECT_EQ("", Publish(editor_, kViewDef));
  /* The revision the draft became still asks. */
  uint64_t asked = 0;
  for (uint64_t s = 1; s < 8 && asked == 0; s++) {
    GDEFCORE_Changeset * back = NULL;
    if (gdefcore_changeset_revert_to(catalog_, id.data(), id.size(), s,
            NULL, 0, &back) != GDEFCORE_OK) {
      continue;
    }
    gdefcore_changeset_set_request(back, Req(editor_));
    if (Apply(back, Line("open")) == kNotUnchecked) {
      asked = s;
    }
  }
  EXPECT_NE(0u, asked);
}

/* ---- too large alone ------------------------------------------------------ */

/* Views at the edge of the predicate nodes one query holds: in the filters,
 * comparisons of a field across a reference, and in the trims of lists ones of
 * each list's own value. */
class LargeViews : public StoredViews {
 protected:
  static constexpr int kEachHeavy = 36; /* pairs in one condition */
  static constexpr int kEachLight = 36;
  static constexpr int kHeavy = GDEFCORE_VIEWDEF_MAX_FILTERS * kEachHeavy;
  static constexpr int kLight = GDEFCORE_VIEWDEF_MAX_LISTS * kEachLight;

  std::string extra_; /* one more shown path */
  std::vector<std::string> names_;
  std::vector<GDEFCORE_Field> fields_;

  void SetUp() override {
    StoredViews::SetUp();
    static const char * const targets[] = {"site.tag"};
    static const size_t lens[] = {8};
    for (int i = 0; i < GDEFCORE_VIEWDEF_MAX_LISTS; i++) {
      names_.push_back("m" + std::to_string(i));
    }
    for (const std::string & n : names_) {
      fields_.push_back(Typed(n.c_str(), GDEFSTOR_FIELD_TEXT, 1));
    }
    fields_.push_back(Ref("to", targets, lens, 1));
    Define("site.big", fields_);
  }

  /* Pairs of comparisons, each with its own constant: equal ones are
   * lowered once. */
  static std::string Any(const std::string & path, int clauses) {
    std::string text = "(or";
    for (int k = 0; k < clauses; k++) {
      const std::string left = "(!= (path \"" + path + "\") \"";
      text += " (and " + left + std::to_string(2 * k) + "\") " + left +
          std::to_string(2 * k + 1) + "\"))";
    }
    return text + ")";
  }

  /* @p heavy comparisons over 16 filters and @p light over the trims of 32
   * lists. */
  V Wide(int heavy, int light) {
    V v;
    v.name = "wide";
    v.base = "site.big";
    v.filters.clear();
    for (int i = 0; i < GDEFCORE_VIEWDEF_MAX_LISTS; i++) {
      const std::string m = "m" + std::to_string(i);
      v.fields.push_back(m);
      const int mine = std::min(light, kEachLight);
      light -= mine;
      if (mine > 0) {
        v.lists.push_back({m, 0, {}, Any("@value", mine), 0});
      }
    }
    for (int i = 0; i < GDEFCORE_VIEWDEF_MAX_FILTERS && heavy > 0; i++) {
      const int mine = std::min(heavy, kEachHeavy);
      heavy -= mine;
      v.Filter(Any("to.label", mine));
    }
    if (!extra_.empty()) {
      v.fields.push_back(extra_);
    }
    return v;
  }

  /* The most of @p at most that @p fits takes, at least 0. */
  template <typename F>
  static int Largest(int at_most, const F & fits) {
    int low = 0, high = at_most;
    while (low < high) {
      const int mid = (low + high + 1) / 2;
      if (fits(mid)) {
        low = mid;
      } else {
        high = mid - 1;
      }
    }
    return low;
  }

  /* The view at the edge: as many filter comparisons as are saved, then as
   * many trim comparisons. */
  V Edge() {
    const int heavy = Largest(kHeavy,
        [&](int n) { return Store(Wide(n, 0)).empty(); });
    const int light = Largest(kLight,
        [&](int n) { return Store(Wide(heavy, n)).empty(); });
    EXPECT_GT(heavy, 0);
    EXPECT_LT(light, kLight);
    return Wide(heavy, light);
  }
};

TEST_F(LargeViews, AViewOverOneQueryAloneIsNotSaved) {
  EXPECT_EQ("", Store(Wide(1, 32)));
  EXPECT_EQ("View `wide`: it needs more than one query holds.",
      Store(Wide(kHeavy, kLight)));
  EXPECT_EQ(Explain(Wide(1, 32)), ExplainStored("wide"));
}

TEST_F(LargeViews, WhatIsSavedRunsWithEightActions) {
  const V v = Edge();
  /* At the edge of what is saved, a run that asks eight actions of every
   * record still fits. */
  ASSERT_EQ("", Store(v));
  GDEFCORE_ViewDef_Resolved * resolved = Resolve(v);
  static const char * const actions[] = {"a", "b", "c", "d", "e", "f", "g",
      "h"};
  static const GDEFSTOR_QueryLanguage en = {"en", 2};
  VdRequest q;
  memset(&q, 0, sizeof q);
  q.actions = actions;
  q.action_count = VD_MAX_ACTIONS;
  q.measure = 1;
  q.languages = &en;
  q.language_count = 1;
  char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK, gdefcore_id_generate(principal));
  q.principal = principal;
  q.principal_len = GDEFCORE_PUBLIC_ID_LEN;
  VdQuery * query = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_viewdef_lower(catalog_, resolved, &q, &query));
  GDEFSTOR_NestedResult * r = NULL;
  EXPECT_EQ(GDEFSTOR_OK,
      gdefstor_nested_query(store_, kTenant, 1, &query->query, &r));
  gdefstor_nested_result_free(r);
  gdefcore_viewdef_query_free(query);
  gdefcore_viewdef_resolved_destroy(resolved);
}

TEST_F(LargeViews, ATypeChangeThatWouldMakeAViewTooLargeIsRefused) {
  static const char * const targets[] = {"site.tag", "site.t1", "site.t2",
      "site.t3", "site.t4", "site.t5", "site.t6", "site.t7"};
  static const size_t lens[] = {8, 7, 7, 7, 7, 7, 7, 7};
  for (int i = 1; i <= 7; i++) {
    Define(targets[i], {gfx::Field("label")});
  }
  extra_ = "to.label";
  const V v = Edge();
  ASSERT_EQ("", Store(v));
  fields_.back() = Ref("to", targets, lens, 8);
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_define(cs, "site.big", 8, GDEFCORE_TYPE_CONTENT,
          fields_.data(), fields_.size()));
  EXPECT_EQ("View `wide`: it would need more than one query holds after this "
            "type change.",
      Apply(cs, "site.big"));
  /* Neither an unpublish nor a draft of the view replaces what is current, so
   * it is measured beside them too. */
  const std::string id = IdOf("wide");
  for (int draft = 0; draft < 2; draft++) {
    SCOPED_TRACE(draft);
    GDEFCORE_Tree * tree = NULL;
    cs = Changeset();
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_define(cs, "site.big", 8, GDEFCORE_TYPE_CONTENT,
            fields_.data(), fields_.size()));
    if (draft == 0) {
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_entity_unpublish(cs, id.data(), id.size()));
    } else {
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_entity_tree(catalog_, NULL, GDEFCORE_VIEW_CURRENT,
              id.data(), id.size(), "en", 2, &tree));
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_tree_set(tree, 0, "page_size", 9, "7", 1));
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_tree_save_draft(cs, id.data(), id.size(), "en", 2, tree));
      gdefcore_tree_free(tree);
    }
    /* The view's own write is named beside the type. */
    const std::string got = Apply(cs, "core.viewdef\nsite.big");
    EXPECT_NE(std::string::npos, got.find("View `wide`: ")) << got;
  }
}

TEST_F(StoredViews, WhatASaveRefuses) {
  /* A range and a sort on a personal field. */
  V v = Named_("p");
  v.Filter("(< (path \"secret\") \"x\")");
  EXPECT_NE(std::string::npos,
      Store(v).find("a personal field is compared only"))
      << Store(v);
  v = Named_("p");
  v.sorts = {{"s", "S", {{"secret", 0}}}};
  EXPECT_NE(std::string::npos, Store(v).find("is personal"));
  /* A condition over its caps. */
  std::string large = "(or";
  for (int i = 0; i < 100; i++) {
    large += " (= (path \"title\") \"a\")";
  }
  v = Named_("p");
  v.Filter(large + ")");
  EXPECT_NE(std::string::npos, Store(v).find("more than 256 nodes"));
  EXPECT_TRUE(Names().empty());
  /* A type added to a list that gives a shown field two kinds. */
  static const char * const targets[] = {"site.page", "site.odd"};
  static const size_t lens[] = {9, 8};
  Define("site.odd", {Typed("title", GDEFSTOR_FIELD_INTEGER)});
  Define("site.list", {Ref("to", targets, lens, 1)});
  v = V();
  v.name = "listed";
  v.base = "site.list";
  v.fields = {"to.title"};
  v.filters.clear();
  ASSERT_EQ("", Store(v));
  const GDEFCORE_Field f[] = {Ref("to", targets, lens, 2)};
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_define(cs, "site.list", 9, GDEFCORE_TYPE_CONTENT, f,
          1));
  const std::string why = Apply(cs, "site.list");
  EXPECT_NE(std::string::npos,
      why.find("The type change would break the view `listed`: "))
      << why;
  EXPECT_NE(std::string::npos, why.find("not one kind of value")) << why;
}

TEST_F(StoredViews, AnApplyChecksAViewHoweverItWasWritten) {
  ASSERT_EQ("", Store(Named_("a")));
  EXPECT_NE(std::string::npos,
      Rewrite("a", "base", "site.gone").find("View `a`: "));
  EXPECT_NE(std::string::npos,
      Rewrite("a", "page_size", "0").find("View `a`: "));
  EXPECT_NE(std::string::npos,
      Rewrite("a", "page_size", "07").find("not a view definition"));
  EXPECT_NE(std::string::npos,
      Rewrite("a", "base", "site.gone", true).find("View `a`: "));
  EXPECT_EQ(Explain(Named_("a")), ExplainStored("a"));
  EXPECT_EQ("", Rewrite("a", "page_size", "9"));
}

TEST_F(StoredViews, TwoViewsDoNotShareAName) {
  ASSERT_EQ("", Store(Named_("a")));
  ASSERT_EQ("", Store(Named_("b")));
  EXPECT_NE(std::string::npos,
      Rewrite("b", "name", "a").find("already a view of that name"));
  EXPECT_EQ((std::vector<std::string>{"a", "b"}), Names());
  /* One changeset that stages a name twice keeps the last. */
  V first = Named_("c");
  V second = first;
  second.page = 3;
  Built one(first);
  Built two(second);
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &one.def));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &two.def));
  EXPECT_EQ("", Apply(cs));
  EXPECT_EQ(3u, Names().size());
  EXPECT_EQ(Explain(second), ExplainStored("c"));
}

/* A name stored in a draft takes nothing and frees nothing until it is
 * published: the served name stays the view's, and the drafted one is judged
 * at the publish. */
TEST_F(StoredViews, ADraftedNameLeavesTheServedOneTaken) {
  ASSERT_EQ(GDEFCORE_OK, gdefcore_view_declare_edit(catalog_));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_declare(catalog_));
  ASSERT_EQ("", Store(Named_("a")));
  ASSERT_EQ("", Store(Named_("other")));
  const std::string id = IdOf("a");
  ASSERT_EQ("", Rewrite("a", "name", "b", true));
  {
    const V onto = Named_("a");
    Built built(onto);
    GDEFCORE_Changeset * cs = Changeset();
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        gdefcore_viewdef_rename(cs, "other", 5, &built.def));
    EXPECT_EQ("View `a`: there is already a view of that name.", Refusal(cs));
    gdefcore_changeset_destroy(cs);
  }
  /* A save under the served name is of that view, and makes no second one. */
  ASSERT_EQ("", Store(Named_("a")));
  EXPECT_EQ(id, IdOf("a"));
  EXPECT_EQ((std::vector<std::string>{"a", "other"}), Names());
  ASSERT_EQ("", Rewrite("a", "name", "b", true));
  ASSERT_EQ("", Store(Named_("b")));
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_publish(cs, id.data(), id.size()));
  EXPECT_NE(std::string::npos, Apply(cs).find("View `b`"));
}

/* A form posts every line break as a carriage return and a line feed, so a
 * definition written past a stage holds none in a condition; one-line members
 * hold no line break at all. */
TEST_F(StoredViews, AStoredDefinitionHoldsNoLineBreakAFormCannotGiveBack) {
  ASSERT_EQ(GDEFCORE_OK, gdefcore_view_declare_edit(catalog_));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_declare(catalog_));
  On(Blog());
  V v = Coauthored();
  v.name = "a";
  v.fields.push_back("<site.post>.title");
  v.lists.push_back({"<site.post>", 3, {{"title", 1}},
      "(= (path \"title\") \"a\")", 1});
  ASSERT_EQ("", Store(v));
  const std::string id = IdOf("a");
  /* What writing @p value to member @p key of the first row of @p group comes
   * to. */
  auto write = [&](const char * group, const char * key, const std::string & value) {
    GDEFCORE_Changeset * cs = Changeset();
    GDEFCORE_Tree * tree = NULL;
    size_t item = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_tree(catalog_, NULL, GDEFCORE_VIEW_CURRENT, id.data(),
            id.size(), "en", 2, &tree));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_tree_child(tree, 0, group, strlen(group), 0, &item));
    /* A column holds its fields one level down. */
    if (strcmp(group, "columns") == 0) {
      EXPECT_EQ(GDEFCORE_OK,
          gdefcore_tree_child(tree, item, "fields", 6, 0, &item));
    }
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_tree_set(tree, item, key, strlen(key), value.data(), value.size()));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_tree_save(cs, id.data(), id.size(), "en", 2, tree));
    gdefcore_tree_free(tree);
    return Apply(cs);
  };
  EXPECT_NE(std::string::npos,
      write("filters", "condition", "(= (path \"score\")\r\n\"5\")")
          .find("a condition holds a carriage return."));
  /* The first list is the plain values `tags`. */
  const std::string trimmed = write("lists", "trim", "(= (path \"@value\")\r\n\"a\")");
  EXPECT_NE(std::string::npos, trimmed.find("a condition holds a carriage return."))
      << trimmed;
  EXPECT_NE("", write("columns", "label", "two\nlines"));
  EXPECT_NE("", write("columns", "label", "two\rlines"));
  EXPECT_NE("", write("columns", "path", "title\r"));
  /* CONTROL: a line feed alone is how a condition breaks its lines. */
  EXPECT_EQ("", write("filters", "condition", "(= (path \"score\")\n\"5\")"));
}

TEST_F(StoredViews, ARenameIsOneEntityAndNoNameIsTwiceCurrentOrPublished) {
  ASSERT_EQ(GDEFCORE_OK, gdefcore_view_declare_edit(catalog_));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_declare(catalog_));
  Role("editor");
  Grant("editor", "Edit views");
  /* May turn checks off on the view that is stored as `a`, and on no new one:
   * a condition on a stored value holds for none that is not stored. */
  Role("judged");
  Grant("judged", "Edit views");
  ASSERT_EQ(GDEFCORE_OK, GrantWhen("judged",
      "Turn off access checks in views", "(= field.name \"a\")"));
  const std::string editor = Principal("editor");
  const std::string judged = Principal("judged");
  ASSERT_EQ("", Store(Named_("a")));
  ASSERT_EQ("", Store(Named_("taken")));
  const std::string id = IdOf("a");

  /* "" when it was staged and applied. */
  auto rename = [&](const std::string & old, const V & v,
                    const std::string & who, const std::string & confirm) {
    Built built(v);
    GDEFCORE_Changeset * cs = Changeset();
    if (!who.empty()) {
      gdefcore_changeset_set_request(cs, Req(who));
    }
    if (gdefcore_viewdef_rename(cs, old.data(), old.size(), &built.def) !=
        GDEFCORE_OK) {
      std::string why = Refusal(cs);
      gdefcore_changeset_destroy(cs);
      return why;
    }
    return Apply(cs, confirm);
  };

  /* Who may not edit views is told nothing of either name. */
  EXPECT_EQ("That edit is not allowed.",
      rename("nowhere", Named_("taken"), Principal(), kViewDef));
  EXPECT_EQ("That edit is not allowed.",
      rename("a", Named_("b"), Principal(), kViewDef));
  EXPECT_EQ("View `nowhere`: there is no view of that name.",
      rename("nowhere", Named_("b"), "", kViewDef));
  EXPECT_EQ("View `taken`: there is already a view of that name.",
      rename("a", Named_("taken"), "", kViewDef));
  EXPECT_EQ("View `a`: a view needs a name.",
      rename("a", Named_(""), "", kViewDef));
  V bad = Named_("b");
  bad.fields = {"nothing"};
  EXPECT_NE(std::string::npos,
      rename("a", bad, "", kViewDef).find("View `b`:"));
  EXPECT_EQ((std::vector<std::string>{"a", "taken"}), Names());

  /* What the changeset already writes is not renamed, nor written over. */
  {
    const V one = Named_("a");
    const V two = Named_("b");
    const V three = Named_("c");
    Built a(one);
    Built b(two);
    Built c(three);
    GDEFCORE_Changeset * cs = Changeset();
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &a.def));
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        gdefcore_viewdef_rename(cs, "a", 1, &c.def));
    EXPECT_EQ("View `a`: this changeset already writes it.", Refusal(cs));
    gdefcore_changeset_destroy(cs);
    cs = Changeset();
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &b.def));
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        gdefcore_viewdef_rename(cs, "a", 1, &b.def));
    EXPECT_EQ("View `b`: this changeset already writes it.", Refusal(cs));
    gdefcore_changeset_destroy(cs);
    cs = Changeset();
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_rename(cs, "a", 1, &c.def));
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        gdefcore_viewdef_rename(cs, "a", 1, &b.def));
    gdefcore_changeset_destroy(cs);
    cs = Changeset();
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        gdefcore_viewdef_rename(cs, NULL, 0, &b.def));
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        gdefcore_viewdef_rename(NULL, "a", 1, &b.def));
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        gdefcore_viewdef_rename(cs, "a", 1, NULL));
    gdefcore_changeset_destroy(cs);
  }

  /* One entity, checks off judged on it. */
  V open = Named_("b");
  open.unchecked = true;
  const std::string line = std::string(kViewDef) +
      "\nView `b`: access checks are off for the whole view.";
  EXPECT_EQ("View `b`: access checks off take the permission "
            "core.view.unchecked.",
      rename("a", open, editor, line));
  ASSERT_EQ("", rename("a", open, judged, line));
  EXPECT_EQ((std::vector<std::string>{"b", "taken"}), Names());
  EXPECT_EQ(id, IdOf("b"));
  EXPECT_EQ(Explain(open), ExplainStored("b"));
  /* The same name is a save. */
  V again = Named_("b");
  again.page = 7;
  ASSERT_EQ("", rename("b", again, "", kViewDef));
  EXPECT_EQ(id, IdOf("b"));
  EXPECT_EQ(Explain(again), ExplainStored("b"));

  /* A view deleted in the same changeset holds no name. */
  {
    const V onto = Named_("taken");
    Built built(onto);
    GDEFCORE_Changeset * cs = Changeset();
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_delete(cs, "taken", 5));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_rename(cs, "b", 1, &built.def))
        << Refusal(cs);
    ASSERT_EQ("", Apply(cs));
    EXPECT_EQ(std::vector<std::string>{"taken"}, Names());
    EXPECT_EQ(id, IdOf("taken"));
  }

  /* A draft that renames a view leaves it served under its name, which no
   * other view may take meanwhile. */
  ASSERT_EQ("", Store(Named_("other")));
  const std::string other = IdOf("other");
  {
    GDEFCORE_Changeset * cs = Changeset();
    const std::pair<std::string, const char *> writes[] = {
        {id, "drafted"}, {other, "taken"}};
    for (const auto & w : writes) {
      GDEFCORE_Tree * tree = NULL;
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_entity_tree(catalog_, NULL, GDEFCORE_VIEW_CURRENT,
              w.first.data(), w.first.size(), "en", 2, &tree));
      ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_set(tree, 0, "name", 4, w.second,
          strlen(w.second)));
      ASSERT_EQ(GDEFCORE_OK,
          (w.first == id ? gdefcore_tree_save_draft : gdefcore_tree_save)(cs,
              w.first.data(), w.first.size(), "en", 2, tree));
      gdefcore_tree_free(tree);
    }
    EXPECT_EQ("View `taken`: there is already a view of that name.",
        Apply(cs));
    EXPECT_EQ((std::vector<std::string>{"other", "taken"}), Names());
  }
  /* The draft alone is kept. */
  EXPECT_EQ("", Rewrite("taken", "name", "drafted", true));
  EXPECT_EQ((std::vector<std::string>{"other", "taken"}), Names());
}

/* A deletion and a save of one name in one changeset make a new view; what a
 * changeset already writes it does not delete too. */
TEST_F(StoredViews, ADeletionIsStagedWithTheRestOfAChangeset) {
  ASSERT_EQ("", Store(Named_("a")));
  const std::string old = IdOf("a");
  const V same = Named_("a"); /* which the definition points into */
  Built again(same);
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_delete(cs, "a", 1)) << Refusal(cs);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_viewdef_delete(cs, "a", 1));
  EXPECT_EQ("View `a`: this changeset already writes it.", Refusal(cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &again.def))
      << Refusal(cs);
  ASSERT_EQ("", Apply(cs));
  EXPECT_EQ(std::vector<std::string>{"a"}, Names());
  EXPECT_NE(old, IdOf("a"));

  const V other = Named_("b");
  Built fresh(other);
  cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &fresh.def));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_viewdef_delete(cs, "b", 1));
  EXPECT_EQ("View `b`: this changeset already writes it.", Refusal(cs));
  ASSERT_EQ("", Apply(cs));
  EXPECT_EQ((std::vector<std::string>{"a", "b"}), Names());

  cs = Changeset();
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_viewdef_delete(cs, NULL, 0));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_viewdef_delete(NULL, "a", 1));
  gdefcore_changeset_destroy(cs);
}

TEST_F(StoredViews, ATypeChangeThatWouldBreakAViewIsRefused) {
  V v;
  v.name = "reviews";
  v.base = "site.review";
  v.fields = {"note"};
  v.filters.clear();
  ASSERT_EQ("", Store(v));
  static const char * const account[] = {"core.account"};
  static const size_t account_len[] = {12};
  /* The same type without `note`. */
  const GDEFCORE_Field f[] = {Ref("by", account, account_len, 1),
      Ref("about", account, account_len, 1)};
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_define(cs, "site.review", 11, GDEFCORE_TYPE_CONTENT,
          f, 2));
  const std::string why = Apply(cs, "site.review");
  EXPECT_NE(std::string::npos,
      why.find("The type change would break the view `reviews`: "))
      << why;
  EXPECT_NE(std::string::npos, why.find("note")) << why;
}

TEST_F(StoredViews, AViewThatIsAlreadyBrokenBlocksNothing) {
  On(Blog());
  ASSERT_EQ("", Store(Named_("a", Coauthored())));
  /* A module's disable is never refused for a stored view. */
  ASSERT_EQ(GDEFCORE_OK, Disable("blog"));
  EXPECT_NE(std::string::npos, ExplainStored("a").find("there is no path"));
  GDEFCORE_Field label = gfx::Field("label");
  GDEFCORE_Field more = gfx::Field("more");
  const GDEFCORE_Field f[] = {label, more};
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_define(cs, "site.tag", 8, GDEFCORE_TYPE_CONTENT, f,
          2));
  EXPECT_EQ("", Apply(cs, "site.tag"));
}

/* The id of the permission whose action is @p action. */
static std::string PermissionId(GDEFCORE_Catalog * catalog,
    const std::string & action) {
  char ** ids = NULL;
  size_t count = 0;
  std::string out;
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_entity_ids(catalog, "core.permission", 15, &ids, &count));
  for (size_t i = 0; i < count; i++) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t n = 0;
    if (gdefcore_entity_values(catalog, NULL, GDEFCORE_VIEW_CURRENT, ids[i],
            strlen(ids[i]), "en", 2, "action", 6, &texts, &lens,
            &n) == GDEFCORE_OK &&
        n == 1 && action == std::string(texts[0], lens[0])) {
      out = ids[i];
    }
    gdefcore_values_free(catalog, texts, lens, n);
  }
  gdefcore_ids_free(catalog, ids, count);
  return out;
}

const char kBoth[] = "core.permission\ncore.viewdef";

TEST_F(StoredViews, APermissionAndTheFiltersBindingsAreKept) {
  ModDef * m = NewMod("blog");
  m->Filter("min", kPost,
      "(and (= (path \"score\") $a) (= (path \"title\") $b))",
      {{"a", GDEFSTOR_FIELD_INTEGER}, {"b", GDEFSTOR_FIELD_TEXT}});
  On(m);
  Declare(Perm("Run reports", "report", GDEFCORE_ACCESS_ANY));
  Role("reporters");
  Grant("reporters", "Run reports");
  V v = Named_("bound");
  v.args.push_back({"n", GDEFCORE_VIEW_SOURCE_URL, ""});
  v.Named("blog.min", {{"a", "n", ""}, {"b", "", "hello"}});
  v.permission = "report";
  ASSERT_EQ("", Store(v));
  EXPECT_EQ(Explain(v), ExplainStored("bound"));
  GDEFCORE_ViewDef * got = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_viewdef_get(catalog_, "bound", 5, &got));
  const GDEFCORE_ViewDef_Filter & f = got->filters[got->filter_count - 1];
  ASSERT_EQ(2u, f.binding_count);
  EXPECT_EQ("n", std::string(f.bindings[0].arg, f.bindings[0].arg_len));
  EXPECT_EQ("hello",
      std::string(f.bindings[1].constant, f.bindings[1].constant_len));
  EXPECT_EQ(1,
      gdefcore_viewdef_may_run(catalog_, Req(Principal("reporters")), got));
  EXPECT_EQ(0, gdefcore_viewdef_may_run(catalog_, Req(Principal()), got));
  gdefcore_viewdef_def_free(got);
}

TEST_F(StoredViews, PublishingADraftThatNoLongerResolvesIsRefused) {
  Declare(Perm("Run reports", "report", GDEFCORE_ACCESS_ANY));
  ASSERT_EQ("", Store(Named_("a")));
  ASSERT_EQ("", Rewrite("a", "permission", "report", true));
  const std::string perm = PermissionId(catalog_, "report");
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_clear(cs, perm.data(), perm.size()));
  ASSERT_EQ("", Apply(cs, "core.permission"));
  const std::string id = IdOf("a");
  cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_publish(cs, id.data(), id.size()));
  EXPECT_NE(std::string::npos,
      Apply(cs).find("No declared permission has the action `report`"));
}

TEST_F(StoredViews, TwoWrittenViewsOfOneNameAreRefused) {
  ASSERT_EQ("", Store(Named_("a")));
  ASSERT_EQ("", Store(Named_("b")));
  GDEFCORE_Changeset * cs = Changeset();
  for (const char * from : {"a", "b"}) {
    const std::string id = IdOf(from);
    GDEFCORE_Tree * tree = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_tree(catalog_, NULL, GDEFCORE_VIEW_CURRENT, id.data(),
            id.size(), "en", 2, &tree));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_set(tree, 0, "name", 4, "c", 1));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_tree_save(cs, id.data(), id.size(), "en", 2, tree));
    gdefcore_tree_free(tree);
  }
  EXPECT_NE(std::string::npos,
      Apply(cs).find("already a view of that name"));
}

TEST_F(StoredViews, DeletingAViewAndStagingItsNameMakesANewOne) {
  ASSERT_EQ("", Store(Named_("a")));
  const std::string old = IdOf("a");
  const V same = Named_("a");
  Built again(same);
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_clear(cs, old.data(), old.size()));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &again.def))
      << Refusal(cs);
  ASSERT_EQ("", Apply(cs));
  EXPECT_EQ(std::vector<std::string>{"a"}, Names());
  EXPECT_NE(old, IdOf("a"));
  EXPECT_EQ(Explain(Named_("a")), ExplainStored("a"));
}

TEST_F(StoredViews, AViewThatNoLongerResolvesCanBeUnpublished) {
  On(Blog());
  ASSERT_EQ("", Store(Named_("a", Coauthored())));
  ASSERT_EQ(GDEFCORE_OK, Disable("blog"));
  const std::string id = IdOf("a");
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_unpublish(cs, id.data(), id.size()));
  EXPECT_EQ("", Apply(cs));
}

TEST_F(StoredViews, APermissionWrittenWithAViewCountsAndOneTakenAwayDoesNot) {
  Declare(Perm("Run reports", "report", GDEFCORE_ACCESS_ANY));
  const std::string perm = PermissionId(catalog_, "report");
  V v = Named_("a");
  v.permission = "report";
  Built built(v);
  /* Deleted in the changeset that writes the view. */
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_clear(cs, perm.data(), perm.size()));
  EXPECT_NE(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &built.def));
  EXPECT_NE(std::string::npos, Refusal(cs).find("No declared permission"));
  gdefcore_changeset_destroy(cs);
  /* Renamed in it: the old action is gone, the new one is there. */
  V w = Named_("b");
  w.permission = "audit";
  Built renamed(w);
  cs = Changeset();
  GDEFCORE_Tree * tree = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_tree(catalog_, NULL, GDEFCORE_VIEW_CURRENT, perm.data(),
          perm.size(), "en", 2, &tree));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_tree_set(tree, 0, "action", 6, "audit", 5));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_tree_save(cs, perm.data(), perm.size(), "en", 2, tree));
  gdefcore_tree_free(tree);
  EXPECT_NE(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &built.def));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &renamed.def))
      << Refusal(cs);
  EXPECT_EQ("", Apply(cs, kBoth));
}

TEST_F(StoredViews, AModuleChangesetThatBreaksAViewStillApplies) {
  On(Blog());
  V v;
  v.name = "reviews";
  v.base = "site.review";
  v.fields = {"note"};
  v.filters.clear();
  ASSERT_EQ("", Store(v));
  static const char * const account[] = {"core.account"};
  static const size_t account_len[] = {12};
  const GDEFCORE_Field f[] = {Ref("by", account, account_len, 1),
      Ref("about", account, account_len, 1)};
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_module_disable(host_, cs, "blog", 4));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_define(cs, "site.review", 11, GDEFCORE_TYPE_CONTENT,
          f, 2));
  EXPECT_EQ("", Apply(cs, "blog\nsite.review"));
  EXPECT_NE(std::string::npos, ExplainStored("reviews").find("note"));
}

/* The view `out`, a CSV file whose first column is written by `up` and whose
 * list is written item by item by `item-up`. */
static V Templated(const V & from) {
  V v = from;
  v.name = "out";
  v.format = GDEFCORE_VIEWDEF_CSV;
  v.values = {"up", "", "item-up"};
  v.each = {0, 0, 1};
  return v;
}

TEST_F(StoredViews, AValueTemplateIsStoredAndReadBack) {
  vdfx::DeclareKind(catalog_, "core.viewvalue", "cell structure The cell.");
  vdfx::NewTemplate(catalog_, "up", "core.viewvalue");
  vdfx::NewTemplate(catalog_, "item-up", "core.viewvalue");
  const V v = Templated(Named_("out"));
  ASSERT_EQ("", Store(v));
  GDEFCORE_ViewDef * got = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_get(catalog_, "out", 3, &got));
  ASSERT_EQ(3u, got->field_count);
  EXPECT_EQ("up", std::string(got->fields[0].value_template == NULL
                                  ? ""
                                  : got->fields[0].value_template,
                      got->fields[0].value_template_len));
  EXPECT_EQ(0u, got->fields[1].value_template_len);
  EXPECT_EQ(0, got->fields[0].value_each);
  EXPECT_NE(0, got->fields[2].value_each);
  const std::string text = ExplainStored("out");
  EXPECT_NE(std::string::npos, text.find(" template \"up\"\n")) << text;
  EXPECT_NE(std::string::npos, text.find(" template \"item-up\" each\n"))
      << text;

  Built same(v);
  EXPECT_EQ(1, gdefcore_viewdef_same(&same.def, got));
  same.fields[2].value_each = 0;
  EXPECT_EQ(0, gdefcore_viewdef_same(&same.def, got)) << "value_each";
  same.fields[2].value_each = 1;
  same.fields[0].value_template = "uq";
  EXPECT_EQ(0, gdefcore_viewdef_same(&same.def, got)) << "value_template";
  same.fields[0].value_template_len = 0;
  EXPECT_EQ(0, gdefcore_viewdef_same(&same.def, got)) << "no template";
  gdefcore_viewdef_def_free(got);
}

TEST_F(StoredViews, AValueTemplateCannotBeTakenFromAView) {
  vdfx::DeclareKind(catalog_, "core.pane", "title text The title.");
  vdfx::DeclareKind(catalog_, "core.viewvalue", "cell structure The cell.");
  const std::string value = "core.viewvalue";
  const std::string up = vdfx::NewTemplate(catalog_, "up", value);
  const std::string item = vdfx::NewTemplate(catalog_, "item-up", value);

  /* At save: there, and of the kind. */
  V missing = Templated(Named_("out"));
  missing.values = {"nowhere"};
  missing.each.clear();
  EXPECT_EQ(Missing("out", "nowhere"), Store(missing));
  missing.values = {"view-table"};
  EXPECT_EQ(WrongKind("out", "view-table", value), Store(missing));
  missing.values = {"", "", "view-table"};
  EXPECT_EQ(WrongKind("out", "view-table", value), Store(missing));
  EXPECT_TRUE(Names().empty());
  ASSERT_EQ("", Store(Templated(Named_("out"))));

  /* Each route that would leave a column without its template. */
  EXPECT_EQ(Missing("out", "up"), Clear(up));
  EXPECT_EQ(Missing("out", "item-up"), Clear(item));
  EXPECT_EQ(Missing("out", "up"), Save(up, "renamed", value));
  EXPECT_EQ(WrongKind("out", "up", value), Save(up, "up", "core.viewresult"));
  EXPECT_EQ(WrongKind("out", "up", value), Save(up, "up", "core.pane"));
  EXPECT_EQ(Missing("out", "up"), Op(up, 0));
  EXPECT_EQ(Missing("out", "up"), Revert(up));
  ASSERT_EQ("", Save(up, "renamed", value, true));
  EXPECT_EQ(Missing("out", "up"), Op(up, 1));
  /* The view's own template is still asked for. */
  const std::string table = vdfx::TemplateId(catalog_, "view-table");
  EXPECT_EQ(Missing("out", "view-table"), Clear(table));

  /* The preview of a change lists the view it would break. */
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_clear(cs, item.data(), item.size()));
  GDEFCORE_Template_Report * report = NULL;
  int risk = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_template_preview(cs, &report, &risk));
  EXPECT_EQ(GDEFCORE_RISK_HIGH, risk);
  ASSERT_EQ(1u, gdefcore_template_report_count(report));
  GDEFCORE_Template_Issue issue;
  memset(&issue, 0, sizeof issue);
  issue.size = sizeof issue;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_template_report_at(report, 0, &issue));
  EXPECT_EQ(GDEFCORE_ISSUE_BREAKS, issue.reason);
  EXPECT_EQ("item-up",
      std::string(issue.template_name, issue.template_name_len));
  EXPECT_EQ("out", std::string(issue.name, issue.name_len));
  gdefcore_template_report_free(report);
  gdefcore_changeset_destroy(cs);

  /* What leaves the columns written is applied. */
  EXPECT_EQ("", Save(up, "up", value, false, "other"));
  EXPECT_EQ("", Clear(vdfx::NewTemplate(catalog_, "unused", value)));

  /* Taking the view offline is not refused, and it and its templates are
   * removed together. */
  EXPECT_EQ("", Op(IdOf("out"), 0, kViewDef));
  EXPECT_EQ(Missing("out", "up"), Clear(up));
  cs = Changeset();
  const std::string id = IdOf("out");
  for (const std::string & gone : {up, item, id}) {
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_clear(cs, gone.data(), gone.size()));
  }
  EXPECT_EQ("", Apply(cs, kTemplateAndView));
  EXPECT_TRUE(Names().empty());
}

/* One template named by two columns is one thing the view loses. */
TEST_F(StoredViews, ATemplateTwoColumnsNameIsReportedOnce) {
  vdfx::DeclareKind(catalog_, "core.viewvalue", "cell structure The cell.");
  const std::string up = vdfx::NewTemplate(catalog_, "up", "core.viewvalue");
  V v = Templated(Named_("out"));
  v.values = {"up", "up"};
  v.each.clear();
  ASSERT_EQ("", Store(v));
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_clear(cs, up.data(), up.size()));
  GDEFCORE_Template_Report * report = NULL;
  int risk = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_template_preview(cs, &report, &risk));
  EXPECT_EQ(1u, gdefcore_template_report_count(report));
  gdefcore_template_report_free(report);
  gdefcore_changeset_destroy(cs);
}

/* ---- the template a view draws with --------------------------------------- */

/* The view `drawn`, which draws with the template `mine`. */
class TemplateViews : public StoredViews {
 protected:
  std::string mine_;

  void SetUp() override {
    StoredViews::SetUp();
    if (HasFatalFailure()) {
      return;
    }
    vdfx::DeclareKind(catalog_, "core.pane", "title text The title.");
    mine_ = vdfx::NewTemplate(catalog_, "mine");
    ASSERT_EQ("", Store(Drawn("drawn", "mine")));
  }

  static V Drawn(const std::string & name, const std::string & with) {
    V v = Named_(name);
    v.template_name = with;
    return v;
  }
};

TEST_F(TemplateViews, ASavedViewHasATemplateOfTheKind) {
  EXPECT_EQ(Missing("other", "nowhere"), Store(Drawn("other", "nowhere")));
  vdfx::NewTemplate(catalog_, "pane", "core.pane");
  EXPECT_EQ(WrongKind("other", "pane"), Store(Drawn("other", "pane")));
  EXPECT_EQ(std::vector<std::string>{"drawn"}, Names());
  EXPECT_EQ("", Store(Drawn("other", "mine")));
}

TEST_F(TemplateViews, AViewThatNamesNoTemplateNeedsViewTable) {
  ASSERT_EQ("", Store(Named_("plain")));
  const std::string table = vdfx::TemplateId(catalog_, "view-table");
  EXPECT_EQ(Missing("plain", "view-table"), Clear(table));
  EXPECT_EQ(Missing("plain", "view-table"), Save(table, "old-table"));
  ASSERT_EQ("", Op(IdOf("plain"), 0, kViewDef));
  ASSERT_EQ("", Clear(IdOf("plain"), kViewDef));
  EXPECT_EQ("", Clear(table));
  /* With none, it is not saved at all. */
  EXPECT_EQ(Missing("late", "view-table"), Store(Named_("late")));
}

TEST_F(TemplateViews, ATemplateAViewNamesIsNotTakenAway) {
  EXPECT_EQ(Missing("drawn", "mine"), Clear(mine_));
  EXPECT_EQ(Missing("drawn", "mine"), Save(mine_, "renamed"));
  EXPECT_EQ(WrongKind("drawn", "mine"), Save(mine_, "mine", "core.pane"));
  EXPECT_EQ(Missing("drawn", "mine"), Op(mine_, 0));
  /* One revision: a revert clears it. */
  EXPECT_EQ(Missing("drawn", "mine"), Revert(mine_));
  /* What leaves it drawing is applied. */
  EXPECT_EQ("", Save(mine_, "mine", "core.viewresult", false, "other"));
  EXPECT_EQ("", Clear(vdfx::NewTemplate(catalog_, "unused")));
}

TEST_F(TemplateViews, ARevertIsJudgedOnWhatItBrings) {
  const std::string id = vdfx::NewTemplate(catalog_, "first");
  ASSERT_EQ("", Save(id, "second"));
  ASSERT_EQ("", Store(Drawn("later", "second")));
  EXPECT_EQ(Missing("later", "second"), Revert(id));
  const std::string kinds = vdfx::NewTemplate(catalog_, "third", "core.pane");
  ASSERT_EQ("", Save(kinds, "third"));
  ASSERT_EQ("", Store(Drawn("last", "third")));
  EXPECT_EQ(WrongKind("last", "third"), Revert(kinds));
}

TEST_F(TemplateViews, ADraftChangesNothingUntilItIsPublished) {
  ASSERT_EQ("", Save(mine_, "renamed", "core.viewresult", true));
  EXPECT_EQ(Missing("drawn", "mine"), Op(mine_, 1));
  ASSERT_EQ("", Save(mine_, "mine", "core.pane", true));
  EXPECT_EQ(WrongKind("drawn", "mine"), Op(mine_, 1));
}

TEST_F(TemplateViews, APublishedViewHasATemplateToo) {
  const std::string id = IdOf("drawn");
  GDEFCORE_Tree * tree = NULL;
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_tree(catalog_, NULL, GDEFCORE_VIEW_CURRENT, id.data(),
          id.size(), "en", 2, &tree));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_tree_set(tree, 0, "template", 8, "nowhere", 7));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_tree_save_draft(cs, id.data(), id.size(), "en", 2, tree));
  gdefcore_tree_free(tree);
  /* The draft stands beside the view that runs. */
  ASSERT_EQ("", Apply(cs, kViewDef));
  EXPECT_EQ(Missing("drawn", "nowhere"), Op(id, 1, kViewDef));
  EXPECT_EQ(Missing("drawn", "mine"), Clear(mine_));
}

TEST_F(TemplateViews, ARevertedViewHasATemplateToo) {
  vdfx::NewTemplate(catalog_, "newer");
  ASSERT_EQ("", Store(Drawn("drawn", "newer")));
  ASSERT_EQ("", Clear(mine_));
  EXPECT_EQ(Missing("drawn", "mine"), Revert(IdOf("drawn"), kViewDef));
}

TEST_F(TemplateViews, AViewAndItsTemplateAreRemovedTogether) {
  const std::string id = IdOf("drawn");
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_clear(cs, mine_.data(),
                             mine_.size()));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_clear(cs, id.data(), id.size()));
  EXPECT_EQ("", Apply(cs, kTemplateAndView));
  EXPECT_TRUE(Names().empty());
}

/* A module operation is never refused for a view: it takes no template away.
 * A template the same changeset removes is the caller's removal, as ever. */
TEST_F(TemplateViews, AModuleOperationExcusesNoRemovalBesideIt) {
  On(Blog());
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_disable(host_, cs, "blog", 4));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_clear(cs, mine_.data(),
                             mine_.size()));
  EXPECT_EQ(Missing("drawn", "mine"), Apply(cs, "blog\ncore.template"));
  EXPECT_EQ(GDEFCORE_OK, Disable("blog")) << "control";
}

TEST_F(TemplateViews, AViewAndItsTemplateAreWrittenTogether) {
  for (const char * kind : {"core.pane", "core.viewresult"}) {
    SCOPED_TRACE(kind);
    const bool right = std::string(kind) == "core.viewresult";
    char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, "core.template", 13, id, NULL));
    GDEFCORE_Changeset * cs = Changeset();
    vdfx::StageTemplate(cs, id, right ? "made" : "unmade", "x", kind);
    const V v = Drawn(right ? "with" : "without", right ? "made" : "unmade");
    Built built(v);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &built.def));
    EXPECT_EQ(right ? std::string() : WrongKind("without", "unmade"),
        Apply(cs, kTemplateAndView));
  }
}

/* Two templates of one name: the first made is the one a view draws with,
 * and the one it is judged on. */
TEST_F(TemplateViews, OfTwoTemplatesOfANameTheFirstIsJudged) {
  /* A second of a name is stored only by a write that puts a store back. */
  auto again = [&](const char * name, const char * kind) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, "core.template", 13, id, NULL));
    GDEFCORE_Changeset * cs = Changeset();
    vdfx::StageTemplate(cs, id, name, "x", kind);
    cs->views_held = 1;
    ASSERT_EQ("", Apply(cs, kTemplates));
  };
  vdfx::NewTemplate(catalog_, "twin", "core.viewresult");
  again("twin", "core.pane");
  EXPECT_EQ("", Store(Drawn("one", "twin")));
  vdfx::NewTemplate(catalog_, "pair", "core.pane");
  again("pair", "core.viewresult");
  EXPECT_EQ(WrongKind("two", "pair"), Store(Drawn("two", "pair")));
}

/* What the changeset leaves is what is judged: the name passes to another
 * template, and a view moves off the one removed. */
TEST_F(TemplateViews, OneChangesetMayReplaceWhatIsDrawnWith) {
  const std::string other = vdfx::NewTemplate(catalog_, "spare");
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_clear(cs, mine_.data(),
                             mine_.size()));
  vdfx::StageTemplate(cs, other, "mine", "x", "core.viewresult");
  EXPECT_EQ("", Apply(cs, kTemplates));
  cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_clear(cs, other.data(),
                             other.size()));
  const V moved = Drawn("drawn", "view-table"); /* Built points into it */
  Built built(moved);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &built.def));
  EXPECT_EQ("", Apply(cs, kTemplateAndView));
}

/* An unpublished view is stored still; taking it offline is not refused, and
 * neither is a change beside one that had no template already. */
TEST_F(TemplateViews, TakingAViewOfflineIsNeverRefused) {
  const std::string id = IdOf("drawn");
  EXPECT_EQ("", Op(id, 0, kViewDef));
  EXPECT_EQ(Missing("drawn", "mine"), Clear(mine_));
  ASSERT_EQ("", Op(id, 1, kViewDef));
  /* Left without its template by a write no apply checks. */
  GDEFCORE_Changeset * cs = Changeset();
  cs->views_held = 1;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_clear(cs, mine_.data(),
                             mine_.size()));
  ASSERT_EQ("", Apply(cs, kTemplates));
  EXPECT_EQ("", Op(id, 0, kViewDef));
  EXPECT_EQ(Missing("drawn", "mine"), Op(id, 1, kViewDef));
  /* Broken already, it blocks nothing. */
  EXPECT_EQ("", Clear(vdfx::NewTemplate(catalog_, "unused")));
}

TEST_F(TemplateViews, ThePreviewListsTheViewsAChangeWouldBreak) {
  ASSERT_EQ("", Store(Drawn("second", "mine")));
  GDEFCORE_Changeset * cs = Changeset();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_clear(cs, mine_.data(),
                             mine_.size()));
  GDEFCORE_Template_Report * report = NULL;
  int risk = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_template_preview(cs, &report, &risk));
  EXPECT_EQ(GDEFCORE_RISK_HIGH, risk);
  std::set<std::string> views;
  for (size_t i = 0; i < gdefcore_template_report_count(report); i++) {
    GDEFCORE_Template_Issue issue;
    memset(&issue, 0, sizeof issue);
    issue.size = sizeof issue;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_template_report_at(report, i, &issue));
    EXPECT_EQ(GDEFCORE_ISSUE_BREAKS, issue.reason);
    EXPECT_EQ("mine", std::string(issue.template_name,
                          issue.template_name_len));
    views.insert(std::string(issue.name, issue.name_len));
  }
  EXPECT_EQ((std::set<std::string>{"drawn", "second"}), views);
  gdefcore_template_report_free(report);
  gdefcore_changeset_destroy(cs);
}

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
