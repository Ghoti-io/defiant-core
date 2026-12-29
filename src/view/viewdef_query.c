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
 */

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/relation.h>

#include "../condition/condition_view.h"
#include "viewdef_query.h"

#include <ghoti.io/cutil/allocator.h>

#include <string.h>

/* A list's cap where neither the definition nor the caller gives one. */
enum { kDefaultCap = 100 };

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
  l->nodes[node].targets = t;
  l->nodes[node].target_count = count;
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
    const char * const * types, size_t count) {
  size_t i;
  size_t made;
  int items = l->nodes[parent].kind == GDEFSTOR_NESTED_ITEMS;
  const char * f = field != NULL ? field : "";
  for (i = parent + 1; i < l->node_count; i++) {
    const GDEFSTOR_NestedNode * n = &l->nodes[i];
    if (n->kind == GDEFSTOR_NESTED_FOLLOW && n->parent == parent &&
        !narrowed(l, i) && n->field_len == strlen(f) &&
        (n->field_len == 0 || memcmp(n->field, f, n->field_len) == 0)) {
      return i;
    }
  }
  made = add_node(l, GDEFSTOR_NESTED_FOLLOW, parent, f);
  if (made == SIZE_MAX) {
    return SIZE_MAX;
  }
  set_targets(l, made, types, count);
  l->nodes[made].required = items && f[0] == '\0';
  return made;
}

/* The operand @p leaf is read by, at or below its node. */
static int leaf_operand(Lower * l, const VdLeaf * leaf,
    GDEFSTOR_QueryOperand * out) {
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
    node = follow_node(l, node, leaf->field, leaf->targets,
        leaf->target_count);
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
  }
  return 1;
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
    if (!leaf_operand(l, leaf, &out->operand)) {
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
static void link_rows(Lower * l, GDEFCORE_Catalog * catalog, size_t at,
    const VdNode * n) {
  GDEFSTOR_NestedNode * node = &l->nodes[at];
  const GDEFSTOR_QueryNode ** parts;
  size_t count = 0;
  size_t i;
  int kind = 0;
  GDEFCORE_Result rc = gdefcore_type_kind(catalog, GDEFCORE_RELATION_ROW_TYPE,
      strlen(GDEFCORE_RELATION_ROW_TYPE), &kind);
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
}

/* The nodes of the definition, parents before children. */
static void lower_nodes(Lower * l, GDEFCORE_Catalog * catalog) {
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
      }
      break;
    case kNodeCreator:
      at = add_node(l, GDEFSTOR_NESTED_MATCH, parent, "principal");
      if (at != SIZE_MAX) {
        set_targets(l, at, account, 1);
      }
      break;
    case kNodeReverse:
      at = add_node(l, GDEFSTOR_NESTED_REVERSE, parent, n->field);
      if (at != SIZE_MAX) {
        set_targets(l, at, n->types, n->type_count);
        l->nodes[at].listed = n->shown;
      }
      break;
    case kNodeRelation:
      at = add_node(l, GDEFSTOR_NESTED_LINK, parent, NULL);
      if (at != SIZE_MAX) {
        set_targets(l, at, n->types, n->type_count);
        l->nodes[at].listed = n->shown;
        link_rows(l, catalog, at, n);
      }
      break;
    default:
      l->rc = GDEFCORE_ERR_INTERNAL;
      break;
    }
    l->out->node_of[i] = at;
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
    if (!leaf_operand(l, &keys[i].leaf, &s[i].key)) {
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
      l->nodes[i].cap = l->q->cap != 0 ? l->q->cap : kDefaultCap;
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
    lower_keys(l, 0, chosen->keys, chosen->key_count);
  }
}

static void lower_columns(Lower * l) {
  GDEFSTOR_NestedColumn * c;
  size_t i;
  if (l->v->field_count > GDEFSTOR_NESTED_MAX_COLUMNS) {
    l->rc = GDEFCORE_ERR_LIMIT;
    return;
  }
  c = (GDEFSTOR_NestedColumn *)mem(l, l->v->field_count * sizeof *c);
  if (c == NULL) {
    return;
  }
  for (i = 0; i < l->v->field_count; i++) {
    c[i].size = sizeof c[i];
    if (!leaf_operand(l, &l->v->fields[i].leaf, &c[i].operand)) {
      return;
    }
    l->out->column_of[i] = i;
  }
  l->out->query.columns = c;
  l->out->query.column_count = l->v->field_count;
}

GDEFCORE_Result gdefcore_viewdef_lower(GDEFCORE_Catalog * catalog,
    const GDEFCORE_ViewDef_Resolved * resolved, const VdRequest * request,
    VdQuery ** out) {
  Lower l;
  GDEFCORE_Plan * plan = NULL;
  GDEFCORE_Result rc;
  uint64_t page;
  if (catalog == NULL || resolved == NULL || request == NULL || out == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out = NULL;
  memset(&l, 0, sizeof l);
  l.v = resolved;
  l.q = request;
  rc = gdefcore_viewdef_bind(resolved, request->values, request->value_count,
      request->principal, request->principal_len, &l.bound);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = gdefcore_plan_create(catalog, resolved->base, strlen(resolved->base),
      request->principal, request->principal_len, request->now, &plan);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  l.plan = plan;
  l.out = (VdQuery *)mem(&l, sizeof *l.out);
  if (l.out != NULL) {
    l.out->plan = plan;
    l.out->node_of =
        (size_t *)mem(&l, resolved->node_count * sizeof *l.out->node_of);
    l.out->column_of =
        (size_t *)mem(&l, resolved->field_count * sizeof *l.out->column_of);
    l.nodes = (GDEFSTOR_NestedNode *)mem(&l,
        GDEFSTOR_NESTED_MAX_NODES * sizeof *l.nodes);
  }
  if (l.rc == GDEFCORE_OK) {
    lower_nodes(&l, catalog);
  }
  /* A named path's condition on the record it reaches. */
  if (l.rc == GDEFCORE_OK) {
    size_t i;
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
  if (l.rc != GDEFCORE_OK) {
    gdefcore_plan_free(plan);
    return l.rc;
  }
  page = request->page == 0 ? 1 : request->page;
  l.out->query.size = sizeof l.out->query;
  l.out->query.nodes = l.nodes;
  l.out->query.node_count = l.node_count;
  l.out->query.languages = request->languages;
  l.out->query.language_count = request->language_count;
  l.out->query.limit = resolved->page_size;
  l.out->query.offset = resolved->page_size != 0 &&
                                page - 1 > UINT64_MAX / resolved->page_size
                            ? UINT64_MAX
                            : (page - 1) * resolved->page_size;
  l.out->query.row_budget = request->row_budget;
  *out = l.out;
  return GDEFCORE_OK;
}

void gdefcore_viewdef_query_free(VdQuery * query) {
  if (query != NULL) {
    gdefcore_plan_free(query->plan);
  }
}
