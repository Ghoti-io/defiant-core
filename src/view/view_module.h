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
 * @file view_module.h
 *
 * What the view definitions tell the module host: whether a module's named
 * path or filter holds against the site as its enable would leave it. And what
 * the host keeps for them: the budgets added to view runs.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_VIEW_VIEW_MODULE_H
#define GHOTI_IO_GDEFCORE_SRC_VIEW_VIEW_MODULE_H

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-core/viewrun.h>

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ::GDEFCORE_ERR_INVALID with @p why when @p path, of @p module, does not
 * hold. What rests on a type of the module's namespace that is not defined
 * yet passes. */
GDEFCORE_Result gdefcore_viewdef_check_path(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection, const GDEFCORE_Module_Path * path,
    const char * module, char * why, size_t why_cap);

/* The same for a named filter. */
GDEFCORE_Result gdefcore_viewdef_check_filter(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection,
    const GDEFCORE_Module_Filter * filter, const char * module, char * why,
    size_t why_cap);

/* Budget @p index of @p host, in the order added; NULL past the last, and
 * for no host (module.c). */
const GDEFCORE_ViewRun_Budget * gdefcore_module_view_budget(
    const GDEFCORE_Host * host, size_t index);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_SRC_VIEW_VIEW_MODULE_H */
