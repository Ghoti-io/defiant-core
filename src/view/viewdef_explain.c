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
 * @file viewdef_explain.c
 *
 * The calls of viewdef.h that need no storage of their own, and the explain
 * text: a line for everything a definition resolves to.
 */

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/access.h>

#include "../access/access_view.h"
#include "../entity/entity_internal.h"
#include "viewdef_internal.h"

#include <ghoti.io/cutil/allocator.h>

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static const char kPublishedText[] = "(= state \"published\")";

void gdefcore_viewdef_init(GDEFCORE_ViewDef * def) {
  static const GDEFCORE_ViewDef_Filter published = {
      sizeof(GDEFCORE_ViewDef_Filter), 0, kPublishedText,
      sizeof kPublishedText - 1, NULL, 0, NULL, 0};
  if (def == NULL) {
    return;
  }
  memset(def, 0, sizeof *def);
  def->size = sizeof *def;
  def->filters = &published;
  def->filter_count = 1;
  def->page_size = 50;
}

/* ---- the text ----------------------------------------------------------- */

typedef struct Text {
  const GDEFCORE_Allocator * alloc;
  char * p;
  size_t n;
  size_t cap;
  int oom;
} Text;

static void add(Text * t, const char * s, size_t n) {
  if (t->oom) {
    return;
  }
  if (t->n + n + 1 > t->cap) {
    size_t cap = t->cap == 0 ? 256 : t->cap;
    char * next;
    while (cap < t->n + n + 1) {
      cap *= 2;
    }
    next = (char *)gcu_allocator_realloc(t->alloc, t->p, cap);
    if (next == NULL) {
      t->oom = 1;
      return;
    }
    t->p = next;
    t->cap = cap;
  }
  if (n > 0) {
    memcpy(t->p + t->n, s, n);
  }
  t->n += n;
  t->p[t->n] = '\0';
}

static void str(Text * t, const char * s) {
  add(t, s, strlen(s));
}

static void num(Text * t, uint64_t v) {
  char buf[24];
  (void)snprintf(buf, sizeof buf, "%" PRIu64, v);
  str(t, buf);
}

static void quoted(Text * t, const char * s) {
  str(t, " \"");
  for (; s != NULL && *s != '\0'; s++) {
    unsigned char ch = (unsigned char)*s;
    if (ch == '"' || ch == '\\') {
      add(t, "\\", 1);
      add(t, s, 1);
    } else if (ch < 0x20) {
      char buf[8];
      (void)snprintf(buf, sizeof buf, "\\x%02x", ch);
      str(t, buf);
    } else {
      add(t, s, 1);
    }
  }
  str(t, "\"");
}

static const char * type_name(int type) {
  static const char * const names[] = {"untyped", "text", "integer",
      "decimal", "float", "boolean", "date", "datetime", "reference",
      "group"};
  return type > 0 && type <= GDEFSTOR_FIELD_GROUP ? names[type] : names[0];
}

static void types(Text * t, const char * const * set, size_t n) {
  size_t i;
  str(t, " (");
  for (i = 0; i < n; i++) {
    str(t, i > 0 ? " " : "");
    str(t, set[i]);
  }
  str(t, ")");
}

static void kind_of(Text * t, int type, int scale) {
  str(t, " ");
  str(t, type_name(type));
  if (scale != 0) {
    str(t, "/");
    num(t, (uint64_t)scale);
  }
}

static void leaf(Text * t, const VdLeaf * l) {
  static const char * const facts[] = {
      "", "@id", "@creator", "@created", "@published", "@value"};
  str(t, " -> ");
  num(t, l->node);
  str(t, ".");
  str(t, l->fact != kFactNone ? facts[l->fact]
                               : l->field[0] != '\0' ? l->field : "@value");
  kind_of(t, l->type, l->scale);
  str(t, l->personal ? " personal" : "");
  str(t, l->governed ? " governed" : "");
  str(t, l->translatable ? " translatable" : "");
  str(t, l->unchecked ? " unchecked" : "");
  str(t, l->unpublished ? " unpublished" : "");
  if (l->lift != SIZE_MAX) {
    str(t, " lifted ");
    num(t, l->lift);
  }
}

static void condition_lines(Text * t, const VdCond * c) {
  size_t i;
  str(t, c->text);
  str(t, "\n");
  for (i = 0; i < c->use_count; i++) {
    size_t k;
    /* Each path once, however often the condition reads it. */
    for (k = 0; k < i; k++) {
      if (strcmp(c->uses[k].full, c->uses[i].full) == 0) {
        break;
      }
    }
    if (k < i) {
      continue;
    }
    str(t, "   ");
    quoted(t, c->uses[i].full);
    leaf(t, &c->uses[i].leaf);
    str(t, "\n");
  }
}

static void key_line(Text * t, const VdKey * k) {
  str(t, "  key");
  quoted(t, k->path);
  str(t, k->descending ? " desc" : " asc");
  leaf(t, &k->leaf);
  str(t, "\n");
}

static void node_line(Text * t, const GDEFCORE_ViewDef_Resolved * r,
    size_t i) {
  static const char * const kinds[] = {
      "root", "items", "ref", "reverse", "relation", "creator"};
  const VdNode * n = &r->nodes[i];
  size_t k;
  str(t, "node ");
  num(t, i);
  str(t, " ");
  str(t, kinds[n->kind]);
  if (n->kind != kNodeRoot) {
    str(t, " of ");
    num(t, n->parent);
  }
  if (n->type != NULL) {
    str(t, " ");
    str(t, n->type);
  }
  if (n->field != NULL) {
    quoted(t, n->field);
  }
  if (n->near != NULL) {
    str(t, " near ");
    str(t, n->near);
    str(t, " far ");
    str(t, n->far);
  }
  for (k = 0; k < n->where_count; k++) {
    str(t, " where ");
    str(t, n->where[k].column);
    quoted(t, n->where[k].value);
  }
  types(t, n->types, n->type_count);
  if (n->kind == kNodeItems && !n->group) {
    kind_of(t, n->value_type, n->value_scale);
  }
  str(t, n->list ? " list" : "");
  str(t, n->per_language ? " per-language" : "");
  str(t, n->group ? " group" : "");
  str(t, n->shown ? " shown" : "");
  str(t, n->unchecked ? " unchecked" : "");
  str(t, n->unpublished ? " unpublished" : "");
  if (n->lift != SIZE_MAX && n->kind != kNodeRoot) {
    str(t, " lifted ");
    num(t, n->lift);
  }
  if (n->cond_key != NULL && n->cond == NULL) {
    str(t, " under");
    quoted(t, n->cond_key);
  }
  str(t, "\n");
  if (n->cond != NULL) {
    str(t, "  on ");
    condition_lines(t, n->cond);
  }
}

static void write_view(Text * t, const GDEFCORE_ViewDef_Resolved * r) {
  static const char * const sources[] = {
      "", "url", "exposed", "principal", "fixed"};
  size_t i;
  size_t k;
  str(t, "viewdef");
  quoted(t, r->name);
  str(t, "\nbase ");
  str(t, r->base);
  str(t, "\npage ");
  num(t, r->page_size);
  str(t, "\npermission");
  quoted(t, r->permission);
  str(t, "\ntemplate");
  quoted(t, r->template_name);
  str(t, "\n");
  if (r->format != GDEFCORE_VIEWDEF_PAGE) {
    str(t, r->format == GDEFCORE_VIEWDEF_CSV ? "format csv\n"
                                            : "format json\n");
  }
  for (i = 0; i < r->action_count; i++) {
    str(t, "action");
    quoted(t, r->actions[i]);
    str(t, "\n");
  }
  if (r->unchecked) {
    str(t, "unchecked\n");
  }
  for (i = 0; i < r->rule_count; i++) {
    str(t, "rule");
    quoted(t, r->rules[i].path);
    str(t, r->rules[i].unchecked ? " unchecked" : "");
    str(t, r->rules[i].unpublished ? " unpublished" : "");
    str(t, "\n");
  }
  for (i = 0; i < r->arg_count; i++) {
    const VdArg * a = &r->args[i];
    str(t, "arg $");
    str(t, a->name);
    str(t, " ");
    str(t, sources[a->source]);
    kind_of(t, a->type, a->scale);
    str(t, " value");
    quoted(t, a->value);
    str(t, "\n");
  }
  for (i = 0; i < r->node_count; i++) {
    node_line(t, r, i);
  }
  for (i = 0; i < r->field_count; i++) {
    str(t, "field");
    quoted(t, r->fields[i].path);
    str(t, " label");
    quoted(t, r->fields[i].label);
    leaf(t, &r->fields[i].leaf);
    /* Only where there is one, so a view without reads as before. */
    if (r->fields[i].value_template[0] != '\0') {
      str(t, " template");
      quoted(t, r->fields[i].value_template);
      str(t, r->fields[i].value_each ? " each" : "");
    }
    str(t, "\n");
  }
  for (i = 0; i < r->list_count; i++) {
    const VdList * l = &r->lists[i];
    str(t, "list");
    quoted(t, l->path);
    str(t, " node ");
    num(t, l->node);
    str(t, " cap ");
    num(t, l->cap);
    str(t, l->optional ? " optional" : " required");
    str(t, "\n");
    for (k = 0; k < l->key_count; k++) {
      key_line(t, &l->keys[k]);
    }
    if (l->trim != NULL) {
      str(t, "  trim ");
      condition_lines(t, l->trim);
    }
  }
  for (i = 0; i < r->sort_count; i++) {
    const VdSort * s = &r->sorts[i];
    str(t, "sort");
    quoted(t, s->name);
    str(t, " label");
    quoted(t, s->label);
    str(t, "\n");
    for (k = 0; k < s->key_count; k++) {
      key_line(t, &s->keys[k]);
    }
  }
  for (i = 0; i < r->filter_count; i++) {
    const VdFilter * f = &r->filters[i];
    str(t, f->optional ? "filter optional" : "filter required");
    if (f->name != NULL) {
      str(t, " named ");
      str(t, f->name);
      str(t, "\n");
      for (k = 0; k < f->binding_count; k++) {
        const VdBinding * b = &f->bindings[k];
        str(t, "  bind ");
        str(t, b->param);
        kind_of(t, b->type, b->scale);
        if (b->arg >= 0) {
          str(t, " = $");
          str(t, r->args[b->arg].name);
        } else {
          str(t, " =");
          quoted(t, b->constant);
        }
        str(t, "\n");
      }
      str(t, "  ");
    } else {
      str(t, " ");
    }
    condition_lines(t, f->cond);
  }
}

GDEFCORE_Result gdefcore_viewdef_explain_of(
    const GDEFCORE_ViewDef_Resolved * resolved, char ** out_text,
    size_t * out_len) {
  Text t;
  if (resolved == NULL || out_text == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  memset(&t, 0, sizeof t);
  t.alloc = resolved->alloc;
  write_view(&t, resolved);
  if (t.oom) {
    gcu_allocator_free(t.alloc, t.p);
    return GDEFCORE_ERR_OOM;
  }
  *out_text = t.p;
  if (out_len != NULL) {
    *out_len = t.n;
  }
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_viewdef_validate(GDEFCORE_Catalog * catalog,
    const GDEFCORE_ViewDef * def, char * why, size_t why_cap) {
  GDEFCORE_ViewDef_Resolved * resolved = NULL;
  GDEFCORE_Result rc = gdefcore_viewdef_resolve_from(catalog, NULL, def,
      &resolved, why, why_cap);
  gdefcore_viewdef_resolved_destroy(resolved);
  return rc;
}

GDEFCORE_Result gdefcore_viewdef_explain(GDEFCORE_Catalog * catalog,
    const GDEFCORE_ViewDef * def, char ** out_text, size_t * out_len,
    char * why, size_t why_cap) {
  GDEFCORE_ViewDef_Resolved * resolved = NULL;
  GDEFCORE_Result rc;
  if (out_text == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_text = NULL;
  if (out_len != NULL) {
    *out_len = 0;
  }
  rc = gdefcore_viewdef_resolve_from(catalog, NULL, def, &resolved, why,
      why_cap);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_viewdef_explain_of(resolved, out_text, out_len);
  }
  gdefcore_viewdef_resolved_destroy(resolved);
  return rc;
}

int gdefcore_viewdef_may_run(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_ViewDef * def) {
  int declared = 0;
  if (catalog == NULL || def == NULL || def->size != sizeof *def) {
    return 0;
  }
  if (def->permission_len == 0) {
    return 1;
  }
  if (def->permission == NULL || request == NULL ||
      gdefcore_access_action_declared(catalog, NULL, def->permission,
          def->permission_len, &declared) != GDEFCORE_OK ||
      !declared) {
    return 0;
  }
  return gdefcore_access_permits(catalog, request, def->permission,
      def->permission_len);
}
