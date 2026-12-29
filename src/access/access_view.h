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
 * @file access_view.h
 *
 * What the access subsystem tells a view definition.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_ACCESS_ACCESS_VIEW_H
#define GHOTI_IO_GDEFCORE_SRC_ACCESS_ACCESS_VIEW_H

#include <ghoti.io/defiant-core/core.h>
#include <ghoti.io/defiant-core/entity.h>

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Whether @p action is that of a declared permission: one @p changeset (may be
 * NULL) writes, or a stored one it leaves alone. */
GDEFCORE_Result gdefcore_access_action_declared(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * changeset, const char * action, size_t len,
    int * out_declared);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_SRC_ACCESS_ACCESS_VIEW_H */
