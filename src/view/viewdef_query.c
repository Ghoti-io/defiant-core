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
 * A resolved view lowered to a nested query (viewdef_query.h). Each resolved
 * node is a node of the query. A reference a definition reads as a value is
 * read as the record it names (a FOLLOW node's ENTITY), so that a record that
 * is not there gives its id to nothing: not a column, a filter, a trim or a
 * sort; a list of references drops the item.
 *
 * A prepared run adds the reader's access rules (access_view.h): which
 * records each target of each record node may be, a condition on every field
 * a node reads where a grant decides it, publication on every record node but
 * the base, and hidden columns for what only a callback decides, which
 * viewdef_access.c answers after the fetch.
 */

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/access.h>
#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-core/relation.h>
#include <ghoti.io/defiant-core/viewdef.h>
#include <ghoti.io/defiant-storage/model.h>

#include "../condition/condition_view.h"
#include "../entity/entity_internal.h"
#include "viewdef_query.h"

#include <ghoti.io/cutil/allocator.h>

#include <stdio.h>
#include <string.h>

/* The action a run that writes a file needs. */
static const char kExport[] = "export";

/* A list's cap where neither the definition nor the caller gives one. */
enum { kDefaultCap = 100 };

/* What the lowering keeps of one query node while it may still grow. */
typedef struct Made {
  GDEFSTOR_NestedTarget * targets;
  GDEFSTOR_NestedCondition * conditions[GDEFSTOR_NESTED_MAX_TARGETS];
  size_t cap[GDEFSTOR_NESTED_MAX_TARGETS];
} Made;

/* The test predicates of one guard, one per target of its record. */
typedef struct GuardTests {
  const GDEFSTOR_QueryNode ** held;
  const GDEFSTOR_QueryNode ** ceiling;
} GuardTests;

typedef struct Lower {
  const GDEFCORE_ViewDef_Resolved * v;
  const VdRequest * q;
  VdQuery * out;
  GDEFCORE_Plan * plan;
  VdBound bound;
  GDEFSTOR_NestedNode * nodes; /* room for GDEFSTOR_NESTED_MAX_NODES */
  size_t node_count;
  GDEFCORE_Result rc;
  /* The condition being compiled, and the filter that gives its `$name`s. */
  const VdCond * cond;
  const VdFilter * filter;
  GDEFCORE_View_Access * access; /* NULL: no access rules */
  /* With no access rules, measuring: the callbacks a run would ask, so that
   * the query has the columns a run's has. */
  const GDEFCORE_Module_Declared_Callback ** callbacks;
  size_t callback_count;
  Made * made;
  GuardTests * guard_tests;
  size_t guard_cap;
  GDEFSTOR_NestedColumn * columns; /* room for the port's most */
  size_t column_count;
  /* For each node: its records have no row rules, and need no publication
   * (VdNode). */
  uint8_t unchecked[GDEFSTOR_NESTED_MAX_NODES];
  uint8_t unpublished[GDEFSTOR_NESTED_MAX_NODES];
} Lower;

static void * mem(Lower * l, size_t size) {
  void * p = gdefcore_plan_memory(l->plan, size == 0 ? 1 : size);
  if (p == NULL) {
    l->rc = GDEFCORE_ERR_OOM;
    return NULL;
  }
  memset(p, 0, size);
  return p;
}

/* A new node, or SIZE_MAX. */
static size_t add_node(Lower * l, int kind, size_t parent,
    const char * field) {
  GDEFSTOR_NestedNode * n;
  if (l->node_count >= GDEFSTOR_NESTED_MAX_NODES) {
    l->rc = GDEFCORE_ERR_LIMIT;
    return SIZE_MAX;
  }
  n = &l->nodes[l->node_count];
  memset(n, 0, sizeof *n);
  n->size = sizeof *n;
  n->kind = kind;
  n->parent = parent;
  if (field != NULL && field[0] != '\0') {
    n->field = field;
    n->field_len = strlen(field);
  }
  return l->node_count++;
}

static void set_targets(Lower * l, size_t node, const char * const * types,
    size_t count) {
  GDEFSTOR_NestedTarget * t =
      (GDEFSTOR_NestedTarget *)mem(l, count * sizeof *t);
  size_t i;
  if (t == NULL) {
    return;
  }
  for (i = 0; i < count; i++) {
    t[i].size = sizeof t[i];
    t[i].type = types[i];
    t[i].type_len = strlen(types[i]);
  }
  l->made[node].targets = t;
  l->nodes[node].targets = t;
  l->nodes[node].target_count = count;
}

/* ---- what a node reads --------------------------------------------------- */

/* The record node that holds what node @p at reads. */
static size_t record_of(const Lower * l, size_t at) {
  while (l->nodes[at].kind == GDEFSTOR_NESTED_ITEMS) {
    at = l->nodes[at].parent;
  }
  return at;
}

/* Add @p when on @p path to target @p t of record node @p at, once. */
static void add_condition(Lower * l, size_t at, size_t t, const char * path,
    size_t len, const GDEFSTOR_QueryNode * when) {
  Made * m = &l->made[at];
  GDEFSTOR_NestedTarget * target = &m->targets[t];
  GDEFSTOR_NestedCondition * c;
  char * copy;
  size_t i;
  for (i = 0; i < target->condition_count; i++) {
    if (target->conditions[i].field_len == len &&
        memcmp(target->conditions[i].field, path, len) == 0) {
      return;
    }
  }
  if (target->condition_count == m->cap[t]) {
    size_t cap = m->cap[t] == 0 ? 4 : m->cap[t] * 2;
    c = (GDEFSTOR_NestedCondition *)mem(l, cap * sizeof *c);
    if (c == NULL) {
      return;
    }
    if (target->condition_count > 0) {
      memcpy(c, m->conditions[t], target->condition_count * sizeof *c);
    }
    m->conditions[t] = c;
    m->cap[t] = cap;
    target->conditions = c;
  }
  copy = (char *)mem(l, len + 1);
  if (copy == NULL) {
    return;
  }
  memcpy(copy, path, len);
  c = &m->conditions[t][target->condition_count++];
  c->size = sizeof *c;
  c->field = copy;
  c->field_len = len;
  c->when = when;
}

/* Put guard @p g on @p into, once. */
static void add_guard_to(Lower * l, VdGuards * into, size_t g) {
  size_t i;
  for (i = 0; i < into->count; i++) {
    if (into->at[i] == g) {
      return;
    }
  }
  if (into->count == into->cap) {
    size_t cap = into->cap == 0 ? 4 : into->cap * 2;
    size_t * grown = (size_t *)mem(l, cap * sizeof *grown);
    if (grown == NULL) {
      return;
    }
    if (into->count > 0) {
      memcpy(grown, into->at, into->count * sizeof *grown);
    }
    into->at = grown;
    into->cap = cap;
  }
  into->at[into->count++] = g;
}

/* The guard of @p path at record node @p at, made if there is none; SIZE_MAX
 * on a failure. */
static size_t guard_for(Lower * l, size_t at, const char * path, size_t len) {
  VdQuery * out = l->out;
  VdGuard * g;
  GuardTests * t;
  char * copy;
  size_t count = l->nodes[at].target_count;
  size_t i;
  for (i = 0; i < out->guard_count; i++) {
    g = &out->guards[i];
    if (g->record == at && g->path_len == len &&
        memcmp(g->path, path, len) == 0) {
      return i;
    }
  }
  if (out->guard_count == l->guard_cap) {
    size_t cap = l->guard_cap == 0 ? 8 : l->guard_cap * 2;
    VdGuard * guards = (VdGuard *)mem(l, cap * sizeof *guards);
    GuardTests * tests = (GuardTests *)mem(l, cap * sizeof *tests);
    if (guards == NULL || tests == NULL) {
      return SIZE_MAX;
    }
    if (out->guard_count > 0) {
      memcpy(guards, out->guards, out->guard_count * sizeof *guards);
      memcpy(tests, l->guard_tests, out->guard_count * sizeof *tests);
    }
    out->guards = guards;
    l->guard_tests = tests;
    l->guard_cap = cap;
  }
  g = &out->guards[out->guard_count];
  t = &l->guard_tests[out->guard_count];
  copy = (char *)mem(l, len + 1);
  t->held = (const GDEFSTOR_QueryNode **)mem(l, count * sizeof *t->held);
  t->ceiling = (const GDEFSTOR_QueryNode **)mem(l, count * sizeof *t->ceiling);
  if (copy == NULL || t->held == NULL || t->ceiling == NULL) {
    return SIZE_MAX;
  }
  memcpy(copy, path, len);
  g->record = at;
  g->path = copy;
  g->path_len = len;
  g->held_col = SIZE_MAX;
  g->ceiling_col = SIZE_MAX;
  for (i = 0; i < count; i++) {
    t->held[i] = gdefcore_plan_constant(l->plan, 1);
    t->ceiling[i] = t->held[i];
    if (t->held[i] == NULL) {
      l->rc = GDEFCORE_ERR_OOM;
      return SIZE_MAX;
    }
  }
  return out->guard_count++;
}

/* Whether a callback a run would ask governs the first @p len bytes of
 * @p path of @p target; *out_locks says whether it marks what it takes. */
static int measured_governed(const Lower * l,
    const GDEFSTOR_NestedTarget * target, const char * path, size_t len,
    int * out_locks) {
  int governed = 0;
  size_t i;
  *out_locks = 0;
  for (i = 0; i < l->callback_count; i++) {
    const GDEFCORE_Module_Declared_Callback * c = l->callbacks[i];
    if (c->scope == GDEFCORE_CALLBACK_FIELD &&
        c->type_name_len == target->type_len &&
        memcmp(c->type_name, target->type, target->type_len) == 0 &&
        c->field_len == len && memcmp(c->field, path, len) == 0) {
      governed = 1;
      *out_locks |= (c->flags & GDEFCORE_CALLBACK_LOCKED) != 0;
    }
  }
  return governed;
}

/* How many operations of @p target callbacks decide, each permission once. */
static size_t measured_operations(const Lower * l,
    const GDEFSTOR_NestedTarget * target) {
  size_t n = 0;
  size_t i;
  size_t k;
  for (i = 0; i < l->callback_count; i++) {
    const GDEFCORE_Module_Declared_Callback * c = l->callbacks[i];
    int seen = 0;
    if (c->scope != GDEFCORE_CALLBACK_OPERATION ||
        c->type_name_len != target->type_len ||
        memcmp(c->type_name, target->type, target->type_len) != 0) {
      continue;
    }
    for (k = 0; k < i; k++) {
      const GDEFCORE_Module_Declared_Callback * o = l->callbacks[k];
      seen |= o->scope == c->scope && o->type_name_len == c->type_name_len &&
              memcmp(o->type_name, c->type_name, c->type_name_len) == 0 &&
              o->permission_len == c->permission_len &&
              memcmp(o->permission, c->permission, c->permission_len) == 0;
    }
    n += !seen;
  }
  return n;
}

/* Node @p at reads @p path of its record: the field conditions of every
 * group on the way and of the field, on each type of the record that holds
 * them. A level a callback governs takes no condition; it is put on @p guards
 * (NULL: what reads it can never be governed). A level of @p lift bytes or
 * more has its checks off: no condition, and no callback is asked. */
static void reads(Lower * l, size_t at, const char * path, size_t lift,
    VdGuards * guards) {
  size_t record;
  size_t t;
  size_t i;
  size_t len;
  if ((l->access == NULL && l->callback_count == 0) || path == NULL ||
      path[0] == '\0' || at == SIZE_MAX) {
    return;
  }
  record = record_of(l, at);
  len = strlen(path);
  for (t = 0; l->rc == GDEFCORE_OK && t < l->nodes[record].target_count; t++) {
    const GDEFSTOR_NestedTarget * target = &l->nodes[record].targets[t];
    for (i = 1; l->rc == GDEFCORE_OK && i <= len; i++) {
      GDEFCORE_View_Field f;
      GDEFCORE_Result rc;
      if (i < len && path[i] != '.') {
        continue;
      }
      if (i >= lift) {
        break;
      }
      if (l->access != NULL) {
        rc = gdefcore_view_access_field(l->access, target->type,
            target->type_len, path, i, &f);
      } else {
        /* Measured: the rules are constants, and a governed field has the
         * columns a run gives it. */
        int locks = 0;
        memset(&f, 0, sizeof f);
        rc = GDEFCORE_OK;
        if (measured_governed(l, target, path, i, &locks)) {
          f.state = GDEFCORE_VIEW_FIELD_GOVERNED;
          f.held = gdefcore_plan_constant(l->plan, 1);
          f.ceiling = f.held;
          f.callback = 1;
          f.locks = locks;
          rc = f.held == NULL ? GDEFCORE_ERR_OOM : GDEFCORE_OK;
        }
      }
      if (rc != GDEFCORE_OK) {
        l->rc = rc;
      } else if (f.state == GDEFCORE_VIEW_FIELD_NONE ||
                 f.state == GDEFCORE_VIEW_FIELD_WHEN) {
        add_condition(l, record, t, path, i, f.when);
      } else if (f.state == GDEFCORE_VIEW_FIELD_GOVERNED && guards != NULL) {
        size_t g = guard_for(l, record, path, i);
        if (g != SIZE_MAX) {
          l->out->guards[g].governed[t] = 1;
          l->out->guards[g].callback[t] = f.callback != 0;
          l->out->guards[g].locks[t] = f.locks != 0;
          l->guard_tests[g].held[t] = f.held;
          l->guard_tests[g].ceiling[t] = f.ceiling;
          add_guard_to(l, guards, g);
        }
      }
    }
  }
}

/* Whether node @p at carries a hop's condition: it then reaches less than the
 * reference names, and a value is not read through it. */
static int narrowed(const Lower * l, size_t at) {
  size_t i;
  for (i = 0; i < l->v->node_count; i++) {
    if (l->out->node_of[i] == at && l->v->nodes[i].cond != NULL) {
      return 1;
    }
  }
  return 0;
}

/* The FOLLOW node that reads reference @p field of node @p parent, made if
 * there is none. Under a list of references it is the item's own value, and
 * an item whose record is not there is no item. */
static size_t follow_node(Lower * l, size_t parent, const char * field,
    const VdLeaf * leaf) {
  size_t i;
  size_t made;
  int items = l->nodes[parent].kind == GDEFSTOR_NESTED_ITEMS;
  const char * f = field != NULL ? field : "";
  for (i = parent + 1; i < l->node_count; i++) {
    const GDEFSTOR_NestedNode * n = &l->nodes[i];
    if (n->kind == GDEFSTOR_NESTED_FOLLOW && n->parent == parent &&
        !narrowed(l, i) && l->unchecked[i] == (leaf->unchecked != 0) &&
        l->unpublished[i] == (leaf->unpublished != 0) &&
        n->field_len == strlen(f) &&
        (n->field_len == 0 || memcmp(n->field, f, n->field_len) == 0)) {
      return i;
    }
  }
  made = add_node(l, GDEFSTOR_NESTED_FOLLOW, parent, f);
  if (made == SIZE_MAX) {
    return SIZE_MAX;
  }
  set_targets(l, made, leaf->targets, leaf->target_count);
  l->unchecked[made] = leaf->unchecked != 0;
  l->unpublished[made] = leaf->unpublished != 0;
  l->nodes[made].required = items && f[0] == '\0';
  if (l->rc == GDEFCORE_OK) {
    reads(l, parent, f, leaf->lift, &l->out->node_guards[made]);
  }
  return made;
}

/* The operand @p leaf is read by, at or below its node. */
static int leaf_operand(Lower * l, const VdLeaf * leaf,
    GDEFSTOR_QueryOperand * out, VdGuards * guards) {
  size_t node = l->out->node_of[leaf->node];
  memset(out, 0, sizeof *out);
  out->node = node;
  switch (leaf->fact) {
  case kFactId:
    out->kind = GDEFSTOR_QUERY_ENTITY;
    return 1;
  case kFactCreator:
  case kFactCreated:
  case kFactPublished:
    out->kind = GDEFSTOR_QUERY_META;
    out->meta = leaf->fact == kFactCreator ? GDEFSTOR_META_CREATOR
                : leaf->fact == kFactCreated ? GDEFSTOR_META_CREATED
                                             : GDEFSTOR_META_PUBLISHED;
    return 1;
  default:
    break;
  }
  if (leaf->type == GDEFSTOR_FIELD_REFERENCE && leaf->target_count > 0 &&
      !leaf->personal) {
    node = follow_node(l, node, leaf->field, leaf);
    if (node == SIZE_MAX) {
      return 0;
    }
    out->node = node;
    out->kind = GDEFSTOR_QUERY_ENTITY;
    return 1;
  }
  out->kind = GDEFSTOR_QUERY_FIELD;
  if (leaf->field[0] != '\0') {
    out->field = leaf->field;
    out->field_len = strlen(leaf->field);
    reads(l, node, leaf->field, leaf->lift, guards);
  }
  /* A list's own item was read with the list's node. */
  return l->rc == GDEFCORE_OK;
}

/* ---- conditions ---------------------------------------------------------- */

static int same_span(const char * a, const char * b, size_t n) {
  return strlen(a) == n && memcmp(a, b, n) == 0;
}

static int cond_operand(void * ctx, const char * path, size_t len,
    CondViewOperand * out) {
  Lower * l = (Lower *)ctx;
  const VdCond * c = l->cond;
  size_t i;
  for (i = 0; i < c->use_count; i++) {
    const VdLeaf * leaf = &c->uses[i].leaf;
    size_t node;
    if (!same_span(c->uses[i].full, path, len) &&
        !same_span(c->uses[i].text, path, len)) {
      continue;
    }
    if (!leaf_operand(l, leaf, &out->operand, NULL)) {
      return 1;
    }
    out->field.found = 1;
    out->field.personal = leaf->personal;
    out->field.governed = 0;
    out->field.type = leaf->type;
    out->field.scale = leaf->scale;
    for (node = leaf->node; node != c->scope && node != 0 && node != SIZE_MAX;
         node = l->v->nodes[node].parent) {
      out->field.many |= l->v->nodes[node].list;
    }
    /* A list's own item is named by the list's field. */
    out->mac_field = leaf->field[0] != '\0' ? leaf->field
                                            : l->v->nodes[leaf->node].field;
    return 0;
  }
  return 1;
}

/* The value of `$name`: a named filter's parameter, or a view argument. */
static int cond_arg_value(void * ctx, const char * name, size_t len,
    const char ** out, size_t * out_len) {
  Lower * l = (Lower *)ctx;
  int arg = -1;
  size_t i;
  *out = "";
  *out_len = 0;
  if (l->filter != NULL && l->filter->name != NULL) {
    for (i = 0; i < l->filter->binding_count; i++) {
      const VdBinding * b = &l->filter->bindings[i];
      if (!same_span(b->param, name, len)) {
        continue;
      }
      if (b->arg < 0) {
        *out = b->constant;
        *out_len = strlen(b->constant);
        return 1;
      }
      arg = b->arg;
    }
  } else {
    for (i = 0; i < l->v->arg_count; i++) {
      if (same_span(l->v->args[i].name, name, len)) {
        arg = (int)i;
      }
    }
  }
  if (arg < 0 || l->bound.value[arg] == NULL) {
    return 0;
  }
  *out = l->bound.value[arg];
  *out_len = l->bound.len[arg];
  return 1;
}

/* @p cond as a path predicate. */
static const GDEFSTOR_QueryNode * compile(Lower * l, const VdCond * cond,
    const VdFilter * filter) {
  const VdNode * scope = &l->v->nodes[cond->scope];
  CondViewPlan view;
  const GDEFSTOR_QueryNode * out;
  int refused = 0;
  memset(&view, 0, sizeof view);
  view.ctx = l;
  view.path = cond_operand;
  view.arg = cond_arg_value;
  view.node = l->out->node_of[cond->scope];
  view.type = scope->type_count > 0 ? scope->types[0] : l->v->base;
  view.type_count = scope->type_count;
  view.subjects = l->q->subjects;
  l->cond = cond;
  l->filter = filter;
  out = gdefcore_plan_view_condition(l->plan, cond->parsed, &view, &refused);
  l->cond = NULL;
  l->filter = NULL;
  if (l->rc == GDEFCORE_OK) {
    if (gdefcore_plan_oom(l->plan)) {
      l->rc = GDEFCORE_ERR_OOM;
    } else if (refused && l->q->full) {
      /* A personal value with no subjects to compare it by. */
      return gdefcore_plan_constant(l->plan, 1);
    } else if (refused) {
      l->rc = GDEFCORE_ERR_INVALID;
    } else if (out == NULL) {
      l->rc = GDEFCORE_ERR_LIMIT;
    }
  }
  return out;
}

static const GDEFSTOR_QueryNode * both(Lower * l,
    const GDEFSTOR_QueryNode * a, const GDEFSTOR_QueryNode * b) {
  const GDEFSTOR_QueryNode * kids[2];
  if (a == NULL) {
    return b;
  }
  kids[0] = a;
  kids[1] = b;
  return gdefcore_plan_and(l->plan, kids, 2);
}

/* ---- the tree ------------------------------------------------------------ */

/* The rows of a relation, as the link of @p n. */
static void link_rows(Lower * l, size_t at, const VdNode * n) {
  GDEFSTOR_NestedNode * node = &l->nodes[at];
  const GDEFSTOR_QueryNode ** parts;
  size_t count = 0;
  size_t i;
  int kind = 0;
  GDEFCORE_Result rc = gdefcore_plan_type_kind(l->plan,
      GDEFCORE_RELATION_ROW_TYPE, strlen(GDEFCORE_RELATION_ROW_TYPE), &kind);
  if (rc == GDEFCORE_ERR_INVALID) {
    return; /* No such type: no relation has ever had a row. */
  }
  if (rc != GDEFCORE_OK) {
    l->rc = rc;
    return;
  }
  node->link_type = GDEFCORE_RELATION_ROW_TYPE;
  node->link_type_len = strlen(GDEFCORE_RELATION_ROW_TYPE);
  node->near_field = n->near_field;
  node->near_field_len = strlen(n->near_field);
  node->far_field = n->far_field;
  node->far_field_len = strlen(n->far_field);
  parts = (const GDEFSTOR_QueryNode **)mem(l,
      (n->where_count + 2) * sizeof *parts);
  if (parts == NULL) {
    return;
  }
  for (i = 0; i <= n->where_count; i++) {
    const char * field = i == 0 ? GDEFCORE_RELATION_FIELD_NAME
                                : n->where[i - 1].field;
    const char * text = i == 0 ? n->field : n->where[i - 1].value;
    int type = i == 0 ? GDEFSTOR_FIELD_TEXT : n->where[i - 1].type;
    GDEFSTOR_QueryNode * eq = (GDEFSTOR_QueryNode *)mem(l, sizeof *eq);
    GDEFSTOR_Value * value = (GDEFSTOR_Value *)mem(l, sizeof *value);
    if (eq == NULL || value == NULL) {
      return;
    }
    value->type = type;
    if (type == GDEFSTOR_FIELD_INTEGER) {
      if (gdefcore_value_parse(type, 0, text, strlen(text), value) !=
          GDEFCORE_OK) {
        l->rc = GDEFCORE_ERR_INVALID;
        return;
      }
    } else {
      value->bytes = (const uint8_t *)text;
      value->len = strlen(text);
    }
    eq->op = GDEFSTOR_QUERY_EQ;
    eq->left.kind = GDEFSTOR_QUERY_FIELD;
    eq->left.field = field;
    eq->left.field_len = strlen(field);
    eq->left.flags = GDEFSTOR_QUERY_SOURCE;
    eq->right.kind = GDEFSTOR_QUERY_VALUES;
    eq->right.values = value;
    eq->right.value_count = 1;
    parts[count++] = eq;
  }
  parts[count++] = gdefcore_plan_published(l->plan);
  node->link_where = gdefcore_plan_and(l->plan, parts, count);
  if (node->link_where == NULL) {
    l->rc = GDEFCORE_ERR_OOM;
  }
  if (l->access != NULL) {
    /* Read as the system: what it depends on is still the request's. */
    gdefcore_view_access_relation(l->access, n->field, strlen(n->field));
  }
}

/* The nodes of the definition, parents before children. */
static void lower_nodes(Lower * l) {
  static const char * const account[] = {"core.account"};
  size_t i;
  for (i = 0; l->rc == GDEFCORE_OK && i < l->v->node_count; i++) {
    const VdNode * n = &l->v->nodes[i];
    size_t parent = i == 0 ? 0 : l->out->node_of[n->parent];
    size_t at = SIZE_MAX;
    switch (n->kind) {
    case kNodeRoot:
      at = add_node(l, GDEFSTOR_NESTED_BASE, 0, NULL);
      if (at != SIZE_MAX) {
        set_targets(l, at, n->types, 1);
      }
      break;
    case kNodeItems:
      at = add_node(l, GDEFSTOR_NESTED_ITEMS, parent, n->field);
      if (at != SIZE_MAX) {
        l->nodes[at].listed = n->shown;
        reads(l, parent, n->field, n->lift, &l->out->node_guards[at]);
      }
      break;
    case kNodeRef:
      at = add_node(l, GDEFSTOR_NESTED_FOLLOW, parent, n->field);
      if (at != SIZE_MAX) {
        set_targets(l, at, n->types, n->type_count);
        /* A reference that is a list's item: the item goes with it. */
        l->nodes[at].required =
            l->nodes[parent].kind == GDEFSTOR_NESTED_ITEMS &&
            (n->field == NULL || n->field[0] == '\0');
        reads(l, parent, n->field, n->lift, &l->out->node_guards[at]);
      }
      break;
    case kNodeCreator:
      at = add_node(l, GDEFSTOR_NESTED_MATCH, parent, "principal");
      if (at != SIZE_MAX) {
        set_targets(l, at, account, 1);
        reads(l, at, "principal", n->lift, &l->out->node_guards[at]);
      }
      break;
    case kNodeReverse:
      at = add_node(l, GDEFSTOR_NESTED_REVERSE, parent, n->field);
      if (at != SIZE_MAX) {
        set_targets(l, at, n->types, n->type_count);
        l->nodes[at].listed = n->shown;
        reads(l, at, n->field, n->lift, &l->out->node_guards[at]);
      }
      break;
    case kNodeRelation:
      at = add_node(l, GDEFSTOR_NESTED_LINK, parent, NULL);
      if (at != SIZE_MAX) {
        set_targets(l, at, n->types, n->type_count);
        l->nodes[at].listed = n->shown;
        link_rows(l, at, n);
      }
      break;
    default:
      l->rc = GDEFCORE_ERR_INTERNAL;
      break;
    }
    l->out->node_of[i] = at;
    if (at != SIZE_MAX) {
      l->unchecked[at] = n->unchecked != 0;
      l->unpublished[at] = n->unpublished != 0;
    }
  }
}

/* The sort keys of node @p at. */
static void lower_keys(Lower * l, size_t at, const VdKey * keys,
    size_t count) {
  GDEFSTOR_NestedSort * s = (GDEFSTOR_NestedSort *)mem(l, count * sizeof *s);
  size_t i;
  if (s == NULL || count == 0) {
    return;
  }
  for (i = 0; i < count; i++) {
    s[i].size = sizeof s[i];
    s[i].descending = keys[i].descending;
    if (!leaf_operand(l, &keys[i].leaf, &s[i].key, NULL)) {
      return;
    }
  }
  l->nodes[at].sorts = s;
  l->nodes[at].sort_count = count;
}

static void lower_filters(Lower * l) {
  const GDEFSTOR_QueryNode * all = NULL;
  size_t i;
  if (l->bound.no_rows) {
    l->nodes[0].require = gdefcore_plan_constant(l->plan, 0);
    return;
  }
  for (i = 0; l->rc == GDEFCORE_OK && i < l->v->filter_count; i++) {
    const VdFilter * f = &l->v->filters[i];
    const GDEFSTOR_QueryNode * one;
    if (l->bound.filter[i] != kEntryApply) {
      continue;
    }
    one = compile(l, f->cond, f);
    if (one != NULL) {
      all = both(l, all, one);
    }
  }
  if (l->nodes[0].require != NULL && all != NULL) {
    all = both(l, l->nodes[0].require, all);
  }
  if (all != NULL) {
    l->nodes[0].require = all;
  }
}

static void lower_lists(Lower * l) {
  size_t i;
  /* Every listed list is capped, set or not: the port reads 0 as no cap. */
  for (i = 1; i < l->node_count; i++) {
    if (l->nodes[i].listed) {
      l->nodes[i].cap =
          l->q->default_cap != 0 ? l->q->default_cap : kDefaultCap;
    }
  }
  for (i = 0; l->rc == GDEFCORE_OK && i < l->v->list_count; i++) {
    const VdList * list = &l->v->lists[i];
    size_t at = l->out->node_of[list->node];
    if (list->cap != 0) {
      l->nodes[at].cap = list->cap;
    }
    lower_keys(l, at, list->keys, list->key_count);
    if (list->trim == NULL || l->bound.list[i] == kEntrySkip) {
      continue;
    }
    l->nodes[at].trim = l->bound.list[i] == kEntryEmpty
                            ? gdefcore_plan_constant(l->plan, 0)
                            : compile(l, list->trim, NULL);
  }
  /* The caller's cap is over the definition's, upward too. */
  for (i = 1; l->q->cap != 0 && i < l->node_count; i++) {
    if (l->nodes[i].cap != 0) {
      l->nodes[i].cap = l->q->cap;
    }
  }
}

static void lower_sort(Lower * l) {
  const VdSort * chosen = NULL;
  size_t i;
  if (l->q->sort == NULL || l->q->sort_len == 0) {
    chosen = l->v->sort_count > 0 ? &l->v->sorts[0] : NULL;
  } else {
    for (i = 0; i < l->v->sort_count; i++) {
      if (same_span(l->v->sorts[i].name, l->q->sort, l->q->sort_len)) {
        chosen = &l->v->sorts[i];
      }
    }
    if (chosen == NULL) {
      l->rc = GDEFCORE_ERR_INVALID;
      return;
    }
  }
  if (chosen != NULL) {
    l->out->sort_name = chosen->name;
    lower_keys(l, 0, chosen->keys, chosen->key_count);
  }
}

/* The values the arguments had, copied into the plan: what they point at is
 * the caller's. */
static void keep_args(Lower * l) {
  size_t count = l->v->arg_count;
  size_t i;
  l->out->arg_values = (const char **)mem(l,
      count * sizeof *l->out->arg_values);
  l->out->arg_lens = (size_t *)mem(l, count * sizeof *l->out->arg_lens);
  for (i = 0; l->rc == GDEFCORE_OK && i < count; i++) {
    size_t len = l->bound.value[i] == NULL ? 0 : l->bound.len[i];
    const char * source;
    char * copy;
    size_t k;
    int given = 0;
    /* The last value of a name is the one taken. */
    for (k = 0; k < l->q->value_count; k++) {
      if (same_span(l->v->args[i].name, l->q->values[k].name,
              l->q->values[k].name_len)) {
        given = l->q->values[k].value_len != 0;
      }
    }
    l->out->given |= (uint32_t)given << i;
    l->out->arg_values[i] = NULL;
    l->out->arg_lens[i] = 0;
    source = l->bound.value[i];
    if ((l->bound.bad >> i & 1u) != 0) {
      if (l->out->bad_arg == 0) {
        l->out->bad_arg = i + 1;
      }
      /* The form gives an exposed value back to be put right; a link does not
       * carry a value nobody can edit. */
      if (l->v->args[i].source == GDEFCORE_VIEW_SOURCE_EXPOSED) {
        for (k = 0; k < l->q->value_count; k++) {
          if (same_span(l->v->args[i].name, l->q->values[k].name,
                  l->q->values[k].name_len)) {
            source = l->q->values[k].value;
            len = l->q->values[k].value_len;
          }
        }
      }
    }
    if (source == NULL) {
      continue;
    }
    copy = (char *)mem(l, len + 1);
    if (copy != NULL) {
      memcpy(copy, source, len);
      copy[len] = '\0';
      l->out->arg_values[i] = copy;
      l->out->arg_lens[i] = len;
    }
  }
}

/* One more column; SIZE_MAX over the port's most. */
static size_t add_column(Lower * l, const GDEFSTOR_QueryOperand * operand,
    const GDEFSTOR_QueryNode * const * tests, size_t test_count) {
  GDEFSTOR_NestedColumn * c;
  if (l->column_count >= GDEFSTOR_NESTED_MAX_COLUMNS) {
    l->rc = GDEFCORE_ERR_LIMIT;
    return SIZE_MAX;
  }
  c = &l->columns[l->column_count];
  c->size = sizeof *c;
  c->operand = *operand;
  c->tests = tests;
  c->test_count = test_count;
  return l->column_count++;
}

static void lower_columns(Lower * l) {
  size_t i;
  for (i = 0; l->rc == GDEFCORE_OK && i < l->v->field_count; i++) {
    GDEFSTOR_QueryOperand operand;
    const VdLeaf * leaf = &l->v->fields[i].leaf;
    if (!leaf_operand(l, leaf, &operand, &l->out->column_guards[i])) {
      return;
    }
    /* A stored id no target's rules can be put on (a personal reference, or
     * one that declares no target) is not shown to a checked reader. */
    l->out->column_blank[i] = l->access != NULL && !leaf->unchecked &&
                              leaf->fact == kFactNone &&
                              leaf->type == GDEFSTOR_FIELD_REFERENCE &&
                              (leaf->personal || leaf->target_count == 0);
    l->out->column_of[i] = add_column(l, &operand, NULL, 0);
  }
}

/* The `where` of every target: the reader's rows, and, for every record node
 * but the base, publication. A path rule's `unpublished` drops publication and
 * nothing else: the reader's rows still hold, as gdefcore_access_sees_saved()
 * asks. */
static void lower_targets(Lower * l) {
  size_t at;
  size_t t;
  for (at = 0; l->rc == GDEFCORE_OK && at < l->node_count; at++) {
    if (l->nodes[at].kind == GDEFSTOR_NESTED_ITEMS) {
      continue;
    }
    for (t = 0; t < l->nodes[at].target_count; t++) {
      GDEFSTOR_NestedTarget * target = &l->made[at].targets[t];
      const GDEFSTOR_QueryNode * where = NULL;
      if (l->access != NULL && !l->unchecked[at]) {
        GDEFCORE_Result rc = gdefcore_view_access_rows(l->access,
            target->type, target->type_len, &where);
        if (rc != GDEFCORE_OK) {
          l->rc = rc;
          return;
        }
        /* A file holds only the rows that may be exported. What they reach is
         * cells of an exported row, under `read` alone. */
        if (at == 0 && l->q->exporting) {
          GDEFCORE_View_Action may;
          rc = gdefcore_view_access_action(l->access, target->type,
              target->type_len, kExport, sizeof kExport - 1, &may);
          if (rc != GDEFCORE_OK) {
            l->rc = rc;
            return;
          }
          where = both(l, where, may.held);
          if (where == NULL) {
            l->rc = GDEFCORE_ERR_OOM;
            return;
          }
        }
      }
      if (at != 0 && !l->unpublished[at] &&
          (l->access != NULL || l->q->measure)) {
        where = both(l, where, gdefcore_plan_published(l->plan));
        if (where == NULL) {
          l->rc = GDEFCORE_ERR_OOM;
          return;
        }
      }
      target->where = where;
    }
  }
}

/* The record node of the rows of list node @p at (0 is the base), or
 * SIZE_MAX when its items are no records. */
static size_t row_record(const Lower * l, size_t at) {
  size_t i;
  if (l->nodes[at].kind != GDEFSTOR_NESTED_ITEMS) {
    return at;
  }
  for (i = at + 1; i < l->node_count; i++) {
    if (l->nodes[i].kind == GDEFSTOR_NESTED_FOLLOW &&
        l->nodes[i].parent == at && l->nodes[i].field_len == 0) {
      return i;
    }
  }
  return SIZE_MAX;
}

/* The hidden column of @p kind (ENTITY or TYPE) of record node @p at. */
static size_t fact_column(Lower * l, size_t * of, size_t at, int kind) {
  GDEFSTOR_QueryOperand operand;
  if (of[at] != SIZE_MAX) {
    return of[at];
  }
  memset(&operand, 0, sizeof operand);
  operand.node = at;
  operand.kind = kind;
  of[at] = add_column(l, &operand, NULL, 0);
  return of[at];
}

static size_t test_column(Lower * l, size_t at,
    const GDEFSTOR_QueryNode * const * tests) {
  GDEFSTOR_QueryOperand operand;
  memset(&operand, 0, sizeof operand);
  operand.node = at;
  return add_column(l, &operand, tests, l->nodes[at].target_count);
}

/* What a callback about a record of node @p at needs of each row. */
static void asked_columns(Lower * l, size_t at) {
  (void)fact_column(l, l->out->id_col, at, GDEFSTOR_QUERY_ENTITY);
  if (l->nodes[at].target_count > 1) {
    (void)fact_column(l, l->out->type_col, at, GDEFSTOR_QUERY_TYPE);
  }
}

/* The action tests of one record node. */
static void lower_record(Lower * l, size_t at) {
  VdRecord * r = &l->out->records[l->out->record_count++];
  size_t count = l->nodes[at].target_count;
  size_t a;
  size_t t;
  r->node = at;
  for (a = 0; l->rc == GDEFCORE_OK && a < l->out->action_count; a++) {
    const char * action = l->out->actions[a];
    const GDEFSTOR_QueryNode ** held =
        (const GDEFSTOR_QueryNode **)mem(l, count * sizeof *held);
    const GDEFSTOR_QueryNode ** ceiling =
        (const GDEFSTOR_QueryNode **)mem(l, count * sizeof *ceiling);
    int asks = 0;
    r->held_col[a] = SIZE_MAX;
    r->ceiling_col[a] = SIZE_MAX;
    if (held == NULL || ceiling == NULL) {
      return;
    }
    for (t = 0; t < count; t++) {
      GDEFCORE_View_Action answer;
      memset(&answer, 0, sizeof answer);
      if (l->access != NULL) {
        GDEFCORE_Result rc = gdefcore_view_access_action(l->access,
            l->nodes[at].targets[t].type, l->nodes[at].targets[t].type_len,
            action, strlen(action), &answer);
        if (rc != GDEFCORE_OK) {
          l->rc = rc;
          return;
        }
      } else {
        answer.held = gdefcore_plan_constant(l->plan, 1);
        answer.ceiling = answer.held;
        /* Which actions a run asks is not known: as many of them as there
         * are operations a callback decides. */
        answer.callback =
            a < measured_operations(l, &l->nodes[at].targets[t]);
      }
      held[t] = answer.held;
      ceiling[t] = answer.ceiling;
      r->callback[a][t] = answer.callback != 0;
      asks |= answer.callback;
    }
    r->held_col[a] = test_column(l, at, held);
    if (!asks) {
      continue;
    }
    /* No callback decides `read`, which is a row action (access.c), so
     * publication is all in `held`. */
    r->ceiling_col[a] = test_column(l, at, ceiling);
    asked_columns(l, at);
  }
}

/* The steps of each shown path, by query node. */
static void lower_paths(Lower * l) {
  size_t i;
  size_t k;
  l->out->paths = (VdPath *)mem(l,
      l->v->field_count * sizeof *l->out->paths);
  for (i = 0; l->rc == GDEFCORE_OK && i < l->v->field_count; i++) {
    const VdShown * shown = &l->v->fields[i];
    const GDEFSTOR_QueryOperand * value =
        &l->columns[l->out->column_of[i]].operand;
    VdPathStep * steps =
        (VdPathStep *)mem(l, shown->step_count * sizeof *steps);
    if (steps == NULL) {
      return;
    }
    for (k = 0; k < shown->step_count; k++) {
      const VdShownStep * s = &shown->steps[k];
      steps[k].key = s->key;
      steps[k].list = s->list;
      steps[k].list_node = s->list ? s->node : SIZE_MAX;
      steps[k].record = SIZE_MAX;
      if (s->list) {
        steps[k].record = row_record(l, l->out->node_of[s->node]);
      } else if (s->node != SIZE_MAX) {
        steps[k].record = l->out->node_of[s->node];
      } else if (k + 2 == shown->step_count &&
                 gdefcore_viewdef_followed(&shown->leaf)) {
        steps[k].record = value->node;
      }
    }
    l->out->paths[i].steps = steps;
    l->out->paths[i].count = shown->step_count;
  }
}

/* The id, and for several targets the type, of every record on a shown path:
 * of the node each value is read at and of every one on the way to it. A run
 * that only measures has them too, so that its columns are a run's. */
static void lower_records(Lower * l) {
  uint8_t * seen = (uint8_t *)mem(l, l->node_count);
  size_t i;
  l->out->record_nodes = (size_t *)mem(l,
      l->node_count * sizeof *l->out->record_nodes);
  if (seen == NULL || l->out->record_nodes == NULL) {
    return;
  }
  seen[0] = 1;
  for (i = 0; i < l->v->field_count; i++) {
    size_t at = l->columns[l->out->column_of[i]].operand.node;
    for (; at != 0; at = l->nodes[at].parent) {
      seen[at] = l->nodes[at].kind != GDEFSTOR_NESTED_ITEMS;
    }
  }
  for (i = 0; l->rc == GDEFCORE_OK && i < l->node_count; i++) {
    if (seen[i]) {
      l->out->record_nodes[l->out->record_node_count++] = i;
      asked_columns(l, i);
    }
  }
}

/* The columns only the post-fetch step reads. */
static void lower_hidden(Lower * l) {
  size_t i;
  lower_records(l);
  for (i = 0; l->rc == GDEFCORE_OK && i < l->out->guard_count; i++) {
    VdGuard * g = &l->out->guards[i];
    g->held_col = test_column(l, g->record, l->guard_tests[i].held);
    g->ceiling_col = test_column(l, g->record, l->guard_tests[i].ceiling);
    asked_columns(l, g->record);
  }
  if (l->out->action_count == 0) {
    return;
  }
  l->out->records = (VdRecord *)mem(l,
      l->node_count * sizeof *l->out->records);
  for (i = 0; l->rc == GDEFCORE_OK && i < l->node_count; i++) {
    size_t record;
    if (i != 0 && !l->nodes[i].listed) {
      continue;
    }
    record = row_record(l, i);
    if (record != SIZE_MAX) {
      lower_record(l, record);
    }
  }
}

/* A value of each kind an argument can have, for a view measured alone. */
static const char * sample(const Lower * l, int type) {
  switch (type) {
  case GDEFSTOR_FIELD_REFERENCE:
    return l->q->principal;
  case GDEFSTOR_FIELD_INTEGER:
  case GDEFSTOR_FIELD_DECIMAL:
  case GDEFSTOR_FIELD_FLOAT:
    return "1";
  case GDEFSTOR_FIELD_BOOLEAN:
    return "true";
  case GDEFSTOR_FIELD_DATE:
    return "2000-01-01";
  case GDEFSTOR_FIELD_DATETIME:
    return "2000-01-01T00:00:00Z";
  default:
    return "x";
  }
}

/* Every filter and trim applies, whatever a run would leave out. */
static void all_applied(Lower * l) {
  size_t i;
  l->bound.no_rows = 0;
  for (i = 0; i < l->v->filter_count; i++) {
    l->bound.filter[i] = kEntryApply;
  }
  for (i = 0; i < l->v->list_count; i++) {
    l->bound.list[i] = kEntryApply;
  }
  for (i = 0; i < l->v->arg_count; i++) {
    if (l->bound.value[i] == NULL) {
      l->bound.value[i] = sample(l, l->v->args[i].type);
      l->bound.len[i] = strlen(l->bound.value[i]);
    }
  }
}

/* The query of @p resolved over @p plan, with the rules of @p access (NULL:
 * none). The plan is the query's on success and the caller's otherwise. */
static GDEFCORE_Result lower_over(GDEFCORE_Catalog * catalog,
    const GDEFCORE_ViewDef_Resolved * resolved, const VdRequest * request,
    GDEFCORE_Plan * plan, GDEFCORE_View_Access * access, VdQuery ** out) {
  Lower l;
  GDEFCORE_Result rc;
  GDEFCORE_Host * host = gdefcore_catalog_host(catalog);
  uint64_t page;
  size_t i;
  memset(&l, 0, sizeof l);
  l.v = resolved;
  l.q = request;
  l.plan = plan;
  l.access = access;
  rc = gdefcore_viewdef_bind(resolved, request->values, request->value_count,
      request->principal, request->principal_len, &l.bound);
  if (rc == GDEFCORE_ERR_INVALID && request->keep_bad && l.bound.bad != 0) {
    rc = GDEFCORE_OK;
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (request->full) {
    all_applied(&l);
  }
  l.out = (VdQuery *)mem(&l, sizeof *l.out);
  if (l.out != NULL) {
    l.out->plan = plan;
    l.out->view = resolved;
    l.out->node_of =
        (size_t *)mem(&l, resolved->node_count * sizeof *l.out->node_of);
    l.out->column_of =
        (size_t *)mem(&l, resolved->field_count * sizeof *l.out->column_of);
    l.out->node_guards = (VdGuards *)mem(&l,
        GDEFSTOR_NESTED_MAX_NODES * sizeof *l.out->node_guards);
    l.out->column_guards = (VdGuards *)mem(&l,
        resolved->field_count * sizeof *l.out->column_guards);
    l.out->column_blank = (uint8_t *)mem(&l, resolved->field_count);
    l.out->id_col = (size_t *)mem(&l,
        GDEFSTOR_NESTED_MAX_NODES * sizeof *l.out->id_col);
    l.out->type_col = (size_t *)mem(&l,
        GDEFSTOR_NESTED_MAX_NODES * sizeof *l.out->type_col);
    l.nodes = (GDEFSTOR_NestedNode *)mem(&l,
        GDEFSTOR_NESTED_MAX_NODES * sizeof *l.nodes);
    l.made = (Made *)mem(&l, GDEFSTOR_NESTED_MAX_NODES * sizeof *l.made);
    l.columns = (GDEFSTOR_NestedColumn *)mem(&l,
        GDEFSTOR_NESTED_MAX_COLUMNS * sizeof *l.columns);
    if (access != NULL || request->measure) {
      l.out->actions = request->actions;
      l.out->action_count = request->action_count;
    }
  }
  if (l.rc == GDEFCORE_OK) {
    for (i = 0; i < GDEFSTOR_NESTED_MAX_NODES; i++) {
      l.out->id_col[i] = SIZE_MAX;
      l.out->type_col[i] = SIZE_MAX;
    }
  }
  if (l.rc == GDEFCORE_OK && access == NULL && request->measure &&
      host != NULL) {
    size_t tenant_len = 0;
    const uint8_t * tenant = gdefcore_catalog_tenant(catalog, &tenant_len);
    l.rc = gdefcore_module_callbacks(host, tenant, tenant_len,
        request->projection, &l.callbacks, &l.callback_count);
  }
  if (l.rc == GDEFCORE_OK) {
    lower_nodes(&l);
  }
  /* A named path's condition on the record it reaches. */
  if (l.rc == GDEFCORE_OK) {
    for (i = 0; l.rc == GDEFCORE_OK && i < resolved->node_count; i++) {
      if (resolved->nodes[i].cond != NULL) {
        size_t at = l.out->node_of[i];
        l.nodes[at].require = compile(&l, resolved->nodes[i].cond, NULL);
      }
    }
  }
  if (l.rc == GDEFCORE_OK) {
    lower_columns(&l);
  }
  if (l.rc == GDEFCORE_OK) {
    lower_lists(&l);
  }
  if (l.rc == GDEFCORE_OK) {
    lower_filters(&l);
  }
  if (l.rc == GDEFCORE_OK) {
    lower_sort(&l);
  }
  /* Last, so that every record node there is gets its rules. */
  if (l.rc == GDEFCORE_OK) {
    lower_targets(&l);
  }
  if (l.rc == GDEFCORE_OK) {
    lower_hidden(&l);
  }
  if (l.rc == GDEFCORE_OK) {
    lower_paths(&l);
  }
  if (l.rc == GDEFCORE_OK) {
    keep_args(&l);
  }
  if (l.rc == GDEFCORE_OK && access != NULL) {
    l.rc = gdefcore_view_access_finish(access);
  }
  if (l.callbacks != NULL) {
    gdefcore_module_declared_free(host, l.callbacks);
  }
  if (l.rc != GDEFCORE_OK) {
    return l.rc;
  }
  page = request->page == 0 || request->exporting ? 1 : request->page;
  l.out->page = page;
  l.out->query.size = sizeof l.out->query;
  l.out->query.nodes = l.nodes;
  l.out->query.node_count = l.node_count;
  l.out->query.columns = l.columns;
  l.out->query.column_count = l.column_count;
  l.out->query.languages = request->languages;
  l.out->query.language_count = request->language_count;
  l.out->exporting = request->exporting;
  /* A file holds every match: a limit of 0 is all. */
  l.out->query.limit = request->exporting ? 0 : resolved->page_size;
  l.out->query.offset = l.out->query.limit != 0 &&
                                page - 1 > UINT64_MAX / l.out->query.limit
                            ? UINT64_MAX
                            : (page - 1) * l.out->query.limit;
  l.out->query.row_budget = request->row_budget;
  *out = l.out;
  return GDEFCORE_OK;
}

/* The actions of @p request as given, so that a caller's bits stay where it
 * put them, and then those of @p resolved it has not, into @p out: how many,
 * or SIZE_MAX over the most. */
static size_t join_actions(const VdRequest * request,
    const GDEFCORE_ViewDef_Resolved * resolved,
    const char * out[VD_MAX_ACTIONS]) {
  size_t count = request->action_count;
  size_t i;
  size_t k;
  for (i = 0; i < count; i++) {
    out[i] = request->actions[i];
  }
  for (i = 0; i < resolved->action_count; i++) {
    const char * a = resolved->actions[i];
    for (k = 0; k < count && strcmp(out[k], a) != 0; k++) {
    }
    if (k < count) {
      continue;
    }
    if (count == VD_MAX_ACTIONS) {
      return SIZE_MAX;
    }
    out[count++] = a;
  }
  return count;
}

static int actions_ok(const VdRequest * request) {
  size_t i;
  if (request->action_count > VD_MAX_ACTIONS ||
      (request->action_count > 0 && request->actions == NULL)) {
    return 0;
  }
  for (i = 0; i < request->action_count; i++) {
    if (request->actions[i] == NULL || request->actions[i][0] == '\0') {
      return 0;
    }
  }
  return 1;
}

GDEFCORE_Result gdefcore_viewdef_lower(GDEFCORE_Catalog * catalog,
    const GDEFCORE_ViewDef_Resolved * resolved, const VdRequest * request,
    VdQuery ** out) {
  GDEFCORE_Plan * plan = NULL;
  GDEFCORE_Result rc;
  if (catalog == NULL || resolved == NULL || request == NULL || out == NULL ||
      !actions_ok(request)) {
    return GDEFCORE_ERR_INVALID;
  }
  *out = NULL;
  /* A base the changeset defines has no plan until the plan reads it. */
  rc = gdefcore_plan_create(catalog,
      request->projection != NULL ? GDEFCORE_VIEWDEF_TYPE : resolved->base,
      request->projection != NULL ? strlen(GDEFCORE_VIEWDEF_TYPE)
                                  : strlen(resolved->base),
      request->principal, request->principal_len, request->now, &plan);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (request->projection != NULL) {
    gdefcore_plan_project(plan, request->projection);
    rc = gdefcore_plan_retarget(plan, resolved->base,
        strlen(resolved->base));
    if (rc != GDEFCORE_OK) {
      gdefcore_plan_free(plan);
      return rc;
    }
  }
  gdefcore_plan_widen(plan);
  rc = lower_over(catalog, resolved, request, plan, NULL, out);
  if (rc != GDEFCORE_OK) {
    gdefcore_plan_free(plan);
  }
  return rc;
}

static GDEFCORE_Result hook_unreadable(void * ctx, const char * type,
    const char * path, int * out_unreadable) {
  return gdefcore_view_access_unreadable((GDEFCORE_View_Access *)ctx, type,
      strlen(type), path, strlen(path), out_unreadable);
}

/* @p request with the principal and the time of its reader. */
static VdRequest of_reader(const VdRequest * request) {
  VdRequest q = *request;
  q.principal = gdefcore_request_principal(request->request,
      &q.principal_len);
  if (q.principal_len == 0) {
    q.principal = NULL;
  }
  q.now = gdefcore_request_time(request->request);
  q.measure = 0;
  return q;
}

/* The conditions of a definition: filters (a named one's own with them),
 * trims and the conditions of hops. */
static uint32_t condition_uses(const GDEFCORE_ViewDef_Resolved * v) {
  uint32_t uses = 0;
  size_t i;
  for (i = 0; i < v->filter_count; i++) {
    uses |= gdefcore_condition_uses(v->filters[i].cond->parsed);
  }
  for (i = 0; i < v->list_count; i++) {
    if (v->lists[i].trim != NULL) {
      uses |= gdefcore_condition_uses(v->lists[i].trim->parsed);
    }
  }
  for (i = 0; i < v->node_count; i++) {
    if (v->nodes[i].cond != NULL) {
      uses |= gdefcore_condition_uses(v->nodes[i].cond->parsed);
    }
  }
  return uses;
}

/* Whether the query reads relation rows: a hop over a relation joins through
 * them, and a condition of `related` asks whether one is there. */
static int reads_relations(const VdQuery * out) {
  const char * name = NULL;
  size_t len = 0;
  size_t i;
  for (i = 0; i < out->query.node_count; i++) {
    if (out->query.nodes[i].link_type != NULL) {
      return 1;
    }
  }
  return gdefcore_plan_relation_at(out->plan, 0, &name, &len) != 0;
}

/* Keep what the render key needs of @p q and of the definition, and record on
 * the request what the run depends on: who asks, when the definition reads
 * it, and every type a node or a relation reads, at its write count. Before
 * the query runs. */
static GDEFCORE_Result depend(GDEFCORE_Catalog * catalog, const VdRequest * q,
    VdQuery * out) {
  const GDEFCORE_ViewDef_Resolved * v = out->view;
  char (*marks)[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFSTOR_QueryLanguage * languages;
  const char ** names;
  size_t most = 0;
  size_t count = 0;
  size_t i;
  size_t t;
  size_t k;
  uint32_t uses = condition_uses(v);
  GDEFCORE_Result rc;
  for (i = 0; i < v->arg_count; i++) {
    if (v->args[i].source == GDEFCORE_VIEW_SOURCE_PRINCIPAL) {
      uses |= GDEFCORE_CONDITION_USES_PRINCIPAL;
    }
  }
  if ((uses & GDEFCORE_CONDITION_USES_PRINCIPAL) != 0) {
    gdefcore_request_mark_principal_dependent(q->request);
  }
  out->uses_now = (uses & GDEFCORE_CONDITION_USES_TIME) != 0;
  out->now = q->now;
  out->cap = q->cap;
  out->default_cap = q->default_cap == 0 ? kDefaultCap : q->default_cap;
  out->row_budget = q->row_budget;
  out->opens = q->subjects != NULL;
  languages = (GDEFSTOR_QueryLanguage *)gdefcore_plan_memory(out->plan,
      (q->language_count + 1) * sizeof *languages);
  if (languages == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; i < q->language_count; i++) {
    char * copy = (char *)gdefcore_plan_memory(out->plan,
        q->languages[i].len + 1);
    if (copy == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    memcpy(copy, q->languages[i].tag, q->languages[i].len);
    copy[q->languages[i].len] = '\0';
    languages[i].tag = copy;
    languages[i].len = q->languages[i].len;
  }
  out->languages = languages;
  out->language_count = q->language_count;
  for (i = 0; i < out->query.node_count; i++) {
    most += out->query.nodes[i].target_count;
  }
  /* One place for each target, and one for the relation rows. */
  names = (const char **)gdefcore_plan_memory(out->plan,
      (most + 2) * sizeof *names);
  marks = (char (*)[GDEFCORE_PUBLIC_ID_LEN + 1])gdefcore_plan_memory(
      out->plan, (most + 2) * sizeof *marks);
  out->type_writes = (uint64_t *)gdefcore_plan_memory(out->plan,
      (most + 2) * sizeof *out->type_writes);
  if (names == NULL || marks == NULL || out->type_writes == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; i < out->query.node_count; i++) {
    for (t = 0; t < out->query.nodes[i].target_count; t++) {
      const GDEFSTOR_NestedTarget * target = &out->query.nodes[i].targets[t];
      char * copy;
      for (k = 0; k < count; k++) {
        if (same_span(names[k], target->type, target->type_len)) {
          break;
        }
      }
      if (k < count) {
        continue;
      }
      copy = (char *)gdefcore_plan_memory(out->plan, target->type_len + 1);
      if (copy == NULL) {
        return GDEFCORE_ERR_OOM;
      }
      memcpy(copy, target->type, target->type_len);
      copy[target->type_len] = '\0';
      names[count] = copy;
      rc = gdefcore_ent_type_mark(copy, target->type_len, marks[count]);
      if (rc != GDEFCORE_OK) {
        return rc;
      }
      count++;
    }
  }
  /* A row written, unpublished or cleared as an entity moves no relation's
   * own version, so the rows' count is a dependency too. */
  if (reads_relations(out)) {
    for (k = 0; k < count; k++) {
      if (strcmp(names[k], GDEFCORE_RELATION_ROW_TYPE) == 0) {
        break;
      }
    }
    if (k == count) {
      names[count] = GDEFCORE_RELATION_ROW_TYPE;
      rc = gdefcore_ent_type_mark(GDEFCORE_RELATION_ROW_TYPE,
          strlen(GDEFCORE_RELATION_ROW_TYPE), marks[count]);
      if (rc != GDEFCORE_OK) {
        return rc;
      }
      count++;
    }
  }
  out->type_names = names;
  out->type_count = count;
  rc = gdefcore_ent_type_writes(catalog,
      (const char(*)[GDEFCORE_PUBLIC_ID_LEN + 1])marks, count,
      out->type_writes);
  for (k = 0; rc == GDEFCORE_OK && k < count; k++) {
    rc = gdefcore_request_record_dependency(q->request, marks[k],
        GDEFCORE_PUBLIC_ID_LEN, out->type_writes[k]);
  }
  return rc;
}

static void say(char * why, size_t why_cap, const char * text) {
  if (why != NULL && why_cap > 0) {
    (void)snprintf(why, why_cap, "%s", text);
  }
}

GDEFCORE_Result gdefcore_viewdef_prepare(GDEFCORE_Catalog * catalog,
    const GDEFCORE_ViewDef * def, const VdRequest * request, VdQuery ** out,
    char * why, size_t why_cap) {
  GDEFCORE_Plan * plan = NULL;
  GDEFCORE_View_Access * access = NULL;
  GDEFCORE_ViewDef_Resolved * resolved = NULL;
  VdSource source;
  VdRequest q;
  uint64_t epoch = 0;
  char rewritten[GDEFCORE_ENT_REWRITE_LEN + 1] = "";
  GDEFCORE_Result rc = GDEFCORE_OK;
  int too_many = 0;
  say(why, why_cap, "");
  if (catalog == NULL || def == NULL || request == NULL ||
      request->request == NULL || out == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out = NULL;
  /* Before anything that could say something about the view. */
  if (!gdefcore_viewdef_may_run(catalog, request->request, def)) {
    return GDEFCORE_ERR_INVALID;
  }
  if (!actions_ok(request)) {
    say(why, why_cap, "A run asks about at most 8 actions.");
    return GDEFCORE_ERR_INVALID;
  }
  q = of_reader(request);
  q.exporting = gdefcore_viewdef_exports(def, q.as_page);
  /* Before anything of the view is read: a template, definition, label or
   * grant changed after this gives a key of an epoch that is past. */
  rc = gdefcore_epoch(catalog, &epoch);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_rewrite_mark(catalog, rewritten);
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  memset(&source, 0, sizeof source);
  /* A base that is no name is for the resolver to refuse. */
  if (def->base != NULL && def->base_len > 0 &&
      memchr(def->base, '\0', def->base_len) == NULL) {
    rc = gdefcore_plan_create(catalog, def->base, def->base_len, q.principal,
        q.principal_len, q.now, &plan);
    if (rc == GDEFCORE_ERR_INVALID) {
      rc = GDEFCORE_OK;
    } else if (rc == GDEFCORE_OK) {
      rc = gdefcore_view_access_create(catalog, q.request, NULL, plan,
          &access);
      source.unreadable = hook_unreadable;
      source.ctx = access;
    }
  }
  /* Asked of the base type alone, checks on or off, and before anything that
   * could say something about the view. */
  if (rc == GDEFCORE_OK && q.exporting && access != NULL) {
    GDEFCORE_View_Action may;
    rc = gdefcore_view_access_action(access, def->base, def->base_len, kExport,
        sizeof kExport - 1, &may);
    if (rc == GDEFCORE_OK && may.held == gdefcore_plan_constant(plan, 0)) {
      rc = GDEFCORE_ERR_INVALID; /* no export grant */
    }
  }
  source.sort = q.sort;
  source.sort_len = q.sort == NULL ? 0 : q.sort_len;
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_viewdef_resolve_from(catalog, &source, def, &resolved, why,
        why_cap);
  }
  if (rc == GDEFCORE_OK && access == NULL) {
    rc = GDEFCORE_ERR_INTERNAL; /* never run without the rules */
  }
  if (rc == GDEFCORE_OK) {
    const char ** actions = (const char **)gdefcore_plan_memory(plan,
        VD_MAX_ACTIONS * sizeof *actions);
    if (actions == NULL) {
      rc = GDEFCORE_ERR_OOM;
    } else {
      size_t count = join_actions(&q, resolved, actions);
      if (count == SIZE_MAX) {
        /* The definition's and the caller's are more than one run holds,
         * which is not a view that is not there. */
        too_many = 1;
        say(why, why_cap, "A run asks about at most 8 actions.");
        rc = GDEFCORE_ERR_LIMIT;
      } else {
        q.actions = actions;
        q.action_count = count;
      }
    }
  }
  if (rc == GDEFCORE_OK) {
    rc = lower_over(catalog, resolved, &q, plan, access, out);
  }
  if (rc != GDEFCORE_OK) {
    gdefcore_viewdef_resolved_destroy(resolved);
    gdefcore_view_access_free(access);
    gdefcore_plan_free(plan);
    if (rc == GDEFCORE_ERR_LIMIT && !too_many) {
      say(why, why_cap, gdefcore_viewdef_limit_reason(catalog, def, request));
    }
    return rc;
  }
  (*out)->owned = resolved;
  (*out)->access = access;
  (*out)->request = q.request;
  (*out)->epoch = epoch;
  memcpy((*out)->rewrite_mark, rewritten, sizeof rewritten);
  rc = depend(catalog, &q, *out);
  if (rc != GDEFCORE_OK) {
    gdefcore_viewdef_query_free(*out);
    *out = NULL;
  }
  return rc;
}

/* Whether the store would take the query of @p resolved lowered without
 * access rules. */
static int fits(GDEFCORE_Catalog * catalog,
    const GDEFCORE_ViewDef_Resolved * resolved, const VdRequest * request) {
  VdQuery * query = NULL;
  GDEFSTOR_Write * write = NULL;
  GDEFSTOR_Result checked;
  if (gdefcore_viewdef_lower(catalog, resolved, request, &query) !=
      GDEFCORE_OK) {
    return 0;
  }
  checked = gdefstor_write_begin(catalog->store, (const char *)catalog->tenant,
      catalog->tenant_len, NULL, &write);
  if (checked == GDEFSTOR_OK) {
    checked = gdefstor_write_nested_check(write, &query->query);
    gdefstor_write_abort(write);
  }
  gdefcore_viewdef_query_free(query);
  return checked == GDEFSTOR_OK;
}

const char * gdefcore_viewdef_limit_reason(GDEFCORE_Catalog * catalog,
    const GDEFCORE_ViewDef * def, const VdRequest * request) {
  static const char kView[] = "The view needs more than one query holds.";
  static const char kLanguages[] =
      "The view in these languages needs more than one query holds.";
  static const char kAccess[] =
      "The reader's access rules make the view more than one query holds.";
  GDEFCORE_ViewDef_Resolved * resolved = NULL;
  const char * out = kView;
  VdRequest q;
  const char * actions[VD_MAX_ACTIONS];
  size_t count;
  if (catalog == NULL || def == NULL || request == NULL ||
      request->request == NULL || !actions_ok(request) ||
      gdefcore_viewdef_resolve_from(catalog, NULL, def, &resolved, NULL, 0) !=
          GDEFCORE_OK) {
    return kView;
  }
  q = of_reader(request);
  q.measure = 1;
  count = join_actions(&q, resolved, actions);
  if (count != SIZE_MAX) {
    q.actions = actions;
    q.action_count = count;
  }
  if (fits(catalog, resolved, &q)) {
    out = kAccess;
  } else if (q.language_count > 1) {
    q.language_count = 1;
    if (fits(catalog, resolved, &q)) {
      out = kLanguages;
    }
  }
  gdefcore_viewdef_resolved_destroy(resolved);
  return out;
}

void gdefcore_viewdef_query_free(VdQuery * query) {
  if (query != NULL) {
    GDEFCORE_Plan * plan = query->plan;
    gdefcore_view_access_free(query->access);
    gdefcore_viewdef_resolved_destroy(query->owned);
    gdefcore_plan_free(plan);
  }
}
