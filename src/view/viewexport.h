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
 * @file viewexport.h
 *
 * A view's checked result, written as a CSV or JSON file (viewrun.h says what
 * each holds).
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_VIEW_VIEWEXPORT_H
#define GHOTI_IO_GDEFCORE_SRC_VIEW_VIEWEXPORT_H

#include <ghoti.io/defiant-core/macros.h>

#include "../render/viewvalue.h"
#include "viewdef_query.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Write @p rows, what gdefcore_viewdef_fetched() made of a run of @p query
 * and gdefcore_viewdef_open() opened, in the definition's format, which is
 * CSV or JSON. The value templates of its columns are run first, each call
 * with GDEFCORE_ViewRun_Options::fuel when the query carries one; @p failure
 * says why when they gave no values, and its `why` is ::VD_VALUE_OK for any
 * other failure. ::GDEFCORE_ERR_INTERNAL for a value still sealed. Nothing is
 * written on failure. Free @p out with gdefcore_text_free().
 */
GDEFCORE_Result gdefcore_viewexport(GDEFCORE_Catalog * catalog,
    const VdQuery * query, const VdRows * rows, char ** out, size_t * out_len,
    VdValueFailure * failure);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_SRC_VIEW_VIEWEXPORT_H */
