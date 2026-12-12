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
 * A module that defines Tang value types, built two ways as the example module
 * is: this file is a native shared library the loader opens, and the type
 * tests compile the same translation unit in and install its entry as a guest.
 *
 * `bank` defines four types through lang-tang's descriptor contract (type.h):
 *  - `bank_money`: eight raw bytes of cents. `+` with an integer (either side,
 *    so `3 + money` reaches it reflected) or another money, `==` and `<` with
 *    another money, its text `$1.50`, and truthiness (zero is false).
 *  - `bank_account`: slots for a name, a balance (a money) and an array of
 *    roles. `a.name`, `a.balance`, and `a.can("edit")`, a native bound to the
 *    account. Its text is its name.
 *  - `bank_rows`: a slot holding an array of accounts. `for (r : rows)` starts
 *    a `bank_cursor`; `rows.size` is the count.
 *  - `bank_cursor`: the iterator, its index in eight raw bytes.
 *
 * Every type finds the others through gltang_call_find_type(), per call; nothing
 * of a registry is kept in `user`. Its template variables are `value`s:
 * `bank.me`, `bank.guest`, `bank.rows` and `bank.money`.
 */

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/lang-tang/library.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BANK_STR2(x) #x
#define BANK_STR(x) BANK_STR2(x)

#if defined(_WIN32) || defined(__CYGWIN__)
#define BANK_EXPORT __declspec(dllexport)
#else
#define BANK_EXPORT __attribute__((visibility("default")))
#endif

#define BANK_TEXT GLTANG_UNICODE_STRING_TYPE_HTML_ATTRIBUTE

enum { kAccName = 0, kAccBalance = 1, kAccRoles = 2 };

static int bank_text_is(const GLTANG_NativeCall * call, GLTANG_Handle h,
    const char * want) {
  size_t n = 0;
  const char * t;
  if (gltang_handle_kind(call, h) != GLTANG_KIND_STRING) {
    return 0;
  }
  t = gltang_handle_text(call, h, &n);
  return t != NULL && n == strlen(want) && memcmp(t, want, n) == 0;
}

/* A new money of @p cents, or 0 when the type is not attached or memory is
 * refused (the caller then fails the operation). */
static int bank_money_make(GLTANG_NativeCall * call, int64_t cents,
    GLTANG_Handle * out) {
  const GLTANG_Type * type = gltang_call_find_type(call, "bank_money", 1);
  return type != NULL && gltang_handle_make_custom(call, type, out) == GLTANG_OK &&
      gltang_handle_custom_write_bytes(call, *out, 0, &cents, sizeof cents) ==
          GLTANG_OK;
}

/* The cents of a money, or 0 when @p h is not one. */
static int bank_money_cents(GLTANG_NativeCall * call, GLTANG_Handle h,
    int64_t * cents) {
  const GLTANG_Type * type = gltang_handle_custom_type(call, h);
  return type != NULL && strcmp(gltang_type_name(type), "bank_money") == 0 &&
      gltang_handle_custom_read_bytes(call, h, 0, cents, sizeof *cents) ==
          GLTANG_OK;
}

/* ------------------------------------------------------------- money */

static GLTANG_OpStatus money_add(GLTANG_NativeCall * call, void * user,
    GLTANG_Handle self, GLTANG_Handle other, bool self_is_lhs,
    bool is_assignment) {
  int64_t a = 0;
  int64_t b = 0;
  GLTANG_Handle out;
  (void)user;
  (void)self_is_lhs;
  (void)is_assignment;
  if (!bank_money_cents(call, self, &a)) {
    return GLTANG_OP_ERROR;
  }
  if (gltang_handle_kind(call, other) == GLTANG_KIND_INTEGER) {
    b = gltang_handle_integer(call, other) * 100;
  } else if (!bank_money_cents(call, other, &b)) {
    return GLTANG_OP_DECLINE;
  }
  if (!bank_money_make(call, a + b, &out)) {
    return GLTANG_OP_ERROR;
  }
  gltang_call_return_handle(call, out);
  return GLTANG_OP_OK;
}

static GLTANG_OpStatus money_compare(GLTANG_NativeCall * call,
    GLTANG_Handle self, GLTANG_Handle other, bool self_is_lhs, int less) {
  int64_t a = 0;
  int64_t b = 0;
  if (!bank_money_cents(call, self, &a) || !bank_money_cents(call, other, &b)) {
    return GLTANG_OP_DECLINE;
  }
  if (!self_is_lhs) {
    int64_t t = a;
    a = b;
    b = t;
  }
  gltang_call_return_bool(call, less ? a < b : a == b);
  return GLTANG_OP_OK;
}

static GLTANG_OpStatus money_less(GLTANG_NativeCall * call, void * user,
    GLTANG_Handle self, GLTANG_Handle other, bool self_is_lhs) {
  (void)user;
  return money_compare(call, self, other, self_is_lhs, 1);
}

static GLTANG_OpStatus money_equal(GLTANG_NativeCall * call, void * user,
    GLTANG_Handle self, GLTANG_Handle other, bool self_is_lhs) {
  (void)user;
  return money_compare(call, self, other, self_is_lhs, 0);
}

static GLTANG_OpStatus money_truthy(GLTANG_NativeCall * call, void * user,
    GLTANG_Handle self, bool * out_truthy) {
  int64_t a = 0;
  (void)user;
  if (!bank_money_cents(call, self, &a)) {
    return GLTANG_OP_ERROR;
  }
  *out_truthy = a != 0;
  return GLTANG_OP_OK;
}

static GLTANG_OpStatus money_to_string(GLTANG_NativeCall * call, void * user,
    GLTANG_Handle self) {
  int64_t a = 0;
  char text[48];
  int n;
  (void)user;
  if (!bank_money_cents(call, self, &a)) {
    return GLTANG_OP_ERROR;
  }
  n = snprintf(text, sizeof text, "%s$%lld.%02lld", a < 0 ? "-" : "",
      (long long)((a < 0 ? -a : a) / 100), (long long)((a < 0 ? -a : a) % 100));
  gltang_call_return_string(call, text, (size_t)n, BANK_TEXT);
  return GLTANG_OP_OK;
}

/* ----------------------------------------------------------- account */

/* `account.can(role)`: a native bound to the account. */
static bool account_can(GLTANG_NativeCall * call, void * user) {
  GLTANG_Handle self;
  GLTANG_Handle role;
  GLTANG_Handle roles;
  size_t i;
  size_t n;
  (void)user;
  if (gltang_call_bound(call, &self) != GLTANG_OK ||
      gltang_call_arg(call, 0, &role) != GLTANG_OK ||
      gltang_handle_kind(call, role) != GLTANG_KIND_STRING ||
      gltang_handle_custom_slot_get(call, self, kAccRoles, &roles) !=
          GLTANG_OK) {
    gltang_call_return_bool(call, false);
    return true;
  }
  n = gltang_handle_array_length(call, roles);
  for (i = 0; i < n; i++) {
    GLTANG_Handle r;
    size_t want_n = 0;
    size_t got_n = 0;
    const char * want;
    const char * got;
    if (gltang_handle_array_get(call, roles, i, &r) != GLTANG_OK) {
      break;
    }
    want = gltang_handle_text(call, role, &want_n);
    got = gltang_handle_text(call, r, &got_n);
    if (want != NULL && got != NULL && want_n == got_n &&
        memcmp(want, got, got_n) == 0) {
      gltang_call_return_bool(call, true);
      return true;
    }
  }
  gltang_call_return_bool(call, false);
  return true;
}

static GLTANG_OpStatus account_get(GLTANG_NativeCall * call, void * user,
    GLTANG_Handle self, GLTANG_Handle name) {
  GLTANG_Handle out;
  (void)user;
  if (bank_text_is(call, name, "name") || bank_text_is(call, name, "balance")) {
    size_t slot = bank_text_is(call, name, "name") ? kAccName : kAccBalance;
    if (gltang_handle_custom_slot_get(call, self, slot, &out) != GLTANG_OK) {
      return GLTANG_OP_ERROR;
    }
    gltang_call_return_handle(call, out);
    return GLTANG_OP_OK;
  }
  if (bank_text_is(call, name, "can")) {
    if (gltang_handle_make_native(call, account_can, NULL, self, &out) !=
        GLTANG_OK) {
      return GLTANG_OP_ERROR;
    }
    gltang_call_return_handle(call, out);
    return GLTANG_OP_OK;
  }
  return GLTANG_OP_DECLINE;
}

static GLTANG_OpStatus account_to_string(GLTANG_NativeCall * call, void * user,
    GLTANG_Handle self) {
  GLTANG_Handle name;
  (void)user;
  if (gltang_handle_custom_slot_get(call, self, kAccName, &name) != GLTANG_OK) {
    return GLTANG_OP_ERROR;
  }
  gltang_call_return_handle(call, name);
  return GLTANG_OP_OK;
}

/* -------------------------------------------------------- rows, cursor */

static GLTANG_OpStatus rows_begin(GLTANG_NativeCall * call, void * user,
    GLTANG_Handle self) {
  const GLTANG_Type * type = gltang_call_find_type(call, "bank_cursor", 1);
  GLTANG_Handle list;
  GLTANG_Handle cursor;
  (void)user;
  if (type == NULL ||
      gltang_handle_custom_slot_get(call, self, 0, &list) != GLTANG_OK ||
      gltang_handle_make_custom(call, type, &cursor) != GLTANG_OK ||
      gltang_handle_custom_slot_set(call, cursor, 0, list) != GLTANG_OK) {
    return GLTANG_OP_ERROR;
  }
  gltang_call_return_handle(call, cursor);
  return GLTANG_OP_OK;
}

static GLTANG_OpStatus rows_get(GLTANG_NativeCall * call, void * user,
    GLTANG_Handle self, GLTANG_Handle name) {
  GLTANG_Handle list;
  (void)user;
  if (!bank_text_is(call, name, "size")) {
    return GLTANG_OP_DECLINE;
  }
  if (gltang_handle_custom_slot_get(call, self, 0, &list) != GLTANG_OK) {
    return GLTANG_OP_ERROR;
  }
  gltang_call_return_integer(call,
      (int64_t)gltang_handle_array_length(call, list));
  return GLTANG_OP_OK;
}

static GLTANG_OpStatus cursor_next(GLTANG_NativeCall * call, void * user,
    GLTANG_Handle self) {
  GLTANG_Handle list;
  GLTANG_Handle item;
  uint64_t at = 0;
  (void)user;
  if (gltang_handle_custom_read_bytes(call, self, 0, &at, sizeof at) !=
          GLTANG_OK ||
      gltang_handle_custom_slot_get(call, self, 0, &list) != GLTANG_OK) {
    return GLTANG_OP_ERROR;
  }
  if (at >= gltang_handle_array_length(call, list)) {
    return GLTANG_OP_DONE;
  }
  if (gltang_handle_array_get(call, list, (size_t)at, &item) != GLTANG_OK) {
    return GLTANG_OP_ERROR;
  }
  at += 1;
  if (gltang_handle_custom_write_bytes(call, self, 0, &at, sizeof at) !=
      GLTANG_OK) {
    return GLTANG_OP_ERROR;
  }
  gltang_call_return_handle(call, item);
  return GLTANG_OP_OK;
}

/* ------------------------------------------------------- the variables */

static int bank_account_make(GLTANG_NativeCall * call, const char * name,
    int64_t cents, const char * const * roles, size_t nroles,
    GLTANG_Handle * out) {
  const GLTANG_Type * type = gltang_call_find_type(call, "bank_account", 1);
  GLTANG_Handle text;
  GLTANG_Handle money;
  GLTANG_Handle list;
  size_t i;
  if (type == NULL || gltang_handle_make_custom(call, type, out) != GLTANG_OK ||
      gltang_handle_make_string(call, name, strlen(name), BANK_TEXT, &text) !=
          GLTANG_OK ||
      gltang_handle_custom_slot_set(call, *out, kAccName, text) != GLTANG_OK ||
      !bank_money_make(call, cents, &money) ||
      gltang_handle_custom_slot_set(call, *out, kAccBalance, money) !=
          GLTANG_OK ||
      gltang_handle_make_array(call, nroles, &list) != GLTANG_OK) {
    return 0;
  }
  for (i = 0; i < nroles; i++) {
    GLTANG_Handle r;
    if (gltang_handle_make_string(call, roles[i], strlen(roles[i]), BANK_TEXT,
            &r) != GLTANG_OK ||
        gltang_handle_array_push(call, list, r) != GLTANG_OK) {
      return 0;
    }
  }
  return gltang_handle_custom_slot_set(call, *out, kAccRoles, list) ==
      GLTANG_OK;
}

static const char * const kEditor[] = {"view", "edit"};
static const char * const kViewer[] = {"view"};

static GDEFCORE_Result bank_me(GDEFCORE_Request * request, void * user,
    GLTANG_NativeCall * call) {
  GLTANG_Handle a;
  (void)request;
  (void)user;
  if (!bank_account_make(call, "Ann <admin>", 1050, kEditor, 2, &a)) {
    return GDEFCORE_ERR_OOM;
  }
  gltang_call_return_handle(call, a);
  return GDEFCORE_OK;
}

static GDEFCORE_Result bank_guest(GDEFCORE_Request * request, void * user,
    GLTANG_NativeCall * call) {
  GLTANG_Handle a;
  (void)request;
  (void)user;
  if (!bank_account_make(call, "Gus", 0, kViewer, 1, &a)) {
    return GDEFCORE_ERR_OOM;
  }
  gltang_call_return_handle(call, a);
  return GDEFCORE_OK;
}

static GDEFCORE_Result bank_rows(GDEFCORE_Request * request, void * user,
    GLTANG_NativeCall * call) {
  static const char * const kNames[] = {"Ann", "Bo & Co", "Cy"};
  const GLTANG_Type * type = gltang_call_find_type(call, "bank_rows", 1);
  GLTANG_Handle list;
  GLTANG_Handle rows;
  size_t i;
  (void)request;
  (void)user;
  if (type == NULL || gltang_handle_make_array(call, 3, &list) != GLTANG_OK) {
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; i < 3; i++) {
    GLTANG_Handle a;
    if (!bank_account_make(call, kNames[i], (int64_t)(i + 1) * 125, kViewer, 1,
            &a) ||
        gltang_handle_array_push(call, list, a) != GLTANG_OK) {
      return GDEFCORE_ERR_OOM;
    }
  }
  if (gltang_handle_make_custom(call, type, &rows) != GLTANG_OK ||
      gltang_handle_custom_slot_set(call, rows, 0, list) != GLTANG_OK) {
    return GDEFCORE_ERR_OOM;
  }
  gltang_call_return_handle(call, rows);
  return GDEFCORE_OK;
}

static GDEFCORE_Result bank_money(GDEFCORE_Request * request, void * user,
    GLTANG_NativeCall * call) {
  GLTANG_Handle m;
  (void)request;
  (void)user;
  if (!bank_money_make(call, 250, &m)) {
    return GDEFCORE_ERR_OOM;
  }
  gltang_call_return_handle(call, m);
  return GDEFCORE_OK;
}

/* ---------------------------------------------------------- manifest */

static GLTANG_TypeDescriptor g_money = GLTANG_TYPE_DESCRIPTOR_INIT;
static GLTANG_TypeDescriptor g_account = GLTANG_TYPE_DESCRIPTOR_INIT;
static GLTANG_TypeDescriptor g_rows = GLTANG_TYPE_DESCRIPTOR_INIT;
static GLTANG_TypeDescriptor g_cursor = GLTANG_TYPE_DESCRIPTOR_INIT;

static GDEFCORE_Module_Type g_types[4];

static const GDEFCORE_Module_Value_Provider kMe = {
    sizeof(GDEFCORE_Module_Value_Provider), bank_me, NULL};
static const GDEFCORE_Module_Value_Provider kGuest = {
    sizeof(GDEFCORE_Module_Value_Provider), bank_guest, NULL};
static const GDEFCORE_Module_Value_Provider kRows = {
    sizeof(GDEFCORE_Module_Value_Provider), bank_rows, NULL};
static const GDEFCORE_Module_Value_Provider kMoney = {
    sizeof(GDEFCORE_Module_Value_Provider), bank_money, NULL};

#define BS(s) s, sizeof s - 1

static const GDEFCORE_Module_Service kServices[] = {
    {sizeof(GDEFCORE_Module_Service), BS("bank.me"),
        GDEFCORE_MODULE_VALUE_PROVIDER_VERSION, &kMe},
    {sizeof(GDEFCORE_Module_Service), BS("bank.guest"),
        GDEFCORE_MODULE_VALUE_PROVIDER_VERSION, &kGuest},
    {sizeof(GDEFCORE_Module_Service), BS("bank.rows"),
        GDEFCORE_MODULE_VALUE_PROVIDER_VERSION, &kRows},
    {sizeof(GDEFCORE_Module_Service), BS("bank.money"),
        GDEFCORE_MODULE_VALUE_PROVIDER_VERSION, &kMoney}};

static const GDEFCORE_Module_Variable kVariables[] = {
    {sizeof(GDEFCORE_Module_Variable), BS("core.page"), BS("bank.me"),
        BS("value"), BS("The account of the page."), BS("bank.me"), 1},
    {sizeof(GDEFCORE_Module_Variable), BS("core.page"), BS("bank.guest"),
        BS("value"), BS("A guest account."), BS("bank.guest"), 1},
    {sizeof(GDEFCORE_Module_Variable), BS("core.page"), BS("bank.rows"),
        BS("value"), BS("Every account."), BS("bank.rows"), 1},
    {sizeof(GDEFCORE_Module_Variable), BS("core.page"), BS("bank.money"),
        BS("value"), BS("An amount."), BS("bank.money"), 1}};

static const char kBankToken[] = BANK_STR(GHOTIIO_DEFCORE_NAME);

static GDEFCORE_Module_Manifest g_bank;

/* Filled at each call, to the same values: C has no designated initialiser
 * C++ accepts for these, and a positional one of every member is unreadable. */
BANK_EXPORT const GDEFCORE_Module_Manifest * gdefcore_module_manifest(void) {
  g_money.header.name = "bank_money";
  g_money.header.version = 1;
  g_money.header.byte_count = sizeof(int64_t);
  g_money.header.flags |= GRCORE_HOST_TYPE_THREAD_SAFE;
  g_money.table.add = money_add;
  g_money.table.less = money_less;
  g_money.table.equal = money_equal;
  g_money.table.truthy = money_truthy;
  g_money.table.to_string = money_to_string;

  g_account.header.name = "bank_account";
  g_account.header.version = 1;
  g_account.header.slot_count = 3;
  g_account.header.flags |= GRCORE_HOST_TYPE_THREAD_SAFE;
  g_account.table.attribute_get = account_get;
  g_account.table.to_string = account_to_string;

  g_rows.header.name = "bank_rows";
  g_rows.header.version = 1;
  g_rows.header.slot_count = 1;
  g_rows.header.flags |= GRCORE_HOST_TYPE_THREAD_SAFE;
  g_rows.table.attribute_get = rows_get;
  g_rows.table.iterator_begin = rows_begin;

  g_cursor.header.name = "bank_cursor";
  g_cursor.header.version = 1;
  g_cursor.header.slot_count = 1;
  g_cursor.header.byte_count = sizeof(uint64_t);
  g_cursor.header.flags |= GRCORE_HOST_TYPE_THREAD_SAFE;
  g_cursor.table.iterator_next = cursor_next;

  g_types[0].size = sizeof g_types[0];
  g_types[0].descriptor = &g_money;
  g_types[1].size = sizeof g_types[1];
  g_types[1].descriptor = &g_account;
  g_types[2].size = sizeof g_types[2];
  g_types[2].descriptor = &g_rows;
  g_types[3].size = sizeof g_types[3];
  g_types[3].descriptor = &g_cursor;

  memset(&g_bank, 0, sizeof g_bank);
  g_bank.size = sizeof g_bank;
  g_bank.core_token = kBankToken;
  g_bank.core_token_len = sizeof kBankToken - 1;
  g_bank.name = "bank";
  g_bank.name_len = 4;
  g_bank.label = "Bank";
  g_bank.label_len = 4;
  g_bank.services = kServices;
  g_bank.nservices = sizeof kServices / sizeof kServices[0];
  g_bank.variables = kVariables;
  g_bank.nvariables = sizeof kVariables / sizeof kVariables[0];
  g_bank.schema_version = 1;
  g_bank.types = g_types;
  g_bank.ntypes = 4;
  return &g_bank;
}

#ifdef __cplusplus
}
#endif
