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
 * @file viewdef_resolve.c
 *
 * One resolver: a definition (viewdef.h) checked against the schema into the
 * node tree of viewdef_internal.h. Nothing here runs a view.
 */

#include <ghoti.io/defiant-core/relation.h>
#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/access.h>
#include <ghoti.io/defiant-core/module.h>

#include "../access/access_view.h"
#include "../condition/condition_view.h"
#include "../entity/entity_internal.h"
#include "../module/module_internal.h"
#include "view_module.h"
#include "viewdef_internal.h"

#include <ghoti.io/cutil/allocator.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

enum { kWhy = 400, kNameMax = 64, kPermissionMax = 128, kTypes = 64 };

static const char kAccount[] = "core.account";

/* ---- the path text ------------------------------------------------------ */

static int word_byte(unsigned char ch) {
  return ch > 0x20 && ch != 0x7f && strchr(".<>{}@:\"", ch) == NULL;
}

/* A type or module name: words joined by dots. */
static int dotted(const char * s, size_t n) {
  size_t i;
  if (n == 0 || s[0] == '.' || s[n - 1] == '.') {
    return 0;
  }
  for (i = 0; i < n; i++) {
    if (s[i] == '.') {
      if (s[i + 1] == '.') {
        return 0;
      }
    } else if (!word_byte((unsigned char)s[i])) {
      return 0;
    }
  }
  return 1;
}

static int bytes_are(const char * s, size_t n, const char * word) {
  return strlen(word) == n && memcmp(s, word, n) == 0;
}

static const char * const kFactNames[] = {
    "", "@id", "@creator", "@created", "@published", "@value"};

static int parse_step(const char * s, size_t n, VdStep * out,
    const char ** why) {
  size_t i;
  memset(out, 0, sizeof *out);
  if (n == 0) {
    *why = "it has an empty step";
    return 1;
  }
  if (s[0] == '@') {
    for (i = kFactId; i <= kFactValue; i++) {
      if (bytes_are(s, n, kFactNames[i])) {
        out->kind = kStepFact;
        out->fact = (int)i;
        out->text = s;
        out->len = n;
        return 0;
      }
    }
    *why = "there is no such record fact";
    return 1;
  }
  if (s[0] == '<') {
    const char * colon;
    if (n < 3 || s[n - 1] != '>') {
      *why = "a reverse step is `<type>` or `<type:field>`";
      return 1;
    }
    out->kind = kStepReverse;
    out->text = s + 1;
    colon = (const char *)memchr(s + 1, ':', n - 2);
    out->len = colon != NULL ? (size_t)(colon - (s + 1)) : n - 2;
    if (colon != NULL) {
      out->field = colon + 1;
      out->field_len = (size_t)(s + n - 1 - (colon + 1));
    }
    if (!dotted(out->text, out->len) ||
        (colon != NULL && !dotted(out->field, out->field_len))) {
      *why = "a reverse step is `<type>` or `<type:field>`";
      return 1;
    }
    return 0;
  }
  if (s[0] == '{') {
    if (n < 3 || s[n - 1] != '}' || !dotted(s + 1, n - 2) ||
        memchr(s + 1, '.', n - 2) == NULL) {
      *why = "a named path is `{module.name}`";
      return 1;
    }
    out->kind = kStepNamed;
    out->text = s + 1;
    out->len = n - 2;
    return 0;
  }
  for (i = 0; i < n; i++) {
    if (!word_byte((unsigned char)s[i])) {
      *why = "a step is a field name, a fact, `<type:field>` or `{name}`";
      return 1;
    }
  }
  out->kind = kStepField;
  out->text = s;
  out->len = n;
  return 0;
}

int gdefcore_viewdef_path_parse(const char * path, size_t len,
    VdStep * steps, size_t * out_count, const char ** why) {
  size_t i;
  size_t start = 0;
  size_t n = 0;
  char closer = 0;
  *out_count = 0;
  *why = NULL;
  if (path == NULL || len == 0) {
    *why = "it is empty";
    return 1;
  }
  if (len > GDEFCORE_VIEWDEF_MAX_PATH) {
    *why = "it is longer than a path may be";
    return 1;
  }
  for (i = 0; i <= len; i++) {
    if (i < len) {
      char ch = path[i];
      if (closer != 0) {
        if (ch == closer) {
          closer = 0;
        }
        continue;
      }
      if (ch == '<') {
        closer = '>';
        continue;
      }
      if (ch == '{') {
        closer = '}';
        continue;
      }
      if (ch != '.') {
        continue;
      }
    }
    if (n == GDEFCORE_VIEWDEF_MAX_STEPS) {
      *why = "it has more steps than a path may";
      return 1;
    }
    if (parse_step(path + start, i - start, &steps[n], why) != 0) {
      return 1;
    }
    n += 1;
    start = i + 1;
  }
  *out_count = n;
  return 0;
}

/* ---- the resolver's memory ---------------------------------------------- */

/* A field of a type, as far as a path needs it. */
typedef struct VField {
  const char * path;
  int type;
  int scale;
  int many;
  int per_language;
  int personal;
  int translatable;
  const char * targets[GDEFCORE_VD_TARGETS];
  size_t target_count;
} VField;

typedef struct VType {
  const char * name;
  int exists;
  VField * fields;
  size_t count;
} VType;

/* Where a walk stands: a record (or a group of it), or a value. */
typedef struct Ctx {
  size_t node;
  const char * prefix; /* the group within the record, "" at the record */
  const char * types[GDEFCORE_VD_TARGETS];
  size_t type_count;
  int is_value; /* at a value: @ref field says which */
  const char * field; /* the field's path within the record; "" for an item */
  VField value;
  int governed;
  const char * spelled; /* the path to the record, "" at the base */
  const char * value_spelled; /* at a value: the path to it */
} Ctx;

struct VdTrace;

typedef struct R {
  GDEFCORE_Catalog * catalog;
  const VdSource * source;
  GDEFCORE_ViewDef_Resolved * out;
  GDEFCORE_Result rc; /* set once, by the first failure */
  char * why;
  size_t why_cap;
  VType types[kTypes];
  size_t type_count;
  /* The condition being checked. */
  VdCond * cond;
  int hop_cond; /* it is a hop's: no argument, no named path */
  const GDEFCORE_Module_Filter * filter; /* its `$name`s are these params */
  uint32_t params_used;
  char cond_why[kWhy];
  const char * cond_key; /* the condition of the hop being walked */
  /* A check of a module's own declaration at its enable: what rests on a
   * type of its namespace that is not defined yet is left for later. */
  const char * own_module;
  int deferred;
  /* Nonzero while the walk is for a predicate or a sort (VdSource). */
  int using_;
  /* Inside the hops of a named path, which is one step: its own spelling is
   * all a rule can name. */
  int in_hops;
  /* Walking a rule's own path: rules are not applied yet. */
  int spelling_rules;
  /* Where the next walk records its steps, or NULL. */
  struct VdTrace * trace;
} R;

static void * vd_alloc(R * r, size_t n) {
  VdBlock * b = (VdBlock *)gcu_allocator_calloc(r->out->alloc, 1,
      sizeof(VdBlock) + n);
  if (b == NULL) {
    r->rc = GDEFCORE_ERR_OOM;
    return NULL;
  }
  b->next = r->out->blocks;
  r->out->blocks = b;
  return b + 1;
}

static const char * vd_dup(R * r, const char * s, size_t n) {
  char * out = (char *)vd_alloc(r, n + 1);
  if (out == NULL) {
    return "";
  }
  if (n > 0) {
    memcpy(out, s, n);
  }
  return out;
}

static const char * vd_join(R * r, const char * a, const char * b, size_t bn) {
  size_t an = strlen(a);
  size_t dot = an > 0 && bn > 0;
  char * out = (char *)vd_alloc(r, an + dot + bn + 1);
  if (out == NULL) {
    return "";
  }
  memcpy(out, a, an);
  if (dot) {
    out[an] = '.';
  }
  memcpy(out + an + dot, b, bn);
  return out;
}

/* Grow @p array to hold one more; NULL on failure, the old one kept. */
static void * vd_grow(R * r, void * array, size_t count, size_t * cap,
    size_t size) {
  void * next;
  size_t want;
  if (count < *cap) {
    return array;
  }
  want = *cap == 0 ? 8 : *cap * 2;
  next = gcu_allocator_realloc(r->out->alloc, array, want * size);
  if (next == NULL) {
    r->rc = GDEFCORE_ERR_OOM;
    return NULL;
  }
  *cap = want;
  return next;
}

#if defined(__GNUC__)
static void refuse(R * r, const char * format, ...)
    __attribute__((format(printf, 2, 3)));
#endif

static void refuse(R * r, const char * format, ...) {
  va_list ap;
  if (r->rc != GDEFCORE_OK) {
    return;
  }
  r->rc = GDEFCORE_ERR_INVALID;
  if (r->why != NULL && r->why_cap > 0) {
    va_start(ap, format);
    (void)vsnprintf(r->why, r->why_cap, format, ap);
    va_end(ap);
  }
}

/* `what: ` before the reason already written, within the caller's room. */
static void prefix_why(R * r, const char * what) {
  size_t room = r->why_cap - 1;
  size_t at = strlen(what);
  size_t said = strlen(r->why);
  if (at + 2 > room) {
    return;
  }
  if (said > room - at - 2) {
    said = room - at - 2;
  }
  memmove(r->why + at + 2, r->why, said);
  memcpy(r->why, what, at);
  memcpy(r->why + at, ": ", 2);
  r->why[at + 2 + said] = '\0';
}

static void fail(R * r, GDEFCORE_Result rc) {
  if (r->rc == GDEFCORE_OK && rc != GDEFCORE_OK) {
    r->rc = rc;
  }
}

/* ---- the schema --------------------------------------------------------- */

/* Types no definition reaches. */
static int closed_type(const char * name) {
  return strcmp(name, "core.changeset") == 0 ||
         strcmp(name, "core.account_epoch") == 0 ||
         strcmp(name, "core.entity_type") == 0 ||
         strcmp(name, "core.relation_row") == 0 ||
         strcmp(name, "core.relation") == 0;
}

/* Fields no definition reaches, however they are asked for. */
static int closed_field(const char * type, const char * field) {
  if (strcmp(type, kAccount) == 0) {
    return strcmp(field, "password") == 0 || strcmp(field, "epoch_id") == 0;
  }
  return strcmp(type, "core.setting") == 0 && strcmp(field, "value") == 0;
}

static void type_fields(R * r, VType * t, const GDEFCORE_Decl * decls,
    size_t n) {
  size_t i;
  size_t k;
  t->exists = 1;
  t->fields = (VField *)vd_alloc(r, (n + 1) * sizeof *t->fields);
  if (t->fields == NULL) {
    return;
  }
  for (i = 0; i < n; i++) {
    const GDEFCORE_Decl * d = &decls[i];
    VField * f = &t->fields[i];
    f->path = vd_dup(r, d->name.p, d->name.n);
    f->type = d->type;
    f->scale = d->scale;
    f->many = d->many != 0;
    f->per_language = d->per_language != 0;
    f->personal = d->personal != 0;
    f->translatable = d->translatable != 0;
    for (k = 0; k < d->ntargets && k < GDEFCORE_VD_TARGETS; k++) {
      f->targets[k] = vd_dup(r, d->targets[k], d->target_lens[k]);
    }
    f->target_count = k;
  }
  t->count = n;
}

/* The type called @p name, or NULL on a failure. One never declared has
 * `exists` 0. */
static const VType * type_of(R * r, const char * name) {
  size_t i;
  size_t len = strlen(name);
  VType * t;
  const GDEFCORE_Op * def = NULL;
  const GDEFCORE_Changeset * cs = r->source != NULL ? r->source->changeset
                                                    : NULL;
  for (i = 0; i < r->type_count; i++) {
    if (strcmp(r->types[i].name, name) == 0) {
      return &r->types[i];
    }
  }
  if (r->type_count == kTypes) {
    refuse(r, "The view reaches more types than one may.");
    return NULL;
  }
  t = &r->types[r->type_count];
  t->name = vd_dup(r, name, len);
  if (r->rc != GDEFCORE_OK) {
    return NULL;
  }
  for (i = 0; cs != NULL && r->source->define && i < cs->nops; i++) {
    const GDEFCORE_Op * op = &cs->ops[i];
    if (op->kind == GDEFCORE_OP_DEFINE &&
        gdefcore_ent_span_eq(op->machine.p, op->machine.n, name, len)) {
      def = op;
    }
  }
  if (def != NULL) {
    type_fields(r, t, def->decls, def->ndecls);
  } else if (gdefcore_ent_target_name_ok(name, len)) {
    GDEFCORE_EntType stored;
    GDEFCORE_Result rc = gdefcore_ent_type_load(r->catalog, name, len,
        &stored);
    if (rc == GDEFCORE_OK) {
      type_fields(r, t, stored.decls, stored.ndecls);
      gdefcore_ent_type_free(r->catalog->alloc, &stored);
    } else if (rc != GDEFCORE_ERR_INVALID) {
      fail(r, rc);
      return NULL;
    }
  }
  if (r->rc != GDEFCORE_OK) {
    return NULL;
  }
  r->type_count += 1;
  return t;
}

/* A refusal about to be made rests on @p types: when one is of the checked
 * module's namespace and is not defined yet, that refusal is left for later. */
static void defer_for(R * r, const char * const * types, size_t count) {
  size_t i;
  if (r->own_module == NULL || r->rc != GDEFCORE_OK) {
    return;
  }
  for (i = 0; i < count; i++) {
    size_t n = strlen(r->own_module);
    const VType * t = type_of(r, types[i]);
    if (t != NULL && !t->exists && strlen(types[i]) > n &&
        types[i][n] == '.' && memcmp(types[i], r->own_module, n) == 0) {
      r->deferred = 1;
    }
  }
}

static const VField * field_at(const VType * t, const char * path) {
  size_t i;
  for (i = 0; t != NULL && i < t->count; i++) {
    if (strcmp(t->fields[i].path, path) == 0) {
      return &t->fields[i];
    }
  }
  return NULL;
}

/* Add @p name to a set of types unless it is there; 0 when it does not fit. */
static int add_type(const char ** set, size_t * count, const char * name) {
  size_t i;
  for (i = 0; i < *count; i++) {
    if (strcmp(set[i], name) == 0) {
      return 1;
    }
  }
  if (*count == GDEFCORE_VD_TARGETS) {
    return 0;
  }
  set[*count] = name;
  *count += 1;
  return 1;
}

static int governed(R * r, const char * type, const char * field) {
  GDEFCORE_Host * host = gdefcore_catalog_host(r->catalog);
  const GDEFCORE_Module_Declared_Callback ** items = NULL;
  const uint8_t * tenant;
  size_t tenant_len = 0;
  size_t count = 0;
  size_t i;
  int found = 0;
  if (r->source == NULL || !r->source->projected_callbacks || host == NULL) {
    return gdefcore_access_field_governed(r->catalog, type, strlen(type),
        field, strlen(field));
  }
  tenant = gdefcore_catalog_tenant(r->catalog, &tenant_len);
  fail(r, gdefcore_module_callbacks(host, tenant, tenant_len,
              r->source->changeset, &items, &count));
  for (i = 0; i < count; i++) {
    const GDEFCORE_Module_Declared_Callback * c = items[i];
    found |= c->scope == GDEFCORE_CALLBACK_FIELD &&
             gdefcore_ent_span_eq(c->type_name, c->type_name_len, type,
                 strlen(type)) &&
             gdefcore_ent_span_eq(c->field, c->field_len, field,
                 strlen(field));
  }
  if (items != NULL) {
    gdefcore_module_declared_free(host, items);
  }
  return found;
}

/* Whether a callback governs @p field of @p type or a group it is in, as a
 * read of it asks (reads() in viewdef_query.c). */
static int governed_within(R * r, const char * type, const char * field) {
  size_t len = strlen(field);
  size_t i;
  for (i = 1; i <= len; i++) {
    if ((i == len || field[i] == '.') &&
        governed(r, type, vd_dup(r, field, i))) {
      return 1;
    }
  }
  return 0;
}

/* Whether no row could let the run's reader read @p path of @p type. */
static int unreadable(R * r, const char * type, const char * path) {
  int no = 0;
  if (r->source == NULL || r->source->unreadable == NULL) {
    return 0;
  }
  fail(r, r->source->unreadable(r->source->ctx, type, path, &no));
  return no;
}

/* ---- access checks ------------------------------------------------------ */

/* Whether the path @p spelled starts with that of @p rule. */
static int under(const char * spelled, const char * rule) {
  size_t n = strlen(rule);
  return strncmp(spelled, rule, n) == 0 &&
         (spelled[n] == '\0' || spelled[n] == '.');
}

/* Whether the access rules are off at @p spelled. A rule that covers it is a
 * rule the view uses. */
static int covered(R * r, const char * spelled) {
  size_t i;
  int off = r->out->unchecked;
  if (r->spelling_rules) {
    return 0;
  }
  for (i = 0; i < r->out->rule_count; i++) {
    VdRule * rule = &r->out->rules[i];
    if (under(spelled, rule->path)) {
      rule->used = 1;
      off |= rule->unchecked;
    }
  }
  return off;
}

/* Whether a rule says records reached by @p spelled need not be published. */
static int may_be_unpublished(R * r, const char * spelled) {
  size_t i;
  for (i = 0; i < r->out->rule_count; i++) {
    const VdRule * rule = &r->out->rules[i];
    if (rule->unpublished && strcmp(spelled, rule->path) == 0) {
      return 1;
    }
  }
  return 0;
}

/* VdNode::lift of the field @p path of the record at @p spelled. */
static size_t lift_of(R * r, const char * spelled, const char * path) {
  size_t len = strlen(path);
  size_t i;
  for (i = 1; r->rc == GDEFCORE_OK && i <= len; i++) {
    if (i < len && path[i] != '.') {
      continue;
    }
    /* Inside a named path's hops only the path itself can be named. */
    if (covered(r,
            r->in_hops ? spelled
                       : vd_join(r, spelled, path, i))) {
      return i;
    }
  }
  return SIZE_MAX;
}

/* The path to the field @p path of the record at @p spelled. */
static const char * field_spelled(R * r, const char * spelled,
    const char * path) {
  return r->in_hops ? spelled : vd_join(r, spelled, path, strlen(path));
}

/* Whether @p path is absent for a use (VdSource): some type of @p c has it
 * and the reader can read it in none of those that do. A use that a rule
 * takes the checks off is not asked. */
static int hidden_from_use(R * r, const Ctx * c, const char * path) {
  size_t i;
  int has = 0;
  size_t asked;
  size_t lift;
  const char * checked = path;
  if (r->using_ == 0 || r->source == NULL || r->source->unreadable == NULL) {
    return 0;
  }
  /* The longest prefix still under its field rules. */
  lift = lift_of(r, c->spelled, path);
  asked = strlen(path);
  if (lift != SIZE_MAX) {
    asked = lift;
    while (asked > 0 && path[asked - 1] != '.') {
      asked -= 1;
    }
    if (asked == 0) {
      return 0;
    }
    checked = vd_dup(r, path, asked - 1);
  }
  for (i = 0; i < c->type_count; i++) {
    const VType * t = type_of(r, c->types[i]);
    if (t == NULL || field_at(t, path) == NULL) {
      continue;
    }
    has = 1;
    if (!unreadable(r, c->types[i], checked)) {
      return 0;
    }
  }
  return has;
}

/* The field @p path of the types of @p c, merged: 1 with it, 0 when none has
 * it or it is closed, or on a refusal. */
static int field_in(R * r, const Ctx * c, const char * path,
    const char * written, VField * out,
    int * out_governed) {
  size_t i;
  size_t k;
  int found = 0;
  memset(out, 0, sizeof *out);
  *out_governed = 0;
  if (hidden_from_use(r, c, path)) {
    return 0;
  }
  for (i = 0; i < c->type_count; i++) {
    const VType * t = type_of(r, c->types[i]);
    const VField * f;
    if (t == NULL) {
      return 0;
    }
    f = field_at(t, path);
    if (f == NULL) {
      continue;
    }
    if (closed_field(c->types[i], path)) {
      return 0;
    }
    if (governed(r, c->types[i], path)) {
      *out_governed = 1;
    }
    if (!found) {
      *out = *f;
      found = 1;
      continue;
    }
    if (out->type != f->type || out->scale != f->scale ||
        out->personal != f->personal || out->many != f->many ||
        out->per_language != f->per_language) {
      refuse(r,
          "Path `%s`: `%s` is not one kind of value in every type it is read "
          "from.",
          written, path);
      return 0;
    }
    out->translatable |= f->translatable;
    for (k = 0; k < f->target_count; k++) {
      if (!add_type(out->targets, &out->target_count, f->targets[k])) {
        refuse(r, "`%s` reaches more types than one reference may.", path);
        return 0;
      }
    }
  }
  return found;
}

/* Whether @p text reads as a value of @p type. */
static int reads_as(int type, int scale, const char * text, size_t len) {
  GDEFSTOR_Value value;
  memset(&value, 0, sizeof value);
  return gdefcore_value_parse(type, scale, text, len, &value) == GDEFCORE_OK;
}

/* ---- nodes -------------------------------------------------------------- */

static int same_text(const char * a, const char * b) {
  return strcmp(a != NULL ? a : "", b != NULL ? b : "") == 0;
}

/* The node like @p want, made if there is none; SIZE_MAX on a failure. */
static size_t node_for(R * r, const VdNode * wanted) {
  GDEFCORE_ViewDef_Resolved * o = r->out;
  VdNode with = *wanted;
  const VdNode * want = &with;
  VdNode * grown;
  size_t i;
  size_t k;
  for (i = 0; i < o->node_count; i++) {
    const VdNode * n = &o->nodes[i];
    if (n->kind != want->kind || n->parent != want->parent ||
        !same_text(n->field, want->field) ||
        !same_text(n->type, want->type) || !same_text(n->near, want->near) ||
        !same_text(n->far, want->far) ||
        !same_text(n->cond_key, r->cond_key) ||
        n->unchecked != want->unchecked ||
        n->unpublished != want->unpublished || n->lift != want->lift ||
        n->where_count != want->where_count) {
      continue;
    }
    for (k = 0; k < n->where_count; k++) {
      if (!same_text(n->where[k].column, want->where[k].column) ||
          !same_text(n->where[k].value, want->where[k].value)) {
        break;
      }
    }
    if (k == n->where_count) {
      return i;
    }
  }
  grown = (VdNode *)vd_grow(r, o->nodes, o->node_count, &o->node_cap,
      sizeof *o->nodes);
  if (grown == NULL) {
    return SIZE_MAX;
  }
  o->nodes = grown;
  o->nodes[o->node_count] = *want;
  o->nodes[o->node_count].cond_key = r->cond_key;
  o->node_count += 1;
  return o->node_count - 1;
}

static void node_types(VdNode * n, const Ctx * c) {
  size_t i;
  for (i = 0; i < c->type_count; i++) {
    n->types[i] = c->types[i];
  }
  n->type_count = c->type_count;
}

static int node_is_list(const VdNode * n) {
  return n->list;
}

/* Enter the items of the list field @p f at @p path of @p c. */
static void enter_items(R * r, Ctx * c, const char * path, const VField * f,
    size_t * last_list) {
  VdNode want;
  size_t i;
  memset(&want, 0, sizeof want);
  want.kind = kNodeItems;
  want.parent = c->node;
  want.field = path;
  want.list = 1;
  want.per_language = f->per_language;
  want.group = f->type == GDEFSTOR_FIELD_GROUP;
  want.governed = c->governed;
  node_types(&want, c);
  want.spelled = c->spelled;
  want.unchecked = covered(r, field_spelled(r, c->spelled, path));
  want.lift = lift_of(r, c->spelled, path);
  if (!want.group) {
    want.value_type = f->type;
    want.value_scale = f->scale;
    want.value_personal = f->personal;
    want.value_translatable = f->translatable;
    for (i = 0; i < f->target_count; i++) {
      want.targets[i] = f->targets[i];
    }
    want.target_count = f->target_count;
  }
  c->node = node_for(r, &want);
  *last_list = c->node;
}

/* Follow the reference value @p c stands at to the record it names. */
static void follow(R * r, Ctx * c, const char * path) {
  VdNode want;
  size_t i;
  if (c->value.type != GDEFSTOR_FIELD_REFERENCE ||
      c->value.target_count == 0 || c->value.personal) {
    refuse(r,
        "Path `%s`: there is no step after `%s`, which names no record.", path,
        c->field[0] != '\0' ? c->field : "@value");
    return;
  }
  for (i = 0; i < c->value.target_count; i++) {
    if (closed_type(c->value.targets[i])) {
      refuse(r, "Path `%s`: there is no such field.", path);
      return;
    }
  }
  memset(&want, 0, sizeof want);
  want.kind = kNodeRef;
  want.parent = c->node;
  want.field = c->field;
  want.governed = c->governed;
  want.unchecked = covered(r, c->value_spelled);
  want.unpublished = may_be_unpublished(r, c->value_spelled);
  want.lift = lift_of(r, c->spelled, c->field);
  want.spelled = c->value_spelled;
  c->spelled = c->value_spelled;
  for (i = 0; i < c->value.target_count; i++) {
    want.types[i] = c->value.targets[i];
    c->types[i] = c->value.targets[i];
  }
  want.type_count = c->value.target_count;
  c->type_count = c->value.target_count;
  c->node = node_for(r, &want);
  c->prefix = "";
  c->is_value = 0;
}

/* A field step from a record or a group. */
static void walk_field(R * r, Ctx * c, const VdStep * step, const char * path,
    size_t * last_list) {
  const char * at = vd_join(r, c->prefix, step->text, step->len);
  VField f;
  int hidden = 0;
  if (r->rc != GDEFCORE_OK) {
    return;
  }
  if (!field_in(r, c, at, path, &f, &hidden)) {
    defer_for(r, c->types, c->type_count);
    refuse(r, "Path `%s`: there is no field `%.*s`.", path, (int)step->len,
        step->text);
    return;
  }
  c->governed |= hidden;
  c->value_spelled = field_spelled(r, c->spelled, at);
  (void)covered(r, c->value_spelled);
  if (f.many || f.per_language) {
    enter_items(r, c, at, &f, last_list);
  }
  if (f.type == GDEFSTOR_FIELD_GROUP) {
    c->prefix = at;
    return;
  }
  c->is_value = 1;
  c->value = f;
  /* A list's item is read at the list's node; a single value by its field. */
  c->field = f.many || f.per_language ? "" : at;
}

/* Whether a reference field of @p types points at a type of @p c. */
static int points_here(const Ctx * c, const VField * f) {
  size_t i;
  size_t k;
  if (f->type != GDEFSTOR_FIELD_REFERENCE || f->personal) {
    return 0;
  }
  for (i = 0; i < f->target_count; i++) {
    for (k = 0; k < c->type_count; k++) {
      if (strcmp(f->targets[i], c->types[k]) == 0) {
        return 1;
      }
    }
  }
  return 0;
}

/* The path a reverse step over @p field of @p type gives from @p c. */
static const char * reversed(R * r, const Ctx * c, const char * type,
    const char * field) {
  char step[2 * GDEFCORE_VIEWDEF_MAX_PATH];
  if (r->in_hops) {
    return c->spelled;
  }
  (void)snprintf(step, sizeof step, "<%s:%s>", type, field);
  return vd_join(r, c->spelled, step, strlen(step));
}

/* A reverse step. Writes its full form into @p full. */
static void walk_reverse(R * r, Ctx * c, const VdStep * step,
    const char * path, char * full, size_t full_cap) {
  const char * type = vd_dup(r, step->text, step->len);
  const VType * t;
  const VField * found = NULL;
  VdNode want;
  if (r->rc != GDEFCORE_OK) {
    return;
  }
  t = type_of(r, type);
  if (t == NULL) {
    return;
  }
  if (closed_type(type) || !t->exists) {
    defer_for(r, &type, 1);
    refuse(r, "Path `%s`: there is no type `%s`.", path, type);
    return;
  }
  if (step->field != NULL) {
    const char * name = vd_dup(r, step->field, step->field_len);
    found = field_at(t, name);
    if (found == NULL || closed_field(type, name) || !points_here(c, found) ||
        (r->using_ != 0 && !covered(r, reversed(r, c, type, name)) &&
            unreadable(r, type, name))) {
      refuse(r, "Path `%s`: `%s` has no field `%s` that refers here.", path,
          type, name);
      return;
    }
  } else {
    size_t i;
    for (i = 0; i < t->count; i++) {
      if (!points_here(c, &t->fields[i]) ||
          closed_field(type, t->fields[i].path) ||
          (r->using_ != 0 &&
              !covered(r, reversed(r, c, type, t->fields[i].path)) &&
              unreadable(r, type, t->fields[i].path))) {
        continue;
      }
      if (found != NULL) {
        refuse(r,
            "Path `%s`: `%s` refers here by `%s` and by `%s`; name one, as "
            "`<%s:%s>`.",
            path, type, found->path, t->fields[i].path, type, found->path);
        return;
      }
      found = &t->fields[i];
    }
    if (found == NULL) {
      refuse(r, "Path `%s`: no field of `%s` refers here.", path, type);
      return;
    }
  }
  /* A callback must not choose which records a list holds: the list's total
   * would count the ones it refuses. */
  if (governed_within(r, type, found->path)) {
    refuse(r,
        "Path `%s`: `%s` of `%s` is governed, and records cannot be listed by "
        "it.",
        path, found->path, type);
    return;
  }
  memset(&want, 0, sizeof want);
  want.kind = kNodeReverse;
  want.parent = c->node;
  want.governed = c->governed;
  want.field = found->path;
  want.type = type;
  want.list = 1;
  want.types[0] = type;
  want.type_count = 1;
  want.spelled = reversed(r, c, type, found->path);
  want.unchecked = covered(r, want.spelled);
  want.unpublished = may_be_unpublished(r, want.spelled);
  want.lift = want.unchecked ? 0 : SIZE_MAX;
  c->spelled = want.spelled;
  c->node = node_for(r, &want);
  c->types[0] = type;
  c->type_count = 1;
  c->prefix = "";
  c->is_value = 0;
  (void)snprintf(full, full_cap, "<%s:%s>", type, found->path);
}

static void walk_named(R * r, Ctx * c, const char * name, const char * path,
    size_t * last_list);
static VdCond * condition(R * r, size_t scope, const char * type,
    const char * text, size_t len, const char * what);

/* ---- named paths -------------------------------------------------------- */

/* A copy of a path in the resolver's memory: a provider keeps nothing. */
static const char * vd_copy(R * r, const char * s, size_t n) {
  return s == NULL ? NULL : vd_dup(r, s, n);
}

static const GDEFCORE_Module_Path * copy_path(R * r,
    const GDEFCORE_Module_Path * in) {
  GDEFCORE_Module_Path * out =
      (GDEFCORE_Module_Path *)vd_alloc(r, sizeof *out);
  GDEFCORE_Module_Hop * hops = (GDEFCORE_Module_Hop *)vd_alloc(r,
      in->nhops * sizeof *hops);
  size_t h;
  size_t w;
  if (out == NULL || hops == NULL) {
    return NULL;
  }
  *out = *in;
  out->name = vd_dup(r, in->name, in->name_len);
  out->type = vd_dup(r, in->type, in->type_len);
  out->hops = hops;
  for (h = 0; h < in->nhops; h++) {
    const GDEFCORE_Module_Hop * a = &in->hops[h];
    GDEFCORE_Module_Hop_Value * where = (GDEFCORE_Module_Hop_Value *)vd_alloc(
        r, (a->where_count + 1) * sizeof *where);
    if (where == NULL) {
      return NULL;
    }
    hops[h] = *a;
    hops[h].field = vd_copy(r, a->field, a->field_len);
    hops[h].type = vd_copy(r, a->type, a->type_len);
    hops[h].relation = vd_copy(r, a->relation, a->relation_len);
    hops[h].near = vd_copy(r, a->near, a->near_len);
    hops[h].far = vd_copy(r, a->far, a->far_len);
    hops[h].condition = vd_copy(r, a->condition, a->condition_len);
    hops[h].where = where;
    for (w = 0; w < a->where_count; w++) {
      where[w] = a->where[w];
      where[w].column =
          vd_copy(r, a->where[w].column, a->where[w].column_len);
      where[w].value = vd_copy(r, a->where[w].value, a->where[w].value_len);
    }
  }
  return r->rc == GDEFCORE_OK ? out : NULL;
}

typedef struct Emitted {
  R * r;
  const char * name;
  const char * module;
  const GDEFCORE_Module_Path * path;
  const char * why;
} Emitted;

static GDEFCORE_Result take_path(void * ctx,
    const GDEFCORE_Module_Path * path) {
  Emitted * e = (Emitted *)ctx;
  const char * why = NULL;
  if (gdefcore_decl_path_check(path, e->module, strlen(e->module), &why) !=
      0) {
    e->why = why;
  } else if (!gdefcore_ent_span_eq(path->name, path->name_len, e->name,
                 strlen(e->name))) {
    e->why = "it is another path";
  } else {
    e->path = copy_path(e->r, path);
  }
  return e->r->rc == GDEFCORE_ERR_OOM ? GDEFCORE_ERR_OOM : GDEFCORE_OK;
}

/* The path called @p name, declared or given by a provider; NULL when there
 * is none or on a failure. */
static const GDEFCORE_Module_Path * path_named(R * r, const char * name) {
  GDEFCORE_Host * host = gdefcore_catalog_host(r->catalog);
  const GDEFCORE_Changeset * cs =
      r->source != NULL ? r->source->changeset : NULL;
  const GDEFCORE_Module_Path ** items = NULL;
  const GDEFCORE_Module_Path * found = NULL;
  const GDEFCORE_Module_Path_Provider * provider = NULL;
  const uint8_t * tenant;
  size_t tenant_len = 0;
  size_t count = 0;
  size_t i;
  Emitted e;
  memset(&e, 0, sizeof e);
  if (host == NULL) {
    return NULL;
  }
  tenant = gdefcore_catalog_tenant(r->catalog, &tenant_len);
  fail(r, gdefcore_module_paths(host, tenant, tenant_len, cs, &items, &count));
  for (i = 0; i < count; i++) {
    if (gdefcore_ent_span_eq(items[i]->name, items[i]->name_len, name,
            strlen(name))) {
      found = copy_path(r, items[i]);
    }
  }
  gdefcore_module_declared_free(host, items);
  if (found != NULL || r->rc != GDEFCORE_OK) {
    return found;
  }
  fail(r, gdefcore_module_path_provider(host, tenant, tenant_len, cs, name,
      strlen(name), &provider, &e.module));
  if (r->rc != GDEFCORE_OK || provider == NULL) {
    return NULL;
  }
  e.r = r;
  e.name = name;
  fail(r, provider->get(r->catalog, name, strlen(name), take_path, &e,
      provider->user));
  if (e.why != NULL) {
    refuse(r, "The path `{%s}` that its module gives is refused: %s.", name,
        e.why);
  }
  return e.path;
}

/* Whether a relation column holds an entity of types a definition reaches. */
static int reaches(const GDEFCORE_Module_Relation_Column * col) {
  size_t i;
  if (col->kind != GDEFCORE_RELATION_ENTITY || col->target_count == 0 ||
      col->target_count > GDEFCORE_VD_TARGETS) {
    return 0;
  }
  for (i = 0; i < col->target_count; i++) {
    if (closed_type(col->targets[i])) {
      return 0;
    }
  }
  return 1;
}

static const GDEFCORE_Module_Relation_Column * column_of(
    const GDEFCORE_Module_Declared_Relation * rel, const char * name) {
  size_t i;
  for (i = 0; i < rel->ncolumns; i++) {
    if (gdefcore_ent_span_eq(rel->columns[i].name, rel->columns[i].name_len,
            name, strlen(name))) {
      return &rel->columns[i];
    }
  }
  return NULL;
}

/* The field of a relation row that holds @p column of @p rel. */
static const char * row_field_of(
    const GDEFCORE_Module_Declared_Relation * rel,
    const GDEFCORE_Module_Relation_Column * column) {
  size_t i = (size_t)(column - rel->columns);
  return column->kind == GDEFCORE_RELATION_INTEGER
             ? gdefcore_relation_number_field(i)
             : gdefcore_relation_column_field(i);
}

/* A hop across one of the module's relations. */
static void hop_relation(R * r, Ctx * c, const GDEFCORE_Module_Hop * hop,
    const char * path, const char * named, size_t * last_list) {
  GDEFCORE_Host * host = gdefcore_catalog_host(r->catalog);
  const GDEFCORE_Module_Declared_Relation ** items = NULL;
  const GDEFCORE_Module_Declared_Relation * rel = NULL;
  const GDEFCORE_Module_Relation_Column * near;
  const GDEFCORE_Module_Relation_Column * far;
  const uint8_t * tenant;
  size_t tenant_len = 0;
  size_t count = 0;
  size_t i;
  size_t k;
  int here = 0;
  const char * dot = strchr(named, '.');
  size_t prefix = dot != NULL ? (size_t)(dot - named) + 1 : 0;
  VdNode want;
  VdWhere * where;
  if (host == NULL) {
    return;
  }
  tenant = gdefcore_catalog_tenant(r->catalog, &tenant_len);
  fail(r, gdefcore_module_relations(host, tenant, tenant_len,
      r->source != NULL ? r->source->changeset : NULL, &items, &count));
  for (i = 0; i < count; i++) {
    if (gdefcore_ent_span_eq(items[i]->name, items[i]->name_len,
            hop->relation, hop->relation_len) &&
        hop->relation_len > prefix &&
        memcmp(hop->relation, named, prefix) == 0) {
      rel = items[i];
    }
  }
  memset(&want, 0, sizeof want);
  near = rel != NULL ? column_of(rel, hop->near) : NULL;
  far = rel != NULL ? column_of(rel, hop->far) : NULL;
  if (rel == NULL) {
    refuse(r, "Path `%s`: `{%s}` crosses `%s`, which is no relation of its "
              "module.",
        path, named, hop->relation);
  } else if (near == NULL || far == NULL || near == far || !reaches(near) ||
             !reaches(far)) {
    refuse(r, "Path `%s`: `{%s}` needs two entity columns of `%s` that name "
              "types.",
        path, named, hop->relation);
  } else {
    for (i = 0; i < near->target_count; i++) {
      for (k = 0; k < c->type_count; k++) {
        here |= strcmp(near->targets[i], c->types[k]) == 0;
      }
    }
    if (!here) {
      refuse(r, "Path `%s`: the column `%s` of `%s` does not name this type.",
          path, hop->near, hop->relation);
    }
  }
  where = (VdWhere *)vd_alloc(r, (hop->where_count + 1) * sizeof *where);
  for (i = 0; r->rc == GDEFCORE_OK && i < hop->where_count; i++) {
    const GDEFCORE_Module_Hop_Value * v = &hop->where[i];
    const GDEFCORE_Module_Relation_Column * col = column_of(rel, v->column);
    int type;
    if (col == NULL || col == near || col == far) {
      refuse(r, "Path `%s`: `%s` has no other column `%s` to hold a constant.",
          path, hop->relation, v->column);
      break;
    }
    type = col->kind == GDEFCORE_RELATION_INTEGER ? GDEFSTOR_FIELD_INTEGER
           : col->kind == GDEFCORE_RELATION_ENTITY ? GDEFSTOR_FIELD_REFERENCE
                                                   : GDEFSTOR_FIELD_TEXT;
    if (!reads_as(type, 0, v->value, v->value_len)) {
      refuse(r, "Path `%s`: the constant for `%s` is not of its kind.", path,
          v->column);
      break;
    }
    where[i].column = v->column;
    where[i].value = v->value;
    where[i].field = row_field_of(rel, col);
    where[i].type = col->kind == GDEFCORE_RELATION_INTEGER
                        ? GDEFSTOR_FIELD_INTEGER
                        : GDEFSTOR_FIELD_TEXT;
  }
  if (r->rc == GDEFCORE_OK) {
    want.kind = kNodeRelation;
    want.parent = c->node;
    want.governed = c->governed;
    want.field = vd_dup(r, hop->relation, hop->relation_len);
    want.near = hop->near;
    want.far = hop->far;
    want.near_field = row_field_of(rel, near);
    want.far_field = row_field_of(rel, far);
    want.where = where;
    want.where_count = hop->where_count;
    want.list = 1;
    want.unchecked = covered(r, c->spelled);
    want.unpublished = may_be_unpublished(r, c->spelled);
    want.lift = SIZE_MAX;
    want.spelled = c->spelled;
    for (i = 0; i < far->target_count; i++) {
      want.types[i] = vd_dup(r, far->targets[i], far->target_lens[i]);
      c->types[i] = want.types[i];
    }
    want.type_count = far->target_count;
    c->type_count = far->target_count;
    c->node = node_for(r, &want);
    c->prefix = "";
    c->is_value = 0;
    *last_list = c->node;
  }
  gdefcore_module_declared_free(host, items);
}

/* A hop through a reference field, which may be one inside groups. */
static void hop_field(R * r, Ctx * c, const GDEFCORE_Module_Hop * hop,
    const char * path, size_t * last_list) {
  const char * at = hop->field;
  while (r->rc == GDEFCORE_OK) {
    const char * dot = strchr(at, '.');
    VdStep step;
    memset(&step, 0, sizeof step);
    step.kind = kStepField;
    step.text = at;
    step.len = dot != NULL ? (size_t)(dot - at) : strlen(at);
    if (c->is_value) {
      refuse(r, "Path `%s`: `%s` is no field of a group.", path, hop->field);
      return;
    }
    walk_field(r, c, &step, path, last_list);
    if (dot == NULL) {
      break;
    }
    at = dot + 1;
  }
  if (r->rc != GDEFCORE_OK) {
    return;
  }
  if (!c->is_value) {
    refuse(r, "Path `%s`: `%s` names no record.", path, hop->field);
    return;
  }
  follow(r, c, path);
}

/* The hops of @p p from @p c, which stands at a record of its type. */
static void walk_hops(R * r, Ctx * c, const GDEFCORE_Module_Path * p,
    const char * path, size_t * last_list) {
  size_t h;
  c->types[0] = p->type;
  c->type_count = 1;
  for (h = 0; r->rc == GDEFCORE_OK && h < p->nhops; h++) {
    const GDEFCORE_Module_Hop * hop = &p->hops[h];
    r->cond_key = hop->condition;
    if (hop->kind == GDEFCORE_HOP_FIELD) {
      hop_field(r, c, hop, path, last_list);
    } else if (hop->kind == GDEFCORE_HOP_REVERSE) {
      VdStep step;
      char full[2 * GDEFCORE_VIEWDEF_MAX_PATH];
      memset(&step, 0, sizeof step);
      step.kind = kStepReverse;
      step.text = hop->type;
      step.len = hop->type_len;
      step.field = hop->field;
      step.field_len = hop->field_len;
      walk_reverse(r, c, &step, path, full, sizeof full);
      *last_list = c->node;
    } else {
      hop_relation(r, c, hop, path, p->name, last_list);
    }
    r->cond_key = NULL;
    if (r->rc == GDEFCORE_OK && hop->condition != NULL) {
      size_t node = c->node;
      int outer = r->hop_cond;
      const GDEFCORE_Module_Filter * filter = r->filter;
      char what[GDEFCORE_VIEWDEF_MAX_PATH + 32];
      VdCond * cond;
      (void)snprintf(what, sizeof what, "Path `{%.200s}`", p->name);
      r->hop_cond = 1;
      r->filter = NULL;
      cond = condition(r, node, c->types[0], hop->condition,
          hop->condition_len, what);
      r->hop_cond = outer;
      r->filter = filter;
      if (cond != NULL) {
        r->out->nodes[node].cond = cond;
      }
    }
  }
  r->cond_key = NULL;
}

static void walk_named(R * r, Ctx * c, const char * name, const char * path,
    size_t * last_list) {
  const char * named = vd_dup(r, name, strlen(name));
  const GDEFCORE_Module_Path * p;
  const char * outer = r->cond_key;
  size_t i;
  if (r->rc != GDEFCORE_OK) {
    return;
  }
  p = path_named(r, named);
  if (p == NULL) {
    refuse(r, "Path `%s`: there is no path `{%s}`.", path, named);
    return;
  }
  for (i = 0; i < c->type_count; i++) {
    if (strcmp(c->types[i], p->type) == 0) {
      break;
    }
  }
  if (i == c->type_count) {
    refuse(r, "Path `%s`: `{%s}` starts at `%s`.", path, named, p->type);
    return;
  }
  {
    char braced[GDEFCORE_VIEWDEF_MAX_PATH + 3];
    int inside = r->in_hops;
    if (!inside) {
      (void)snprintf(braced, sizeof braced, "{%.256s}", named);
      c->spelled = vd_join(r, c->spelled, braced, strlen(braced));
    }
    r->in_hops = 1;
    walk_hops(r, c, p, path, last_list);
    r->in_hops = inside;
  }
  r->cond_key = outer;
}

/* What each written step of a walk did, for the steps of a shown path. */
typedef struct VdTraced {
  const char * key;
  size_t before; /* the node the step started at */
  size_t after;  /* and ended at */
  size_t record; /* the node a later step made of what it ended at */
  int named;
} VdTraced;

struct VdTrace {
  VdTraced at[GDEFCORE_VIEWDEF_MAX_STEPS];
  size_t count;
};

/* A walk: from @p c through @p steps, ending where the last leaves it.
 * @p full, of GDEFCORE_VIEWDEF_MAX_PATH + 1 bytes, receives the path in full
 * form; @p leaf the value the path ends at, when it ends at one (nonzero);
 * @p last_list the deepest list node the last step made, or SIZE_MAX. */
static int walk(R * r, Ctx * c, const char * path, size_t len, char * full,
    VdLeaf * leaf, size_t * last_list) {
  VdStep steps[GDEFCORE_VIEWDEF_MAX_STEPS];
  size_t n = 0;
  size_t i;
  size_t used = 0;
  int fact = kFactNone;
  const char * why = NULL;
  const char * text;
  /* Taken at once: a named path's conditions walk paths of their own. */
  struct VdTrace * trace = r->trace;
  r->trace = NULL;
  full[0] = '\0';
  *last_list = SIZE_MAX;
  memset(leaf, 0, sizeof *leaf);
  if (path == NULL && len > 0) {
    refuse(r, "A path is not there.");
    return 0;
  }
  text = vd_dup(r, path, len);
  if (r->rc != GDEFCORE_OK) {
    return 0;
  }
  if (gdefcore_viewdef_path_parse(text, len, steps, &n, &why) != 0) {
    refuse(r, "Path `%.*s`: %s.",
        (int)(len > GDEFCORE_VIEWDEF_MAX_PATH ? GDEFCORE_VIEWDEF_MAX_PATH
                                              : len),
        text, why);
    return 0;
  }
  for (i = 0; i < n && r->rc == GDEFCORE_OK; i++) {
    const VdStep * step = &steps[i];
    char part[2 * GDEFCORE_VIEWDEF_MAX_PATH];
    size_t before = 0;
    *last_list = SIZE_MAX;
    (void)snprintf(part, sizeof part, "%.*s", (int)step->len, step->text);
    if (step->kind == kStepFact && step->fact == kFactValue) {
      /* The item of a list of plain values: where the walk stands. */
      if (!c->is_value || c->field[0] != '\0') {
        refuse(r, "Path `%s`: `@value` is an item of a list of values.", text);
        break;
      }
    } else {
      if (fact == kFactCreator) {
        /* The one account whose principal the creator is. */
        VdNode want;
        const char * creator = field_spelled(r, c->spelled, "@creator");
        int off = covered(r, creator);
        if (r->using_ != 0 && !off && unreadable(r, kAccount, "principal")) {
          refuse(r, "Path `%s`: there is no field `principal`.", text);
          break;
        }
        if (governed(r, kAccount, "principal")) {
          refuse(r,
              "Path `%s`: `principal` of `%s` is governed, and the creator's "
              "account cannot be found by it.",
              text, kAccount);
          break;
        }
        memset(&want, 0, sizeof want);
        want.kind = kNodeCreator;
        want.parent = c->node;
        want.governed = c->governed;
        want.types[0] = kAccount;
        want.type_count = 1;
        want.unchecked = off;
        want.unpublished = may_be_unpublished(r, creator);
        want.lift = off ? 0 : SIZE_MAX;
        want.spelled = creator;
        c->spelled = creator;
        c->node = node_for(r, &want);
        c->types[0] = kAccount;
        c->type_count = 1;
        c->is_value = 0;
        fact = kFactNone;
      } else if (fact != kFactNone) {
        refuse(r, "Path `%s`: there is no step after a record fact.", text);
        break;
      }
      if (c->is_value) {
        follow(r, c, text);
        if (r->rc != GDEFCORE_OK) {
          break;
        }
      }
      if (step->kind != kStepField && c->prefix[0] != '\0') {
        refuse(r, "Path `%s`: a group holds only its fields.", text);
        break;
      }
      /* The creator's account or the record a reference names, when this
       * step made it, is what the step before stands for. */
      if (trace != NULL && trace->count > 0 &&
          c->node != trace->at[trace->count - 1].after) {
        trace->at[trace->count - 1].record = c->node;
      }
      before = c->node;
      if (step->kind == kStepField) {
        walk_field(r, c, step, text, last_list);
      } else if (step->kind == kStepFact) {
        fact = step->fact;
      } else if (step->kind == kStepReverse) {
        walk_reverse(r, c, step, text, part, sizeof part);
        *last_list = c->node;
      } else {
        walk_named(r, c, part, text, last_list);
      }
    }
    if (r->rc != GDEFCORE_OK) {
      break;
    }
    {
      int put = snprintf(full + used, GDEFCORE_VIEWDEF_MAX_PATH + 1 - used,
          "%s%s%s%s", i > 0 ? "." : "",
          step->kind == kStepNamed ? "{" : "", part,
          step->kind == kStepNamed ? "}" : "");
      if (put < 0 || (size_t)put > GDEFCORE_VIEWDEF_MAX_PATH - used) {
        refuse(r, "Path `%s`: written in full it is longer than a path may be.",
            text);
        break;
      }
      used += (size_t)put;
    }
    if (trace != NULL &&
        !(step->kind == kStepFact && step->fact == kFactValue)) {
      VdTraced * t = &trace->at[trace->count++];
      t->named = step->kind == kStepNamed;
      t->key = vd_copy(r, full + used - strlen(part) - (t->named ? 2 : 0),
          strlen(part) + (t->named ? 2 : 0));
      t->before = before;
      t->after = c->node;
      t->record = SIZE_MAX;
    }
  }
  if (r->rc != GDEFCORE_OK) {
    return 0;
  }
  leaf->node = c->node;
  leaf->lift = SIZE_MAX;
  if (fact != kFactNone) {
    leaf->field = "";
    leaf->fact = fact;
    leaf->type = fact == kFactId || fact == kFactCreator
                     ? GDEFSTOR_FIELD_REFERENCE
                 : fact == kFactPublished ? GDEFSTOR_FIELD_BOOLEAN
                                          : GDEFSTOR_FIELD_DATETIME;
    leaf->governed = c->governed;
    {
      static const char * const facts[] = {"", "@id", "@creator", "@created",
          "@published", "@value"};
      const char * at = field_spelled(r, c->spelled, facts[fact]);
      leaf->unchecked = covered(r, at);
      leaf->unpublished = may_be_unpublished(r, at);
    }
  } else if (c->is_value) {
    leaf->field = c->field;
    leaf->unchecked = covered(r, c->value_spelled);
    leaf->unpublished = may_be_unpublished(r, c->value_spelled);
    leaf->lift = lift_of(r, c->spelled, c->field);
    leaf->type = c->value.type;
    leaf->scale = c->value.scale;
    leaf->personal = c->value.personal;
    leaf->translatable = c->value.translatable;
    leaf->governed = c->governed;
    if (c->value.type == GDEFSTOR_FIELD_REFERENCE) {
      for (i = 0; i < c->value.target_count; i++) {
        leaf->targets[i] = c->value.targets[i];
      }
      leaf->target_count = c->value.target_count;
    }
  } else {
    return 0;
  }
  return 1;
}

/* The walk start at the base record. */
static void at_base(const R * r, Ctx * c) {
  memset(c, 0, sizeof *c);
  c->prefix = "";
  c->field = "";
  c->types[0] = r->out->base;
  c->type_count = 1;
  c->spelled = "";
  c->value_spelled = "";
}

/* The walk start at an item of the list node @p node. */
static void at_node(R * r, size_t node, Ctx * c) {
  const VdNode * n = &r->out->nodes[node];
  size_t i;
  memset(c, 0, sizeof *c);
  c->node = node;
  c->prefix = "";
  c->field = "";
  for (i = 0; i < n->type_count; i++) {
    c->types[i] = n->types[i];
  }
  c->type_count = n->type_count;
  c->governed = n->governed;
  c->spelled = n->spelled != NULL ? n->spelled : "";
  c->value_spelled = c->spelled;
  if (n->kind != kNodeItems) {
    return;
  }
  if (n->group) {
    c->prefix = n->field;
    return;
  }
  c->is_value = 1;
  c->value_spelled = field_spelled(r, c->spelled, n->field);
  c->value.type = n->value_type;
  c->value.scale = n->value_scale;
  c->value.personal = n->value_personal;
  c->value.translatable = n->value_translatable;
  for (i = 0; i < n->target_count; i++) {
    c->value.targets[i] = n->targets[i];
  }
  c->value.target_count = n->target_count;
}

/* Records moved between to reach @p node, and the lists on the way. */
static void measure(const R * r, size_t node, size_t * hops, size_t * lists) {
  *hops = 0;
  *lists = 0;
  while (node != 0 && node != SIZE_MAX) {
    const VdNode * n = &r->out->nodes[node];
    *hops += n->kind != kNodeItems;
    *lists += node_is_list(n) != 0;
    node = n->parent;
  }
}

/* Resolve a path that must end at a value or a fact, from @p start. */
static int value_path(R * r, const Ctx * start, const char * path, size_t len,
    char * full, VdLeaf * leaf) {
  Ctx c = *start;
  size_t last = SIZE_MAX;
  size_t hops = 0;
  size_t lists = 0;
  int got = walk(r, &c, path, len, full, leaf, &last);
  if (r->rc != GDEFCORE_OK) {
    return 0;
  }
  if (!got) {
    refuse(r, "Path `%s`: it ends at a record or a group, not at a value.",
        full);
    return 0;
  }
  measure(r, leaf->node, &hops, &lists);
  if (hops > GDEFCORE_VIEWDEF_MAX_HOPS) {
    refuse(r, "Path `%s`: it moves between records more often than a path may.",
        full);
    return 0;
  }
  return 1;
}

/* ---- conditions --------------------------------------------------------- */

static const VdUse * use_of(const VdCond * c, const char * path, size_t len) {
  size_t i;
  for (i = 0; i < c->use_count; i++) {
    if (gdefcore_ent_span_eq(c->uses[i].text, strlen(c->uses[i].text), path,
            len) ||
        gdefcore_ent_span_eq(c->uses[i].full, strlen(c->uses[i].full), path,
            len)) {
      return &c->uses[i];
    }
  }
  return NULL;
}

/* The condition view's question about `(path "x")` and `field.x`. */
static int cond_path(void * ctx, const char * path, size_t len, size_t offset,
    CondField * out, const char ** why) {
  R * r = (R *)ctx;
  VdCond * cond = r->cond;
  const VdUse * use;
  (void)offset;
  memset(out, 0, sizeof *out);
  if (r->hop_cond && memchr(path, '{', len) != NULL) {
    *why = "a hop's condition uses no named path";
    return 1;
  }
  use = use_of(cond, path, len);
  if (use == NULL) {
    Ctx start;
    char full[GDEFCORE_VIEWDEF_MAX_PATH + 1];
    VdLeaf leaf;
    VdUse * grown;
    if (cond->scope == 0) {
      at_base(r, &start);
    } else {
      at_node(r, cond->scope, &start);
    }
    if (!value_path(r, &start, path, len, full, &leaf)) {
      *why = "a path is refused";
      return 1;
    }
    grown = (VdUse *)vd_alloc(r, (cond->use_count + 1) * sizeof *grown);
    if (grown == NULL) {
      *why = "out of memory";
      return 1;
    }
    if (cond->use_count > 0) {
      memcpy(grown, cond->uses, cond->use_count * sizeof *grown);
    }
    cond->uses = grown;
    grown[cond->use_count].text = vd_dup(r, path, len);
    grown[cond->use_count].full = vd_dup(r, full, strlen(full));
    grown[cond->use_count].leaf = leaf;
    use = &grown[cond->use_count];
    cond->use_count += 1;
  }
  {
    size_t hops = 0;
    size_t lists = 0;
    measure(r, use->leaf.node, &hops, &lists);
    out->found = 1;
    out->personal = use->leaf.personal;
    out->governed = use->leaf.governed;
    out->many = lists > 0;
    out->type = use->leaf.type;
    out->scale = use->leaf.scale;
  }
  return 0;
}

static int arg_index(const R * r, const char * name, size_t len) {
  size_t i;
  for (i = 0; i < r->out->arg_count; i++) {
    if (bytes_are(name, len, r->out->args[i].name)) {
      return (int)i;
    }
  }
  return -1;
}

/* Say that argument @p i is compared with a value of @p type. */
static int arg_typed(R * r, int i, int type, int scale) {
  VdArg * a = &r->out->args[i];
  if (a->type == 0) {
    a->type = type;
    a->scale = scale;
    return 1;
  }
  return a->type == type && a->scale == scale;
}

static int cond_arg(void * ctx, const char * name, size_t len, size_t offset,
    int type, int scale, const char ** why) {
  R * r = (R *)ctx;
  int i;
  (void)offset;
  if (r->hop_cond) {
    *why = "a hop's condition takes no argument";
    return 1;
  }
  if (r->filter != NULL) {
    size_t p;
    for (p = 0; p < r->filter->nparams; p++) {
      const GDEFCORE_Module_Filter_Param * q = &r->filter->params[p];
      if (!gdefcore_ent_span_eq(q->name, q->name_len, name, len)) {
        continue;
      }
      if (q->type != type || q->scale != scale) {
        (void)snprintf(r->cond_why, sizeof r->cond_why,
            "`$%.*s` is compared with something its parameter is not",
            (int)q->name_len, q->name);
        *why = r->cond_why;
        return 1;
      }
      r->params_used |= (uint32_t)1 << p;
      return 0;
    }
    (void)snprintf(r->cond_why, sizeof r->cond_why,
        "`$%.*s` is not one of its parameters",
        (int)(len > kNameMax ? kNameMax : len), name);
    *why = r->cond_why;
    return 1;
  }
  i = arg_index(r, name, len);
  if (i < 0) {
    (void)snprintf(r->cond_why, sizeof r->cond_why, "`$%.*s` is not declared",
        (int)(len > kNameMax ? kNameMax : len), name);
    *why = r->cond_why;
    return 1;
  }
  if (!arg_typed(r, i, type, scale)) {
    (void)snprintf(r->cond_why, sizeof r->cond_why,
        "`$%s` is compared with two kinds of value", r->out->args[i].name);
    *why = r->cond_why;
    return 1;
  }
  r->cond->args |= (uint32_t)1 << i;
  return 0;
}

static const char * full_of(void * ctx, const char * path, size_t len,
    size_t * out_len) {
  const VdUse * use = use_of((const VdCond *)ctx, path, len);
  if (use == NULL) {
    *out_len = len;
    return path;
  }
  *out_len = strlen(use->full);
  return use->full;
}

/* Keep @p parsed with the view, to be freed with it. */
static int keep_parsed(R * r, GDEFCORE_Condition * parsed) {
  GDEFCORE_ViewDef_Resolved * o = r->out;
  GDEFCORE_Condition ** grown = (GDEFCORE_Condition **)vd_grow(r, o->parsed,
      o->parsed_count, &o->parsed_cap, sizeof *o->parsed);
  if (grown == NULL) {
    gdefcore_condition_free(parsed);
    return 0;
  }
  o->parsed = grown;
  o->parsed[o->parsed_count] = parsed;
  o->parsed_count += 1;
  return 1;
}

/* A module's check stops at a condition's first refusal, and one that rests
 * on a type not defined yet is left for later: so each of its paths is walked
 * on its own first, that no other fault hides behind such a one. */
static void check_each_path(R * r, const VdCond * cond,
    const GDEFCORE_Condition * parsed) {
  const char * text = NULL;
  size_t len = 0;
  size_t i;
  int is_arg = 0;
  for (i = 0; r->rc == GDEFCORE_OK &&
              gdefcore_condition_view_word(parsed, i, &is_arg, &text, &len);
       i++) {
    char full[GDEFCORE_VIEWDEF_MAX_PATH + 1];
    VdLeaf leaf;
    Ctx start;
    int deferred = r->deferred;
    /* A hop's condition names no path, which is refused as it is read. */
    if (is_arg || (r->hop_cond && memchr(text, '{', len) != NULL)) {
      continue;
    }
    if (cond->scope == 0) {
      at_base(r, &start);
    } else {
      at_node(r, cond->scope, &start);
    }
    r->deferred = 0;
    (void)value_path(r, &start, text, len, full, &leaf);
    if (r->rc == GDEFCORE_ERR_INVALID && r->deferred) {
      r->rc = GDEFCORE_OK;
    }
    r->deferred = deferred;
  }
}

/* Check a condition whose paths start at @p scope, a record of @p type (the
 * scope's). @p what names it in a refusal. NULL on a failure. */
static VdCond * condition(R * r, size_t scope, const char * type,
    const char * text, size_t len, const char * what) {
  CondViewLookup lookup = {r, cond_path, cond_arg};
  GDEFCORE_Condition * parsed = NULL;
  GDEFCORE_Condition_Error error;
  GDEFCORE_Result rc;
  VdCond * cond = (VdCond *)vd_alloc(r, sizeof *cond);
  VdCond * outer = r->cond;
  char * canon = NULL;
  size_t canon_len = 0;
  if (cond == NULL) {
    return NULL;
  }
  cond->scope = scope;
  memset(&error, 0, sizeof error);
  error.size = sizeof error;
  if (text == NULL || len == 0) {
    refuse(r, "%s: the condition is empty.", what);
    return NULL;
  }
  rc = gdefcore_condition_parse(text, len, &parsed, &error);
  if (rc != GDEFCORE_OK) {
    if (rc == GDEFCORE_ERR_INVALID) {
      refuse(r, "%s: %s.", what, error.message);
    }
    fail(r, rc);
    return NULL;
  }
  r->cond = cond;
  r->using_ += 1;
  if (r->own_module != NULL) {
    check_each_path(r, cond, parsed);
    if (r->rc != GDEFCORE_OK) {
      r->cond = outer;
      r->using_ -= 1;
      if (r->rc == GDEFCORE_ERR_INVALID && r->why != NULL && r->why_cap > 0) {
        prefix_why(r, what);
      }
      gdefcore_condition_free(parsed);
      return NULL;
    }
  }
  rc = gdefcore_condition_validate_view(r->catalog, parsed, type, strlen(type),
      r->source != NULL ? r->source->changeset : NULL, &lookup, &error);
  r->cond = outer;
  r->using_ -= 1;
  /* A path's own refusal is already said; say which condition read it. */
  if (r->rc == GDEFCORE_ERR_INVALID && r->why != NULL && r->why_cap > 0) {
    prefix_why(r, what);
  } else if (rc == GDEFCORE_ERR_INVALID) {
    refuse(r, "%s: %s.", what, error.message);
  }
  fail(r, rc);
  if (r->rc == GDEFCORE_OK) {
    rc = gdefcore_condition_canonical_mapped(parsed, full_of, cond, &canon,
        &canon_len);
    if (rc == GDEFCORE_ERR_LIMIT) {
      refuse(r, "%s: written in full it is longer than a condition may be.",
          what);
    }
    fail(r, rc);
  }
  gdefcore_condition_free(parsed);
  if (r->rc != GDEFCORE_OK) {
    gdefcore_condition_text_free(canon);
    return NULL;
  }
  cond->text = vd_dup(r, canon, canon_len);
  parsed = NULL;
  fail(r, gdefcore_condition_parse(canon, canon_len, &parsed, NULL));
  gdefcore_condition_text_free(canon);
  if (r->rc != GDEFCORE_OK || !keep_parsed(r, parsed)) {
    return NULL;
  }
  cond->parsed = parsed;
  return cond;
}

/* ---- the parts of a definition ------------------------------------------ */

static int name_ok(const char * s, size_t n) {
  size_t i;
  if (s == NULL || n == 0 || n > kNameMax) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    char c = s[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
            c == '_')) {
      return 0;
    }
  }
  return 1;
}

static int label_ok(const char * s, size_t n) {
  size_t i;
  if (n > GDEFCORE_VIEWDEF_MAX_LABEL || (s == NULL && n > 0)) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    if ((unsigned char)s[i] < 0x20 || s[i] == 0x7f) {
      return 0;
    }
  }
  return 1;
}

/* A counted array of sized structs: within @p max, and every one its size. */
static int array_ok(const void * items, size_t count, size_t max,
    size_t size) {
  size_t i;
  if (count > max || (items == NULL && count > 0)) {
    return 0;
  }
  for (i = 0; i < count; i++) {
    size_t at = 0;
    memcpy(&at, (const char *)items + i * size, sizeof at);
    if (at != size) {
      return 0;
    }
  }
  return 1;
}

#define ARRAY_OK(r, items, count, max, what)                               \
  (array_ok((items), (count), (max), sizeof *(items)) ||                   \
      (refuse((r), "The view has more " what " than one may, or one that " \
                   "is not a whole struct."),                              \
          0))

static void resolve_args(R * r, const GDEFCORE_ViewDef * def) {
  GDEFCORE_ViewDef_Resolved * o = r->out;
  size_t i;
  o->args = (VdArg *)vd_alloc(r, (def->arg_count + 1) * sizeof *o->args);
  for (i = 0; r->rc == GDEFCORE_OK && i < def->arg_count; i++) {
    const GDEFCORE_ViewDef_Arg * a = &def->args[i];
    if (!name_ok(a->name, a->name_len)) {
      refuse(r, "Argument %zu: its name is not one.", i + 1);
    } else if (bytes_are(a->name, a->name_len, "language") ||
               bytes_are(a->name, a->name_len, "sort") ||
               bytes_are(a->name, a->name_len, "page")) {
      refuse(r, "Argument `%.*s`: the name is a reserved one.",
          (int)a->name_len, a->name);
    } else if (arg_index(r, a->name, a->name_len) >= 0) {
      refuse(r, "Argument `%.*s` is declared twice.", (int)a->name_len,
          a->name);
    } else if (a->source < GDEFCORE_VIEW_SOURCE_URL ||
               a->source > GDEFCORE_VIEW_SOURCE_FIXED) {
      refuse(r, "Argument `%.*s`: it has no source.", (int)a->name_len,
          a->name);
    } else if (a->value == NULL && a->value_len > 0) {
      refuse(r, "Argument `%.*s`: its value is not there.", (int)a->name_len,
          a->name);
    } else if (a->source == GDEFCORE_VIEW_SOURCE_FIXED && a->value_len == 0) {
      refuse(r, "Argument `%.*s` is fixed and has no value.",
          (int)a->name_len, a->name);
    } else if (a->source == GDEFCORE_VIEW_SOURCE_PRINCIPAL &&
               a->value_len != 0) {
      refuse(r, "Argument `%.*s` is the principal and takes no value.",
          (int)a->name_len, a->name);
    } else if (a->value_len > 0 &&
               memchr(a->value, '\0', a->value_len) != NULL) {
      refuse(r, "Argument `%.*s`: its value holds a zero byte.",
          (int)a->name_len, a->name);
    } else if (a->value_len > 0 &&
               memchr(a->value, '\r', a->value_len) != NULL) {
      /* A browser form cannot send one back. */
      refuse(r, "Argument `%.*s`: its value holds a carriage return.",
          (int)a->name_len, a->name);
    } else {
      VdArg * out = &o->args[o->arg_count];
      out->name = vd_dup(r, a->name, a->name_len);
      out->source = a->source;
      out->value = vd_dup(r, a->value, a->value_len);
      o->arg_count += 1;
    }
  }
}

/* What the arguments were found to be, once everything that uses one has
 * said. @p used holds a bit for each that something reads. */
static void check_args(R * r, uint32_t used) {
  size_t i;
  for (i = 0; r->rc == GDEFCORE_OK && i < r->out->arg_count; i++) {
    const VdArg * a = &r->out->args[i];
    if ((used & ((uint32_t)1 << i)) == 0) {
      refuse(r, "Argument `%s` is used by nothing.", a->name);
    } else if (a->source == GDEFCORE_VIEW_SOURCE_PRINCIPAL &&
               a->type != GDEFSTOR_FIELD_REFERENCE &&
               a->type != GDEFSTOR_FIELD_TEXT) {
      refuse(r,
          "Argument `%s` is the principal and is compared with something "
          "else.",
          a->name);
    } else if (a->value[0] != '\0' &&
               !reads_as(a->type, a->scale, a->value, strlen(a->value))) {
      refuse(r, "Argument `%s`: `%s` is not a value of what it is compared "
                "with.",
          a->name, a->value);
    }
  }
}

static int reads_principal(const R * r, uint32_t args) {
  size_t i;
  for (i = 0; i < r->out->arg_count; i++) {
    if ((args & ((uint32_t)1 << i)) != 0 &&
        r->out->args[i].source == GDEFCORE_VIEW_SOURCE_PRINCIPAL) {
      return 1;
    }
  }
  return 0;
}

/* Whether @p cond restricts by the principal: by the word, by an argument
 * that is the principal, or through a path whose own condition does. */
static int cond_principal(const R * r, const VdCond * cond) {
  size_t i;
  size_t node;
  if (cond == NULL) {
    return 0;
  }
  if (gdefcore_condition_view_principal(cond->parsed) ||
      reads_principal(r, cond->args)) {
    return 1;
  }
  for (i = 0; i < cond->use_count; i++) {
    for (node = cond->uses[i].leaf.node; node != cond->scope && node != 0;
        node = r->out->nodes[node].parent) {
      if (cond_principal(r, r->out->nodes[node].cond)) {
        return 1;
      }
    }
  }
  return 0;
}

static int same_leaf(const VdLeaf * a, const VdLeaf * b) {
  return a->node == b->node && a->fact == b->fact &&
         same_text(a->field, b->field);
}

static void add_step(VdShownStep * steps, size_t * count,
    const char * key, int list, size_t node) {
  VdShownStep * s = &steps[(*count)++];
  s->key = key;
  s->list = list;
  s->node = node;
}

/* The steps of the path @p trace walked, which ends at @p leaf. */
static void shown_steps(R * r, const struct VdTrace * trace,
    const VdLeaf * leaf, VdShown * out) {
  const VdNode * nodes = r->out->nodes;
  /* A step for each written one, the lists of the named ones, and `@value`. */
  VdShownStep * steps = (VdShownStep *)vd_alloc(r,
      (2 * GDEFCORE_VIEWDEF_MAX_STEPS + GDEFCORE_VIEWDEF_MAX_LIST_DEPTH) *
          sizeof *steps);
  size_t count = 0;
  size_t i;
  if (steps == NULL) {
    return;
  }
  for (i = 0; i < trace->count; i++) {
    const VdTraced * t = &trace->at[i];
    int last = i + 1 == trace->count;
    size_t lists[GDEFCORE_VIEWDEF_MAX_LIST_DEPTH];
    size_t n = 0;
    size_t k;
    size_t node;
    for (node = t->after; node != t->before; node = nodes[node].parent) {
      if (nodes[node].list) {
        lists[n++] = node;
      }
    }
    for (k = n; k > 0; k--) {
      add_step(steps, &count, t->key, 1, lists[k - 1]);
    }
    if (t->named) {
      /* The record the path ends at, unless it is the last level's: a list's
       * own items, or the records their references name. */
      node = t->after;
      if (n == 0 || (node != lists[0] &&
                        !(nodes[node].kind == kNodeRef &&
                            nodes[node].parent == lists[0] &&
                            nodes[node].field[0] == '\0'))) {
        add_step(steps, &count, t->key, 0, node);
      }
    } else if (n > 0) {
      if (last) {
        add_step(steps, &count, "@value", 0, SIZE_MAX);
      }
    } else if (!last) {
      add_step(steps, &count, t->key, 0, t->record);
    } else if (gdefcore_viewdef_followed(leaf) || leaf->fact == kFactCreator) {
      add_step(steps, &count, t->key, 0, SIZE_MAX);
      add_step(steps, &count, "@value", 0, SIZE_MAX);
    } else {
      add_step(steps, &count, t->key, 0, SIZE_MAX);
    }
  }
  out->steps = steps;
  out->step_count = count;
}

static void resolve_fields(R * r, const GDEFCORE_ViewDef * def) {
  GDEFCORE_ViewDef_Resolved * o = r->out;
  size_t i;
  size_t k;
  size_t shown = 0;
  Ctx base;
  at_base(r, &base);
  if (def->field_count == 0) {
    refuse(r, "The view shows nothing.");
    return;
  }
  o->fields = (VdShown *)vd_alloc(r, def->field_count * sizeof *o->fields);
  for (i = 0; r->rc == GDEFCORE_OK && i < def->field_count; i++) {
    const GDEFCORE_ViewDef_Field * f = &def->fields[i];
    char full[GDEFCORE_VIEWDEF_MAX_PATH + 1];
    struct VdTrace trace;
    VdLeaf leaf;
    size_t hops = 0;
    size_t lists = 0;
    size_t node;
    if (!label_ok(f->label, f->label_len)) {
      refuse(r, "Field %zu: its label is not one.", i + 1);
      return;
    }
    if (f->value_template_len > 0 &&
        !label_ok(f->value_template, f->value_template_len)) {
      refuse(r, "Field %zu: its value template is not a template's name.",
          i + 1);
      return;
    }
    memset(&trace, 0, sizeof trace);
    r->trace = &trace;
    if (!value_path(r, &base, f->path, f->path_len, full, &leaf)) {
      return;
    }
    for (k = 0; k < o->field_count; k++) {
      if (same_leaf(&o->fields[k].leaf, &leaf)) {
        refuse(r, "Path `%s` is shown twice.", full);
        return;
      }
    }
    measure(r, leaf.node, &hops, &lists);
    if (lists > GDEFCORE_VIEWDEF_MAX_LIST_DEPTH) {
      refuse(r, "Path `%s`: it goes through more lists than one may.", full);
      return;
    }
    /* A page is drawn by the view's template, so a value template on one
     * would never run. */
    if (f->value_template_len > 0 && def->format == GDEFCORE_VIEWDEF_PAGE) {
      refuse(r, "Path `%s`: only a CSV or JSON view takes a value template.",
          full);
      return;
    }
    if (f->value_each && f->value_template_len == 0) {
      refuse(r, "Path `%s`: each item is taken only by a value template.", full);
      return;
    }
    if (f->value_each && lists == 0) {
      refuse(r, "Path `%s`: it has one value, so there are no items to take.",
          full);
      return;
    }
    for (node = leaf.node; node != 0; node = o->nodes[node].parent) {
      if (o->nodes[node].list && !o->nodes[node].shown) {
        o->nodes[node].shown = 1;
        shown += 1;
      }
    }
    if (shown > GDEFCORE_VIEWDEF_MAX_LISTS) {
      refuse(r, "Path `%s`: the view shows more lists than one may.", full);
      return;
    }
    o->fields[o->field_count].path = vd_dup(r, full, strlen(full));
    o->fields[o->field_count].label = vd_dup(r, f->label, f->label_len);
    o->fields[o->field_count].value_template =
        f->value_template_len > 0
            ? vd_dup(r, f->value_template, f->value_template_len)
            : "";
    o->fields[o->field_count].value_each = f->value_each != 0;
    o->fields[o->field_count].leaf = leaf;
    shown_steps(r, &trace, &leaf, &o->fields[o->field_count]);
    o->field_count += 1;
  }
}

/* What a column is headed: its label, or its path in full. */
static const char * heading(const VdShown * shown) {
  return shown->label != NULL && shown->label[0] != '\0' ? shown->label
                                                         : shown->path;
}

/* A JSON row is an object keyed by its columns' headings. */
static void unique_headings(R * r) {
  const GDEFCORE_ViewDef_Resolved * o = r->out;
  size_t i;
  size_t k;
  if (r->rc != GDEFCORE_OK || o->format != GDEFCORE_VIEWDEF_JSON) {
    return;
  }
  for (i = 1; i < o->field_count; i++) {
    for (k = 0; k < i; k++) {
      if (strcmp(heading(&o->fields[i]), heading(&o->fields[k])) == 0) {
        refuse(r, "Two columns are labelled `%s`, which JSON cannot hold.",
            heading(&o->fields[i]));
        return;
      }
    }
  }
}

/* A sort key from @p start, which has one value from there. */
static int sort_key(R * r, const Ctx * start,
    const GDEFCORE_ViewDef_SortKey * key, VdKey * out, const char * what) {
  char full[GDEFCORE_VIEWDEF_MAX_PATH + 1];
  VdLeaf leaf;
  size_t hops = 0;
  size_t from = 0;
  size_t to = 0;
  if (!value_path(r, start, key->path, key->path_len, full, &leaf)) {
    return 0;
  }
  measure(r, start->node, &hops, &from);
  measure(r, leaf.node, &hops, &to);
  if (to != from) {
    refuse(r, "%s: `%s` has many values, and a sort key has one.", what, full);
  } else if (leaf.personal) {
    refuse(r, "%s: `%s` is personal and cannot be sorted by.", what, full);
  } else if (leaf.governed) {
    refuse(r, "%s: `%s` is governed and cannot be sorted by.", what, full);
  }
  if (r->rc != GDEFCORE_OK) {
    return 0;
  }
  out->path = vd_dup(r, full, strlen(full));
  out->leaf = leaf;
  out->descending = key->descending != 0;
  return 1;
}

static uint32_t resolve_lists(R * r, const GDEFCORE_ViewDef * def) {
  GDEFCORE_ViewDef_Resolved * o = r->out;
  uint32_t used = 0;
  size_t i;
  size_t k;
  o->lists = (VdList *)vd_alloc(r, (def->list_count + 1) * sizeof *o->lists);
  for (i = 0; r->rc == GDEFCORE_OK && i < def->list_count; i++) {
    const GDEFCORE_ViewDef_List * l = &def->lists[i];
    char full[GDEFCORE_VIEWDEF_MAX_PATH + 1];
    char what[GDEFCORE_VIEWDEF_MAX_PATH + 32];
    VdList * out = &o->lists[o->list_count];
    VdLeaf leaf;
    Ctx c;
    size_t node = SIZE_MAX;
    at_base(r, &c);
    (void)walk(r, &c, l->path, l->path_len, full, &leaf, &node);
    if (r->rc != GDEFCORE_OK) {
      break;
    }
    if (node == SIZE_MAX) {
      refuse(r, "List `%s`: it is not a list.", full);
      break;
    }
    if (!o->nodes[node].shown) {
      refuse(r, "List `%s`: no shown path goes through it.", full);
      break;
    }
    for (k = 0; k < o->list_count; k++) {
      if (o->lists[k].node == node) {
        refuse(r, "List `%s` is given settings twice.", full);
      }
    }
    if (!ARRAY_OK(r, l->sorts, l->sort_count, GDEFCORE_VIEWDEF_MAX_SORT_KEYS,
            "sort keys")) {
      break;
    }
    if (l->cap > (uint64_t)INT64_MAX) {
      /* More digits than a stored number is read back with. */
      refuse(r, "List `%s`: its cap is too large.", full);
      break;
    }
    out->node = node;
    out->path = vd_dup(r, full, strlen(full));
    out->cap = l->cap;
    out->optional = l->optional != 0;
    (void)snprintf(what, sizeof what, "List `%s`", full);
    /* The list's item. A named path may go on past the list's node to a
     * record, which is then what its keys and trim are relative to. */
    if (c.is_value || c.node == node) {
      const char * spelled = c.spelled;
      const char * value_spelled = c.value_spelled;
      int is_value = c.is_value;
      at_node(r, node, &c);
      c.spelled = spelled;
      if (is_value) {
        c.value_spelled = value_spelled;
      }
    }
    r->using_ += 1;
    for (k = 0; r->rc == GDEFCORE_OK && k < l->sort_count; k++) {
      if (sort_key(r, &c, &l->sorts[k], &out->keys[out->key_count], what)) {
        out->key_count += 1;
      }
    }
    r->using_ -= 1;
    if (r->rc == GDEFCORE_OK && (l->trim_len > 0 || l->trim != NULL)) {
      const VdNode * n = &o->nodes[c.node];
      out->trim = condition(r, c.node,
          n->type_count > 0 ? n->types[0] : o->base, l->trim, l->trim_len,
          what);
      if (out->trim != NULL) {
        used |= out->trim->args;
        if (out->optional && cond_principal(r, out->trim)) {
          refuse(r, "%s: a condition that reads the principal is required.",
              what);
        }
      }
    }
    o->list_count += 1;
  }
  return used;
}

static void resolve_sorts(R * r, const GDEFCORE_ViewDef * def) {
  GDEFCORE_ViewDef_Resolved * o = r->out;
  size_t i;
  size_t k;
  Ctx base;
  at_base(r, &base);
  o->sorts = (VdSort *)vd_alloc(r, (def->sort_count + 1) * sizeof *o->sorts);
  for (i = 0; r->rc == GDEFCORE_OK && i < def->sort_count; i++) {
    const GDEFCORE_ViewDef_Sort * s = &def->sorts[i];
    VdSort * out = &o->sorts[o->sort_count];
    char what[kNameMax + 16];
    int chosen;
    if (!name_ok(s->name, s->name_len) || !label_ok(s->label, s->label_len)) {
      refuse(r, "Sort %zu: its name or label is not one.", i + 1);
      return;
    }
    out->name = vd_dup(r, s->name, s->name_len);
    out->label = vd_dup(r, s->label, s->label_len);
    for (k = 0; k < o->sort_count; k++) {
      if (strcmp(o->sorts[k].name, out->name) == 0) {
        refuse(r, "Sort `%s` is offered twice.", out->name);
        return;
      }
    }
    if (s->key_count == 0) {
      refuse(r, "Sort `%s` has no key.", out->name);
      return;
    }
    if (!ARRAY_OK(r, s->keys, s->key_count, GDEFCORE_VIEWDEF_MAX_SORT_KEYS,
            "sort keys")) {
      return;
    }
    (void)snprintf(what, sizeof what, "Sort `%s`", out->name);
    /* Only the offered sort the run chose is checked against the reader. */
    chosen = r->source != NULL &&
             (r->source->sort_len == 0
                     ? i == 0
                     : bytes_are(r->source->sort, r->source->sort_len,
                           out->name));
    r->using_ += chosen;
    for (k = 0; r->rc == GDEFCORE_OK && k < s->key_count; k++) {
      if (sort_key(r, &base, &s->keys[k], &out->keys[out->key_count], what)) {
        out->key_count += 1;
      }
    }
    r->using_ -= chosen;
    o->sort_count += 1;
  }
}

/* The condition of @p filter, over @p type, its `$name`s the parameters,
 * each of which it uses. */
static VdCond * filter_condition(R * r, const GDEFCORE_Module_Filter * filter,
    const char * type, const char * what) {
  VdCond * cond;
  size_t i;
  r->filter = filter;
  r->params_used = 0;
  cond = condition(r, 0, type, filter->condition, filter->condition_len,
      what);
  r->filter = NULL;
  for (i = 0; r->rc == GDEFCORE_OK && i < filter->nparams; i++) {
    if ((r->params_used & ((uint32_t)1 << i)) == 0) {
      refuse(r, "%s: the parameter `%.*s` is used by nothing.", what,
          (int)filter->params[i].name_len, filter->params[i].name);
    }
  }
  return r->rc == GDEFCORE_OK ? cond : NULL;
}

/* A filter that names a module's filter. */
static void named_filter(R * r, const GDEFCORE_ViewDef_Filter * f,
    VdFilter * out, const char * number) {
  GDEFCORE_Host * host = gdefcore_catalog_host(r->catalog);
  const GDEFCORE_Module_Filter ** items = NULL;
  const GDEFCORE_Module_Filter * found = NULL;
  const uint8_t * tenant;
  size_t tenant_len = 0;
  size_t count = 0;
  size_t i;
  size_t k;
  uint32_t bound = 0;
  char what[3 * kNameMax];
  const char * name = vd_dup(r, f->name, f->name_len);
  if (r->rc != GDEFCORE_OK) {
    return;
  }
  if (host != NULL) {
    tenant = gdefcore_catalog_tenant(r->catalog, &tenant_len);
    fail(r, gdefcore_module_filters(host, tenant, tenant_len,
        r->source != NULL ? r->source->changeset : NULL, &items, &count));
  }
  for (i = 0; i < count; i++) {
    if (gdefcore_ent_span_eq(items[i]->name, items[i]->name_len, f->name,
            f->name_len)) {
      found = items[i];
    }
  }
  if (host != NULL) {
    gdefcore_module_declared_free(host, items);
  }
  if (r->rc != GDEFCORE_OK) {
    return;
  }
  (void)snprintf(what, sizeof what, "%s (`%.128s`)", number, name);
  if (found == NULL) {
    refuse(r, "%s: there is no filter `%.128s`.", number, name);
    return;
  }
  if (!gdefcore_ent_span_eq(found->type, found->type_len, r->out->base,
          strlen(r->out->base))) {
    refuse(r, "%s: it filters `%.*s`, not `%s`.", what, (int)found->type_len,
        found->type, r->out->base);
    return;
  }
  out->name = name;
  out->bindings = (VdBinding *)vd_alloc(r,
      (found->nparams + 1) * sizeof *out->bindings);
  for (i = 0; r->rc == GDEFCORE_OK && i < f->binding_count; i++) {
    const GDEFCORE_ViewDef_Binding * b = &f->bindings[i];
    const GDEFCORE_Module_Filter_Param * q = NULL;
    VdBinding * to;
    for (k = 0; k < found->nparams; k++) {
      if (b->param != NULL && gdefcore_ent_span_eq(found->params[k].name,
              found->params[k].name_len, b->param, b->param_len)) {
        q = &found->params[k];
        break;
      }
    }
    if (q == NULL) {
      refuse(r, "%s: it takes no parameter `%.*s`.", what,
          (int)(b->param_len > kNameMax ? kNameMax : b->param_len),
          b->param != NULL ? b->param : "");
      return;
    }
    if ((bound & ((uint32_t)1 << k)) != 0) {
      refuse(r, "%s: the parameter `%.*s` is bound twice.", what,
          (int)q->name_len, q->name);
      return;
    }
    bound |= (uint32_t)1 << k;
    to = &out->bindings[k];
    to->param = vd_dup(r, q->name, q->name_len);
    to->type = q->type;
    to->scale = q->scale;
    to->arg = -1;
    to->constant = "";
    if ((b->arg != NULL) == (b->constant != NULL)) {
      refuse(r, "%s: `%s` is bound to an argument or a constant, one of them.",
          what, to->param);
    } else if (b->arg != NULL) {
      to->arg = arg_index(r, b->arg, b->arg_len);
      if (to->arg < 0) {
        refuse(r, "%s: `%s` is bound to an argument that is not declared.",
            what, to->param);
      } else if (!arg_typed(r, to->arg, q->type, q->scale)) {
        refuse(r, "%s: `%s` and the argument bound to it are not one kind of "
                  "value.",
            what, to->param);
      } else {
        out->args |= (uint32_t)1 << to->arg;
      }
    } else if (b->constant_len > 0 &&
               memchr(b->constant, '\r', b->constant_len) != NULL) {
      refuse(r, "%s: the constant bound to `%s` holds a carriage return.",
          what, to->param);
    } else if (b->constant_len == 0 ||
               memchr(b->constant, '\0', b->constant_len) != NULL ||
               !reads_as(q->type, q->scale, b->constant, b->constant_len)) {
      refuse(r, "%s: the constant bound to `%s` is not a value of its kind.",
          what, to->param);
    } else {
      to->constant = vd_dup(r, b->constant, b->constant_len);
    }
  }
  for (k = 0; r->rc == GDEFCORE_OK && k < found->nparams; k++) {
    if ((bound & ((uint32_t)1 << k)) == 0) {
      refuse(r, "%s: the parameter `%.*s` is not bound.", what,
          (int)found->params[k].name_len, found->params[k].name);
    }
  }
  out->binding_count = found->nparams;
  if (r->rc == GDEFCORE_OK) {
    out->cond = filter_condition(r, found, r->out->base, what);
  }
}

static uint32_t resolve_filters(R * r, const GDEFCORE_ViewDef * def) {
  GDEFCORE_ViewDef_Resolved * o = r->out;
  uint32_t used = 0;
  size_t i;
  o->filters = (VdFilter *)vd_alloc(r,
      (def->filter_count + 1) * sizeof *o->filters);
  for (i = 0; r->rc == GDEFCORE_OK && i < def->filter_count; i++) {
    const GDEFCORE_ViewDef_Filter * f = &def->filters[i];
    VdFilter * out = &o->filters[o->filter_count];
    int is_condition = f->condition != NULL;
    int is_named = f->name != NULL;
    char what[32];
    (void)snprintf(what, sizeof what, "Filter %zu", i + 1);
    out->optional = f->optional != 0;
    if (is_condition == is_named ||
        (is_condition && f->binding_count != 0) ||
        (!is_condition && f->condition_len != 0) ||
        (!is_named && f->name_len != 0)) {
      refuse(r, "%s is a condition or a named filter, one of them.", what);
      return 0;
    }
    if (is_named) {
      if (!ARRAY_OK(r, f->bindings, f->binding_count,
              GDEFCORE_VIEWDEF_MAX_ARGS, "bindings")) {
        return 0;
      }
      named_filter(r, f, out, what);
    } else {
      out->cond = condition(r, 0, o->base, f->condition, f->condition_len,
          what);
      if (out->cond != NULL) {
        out->args = out->cond->args;
      }
    }
    if (r->rc != GDEFCORE_OK) {
      return 0;
    }
    if (out->optional &&
        (reads_principal(r, out->args) || cond_principal(r, out->cond))) {
      refuse(r, "%s: one that reads the principal is required.", what);
      return 0;
    }
    used |= out->args;
    o->filter_count += 1;
  }
  return used;
}

static void resolve_permission(R * r, const GDEFCORE_ViewDef * def) {
  int declared = 0;
  r->out->permission = vd_dup(r, def->permission, def->permission_len);
  if (def->permission_len == 0 || r->rc != GDEFCORE_OK) {
    return;
  }
  fail(r, gdefcore_access_action_declared(r->catalog,
      r->source != NULL ? r->source->changeset : NULL, def->permission,
      def->permission_len, &declared));
  if (!declared) {
    refuse(r, "No declared permission has the action `%.*s`.",
        (int)def->permission_len, def->permission);
  }
}

/* Each rule's path in full, and whether it is a record path: walked as a use
 * would be, and the nodes the walk made taken away again. */
static void resolve_rules(R * r, const GDEFCORE_ViewDef * def) {
  GDEFCORE_ViewDef_Resolved * o = r->out;
  VdRule * rules;
  size_t i;
  size_t k;
  if (def->rule_count == 0) {
    return;
  }
  rules = (VdRule *)vd_alloc(r, def->rule_count * sizeof *rules);
  for (i = 0; r->rc == GDEFCORE_OK && i < def->rule_count; i++) {
    const GDEFCORE_ViewDef_PathRule * in = &def->rules[i];
    VdRule * out = &rules[i];
    char full[GDEFCORE_VIEWDEF_MAX_PATH + 1];
    VdLeaf leaf;
    size_t last = SIZE_MAX;
    Ctx c;
    int value;
    if (in->size != sizeof *in) {
      refuse(r, "Path rule %zu: that is not one.", i + 1);
      return;
    }
    at_base(r, &c);
    r->spelling_rules = 1;
    value = walk(r, &c, in->path, in->path_len, full, &leaf, &last);
    r->spelling_rules = 0;
    o->node_count = 1;
    if (r->rc != GDEFCORE_OK) {
      if (r->rc == GDEFCORE_ERR_INVALID && r->why != NULL && r->why_cap > 0) {
        prefix_why(r, "A path rule");
      }
      return;
    }
    out->path = vd_dup(r, full, strlen(full));
    out->unchecked = in->unchecked != 0;
    out->unpublished = in->unpublished != 0;
    /* What ends at no value is a record, or a group of one. */
    out->record = value
                      ? leaf.fact == kFactCreator ||
                            (leaf.fact == kFactNone &&
                                leaf.type == GDEFSTOR_FIELD_REFERENCE &&
                                leaf.target_count > 0 && !leaf.personal)
                      : c.prefix[0] == '\0';
    if (!out->unchecked && !out->unpublished) {
      refuse(r, "Path rule `%s` says nothing.", out->path);
    } else if (out->unpublished && !out->record) {
      refuse(r,
          "Path rule `%s`: only records are unpublished, and the path ends at "
          "a value.",
          out->path);
    }
    for (k = 0; r->rc == GDEFCORE_OK && k < i; k++) {
      if (strcmp(rules[k].path, out->path) == 0) {
        refuse(r, "Path rule `%s` is given twice.", out->path);
      }
    }
  }
  if (r->rc == GDEFCORE_OK) {
    o->rules = rules;
    o->rule_count = def->rule_count;
  }
}

/* The template's name and the actions, by their form only. */
static void resolve_display(R * r, const GDEFCORE_ViewDef * def) {
  GDEFCORE_ViewDef_Resolved * o = r->out;
  size_t i;
  size_t k;
  if (def->template_name_len > 0 &&
      !label_ok(def->template_name, def->template_name_len)) {
    refuse(r, "The view's template is not a template's name.");
    return;
  }
  if (def->format != GDEFCORE_VIEWDEF_PAGE &&
      def->format != GDEFCORE_VIEWDEF_CSV &&
      def->format != GDEFCORE_VIEWDEF_JSON) {
    refuse(r, "The view's format is not one.");
    return;
  }
  o->format = def->format;
  o->template_name =
      def->template_name_len > 0
          ? vd_dup(r, def->template_name, def->template_name_len)
          : GDEFCORE_VIEWDEF_DEFAULT_TEMPLATE;
  for (i = 0; r->rc == GDEFCORE_OK && i < def->action_count; i++) {
    const GDEFCORE_ViewDef_Action * a = &def->actions[i];
    if (a->name_len == 0 || a->name_len > GDEFCORE_VIEWDEF_MAX_ACTION ||
        !label_ok(a->name, a->name_len)) {
      refuse(r, "Action %zu: that is not an action's name.", i + 1);
      return;
    }
    for (k = 0; k < i; k++) {
      if (bytes_are(a->name, a->name_len, o->actions[k])) {
        refuse(r, "Action `%s` is named twice.", o->actions[k]);
        return;
      }
    }
    o->actions[i] = vd_dup(r, a->name, a->name_len);
    o->action_count = i + 1;
  }
}

static void resolve_base(R * r, const GDEFCORE_ViewDef * def) {
  const VType * t;
  VdNode root;
  GDEFCORE_ViewDef_Resolved * o = r->out;
  if (def->base == NULL || def->base_len == 0 ||
      memchr(def->base, '\0', def->base_len) != NULL) {
    refuse(r, "The view has no base type.");
    return;
  }
  o->base = vd_dup(r, def->base, def->base_len);
  if (r->rc != GDEFCORE_OK) {
    return;
  }
  t = type_of(r, o->base);
  if (t == NULL) {
    return;
  }
  if (closed_type(o->base) || !t->exists) {
    defer_for(r, &o->base, 1);
    refuse(r, "There is no type `%s`.", o->base);
    return;
  }
  memset(&root, 0, sizeof root);
  root.kind = kNodeRoot;
  root.parent = SIZE_MAX;
  root.types[0] = o->base;
  root.type_count = 1;
  root.unchecked = o->unchecked;
  root.lift = SIZE_MAX;
  root.spelled = "";
  (void)node_for(r, &root);
}

static void resolve(R * r, const GDEFCORE_ViewDef * def) {
  uint32_t used = 0;
  if (def == NULL || def->size != sizeof *def) {
    refuse(r, "That is not a view definition.");
    return;
  }
  if (!ARRAY_OK(r, def->fields, def->field_count, GDEFCORE_VIEWDEF_MAX_FIELDS,
          "fields") ||
      !ARRAY_OK(r, def->lists, def->list_count, GDEFCORE_VIEWDEF_MAX_LISTS,
          "lists") ||
      !ARRAY_OK(r, def->filters, def->filter_count,
          GDEFCORE_VIEWDEF_MAX_FILTERS, "filters") ||
      !ARRAY_OK(r, def->sorts, def->sort_count, GDEFCORE_VIEWDEF_MAX_SORTS,
          "sorts") ||
      !ARRAY_OK(r, def->args, def->arg_count, GDEFCORE_VIEWDEF_MAX_ARGS,
          "arguments") ||
      !ARRAY_OK(r, def->rules, def->rule_count, GDEFCORE_VIEWDEF_MAX_RULES,
          "path rules") ||
      !ARRAY_OK(r, def->actions, def->action_count,
          GDEFCORE_VIEWDEF_MAX_ACTIONS, "actions")) {
    return;
  }
  if (!name_ok(def->name, def->name_len)) {
    refuse(r,
        "A view's name is 1 to 64 lowercase letters, digits, `-` and `_`.");
    return;
  }
  if (def->page_size < 1 || def->page_size > (uint64_t)INT64_MAX) {
    refuse(r, "A page holds at least one row.");
    return;
  }
  if (def->permission_len > kPermissionMax ||
      (def->permission == NULL && def->permission_len > 0) ||
      (def->permission_len > 0 &&
          memchr(def->permission, '\0', def->permission_len) != NULL)) {
    refuse(r, "The view's permission is not an action.");
    return;
  }
  r->out->name = vd_dup(r, def->name, def->name_len);
  r->out->page_size = def->page_size;
  r->out->unchecked = def->unchecked != 0;
  resolve_display(r, def);
  if (r->rc == GDEFCORE_OK) {
    resolve_base(r, def);
  }
  if (r->rc == GDEFCORE_OK) {
    resolve_rules(r, def);
  }
  if (r->rc == GDEFCORE_OK) {
    resolve_args(r, def);
  }
  if (r->rc == GDEFCORE_OK) {
    resolve_fields(r, def);
  }
  if (r->rc == GDEFCORE_OK) {
    unique_headings(r);
  }
  if (r->rc == GDEFCORE_OK) {
    used |= resolve_lists(r, def);
  }
  if (r->rc == GDEFCORE_OK) {
    used |= resolve_filters(r, def);
  }
  if (r->rc == GDEFCORE_OK) {
    resolve_sorts(r, def);
  }
  if (r->rc == GDEFCORE_OK) {
    size_t i;
    for (i = 0; i < r->out->rule_count; i++) {
      if (!r->out->rules[i].used) {
        refuse(r, "Path rule `%s` names a path the view does not use.",
            r->out->rules[i].path);
      }
    }
  }
  if (r->rc == GDEFCORE_OK) {
    check_args(r, used);
  }
  if (r->rc == GDEFCORE_OK) {
    resolve_permission(r, def);
  }
}

void gdefcore_viewdef_resolved_destroy(GDEFCORE_ViewDef_Resolved * resolved) {
  const GDEFCORE_Allocator * alloc;
  size_t i;
  if (resolved == NULL) {
    return;
  }
  alloc = resolved->alloc;
  for (i = 0; i < resolved->parsed_count; i++) {
    gdefcore_condition_free(resolved->parsed[i]);
  }
  while (resolved->blocks != NULL) {
    VdBlock * next = resolved->blocks->next;
    gcu_allocator_free(alloc, resolved->blocks);
    resolved->blocks = next;
  }
  gcu_allocator_free(alloc, resolved->parsed);
  gcu_allocator_free(alloc, resolved->nodes);
  gcu_allocator_free(alloc, resolved);
}

GDEFCORE_Result gdefcore_viewdef_resolve_from(GDEFCORE_Catalog * catalog,
    const VdSource * source, const GDEFCORE_ViewDef * def,
    GDEFCORE_ViewDef_Resolved ** out, char * why, size_t why_cap) {
  R * r;
  GDEFCORE_Result rc;
  if (why != NULL && why_cap > 0) {
    why[0] = '\0';
  }
  if (catalog == NULL || out == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out = NULL;
  r = (R *)gcu_allocator_calloc(catalog->alloc, 1, sizeof *r);
  if (r == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  r->catalog = catalog;
  r->source = source;
  r->why = why;
  r->why_cap = why_cap;
  r->out = (GDEFCORE_ViewDef_Resolved *)gcu_allocator_calloc(catalog->alloc,
      1, sizeof *r->out);
  if (r->out == NULL) {
    gcu_allocator_free(catalog->alloc, r);
    return GDEFCORE_ERR_OOM;
  }
  r->out->alloc = catalog->alloc;
  resolve(r, def);
  rc = r->rc;
  if (rc == GDEFCORE_OK) {
    *out = r->out;
  } else {
    gdefcore_viewdef_resolved_destroy(r->out);
  }
  gcu_allocator_free(catalog->alloc, r);
  return rc;
}

/* ---- a module's declarations at its enable ------------------------------ */

static R * check_start(GDEFCORE_Catalog * catalog, const VdSource * source,
    const char * module, char * why, size_t why_cap) {
  R * r = (R *)gcu_allocator_calloc(catalog->alloc, 1, sizeof *r);
  if (r == NULL) {
    return NULL;
  }
  r->out = (GDEFCORE_ViewDef_Resolved *)gcu_allocator_calloc(catalog->alloc,
      1, sizeof *r->out);
  if (r->out == NULL) {
    gcu_allocator_free(catalog->alloc, r);
    return NULL;
  }
  r->out->alloc = catalog->alloc;
  r->catalog = catalog;
  r->source = source;
  r->why = why;
  r->why_cap = why_cap;
  r->own_module = module;
  return r;
}

static GDEFCORE_Result check_end(R * r) {
  GDEFCORE_Catalog * catalog = r->catalog;
  GDEFCORE_Result rc = r->rc;
  if (rc == GDEFCORE_ERR_INVALID && r->deferred) {
    rc = GDEFCORE_OK;
  }
  gdefcore_viewdef_resolved_destroy(r->out);
  gcu_allocator_free(catalog->alloc, r);
  return rc;
}

GDEFCORE_Result gdefcore_viewdef_check_path(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection, const GDEFCORE_Module_Path * path,
    const char * module, char * why, size_t why_cap) {
  VdSource source;
  GDEFCORE_ViewDef def;
  R * r;
  memset(&source, 0, sizeof source);
  source.changeset = projection;
  r = check_start(catalog, &source, module, why, why_cap);
  if (r == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  memset(&def, 0, sizeof def);
  def.base = path->type;
  def.base_len = path->type_len;
  resolve_base(r, &def);
  if (r->rc == GDEFCORE_OK) {
    const GDEFCORE_Module_Path * p = copy_path(r, path);
    Ctx c;
    size_t last = SIZE_MAX;
    at_base(r, &c);
    if (p != NULL) {
      walk_hops(r, &c, p, p->name, &last);
    }
  }
  return check_end(r);
}

GDEFCORE_Result gdefcore_viewdef_check_filter(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection,
    const GDEFCORE_Module_Filter * filter, const char * module, char * why,
    size_t why_cap) {
  VdSource source;
  GDEFCORE_ViewDef def;
  R * r;
  memset(&source, 0, sizeof source);
  source.changeset = projection;
  r = check_start(catalog, &source, module, why, why_cap);
  if (r == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  memset(&def, 0, sizeof def);
  def.base = filter->type;
  def.base_len = filter->type_len;
  resolve_base(r, &def);
  if (r->rc == GDEFCORE_OK) {
    char what[GDEFCORE_MODULE_DECL_NAME_MAX + 16];
    (void)snprintf(what, sizeof what, "Filter `%.*s`", (int)filter->name_len,
        filter->name);
    (void)filter_condition(r, filter, r->out->base, what);
  }
  return check_end(r);
}

/* ---- values for the arguments ------------------------------------------- */

GDEFCORE_Result gdefcore_viewdef_bind(
    const GDEFCORE_ViewDef_Resolved * resolved, const VdValue * values,
    size_t count, const char * principal, size_t principal_len,
    VdBound * out) {
  size_t i;
  size_t k;
  uint32_t missing = 0;
  if (resolved == NULL || out == NULL || (values == NULL && count > 0)) {
    return GDEFCORE_ERR_INVALID;
  }
  memset(out, 0, sizeof *out);
  for (i = 0; i < resolved->arg_count; i++) {
    const VdArg * a = &resolved->args[i];
    const char * value = NULL;
    size_t len = 0;
    if (a->source == GDEFCORE_VIEW_SOURCE_PRINCIPAL) {
      value = principal;
      len = principal != NULL ? principal_len : 0;
    } else {
      if (a->source != GDEFCORE_VIEW_SOURCE_FIXED) {
        for (k = 0; k < count; k++) {
          if (bytes_are(values[k].name, values[k].name_len, a->name)) {
            value = values[k].value;
            len = values[k].value_len;
          }
        }
      }
      /* An empty text is no value: the default stands in for it. */
      if (len == 0) {
        value = a->value;
        len = strlen(a->value);
      }
      if (len > 0 && !reads_as(a->type, a->scale, value, len)) {
        out->bad |= (uint32_t)1 << i;
        len = 0;
      }
    }
    if (len == 0) {
      missing |= (uint32_t)1 << i;
    } else {
      out->value[i] = value;
      out->len[i] = len;
    }
  }
  for (i = 0; i < resolved->filter_count; i++) {
    const VdFilter * f = &resolved->filters[i];
    if ((f->args & missing) != 0) {
      out->filter[i] = f->optional ? kEntrySkip : kEntryEmpty;
      out->no_rows |= !f->optional;
    }
  }
  for (i = 0; i < resolved->list_count; i++) {
    const VdList * l = &resolved->lists[i];
    if (l->trim != NULL && (l->trim->args & missing) != 0) {
      out->list[i] = l->optional ? kEntrySkip : kEntryEmpty;
    }
  }
  if (out->bad != 0) {
    out->no_rows = 1;
    return GDEFCORE_ERR_INVALID;
  }
  return GDEFCORE_OK;
}
