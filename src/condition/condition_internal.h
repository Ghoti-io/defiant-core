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
 * @file condition_internal.h
 *
 * Private to src/condition. Another subsystem includes condition.h, not this.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_CONDITION_CONDITION_INTERNAL_H
#define GHOTI_IO_GDEFCORE_SRC_CONDITION_CONDITION_INTERNAL_H

#include <ghoti.io/defiant-core/plan.h>
#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/condition.h>
#include <ghoti.io/defiant-core/entity.h>

#include "condition_view.h"

#include <stddef.h>
#include <stdint.h>

/* A node's kind. Boolean kinds come first. */
enum {
  kTrue = 1,
  kFalse,
  kAnd,
  kOr,
  kNot,
  kCmp,
  kIn,
  kType,
  kState,
  kRevCreator,  /* revision.creator: who wrote the current revision */
  kCreator,     /* creator: who created the entity */
  kPrincipal,
  kNow,
  kField,
  kText,
  kInt,
  kRelated,     /* (related "name" (operand ...)): kids[0] is the name, a kText */
  kAny,         /* `_` in a related: this column is free */
  kCreated,     /* created: when the entity was made, a date-time */
  kPath,        /* (path "..."): a value a view reaches from the record */
  kArg          /* $name: a view's argument */
};

/* A comparison operator, in the node's op member. */
enum { kEq = 1, kNe, kLt, kLe, kGt, kGe, kContains, kStartsWith };

/* Whether @p op is `<`, `<=`, `>` or `>=`. */
static inline int cond_op_orders(int op) {
  return op >= kLt && op <= kGe;
}

/* Whether @p op is `contains` or `starts-with`, which read texts only and
 * ignore case. */
static inline int cond_op_searches(int op) {
  return op == kContains || op == kStartsWith;
}

enum {
  kMaxNodes = GDEFCORE_CONDITION_MAX_NODES,
  kMaxPool = GDEFCORE_CONDITION_MAX_BYTES + 16,
  kMaxFieldName = 64
};

typedef struct CNode {
  uint8_t kind;
  uint8_t op;
  uint16_t first;   /* index into kids */
  uint16_t count;   /* children, starting at kids[first] */
  uint32_t pos;     /* byte offset in the parsed text */
  uint32_t str;     /* offset in pool: text, integer text or field name */
  uint32_t str_len;
  int64_t ival;
} CNode;

/* Everything a parsed condition owns lives in this one block. */
struct GDEFCORE_Condition {
  uint16_t nnodes;
  uint16_t nkids;
  uint16_t root;
  uint32_t pool_len;
  unsigned uses;
  uint8_t view_only; /* writes a path or an argument */
  CNode nodes[kMaxNodes];
  uint16_t kids[kMaxNodes];
  char pool[kMaxPool];
};

/* True when text is an integer: -?[0-9]{1,18}. */
int cond_parse_int(const char * p, size_t n, int64_t * out);

/*
 * Fields have logical types (entity.h). The evaluator and the list compiler
 * read a comparison the same way (condition_types.c):
 *
 * - A field's values are typed; one with no value reads as the single empty
 *   text, as it always has. Constants, `type`, `state` and `now` are texts;
 *   `principal`, `creator` and `revision.creator` are identifiers.
 * - `=`, `!=` and `in`: a text or reference field compares by bytes with
 *   texts and identifiers; any other field reads a text in its own type (a
 *   text that is not one of its type equals no value of it) and never equals
 *   an identifier; `now` is that number in the field's type. Two fields
 *   compare when both are text or reference, or both of one type.
 * - `<`, `<=`, `>`, `>=` need a numeric or temporal field on a field side
 *   (access SPEC decision 12); two fields need one type. A text that is not
 *   a value of the type makes its pair false. Without a field both sides are
 *   read as integers, as before.
 * - A comparison these rules do not allow (an ordering of a text field, two
 *   fields of different types) fails: it holds for nothing, `not` included,
 *   and gdefcore_condition_validate() refuses it.
 */
/* What a field of the type is. 0, or 1 when the type cannot be read. */
int cond_field_info(GDEFCORE_Catalog * catalog, const char * type,
    size_t type_len, const char * name, size_t name_len, CondField * out);

/* cond_field_info() with types, and the modules that govern, as
 * @p projection (may be NULL) would leave them. */
int cond_field_info_in(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection, const char * type, size_t type_len,
    const char * name, size_t name_len, CondField * out);

/* gdefcore_type_kind() of a stored type or one @p projection defines. */
GDEFCORE_Result cond_type_kind(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection, const char * type, size_t type_len,
    int * out_kind);
/* An integer, decimal, float, date or date-time. */
int cond_numeric_type(int type);
/* A text or a reference: compared by bytes. */
int cond_texty_type(int type);
/* Two fields' types can be compared with `=` (and, numeric, ordered). */
int cond_types_meet(int ta, int sa, int tb, int sb);
/* Whether the needle, @p folded already by gdefstor_text_fold(), stands in
 * the hay as @p op (kContains or kStartsWith) asks. 1, 0, or -1 when the hay
 * cannot be folded. */
int cond_text_holds(const GDEFSTOR_Allocator * alloc, int op,
    const char * hay, size_t hay_len, const uint8_t * folded,
    size_t folded_len);
/* `now` (seconds) as a value of a field of @p type: 0 when it is none. */
int cond_now_as(int type, int scale, int64_t now, GDEFSTOR_Value * out);

/* Whether the field operands @p plan builds from now on read each record's
 * source (a grant's conditions) or follow the query's fallback order (a list's
 * own filter, sort and condition). A plan begins following the order. */
void gdefcore_plan_read_source(GDEFCORE_Plan * plan, int source);

/* The `GDEFCORE_CONDITION_USES_` bits of @p condition that can narrow what
 * it matches: as gdefcore_condition_uses(), but a `contains` or `starts-with`
 * of an empty constant holds for every text, so what it reads does not
 * count. */
unsigned gdefcore_condition_narrowing_uses(
    const GDEFCORE_Condition * condition);

/* Whether @p condition reads something only a stored record has: a field, the
 * state, the revision's author or the creation time. `creator` is not one: it
 * is known for a record about to be made. */
int gdefcore_condition_reads_record(const GDEFCORE_Condition * condition);

/* Whether @p condition holds for a record of @p type_name the request's
 * principal is creating, with the principal as its creator. Ask it only of a
 * condition that reads nothing else of the record. */
int gdefcore_condition_eval_new(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_Condition * condition,
    const char * type_name, size_t type_name_len, int * out_failed);

#endif /* GHOTI_IO_GDEFCORE_SRC_CONDITION_CONDITION_INTERNAL_H */
