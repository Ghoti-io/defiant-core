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
 * Template kinds, their layered contracts, and the validator.
 *
 * The validator reads the syntax tree through lang-tang's installed `ast/`
 * headers: it walks the public node structs itself, because the library's own
 * walk gives a callback no scope, no parent and no way to skip a function
 * body, and does not descend into a map literal's pairs. The walk keeps its
 * own stack on the heap, since the parser accepts a tree deeper than a
 * recursive walk can be sure of descending. A node whose
 * class it does not know is refused, never skipped, so a construct the
 * validator cannot see through cannot pass.
 */

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/template.h>
#include <ghoti.io/defiant-core/access.h>
#include <ghoti.io/defiant-core/asset.h>

#include "template_internal.h"
#include "../view/viewdef_internal.h"

#include <ghoti.io/cutil/fiber.h>
#include <ghoti.io/cutil/memory.h>
#include <ghoti.io/lang-tang/parse.h>
#include <ghoti.io/lang-tang/ast/astNodeAll.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEMPLATE_SIDE_STACK ((size_t)4194304)
#define TEMPLATE_MAX_ISSUES 64u
#define TEMPLATE_MAX_ID 256u

/* The word the plain-text lint also looks for (defiant-test lint.c). */
static const char kMarker[] = GDEFCORE_TEMPLATE_MARKER;
/* The name the render plumbing keeps for itself. */
static const char kReserved[] = "pane";

/*
 * Small helpers
 */

static int span_eq(const char * a, size_t an, const char * b, size_t bn) {
  return an == bn && (an == 0 || memcmp(a, b, an) == 0);
}

static char * dup_span(const char * s, size_t n) {
  char * p = (char *)malloc(n + 1);
  if (p == NULL) {
    return NULL;
  }
  if (n > 0) {
    memcpy(p, s, n);
  }
  p[n] = '\0';
  return p;
}

static int has_word(const char * s, size_t n, const char * w) {
  size_t m = strlen(w);
  size_t i;
  if (m == 0 || m > n) {
    return 0;
  }
  for (i = 0; i + m <= n; i++) {
    if (memcmp(s + i, w, m) == 0) {
      return 1;
    }
  }
  return 0;
}

static int type_code(const char * s, size_t n) {
  static const struct {
    const char * name;
    int code;
  } kTypes[] = {{"text", GDEFCORE_TEMPLATE_TEXT},
      {"markup", GDEFCORE_TEMPLATE_MARKUP}, {"number", GDEFCORE_TEMPLATE_NUMBER},
      {"list", GDEFCORE_TEMPLATE_LIST}, {"entity", GDEFCORE_TEMPLATE_ENTITY},
      {"structure", GDEFCORE_TEMPLATE_STRUCTURE},
      {"value", GDEFCORE_TEMPLATE_VALUE}};
  size_t i;
  for (i = 0; i < sizeof kTypes / sizeof kTypes[0]; i++) {
    if (span_eq(s, n, kTypes[i].name, strlen(kTypes[i].name))) {
      return kTypes[i].code;
    }
  }
  return 0;
}

/*
 * Reading entities
 */

static GDEFCORE_Result read_texts(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * cs, int view, const char * id, const char * field,
    char *** texts, size_t ** lens, size_t * n) {
  return gdefcore_entity_values(catalog, cs, view, id, strlen(id), "en", 2,
      field, strlen(field), texts, lens, n);
}

/* The first value of a field as a malloc'd copy. ERR_INVALID when absent. */
static GDEFCORE_Result read_one(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * cs, int view, const char * id, const char * field,
    char ** out, size_t * out_len) {
  char ** texts = NULL;
  size_t * lens = NULL;
  size_t n = 0;
  GDEFCORE_Result rc = read_texts(catalog, cs, view, id, field, &texts, &lens, &n);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (n == 0) {
    gdefcore_values_free(catalog, texts, lens, n);
    return GDEFCORE_ERR_INVALID;
  }
  *out = dup_span(texts[0], lens[0]);
  *out_len = lens[0];
  gdefcore_values_free(catalog, texts, lens, n);
  return *out == NULL ? GDEFCORE_ERR_OOM : GDEFCORE_OK;
}

/* The id of the entity of @p type whose name field is @p name. */
static GDEFCORE_Result find_named(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * cs, const char * type, const char * name,
    size_t name_len, char id[GDEFCORE_PUBLIC_ID_LEN + 1]) {
  char ** ids = NULL;
  size_t count = 0;
  size_t i;
  int found = 0;
  GDEFCORE_Result rc =
      gdefcore_entity_ids(catalog, type, strlen(type), &ids, &count);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  for (i = 0; i < count && !found; i++) {
    char * got = NULL;
    size_t got_len = 0;
    if (strlen(ids[i]) != GDEFCORE_PUBLIC_ID_LEN) {
      continue;
    }
    rc = read_one(catalog, cs, GDEFCORE_VIEW_PUBLISHED, ids[i], "name", &got,
        &got_len);
    if (rc == GDEFCORE_OK) {
      if (span_eq(got, got_len, name, name_len)) {
        memcpy(id, ids[i], GDEFCORE_PUBLIC_ID_LEN + 1);
        found = 1;
      }
      free(got);
    } else if (rc == GDEFCORE_ERR_OOM) {
      gdefcore_ids_free(catalog, ids, count);
      return rc;
    }
  }
  gdefcore_ids_free(catalog, ids, count);
  /* An entity the changeset makes is not one of the type's yet (its id is
   * reserved by a draft until the apply, story S6b): the changeset names it. */
  for (i = 0; cs != NULL && !found && i < gdefcore_changeset_touched_count(cs);
       i++) {
    const char * tid = NULL;
    size_t tid_len = 0;
    const char * ttype = NULL;
    size_t ttype_len = 0;
    char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
    char * got = NULL;
    size_t got_len = 0;
    if (gdefcore_changeset_touched_at(cs, i, &tid, &tid_len, &ttype, &ttype_len,
            NULL) != GDEFCORE_OK ||
        !span_eq(ttype, ttype_len, type, strlen(type)) ||
        tid_len != GDEFCORE_PUBLIC_ID_LEN) {
      continue;
    }
    memcpy(canon, tid, tid_len);
    canon[tid_len] = '\0';
    rc = read_one(catalog, cs, GDEFCORE_VIEW_PUBLISHED, canon, "name", &got,
        &got_len);
    if (rc == GDEFCORE_OK) {
      if (span_eq(got, got_len, name, name_len)) {
        memcpy(id, canon, GDEFCORE_PUBLIC_ID_LEN + 1);
        found = 1;
      }
      free(got);
    } else if (rc == GDEFCORE_ERR_OOM) {
      return rc;
    }
  }
  return found ? GDEFCORE_OK : GDEFCORE_ERR_INVALID;
}

/*
 * Contracts
 */

void gdefcore_template_contract_close(GDEFCORE_Contract * c) {
  size_t i;
  if (c == NULL) {
    return;
  }
  for (i = 0; i < c->nvars; i++) {
    free(c->vars[i].name);
    free(c->vars[i].description);
  }
  for (i = 0; i < c->nfns; i++) {
    free(c->fns[i].name);
  }
  free(c->vars);
  free(c->fns);
  free(c->kind);
  free(c);
}

static const GDEFCORE_CVar * cvar_find(const GDEFCORE_Contract * c,
    const char * name, size_t n) {
  size_t i;
  for (i = 0; i < c->nvars; i++) {
    if (span_eq(c->vars[i].name, c->vars[i].name_len, name, n)) {
      return &c->vars[i];
    }
  }
  return NULL;
}

static const GDEFCORE_CFn * cfn_find(const GDEFCORE_Contract * c,
    const char * name, size_t n) {
  size_t i;
  for (i = 0; i < c->nfns; i++) {
    if (span_eq(c->fns[i].name, c->fns[i].name_len, name, n)) {
      return &c->fns[i];
    }
  }
  return NULL;
}

static GDEFCORE_Result cvar_add(GDEFCORE_Contract * c, const char * name,
    size_t name_len, int type, const char * desc, size_t desc_len,
    const GDEFCORE_Module_Contributed * contributed) {
  GDEFCORE_CVar * v;
  if (c->nvars == c->cap_vars) {
    size_t cap = c->cap_vars == 0 ? 8 : c->cap_vars * 2;
    GDEFCORE_CVar * next = (GDEFCORE_CVar *)realloc(c->vars, cap * sizeof *next);
    if (next == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    c->vars = next;
    c->cap_vars = cap;
  }
  v = &c->vars[c->nvars];
  v->name = dup_span(name, name_len);
  v->name_len = name_len;
  v->type = type;
  v->description = dup_span(desc, desc_len);
  v->description_len = desc_len;
  v->contributed = contributed;
  if (v->name == NULL || v->description == NULL) {
    free(v->name);
    free(v->description);
    return GDEFCORE_ERR_OOM;
  }
  c->nvars += 1;
  return GDEFCORE_OK;
}

static GDEFCORE_Result cfn_add(GDEFCORE_Contract * c, const char * name,
    size_t name_len, int arity) {
  GDEFCORE_CFn * f;
  if (c->nfns == c->cap_fns) {
    size_t cap = c->cap_fns == 0 ? 8 : c->cap_fns * 2;
    GDEFCORE_CFn * next = (GDEFCORE_CFn *)realloc(c->fns, cap * sizeof *next);
    if (next == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    c->fns = next;
    c->cap_fns = cap;
  }
  f = &c->fns[c->nfns];
  f->name = dup_span(name, name_len);
  f->name_len = name_len;
  f->arity = arity;
  if (f->name == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  c->nfns += 1;
  return GDEFCORE_OK;
}

/*
 * A Tang identifier: letters, digits and underscore, not starting with a
 * digit. @p dotted allows `a.b`, which is how a module's variables are named
 * and how a kind a module owns can name its own.
 */
static int name_shape(const char * s, size_t n, int dotted) {
  size_t i;
  int start = 1;
  if (n == 0 || n > 64) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    char ch = s[i];
    if (ch == '.' && dotted && !start && i + 1 < n) {
      start = 1;
      continue;
    }
    if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' ||
            (!start && ch >= '0' && ch <= '9'))) {
      return 0;
    }
    start = 0;
  }
  return 1;
}

static int ident_ok(const char * s, size_t n) {
  return name_shape(s, n, 0);
}

static int path_ok(const char * s, size_t n) {
  return name_shape(s, n, 1);
}

static void say(char ** out_message, const char * fmt, ...) {
  char buf[512];
  va_list ap;
  if (out_message == NULL) {
    return;
  }
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  *out_message = dup_span(buf, strlen(buf));
}

/* Split off the next space-separated word of line; the rest follows it. */
static int next_word(const char ** p, const char * end, const char ** w,
    size_t * n) {
  while (*p < end && **p == ' ') {
    *p += 1;
  }
  if (*p >= end) {
    return 0;
  }
  *w = *p;
  while (*p < end && **p != ' ') {
    *p += 1;
  }
  *n = (size_t)(*p - *w);
  return 1;
}

/* Parse the base variables and functions of the stored kind. */
static GDEFCORE_Result load_base(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * cs, const char * id, GDEFCORE_Contract * c,
    char ** out_message) {
  char ** texts = NULL;
  size_t * lens = NULL;
  size_t n = 0;
  size_t i;
  GDEFCORE_Result rc;
  rc = read_texts(catalog, cs, GDEFCORE_VIEW_PUBLISHED, id, "variables", &texts,
      &lens, &n);
  if (rc != GDEFCORE_OK && rc != GDEFCORE_ERR_INVALID) {
    return rc;
  }
  for (i = 0; rc == GDEFCORE_OK && i < n; i++) {
    const char * p = texts[i];
    const char * end = texts[i] + lens[i];
    const char * name;
    const char * type;
    size_t name_n = 0;
    size_t type_n = 0;
    int code;
    if (!next_word(&p, end, &name, &name_n) ||
        !next_word(&p, end, &type, &type_n) || !path_ok(name, name_n) ||
        (code = type_code(type, type_n)) == 0 ||
        span_eq(name, name_n, kReserved, sizeof kReserved - 1)) {
      say(out_message,
          "Template kind %s: variable %zu is malformed (name, type, description).",
          c->kind, i + 1);
      gdefcore_values_free(catalog, texts, lens, n);
      return GDEFCORE_ERR_FORMAT;
    }
    while (p < end && *p == ' ') {
      p++;
    }
    if (cvar_find(c, name, name_n) != NULL) {
      say(out_message, "Template kind %s declares the variable %.*s twice.",
          c->kind, (int)name_n, name);
      gdefcore_values_free(catalog, texts, lens, n);
      return GDEFCORE_ERR_FORMAT;
    }
    rc = cvar_add(c, name, name_n, code, p, (size_t)(end - p), NULL);
  }
  gdefcore_values_free(catalog, texts, lens, n);
  if (rc == GDEFCORE_ERR_INVALID) {
    rc = GDEFCORE_OK;
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  texts = NULL;
  lens = NULL;
  n = 0;
  rc = read_texts(catalog, cs, GDEFCORE_VIEW_PUBLISHED, id, "functions", &texts,
      &lens, &n);
  if (rc != GDEFCORE_OK && rc != GDEFCORE_ERR_INVALID) {
    return rc;
  }
  for (i = 0; rc == GDEFCORE_OK && i < n; i++) {
    const char * p = texts[i];
    const char * end = texts[i] + lens[i];
    const char * name;
    const char * arity;
    size_t name_n = 0;
    size_t arity_n = 0;
    int value = 0;
    size_t k;
    int ok = next_word(&p, end, &name, &name_n) &&
             next_word(&p, end, &arity, &arity_n) && ident_ok(name, name_n) &&
             !span_eq(name, name_n, kReserved, sizeof kReserved - 1) &&
             arity_n > 0 && arity_n <= 4;
    if (ok && span_eq(arity, arity_n, "any", 3)) {
      value = GDEFCORE_TEMPLATE_ARITY_ANY;
    } else if (ok) {
      for (k = 0; k < arity_n; k++) {
        if (arity[k] < '0' || arity[k] > '9') {
          ok = 0;
          break;
        }
        value = value * 10 + (arity[k] - '0');
      }
    }
    if (!ok || cvar_find(c, name, name_n) != NULL ||
        cfn_find(c, name, name_n) != NULL) {
      say(out_message,
          "Template kind %s: function %zu is malformed or repeated (name, arity).",
          c->kind, i + 1);
      gdefcore_values_free(catalog, texts, lens, n);
      return GDEFCORE_ERR_FORMAT;
    }
    rc = cfn_add(c, name, name_n, value);
  }
  gdefcore_values_free(catalog, texts, lens, n);
  return rc == GDEFCORE_ERR_INVALID ? GDEFCORE_OK : rc;
}

GDEFCORE_Result gdefcore_template_contract_open(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection, const char * kind, size_t kind_len,
    GDEFCORE_Contract ** out_contract, char ** out_message) {
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_Contract * c;
  GDEFCORE_Host * host;
  const GDEFCORE_Module_Contributed ** items = NULL;
  size_t nitems = 0;
  size_t i;
  char * version = NULL;
  size_t version_len = 0;
  const uint8_t * tenant;
  size_t tenant_len = 0;
  GDEFCORE_Result rc;
  if (out_message != NULL) {
    *out_message = NULL;
  }
  if (catalog == NULL || kind == NULL || kind_len == 0 || out_contract == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_contract = NULL;
  rc = find_named(catalog, projection, GDEFCORE_TEMPLATE_KIND_TYPE, kind,
      kind_len, id);
  if (rc != GDEFCORE_OK) {
    if (rc == GDEFCORE_ERR_INVALID) {
      say(out_message, "There is no template kind %.*s.", (int)kind_len, kind);
    }
    return rc;
  }
  c = (GDEFCORE_Contract *)calloc(1, sizeof *c);
  if (c == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  c->kind = dup_span(kind, kind_len);
  c->kind_len = kind_len;
  if (c->kind == NULL) {
    free(c);
    return GDEFCORE_ERR_OOM;
  }
  rc = read_one(catalog, projection, GDEFCORE_VIEW_PUBLISHED, id, "version",
      &version, &version_len);
  if (rc == GDEFCORE_OK) {
    size_t k;
    for (k = 0; k < version_len && k < 9; k++) {
      if (version[k] >= '0' && version[k] <= '9') {
        c->version = c->version * 10 + (version[k] - '0');
      }
    }
    free(version);
  } else if (rc != GDEFCORE_ERR_INVALID) {
    gdefcore_template_contract_close(c);
    return rc;
  }
  rc = load_base(catalog, projection, id, c, out_message);
  if (rc != GDEFCORE_OK) {
    gdefcore_template_contract_close(c);
    return rc;
  }
  host = gdefcore_catalog_host(catalog);
  tenant = gdefcore_catalog_tenant(catalog, &tenant_len);
  if (host != NULL) {
    rc = gdefcore_module_contributions(host, tenant, tenant_len, projection,
        kind, kind_len, &items, &nitems);
    if (rc != GDEFCORE_OK) {
      size_t mlen = 0;
      const char * m = gdefcore_module_error(host, &mlen);
      say(out_message, "Template kind %s: %.*s", c->kind, (int)mlen,
          m == NULL ? "its contributions cannot be ordered." : m);
      gdefcore_template_contract_close(c);
      return rc == GDEFCORE_ERR_OOM ? rc : GDEFCORE_ERR_INVALID;
    }
  }
  for (i = 0; i < nitems; i++) {
    const GDEFCORE_Module_Contributed * item = items[i];
    const GDEFCORE_CVar * clash = cvar_find(c, item->name, item->name_len);
    int is_fn = cfn_find(c, item->name, item->name_len) != NULL;
    if (clash != NULL || is_fn) {
      if (clash != NULL && clash->contributed != NULL) {
        say(out_message,
            "Template kind %s: module %.*s cannot contribute %.*s: module "
            "%.*s already contributed it.",
            c->kind, (int)item->module_len, item->module, (int)item->name_len,
            item->name, (int)clash->contributed->module_len,
            clash->contributed->module);
      } else {
        say(out_message,
            "Template kind %s: module %.*s cannot contribute %.*s: the base of "
            "%s already declares it.",
            c->kind, (int)item->module_len, item->module, (int)item->name_len,
            item->name, c->kind);
      }
      gdefcore_module_contributions_free(host, items);
      gdefcore_template_contract_close(c);
      return GDEFCORE_ERR_INVALID;
    }
    rc = cvar_add(c, item->name, item->name_len,
        type_code(item->type, item->type_len), item->description,
        item->description_len, item);
    if (rc != GDEFCORE_OK) {
      gdefcore_module_contributions_free(host, items);
      gdefcore_template_contract_close(c);
      return rc;
    }
  }
  gdefcore_module_contributions_free(host, items);
  *out_contract = c;
  return GDEFCORE_OK;
}

int gdefcore_template_contract_version(const GDEFCORE_Contract * c) {
  return c == NULL ? 0 : c->version;
}

size_t gdefcore_template_contract_var_count(const GDEFCORE_Contract * c) {
  return c == NULL ? 0 : c->nvars;
}

static void fill_var(const GDEFCORE_CVar * v, GDEFCORE_Contract_Var * out) {
  memset(out, 0, sizeof *out);
  out->size = sizeof *out;
  out->name = v->name;
  out->name_len = v->name_len;
  out->type = v->type;
  out->description = v->description;
  out->description_len = v->description_len;
  out->contributed = v->contributed;
}

GDEFCORE_Result gdefcore_template_contract_var_at(const GDEFCORE_Contract * c,
    size_t index, GDEFCORE_Contract_Var * out) {
  if (c == NULL || out == NULL || index >= c->nvars) {
    return GDEFCORE_ERR_INVALID;
  }
  fill_var(&c->vars[index], out);
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_template_contract_var(const GDEFCORE_Contract * c,
    const char * name, size_t name_len, GDEFCORE_Contract_Var * out) {
  const GDEFCORE_CVar * v;
  if (c == NULL || name == NULL || out == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  v = cvar_find(c, name, name_len);
  if (v == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  fill_var(v, out);
  return GDEFCORE_OK;
}

size_t gdefcore_template_contract_fn_count(const GDEFCORE_Contract * c) {
  return c == NULL ? 0 : c->nfns;
}

GDEFCORE_Result gdefcore_template_contract_fn_at(const GDEFCORE_Contract * c,
    size_t index, GDEFCORE_Contract_Fn * out) {
  if (c == NULL || out == NULL || index >= c->nfns) {
    return GDEFCORE_ERR_INVALID;
  }
  memset(out, 0, sizeof *out);
  out->size = sizeof *out;
  out->name = c->fns[index].name;
  out->name_len = c->fns[index].name_len;
  out->arity = c->fns[index].arity;
  return GDEFCORE_OK;
}

/*
 * Reports
 */

static GDEFCORE_Template_Report * report_new(void) {
  return (GDEFCORE_Template_Report *)calloc(1, sizeof(GDEFCORE_Template_Report));
}

void gdefcore_template_report_free(GDEFCORE_Template_Report * r) {
  size_t i;
  if (r == NULL) {
    return;
  }
  for (i = 0; i < r->n; i++) {
    free(r->issues[i].template_name);
    free(r->issues[i].name);
    free(r->issues[i].message);
  }
  free(r->issues);
  free(r->text);
  free(r);
}

size_t gdefcore_template_report_count(const GDEFCORE_Template_Report * r) {
  return r == NULL ? 0 : r->n;
}

GDEFCORE_Result gdefcore_template_report_at(const GDEFCORE_Template_Report * r,
    size_t index, GDEFCORE_Template_Issue * out) {
  const GDEFCORE_CIssue * s;
  if (r == NULL || out == NULL || index >= r->n) {
    return GDEFCORE_ERR_INVALID;
  }
  s = &r->issues[index];
  memset(out, 0, sizeof *out);
  out->size = sizeof *out;
  out->reason = s->reason;
  out->template_name = s->template_name;
  out->template_name_len = s->template_name_len;
  out->line = s->line;
  out->column = s->column;
  out->name = s->name;
  out->name_len = s->name_len;
  out->message = s->message;
  out->message_len = s->message_len;
  return GDEFCORE_OK;
}

/* Add a finding; the same finding twice is added once. */
static GDEFCORE_Result report_add(GDEFCORE_Template_Report * r, int reason,
    const char * tname, size_t tname_len, int line, int column,
    const char * name, size_t name_len, const char * fmt, ...) {
  char buf[640];
  va_list ap;
  GDEFCORE_CIssue * s;
  size_t i;
  size_t mlen;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  mlen = strlen(buf);
  for (i = 0; i < r->n; i++) {
    const GDEFCORE_CIssue * o = &r->issues[i];
    if (o->reason == reason && o->line == line && o->column == column &&
        span_eq(o->template_name, o->template_name_len, tname, tname_len) &&
        span_eq(o->message, o->message_len, buf, mlen)) {
      return GDEFCORE_OK;
    }
  }
  if (r->n >= TEMPLATE_MAX_ISSUES) {
    r->truncated = 1;
    return GDEFCORE_OK;
  }
  if (r->n == r->cap) {
    size_t cap = r->cap == 0 ? 8 : r->cap * 2;
    GDEFCORE_CIssue * next =
        (GDEFCORE_CIssue *)realloc(r->issues, cap * sizeof *next);
    if (next == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    r->issues = next;
    r->cap = cap;
  }
  s = &r->issues[r->n];
  s->reason = reason;
  s->line = line;
  s->column = column;
  s->template_name = dup_span(tname == NULL ? "" : tname, tname_len);
  s->template_name_len = tname_len;
  s->name = dup_span(name == NULL ? "" : name, name_len);
  s->name_len = name_len;
  s->message = dup_span(buf, mlen);
  s->message_len = mlen;
  if (s->template_name == NULL || s->name == NULL || s->message == NULL) {
    free(s->template_name);
    free(s->name);
    free(s->message);
    return GDEFCORE_ERR_OOM;
  }
  r->n += 1;
  return GDEFCORE_OK;
}

/* Order by line (stable), then build the text. */
static GDEFCORE_Result report_finish(GDEFCORE_Template_Report * r) {
  size_t i;
  size_t total = 1;
  size_t at = 0;
  for (i = 1; i < r->n; i++) {
    GDEFCORE_CIssue key = r->issues[i];
    size_t j = i;
    while (j > 0 && r->issues[j - 1].line > key.line &&
           span_eq(r->issues[j - 1].template_name,
               r->issues[j - 1].template_name_len, key.template_name,
               key.template_name_len)) {
      r->issues[j] = r->issues[j - 1];
      j--;
    }
    r->issues[j] = key;
  }
  for (i = 0; i < r->n; i++) {
    total += r->issues[i].template_name_len + r->issues[i].message_len + 48;
  }
  total += 64;
  free(r->text);
  r->text = (char *)malloc(total);
  if (r->text == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  r->text[0] = '\0';
  for (i = 0; i < r->n; i++) {
    const GDEFCORE_CIssue * s = &r->issues[i];
    int w;
    if (s->template_name_len > 0 && s->line > 0) {
      w = snprintf(r->text + at, total - at, "template '%.*s', line %d: %.*s\n",
          (int)s->template_name_len, s->template_name, s->line,
          (int)s->message_len, s->message);
    } else if (s->template_name_len > 0) {
      w = snprintf(r->text + at, total - at, "template '%.*s': %.*s\n",
          (int)s->template_name_len, s->template_name, (int)s->message_len,
          s->message);
    } else if (s->line > 0) {
      w = snprintf(r->text + at, total - at, "line %d: %.*s\n", s->line,
          (int)s->message_len, s->message);
    } else {
      w = snprintf(r->text + at, total - at, "%.*s\n", (int)s->message_len,
          s->message);
    }
    if (w < 0 || (size_t)w >= total - at) {
      break;
    }
    at += (size_t)w;
  }
  if (r->truncated && at + 40 < total) {
    at += (size_t)snprintf(r->text + at, total - at,
        "more findings were left out.\n");
  }
  r->text_len = at;
  return GDEFCORE_OK;
}

const char * gdefcore_template_report_text(const GDEFCORE_Template_Report * r,
    size_t * out_len) {
  if (out_len != NULL) {
    *out_len = r == NULL ? 0 : r->text_len;
  }
  return r == NULL || r->text == NULL ? "" : r->text;
}

/*
 * The walk
 */

/*
 * Every node class begins with the base node, so a pointer to the base,
 * suitably converted, is a pointer to the node (C17 6.7.2.1p15), and this
 * section reads the tree through that downcast, as lang-tang's own AST code
 * does. Level 1 of -Wstrict-aliasing reports every such cast, so it is off
 * for this section only; lang-tang builds its AST with level 3 for the same
 * reason (its Makefile says so).
 */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstrict-aliasing"

typedef struct Decl {
  char * name;
  size_t name_len;
  char * path;       /* a `use`: the contract path it binds */
  size_t path_len;
  int is_fn;         /* a function the template declares */
  size_t arity;      /* of that function */
  /* A value a module supplies: a `use` of a `value` variable, or the variable
   * of a ranged `for` over one. Its methods are its type's, so a call of one
   * (`account.can("edit")`) names what the module gives. */
  int value_root;
  /* The name is also bound some other way: assigned, `global`, a parameter,
   * a `use` of anything else, a loop over anything else. Then what it holds
   * at a call is not known, and no call through it is allowed. */
  int plain;
  /* A loop variable: the name of what it loops over, which must still be a
   * module's value where the call is judged. NULL otherwise. */
  char * from;
} Decl;

typedef struct Scope {
  Decl * v;
  size_t n;
  size_t cap;
} Scope;

typedef struct Ctx {
  const GDEFCORE_Contract * contract;
  const char * src;
  size_t src_len;
  GDEFCORE_Template_Report * rep;
  const char * tname;
  size_t tname_len;
  Scope * top;
  /* Where an asset a template names is looked up; NULL checks no asset. */
  GDEFCORE_Catalog * catalog;
  const GDEFCORE_Changeset * projection;
  GDEFCORE_Result rc;
} Ctx;

static void scope_free(Scope * s) {
  size_t i;
  for (i = 0; i < s->n; i++) {
    free(s->v[i].name);
    free(s->v[i].path);
    free(s->v[i].from);
  }
  free(s->v);
  s->v = NULL;
  s->n = s->cap = 0;
}

static const Decl * scope_find(const Scope * s, const char * name, size_t n) {
  size_t i;
  for (i = s->n; i > 0; i--) {
    if (span_eq(s->v[i - 1].name, s->v[i - 1].name_len, name, n)) {
      return &s->v[i - 1];
    }
  }
  return NULL;
}

static void scope_add(Ctx * ctx, Scope * s, const char * name, size_t n,
    const char * path, size_t path_n, int is_fn, size_t arity) {
  Decl * d;
  if (ctx->rc != GDEFCORE_OK) {
    return;
  }
  if (path == NULL && !is_fn && scope_find(s, name, n) != NULL) {
    return;
  }
  if (s->n == s->cap) {
    size_t cap = s->cap == 0 ? 16 : s->cap * 2;
    Decl * next = (Decl *)realloc(s->v, cap * sizeof *next);
    if (next == NULL) {
      ctx->rc = GDEFCORE_ERR_OOM;
      return;
    }
    s->v = next;
    s->cap = cap;
  }
  d = &s->v[s->n];
  d->name = dup_span(name, n);
  d->name_len = n;
  d->path = path == NULL ? NULL : dup_span(path, path_n);
  d->path_len = path_n;
  d->is_fn = is_fn;
  d->arity = arity;
  d->value_root = 0;
  d->plain = 0;
  d->from = NULL;
  if (d->name == NULL || (path != NULL && d->path == NULL)) {
    free(d->name);
    free(d->path);
    ctx->rc = GDEFCORE_ERR_OOM;
    return;
  }
  s->n += 1;
}

#define IS(n, T) GLTANG_AST_IS_##T(n)
/* The base is a node's first member; assign the cast to a local, never dereference it. */
#define AS(T, n) ((T *)(n))

/* Field readers. Each assigns the downcast to a local, as lang-tang does. */
#define ACCESS(NAME, T, RET, FIELD)                                            \
  static RET NAME(GLTANG_Ast_Node * n) {                                       \
    T * node = AS(T, n);                                                       \
    return node->FIELD;                                                        \
  }
ACCESS(ident_of, GLTANG_Ast_Node_Identifier, const char *, identifier)
ACCESS(library_of, GLTANG_Ast_Node_Library, const char *, identifier)
ACCESS(period_rhs, GLTANG_Ast_Node_Period, const char *, rhs)
ACCESS(period_lhs, GLTANG_Ast_Node_Period, GLTANG_Ast_Node *, lhs)
ACCESS(assign_lhs, GLTANG_Ast_Node_Assign, GLTANG_Ast_Node *, lhs)
ACCESS(assign_rhs, GLTANG_Ast_Node_Assign, GLTANG_Ast_Node *, rhs)
ACCESS(call_lhs, GLTANG_Ast_Node_Function_Call, GLTANG_Ast_Node *, lhs)
ACCESS(call_args, GLTANG_Ast_Node_Function_Call, GLTANG_VectorX *, arguments)
ACCESS(global_assignment, GLTANG_Ast_Node_Global, GLTANG_Ast_Node *, assignment)

static void note(Ctx * ctx, int reason, const GLTANG_Ast_Node * node,
    const char * name, size_t name_len, const char * fmt, ...) {
  char buf[600];
  va_list ap;
  int line = node == NULL ? 0 : node->location.first_line + 1;
  int col = node == NULL ? 0 : node->location.first_column + 1;
  if (ctx->rc != GDEFCORE_OK) {
    return;
  }
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  ctx->rc = report_add(ctx->rep, reason, ctx->tname, ctx->tname_len, line, col,
      name, name_len, "%s", buf);
}

/* Whether source line @p line (1-based) holds the marker word. */
static int line_marked(const Ctx * ctx, int line) {
  const char * s = ctx->src;
  size_t i = 0;
  int at = 1;
  size_t start;
  size_t end;
  if (line < 1) {
    return 0;
  }
  while (at < line && i < ctx->src_len) {
    if (s[i] == '\n') {
      at++;
    }
    i++;
  }
  if (at != line) {
    return 0;
  }
  start = i;
  end = i;
  while (end < ctx->src_len && s[end] != '\n') {
    end++;
  }
  return has_word(s + start, end - start, kMarker);
}

/*
 * The walk is iterative. A tree is as deep as the parser allows
 * (GLTANG_MAX_TREE_DEPTH, 10000 levels), and a recursive walk over it needs a
 * frame or two per level: 9000 levels of `+` overflowed the 4 MiB side stack
 * under AddressSanitizer. So a node's handler does not call itself on a
 * child; it pushes the child, and walk_run() pops. What a handler pushes is
 * run in the order it was pushed, before anything pushed earlier, which is
 * the order the recursive walk ran it in.
 */
enum {
  WALK_COLLECT,  /* pass one over a node, into its scope */
  WALK_CHECK,    /* pass two over a node, against its scope */
  WALK_FREE      /* a function's scope, once both passes are done with it */
};

typedef struct Step {
  int op;
  Scope * sc;
  GLTANG_Ast_Node * n;
} Step;

typedef struct Walk {
  Ctx * ctx;
  Step * v;
  size_t n;
  size_t cap;
} Walk;

/* Room for @p k more steps; 0, with the context failed, when there is none. */
static int walk_reserve(Walk * w, size_t k) {
  if (w->cap - w->n < k) {
    size_t cap = w->cap == 0 ? 64 : w->cap;
    Step * next;
    while (cap - w->n < k) {
      cap *= 2;
    }
    next = (Step *)realloc(w->v, cap * sizeof *next);
    if (next == NULL) {
      w->ctx->rc = GDEFCORE_ERR_OOM;
      return 0;
    }
    w->v = next;
    w->cap = cap;
  }
  return 1;
}

static void walk_push(Walk * w, int op, Scope * sc, GLTANG_Ast_Node * n) {
  if (w->ctx->rc != GDEFCORE_OK || (n == NULL && op != WALK_FREE) ||
      !walk_reserve(w, 1)) {
    return;
  }
  w->v[w->n].op = op;
  w->v[w->n].sc = sc;
  w->v[w->n].n = n;
  w->n += 1;
}

static void each_vec(Walk * w, int op, Scope * sc, GLTANG_VectorX * vec) {
  size_t i;
  if (vec == NULL) {
    return;
  }
  for (i = 0; i < GLTANG_VECTORX_COUNT(vec); i++) {
    walk_push(w, op, sc, (GLTANG_Ast_Node *)GLTANG_TYPEX_P(vec->data[i]));
  }
}

/*
 * Every child of @p n, in source order. A node class this does not know is
 * reported once and not entered, so the validator never passes what it cannot
 * see.
 */
static void each_child(Walk * w, int op, Scope * sc, GLTANG_Ast_Node * n) {
  if (n == NULL) {
    return;
  }
  if (IS(n, ARRAY)) {
    GLTANG_Ast_Node_Array * node = AS(GLTANG_Ast_Node_Array, n);
    each_vec(w, op, sc, node->elements);
  } else if (IS(n, ASSIGN)) {
    GLTANG_Ast_Node_Assign * node = AS(GLTANG_Ast_Node_Assign, n);
    walk_push(w, op, sc, node->lhs);
    walk_push(w, op, sc, node->rhs);
  } else if (IS(n, BINARY)) {
    GLTANG_Ast_Node_Binary * node = AS(GLTANG_Ast_Node_Binary, n);
    walk_push(w, op, sc, node->lhs);
    walk_push(w, op, sc, node->rhs);
  } else if (IS(n, BLOCK)) {
    GLTANG_Ast_Node_Block * node = AS(GLTANG_Ast_Node_Block, n);
    each_vec(w, op, sc, node->statements);
  } else if (IS(n, CAST)) {
    GLTANG_Ast_Node_Cast * node = AS(GLTANG_Ast_Node_Cast, n);
    walk_push(w, op, sc, node->expression);
  } else if (IS(n, DO_WHILE)) {
    GLTANG_Ast_Node_Do_While * node = AS(GLTANG_Ast_Node_Do_While, n);
    walk_push(w, op, sc, node->block);
    walk_push(w, op, sc, node->condition);
  } else if (IS(n, FOR)) {
    GLTANG_Ast_Node_For * node = AS(GLTANG_Ast_Node_For, n);
    walk_push(w, op, sc, node->init);
    walk_push(w, op, sc, node->condition);
    walk_push(w, op, sc, node->update);
    walk_push(w, op, sc, node->block);
  } else if (IS(n, FUNCTION_CALL)) {
    GLTANG_Ast_Node_Function_Call * node = AS(GLTANG_Ast_Node_Function_Call, n);
    walk_push(w, op, sc, node->lhs);
    each_vec(w, op, sc, node->arguments);
  } else if (IS(n, IF_ELSE)) {
    GLTANG_Ast_Node_If_Else * node = AS(GLTANG_Ast_Node_If_Else, n);
    walk_push(w, op, sc, node->condition);
    walk_push(w, op, sc, node->ifBlock);
    walk_push(w, op, sc, node->elseBlock);
  } else if (IS(n, INDEX)) {
    GLTANG_Ast_Node_Index * node = AS(GLTANG_Ast_Node_Index, n);
    walk_push(w, op, sc, node->lhs);
    walk_push(w, op, sc, node->rhs);
  } else if (IS(n, MAP)) {
    GLTANG_Ast_Node_Map * node = AS(GLTANG_Ast_Node_Map, n);
    GLTANG_VectorX * pairs = node->pairs;
    size_t i;
    for (i = 0; pairs != NULL && i < GLTANG_VECTORX_COUNT(pairs); i++) {
      GLTANG_Ast_Node_Map_Pair * pair =
          (GLTANG_Ast_Node_Map_Pair *)GLTANG_TYPEX_P(pairs->data[i]);
      walk_push(w, op, sc, pair->key);
      walk_push(w, op, sc, pair->value);
    }
  } else if (IS(n, PERIOD)) {
    GLTANG_Ast_Node_Period * node = AS(GLTANG_Ast_Node_Period, n);
    walk_push(w, op, sc, node->lhs);
  } else if (IS(n, PRINT)) {
    GLTANG_Ast_Node_Print * node = AS(GLTANG_Ast_Node_Print, n);
    walk_push(w, op, sc, node->expression);
  } else if (IS(n, RETURN)) {
    GLTANG_Ast_Node_Return * node = AS(GLTANG_Ast_Node_Return, n);
    walk_push(w, op, sc, node->expression);
  } else if (IS(n, SLICE)) {
    GLTANG_Ast_Node_Slice * node = AS(GLTANG_Ast_Node_Slice, n);
    walk_push(w, op, sc, node->lhs);
    walk_push(w, op, sc, node->start);
    walk_push(w, op, sc, node->end);
    walk_push(w, op, sc, node->skip);
  } else if (IS(n, TERNARY)) {
    GLTANG_Ast_Node_Ternary * node = AS(GLTANG_Ast_Node_Ternary, n);
    walk_push(w, op, sc, node->condition);
    walk_push(w, op, sc, node->ifTrue);
    walk_push(w, op, sc, node->ifFalse);
  } else if (IS(n, UNARY)) {
    GLTANG_Ast_Node_Unary * node = AS(GLTANG_Ast_Node_Unary, n);
    walk_push(w, op, sc, node->expression);
  } else if (IS(n, WHILE)) {
    GLTANG_Ast_Node_While * node = AS(GLTANG_Ast_Node_While, n);
    walk_push(w, op, sc, node->condition);
    walk_push(w, op, sc, node->block);
  } else if (IS(n, BOOLEAN) || IS(n, BREAK) || IS(n, CONTINUE) ||
             IS(n, FLOAT) || IS(n, IDENTIFIER) || IS(n, INTEGER) ||
             IS(n, LIBRARY) || IS(n, STRING) ||
             n->vtable == &gltang_ast_node_null_vtable) {
    /* a leaf */
  } else {
    note(w->ctx, GDEFCORE_ISSUE_SYNTAX, n, "", 0,
        "This construct (%s) cannot be checked, so it is not allowed.",
        n->vtable != NULL && n->vtable->name != NULL ? n->vtable->name : "?");
  }
}

/*
 * The dotted path a `use` names: Library, or Periods over a Library. Read
 * without recursion, since the chain can be as deep as the parser allows.
 * Each Period adds at least two bytes, so a chain of cap / 2 or more cannot
 * fit and is refused before it is read.
 */
static int use_path(GLTANG_Ast_Node * e, char * out, size_t cap, size_t * n) {
  GLTANG_Ast_Node * at = e;
  size_t depth = 0;
  size_t len;
  size_t k;
  const char * id;
  while (at != NULL && IS(at, PERIOD)) {
    if (++depth >= cap / 2) {
      return 0;
    }
    at = period_lhs(at);
  }
  if (at == NULL || !IS(at, LIBRARY)) {
    return 0;
  }
  id = library_of(at);
  len = id == NULL ? 0 : strlen(id);
  if (len == 0 || len >= cap) {
    return 0;
  }
  memcpy(out, id, len);
  /* Outward from the Library: the Period k levels down from @p e, deepest first. */
  for (k = depth; k > 0; k--) {
    GLTANG_Ast_Node * p = e;
    const char * rhs;
    size_t rlen;
    size_t j;
    for (j = 1; j < k; j++) {
      p = period_lhs(p);
    }
    rhs = period_rhs(p);
    rlen = rhs == NULL ? 0 : strlen(rhs);
    if (rlen == 0 || len + 1 + rlen >= cap) {
      return 0;
    }
    out[len++] = '.';
    memcpy(out + len, rhs, rlen);
    len += rlen;
  }
  out[len] = '\0';
  *n = len;
  return 1;
}

static size_t param_count(const GLTANG_Ast_Node_Function * f) {
  return f->parameters == NULL ? 0 : GLTANG_VECTORX_COUNT(f->parameters);
}

/* The identifier at the root of `a.b.c`, or NULL. */
static const char * root_ident(GLTANG_Ast_Node * e) {
  size_t depth = 0;
  while (e != NULL && IS(e, PERIOD) && ++depth < TEMPLATE_MAX_ID) {
    e = period_lhs(e);
  }
  return e != NULL && IS(e, IDENTIFIER) ? ident_of(e) : NULL;
}

static void mark_value_root(Scope * sc, const char * id) {
  Decl * d = (Decl *)scope_find(sc, id, strlen(id));
  if (d != NULL) {
    d->value_root = 1;
  }
}

/* Every binding of @p id in @p sc is plain. */
static void mark_plain(Scope * sc, const char * id, size_t n) {
  size_t i;
  for (i = 0; i < sc->n; i++) {
    if (span_eq(sc->v[i].name, sc->v[i].name_len, id, n)) {
      sc->v[i].plain = 1;
    }
  }
}

/* Whether @p id names a module's value in @p sc at every binding it has:
 * one binding is a value, none is plain, and a loop variable's source is a
 * value too. Read once pass one is done, so a later assignment counts. */
static int name_is_value(const Scope * sc, const char * id, size_t depth) {
  size_t n = strlen(id);
  size_t i;
  int value = 0;
  if (depth > 32) {
    return 0;
  }
  for (i = 0; i < sc->n; i++) {
    const Decl * d = &sc->v[i];
    if (!span_eq(d->name, d->name_len, id, n)) {
      continue;
    }
    if (d->plain) {
      return 0;
    }
    if (d->from != NULL && !name_is_value(sc, d->from, depth + 1)) {
      return 0;
    }
    value = value || d->value_root;
  }
  return value;
}

/* Whether @p e is rooted at a value a module supplies. */
static int is_value_rooted(const Scope * sc, GLTANG_Ast_Node * e) {
  const char * id = root_ident(e);
  return id != NULL && name_is_value(sc, id, 0);
}

/* Pass one: what the scope declares. A function body is another scope. */
static void collect(Walk * w, Scope * sc, GLTANG_Ast_Node * n) {
  Ctx * ctx = w->ctx;
  if (IS(n, ASSIGN)) {
    GLTANG_Ast_Node * lhs = assign_lhs(n);
    if (lhs != NULL && IS(lhs, IDENTIFIER)) {
      const char * id = ident_of(lhs);
      scope_add(ctx, sc, id, strlen(id), NULL, 0, 0, 0);
      mark_plain(sc, id, strlen(id));
    } else {
      walk_push(w, WALK_COLLECT, sc, lhs);
    }
    walk_push(w, WALK_COLLECT, sc, assign_rhs(n));
  } else if (IS(n, USE)) {
    GLTANG_Ast_Node_Use * use = AS(GLTANG_Ast_Node_Use, n);
    char path[TEMPLATE_MAX_ID];
    size_t plen = 0;
    if (use->identifier != NULL && use_path(use->expression, path, sizeof path, &plen)) {
      const GDEFCORE_CVar * v = cvar_find(ctx->contract, path, plen);
      scope_add(ctx, sc, use->identifier, strlen(use->identifier), path, plen, 0, 0);
      if (v != NULL && v->type == GDEFCORE_TEMPLATE_VALUE) {
        mark_value_root(sc, use->identifier);
      } else {
        mark_plain(sc, use->identifier, strlen(use->identifier));
      }
    } else if (use->identifier != NULL) {
      scope_add(ctx, sc, use->identifier, strlen(use->identifier), "", 0, 0, 0);
      mark_plain(sc, use->identifier, strlen(use->identifier));
    }
  } else if (IS(n, RANGED_FOR)) {
    GLTANG_Ast_Node_Ranged_For * rf = AS(GLTANG_Ast_Node_Ranged_For, n);
    if (rf->identifier != NULL && IS(rf->identifier, IDENTIFIER)) {
      const char * id = ident_of(rf->identifier);
      const char * over = root_ident(rf->expression);
      size_t before = sc->n;
      scope_add(ctx, sc, id, strlen(id), NULL, 0, 0, 0);
      /* A loop over a module's value binds a value; the source is judged
       * again when a call is, by name, so a later rebinding of it counts.
       * A name the scope already held is now bound two ways. */
      if (over != NULL && sc->n == before + 1) {
        Decl * d = &sc->v[sc->n - 1];
        d->from = dup_span(over, strlen(over));
        if (d->from == NULL) {
          ctx->rc = GDEFCORE_ERR_OOM;
        } else {
          d->value_root = 1;
        }
      } else {
        mark_plain(sc, id, strlen(id));
      }
    }
    walk_push(w, WALK_COLLECT, sc, rf->expression);
    walk_push(w, WALK_COLLECT, sc, rf->block);
  } else if (IS(n, GLOBAL)) {
    GLTANG_Ast_Node_Global * g = AS(GLTANG_Ast_Node_Global, n);
    if (g->identifier != NULL && IS(g->identifier, IDENTIFIER)) {
      const char * id = ident_of(g->identifier);
      scope_add(ctx, sc, id, strlen(id), NULL, 0, 0, 0);
      mark_plain(sc, id, strlen(id));
    }
    walk_push(w, WALK_COLLECT, sc, g->assignment);
  } else if (IS(n, FUNCTION)) {
    GLTANG_Ast_Node_Function * f = AS(GLTANG_Ast_Node_Function, n);
    if (f->identifier != NULL) {
      scope_add(ctx, sc, f->identifier, strlen(f->identifier), NULL, 0, 1,
          param_count(f));
    }
  } else {
    each_child(w, WALK_COLLECT, sc, n);
  }
}

static const GDEFCORE_CFn * contract_fn(const Ctx * ctx, const char * p, size_t n) {
  return cfn_find(ctx->contract, p, n);
}

static const GDEFCORE_CVar * contract_var(const Ctx * ctx, const char * p, size_t n) {
  return cvar_find(ctx->contract, p, n);
}

/* A function body is checked in a scope of its own, which the walk frees. */
static void check_function(Walk * w, GLTANG_Ast_Node_Function * f) {
  Ctx * ctx = w->ctx;
  Scope * fs = (Scope *)calloc(1, sizeof *fs);
  size_t i;
  if (fs == NULL) {
    ctx->rc = GDEFCORE_ERR_OOM;
    return;
  }
  /* The program's own functions are visible by name in a function. */
  for (i = 0; ctx->top != NULL && i < ctx->top->n; i++) {
    if (ctx->top->v[i].is_fn) {
      scope_add(ctx, fs, ctx->top->v[i].name, ctx->top->v[i].name_len, NULL, 0,
          1, ctx->top->v[i].arity);
    }
  }
  for (i = 0; f->parameters != NULL && i < GLTANG_VECTORX_COUNT(f->parameters);
       i++) {
    GLTANG_Ast_Node * p = (GLTANG_Ast_Node *)GLTANG_TYPEX_P(f->parameters->data[i]);
    if (p != NULL && IS(p, IDENTIFIER)) {
      const char * id = ident_of(p);
      scope_add(ctx, fs, id, strlen(id), NULL, 0, 0, 0);
      mark_plain(fs, id, strlen(id));
    }
  }
  /* With the room reserved the free cannot fail to be pushed, so the walk
   * owns the scope from here. */
  if (ctx->rc != GDEFCORE_OK || !walk_reserve(w, 3)) {
    scope_free(fs);
    free(fs);
    return;
  }
  walk_push(w, WALK_COLLECT, fs, f->block);
  walk_push(w, WALK_CHECK, fs, f->block);
  walk_push(w, WALK_FREE, fs, NULL);
}

static void check_use(Ctx * ctx, GLTANG_Ast_Node * n) {
  GLTANG_Ast_Node_Use * use = AS(GLTANG_Ast_Node_Use, n);
  char path[TEMPLATE_MAX_ID];
  size_t plen = 0;
  if (!use_path(use->expression, path, sizeof path, &plen)) {
    note(ctx, GDEFCORE_ISSUE_SYNTAX, n, "", 0,
        "This `use` cannot be checked, so it is not allowed.");
    return;
  }
  if (contract_var(ctx, path, plen) == NULL && contract_fn(ctx, path, plen) == NULL) {
    note(ctx, GDEFCORE_ISSUE_USE, n, path, plen,
        "`use %s` names something that is not in the contract of %s.", path,
        ctx->contract->kind);
  }
}

/*
 * asset("owner/name"): the name must be a plain text written in the template,
 * so the file it names can be known when the template is saved, and the file
 * must be one the tenant has. A name that is computed cannot be checked, and an
 * unchecked asset is a link that quietly goes nowhere, so it is not allowed.
 */
static void check_asset_call(Ctx * ctx, GLTANG_Ast_Node * n,
    GLTANG_Ast_Node_Function_Call * call) {
  GLTANG_Ast_Node * arg = (GLTANG_Ast_Node *)GLTANG_TYPEX_P(call->arguments->data[0]);
  GLTANG_Unicode_Rendered_String text;
  GDEFCORE_Asset found;
  if (ctx->catalog == NULL) {
    return;
  }
  if (arg == NULL || !IS(arg, STRING)) {
    note(ctx, GDEFCORE_ISSUE_CALL, n, "asset", 5,
        "`asset()` needs its file name written in the template as plain text, "
        "such as asset(\"base/site.css\"), so the file can be checked.");
    return;
  }
  text = gltang_unicode_string_render(AS(GLTANG_Ast_Node_String, arg)->string);
  if (text.buffer == NULL) {
    ctx->rc = GDEFCORE_ERR_OOM;
    return;
  }
  memset(&found, 0, sizeof found);
  found.size = sizeof found;
  if (gdefcore_asset_find(ctx->catalog, ctx->projection, text.buffer,
          text.length, &found) != GDEFCORE_OK) {
    note(ctx, GDEFCORE_ISSUE_CALL, n, "asset", 5,
        "`asset(\"%s\")` names a file that no enabled module or the site ships.",
        text.buffer);
  } else {
    gdefcore_asset_release(&found);
  }
  gcu_free(text.buffer);
}

static void check_call(Ctx * ctx, Scope * sc, GLTANG_Ast_Node * n) {
  GLTANG_Ast_Node_Function_Call * call = AS(GLTANG_Ast_Node_Function_Call, n);
  GLTANG_Ast_Node * lhs = call->lhs;
  size_t nargs = call->arguments == NULL ? 0 : GLTANG_VECTORX_COUNT(call->arguments);
  if (lhs != NULL && IS(lhs, IDENTIFIER)) {
    const char * id = ident_of(lhs);
    size_t idn = strlen(id);
    const Decl * d = scope_find(sc, id, idn);
    if (d == NULL) {
      if (contract_fn(ctx, id, idn) != NULL) {
        note(ctx, GDEFCORE_ISSUE_CALL, n, id, idn,
            "`%s()` is called but never declared; add `use %s;`.", id, id);
      } else {
        note(ctx, GDEFCORE_ISSUE_CALL, n, id, idn,
            "`%s()` is not a function of %s.", id, ctx->contract->kind);
      }
    } else if (d->path != NULL && d->path_len > 0) {
      const GDEFCORE_CFn * f = contract_fn(ctx, d->path, d->path_len);
      if (f == NULL) {
        if (contract_var(ctx, d->path, d->path_len) != NULL) {
          note(ctx, GDEFCORE_ISSUE_CALL, n, id, idn,
              "`%s` is a variable of %s, not a function.", id,
              ctx->contract->kind);
        }
        /* otherwise the `use` itself was already reported */
      } else if (f->arity != GDEFCORE_TEMPLATE_ARITY_ANY && (size_t)f->arity != nargs) {
        note(ctx, GDEFCORE_ISSUE_CALL, n, id, idn,
            "`%s()` takes %d argument%s and is called with %zu.", id, f->arity,
            f->arity == 1 ? "" : "s", nargs);
      } else if (d->path_len == 5 && memcmp(d->path, "asset", 5) == 0) {
        check_asset_call(ctx, n, call);
      }
    }
  } else if (lhs == NULL || !IS(lhs, PERIOD) || !is_value_rooted(sc, lhs)) {
    /* A method of a value a module supplies is its type's; anything else a
     * template could call is not in the contract. */
    note(ctx, GDEFCORE_ISSUE_CALL, n, "", 0,
        "A call must name its function; calling the result of an expression is "
        "not allowed.");
  }
}

static void check_period(Ctx * ctx, GLTANG_Ast_Node * n) {
  GLTANG_Ast_Node_Period * p = AS(GLTANG_Ast_Node_Period, n);
  if (p->rhs != NULL && strcmp(p->rhs, "raw") == 0) {
    int first = n->location.first_line + 1;
    int last = n->location.last_line + 1;
    int line;
    int marked = 0;
    for (line = first; line <= last && line < first + 8; line++) {
      if (line_marked(ctx, line)) {
        marked = 1;
      }
    }
    if (!marked) {
      note(ctx, GDEFCORE_ISSUE_UNSAFE, n, "raw", 3,
          "`.raw` turns escaping off and needs the word `%s` on its line (for "
          "example `// %s: why`).",
          kMarker, kMarker);
    }
  }
}

/* Pass two: every read, call and `use` against the contract. */
static void check(Walk * w, Scope * sc, GLTANG_Ast_Node * n) {
  Ctx * ctx = w->ctx;
  if (IS(n, IDENTIFIER)) {
    const char * id = ident_of(n);
    size_t idn = strlen(id);
    if (scope_find(sc, id, idn) == NULL) {
      if (contract_var(ctx, id, idn) != NULL || contract_fn(ctx, id, idn) != NULL) {
        note(ctx, GDEFCORE_ISSUE_NAME, n, id, idn,
            "`%s` is in the contract but the template never says `use %s;`.", id,
            id);
      } else {
        note(ctx, GDEFCORE_ISSUE_NAME, n, id, idn,
            "`%s` is read but never declared.", id);
      }
    }
  } else if (IS(n, ASSIGN)) {
    GLTANG_Ast_Node * lhs = assign_lhs(n);
    if (lhs == NULL || !IS(lhs, IDENTIFIER)) {
      walk_push(w, WALK_CHECK, sc, lhs);
    }
    walk_push(w, WALK_CHECK, sc, assign_rhs(n));
  } else if (IS(n, USE)) {
    check_use(ctx, n);
  } else if (IS(n, FUNCTION_CALL)) {
    check_call(ctx, sc, n);
    /* A bare callee was judged as a callee; anything else is read. */
    if (call_lhs(n) != NULL && !IS(call_lhs(n), IDENTIFIER)) {
      walk_push(w, WALK_CHECK, sc, call_lhs(n));
    }
    each_vec(w, WALK_CHECK, sc, call_args(n));
  } else if (IS(n, PERIOD)) {
    check_period(ctx, n);
    walk_push(w, WALK_CHECK, sc, period_lhs(n));
  } else if (IS(n, FUNCTION)) {
    check_function(w, AS(GLTANG_Ast_Node_Function, n));
  } else if (IS(n, RANGED_FOR)) {
    GLTANG_Ast_Node_Ranged_For * rf = AS(GLTANG_Ast_Node_Ranged_For, n);
    walk_push(w, WALK_CHECK, sc, rf->expression);
    walk_push(w, WALK_CHECK, sc, rf->block);
  } else if (IS(n, GLOBAL)) {
    walk_push(w, WALK_CHECK, sc, global_assignment(n));
  } else {
    each_child(w, WALK_CHECK, sc, n);
  }
}

/*
 * Run both passes over @p root in @p top: pass one over the whole tree, then
 * pass two. A handler's pushes are reversed on the stack so that they pop in
 * the order they were pushed. Once the context has failed, only the frees run.
 */
static void walk_run(Ctx * ctx, Scope * top, GLTANG_Ast_Node * root) {
  Walk w;
  memset(&w, 0, sizeof w);
  w.ctx = ctx;
  /* Pushed by hand, so in the order they pop. */
  walk_push(&w, WALK_CHECK, top, root);
  walk_push(&w, WALK_COLLECT, top, root);
  while (w.n > 0) {
    Step s = w.v[--w.n];
    size_t mark = w.n;
    size_t lo;
    size_t hi;
    if (s.op == WALK_FREE) {
      scope_free(s.sc);
      free(s.sc);
      continue;
    }
    if (ctx->rc != GDEFCORE_OK) {
      continue;
    }
    if (s.op == WALK_COLLECT) {
      collect(&w, s.sc, s.n);
    } else {
      check(&w, s.sc, s.n);
    }
    for (lo = mark, hi = w.n; hi > lo + 1; lo++, hi--) {
      Step t = w.v[lo];
      w.v[lo] = w.v[hi - 1];
      w.v[hi - 1] = t;
    }
  }
  free(w.v);
}

#pragma GCC diagnostic pop

typedef struct Job {
  const GDEFCORE_Contract * contract;
  const char * body;
  size_t body_len;
  const char * tname;
  size_t tname_len;
  GDEFCORE_Template_Report * rep;
  GDEFCORE_Catalog * catalog;
  const GDEFCORE_Changeset * projection;
  GDEFCORE_Result rc;
} Job;

static void validate_run(Job * job) {
  GLTANG_Tree * tree = NULL;
  GLTANG_ParseError error;
  GLTANG_Result step;
  char * z = dup_span(job->body, job->body_len);
  Ctx ctx;
  Scope top;
  if (z == NULL) {
    job->rc = GDEFCORE_ERR_OOM;
    return;
  }
  memset(&error, 0, sizeof error);
  step = gltang_parse(z, GLTANG_PARSE_TEMPLATE, &error, &tree);
  if (step == GLTANG_ERR_FORMAT) {
    job->rc = report_add(job->rep, GDEFCORE_ISSUE_PARSE, job->tname,
        job->tname_len, error.line, error.column, "", 0, "%s", error.message);
  } else if (step == GLTANG_ERR_LIMIT) {
    job->rc = report_add(job->rep, GDEFCORE_ISSUE_PARSE, job->tname,
        job->tname_len, 0, 0, "", 0, "The template is nested too deeply.");
  } else if (step != GLTANG_OK) {
    job->rc = step == GLTANG_ERR_OOM ? GDEFCORE_ERR_OOM : GDEFCORE_ERR_INTERNAL;
  } else {
    memset(&ctx, 0, sizeof ctx);
    memset(&top, 0, sizeof top);
    ctx.contract = job->contract;
    ctx.src = z;
    ctx.src_len = job->body_len;
    ctx.rep = job->rep;
    ctx.tname = job->tname;
    ctx.tname_len = job->tname_len;
    ctx.top = &top;
    ctx.catalog = job->catalog;
    ctx.projection = job->projection;
    ctx.rc = GDEFCORE_OK;
    walk_run(&ctx, &top, gltang_tree_root(tree));
    scope_free(&top);
    job->rc = ctx.rc;
  }
  gltang_tree_destroy(tree);
  free(z);
}

static void validate_entry(void * arg) {
  validate_run((Job *)arg);
}

/* Parse on a stack of our own: lang-tang's parser recurses once per level. */
static GDEFCORE_Result validate_on_side_stack(Job * job) {
#if GCU_FIBER_SUPPORTED
  GCU_Fiber * fiber = NULL;
  GCU_Fiber_Result made =
      gcu_fiber_create(&fiber, validate_entry, job, TEMPLATE_SIDE_STACK, NULL);
  if (made != GCU_FIBER_OK) {
    return made == GCU_FIBER_ERR_OOM ? GDEFCORE_ERR_OOM : GDEFCORE_ERR_UNSUPPORTED;
  }
  job->rc = GDEFCORE_ERR_INTERNAL;
  if (gcu_fiber_switch_to(fiber) != GCU_FIBER_OK) {
    job->rc = GDEFCORE_ERR_INTERNAL;
  }
  gcu_fiber_destroy(fiber);
  return job->rc;
#else
  validate_run(job);
  return job->rc;
#endif
}

/* Validate one source into @p rep. The contract failing is a finding. */
static GDEFCORE_Result validate_into(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection, const char * kind, size_t kind_len,
    const char * body, size_t body_len, const char * tname, size_t tname_len,
    GDEFCORE_Template_Report * rep) {
  GDEFCORE_Contract * contract = NULL;
  char * message = NULL;
  GDEFCORE_Result rc;
  Job job;
  rc = gdefcore_template_contract_open(catalog, projection, kind, kind_len,
      &contract, &message);
  if (rc == GDEFCORE_ERR_INVALID || rc == GDEFCORE_ERR_FORMAT) {
    int reason = message != NULL && strstr(message, "no template kind") != NULL
        ? GDEFCORE_ISSUE_KIND
        : GDEFCORE_ISSUE_CONTRACT;
    rc = report_add(rep, reason, tname, tname_len, 0, 0, kind, kind_len, "%s",
        message == NULL ? "The kind's contract cannot be built." : message);
    free(message);
    return rc;
  }
  free(message);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  memset(&job, 0, sizeof job);
  job.contract = contract;
  job.body = body;
  job.body_len = body_len;
  job.tname = tname;
  job.tname_len = tname_len;
  job.rep = rep;
  job.catalog = catalog;
  job.projection = projection;
  rc = validate_on_side_stack(&job);
  gdefcore_template_contract_close(contract);
  return rc;
}

GDEFCORE_Result gdefcore_template_validate(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection, const char * kind, size_t kind_len,
    const char * body, size_t body_len, GDEFCORE_Template_Report ** out_report) {
  GDEFCORE_Template_Report * rep;
  GDEFCORE_Result rc;
  if (catalog == NULL || kind == NULL || kind_len == 0 || out_report == NULL ||
      (body == NULL && body_len != 0)) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_report = NULL;
  rep = report_new();
  if (rep == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  rc = validate_into(catalog, projection, kind, kind_len,
      body == NULL ? "" : body, body_len, "", 0, rep);
  if (rc == GDEFCORE_OK) {
    rc = report_finish(rep);
  }
  if (rc != GDEFCORE_OK) {
    gdefcore_template_report_free(rep);
    return rc;
  }
  *out_report = rep;
  return GDEFCORE_OK;
}

/*
 * Changesets
 */

typedef struct Stored {
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  char * name;
  size_t name_len;
  char * kind;
  size_t kind_len;
  char * body;
  size_t body_len;
} Stored;

static void stored_free(Stored * s) {
  free(s->name);
  free(s->kind);
  free(s->body);
  memset(s, 0, sizeof *s);
}

/* Read a template through @p cs (staged values win) in @p view. */
static GDEFCORE_Result stored_read(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * cs, int view, const char * id, Stored * s) {
  GDEFCORE_Result rc;
  memset(s, 0, sizeof *s);
  memcpy(s->id, id, GDEFCORE_PUBLIC_ID_LEN);
  rc = read_one(catalog, cs, view, id, "name", &s->name, &s->name_len);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = read_one(catalog, cs, view, id, "body", &s->body, &s->body_len);
  if (rc == GDEFCORE_ERR_INVALID) {
    s->body = dup_span("", 0);
    s->body_len = 0;
    rc = s->body == NULL ? GDEFCORE_ERR_OOM : GDEFCORE_OK;
  }
  if (rc != GDEFCORE_OK) {
    stored_free(s);
    return rc;
  }
  rc = read_one(catalog, cs, view, id, "kind", &s->kind, &s->kind_len);
  if (rc != GDEFCORE_OK && rc != GDEFCORE_ERR_INVALID) {
    stored_free(s);
    return rc;
  }
  return GDEFCORE_OK;
}

/* One stored template into @p rep; returns whether it validated clean. */
static GDEFCORE_Result stored_check(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection, const Stored * s,
    GDEFCORE_Template_Report * rep, size_t * out_issues) {
  size_t before = rep->n;
  GDEFCORE_Result rc;
  if (s->kind == NULL || s->kind_len == 0) {
    rc = report_add(rep, GDEFCORE_ISSUE_KIND, s->name, s->name_len, 0, 0, "", 0,
        "The template has no kind.");
  } else {
    rc = validate_into(catalog, projection, s->kind, s->kind_len, s->body,
        s->body_len, s->name, s->name_len, rep);
  }
  *out_issues = rep->n - before;
  return rc;
}

/* Whether the stored `core.template` type carries a field called kind. */
static int template_type_has_kind(GDEFCORE_Catalog * catalog) {
  size_t count = 0;
  size_t i;
  int found = 0;
  if (gdefcore_type_field_count(catalog, GDEFCORE_TEMPLATE_TYPE,
          sizeof GDEFCORE_TEMPLATE_TYPE - 1, &count) != GDEFCORE_OK) {
    return 1;
  }
  for (i = 0; i < count && !found; i++) {
    char * name = NULL;
    size_t name_len = 0;
    int required = 0;
    int many = 0;
    if (gdefcore_type_field(catalog, GDEFCORE_TEMPLATE_TYPE,
            sizeof GDEFCORE_TEMPLATE_TYPE - 1, i, &name, &name_len, &required,
            &many) == GDEFCORE_OK) {
      found = span_eq(name, name_len, "kind", 4);
      gdefcore_text_free(catalog, name);
    }
  }
  return found;
}

static int touches_type(const GDEFCORE_Changeset * cs, const char * type,
    int ops_mask) {
  size_t i;
  size_t n = gdefcore_changeset_touched_count(cs);
  for (i = 0; i < n; i++) {
    const char * t = NULL;
    size_t tn = 0;
    int op = 0;
    if (gdefcore_changeset_touched_at(cs, i, NULL, NULL, &t, &tn, &op) ==
            GDEFCORE_OK &&
        t != NULL && span_eq(t, tn, type, strlen(type)) && (op & ops_mask) != 0) {
      return 1;
    }
  }
  return 0;
}

static int has_disable(const GDEFCORE_Changeset * cs) {
  size_t i;
  size_t n = gdefcore_changeset_module_count(cs);
  for (i = 0; i < n; i++) {
    const char * name = NULL;
    size_t len = 0;
    int enable = 1;
    if (gdefcore_changeset_module_at(cs, i, &name, &len, &enable) == GDEFCORE_OK &&
        !enable) {
      return 1;
    }
  }
  return 0;
}

/* A view the changeset would leave without its template. */
typedef struct LostViews {
  GDEFCORE_Template_Report * rep;
  int * breaks;
} LostViews;

static GDEFCORE_Result report_lost(void * ctx, const VdTemplateLoss * loss) {
  LostViews * lost = (LostViews *)ctx;
  *lost->breaks = 1;
  return report_add(lost->rep, GDEFCORE_ISSUE_BREAKS, loss->template_name,
      loss->template_name_len, 0, 0, loss->view, loss->view_len,
      "The view %.*s draws with this template, which would %s%s.",
      (int)(loss->view_len > 128 ? 128 : loss->view_len), loss->view,
      loss->wrong_kind ? "not be of kind " : "not be there",
      loss->wrong_kind ? loss->kind : "");
}

GDEFCORE_Result gdefcore_template_preview(GDEFCORE_Changeset * changeset,
    GDEFCORE_Template_Report ** out_report, int * out_risk) {
  GDEFCORE_Catalog * catalog;
  GDEFCORE_Template_Report * rep;
  size_t touched;
  size_t i;
  int rate = GDEFCORE_RISK_LOW;
  int breaks = 0;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (changeset == NULL || out_report == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_report = NULL;
  catalog = gdefcore_changeset_catalog(changeset);
  rep = report_new();
  if (rep == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  touched = gdefcore_changeset_touched_count(changeset);
  /* 1. Every template the changeset writes, as it would be left. */
  for (i = 0; rc == GDEFCORE_OK && i < touched; i++) {
    const char * id = NULL;
    size_t id_len = 0;
    const char * type = NULL;
    size_t type_len = 0;
    int op = 0;
    Stored s;
    size_t issues = 0;
    char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
    if (gdefcore_changeset_touched_at(changeset, i, &id, &id_len, &type,
            &type_len, &op) != GDEFCORE_OK ||
        type == NULL ||
        !span_eq(type, type_len, GDEFCORE_TEMPLATE_TYPE,
            sizeof GDEFCORE_TEMPLATE_TYPE - 1) ||
        op == GDEFCORE_TOUCH_CLEAR ||
        gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
      continue;
    }
    if (op == GDEFCORE_TOUCH_PUBLISH) {
      rc = stored_read(catalog, NULL, GDEFCORE_VIEW_DRAFT, canon, &s);
    } else {
      rc = stored_read(catalog, changeset, GDEFCORE_VIEW_PUBLISHED, canon, &s);
    }
    if (rc == GDEFCORE_ERR_INVALID) {
      rc = GDEFCORE_OK;
      continue;
    }
    if (rc != GDEFCORE_OK) {
      break;
    }
    if (s.kind == NULL && !template_type_has_kind(catalog)) {
      /* A type from before kinds existed cannot carry one: the template is
       * refused at render, which is where it matters, not here. */
      stored_free(&s);
      continue;
    }
    rc = stored_check(catalog, changeset, &s, rep, &issues);
    stored_free(&s);
  }
  /* 1b. Every kind the changeset writes must still build a contract. */
  for (i = 0; rc == GDEFCORE_OK && i < touched; i++) {
    const char * id = NULL;
    size_t id_len = 0;
    const char * type = NULL;
    size_t type_len = 0;
    int op = 0;
    char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
    char * kname = NULL;
    size_t kname_len = 0;
    GDEFCORE_Contract * contract = NULL;
    char * message = NULL;
    GDEFCORE_Result opened;
    if (gdefcore_changeset_touched_at(changeset, i, &id, &id_len, &type,
            &type_len, &op) != GDEFCORE_OK ||
        type == NULL ||
        !span_eq(type, type_len, GDEFCORE_TEMPLATE_KIND_TYPE,
            sizeof GDEFCORE_TEMPLATE_KIND_TYPE - 1) ||
        op == GDEFCORE_TOUCH_CLEAR || op == GDEFCORE_TOUCH_DRAFT ||
        gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
      continue;
    }
    rc = read_one(catalog, op == GDEFCORE_TOUCH_PUBLISH ? NULL : changeset,
        op == GDEFCORE_TOUCH_PUBLISH ? GDEFCORE_VIEW_DRAFT
                                     : GDEFCORE_VIEW_PUBLISHED,
        canon, "name", &kname, &kname_len);
    if (rc == GDEFCORE_ERR_INVALID) {
      rc = GDEFCORE_OK;
      continue;
    }
    if (rc != GDEFCORE_OK) {
      break;
    }
    opened = gdefcore_template_contract_open(catalog, changeset, kname, kname_len,
        &contract, &message);
    if (opened == GDEFCORE_OK) {
      gdefcore_template_contract_close(contract);
    } else if (opened == GDEFCORE_ERR_INVALID || opened == GDEFCORE_ERR_FORMAT) {
      rc = report_add(rep, GDEFCORE_ISSUE_CONTRACT, "", 0, 0, 0, kname,
          kname_len, "%s",
          message == NULL ? "The kind's contract cannot be built." : message);
    } else {
      rc = opened;
    }
    free(message);
    free(kname);
  }
  /* 2. A module operation or a kind edit: what else would stop validating. */
  if (rc == GDEFCORE_OK &&
      (gdefcore_changeset_module_count(changeset) > 0 ||
          touches_type(changeset, GDEFCORE_TEMPLATE_KIND_TYPE,
              GDEFCORE_TOUCH_SAVE | GDEFCORE_TOUCH_PUBLISH))) {
    char ** ids = NULL;
    size_t count = 0;
    rc = gdefcore_entity_ids(catalog, GDEFCORE_TEMPLATE_TYPE,
        sizeof GDEFCORE_TEMPLATE_TYPE - 1, &ids, &count);
    for (i = 0; rc == GDEFCORE_OK && i < count; i++) {
      Stored s;
      GDEFCORE_Template_Report * now = NULL;
      GDEFCORE_Template_Report * then = NULL;
      size_t a = 0;
      size_t b = 0;
      size_t k;
      int staged = 0;
      size_t touched_n = gdefcore_changeset_touched_count(changeset);
      if (strlen(ids[i]) != GDEFCORE_PUBLIC_ID_LEN) {
        continue;
      }
      for (k = 0; k < touched_n; k++) {
        const char * tid = NULL;
        size_t tlen = 0;
        if (gdefcore_changeset_touched_at(changeset, k, &tid, &tlen, NULL, NULL,
                NULL) == GDEFCORE_OK &&
            span_eq(tid, tlen, ids[i], GDEFCORE_PUBLIC_ID_LEN)) {
          staged = 1;
        }
      }
      if (staged) {
        continue; /* already judged as the changeset leaves it */
      }
      rc = stored_read(catalog, NULL, GDEFCORE_VIEW_PUBLISHED, ids[i], &s);
      if (rc == GDEFCORE_ERR_INVALID) {
        rc = GDEFCORE_OK;
        continue;
      }
      if (rc != GDEFCORE_OK) {
        break;
      }
      now = report_new();
      then = report_new();
      if (now == NULL || then == NULL) {
        rc = GDEFCORE_ERR_OOM;
      } else {
        rc = stored_check(catalog, NULL, &s, then, &b);
      }
      if (rc == GDEFCORE_OK) {
        rc = stored_check(catalog, changeset, &s, now, &a);
      }
      if (rc == GDEFCORE_OK && b == 0 && a > 0) {
        rc = report_add(rep, GDEFCORE_ISSUE_BREAKS, s.name, s.name_len,
            now->issues[0].line, now->issues[0].column, now->issues[0].name,
            now->issues[0].name_len,
            "This template would stop validating: %.*s",
            (int)now->issues[0].message_len, now->issues[0].message);
        breaks = 1;
      }
      gdefcore_template_report_free(now);
      gdefcore_template_report_free(then);
      stored_free(&s);
    }
    gdefcore_ids_free(catalog, ids, count);
  }
  /* 3. A module operation can make a kind's contract unbuildable: a name a
   * newly enabled module contributes that the kind already has. Only a
   * contract that builds now and would not is a finding. */
  if (rc == GDEFCORE_OK && gdefcore_changeset_module_count(changeset) > 0) {
    char ** ids = NULL;
    size_t count = 0;
    rc = gdefcore_entity_ids(catalog, GDEFCORE_TEMPLATE_KIND_TYPE,
        sizeof GDEFCORE_TEMPLATE_KIND_TYPE - 1, &ids, &count);
    for (i = 0; rc == GDEFCORE_OK && i < count; i++) {
      char * kname = NULL;
      size_t kname_len = 0;
      GDEFCORE_Contract * now = NULL;
      GDEFCORE_Contract * then = NULL;
      char * message = NULL;
      GDEFCORE_Result before;
      GDEFCORE_Result after;
      if (strlen(ids[i]) != GDEFCORE_PUBLIC_ID_LEN) {
        continue;
      }
      rc = read_one(catalog, changeset, GDEFCORE_VIEW_PUBLISHED, ids[i], "name",
          &kname, &kname_len);
      if (rc == GDEFCORE_ERR_INVALID) {
        rc = GDEFCORE_OK;
        continue;
      }
      if (rc != GDEFCORE_OK) {
        break;
      }
      before = gdefcore_template_contract_open(catalog, NULL, kname, kname_len,
          &now, NULL);
      after = gdefcore_template_contract_open(catalog, changeset, kname,
          kname_len, &then, &message);
      if (before == GDEFCORE_OK &&
          (after == GDEFCORE_ERR_INVALID || after == GDEFCORE_ERR_FORMAT)) {
        rc = report_add(rep, GDEFCORE_ISSUE_CONTRACT, "", 0, 0, 0, kname,
            kname_len, "%s",
            message == NULL ? "The kind's contract cannot be built." : message);
      } else if (after == GDEFCORE_ERR_OOM) {
        rc = after;
      }
      gdefcore_template_contract_close(now);
      gdefcore_template_contract_close(then);
      free(message);
      free(kname);
    }
    gdefcore_ids_free(catalog, ids, count);
  }
  /* 4. A variable a module declares in its manifest, for a kind that does
   * not exist. Only for a module this changeset enables: one already enabled
   * was judged when it was. */
  if (rc == GDEFCORE_OK && gdefcore_changeset_module_count(changeset) > 0 &&
      gdefcore_catalog_host(catalog) != NULL) {
    const GDEFCORE_Module_Contributed ** items = NULL;
    size_t nitems = 0;
    size_t tenant_len = 0;
    const uint8_t * tenant = gdefcore_catalog_tenant(catalog, &tenant_len);
    GDEFCORE_Host * host = gdefcore_catalog_host(catalog);
    rc = gdefcore_module_variables(host, tenant, tenant_len, changeset, &items,
        &nitems);
    for (i = 0; rc == GDEFCORE_OK && i < nitems; i++) {
      const GDEFCORE_Module_Contributed * v = items[i];
      char id[GDEFCORE_PUBLIC_ID_LEN + 1];
      size_t k;
      size_t ops = gdefcore_changeset_module_count(changeset);
      int enabling = 0;
      for (k = 0; k < ops; k++) {
        const char * mname = NULL;
        size_t mlen = 0;
        int enable = 0;
        if (gdefcore_changeset_module_at(changeset, k, &mname, &mlen, &enable) ==
                GDEFCORE_OK &&
            enable && span_eq(mname, mlen, v->module, v->module_len)) {
          enabling = 1;
        }
      }
      if (!enabling) {
        continue;
      }
      rc = find_named(catalog, changeset, GDEFCORE_TEMPLATE_KIND_TYPE, v->kind,
          v->kind_len, id);
      if (rc == GDEFCORE_ERR_INVALID) {
        rc = report_add(rep, GDEFCORE_ISSUE_KIND, "", 0, 0, 0, v->kind,
            v->kind_len,
            "Module %.*s declares template variable %.*s for kind %.*s, which "
            "does not exist.",
            (int)v->module_len, v->module, (int)v->name_len, v->name,
            (int)v->kind_len, v->kind);
      }
    }
    gdefcore_module_declared_free(host, items);
  }
  /* 5. The views that would be left without the template they draw with,
   * which the apply refuses (viewdef.h). */
  if (rc == GDEFCORE_OK) {
    LostViews lost = {rep, &breaks};
    rc = gdefcore_viewdef_templates_lost(changeset, report_lost, &lost);
  }
  if (rc == GDEFCORE_OK) {
    rc = report_finish(rep);
  }
  if (rc == GDEFCORE_OK && out_risk != NULL) {
    rc = gdefcore_changeset_rate(changeset, &rate);
    *out_risk = (rate == GDEFCORE_RISK_HIGH || breaks || has_disable(changeset))
        ? GDEFCORE_RISK_HIGH
        : GDEFCORE_RISK_LOW;
  }
  if (rc != GDEFCORE_OK) {
    gdefcore_template_report_free(rep);
    return rc;
  }
  *out_report = rep;
  return GDEFCORE_OK;
}

/* The name the @p i th touched entity of @p changeset is served under once the
 * changeset is applied, malloc'd, with its canonical id and operation.
 * ERR_INVALID for one that is no template, or that the operation serves under
 * no name. */
static GDEFCORE_Result served_name(GDEFCORE_Changeset * changeset, size_t i,
    char canon[GDEFCORE_PUBLIC_ID_LEN + 1], int * op, char ** name,
    size_t * name_len) {
  const char * id = NULL;
  const char * type = NULL;
  size_t id_len = 0;
  size_t type_len = 0;
  if (gdefcore_changeset_touched_at(changeset, i, &id, &id_len, &type, &type_len,
          op) != GDEFCORE_OK ||
      type == NULL ||
      !span_eq(type, type_len, GDEFCORE_TEMPLATE_TYPE,
          sizeof GDEFCORE_TEMPLATE_TYPE - 1) ||
      gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  /* A publish serves the draft. A draft alone serves nothing new. */
  if (*op == GDEFCORE_TOUCH_PUBLISH) {
    return read_one(gdefcore_changeset_catalog(changeset), NULL,
        GDEFCORE_VIEW_DRAFT, canon, "name", name, name_len);
  }
  if (*op != GDEFCORE_TOUCH_SAVE) {
    return GDEFCORE_ERR_INVALID;
  }
  return read_one(gdefcore_changeset_catalog(changeset), changeset,
      GDEFCORE_VIEW_CURRENT, canon, "name", name, name_len);
}

/* Whether a template the changeset writes would come to be served under a name
 * another template is served under. One that keeps the name it has is not
 * asked about, so what is stored can still be edited. */
static GDEFCORE_Result name_taken(GDEFCORE_Changeset * changeset, int * taken) {
  GDEFCORE_Catalog * catalog = gdefcore_changeset_catalog(changeset);
  const size_t touched = gdefcore_changeset_touched_count(changeset);
  char ** ids = NULL;
  size_t count = 0;
  size_t i;
  size_t k;
  GDEFCORE_Result rc = GDEFCORE_OK;
  *taken = 0;
  for (i = 0; rc == GDEFCORE_OK && !*taken && i < touched; i++) {
    char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
    char * name = NULL;
    char * had = NULL;
    size_t name_len = 0;
    size_t had_len = 0;
    int op = 0;
    rc = served_name(changeset, i, canon, &op, &name, &name_len);
    if (rc == GDEFCORE_ERR_INVALID) {
      rc = GDEFCORE_OK;
      continue;
    }
    if (rc != GDEFCORE_OK) {
      break;
    }
    rc = read_one(catalog, NULL, GDEFCORE_VIEW_PUBLISHED, canon, "name", &had,
        &had_len);
    if (rc == GDEFCORE_OK && span_eq(had, had_len, name, name_len)) {
      free(had);
      free(name);
      continue;
    }
    free(had);
    if (rc == GDEFCORE_ERR_INVALID) {
      rc = GDEFCORE_OK;
    }
    /* The others the changeset writes, as it leaves them. */
    for (k = 0; rc == GDEFCORE_OK && !*taken && k < touched; k++) {
      char other[GDEFCORE_PUBLIC_ID_LEN + 1];
      char * got = NULL;
      size_t got_len = 0;
      int other_op = 0;
      const GDEFCORE_Result one =
          served_name(changeset, k, other, &other_op, &got, &got_len);
      if (one == GDEFCORE_OK) {
        *taken = strcmp(other, canon) != 0 &&
                 span_eq(got, got_len, name, name_len);
        free(got);
      } else if (one != GDEFCORE_ERR_INVALID) {
        rc = one;
      }
    }
    /* And those it leaves alone, as they are served. */
    if (rc == GDEFCORE_OK && ids == NULL) {
      rc = gdefcore_entity_ids(catalog, GDEFCORE_TEMPLATE_TYPE,
          sizeof GDEFCORE_TEMPLATE_TYPE - 1, &ids, &count);
    }
    for (k = 0; rc == GDEFCORE_OK && !*taken && k < count; k++) {
      char * got = NULL;
      size_t got_len = 0;
      size_t t;
      int written = strcmp(ids[k], canon) == 0;
      for (t = 0; !written && t < touched; t++) {
        char other[GDEFCORE_PUBLIC_ID_LEN + 1];
        const char * tid = NULL;
        size_t tid_len = 0;
        int other_op = 0;
        written = gdefcore_changeset_touched_at(changeset, t, &tid, &tid_len,
                      NULL, NULL, &other_op) == GDEFCORE_OK &&
                  other_op != GDEFCORE_TOUCH_DRAFT &&
                  gdefcore_id_canonical(tid, tid_len, other) == GDEFCORE_OK &&
                  strcmp(other, ids[k]) == 0;
      }
      if (written || strlen(ids[k]) != GDEFCORE_PUBLIC_ID_LEN) {
        continue;
      }
      rc = read_one(catalog, NULL, GDEFCORE_VIEW_PUBLISHED, ids[k], "name", &got,
          &got_len);
      if (rc == GDEFCORE_OK) {
        *taken = span_eq(got, got_len, name, name_len);
        free(got);
      } else if (rc == GDEFCORE_ERR_INVALID) {
        rc = GDEFCORE_OK;
      }
    }
    free(name);
  }
  gdefcore_ids_free(catalog, ids, count);
  return rc;
}

GDEFCORE_Result gdefcore_template_vet(GDEFCORE_Changeset * changeset) {
  GDEFCORE_Template_Report * rep = NULL;
  size_t i;
  int refuse = 0;
  GDEFCORE_Result rc;
  if (changeset == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  /* Most changesets write no template and change no module: nothing to read. */
  if (!touches_type(changeset, GDEFCORE_TEMPLATE_TYPE,
          GDEFCORE_TOUCH_SAVE | GDEFCORE_TOUCH_DRAFT | GDEFCORE_TOUCH_PUBLISH) &&
      !touches_type(changeset, GDEFCORE_TEMPLATE_KIND_TYPE,
          GDEFCORE_TOUCH_SAVE | GDEFCORE_TOUCH_PUBLISH) &&
      gdefcore_changeset_module_count(changeset) == 0) {
    return GDEFCORE_OK;
  }
  /* A template is found by its name, so no second one takes it. A module's
   * changeset is never refused for it, nor one that puts a store back
   * (gdefcore_viewdef_held()). */
  if (gdefcore_changeset_module_count(changeset) == 0 &&
      !gdefcore_viewdef_held(changeset)) {
    static const char kTaken[] = "There is already a template of that name.";
    int taken = 0;
    rc = name_taken(changeset, &taken);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    if (taken) {
      rc = gdefcore_changeset_set_refusal(changeset, kTaken, sizeof kTaken - 1);
      return rc == GDEFCORE_OK ? GDEFCORE_ERR_FORMAT : rc;
    }
  }
  rc = gdefcore_template_preview(changeset, &rep, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  for (i = 0; i < gdefcore_template_report_count(rep); i++) {
    GDEFCORE_Template_Issue issue;
    if (gdefcore_template_report_at(rep, i, &issue) == GDEFCORE_OK &&
        issue.reason != GDEFCORE_ISSUE_BREAKS) {
      refuse = 1;
    }
  }
  if (refuse) {
    size_t n = 0;
    const char * text = gdefcore_template_report_text(rep, &n);
    rc = gdefcore_changeset_set_refusal(changeset, text, n);
    gdefcore_template_report_free(rep);
    return rc == GDEFCORE_OK ? GDEFCORE_ERR_FORMAT : rc;
  }
  gdefcore_template_report_free(rep);
  return GDEFCORE_OK;
}

/*
 * Who may edit a template (access-conditions story A8)
 *
 * One permission, ::GDEFCORE_TEMPLATE_EDIT, granted by roles and modules with
 * conditions on the template, and decided by the one gdefcore_access_can().
 * Nothing denies: no module is asked, and a failing source grants nothing.
 */

static const char kNotAllowed[] = "That edit is not allowed.";

GDEFCORE_Result gdefcore_template_edit_declare(GDEFCORE_Catalog * catalog) {
  GDEFCORE_Permission perm;
  if (catalog == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  memset(&perm, 0, sizeof perm);
  perm.size = sizeof perm;
  perm.label = GDEFCORE_TEMPLATE_EDIT_LABEL;
  perm.label_len = sizeof GDEFCORE_TEMPLATE_EDIT_LABEL - 1;
  perm.module_name = "core";
  perm.module_name_len = 4;
  perm.action = GDEFCORE_TEMPLATE_EDIT;
  perm.action_len = sizeof GDEFCORE_TEMPLATE_EDIT - 1;
  perm.condition = GDEFCORE_ACCESS_ANY;
  perm.type_name = GDEFCORE_TEMPLATE_TYPE;
  perm.type_name_len = sizeof GDEFCORE_TEMPLATE_TYPE - 1;
  return gdefcore_access_declare(catalog, &perm);
}

/* One value of a template field as the write leaves it; absent is empty. */
static GDEFCORE_Result read_or_empty(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * cs, int view, const char * id, const char * field,
    char ** out, size_t * out_len) {
  GDEFCORE_Result rc = read_one(catalog, cs, view, id, field, out, out_len);
  if (rc == GDEFCORE_ERR_INVALID) {
    *out = dup_span("", 0);
    *out_len = 0;
    return *out == NULL ? GDEFCORE_ERR_OOM : GDEFCORE_OK;
  }
  return rc;
}

static GDEFCORE_Result refuse_edit(GDEFCORE_Changeset * changeset,
    GDEFCORE_Result rc) {
  (void)gdefcore_changeset_set_refusal(changeset, kNotAllowed,
      sizeof kNotAllowed - 1);
  return rc;
}

/* The fields of a template a grant's condition can be about when it is
 * asked about a write: the kind first, which a template must have. */
enum { kShapeFields = 4 };
static const char * const kShapeName[kShapeFields] = {"kind", "name",
    "attached", "classification"};

/* A template as an edit leaves it. */
typedef struct Shape {
  char * text[kShapeFields];
  size_t len[kShapeFields];
} Shape;

static void shape_free(Shape * shape) {
  size_t i;
  for (i = 0; i < kShapeFields; i++) {
    free(shape->text[i]);
    shape->text[i] = NULL;
    shape->len[i] = 0;
  }
}

/* The template @p canon as @p cs would leave it, read in @p view. A changeset
 * that writes the template holds the whole document it would leave (a save
 * that omits a field keeps it), so a field the write does not mention is read
 * as stored. A field with no value is the empty text. */
static GDEFCORE_Result shape_load(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * cs, int view, const char * canon, Shape * shape) {
  size_t i;
  memset(shape, 0, sizeof *shape);
  for (i = 0; i < kShapeFields; i++) {
    GDEFCORE_Result rc = read_or_empty(catalog, cs, view, canon, kShapeName[i],
        &shape->text[i], &shape->len[i]);
    if (rc != GDEFCORE_OK) {
      shape_free(shape);
      return rc;
    }
  }
  return GDEFCORE_OK;
}

/* gdefcore_access_can() about the template @p canon as stored, 0 on any
 * failure but an allocation's. */
static GDEFCORE_Result can_as_stored(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * canon, int * allowed) {
  GDEFCORE_Result rc = gdefcore_access_can(catalog, request,
      GDEFCORE_TEMPLATE_EDIT, sizeof GDEFCORE_TEMPLATE_EDIT - 1,
      GDEFCORE_TEMPLATE_TYPE, sizeof GDEFCORE_TEMPLATE_TYPE - 1, canon, allowed);
  if (rc != GDEFCORE_OK) {
    *allowed = 0;
  }
  return rc == GDEFCORE_ERR_OOM ? rc : GDEFCORE_OK;
}

/* The decision about the template @p canon left as @p shape: allowed when a
 * grant holds on the template as the edit leaves it and, if it has been
 * stored, on the template as it is stored too. Both, so that a value in
 * @p shape can only narrow what is stored (a move needs the grant for the
 * kind it was and for the kind it becomes). A failure is a no; only an
 * allocation failure is returned. */
static GDEFCORE_Result decide_edit(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * canon, const Shape * shape,
    int * allowed) {
  GDEFCORE_Condition_Value values[kShapeFields];
  size_t revisions = 0;
  int ok = 0;
  size_t i;
  GDEFCORE_Result rc;
  *allowed = 0;
  if (shape->len[0] == 0) {
    return GDEFCORE_OK;  /* a template with no kind */
  }
  for (i = 0; i < kShapeFields; i++) {
    memset(&values[i], 0, sizeof values[i]);
    values[i].size = sizeof values[i];
    values[i].field = kShapeName[i];
    values[i].field_len = strlen(kShapeName[i]);
    values[i].text = shape->text[i];
    values[i].text_len = shape->len[i];
  }
  rc = gdefcore_access_can_with(catalog, request, GDEFCORE_TEMPLATE_EDIT,
      sizeof GDEFCORE_TEMPLATE_EDIT - 1, GDEFCORE_TEMPLATE_TYPE,
      sizeof GDEFCORE_TEMPLATE_TYPE - 1, canon, values, kShapeFields, &ok);
  if (rc != GDEFCORE_OK) {
    return rc == GDEFCORE_ERR_OOM ? rc : GDEFCORE_OK;
  }
  if (!ok) {
    return GDEFCORE_OK;
  }
  rc = gdefcore_entity_revision_count(catalog, canon, GDEFCORE_PUBLIC_ID_LEN,
      &revisions);
  if (rc != GDEFCORE_OK) {
    return rc == GDEFCORE_ERR_OOM ? rc : GDEFCORE_OK;
  }
  if (revisions > 0) {
    rc = can_as_stored(catalog, request, canon, &ok);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
  }
  *allowed = ok;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_template_can_edit(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * template_id, const char * kind,
    size_t kind_len, int * out_allowed) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  Shape shape;
  GDEFCORE_Result rc;
  if (out_allowed != NULL) {
    *out_allowed = 0;
  }
  if (catalog == NULL || request == NULL || template_id == NULL ||
      out_allowed == NULL || (kind == NULL && kind_len != 0)) {
    return GDEFCORE_ERR_INVALID;
  }
  if (gdefcore_id_canonical(template_id, strlen(template_id), canon) !=
      GDEFCORE_OK) {
    return GDEFCORE_OK;
  }
  rc = shape_load(catalog, NULL, GDEFCORE_VIEW_CURRENT, canon, &shape);
  if (rc != GDEFCORE_OK) {
    return rc == GDEFCORE_ERR_OOM ? rc : GDEFCORE_OK;
  }
  if (kind != NULL) {
    char * moved = dup_span(kind, kind_len);
    if (moved == NULL) {
      shape_free(&shape);
      return GDEFCORE_ERR_OOM;
    }
    free(shape.text[0]);
    shape.text[0] = moved;
    shape.len[0] = kind_len;
  }
  rc = decide_edit(catalog, request, canon, &shape, out_allowed);
  shape_free(&shape);
  return rc;
}

int gdefcore_template_may_edit(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * kind, size_t kind_len) {
  char ** ids = NULL;
  size_t count = 0;
  size_t i;
  int found = 0;
  if (catalog == NULL || request == NULL || kind == NULL || kind_len == 0) {
    return 0;
  }
  if (gdefcore_entity_ids(catalog, GDEFCORE_TEMPLATE_TYPE,
          sizeof GDEFCORE_TEMPLATE_TYPE - 1, &ids, &count) != GDEFCORE_OK) {
    return 0;
  }
  for (i = 0; i < count && !found; i++) {
    char * stored = NULL;
    size_t stored_len = 0;
    int ok = 0;
    if (strlen(ids[i]) != GDEFCORE_PUBLIC_ID_LEN) {
      continue;
    }
    if (read_or_empty(catalog, NULL, GDEFCORE_VIEW_CURRENT, ids[i], "kind",
            &stored, &stored_len) != GDEFCORE_OK) {
      continue;
    }
    if (span_eq(stored, stored_len, kind, kind_len) &&
        can_as_stored(catalog, request, ids[i], &ok) == GDEFCORE_OK) {
      found = ok;
    }
    free(stored);
  }
  gdefcore_ids_free(catalog, ids, count);
  return found;
}

GDEFCORE_Result gdefcore_template_authorize(GDEFCORE_Changeset * changeset,
    GDEFCORE_Request * request) {
  GDEFCORE_Catalog * catalog;
  size_t touched;
  size_t i;
  if (changeset == NULL || request == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  catalog = gdefcore_changeset_catalog(changeset);
  touched = gdefcore_changeset_touched_count(changeset);
  for (i = 0; i < touched; i++) {
    const char * id = NULL;
    size_t id_len = 0;
    const char * type = NULL;
    size_t type_len = 0;
    int op = 0;
    char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
    Shape shape;
    const GDEFCORE_Changeset * through;
    int view;
    int allowed = 0;
    GDEFCORE_Result rc;
    if (gdefcore_changeset_touched_at(changeset, i, &id, &id_len, &type,
            &type_len, &op) != GDEFCORE_OK ||
        type == NULL ||
        !span_eq(type, type_len, GDEFCORE_TEMPLATE_TYPE,
            sizeof GDEFCORE_TEMPLATE_TYPE - 1)) {
      continue;
    }
    if (gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
      return refuse_edit(changeset, GDEFCORE_ERR_INVALID);
    }
    /* The template as the write leaves it: what the write stages, else what
     * is stored. A clear leaves the stored one, and a publish makes the draft
     * the template. */
    through = op == GDEFCORE_TOUCH_CLEAR || op == GDEFCORE_TOUCH_PUBLISH
                  ? NULL
                  : changeset;
    view = op == GDEFCORE_TOUCH_PUBLISH ? GDEFCORE_VIEW_DRAFT
                                         : GDEFCORE_VIEW_CURRENT;
    rc = shape_load(catalog, through, view, canon, &shape);
    if (rc != GDEFCORE_OK) {
      return refuse_edit(changeset, rc);
    }
    rc = decide_edit(catalog, request, canon, &shape, &allowed);
    shape_free(&shape);
    if (rc != GDEFCORE_OK) {
      return refuse_edit(changeset, rc);
    }
    if (!allowed) {
      return refuse_edit(changeset, GDEFCORE_ERR_INVALID);
    }
  }
  return GDEFCORE_OK;
}
