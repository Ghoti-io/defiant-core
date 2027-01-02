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
 * The run of a view's value templates (viewvalue.h).
 *
 * One execution for each templated column. Its program is a wrapper,
 * `while (more()) { print(pane()); }`: `pane` is the column's template, with a
 * budget of its own for each call, and `more` closes the call before, moves to
 * the next cell and stops the loop after anything that fails. Both are in the
 * wrapper program's library, which a template body cannot reach. The body is
 * handed the kind's library, in which `cell` and `row` are made for the
 * current item when a `use` reaches them. The wrapper's output is taken by
 * segments, which carry the tags that say which bytes are the template's own.
 *
 * What is given and what is written can be a person's plaintext, so every
 * buffer here, the copy the engine's encoder is handed, and the context's
 * blocks and pages, are overwritten as they are released.
 */

#include <ghoti.io/defiant-core/macros.h>

#include "../entity/entity_view.h"
#include "render_internal.h"
#include "viewdraw.h"
#include "viewvalue.h"

#include <ghoti.io/defiant-core/template.h>
#include <ghoti.io/defiant-core/viewdef.h>
#include <ghoti.io/cutil/allocator.h>
#include <ghoti.io/cutil/memory.h>
#include <ghoti.io/defiant-storage/model.h>
#include <ghoti.io/lang-tang/compile.h>
#include <ghoti.io/lang-tang/parse.h>
#include <ghoti.io/lang-tang/unicodeString.h>
#include <ghoti.io/security/secret.h>

#include <stdio.h>
#include <string.h>

static const char kKind[] = "core.viewvalue";
static const char kWrap[] =
    "use more;\nuse pane;\nwhile (more()) { print(pane()); }\n";

static _Thread_local uint64_t g_ceiling;
static _Thread_local size_t g_errors = SIZE_MAX;
static _Thread_local uint64_t g_memory;

void gdefcore_viewvalue_test_limits(uint64_t ceiling, size_t errors,
    uint64_t memory) {
  g_ceiling = ceiling;
  g_errors = errors;
  g_memory = memory;
}

typedef struct Text {
  char * p;
  size_t n;
  size_t cap;
} Text;

/* One run of one tag in what a call printed. */
typedef struct Segment {
  size_t at;
  size_t len;
  GLTANG_String_Type type;
} Segment;

typedef struct Column {
  size_t field;
  char * body; /* the catalog's */
  size_t body_len;
  GLTANG_Program * program;
  VdCellAsk * calls;
  size_t * call_items; /* where each call's items start, in @ref items */
  size_t ncalls;
  size_t * items;
  size_t nitems;
  uint64_t call_fuel;
  Text out;      /* the results, one after another */
  size_t * ends; /* where each ends */
  size_t done;
} Column;

struct VdValues {
  const GDEFCORE_Allocator * alloc; /* the catalog's */
  GCU_Allocator wiping;
  Column * columns;
  size_t count;
};

typedef struct Run {
  GDEFCORE_Catalog * catalog;
  const VdQuery * q;
  const VdRows * rows;
  VdValues * values;
  VdBuild * build;
  GDEFCORE_RenderValueLibrary * library;
  /* The column being run and its call. */
  Column * column;
  size_t next;
  int open;
  const VdCellAsk * ask;
  GDEFCORE_RenderCtx * ctx;
  const GLTANG_Execution * execution;
  Text printed;
  Segment * segments;
  size_t nsegments;
  size_t segment_cap;
  /* The run's own: a contribution that failed, why it stops, the text so far
   * and the fuel. */
  int provider_failed;
  uint64_t raw;
  uint64_t written;
  uint64_t fuel;
  VdValueFailure * failure;
  GDEFCORE_Result rc; /* a failure that has no why */
} Run;

static int failed(const Run * r) {
  return r->failure->why != VD_VALUE_OK || r->rc != GDEFCORE_OK;
}

static void fail(Run * r, int why) {
  if (!failed(r)) {
    r->failure->why = why;
    r->failure->field = r->column->field;
  }
}

/* What a builder answered. */
static void note(Run * r, GDEFCORE_Result rc) {
  if (rc == GDEFCORE_OK || failed(r)) {
    return;
  }
  if (rc == GDEFCORE_ERR_LIMIT) {
    fail(r, VD_VALUE_TOO_LARGE);
  } else if (rc == GDEFCORE_ERR_OOM) {
    r->rc = rc;
  } else {
    fail(r, VD_VALUE_FAILED);
  }
}

static int add(Run * r, Text * t, const char * s, size_t n) {
  if (n > t->cap - t->n) {
    size_t cap = t->cap == 0 ? 256 : t->cap;
    char * next;
    while (n > cap - t->n) {
      cap *= 2;
    }
    next = (char *)gcu_allocator_realloc(&r->values->wiping, t->p, cap);
    if (next == NULL) {
      r->rc = GDEFCORE_ERR_OOM;
      return 0;
    }
    t->p = next;
    t->cap = cap;
  }
  if (n > 0) {
    memcpy(t->p + t->n, s, n);
    t->n += n;
  }
  return 1;
}

/* ---- the errors ---------------------------------------------------------- */

/* Anything the execution has in its error list, or dropped from it, stops the
 * run: a template that handled an error is no exception, and a cell is never
 * empty or partial for one. */
static void look(Run * r) {
  GLTANG_ErrorEntry entry;
  size_t i;
  if (failed(r)) {
    return;
  }
  if (r->provider_failed == GDEFCORE_RENDER_NO_MEMORY) {
    r->rc = GDEFCORE_ERR_OOM;
    return;
  }
  if (r->provider_failed) {
    fail(r, VD_VALUE_FAILED);
    return;
  }
  for (i = 0; i < gltang_execution_error_count(r->execution); i++) {
    if (!gltang_execution_error(r->execution, i, &entry)) {
      continue;
    }
    if (entry.how == GLTANG_ERROR_HOW_SCOPE_LIMIT ||
        entry.kind == GLTANG_ERROR_RECURSION_LIMIT ||
        entry.kind == GLTANG_ERROR_LIMIT_EXCEEDED) {
      fail(r, VD_VALUE_TOO_LARGE);
    } else if (entry.kind != GLTANG_ERROR_OUT_OF_MEMORY) {
      fail(r, VD_VALUE_FAILED);
    } else if (gdefcore_render_ctx_memory_refusals(r->ctx) > 0) {
      fail(r, VD_VALUE_TOO_LARGE);
    } else {
      r->rc = GDEFCORE_ERR_OOM;
    }
    return;
  }
  if (gltang_execution_errors_dropped(r->execution) > 0) {
    fail(r, VD_VALUE_FAILED);
  }
}

/* ---- what a call is given ------------------------------------------------ */

static bool make_cell(void * user, GLTANG_ValueDescription * out) {
  Run * r = (Run *)user;
  GDEFCORE_Result rc;
  if (r->ask == NULL) {
    return false;
  }
  rc = gdefcore_viewdraw_cell_build(r->build, r->ask, out);
  note(r, rc);
  return rc == GDEFCORE_OK;
}

static bool make_row(void * user, GLTANG_ValueDescription * out) {
  Run * r = (Run *)user;
  GDEFCORE_Result rc;
  if (r->ask == NULL) {
    return false;
  }
  rc = gdefcore_viewdraw_row_build(r->build, r->ask->row, out);
  note(r, rc);
  return rc == GDEFCORE_OK;
}

/* ---- what a call prints -------------------------------------------------- */

static bool take(void * user, const char * bytes, size_t length,
    GLTANG_String_Type type) {
  Run * r = (Run *)user;
  Segment * s;
  if (failed(r)) {
    return false;
  }
  if (length > VD_VALUE_RESULT_MAX - r->printed.n ||
      length > VD_VALUE_FILE_MAX - r->raw) {
    fail(r, VD_VALUE_TOO_LARGE);
    return false;
  }
  r->raw += length;
  if (r->nsegments == r->segment_cap) {
    const size_t cap = r->segment_cap == 0 ? 16 : 2 * r->segment_cap;
    Segment * next = (Segment *)gcu_allocator_realloc(&r->values->wiping,
        r->segments, cap * sizeof *next);
    if (next == NULL) {
      r->rc = GDEFCORE_ERR_OOM;
      return false;
    }
    r->segments = next;
    r->segment_cap = cap;
  }
  s = &r->segments[r->nsegments];
  s->at = r->printed.n;
  s->len = length;
  s->type = type;
  if (!add(r, &r->printed, bytes, length)) {
    return false;
  }
  r->nsegments += 1;
  return true;
}

static int ascii_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' ||
         c == '\v';
}

/*
 * One segment as plain text: a percent or script segment as the engine encodes
 * it, every other as it is. HTML tags say nothing about a file.
 */
static void plain(Run * r, Text * to, const char * s, size_t n,
    GLTANG_String_Type type) {
  GLTANG_Unicode_String * tagged;
  GLTANG_Unicode_Rendered_String done = {NULL, 0};
  if (type != GLTANG_UNICODE_STRING_TYPE_PERCENT &&
      type != GLTANG_UNICODE_STRING_TYPE_JAVASCRIPT) {
    (void)add(r, to, s, n);
    return;
  }
  tagged = gltang_unicode_string_create(s, n, type);
  if (tagged != NULL) {
    done = gltang_unicode_string_render(tagged);
    /* Its copy of the text is freed as it is. */
    gsec_wipe((char *)tagged->buffer, tagged->byte_length);
    gltang_unicode_string_destroy(tagged);
  }
  if (done.buffer == NULL) {
    r->rc = GDEFCORE_ERR_OOM;
    return;
  }
  (void)add(r, to, done.buffer, done.length);
  gsec_wipe(done.buffer, done.length);
  gcu_free(done.buffer);
}

/* The call that printed into @ref Run::printed is over: its result. The white
 * space at the ends of the template's own text goes, that of data stays. */
static void close_call(Run * r) {
  Column * c = r->column;
  const size_t start = c->out.n;
  size_t first = 0;
  size_t last = r->nsegments;
  size_t i;
  look(r);
  if (failed(r)) {
    return;
  }
  while (first < last &&
         r->segments[first].type == GLTANG_UNICODE_STRING_TYPE_TRUSTED) {
    Segment * s = &r->segments[first];
    while (s->len > 0 && ascii_space(r->printed.p[s->at])) {
      s->at += 1;
      s->len -= 1;
    }
    if (s->len > 0) {
      break;
    }
    first += 1;
  }
  while (first < last &&
         r->segments[last - 1].type == GLTANG_UNICODE_STRING_TYPE_TRUSTED) {
    Segment * s = &r->segments[last - 1];
    while (s->len > 0 && ascii_space(r->printed.p[s->at + s->len - 1])) {
      s->len -= 1;
    }
    if (s->len > 0) {
      break;
    }
    last -= 1;
  }
  for (i = first; i < last && r->rc == GDEFCORE_OK; i++) {
    plain(r, &c->out, r->printed.p + r->segments[i].at, r->segments[i].len,
        r->segments[i].type);
  }
  if (r->rc != GDEFCORE_OK) {
    return;
  }
  if (c->out.n - start > VD_VALUE_RESULT_MAX ||
      c->out.n - start > VD_VALUE_FILE_MAX - r->written) {
    fail(r, VD_VALUE_TOO_LARGE);
    return;
  }
  r->written += c->out.n - start;
  c->ends[c->done++] = c->out.n;
}

static bool more(GLTANG_NativeCall * call, void * user) {
  Run * r = (Run *)user;
  if (r->open) {
    close_call(r);
    r->open = 0;
    r->ask = NULL;
  }
  look(r);
  if (failed(r) || r->next >= r->column->ncalls) {
    gltang_call_return_bool(call, false);
    return true;
  }
  r->ask = &r->column->calls[r->next++];
  r->open = 1;
  r->printed.n = 0;
  r->nsegments = 0;
  r->failure->calls += 1;
  gltang_call_return_bool(call, true);
  return true;
}

/* ---- the calls ----------------------------------------------------------- */

/* Whether every one of the @p n item rows holds a refused value of
 * @p field: the whole list is then as refused as one of its values. */
static int items_locked(const Run * r, size_t field, const size_t * items,
    size_t n) {
  size_t i;
  for (i = 0; i < n; i++) {
    if (!r->rows->rows[items[i]].cells[field].locked) {
      return 0;
    }
  }
  return n > 0;
}

/* Whether a callback refused a list on the path of @p field under base row
 * @p first, whose rows end before @p end. */
static int path_locked(const Run * r, size_t field, size_t first, size_t end) {
  const VdPath * path = &r->q->paths[field];
  size_t row;
  size_t i;
  size_t step;
  for (row = first; row < end; row++) {
    const VdRow * at = &r->rows->rows[row];
    for (i = 0; i < at->locked_count; i++) {
      for (step = 0; step < path->count; step++) {
        if (path->steps[step].list &&
            path->steps[step].list_node == at->locked[i]) {
          return 1;
        }
      }
    }
  }
  return 0;
}

static uint64_t plus(uint64_t a, uint64_t b) {
  return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

static uint64_t copy_cost(uint64_t nodes, uint64_t bytes) {
  return plus(nodes * 64, bytes);
}

static void * zeroed(const Run * r, size_t n, size_t size) {
  return gcu_allocator_calloc(r->values->alloc, n == 0 ? 1 : n, size);
}

/*
 * The calls of column @p c: one for each base row, or with `value_each` one
 * for each item of its list, and what they cost. An empty or refused list has
 * no item, so nothing is called for it.
 */
static void calls_of(Run * r, Column * c, const uint64_t * row_cost,
    uint64_t * run_fuel, uint64_t fuel) {
  const VdShown * shown = &r->q->view->fields[c->field];
  const size_t list = gdefcore_viewvalue_list_of(&r->q->paths[c->field]);
  const int each = list != 0 && shown->value_each;
  uint64_t largest_row = 0;
  uint64_t largest_cell = 0;
  size_t base = 0;
  size_t first;
  size_t end;
  size_t i;
  /* No more calls than rows, whichever way. */
  c->calls = (VdCellAsk *)zeroed(r, r->rows->count, sizeof *c->calls);
  c->call_items = (size_t *)zeroed(r, r->rows->count, sizeof *c->call_items);
  c->items = (size_t *)zeroed(r, r->rows->count, sizeof *c->items);
  c->ends = (size_t *)zeroed(r, r->rows->count, sizeof *c->ends);
  if (c->calls == NULL || c->call_items == NULL || c->items == NULL ||
      c->ends == NULL) {
    r->rc = GDEFCORE_ERR_OOM;
    return;
  }
  for (first = 0; first < r->rows->count; first = end, base++) {
    VdCellAsk ask;
    const size_t start = c->nitems;
    size_t holder = SIZE_MAX;
    uint64_t nodes = 0;
    uint64_t bytes = 0;
    uint64_t cell;
    size_t row;
    size_t k;
    for (end = first + 1;
        end < r->rows->count && r->rows->rows[end].node != 0; end++) {
    }
    memset(&ask, 0, sizeof ask);
    ask.field = c->field;
    ask.row = first;
    ask.index = SIZE_MAX;
    ask.list = list != 0;
    ask.total = 1;
    ask.locked = r->rows->rows[first].cells[c->field].locked;
    if (list != 0) {
      ask.total = 0;
      ask.locked = path_locked(r, c->field, first, end);
      for (row = first + 1; row < end; row++) {
        if (r->rows->rows[row].node != list) {
          continue;
        }
        c->items[c->nitems++] = row;
        /* Each list that holds values says once how many it has. */
        if (gdefcore_viewdraw_parent(r->build, row) != holder) {
          holder = gdefcore_viewdraw_parent(r->build, row);
          ask.total += r->rows->rows[row].list_total;
        }
      }
      ask.items = c->items + start;
      ask.nitems = c->nitems - start;
      ask.locked =
          ask.locked || items_locked(r, c->field, ask.items, ask.nitems);
    }
    if (each && ask.nitems == 0) {
      continue;
    }
    gdefcore_viewdraw_cell_size(r->build, &ask, &nodes, &bytes);
    cell = copy_cost(nodes, bytes);
    largest_cell = cell > largest_cell ? cell : largest_cell;
    largest_row = row_cost[base] > largest_row ? row_cost[base] : largest_row;
    for (k = 0; k < (each ? ask.nitems : 1); k++) {
      c->calls[c->ncalls] = ask;
      c->calls[c->ncalls].index = each ? k : SIZE_MAX;
      c->call_items[c->ncalls] = start;
      c->ncalls += 1;
      *run_fuel = plus(*run_fuel,
          plus(VD_VALUE_RUN_FUEL_PER_CALL, plus(row_cost[base], cell)));
    }
  }
  /* The items are where they stay. */
  for (i = 0; i < c->ncalls; i++) {
    c->calls[i].items = c->items + c->call_items[i];
  }
  c->call_fuel = fuel != 0
      ? fuel
      : plus(VD_VALUE_CALL_FUEL, plus(largest_row, largest_cell));
}

static void plan(Run * r, uint64_t fuel) {
  uint64_t * row_cost;
  uint64_t run_fuel = VD_VALUE_RUN_FUEL;
  const uint64_t ceiling =
      g_ceiling != 0 ? g_ceiling : VD_VALUE_RUN_FUEL_CEILING;
  size_t base = 0;
  size_t row;
  size_t i;
  row_cost = (uint64_t *)zeroed(r, r->rows->count, sizeof *row_cost);
  if (row_cost == NULL) {
    r->rc = GDEFCORE_ERR_OOM;
    return;
  }
  for (row = 0; row < r->rows->count; row++) {
    uint64_t nodes = 0;
    uint64_t bytes = 0;
    if (r->rows->rows[row].node != 0) {
      continue;
    }
    gdefcore_viewdraw_row_size(r->build, row, &nodes, &bytes);
    row_cost[base++] = copy_cost(nodes, bytes);
  }
  for (i = 0; i < r->values->count && r->rc == GDEFCORE_OK; i++) {
    calls_of(r, &r->values->columns[i], row_cost, &run_fuel, fuel);
  }
  r->fuel = run_fuel > ceiling ? ceiling : run_fuel;
  gcu_allocator_free(r->values->alloc, row_cost);
}

/* ---- the run, on the side stack ------------------------------------------ */

static void compile(Run * r, Column * c) {
  char * source = (char *)gcu_allocator_malloc(r->values->alloc,
      c->body_len + 1);
  GLTANG_Tree * tree = NULL;
  GLTANG_ParseError error;
  GLTANG_Result step;
  if (source == NULL) {
    r->rc = GDEFCORE_ERR_OOM;
    return;
  }
  if (c->body_len > 0) {
    memcpy(source, c->body, c->body_len);
  }
  source[c->body_len] = '\0';
  step = gltang_parse(source, GLTANG_PARSE_TEMPLATE, &error, &tree);
  if (step == GLTANG_OK) {
    step = gltang_compile(tree, "value.tang", &error, &c->program);
  }
  if (step == GLTANG_OK) {
    gdefcore_render_count(1, 0);
  } else if (step == GLTANG_ERR_OOM) {
    r->rc = GDEFCORE_ERR_OOM;
  } else {
    fail(r, step == GLTANG_ERR_LIMIT ? VD_VALUE_TOO_LARGE : VD_VALUE_FAILED);
  }
  gltang_tree_destroy(tree);
  gcu_allocator_free(r->values->alloc, source);
}

static void run_column(Run * r, Column * c) {
  GLTANG_Library * plumbing = NULL;
  GLTANG_Tree * tree = NULL;
  GLTANG_Program * wrap = NULL;
  GLTANG_ParseError error;
  GDEFCORE_RenderSink sink;
  GLTANG_TypeRegistry * const * types;
  size_t ntypes = 0;
  GDEFCORE_Result rc;
  uint64_t used;
  if (r->failure->fuel >= r->fuel) {
    fail(r, VD_VALUE_TOO_LARGE);
    return;
  }
  /* The program is compiled for each column: a program takes its library
   * once. */
  if (gltang_parse(kWrap, GLTANG_PARSE_SCRIPT, &error, &tree) != GLTANG_OK ||
      gltang_compile(tree, "wrap.tang", &error, &wrap) != GLTANG_OK ||
      gltang_library_create(NULL, &plumbing) != GLTANG_OK ||
      gltang_library_add_native(plumbing, "more", more, r) != GLTANG_OK ||
      gltang_library_add_template(plumbing, "pane", c->program, c->call_fuel,
          GLTANG_SCOPE_EMPTY) != GLTANG_OK ||
      gltang_program_set_libraries(wrap, plumbing) != GLTANG_OK) {
    r->rc = GDEFCORE_ERR_OOM;
    goto done;
  }
  rc = gdefcore_render_ctx_open_wiping(r->fuel - r->failure->fuel,
      g_memory != 0 ? g_memory : VD_VALUE_MEMORY, &r->ctx);
  if (rc != GDEFCORE_OK) {
    r->rc = rc;
    goto done;
  }
  r->next = 0;
  r->open = 0;
  r->ask = NULL;
  r->execution = NULL;
  r->printed.n = 0;
  r->nsegments = 0;
  sink.write = take;
  sink.user = r;
  sink.error_limit = g_errors != SIZE_MAX ? g_errors : VD_VALUE_ERRORS;
  sink.execution = &r->execution;
  gdefcore_render_count(0, 1);
  types = gdefcore_render_value_types(r->library, &ntypes);
  rc = gdefcore_render_ctx_run_sink(r->ctx, wrap,
      gdefcore_render_value_library(r->library), types, ntypes, &sink);
  if (rc == GDEFCORE_ERR_OOM) {
    /* What a refused allocation made the template see is not why the run
     * failed. */
    r->failure->why = VD_VALUE_OK;
    r->rc = rc;
  } else if (rc == GDEFCORE_ERR_LIMIT) {
    fail(r, VD_VALUE_TOO_LARGE);
  } else if (rc != GDEFCORE_OK) {
    if (!failed(r)) {
      r->rc = rc;
    }
  } else {
    look(r);
    /* A loop that did not reach every cell made no file. */
    if (c->done != c->ncalls) {
      fail(r, VD_VALUE_FAILED);
    }
  }
  used = gdefcore_render_ctx_fuel_used(r->ctx);
  r->failure->fuel = plus(r->failure->fuel, used);
  if (gdefcore_render_ctx_memory_peak(r->ctx) > r->failure->memory) {
    r->failure->memory = gdefcore_render_ctx_memory_peak(r->ctx);
  }
done:
  gdefcore_render_ctx_close(r->ctx);
  r->ctx = NULL;
  r->execution = NULL;
  gltang_library_release(plumbing);
  gltang_program_release(wrap);
  gltang_tree_destroy(tree);
}

static void on_side_stack(void * arg) {
  Run * r = (Run *)arg;
  size_t i;
  /* Every template compiles before the first cell is written. */
  for (i = 0; i < r->values->count && !failed(r); i++) {
    r->column = &r->values->columns[i];
    compile(r, r->column);
  }
  for (i = 0; i < r->values->count && !failed(r); i++) {
    r->column = &r->values->columns[i];
    if (r->column->ncalls > 0) {
      run_column(r, r->column);
    }
  }
}

/* ---- the run ------------------------------------------------------------- */

static void column_free(VdValues * v, Column * c) {
  gltang_program_release(c->program);
  gcu_allocator_free(v->alloc, c->calls);
  gcu_allocator_free(v->alloc, c->call_items);
  gcu_allocator_free(v->alloc, c->items);
  gcu_allocator_free(v->alloc, c->ends);
  gcu_allocator_free(&v->wiping, c->out.p);
}

void gdefcore_viewvalue_free(VdValues * values) {
  size_t i;
  if (values == NULL) {
    return;
  }
  for (i = 0; i < values->count; i++) {
    column_free(values, &values->columns[i]);
  }
  gcu_allocator_free(values->alloc, values->columns);
  gcu_allocator_free(values->alloc, values);
}

static VdValues * values_new(GDEFCORE_Catalog * catalog, size_t columns) {
  const GDEFCORE_Allocator * alloc = gdefcore_ent_catalog_allocator(catalog);
  VdValues * v = (VdValues *)gcu_allocator_calloc(alloc, 1, sizeof *v);
  if (v == NULL) {
    return NULL;
  }
  v->alloc = alloc;
  v->wiping = gcu_allocator_wiping_over(alloc);
  v->columns = (Column *)gcu_allocator_calloc(alloc,
      columns == 0 ? 1 : columns, sizeof *v->columns);
  if (v->columns == NULL) {
    gcu_allocator_free(alloc, v);
    return NULL;
  }
  return v;
}

static const Column * column_of(const VdValues * values, size_t field) {
  size_t i;
  for (i = 0; values != NULL && i < values->count; i++) {
    if (values->columns[i].field == field) {
      return &values->columns[i];
    }
  }
  return NULL;
}

size_t gdefcore_viewvalue_count(const VdValues * values, size_t field) {
  const Column * c = column_of(values, field);
  return c == NULL ? 0 : c->done;
}

int gdefcore_viewvalue_text(const VdValues * values, size_t field, size_t at,
    const char ** out, size_t * out_len) {
  const Column * c = column_of(values, field);
  size_t start;
  if (c == NULL || at >= c->done) {
    return 0;
  }
  start = at == 0 ? 0 : c->ends[at - 1];
  *out_len = c->ends[at] - start;
  *out = *out_len == 0 ? "" : c->out.p + start;
  return 1;
}

/* Run the columns of @p values, whose bodies are read, under @p contract. */
static GDEFCORE_Result execute(GDEFCORE_Catalog * catalog,
    const VdQuery * query, const VdRows * rows,
    const GDEFCORE_Contract * contract, VdValues * values, uint64_t fuel,
    VdValueFailure * failure) {
  Run r;
  GDEFCORE_Result rc;
  memset(&r, 0, sizeof r);
  r.catalog = catalog;
  r.q = query;
  r.rows = rows;
  r.values = values;
  r.failure = failure;
  r.rc = GDEFCORE_OK;
  rc = gdefcore_viewdraw_build_open(catalog, query, rows, &r.build);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_render_value_library_open(catalog, query->request, contract,
        make_cell, make_row, &r, &r.provider_failed, &r.library);
  }
  if (rc == GDEFCORE_OK) {
    plan(&r, fuel);
    rc = r.rc;
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_render_on_side_stack(on_side_stack, &r);
  }
  if (rc == GDEFCORE_OK) {
    rc = r.rc;
  }
  if (rc == GDEFCORE_OK) {
    switch (failure->why) {
    case VD_VALUE_FAILED:
      rc = GDEFCORE_ERR_FORMAT;
      break;
    case VD_VALUE_TOO_LARGE:
      rc = GDEFCORE_ERR_LIMIT;
      break;
    default:
      break;
    }
  }
  gdefcore_render_value_library_close(r.library);
  gdefcore_viewdraw_build_close(r.build);
  gcu_allocator_free(&values->wiping, r.printed.p);
  gcu_allocator_free(&values->wiping, r.segments);
  return rc;
}

static GDEFCORE_Result open_contract(GDEFCORE_Catalog * catalog,
    GDEFCORE_Contract ** out) {
  GDEFCORE_Result rc = gdefcore_template_contract_open(catalog, NULL, kKind,
      sizeof kKind - 1, out, NULL);
  return rc == GDEFCORE_OK || rc == GDEFCORE_ERR_OOM ? rc
                                                     : GDEFCORE_ERR_INVALID;
}

/* Whether @p body validates against the kind's contract as it is now: a
 * module that contributed a name it reads may have been disabled, and the name
 * would then print nothing. */
static GDEFCORE_Result valid(GDEFCORE_Catalog * catalog, const char * body,
    size_t body_len, int * out) {
  GDEFCORE_Template_Report * report = NULL;
  GDEFCORE_Result rc = gdefcore_template_validate(catalog, NULL, kKind,
      sizeof kKind - 1, body, body_len, &report);
  *out = 0;
  if (rc == GDEFCORE_OK) {
    *out = gdefcore_template_report_count(report) == 0;
    gdefcore_template_report_free(report);
  }
  return rc;
}

/* The stored template of column @p c, found and checked. */
static GDEFCORE_Result load(GDEFCORE_Catalog * catalog, const char * name,
    Column * c, VdValueFailure * failure) {
  char * kind = NULL;
  size_t kind_len = 0;
  int ok = 0;
  GDEFCORE_Result rc = gdefcore_render_template_load(catalog, name,
      strlen(name), &c->body, &c->body_len, &kind, &kind_len);
  if (rc == GDEFCORE_OK && (kind_len != sizeof kKind - 1 ||
                               memcmp(kind, kKind, kind_len) != 0)) {
    rc = GDEFCORE_ERR_INVALID;
  }
  gdefcore_text_free(catalog, kind);
  if (rc == GDEFCORE_ERR_INVALID) {
    failure->why = VD_VALUE_MISSING;
    failure->field = c->field;
    return rc;
  }
  if (rc == GDEFCORE_OK) {
    rc = valid(catalog, c->body, c->body_len, &ok);
  }
  if (rc == GDEFCORE_OK && !ok) {
    failure->why = VD_VALUE_FAILED;
    failure->field = c->field;
    rc = GDEFCORE_ERR_FORMAT;
  }
  return rc;
}

static int templated(const VdShown * shown) {
  return shown->value_template != NULL && shown->value_template[0] != '\0';
}

GDEFCORE_Result gdefcore_viewvalue_run(GDEFCORE_Catalog * catalog,
    const VdQuery * query, const VdRows * rows, uint64_t fuel, VdValues ** out,
    VdValueFailure * failure) {
  VdValues * values;
  GDEFCORE_Contract * contract = NULL;
  GDEFCORE_Result rc = GDEFCORE_OK;
  size_t count = 0;
  size_t f;
  size_t i;
  if (catalog == NULL || query == NULL || query->view == NULL ||
      rows == NULL || out == NULL || failure == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out = NULL;
  memset(failure, 0, sizeof *failure);
  for (f = 0; f < query->view->field_count; f++) {
    count += templated(&query->view->fields[f]);
  }
  values = values_new(catalog, count);
  if (values == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  if (count > 0) {
    if (query->request == NULL) {
      rc = GDEFCORE_ERR_INVALID;
    }
    if (rc == GDEFCORE_OK) {
      rc = open_contract(catalog, &contract);
      if (rc == GDEFCORE_ERR_INVALID) {
        failure->why = VD_VALUE_MISSING;
      }
    }
    for (f = 0; rc == GDEFCORE_OK && f < query->view->field_count; f++) {
      const VdShown * shown = &query->view->fields[f];
      Column * c = &values->columns[values->count];
      if (!templated(shown)) {
        continue;
      }
      c->field = f;
      values->count += 1;
      rc = load(catalog, shown->value_template, c, failure);
    }
    if (rc == GDEFCORE_OK) {
      rc = execute(catalog, query, rows, contract, values, fuel, failure);
    }
  }
  for (i = 0; i < values->count; i++) {
    gdefcore_text_free(catalog, values->columns[i].body);
    values->columns[i].body = NULL;
  }
  gdefcore_template_contract_close(contract);
  if (rc != GDEFCORE_OK) {
    gdefcore_viewvalue_free(values);
    return rc;
  }
  *out = values;
  return GDEFCORE_OK;
}

/* ---- the sample ---------------------------------------------------------- */

/* The made-up columns a sample is run over: a template is written for some
 * type of column, whole or item by item, and a sample cannot know which. */
enum {
  kText,
  kInteger,
  kBoolean,
  kDate,
  kEmpty,
  kList,
  kItem,
  kLocked,
  kSamples
};

static void sample_text(VdCell * cell, const char * text) {
  cell->value.type = GDEFSTOR_FIELD_TEXT;
  cell->value.bytes = (const uint8_t *)text;
  cell->value.len = strlen(text);
}

static void sample_number(VdCell * cell, int type, int64_t value) {
  cell->value.type = type;
  cell->value.integer = value;
}

/* One made-up column of one row, by @p which, run as a run's is. */
static GDEFCORE_Result sample_one(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_Contract * contract,
    const char * body, size_t body_len, uint64_t fuel, int which,
    VdValues ** out, VdValueFailure * failure) {
  static const VdPathStep one[] = {{"title", 0, 0, SIZE_MAX}};
  static const VdPathStep two[] = {
      {"tags", 1, 1, 1}, {"label", 0, 0, SIZE_MAX}};
  static const size_t record_nodes[] = {0, 1};
  const int list = which == kList || which == kItem;
  VdRowRecord base[] = {{0, "sample-row", "sample.type", 0}};
  VdRowRecord first[] = {{1, "sample-tag", "sample.tag", 0}};
  VdRowRecord second[] = {{1, "sample-tag-2", "sample.tag", 0}};
  GDEFCORE_ViewDef_Resolved view;
  VdShown shown;
  VdPath path;
  VdQuery query;
  VdRows rows;
  VdRow row[3];
  VdCell cells[3];
  VdValues * values;
  GDEFCORE_Result rc;
  size_t i;
  memset(failure, 0, sizeof *failure);
  *out = NULL;
  memset(&shown, 0, sizeof shown);
  shown.path = list ? "tags.label" : "title";
  shown.label = list ? "Tags" : "Title";
  shown.leaf.type = which == kInteger   ? GDEFSTOR_FIELD_INTEGER
                    : which == kBoolean ? GDEFSTOR_FIELD_BOOLEAN
                    : which == kDate    ? GDEFSTOR_FIELD_DATE
                                        : GDEFSTOR_FIELD_TEXT;
  shown.value_each = which == kItem;
  memset(&view, 0, sizeof view);
  view.name = "sample";
  view.fields = &shown;
  view.field_count = 1;
  path.steps = list ? two : one;
  path.count = list ? 2 : 1;
  memset(cells, 0, sizeof cells);
  memset(row, 0, sizeof row);
  for (i = 0; i < 3; i++) {
    row[i].cells = &cells[i];
    row[i].position = 1;
    row[i].record_count = 1;
  }
  row[0].records = base;
  row[1].records = first;
  row[2].records = second;
  for (i = 1; i < 3; i++) {
    row[i].node = 1;
    row[i].pair_count = 1;
    row[i].list_node[0] = 1;
    row[i].item[0] = i;
    row[i].list_total = 2;
  }
  switch (which) {
  case kText:
    sample_text(&cells[0], "Sample value");
    break;
  case kInteger:
    sample_number(&cells[0], GDEFSTOR_FIELD_INTEGER, 42);
    break;
  case kBoolean:
    sample_number(&cells[0], GDEFSTOR_FIELD_BOOLEAN, 1);
    break;
  case kDate:
    /* Days since 1970-01-01. */
    sample_number(&cells[0], GDEFSTOR_FIELD_DATE, 20000);
    break;
  case kList:
  case kItem:
    sample_text(&cells[1], "Sample item");
    sample_text(&cells[2], "Another item");
    break;
  case kLocked:
    cells[0].locked = 1;
    break;
  default:
    break;
  }
  memset(&rows, 0, sizeof rows);
  rows.rows = row;
  rows.count = list ? 3 : 1;
  rows.cell_count = 1;
  memset(&query, 0, sizeof query);
  query.view = &view;
  query.paths = &path;
  query.record_nodes = (size_t *)(uintptr_t)record_nodes;
  query.record_node_count = 2;
  query.request = request;
  values = values_new(catalog, 1);
  if (values == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  values->count = 1;
  values->columns[0].body = (char *)(uintptr_t)body;
  values->columns[0].body_len = body_len;
  rc = execute(catalog, &query, &rows, contract, values, fuel, failure);
  values->columns[0].body = NULL;
  if (rc != GDEFCORE_OK) {
    gdefcore_viewvalue_free(values);
    return rc;
  }
  *out = values;
  return GDEFCORE_OK;
}

static void say_text(Run * r, Text * t, const char * s) {
  (void)add(r, t, s, strlen(s));
}

GDEFCORE_Result gdefcore_viewvalue_sample(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * body, size_t body_len,
    uint64_t fuel, char ** out, size_t * out_len) {
  static const char * const labels[kSamples] = {"text: ", "integer: ",
      "boolean: ", "date: ", "empty: ", "list: ", "item by item: ",
      "locked: "};
  GDEFCORE_Contract * contract = NULL;
  GLTANG_Tree * tree = NULL;
  char * source = NULL;
  Text text = {NULL, 0, 0};
  Run say;
  VdValues * holder = NULL;
  GLTANG_ParseError error;
  int ok = 0;
  int which;
  GDEFCORE_Result rc = open_contract(catalog, &contract);
  memset(&say, 0, sizeof say);
  /* A body that does not parse is refused, as one of any kind is. */
  if (rc == GDEFCORE_OK) {
    rc = valid(catalog, body, body_len, &ok);
  }
  if (rc == GDEFCORE_OK && !ok) {
    source = (char *)gcu_allocator_malloc(
        gdefcore_ent_catalog_allocator(catalog), body_len + 1);
    if (source == NULL) {
      rc = GDEFCORE_ERR_OOM;
    } else {
      GLTANG_Result step;
      memcpy(source, body, body_len);
      source[body_len] = '\0';
      step = gltang_parse(source, GLTANG_PARSE_TEMPLATE, &error, &tree);
      if (step != GLTANG_OK) {
        rc = step == GLTANG_ERR_OOM ? GDEFCORE_ERR_OOM : GDEFCORE_ERR_FORMAT;
      }
      gltang_tree_destroy(tree);
      gcu_allocator_free(gdefcore_ent_catalog_allocator(catalog), source);
    }
  }
  if (rc == GDEFCORE_OK) {
    holder = values_new(catalog, 0);
    rc = holder == NULL ? GDEFCORE_ERR_OOM : GDEFCORE_OK;
    say.values = holder;
    say.rc = GDEFCORE_OK;
  }
  if (rc == GDEFCORE_OK) {
    say_text(&say, &text,
        "Each line is a made-up column, and its row holds that column alone. "
        "A line that fails says that a column of that shape would.\n");
    rc = say.rc;
  }
  for (which = 0; rc == GDEFCORE_OK && which < kSamples; which++) {
    VdValues * values = NULL;
    VdValueFailure failure;
    const char * why = NULL;
    const char * p = "";
    size_t n = 0;
    size_t i;
    size_t shown = 0;
    rc = sample_one(catalog, request, contract, body, body_len, fuel, which,
        &values, &failure);
    if (failure.why == VD_VALUE_FAILED) {
      why = "(fails on this sample: the template failed)";
    } else if (failure.why == VD_VALUE_TOO_LARGE) {
      why = "(fails on this sample: it passes a limit)";
    }
    if (why != NULL) {
      rc = GDEFCORE_OK;
    } else if (rc == GDEFCORE_OK && !ok) {
      why = "(an export would fail: the template does not validate)";
    }
    if (rc == GDEFCORE_OK) {
      say_text(&say, &text, labels[which]);
      for (i = 0; gdefcore_viewvalue_text(values, 0, i, &p, &n); i++) {
        if (i > 0) {
          say_text(&say, &text, ", ");
        }
        (void)add(&say, &text, p, n);
        shown += n;
      }
      if (why != NULL) {
        say_text(&say, &text, shown > 0 ? " " : "");
        say_text(&say, &text, why);
      }
      say_text(&say, &text, "\n");
      rc = say.rc;
    }
    gdefcore_viewvalue_free(values);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_text_dup(catalog, text.p, text.n, out);
    if (rc == GDEFCORE_OK) {
      *out_len = text.n;
    }
  }
  if (holder != NULL) {
    gcu_allocator_free(&holder->wiping, text.p);
    gdefcore_viewvalue_free(holder);
  }
  gdefcore_template_contract_close(contract);
  return rc;
}
