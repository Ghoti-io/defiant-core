/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Defiant-core.
 *
 * Ghoti.io Defiant-core is free software: you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public License version
 * 3 as published by the Free Software Foundation.
 *
 * Ghoti.io Defiant-core is distributed in the hope that it will be useful,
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
 * Tang value types a module defines (GDEFCORE_Module_Type): the `bank`
 * module's account, money and rows, declared through lang-tang's descriptor
 * contract, reached by templates through `value` variables, and rendered the
 * same interpreted and compiled. The module is the one translation unit
 * tests/module_bank.c, installed here as a guest and, from the shared library
 * the build makes of it, through the native loader.
 */

#include <ghoti.io/defiant-core/defiant-core.h>
#include <ghoti.io/defiant-storage/model.h>
#include <ghoti.io/defiant-storage-memory/memory.h>
#include <ghoti.io/lang-tang/execution.h>

#include "../src/render/render_internal.h"

#include <gtest/gtest.h>

#include <stdint.h>
#include <string.h>

#include <functional>
#include <list>
#include <string>
#include <vector>

#include "module_bank.c"
#include "size_structs.h"

#ifndef GDEFCORE_MODULE_BANK
#error GDEFCORE_MODULE_BANK is the native bank library
#endif

#define TT_STR2(x) #x
#define TT_STR(x) TT_STR2(x)

namespace {

const char kToken[] = TT_STR(GHOTIIO_DEFCORE_NAME);

const char kRegions[] = "<% /* region(\"main\") region(\"side\") */ %>";

/* The page every tier must render alike: an attribute, a bound method, a host
 * collection iterated, and both sides of a reflected `+`. */
const char kPage[] =
    "<% function show() {"
    " use bank.me as account; use bank.guest as guest; use bank.rows as rows;"
    " use bank.money as money; %>"
    "[name <%= account.name %>]"
    "[can <%= account.can(\"edit\") %> <%= guest.can(\"edit\") %>]"
    "[rows <%= rows.size %>:<% for (r : rows) { %>(<%= r.name %> <%= r.balance %>)<% } %>]"
    "[sum <%= 3 + money %> <%= money + 3 %> <%= money + money %>]"
    "[cmp <%= money == money %> <%= account.balance < money %> <% if (guest.balance) { %>rich<% } else { %>broke<% } %>]"
    "<% } show(); %>";

/* A page with no module value: what the renderer's own call of a page
 * costs in compiled code. */
const char kControl[] = "<% function f() { %>[control]<% } f(); %>";

/* What it renders, in either tier. */
const char kExpected[] =
    "[name Ann &lt;admin&gt;]"
    "[can true false]"
    "[rows 3:(Ann $1.25)(Bo &amp; Co $2.50)(Cy $3.75)]"
    "[sum $5.50 $5.50 $5.00]"
    "[cmp true false broke]";

/* A second module, built per test: its one type is whatever the test makes
 * of `desc_`. */
GDEFCORE_Module_Manifest g_other;
const char * g_other_name = "other";
GLTANG_TypeDescriptor g_other_desc[2];
GDEFCORE_Module_Type g_other_types[2];

extern "C" const GDEFCORE_Module_Manifest * OtherEntry(void) {
  return &g_other;
}

/* A module whose `value` is registered in code and always fails. */
extern "C" GDEFCORE_Result FailingValue(GDEFCORE_Request * request, void * user,
    GLTANG_NativeCall * call) {
  (void)request;
  *(int *)user += 1;
  /* An answer set before the failure must not reach the template. */
  gltang_call_return_bool(call, true);
  return GDEFCORE_ERR_INVALID;
}

class TangTypes : public ::testing::Test {
 protected:
  GDEFSTOR_Store * store_ = NULL;
  GDEFCORE_Host * host_ = NULL;
  GDEFCORE_Catalog * catalog_ = NULL;
  GDEFCORE_Request * anon_ = NULL;
  std::string refusal_;

  void SetUp() override {
    const uint8_t tenant[] = {'t'};
    ASSERT_EQ(GDEFSMEMORY_OK, gdefsmemory_store_create(NULL, NULL, &store_));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_host_open(store_, NULL, &host_));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_catalog_open(store_, tenant, 1, NULL, NULL, &catalog_));
    gdefcore_catalog_bind_host(catalog_, host_);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_request_create(tenant, 1, 0, 0, NULL, &anon_));
    uint8_t * bytes = NULL;
    size_t n = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_render_kit(catalog_, &bytes, &n));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_render_install(catalog_, bytes, n));
    gdefcore_text_free(catalog_, (char *)bytes);
    gdefcore_render_jit_threshold(-1);
  }

  void TearDown() override {
    gdefcore_render_jit_threshold(-1);
    gdefcore_request_destroy(anon_);
    gdefcore_catalog_bind_host(catalog_, NULL);
    gdefcore_catalog_destroy(catalog_);
    gdefcore_host_destroy(host_);
    gdefstor_store_destroy(store_);
  }

  /* A module named @p name with @p ntypes types from g_other_desc. */
  void MakeOther(const char * name, size_t ntypes) {
    memset(&g_other, 0, sizeof g_other);
    g_other_name = name;
    g_other.size = sizeof g_other;
    g_other.core_token = kToken;
    g_other.core_token_len = strlen(kToken);
    g_other.name = g_other_name;
    g_other.name_len = strlen(g_other_name);
    g_other.label = g_other_name;
    g_other.label_len = strlen(g_other_name);
    g_other.schema_version = 1;
    for (size_t i = 0; i < ntypes; i++) {
      g_other_types[i].size = sizeof g_other_types[i];
      g_other_types[i].descriptor = &g_other_desc[i];
    }
    g_other.types = ntypes == 0 ? NULL : g_other_types;
    g_other.ntypes = ntypes;
  }

  /* A well-formed type of the other module. */
  static GLTANG_TypeDescriptor Desc(const char * name) {
    GLTANG_TypeDescriptor d = GLTANG_TYPE_DESCRIPTOR_INIT;
    d.header.name = name;
    d.header.version = 1;
    d.header.slot_count = 1;
    d.header.flags |= GRCORE_HOST_TYPE_THREAD_SAFE;
    return d;
  }

  GDEFCORE_Result ModuleOp(const char * name, bool enable) {
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Result rc = gdefcore_changeset_prepare(catalog_, NULL, 0, &cs);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    rc = enable ? gdefcore_module_enable(host_, cs, name, strlen(name))
                : gdefcore_module_disable(host_, cs, name, strlen(name));
    size_t n = 0;
    const char * r = NULL;
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, name, strlen(name));
      r = gdefcore_changeset_refusal(cs, &n);
    } else {
      /* Refused as it was staged: the host says why. */
      r = gdefcore_module_error(host_, &n);
    }
    refusal_.assign(r == NULL ? "" : r, n);
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  bool Find(const char * type, const char * name,
      char id[GDEFCORE_PUBLIC_ID_LEN + 1]) {
    char ** ids = NULL;
    size_t n = 0;
    bool have = false;
    if (gdefcore_entity_ids(catalog_, type, strlen(type), &ids, &n) != GDEFCORE_OK) {
      return false;
    }
    for (size_t i = 0; i < n && !have; i++) {
      char ** vals = NULL;
      size_t * lens = NULL;
      size_t c = 0;
      if (gdefcore_entity_values(catalog_, NULL, GDEFCORE_VIEW_PUBLISHED, ids[i],
              strlen(ids[i]), "en", 2, "name", 4, &vals, &lens, &c) == GDEFCORE_OK) {
        if (c > 0 && lens[0] == strlen(name) && memcmp(vals[0], name, lens[0]) == 0) {
          memcpy(id, ids[i], strlen(ids[i]) + 1);
          have = true;
        }
        gdefcore_values_free(catalog_, vals, lens, c);
      }
    }
    gdefcore_ids_free(catalog_, ids, n);
    return have;
  }

  static void OneValue(GDEFCORE_Value * value, const char * field,
      const char ** slot, size_t * len_slot) {
    memset(value, 0, sizeof *value);
    value->size = sizeof *value;
    value->field = field;
    value->field_len = strlen(field);
    value->texts = slot;
    value->text_lens = len_slot;
    value->count = 1;
  }

  /* The page layout: @p body, then the regions core.page requires. */
  GDEFCORE_Result Layout(const std::string & body) {
    std::string full = body + kRegions;
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    const char * slots[3] = {"layout", full.c_str(), "core.page"};
    size_t lens[3] = {6, full.size(), 9};
    GDEFCORE_Value values[3];
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Result rc;
    if (!Find("core.template", "layout", id)) {
      rc = gdefcore_entity_create(catalog_, "core.template", 13, id, NULL);
      if (rc != GDEFCORE_OK) {
        return rc;
      }
    }
    OneValue(&values[0], "name", &slots[0], &lens[0]);
    OneValue(&values[1], "body", &slots[1], &lens[1]);
    OneValue(&values[2], "kind", &slots[2], &lens[2]);
    rc = gdefcore_changeset_prepare(catalog_, NULL, 0, &cs);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    rc = gdefcore_entity_save(cs, id, GDEFCORE_PUBLIC_ID_LEN, "en", 2, values, 3);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, "core.template", 13);
    }
    size_t n = 0;
    const char * r = gdefcore_changeset_refusal(cs, &n);
    refusal_.assign(r == NULL ? "" : r, n);
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  std::string Page(GDEFCORE_Result * rc = NULL, GDEFCORE_Request * request = NULL) {
    char * bytes = NULL;
    size_t n = 0;
    GDEFCORE_Result result = gdefcore_render_page(catalog_, NULL,
        request == NULL ? anon_ : request, "/", 1,
        GDEFCORE_RENDER_PAGE_FUEL, &bytes, &n);
    std::string page;
    if (rc != NULL) {
      *rc = result;
    }
    if (result == GDEFCORE_OK && bytes != NULL) {
      page.assign(bytes, n);
    }
    gdefcore_text_free(catalog_, bytes);
    return page;
  }

  /* The page in one tier, with what the JIT did. */
  std::string PageIn(int64_t threshold, GLTANG_JitStats * stats) {
    GLTANG_JitStats ignore;
    gdefcore_render_jit_take(&ignore);
    gdefcore_render_jit_threshold(threshold);
    GDEFCORE_Result rc;
    std::string page = Page(&rc);
    EXPECT_EQ(GDEFCORE_OK, rc);
    gdefcore_render_jit_take(stats);
    gdefcore_render_jit_threshold(-1);
    return page;
  }

  void InstallBank() {
    ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, gdefcore_module_manifest));
    ASSERT_EQ(GDEFCORE_OK, ModuleOp("bank", true)) << refusal_;
  }

  /* What a module's types must do, in both tiers: the same page, compiled code
   * entered, every operation on a module's value made from compiled code, and
   * no exit the page adds. One exit is not the page's and is measured on a
   * control page with no module value in it, rendered the same way: the
   * renderer's wrapper calls the page, and a template called from compiled
   * code is an exit in lang-tang. */
  void BothTiers() {
    GLTANG_JitStats control;
    ASSERT_EQ(GDEFCORE_OK, Layout(kControl)) << refusal_;
    std::string c = PageIn(1, &control);
    EXPECT_NE(std::string::npos, c.find("[control]")) << c;
    ASSERT_EQ(GDEFCORE_OK, Layout(kPage)) << refusal_;
    GLTANG_JitStats interp;
    GLTANG_JitStats compiled;
    std::string a = PageIn(0, &interp);
    std::string b = PageIn(1, &compiled);
    EXPECT_NE(std::string::npos, a.find(kExpected)) << a;
    EXPECT_EQ(a, b);
    EXPECT_EQ(0u, interp.functions_compiled);
    EXPECT_EQ(0u, interp.custom_calls);
    if (!gltang_jit_built()) {
      GTEST_SKIP() << "lang-tang was built without the JIT: one tier only";
    }
    EXPECT_GT(compiled.functions_compiled, 0u);
    EXPECT_GT(compiled.entries, 0u);
    /* Every value operation of show(): two names, the two can attributes
     * and their calls, rows.size, the iterator's begin and four steps, two
     * attributes for each of three rows, three +, ==, <, the truth of a
     * balance, and the prints of the values. */
    EXPECT_GE(compiled.custom_calls, 24u);
    EXPECT_GT(compiled.ic_hits, 0u);
    EXPECT_EQ(0u, compiled.request_leaves);
    EXPECT_EQ(0u, compiled.compile_failures);
    EXPECT_EQ(1u, control.deopts);
    EXPECT_EQ(control.deopts, compiled.deopts);
    EXPECT_EQ(control.exits_counted, compiled.exits_counted);
  }
};

TEST_F(TangTypes, AModulesTypesRenderTheSameInterpretedAndCompiled) {
  InstallBank();
  BothTiers();
}

TEST_F(TangTypes, TheNativeLoaderGivesTheSameTypes) {
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_native(host_,
      GDEFCORE_MODULE_BANK, GDEFCORE_MODULE_TRUST_FULL))
      << gdefcore_module_error(host_, NULL);
  ASSERT_EQ(GDEFCORE_OK, ModuleOp("bank", true)) << refusal_;
  BothTiers();
}

TEST_F(TangTypes, TheTypesAreEnumeratedAndLastWhileTheModuleIsEnabled) {
  const uint8_t tenant[] = {'t'};
  const GDEFCORE_Module_Declared_Type ** items = NULL;
  size_t n = 0;
  InstallBank();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_types(host_, tenant, 1, NULL, &items, &n));
  ASSERT_EQ(4u, n);
  std::vector<std::string> names;
  for (size_t i = 0; i < n; i++) {
    EXPECT_EQ(std::string("bank"), std::string(items[i]->module, items[i]->module_len));
    EXPECT_EQ(1u, items[i]->version);
    EXPECT_NE(nullptr, items[i]->type);
    names.push_back(std::string(items[i]->name, items[i]->name_len));
  }
  EXPECT_EQ((std::vector<std::string>{"bank_account", "bank_cursor", "bank_money",
                "bank_rows"}),
      names);
  EXPECT_EQ(3u, items[0]->slot_count);
  EXPECT_EQ(8u, items[2]->byte_count);
  gdefcore_module_declared_free(host_, items);
  ASSERT_EQ(GDEFCORE_OK, Layout(kPage)) << refusal_;
  EXPECT_NE(std::string::npos, Page().find(kExpected));
  /* Disabled: nothing is listed, and the template that uses it no longer
   * saves (its variables left the contract with the module). */
  ASSERT_EQ(GDEFCORE_OK, ModuleOp("bank", false)) << refusal_;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_types(host_, tenant, 1, NULL, &items, &n));
  EXPECT_EQ(0u, n);
  gdefcore_module_declared_free(host_, items);
  EXPECT_NE(GDEFCORE_OK, Layout(kPage));
  /* Enabled again: back. */
  ASSERT_EQ(GDEFCORE_OK, ModuleOp("bank", true)) << refusal_;
  EXPECT_NE(std::string::npos, Page().find(kExpected));
}

/* A provider finds its module's type from its call: the bank's money is made
 * by bank_money(), which looks bank_money up with gltang_call_find_type(). */
TEST_F(TangTypes, AProviderFindsItsModulesTypeFromTheCall) {
  InstallBank();
  ASSERT_EQ(GDEFCORE_OK,
      Layout("<% use bank.money as m; %>[<%= m %>]"));
  EXPECT_NE(std::string::npos, Page().find("[$2.50]"));
}

TEST_F(TangTypes, AValueProviderThatFailsIsNull) {
  int calls = 0;
  MakeOther("other", 0);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, OtherEntry));
  GDEFCORE_Module_Contribution c;
  memset(&c, 0, sizeof c);
  c.size = sizeof c;
  c.kind = "core.page";
  c.kind_len = 9;
  c.name = "other.v";
  c.name_len = 7;
  c.type = "value";
  c.type_len = 5;
  c.user = &calls;
  c.principal_free = 1;
  /* A value has a value provider and no scalar one, and the reverse. */
  c.provider = NULL;
  c.value_provider = NULL;
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_module_contribute(host_, "other", 5, &c));
  c.value_provider = FailingValue;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_contribute(host_, "other", 5, &c));
  ASSERT_EQ(GDEFCORE_OK, ModuleOp("other", true)) << refusal_;
  ASSERT_EQ(GDEFCORE_OK,
      Layout("<% use other.v as v; %>[<%= v == null %>]"));
  EXPECT_NE(std::string::npos, Page().find("[true]"));
  EXPECT_EQ(1, calls);
}

/* A value that answers true. */
extern "C" GDEFCORE_Result TrueValue(GDEFCORE_Request * request, void * user,
    GLTANG_NativeCall * call) {
  (void)request;
  (void)user;
  gltang_call_return_bool(call, true);
  return GDEFCORE_OK;
}

/* A value variable that is not principal_free marks the request it was read
 * for, as a scalar one does, and one that is leaves it alone. */
TEST_F(TangTypes, AValueMarksTheRequestUnlessItIsPrincipalFree) {
  const uint8_t tenant[] = {'t'};
  MakeOther("other", 0);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, OtherEntry));
  GDEFCORE_Module_Contribution c;
  memset(&c, 0, sizeof c);
  c.size = sizeof c;
  c.kind = "core.page";
  c.kind_len = 9;
  c.type = "value";
  c.type_len = 5;
  c.value_provider = TrueValue;
  c.name = "other.free";
  c.name_len = 10;
  c.principal_free = 1;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_contribute(host_, "other", 5, &c));
  c.name = "other.who";
  c.name_len = 9;
  c.principal_free = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_contribute(host_, "other", 5, &c));
  ASSERT_EQ(GDEFCORE_OK, ModuleOp("other", true)) << refusal_;
  const char * const pages[] = {"<% use other.free as v; %>[<%= v %>]",
      "<% use other.who as v; %>[<%= v %>]"};
  for (int i = 0; i < 2; i++) {
    SCOPED_TRACE(pages[i]);
    GDEFCORE_Request * request = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_request_create(tenant, 1, 0, 0, NULL, &request));
    ASSERT_EQ(GDEFCORE_OK, Layout(pages[i])) << refusal_;
    EXPECT_NE(std::string::npos, Page(NULL, request).find("[true]"));
    EXPECT_EQ(i == 1, gdefcore_request_principal_dependent(request) != 0);
    gdefcore_request_destroy(request);
  }
}

/* What the enable refuses, each named; and the control that enables. Each case
 * is its own module, `oN`, whose one type starts as `oN_x`. */
TEST_F(TangTypes, AnEnableRefusesATypeThatIsNotOneAndSaysWhich) {
  struct Case {
    const char * what;
    std::function<void(const std::string &)> make;
    std::function<std::string(const std::string &)> said;
  };
  static std::string names[16];
  static std::string spare[16];
  int slot = 0;
  const std::vector<Case> cases = {
      {"no descriptor", [](const std::string &) { g_other_types[0].descriptor = NULL; },
          [](const std::string &) { return std::string("Tang type 1 has no descriptor"); }},
      {"too small", [](const std::string &) { g_other_desc[0].header.size = 8; },
          [](const std::string &) { return std::string("Tang type 1 is refused by lang-tang"); }},
      {"bad name", [](const std::string &) { g_other_desc[0].header.name = "x-y"; },
          [](const std::string &) { return std::string("Tang type 1 is refused by lang-tang"); }},
      {"not under the module", [](const std::string &) { g_other_desc[0].header.name = "zz_x"; },
          [](const std::string & m) { return "Tang type 'zz_x' is not named " + m + "_<name>"; }},
      {"only the module's name",
          [&](const std::string & m) {
            spare[slot] = m + "_";
            g_other_desc[0].header.name = spare[slot].c_str();
          },
          [](const std::string & m) { return "is not named " + m + "_<name>"; }},
      {"not thread safe", [](const std::string &) { g_other_desc[0].header.flags &= ~(uint32_t)GRCORE_HOST_TYPE_THREAD_SAFE; },
          [](const std::string & m) { return "'" + m + "_x' is not thread_safe"; }},
      {"refused by lang-tang",
          [](const std::string &) { g_other_desc[0].header.slot_count = GLTANG_TYPE_SLOTS_MAX + 1; },
          [](const std::string &) { return std::string("Tang type 1 is refused by lang-tang"); }},
      {"twice",
          [](const std::string &) {
            g_other.ntypes = 2;
            g_other_types[1].size = sizeof g_other_types[1];
            g_other_types[1].descriptor = &g_other_desc[0];
          },
          [](const std::string & m) { return "Tang type '" + m + "_x' is declared twice"; }},
  };
  for (const Case & k : cases) {
    SCOPED_TRACE(k.what);
    names[slot] = "o" + std::to_string(slot);
    spare[15 - slot] = names[slot] + "_x";
    MakeOther(names[slot].c_str(), 1);
    g_other_desc[0] = Desc(spare[15 - slot].c_str());
    k.make(names[slot]);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, OtherEntry));
    EXPECT_NE(GDEFCORE_OK, ModuleOp(names[slot].c_str(), true));
    EXPECT_NE(std::string::npos, refusal_.find(k.said(names[slot]))) << refusal_;
    EXPECT_NE(std::string::npos, refusal_.find("Module " + names[slot])) << refusal_;
    slot += 1;
  }
  /* Control: a module of the same shape, well formed, enables. */
  MakeOther("good", 1);
  g_other_desc[0] = Desc("good_x");
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, OtherEntry));
  EXPECT_EQ(GDEFCORE_OK, ModuleOp("good", true)) << refusal_;
}

/* `a-b` and `a` can spell one type name; two enabled modules cannot both
 * declare it. */
TEST_F(TangTypes, TwoModulesCannotDeclareOneType) {
  static char first[] = "a-b";
  MakeOther(first, 1);
  g_other_desc[0] = Desc("a_b_x");
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, OtherEntry));
  ASSERT_EQ(GDEFCORE_OK, ModuleOp("a-b", true)) << refusal_;
  static char second[] = "a";
  MakeOther(second, 1);
  g_other_desc[0] = Desc("a_b_x");
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, OtherEntry));
  EXPECT_NE(GDEFCORE_OK, ModuleOp("a", true));
  EXPECT_NE(std::string::npos, refusal_.find("both declare Tang type 'a_b_x'")) << refusal_;
  /* Control: with the first disabled, the second enables. */
  ASSERT_EQ(GDEFCORE_OK, ModuleOp("a-b", false)) << refusal_;
  EXPECT_EQ(GDEFCORE_OK, ModuleOp("a", true)) << refusal_;
}

/* A call through an expression is refused, except a method of a module's
 * value reached by a name that is bound to nothing else. */
TEST_F(TangTypes, OnlyAModulesValueIsCalledThroughAnAttribute) {
  InstallBank();
  const char * const accepted[] = {
      "<% use bank.me as a; %><%= a.can(\"x\") %>",
      "<% use bank.rows as rows; for (r : rows) { %><%= r.can(\"x\") %><% } %>",
      "<% function f() { use bank.me as a; %><%= a.can(\"x\") %><% } f(); %>",
  };
  const char * const refused[] = {
      /* A parameter: the template cannot say what a caller passes. */
      "<% use bank.me as a; function f(p) { %><%= p.can(\"x\") %><% } f(a); %>",
      /* Bound to a value, then to something else. */
      "<% use bank.me as a; a = 3; %><%= a.can(\"x\") %>",
      /* A copy: the copy's name is assigned. */
      "<% use bank.me as a; b = a; %><%= b.can(\"x\") %>",
      /* A loop over a value whose name is rebound later. */
      "<% use bank.rows as rows; for (r : rows) { %><%= r.can(\"x\") %><% } rows = 1; %>",
      /* A loop over something else. */
      "<% for (r : [1]) { %><%= r.can(\"x\") %><% } %>",
      /* A parameter of the same name as a `use` in the body. */
      "<% function f(a) { use bank.me as a; %><%= a.can(\"x\") %><% } f(1); %>",
      /* A `global` of the name. */
      "<% use bank.me as a; global a = 1; %><%= a.can(\"x\") %>",
  };
  for (const char * page : accepted) {
    SCOPED_TRACE(page);
    EXPECT_EQ(GDEFCORE_OK, Layout(page)) << refusal_;
  }
  for (const char * page : refused) {
    SCOPED_TRACE(page);
    EXPECT_NE(GDEFCORE_OK, Layout(page));
    EXPECT_NE(std::string::npos, refusal_.find("A call must name its function"))
        << refusal_;
  }
}

/* AD-34: each struct here at exactly its own size. A module is installed
 * once under a name, so each probe makes a module of its own. */
TEST_F(TangTypes, TheStructsHereAreAcceptedAtOnlyTheirOwnSize) {
  /* A list: the manifest points into these strings, which must not move. */
  static std::list<std::string> names;
  static GDEFCORE_Module_Value_Provider table;
  static GDEFCORE_Module_Service service;
  static GDEFCORE_Module_Variable variable;
  static std::string vname;
  auto fresh = [](const char * stem) {
    names.push_back(stem + std::to_string(names.size()));
    return names.back().c_str();
  };
  auto type = [this, fresh](size_t size) {
    const char * name = fresh("sz");
    MakeOther(name, 1);
    names.push_back(std::string(name) + "_x");
    g_other_desc[0] = Desc(names.back().c_str());
    g_other_types[0].size = size;
    return gdefcore_module_install_guest(host_, OtherEntry) == GDEFCORE_OK;
  };
  /* A value provider's table is read when the module is enabled. */
  auto provider = [this, fresh](size_t size) {
    const char * name = fresh("vp");
    MakeOther(name, 0);
    memset(&table, 0, sizeof table);
    table.size = size;
    table.provider = FailingValue;
    vname = std::string(name) + ".v";
    memset(&service, 0, sizeof service);
    service.size = sizeof service;
    service.name = vname.c_str();
    service.name_len = vname.size();
    service.version = GDEFCORE_MODULE_VALUE_PROVIDER_VERSION;
    service.table = &table;
    memset(&variable, 0, sizeof variable);
    variable.size = sizeof variable;
    variable.kind = "core.page";
    variable.kind_len = 9;
    variable.name = vname.c_str();
    variable.name_len = vname.size();
    variable.type = "value";
    variable.type_len = 5;
    variable.provider = vname.c_str();
    variable.provider_len = vname.size();
    g_other.services = &service;
    g_other.nservices = 1;
    g_other.variables = &variable;
    g_other.nvariables = 1;
    return gdefcore_module_install_guest(host_, OtherEntry) == GDEFCORE_OK &&
           ModuleOp(name, true) == GDEFCORE_OK;
  };
  /* The core fills a declared type at the size it was built with. */
  auto declared = [this, fresh](size_t size) {
    const uint8_t tenant[] = {'t'};
    const char * name = fresh("dt");
    MakeOther(name, 1);
    names.push_back(std::string(name) + "_x");
    g_other_desc[0] = Desc(names.back().c_str());
    EXPECT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, OtherEntry));
    EXPECT_EQ(GDEFCORE_OK, ModuleOp(name, true)) << refusal_;
    const GDEFCORE_Module_Declared_Type ** items = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_module_types(host_, tenant, 1, NULL, &items, &n));
    bool filled = false;
    for (size_t i = 0; i < n; i++) {
      if (std::string(items[i]->module, items[i]->module_len) == name) {
        filled = items[i]->size == size;
      }
    }
    gdefcore_module_declared_free(host_, items);
    return filled;
  };
  size_structs::Run("tests/test_tangtypes.cpp",
      {{"GDEFCORE_Module_Type", type}, {"GDEFCORE_Module_Value_Provider", provider},
          {"GDEFCORE_Module_Declared_Type", declared}});
}

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
