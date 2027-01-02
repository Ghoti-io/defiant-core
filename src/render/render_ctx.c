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
 * The runtime context behind a template run, and the shadow owner that keeps
 * two fibers out of it (AD-32). The context is created, run and destroyed by
 * one fiber. A fiber that suspended while holding a context leaves it held;
 * another fiber reaching for it is a bug that the runtime cannot see, because
 * its owner check is per thread and both fibers are on one.
 */

#include <ghoti.io/defiant-core/macros.h>

#include "render_internal.h"

#include <ghoti.io/cutil/allocator.h>
#include <ghoti.io/cutil/fiber.h>
#include <ghoti.io/lang-tang/execution.h>
#include <ghoti.io/lang-tang/type.h>
#include <ghoti.io/lang-tang/value.h>
#include <ghoti.io/security/secret.h>
#include <ghoti.io/runtime-core/runtime-core.h>
#include <ghoti.io/runtime-heap/runtime-heap.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

struct GDEFCORE_RenderCtx {
  GRCORE_Group * group;
  GRCORE_Options * options;
  GRHEAP_Options * heap_options;
  GRCORE_Context * context;
  GRHEAP_Heap * heap;
  /* The shadow owner: the fiber that holds the context, and the thread it
   * runs on (a fiber never changes thread). NULL fiber is the thread's own
   * stack. */
  const GCU_Fiber * holder;
  pthread_t holder_thread;
  int running;
  uint64_t violations;
  /* What the context allocates through, so that a run knows that it was
   * refused memory. The runtime answers such a call with an error value that
   * prints as nothing and enters no error list. */
  GCU_Allocator memory;
  GRCORE_PageProvider pages;
  int refused;
  /* Where the blocks come from: the default, or one that overwrites what it
   * gives back, which the pages then are too. */
  const GCU_Allocator * base;
  int wipe;
};

/*
 * The tier a run starts in, for the tests that run a template in both
 * (render_internal.h): -1 is the engine's own threshold, 0 never compiles, and
 * any other value is the polls a function makes before it is compiled.
 */
static atomic_llong g_jit_threshold = -1;

/* What the JIT did in the runs on this thread since the last take, summed
 * counter by counter, for the same tests: a page is several runs. */
static _Thread_local uint64_t g_jit_sum[sizeof(GLTANG_JitStats) / sizeof(uint64_t)];

_Static_assert(sizeof(GLTANG_JitStats) % sizeof(uint64_t) == 0,
    "GLTANG_JitStats is a run of uint64_t counters");

void gdefcore_render_jit_threshold(int64_t threshold) {
  atomic_store_explicit(&g_jit_threshold, (long long)threshold,
      memory_order_relaxed);
}

void gdefcore_render_jit_take(GLTANG_JitStats * out) {
  if (out != NULL) {
    memcpy(out, g_jit_sum, sizeof *out);
  }
  memset(g_jit_sum, 0, sizeof g_jit_sum);
}

/* The allocations left before this thread's runs are refused every one, for
 * the tests (render_internal.h): negative refuses none. */
static _Thread_local int64_t g_allocations_left = -1;

void gdefcore_render_fail_allocations(int64_t after) {
  g_allocations_left = after;
}

/* Whether the injected failure takes this allocation. */
static int injected(void) {
  if (g_allocations_left < 0) {
    return 0;
  }
  if (g_allocations_left == 0) {
    return 1;
  }
  g_allocations_left -= 1;
  return 0;
}

static void * noted(GDEFCORE_RenderCtx * ctx, void * block) {
  if (block == NULL) {
    ctx->refused = 1;
  }
  return block;
}

static void * run_malloc(void * arg, size_t size) {
  const GCU_Allocator * d = ((GDEFCORE_RenderCtx *)arg)->base;
  return noted((GDEFCORE_RenderCtx *)arg,
      injected() ? NULL : d->malloc_fn(d->ctx, size));
}

static void * run_calloc(void * arg, size_t nitems, size_t size) {
  const GCU_Allocator * d = ((GDEFCORE_RenderCtx *)arg)->base;
  return noted((GDEFCORE_RenderCtx *)arg,
      injected() ? NULL : d->calloc_fn(d->ctx, nitems, size));
}

static void * run_realloc(void * arg, void * ptr, size_t size) {
  const GCU_Allocator * d = ((GDEFCORE_RenderCtx *)arg)->base;
  return noted((GDEFCORE_RenderCtx *)arg,
      injected() ? NULL : d->realloc_fn(d->ctx, ptr, size));
}

static void run_free(void * arg, void * ptr) {
  const GCU_Allocator * d = ((GDEFCORE_RenderCtx *)arg)->base;
  d->free_fn(d->ctx, ptr);
}

static void * run_map(void * arg, size_t size) {
  const GRCORE_PageProvider * d = grcore_page_provider_default();
  return noted((GDEFCORE_RenderCtx *)arg,
      injected() ? NULL : d->map(d->ctx, size));
}

static void run_unmap(void * arg, void * ptr, size_t size) {
  const GRCORE_PageProvider * d = grcore_page_provider_default();
  const GDEFCORE_RenderCtx * ctx = (const GDEFCORE_RenderCtx *)arg;
  /* Compiled code's pages are not writable until they are made so. */
  if (ctx->wipe && ptr != NULL &&
      (!GRCORE_PAGE_PROVIDER_HAS(d, protect) || d->protect == NULL ||
          d->protect(d->ctx, ptr, size, GRCORE_PAGE_READ_WRITE))) {
    gsec_wipe(ptr, size);
  }
  d->unmap(d->ctx, ptr, size);
}

static bool run_protect(
    void * arg, void * ptr, size_t size, GRCORE_PageAccess access) {
  const GRCORE_PageProvider * d = grcore_page_provider_default();
  (void)arg;
  return d->protect(d->ctx, ptr, size, access);
}

static void jit_add(const GLTANG_Execution * execution) {
  GLTANG_JitStats stats;
  uint64_t words[sizeof g_jit_sum / sizeof g_jit_sum[0]];
  size_t i;
  if (gltang_execution_jit_stats(execution, &stats) != GLTANG_OK) {
    return;
  }
  memcpy(words, &stats, sizeof words);
  for (i = 0; i < sizeof words / sizeof words[0]; i++) {
    g_jit_sum[i] += words[i];
  }
}

static int is_holder(const GDEFCORE_RenderCtx * ctx) {
  return ctx->holder == gcu_fiber_current() &&
      pthread_equal(ctx->holder_thread, pthread_self());
}

GDEFCORE_Result gdefcore_render_ctx_check(GDEFCORE_RenderCtx * ctx) {
  if (ctx == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  if (!is_holder(ctx)) {
    ctx->violations += 1;
    return GDEFCORE_ERR_INVALID;
  }
  return GDEFCORE_OK;
}

/* The runtime's depth budgets for a run on the side stack. */
static void set_depth_limits(GRCORE_Options * options) {
  grcore_options_set_native_stack_bytes(options, GDEFCORE_RENDER_NATIVE_STACK);
  grcore_options_set_guest_depth(options, GDEFCORE_RENDER_GUEST_DEPTH);
  grcore_options_set_native_depth(options, GDEFCORE_RENDER_NATIVE_DEPTH);
}

static GDEFCORE_Result ctx_open(uint64_t fuel, uint64_t memory_bytes,
    int wipe, GDEFCORE_RenderCtx ** out_ctx) {
  GDEFCORE_RenderCtx * ctx;
  if (out_ctx == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  ctx = (GDEFCORE_RenderCtx *)calloc(1, sizeof *ctx);
  if (ctx == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  ctx->holder = gcu_fiber_current();
  ctx->holder_thread = pthread_self();
  ctx->wipe = wipe;
  ctx->base = wipe ? gcu_allocator_wiping() : gcu_allocator_default();
  ctx->memory.ctx = ctx;
  ctx->memory.malloc_fn = run_malloc;
  ctx->memory.calloc_fn = run_calloc;
  ctx->memory.realloc_fn = run_realloc;
  ctx->memory.free_fn = run_free;
  {
    const GRCORE_PageProvider * d = grcore_page_provider_default();
    ctx->pages.size = sizeof ctx->pages;
    ctx->pages.ctx = ctx;
    ctx->pages.page_size = d->page_size;
    ctx->pages.map = run_map;
    ctx->pages.unmap = run_unmap;
    ctx->pages.protect =
        GRCORE_PAGE_PROVIDER_HAS(d, protect) && d->protect != NULL
        ? run_protect
        : NULL;
  }
  if (grcore_group_create(&ctx->memory, &ctx->pages, &ctx->group) !=
          GRCORE_OK ||
      grcore_options_create(NULL, &ctx->options) != GRCORE_OK ||
      grheap_options_create(NULL, &ctx->heap_options) != GRHEAP_OK) {
    gdefcore_render_ctx_close(ctx);
    return GDEFCORE_ERR_OOM;
  }
  grcore_options_set_fuel(ctx->options, fuel);
  if (memory_bytes != 0) {
    grcore_options_set_memory_bytes(ctx->options, memory_bytes);
  }
  set_depth_limits(ctx->options);
  if (gltang_heap_options_configure(ctx->heap_options) != GLTANG_OK ||
      gdefcore_render_ctx_check(ctx) != GDEFCORE_OK ||
      grcore_context_create(ctx->group, ctx->options, &ctx->context) !=
          GRCORE_OK ||
      gdefcore_render_ctx_check(ctx) != GDEFCORE_OK ||
      grheap_heap_create(ctx->context, ctx->heap_options, &ctx->heap) !=
          GRHEAP_OK) {
    gdefcore_render_ctx_close(ctx);
    return GDEFCORE_ERR_OOM;
  }
  *out_ctx = ctx;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_render_ctx_open(uint64_t fuel,
    GDEFCORE_RenderCtx ** out_ctx) {
  return ctx_open(fuel, 0, 0, out_ctx);
}

GDEFCORE_Result gdefcore_render_ctx_open_wiping(uint64_t fuel,
    uint64_t memory_bytes, GDEFCORE_RenderCtx ** out_ctx) {
  return ctx_open(fuel, memory_bytes, 1, out_ctx);
}

/*
 * The execution of @p wrap on the context: @p library, every error logged when
 * it is made, the registries of types and the tier the tests ask for.
 */
static GDEFCORE_Result execution_new(GDEFCORE_RenderCtx * ctx,
    GLTANG_Program * wrap, GLTANG_Library * library,
    GLTANG_TypeRegistry * const * types, size_t ntypes,
    GLTANG_Execution ** out_execution) {
  GLTANG_Execution * execution = NULL;
  long long threshold;
  size_t i;
  if (gltang_execution_create(ctx->context, wrap, &execution) != GLTANG_OK ||
      gltang_execution_set_libraries(execution, library) != GLTANG_OK ||
      gltang_execution_set_log_all_errors(execution, true) != GLTANG_OK) {
    *out_execution = execution;
    return GDEFCORE_ERR_OOM;
  }
  *out_execution = execution;
  /* The enabled modules' types; each registry is sealed by its first attach
   * and retained by the execution. A refusal (two modules' types of one name
   * and version with different tables, which the enable refuses) fails the
   * render rather than run it with a type missing. */
  for (i = 0; i < ntypes; i++) {
    GLTANG_Result attached = gltang_execution_attach_types(execution, types[i]);
    if (attached != GLTANG_OK) {
      return attached == GLTANG_ERR_OOM ? GDEFCORE_ERR_OOM
                                        : GDEFCORE_ERR_INVALID;
    }
  }
  threshold = atomic_load_explicit(&g_jit_threshold, memory_order_relaxed);
  if (threshold >= 0 && gltang_jit_built() &&
      gltang_execution_set_jit_threshold(execution,
          threshold > (long long)UINT32_MAX ? UINT32_MAX
                                            : (uint32_t)threshold) !=
          GLTANG_OK) {
    return GDEFCORE_ERR_OOM;
  }
  return gdefcore_render_ctx_check(ctx) != GDEFCORE_OK ? GDEFCORE_ERR_INVALID
                                                       : GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_render_ctx_run_sink(GDEFCORE_RenderCtx * ctx,
    GLTANG_Program * wrap, GLTANG_Library * library,
    GLTANG_TypeRegistry * const * types, size_t ntypes,
    const GDEFCORE_RenderSink * sink) {
  GRCORE_Outcome outcome = GRCORE_OUTCOME_FINISHED;
  GLTANG_Execution * execution = NULL;
  GDEFCORE_Result rc;
  if (ctx == NULL || wrap == NULL || library == NULL || sink == NULL ||
      sink->write == NULL || sink->execution == NULL ||
      (ntypes > 0 && types == NULL) ||
      gdefcore_render_ctx_check(ctx) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  if (ctx->running != 0) {
    ctx->violations += 1;
    return GDEFCORE_ERR_INVALID;
  }
  ctx->running = 1;
  rc = execution_new(ctx, wrap, library, types, ntypes, &execution);
  if (rc == GDEFCORE_OK &&
      (gltang_execution_set_output_sink(execution, sink->write, sink->user) !=
              GLTANG_OK ||
          gltang_execution_set_error_limit(execution, sink->error_limit) !=
              GLTANG_OK)) {
    rc = GDEFCORE_ERR_OOM;
  }
  if (rc == GDEFCORE_OK) {
    *sink->execution = execution;
    if (grcore_run(ctx->context, gltang_execution_entry, execution,
            &outcome) != GRCORE_OK ||
        outcome != GRCORE_OUTCOME_FINISHED) {
      rc = GDEFCORE_ERR_LIMIT;
    }
  }
  if (ctx->refused) {
    rc = GDEFCORE_ERR_OOM;
  }
  if (execution != NULL) {
    jit_add(execution);
  }
  ctx->running = 0;
  return rc;
}

uint64_t gdefcore_render_ctx_fuel_used(const GDEFCORE_RenderCtx * ctx) {
  return ctx == NULL || ctx->context == NULL
      ? 0
      : grcore_context_fuel_used(ctx->context);
}

uint64_t gdefcore_render_ctx_memory_peak(const GDEFCORE_RenderCtx * ctx) {
  return ctx == NULL || ctx->context == NULL
      ? 0
      : grcore_context_memory_peak(ctx->context);
}

uint64_t gdefcore_render_ctx_memory_refusals(const GDEFCORE_RenderCtx * ctx) {
  return ctx == NULL || ctx->context == NULL
      ? 0
      : grcore_context_memory_refusals(ctx->context);
}

GDEFCORE_Result gdefcore_render_ctx_run(GDEFCORE_RenderCtx * ctx,
    GLTANG_Program * wrap, GLTANG_Library * library, char ** out_bytes,
    size_t * out_len) {
  return gdefcore_render_ctx_run_types(ctx, wrap, library, NULL, 0, out_bytes,
      out_len, NULL);
}

GDEFCORE_Result gdefcore_render_ctx_run_types(GDEFCORE_RenderCtx * ctx,
    GLTANG_Program * wrap, GLTANG_Library * library,
    GLTANG_TypeRegistry * const * types, size_t ntypes, char ** out_bytes,
    size_t * out_len, int * out_truncated) {
  GLTANG_Execution * execution = NULL;
  GRCORE_Outcome outcome = GRCORE_OUTCOME_FINISHED;
  GDEFCORE_Result rc = GDEFCORE_OK;
  size_t i;
  if (ctx == NULL || wrap == NULL || library == NULL || out_bytes == NULL ||
      out_len == NULL || (ntypes > 0 && types == NULL)) {
    return GDEFCORE_ERR_INVALID;
  }
  if (gdefcore_render_ctx_check(ctx) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  /* A held context is never re-entered; a nested call checks out another. */
  if (ctx->running) {
    ctx->violations += 1;
    return GDEFCORE_ERR_INVALID;
  }
  ctx->running = 1;
  if (out_truncated != NULL) {
    *out_truncated = 0;
  }
  rc = execution_new(ctx, wrap, library, types, ntypes, &execution);
  if (rc != GDEFCORE_OK) {
    goto done;
  }
  if (grcore_run(ctx->context, gltang_execution_entry, execution, &outcome) !=
          GRCORE_OK ||
      outcome != GRCORE_OUTCOME_FINISHED) {
    rc = GDEFCORE_ERR_LIMIT;
    goto done;
  }
  /* A call past the guest-depth budget is an error value, and the program
   * carries on. For a page that is a failed render, and the limit's name. */
  for (i = 0; i < gltang_execution_error_count(execution); i++) {
    GLTANG_ErrorEntry entry;
    if (!gltang_execution_error(execution, i, &entry)) {
      continue;
    }
    if (entry.kind == GLTANG_ERROR_RECURSION_LIMIT) {
      rc = GDEFCORE_ERR_LIMIT;
      goto done;
    }
    if (out_truncated == NULL) {
      continue;
    }
    if (entry.how == GLTANG_ERROR_HOW_SCOPE_LIMIT) {
      *out_truncated = 1;
    } else if (entry.kind == GLTANG_ERROR_OUT_OF_MEMORY) {
      /* A value that could not be made prints as nothing: not a page. */
      rc = GDEFCORE_ERR_OOM;
      goto done;
    }
  }
  /* A value that could not be made prints as nothing, and one refused by
   * the allocator is in no error list, full or not. */
  if (ctx->refused) {
    rc = GDEFCORE_ERR_OOM;
    goto done;
  }
  /* A full list drops what comes after it, a scope limit included. */
  if (out_truncated != NULL &&
      gltang_execution_errors_dropped(execution) > 0) {
    *out_truncated = 1;
  }
  if (gltang_execution_output_render(execution, out_bytes, out_len) !=
      GLTANG_OK) {
    rc = GDEFCORE_ERR_OOM;
  }
done:
  if (ctx->refused && rc != GDEFCORE_OK) {
    rc = GDEFCORE_ERR_OOM;
  }
  if (execution != NULL) {
    jit_add(execution);
  }
  /* The execution lives as long as the context, which allows one. */
  ctx->running = 0;
  return rc;
}

uint64_t gdefcore_render_ctx_violations(const GDEFCORE_RenderCtx * ctx) {
  return ctx == NULL ? 0 : ctx->violations;
}

void gdefcore_render_ctx_close(GDEFCORE_RenderCtx * ctx) {
  if (ctx == NULL) {
    return;
  }
  if (ctx->context != NULL) {
    (void)gdefcore_render_ctx_check(ctx);
    grcore_context_destroy(ctx->context);
  }
  if (ctx->heap_options != NULL) {
    grheap_options_destroy(ctx->heap_options);
  }
  if (ctx->options != NULL) {
    grcore_options_destroy(ctx->options);
  }
  if (ctx->group != NULL) {
    grcore_group_destroy(ctx->group);
  }
  free(ctx);
}
