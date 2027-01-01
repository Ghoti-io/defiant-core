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
 * @file viewdef_query.h
 *
 * A resolved view definition lowered, for one request, to the one nested
 * query of the storage port (defiant-storage nested_query.h) that reads what
 * the view shows, and the step that follows the fetch.
 *
 * gdefcore_viewdef_prepare() is what a run uses: the reader's access rules
 * are in the query. gdefcore_viewdef_lower() compiles a definition alone,
 * with no access rule, for the size check of a view and for tests of the
 * lowering.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_VIEW_VIEWDEF_QUERY_H
#define GHOTI_IO_GDEFCORE_SRC_VIEW_VIEWDEF_QUERY_H

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/plan.h>
#include <ghoti.io/defiant-core/request.h>
#include <ghoti.io/defiant-core/subject.h>
#include <ghoti.io/defiant-storage/nested_query.h>

#include "../access/access_view.h"
#include "../entity/entity_view.h"
#include "viewdef_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Entity actions one run may ask about. */
#define VD_MAX_ACTIONS 8

/* What one run is asked. */
typedef struct VdRequest {
  const VdValue * values; /* the url and exposed arguments given */
  size_t value_count;
  /* gdefcore_viewdef_lower() only: a prepared run takes the principal and the
   * time from @ref request. */
  const char * principal; /* NULL: anonymous */
  size_t principal_len;
  int64_t now; /* seconds */
  /* For conditions on personal values; NULL refuses them. */
  GDEFCORE_Subjects * subjects;
  const char * sort; /* a sort's name; NULL or empty: the first offered */
  size_t sort_len;
  uint64_t page; /* from 1; 0 is 1 */
  /* Every list's cap, in place of the definition's; 0 leaves those. */
  uint64_t cap;
  /* A list's cap where neither @ref cap nor the definition gives one; 0:
   * 100. */
  uint64_t default_cap;
  uint64_t row_budget; /* 0 is none */
  /* A page is wanted whatever the definition's format. */
  int as_page;
  /* A value that does not read as its argument's type gives a query of no
   * rows that says which (VdQuery::bad_arg), not a refusal. */
  int keep_bad;
  /* Set by gdefcore_viewdef_prepare(): the run writes a file, so every
   * match is read and the base rows are those the reader may export. */
  int exporting;
  const GDEFSTOR_QueryLanguage * languages;
  size_t language_count;
  /* The reader, for a prepared run. */
  GDEFCORE_Request * request;
  /* The entity actions to answer for each row, at most VD_MAX_ACTIONS. */
  const char * const * actions;
  size_t action_count;
  /* gdefcore_viewdef_lower() only: shape the query as a checked run's is,
   * with its access rules as constants, to measure what the view alone
   * needs. */
  int measure;
  /* With @ref measure: every filter and trim applied, an argument with no
   * value given one of its kind, as the check of a view alone does. */
  int full;
  /* gdefcore_viewdef_lower() only: types and relations are read as this
   * changeset would leave them. May be NULL. */
  const GDEFCORE_Changeset * projection;
} VdRequest;

/* A governed field a row or a cell hangs on: its two test columns, read at
 * the record that holds it. */
typedef struct VdGuard {
  size_t record;     /* the record node of the query */
  const char * path; /* the field or group */
  size_t path_len;
  size_t held_col;
  size_t ceiling_col;
  /* Per target of the record. */
  uint8_t governed[GDEFSTOR_NESTED_MAX_TARGETS];
  uint8_t callback[GDEFSTOR_NESTED_MAX_TARGETS];
  uint8_t locks[GDEFSTOR_NESTED_MAX_TARGETS];
} VdGuard;

typedef struct VdGuards {
  size_t * at; /* indices into VdQuery::guards */
  size_t count;
  size_t cap;
} VdGuards;

/* A record node whose rows carry action answers. SIZE_MAX: no such column. */
typedef struct VdRecord {
  size_t node;
  size_t held_col[VD_MAX_ACTIONS];
  size_t ceiling_col[VD_MAX_ACTIONS];
  uint8_t callback[VD_MAX_ACTIONS][GDEFSTOR_NESTED_MAX_TARGETS];
} VdRecord;

/* One step of a shown path in the query (VdShownStep). The last step of a
 * path is its value. */
typedef struct VdPathStep {
  const char * key;
  int list;         /* a list level */
  size_t list_node; /* a list: its resolved node, as VdRow::list_node */
  /* The query node of the record the step leads to, one of
   * VdQuery::record_nodes; for a list, of each item. SIZE_MAX: there is none
   * (a plain item, a group, `@creator` alone, the value itself). Where two
   * paths share a key and one has a record and one has none, the record
   * is the key's. */
  size_t record;
} VdPathStep;

typedef struct VdPath {
  const VdPathStep * steps;
  size_t count;
} VdPath;

typedef struct VdQuery {
  GDEFSTOR_NestedQuery query;
  size_t * node_of;   /* for each resolved node, its node in the query */
  size_t * column_of; /* for each shown field, its column */
  GDEFCORE_Plan * plan; /* owns everything here but the two below */
  const GDEFCORE_ViewDef_Resolved * view;
  GDEFCORE_ViewDef_Resolved * owned; /* a prepared run's, or NULL */
  GDEFCORE_View_Access * access;     /* NULL: no access rules */
  GDEFCORE_Request * request;
  /* What the post-fetch step reads. */
  VdGuard * guards;
  size_t guard_count;
  VdGuards * node_guards;   /* for each query node, what it was reached by */
  VdGuards * column_guards; /* for each shown field, what reads its value */
  uint8_t * column_blank; /* for each shown field, its value is not given */
  VdRecord * records;
  size_t record_count;
  /* For each query node, the hidden columns of its record; SIZE_MAX none. */
  size_t * id_col;
  size_t * type_col;
  /* For each shown field, its steps from a row. */
  VdPath * paths;
  /* The query nodes of the records on the shown paths, the base first: what
   * VdRow::records tells of. */
  size_t * record_nodes;
  size_t record_node_count;
  /* The actions asked: the caller's as given, then the definition's others.
   * VdRow::actions counts by these. */
  const char * const * actions;
  size_t action_count;
  /* What the run was asked, for the draw: the page (from 1), the name of the
   * sort used (NULL: the view offers none), and for each argument of the view
   * the value it had (NULL: none). */
  uint64_t page;
  /* 1 + the first argument whose value did not read (VdRequest::keep_bad);
   * 0: all did. */
  size_t bad_arg;
  /* The template's budget for its own work (viewrun.h); 0: the default. */
  uint64_t fuel;
  const char * sort_name;
  const char ** arg_values;
  size_t * arg_lens;
  /* Bit i: the caller gave argument i a value that is not empty, whatever its
   * source. Only a url or exposed one takes it. */
  uint32_t given;
  /* The path a drawn page's links are under (viewrun.h), the caller's; a
   * length of 0 draws no controls. Set by the runner after the prepare. */
  const char * base_path;
  size_t base_path_len;
  /* What a prepared run's render key reads (gdefcore_viewdraw_key()); unset
   * in a query that was only lowered. The config epoch, the rewrite mark and
   * each type's write counter were read before the query could run, so that a
   * change after them gives a key no later request computes. */
  uint64_t epoch;
  char rewrite_mark[GDEFCORE_ENT_REWRITE_LEN + 1]; /* "": never written */
  const char ** type_names; /* every target type of every query node, once */
  uint64_t * type_writes;
  size_t type_count;
  const GDEFSTOR_QueryLanguage * languages;
  size_t language_count;
  uint64_t cap;         /* the caller's, over every list; 0: none */
  uint64_t default_cap; /* what a list without one was given */
  uint64_t row_budget;
  /* The run writes a file (VdRequest::exporting). */
  int exporting;
  /* Personal values can be opened: the run had subjects. */
  int opens;
  int uses_now; /* a condition of the definition reads the time */
  int64_t now;
} VdQuery;

/* The query of @p resolved for @p request, with no access rule.
 * ::GDEFCORE_ERR_INVALID for an unknown sort name, an argument value that
 * does not read as its type, or a condition on a personal value without
 * subjects; ::GDEFCORE_ERR_LIMIT when the view needs more than a query holds.
 * @p resolved and @p request must outlive the result. */
GDEFCORE_Result gdefcore_viewdef_lower(GDEFCORE_Catalog * catalog,
    const GDEFCORE_ViewDef_Resolved * resolved, const VdRequest * request,
    VdQuery ** out);

/* Whether a run of @p def writes a file. */
static inline int gdefcore_viewdef_exports(const GDEFCORE_ViewDef * def,
    int as_page) {
  return def->format != GDEFCORE_VIEWDEF_PAGE && !as_page;
}

/* The query of @p def as VdRequest::request may see it, asking the actions of
 * both (::GDEFCORE_ERR_INVALID for more than VD_MAX_ACTIONS together). In this
 * order: the view's permission and, for a run that writes a file, an `export`
 * grant on the base type (::GDEFCORE_ERR_INVALID with an empty @p why);
 * the definition resolved with the fields the reader may read on no row absent
 * where VdSource says (its refusals, in @p why); the arguments and the sort;
 * the query. ::GDEFCORE_ERR_LIMIT leaves in @p why what
 * gdefcore_viewdef_limit_reason() says. @p request and what it points at must
 * outlive the result. */
GDEFCORE_Result gdefcore_viewdef_prepare(GDEFCORE_Catalog * catalog,
    const GDEFCORE_ViewDef * def, const VdRequest * request, VdQuery ** out,
    char * why, size_t why_cap);

/* Why a run of @p def for @p request answered ::GDEFCORE_ERR_LIMIT: it is
 * lowered again without access rules and checked by the store, which says
 * whether the view, the languages or the reader's rules made it too large.
 * The text is static. */
const char * gdefcore_viewdef_limit_reason(GDEFCORE_Catalog * catalog,
    const GDEFCORE_ViewDef * def, const VdRequest * request);

void gdefcore_viewdef_query_free(VdQuery * query);

/* ---- after the fetch ----------------------------------------------------- */

typedef struct VdCell {
  GDEFSTOR_Value value; /* type 0: empty. A personal value is sealed. */
  const char * language;
  size_t language_len;
  int locked; /* a callback refused a value that was there */
} VdCell;

/* A record a row holds: the row's own, or one a single step reaches. */
typedef struct VdRowRecord {
  size_t node;      /* the query node, as VdPathStep::record */
  const char * id;  /* its public id; NULL when there is no record to show */
  const char * type;
  /* A callback refused the reference that reached it, which had a value:
   * every cell under it is locked. */
  int locked;
} VdRowRecord;

typedef struct VdRow {
  size_t node;       /* the resolved node of its list; 0 for a base row */
  uint64_t position; /* its base row's place in the page, from 1 */
  size_t pair_count;
  size_t list_node[GDEFSTOR_NESTED_MAX_DEPTH]; /* resolved nodes */
  uint64_t item[GDEFSTOR_NESTED_MAX_DEPTH];
  uint64_t list_total;
  const VdCell * cells; /* one per shown field */
  int has_actions;      /* the row is a record's */
  uint32_t actions;     /* bit a: VdRequest::actions[a] is allowed */
  /* The lists under this row that a callback refused and that are marked:
   * resolved nodes. */
  const size_t * locked;
  size_t locked_count;
  /* One for each of VdQuery::record_nodes this row holds: those not under a
   * list of their own. */
  const VdRowRecord * records;
  size_t record_count;
} VdRow;

typedef struct VdRows {
  const VdRow * rows;
  size_t count;
  size_t cell_count;
  uint64_t total;
  int has_total;
  void * memory;
} VdRows;

/* What the reader is given of @p result: callbacks are asked, about a page's
 * records in batches, and what they refuse is taken out. @p result is taken
 * and freed, whatever the answer, and the values it takes out are wiped
 * first. The request's batch is replaced. Free with gdefcore_viewdef_rows_free().
 * Personal values are still sealed (gdefcore_viewdef_open()). */
GDEFCORE_Result gdefcore_viewdef_fetched(GDEFCORE_Catalog * catalog,
    const VdQuery * query, GDEFSTOR_NestedResult * result, VdRows ** out);

/* Open every sealed cell of @p rows, which the post-fetch step left for the
 * reader, with the catalog's subjects: each becomes the plaintext, as text, or
 * ::GDEFCORE_SUBJECT_ERASED, and each subject decrypted is recorded on
 * VdQuery::request. With no subjects bound the cell is empty. A value that
 * does not open under its subject's key is ::GDEFCORE_ERR_CORRUPT, and the
 * rows are then only for freeing. */
GDEFCORE_Result gdefcore_viewdef_open(GDEFCORE_Catalog * catalog,
    const VdQuery * query, VdRows * rows);

/* Free @p rows, every byte of it overwritten first: it holds what was
 * decrypted. */
void gdefcore_viewdef_rows_free(GDEFCORE_Catalog * catalog, VdRows * rows);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_SRC_VIEW_VIEWDEF_QUERY_H */
