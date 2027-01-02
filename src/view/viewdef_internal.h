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
 * @file viewdef_internal.h
 *
 * A resolved view definition: the node tree a run compiles, and what the
 * resolver that builds it offers to the rest of this directory.
 *
 * A **node** is one move of the tree: into the items of a list, across a
 * reference, backwards across one, or across a relation. Node 0 is the base
 * record. A **leaf** is a value read at a node: a field of the node's record,
 * the node's own plain item, or a record fact. Every path of a definition,
 * shown, sorted or in a condition, becomes a leaf; conditions keep their
 * text, with the leaf of each path they read beside it.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_VIEW_VIEWDEF_INTERNAL_H
#define GHOTI_IO_GDEFCORE_SRC_VIEW_VIEWDEF_INTERNAL_H

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/condition.h>
#include <ghoti.io/defiant-core/viewdef.h>
#include <ghoti.io/defiant-storage/model.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- the path text ------------------------------------------------------ */

enum {
  kStepField = 1, /* a field name */
  kStepFact,      /* @id, @creator, @created, @published, @value */
  kStepReverse,   /* <type> or <type:field.path> */
  kStepNamed      /* {module.name} */
};

enum {
  kFactNone = 0,
  kFactId,
  kFactCreator,
  kFactCreated,
  kFactPublished,
  kFactValue
};

/* One step, pointing into the path's text. */
typedef struct VdStep {
  int kind;
  int fact;
  const char * text; /* the field, the type of a reverse step, or the name */
  size_t len;
  const char * field; /* a reverse step's field, NULL when left out */
  size_t field_len;
} VdStep;

/* Split @p path into @p steps (at most GDEFCORE_VIEWDEF_MAX_STEPS). 0, or
 * nonzero with a static @p why. Pure. */
int gdefcore_viewdef_path_parse(const char * path, size_t len,
    VdStep * steps, size_t * out_count, const char ** why);

/* ---- the resolved view -------------------------------------------------- */

enum {
  kNodeRoot = 0,
  kNodeItems,    /* the items of a field or group that holds many */
  kNodeRef,      /* the record a reference names */
  kNodeReverse,  /* the records whose reference names this one */
  kNodeRelation, /* the records a relation links this one to */
  kNodeCreator   /* the account of the record's creator */
};

#define GDEFCORE_VD_TARGETS GDEFSTOR_FIELD_MAX_TARGETS

/* A constant another column of a relation must hold. */
typedef struct VdWhere {
  const char * column;
  const char * value;
  const char * field; /* the row's field that holds the column */
  int type;           /* and what it holds there */
} VdWhere;

typedef struct VdCond VdCond;

typedef struct VdNode {
  int kind;
  size_t parent; /* SIZE_MAX for the root */
  /* ITEMS and REF: the field's path within the record ("" for a REF of a
   * plain item's own value). REVERSE: the referring field. RELATION: the
   * relation's name. */
  const char * field;
  const char * type; /* REVERSE: the referring type */
  const char * near; /* RELATION: the column matched to this record */
  const char * far;  /* RELATION: the column that names the records reached */
  /* RELATION: the row's fields that hold @ref near and @ref far. */
  const char * near_field;
  const char * far_field;
  VdWhere * where;   /* RELATION */
  size_t where_count;
  VdCond * cond;     /* a named path's condition on the record reached */
  const char * cond_key; /* the text of that condition, on the nodes its hop
                          * made; NULL elsewhere */
  int governed;      /* a step to it is governed by a callback */
  int list;          /* a list: many items per parent */
  int per_language;
  int shown;         /* a shown path goes through it */
  int group;         /* ITEMS of a group */
  /* Access checks (the definition's `unchecked` and its path rules). */
  int unchecked;     /* the records of this node have no row rules */
  int unpublished;   /* and need not be published */
  /* The shortest prefix of @ref field, in bytes, whose field rule is off:
   * that one and every longer one. SIZE_MAX: none. */
  size_t lift;
  const char * spelled; /* the path to the record @ref types are of */
  /* The record types the node's context is: of the record itself, or for
   * ITEMS of the record that holds the items. */
  const char * types[GDEFCORE_VD_TARGETS];
  size_t type_count;
  /* ITEMS of plain values: what one value is. */
  int value_type;
  int value_scale;
  int value_personal;
  int value_translatable;
  const char * targets[GDEFCORE_VD_TARGETS];
  size_t target_count;
} VdNode;

typedef struct VdLeaf {
  size_t node;
  const char * field; /* the field within the node's record; "" for its item */
  int fact;           /* kFactNone for a field */
  int type;
  int scale;
  int personal;
  int governed;       /* it, or a step to it, is governed by a callback */
  int translatable;
  /* Its whole path is covered by a rule, and a record it names is read with
   * no row rules; or need not be published. */
  int unchecked;
  int unpublished;
  size_t lift; /* as VdNode::lift, of @ref field */
  /* A reference: the types it may name. */
  const char * targets[GDEFCORE_VD_TARGETS];
  size_t target_count;
} VdLeaf;

/* One `(path ...)` or `field.x` of a condition, by the text as it stands. */
typedef struct VdUse {
  const char * text;
  const char * full; /* the text a saved condition holds */
  VdLeaf leaf;
} VdUse;

struct VdCond {
  size_t scope;           /* the node its paths start at */
  const char * text;      /* canonical, paths in full */
  GDEFCORE_Condition * parsed; /* of @ref text */
  VdUse * uses;
  size_t use_count;
  size_t use_cap;
  uint32_t args;          /* bit per view argument it reads */
};

/*
 * One step from a row to a shown value, as the value's tree is keyed: a field,
 * `@creator`, a fact, a reverse step in full, a named path, or `@value`. The
 * last step of a path is its value; the others are records or lists. A named
 * path is one key, with a step for each list level it goes through and, when
 * the last level is not the record it ends at, one for that record.
 */
typedef struct VdShownStep {
  const char * key;
  int list;    /* a list level: many items */
  /* A list: its ITEMS, REVERSE or RELATION node. A record: the node of the
   * record. SIZE_MAX: none here (a group, `@creator` alone, the record a
   * reference read as a value names, which only the query has, and the value
   * itself). */
  size_t node;
} VdShownStep;

typedef struct VdShown {
  const char * path;
  const char * label;
  const char * value_template; /* empty for none */
  int value_each;
  VdLeaf leaf;
  const VdShownStep * steps;
  size_t step_count;
} VdShown;

typedef struct VdKey {
  const char * path;
  VdLeaf leaf;
  int descending;
} VdKey;

typedef struct VdList {
  size_t node;
  const char * path;
  uint64_t cap;
  VdKey keys[GDEFCORE_VIEWDEF_MAX_SORT_KEYS];
  size_t key_count;
  VdCond * trim;
  int optional;
} VdList;

typedef struct VdSort {
  const char * name;
  const char * label;
  VdKey keys[GDEFCORE_VIEWDEF_MAX_SORT_KEYS];
  size_t key_count;
} VdSort;

typedef struct VdBinding {
  const char * param;
  int arg;               /* the view argument's index, or -1 */
  const char * constant; /* when arg is -1 */
  int type;
  int scale;
} VdBinding;

typedef struct VdFilter {
  int optional;
  const char * name; /* a named filter, or NULL */
  VdCond * cond;     /* the condition, or the named filter's */
  VdBinding * bindings;
  size_t binding_count;
  uint32_t args;     /* bit per view argument the entry reads */
} VdFilter;

typedef struct VdArg {
  const char * name;
  int source;
  const char * value;
  int type; /* a GDEFSTOR_FieldType; 0 until something uses it */
  int scale;
} VdArg;

typedef struct VdRule {
  const char * path; /* in full */
  int unchecked;
  int unpublished;
  int record; /* a record path */
  int used;
} VdRule;

typedef struct VdBlock {
  struct VdBlock * next;
} VdBlock;

struct GDEFCORE_ViewDef_Resolved {
  const GDEFCORE_Allocator * alloc;
  VdBlock * blocks; /* everything below */
  GDEFCORE_Condition ** parsed;
  size_t parsed_count;
  size_t parsed_cap;
  const char * name;
  const char * base;
  const char * permission;
  uint64_t page_size;
  VdNode * nodes;
  size_t node_count;
  size_t node_cap;
  VdShown * fields;
  size_t field_count;
  VdList * lists;
  size_t list_count;
  VdSort * sorts;
  size_t sort_count;
  VdFilter * filters;
  size_t filter_count;
  VdArg * args;
  size_t arg_count;
  int unchecked; /* row and field rules are off for the whole view */
  VdRule * rules;
  size_t rule_count;
  /* The definition's template, or the default's name. */
  const char * template_name;
  const char * actions[GDEFCORE_VIEWDEF_MAX_ACTIONS];
  size_t action_count;
  int format; /* GDEFCORE_VIEWDEF_PAGE, _CSV or _JSON */
};

/* Whether a value at @p leaf is read as the record it names. */
static inline int gdefcore_viewdef_followed(const VdLeaf * leaf) {
  return leaf->fact == kFactNone && leaf->type == GDEFSTOR_FIELD_REFERENCE &&
         leaf->target_count > 0 && !leaf->personal;
}

/* What the schema is read from: the committed types and enabled modules, and
 * what @ref changeset would add to them. */
typedef struct VdSource {
  /* The changeset whose module operations hold, and, with @ref define, whose
   * type definitions do. May be NULL. */
  const GDEFCORE_Changeset * changeset;
  int define;
  /* AD-11, for a run with access checks: whether no row could let the reader
   * read @p path of @p type. NULL: every field is there. A field that is
   * unreadable in every target type that has it is absent for what a filter,
   * a named filter, a hop's condition, a trim, a list's sort key or the
   * chosen sort names or steps through, so the refusal is the one a field
   * that does not exist gets. */
  GDEFCORE_Result (*unreadable)(void * ctx, const char * type,
      const char * path, int * out_unreadable);
  void * ctx;
  /* The offered sort the run chose, by name; empty for the first. */
  const char * sort;
  size_t sort_len;
  /* Which fields are governed is asked of the modules as @ref changeset would
   * leave them, not as they are: what an enable will refuse. */
  int projected_callbacks;
} VdSource;

/* Resolve @p def against @p source (NULL: what is committed). ::GDEFCORE_ERR_INVALID with @p why on a refusal. Free with
 * gdefcore_viewdef_resolved_destroy(). */
GDEFCORE_Result gdefcore_viewdef_resolve_from(GDEFCORE_Catalog * catalog,
    const VdSource * source, const GDEFCORE_ViewDef * def,
    GDEFCORE_ViewDef_Resolved ** out, char * why, size_t why_cap);

/* The published definition called @p name, by the name its published revision
 * has: what a run by name serves. ::GDEFCORE_ERR_INVALID when no published
 * view has it (viewdef.c). */
GDEFCORE_Result gdefcore_viewdef_published(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, GDEFCORE_ViewDef ** out_def);

/* What an apply refuses of the views a changeset writes or would break
 * (viewdef.c). */
GDEFCORE_Result gdefcore_viewdef_vet(GDEFCORE_Changeset * changeset);

/* Whether @p changeset is a write that puts a store back with its checks held:
 * one of gdefcore_viewdef_hold_unchecked(). */
int gdefcore_viewdef_held(const GDEFCORE_Changeset * changeset);

/* The kind of the template a view is drawn with, and of one that writes a
 * column's values in a file. */
#define VD_RESULT_KIND "core.viewresult"
#define VD_VALUE_KIND "core.viewvalue"

/* A view a changeset would leave without a template it names. */
typedef struct VdTemplateLoss {
  const char * view;
  size_t view_len;
  /* The view's own (the default when it names none), or a column's. */
  const char * template_name;
  size_t template_name_len;
  const char * kind; /* the kind it has to be of */
  int wrong_kind; /* there is one of that name, which is not of that kind */
} VdTemplateLoss;

typedef GDEFCORE_Result (*VdTemplateLost)(void * ctx,
    const VdTemplateLoss * loss);

/* Judged on what @p changeset leaves, with a template looked for as a draw
 * looks for it: every view it writes must find the one it draws with and each
 * its columns name, and every stored view that finds one now must still.
 * @p lost is called for each that would not, once for a view and a name,
 * and an answer that is not ::GDEFCORE_OK stops the walk and is returned. A
 * restore reports none; a module operation writes no template or view, so it
 * takes none away. */
GDEFCORE_Result gdefcore_viewdef_templates_lost(
    const GDEFCORE_Changeset * changeset, VdTemplateLost lost, void * ctx);

/* ---- access checks off (viewdef_apply.c) -------------------------------- */

/* Whether @p def turns access checks off anywhere. */
int gdefcore_viewdef_checks_off(const GDEFCORE_ViewDef * def);

/* Whether @p request may write the view @p id with checks off: the permission
 * ::GDEFCORE_VIEW_UNCHECKED, decided on that view, or on a new one. */
GDEFCORE_Result gdefcore_viewdef_may_uncheck(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * id, int * out_allowed);

/* Whether @p request may write, as it will be, each stored view @p changeset
 * leaves with access checks off: ::GDEFCORE_ERR_INVALID with the changeset's
 * refusal set. */
GDEFCORE_Result gdefcore_viewdef_authorize(GDEFCORE_Changeset * changeset,
    GDEFCORE_Request * request);

/* The same for a scheduled publish of the view @p canon by @p who (empty:
 * nobody, who is asked nothing). */
GDEFCORE_Result gdefcore_viewdef_may_schedule(GDEFCORE_Catalog * catalog,
    const char * canon, const char * who);

/* A line of an apply's confirmation for each stored view it leaves with access
 * checks off, naming what is unchecked and which of it is personal or
 * governed. */
GDEFCORE_Result gdefcore_viewdef_confirm(const GDEFCORE_Changeset * changeset,
    void (*line)(void * ctx, const char * text, size_t len), void * ctx);

/* A restore's step: take access checks off out of every stored view, and its
 * draft, telling @p held each view it took them from. */
GDEFCORE_Result gdefcore_viewdef_hold_unchecked(GDEFCORE_Catalog * catalog,
    GDEFCORE_Result (*held)(void * ctx, const char * name, size_t name_len),
    void * ctx);

/* ---- too large alone (viewdef_apply.c) ---------------------------------- */

typedef struct GDEFCORE_ViewSizes GDEFCORE_ViewSizes;

/* The queries an apply must find the store able to run: of each view it
 * writes, of each stored view that fits now when it defines types, and of
 * each condition grant it writes or enables. Before the write begins. */
GDEFCORE_Result gdefcore_viewdef_size_prepare(GDEFCORE_Changeset * changeset,
    GDEFCORE_ViewSizes ** out);

/* Check them in the apply's write: ::GDEFCORE_ERR_INVALID with the refusal
 * naming the view or permission that is too large. */
GDEFCORE_Result gdefcore_viewdef_size_check(GDEFCORE_Changeset * changeset,
    const GDEFCORE_ViewSizes * sizes, GDEFSTOR_Write * write);

void gdefcore_viewdef_size_free(GDEFCORE_ViewSizes * sizes);

/* The definition a tree of the stored type holds (viewdef.c). */
GDEFCORE_Result gdefcore_viewdef_of_tree(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Tree * tree, GDEFCORE_ViewDef ** out);

/* ---- values for the arguments ------------------------------------------- */

enum {
  kEntryApply = 0, /* every value it needs is there */
  kEntrySkip,      /* optional, and one is missing: not applied */
  kEntryEmpty      /* required, and one is missing: no rows, or no items */
};

typedef struct VdValue {
  const char * name;
  size_t name_len;
  const char * value;
  size_t value_len;
} VdValue;

typedef struct VdBound {
  const char * value[GDEFCORE_VIEWDEF_MAX_ARGS]; /* NULL: no value */
  size_t len[GDEFCORE_VIEWDEF_MAX_ARGS];
  int filter[GDEFCORE_VIEWDEF_MAX_FILTERS];
  int list[GDEFCORE_VIEWDEF_MAX_LISTS]; /* each list's trim */
  int no_rows;
  /* Bit i: argument i's value does not read as its type. */
  uint32_t bad;
} VdBound;

/* The value of each argument for one request: the caller's @p values for url
 * and exposed ones, else the default, and @p principal (may be NULL). An
 * empty text is no value. ::GDEFCORE_ERR_INVALID for a value that does not
 * read as its argument's type, with @p out bound all the same: that argument
 * has no value, its bit of VdBound::bad is set and there are no rows.
 * @p out borrows from @p resolved and
 * @p values. */
GDEFCORE_Result gdefcore_viewdef_bind(
    const GDEFCORE_ViewDef_Resolved * resolved, const VdValue * values,
    size_t count, const char * principal, size_t principal_len, VdBound * out);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_SRC_VIEW_VIEWDEF_INTERNAL_H */
