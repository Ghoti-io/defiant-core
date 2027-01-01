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
 * @file access_view.h
 *
 * What the access subsystem tells a view definition.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_ACCESS_ACCESS_VIEW_H
#define GHOTI_IO_GDEFCORE_SRC_ACCESS_ACCESS_VIEW_H

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/core.h>
#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/plan.h>
#include <ghoti.io/defiant-core/request.h>

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Whether @p action is that of a declared permission: one @p changeset (may be
 * NULL) writes, or a stored one it leaves alone. */
GDEFCORE_Result gdefcore_access_action_declared(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * changeset, const char * action, size_t len,
    int * out_declared);

/* ---- the access rules of one run of a view -------------------------------
 *
 * What a view definition puts into its nested query for one reader. It is
 * made once per request: the principal's grants, the declared permissions,
 * the enabled field callbacks and the ceiling of an acting principal are
 * read when it is made, and every answer after that is built from them. No
 * call below decides anything about one record, except
 * gdefcore_view_access_ask(), which asks a module's callback.
 *
 * Every predicate is in the storage port's `where` form (it names no node),
 * reads the record's source language, and lives in the plan the object was
 * made with. The same question gets the same pointer, so a predicate built
 * once serves every node of a type (the port still counts it at every use).
 *
 * Use, in order:
 *
 * 1. gdefcore_view_access_create() over the plan of the run, which must have
 *    been created with the request's principal.
 * 2. gdefcore_view_access_rows() for the `where` of every target of every
 *    record node. It has no publication rule: add
 *    gdefcore_plan_published() on every node but the base.
 * 3. gdefcore_view_access_field() for every prefix of every field path a node
 *    reads ("a", then "a.b"). Each answers for that one field or group; a
 *    condition on a group covers the fields under it.
 *    gdefcore_view_access_unreadable() answers AD-11 for a whole path.
 * 4. gdefcore_view_access_action() for the test columns of each requested
 *    action.
 * 5. gdefcore_view_access_relation() for each relation a LINK node reads,
 *    then gdefcore_view_access_finish().
 * 6. After the fetch, gdefcore_view_access_ask() where a test column did not
 *    already allow and a callback could. The object must live that long, and
 *    so must the plan.
 */

typedef struct GDEFCORE_View_Access GDEFCORE_View_Access;

/* Forget the entity versions @p request holds for callback answers: what is
 * read next is a new read, as a list's page is. */
void gdefcore_access_versions_drop(GDEFCORE_Request * request);

/* The state of one field or group of a type, for this reader. */
enum {
  GDEFCORE_VIEW_FIELD_ALL = 1, /* every row may read it: no condition */
  GDEFCORE_VIEW_FIELD_NONE,    /* no row may: the condition is `when`,
                                * constant false, and is never left out */
  GDEFCORE_VIEW_FIELD_WHEN,    /* a row may where `when` holds */
  GDEFCORE_VIEW_FIELD_GOVERNED /* a callback decides too: read it with no
                                * condition, with two test columns */
};

typedef struct GDEFCORE_View_Field {
  int state;
  /* NONE and WHEN: the field condition. NULL otherwise. */
  const GDEFSTOR_QueryNode * when;
  /* GOVERNED: the test column "a grant holds within the ceiling" (constant
   * true where the field has no declared permission). */
  const GDEFSTOR_QueryNode * held;
  /* GOVERNED: the test column "the ceiling holds", which a callback's yes
   * needs. */
  const GDEFSTOR_QueryNode * ceiling;
  /* GOVERNED: a callback grants it, so it is worth asking. */
  int callback;
  /* GOVERNED: a refused value is marked locked. */
  int locks;
  /* No row could ever read it (AD-11): NONE, or GOVERNED where `held` is
   * constant false and no callback could grant within the ceiling. */
  int never;
} GDEFCORE_View_Field;

/* What answers one action on a record of a type: `held`, or a callback's yes
 * where `ceiling` holds. For `read`, `held` also requires publication, as
 * gdefcore_access_can() does. */
typedef struct GDEFCORE_View_Action {
  const GDEFSTOR_QueryNode * held;
  const GDEFSTOR_QueryNode * ceiling;
  int callback; /* a callback grants it: ask where `held` is false */
} GDEFCORE_View_Action;

/* The access rules of @p request (NULL: anonymous, and no callback is asked),
 * compiled into @p plan, which the object retargets while it compiles and
 * leaves with the type it had. @p projection (may be NULL) is a changeset
 * whose types, relations and enabled modules are read as it would leave
 * them; the grants read are the stored ones. The plan is given the
 * projection (gdefcore_plan_project()) and may then hold more nodes than a
 * list's plan (gdefcore_plan_widen()). With a @p projection nothing is
 * seeded or written. */
GDEFCORE_Result gdefcore_view_access_create(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_Changeset * projection,
    GDEFCORE_Plan * plan, GDEFCORE_View_Access ** out);

/* NULL is ignored. The plan and its predicates stay. */
void gdefcore_view_access_free(GDEFCORE_View_Access * access);

/* Which records of @p type the reader may see: some entity-wide `read` grant
 * holds, within the ceiling. Constant false when none could.
 * ::GDEFCORE_ERR_LIMIT when a grant cannot be compiled. */
GDEFCORE_Result gdefcore_view_access_rows(GDEFCORE_View_Access * access,
    const char * type, size_t type_len, const GDEFSTOR_QueryNode ** out);

/* The state of the field or group @p path of @p type, for that one path and
 * not for what holds it. */
GDEFCORE_Result gdefcore_view_access_field(GDEFCORE_View_Access * access,
    const char * type, size_t type_len, const char * path, size_t path_len,
    GDEFCORE_View_Field * out);

/* Whether no row could read @p path: the path, or a group it is in, is
 * GDEFCORE_View_Field::never. */
GDEFCORE_Result gdefcore_view_access_unreadable(GDEFCORE_View_Access * access,
    const char * type, size_t type_len, const char * path, size_t path_len,
    int * out_never);

/* The test columns of @p action on records of @p type. An action nothing
 * declares is constant false. */
GDEFCORE_Result gdefcore_view_access_action(GDEFCORE_View_Access * access,
    const char * type, size_t type_len, const char * action, size_t action_len,
    GDEFCORE_View_Action * out);

/* The condition of a grant for @p type as it would be compiled into a view:
 * read in the source, and constant false while a field it names is governed.
 * For the check of a grant a changeset writes. ::GDEFCORE_ERR_INVALID for a
 * text that is no condition, ::GDEFCORE_ERR_LIMIT for one that cannot be
 * compiled. */
GDEFCORE_Result gdefcore_view_access_condition(GDEFCORE_View_Access * access,
    const char * type, size_t type_len, const char * text, size_t len,
    const GDEFSTOR_QueryNode ** out);

/* A relation the query reads besides the predicates': a LINK node's. */
void gdefcore_view_access_relation(GDEFCORE_View_Access * access,
    const char * name, size_t name_len);

/* Records on the request what the run depends on: every relation the plan
 * reads, whether a rule used reads the principal, and
 * `defiant.condition.failed` when a condition could fail to decide. Call it
 * after the last condition is compiled. */
GDEFCORE_Result gdefcore_view_access_finish(GDEFCORE_View_Access * access);

/* Whether an access callback grants @p action on the record @p id of
 * @p type: on the field or group @p path, or, with a NULL @p path, on the
 * record (an operation). The ceiling is not applied: it is the test column's.
 * Callbacks are asked about the request's batch together, so set the batch
 * to the records of one type before asking about them one by one
 * (gdefcore_request_set_batch()). A failed call grants nothing. */
int gdefcore_view_access_ask(GDEFCORE_View_Access * access, const char * type,
    size_t type_len, const char * action, size_t action_len, const char * path,
    size_t path_len, const char * id);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_SRC_ACCESS_ACCESS_VIEW_H */
