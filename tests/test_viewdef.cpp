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

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/defiant-core.h>
#include <ghoti.io/defiant-core/viewdef.h>

#include <gtest/gtest.h>

#include "grants_fixture.h"
#include "size_structs.h"
#include "viewdef_fixture.h"

#include "../src/view/viewdef_internal.h"

#include <stdlib.h>
#include <string.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace gfx;
using namespace vdfx;

namespace {

class ViewDefs : public ViewDefFixture {};

TEST_F(ViewDefs, AViewOverReferencesAndAReverseStepResolves) {
  V v = Example();
  EXPECT_EQ("", Why(v));
  EXPECT_EQ(
      "viewdef \"posts\"\n"
      "base site.post\n"
      "page 50\n"
      "permission \"\"\n"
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
  gdefcore_viewdef_resolved_destroy(r);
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

extern "C" GDEFCORE_Result NoAnswer(GDEFCORE_Callback_Call *,
    GDEFCORE_Request *, const GDEFCORE_Callback_Question *,
    GDEFCORE_Callback_Answer *, void *) {
  return GDEFCORE_OK;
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

TEST_F(ViewDefs, AStructOfAnotherSizeIsRefused) {
  V v = Example();
  v.lists = {{"tags", 5, {{"label", 0}}, "", 0}};
  v.Named("billing.none", {{"p", "q", ""}});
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
      {"GDEFCORE_ViewDef_Binding", [&](size_t size) {
         /* The size is read before the filter it names is looked for. */
         V w = v;
         Built b(w);
         b.bindings.back()[0].size = size;
         char why[400] = "";
         (void)gdefcore_viewdef_validate(catalog_, &b.def, why, sizeof why);
         return std::string(why).find("whole struct") == std::string::npos;
       }},
  };
  size_structs::Run("tests/test_viewdef.cpp", probes);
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

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
