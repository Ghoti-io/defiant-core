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
 * The value a view result template reads, and the draw (viewdraw.h).
 *
 * The shape is static: it comes from the shown paths as the query has them,
 * never from the data, so every record and item has every key. Every string
 * and map key is made by text_of() and set(), which tag it for the strictest
 * encoding; nothing else here makes one.
 */

#include <ghoti.io/defiant-core/macros.h>

#include "../entity/entity_view.h"
#include "render_internal.h"
#include "viewdraw.h"

#include <ghoti.io/defiant-core/access.h>
#include <ghoti.io/defiant-core/negotiate.h>
#include <ghoti.io/defiant-core/viewdef.h>
#include <ghoti.io/cutil/allocator.h>
#include <ghoti.io/defiant-storage/model.h>
#include <ghoti.io/security/secret.h>
#include <ghoti.io/security/sha256.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The template's budget when the caller names none: a base, and an amount for
 * each node and byte of the value. The stored table and list need under ten a
 * node for a blog's posts (render.md); the rest is room for a site's own
 * template to do more with each. */
#define VIEWDRAW_FUEL_BASE 1000000ull
#define VIEWDRAW_FUEL_PER_NODE 64ull
#define VIEWDRAW_FUEL_PER_BYTE 1ull

#define NONE SIZE_MAX

enum { kCell, kRecord, kList };

/* One key below a record or an item, merged from every shown path. */
typedef struct Shape {
  const char * key;
  int kind;
  size_t field;     /* a cell's shown field */
  size_t record;    /* the query node of the record; NONE */
  size_t list_node; /* a list's resolved node */
  size_t first;     /* what is under it */
  size_t next;      /* the next key beside it */
} Shape;

typedef struct Draw {
  GDEFCORE_Catalog * catalog;
  const VdQuery * q;
  const VdRows * rows;
  GLTANG_ValueDescription * d;
  Shape * shape; /* shape[0] is the row itself */
  size_t shapes;
  /* For each row: the row it is under, its first item row and the next of its
   * holder's. */
  size_t * parent;
  size_t * child;
  size_t * sibling;
  GDEFCORE_Result rc;
} Draw;

static void said(Draw * b, GLTANG_Result rc) {
  if (rc == GLTANG_OK || b->rc != GDEFCORE_OK) {
    return;
  }
  b->rc = rc == GLTANG_ERR_LIMIT   ? GDEFCORE_ERR_LIMIT
          : rc == GLTANG_ERR_OOM   ? GDEFCORE_ERR_OOM
          : rc == GLTANG_ERR_INVALID ? GDEFCORE_ERR_INVALID
                                     : GDEFCORE_ERR_INTERNAL;
}

/* ---- the nodes ----------------------------------------------------------- */

static GLTANG_ValueRef null_of(Draw * b) {
  GLTANG_ValueRef out = {0, 0};
  if (b->rc == GDEFCORE_OK) {
    said(b, gltang_value_null(b->d, &out));
  }
  return out;
}

static GLTANG_ValueRef bool_of(Draw * b, int value) {
  GLTANG_ValueRef out = {0, 0};
  if (b->rc == GDEFCORE_OK) {
    said(b, gltang_value_bool(b->d, value != 0, &out));
  }
  return out;
}

static GLTANG_ValueRef count_of(Draw * b, uint64_t value) {
  GLTANG_ValueRef out = {0, 0};
  if (b->rc == GDEFCORE_OK) {
    said(b, gltang_value_integer(b->d,
                value > INT64_MAX ? INT64_MAX : (int64_t)value, &out));
  }
  return out;
}

static GLTANG_ValueRef integer_of(Draw * b, int64_t value) {
  GLTANG_ValueRef out = {0, 0};
  if (b->rc == GDEFCORE_OK) {
    said(b, gltang_value_integer(b->d, value, &out));
  }
  return out;
}

/* The one place a string is made. */
static GLTANG_ValueRef text_of(Draw * b, const char * s, size_t n) {
  GLTANG_ValueRef out = {0, 0};
  if (b->rc == GDEFCORE_OK) {
    said(b, gltang_value_string(b->d, s == NULL ? "" : s, s == NULL ? 0 : n,
                GLTANG_UNICODE_STRING_TYPE_HTML_ATTRIBUTE, &out));
  }
  return out;
}

static GLTANG_ValueRef name_of(Draw * b, const char * s) {
  return text_of(b, s, s == NULL ? 0 : strlen(s));
}

/* A string, or null where there is none. */
static GLTANG_ValueRef maybe_of(Draw * b, const char * s, size_t n) {
  return s == NULL ? null_of(b) : text_of(b, s, n);
}

static GLTANG_ValueRef map_of(Draw * b) {
  GLTANG_ValueRef out = {0, 0};
  if (b->rc == GDEFCORE_OK) {
    said(b, gltang_value_map(b->d, &out));
  }
  return out;
}

static GLTANG_ValueRef array_of(Draw * b) {
  GLTANG_ValueRef out = {0, 0};
  if (b->rc == GDEFCORE_OK) {
    said(b, gltang_value_array(b->d, &out));
  }
  return out;
}

/* The one place a key is set. */
static void set(Draw * b, GLTANG_ValueRef map, const char * key,
    GLTANG_ValueRef value) {
  if (b->rc == GDEFCORE_OK) {
    said(b, gltang_value_map_set(b->d, map, key, strlen(key),
                GLTANG_UNICODE_STRING_TYPE_HTML_ATTRIBUTE, value));
  }
}

static void push(Draw * b, GLTANG_ValueRef array, GLTANG_ValueRef value) {
  if (b->rc == GDEFCORE_OK) {
    said(b, gltang_value_array_push(b->d, array, value));
  }
}

/* ---- the shape ----------------------------------------------------------- */

/* The key @p step under @p at, made if it is not there. Two paths that want
 * one key to be two things are a defect upstream, never merged. */
static size_t under(Draw * b, size_t at, const VdPathStep * step, int kind,
    size_t field) {
  size_t * link = &b->shape[at].first;
  Shape * s;
  while (*link != NONE) {
    s = &b->shape[*link];
    if (strcmp(s->key, step->key) != 0) {
      link = &s->next;
      continue;
    }
    if (s->kind != kind ||
        (kind == kList && s->list_node != step->list_node) ||
        (kind != kCell && step->record != NONE && s->record != NONE &&
            s->record != step->record)) {
      b->rc = GDEFCORE_ERR_INTERNAL;
    }
    if (kind != kCell && s->record == NONE) {
      s->record = step->record;
    }
    return *link;
  }
  *link = b->shapes++;
  s = &b->shape[*link];
  s->key = step->key;
  s->kind = kind;
  s->field = field;
  s->record = kind == kCell ? NONE : step->record;
  s->list_node = step->list_node;
  s->first = NONE;
  s->next = NONE;
  return *link;
}

static void shape_of(Draw * b) {
  const GDEFCORE_Allocator * alloc = gdefcore_ent_catalog_allocator(b->catalog);
  size_t count = 1;
  size_t f;
  size_t i;
  for (f = 0; f < b->q->view->field_count; f++) {
    count += b->q->paths[f].count;
  }
  b->shape = (Shape *)gcu_allocator_calloc(alloc, count, sizeof *b->shape);
  if (b->shape == NULL) {
    b->rc = GDEFCORE_ERR_OOM;
    return;
  }
  b->shape[0].first = NONE;
  b->shape[0].next = NONE;
  b->shapes = 1;
  for (f = 0; b->rc == GDEFCORE_OK && f < b->q->view->field_count; f++) {
    const VdPath * path = &b->q->paths[f];
    size_t at = 0;
    for (i = 0; b->rc == GDEFCORE_OK && i < path->count; i++) {
      const VdPathStep * step = &path->steps[i];
      at = under(b, at, step,
          i + 1 == path->count ? kCell : step->list ? kList : kRecord, f);
    }
  }
}

/* ---- the rows ------------------------------------------------------------ */

/* The rows are depth first: each one's holder is the last row one level up,
 * which must be of the list it names. */
static void tree_of(Draw * b) {
  const GDEFCORE_Allocator * alloc = gdefcore_ent_catalog_allocator(b->catalog);
  size_t n = b->rows->count;
  size_t stack[GDEFSTOR_NESTED_MAX_DEPTH + 1];
  size_t depth = 0;
  size_t * last;
  size_t r;
  b->parent = (size_t *)gcu_allocator_calloc(alloc, n + 1, sizeof *b->parent);
  b->child = (size_t *)gcu_allocator_calloc(alloc, n + 1, sizeof *b->child);
  b->sibling =
      (size_t *)gcu_allocator_calloc(alloc, n + 1, sizeof *b->sibling);
  last = (size_t *)gcu_allocator_calloc(alloc, n + 1, sizeof *last);
  if (b->parent == NULL || b->child == NULL || b->sibling == NULL ||
      last == NULL) {
    b->rc = GDEFCORE_ERR_OOM;
    n = 0;
  }
  for (r = 0; r < n; r++) {
    b->child[r] = NONE;
    b->sibling[r] = NONE;
    last[r] = NONE;
  }
  for (r = 0; r < n; r++) {
    const VdRow * row = &b->rows->rows[r];
    size_t d = row->pair_count;
    size_t holder;
    if (d > GDEFSTOR_NESTED_MAX_DEPTH || d > depth ||
        (d == 0) != (row->node == 0)) {
      b->rc = GDEFCORE_ERR_INTERNAL;
      break;
    }
    b->parent[r] = NONE;
    stack[d] = r;
    depth = d + 1;
    if (d == 0) {
      continue;
    }
    holder = stack[d - 1];
    if (row->node != row->list_node[d - 1] ||
        b->rows->rows[holder].node != (d == 1 ? 0 : row->list_node[d - 2])) {
      b->rc = GDEFCORE_ERR_INTERNAL;
      break;
    }
    b->parent[r] = holder;
    if (last[holder] == NONE) {
      b->child[holder] = r;
    } else {
      b->sibling[last[holder]] = r;
    }
    last[holder] = r;
  }
  gcu_allocator_free(alloc, last);
}

/* ---- the value ----------------------------------------------------------- */

static const char * type_name(int type) {
  switch (type) {
  case GDEFSTOR_FIELD_TEXT:
    return "text";
  case GDEFSTOR_FIELD_INTEGER:
    return "integer";
  case GDEFSTOR_FIELD_DECIMAL:
    return "decimal";
  case GDEFSTOR_FIELD_FLOAT:
    return "float";
  case GDEFSTOR_FIELD_BOOLEAN:
    return "boolean";
  case GDEFSTOR_FIELD_DATE:
    return "date";
  case GDEFSTOR_FIELD_DATETIME:
    return "datetime";
  case GDEFSTOR_FIELD_REFERENCE:
    return "reference";
  default:
    return "";
  }
}

/* The record of query node @p node that @p row, or a row it is under, holds. */
static const VdRowRecord * record_of(const Draw * b, size_t row, size_t node) {
  while (row != NONE) {
    const VdRow * r = &b->rows->rows[row];
    size_t i;
    for (i = 0; i < r->record_count; i++) {
      if (r->records[i].node == node) {
        return &r->records[i];
      }
    }
    row = b->parent[row];
  }
  return NULL;
}

static GLTANG_ValueRef cell_value(Draw * b, const VdCell * cell, int scale) {
  GDEFCORE_Text text = {NULL, 0};
  GLTANG_ValueRef out;
  GDEFCORE_Result rc;
  if (cell->value.subject != NULL) {
    /* Still sealed: sealed or not, it is not printed. */
    b->rc = GDEFCORE_ERR_INTERNAL;
    return null_of(b);
  }
  switch (cell->value.type) {
  case 0:
    return null_of(b);
  case GDEFSTOR_FIELD_BOOLEAN:
    return bool_of(b, cell->value.integer != 0);
  case GDEFSTOR_FIELD_INTEGER:
    return integer_of(b, cell->value.integer);
  default:
    break;
  }
  rc = gdefcore_ent_value_text(gdefcore_ent_catalog_allocator(b->catalog), &cell->value, scale, &text);
  if (rc != GDEFCORE_OK) {
    b->rc = rc;
    return null_of(b);
  }
  out = text_of(b, text.p, text.n);
  /* It may be a person's plaintext. */
  gsec_wipe(text.p, text.n);
  gcu_allocator_free(gdefcore_ent_catalog_allocator(b->catalog), text.p);
  return out;
}

static GLTANG_ValueRef cell_of(Draw * b, size_t row, size_t field) {
  const VdCell * cell = &b->rows->rows[row].cells[field];
  GLTANG_ValueRef map = map_of(b);
  if (cell->locked) {
    set(b, map, "value", null_of(b));
    set(b, map, "lang", null_of(b));
  } else {
    set(b, map, "value",
        cell_value(b, cell, b->q->view->fields[field].leaf.scale));
    set(b, map, "lang",
        maybe_of(b, cell->value.type == 0 ? NULL : cell->language,
            cell->language_len));
  }
  set(b, map, "locked", bool_of(b, cell->locked));
  return map;
}

static void keys_of(Draw * b, size_t row, size_t at, GLTANG_ValueRef map);

/* A record at @p row: the row itself when @p own, which is what actions are
 * answered about. */
static GLTANG_ValueRef record_value(Draw * b, size_t row, size_t at,
    size_t node, int own) {
  const VdRow * r = &b->rows->rows[row];
  const VdRowRecord * record = node == NONE ? NULL : record_of(b, row, node);
  const char * id = record == NULL ? NULL : record->id;
  GLTANG_ValueRef map = map_of(b);
  GLTANG_ValueRef can = map_of(b);
  size_t a;
  if (node != NONE && record == NULL) {
    b->rc = GDEFCORE_ERR_INTERNAL;
  }
  set(b, map, "#id", maybe_of(b, id, id == NULL ? 0 : strlen(id)));
  set(b, map, "#type",
      id == NULL ? null_of(b) : name_of(b, record->type));
  for (a = 0; a < b->q->action_count; a++) {
    set(b, can, b->q->actions[a],
        bool_of(b, own && id != NULL && r->has_actions &&
                       (r->actions >> a & 1u) != 0));
  }
  set(b, map, "#can", can);
  keys_of(b, row, at, map);
  return map;
}

static GLTANG_ValueRef list_value(Draw * b, size_t row, const Shape * s,
    size_t at) {
  const VdRow * r = &b->rows->rows[row];
  GLTANG_ValueRef map = map_of(b);
  GLTANG_ValueRef items = array_of(b);
  uint64_t total = 0;
  int locked = 0;
  size_t item;
  size_t i;
  for (i = 0; i < r->locked_count; i++) {
    locked |= r->locked[i] == s->list_node;
  }
  for (item = b->child[row]; b->rc == GDEFCORE_OK && item != NONE;
      item = b->sibling[item]) {
    if (b->rows->rows[item].node != s->list_node) {
      continue;
    }
    total = b->rows->rows[item].list_total;
    push(b, items, record_value(b, item, at, s->record, 1));
  }
  set(b, map, "items", items);
  set(b, map, "total", count_of(b, total));
  set(b, map, "locked", bool_of(b, locked));
  return map;
}

/* Every key under @p at, from @p row, into @p map. */
static void keys_of(Draw * b, size_t row, size_t at, GLTANG_ValueRef map) {
  size_t i;
  for (i = b->shape[at].first; b->rc == GDEFCORE_OK && i != NONE;
      i = b->shape[i].next) {
    const Shape * s = &b->shape[i];
    if (s->kind == kCell) {
      set(b, map, s->key, cell_of(b, row, s->field));
    } else if (s->kind == kList) {
      set(b, map, s->key, list_value(b, row, s, i));
    } else {
      set(b, map, s->key, record_value(b, row, i, s->record, 0));
    }
  }
}

static GLTANG_ValueRef columns_value(Draw * b) {
  GLTANG_ValueRef out = array_of(b);
  size_t f;
  size_t i;
  for (f = 0; b->rc == GDEFCORE_OK && f < b->q->view->field_count; f++) {
    const VdShown * shown = &b->q->view->fields[f];
    const VdPath * path = &b->q->paths[f];
    GLTANG_ValueRef column = map_of(b);
    GLTANG_ValueRef steps = array_of(b);
    set(b, column, "key", name_of(b, shown->path));
    set(b, column, "label",
        name_of(b, shown->label != NULL && shown->label[0] != '\0'
                       ? shown->label
                       : shown->path));
    set(b, column, "type", name_of(b, type_name(shown->leaf.type)));
    for (i = 0; i < path->count; i++) {
      GLTANG_ValueRef step = map_of(b);
      set(b, step, "key", name_of(b, path->steps[i].key));
      set(b, step, "list", bool_of(b, path->steps[i].list));
      push(b, steps, step);
    }
    set(b, column, "steps", steps);
    push(b, out, column);
  }
  return out;
}

/* ---- the controls -------------------------------------------------------- */

/* Whether a visitor may give argument @p i. */
static int visitors(const GDEFCORE_ViewDef_Resolved * v, size_t i) {
  return v->args[i].source == GDEFCORE_VIEW_SOURCE_URL ||
         v->args[i].source == GDEFCORE_VIEW_SOURCE_EXPOSED;
}

/* The arguments a link carries: what the visitor gave of what a visitor may
 * give. Never the principal, a fixed value or a default. */
static int carried(const VdQuery * q, size_t i) {
  return visitors(q->view, i) && (q->given >> i & 1u) != 0 &&
         q->arg_values[i] != NULL;
}

/* The run's sort, or NULL where it is the one a link without one gets. */
static const char * carried_sort(const VdQuery * q) {
  return q->view->sort_count > 0 && q->sort_name != NULL &&
                 strcmp(q->sort_name, q->view->sorts[0].name) != 0
             ? q->sort_name
             : NULL;
}

/* @p s percent-encoded at @p to, all but the unreserved bytes; where it ends.
 */
static char * encoded(char * to, const char * s, size_t n) {
  static const char hex[] = "0123456789ABCDEF";
  size_t i;
  for (i = 0; i < n; i++) {
    const unsigned char c = (unsigned char)s[i];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
        c == '~') {
      *to++ = (char)c;
    } else {
      *to++ = '%';
      *to++ = hex[c >> 4];
      *to++ = hex[c & 15];
    }
  }
  return to;
}

static char * pair_of(char * to, char * from, const char * name,
    const char * value, size_t len) {
  *to = to == from ? '?' : '&';
  to = encoded(to + 1, name, strlen(name));
  *to++ = '=';
  return encoded(to, value, len);
}

/* The view's address with what the visitor gave, the sort @p sort (NULL: the
 * first) and page @p page (1: none). It is not localized: a template writes it
 * through url(). */
static GLTANG_ValueRef href_of(Draw * b, const char * sort, uint64_t page) {
  const GDEFCORE_Allocator * alloc = gdefcore_ent_catalog_allocator(b->catalog);
  const VdQuery * q = b->q;
  GLTANG_ValueRef out = {0, 0};
  char number[24];
  int digits =
      snprintf(number, sizeof number, "%llu", (unsigned long long)page);
  size_t cap = q->base_path_len + sizeof "&sort=&page=" + sizeof number +
               (sort != NULL ? 3 * strlen(sort) : 0);
  char * buf;
  char * from;
  char * to;
  size_t i;
  if (b->rc != GDEFCORE_OK) {
    return out;
  }
  for (i = 0; i < q->view->arg_count; i++) {
    if (carried(q, i)) {
      cap += 2 + 3 * (strlen(q->view->args[i].name) + q->arg_lens[i]);
    }
  }
  buf = (char *)gcu_allocator_malloc(alloc, cap);
  if (buf == NULL) {
    b->rc = GDEFCORE_ERR_OOM;
    return out;
  }
  memcpy(buf, q->base_path, q->base_path_len);
  from = to = buf + q->base_path_len;
  for (i = 0; i < q->view->arg_count; i++) {
    if (carried(q, i)) {
      to = pair_of(to, from, q->view->args[i].name, q->arg_values[i],
          q->arg_lens[i]);
    }
  }
  if (sort != NULL) {
    to = pair_of(to, from, "sort", sort, strlen(sort));
  }
  if (page > 1 && digits > 0) {
    to = pair_of(to, from, "page", number, (size_t)digits);
  }
  out = text_of(b, buf, (size_t)(to - buf));
  gcu_allocator_free(alloc, buf);
  return out;
}

static void named(Draw * b, GLTANG_ValueRef array, const char * name,
    size_t name_len, const char * value, size_t value_len) {
  GLTANG_ValueRef map = map_of(b);
  set(b, map, "name", text_of(b, name, name_len));
  set(b, map, "value", text_of(b, value, value_len));
  push(b, array, map);
}

static int hex_of(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  return c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* Take the escapes of a query's name or value, in place; its new length. */
static size_t unescaped(char * s, size_t n) {
  size_t at = 0;
  size_t i;
  for (i = 0; i < n; i++) {
    const int hi = s[i] == '%' && i + 2 < n ? hex_of(s[i + 1]) : -1;
    const int lo = hi < 0 ? -1 : hex_of(s[i + 2]);
    if (lo >= 0) {
      s[at++] = (char)(hi * 16 + lo);
      i += 2;
    } else {
      s[at++] = s[i] == '+' ? ' ' : s[i];
    }
  }
  return at;
}

/* The form's action: the base path in the request's language. Submitting a GET
 * form replaces the action's query, so what a language method put there goes
 * into @p hidden. */
static GLTANG_ValueRef action_of(Draw * b, GLTANG_ValueRef hidden) {
  const VdQuery * q = b->q;
  char * link = NULL;
  size_t len = 0;
  char * query;
  char * end;
  GLTANG_ValueRef out;
  GDEFCORE_Result rc = GDEFCORE_ERR_INVALID;
  if (b->rc != GDEFCORE_OK) {
    return null_of(b);
  }
  /* A sample has no request. */
  if (q->request != NULL) {
    rc = gdefcore_language_link(b->catalog, q->request, NULL, q->base_path,
        q->base_path_len, NULL, 0, &link, &len);
  }
  if (rc == GDEFCORE_ERR_INVALID) {
    return text_of(b, q->base_path, q->base_path_len);
  }
  if (rc != GDEFCORE_OK) {
    b->rc = rc;
    return null_of(b);
  }
  end = link + len;
  query = (char *)memchr(link, '?', len);
  out = text_of(b, link, query != NULL ? (size_t)(query - link) : len);
  while (query != NULL && ++query < end) {
    char * next = (char *)memchr(query, '&', (size_t)(end - query));
    char * stop = next != NULL ? next : end;
    char * equals = (char *)memchr(query, '=', (size_t)(stop - query));
    char * value = equals != NULL ? equals + 1 : stop;
    const size_t name_len = (size_t)((equals != NULL ? equals : stop) - query);
    const size_t value_len = (size_t)(stop - value);
    named(b, hidden, query, unescaped(query, name_len), value,
        unescaped(value, value_len));
    query = next;
  }
  gdefcore_text_free(b->catalog, link);
  return out;
}

/* `view.nav`: where the pager, the sort choice and the argument form lead;
 * null for a run with no base path. */
static GLTANG_ValueRef nav_value(Draw * b) {
  const VdQuery * q = b->q;
  const GDEFCORE_ViewDef_Resolved * v = q->view;
  GLTANG_ValueRef nav;
  GLTANG_ValueRef form;
  GLTANG_ValueRef sorts;
  GLTANG_ValueRef hidden;
  GLTANG_ValueRef fields;
  const uint64_t page = q->page > 0 ? q->page : 1;
  uint64_t last = 0;
  size_t i;
  if (q->base_path_len == 0) {
    return null_of(b);
  }
  nav = map_of(b);
  if (b->rows->has_total && b->rows->total > 0 && v->page_size > 0) {
    last = (b->rows->total - 1) / v->page_size + 1;
  }
  /* From past the end, back goes to the last page that has rows. */
  set(b, nav, "prev",
      page > 1 ? href_of(b, carried_sort(q),
                     page - 1 < last ? page - 1 : last > 0 ? last : 1)
               : null_of(b));
  set(b, nav, "next",
      page < last ? href_of(b, carried_sort(q), page + 1) : null_of(b));
  sorts = array_of(b);
  for (i = 0; b->rc == GDEFCORE_OK && i < v->sort_count; i++) {
    GLTANG_ValueRef sort = map_of(b);
    set(b, sort, "name", name_of(b, v->sorts[i].name));
    set(b, sort, "label", name_of(b, v->sorts[i].label));
    /* Another order starts at its first page. */
    set(b, sort, "href", href_of(b, i == 0 ? NULL : v->sorts[i].name, 1));
    set(b, sort, "current",
        bool_of(b, q->sort_name != NULL &&
                       strcmp(q->sort_name, v->sorts[i].name) == 0));
    push(b, sorts, sort);
  }
  set(b, nav, "sorts", sorts);
  form = map_of(b);
  hidden = array_of(b);
  fields = array_of(b);
  set(b, form, "action", action_of(b, hidden));
  for (i = 0; b->rc == GDEFCORE_OK && i < v->arg_count; i++) {
    if (v->args[i].source == GDEFCORE_VIEW_SOURCE_EXPOSED) {
      named(b, fields, v->args[i].name, strlen(v->args[i].name),
          q->arg_values[i], q->arg_lens[i]);
    } else if (carried(q, i)) {
      named(b, hidden, v->args[i].name, strlen(v->args[i].name),
          q->arg_values[i], q->arg_lens[i]);
    }
  }
  if (carried_sort(q) != NULL) {
    named(b, hidden, "sort", 4, carried_sort(q), strlen(carried_sort(q)));
  }
  set(b, form, "hidden", hidden);
  set(b, form, "fields", fields);
  set(b, nav, "form", form);
  return nav;
}

static void view_value(Draw * b) {
  const GDEFCORE_ViewDef_Resolved * v = b->q->view;
  GLTANG_ValueRef view = map_of(b);
  GLTANG_ValueRef sorts = array_of(b);
  GLTANG_ValueRef args = map_of(b);
  GLTANG_ValueRef rows = array_of(b);
  size_t i;
  set(b, view, "name", name_of(b, v->name));
  set(b, view, "total",
      b->rows->has_total ? count_of(b, b->rows->total) : null_of(b));
  set(b, view, "page", count_of(b, b->q->page));
  set(b, view, "page_size", count_of(b, v->page_size));
  set(b, view, "sort", name_of(b, b->q->sort_name));
  for (i = 0; b->rc == GDEFCORE_OK && i < v->sort_count; i++) {
    GLTANG_ValueRef sort = map_of(b);
    set(b, sort, "name", name_of(b, v->sorts[i].name));
    set(b, sort, "label", name_of(b, v->sorts[i].label));
    push(b, sorts, sort);
  }
  set(b, view, "sorts", sorts);
  /* What a visitor may give; never the principal or a fixed value. */
  for (i = 0; b->rc == GDEFCORE_OK && i < v->arg_count; i++) {
    if (visitors(v, i)) {
      set(b, args, v->args[i].name,
          text_of(b, b->q->arg_values[i], b->q->arg_lens[i]));
    }
  }
  set(b, view, "args", args);
  set(b, view, "columns", columns_value(b));
  set(b, view, "nav", nav_value(b));
  for (i = 0; b->rc == GDEFCORE_OK && i < b->rows->count; i++) {
    if (b->rows->rows[i].node == 0) {
      push(b, rows,
          record_value(b, i, 0,
              b->q->record_node_count > 0 ? b->q->record_nodes[0] : NONE, 1));
    }
  }
  set(b, view, "rows", rows);
  if (b->rc == GDEFCORE_OK) {
    said(b, gltang_value_set_root(b->d, view));
  }
}

/* ---- `cell` and `row` ----------------------------------------------------- */

struct VdBuild {
  Draw b;
};

void gdefcore_viewdraw_build_close(VdBuild * build) {
  const GDEFCORE_Allocator * alloc;
  if (build == NULL) {
    return;
  }
  alloc = gdefcore_ent_catalog_allocator(build->b.catalog);
  gcu_allocator_free(alloc, build->b.shape);
  gcu_allocator_free(alloc, build->b.parent);
  gcu_allocator_free(alloc, build->b.child);
  gcu_allocator_free(alloc, build->b.sibling);
  gcu_allocator_free(alloc, build);
}

GDEFCORE_Result gdefcore_viewdraw_build_open(GDEFCORE_Catalog * catalog,
    const VdQuery * query, const VdRows * rows, VdBuild ** out) {
  VdBuild * build = (VdBuild *)gcu_allocator_calloc(
      gdefcore_ent_catalog_allocator(catalog), 1, sizeof *build);
  *out = NULL;
  if (build == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  build->b.catalog = catalog;
  build->b.q = query;
  build->b.rows = rows;
  build->b.rc = GDEFCORE_OK;
  shape_of(&build->b);
  if (build->b.rc == GDEFCORE_OK) {
    tree_of(&build->b);
  }
  if (build->b.rc != GDEFCORE_OK) {
    const GDEFCORE_Result rc = build->b.rc;
    gdefcore_viewdraw_build_close(build);
    return rc;
  }
  *out = build;
  return GDEFCORE_OK;
}

size_t gdefcore_viewdraw_parent(const VdBuild * build, size_t row) {
  return build->b.parent[row];
}

static size_t base_node(const Draw * b) {
  return b->q->record_node_count > 0 ? b->q->record_nodes[0] : NONE;
}

GDEFCORE_Result gdefcore_viewdraw_row_build(VdBuild * build, size_t row,
    GLTANG_ValueDescription * out) {
  Draw * b = &build->b;
  GLTANG_ValueRef record;
  b->d = out;
  b->rc = GDEFCORE_OK;
  record = record_value(b, row, 0, base_node(b), 1);
  if (b->rc == GDEFCORE_OK) {
    said(b, gltang_value_set_root(out, record));
  }
  return b->rc;
}

GDEFCORE_Result gdefcore_viewdraw_cell_build(VdBuild * build,
    const VdCellAsk * ask, GLTANG_ValueDescription * out) {
  Draw * b = &build->b;
  const VdShown * shown = &b->q->view->fields[ask->field];
  GLTANG_ValueRef map;
  GLTANG_ValueRef values;
  GLTANG_ValueRef column;
  /* The row whose value is the template's own. */
  size_t own = NONE;
  size_t i;
  int locked = ask->locked;
  b->d = out;
  b->rc = GDEFCORE_OK;
  map = map_of(b);
  values = array_of(b);
  column = map_of(b);
  if (!ask->list) {
    own = ask->row;
  } else if (ask->index != SIZE_MAX) {
    own = ask->items[ask->index];
  }
  if (own != NONE) {
    const VdCell * cell = &b->rows->rows[own].cells[ask->field];
    locked |= cell->locked;
    set(b, map, "value",
        cell->locked ? null_of(b) : cell_value(b, cell, shown->leaf.scale));
    set(b, map, "lang",
        cell->locked || cell->value.type == 0
            ? null_of(b)
            : maybe_of(b, cell->language, cell->language_len));
  } else {
    set(b, map, "value", null_of(b));
    set(b, map, "lang", null_of(b));
  }
  set(b, map, "locked", bool_of(b, locked));
  if (ask->list) {
    for (i = 0; b->rc == GDEFCORE_OK && i < ask->nitems; i++) {
      push(b, values, cell_of(b, ask->items[i], ask->field));
    }
  } else {
    push(b, values, cell_of(b, ask->row, ask->field));
  }
  set(b, map, "values", values);
  set(b, map, "total", count_of(b, ask->total));
  set(b, map, "index",
      ask->index == SIZE_MAX ? null_of(b) : count_of(b, ask->index));
  set(b, column, "key", name_of(b, shown->path));
  set(b, column, "label",
      name_of(b, shown->label != NULL && shown->label[0] != '\0'
                     ? shown->label
                     : shown->path));
  set(b, column, "type", name_of(b, type_name(shown->leaf.type)));
  set(b, column, "list", bool_of(b, ask->list));
  set(b, map, "column", column);
  if (b->rc == GDEFCORE_OK) {
    said(b, gltang_value_set_root(out, map));
  }
  return b->rc;
}

/* The sizes are bounds, not counts: 16 is a node's cost in a description's
 * bytes, and 64 covers a key or a canonical text that is not a text. */
static void value_size(const VdCell * cell, uint64_t * nodes,
    uint64_t * bytes) {
  *nodes += 4;
  *bytes += 4 * 16 + 32 + cell->language_len +
            (cell->value.type == GDEFSTOR_FIELD_TEXT ? cell->value.len : 64);
}

static void record_size(const Draw * b, size_t row, size_t at,
    uint64_t * nodes, uint64_t * bytes);

static void keys_size(const Draw * b, size_t row, size_t at,
    uint64_t * nodes, uint64_t * bytes) {
  size_t i;
  for (i = b->shape[at].first; i != NONE; i = b->shape[i].next) {
    const Shape * s = &b->shape[i];
    *bytes += strlen(s->key);
    if (s->kind == kCell) {
      value_size(&b->rows->rows[row].cells[s->field], nodes, bytes);
    } else if (s->kind == kList) {
      size_t item;
      *nodes += 4;
      *bytes += 4 * 16 + 16;
      for (item = b->child[row]; item != NONE; item = b->sibling[item]) {
        if (b->rows->rows[item].node == s->list_node) {
          record_size(b, item, i, nodes, bytes);
        }
      }
    } else {
      record_size(b, row, i, nodes, bytes);
    }
  }
}

static void record_size(const Draw * b, size_t row, size_t at,
    uint64_t * nodes, uint64_t * bytes) {
  const uint64_t made = 4 + b->q->action_count;
  *nodes += made;
  *bytes += made * 16 + 8 + GDEFCORE_PUBLIC_ID_LEN + 64 +
            32 * (uint64_t)b->q->action_count;
  keys_size(b, row, at, nodes, bytes);
}

void gdefcore_viewdraw_row_size(VdBuild * build, size_t row,
    uint64_t * nodes, uint64_t * bytes) {
  *nodes = 0;
  *bytes = 0;
  record_size(&build->b, row, 0, nodes, bytes);
}

void gdefcore_viewdraw_cell_size(VdBuild * build, const VdCellAsk * ask,
    uint64_t * nodes, uint64_t * bytes) {
  const Draw * b = &build->b;
  const VdShown * shown = &b->q->view->fields[ask->field];
  size_t i;
  *nodes = 13;
  *bytes = 13 * 16 + 101 + 2 * strlen(shown->path) +
           (shown->label != NULL ? strlen(shown->label) : 0);
  /* The value appears twice: on the cell and among its values. */
  if (!ask->list) {
    value_size(&b->rows->rows[ask->row].cells[ask->field], nodes, bytes);
    value_size(&b->rows->rows[ask->row].cells[ask->field], nodes, bytes);
    return;
  }
  for (i = 0; i < ask->nitems; i++) {
    value_size(&b->rows->rows[ask->items[i]].cells[ask->field], nodes, bytes);
  }
  if (ask->index != SIZE_MAX) {
    value_size(&b->rows->rows[ask->items[ask->index]].cells[ask->field], nodes,
        bytes);
  }
}

/* The description of @p rows, sealed by whoever is handed it. */
static GDEFCORE_Result describe(GDEFCORE_Catalog * catalog,
    const VdQuery * query, const VdRows * rows,
    GLTANG_ValueDescription ** out) {
  const GDEFCORE_Allocator * alloc = gdefcore_ent_catalog_allocator(catalog);
  GLTANG_ValueLimits limits = {sizeof limits, GLTANG_VALUE_MAX_NODES,
      GLTANG_VALUE_MAX_BYTES, GLTANG_VALUE_MAX_DEPTH};
  Draw b;
  *out = NULL;
  memset(&b, 0, sizeof b);
  b.catalog = catalog;
  b.q = query;
  b.rows = rows;
  b.rc = GDEFCORE_OK;
  said(&b, gltang_value_description_create(&limits, &b.d));
  if (b.rc == GDEFCORE_OK) {
    shape_of(&b);
  }
  if (b.rc == GDEFCORE_OK) {
    tree_of(&b);
  }
  if (b.rc == GDEFCORE_OK) {
    view_value(&b);
  }
  gcu_allocator_free(alloc, b.shape);
  gcu_allocator_free(alloc, b.parent);
  gcu_allocator_free(alloc, b.child);
  gcu_allocator_free(alloc, b.sibling);
  if (b.rc != GDEFCORE_OK) {
    gltang_value_description_release(b.d);
    return b.rc;
  }
  *out = b.d;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_viewdraw(GDEFCORE_Catalog * catalog,
    const VdQuery * query, const VdRows * rows, uint64_t fuel,
    char ** out_html, size_t * out_len, int * out_truncated) {
  GLTANG_ValueDescription * value = NULL;
  const char * name;
  char * html = NULL;
  size_t len = 0;
  int truncated = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || query == NULL || query->view == NULL ||
      query->request == NULL || rows == NULL || out_html == NULL ||
      out_len == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = describe(catalog, query, rows, &value);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (fuel == 0) {
    const uint64_t copy =
        VIEWDRAW_FUEL_PER_NODE * gltang_value_description_nodes(value) +
        VIEWDRAW_FUEL_PER_BYTE * gltang_value_description_bytes(value);
    const uint64_t own =
        query->fuel != 0 ? query->fuel : VIEWDRAW_FUEL_BASE;
    fuel = own > UINT64_MAX - copy ? UINT64_MAX : own + copy;
  }
  name = query->view->template_name;
  rc = gdefcore_render_described(catalog, query->request, name, strlen(name),
      "core.viewresult", "view", value, fuel, &html, &len, &truncated);
  gltang_value_description_release(value);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (truncated) {
    gdefcore_request_mark_uncacheable(query->request);
  }
  if (out_truncated != NULL) {
    *out_truncated = truncated;
  }
  *out_html = html;
  *out_len = len;
  return GDEFCORE_OK;
}

/* ---- the render key ------------------------------------------------------ */

/* The hash of the view's part of the key. Every text goes in after its
 * length, so that no two lists of parts make the same bytes. */
typedef struct Hash {
  GSEC_Sha256 sha;
  int failed;
} Hash;

static void put_bytes(Hash * h, const void * p, size_t n) {
  if (!h->failed && n > 0) {
    h->failed = gsec_sha256_update(&h->sha, p, n) != GSEC_OK;
  }
}

static void put_number(Hash * h, uint64_t value) {
  char buf[24];
  int n = snprintf(buf, sizeof buf, "%llu;", (unsigned long long)value);
  put_bytes(h, buf, n > 0 ? (size_t)n : 0);
}

static void put_text(Hash * h, const char * s, size_t n) {
  put_number(h, n);
  put_bytes(h, s, n);
}

static void put_name(Hash * h, const char * s) {
  put_text(h, s, s == NULL ? 0 : strlen(s));
}

GDEFCORE_Result gdefcore_viewdraw_key(GDEFCORE_Catalog * catalog,
    const VdQuery * query, char ** out_key, size_t * out_len) {
  static const char hexd[] = "0123456789abcdef";
  static const char kLine[] = "\nview:";
  Hash h;
  uint8_t digest[GSEC_SHA256_DIGEST_LEN];
  char * base = NULL;
  char * explain = NULL;
  char * joined;
  char * key = NULL;
  size_t base_len = 0;
  size_t explain_len = 0;
  size_t len;
  size_t i;
  GDEFCORE_Result rc;
  if (catalog == NULL || query == NULL || query->view == NULL ||
      query->request == NULL || out_key == NULL || out_len == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  if (gdefcore_request_dependencies_overflowed(query->request)) {
    gdefcore_request_mark_uncacheable(query->request);
  }
  memset(&h, 0, sizeof h);
  if (gsec_sha256_init(&h.sha) != GSEC_OK) {
    return GDEFCORE_ERR_INTERNAL;
  }
  put_number(&h, query->epoch);
  put_name(&h, query->rewrite_mark);
  /* Here as well as in the request's dependencies, which drop what is past
   * the most they keep. */
  put_number(&h, query->type_count);
  for (i = 0; i < query->type_count; i++) {
    put_name(&h, query->type_names[i]);
    put_number(&h, query->type_writes[i]);
  }
  rc = gdefcore_viewdef_explain_of(query->view, &explain, &explain_len);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  put_text(&h, explain, explain_len);
  gcu_allocator_free(query->view->alloc, explain);
  put_name(&h, query->view->template_name);
  put_number(&h, query->language_count);
  for (i = 0; i < query->language_count; i++) {
    put_text(&h, query->languages[i].tag, query->languages[i].len);
  }
  put_number(&h, query->view->arg_count);
  for (i = 0; i < query->view->arg_count; i++) {
    put_number(&h, query->arg_values[i] != NULL);
    put_text(&h, query->arg_values[i], query->arg_lens[i]);
  }
  put_name(&h, query->sort_name);
  put_number(&h, query->page);
  put_text(&h, query->base_path, query->base_path_len);
  /* A page with links says which values were given: one given and the same one
   * by default are drawn with different links. */
  if (query->base_path_len != 0) {
    put_number(&h, query->given);
  }
  put_number(&h, query->cap);
  put_number(&h, query->default_cap);
  put_number(&h, query->row_budget);
  /* A page drawn with the keys shows what one drawn without them does not. */
  put_number(&h, query->opens != 0);
  put_number(&h, query->action_count);
  for (i = 0; i < query->action_count; i++) {
    put_name(&h, query->actions[i]);
  }
  if (query->uses_now) {
    put_number(&h, (uint64_t)query->now);
  }
  if (h.failed || gsec_sha256_final(&h.sha, digest) != GSEC_OK) {
    return GDEFCORE_ERR_INTERNAL;
  }
  rc = gdefcore_access_render_key(catalog, query->request, NULL, 0, NULL, 0,
      &base, &base_len);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  len = base_len + sizeof kLine - 1 + 2 * sizeof digest;
  joined = (char *)gcu_allocator_malloc(gdefcore_ent_catalog_allocator(catalog), len);
  if (joined == NULL) {
    rc = GDEFCORE_ERR_OOM;
  } else {
    char * at = joined;
    memcpy(at, base, base_len);
    at += base_len;
    memcpy(at, kLine, sizeof kLine - 1);
    at += sizeof kLine - 1;
    for (i = 0; i < sizeof digest; i++) {
      *at++ = hexd[digest[i] >> 4];
      *at++ = hexd[digest[i] & 0x0fu];
    }
    rc = gdefcore_text_dup(catalog, joined, len, &key);
  }
  gcu_allocator_free(gdefcore_ent_catalog_allocator(catalog), joined);
  gdefcore_text_free(catalog, base);
  if (rc == GDEFCORE_OK) {
    *out_key = key;
    *out_len = len;
  }
  return rc;
}

/* ---- the sample ---------------------------------------------------------- */

static void sample_text(VdCell * cell, const char * text,
    const char * language) {
  cell->value.type = GDEFSTOR_FIELD_TEXT;
  cell->value.bytes = (const uint8_t *)text;
  cell->value.len = strlen(text);
  cell->language = language;
  cell->language_len = language == NULL ? 0 : strlen(language);
}

GDEFCORE_Result gdefcore_viewdraw_sample(GDEFCORE_Catalog * catalog,
    GLTANG_ValueDescription ** out) {
  /* A result made by hand, so that a sample cannot differ in shape from a
   * run's, with what a template may branch on: two rows of three; a boolean,
   * a number and empty values; a record reached by a step, there and not
   * there; a list cut short and a list refused; a value in another language;
   * a locked cell, two sorts and an argument. */
  static const VdPathStep title[] = {{"title", 0, 0, SIZE_MAX}};
  static const VdPathStep tags[] = {{"tags", 1, 1, 1}, {"label", 0, 0, SIZE_MAX}};
  static const VdPathStep summary[] = {{"summary", 0, 0, SIZE_MAX}};
  static const VdPathStep featured[] = {{"featured", 0, 0, SIZE_MAX}};
  static const VdPathStep rating[] = {{"rating", 0, 0, SIZE_MAX}};
  static const VdPathStep author[] = {
      {"author", 0, 0, 2}, {"username", 0, 0, SIZE_MAX}};
  static const VdPath paths[] = {{title, 1}, {tags, 2}, {summary, 1},
      {featured, 1}, {rating, 1}, {author, 2}};
  static const char * const names[] = {
      "title", "tags.label", "summary", "featured", "rating",
      "author.username"};
  static const char * const labels[] = {
      "Title", "Tags", "Summary", "Featured", "Rating", "Author"};
  static const int types[] = {GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_TEXT,
      GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_BOOLEAN, GDEFSTOR_FIELD_INTEGER,
      GDEFSTOR_FIELD_TEXT};
  enum { kFields = 6, kRows = 4, kLocked = 1 };
  static const char * const actions[] = {"update"};
  static const size_t record_nodes[] = {0, 1, 2};
  static const size_t refused[] = {1};
  static const char * arg_values[] = {"sample", "word"};
  static size_t arg_lens[] = {6, 4};
  static const char base_path[] = "/v/sample";
  VdShown fields[kFields];
  VdSort sorts[2];
  VdArg args[2];
  GDEFCORE_ViewDef_Resolved view;
  VdQuery query;
  VdRows rows;
  VdRow row[kRows];
  VdCell cells[kRows][kFields];
  VdRowRecord first[] = {{0, "sample-row", "sample.type", 0},
      {2, "sample-author", "sample.person", 0}};
  VdRowRecord tag[] = {{1, "sample-tag", "sample.tag", 0}};
  VdRowRecord other[] = {{1, "sample-tag-2", "sample.tag", 0}};
  VdRowRecord last[] = {
      {0, "sample-row-2", "sample.type", 0}, {2, NULL, NULL, 0}};
  size_t i;
  if (catalog == NULL || out == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  memset(fields, 0, sizeof fields);
  for (i = 0; i < kFields; i++) {
    fields[i].path = names[i];
    fields[i].label = labels[i];
    fields[i].leaf.type = types[i];
  }
  memset(sorts, 0, sizeof sorts);
  sorts[0].name = "title";
  sorts[0].label = "By title";
  sorts[1].name = "newest";
  sorts[1].label = "Newest first";
  memset(args, 0, sizeof args);
  args[0].name = "q";
  args[0].source = GDEFCORE_VIEW_SOURCE_URL;
  args[1].name = "word";
  args[1].source = GDEFCORE_VIEW_SOURCE_EXPOSED;
  memset(&view, 0, sizeof view);
  view.name = "sample";
  view.fields = fields;
  view.field_count = kFields;
  view.sorts = sorts;
  view.sort_count = 2;
  view.args = args;
  view.arg_count = 2;
  view.page_size = 2;
  memset(cells, 0, sizeof cells);
  sample_text(&cells[0][0], "Sample title", NULL);
  cells[0][2].locked = kLocked;
  cells[0][3].value.type = GDEFSTOR_FIELD_BOOLEAN;
  cells[0][3].value.integer = 1;
  cells[0][4].value.type = GDEFSTOR_FIELD_INTEGER;
  cells[0][4].value.integer = 5;
  sample_text(&cells[0][5], "Sample author", NULL);
  sample_text(&cells[1][1], "Sample tag", NULL);
  sample_text(&cells[2][1], "Another tag", NULL);
  sample_text(&cells[3][0], "Titre exemple", "fr");
  memset(row, 0, sizeof row);
  for (i = 0; i < kRows; i++) {
    row[i].cells = cells[i];
    row[i].position = i + 1 == kRows ? 2 : 1;
  }
  row[0].has_actions = 1;
  row[0].actions = 1;
  row[0].records = first;
  row[0].record_count = 2;
  for (i = 1; i <= 2; i++) {
    row[i].node = 1;
    row[i].pair_count = 1;
    row[i].list_node[0] = 1;
    row[i].item[0] = i;
    row[i].list_total = 3;
    row[i].record_count = 1;
  }
  row[1].records = tag;
  row[2].records = other;
  row[3].has_actions = 1;
  row[3].locked = refused;
  row[3].locked_count = 1;
  row[3].records = last;
  row[3].record_count = 2;
  memset(&rows, 0, sizeof rows);
  rows.rows = row;
  rows.count = kRows;
  rows.cell_count = kFields;
  rows.total = 3;
  rows.has_total = 1;
  memset(&query, 0, sizeof query);
  query.view = &view;
  query.paths = (VdPath *)(uintptr_t)paths;
  query.record_nodes = (size_t *)(uintptr_t)record_nodes;
  query.record_node_count = 3;
  query.actions = actions;
  query.action_count = 1;
  query.page = 1;
  query.sort_name = "title";
  query.arg_values = arg_values;
  query.arg_lens = arg_lens;
  query.given = 3;
  query.base_path = base_path;
  query.base_path_len = sizeof base_path - 1;
  return describe(catalog, &query, &rows, out);
}
