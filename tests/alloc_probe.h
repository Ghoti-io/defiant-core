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
 * The program's allocator, replaced for a test: one allocation of the calling
 * thread can be made to fail, and every block freed while a mark is watched is
 * searched for it. For one translation unit of one test program, and only
 * where the C library can be replaced so (::GDEFCORE_ALLOC_PROBE): a
 * sanitizer owns these names itself.
 */

#ifndef GHOTI_IO_GDEFCORE_TESTS_ALLOC_PROBE_H
#define GHOTI_IO_GDEFCORE_TESTS_ALLOC_PROBE_H

#include <stdlib.h>

#if defined(__linux__) && defined(__GLIBC__) && \
    !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#define GDEFCORE_ALLOC_PROBE 1

#include <errno.h>
#include <malloc.h>
#include <string.h>

extern "C" {
void * __libc_malloc(size_t size);
void * __libc_calloc(size_t count, size_t size);
void * __libc_realloc(void * block, size_t size);
void __libc_free(void * block);
}

namespace allocprobe {

/* Whether the calling thread is counted, the allocation that fails (negative:
 * none), those seen, and whether the failure was reached. */
static __thread int armed;
static __thread long fail_at = -1;
static __thread long count;
static __thread int fired;
/* What a freed block is searched for, and how many held it. */
static __thread const char * mark;
static __thread long found;

static inline int refused() {
  if (!armed || fail_at < 0) {
    return 0;
  }
  if (count++ != fail_at) {
    return 0;
  }
  fired = 1;
  errno = ENOMEM;
  return 1;
}

static inline int counted() {
  if (armed && fail_at < 0) {
    count++;
  }
  return refused();
}

static inline void search(void * block) {
  if (armed && mark != NULL && block != NULL &&
      memmem(block, malloc_usable_size(block), mark, strlen(mark)) != NULL) {
    found++;
  }
}

} /* namespace allocprobe */

extern "C" {

__attribute__((visibility("default"))) void * malloc(size_t size) __THROW {
  return allocprobe::counted() ? NULL : __libc_malloc(size);
}

__attribute__((visibility("default"))) void * calloc(size_t n,
    size_t size) __THROW {
  return allocprobe::counted() ? NULL : __libc_calloc(n, size);
}

__attribute__((visibility("default"))) void * realloc(void * block,
    size_t size) __THROW {
  if (allocprobe::counted()) {
    return NULL;
  }
  /* While a mark is watched a block always moves, so what it held is seen. */
  if (allocprobe::armed && allocprobe::mark != NULL && block != NULL &&
      size != 0) {
    const size_t held = malloc_usable_size(block);
    void * next = __libc_malloc(size);
    if (next != NULL) {
      memcpy(next, block, held < size ? held : size);
      allocprobe::search(block);
      __libc_free(block);
    }
    return next;
  }
  return __libc_realloc(block, size);
}

__attribute__((visibility("default"))) void free(void * block) __THROW {
  allocprobe::search(block);
  __libc_free(block);
}

} /* extern "C" */

#endif

#endif /* GHOTI_IO_GDEFCORE_TESTS_ALLOC_PROBE_H */
