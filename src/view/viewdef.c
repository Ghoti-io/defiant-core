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
 * @file viewdef.c
 *
 * Stored view definitions: the `core.viewdef` type, writing one, reading it
 * back, and what an apply refuses.
 */

#include <ghoti.io/defiant-core/access.h>
#include <ghoti.io/defiant-core/viewdef.h>
#include <ghoti.io/defiant-core/namespace.h>

#include "../entity/entity_internal.h"
#include "viewdef_internal.h"

#include <ghoti.io/cutil/allocator.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { kWhy = 1024, kRefusal = kWhy + 256 };

static const char kType[] = GDEFCORE_VIEWDEF_TYPE;
static const char kLang[] = "en";

/* ---- the operators ------------------------------------------------------ */

static const char * const kOpsText[] = {"=", "!=", "in", "contains",
    "starts-with", NULL};
static const char * const kOpsReference[] = {"=", "!=", "in", NULL};
static const char * const kOpsBool[] = {"=", "!=", "in", NULL};
static const char * const kOpsOrdered[] = {"=", "!=", "<", "<=", ">", ">=", "in",
    NULL};
static const char * const kOpsNone[] = {NULL};

const char * const * gdefcore_view_operators(int field_type, size_t * out_count) {
  const char * const * t = kOpsNone;
  switch (field_type) {
  case GDEFSTOR_FIELD_TEXT:
    t = kOpsText;
    break;
  case GDEFSTOR_FIELD_REFERENCE:
    t = kOpsReference;
    break;
  case GDEFSTOR_FIELD_BOOLEAN:
    t = kOpsBool;
    break;
  case GDEFSTOR_FIELD_INTEGER:
  case GDEFSTOR_FIELD_DECIMAL:
  case GDEFSTOR_FIELD_FLOAT:
  case GDEFSTOR_FIELD_DATE:
  case GDEFSTOR_FIELD_DATETIME:
    t = kOpsOrdered;
    break;
  default:
    break;
  }
  if (out_count != NULL) {
    size_t n = 0;
    while (t[n] != NULL) {
      n += 1;
    }
    *out_count = n;
  }
  return t;
}

/* ---- who may write one -------------------------------------------------- */

static GDEFCORE_Result declare_permission(GDEFCORE_Catalog * catalog,
    const char * label, const char * action) {
  GDEFCORE_Permission perm;
  memset(&perm, 0, sizeof perm);
  perm.size = sizeof perm;
  perm.label = label;
  perm.label_len = strlen(label);
  perm.module_name = "core";
  perm.module_name_len = 4;
  perm.action = action;
  perm.action_len = strlen(action);
  perm.condition = GDEFCORE_ACCESS_ANY;
  perm.type_name = kType;
  perm.type_name_len = sizeof kType - 1;
  return gdefcore_access_declare(catalog, &perm);
}

GDEFCORE_Result gdefcore_view_declare_edit(GDEFCORE_Catalog * catalog) {
  GDEFCORE_Result rc;
  if (catalog == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = declare_permission(catalog, GDEFCORE_VIEW_EDIT_LABEL,
      GDEFCORE_VIEW_EDIT);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* Writing a stored view with access checks off. */
  return declare_permission(catalog, GDEFCORE_VIEW_UNCHECKED_LABEL,
      GDEFCORE_VIEW_UNCHECKED);
}

int gdefcore_view_may_edit(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request) {
  if (catalog == NULL || request == NULL) {
    return 0;
  }
  return gdefcore_access_permits(catalog, request, GDEFCORE_VIEW_EDIT,
      sizeof GDEFCORE_VIEW_EDIT - 1) != 0;
}

GDEFCORE_Result gdefcore_view_authorize(GDEFCORE_Changeset * changeset,
    GDEFCORE_Request * request) {
  static const char kNotAllowed[] = "That edit is not allowed.";
  size_t touched;
  size_t i;
  if (changeset == NULL || request == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  touched = gdefcore_changeset_touched_count(changeset);
  for (i = 0; i < touched; i++) {
    const char * id = NULL;
    size_t id_len = 0;
    const char * type = NULL;
    size_t type_len = 0;
    int op = 0;
    if (gdefcore_changeset_touched_at(changeset, i, &id, &id_len, &type,
            &type_len, &op) != GDEFCORE_OK ||
        !gdefcore_ent_span_eq(type, type_len, kType, sizeof kType - 1)) {
      continue;
    }
    if (!gdefcore_view_may_edit(gdefcore_changeset_catalog(changeset),
            request)) {
      (void)gdefcore_changeset_set_refusal(changeset, kNotAllowed,
          sizeof kNotAllowed - 1);
      return GDEFCORE_ERR_INVALID;
    }
    /* Who may write one with access checks off is a further question. */
    return gdefcore_viewdef_authorize(changeset, request);
  }
  return GDEFCORE_OK;
}

/* ---- the type ----------------------------------------------------------- */

static void text_field(GDEFCORE_Field * f, const char * name, int required) {
  memset(f, 0, sizeof *f);
  f->size = sizeof *f;
  f->name = name;
  f->name_len = strlen(name);
  f->required = required;
}

static void group_field(GDEFCORE_Field * f, const char * name,
    const GDEFCORE_Field * children, size_t count) {
  text_field(f, name, 0);
  f->type = GDEFSTOR_FIELD_GROUP;
  f->many = 1;
  f->children = children;
  f->child_count = count;
}

/* One save holds a bounded number of items under one group, so the shown
 * paths are kept in two columns. */
enum { kPerColumn = 32 };

GDEFCORE_Result gdefcore_viewdef_declare(GDEFCORE_Catalog * catalog) {
  GDEFCORE_Field cell[4];
  GDEFCORE_Field key[2];
  GDEFCORE_Field list[5];
  GDEFCORE_Field sort[3];
  GDEFCORE_Field binding[3];
  GDEFCORE_Field filter[4];
  GDEFCORE_Field arg[3];
  GDEFCORE_Field column[1];
  GDEFCORE_Field rule[3];
  GDEFCORE_Field action[1];
  GDEFCORE_Field fields[14];
  int kind = 0;
  if (catalog == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  if (gdefcore_type_kind(catalog, kType, sizeof kType - 1, &kind) ==
      GDEFCORE_OK) {
    return GDEFCORE_OK;
  }
  text_field(&cell[0], "path", 1);
  text_field(&cell[1], "label", 0);
  text_field(&cell[2], "template", 0);
  text_field(&cell[3], "each", 0);
  group_field(&column[0], "fields", cell, 4);
  text_field(&key[0], "path", 1);
  text_field(&key[1], "descending", 0);
  text_field(&list[0], "path", 1);
  text_field(&list[1], "cap", 0);
  text_field(&list[2], "trim", 0);
  text_field(&list[3], "optional", 0);
  group_field(&list[4], "sorts", key, 2);
  text_field(&sort[0], "name", 1);
  text_field(&sort[1], "label", 0);
  group_field(&sort[2], "keys", key, 2);
  text_field(&binding[0], "param", 1);
  text_field(&binding[1], "arg", 0);
  text_field(&binding[2], "constant", 0);
  text_field(&filter[0], "optional", 0);
  text_field(&filter[1], "condition", 0);
  text_field(&filter[2], "filter", 0);
  group_field(&filter[3], "bindings", binding, 3);
  text_field(&arg[0], "name", 1);
  text_field(&arg[1], "source", 1);
  text_field(&arg[2], "value", 0);
  text_field(&fields[0], "name", 1);
  text_field(&fields[1], "base", 1);
  text_field(&fields[2], "page_size", 1);
  text_field(&fields[3], "permission", 0);
  group_field(&fields[4], "columns", column, 1);
  group_field(&fields[5], "lists", list, 5);
  group_field(&fields[6], "sorts", sort, 3);
  group_field(&fields[7], "filters", filter, 4);
  group_field(&fields[8], "args", arg, 3);
  text_field(&fields[9], "unchecked", 0);
  text_field(&rule[0], "path", 0); /* none: emptied by a restore */
  text_field(&rule[1], "unchecked", 0);
  text_field(&rule[2], "unpublished", 0);
  group_field(&fields[10], "rules", rule, 3);
  text_field(&fields[11], "template", 0);
  text_field(&action[0], "name", 0);
  group_field(&fields[12], "actions", action, 1);
  text_field(&fields[13], "format", 0); /* none: a page */
  return gdefcore_type_define(catalog, kType, sizeof kType - 1,
      GDEFCORE_TYPE_CONFIG, fields, 14);
}

/* ---- a definition read back --------------------------------------------- */

typedef struct Block {
  struct Block * next;
  void * align;
} Block;

typedef struct Owned {
  GDEFCORE_ViewDef def; /* first: the caller holds this */
  const GDEFCORE_Allocator * alloc;
  Block * blocks;
  GDEFCORE_Result rc;
} Owned;

static void * owned_take(Owned * o, size_t size) {
  Block * b;
  if (o->rc != GDEFCORE_OK) {
    return NULL;
  }
  b = (Block *)gcu_allocator_calloc(o->alloc, 1, sizeof *b + size);
  if (b == NULL) {
    o->rc = GDEFCORE_ERR_OOM;
    return NULL;
  }
  b->next = o->blocks;
  o->blocks = b;
  return b + 1;
}

void gdefcore_viewdef_def_free(GDEFCORE_ViewDef * def) {
  void * whole = def; /* the definition is the first member */
  Owned * o = (Owned *)whole;
  Block * b;
  if (o == NULL) {
    return;
  }
  for (b = o->blocks; b != NULL;) {
    Block * next = b->next;
    gcu_allocator_free(o->alloc, b);
    b = next;
  }
  gcu_allocator_free(o->alloc, o);
}

/* A copy of value @p field of item @p item: NULL with a length of 0 when it
 * has none. */
static const char * take(Owned * o, const GDEFCORE_Tree * tree, size_t item,
    const char * field, size_t * len) {
  const char * text = NULL;
  char * copy;
  size_t n = 0;
  *len = 0;
  if (gdefcore_tree_get(tree, item, field, strlen(field), &text, &n) !=
          GDEFCORE_OK ||
      text == NULL) {
    return NULL;
  }
  copy = (char *)owned_take(o, n + 1);
  if (copy == NULL) {
    return NULL;
  }
  memcpy(copy, text, n);
  *len = n;
  return copy;
}

/* The same, which must be there. */
static const char * need(Owned * o, const GDEFCORE_Tree * tree, size_t item,
    const char * field, size_t * len) {
  const char * text = take(o, tree, item, field, len);
  if (text == NULL && o->rc == GDEFCORE_OK) {
    o->rc = GDEFCORE_ERR_INVALID;
  }
  return text != NULL ? text : "";
}

/* A number as this library writes one: digits with no leading zero. */
static uint64_t number(Owned * o, const char * text, size_t len) {
  uint64_t v = 0;
  size_t i;
  if (len == 0 || len > 19 || (len > 1 && text[0] == '0')) {
    o->rc = o->rc == GDEFCORE_OK ? GDEFCORE_ERR_INVALID : o->rc;
    return 0;
  }
  for (i = 0; i < len; i++) {
    if (text[i] < '0' || text[i] > '9') {
      o->rc = o->rc == GDEFCORE_OK ? GDEFCORE_ERR_INVALID : o->rc;
      return 0;
    }
    v = v * 10 + (uint64_t)(text[i] - '0');
  }
  return v;
}

/* A flag: absent, `1`, or `0` where a restore has taken it off. */
static int flag(Owned * o, const GDEFCORE_Tree * tree, size_t item,
    const char * field) {
  size_t len = 0;
  const char * text = take(o, tree, item, field, &len);
  if (text == NULL) {
    return 0;
  }
  if (len != 1 || (text[0] != '1' && text[0] != '0')) {
    o->rc = o->rc == GDEFCORE_OK ? GDEFCORE_ERR_INVALID : o->rc;
  }
  return text[0] == '1';
}

/* The items under @p field of @p item, and room for one struct of @p size
 * for each. */
static void * items(Owned * o, const GDEFCORE_Tree * tree, size_t item,
    const char * field, size_t size, size_t * count) {
  *count = gdefcore_tree_child_count(tree, item, field, strlen(field));
  return owned_take(o, (*count + 1) * size);
}

static size_t child(Owned * o, const GDEFCORE_Tree * tree, size_t item,
    const char * field, size_t k) {
  size_t at = 0;
  if (gdefcore_tree_child(tree, item, field, strlen(field), k, &at) !=
          GDEFCORE_OK &&
      o->rc == GDEFCORE_OK) {
    o->rc = GDEFCORE_ERR_INVALID;
  }
  return at;
}

static const GDEFCORE_ViewDef_SortKey * read_keys(Owned * o,
    const GDEFCORE_Tree * tree, size_t item, const char * field,
    size_t * count) {
  GDEFCORE_ViewDef_SortKey * keys = (GDEFCORE_ViewDef_SortKey *)items(o, tree,
      item, field, sizeof *keys, count);
  size_t i;
  for (i = 0; o->rc == GDEFCORE_OK && i < *count; i++) {
    size_t at = child(o, tree, item, field, i);
    keys[i].size = sizeof keys[i];
    keys[i].path = need(o, tree, at, "path", &keys[i].path_len);
    keys[i].descending = flag(o, tree, at, "descending");
  }
  return keys;
}

static void read_def(Owned * o, const GDEFCORE_Tree * tree) {
  GDEFCORE_ViewDef * d = &o->def;
  GDEFCORE_ViewDef_Field * fields;
  GDEFCORE_ViewDef_List * lists;
  GDEFCORE_ViewDef_Sort * sorts;
  GDEFCORE_ViewDef_Filter * filters;
  GDEFCORE_ViewDef_Arg * args;
  const char * text;
  size_t len = 0;
  size_t columns;
  size_t total = 0;
  size_t i;
  size_t k;
  d->size = sizeof *d;
  d->name = need(o, tree, 0, "name", &d->name_len);
  d->base = need(o, tree, 0, "base", &d->base_len);
  d->permission = take(o, tree, 0, "permission", &d->permission_len);
  text = need(o, tree, 0, "page_size", &len);
  d->page_size = number(o, text, len);
  columns = gdefcore_tree_child_count(tree, 0, "columns", 7);
  for (i = 0; i < columns; i++) {
    total += gdefcore_tree_child_count(tree, child(o, tree, 0, "columns", i),
        "fields", 6);
  }
  fields = (GDEFCORE_ViewDef_Field *)owned_take(o,
      (total + 1) * sizeof *fields);
  d->fields = fields;
  for (i = 0; o->rc == GDEFCORE_OK && i < columns; i++) {
    size_t column = child(o, tree, 0, "columns", i);
    size_t n = gdefcore_tree_child_count(tree, column, "fields", 6);
    for (k = 0; o->rc == GDEFCORE_OK && k < n; k++) {
      size_t at = child(o, tree, column, "fields", k);
      GDEFCORE_ViewDef_Field * f = &fields[d->field_count];
      f->size = sizeof *f;
      f->path = need(o, tree, at, "path", &f->path_len);
      f->label = take(o, tree, at, "label", &f->label_len);
      f->value_template = take(o, tree, at, "template",
          &f->value_template_len);
      f->value_each = flag(o, tree, at, "each");
      d->field_count += 1;
    }
  }
  lists = (GDEFCORE_ViewDef_List *)items(o, tree, 0, "lists", sizeof *lists,
      &d->list_count);
  d->lists = lists;
  for (i = 0; o->rc == GDEFCORE_OK && i < d->list_count; i++) {
    size_t at = child(o, tree, 0, "lists", i);
    GDEFCORE_ViewDef_List * l = &lists[i];
    l->size = sizeof *l;
    l->path = need(o, tree, at, "path", &l->path_len);
    text = take(o, tree, at, "cap", &len);
    l->cap = text != NULL ? number(o, text, len) : 0;
    l->trim = take(o, tree, at, "trim", &l->trim_len);
    l->optional = flag(o, tree, at, "optional");
    l->sorts = read_keys(o, tree, at, "sorts", &l->sort_count);
  }
  sorts = (GDEFCORE_ViewDef_Sort *)items(o, tree, 0, "sorts", sizeof *sorts,
      &d->sort_count);
  d->sorts = sorts;
  for (i = 0; o->rc == GDEFCORE_OK && i < d->sort_count; i++) {
    size_t at = child(o, tree, 0, "sorts", i);
    GDEFCORE_ViewDef_Sort * s = &sorts[i];
    s->size = sizeof *s;
    s->name = need(o, tree, at, "name", &s->name_len);
    s->label = take(o, tree, at, "label", &s->label_len);
    s->keys = read_keys(o, tree, at, "keys", &s->key_count);
  }
  filters = (GDEFCORE_ViewDef_Filter *)items(o, tree, 0, "filters",
      sizeof *filters, &d->filter_count);
  d->filters = filters;
  for (i = 0; o->rc == GDEFCORE_OK && i < d->filter_count; i++) {
    size_t at = child(o, tree, 0, "filters", i);
    GDEFCORE_ViewDef_Filter * f = &filters[i];
    GDEFCORE_ViewDef_Binding * bindings;
    f->size = sizeof *f;
    f->optional = flag(o, tree, at, "optional");
    f->condition = take(o, tree, at, "condition", &f->condition_len);
    f->name = take(o, tree, at, "filter", &f->name_len);
    bindings = (GDEFCORE_ViewDef_Binding *)items(o, tree, at, "bindings",
        sizeof *bindings, &f->binding_count);
    f->bindings = bindings;
    if ((f->condition == NULL) == (f->name == NULL) ||
        (f->name == NULL && f->binding_count > 0)) {
      o->rc = o->rc == GDEFCORE_OK ? GDEFCORE_ERR_INVALID : o->rc;
    }
    for (k = 0; o->rc == GDEFCORE_OK && k < f->binding_count; k++) {
      size_t b = child(o, tree, at, "bindings", k);
      bindings[k].size = sizeof bindings[k];
      bindings[k].param = need(o, tree, b, "param", &bindings[k].param_len);
      bindings[k].arg = take(o, tree, b, "arg", &bindings[k].arg_len);
      bindings[k].constant =
          take(o, tree, b, "constant", &bindings[k].constant_len);
    }
  }
  args = (GDEFCORE_ViewDef_Arg *)items(o, tree, 0, "args", sizeof *args,
      &d->arg_count);
  d->args = args;
  for (i = 0; o->rc == GDEFCORE_OK && i < d->arg_count; i++) {
    size_t at = child(o, tree, 0, "args", i);
    GDEFCORE_ViewDef_Arg * a = &args[i];
    uint64_t source;
    a->size = sizeof *a;
    a->name = need(o, tree, at, "name", &a->name_len);
    text = need(o, tree, at, "source", &len);
    source = number(o, text, len);
    a->source = source <= 1000 ? (int)source : -1;
    a->value = take(o, tree, at, "value", &a->value_len);
  }
  d->unchecked = flag(o, tree, 0, "unchecked");
  {
    size_t n = 0;
    GDEFCORE_ViewDef_PathRule * rules = (GDEFCORE_ViewDef_PathRule *)items(o,
        tree, 0, "rules", sizeof *rules, &n);
    d->rules = rules;
    for (i = 0; o->rc == GDEFCORE_OK && i < n; i++) {
      size_t at = child(o, tree, 0, "rules", i);
      GDEFCORE_ViewDef_PathRule * rule = &rules[d->rule_count];
      const char * path = NULL;
      size_t path_len = 0;
      /* One a restore emptied holds nothing at all. A rule with a path and
       * neither flag is kept, for the resolver to refuse. */
      if (gdefcore_tree_get(tree, at, "path", 4, &path, &path_len) !=
              GDEFCORE_OK ||
          path == NULL || path_len == 0) {
        if (!flag(o, tree, at, "unchecked") &&
            !flag(o, tree, at, "unpublished")) {
          continue;
        }
      }
      rule->size = sizeof *rule;
      rule->path = need(o, tree, at, "path", &rule->path_len);
      rule->unchecked = flag(o, tree, at, "unchecked");
      rule->unpublished = flag(o, tree, at, "unpublished");
      d->rule_count += 1;
    }
  }
  d->template_name = take(o, tree, 0, "template", &d->template_name_len);
  text = take(o, tree, 0, "format", &len);
  if (text != NULL) {
    if (gdefcore_ent_span_eq(text, len, "csv", 3)) {
      d->format = GDEFCORE_VIEWDEF_CSV;
    } else if (gdefcore_ent_span_eq(text, len, "json", 4)) {
      d->format = GDEFCORE_VIEWDEF_JSON;
    } else {
      o->rc = o->rc == GDEFCORE_OK ? GDEFCORE_ERR_INVALID : o->rc;
    }
  }
  {
    GDEFCORE_ViewDef_Action * actions = (GDEFCORE_ViewDef_Action *)items(o,
        tree, 0, "actions", sizeof *actions, &d->action_count);
    d->actions = actions;
    for (i = 0; o->rc == GDEFCORE_OK && i < d->action_count; i++) {
      size_t at = child(o, tree, 0, "actions", i);
      actions[i].size = sizeof actions[i];
      actions[i].name = need(o, tree, at, "name", &actions[i].name_len);
    }
  }
}

/* The definition stored in entity @p id as @p view reads it through
 * @p changeset. ::GDEFCORE_ERR_INVALID when what is there is not one. */
static GDEFCORE_Result load(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * changeset, int view, const char * id,
    size_t id_len, GDEFCORE_ViewDef ** out) {
  GDEFCORE_Tree * tree = NULL;
  GDEFCORE_Result rc;
  *out = NULL;
  rc = gdefcore_entity_tree(catalog, changeset, view, id, id_len, kLang, 2,
      &tree);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = gdefcore_viewdef_of_tree(catalog, tree, out);
  gdefcore_tree_free(tree);
  return rc;
}

GDEFCORE_Result gdefcore_viewdef_of_tree(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Tree * tree, GDEFCORE_ViewDef ** out) {
  Owned * o;
  GDEFCORE_Result rc;
  *out = NULL;
  o = (Owned *)gcu_allocator_calloc(catalog->alloc, 1, sizeof *o);
  if (o == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  o->alloc = catalog->alloc;
  read_def(o, tree);
  rc = o->rc;
  if (rc != GDEFCORE_OK) {
    gdefcore_viewdef_def_free(&o->def);
    return rc;
  }
  *out = &o->def;
  return GDEFCORE_OK;
}

/* The name kept in entity @p id, through @p changeset; *out is NULL when it
 * has none. Free with gdefcore_text_free(). */
static GDEFCORE_Result stored_name(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * changeset, int view, const char * id,
    size_t id_len, char ** out, size_t * out_len) {
  char ** texts = NULL;
  size_t * lens = NULL;
  size_t count = 0;
  GDEFCORE_Result rc = gdefcore_entity_values(catalog, changeset, view, id,
      id_len, kLang, 2, "name", 4, &texts, &lens, &count);
  *out = NULL;
  *out_len = 0;
  if (rc == GDEFCORE_ERR_INVALID) {
    return GDEFCORE_OK;
  }
  if (rc == GDEFCORE_OK && count > 0) {
    *out = (char *)gcu_allocator_calloc(catalog->alloc, 1, lens[0] + 1);
    if (*out == NULL) {
      rc = GDEFCORE_ERR_OOM;
    } else {
      memcpy(*out, texts[0], lens[0]);
      *out_len = lens[0];
    }
  }
  gdefcore_values_free(catalog, texts, lens, count);
  return rc;
}

/* The ids of the stored views, none before the type is declared. */
static GDEFCORE_Result stored_ids(GDEFCORE_Catalog * catalog, char *** ids,
    size_t * count) {
  int kind = 0;
  GDEFCORE_Result rc;
  *ids = NULL;
  *count = 0;
  rc = gdefcore_type_kind(catalog, kType, sizeof kType - 1, &kind);
  if (rc == GDEFCORE_ERR_INVALID) {
    return GDEFCORE_OK;
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  return gdefcore_entity_ids(catalog, kType, sizeof kType - 1, ids, count);
}

/* The committed view called @p name as @p view reads it:
 * ::GDEFCORE_ERR_INVALID when there is none. */
static GDEFCORE_Result find(GDEFCORE_Catalog * catalog, int view,
    const char * name, size_t name_len,
    char id[GDEFCORE_PUBLIC_ID_LEN + 1]) {
  char ** ids = NULL;
  size_t count = 0;
  size_t i;
  int found = 0;
  GDEFCORE_Result rc = stored_ids(catalog, &ids, &count);
  for (i = 0; rc == GDEFCORE_OK && !found && i < count; i++) {
    char * got = NULL;
    size_t n = 0;
    rc = stored_name(catalog, NULL, view, ids[i], strlen(ids[i]), &got, &n);
    if (rc == GDEFCORE_OK && got != NULL &&
        gdefcore_ent_span_eq(got, n, name, name_len) &&
        strlen(ids[i]) == GDEFCORE_PUBLIC_ID_LEN) {
      memcpy(id, ids[i], GDEFCORE_PUBLIC_ID_LEN + 1);
      found = 1;
    }
    gcu_allocator_free(catalog->alloc, got);
  }
  gdefcore_ids_free(catalog, ids, count);
  return rc == GDEFCORE_OK && !found ? GDEFCORE_ERR_INVALID : rc;
}

/* The view called @p name as @p view reads it. */
static GDEFCORE_Result get_as(GDEFCORE_Catalog * catalog, int view,
    const char * name, size_t name_len, GDEFCORE_ViewDef ** out_def) {
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_Result rc;
  if (catalog == NULL || name == NULL || out_def == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_def = NULL;
  rc = find(catalog, view, name, name_len, id);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  return load(catalog, NULL, view, id, GDEFCORE_PUBLIC_ID_LEN, out_def);
}

GDEFCORE_Result gdefcore_viewdef_get(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, GDEFCORE_ViewDef ** out_def) {
  return get_as(catalog, GDEFCORE_VIEW_CURRENT, name, name_len, out_def);
}

GDEFCORE_Result gdefcore_viewdef_published(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, GDEFCORE_ViewDef ** out_def) {
  return get_as(catalog, GDEFCORE_VIEW_PUBLISHED, name, name_len, out_def);
}

/* ---- two definitions ----------------------------------------------------- */

static int same_text(const char * a, size_t an, const char * b, size_t bn) {
  return an == bn && (an == 0 || memcmp(a, b, an) == 0);
}

#define SAME(field)                                                            \
  same_text(a->field, a->field##_len, b->field, b->field##_len)

static int same_keys(const GDEFCORE_ViewDef_SortKey * x,
    const GDEFCORE_ViewDef_SortKey * y, size_t n) {
  size_t i;
  for (i = 0; i < n; i++) {
    const GDEFCORE_ViewDef_SortKey * a = &x[i];
    const GDEFCORE_ViewDef_SortKey * b = &y[i];
    if (!SAME(path) || !a->descending != !b->descending) {
      return 0;
    }
  }
  return 1;
}

static int same_parts(const GDEFCORE_ViewDef * x, const GDEFCORE_ViewDef * y) {
  size_t i;
  size_t k;
  for (i = 0; i < x->field_count; i++) {
    const GDEFCORE_ViewDef_Field * a = &x->fields[i];
    const GDEFCORE_ViewDef_Field * b = &y->fields[i];
    if (!SAME(path) || !SAME(label) || !SAME(value_template) ||
        !a->value_each != !b->value_each) {
      return 0;
    }
  }
  for (i = 0; i < x->list_count; i++) {
    const GDEFCORE_ViewDef_List * a = &x->lists[i];
    const GDEFCORE_ViewDef_List * b = &y->lists[i];
    if (!SAME(path) || !SAME(trim) || a->cap != b->cap ||
        !a->optional != !b->optional || a->sort_count != b->sort_count ||
        !same_keys(a->sorts, b->sorts, a->sort_count)) {
      return 0;
    }
  }
  for (i = 0; i < x->filter_count; i++) {
    const GDEFCORE_ViewDef_Filter * f = &x->filters[i];
    const GDEFCORE_ViewDef_Filter * g = &y->filters[i];
    if (!same_text(f->condition, f->condition_len, g->condition,
            g->condition_len) ||
        !same_text(f->name, f->name_len, g->name, g->name_len) ||
        !f->optional != !g->optional ||
        f->binding_count != g->binding_count) {
      return 0;
    }
    for (k = 0; k < f->binding_count; k++) {
      const GDEFCORE_ViewDef_Binding * a = &f->bindings[k];
      const GDEFCORE_ViewDef_Binding * b = &g->bindings[k];
      if (!SAME(param) || !SAME(arg) || !SAME(constant)) {
        return 0;
      }
    }
  }
  for (i = 0; i < x->sort_count; i++) {
    const GDEFCORE_ViewDef_Sort * a = &x->sorts[i];
    const GDEFCORE_ViewDef_Sort * b = &y->sorts[i];
    if (!SAME(name) || !SAME(label) || a->key_count != b->key_count ||
        !same_keys(a->keys, b->keys, a->key_count)) {
      return 0;
    }
  }
  for (i = 0; i < x->arg_count; i++) {
    const GDEFCORE_ViewDef_Arg * a = &x->args[i];
    const GDEFCORE_ViewDef_Arg * b = &y->args[i];
    if (!SAME(name) || !SAME(value) || a->source != b->source) {
      return 0;
    }
  }
  for (i = 0; i < x->rule_count; i++) {
    const GDEFCORE_ViewDef_PathRule * a = &x->rules[i];
    const GDEFCORE_ViewDef_PathRule * b = &y->rules[i];
    if (!SAME(path) || !a->unchecked != !b->unchecked ||
        !a->unpublished != !b->unpublished) {
      return 0;
    }
  }
  for (i = 0; i < x->action_count; i++) {
    const GDEFCORE_ViewDef_Action * a = &x->actions[i];
    const GDEFCORE_ViewDef_Action * b = &y->actions[i];
    if (!SAME(name)) {
      return 0;
    }
  }
  return 1;
}

int gdefcore_viewdef_same(const GDEFCORE_ViewDef * a,
    const GDEFCORE_ViewDef * b) {
  if (a == NULL || b == NULL || a->size != sizeof *a || b->size != sizeof *b) {
    return 0;
  }
  return SAME(name) && SAME(base) && SAME(permission) && SAME(template_name) &&
         a->page_size == b->page_size && a->format == b->format &&
         !a->unchecked == !b->unchecked && a->field_count == b->field_count &&
         a->list_count == b->list_count &&
         a->filter_count == b->filter_count &&
         a->sort_count == b->sort_count && a->arg_count == b->arg_count &&
         a->rule_count == b->rule_count &&
         a->action_count == b->action_count && same_parts(a, b);
}

#undef SAME

void gdefcore_viewdef_names_free(GDEFCORE_Catalog * catalog, char ** names,
    size_t count) {
  size_t i;
  if (catalog == NULL || names == NULL) {
    return;
  }
  for (i = 0; i < count; i++) {
    gcu_allocator_free(catalog->alloc, names[i]);
  }
  gcu_allocator_free(catalog->alloc, names);
}

static int by_bytes(const void * a, const void * b) {
  return strcmp(*(char * const *)a, *(char * const *)b);
}

GDEFCORE_Result gdefcore_viewdef_names(GDEFCORE_Catalog * catalog,
    char *** out_names, size_t * out_count) {
  char ** ids = NULL;
  char ** names;
  size_t count = 0;
  size_t have = 0;
  size_t i;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_names == NULL || out_count == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_names = NULL;
  *out_count = 0;
  rc = stored_ids(catalog, &ids, &count);
  if (rc != GDEFCORE_OK || count == 0) {
    gdefcore_ids_free(catalog, ids, count);
    return rc;
  }
  names = (char **)gcu_allocator_calloc(catalog->alloc, count, sizeof *names);
  if (names == NULL) {
    rc = GDEFCORE_ERR_OOM;
  }
  for (i = 0; rc == GDEFCORE_OK && i < count; i++) {
    size_t n = 0;
    rc = stored_name(catalog, NULL, GDEFCORE_VIEW_CURRENT, ids[i],
        strlen(ids[i]), &names[have], &n);
    have += names[have] != NULL;
  }
  gdefcore_ids_free(catalog, ids, count);
  if (rc != GDEFCORE_OK || have == 0) {
    gdefcore_viewdef_names_free(catalog, names, have);
    return rc;
  }
  qsort(names, have, sizeof *names, by_bytes);
  *out_names = names;
  *out_count = have;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_viewdef_resolve(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, GDEFCORE_ViewDef_Resolved ** out,
    char * why, size_t why_cap) {
  GDEFCORE_ViewDef * def = NULL;
  GDEFCORE_Result rc;
  if (out == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out = NULL;
  if (why != NULL && why_cap > 0) {
    why[0] = '\0';
  }
  rc = gdefcore_viewdef_get(catalog, name, name_len, &def);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_viewdef_resolve_from(catalog, NULL, def, out, why, why_cap);
  }
  gdefcore_viewdef_def_free(def);
  return rc;
}

/* ---- writing one -------------------------------------------------------- */

typedef struct Put {
  GDEFCORE_Tree * tree;
  GDEFCORE_Result rc;
} Put;

static void put(Put * p, size_t item, const char * field, const char * text,
    size_t len) {
  if (p->rc == GDEFCORE_OK && text != NULL && len > 0) {
    p->rc = gdefcore_tree_set(p->tree, item, field, strlen(field), text, len);
  }
}

static void put_text(Put * p, size_t item, const char * field,
    const char * text) {
  put(p, item, field, text, text != NULL ? strlen(text) : 0);
}

static void put_number(Put * p, size_t item, const char * field, uint64_t v) {
  char text[24];
  (void)snprintf(text, sizeof text, "%llu", (unsigned long long)v);
  put_text(p, item, field, text);
}

static size_t add(Put * p, size_t parent, const char * field) {
  size_t item = 0;
  if (p->rc == GDEFCORE_OK) {
    p->rc = gdefcore_tree_add(p->tree, parent, field, strlen(field), 0, &item);
  }
  return item;
}

static void put_keys(Put * p, size_t parent, const char * field,
    const VdKey * keys, size_t count) {
  size_t i;
  for (i = 0; i < count; i++) {
    size_t at = add(p, parent, field);
    put_text(p, at, "path", keys[i].path);
    put_text(p, at, "descending", keys[i].descending ? "1" : "");
  }
}

/* The tree of @p def: paths and conditions as @p r, which it resolved to,
 * writes them in full. */
static void put_def(Put * p, const GDEFCORE_ViewDef * def,
    const GDEFCORE_ViewDef_Resolved * r) {
  size_t column = 0;
  size_t i;
  size_t k;
  put(p, 0, "name", def->name, def->name_len);
  put(p, 0, "base", def->base, def->base_len);
  put_number(p, 0, "page_size", def->page_size);
  put(p, 0, "permission", def->permission, def->permission_len);
  for (i = 0; i < r->field_count; i++) {
    size_t at;
    if (i % kPerColumn == 0) {
      column = add(p, 0, "columns");
    }
    at = add(p, column, "fields");
    put_text(p, at, "path", r->fields[i].path);
    put(p, at, "label", def->fields[i].label, def->fields[i].label_len);
    put(p, at, "template", def->fields[i].value_template,
        def->fields[i].value_template_len);
    put_text(p, at, "each", def->fields[i].value_each ? "1" : "");
  }
  for (i = 0; i < r->list_count; i++) {
    const VdList * l = &r->lists[i];
    size_t at = add(p, 0, "lists");
    put_text(p, at, "path", l->path);
    if (l->cap > 0) {
      put_number(p, at, "cap", l->cap);
    }
    put_text(p, at, "trim", l->trim != NULL ? l->trim->text : "");
    put_text(p, at, "optional", l->optional ? "1" : "");
    put_keys(p, at, "sorts", l->keys, l->key_count);
  }
  for (i = 0; i < r->sort_count; i++) {
    size_t at = add(p, 0, "sorts");
    put_text(p, at, "name", r->sorts[i].name);
    put_text(p, at, "label", r->sorts[i].label);
    put_keys(p, at, "keys", r->sorts[i].keys, r->sorts[i].key_count);
  }
  for (i = 0; i < def->filter_count; i++) {
    const GDEFCORE_ViewDef_Filter * f = &def->filters[i];
    size_t at = add(p, 0, "filters");
    put_text(p, at, "optional", f->optional ? "1" : "");
    if (r->filters[i].name == NULL) {
      put_text(p, at, "condition", r->filters[i].cond->text);
      continue;
    }
    put_text(p, at, "filter", r->filters[i].name);
    for (k = 0; k < f->binding_count; k++) {
      const GDEFCORE_ViewDef_Binding * b = &f->bindings[k];
      size_t to = add(p, at, "bindings");
      put(p, to, "param", b->param, b->param_len);
      put(p, to, "arg", b->arg, b->arg_len);
      put(p, to, "constant", b->constant, b->constant_len);
    }
  }
  for (i = 0; i < def->arg_count; i++) {
    const GDEFCORE_ViewDef_Arg * a = &def->args[i];
    size_t at = add(p, 0, "args");
    put(p, at, "name", a->name, a->name_len);
    put_number(p, at, "source", (uint64_t)a->source);
    put(p, at, "value", a->value, a->value_len);
  }
  put_text(p, 0, "unchecked", r->unchecked ? "1" : "");
  for (i = 0; i < r->rule_count; i++) {
    size_t at = add(p, 0, "rules");
    put_text(p, at, "path", r->rules[i].path);
    put_text(p, at, "unchecked", r->rules[i].unchecked ? "1" : "");
    put_text(p, at, "unpublished", r->rules[i].unpublished ? "1" : "");
  }
  put(p, 0, "template", def->template_name, def->template_name_len);
  if (def->format != GDEFCORE_VIEWDEF_PAGE) {
    put_text(p, 0, "format",
        def->format == GDEFCORE_VIEWDEF_CSV ? "csv" : "json");
  }
  for (i = 0; i < r->action_count; i++) {
    size_t at = add(p, 0, "actions");
    put_text(p, at, "name", r->actions[i]);
  }
}

static GDEFCORE_Result refuse(GDEFCORE_Changeset * changeset,
    const char * before, const char * name, size_t name_len,
    const char * after) {
  char text[kRefusal];
  (void)snprintf(text, sizeof text, "%s`%.*s`: %s", before,
      (int)(name_len > 128 ? 128 : name_len), name != NULL ? name : "", after);
  (void)gdefcore_changeset_set_refusal(changeset, text, strlen(text));
  return GDEFCORE_ERR_INVALID;
}

/* The id the changeset already writes a view called @p name under. */
static GDEFCORE_Result staged_id(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * changeset, const char * name, size_t name_len,
    char id[GDEFCORE_PUBLIC_ID_LEN + 1], int * found) {
  size_t touched = gdefcore_changeset_touched_count(changeset);
  size_t i;
  GDEFCORE_Result rc = GDEFCORE_OK;
  *found = 0;
  for (i = 0; rc == GDEFCORE_OK && !*found && i < touched; i++) {
    const char * at = NULL;
    const char * type = NULL;
    size_t at_len = 0;
    size_t type_len = 0;
    int op = 0;
    char * got = NULL;
    size_t n = 0;
    if (gdefcore_changeset_touched_at(changeset, i, &at, &at_len, &type,
            &type_len, &op) != GDEFCORE_OK ||
        !gdefcore_ent_span_eq(type, type_len, kType, sizeof kType - 1) ||
        op == GDEFCORE_TOUCH_CLEAR || at_len != GDEFCORE_PUBLIC_ID_LEN) {
      continue;
    }
    rc = stored_name(catalog, changeset, GDEFCORE_VIEW_CURRENT, at, at_len,
        &got, &n);
    if (rc == GDEFCORE_OK && got != NULL &&
        gdefcore_ent_span_eq(got, n, name, name_len)) {
      memcpy(id, at, at_len);
      id[at_len] = '\0';
      *found = 1;
    }
    gcu_allocator_free(catalog->alloc, got);
  }
  return rc;
}

/* Whether the changeset deletes the entity @p id. */
static int cleared_in(const GDEFCORE_Changeset * changeset,
    const char * id) {
  size_t touched = gdefcore_changeset_touched_count(changeset);
  size_t i;
  for (i = 0; i < touched; i++) {
    const char * at = NULL;
    const char * type = NULL;
    size_t at_len = 0;
    size_t type_len = 0;
    int op = 0;
    if (gdefcore_changeset_touched_at(changeset, i, &at, &at_len, &type,
            &type_len, &op) == GDEFCORE_OK &&
        op == GDEFCORE_TOUCH_CLEAR &&
        gdefcore_ent_span_eq(at, at_len, id, strlen(id))) {
      return 1;
    }
  }
  return 0;
}

static const char kNotPermitted[] = "That edit is not allowed.";

/* The stored form of @p def, which has to resolve against the schema and
 * modules as @p changeset would leave them; a refusal says why. */
static GDEFCORE_Result def_tree(GDEFCORE_Changeset * changeset,
    const GDEFCORE_ViewDef * def, GDEFCORE_Tree ** out) {
  GDEFCORE_Catalog * catalog = gdefcore_changeset_catalog(changeset);
  GDEFCORE_ViewDef_Resolved * resolved = NULL;
  VdSource source = {changeset, 1, NULL, NULL, NULL, 0, 0};
  char why[kWhy];
  Put p = {NULL, GDEFCORE_OK};
  GDEFCORE_Result rc;
  *out = NULL;
  why[0] = '\0';
  rc = gdefcore_viewdef_resolve_from(catalog, &source, def, &resolved, why,
      sizeof why);
  if (rc == GDEFCORE_ERR_INVALID && why[0] != '\0') {
    return refuse(changeset, "View ", def->name, def->name_len, why);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_viewdef_declare(catalog);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_tree_create(catalog, &p.tree);
  }
  if (rc == GDEFCORE_OK) {
    put_def(&p, def, resolved);
    rc = p.rc;
  }
  if (rc == GDEFCORE_OK) {
    *out = p.tree;
  } else {
    gdefcore_tree_free(p.tree);
  }
  gdefcore_viewdef_resolved_destroy(resolved);
  return rc;
}

/* Checks off takes a permission of its own, judged on the view @p id. */
static GDEFCORE_Result unchecked_allowed(GDEFCORE_Changeset * changeset,
    const GDEFCORE_ViewDef * def, const char * id) {
  int allowed = 0;
  GDEFCORE_Result rc;
  if (changeset->request == NULL || !gdefcore_viewdef_checks_off(def)) {
    return GDEFCORE_OK;
  }
  rc = gdefcore_viewdef_may_uncheck(gdefcore_changeset_catalog(changeset),
      changeset->request, id, &allowed);
  if (rc == GDEFCORE_OK && !allowed) {
    rc = refuse(changeset, "View ", def->name, def->name_len,
        "access checks off take the permission " GDEFCORE_VIEW_UNCHECKED ".");
  }
  return rc;
}

/* Stage @p tree, the stored form of @p def, as the view @p id. */
static GDEFCORE_Result save_view(GDEFCORE_Changeset * changeset,
    const GDEFCORE_ViewDef * def, const GDEFCORE_Tree * tree,
    const char * id) {
  GDEFCORE_Result rc = gdefcore_tree_save(changeset, id,
      GDEFCORE_PUBLIC_ID_LEN, kLang, 2, tree);
  if (rc == GDEFCORE_ERR_LIMIT) {
    (void)refuse(changeset, "View ", def->name, def->name_len,
        "it is too long to be stored.");
  }
  return rc;
}

GDEFCORE_Result gdefcore_viewdef_stage(GDEFCORE_Changeset * changeset,
    const GDEFCORE_ViewDef * def) {
  GDEFCORE_Catalog * catalog = gdefcore_changeset_catalog(changeset);
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_Tree * tree = NULL;
  GDEFCORE_Result rc;
  int found = 0;
  if (catalog == NULL || def == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  /* Who asks is decided before anything is said about what they sent. */
  if (changeset->request != NULL &&
      !gdefcore_view_may_edit(catalog, changeset->request)) {
    (void)gdefcore_changeset_set_refusal(changeset, kNotPermitted,
        sizeof kNotPermitted - 1);
    return GDEFCORE_ERR_INVALID;
  }
  rc = def_tree(changeset, def, &tree);
  if (rc == GDEFCORE_OK) {
    rc = staged_id(catalog, changeset, def->name, def->name_len, id, &found);
  }
  if (rc == GDEFCORE_OK && !found) {
    rc = find(catalog, GDEFCORE_VIEW_CURRENT, def->name, def->name_len, id);
    /* A view this changeset deletes is gone: the name is a new one's. */
    if (rc == GDEFCORE_ERR_INVALID ||
        (rc == GDEFCORE_OK && cleared_in(changeset, id))) {
      rc = gdefcore_entity_create(catalog, kType, sizeof kType - 1, id, NULL);
    }
  }
  if (rc == GDEFCORE_OK) {
    rc = unchecked_allowed(changeset, def, id);
  }
  if (rc == GDEFCORE_OK) {
    rc = save_view(changeset, def, tree, id);
  }
  gdefcore_tree_free(tree);
  return rc;
}

/* Whether the changeset writes the entity @p id in any way. */
static int touches(const GDEFCORE_Changeset * changeset, const char * id) {
  size_t touched = gdefcore_changeset_touched_count(changeset);
  size_t i;
  for (i = 0; i < touched; i++) {
    const char * at = NULL;
    size_t at_len = 0;
    if (gdefcore_changeset_touched_at(changeset, i, &at, &at_len, NULL, NULL,
            NULL) == GDEFCORE_OK &&
        gdefcore_ent_span_eq(at, at_len, id, strlen(id))) {
      return 1;
    }
  }
  return 0;
}

GDEFCORE_Result gdefcore_viewdef_rename(GDEFCORE_Changeset * changeset,
    const char * old_name, size_t old_len, const GDEFCORE_ViewDef * def) {
  static const char kWritten[] = "this changeset already writes it.";
  GDEFCORE_Catalog * catalog = gdefcore_changeset_catalog(changeset);
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  char other[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_Tree * tree = NULL;
  GDEFCORE_Result rc;
  int found = 0;
  if (catalog == NULL || old_name == NULL || old_len == 0 || def == NULL ||
      (def->name == NULL && def->name_len != 0)) {
    return GDEFCORE_ERR_INVALID;
  }
  /* A rename is asked what a save is, before either name is looked at. */
  if (changeset->request != NULL &&
      !gdefcore_view_may_edit(catalog, changeset->request)) {
    (void)gdefcore_changeset_set_refusal(changeset, kNotPermitted,
        sizeof kNotPermitted - 1);
    return GDEFCORE_ERR_INVALID;
  }
  if (def->name_len == 0) {
    return refuse(changeset, "View ", old_name, old_len, "a view needs a name.");
  }
  if (gdefcore_ent_span_eq(old_name, old_len, def->name, def->name_len)) {
    return gdefcore_viewdef_stage(changeset, def);
  }
  rc = staged_id(catalog, changeset, old_name, old_len, id, &found);
  if (rc == GDEFCORE_OK && found) {
    return refuse(changeset, "View ", old_name, old_len, kWritten);
  }
  if (rc == GDEFCORE_OK) {
    rc = find(catalog, GDEFCORE_VIEW_CURRENT, old_name, old_len, id);
    if (rc == GDEFCORE_ERR_INVALID) {
      return refuse(changeset, "View ", old_name, old_len,
          "there is no view of that name.");
    }
  }
  if (rc == GDEFCORE_OK && touches(changeset, id)) {
    return refuse(changeset, "View ", old_name, old_len, kWritten);
  }
  if (rc == GDEFCORE_OK) {
    rc = staged_id(catalog, changeset, def->name, def->name_len, other,
        &found);
    if (rc == GDEFCORE_OK && found) {
      return refuse(changeset, "View ", def->name, def->name_len, kWritten);
    }
  }
  if (rc == GDEFCORE_OK) {
    /* A published revision is the current one, so the current names are all
     * that are taken. A view this changeset deletes holds none. */
    rc = find(catalog, GDEFCORE_VIEW_CURRENT, def->name, def->name_len, other);
    if (rc == GDEFCORE_OK && !cleared_in(changeset, other)) {
      return refuse(changeset, "View ", def->name, def->name_len,
          "there is already a view of that name.");
    }
    if (rc == GDEFCORE_ERR_INVALID) {
      rc = GDEFCORE_OK;
    }
  }
  if (rc == GDEFCORE_OK) {
    rc = def_tree(changeset, def, &tree);
  }
  if (rc == GDEFCORE_OK) {
    /* Judged on the view being renamed. */
    rc = unchecked_allowed(changeset, def, id);
  }
  if (rc == GDEFCORE_OK) {
    /* Onto the entity the view is: its id, history and grants stay. */
    rc = save_view(changeset, def, tree, id);
  }
  gdefcore_tree_free(tree);
  return rc;
}

GDEFCORE_Result gdefcore_viewdef_delete(GDEFCORE_Changeset * changeset,
    const char * name, size_t name_len) {
  static const char kNotAllowed[] = "That edit is not allowed.";
  static const char kWritten[] = "this changeset already writes it.";
  GDEFCORE_Catalog * catalog = gdefcore_changeset_catalog(changeset);
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_Result rc;
  int found = 0;
  if (catalog == NULL || name == NULL || name_len == 0) {
    return GDEFCORE_ERR_INVALID;
  }
  /* Who asks is decided before whether there is such a view. */
  if (changeset->request != NULL &&
      !gdefcore_view_may_edit(catalog, changeset->request)) {
    (void)gdefcore_changeset_set_refusal(changeset, kNotAllowed,
        sizeof kNotAllowed - 1);
    return GDEFCORE_ERR_INVALID;
  }
  rc = staged_id(catalog, changeset, name, name_len, id, &found);
  if (rc == GDEFCORE_OK && found) {
    return refuse(changeset, "View ", name, name_len, kWritten);
  }
  if (rc == GDEFCORE_OK) {
    rc = find(catalog, GDEFCORE_VIEW_CURRENT, name, name_len, id);
    if (rc == GDEFCORE_ERR_INVALID) {
      return refuse(changeset, "View ", name, name_len,
          "there is no view of that name.");
    }
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_entity_clear(changeset, id, GDEFCORE_PUBLIC_ID_LEN);
    if (rc == GDEFCORE_ERR_INVALID) {
      return refuse(changeset, "View ", name, name_len, kWritten);
    }
  }
  return rc;
}

/* ---- what an apply refuses ---------------------------------------------- */

/* One view the changeset writes. */
typedef struct Written {
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  char * name;
  size_t name_len;
  int cleared;
  int draft; /* saved without publishing */
} Written;

/* How a changeset writes one view. */
enum { kUnwritten, kDrafted, kReplaced };

static int written_how(const Written * w, size_t count, const char * id,
    size_t id_len) {
  size_t i;
  int how = kUnwritten;
  for (i = 0; i < count; i++) {
    if (gdefcore_ent_span_eq(w[i].id, strlen(w[i].id), id, id_len)) {
      if (!w[i].draft) {
        return kReplaced;
      }
      how = kDrafted;
    }
  }
  return how;
}

/* The view a written entity will be must resolve as the site will be. */
/* The stored conditions of a definition hold no carriage return: one written
 * past a stage, which canonicalizes them, is refused, since a form posts every
 * line break as one and could not give the view back. */
static int holds_return(const GDEFCORE_ViewDef * def) {
  size_t i;
  for (i = 0; i < def->filter_count; i++) {
    if (def->filters[i].condition != NULL &&
        memchr(def->filters[i].condition, '\r', def->filters[i].condition_len) != NULL) {
      return 1;
    }
  }
  for (i = 0; i < def->list_count; i++) {
    if (def->lists[i].trim != NULL &&
        memchr(def->lists[i].trim, '\r', def->lists[i].trim_len) != NULL) {
      return 1;
    }
  }
  return 0;
}

static GDEFCORE_Result vet_written(GDEFCORE_Changeset * changeset, int op,
    Written * w) {
  GDEFCORE_Catalog * catalog = gdefcore_changeset_catalog(changeset);
  GDEFCORE_ViewDef * def = NULL;
  GDEFCORE_ViewDef_Resolved * resolved = NULL;
  VdSource source = {changeset, 1, NULL, NULL, NULL, 0, 0};
  char why[kWhy];
  GDEFCORE_Result rc = GDEFCORE_ERR_INVALID;
  if (op == GDEFCORE_TOUCH_PUBLISH) {
    /* Publishing stages no values: what becomes the view is its draft. */
    rc = load(catalog, NULL, GDEFCORE_VIEW_DRAFT, w->id, strlen(w->id), &def);
  }
  if (def == NULL && rc == GDEFCORE_ERR_INVALID) {
    rc = load(catalog, changeset, GDEFCORE_VIEW_CURRENT, w->id, strlen(w->id),
        &def);
  }
  if (rc == GDEFCORE_ERR_INVALID) {
    return refuse(changeset, "View ", w->id, strlen(w->id),
        "what is written is not a view definition.");
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  w->name = (char *)gcu_allocator_calloc(catalog->alloc, 1, def->name_len + 1);
  if (w->name == NULL) {
    rc = GDEFCORE_ERR_OOM;
  } else {
    memcpy(w->name, def->name, def->name_len);
    w->name_len = def->name_len;
    why[0] = '\0';
    rc = gdefcore_viewdef_resolve_from(catalog, &source, def, &resolved, why,
        sizeof why);
    if (rc == GDEFCORE_OK && holds_return(def)) {
      snprintf(why, sizeof why, "a condition holds a carriage return.");
      rc = GDEFCORE_ERR_INVALID;
    }
    if (rc == GDEFCORE_ERR_INVALID) {
      rc = refuse(changeset, "View ", w->name, w->name_len, why);
    }
  }
  gdefcore_viewdef_resolved_destroy(resolved);
  gdefcore_viewdef_def_free(def);
  return rc;
}

/* Whether the stored view in @p id resolves now and would not once the
 * changeset's types are defined. One that is broken already blocks
 * nothing. */
static GDEFCORE_Result vet_stored(GDEFCORE_Changeset * changeset,
    const char * id) {
  GDEFCORE_Catalog * catalog = gdefcore_changeset_catalog(changeset);
  GDEFCORE_ViewDef * def = NULL;
  GDEFCORE_ViewDef_Resolved * resolved = NULL;
  VdSource source = {changeset, 1, NULL, NULL, NULL, 0, 0};
  char why[kWhy];
  GDEFCORE_Result rc = load(catalog, NULL, GDEFCORE_VIEW_CURRENT, id,
      strlen(id), &def);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_viewdef_resolve_from(catalog, NULL, def, &resolved, NULL,
        0);
    gdefcore_viewdef_resolved_destroy(resolved);
    resolved = NULL;
  }
  if (rc != GDEFCORE_OK) {
    gdefcore_viewdef_def_free(def);
    return rc == GDEFCORE_ERR_INVALID ? GDEFCORE_OK : rc;
  }
  why[0] = '\0';
  rc = gdefcore_viewdef_resolve_from(catalog, &source, def, &resolved, why,
      sizeof why);
  if (rc == GDEFCORE_ERR_INVALID) {
    rc = refuse(changeset, "The type change would break the view ", def->name,
        def->name_len, why);
  }
  gdefcore_viewdef_resolved_destroy(resolved);
  gdefcore_viewdef_def_free(def);
  return rc;
}

/* The first view left without its template is the refusal. */
static GDEFCORE_Result refuse_lost(void * ctx, const VdTemplateLoss * loss) {
  GDEFCORE_Changeset * changeset = (GDEFCORE_Changeset *)ctx;
  char why[256];
  (void)snprintf(why, sizeof why,
      "it needs the template `%.*s`, which would %s%s.",
      (int)(loss->template_name_len > 128 ? 128 : loss->template_name_len),
      loss->template_name,
      loss->wrong_kind ? "not be of kind " : "not be there",
      loss->wrong_kind ? loss->kind : "");
  return refuse(changeset, "View ", loss->view, loss->view_len, why);
}

GDEFCORE_Result gdefcore_viewdef_vet(GDEFCORE_Changeset * changeset) {
  GDEFCORE_Catalog * catalog = gdefcore_changeset_catalog(changeset);
  size_t touched = gdefcore_changeset_touched_count(changeset);
  Written * written = NULL;
  size_t count = 0;
  char ** ids = NULL;
  size_t nids = 0;
  int defines = 0;
  size_t i;
  size_t k;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (touched > 0) {
    written = (Written *)gcu_allocator_calloc(catalog->alloc, touched,
        sizeof *written);
    if (written == NULL) {
      return GDEFCORE_ERR_OOM;
    }
  }
  /* A restore writes a view it took checks off out of as it is, broken or
   * not: it was so before. */
  if (changeset->views_held) {
    touched = 0;
  }
  for (i = 0; rc == GDEFCORE_OK && i < touched; i++) {
    const char * id = NULL;
    const char * type = NULL;
    size_t id_len = 0;
    size_t type_len = 0;
    int op = 0;
    Written * w = &written[count];
    if (gdefcore_changeset_touched_at(changeset, i, &id, &id_len, &type,
            &type_len, &op) != GDEFCORE_OK ||
        type == NULL ||
        !gdefcore_ent_span_eq(type, type_len, kType, sizeof kType - 1) ||
        /* Taking a view down writes none, broken or not. */
        op == GDEFCORE_TOUCH_UNPUBLISH ||
        gdefcore_id_canonical(id, id_len, w->id) != GDEFCORE_OK) {
      continue;
    }
    count += 1;
    w->cleared = op == GDEFCORE_TOUCH_CLEAR;
    w->draft = op == GDEFCORE_TOUCH_DRAFT;
    if (!w->cleared) {
      rc = vet_written(changeset, op, w);
    }
  }
  for (i = 0; i < changeset->nops; i++) {
    defines |= changeset->ops[i].kind == GDEFCORE_OP_DEFINE;
  }
  /* A module's enable, disable or update is never refused for a stored
   * view. */
  defines = defines && gdefcore_changeset_module_count(changeset) == 0;
  if (rc == GDEFCORE_OK && (defines || count > 0)) {
    rc = stored_ids(catalog, &ids, &nids);
  }
  /* Two views one changeset writes, then one it writes and one that stands. */
  for (i = 0; rc == GDEFCORE_OK && i < count; i++) {
    for (k = 0; rc == GDEFCORE_OK && k < i; k++) {
      if (written[i].name != NULL && written[k].name != NULL &&
          strcmp(written[i].id, written[k].id) != 0 &&
          gdefcore_ent_span_eq(written[i].name, written[i].name_len,
              written[k].name, written[k].name_len)) {
        rc = refuse(changeset, "View ", written[i].name, written[i].name_len,
            "there is already a view of that name.");
      }
    }
  }
  for (i = 0; rc == GDEFCORE_OK && i < nids; i++) {
    char * name = NULL;
    size_t n = 0;
    int how = written_how(written, count, ids[i], strlen(ids[i]));
    if (how == kReplaced) {
      continue;
    }
    if (count > 0) {
      /* The name that stays taken: what is current where nothing is written,
       * and what is served where only a draft is. */
      rc = stored_name(catalog, NULL,
          how == kUnwritten ? GDEFCORE_VIEW_CURRENT : GDEFCORE_VIEW_PUBLISHED,
          ids[i], strlen(ids[i]), &name, &n);
      for (k = 0; rc == GDEFCORE_OK && name != NULL && k < count; k++) {
        if (written[k].name != NULL && strcmp(written[k].id, ids[i]) != 0 &&
            gdefcore_ent_span_eq(name, n, written[k].name,
                written[k].name_len)) {
          rc = refuse(changeset, "View ", name, n,
              "there is already a view of that name.");
        }
      }
      gcu_allocator_free(catalog->alloc, name);
    }
    if (rc == GDEFCORE_OK && defines && how == kUnwritten) {
      rc = vet_stored(changeset, ids[i]);
    }
  }
  gdefcore_ids_free(catalog, ids, nids);
  for (i = 0; i < count; i++) {
    gcu_allocator_free(catalog->alloc, written[i].name);
  }
  gcu_allocator_free(catalog->alloc, written);
  /* Every view keeps a template to draw with. */
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_viewdef_templates_lost(changeset, refuse_lost, changeset);
  }
  return rc;
}
