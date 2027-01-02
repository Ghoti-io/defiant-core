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
 * @file viewvalue.h
 *
 * The value templates of a CSV or JSON view, run: a column that names a stored
 * template of kind `core.viewvalue` has it called once for each of its output
 * cells (with `value_each`, once for each item of its list), and what the call
 * prints is the cell's text, plain: the file's writer quotes it.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_RENDER_VIEWVALUE_H
#define GHOTI_IO_GDEFCORE_SRC_RENDER_VIEWVALUE_H

#include <ghoti.io/defiant-core/macros.h>

#include "../view/viewdef_query.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The most one result holds, and the templated text of one file. */
#define VD_VALUE_RESULT_MAX ((size_t)1 << 20)
#define VD_VALUE_FILE_MAX ((size_t)64 << 20)

/* A call's budget: this, and 64 for each node and 1 for each byte of the
 * largest row and cell of its column. */
#define VD_VALUE_CALL_FUEL 1000000ull
/* The run's: this, and for each call this much and 64 a node and 1 a byte of
 * what it is given, and never more than the ceiling. */
#define VD_VALUE_RUN_FUEL 10000000ull
#define VD_VALUE_RUN_FUEL_PER_CALL 20000ull
#define VD_VALUE_RUN_FUEL_CEILING 1000000000ull
/* The memory of one column's context. */
#define VD_VALUE_MEMORY ((uint64_t)256 << 20)
/* The errors an execution keeps: one fails the run. */
#define VD_VALUE_ERRORS 16

/* Why a run gave no values. */
enum {
  VD_VALUE_OK = 0,
  VD_VALUE_MISSING,   /* the template is not there or is of another kind */
  VD_VALUE_FAILED,    /* the template failed, or what it reads could not be
                       * made */
  VD_VALUE_TOO_LARGE  /* a budget or a size limit */
};

typedef struct VdValueFailure {
  int why;
  size_t field; /* the shown field, where why is not VD_VALUE_OK */
  size_t calls; /* the template calls the run made */
  uint64_t fuel; /* the fuel the run used */
  uint64_t memory; /* the most one column's context held */
} VdValueFailure;

/* What the templates of a run wrote. */
typedef struct VdValues VdValues;

/* The resolved node of the innermost list shown path @p path goes through,
 * whose item rows hold its values; 0 for none. */
static inline size_t gdefcore_viewvalue_list_of(const VdPath * path) {
  size_t list = 0;
  size_t i;
  for (i = 0; i < path->count; i++) {
    if (path->steps[i].list) {
      list = path->steps[i].list_node;
    }
  }
  return list;
}

/**
 * Run the value template of every column of @p query that names one, over
 * @p rows, what gdefcore_viewdef_fetched() made and gdefcore_viewdef_open()
 * opened. Every template is found, checked and compiled before the first is
 * called. @p fuel is one call's budget; 0 computes it from what the column is
 * given.
 *
 * ::GDEFCORE_ERR_INVALID with ::VD_VALUE_MISSING, ::GDEFCORE_ERR_FORMAT with
 * ::VD_VALUE_FAILED, ::GDEFCORE_ERR_LIMIT with ::VD_VALUE_TOO_LARGE; any other
 * failure leaves why ::VD_VALUE_OK. Nothing is given on failure: @p out is
 * NULL. Free @p out with gdefcore_viewvalue_free(), which overwrites it.
 */
GDEFCORE_Result gdefcore_viewvalue_run(GDEFCORE_Catalog * catalog,
    const VdQuery * query, const VdRows * rows, uint64_t fuel, VdValues ** out,
    VdValueFailure * failure);

/* How many results column @p field has: one for each base row, or with
 * `value_each` one for each item; 0 for a column with no template. */
size_t gdefcore_viewvalue_count(const VdValues * values, size_t field);

/* Result @p at of column @p field, in the file's order; 0 when there is
 * none. */
int gdefcore_viewvalue_text(const VdValues * values, size_t field, size_t at,
    const char ** out, size_t * out_len);

void gdefcore_viewvalue_free(VdValues * values);

/**
 * A `core.viewvalue` body that is not stored, run over made-up columns: a
 * text, an integer, a boolean, a date, an empty value, a list taken whole and
 * item by item, and a locked cell. A heading line, then one labelled line
 * each, which says when a column of that shape would fail an export. Plain
 * text, not safe as HTML. Free @p out with gdefcore_text_free().
 */
GDEFCORE_Result gdefcore_viewvalue_sample(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * body, size_t body_len,
    uint64_t fuel, char ** out, size_t * out_len);

/* For tests: on this thread, the run's fuel ceiling (0: the default), the
 * errors an execution keeps (SIZE_MAX: the default) and the memory of one
 * column's context (0: the default). */
void gdefcore_viewvalue_test_limits(uint64_t ceiling, size_t errors,
    uint64_t memory);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_SRC_RENDER_VIEWVALUE_H */
