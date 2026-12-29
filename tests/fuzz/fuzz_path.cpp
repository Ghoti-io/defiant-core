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
 * @file
 *
 * libFuzzer harness for the path text of a view definition (viewdef.h). Any
 * byte string is either steps or a reason, and every step points into it.
 */

#include "../../src/view/viewdef_internal.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size) {
  VdStep steps[GDEFCORE_VIEWDEF_MAX_STEPS];
  size_t count = 0;
  const char * why = NULL;
  const char * path = (const char *)data;
  if (gdefcore_viewdef_path_parse(path, size, steps, &count, &why) != 0) {
    if (why == NULL) {
      std::abort();
    }
    return 0;
  }
  for (size_t i = 0; i < count; i++) {
    if (steps[i].text < path || steps[i].text + steps[i].len > path + size ||
        (steps[i].field != NULL &&
            steps[i].field + steps[i].field_len > path + size)) {
      std::abort();
    }
  }
  return 0;
}
