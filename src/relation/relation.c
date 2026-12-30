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
 * The rows of the relations modules declare: the writes, and the version
 * counter. A row is an entity of `core.relation_row`, its relation's name in
 * `relation` and each column in the field of its kind: an entity or a text
 * column in `c0`..`c3` (text), an integer column in `n0`..`n3` (integer). A
 * relation that has had a row has an entity of `core.relation`, whose
 * `changes` every change to the relation's rows counts in the same changeset,
 * so its version moves with them. Nothing here reads a row for a caller; the
 * evaluator and the list compiler read them (condition.h).
 */

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/relation.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-core/condition.h>

#include <ghoti.io/cutil/allocator.h>
#include <ghoti.io/security/sha256.h>

#include "../entity/entity_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { kRemoveBatch = 500, kTextMax = 256 };

static const char kRowType[] = GDEFCORE_RELATION_ROW_TYPE;
static const char kStateType[] = GDEFCORE_RELATION_STATE_TYPE;
static const char kNameField[] = GDEFCORE_RELATION_FIELD_NAME;
static const char kLang[] = GDEFCORE_RELATION_LANG;
static const char * const kColumnField[GDEFCORE_RELATION_COLUMNS_MAX] = {
    "c0", "c1", "c2", "c3"};
static const char * const kNumberField[GDEFCORE_RELATION_COLUMNS_MAX] = {
    "n0", "n1", "n2", "n3"};

const char * gdefcore_relation_column_field(size_t index) {
  return index < GDEFCORE_RELATION_COLUMNS_MAX ? kColumnField[index] : NULL;
}

const char * gdefcore_relation_number_field(size_t index) {
  return index < GDEFCORE_RELATION_COLUMNS_MAX ? kNumberField[index] : NULL;
}

/* The field of a row that holds column @p index of a column of @p kind. */
static const char * column_of(int kind, size_t index) {
  return kind == GDEFCORE_RELATION_INTEGER ? kNumberField[index]
                                           : kColumnField[index];
}

static GDEFCORE_Field make_field(const char * name, int required, int type) {
  GDEFCORE_Field f;
  memset(&f, 0, sizeof f);
  f.size = sizeof f;
  f.name = name;
  f.name_len = strlen(name);
  f.required = required;
  f.type = type;
  f.indexed = 1;
  return f;
}

/* The two kernel types, defined the first time a relation is written. */
static GDEFCORE_Result ensure_types(GDEFCORE_Catalog * catalog) {
  int kind = 0;
  GDEFCORE_Result rc;
  if (gdefcore_type_kind(catalog, kRowType, strlen(kRowType), &kind) !=
      GDEFCORE_OK) {
    GDEFCORE_Field f[1 + 2 * GDEFCORE_RELATION_COLUMNS_MAX];
    size_t i;
    f[0] = make_field(kNameField, 1, GDEFSTOR_FIELD_TEXT);
    for (i = 0; i < GDEFCORE_RELATION_COLUMNS_MAX; i++) {
      f[1 + i] = make_field(kColumnField[i], 0, GDEFSTOR_FIELD_TEXT);
      f[1 + GDEFCORE_RELATION_COLUMNS_MAX + i] =
          make_field(kNumberField[i], 0, GDEFSTOR_FIELD_INTEGER);
    }
    rc = gdefcore_type_define(catalog, kRowType, strlen(kRowType),
        GDEFCORE_TYPE_CONTENT, f, 1 + 2 * GDEFCORE_RELATION_COLUMNS_MAX);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
  }
  if (gdefcore_type_kind(catalog, kStateType, strlen(kStateType), &kind) !=
      GDEFCORE_OK) {
    GDEFCORE_Field f[2];
    f[0] = make_field("name", 1, GDEFSTOR_FIELD_TEXT);
    f[1] = make_field("changes", 0, GDEFSTOR_FIELD_INTEGER);
    f[1].indexed = 0;
    rc = gdefcore_type_define(catalog, kStateType, strlen(kStateType),
        GDEFCORE_TYPE_CONTENT, f, 2);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
  }
  return GDEFCORE_OK;
}

/* What the declaration says about the relation, if the named module declares
 * it and is enabled. */
typedef struct Declared {
  size_t ncolumns;
  int kinds[GDEFCORE_RELATION_COLUMNS_MAX];
  /* An entity column's target types; none holds any id. */
  size_t ntargets[GDEFCORE_RELATION_COLUMNS_MAX];
  char targets[GDEFCORE_RELATION_COLUMNS_MAX][GDEFSTOR_FIELD_MAX_TARGETS][129];
} Declared;

static GDEFCORE_Result declared(GDEFCORE_Catalog * catalog, const char * module,
    size_t module_len, const char * relation, size_t relation_len,
    Declared * out) {
  GDEFCORE_Host * host = gdefcore_catalog_host(catalog);
  const GDEFCORE_Module_Declared_Relation ** items = NULL;
  size_t n = 0;
  size_t i;
  size_t c;
  size_t tenant_len = 0;
  const uint8_t * tenant = gdefcore_catalog_tenant(catalog, &tenant_len);
  GDEFCORE_Result rc;
  GDEFCORE_Result out_rc = GDEFCORE_ERR_INVALID;
  if (host == NULL || module == NULL || module_len == 0 || relation == NULL ||
      relation_len == 0) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_module_relations(host, tenant, tenant_len, NULL, &items, &n);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  for (i = 0; i < n; i++) {
    const GDEFCORE_Module_Declared_Relation * r = items[i];
    if (r->name_len != relation_len || memcmp(r->name, relation, relation_len) != 0) {
      continue;
    }
    /* The relation is the named module's, or nobody's to this caller. */
    if (r->module_len == module_len && memcmp(r->module, module, module_len) == 0) {
      memset(out, 0, sizeof *out);
      out->ncolumns = r->ncolumns;
      for (c = 0; c < r->ncolumns && c < GDEFCORE_RELATION_COLUMNS_MAX; c++) {
        const GDEFCORE_Module_Relation_Column * col = &r->columns[c];
        size_t k;
        out->kinds[c] = col->kind;
        out->ntargets[c] = col->target_count;
        for (k = 0; k < col->target_count &&
             k < GDEFSTOR_FIELD_MAX_TARGETS &&
             col->target_lens[k] < sizeof out->targets[c][k];
            k++) {
          memcpy(out->targets[c][k], col->targets[k], col->target_lens[k]);
        }
      }
      out_rc = GDEFCORE_OK;
    }
    break;
  }
  gdefcore_module_declared_free(host, items);
  return out_rc;
}

/* An index over each pair of the relation's columns: a rule may equate any two
 * of them with the record at once, and an index over one alone then reads
 * every row that has that one's value. The row type is shared, so relations
 * with columns of the same kinds in the same places share the indexes. */
static GDEFCORE_Result ensure_indexes(GDEFCORE_Catalog * catalog,
    const Declared * decl) {
  GDEFSTOR_IndexSpec want[GDEFCORE_RELATION_COLUMNS_MAX *
      (GDEFCORE_RELATION_COLUMNS_MAX - 1) / 2];
  size_t n = 0;
  size_t i;
  size_t k;
  for (i = 0; i < decl->ncolumns && i < GDEFCORE_RELATION_COLUMNS_MAX; i++) {
    for (k = i + 1; k < decl->ncolumns && k < GDEFCORE_RELATION_COLUMNS_MAX;
         k++) {
      want[n].first = column_of(decl->kinds[i], i);
      want[n].first_len = strlen(want[n].first);
      want[n].second = column_of(decl->kinds[k], k);
      want[n].second_len = strlen(want[n].second);
      n++;
    }
  }
  return n == 0 ? GDEFCORE_OK
                : gdefcore_ent_type_index(catalog, kRowType, strlen(kRowType),
                      want, n);
}

/* A value in the form it is stored in, or 0 when it does not suit the column. */
typedef struct Stored {
  char text[kTextMax + 1];
  size_t len;
} Stored;

static int store_value(int kind, const char * v, size_t n, Stored * out) {
  if (v == NULL && n != 0) {
    return 0;
  }
  if (kind == GDEFCORE_RELATION_ENTITY) {
    char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
    if (gdefcore_id_canonical(v, n, canon) != GDEFCORE_OK) {
      return 0;
    }
    memcpy(out->text, canon, GDEFCORE_PUBLIC_ID_LEN);
    out->len = GDEFCORE_PUBLIC_ID_LEN;
    return 1;
  }
  if (kind == GDEFCORE_RELATION_INTEGER) {
    size_t i = 0;
    int neg = 0;
    long long x = 0;
    int wn;
    if (n > 0 && v[0] == '-') {
      neg = 1;
      i = 1;
    }
    if (n - i < 1 || n - i > 18) {
      return 0;
    }
    for (; i < n; i++) {
      if (v[i] < '0' || v[i] > '9') {
        return 0;
      }
      x = x * 10 + (v[i] - '0');
    }
    wn = snprintf(out->text, sizeof out->text, "%lld", neg ? -x : x);
    if (wn <= 0 || (size_t)wn > kTextMax) {
      return 0;
    }
    out->len = (size_t)wn;
    return 1;
  }
  if (n > kTextMax) {
    return 0;
  }
  if (n > 0) {
    memcpy(out->text, v, n);
  }
  out->len = n;
  return 1;
}

/* ---- finding rows -------------------------------------------------------- */

typedef struct Keep {
  GDEFSTOR_Value values[1 + GDEFCORE_RELATION_COLUMNS_MAX];
  GDEFSTOR_QueryNode leaves[1 + GDEFCORE_RELATION_COLUMNS_MAX];
  const GDEFSTOR_QueryNode * kids[1 + GDEFCORE_RELATION_COLUMNS_MAX];
  GDEFSTOR_QueryNode root;
} Keep;

/* field = value, for one leaf. */
static void leaf_eq(GDEFSTOR_QueryNode * n, const char * field,
    GDEFSTOR_Value * value) {
  memset(n, 0, sizeof *n);
  n->op = GDEFSTOR_QUERY_EQ;
  n->left.kind = GDEFSTOR_QUERY_FIELD;
  n->left.field = field;
  n->left.field_len = strlen(field);
  n->right.kind = GDEFSTOR_QUERY_VALUES;
  n->right.values = value;
  n->right.value_count = 1;
}

/* A stored value as the port's typed constant of its column's field. */
static int column_value(int kind, const Stored * v, GDEFSTOR_Value * out) {
  memset(out, 0, sizeof *out);
  if (kind == GDEFCORE_RELATION_INTEGER) {
    return gdefcore_value_parse(GDEFSTOR_FIELD_INTEGER, 0, v->text, v->len,
               out) == GDEFCORE_OK;
  }
  out->type = GDEFSTOR_FIELD_TEXT;
  out->bytes = (const uint8_t *)v->text;
  out->len = v->len;
  return 1;
}

/* name = relation, and each column given equal to its value. */
static void build_where(Keep * k, const char * relation, size_t relation_len,
    const Stored * stored, const int * given, const Declared * decl) {
  size_t n = 0;
  size_t i;
  memset(k, 0, sizeof *k);
  k->values[0].type = GDEFSTOR_FIELD_TEXT;
  k->values[0].bytes = (const uint8_t *)relation;
  k->values[0].len = relation_len;
  leaf_eq(&k->leaves[0], kNameField, &k->values[0]);
  k->kids[n++] = &k->leaves[0];
  for (i = 0; i < decl->ncolumns; i++) {
    if (!given[i]) {
      continue;
    }
    (void)column_value(decl->kinds[i], &stored[i], &k->values[1 + i]);
    leaf_eq(&k->leaves[1 + i], column_of(decl->kinds[i], i), &k->values[1 + i]);
    k->kids[n++] = &k->leaves[1 + i];
  }
  k->root.op = GDEFSTOR_QUERY_AND;
  k->root.children = k->kids;
  k->root.child_count = n;
}

static GDEFCORE_Result find_rows(GDEFCORE_Catalog * catalog,
    const char * relation, size_t relation_len, const Stored * stored,
    const int * given, const Declared * decl, uint64_t limit, char *** ids,
    size_t * n) {
  Keep keep;
  GDEFSTOR_Query q;
  build_where(&keep, relation, relation_len, stored, given, decl);
  memset(&q, 0, sizeof q);
  q.size = sizeof q;
  q.where = &keep.root;
  q.limit = limit;
  return gdefcore_entity_query_current(catalog, kRowType, strlen(kRowType), &q,
      ids, n, NULL);
}

/* The entity that counts a relation's changes, if it has had a row. */
static GDEFCORE_Result find_state(GDEFCORE_Catalog * catalog,
    const char * relation, size_t relation_len, char out[GDEFCORE_PUBLIC_ID_LEN + 1],
    int * out_found) {
  GDEFSTOR_Value value;
  GDEFSTOR_QueryNode leaf;
  GDEFSTOR_Query q;
  char ** ids = NULL;
  size_t n = 0;
  GDEFCORE_Result rc;
  *out_found = 0;
  memset(&value, 0, sizeof value);
  value.type = GDEFSTOR_FIELD_TEXT;
  value.bytes = (const uint8_t *)relation;
  value.len = relation_len;
  leaf_eq(&leaf, "name", &value);
  memset(&q, 0, sizeof q);
  q.size = sizeof q;
  q.where = &leaf;
  q.limit = 1;
  rc = gdefcore_entity_query_current(catalog, kStateType, strlen(kStateType), &q,
      &ids, &n, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (n > 0) {
    memcpy(out, ids[0], GDEFCORE_PUBLIC_ID_LEN + 1);
    *out_found = 1;
  }
  gdefcore_ids_free(catalog, ids, n);
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_relation_version(GDEFCORE_Catalog * catalog,
    const char * relation, size_t relation_len, uint64_t * out_version) {
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  int found = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || relation == NULL || relation_len == 0 ||
      out_version == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_version = 0;
  rc = find_state(catalog, relation, relation_len, id, &found);
  if (rc != GDEFCORE_OK || !found) {
    return rc;
  }
  return gdefcore_entity_version(catalog, id, GDEFCORE_PUBLIC_ID_LEN,
      out_version);
}

GDEFCORE_Result gdefcore_relation_note_dependency(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * relation, size_t relation_len) {
  GSEC_Sha256 ctx;
  uint8_t dig[GSEC_SHA256_DIGEST_LEN];
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  uint64_t version = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || request == NULL || relation == NULL ||
      relation_len == 0) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_relation_version(catalog, relation, relation_len, &version);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* The relation has no id of its own until it has had a row, so the read is
   * recorded under one the name makes: the same on every node and every run. */
  if (gsec_sha256_init(&ctx) != GSEC_OK ||
      gsec_sha256_update(&ctx, "defiant.relation:", 17) != GSEC_OK ||
      gsec_sha256_update(&ctx, relation, relation_len) != GSEC_OK ||
      gsec_sha256_final(&ctx, dig) != GSEC_OK) {
    return GDEFCORE_ERR_INTERNAL;
  }
  rc = gdefcore_id_encode(dig, id);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  return gdefcore_request_record_dependency(request, id, GDEFCORE_PUBLIC_ID_LEN,
      version);
}

/* ---- writes -------------------------------------------------------------- */

static GDEFCORE_Result one_value(GDEFCORE_Value * v, const char * field,
    const char * text, size_t len, const char ** slot, size_t * len_slot) {
  memset(v, 0, sizeof *v);
  *slot = text;
  *len_slot = len;
  v->size = sizeof *v;
  v->field = field;
  v->field_len = strlen(field);
  v->texts = slot;
  v->text_lens = len_slot;
  v->count = 1;
  return GDEFCORE_OK;
}

/* Check the call and put the values in their stored form. */
static GDEFCORE_Result prepare(GDEFCORE_Catalog * catalog, const char * module,
    size_t module_len, const char * relation, size_t relation_len,
    const char * const * values, const size_t * value_lens, size_t count,
    int allow_free, Stored * stored, int * given, Declared * decl) {
  size_t i;
  GDEFCORE_Result rc;
  if (catalog == NULL || (count > 0 && (values == NULL || value_lens == NULL))) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = declared(catalog, module, module_len, relation, relation_len, decl);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (count != decl->ncolumns) {
    return GDEFCORE_ERR_INVALID;
  }
  for (i = 0; i < count; i++) {
    if (values[i] == NULL) {
      if (!allow_free) {
        return GDEFCORE_ERR_INVALID;
      }
      given[i] = 0;
      continue;
    }
    given[i] = 1;
    if (!store_value(decl->kinds[i], values[i], value_lens[i], &stored[i])) {
      return GDEFCORE_ERR_INVALID;
    }
  }
  return GDEFCORE_OK;
}

/* Each value of a column with targets is the id of a record or reserved id of
 * one of them: ::GDEFCORE_ERR_INVALID when one is not. */
static GDEFCORE_Result check_column_targets(GDEFCORE_Catalog * catalog,
    const Stored * stored, size_t count, const Declared * decl) {
  size_t i;
  for (i = 0; i < count; i++) {
    char * type = NULL;
    size_t type_len = 0;
    size_t k;
    int listed = 0;
    GDEFCORE_Result rc;
    if (decl->kinds[i] != GDEFCORE_RELATION_ENTITY || decl->ntargets[i] == 0) {
      continue;
    }
    rc = gdefcore_entity_type(catalog, stored[i].text, stored[i].len, &type,
        &type_len);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    for (k = 0; k < decl->ntargets[i]; k++) {
      listed |= strlen(decl->targets[i][k]) == type_len &&
                memcmp(decl->targets[i][k], type, type_len) == 0;
    }
    gdefcore_text_free(catalog, type);
    if (!listed) {
      return GDEFCORE_ERR_INVALID;
    }
  }
  return GDEFCORE_OK;
}

/* The state entity of the relation, made if it is not there. */
static GDEFCORE_Result state_entity(GDEFCORE_Catalog * catalog,
    const char * relation, size_t relation_len,
    char out[GDEFCORE_PUBLIC_ID_LEN + 1]) {
  int found = 0;
  GDEFCORE_Result rc = find_state(catalog, relation, relation_len, out, &found);
  if (rc != GDEFCORE_OK || found) {
    return rc;
  }
  return gdefcore_entity_create(catalog, kStateType, strlen(kStateType), out,
      NULL);
}

/* Stage the relation's state: its name and one more change, so that its
 * version moves in the changeset that changes its rows (a save that changed
 * nothing would write nothing, story S6b). */
static GDEFCORE_Result stage_state(GDEFCORE_Catalog * catalog,
    GDEFCORE_Changeset * cs, const char * state_id, const char * relation,
    size_t relation_len) {
  char ** texts = NULL;
  size_t * lens = NULL;
  size_t n = 0;
  uint64_t changes = 0;
  char text[32];
  int wn;
  GDEFCORE_Value vals[2];
  const char * slot[2];
  size_t slot_len[2];
  GDEFCORE_Result rc = gdefcore_entity_values(catalog, NULL,
      GDEFCORE_VIEW_CURRENT, state_id, GDEFCORE_PUBLIC_ID_LEN, kLang,
      strlen(kLang), "changes", 7, &texts, &lens, &n);
  if (rc == GDEFCORE_OK && n == 1) {
    size_t i;
    for (i = 0; i < lens[0]; i++) {
      changes = changes * 10u + (uint64_t)(texts[0][i] - '0');
    }
  }
  if (rc == GDEFCORE_OK) {
    gdefcore_values_free(catalog, texts, lens, n);
  } else if (rc != GDEFCORE_ERR_INVALID) {
    return rc;
  }
  wn = snprintf(text, sizeof text, "%llu", (unsigned long long)(changes + 1));
  if (wn <= 0 || (size_t)wn >= sizeof text) {
    return GDEFCORE_ERR_LIMIT;
  }
  one_value(&vals[0], "name", relation, relation_len, &slot[0], &slot_len[0]);
  one_value(&vals[1], "changes", text, (size_t)wn, &slot[1], &slot_len[1]);
  return gdefcore_entity_save(cs, state_id, GDEFCORE_PUBLIC_ID_LEN, kLang,
      strlen(kLang), vals, 2);
}

/* The first published row among @p ids, or the number of them. */
static GDEFCORE_Result published_row(GDEFCORE_Catalog * catalog,
    char * const * ids, size_t n, size_t * out_at) {
  size_t i;
  for (i = 0; i < n; i++) {
    int state = 0;
    GDEFCORE_Result rc = gdefcore_entity_state(catalog, ids[i],
        GDEFCORE_PUBLIC_ID_LEN, &state);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    if (state == GDEFCORE_STATE_PUBLISHED) {
      break;
    }
  }
  *out_at = i;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_relation_add(GDEFCORE_Catalog * catalog,
    const char * module, size_t module_len, const char * relation,
    size_t relation_len, const char * const * values, const size_t * value_lens,
    size_t count, const char * actor, size_t actor_len, int * out_added) {
  Stored stored[GDEFCORE_RELATION_COLUMNS_MAX];
  int given[GDEFCORE_RELATION_COLUMNS_MAX];
  Declared decl;
  char row_id[GDEFCORE_PUBLIC_ID_LEN + 1];
  char state_id[GDEFCORE_PUBLIC_ID_LEN + 1];
  char ** ids = NULL;
  size_t n = 0;
  size_t at = 0;
  size_t i;
  int unpublished = 0;
  GDEFCORE_Changeset * cs = NULL;
  GDEFCORE_Value vals[1 + GDEFCORE_RELATION_COLUMNS_MAX];
  const char * slot[1 + GDEFCORE_RELATION_COLUMNS_MAX];
  size_t slot_len[1 + GDEFCORE_RELATION_COLUMNS_MAX];
  GDEFCORE_Result rc;
  if (out_added != NULL) {
    *out_added = 0;
  }
  memset(stored, 0, sizeof stored);
  memset(given, 0, sizeof given);
  rc = prepare(catalog, module, module_len, relation, relation_len, values,
      value_lens, count, 0, stored, given, &decl);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = ensure_types(catalog);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = find_rows(catalog, relation, relation_len, stored, given, &decl,
      kRemoveBatch, &ids, &n);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = published_row(catalog, ids, n, &at);
  if (rc == GDEFCORE_OK && n > 0 && at == n) {
    /* There, and not published, so it grants nothing: publish it. */
    memcpy(row_id, ids[0], GDEFCORE_PUBLIC_ID_LEN + 1);
    unpublished = 1;
  }
  gdefcore_ids_free(catalog, ids, n);
  if (rc != GDEFCORE_OK || (n > 0 && !unpublished)) {
    return rc; /* already there */
  }
  /* Only a row that is added is checked: one that is there stays, and can be
   * removed, whatever its values have become. */
  rc = check_column_targets(catalog, stored, count, &decl);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* Only now that a row will be written may the schema change, and before the
   * changeset is prepared over it. */
  rc = ensure_indexes(catalog, &decl);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = state_entity(catalog, relation, relation_len, state_id);
  if (rc == GDEFCORE_OK && !unpublished) {
    rc = gdefcore_entity_create(catalog, kRowType, strlen(kRowType), row_id,
        NULL);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_changeset_prepare(catalog, actor, actor_len, &cs);
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  one_value(&vals[0], kNameField, relation, relation_len, &slot[0], &slot_len[0]);
  for (i = 0; i < count; i++) {
    one_value(&vals[1 + i], column_of(decl.kinds[i], i), stored[i].text,
        stored[i].len,
        &slot[1 + i], &slot_len[1 + i]);
  }
  rc = unpublished
           ? gdefcore_entity_publish(cs, row_id, GDEFCORE_PUBLIC_ID_LEN)
           : gdefcore_entity_save(cs, row_id, GDEFCORE_PUBLIC_ID_LEN, kLang,
                 strlen(kLang), vals, 1 + count);
  if (rc == GDEFCORE_OK) {
    /* The same changeset touches the relation, so its version moves with the
     * row or not at all. */
    rc = stage_state(catalog, cs, state_id, relation, relation_len);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_changeset_apply(cs, NULL, 0);
  }
  gdefcore_changeset_destroy(cs);
  if (rc == GDEFCORE_OK && out_added != NULL) {
    *out_added = 1;
  }
  return rc;
}

GDEFCORE_Result gdefcore_relation_remove(GDEFCORE_Catalog * catalog,
    const char * module, size_t module_len, const char * relation,
    size_t relation_len, const char * const * values, const size_t * value_lens,
    size_t count, const char * actor, size_t actor_len, size_t * out_removed) {
  Stored stored[GDEFCORE_RELATION_COLUMNS_MAX];
  int given[GDEFCORE_RELATION_COLUMNS_MAX];
  Declared decl;
  size_t removed = 0;
  int pass;
  GDEFCORE_Result rc;
  if (out_removed != NULL) {
    *out_removed = 0;
  }
  memset(stored, 0, sizeof stored);
  memset(given, 0, sizeof given);
  rc = prepare(catalog, module, module_len, relation, relation_len, values,
      value_lens, count, 1, stored, given, &decl);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = ensure_types(catalog);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* In batches, each one changeset with the bump of the version. */
  for (pass = 0; pass < 1000; pass++) {
    char ** ids = NULL;
    size_t n = 0;
    size_t i;
    GDEFCORE_Changeset * cs = NULL;
    char state_id[GDEFCORE_PUBLIC_ID_LEN + 1];
    rc = find_rows(catalog, relation, relation_len, stored, given, &decl,
        kRemoveBatch, &ids, &n);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    if (n == 0) {
      gdefcore_ids_free(catalog, ids, n);
      break;
    }
    rc = state_entity(catalog, relation, relation_len, state_id);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_prepare(catalog, actor, actor_len, &cs);
    }
    for (i = 0; rc == GDEFCORE_OK && i < n; i++) {
      rc = gdefcore_entity_clear(cs, ids[i], GDEFCORE_PUBLIC_ID_LEN);
    }
    if (rc == GDEFCORE_OK) {
      rc = stage_state(catalog, cs, state_id, relation, relation_len);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, NULL, 0);
    }
    gdefcore_changeset_destroy(cs);
    gdefcore_ids_free(catalog, ids, n);
    if (rc != GDEFCORE_OK) {
      break;
    }
    removed += n;
    if (n < kRemoveBatch) {
      break;
    }
  }
  if (out_removed != NULL) {
    *out_removed = removed;
  }
  return rc;
}
