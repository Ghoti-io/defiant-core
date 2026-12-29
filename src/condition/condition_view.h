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
 * @file condition_view.h
 *
 * Checking a condition that stands in a view: a filter, a trim, or a named
 * filter or path of a module. Such a condition may write `(path "...")` for a
 * value reached from the record and `$name` for an argument, which no other
 * condition may, and its `field.x` is the path `x`. Only the caller knows
 * what a path reaches and what an argument is, so it says, through
 * ::CondViewLookup.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_CONDITION_CONDITION_VIEW_H
#define GHOTI_IO_GDEFCORE_SRC_CONDITION_CONDITION_VIEW_H

#include <ghoti.io/defiant-core/condition.h>

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What a field, or the value at the end of a path, is. */
typedef struct CondField {
  int found;
  int personal;
  /* An access callback governs it (story A6): never read by a condition. */
  int governed;
  int many;
  int type;
  int scale;
} CondField;

typedef struct CondViewLookup {
  void * ctx;
  /* What the path at @p offset of the text reaches (a `field.x` asks for the
   * path `x`): fill @p out and return 0, or set @p why to a static message
   * and return nonzero, for a path that cannot be followed or that no view
   * may read. */
  int (*path)(void * ctx, const char * path, size_t len, size_t offset,
      CondField * out, const char ** why);
  /* The argument `$name` met at @p offset, standing for a value of the
   * ::GDEFSTOR_FieldType @p type and @p scale: that of what it is compared
   * with (text for `type`, `state` and a searched text, reference for
   * `principal` and the creators, integer for `now` and for an integer
   * relation column). Return 0, or set @p why to a static message and return
   * nonzero (an argument that is two kinds, say). */
  int (*arg)(void * ctx, const char * name, size_t len, size_t offset,
      int type, int scale, const char ** why);
} CondViewLookup;

/**
 * gdefcore_condition_validate_in() for a view's condition: as it checks a
 * grant's, with paths and arguments admitted and typed by @p lookup. A
 * personal path may be compared only with `=`, `!=` and `in`, against
 * constants and arguments; a governed one not at all.
 */
GDEFCORE_Result gdefcore_condition_validate_view(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Condition * condition, const char * type_name,
    size_t type_name_len, const GDEFCORE_Changeset * projection,
    const CondViewLookup * lookup, GDEFCORE_Condition_Error * out_error);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_SRC_CONDITION_CONDITION_VIEW_H */
