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
 * The CSV and JSON writers (viewexport.h). One line or object for each base
 * row; a column is a shown path, and one that goes through lists gathers the
 * values of the item rows under the base row, which are in item order. A
 * column that names a value template holds what the template printed
 * (../render/viewvalue.h), every one run before the first byte is written, and
 * goes through the same two writers.
 *
 * What is written can be a person's plaintext, so every buffer here is
 * overwritten as it is released.
 */

#include <ghoti.io/defiant-core/viewdef.h>

#include <ghoti.io/cutil/allocator.h>
#include <ghoti.io/security/secret.h>

#include <stdio.h>
#include <string.h>

#include "../entity/entity_internal.h"
#include "../render/viewvalue.h"
#include "viewexport.h"

typedef struct Text {
  char * p;
  size_t n;
  size_t cap;
} Text;

typedef struct Writer {
  const GDEFCORE_Allocator * alloc; /* the catalog's */
  GCU_Allocator wiping;
  Text out;
  Text cell; /* a CSV cell before it is guarded and quoted */
  /* What the value templates printed, and each column's next result. */
  const VdValues * values;
  size_t next[GDEFCORE_VIEWDEF_MAX_FIELDS];
  GDEFCORE_Result rc;
} Writer;

static void add(Writer * w, Text * t, const char * s, size_t n) {
  if (w->rc != GDEFCORE_OK || n == 0) {
    return;
  }
  if (n > t->cap - t->n) {
    size_t cap = t->cap == 0 ? 256 : t->cap;
    char * next;
    while (n > cap - t->n) {
      if (cap > SIZE_MAX / 2) {
        w->rc = GDEFCORE_ERR_OOM;
        return;
      }
      cap *= 2;
    }
    next = (char *)gcu_allocator_realloc(&w->wiping, t->p, cap);
    if (next == NULL) {
      w->rc = GDEFCORE_ERR_OOM;
      return;
    }
    t->p = next;
    t->cap = cap;
  }
  memcpy(t->p + t->n, s, n);
  t->n += n;
}

static void put(Writer * w, Text * t, const char * s) {
  add(w, t, s, strlen(s));
}

/* ---- csv ----------------------------------------------------------------- */

/* U+FEFF, which a spreadsheet drops from the start of a file. */
static int byte_order_mark(const char * s, size_t n) {
  return n >= 3 && memcmp(s, "\xef\xbb\xbf", 3) == 0;
}

/* Whether @p s starts with a sign a formula begins with, plain or
 * full-width. */
static int formula_sign(const char * s, size_t n) {
  if (n == 0) {
    return 0;
  }
  if (s[0] == '=' || s[0] == '+' || s[0] == '-' || s[0] == '@') {
    return 1;
  }
  return n >= 3 && (memcmp(s, "\xef\xbc\x9d", 3) == 0 || /* U+FF1D */
                       memcmp(s, "\xef\xbc\x8b", 3) == 0 || /* U+FF0B */
                       memcmp(s, "\xef\xbc\x8d", 3) == 0 || /* U+FF0D */
                       memcmp(s, "\xef\xbc\xa0", 3) == 0);  /* U+FF20 */
}

/* Whether a field holding @p s must be guarded at its start. */
static int guarded_start(const char * s, size_t n) {
  if (n == 0) {
    return 0;
  }
  return formula_sign(s, n) || byte_order_mark(s, n) || s[0] == '\t' ||
         s[0] == '\r' || s[0] == '\n' || s[0] == '\0';
}

/* Whether what follows a break inside a field would be a formula: a
 * spreadsheet that splits at @p s[-1] starts a cell there, and may take
 * quotes off it first. */
static int guarded_after_break(const char * s, size_t n) {
  size_t i = 0;
  for (;;) {
    if (i < n && (s[i] == '"' || s[i] == '\0')) {
      i += 1;
    } else if (byte_order_mark(s + i, n - i)) {
      i += 3;
    } else {
      break;
    }
  }
  return formula_sign(s + i, n - i);
}

/* A character that a field is quoted for, and at which a spreadsheet with
 * another separator than `,` may start a cell. */
static int breaks(char c) {
  return c == ';' || c == '\t' || c == '\r' || c == '\n';
}

/* @p alone: the row's only field, which is quoted when empty: a line with
 * nothing on it is read as no row. */
static void csv_field(Writer * w, const char * s, size_t n, int alone) {
  const int formula = guarded_start(s, n);
  int quote = formula || (alone && n == 0);
  size_t i;
  for (i = 0; i < n && !quote; i++) {
    quote = s[i] == ',' || s[i] == '"' || breaks(s[i]);
  }
  if (quote) {
    put(w, &w->out, "\"");
  }
  if (formula) {
    put(w, &w->out, "'");
  }
  for (i = 0; i < n; i++) {
    if (s[i] == '"') {
      put(w, &w->out, "\"");
    }
    add(w, &w->out, s + i, 1);
    if (breaks(s[i]) && guarded_after_break(s + i + 1, n - i - 1)) {
      put(w, &w->out, "'");
    }
  }
  if (quote) {
    put(w, &w->out, "\"");
  }
}

/* ---- json ---------------------------------------------------------------- */

static void json_string(Writer * w, const char * s, size_t n) {
  size_t i;
  put(w, &w->out, "\"");
  for (i = 0; i < n; i++) {
    const unsigned char c = (unsigned char)s[i];
    if (c == '"' || c == '\\') {
      put(w, &w->out, "\\");
      add(w, &w->out, s + i, 1);
    } else if (c < 0x20 || c == 0x7f || c == '<' || c == '>' || c == '&') {
      char u[8];
      (void)snprintf(u, sizeof u, "\\u%04x", c);
      put(w, &w->out, u);
    } else {
      add(w, &w->out, s + i, 1);
    }
  }
  put(w, &w->out, "\"");
}

/* ---- the values ---------------------------------------------------------- */

/* The canonical text of @p cell: empty and refused are the empty text. The
 * caller wipes and frees @p out. */
static void cell_text(Writer * w, const VdCell * cell, int scale,
    GDEFCORE_Text * out) {
  out->p = NULL;
  out->n = 0;
  if (w->rc != GDEFCORE_OK || cell->locked || cell->value.type == 0) {
    return;
  }
  if (cell->value.subject != NULL) {
    w->rc = GDEFCORE_ERR_INTERNAL; /* still sealed: never written */
    return;
  }
  w->rc = gdefcore_ent_value_text(w->alloc, &cell->value, scale, out);
}

static void text_done(Writer * w, GDEFCORE_Text * text) {
  if (text->p != NULL) {
    gsec_wipe(text->p, text->n);
    gcu_allocator_free(w->alloc, text->p);
  }
}

/* ---- what a value template printed ---------------------------------------- */

static int templated(const VdShown * shown) {
  return shown->value_template != NULL && shown->value_template[0] != '\0';
}

/* The next result of column @p field; they are in the file's order. */
static int printed(Writer * w, size_t field, const char ** out, size_t * n) {
  if (w->rc != GDEFCORE_OK ||
      !gdefcore_viewvalue_text(w->values, field, w->next[field], out, n)) {
    w->rc = w->rc != GDEFCORE_OK ? w->rc : GDEFCORE_ERR_INTERNAL;
    return 0;
  }
  w->next[field] += 1;
  return 1;
}

/* Column @p field of the base row @p first as its template wrote it: one
 * result for the cell, or with `value_each` one for each item, in the shape
 * the column has without a template. */
static void templated_column(Writer * w, const VdQuery * q,
    const VdRows * rows, size_t first, size_t end, size_t field, int json) {
  const size_t list = gdefcore_viewvalue_list_of(&q->paths[field]);
  const int alone = q->view->field_count == 1;
  const char * p = "";
  size_t n = 0;
  size_t shown = 0;
  size_t r;
  if (list == 0 || !q->view->fields[field].value_each) {
    if (!printed(w, field, &p, &n)) {
      return;
    }
    if (json) {
      json_string(w, p, n);
    } else {
      csv_field(w, p, n, alone);
    }
    return;
  }
  w->cell.n = 0;
  if (json) {
    put(w, &w->out, "[");
  }
  for (r = first + 1; r < end; r++) {
    if (rows->rows[r].node != list || !printed(w, field, &p, &n)) {
      continue;
    }
    if (json) {
      put(w, &w->out, shown > 0 ? "," : "");
      json_string(w, p, n);
    } else {
      put(w, &w->cell, shown > 0 ? ", " : "");
      add(w, &w->cell, p, n);
    }
    shown += 1;
  }
  if (json) {
    put(w, &w->out, "]");
  } else {
    csv_field(w, w->cell.p, w->cell.n, alone);
  }
}

/* Column @p field of the base row @p first, whose item rows end before
 * @p end. */
static void column(Writer * w, const VdQuery * q, const VdRows * rows,
    size_t first, size_t end, size_t field, int json) {
  const int scale = q->view->fields[field].leaf.scale;
  const size_t list = gdefcore_viewvalue_list_of(&q->paths[field]);
  GDEFCORE_Text text;
  size_t shown = 0;
  size_t r;
  if (w->values != NULL && templated(&q->view->fields[field])) {
    templated_column(w, q, rows, first, end, field, json);
    return;
  }
  if (list == 0) {
    cell_text(w, &rows->rows[first].cells[field], scale, &text);
    if (json) {
      json_string(w, text.p, text.n);
    } else {
      csv_field(w, text.p, text.n, q->view->field_count == 1);
    }
    text_done(w, &text);
    return;
  }
  w->cell.n = 0;
  if (json) {
    put(w, &w->out, "[");
  }
  for (r = first + 1; r < end; r++) {
    if (rows->rows[r].node != list) {
      continue;
    }
    cell_text(w, &rows->rows[r].cells[field], scale, &text);
    if (json) {
      put(w, &w->out, shown > 0 ? "," : "");
      json_string(w, text.p, text.n);
    } else {
      put(w, &w->cell, shown > 0 ? ", " : "");
      add(w, &w->cell, text.p, text.n);
    }
    text_done(w, &text);
    shown += 1;
  }
  if (json) {
    put(w, &w->out, "]");
  } else {
    /* The whole cell is what a spreadsheet reads. */
    csv_field(w, w->cell.p, w->cell.n, q->view->field_count == 1);
  }
}

/* What column @p field is headed: its label, or its path. */
static const char * heading(const VdQuery * q, size_t field) {
  const VdShown * shown = &q->view->fields[field];
  return shown->label != NULL && shown->label[0] != '\0' ? shown->label
                                                         : shown->path;
}

GDEFCORE_Result gdefcore_viewexport(GDEFCORE_Catalog * catalog,
    const VdQuery * query, const VdRows * rows, char ** out,
    size_t * out_len, VdValueFailure * failure) {
  Writer w;
  VdValues * values = NULL;
  GDEFCORE_Result rc;
  size_t fields;
  size_t written = 0;
  size_t first;
  size_t end;
  size_t f;
  int json;
  if (catalog == NULL || query == NULL || query->view == NULL ||
      query->view->field_count > GDEFCORE_VIEWDEF_MAX_FIELDS ||
      rows == NULL || out == NULL || out_len == NULL || failure == NULL ||
      (query->view->format != GDEFCORE_VIEWDEF_CSV &&
          query->view->format != GDEFCORE_VIEWDEF_JSON)) {
    return GDEFCORE_ERR_INVALID;
  }
  /* Every templated value is made before the first byte is written. */
  rc = gdefcore_viewvalue_run(catalog, query, rows, query->fuel, &values,
      failure);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  memset(&w, 0, sizeof w);
  w.alloc = catalog->alloc;
  w.wiping = gcu_allocator_wiping_over(catalog->alloc);
  w.rc = GDEFCORE_OK;
  w.values = values;
  fields = query->view->field_count;
  json = query->view->format == GDEFCORE_VIEWDEF_JSON;
  if (json) {
    put(&w, &w.out, "[");
  } else {
    for (f = 0; f < fields; f++) {
      const char * name = heading(query, f);
      put(&w, &w.out, f > 0 ? "," : "");
      csv_field(&w, name, strlen(name), fields == 1);
    }
    put(&w, &w.out, "\r\n");
  }
  for (first = 0; w.rc == GDEFCORE_OK && first < rows->count; first = end) {
    for (end = first + 1; end < rows->count && rows->rows[end].node != 0;
        end++) {
    }
    if (json) {
      put(&w, &w.out, written > 0 ? ",{" : "{");
    }
    for (f = 0; w.rc == GDEFCORE_OK && f < fields; f++) {
      put(&w, &w.out, f > 0 ? "," : "");
      if (json) {
        const char * name = heading(query, f);
        json_string(&w, name, strlen(name));
        put(&w, &w.out, ":");
      }
      column(&w, query, rows, first, end, f, json);
    }
    put(&w, &w.out, json ? "}" : "\r\n");
    written += 1;
  }
  if (json) {
    put(&w, &w.out, "]");
  }
  if (w.rc == GDEFCORE_OK) {
    w.rc = gdefcore_text_dup(catalog, w.out.p == NULL ? "" : w.out.p, w.out.n,
        out);
    if (w.rc == GDEFCORE_OK) {
      *out_len = w.out.n;
    }
  }
  gcu_allocator_free(&w.wiping, w.out.p);
  gcu_allocator_free(&w.wiping, w.cell.p);
  gdefcore_viewvalue_free(values);
  return w.rc;
}
