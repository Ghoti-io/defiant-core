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
 * What follows the fetch of a view's query (viewdef_query.h). The statement
 * has applied every rule a predicate can say; what is left is what only an
 * access callback decides: whether a governed field of a record is shown,
 * with the lists and records reached through it, and which actions a record
 * allows. Which base rows and list items there are was settled by the store.
 *
 * Callbacks are asked about a page's records in batches, never row by row:
 * the request's batch is set to the ids, and the answers are then asked one
 * by one from the memo that call filled.
 *
 * What is left sealed is then opened (gdefcore_viewdef_open()). Everything a
 * result holds is overwritten when it is freed.
 */

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-core/subject.h>

#include "../entity/entity_internal.h"
#include "viewdef_query.h"

#include <ghoti.io/cutil/allocator.h>
#include <ghoti.io/defiant-storage/model.h>
#include <ghoti.io/security/secret.h>

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

enum { kRefused = 0, kAllowed = 1 };

/* One allocation of a result, ahead of what it holds. */
typedef union Kept {
  union Kept * next;
  max_align_t align;
} Kept;

typedef struct Out {
  VdRows rows; /* first: what the caller holds */
  /* The catalog's allocator, overwriting each block as it is released: the
   * blocks hold what a personal value decrypts to. */
  GCU_Allocator alloc;
  Kept * blocks;
} Out;

/* One row of the result as it came. */
typedef struct In {
  GDEFSTOR_NestedRow at;
  size_t parent; /* the row it is under; SIZE_MAX for a base row */
  int hidden;
  uint32_t actions;
  int has_actions;
  size_t * locked;
  size_t locked_count;
} In;

/* A question for a callback: about @p id, the answer to go to @p answer. */
typedef struct Ask {
  const char * id;
  uint8_t * answer; /* set to 1 when allowed */
  uint32_t * bits;  /* or this bit of an action mask set */
  uint32_t bit;
} Ask;

typedef struct Fetch {
  GDEFCORE_Catalog * catalog;
  const VdQuery * q;
  const GDEFSTOR_NestedResult * result;
  Out * out;
  In * in;
  size_t n;
  size_t * holder; /* for each query node, the list node whose rows hold it */
  size_t * resolved; /* for each listed query node, its resolved node */
  uint8_t * ok;      /* rows by guards */
  Ask * asks;
  size_t ask_count;
  GDEFCORE_Result rc;
} Fetch;

/* A zeroed block of the result's, or NULL. */
static void * block(Out * out, size_t size) {
  Kept * b = (Kept *)gcu_allocator_calloc(&out->alloc, 1, sizeof *b + size);
  if (b == NULL) {
    return NULL;
  }
  b->next = out->blocks;
  out->blocks = b;
  return b + 1;
}

static void * keep(Fetch * f, size_t size) {
  void * b = block(f->out, size);
  if (b == NULL) {
    f->rc = GDEFCORE_ERR_OOM;
  }
  return b;
}

static GDEFSTOR_NestedValue value_at(Fetch * f, size_t row, size_t column) {
  GDEFSTOR_NestedValue v;
  memset(&v, 0, sizeof v);
  v.size = sizeof v;
  if (column != SIZE_MAX &&
      gdefstor_nested_result_value(f->result, row, column, &v) !=
          GDEFSTOR_OK) {
    f->rc = GDEFCORE_ERR_INTERNAL;
  }
  return v;
}

static int is_true(Fetch * f, size_t row, size_t column) {
  GDEFSTOR_NestedValue v = value_at(f, row, column);
  return v.value.type != 0 && v.value.integer != 0;
}

/* The row at or above @p row whose list is @p list, or SIZE_MAX. */
static size_t row_of(const Fetch * f, size_t row, size_t list) {
  while (row != SIZE_MAX && f->in[row].at.node != list) {
    row = f->in[row].parent;
  }
  return row;
}

/* Which target of record node @p at the record of @p row is. */
static size_t target_of(Fetch * f, size_t row, size_t at) {
  const GDEFSTOR_NestedNode * node = &f->q->query.nodes[at];
  GDEFSTOR_NestedValue v;
  size_t i;
  if (f->q->type_col[at] == SIZE_MAX) {
    return 0;
  }
  v = value_at(f, row, f->q->type_col[at]);
  for (i = 0; v.value.type != 0 && i < node->target_count; i++) {
    if (node->targets[i].type_len == v.value.len &&
        memcmp(node->targets[i].type, v.value.bytes, v.value.len) == 0) {
      return i;
    }
  }
  return 0;
}

/* The id of the record of node @p at in @p row, or NULL when it has none. */
static const char * id_of(Fetch * f, size_t row, size_t at) {
  GDEFSTOR_NestedValue v = value_at(f, row, f->q->id_col[at]);
  char * id;
  if (v.value.type == 0) {
    return NULL;
  }
  id = (char *)keep(f, v.value.len + 1);
  if (id != NULL) {
    memcpy(id, v.value.bytes, v.value.len);
  }
  return id;
}

static int by_id(const void * a, const void * b) {
  return strcmp(((const Ask *)a)->id, ((const Ask *)b)->id);
}

/* Ask the collected questions, all of one type, action and path. */
static void ask_all(Fetch * f, const char * type, size_t type_len,
    const char * action, const char * path, size_t path_len) {
  const char * ids[GDEFCORE_CALLBACK_BATCH_MAX];
  size_t at = 0;
  if (f->ask_count == 0) {
    return;
  }
  qsort(f->asks, f->ask_count, sizeof *f->asks, by_id);
  while (f->rc == GDEFCORE_OK && at < f->ask_count) {
    size_t end = at;
    size_t count = 0;
    size_t i;
    int allowed = 0;
    while (end < f->ask_count) {
      int same = count > 0 && strcmp(ids[count - 1], f->asks[end].id) == 0;
      if (!same) {
        if (count == GDEFCORE_CALLBACK_BATCH_MAX) {
          break;
        }
        ids[count++] = f->asks[end].id;
      }
      end++;
    }
    f->rc = gdefcore_request_set_batch(f->q->request, type, type_len, ids,
        count);
    for (i = at; f->rc == GDEFCORE_OK && i < end; i++) {
      const Ask * a = &f->asks[i];
      if (i == at || strcmp(a->id, f->asks[i - 1].id) != 0) {
        allowed = gdefcore_view_access_ask(f->q->access, type, type_len,
            action, strlen(action), path, path_len, a->id);
      }
      if (allowed && a->answer != NULL) {
        *a->answer = kAllowed;
      } else if (allowed) {
        *a->bits |= a->bit;
      }
    }
    at = end;
  }
  f->ask_count = 0;
}

/* Every guard of every row that holds its record. */
static void decide_guards(Fetch * f) {
  size_t g;
  size_t r;
  size_t t;
  for (g = 0; f->rc == GDEFCORE_OK && g < f->q->guard_count; g++) {
    const VdGuard * guard = &f->q->guards[g];
    const GDEFSTOR_NestedNode * node = &f->q->query.nodes[guard->record];
    size_t list = f->holder[guard->record];
    for (t = 0; f->rc == GDEFCORE_OK && t < node->target_count; t++) {
      for (r = 0; f->rc == GDEFCORE_OK && r < f->n; r++) {
        uint8_t * ok = &f->ok[r * f->q->guard_count + g];
        const char * id;
        if (f->in[r].at.node != list || target_of(f, r, guard->record) != t) {
          continue;
        }
        id = id_of(f, r, guard->record);
        /* A record that is not there gives nothing to decide. */
        if (id == NULL || !guard->governed[t] ||
            is_true(f, r, guard->held_col)) {
          *ok = kAllowed;
        } else if (guard->callback[t] && is_true(f, r, guard->ceiling_col)) {
          Ask * a = &f->asks[f->ask_count++];
          a->id = id;
          a->answer = ok;
          a->bits = NULL;
          a->bit = 0;
        }
      }
      ask_all(f, node->targets[t].type, node->targets[t].type_len, "read",
          guard->path, guard->path_len);
    }
  }
}

static void decide_actions(Fetch * f) {
  size_t i;
  size_t a;
  size_t r;
  size_t t;
  for (i = 0; f->rc == GDEFCORE_OK && i < f->q->record_count; i++) {
    const VdRecord * rec = &f->q->records[i];
    const GDEFSTOR_NestedNode * node = &f->q->query.nodes[rec->node];
    size_t list = f->holder[rec->node];
    for (a = 0; f->rc == GDEFCORE_OK && a < f->q->action_count; a++) {
      const char * action = f->q->actions[a];
      for (t = 0; f->rc == GDEFCORE_OK && t < node->target_count; t++) {
        for (r = 0; f->rc == GDEFCORE_OK && r < f->n; r++) {
          const char * id;
          if (f->in[r].at.node != list ||
              target_of(f, r, rec->node) != t) {
            continue;
          }
          f->in[r].has_actions = 1;
          if (is_true(f, r, rec->held_col[a])) {
            f->in[r].actions |= (uint32_t)1 << a;
            continue;
          }
          if (!rec->callback[a][t] || !is_true(f, r, rec->ceiling_col[a])) {
            continue;
          }
          id = id_of(f, r, rec->node);
          if (id != NULL) {
            Ask * ask = &f->asks[f->ask_count++];
            ask->id = id;
            ask->answer = NULL;
            ask->bits = &f->in[r].actions;
            ask->bit = (uint32_t)1 << a;
          }
        }
        ask_all(f, node->targets[t].type, node->targets[t].type_len, action,
            NULL, 0);
      }
    }
  }
}

/* The guard of @p set that refuses what @p row reads, or NULL; @p out_locks
 * says whether it marks what it takes. */
static const VdGuard * refused(Fetch * f, size_t row, const VdGuards * set,
    int * out_locks) {
  size_t i;
  for (i = 0; i < set->count; i++) {
    size_t g = set->at[i];
    const VdGuard * guard = &f->q->guards[g];
    size_t at = row_of(f, row, f->holder[guard->record]);
    if (at == SIZE_MAX ||
        f->ok[at * f->q->guard_count + g] != kAllowed) {
      *out_locks = at != SIZE_MAX &&
                   guard->locks[target_of(f, at, guard->record)];
      return guard;
    }
  }
  return NULL;
}

/* Which list items a refused field takes with it. */
static void hide_rows(Fetch * f) {
  const GDEFSTOR_NestedNode * nodes = f->q->query.nodes;
  size_t r;
  for (r = 0; f->rc == GDEFCORE_OK && r < f->n; r++) {
    In * in = &f->in[r];
    size_t above;
    size_t m;
    int locks = 0;
    if (in->at.node == 0) {
      continue;
    }
    if (f->in[in->parent].hidden) {
      in->hidden = 1;
      continue;
    }
    above = f->in[in->parent].at.node;
    for (m = in->at.node; m != above && !in->hidden; m = nodes[m].parent) {
      if (refused(f, in->parent, &f->q->node_guards[m], &locks) != NULL) {
        In * parent = &f->in[in->parent];
        size_t list = f->resolved[in->at.node];
        size_t i;
        in->hidden = 1;
        for (i = 0; i < parent->locked_count; i++) {
          locks = locks && parent->locked[i] != list;
        }
        if (locks) {
          if (parent->locked == NULL) {
            parent->locked = (size_t *)keep(f,
                f->q->query.node_count * sizeof *parent->locked);
          }
          if (parent->locked != NULL) {
            parent->locked[parent->locked_count++] = list;
          }
        }
      }
    }
  }
}

/* A copy of @p n bytes, NUL-terminated. */
static const void * copy_bytes(Fetch * f, const void * p, size_t n) {
  uint8_t * out = (uint8_t *)keep(f, n + 1);
  if (out != NULL && n > 0) {
    memcpy(out, p, n);
  }
  return out;
}

/* Whether a refusal stands on the way from @p node up to the rows of @p list:
 * the outermost decides what is under it, and *out_locked says whether that is
 * marked, which takes a reference that opted in and had a value. */
static int under_refused(Fetch * f, size_t row, size_t node, size_t list,
    int * out_locked) {
  size_t first = SIZE_MAX;
  int marks = 0;
  size_t m;
  *out_locked = 0;
  for (m = node; m != list; m = f->q->query.nodes[m].parent) {
    int locks = 0;
    if (refused(f, row, &f->q->node_guards[m], &locks) != NULL) {
      first = m;
      marks = locks;
    }
  }
  if (first == SIZE_MAX) {
    return 0;
  }
  *out_locked = marks && value_at(f, row, f->q->id_col[first]).value.type != 0;
  return 1;
}

/* The records @p row holds. */
static void records_of(Fetch * f, size_t row, VdRow * out) {
  const VdQuery * q = f->q;
  size_t list = f->in[row].at.node;
  VdRowRecord * records = (VdRowRecord *)keep(f,
      (q->record_node_count + 1) * sizeof *records);
  size_t i;
  if (records == NULL) {
    return;
  }
  out->records = records;
  for (i = 0; f->rc == GDEFCORE_OK && i < q->record_node_count; i++) {
    size_t node = q->record_nodes[i];
    const GDEFSTOR_NestedNode * n = &q->query.nodes[node];
    VdRowRecord * r;
    if (f->holder[node] != list) {
      continue;
    }
    r = &records[out->record_count++];
    r->node = node;
    if (under_refused(f, row, node, list, &r->locked)) {
      continue;
    }
    r->id = id_of(f, row, node);
    if (r->id != NULL) {
      size_t t = target_of(f, row, node);
      r->type = (const char *)copy_bytes(f, n->targets[t].type,
          n->targets[t].type_len);
    }
  }
}

/* The marked lists of @p row, those under a refused record included: that
 * record's refusal decides them, whatever the lists held. */
static void locked_lists(Fetch * f, size_t row, VdRow * out) {
  const VdQuery * q = f->q;
  const In * in = &f->in[row];
  size_t list = in->at.node;
  size_t * locked = (size_t *)keep(f,
      (q->query.node_count + 1) * sizeof *locked);
  size_t m;
  if (locked == NULL) {
    return;
  }
  out->locked = locked;
  for (m = 1; m < q->query.node_count; m++) {
    size_t parent = q->query.nodes[m].parent;
    size_t i;
    int marked = 0;
    int under = 0;
    if (!q->query.nodes[m].listed || f->holder[parent] != list) {
      continue;
    }
    for (i = 0; i < in->locked_count; i++) {
      marked |= in->locked[i] == f->resolved[m];
    }
    if (under_refused(f, row, parent, list, &under)) {
      marked = under;
    }
    if (marked) {
      locked[out->locked_count++] = f->resolved[m];
    }
  }
}

static void cell_of(Fetch * f, size_t row, size_t field, VdCell * out) {
  const VdQuery * q = f->q;
  size_t column = q->column_of[field];
  size_t list = f->in[row].at.node;
  size_t node = q->query.columns[column].operand.node;
  GDEFSTOR_NestedValue v;
  int locks = 0;
  if (f->holder[node] != list) {
    return;
  }
  /* A record reached through a refused reference shows nothing of itself, not
   * even which of its values are empty. */
  if (under_refused(f, row, node, list, &locks)) {
    out->locked = locks;
    return;
  }
  v = value_at(f, row, column);
  if (v.value.type == 0) {
    return;
  }
  if (refused(f, row, &q->column_guards[field], &locks) != NULL) {
    out->locked = locks;
    return;
  }
  if (q->column_blank[field]) {
    return;
  }
  out->value = v.value;
  if (v.value.bytes != NULL) {
    out->value.bytes =
        (const uint8_t *)copy_bytes(f, v.value.bytes, v.value.len);
  }
  if (v.value.subject != NULL) {
    out->value.subject = (const uint8_t *)copy_bytes(f, v.value.subject,
        v.value.subject_len);
  }
  if (v.language != NULL && v.language_len > 0) {
    out->language = (const char *)copy_bytes(f, v.language, v.language_len);
    out->language_len = v.language_len;
  }
}

static void yield(Fetch * f) {
  const VdQuery * q = f->q;
  size_t fields = q->view->field_count;
  size_t shown = 0;
  size_t r;
  VdRow * rows;
  VdCell * cells;
  for (r = 0; r < f->n; r++) {
    shown += !f->in[r].hidden;
  }
  rows = (VdRow *)keep(f, (shown + 1) * sizeof *rows);
  cells = (VdCell *)keep(f, (shown * fields + 1) * sizeof *cells);
  if (rows == NULL || cells == NULL) {
    return;
  }
  f->out->rows.rows = rows;
  f->out->rows.cell_count = fields;
  for (r = 0; f->rc == GDEFCORE_OK && r < f->n; r++) {
    const In * in = &f->in[r];
    VdRow * row;
    size_t i;
    if (in->hidden) {
      continue;
    }
    row = &rows[f->out->rows.count];
    row->node = in->at.node == 0 ? 0 : f->resolved[in->at.node];
    row->position = in->at.position;
    row->pair_count = in->at.pair_count;
    for (i = 0; i < in->at.pair_count; i++) {
      row->list_node[i] = f->resolved[in->at.list_node[i]];
      row->item[i] = in->at.item[i];
    }
    row->list_total = in->at.list_total;
    row->has_actions = in->has_actions;
    row->actions = in->actions;
    locked_lists(f, r, row);
    records_of(f, r, row);
    row->cells = cells + f->out->rows.count * fields;
    for (i = 0; f->rc == GDEFCORE_OK && i < fields; i++) {
      cell_of(f, r, i, &cells[f->out->rows.count * fields + i]);
    }
    f->out->rows.count += 1;
  }
}

/* Wipe every value of the result, which is about to be freed: what was taken
 * out of it must not be left in memory. */
static void wipe(Fetch * f) {
  size_t r;
  size_t c;
  for (r = 0; r < f->n; r++) {
    for (c = 0; c < f->q->query.column_count; c++) {
      GDEFSTOR_NestedValue v;
      memset(&v, 0, sizeof v);
      v.size = sizeof v;
      if (gdefstor_nested_result_value(f->result, r, c, &v) == GDEFSTOR_OK &&
          v.value.bytes != NULL && v.value.len > 0) {
        gsec_wipe((void *)(uintptr_t)v.value.bytes, v.value.len);
      }
    }
  }
}

/* The rows as they came, each with the row it is under, and what each query
 * node's rows are. */
static void read_rows(Fetch * f) {
  const VdQuery * q = f->q;
  const GDEFSTOR_NestedNode * nodes = q->query.nodes;
  size_t * last;
  size_t i;
  size_t r;
  f->holder = (size_t *)keep(f, q->query.node_count * sizeof *f->holder);
  f->resolved = (size_t *)keep(f, q->query.node_count * sizeof *f->resolved);
  last = (size_t *)keep(f, q->query.node_count * sizeof *last);
  f->in = (In *)keep(f, (f->n + 1) * sizeof *f->in);
  if (f->rc != GDEFCORE_OK) {
    return;
  }
  for (i = 0; i < q->query.node_count; i++) {
    f->holder[i] = i == 0 || nodes[i].listed ? i : f->holder[nodes[i].parent];
    last[i] = SIZE_MAX;
  }
  for (i = 0; i < q->view->node_count; i++) {
    if (nodes[q->node_of[i]].listed) {
      f->resolved[q->node_of[i]] = i;
    }
  }
  for (r = 0; r < f->n; r++) {
    In * in = &f->in[r];
    in->at.size = sizeof in->at;
    if (gdefstor_nested_result_row(f->result, r, &in->at) != GDEFSTOR_OK) {
      f->rc = GDEFCORE_ERR_INTERNAL;
      return;
    }
    in->parent = in->at.node == 0 ? SIZE_MAX
                                  : last[f->holder[nodes[in->at.node].parent]];
    if (in->at.node != 0 && in->parent == SIZE_MAX) {
      f->rc = GDEFCORE_ERR_INTERNAL;
      return;
    }
    last[in->at.node] = r;
  }
}

GDEFCORE_Result gdefcore_viewdef_fetched(GDEFCORE_Catalog * catalog,
    const VdQuery * query, GDEFSTOR_NestedResult * result, VdRows ** out) {
  Fetch f;
  GCU_Allocator wiping;
  if (catalog == NULL || query == NULL || result == NULL || out == NULL) {
    gdefstor_nested_result_free(result);
    return GDEFCORE_ERR_INVALID;
  }
  *out = NULL;
  gdefcore_access_versions_drop(query->request);
  memset(&f, 0, sizeof f);
  f.catalog = catalog;
  f.q = query;
  f.result = result;
  f.n = gdefstor_nested_result_rows(result);
  wiping = gcu_allocator_wiping_over(catalog->alloc);
  f.out = (Out *)gcu_allocator_calloc(&wiping, 1, sizeof *f.out);
  if (f.out == NULL) {
    f.rc = GDEFCORE_ERR_OOM;
  } else {
    f.out->alloc = wiping;
    f.out->rows.memory = f.out;
    f.out->rows.has_total =
        gdefstor_nested_result_total(result, &f.out->rows.total);
    read_rows(&f);
  }
  if (f.rc == GDEFCORE_OK) {
    f.ok = (uint8_t *)keep(&f, f.n * query->guard_count + 1);
    f.asks = (Ask *)keep(&f, (f.n + 1) * sizeof *f.asks);
  }
  if (f.rc == GDEFCORE_OK) {
    decide_guards(&f);
  }
  if (f.rc == GDEFCORE_OK) {
    decide_actions(&f);
  }
  if (f.rc == GDEFCORE_OK) {
    hide_rows(&f);
  }
  if (f.rc == GDEFCORE_OK) {
    yield(&f);
  }
  wipe(&f);
  gdefstor_nested_result_free(result);
  if (f.rc != GDEFCORE_OK) {
    gdefcore_viewdef_rows_free(catalog, f.out == NULL ? NULL : &f.out->rows);
    return f.rc;
  }
  *out = &f.out->rows;
  return GDEFCORE_OK;
}

/* Nothing of a personal value for a reader with no key to it. */
static void empty_cell(VdCell * cell) {
  memset(&cell->value, 0, sizeof cell->value);
  cell->language = NULL;
  cell->language_len = 0;
}

/* The plaintext of sealed @p cell of shown field @p field, into the result. */
static GDEFCORE_Result open_cell(GDEFCORE_Subjects * subjects,
    const VdQuery * query, Out * out, size_t field, VdCell * cell) {
  const VdLeaf * leaf = &query->view->fields[field].leaf;
  /* The path of the field in its record's type, which the value was sealed
   * under; a list's own item is named by the list's field. */
  const char * path = leaf->field[0] != '\0'
      ? leaf->field
      : query->view->nodes[leaf->node].field;
  const char * subject = (const char *)cell->value.subject;
  size_t subject_len = cell->value.subject_len;
  char * plain = NULL;
  uint8_t * copy;
  size_t len = 0;
  int erased = 0;
  GDEFCORE_Result rc;
  if (subject == NULL || subject_len == 0 || cell->value.bytes == NULL) {
    return GDEFCORE_ERR_CORRUPT; /* a personal value is never stored without */
  }
  rc = gdefcore_subject_open_value(subjects, subject, subject_len, path,
      strlen(path), (const char *)cell->value.bytes, cell->value.len, &plain,
      &len, &erased);
  if (rc != GDEFCORE_OK) {
    /* The stored value or the key store is wrong, not the reader's question. */
    return rc == GDEFCORE_ERR_INVALID ? GDEFCORE_ERR_CORRUPT : rc;
  }
  copy = (uint8_t *)block(out, len + 1);
  if (copy != NULL && len > 0) {
    memcpy(copy, plain, len);
  }
  if (plain != NULL && len > 0) {
    gsec_wipe(plain, len);
  }
  gdefcore_subject_free(subjects, plain);
  if (copy == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  if (!erased) {
    rc = gdefcore_request_record_subject(query->request, subject,
        subject_len);
  }
  memset(&cell->value, 0, sizeof cell->value);
  cell->value.type = GDEFSTOR_FIELD_TEXT;
  cell->value.bytes = copy;
  cell->value.len = len;
  return rc;
}

GDEFCORE_Result gdefcore_viewdef_open(GDEFCORE_Catalog * catalog,
    const VdQuery * query, VdRows * rows) {
  GDEFCORE_Subjects * subjects;
  GDEFCORE_Result rc = GDEFCORE_OK;
  size_t r;
  size_t i;
  if (catalog == NULL || query == NULL || query->request == NULL ||
      rows == NULL || rows->memory == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  subjects = gdefcore_catalog_subjects(catalog);
  for (r = 0; rc == GDEFCORE_OK && r < rows->count; r++) {
    VdCell * cells = (VdCell *)(uintptr_t)rows->rows[r].cells;
    for (i = 0; rc == GDEFCORE_OK && i < rows->cell_count; i++) {
      const VdLeaf * leaf = &query->view->fields[i].leaf;
      VdCell * cell = &cells[i];
      /* A value of a personal field with no subject beside it is wrong, and
       * is not passed on as it is. */
      if (cell->value.type == 0 ||
          (cell->value.subject == NULL &&
              !(leaf->personal && leaf->fact == kFactNone))) {
        continue;
      }
      if (subjects == NULL) {
        empty_cell(cell);
      } else {
        rc = open_cell(subjects, query, (Out *)rows->memory, i, cell);
      }
    }
  }
  return rc;
}

void gdefcore_viewdef_rows_free(GDEFCORE_Catalog * catalog, VdRows * rows) {
  GCU_Allocator alloc;
  Out * out;
  (void)catalog;
  if (rows == NULL) {
    return;
  }
  out = (Out *)rows->memory;
  alloc = out->alloc;
  while (out->blocks != NULL) {
    Kept * next = out->blocks->next;
    gcu_allocator_free(&alloc, out->blocks);
    out->blocks = next;
  }
  gcu_allocator_free(&alloc, out);
}
