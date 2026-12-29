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
 * the view shows. It checks no permission and adds no access rule: what it
 * compiles is the definition.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_VIEW_VIEWDEF_QUERY_H
#define GHOTI_IO_GDEFCORE_SRC_VIEW_VIEWDEF_QUERY_H

#include <ghoti.io/defiant-core/plan.h>
#include <ghoti.io/defiant-core/subject.h>
#include <ghoti.io/defiant-storage/nested_query.h>

#include "viewdef_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What one run is asked. */
typedef struct VdRequest {
  const VdValue * values; /* the url and exposed arguments given */
  size_t value_count;
  const char * principal; /* NULL: anonymous */
  size_t principal_len;
  int64_t now; /* seconds */
  /* For conditions on personal values; NULL refuses them. */
  GDEFCORE_Subjects * subjects;
  const char * sort; /* a sort's name; NULL or empty: the first offered */
  size_t sort_len;
  uint64_t page;       /* from 1; 0 is 1 */
  uint64_t cap;        /* a list's cap where the definition gives none; 0: 100 */
  uint64_t row_budget; /* 0 is none */
  const GDEFSTOR_QueryLanguage * languages;
  size_t language_count;
} VdRequest;

typedef struct VdQuery {
  GDEFSTOR_NestedQuery query;
  size_t * node_of;   /* for each resolved node, its node in the query */
  size_t * column_of; /* for each shown field, its column */
  GDEFCORE_Plan * plan; /* owns everything here */
} VdQuery;

/* The query of @p resolved for @p request. ::GDEFCORE_ERR_INVALID for an
 * unknown sort name, an argument value that does not read as its type, or a
 * condition on a personal value without subjects; ::GDEFCORE_ERR_LIMIT when
 * the view needs more than a query holds. @p resolved and @p request must
 * outlive the result. */
GDEFCORE_Result gdefcore_viewdef_lower(GDEFCORE_Catalog * catalog,
    const GDEFCORE_ViewDef_Resolved * resolved, const VdRequest * request,
    VdQuery ** out);

void gdefcore_viewdef_query_free(VdQuery * query);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_SRC_VIEW_VIEWDEF_QUERY_H */
