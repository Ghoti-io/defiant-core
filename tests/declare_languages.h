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

/* Declare a test site's languages, the default first. */

#ifndef GHOTI_DEFCORE_TEST_DECLARE_LANGUAGES_H
#define GHOTI_DEFCORE_TEST_DECLARE_LANGUAGES_H

#include <ghoti.io/defiant-core/defiant-core.h>

#include <string.h>

inline GDEFCORE_Result DeclareLanguages(GDEFCORE_Catalog * catalog,
    const char * list) {
  GDEFCORE_Changeset * cs = NULL;
  GDEFCORE_Result rc = gdefcore_settings_declare(catalog);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_changeset_prepare(catalog, NULL, 0, &cs);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_settings_stage(cs, GDEFCORE_SETTING_LANGUAGES,
        strlen(GDEFCORE_SETTING_LANGUAGES), list, strlen(list), NULL);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_changeset_apply(cs, "core.setting", 12);
  }
  gdefcore_changeset_destroy(cs);
  return rc;
}

#endif
