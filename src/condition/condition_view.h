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
 * @file condition_view.h
 *
 * What the other subsystems use of src/condition: checking a condition that stands in a view: a filter, a trim, or a named
 * filter or path of a module. Such a condition may write `(path "...")` for a
 * value reached from the record and `$name` for an argument, which no other
 * condition may, and its `field.x` is the path `x`. Only the caller knows
 * what a path reaches and what an argument is, so it says, through
 * ::CondViewLookup.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_CONDITION_CONDITION_VIEW_H
#define GHOTI_IO_GDEFCORE_SRC_CONDITION_CONDITION_VIEW_H

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/condition.h>
#include <ghoti.io/defiant-core/plan.h>
#include <ghoti.io/defiant-core/subject.h>

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What a field, or the value at the end of a path, is. */
typedef struct CondField {
  int found;
  int personal;
  /* An access callback governs it (story A6): never read by a condition. */
  int governed;
  int many;
  int type;
  int scale;
} CondField;

typedef struct CondViewLookup {
  void * ctx;
  /* What the path at @p offset of the text reaches (a `field.x` asks for the
   * path `x`): fill @p out and return 0, or set @p why to a static message
   * and return nonzero, for a path that cannot be followed or that no view
   * may read. */
  int (*path)(void * ctx, const char * path, size_t len, size_t offset,
      CondField * out, const char ** why);
  /* The argument `$name` met at @p offset, standing for a value of the
   * ::GDEFSTOR_FieldType @p type and @p scale: that of what it is compared
   * with (text for `type`, `state` and a searched text, reference for
   * `principal` and the creators, integer for `now` and for an integer
   * relation column). Return 0, or set @p why to a static message and return
   * nonzero (an argument that is two kinds, say). */
  int (*arg)(void * ctx, const char * name, size_t len, size_t offset,
      int type, int scale, const char ** why);
} CondViewLookup;

/**
 * gdefcore_condition_validate_in() for a view's condition: as it checks a
 * grant's, with paths and arguments admitted and typed by @p lookup. A
 * personal path may be compared only with `=`, `!=` and `in`, against
 * constants and arguments; a governed one not at all.
 */
GDEFCORE_Result gdefcore_condition_validate_view(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Condition * condition, const char * type_name,
    size_t type_name_len, const GDEFCORE_Changeset * projection,
    const CondViewLookup * lookup, GDEFCORE_Condition_Error * out_error);

/* What a `(path "...")` is written as in place of @p path: the text, and its
 * length in @p out_len. Returning @p path keeps it. */
typedef const char * (*CondPathMap)(void * ctx, const char * path, size_t len,
    size_t * out_len);

/**
 * gdefcore_condition_canonical() with each `(path "...")` written as @p map
 * says, which sees its own answers again and keeps them.
 * ::GDEFCORE_ERR_LIMIT when the result is no longer a condition (too long).
 */
GDEFCORE_Result gdefcore_condition_canonical_mapped(
    const GDEFCORE_Condition * condition, CondPathMap map, void * ctx,
    char ** out_text, size_t * out_len);

/* The @p index-th `(path "...")` or `$name` of @p condition: 1 with its text
 * (without the `$`) and whether it is an argument, or 0 past the last. */
int gdefcore_condition_view_word(const GDEFCORE_Condition * condition,
    size_t index, int * out_is_arg, const char ** out_text, size_t * out_len);

/* Whether @p condition writes `principal`. */
int gdefcore_condition_view_principal(const GDEFCORE_Condition * condition);

/* ---- compiled for a run -------------------------------------------------- */

/* What a path of a view's condition reads in the nested query. */
typedef struct CondViewOperand {
  GDEFSTOR_QueryOperand operand; /* it names its node */
  CondField field;
  /* The field a personal value's MAC is made under. */
  const char * mac_field;
} CondViewOperand;

/* What a view's condition is compiled against. */
typedef struct CondViewPlan {
  void * ctx;
  /* The operand path @p path reaches: 0, or nonzero for a path unknown. */
  int (*path)(void * ctx, const char * path, size_t len,
      CondViewOperand * out);
  /* The value of `$name` for this request: 1 with it, 0 with none. */
  int (*arg)(void * ctx, const char * name, size_t len, const char ** out,
      size_t * out_len);
  size_t node; /* the scope: the node whose record `state`, `creator` mean */
  /* The record types of the scope; with one, `type` is a constant. */
  const char * type;
  size_t type_count;
  /* For `=`, `!=` and `in` on personal values; NULL refuses them. */
  GDEFCORE_Subjects * subjects;
} CondViewPlan;

/* The condition as a path predicate of nested_query.h, as
 * gdefcore_plan_condition() compiles a grant's. NULL on a failure the plan
 * remembers (gdefcore_plan_oom(), _unsupported()) or with @p refused set: a
 * personal value compared without subjects. */
const GDEFSTOR_QueryNode * gdefcore_plan_view_condition(GDEFCORE_Plan * plan,
    const GDEFCORE_Condition * condition, const CondViewPlan * view,
    int * refused);

/* ---- one plan over many types -------------------------------------------- */

/* Compile what comes next over @p type_name. Predicates already built stay:
 * a `where`-form predicate is over whatever target carries it.
 * ::GDEFCORE_ERR_INVALID for a name a plan cannot hold. */
GDEFCORE_Result gdefcore_plan_retarget(GDEFCORE_Plan * plan,
    const char * type_name, size_t type_name_len);

/* The type the plan is over. */
const char * gdefcore_plan_target(const GDEFCORE_Plan * plan, size_t * out_len);

/* Read types, governed fields and relations as @p projection (may be NULL)
 * would leave them. */
void gdefcore_plan_project(GDEFCORE_Plan * plan,
    const GDEFCORE_Changeset * projection);

/* gdefcore_type_kind() of a type that is stored or that the plan's projection
 * defines. */
GDEFCORE_Result gdefcore_plan_type_kind(const GDEFCORE_Plan * plan,
    const char * type_name, size_t type_name_len, int * out_kind);

/* Allow the predicate nodes of a whole nested query, which holds those of
 * many targets, in place of GDEFCORE_PLAN_MAX_NODES. The port's own cap is
 * what bounds the query. */
void gdefcore_plan_widen(GDEFCORE_Plan * plan);

/* Count @p name among the relations the plan reads. */
void gdefcore_plan_note_relation(GDEFCORE_Plan * plan, const char * name,
    size_t name_len);

/* Memory that lives as long as @p plan; NULL when there is none. */
void * gdefcore_plan_memory(GDEFCORE_Plan * plan, size_t size);

/* ---- what an access decision asks of a condition --------------------------- */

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

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_SRC_CONDITION_CONDITION_VIEW_H */
