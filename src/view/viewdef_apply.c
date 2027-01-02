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
 * @file viewdef_apply.c
 *
 * What a write of a stored view, or of a grant, must pass beside resolving:
 * the permission to turn access checks off and the line that says what it
 * turned off, the step of a restore that takes checks off again, the check
 * that every view keeps the template it draws with, and the check that
 * nothing written is too large for a query on its own.
 */

#include <ghoti.io/defiant-core/access.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-core/viewdef.h>

#include "../access/access_view.h"
#include "../condition/condition_view.h"
#include "../entity/entity_internal.h"
#include "../language/language_internal.h"
#include "viewdef_query.h"

#include <ghoti.io/cutil/allocator.h>

#include <stdio.h>
#include <string.h>

static const char kViewType[] = GDEFCORE_VIEWDEF_TYPE;
static const char kPermissionType[] = "core.permission";

/* The actions a size check asks about, as many as a run may. */
static const char * const kActions[VD_MAX_ACTIONS] = {"a", "b", "c", "d", "e",
    "f", "g", "h"};

static GDEFCORE_Result say_no(GDEFCORE_Changeset * changeset,
    const char * before, const char * name, size_t name_len,
    const char * after) {
  char text[512];
  (void)snprintf(text, sizeof text, "%s`%.*s`: %s", before,
      (int)(name_len > 200 ? 200 : name_len), name, after);
  (void)gdefcore_changeset_set_refusal(changeset, text, strlen(text));
  return GDEFCORE_ERR_INVALID;
}

static int of_type(const char * type, size_t len, const char * name) {
  return type != NULL && gdefcore_ent_span_eq(type, len, name, strlen(name));
}

/* The stored view the @p index-th touched record of @p changeset will be:
 * *out is NULL when it is none, or its op leaves no definition. *out_id
 * receives its id. Unpublishing writes none: a view's draft goes into its
 * history only (a view is configuration), so what is current stays, and
 * taking one down is never refused for what its draft says. */
static GDEFCORE_Result written_view(const GDEFCORE_Changeset * changeset,
    size_t index, char out_id[GDEFCORE_PUBLIC_ID_LEN + 1],
    GDEFCORE_ViewDef ** out) {
  const char * id = NULL;
  const char * type = NULL;
  size_t id_len = 0;
  size_t type_len = 0;
  int op = 0;
  GDEFCORE_Tree * tree = NULL;
  GDEFCORE_Result rc;
  *out = NULL;
  if (gdefcore_changeset_touched_at(changeset, index, &id, &id_len, &type,
          &type_len, &op) != GDEFCORE_OK ||
      !of_type(type, type_len, kViewType) || op == GDEFCORE_TOUCH_CLEAR ||
      op == GDEFCORE_TOUCH_UNPUBLISH ||
      gdefcore_id_canonical(id, id_len, out_id) != GDEFCORE_OK) {
    return GDEFCORE_OK;
  }
  rc = gdefcore_ent_written_tree(changeset, index, &tree);
  if (rc == GDEFCORE_OK && tree != NULL) {
    rc = gdefcore_viewdef_of_tree(changeset->catalog, tree, out);
    if (rc == GDEFCORE_ERR_INVALID) {
      rc = GDEFCORE_OK; /* the vet refuses what is not one */
    }
  }
  gdefcore_tree_free(tree);
  return rc;
}

/* ---- checks off --------------------------------------------------------- */

int gdefcore_viewdef_checks_off(const GDEFCORE_ViewDef * def) {
  size_t i;
  int off = def->unchecked != 0;
  for (i = 0; def->rules != NULL && i < def->rule_count; i++) {
    off |= def->rules[i].unchecked != 0;
  }
  return off;
}

GDEFCORE_Result gdefcore_viewdef_may_uncheck(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * id, int * out_allowed) {
  static const char kAction[] = GDEFCORE_VIEW_UNCHECKED;
  GDEFCORE_EntLook look;
  GDEFCORE_Result rc = gdefcore_ent_lookup(catalog, id, &look);
  *out_allowed = 0;
  if (rc == GDEFCORE_OK && look.exists && look.revision > 0) {
    return gdefcore_access_can(catalog, request, kAction, sizeof kAction - 1,
        kViewType, sizeof kViewType - 1, id, out_allowed);
  }
  if (rc != GDEFCORE_OK && rc != GDEFCORE_ERR_INVALID) {
    return rc;
  }
  return gdefcore_access_can_new(catalog, request, kAction,
      sizeof kAction - 1, kViewType, sizeof kViewType - 1, out_allowed);
}

GDEFCORE_Result gdefcore_viewdef_authorize(GDEFCORE_Changeset * changeset,
    GDEFCORE_Request * request) {
  size_t touched = gdefcore_changeset_touched_count(changeset);
  size_t i;
  GDEFCORE_Result rc = GDEFCORE_OK;
  for (i = 0; rc == GDEFCORE_OK && i < touched; i++) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    GDEFCORE_ViewDef * def = NULL;
    int allowed = 1;
    rc = written_view(changeset, i, id, &def);
    if (rc == GDEFCORE_OK && def != NULL && gdefcore_viewdef_checks_off(def)) {
      rc = gdefcore_viewdef_may_uncheck(changeset->catalog, request, id,
          &allowed);
      if (rc == GDEFCORE_OK && !allowed) {
        rc = say_no(changeset, "View ", def->name, def->name_len,
            "access checks off take the permission " GDEFCORE_VIEW_UNCHECKED
            ".");
      }
    }
    gdefcore_viewdef_def_free(def);
  }
  return rc;
}

/* The definition in @p id: its draft, or (@p draft 0) what it is now. *out is
 * NULL when it is none. @p out_tree, when not NULL, is given the tree that was
 * read, whether or not it is a definition. */
static GDEFCORE_Result stored_view(GDEFCORE_Catalog * catalog,
    const char * id, int draft, GDEFCORE_Tree ** out_tree,
    GDEFCORE_ViewDef ** out) {
  GDEFCORE_Tree * tree = NULL;
  GDEFCORE_Result rc = gdefcore_entity_tree(catalog, NULL,
      draft ? GDEFCORE_VIEW_DRAFT : GDEFCORE_VIEW_CURRENT, id, strlen(id),
      "en", 2, &tree);
  *out = NULL;
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_viewdef_of_tree(catalog, tree, out);
  }
  if (rc == GDEFCORE_ERR_INVALID) {
    rc = GDEFCORE_OK;
  }
  if (out_tree != NULL) {
    *out_tree = tree;
  } else {
    gdefcore_tree_free(tree);
  }
  return rc;
}

GDEFCORE_Result gdefcore_viewdef_may_schedule(GDEFCORE_Catalog * catalog,
    const char * canon, const char * who) {
  GDEFCORE_EntLook look;
  GDEFCORE_ViewDef * def = NULL;
  GDEFCORE_Request * request = NULL;
  int allowed = 0;
  GDEFCORE_Result rc = gdefcore_ent_lookup(catalog, canon, &look);
  if (rc != GDEFCORE_OK || who[0] == '\0' ||
      !of_type(look.type, look.type_len, kViewType)) {
    return rc;
  }
  rc = stored_view(catalog, canon, look.has_draft, NULL, &def);
  if (rc == GDEFCORE_OK && def != NULL && gdefcore_viewdef_checks_off(def)) {
    rc = gdefcore_request_create(catalog->tenant, catalog->tenant_len, 0, 0,
        catalog->alloc, &request);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_request_set_principal(request, who, strlen(who));
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_viewdef_may_uncheck(catalog, request, canon, &allowed);
    }
    if (rc == GDEFCORE_OK && !allowed) {
      rc = GDEFCORE_ERR_INVALID;
    }
    gdefcore_request_destroy(request);
  }
  gdefcore_viewdef_def_free(def);
  return rc;
}

/* ---- the confirmation --------------------------------------------------- */

typedef struct Names {
  const GDEFCORE_Allocator * alloc;
  char * p;
  size_t n;
  size_t cap;
  int oom;
} Names;

static void names_put(Names * s, const char * text, size_t len) {
  if (s->n + len + 1 > s->cap) {
    size_t cap = (s->n + len + 1) * 2;
    char * grown = (char *)gcu_allocator_realloc(s->alloc, s->p, cap);
    if (grown == NULL) {
      s->oom = 1;
      return;
    }
    s->p = grown;
    s->cap = cap;
  }
  memcpy(s->p + s->n, text, len);
  s->n += len;
  s->p[s->n] = '\0';
}

static void names_text(Names * s, const char * text) {
  names_put(s, text, strlen(text));
}

/* Add `list.path` in backticks unless it is there. */
static void names_add(Names * s, const char * list, const char * path) {
  char one[2 * GDEFCORE_VIEWDEF_MAX_PATH + 4];
  int n = snprintf(one, sizeof one, "`%s%s%s`", list, list[0] != '\0' ? "." : "",
      path);
  if (n <= 0 || (size_t)n >= sizeof one ||
      (s->p != NULL && strstr(s->p, one) != NULL)) {
    return;
  }
  if (s->n > 0) {
    names_text(s, ", ");
  }
  names_put(s, one, (size_t)n);
}

/* Note leaf @p l, read with checks off, under personal or governed. */
static void note(const VdLeaf * l, const char * list, const char * path,
    Names * personal, Names * governed) {
  if (!l->unchecked && l->lift == SIZE_MAX) {
    return;
  }
  if (l->personal) {
    names_add(personal, list, path);
  }
  if (l->governed) {
    names_add(governed, list, path);
  }
}

static void note_cond(const VdCond * c, const char * list, Names * personal,
    Names * governed) {
  size_t i;
  for (i = 0; c != NULL && i < c->use_count; i++) {
    note(&c->uses[i].leaf, list, c->uses[i].full, personal, governed);
  }
}

/* What @p r reads with checks off that is personal or governed. */
static void unchecked_values(const GDEFCORE_ViewDef_Resolved * r,
    Names * personal, Names * governed) {
  size_t i;
  size_t k;
  for (i = 0; i < r->field_count; i++) {
    note(&r->fields[i].leaf, "", r->fields[i].path, personal, governed);
  }
  for (i = 0; i < r->list_count; i++) {
    for (k = 0; k < r->lists[i].key_count; k++) {
      note(&r->lists[i].keys[k].leaf, r->lists[i].path,
          r->lists[i].keys[k].path, personal, governed);
    }
    note_cond(r->lists[i].trim, r->lists[i].path, personal, governed);
  }
  for (i = 0; i < r->sort_count; i++) {
    for (k = 0; k < r->sorts[i].key_count; k++) {
      note(&r->sorts[i].keys[k].leaf, "", r->sorts[i].keys[k].path, personal,
          governed);
    }
  }
  for (i = 0; i < r->filter_count; i++) {
    note_cond(r->filters[i].cond, "", personal, governed);
  }
  for (i = 0; i < r->node_count; i++) {
    note_cond(r->nodes[i].cond, "", personal, governed);
  }
}

static GDEFCORE_Result confirm_enabled(const GDEFCORE_Changeset * changeset,
    void (*line)(void * ctx, const char * text, size_t len), void * ctx);

GDEFCORE_Result gdefcore_viewdef_confirm(const GDEFCORE_Changeset * changeset,
    void (*line)(void * ctx, const char * text, size_t len), void * ctx) {
  GDEFCORE_Catalog * catalog = changeset->catalog;
  size_t touched = gdefcore_changeset_touched_count(changeset);
  size_t i;
  size_t k;
  GDEFCORE_Result rc = GDEFCORE_OK;
  for (i = 0; rc == GDEFCORE_OK && i < touched; i++) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    GDEFCORE_ViewDef * def = NULL;
    GDEFCORE_ViewDef_Resolved * resolved = NULL;
    VdSource source = {changeset, 1, NULL, NULL, NULL, 0, 0};
    Names text = {catalog->alloc, NULL, 0, 0, 0};
    Names part = {catalog->alloc, NULL, 0, 0, 0};
    Names personal = {catalog->alloc, NULL, 0, 0, 0};
    Names governed = {catalog->alloc, NULL, 0, 0, 0};
    rc = written_view(changeset, i, id, &def);
    if (rc == GDEFCORE_OK && def != NULL && gdefcore_viewdef_checks_off(def)) {
      names_text(&text, "View `");
      names_put(&text, def->name, def->name_len);
      names_text(&text, "`: access checks are off for ");
      if (def->unchecked) {
        names_text(&text, "the whole view");
      } else {
        for (k = 0; k < def->rule_count; k++) {
          if (def->rules[k].unchecked) {
            names_add(&part, "", def->rules[k].path);
          }
        }
        names_text(&text, part.p != NULL ? part.p : "");
      }
      names_text(&text, ".");
      /* One that does not resolve is refused by the vet. */
      rc = gdefcore_viewdef_resolve_from(catalog, &source, def, &resolved,
          NULL, 0);
      if (rc == GDEFCORE_OK) {
        unchecked_values(resolved, &personal, &governed);
        if (personal.n > 0) {
          names_text(&text, " Personal values it reads: ");
          names_text(&text, personal.p);
          names_text(&text, ".");
        }
        if (governed.n > 0) {
          names_text(&text,
              " Governed fields it reads without asking their callback: ");
          names_text(&text, governed.p);
          names_text(&text, ".");
        }
      } else if (rc == GDEFCORE_ERR_INVALID) {
        rc = GDEFCORE_OK;
      }
      if (text.oom || part.oom || personal.oom || governed.oom) {
        rc = GDEFCORE_ERR_OOM;
      }
      if (rc == GDEFCORE_OK) {
        line(ctx, text.p, text.n);
      }
    }
    gcu_allocator_free(catalog->alloc, text.p);
    gcu_allocator_free(catalog->alloc, part.p);
    gcu_allocator_free(catalog->alloc, personal.p);
    gcu_allocator_free(catalog->alloc, governed.p);
    gdefcore_viewdef_resolved_destroy(resolved);
    gdefcore_viewdef_def_free(def);
  }
  if (rc == GDEFCORE_OK) {
    rc = confirm_enabled(changeset, line, ctx);
  }
  return rc;
}

/* ---- what a restore brings ---------------------------------------------- */

/* Take checks off out of @p tree, a stored definition. A path rule left
 * saying nothing is emptied whole, which is read as no rule. */
static GDEFCORE_Result check_again(GDEFCORE_Tree * tree) {
  size_t n = gdefcore_tree_child_count(tree, 0, "rules", 5);
  size_t i;
  GDEFCORE_Result rc = GDEFCORE_OK;
  const char * text = NULL;
  size_t len = 0;
  if (gdefcore_tree_get(tree, 0, "unchecked", 9, &text, &len) ==
          GDEFCORE_OK &&
      text != NULL) {
    rc = gdefcore_tree_set(tree, 0, "unchecked", 9, "0", 1);
  }
  for (i = 0; rc == GDEFCORE_OK && i < n; i++) {
    size_t at = 0;
    rc = gdefcore_tree_child(tree, 0, "rules", 5, i, &at);
    text = NULL;
    if (rc == GDEFCORE_OK &&
        gdefcore_tree_get(tree, at, "unchecked", 9, &text, &len) ==
            GDEFCORE_OK &&
        text != NULL) {
      rc = gdefcore_tree_set(tree, at, "unchecked", 9, "0", 1);
    }
    text = NULL;
    if (rc == GDEFCORE_OK &&
        (gdefcore_tree_get(tree, at, "unpublished", 11, &text, &len) !=
                GDEFCORE_OK ||
            text == NULL || (len == 1 && text[0] == '0'))) {
      rc = gdefcore_tree_set(tree, at, "path", 4, NULL, 0);
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_tree_set(tree, at, "unchecked", 9, NULL, 0);
      }
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_tree_set(tree, at, "unpublished", 11, NULL, 0);
      }
    }
  }
  return rc;
}

int gdefcore_viewdef_held(const GDEFCORE_Changeset * changeset) {
  return changeset->views_held;
}

static GDEFCORE_Result write_checked(GDEFCORE_Catalog * catalog,
    const char * id, int draft, const GDEFCORE_Tree * tree) {
  GDEFCORE_Changeset * cs = NULL;
  GDEFCORE_Result rc = gdefcore_changeset_prepare(catalog, NULL, 0, &cs);
  if (rc == GDEFCORE_OK) {
    cs->views_held = 1;
    rc = (draft ? gdefcore_tree_save_draft : gdefcore_tree_save)(cs, id,
        strlen(id), "en", 2, tree);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_changeset_apply(cs, kViewType, sizeof kViewType - 1);
  }
  gdefcore_changeset_destroy(cs);
  return rc;
}

GDEFCORE_Result gdefcore_viewdef_hold_unchecked(GDEFCORE_Catalog * catalog,
    GDEFCORE_Result (*held)(void * ctx, const char * name, size_t name_len),
    void * ctx) {
  char ** ids = NULL;
  size_t count = 0;
  size_t i;
  int kind = 0;
  GDEFCORE_Result rc = gdefcore_type_kind(catalog, kViewType,
      sizeof kViewType - 1, &kind);
  if (rc == GDEFCORE_ERR_INVALID) {
    return GDEFCORE_OK;
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_entity_ids(catalog, kViewType, sizeof kViewType - 1, &ids,
        &count);
  }
  for (i = 0; rc == GDEFCORE_OK && i < count; i++) {
    GDEFCORE_EntLook look;
    GDEFCORE_Tree * now = NULL;
    GDEFCORE_Tree * draft = NULL;
    GDEFCORE_ViewDef * now_def = NULL;
    GDEFCORE_ViewDef * draft_def = NULL;
    int now_off;
    int draft_off;
    rc = gdefcore_ent_lookup(catalog, ids[i], &look);
    if (rc == GDEFCORE_OK && look.exists && look.revision > 0) {
      rc = stored_view(catalog, ids[i], 0, &now, &now_def);
    }
    if (rc == GDEFCORE_OK && look.has_draft) {
      rc = stored_view(catalog, ids[i], 1, &draft, &draft_def);
    }
    now_off = now_def != NULL && gdefcore_viewdef_checks_off(now_def);
    draft_off = draft_def != NULL && gdefcore_viewdef_checks_off(draft_def);
    if (rc == GDEFCORE_OK && now_off) {
      rc = check_again(now);
      if (rc == GDEFCORE_OK) {
        /* This consumes the draft, which is written back below. */
        rc = write_checked(catalog, ids[i], 0, now);
      }
    }
    if (rc == GDEFCORE_OK && draft != NULL && (draft_off || now_off)) {
      rc = check_again(draft);
      if (rc == GDEFCORE_OK) {
        rc = write_checked(catalog, ids[i], 1, draft);
      }
    }
    if (rc == GDEFCORE_OK && (now_off || draft_off)) {
      const GDEFCORE_ViewDef * def = now_off ? now_def : draft_def;
      rc = held(ctx, def->name, def->name_len);
    }
    gdefcore_viewdef_def_free(now_def);
    gdefcore_viewdef_def_free(draft_def);
    gdefcore_tree_free(now);
    gdefcore_tree_free(draft);
  }
  gdefcore_ids_free(catalog, ids, count);
  return rc;
}

/* ---- the templates views draw with -------------------------------------- */

static const char kTemplateType[] = "core.template";
static const char kResultKind[] = VD_RESULT_KIND;
static const char kValueKind[] = VD_VALUE_KIND;

/* A template as a draw would find it: the fields render.c's template_load()
 * reads, of the published entity. */
typedef struct Drawing {
  char * name; /* NULL: a draw finds nothing here */
  size_t name_len;
  int draws;  /* it has a body, and the kind of a view's result */
  int writes; /* it has a body, and the kind of a column's value */
} Drawing;

typedef struct Stored {
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  Drawing now;
  Drawing left; /* as the changeset leaves it */
} Stored;

typedef struct Templates {
  Stored * items; /* in the order a draw looks: what is new comes last */
  size_t n;
} Templates;

static void templates_free(const GDEFCORE_Catalog * catalog, Templates * t) {
  size_t i;
  for (i = 0; i < t->n; i++) {
    gcu_allocator_free(catalog->alloc, t->items[i].now.name);
    gcu_allocator_free(catalog->alloc, t->items[i].left.name);
  }
  gcu_allocator_free(catalog->alloc, t->items);
  memset(t, 0, sizeof *t);
}

/* The template @p id published, through @p changeset when it is not NULL. */
static GDEFCORE_Result drawing_read(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * changeset, const char * id, Drawing * out) {
  GDEFCORE_Field_Values f[3];
  static const char * const names[3] = {"name", "body", "kind"};
  GDEFCORE_Result rc;
  size_t i;
  memset(out, 0, sizeof *out);
  memset(f, 0, sizeof f);
  for (i = 0; i < 3; i++) {
    f[i].size = sizeof f[i];
    f[i].field = names[i];
    f[i].field_len = 4;
  }
  rc = gdefcore_entity_values_many(catalog, changeset,
      GDEFCORE_VIEW_PUBLISHED, id, strlen(id), "en", 2, f, 3);
  if (rc == GDEFCORE_ERR_INVALID) {
    return GDEFCORE_OK; /* not there, or not published */
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (f[0].count > 0) {
    out->name = (char *)gcu_allocator_calloc(catalog->alloc, 1,
        f[0].lens[0] + 1);
    if (out->name == NULL) {
      rc = GDEFCORE_ERR_OOM;
    } else {
      memcpy(out->name, f[0].texts[0], f[0].lens[0]);
      out->name_len = f[0].lens[0];
      out->draws = f[1].count > 0 && f[2].count > 0 &&
                   gdefcore_ent_span_eq(f[2].texts[0], f[2].lens[0],
                       kResultKind, sizeof kResultKind - 1);
      out->writes = f[1].count > 0 && f[2].count > 0 &&
                    gdefcore_ent_span_eq(f[2].texts[0], f[2].lens[0],
                        kValueKind, sizeof kValueKind - 1);
    }
  }
  for (i = 0; i < 3; i++) {
    gdefcore_values_free(catalog, f[i].texts, f[i].lens, f[i].count);
  }
  return rc;
}

/* Whether a draft written by @p op leaves what runs as it is: one beside a
 * published record. *out is 0 for any other op. */
static GDEFCORE_Result beside(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Op * op, const char * id, int * out) {
  GDEFCORE_EntLook look;
  GDEFCORE_Result rc;
  *out = 0;
  if (op == NULL || op->kind != GDEFCORE_OP_DRAFT) {
    return GDEFCORE_OK;
  }
  rc = gdefcore_ent_lookup(catalog, id, &look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  *out = look.exists && look.published && !look.deleted;
  return GDEFCORE_OK;
}

/* The op of @p changeset on the entity @p id, or NULL. */
static const GDEFCORE_Op * op_on(const GDEFCORE_Changeset * changeset,
    const char * id) {
  size_t i;
  for (i = 0; i < changeset->nops; i++) {
    const GDEFCORE_Op * op = &changeset->ops[i];
    if (op->kind != GDEFCORE_OP_DEFINE && op->id.p != NULL &&
        gdefcore_ent_span_eq(op->id.p, op->id.n, id, strlen(id))) {
      return op;
    }
  }
  return NULL;
}

/* One template, now and as @p changeset leaves it. */
static GDEFCORE_Result template_add(const GDEFCORE_Changeset * changeset,
    Templates * t, const char * id) {
  GDEFCORE_Catalog * catalog = changeset->catalog;
  const GDEFCORE_Op * op = op_on(changeset, id);
  Stored * s = &t->items[t->n];
  GDEFCORE_Result rc;
  memcpy(s->id, id, GDEFCORE_PUBLIC_ID_LEN);
  rc = drawing_read(catalog, NULL, s->id, &s->now);
  t->n += 1;
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* Where the op leaves no published template, nothing is read: a clear, an
   * unpublish, and a revert of one that is not published. A draft changes
   * nothing a draw reads: it stands beside a published template, and leaves
   * any other unpublished. */
  if (op == NULL || op->kind == GDEFCORE_OP_DRAFT) {
    return drawing_read(catalog, NULL, s->id, &s->left);
  }
  if (op->kind == GDEFCORE_OP_SAVE || op->kind == GDEFCORE_OP_PUBLISH ||
      (op->kind == GDEFCORE_OP_REVERT && s->now.name != NULL)) {
    return drawing_read(catalog, changeset, s->id, &s->left);
  }
  return GDEFCORE_OK;
}

/* Every template, those the changeset makes included. */
static GDEFCORE_Result templates_read(const GDEFCORE_Changeset * changeset,
    Templates * t) {
  GDEFCORE_Catalog * catalog = changeset->catalog;
  char ** ids = NULL;
  size_t count = 0;
  size_t i;
  size_t k;
  GDEFCORE_Result rc = gdefcore_entity_ids(catalog, kTemplateType,
      sizeof kTemplateType - 1, &ids, &count);
  memset(t, 0, sizeof *t);
  if (rc == GDEFCORE_OK) {
    t->items = (Stored *)gcu_allocator_calloc(catalog->alloc,
        count + changeset->nops + 1, sizeof *t->items);
    if (t->items == NULL) {
      rc = GDEFCORE_ERR_OOM;
    }
  }
  for (i = 0; rc == GDEFCORE_OK && i < count; i++) {
    if (strlen(ids[i]) == GDEFCORE_PUBLIC_ID_LEN) {
      rc = template_add(changeset, t, ids[i]);
    }
  }
  for (i = 0; rc == GDEFCORE_OK && i < changeset->nops; i++) {
    const GDEFCORE_Op * op = &changeset->ops[i];
    if (op->kind == GDEFCORE_OP_DEFINE || op->id.p == NULL ||
        op->id.n != GDEFCORE_PUBLIC_ID_LEN ||
        !of_type(op->type_name.p, op->type_name.n, kTemplateType)) {
      continue;
    }
    for (k = 0; k < t->n; k++) {
      if (gdefcore_ent_span_eq(t->items[k].id, GDEFCORE_PUBLIC_ID_LEN,
              op->id.p, op->id.n)) {
        break;
      }
    }
    if (k == t->n) {
      rc = template_add(changeset, t, op->id.p);
    }
  }
  gdefcore_ids_free(catalog, ids, count);
  return rc;
}

/* The first template of the name, which is the one a draw takes: NULL when
 * there is none. */
static const Drawing * template_named(const Templates * t, int left,
    const char * name, size_t len) {
  size_t i;
  for (i = 0; i < t->n; i++) {
    const Drawing * d = left ? &t->items[i].left : &t->items[i].now;
    if (d->name != NULL &&
        gdefcore_ent_span_eq(d->name, d->name_len, name, len)) {
      return d;
    }
  }
  return NULL;
}

/* Whether @p d is there and of the kind a view's own template has to be of,
 * or, with @p value, a column's. */
static int of_kind(const Drawing * d, int value) {
  return d != NULL && (value ? d->writes : d->draws);
}

/* Report @p def when the changeset leaves it without the template @p name.
 * One that is not @p required, having none now, blocks nothing. */
static GDEFCORE_Result template_of(const Templates * t,
    const GDEFCORE_ViewDef * def, const char * name, size_t name_len,
    int value, int required, VdTemplateLost lost, void * ctx) {
  VdTemplateLoss loss;
  const Drawing * d;
  memset(&loss, 0, sizeof loss);
  loss.view = def->name;
  loss.view_len = def->name_len;
  loss.template_name = name;
  loss.template_name_len = name_len;
  loss.kind = value ? kValueKind : kResultKind;
  d = template_named(t, 1, name, name_len);
  if (of_kind(d, value)) {
    return GDEFCORE_OK;
  }
  loss.wrong_kind = d != NULL;
  if (!required && !of_kind(template_named(t, 0, name, name_len), value)) {
    return GDEFCORE_OK;
  }
  return lost(ctx, &loss);
}

/* Whether a column before @p i names the template that column @p i does. */
static int named_before(const GDEFCORE_ViewDef * def, size_t i) {
  const GDEFCORE_ViewDef_Field * f = &def->fields[i];
  size_t k;
  for (k = 0; k < i; k++) {
    const GDEFCORE_ViewDef_Field * e = &def->fields[k];
    if (e->value_template_len > 0 &&
        gdefcore_ent_span_eq(e->value_template, e->value_template_len,
            f->value_template, f->value_template_len)) {
      return 1;
    }
  }
  return 0;
}

/* Each template @p def names: the one it draws with, and its columns'. */
static GDEFCORE_Result templates_of(const Templates * t,
    const GDEFCORE_ViewDef * def, int required, VdTemplateLost lost,
    void * ctx) {
  const char * name = def->template_name;
  size_t len = def->template_name_len;
  GDEFCORE_Result rc;
  size_t i;
  if (name == NULL || len == 0) {
    name = GDEFCORE_VIEWDEF_DEFAULT_TEMPLATE;
    len = sizeof GDEFCORE_VIEWDEF_DEFAULT_TEMPLATE - 1;
  }
  rc = template_of(t, def, name, len, 0, required, lost, ctx);
  for (i = 0; rc == GDEFCORE_OK && i < def->field_count; i++) {
    const GDEFCORE_ViewDef_Field * f = &def->fields[i];
    if (f->value_template_len > 0 && !named_before(def, i)) {
      rc = template_of(t, def, f->value_template, f->value_template_len, 1,
          required, lost, ctx);
    }
  }
  return rc;
}

GDEFCORE_Result gdefcore_viewdef_templates_lost(
    const GDEFCORE_Changeset * changeset, VdTemplateLost lost, void * ctx) {
  GDEFCORE_Catalog * catalog = changeset->catalog;
  size_t touched = gdefcore_changeset_touched_count(changeset);
  Templates t = {NULL, 0};
  char ** ids = NULL;
  size_t nids = 0;
  size_t i;
  int templates = 0;
  int views = 0;
  int kind = 0;
  GDEFCORE_Result rc;
  /* A restore writes what was there. A module's enable, disable or update is
   * never refused for a stored view: it writes no template and no view, so
   * there is nothing here for it to take away. The templates and views a
   * changeset does write are the caller's, module operations beside them or
   * not. */
  if (changeset->views_held) {
    return GDEFCORE_OK;
  }
  for (i = 0; i < touched; i++) {
    const char * type = NULL;
    size_t type_len = 0;
    if (gdefcore_changeset_touched_at(changeset, i, NULL, NULL, &type,
            &type_len, NULL) == GDEFCORE_OK) {
      templates |= of_type(type, type_len, kTemplateType);
      views |= of_type(type, type_len, kViewType);
    }
  }
  if (!templates && !views) {
    return GDEFCORE_OK;
  }
  rc = templates_read(changeset, &t);
  /* The views written: what each will be must have its template. */
  for (i = 0; rc == GDEFCORE_OK && i < touched; i++) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    GDEFCORE_ViewDef * def = NULL;
    rc = written_view(changeset, i, id, &def);
    if (rc == GDEFCORE_OK && def != NULL) {
      int stands = 0;
      /* A draft beside a published view changes nothing that runs. */
      rc = beside(catalog, op_on(changeset, id), id, &stands);
      if (rc == GDEFCORE_OK && !stands) {
        rc = templates_of(&t, def, 1, lost, ctx);
      }
    }
    gdefcore_viewdef_def_free(def);
  }
  /* The views that stand: only a template written can take one away. */
  if (rc == GDEFCORE_OK && templates &&
      gdefcore_type_kind(catalog, kViewType, sizeof kViewType - 1, &kind) ==
          GDEFCORE_OK) {
    rc = gdefcore_entity_ids(catalog, kViewType, sizeof kViewType - 1, &ids,
        &nids);
  }
  for (i = 0; rc == GDEFCORE_OK && i < nids; i++) {
    GDEFCORE_ViewDef * def = NULL;
    const GDEFCORE_Op * op = op_on(changeset, ids[i]);
    int stands = 0;
    /* One removed is gone, and one written was judged above. An unpublished
     * view is stored still, and so is one with a draft beside it. */
    rc = beside(catalog, op, ids[i], &stands);
    if (rc != GDEFCORE_OK ||
        (op != NULL && op->kind != GDEFCORE_OP_UNPUBLISH && !stands)) {
      continue;
    }
    rc = stored_view(catalog, ids[i], 0, NULL, &def);
    if (rc == GDEFCORE_OK && def != NULL) {
      rc = templates_of(&t, def, 0, lost, ctx);
    }
    gdefcore_viewdef_def_free(def);
  }
  gdefcore_ids_free(catalog, ids, nids);
  templates_free(catalog, &t);
  return rc;
}

/* ---- too large alone ---------------------------------------------------- */

/* The longest a type's name may be (entity.c, machine_ok()). */
enum { kTypeNameMax = 128 };

/* One query the apply's write must take. */
typedef struct Size {
  struct Size * next;
  const char * before; /* of the refusal */
  const char * after;
  char name[201];
  VdQuery * query; /* a view's, or NULL for a grant's */
  GDEFCORE_ViewDef_Resolved * resolved;
  GDEFCORE_Plan * plan; /* a grant's */
  GDEFCORE_View_Access * access;
  GDEFSTOR_NestedTarget target;
  GDEFSTOR_NestedNode node;
  GDEFSTOR_NestedColumn column;
  GDEFSTOR_NestedQuery grant;
  char type[kTypeNameMax + 1];
} Size;

struct GDEFCORE_ViewSizes {
  const GDEFCORE_Allocator * alloc;
  Size * first;
  GDEFCORE_Chain chain; /* the longest the site has */
  char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
};

static const char kTooLarge[] = "it needs more than one query holds.";
static const char kBreaks[] =
    "it would need more than one query holds after this type change.";
static const char kGrantTooLarge[] = "its condition is too large to compile.";

static void size_drop(const GDEFCORE_Allocator * alloc, Size * s) {
  if (s != NULL) {
    gdefcore_viewdef_query_free(s->query);
    gdefcore_viewdef_resolved_destroy(s->resolved);
    gdefcore_view_access_free(s->access);
    gdefcore_plan_free(s->plan);
    gcu_allocator_free(alloc, s);
  }
}

void gdefcore_viewdef_size_free(GDEFCORE_ViewSizes * sizes) {
  Size * s;
  if (sizes == NULL) {
    return;
  }
  for (s = sizes->first; s != NULL;) {
    Size * next = s->next;
    size_drop(sizes->alloc, s);
    s = next;
  }
  gcu_allocator_free(sizes->alloc, sizes);
}

static Size * size_new(GDEFCORE_ViewSizes * sizes, const char * before,
    const char * name, size_t name_len, const char * after) {
  Size * s = (Size *)gcu_allocator_calloc(sizes->alloc, 1, sizeof *s);
  if (s != NULL) {
    s->before = before;
    s->after = after;
    memcpy(s->name, name, name_len < sizeof s->name - 1 ? name_len
                                                        : sizeof s->name - 1);
  }
  return s;
}

static GDEFCORE_Result longest_chain(GDEFCORE_Catalog * catalog,
    GDEFCORE_Chain * out) {
  char list[GDEFCORE_LANGUAGE_LIST_SIZE];
  size_t len = 0;
  size_t at = 0;
  GDEFCORE_Result rc = gdefcore_lang_declared(catalog, NULL, list, &len);
  memset(out, 0, sizeof *out);
  while (rc == GDEFCORE_OK && at < len) {
    GDEFCORE_Chain one;
    size_t n = 0;
    while (at + n < len && list[at + n] != ' ') {
      n += 1;
    }
    memset(&one, 0, sizeof one);
    if (n > 0 && n < sizeof one.asked) {
      memcpy(one.asked, list + at, n);
      one.asked_len = n;
      gdefcore_lang_chain_in(list, len, &one);
    }
    if (one.n > out->n) {
      size_t i;
      *out = one;
      /* The tags point into the struct they were built in. */
      for (i = 0; i < out->n; i++) {
        out->tags[i].tag = out->text[i];
      }
    }
    at += n + 1;
  }
  return rc;
}

/* The queries of @p def, one for each sort it offers, as the schema is
 * (@p changeset NULL) or will be. Each goes on @p into. */
static GDEFCORE_Result view_queries(GDEFCORE_Catalog * catalog,
    GDEFCORE_ViewSizes * sizes, const GDEFCORE_Changeset * changeset,
    const GDEFCORE_ViewDef * def, const char * before, const char * after,
    Size ** into) {
  VdSource source = {changeset, 1, NULL, NULL, NULL, 0, 0};
  size_t sorts = def->sort_count > 0 ? def->sort_count : 1;
  size_t i;
  GDEFCORE_Result rc = GDEFCORE_OK;
  for (i = 0; rc == GDEFCORE_OK && i < sorts; i++) {
    Size * s = size_new(sizes, before, def->name, def->name_len, after);
    VdRequest q;
    if (s == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    memset(&q, 0, sizeof q);
    q.principal = sizes->principal;
    q.principal_len = GDEFCORE_PUBLIC_ID_LEN;
    q.subjects = catalog->subjects;
    q.languages = sizes->chain.tags;
    q.language_count = sizes->chain.n;
    q.actions = kActions;
    q.action_count = VD_MAX_ACTIONS;
    q.measure = 1;
    q.full = 1;
    q.projection = changeset;
    if (def->sort_count > 0) {
      q.sort = def->sorts[i].name;
      q.sort_len = def->sorts[i].name_len;
    }
    rc = gdefcore_viewdef_resolve_from(catalog,
        changeset != NULL ? &source : NULL, def, &s->resolved, NULL, 0);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_viewdef_lower(catalog, s->resolved, &q, &s->query);
    }
    if (rc == GDEFCORE_OK) {
      s->next = *into;
      *into = s;
    } else {
      size_drop(sizes->alloc, s);
    }
  }
  return rc;
}

/* Whether the store takes every query of @p list as it is now. */
static GDEFCORE_Result fit_now(GDEFCORE_Catalog * catalog, const Size * list,
    int * out_fits) {
  GDEFSTOR_Write * write = NULL;
  GDEFSTOR_Result checked = gdefstor_write_begin(catalog->store,
      (const char *)catalog->tenant, catalog->tenant_len, NULL, &write);
  *out_fits = 0;
  if (checked != GDEFSTOR_OK) {
    return checked == GDEFSTOR_ERR_OOM ? GDEFCORE_ERR_OOM
                                       : GDEFCORE_ERR_IO;
  }
  for (; checked == GDEFSTOR_OK && list != NULL; list = list->next) {
    checked = gdefstor_write_nested_check(write, &list->query->query);
  }
  gdefstor_write_abort(write);
  *out_fits = checked == GDEFSTOR_OK;
  return GDEFCORE_OK;
}

static void size_join(Size ** first, Size * list) {
  while (list != NULL) {
    Size * next = list->next;
    list->next = *first;
    *first = list;
    list = next;
  }
}

static void size_list_free(const GDEFCORE_Allocator * alloc, Size * list) {
  while (list != NULL) {
    Size * next = list->next;
    size_drop(alloc, list);
    list = next;
  }
}

/* A view the changeset writes. */
static GDEFCORE_Result size_written(GDEFCORE_Changeset * changeset,
    GDEFCORE_ViewSizes * sizes, const GDEFCORE_ViewDef * def) {
  Size * list = NULL;
  GDEFCORE_Result rc = view_queries(changeset->catalog, sizes, changeset, def,
      "View ", kTooLarge, &list);
  if (rc == GDEFCORE_ERR_LIMIT) {
    rc = say_no(changeset, "View ", def->name, def->name_len, kTooLarge);
  } else if (rc == GDEFCORE_ERR_INVALID) {
    /* What does not resolve is the vet's to judge, and it lets one be
     * taken down. */
    size_list_free(sizes->alloc, list);
    return GDEFCORE_OK;
  }
  if (rc == GDEFCORE_OK) {
    size_join(&sizes->first, list);
  } else {
    size_list_free(sizes->alloc, list);
  }
  return rc;
}

/* A stored view under a type change: checked only when it fits now. */
static GDEFCORE_Result size_stored(GDEFCORE_Changeset * changeset,
    GDEFCORE_ViewSizes * sizes, const char * id) {
  GDEFCORE_Catalog * catalog = changeset->catalog;
  GDEFCORE_ViewDef * def = NULL;
  Size * now = NULL;
  Size * then = NULL;
  int fits = 0;
  GDEFCORE_Result rc = stored_view(catalog, id, 0, NULL, &def);
  if (rc != GDEFCORE_OK || def == NULL) {
    return rc;
  }
  rc = view_queries(catalog, sizes, NULL, def, "View ", kBreaks, &now);
  if (rc == GDEFCORE_OK) {
    rc = fit_now(catalog, now, &fits);
  } else if (rc == GDEFCORE_ERR_INVALID || rc == GDEFCORE_ERR_LIMIT) {
    rc = GDEFCORE_OK; /* broken or too large already: it blocks nothing */
  }
  if (rc == GDEFCORE_OK && fits) {
    rc = view_queries(catalog, sizes, changeset, def, "View ", kBreaks,
        &then);
    if (rc == GDEFCORE_ERR_LIMIT) {
      rc = say_no(changeset, "View ", def->name, def->name_len, kBreaks);
    }
  }
  if (rc == GDEFCORE_OK) {
    size_join(&sizes->first, then);
  } else {
    size_list_free(sizes->alloc, then);
  }
  size_list_free(sizes->alloc, now);
  gdefcore_viewdef_def_free(def);
  return rc;
}

/* Whether every query of the view @p def fits now, and not as @p changeset
 * leaves the site. */
static GDEFCORE_Result outgrown(const GDEFCORE_Changeset * changeset,
    GDEFCORE_ViewSizes * sizes, const GDEFCORE_ViewDef * def, int * out) {
  GDEFCORE_Catalog * catalog = changeset->catalog;
  Size * now = NULL;
  Size * then = NULL;
  int fits = 0;
  GDEFCORE_Result rc = view_queries(catalog, sizes, NULL, def, "View ",
      kTooLarge, &now);
  *out = 0;
  if (rc == GDEFCORE_OK) {
    rc = fit_now(catalog, now, &fits);
  }
  if (rc == GDEFCORE_OK && fits) {
    rc = view_queries(catalog, sizes, changeset, def, "View ", kTooLarge,
        &then);
    if (rc == GDEFCORE_OK) {
      rc = fit_now(catalog, then, &fits);
      *out = rc == GDEFCORE_OK && !fits;
    } else if (rc == GDEFCORE_ERR_LIMIT) {
      *out = 1;
    }
  }
  size_list_free(sizes->alloc, now);
  size_list_free(sizes->alloc, then);
  return rc == GDEFCORE_ERR_LIMIT || rc == GDEFCORE_ERR_INVALID ? GDEFCORE_OK
                                                                 : rc;
}

/* A line for each stored view that runs now and would be refused once the
 * modules the changeset enables are on. An enable is never refused for one,
 * so the person confirming it is told. */
static GDEFCORE_Result confirm_enabled(const GDEFCORE_Changeset * changeset,
    void (*line)(void * ctx, const char * text, size_t len), void * ctx) {
  GDEFCORE_Catalog * catalog = changeset->catalog;
  GDEFCORE_ViewSizes sizes;
  char ** ids = NULL;
  size_t nids = 0;
  size_t i;
  size_t k;
  int enables = 0;
  int kind = 0;
  GDEFCORE_Result rc;
  for (i = 0; i < changeset->nops; i++) {
    enables |= changeset->ops[i].kind == GDEFCORE_OP_ENABLE;
  }
  if (!enables || changeset->views_held ||
      gdefcore_type_kind(catalog, kViewType, sizeof kViewType - 1, &kind) !=
          GDEFCORE_OK) {
    return GDEFCORE_OK;
  }
  memset(&sizes, 0, sizeof sizes);
  sizes.alloc = catalog->alloc;
  rc = gdefcore_id_generate(sizes.principal);
  if (rc == GDEFCORE_OK) {
    rc = longest_chain(catalog, &sizes.chain);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_entity_ids(catalog, kViewType, sizeof kViewType - 1, &ids,
        &nids);
  }
  for (i = 0; rc == GDEFCORE_OK && i < nids; i++) {
    GDEFCORE_ViewDef * def = NULL;
    GDEFCORE_ViewDef_Resolved * resolved = NULL;
    VdSource source = {changeset, 1, NULL, NULL, NULL, 0, 1};
    char why[512] = "";
    char text[1024];
    int written = 0;
    int over = 0;
    for (k = 0; k < changeset->nops; k++) {
      written |= changeset->ops[k].id.p != NULL &&
                 gdefcore_ent_span_eq(changeset->ops[k].id.p,
                     changeset->ops[k].id.n, ids[i], strlen(ids[i]));
    }
    if (!written) {
      rc = stored_view(catalog, ids[i], 0, NULL, &def);
    }
    if (rc == GDEFCORE_OK && def != NULL) {
      /* One that does not resolve now is not this enable's doing. */
      rc = gdefcore_viewdef_resolve_from(catalog, NULL, def, &resolved, NULL,
          0);
      gdefcore_viewdef_resolved_destroy(resolved);
      resolved = NULL;
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_viewdef_resolve_from(catalog, &source, def, &resolved,
            why, sizeof why);
        gdefcore_viewdef_resolved_destroy(resolved);
        if (rc == GDEFCORE_OK) {
          rc = outgrown(changeset, &sizes, def, &over);
          if (over) {
            (void)snprintf(why, sizeof why, "%s", kTooLarge);
          }
        } else if (rc == GDEFCORE_ERR_INVALID) {
          over = 1;
          rc = GDEFCORE_OK;
        }
        if (rc == GDEFCORE_OK && over) {
          int n = snprintf(text, sizeof text,
              "View `%.*s`: with this enabled, a run of it is refused: %s",
              (int)(def->name_len > 200 ? 200 : def->name_len), def->name,
              why);
          line(ctx, text,
              n < 0 ? 0
              : (size_t)n < sizeof text ? (size_t)n
                                        : sizeof text - 1);
        }
      } else if (rc == GDEFCORE_ERR_INVALID) {
        rc = GDEFCORE_OK;
      }
    }
    gdefcore_viewdef_def_free(def);
  }
  gdefcore_ids_free(catalog, ids, nids);
  return rc;
}

/* A condition a grant of @p label on @p type would be read by. */
static GDEFCORE_Result size_grant(GDEFCORE_Changeset * changeset,
    GDEFCORE_ViewSizes * sizes, const char * label, size_t label_len,
    const char * type, size_t type_len, const char * text, size_t len) {
  GDEFCORE_Catalog * catalog = changeset->catalog;
  const GDEFSTOR_QueryNode * where = NULL;
  Size * s;
  GDEFCORE_Result rc;
  if ((len == 3 && (memcmp(text, "any", 3) == 0 ||
                       memcmp(text, "own", 3) == 0)) ||
      len == 0) {
    return GDEFCORE_OK;
  }
  s = size_new(sizes, "Permission ", label, label_len, kGrantTooLarge);
  if (s == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  if (type_len == 0 || type_len >= sizeof s->type) {
    /* No type has such a name: what refuses that is not this check. */
    size_drop(sizes->alloc, s);
    return GDEFCORE_OK;
  }
  memcpy(s->type, type, type_len);
  rc = gdefcore_plan_create(catalog, kPermissionType,
      sizeof kPermissionType - 1, sizes->principal, GDEFCORE_PUBLIC_ID_LEN, 0,
      &s->plan);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_view_access_create(catalog, NULL, changeset, s->plan,
        &s->access);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_view_access_condition(s->access, s->type, type_len, text,
        len, &where);
  }
  if (rc == GDEFCORE_ERR_INVALID) {
    /* A tenant with no permission type yet, or no condition: what refuses
     * that is not this check. */
    size_drop(sizes->alloc, s);
    return GDEFCORE_OK;
  }
  if (rc == GDEFCORE_ERR_LIMIT) {
    rc = say_no(changeset, "Permission ", label, label_len, kGrantTooLarge);
  }
  if (rc != GDEFCORE_OK) {
    size_drop(sizes->alloc, s);
    return rc;
  }
  s->target.size = sizeof s->target;
  s->target.type = s->type;
  s->target.type_len = type_len;
  s->target.where = where;
  s->node.size = sizeof s->node;
  s->node.kind = GDEFSTOR_NESTED_BASE;
  s->node.targets = &s->target;
  s->node.target_count = 1;
  s->column.size = sizeof s->column;
  s->column.operand.kind = GDEFSTOR_QUERY_ENTITY;
  s->grant.size = sizeof s->grant;
  s->grant.nodes = &s->node;
  s->grant.node_count = 1;
  s->grant.columns = &s->column;
  s->grant.column_count = 1;
  s->grant.languages = sizes->chain.tags;
  s->grant.language_count = sizes->chain.n;
  s->grant.limit = 1;
  s->next = sizes->first;
  sizes->first = s;
  return GDEFCORE_OK;
}

static GDEFCORE_Result size_permission(GDEFCORE_Changeset * changeset,
    GDEFCORE_ViewSizes * sizes, size_t index) {
  GDEFCORE_Tree * tree = NULL;
  const char * label = NULL;
  const char * type = NULL;
  const char * cond = NULL;
  size_t label_len = 0;
  size_t type_len = 0;
  size_t cond_len = 0;
  GDEFCORE_Result rc = gdefcore_ent_written_tree(changeset, index, &tree);
  if (rc == GDEFCORE_OK && tree != NULL &&
      gdefcore_tree_get(tree, 0, "label", 5, &label, &label_len) ==
          GDEFCORE_OK &&
      gdefcore_tree_get(tree, 0, "type", 4, &type, &type_len) ==
          GDEFCORE_OK &&
      gdefcore_tree_get(tree, 0, "condition", 9, &cond, &cond_len) ==
          GDEFCORE_OK &&
      label != NULL && type != NULL && cond != NULL) {
    rc = size_grant(changeset, sizes, label, label_len, type, type_len, cond,
        cond_len);
  }
  gdefcore_tree_free(tree);
  return rc;
}

/* The grants of the modules the changeset enables that were not enabled. */
static GDEFCORE_Result size_modules(GDEFCORE_Changeset * changeset,
    GDEFCORE_ViewSizes * sizes) {
  GDEFCORE_Catalog * catalog = changeset->catalog;
  const GDEFCORE_Module_Declared_Grant ** after = NULL;
  const GDEFCORE_Module_Declared_Grant ** before = NULL;
  size_t nafter = 0;
  size_t nbefore = 0;
  size_t i;
  size_t k;
  GDEFCORE_Result rc;
  if (catalog->host == NULL ||
      gdefcore_changeset_module_count(changeset) == 0) {
    return GDEFCORE_OK;
  }
  rc = gdefcore_module_grants(catalog->host, catalog->tenant,
      catalog->tenant_len, changeset, &after, &nafter);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_module_grants(catalog->host, catalog->tenant,
        catalog->tenant_len, NULL, &before, &nbefore);
  }
  for (i = 0; rc == GDEFCORE_OK && i < nafter; i++) {
    const GDEFCORE_Module_Declared_Grant * g = after[i];
    int new_module = 0;
    for (k = 0; k < changeset->nops; k++) {
      const GDEFCORE_Op * op = &changeset->ops[k];
      new_module |= op->kind == GDEFCORE_OP_ENABLE &&
                    gdefcore_ent_span_eq(op->machine.p, op->machine.n,
                        g->module, g->module_len);
    }
    for (k = 0; new_module && k < nbefore; k++) {
      new_module = !gdefcore_ent_span_eq(before[k]->module,
          before[k]->module_len, g->module, g->module_len);
    }
    if (new_module) {
      rc = size_grant(changeset, sizes, g->permission, g->permission_len,
          g->type_name, g->type_name_len, g->condition, g->condition_len);
    }
  }
  gdefcore_module_declared_free(catalog->host, after);
  gdefcore_module_declared_free(catalog->host, before);
  return rc;
}

GDEFCORE_Result gdefcore_viewdef_size_prepare(GDEFCORE_Changeset * changeset,
    GDEFCORE_ViewSizes ** out) {
  GDEFCORE_Catalog * catalog = changeset->catalog;
  size_t touched = gdefcore_changeset_touched_count(changeset);
  GDEFCORE_ViewSizes * sizes;
  char ** ids = NULL;
  size_t nids = 0;
  size_t i;
  size_t k;
  int defines = 0;
  int wanted = 0;
  int kind = 0;
  GDEFCORE_Result rc = GDEFCORE_OK;
  *out = NULL;
  if (changeset->views_held) {
    return GDEFCORE_OK;
  }
  for (i = 0; i < changeset->nops; i++) {
    defines |= changeset->ops[i].kind == GDEFCORE_OP_DEFINE;
  }
  defines = defines && gdefcore_changeset_module_count(changeset) == 0;
  for (i = 0; i < touched; i++) {
    const char * type = NULL;
    size_t type_len = 0;
    if (gdefcore_changeset_touched_at(changeset, i, NULL, NULL, &type,
            &type_len, NULL) == GDEFCORE_OK) {
      wanted |= of_type(type, type_len, kViewType) ||
                of_type(type, type_len, kPermissionType);
    }
  }
  if (!wanted && !defines && gdefcore_changeset_module_count(changeset) == 0) {
    return GDEFCORE_OK;
  }
  sizes = (GDEFCORE_ViewSizes *)gcu_allocator_calloc(catalog->alloc, 1,
      sizeof *sizes);
  if (sizes == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  sizes->alloc = catalog->alloc;
  rc = gdefcore_id_generate(sizes->principal);
  if (rc == GDEFCORE_OK) {
    rc = longest_chain(catalog, &sizes->chain);
  }
  for (i = 0; rc == GDEFCORE_OK && i < touched; i++) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    const char * type = NULL;
    size_t type_len = 0;
    int op = 0;
    GDEFCORE_ViewDef * def = NULL;
    rc = gdefcore_changeset_touched_at(changeset, i, NULL, NULL, &type,
        &type_len, &op);
    if (rc == GDEFCORE_OK && of_type(type, type_len, kPermissionType) &&
        op != GDEFCORE_TOUCH_CLEAR) {
      rc = size_permission(changeset, sizes, i);
    } else if (rc == GDEFCORE_OK) {
      rc = written_view(changeset, i, id, &def);
      if (rc == GDEFCORE_OK && def != NULL) {
        rc = size_written(changeset, sizes, def);
      }
      gdefcore_viewdef_def_free(def);
    }
  }
  if (rc == GDEFCORE_OK) {
    rc = size_modules(changeset, sizes);
  }
  if (rc == GDEFCORE_OK && defines &&
      gdefcore_type_kind(catalog, kViewType, sizeof kViewType - 1, &kind) ==
          GDEFCORE_OK) {
    rc = gdefcore_entity_ids(catalog, kViewType, sizeof kViewType - 1, &ids,
        &nids);
    for (i = 0; rc == GDEFCORE_OK && i < nids; i++) {
      int written = 0;
      /* Only an op that replaces what is current leaves it unsized here: an
       * unpublish or a draft beside a type change keeps it. */
      for (k = 0; k < changeset->nops; k++) {
        written |= changeset->ops[k].id.p != NULL &&
                   changeset->ops[k].kind != GDEFCORE_OP_UNPUBLISH &&
                   changeset->ops[k].kind != GDEFCORE_OP_DRAFT &&
                   gdefcore_ent_span_eq(changeset->ops[k].id.p,
                       changeset->ops[k].id.n, ids[i], strlen(ids[i]));
      }
      if (!written) {
        rc = size_stored(changeset, sizes, ids[i]);
      }
    }
    gdefcore_ids_free(catalog, ids, nids);
  }
  if (rc != GDEFCORE_OK) {
    gdefcore_viewdef_size_free(sizes);
    return rc;
  }
  *out = sizes;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_viewdef_size_check(GDEFCORE_Changeset * changeset,
    const GDEFCORE_ViewSizes * sizes, GDEFSTOR_Write * write) {
  const Size * s;
  for (s = sizes == NULL ? NULL : sizes->first; s != NULL; s = s->next) {
    GDEFSTOR_Result checked = gdefstor_write_nested_check(write,
        s->query != NULL ? &s->query->query : &s->grant);
    if (checked == GDEFSTOR_ERR_LIMIT) {
      return say_no(changeset, s->before, s->name, strlen(s->name), s->after);
    }
    if (checked == GDEFSTOR_ERR_BUSY) {
      return GDEFCORE_ERR_BUSY;
    }
    if (checked != GDEFSTOR_OK) {
      return checked == GDEFSTOR_ERR_OOM ? GDEFCORE_ERR_OOM
                                         : GDEFCORE_ERR_INTERNAL;
    }
  }
  return GDEFCORE_OK;
}
