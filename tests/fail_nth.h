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
 * A catalog allocator that fails one allocation: the @c target th after it is
 * armed. Zero counts and fails none.
 */

#ifndef GDEFCORE_TESTS_FAIL_NTH_H
#define GDEFCORE_TESTS_FAIL_NTH_H

#include <ghoti.io/defiant-core/allocator.h>

#include <stdlib.h>

struct FailNth {
  GDEFCORE_Allocator alloc;
  bool armed = false;
  long target = 0;
  long seen = 0;

  FailNth() {
    alloc.ctx = this;
    alloc.malloc_fn = [](void * ctx, size_t n) -> void * {
      return Hit(ctx) ? NULL : malloc(n == 0 ? 1 : n);
    };
    alloc.calloc_fn = [](void * ctx, size_t count, size_t n) -> void * {
      return Hit(ctx) ? NULL : calloc(count == 0 ? 1 : count, n == 0 ? 1 : n);
    };
    alloc.realloc_fn = [](void * ctx, void * p, size_t n) -> void * {
      return Hit(ctx) ? NULL : realloc(p, n == 0 ? 1 : n);
    };
    alloc.free_fn = [](void *, void * p) { free(p); };
  }

  static bool Hit(void * ctx) {
    FailNth * f = static_cast<FailNth *>(ctx);
    if (!f->armed) {
      return false;
    }
    f->seen += 1;
    return f->target > 0 && f->seen == f->target;
  }
};

#endif
