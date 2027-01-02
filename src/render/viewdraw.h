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
 * @file viewdraw.h
 *
 * A view's checked result, drawn: the rows are turned into the nested Tang
 * value `view` and the definition's template, of kind `core.viewresult`,
 * is run over it.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_RENDER_VIEWDRAW_H
#define GHOTI_IO_GDEFCORE_SRC_RENDER_VIEWDRAW_H

#include <ghoti.io/defiant-core/macros.h>

#include <ghoti.io/lang-tang/description.h>

#include "../view/viewdef_query.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Draw @p rows, what gdefcore_viewdef_fetched() made of a run of @p query
 * (a prepared one), with the template the definition names.
 *
 * @p fuel is the template's budget; 0 computes it from the size of the value,
 * which each `use view` copies at the template's expense. A template its
 * budget stops has drawn part of the page: that is success, with
 * @p out_truncated (may be NULL) set and the request marked uncacheable.
 *
 * ::GDEFCORE_ERR_INVALID for a template that is not there, has no kind or is
 * of another kind, and for text that is not UTF-8; ::GDEFCORE_ERR_LIMIT when
 * the value is more than a description holds; ::GDEFCORE_ERR_INTERNAL for a
 * value still sealed, or a result that does not have the query's shape.
 * Nothing is written on failure. Free @p out_html with gdefcore_text_free().
 */
GDEFCORE_Result gdefcore_viewdraw(GDEFCORE_Catalog * catalog,
    const VdQuery * query, const VdRows * rows, uint64_t fuel,
    char ** out_html, size_t * out_len, int * out_truncated);

/**
 * The render key of a view drawn from @p query. The order is
 * gdefcore_viewdef_prepare(), the query, gdefcore_viewdef_fetched(),
 * gdefcore_viewdraw(), this key, then gdefcore_fragment_put(): the draw can
 * find that the request depends on who asks (a function or variable a module
 * contributes), which only a key taken after it names, and the put refuses
 * the other. A key taken after gdefcore_viewdef_fetched() may be used to look
 * a drawn fragment up before drawing.
 *
 * The key is gdefcore_access_render_key() and a hash of what the run read
 * before its query (the config epoch, the rewrite mark, each type's write
 * count),
 * of the definition and its template's name, of the query's languages, and of
 * what the run was asked. A request that recorded more dependencies than it
 * keeps is marked uncacheable, since two states could then share a key. Free
 * @p out_key with gdefcore_text_free().
 */
GDEFCORE_Result gdefcore_viewdraw_key(GDEFCORE_Catalog * catalog,
    const VdQuery * query, char ** out_key, size_t * out_len);

/* ---- a value template's `cell` and `row` (viewvalue.c) -------------------- */

/* The shape and the row tree of a fetched result, which the two are built
 * from. */
typedef struct VdBuild VdBuild;

/** Open the builders over @p rows, which must outlive them, as @p query
 * must. */
GDEFCORE_Result gdefcore_viewdraw_build_open(GDEFCORE_Catalog * catalog,
    const VdQuery * query, const VdRows * rows, VdBuild ** out);

void gdefcore_viewdraw_build_close(VdBuild * build);

/** The row that row @p row is directly under, for an item row. */
size_t gdefcore_viewdraw_parent(const VdBuild * build, size_t row);

/** One value being written. */
typedef struct VdCellAsk {
  size_t field;         /* the shown field */
  size_t row;           /* its base row */
  const size_t * items; /* the rows that hold its values, in order */
  size_t nitems;
  /* The item the template is called for; SIZE_MAX: the whole cell. */
  size_t index;
  int list;        /* the column goes through a list */
  int locked;      /* a list on the column's path was refused */
  uint64_t total;  /* the items before any cap */
} VdCellAsk;

/** Make `row`, the record `view.rows[i]` is for base row @p row, the root of
 * @p out. */
GDEFCORE_Result gdefcore_viewdraw_row_build(VdBuild * build, size_t row,
    GLTANG_ValueDescription * out);

/** Make `cell` for @p ask the root of @p out. */
GDEFCORE_Result gdefcore_viewdraw_cell_build(VdBuild * build,
    const VdCellAsk * ask, GLTANG_ValueDescription * out);

/** At least the nodes and bytes `row` and `cell` hold, for the budgets. */
void gdefcore_viewdraw_row_size(VdBuild * build, size_t row,
    uint64_t * nodes, uint64_t * bytes);
void gdefcore_viewdraw_cell_size(VdBuild * build, const VdCellAsk * ask,
    uint64_t * nodes, uint64_t * bytes);

/** A made-up value of the same shape, for a preview of a template: two rows
 * of three, with the empty, cut, refused, absent, locked and translated
 * things a template may branch on. Release it with
 * gltang_value_description_release(). */
GDEFCORE_Result gdefcore_viewdraw_sample(GDEFCORE_Catalog * catalog,
    GLTANG_ValueDescription ** out);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_SRC_RENDER_VIEWDRAW_H */
