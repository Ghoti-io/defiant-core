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
 * The condition evaluator. It evaluates on one entity, read as the system, and
 * it fails closed: anything it cannot interpret is "does not hold", and a
 * failure is also reported through a flag, never as a grant.
 *
 * An operand is a set of texts. `type`, `state`, `now` and constants are one
 * text. `creator`, `revision.creator` and `principal` are one text, or none
 * when there is no creator or no principal, so that an absent creator and an
 * anonymous request are never equal. A field is its values in the call's
 * language, each the canonical text of the field's logical type, or the
 * single empty text when it has none. A comparison holds when some text on
 * the left stands in the stated relation to some text on the right, read as
 * condition_internal.h says: by bytes when no side is a field of a type other
 * than text and reference, in that type when one is.
 */

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/condition.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-core/relation.h>

#include "condition_internal.h"
#include "../entity/entity_view.h"
#include "../language/language_internal.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct Span {
  const char * p;
  size_t n;
} Span;

typedef struct Vals {
  Span * v;        /* &one, or memory of its own where a field has many */
  Span one;
  size_t n;
  int kind;        /* the operand node's kind */
  CondField f;     /* kField: what the field is */
  int64_t now;     /* kNow: the request time */
  int64_t created_ms; /* kCreated */
  char ** texts;
  size_t * lens;
  size_t ntexts;
  char num[24];
} Vals;

typedef struct Ctx {
  GDEFCORE_Catalog * catalog;
  GDEFCORE_Request * request;
  const GDEFCORE_Condition * c;
  int has_chain;          /* else each record's source is read */
  GDEFCORE_Chain chain;
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  int real;               /* an entity, as opposed to a hypothetical one */
  const char * type;      /* the type name (owned when type_owned) */
  size_t type_len;
  char * type_owned;
  int actor_loaded;       /* revision.creator */
  char * actor;
  size_t actor_len;
  int creator_loaded;     /* creator */
  char * creator;
  size_t creator_len;
  int state_loaded;
  int state;
  int created_loaded;
  int has_created;        /* an entity with a record */
  int64_t created_ms;
  int failed;
  const GDEFCORE_Condition_Value * values;  /* read in place of the stored ones */
  size_t nvalues;
} Ctx;

static const char kEmpty[] = "";

static int ctx_fail(Ctx * ctx) {
  ctx->failed = 1;
  return 0;
}

static void vals_free(Ctx * ctx, Vals * vals) {
  if (vals->texts != NULL) {
    gdefcore_values_free(ctx->catalog, vals->texts, vals->lens, vals->ntexts);
  }
  vals->texts = NULL;
  vals->lens = NULL;
  vals->ntexts = 0;
  vals->n = 0;
  if (vals->v != &vals->one) {
    gcu_allocator_free(ctx->catalog != NULL ? gdefcore_ent_catalog_allocator(ctx->catalog) : NULL,
        vals->v);
  }
  vals->v = NULL;
}

static void vals_one(Vals * vals, const char * p, size_t n) {
  vals->v = &vals->one;
  vals->v[0].p = p;
  vals->v[0].n = n;
  vals->n = 1;
}

/* The field's values, however many, or the single empty text when it has
 * none. */
static int read_field(Ctx * ctx, const CNode * node, Vals * vals) {
  const char * name = ctx->c->pool + node->str;
  size_t name_len = node->str_len;
  size_t i;
  char ** texts = NULL;
  size_t * lens = NULL;
  size_t n = 0;
  GDEFCORE_Result rc;
  if (cond_field_info(ctx->catalog, ctx->type, ctx->type_len, name, name_len,
          &vals->f) != 0 ||
      !vals->f.found || vals->f.personal || vals->f.governed) {
    /* A personal value is ciphertext: never compare it. A field an access
     * callback decides is never compared either (story A6). */
    return ctx_fail(ctx);
  }
  /* A value the caller gave for this field (gdefcore_condition_eval_with()):
   * the first named wins. Asked after the field was checked, so a personal or
   * governed field is refused whatever is given for it. */
  for (i = 0; i < ctx->nvalues; i++) {
    if (ctx->values[i].field_len == name_len &&
        memcmp(ctx->values[i].field, name, name_len) == 0) {
      vals_one(vals, ctx->values[i].text, ctx->values[i].text_len);
      return 1;
    }
  }
  if (!ctx->real) {
    vals_one(vals, kEmpty, 0);
    return 1;
  }
  /* The current revision, whether or not the entity is published: a condition
   * is about what the entity is, and whether readers may see it is a separate
   * question the reader-facing actions ask for themselves. The NULL is the
   * changeset: staged data can never enter. */
  rc = gdefcore_ent_values_resolved(ctx->catalog, GDEFCORE_VIEW_CURRENT,
      ctx->id, GDEFCORE_PUBLIC_ID_LEN, ctx->has_chain ? &ctx->chain : NULL,
      name, name_len, &texts, &lens, &n);
  if (rc == GDEFCORE_ERR_INVALID) {
    vals_one(vals, kEmpty, 0);
    return 1;
  }
  if (rc != GDEFCORE_OK) {
    return ctx_fail(ctx);
  }
  if (n == 0) {
    gdefcore_values_free(ctx->catalog, texts, lens, n);
    vals_one(vals, kEmpty, 0);
    return 1;
  }
  vals->texts = texts;
  vals->lens = lens;
  vals->ntexts = n;
  if (n == 1) {
    vals->v = &vals->one;
  } else {
    /* As many as the field holds: without the memory for them the condition
     * fails rather than comparing some. */
    vals->v = n <= SIZE_MAX / sizeof *vals->v
                  ? (Span *)gcu_allocator_calloc(
                        ctx->catalog != NULL ? gdefcore_ent_catalog_allocator(ctx->catalog) : NULL, n,
                        sizeof *vals->v)
                  : NULL;
    if (vals->v == NULL) {
      vals_free(ctx, vals);
      return ctx_fail(ctx);
    }
  }
  for (i = 0; i < n; i++) {
    vals->v[i].p = texts[i];
    vals->v[i].n = lens[i];
  }
  vals->n = n;
  return 1;
}

/* Fill @p vals for an operand node. 0 on failure (ctx->failed is set). */
static int operand(Ctx * ctx, int idx, Vals * vals) {
  const CNode * node = &ctx->c->nodes[idx];
  const char * p;
  size_t n = 0;
  memset(vals, 0, offsetof(Vals, num));
  vals->kind = node->kind;
  switch (node->kind) {
    case kText:
    case kInt:
      vals_one(vals, ctx->c->pool + node->str, node->str_len);
      return 1;
    case kType:
      vals_one(vals, ctx->type, ctx->type_len);
      return 1;
    case kNow: {
      int wn;
      vals->now = gdefcore_request_time(ctx->request);
      wn = snprintf(vals->num, sizeof vals->num, "%lld", (long long)vals->now);
      if (wn <= 0 || (size_t)wn >= sizeof vals->num) {
        return ctx_fail(ctx);
      }
      vals_one(vals, vals->num, (size_t)wn);
      return 1;
    }
    case kPrincipal:
      p = gdefcore_request_principal(ctx->request, &n);
      if (p != NULL && n > 0) {
        vals_one(vals, p, n);
      }
      return 1;
    case kCreator:
      if (!ctx->creator_loaded) {
        if (ctx->real &&
            gdefcore_entity_creator(ctx->catalog, ctx->id,
                GDEFCORE_PUBLIC_ID_LEN, &ctx->creator, &ctx->creator_len) !=
                GDEFCORE_OK) {
          return ctx_fail(ctx);
        }
        ctx->creator_loaded = 1;
      }
      if (ctx->creator != NULL && ctx->creator_len > 0) {
        vals_one(vals, ctx->creator, ctx->creator_len);
      }
      return 1;
    case kRevCreator:
      if (!ctx->actor_loaded) {
        if (ctx->real &&
            gdefcore_entity_actor(ctx->catalog, ctx->id,
                GDEFCORE_PUBLIC_ID_LEN, &ctx->actor, &ctx->actor_len) !=
                GDEFCORE_OK) {
          return ctx_fail(ctx);
        }
        ctx->actor_loaded = 1;
      }
      if (ctx->actor != NULL && ctx->actor_len > 0) {
        vals_one(vals, ctx->actor, ctx->actor_len);
      }
      return 1;
    case kCreated:
      if (!ctx->created_loaded) {
        if (ctx->real) {
          GDEFCORE_EntLook look;
          if (gdefcore_ent_lookup(ctx->catalog, ctx->id, &look) !=
              GDEFCORE_OK) {
            return ctx_fail(ctx);
          }
          ctx->has_created = look.exists;
          ctx->created_ms = look.created_ms;
        }
        ctx->created_loaded = 1;
      }
      /* None for a subject with no record; else one value, read through
       * created_ms and never as a text. */
      vals->f.type = GDEFSTOR_FIELD_DATETIME;
      vals->created_ms = ctx->created_ms;
      if (ctx->has_created) {
        vals_one(vals, kEmpty, 0);
      }
      return 1;
    case kState:
      if (!ctx->state_loaded) {
        ctx->state = 0;
        if (ctx->real &&
            gdefcore_entity_state(ctx->catalog, ctx->id,
                GDEFCORE_PUBLIC_ID_LEN, &ctx->state) != GDEFCORE_OK) {
          return ctx_fail(ctx);
        }
        ctx->state_loaded = 1;
      }
      if (ctx->state == GDEFCORE_STATE_PUBLISHED) {
        vals_one(vals, "published", 9);
      } else if (ctx->state == GDEFCORE_STATE_DRAFT) {
        vals_one(vals, "draft", 5);
      }
      return 1;
    case kField:
      return read_field(ctx, node, vals);
    default:
      return ctx_fail(ctx);
  }
}

static int same_text(Span a, Span b) {
  return a.n == b.n && (a.n == 0 || memcmp(a.p, b.p, a.n) == 0);
}

static int any_equal(const Vals * a, const Vals * b) {
  size_t i;
  size_t j;
  for (i = 0; i < a->n; i++) {
    for (j = 0; j < b->n; j++) {
      if (same_text(a->v[i], b->v[j])) {
        return 1;
      }
    }
  }
  return 0;
}

static int op_holds(int op, int64_t x, int64_t y) {
  switch (op) {
    case kLt:
      return x < y;
    case kLe:
      return x <= y;
    case kGt:
      return x > y;
    case kGe:
      return x >= y;
    default:
      return 0;
  }
}

/* Some pair of integers on the two sides stands in the relation. A side that
 * is not an integer makes that pair false, never an error. */
static int any_ordered(int op, const Vals * a, const Vals * b) {
  size_t i;
  size_t j;
  for (i = 0; i < a->n; i++) {
    int64_t x;
    if (!cond_parse_int(a->v[i].p, a->v[i].n, &x)) {
      continue;
    }
    for (j = 0; j < b->n; j++) {
      int64_t y;
      if (cond_parse_int(b->v[j].p, b->v[j].n, &y) && op_holds(op, x, y)) {
        return 1;
      }
    }
  }
  return 0;
}

/* Whether a side has a field's type: a field, or `created`. */
static int has_type(const Vals * s) {
  return s->kind == kField || s->kind == kCreated;
}

/* The type a side is read in: a field's of a type other than text and
 * reference, or 0 for bytes. */
static int typed(const Vals * s) {
  return has_type(s) && !cond_texty_type(s->f.type) ? s->f.type : 0;
}

/* Text @p k of a side as a value of @p f's type. 1 with *out set, 2 for the
 * empty text (a field with no value, or the constant ""), 0 when the text is
 * no value of the type: an identifier never is, `now` is its number. */
static int as_type(const Vals * s, size_t k, const CondField * f,
    GDEFSTOR_Value * out) {
  if (s->kind == kPrincipal || s->kind == kCreator || s->kind == kRevCreator) {
    return 0;
  }
  if (s->kind == kNow) {
    return cond_now_as(f->type, f->scale, s->now, out);
  }
  if (s->kind == kCreated) {
    if (f->type != GDEFSTOR_FIELD_DATETIME) {
      return 0;
    }
    memset(out, 0, sizeof *out);
    out->type = f->type;
    out->integer = s->created_ms;
    return 1;
  }
  if (s->v[k].n == 0) {
    return 2;
  }
  return gdefcore_value_parse(f->type, f->scale, s->v[k].p, s->v[k].n, out) ==
         GDEFCORE_OK;
}

static int cmp_holds(int op, int c) {
  switch (op) {
    case kEq:
      return c == 0;
    case kLt:
      return c < 0;
    case kLe:
      return c <= 0;
    case kGt:
      return c > 0;
    case kGe:
      return c >= 0;
    default:
      return 0;
  }
}

/* Some pair stands in @p op (kEq or an ordering), read in @p f's type. The
 * empty text equals only the empty text and is never ordered. */
static int any_typed(int op, const Vals * a, const Vals * b,
    const CondField * f) {
  size_t i;
  size_t j;
  for (i = 0; i < a->n; i++) {
    GDEFSTOR_Value x;
    int ra = as_type(a, i, f, &x);
    if (ra == 0) {
      continue;
    }
    for (j = 0; j < b->n; j++) {
      GDEFSTOR_Value y;
      int rb = as_type(b, j, f, &y);
      if (rb == 0) {
        continue;
      }
      if (ra == 2 || rb == 2) {
        if (op == kEq && ra == 2 && rb == 2) {
          return 1;
        }
        continue;
      }
      if (cmp_holds(op, gdefcore_value_compare(&x, &y))) {
        return 1;
      }
    }
  }
  return 0;
}

static int eval_node(Ctx * ctx, int idx);

static int eval_cmp(Ctx * ctx, const CNode * node) {
  Vals a;
  Vals b;
  int r = 0;
  int ordered = cond_op_orders(node->op);
  if (!operand(ctx, ctx->c->kids[node->first], &a)) {
    return 0;
  }
  if (!operand(ctx, ctx->c->kids[node->first + 1], &b)) {
    vals_free(ctx, &a);
    return 0;
  }
  if ((has_type(&a) && has_type(&b) &&
          !cond_types_meet(a.f.type, a.f.scale, b.f.type, b.f.scale)) ||
      (ordered && ((has_type(&a) && !cond_numeric_type(a.f.type)) ||
                      (has_type(&b) && !cond_numeric_type(b.f.type)))) ||
      (cond_op_searches(node->op) &&
          ((has_type(&a) && a.f.type != GDEFSTOR_FIELD_TEXT) ||
              (has_type(&b) && b.f.type != GDEFSTOR_FIELD_TEXT)))) {
    /* Refused at validation; a stored condition that predates a type change
     * fails rather than answering (decision 12). */
    vals_free(ctx, &a);
    vals_free(ctx, &b);
    return ctx_fail(ctx);
  }
  if (cond_op_searches(node->op)) {
    size_t i;
    size_t j;
    const GDEFSTOR_Allocator * alloc =
        ctx->catalog != NULL ? gdefcore_ent_catalog_allocator(ctx->catalog) : NULL;
    /* Each needle is folded once, for every text it is looked for in. */
    for (j = 0; j < b.n && r == 0; j++) {
      uint8_t * needle = NULL;
      size_t needle_len = 0;
      if (gdefstor_text_fold(alloc, (const uint8_t *)b.v[j].p, b.v[j].n,
              &needle, &needle_len) != GDEFSTOR_OK) {
        r = -1;
      }
      for (i = 0; i < a.n && r == 0; i++) {
        r = cond_text_holds(alloc, node->op, a.v[i].p, a.v[i].n, needle,
            needle_len);
      }
      gcu_allocator_free(alloc, needle);
    }
    if (r < 0) {
      vals_free(ctx, &a);
      vals_free(ctx, &b);
      return ctx_fail(ctx);
    }
  } else if (typed(&a) != 0 || typed(&b) != 0) {
    const CondField * f = typed(&a) != 0 ? &a.f : &b.f;
    if (node->op == kNe) {
      r = !any_typed(kEq, &a, &b, f);
    } else {
      r = any_typed(node->op, &a, &b, f);
    }
  } else if (node->op == kEq) {
    r = any_equal(&a, &b);
  } else if (node->op == kNe) {
    r = !any_equal(&a, &b);
  } else {
    r = any_ordered(node->op, &a, &b);
  }
  vals_free(ctx, &a);
  vals_free(ctx, &b);
  return r;
}

static int eval_in(Ctx * ctx, const CNode * node) {
  Vals a;
  size_t k;
  int r = 0;
  if (!operand(ctx, ctx->c->kids[node->first], &a)) {
    return 0;
  }
  for (k = 1; k < node->count && !r; k++) {
    const CNode * member = &ctx->c->nodes[ctx->c->kids[node->first + k]];
    Vals m;
    memset(&m, 0, offsetof(Vals, num));
    m.kind = kText;
    vals_one(&m, ctx->c->pool + member->str, member->str_len);
    if (typed(&a) != 0) {
      r = any_typed(kEq, &a, &m, &a.f);
    } else {
      r = any_equal(&a, &m);
    }
  }
  vals_free(ctx, &a);
  return r;
}

/*
 * (related "name" (operand ...)): some row of the relation has, in each column
 * given, one of the texts of the operand for it (an integer column: one of
 * them read as an integer). The relation is read as the system, through the
 * same port query every host read uses, and only if an enabled module
 * declares it with this many columns: a relation that is gone (its module
 * disabled) or changed shape is a failure, not a no, so that `not` of it never
 * becomes a grant. The read is noted on the request at the relation's version,
 * so a render key that depends on it moves with the rows.
 */
static int eval_related(Ctx * ctx, const CNode * node) {
  const CNode * name = &ctx->c->nodes[ctx->c->kids[node->first]];
  const char * rel = ctx->c->pool + name->str;
  size_t rel_len = name->str_len;
  size_t arity = (size_t)node->count - 1;
  GDEFCORE_Host * host = gdefcore_catalog_host(ctx->catalog);
  const GDEFCORE_Module_Declared_Relation ** items = NULL;
  size_t nitems = 0;
  size_t tenant_len = 0;
  const uint8_t * tenant = gdefcore_catalog_tenant(ctx->catalog, &tenant_len);
  size_t i;
  int declared = 0;
  int kinds[GDEFCORE_RELATION_COLUMNS_MAX];
  Vals vals[GDEFCORE_RELATION_COLUMNS_MAX];
  int any[GDEFCORE_RELATION_COLUMNS_MAX];
  size_t got = 0;
  /* The port query's constants and leaves: as many as the operands have
   * values, a list of them split where the port's cap on one operand is. */
  GDEFSTOR_Value * values = NULL;
  size_t nvalues = 0;
  size_t cap_values = 1;
  GDEFSTOR_QueryNode * leaves = NULL; /* the column lists, and their ORs */
  size_t nparts = 0;
  size_t cap_parts = 0;
  const GDEFSTOR_QueryNode ** parts = NULL; /* an OR's children */
  GDEFSTOR_QueryNode fixed[2];
  const GDEFSTOR_QueryNode * kids[2 + GDEFCORE_RELATION_COLUMNS_MAX];
  GDEFSTOR_Value published;
  size_t nleaves = 0;
  GDEFSTOR_QueryNode root;
  GDEFSTOR_Query q;
  char ** ids = NULL;
  size_t nids = 0;
  int result = 0;
  int bad = 0;
  int empty = 0;
  GDEFCORE_Result rc;
  if (host == NULL || arity == 0 || arity > GDEFCORE_RELATION_COLUMNS_MAX) {
    return ctx_fail(ctx);
  }
  rc = gdefcore_module_relations(host, tenant, tenant_len, NULL, &items, &nitems);
  if (rc != GDEFCORE_OK) {
    return ctx_fail(ctx);
  }
  for (i = 0; i < nitems; i++) {
    if (items[i]->name_len == rel_len && memcmp(items[i]->name, rel, rel_len) == 0) {
      size_t k;
      declared = items[i]->ncolumns == arity;
      for (k = 0; declared && k < arity; k++) {
        kinds[k] = items[i]->columns[k].kind;
      }
      break;
    }
  }
  gdefcore_module_declared_free(host, items);
  if (!declared) {
    return ctx_fail(ctx);
  }
  memset(vals, 0, sizeof vals);
  memset(any, 0, sizeof any);
  for (i = 0; i < arity; i++) {
    int kid = ctx->c->kids[node->first + 1 + i];
    if (ctx->c->nodes[kid].kind == kAny) {
      any[i] = 1;
      continue;
    }
    if (!operand(ctx, kid, &vals[i])) {
      bad = 1;
      got = i;
      break;
    }
    got = i + 1;
  }
  if (!bad && gdefcore_relation_note_dependency(ctx->catalog, ctx->request, rel,
                  rel_len) != GDEFCORE_OK) {
    bad = 1;
  }
  if (!bad) {
    const GDEFSTOR_Allocator * alloc =
        ctx->catalog != NULL ? gdefcore_ent_catalog_allocator(ctx->catalog) : NULL;
    for (i = 0; i < arity; i++) {
      if (!any[i]) {
        cap_values += vals[i].n;
        /* Each list's parts, and the OR over them. */
        cap_parts += vals[i].n / GDEFSTOR_QUERY_MAX_TEXTS + 2;
      }
    }
    values = (GDEFSTOR_Value *)gcu_allocator_calloc(alloc, cap_values,
        sizeof *values);
    leaves = (GDEFSTOR_QueryNode *)gcu_allocator_calloc(alloc, cap_parts + 1,
        sizeof *leaves);
    parts = (const GDEFSTOR_QueryNode **)gcu_allocator_calloc(alloc,
        cap_parts + 1, sizeof *parts);
    bad = values == NULL || leaves == NULL || parts == NULL;
  }
  if (!bad) {
    GDEFSTOR_QueryOperand * left;
    /* relation = the name */
    memset(&values[nvalues], 0, sizeof values[nvalues]);
    values[nvalues].type = GDEFSTOR_FIELD_TEXT;
    values[nvalues].bytes = (const uint8_t *)rel;
    values[nvalues].len = rel_len;
    memset(&fixed[nleaves], 0, sizeof fixed[nleaves]);
    fixed[nleaves].op = GDEFSTOR_QUERY_EQ;
    left = &fixed[nleaves].left;
    left->kind = GDEFSTOR_QUERY_FIELD;
    left->field = GDEFCORE_RELATION_FIELD_NAME;
    left->field_len = strlen(GDEFCORE_RELATION_FIELD_NAME);
    fixed[nleaves].right.kind = GDEFSTOR_QUERY_VALUES;
    fixed[nleaves].right.values = &values[nvalues];
    fixed[nleaves].right.value_count = 1;
    kids[nleaves] = &fixed[nleaves];
    nvalues += 1;
    nleaves += 1;
    /* A row counts once it is published: one saved unpublished, or
     * unpublished since, grants nothing. */
    memset(&published, 0, sizeof published);
    published.type = GDEFSTOR_FIELD_BOOLEAN;
    published.integer = 1;
    memset(&fixed[nleaves], 0, sizeof fixed[nleaves]);
    fixed[nleaves].op = GDEFSTOR_QUERY_EQ;
    fixed[nleaves].left.kind = GDEFSTOR_QUERY_META;
    fixed[nleaves].left.meta = GDEFSTOR_META_PUBLISHED;
    fixed[nleaves].right.kind = GDEFSTOR_QUERY_VALUES;
    fixed[nleaves].right.values = &published;
    fixed[nleaves].right.value_count = 1;
    kids[nleaves] = &fixed[nleaves];
    nleaves += 1;
    for (i = 0; i < arity && !empty; i++) {
      size_t k;
      size_t first = nvalues;
      int integer = kinds[i] == GDEFCORE_RELATION_INTEGER;
      if (any[i]) {
        continue;
      }
      for (k = 0; k < vals[i].n; k++) {
        GDEFSTOR_Value * v = &values[nvalues];
        memset(v, 0, sizeof *v);
        if (integer) {
          /* A text that is no integer is equal to no row's. */
          if (!cond_parse_int(vals[i].v[k].p, vals[i].v[k].n, &v->integer)) {
            continue;
          }
          v->type = GDEFSTOR_FIELD_INTEGER;
        } else {
          v->type = GDEFSTOR_FIELD_TEXT;
          v->bytes = (const uint8_t *)vals[i].v[k].p;
          v->len = vals[i].v[k].n;
        }
        nvalues += 1;
      }
      if (nvalues == first) {
        empty = 1; /* a none: equal to nothing */
        break;
      }
      {
        size_t start = nparts;
        size_t count = nvalues - first;
        size_t at;
        for (at = 0; at < count; at += GDEFSTOR_QUERY_MAX_TEXTS) {
          GDEFSTOR_QueryNode * in = &leaves[nparts];
          in->op = GDEFSTOR_QUERY_IN;
          left = &in->left;
          left->kind = GDEFSTOR_QUERY_FIELD;
          left->field = integer ? gdefcore_relation_number_field(i)
                                : gdefcore_relation_column_field(i);
          left->field_len = strlen(left->field);
          if (!integer) {
            /* A row's text column holds "" for an empty text: the operand's
             * empty text is one. */
            left->flags = GDEFSTOR_QUERY_EMPTY_IF_NONE;
          }
          in->right.kind = GDEFSTOR_QUERY_VALUES;
          in->right.values = &values[first + at];
          in->right.value_count = count - at < GDEFSTOR_QUERY_MAX_TEXTS
                                      ? count - at
                                      : GDEFSTOR_QUERY_MAX_TEXTS;
          parts[nparts] = in;
          nparts += 1;
        }
        if (nparts == start + 1) {
          kids[nleaves] = &leaves[start];
        } else {
          GDEFSTOR_QueryNode * any_of = &leaves[nparts];
          any_of->op = GDEFSTOR_QUERY_OR;
          any_of->children = &parts[start];
          any_of->child_count = nparts - start;
          parts[nparts] = NULL;
          nparts += 1;
          kids[nleaves] = any_of;
        }
        nleaves += 1;
      }
    }
    if (!empty) {
      memset(&root, 0, sizeof root);
      root.op = GDEFSTOR_QUERY_AND;
      root.children = kids;
      root.child_count = nleaves;
      memset(&q, 0, sizeof q);
      q.size = sizeof q;
      q.where = &root;
      q.limit = 1;
      rc = gdefcore_entity_query_current(ctx->catalog, GDEFCORE_RELATION_ROW_TYPE,
          strlen(GDEFCORE_RELATION_ROW_TYPE), &q, &ids, &nids, NULL);
      if (rc != GDEFCORE_OK) {
        bad = 1;
      } else {
        result = nids > 0;
        gdefcore_ids_free(ctx->catalog, ids, nids);
      }
    }
  }
  for (i = 0; i < got; i++) {
    vals_free(ctx, &vals[i]);
  }
  {
    const GDEFSTOR_Allocator * alloc =
        ctx->catalog != NULL ? gdefcore_ent_catalog_allocator(ctx->catalog) : NULL;
    gcu_allocator_free(alloc, values);
    gcu_allocator_free(alloc, leaves);
    gcu_allocator_free(alloc, (void *)parts);
  }
  if (bad) {
    return ctx_fail(ctx);
  }
  return result;
}

static int eval_node(Ctx * ctx, int idx) {
  const CNode * node = &ctx->c->nodes[idx];
  size_t k;
  if (ctx->failed) {
    return 0;
  }
  switch (node->kind) {
    case kRelated:
      return eval_related(ctx, node);
    case kTrue:
      return 1;
    case kFalse:
      return 0;
    case kNot: {
      int r = eval_node(ctx, ctx->c->kids[node->first]);
      return ctx->failed ? 0 : !r;
    }
    case kAnd:
      for (k = 0; k < node->count; k++) {
        if (!eval_node(ctx, ctx->c->kids[node->first + k])) {
          return 0;
        }
      }
      return 1;
    case kOr:
      for (k = 0; k < node->count; k++) {
        if (eval_node(ctx, ctx->c->kids[node->first + k])) {
          return 1;
        }
        if (ctx->failed) {
          return 0;
        }
      }
      return 0;
    case kCmp:
      return eval_cmp(ctx, node);
    case kIn:
      return eval_in(ctx, node);
    default:
      return ctx_fail(ctx);
  }
}

int gdefcore_condition_eval_with(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_Condition * condition,
    const GDEFCORE_Condition_Subject * subject,
    const GDEFCORE_Condition_Value * values, size_t nvalues, int * out_failed) {
  GDEFCORE_Condition_Subject local;
  Ctx ctx;
  int r;
  GDEFCORE_Result rc;
  if (out_failed != NULL) {
    *out_failed = 0;
  }
  if (catalog == NULL || request == NULL || condition == NULL ||
      subject == NULL || subject->size != sizeof *subject) {
    return 0;
  }
  if (nvalues > 0 && values == NULL) {
    if (out_failed != NULL) {
      *out_failed = 1;
    }
    return 0;
  }
  for (r = 0; (size_t)r < nvalues; r++) {
    if (values[r].size != sizeof values[r] || values[r].field == NULL ||
        values[r].field_len == 0 ||
        (values[r].text == NULL && values[r].text_len != 0)) {
      if (out_failed != NULL) {
        *out_failed = 1;
      }
      return 0;
    }
  }
  /* A path or an argument means something only to the view that fills it in.
   * Met anywhere else it grants nothing, whatever stands around it. */
  if (condition->view_only) {
    if (out_failed != NULL) {
      *out_failed = 1;
    }
    return 0;
  }
  local = *subject;
  memset(&ctx, 0, sizeof ctx);
  ctx.values = values;
  ctx.nvalues = nvalues;
  ctx.catalog = catalog;
  ctx.request = request;
  ctx.c = condition;
  if (local.lang != NULL && local.lang_len != 0) {
    if (gdefcore_lang_read_chain(catalog, request, local.lang, local.lang_len,
            &ctx.chain) != GDEFCORE_OK) {
      if (out_failed != NULL) {
        *out_failed = 1;
      }
      return 0;
    }
    ctx.has_chain = 1;
  }
  if (local.entity != NULL) {
    if (gdefcore_id_canonical(local.entity, local.entity_len, ctx.id) !=
        GDEFCORE_OK) {
      return 0;
    }
    rc = gdefcore_entity_type(catalog, ctx.id, GDEFCORE_PUBLIC_ID_LEN,
        &ctx.type_owned, &ctx.type_len);
    if (rc == GDEFCORE_ERR_INVALID) {
      return 0;
    }
    if (rc != GDEFCORE_OK) {
      if (out_failed != NULL) {
        *out_failed = 1;
      }
      return 0;
    }
    ctx.real = 1;
    ctx.type = ctx.type_owned;
  } else if (local.type_name != NULL && local.type_name_len > 0) {
    ctx.type = local.type_name;
    ctx.type_len = local.type_name_len;
  } else {
    return 0;
  }
  r = eval_node(&ctx, condition->root);
  if (ctx.failed) {
    r = 0;
    if (out_failed != NULL) {
      *out_failed = 1;
    }
  }
  gdefcore_text_free(catalog, ctx.type_owned);
  gdefcore_text_free(catalog, ctx.actor);
  gdefcore_text_free(catalog, ctx.creator);
  return r != 0;
}

int gdefcore_condition_reads_record(const GDEFCORE_Condition * condition) {
  size_t i;
  for (i = 0; i < condition->nnodes; i++) {
    int kind = condition->nodes[i].kind;
    if (kind == kField || kind == kPath || kind == kState ||
        kind == kRevCreator || kind == kCreated) {
      return 1;
    }
  }
  return 0;
}

int gdefcore_condition_eval_new(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_Condition * condition,
    const char * type_name, size_t type_name_len, int * out_failed) {
  Ctx ctx;
  const char * principal;
  size_t principal_len = 0;
  int r;
  *out_failed = 0;
  if (condition->view_only) {
    *out_failed = 1;
    return 0;
  }
  memset(&ctx, 0, sizeof ctx);
  ctx.catalog = catalog;
  ctx.request = request;
  ctx.c = condition;
  ctx.type = type_name;
  ctx.type_len = type_name_len;
  /* The record does not exist, and whoever asks is the one creating it. */
  principal = gdefcore_request_principal(request, &principal_len);
  if (principal != NULL && principal_len > 0 &&
      gdefcore_text_dup(catalog, principal, principal_len, &ctx.creator) !=
          GDEFCORE_OK) {
    *out_failed = 1;
    return 0;
  }
  ctx.creator_len = ctx.creator != NULL ? principal_len : 0;
  ctx.creator_loaded = 1;
  r = eval_node(&ctx, condition->root);
  if (ctx.failed) {
    r = 0;
    *out_failed = 1;
  }
  gdefcore_text_free(catalog, ctx.creator);
  return r != 0;
}

int gdefcore_condition_eval(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_Condition * condition,
    const GDEFCORE_Condition_Subject * subject, int * out_failed) {
  return gdefcore_condition_eval_with(catalog, request, condition, subject, NULL,
      0, out_failed);
}
