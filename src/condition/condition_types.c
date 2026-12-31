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
 * What a condition knows of a field's logical type, shared by the evaluator
 * (condition_eval.c), the list compiler (condition_plan.c) and the validator
 * (condition.c), so that the three read a comparison alike
 * (condition_internal.h says how).
 */

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/access.h>
#include <ghoti.io/defiant-core/entity.h>

#include "condition_internal.h"
#include "../entity/entity_internal.h"

#include <ghoti.io/defiant-core/module.h>

#include <ghoti.io/cutil/allocator.h>
#include <ghoti.io/defiant-storage/defiant-storage.h>

#include <string.h>

int cond_field_info(GDEFCORE_Catalog * catalog, const char * type,
    size_t type_len, const char * name, size_t name_len, CondField * out) {
  size_t count = 0;
  size_t i;
  memset(out, 0, sizeof *out);
  if (gdefcore_type_field_count(catalog, type, type_len, &count) !=
      GDEFCORE_OK) {
    return 1;
  }
  for (i = 0; i < count; i++) {
    char * got = NULL;
    size_t got_len = 0;
    int required = 0;
    int many = 0;
    int match;
    if (gdefcore_type_field(catalog, type, type_len, i, &got, &got_len,
            &required, &many) != GDEFCORE_OK) {
      return 1;
    }
    match = got_len == name_len && memcmp(got, name, name_len) == 0;
    gdefcore_text_free(catalog, got);
    if (match) {
      int personal = 0;
      out->found = 1;
      out->many = many;
      if (gdefcore_type_field_personal(catalog, type, type_len, i, &personal) !=
              GDEFCORE_OK ||
          gdefcore_type_field_type(catalog, type, type_len, i, &out->type,
              &out->scale) != GDEFCORE_OK) {
        return 1;
      }
      out->personal = personal;
      /* A field an access callback decides is unusable in any condition, so
       * that no list can probe it (story A6). */
      out->governed = gdefcore_access_field_governed(catalog, type, type_len,
          name, name_len);
      return 0;
    }
  }
  return 0;
}

/* The last op of @p projection that defines the type, or NULL. */
static const GDEFCORE_Op * type_op(const GDEFCORE_Changeset * projection,
    const char * type, size_t type_len) {
  const GDEFCORE_Op * def = NULL;
  size_t i;
  for (i = 0; projection != NULL && i < projection->nops; i++) {
    const GDEFCORE_Op * op = &projection->ops[i];
    if (op->kind == GDEFCORE_OP_DEFINE &&
        gdefcore_ent_span_eq(op->machine.p, op->machine.n, type, type_len)) {
      def = op;
    }
  }
  return def;
}

/* Whether a field callback of the modules @p projection would leave enabled
 * decides the field. Unknown is governed. */
static int governed_in(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection, const char * type, size_t type_len,
    const char * name, size_t name_len) {
  GDEFCORE_Host * host = gdefcore_catalog_host(catalog);
  const GDEFCORE_Module_Declared_Callback ** items = NULL;
  const uint8_t * tenant;
  size_t tenant_len = 0;
  size_t n = 0;
  size_t i;
  int governed = 0;
  if (host == NULL) {
    return 0;
  }
  tenant = gdefcore_catalog_tenant(catalog, &tenant_len);
  if (gdefcore_module_callbacks(host, tenant, tenant_len, projection, &items,
          &n) != GDEFCORE_OK) {
    return 1;
  }
  for (i = 0; i < n && !governed; i++) {
    governed = items[i]->scope == GDEFCORE_CALLBACK_FIELD &&
               items[i]->type_name_len == type_len &&
               memcmp(items[i]->type_name, type, type_len) == 0 &&
               items[i]->field_len == name_len &&
               memcmp(items[i]->field, name, name_len) == 0;
  }
  gdefcore_module_declared_free(host, items);
  return governed;
}

int cond_field_info_in(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection, const char * type, size_t type_len,
    const char * name, size_t name_len, CondField * out) {
  const GDEFCORE_Op * def = type_op(projection, type, type_len);
  size_t i;
  if (projection == NULL) {
    return cond_field_info(catalog, type, type_len, name, name_len, out);
  }
  if (def == NULL) {
    if (cond_field_info(catalog, type, type_len, name, name_len, out) != 0) {
      return 1;
    }
  } else {
    memset(out, 0, sizeof *out);
    for (i = 0; i < def->ndecls && !out->found; i++) {
      const GDEFCORE_Decl * d = &def->decls[i];
      if (gdefcore_ent_span_eq(d->name.p, d->name.n, name, name_len)) {
        out->found = 1;
        out->many = d->many != 0;
        out->personal = d->personal != 0;
        out->type = d->type;
        out->scale = d->scale;
      }
    }
  }
  if (out->found) {
    out->governed = governed_in(catalog, projection, type, type_len, name,
        name_len);
  }
  return 0;
}

GDEFCORE_Result cond_type_kind(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection, const char * type, size_t type_len,
    int * out_kind) {
  const GDEFCORE_Op * def = type_op(projection, type, type_len);
  if (def != NULL) {
    *out_kind = def->type_kind;
    return GDEFCORE_OK;
  }
  return gdefcore_type_kind(catalog, type, type_len, out_kind);
}

int cond_numeric_type(int type) {
  return type == GDEFSTOR_FIELD_INTEGER || type == GDEFSTOR_FIELD_DECIMAL ||
         type == GDEFSTOR_FIELD_FLOAT || type == GDEFSTOR_FIELD_DATE ||
         type == GDEFSTOR_FIELD_DATETIME;
}

int cond_texty_type(int type) {
  return type == GDEFSTOR_FIELD_TEXT || type == GDEFSTOR_FIELD_REFERENCE;
}

int cond_types_meet(int ta, int sa, int tb, int sb) {
  if (cond_texty_type(ta) && cond_texty_type(tb)) {
    return 1;
  }
  return ta == tb && (ta != GDEFSTOR_FIELD_DECIMAL || sa == sb);
}

int cond_text_holds(const GDEFSTOR_Allocator * alloc, int op,
    const char * hay, size_t hay_len, const uint8_t * folded,
    size_t folded_len) {
  uint8_t * h = NULL;
  size_t hn = 0;
  int result = -1;
  if (gdefstor_text_fold(alloc, (const uint8_t *)hay, hay_len, &h, &hn) ==
      GDEFSTOR_OK) {
    result = gdefstor_text_holds(op == kStartsWith
            ? GDEFSTOR_QUERY_STARTS_WITH
            : GDEFSTOR_QUERY_CONTAINS,
        h, hn, folded, folded_len);
  }
  gcu_allocator_free(alloc, h);
  return result;
}

int cond_now_as(int type, int scale, int64_t now, GDEFSTOR_Value * out) {
  int k;
  memset(out, 0, sizeof *out);
  out->type = type;
  switch (type) {
  case GDEFSTOR_FIELD_INTEGER:
    out->integer = now;
    return 1;
  case GDEFSTOR_FIELD_DECIMAL:
    out->integer = now;
    for (k = 0; k < scale; k++) {
      if (out->integer > INT64_MAX / 10 || out->integer < INT64_MIN / 10) {
        return 0;
      }
      out->integer *= 10;
    }
    return 1;
  case GDEFSTOR_FIELD_FLOAT:
    out->real = (double)now;
    return 1;
  case GDEFSTOR_FIELD_DATE:
    out->integer = now >= 0 ? now / 86400 : -((-now + 86399) / 86400);
    return 1;
  case GDEFSTOR_FIELD_DATETIME:
    if (now > INT64_MAX / 1000 || now < INT64_MIN / 1000) {
      return 0;
    }
    out->integer = now * 1000;
    return 1;
  default:
    return 0;
  }
}
