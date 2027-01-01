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
 * @file layers.h
 *
 * Private to the library: what a walk over a record's languages needs so that
 * it covers each layer once (the subject export, the file reference count).
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_ENTITY_LAYERS_H
#define GHOTI_IO_GDEFCORE_SRC_ENTITY_LAYERS_H

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/request.h>

/* *@p out_own is non-zero when each language holds its own values of field
 * @p path of the type: a translatable field, a per-language list or a field
 * inside one. Every other value is shared: it is in the source's layer, and a
 * tree of another language only shows it. */
GDEFCORE_Result gdefcore_ent_own_layer(GDEFCORE_Catalog * catalog,
    const char * type, size_t type_len, const char * path, size_t path_len,
    int * out_own);

/* The languages of the entity's draft view, which may hold one the entity
 * does not have yet. Free with gdefcore_values_free(). */
GDEFCORE_Result gdefcore_ent_draft_languages(GDEFCORE_Catalog * catalog,
    const char * canon, char *** out_langs, size_t ** out_lens,
    size_t * out_count);

/* What the stored language @p lang of published entity @p id holds, over the
 * shared values, as @p request's principal may read it: no fallback, and any
 * language the entity has, declared by the site or not. Personal values are
 * left out. Implemented in src/access. */
GDEFCORE_Result gdefcore_access_layer_tree(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * id, size_t id_len,
    const char * lang, size_t lang_len, GDEFCORE_Tree ** out_tree);

#endif /* GHOTI_IO_GDEFCORE_SRC_ENTITY_LAYERS_H */
