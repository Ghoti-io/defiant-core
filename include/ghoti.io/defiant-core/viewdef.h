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
 * @file viewdef.h
 * @brief A view definition: what a view lists, reached by paths.
 * @stability free
 *
 * A definition (::GDEFCORE_ViewDef) names a base type, the values it shows by
 * **path**, the settings of the lists those paths go through, filters, the
 * sorts a visitor is offered, arguments, a permission needed to run it and a
 * page size. Code builds it, a stored one is read back into it, and one
 * resolver checks it against the schema (gdefcore_viewdef_validate()). This
 * header defines and checks views; viewrun.h runs them.
 *
 * **Paths.** Steps joined by `.`, at most ::GDEFCORE_VIEWDEF_MAX_PATH bytes
 * and ::GDEFCORE_VIEWDEF_MAX_STEPS steps as written:
 *
 * - a field name, group fields included;
 * - a record fact: `@id`, `@creator`, `@created`, `@published`;
 * - `@value`, the item of a list of plain values;
 * - a reverse step `<type:field.path>`: the records of `type` whose reference
 *   field points here. `<type>` alone is accepted when exactly one field of
 *   that type points here; what is saved is always the full form;
 * - a named path `{module.name}` an enabled module declares
 *   (GDEFCORE_Module_Path).
 *
 * A step after a reference goes to the record it names. With several target
 * types a name resolves in every target that has it, which must agree on its
 * type, scale, whether it is personal and whether it holds many values. A step
 * after `@creator` goes to the `core.account` of that principal. A path ends
 * at a value or a fact, never at a group or a record. At most
 * ::GDEFCORE_VIEWDEF_MAX_HOPS moves from record to record once named paths
 * are expanded.
 *
 * **Lists** come from the schema: a field or group that holds many values or a
 * list per language, a reverse step, or a relation. A list is named by the
 * path up to it. A shown path goes through at most
 * ::GDEFCORE_VIEWDEF_MAX_LIST_DEPTH lists, and a view has at most
 * ::GDEFCORE_VIEWDEF_MAX_LISTS. A sort key has one value from where it sorts.
 *
 * **Filters** are all of them required to hold. A condition is
 * `defiant-condition/1` (condition.h) in which `(path "...")` is a value
 * reached from the record, `field.x` is the path `x`, and `$name` is an
 * argument. A path through a list means some item matches.
 *
 * **No value.** An argument with no value and no default (an empty text
 * included) has no value: a required filter that uses it gives no rows, an
 * optional one is not applied; a required list condition shows no items. A
 * filter or list condition that restricts by the principal (the word
 * `principal`, an argument that is the principal, or a path whose own
 * condition has one) cannot be optional.
 *
 * **Closed to every definition:** the types `core.account_epoch`,
 * `core.changeset`, `core.entity_type`, `core.relation_row` and
 * `core.relation`, and the fields
 * `password` and `epoch_id` of `core.account` and `value` of `core.setting`.
 * A personal field may be shown, and compared with `=`, `!=` and `in` against
 * constants and arguments only. A field an access callback governs is shown
 * but never filtered, trimmed or sorted by.
 *
 * **Access checks** are on unless the definition says otherwise: a run lists
 * only what its reader may see. GDEFCORE_ViewDef::unchecked turns the row and
 * field rules off for the whole view, and a path rule
 * (::GDEFCORE_ViewDef_PathRule) for one path of it. A rule covers every path
 * that starts with its spelling: a path written another way, a named path for
 * one, is not covered. Writing a view with checks off takes the permission
 * ::GDEFCORE_VIEW_UNCHECKED beside ::GDEFCORE_VIEW_EDIT.
 */

#ifndef GHOTI_IO_GDEFCORE_VIEWDEF_H
#define GHOTI_IO_GDEFCORE_VIEWDEF_H

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/core.h>
#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/request.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The configuration type a definition is stored as. */
#define GDEFCORE_VIEWDEF_TYPE "core.viewdef"

/** @brief The permission to write a view (a ::GDEFCORE_VIEWDEF_TYPE entity). */
#define GDEFCORE_VIEW_EDIT "core.view.edit"
/** @brief The label that permission is granted under. */
#define GDEFCORE_VIEW_EDIT_LABEL "Edit views"

/** An argument's source: what supplies its value. */
typedef enum GDEFCORE_View_Source {
  GDEFCORE_VIEW_SOURCE_URL = 1,       ///< A token the caller read from the path.
  GDEFCORE_VIEW_SOURCE_EXPOSED = 2,   ///< A value the visitor chose.
  GDEFCORE_VIEW_SOURCE_PRINCIPAL = 3, ///< The request's principal.
  GDEFCORE_VIEW_SOURCE_FIXED = 4      ///< A constant stored with the view.
} GDEFCORE_View_Source;

/** The permission to write a view with access checks off. */
#define GDEFCORE_VIEW_UNCHECKED "core.view.unchecked"
/** Its label. */
#define GDEFCORE_VIEW_UNCHECKED_LABEL "Turn off access checks in views"

/** The view is a page, drawn by its template: the default. */
#define GDEFCORE_VIEWDEF_PAGE 0
/** The view is a CSV file (viewrun.h). */
#define GDEFCORE_VIEWDEF_CSV 1
/** The view is a JSON file: no two of its columns may have one label. */
#define GDEFCORE_VIEWDEF_JSON 2

/** Most path rules. */
#define GDEFCORE_VIEWDEF_MAX_RULES 32
/** Most shown paths. */
#define GDEFCORE_VIEWDEF_MAX_FIELDS 64
/** Most filters. */
#define GDEFCORE_VIEWDEF_MAX_FILTERS 16
/** Most arguments. */
#define GDEFCORE_VIEWDEF_MAX_ARGS 16
/** Most sorts offered. */
#define GDEFCORE_VIEWDEF_MAX_SORTS 8
/** Most keys of one sort. */
#define GDEFCORE_VIEWDEF_MAX_SORT_KEYS 4
/** Most lists the shown paths go through, and most list settings. */
#define GDEFCORE_VIEWDEF_MAX_LISTS 32
/** Most lists one shown path goes through. */
#define GDEFCORE_VIEWDEF_MAX_LIST_DEPTH 4
/** Most bytes of a path. */
#define GDEFCORE_VIEWDEF_MAX_PATH 256
/** Most steps of a path as written. */
#define GDEFCORE_VIEWDEF_MAX_STEPS 8
/** Most moves from record to record, named paths expanded. */
#define GDEFCORE_VIEWDEF_MAX_HOPS 8
/** Most bytes of a label, and of a template's name. */
#define GDEFCORE_VIEWDEF_MAX_LABEL 120
/** Most row actions a definition names. */
#define GDEFCORE_VIEWDEF_MAX_ACTIONS 8
/** Most bytes of an action's name. */
#define GDEFCORE_VIEWDEF_MAX_ACTION 64
/** The template of a definition that names none. */
#define GDEFCORE_VIEWDEF_DEFAULT_TEMPLATE "view-table"

/** One sort key. */
typedef struct GDEFCORE_ViewDef_SortKey {
  size_t size;        ///< `sizeof(GDEFCORE_ViewDef_SortKey)`.
  const char * path;  ///< A value path, single-valued from where it sorts.
  size_t path_len;    ///< Length of @ref path.
  int descending;     ///< Non-zero reverses it.
} GDEFCORE_ViewDef_SortKey;

/** One shown path. */
typedef struct GDEFCORE_ViewDef_Field {
  size_t size;        ///< `sizeof(GDEFCORE_ViewDef_Field)`.
  const char * path;  ///< The path from the base.
  size_t path_len;    ///< Length of @ref path.
  const char * label; ///< The heading, or NULL.
  size_t label_len;   ///< Length of @ref label.
  /** The template that writes this column's values, by name; empty, with a
   * @ref value_template_len of 0, for none, whatever the pointer holds. Only a
   * CSV or JSON view takes one. A stored view's value template must exist and
   * be of kind `core.viewvalue`: an apply refuses a changeset that would leave
   * it without one. No run writes values through a template yet: one that
   * would is ::GDEFCORE_ERR_UNSUPPORTED, never a file of the values as they
   * are. */
  const char * value_template;
  size_t value_template_len; ///< Length of @ref value_template.
  /** Non-zero: the template is run for each item of the column's list, not
   * once for the whole list. Only with a value template, on a column that goes
   * through a list. */
  int value_each;
} GDEFCORE_ViewDef_Field;

/** The settings of one list that some shown path goes through. */
typedef struct GDEFCORE_ViewDef_List {
  size_t size;        ///< `sizeof(GDEFCORE_ViewDef_List)`.
  const char * path;  ///< The path of the list from the base.
  size_t path_len;    ///< Length of @ref path.
  uint64_t cap;       ///< Most items shown, at most `INT64_MAX`; 0 is the
                      ///< site's default.
  /** Its items' order, up to ::GDEFCORE_VIEWDEF_MAX_SORT_KEYS keys, each path
   * relative to an item. */
  const GDEFCORE_ViewDef_SortKey * sorts;
  size_t sort_count;  ///< How many in @ref sorts.
  const char * trim;  ///< A condition on an item, paths relative, or NULL.
  size_t trim_len;    ///< Length of @ref trim.
  int optional;       ///< Non-zero: @ref trim is not applied without a value.
} GDEFCORE_ViewDef_List;

/** One sort a visitor is offered. The first is the default. */
typedef struct GDEFCORE_ViewDef_Sort {
  size_t size;        ///< `sizeof(GDEFCORE_ViewDef_Sort)`.
  const char * name;  ///< Lowercase letters, digits, `-` and `_`.
  size_t name_len;    ///< Length of @ref name.
  const char * label; ///< What the visitor reads.
  size_t label_len;   ///< Length of @ref label.
  const GDEFCORE_ViewDef_SortKey * keys; ///< Paths from the base.
  size_t key_count;   ///< 1 to ::GDEFCORE_VIEWDEF_MAX_SORT_KEYS.
} GDEFCORE_ViewDef_Sort;

/** One parameter of a named filter, bound to a view argument or a constant. */
typedef struct GDEFCORE_ViewDef_Binding {
  size_t size;           ///< `sizeof(GDEFCORE_ViewDef_Binding)`.
  const char * param;    ///< The filter's parameter.
  size_t param_len;      ///< Length of @ref param.
  const char * arg;      ///< A view argument, or NULL.
  size_t arg_len;        ///< Length of @ref arg.
  const char * constant; ///< Else a constant: not empty, no carriage return.
  size_t constant_len;   ///< Length of @ref constant.
} GDEFCORE_ViewDef_Binding;

/** One filter: a condition, or a named filter with its bindings. */
typedef struct GDEFCORE_ViewDef_Filter {
  size_t size;            ///< `sizeof(GDEFCORE_ViewDef_Filter)`.
  int optional;           ///< Non-zero: not applied when a value is missing.
  const char * condition; ///< A condition, or NULL.
  size_t condition_len;   ///< Length of @ref condition.
  const char * name;      ///< Else a named filter `module.name`.
  size_t name_len;        ///< Length of @ref name.
  const GDEFCORE_ViewDef_Binding * bindings; ///< One per parameter.
  size_t binding_count;   ///< How many in @ref bindings.
} GDEFCORE_ViewDef_Filter;

/** One argument. */
typedef struct GDEFCORE_ViewDef_Arg {
  size_t size;        ///< `sizeof(GDEFCORE_ViewDef_Arg)`.
  const char * name;  ///< Not `language`, `sort` or `page`.
  size_t name_len;    ///< Length of @ref name.
  int source;         ///< A ::GDEFCORE_View_Source.
  /** A `fixed` argument's value, or the default of a `url` or `exposed` one;
   * empty for `principal`. It holds no carriage return. */
  const char * value;
  size_t value_len;   ///< Length of @ref value.
} GDEFCORE_ViewDef_Arg;

/**
 * @brief How one path of a view is checked.
 *
 * The path is one the view uses. A **record path** ends at records: a
 * reference, a list of records, a reverse step, a relation, a named path or
 * `@creator`. Any other is a **value path**.
 */
typedef struct GDEFCORE_ViewDef_PathRule {
  size_t size;       ///< `sizeof(GDEFCORE_ViewDef_PathRule)`.
  const char * path; ///< The path from the base.
  size_t path_len;   ///< Length of @ref path.
  /** Non-zero: access checks are off. On a record path, for that step and
   * everything below it; on a value path, for that field's rule only and not
   * for the rules that choose its record. */
  int unchecked;
  /** Non-zero: records reached by this path need not be published. On a
   * record path only. */
  int unpublished;
} GDEFCORE_ViewDef_PathRule;

/** One action a run answers for each row: whether the reader may do it. */
typedef struct GDEFCORE_ViewDef_Action {
  size_t size;       ///< `sizeof(GDEFCORE_ViewDef_Action)`.
  const char * name; ///< The action, such as `update`.
  size_t name_len;   ///< Length of @ref name.
} GDEFCORE_ViewDef_Action;

/** A view definition. Nothing is copied: the pointers are the caller's. */
typedef struct GDEFCORE_ViewDef {
  size_t size;       ///< `sizeof(GDEFCORE_ViewDef)`.
  const char * name; ///< Unique among stored views.
  size_t name_len;   ///< Length of @ref name.
  const char * base; ///< The entity type listed.
  size_t base_len;   ///< Length of @ref base.
  const GDEFCORE_ViewDef_Field * fields;   ///< At least one.
  size_t field_count;                      ///< How many.
  const GDEFCORE_ViewDef_List * lists;     ///< List settings.
  size_t list_count;                       ///< How many.
  const GDEFCORE_ViewDef_Filter * filters; ///< Filters, all of which hold.
  size_t filter_count;                     ///< How many.
  const GDEFCORE_ViewDef_Sort * sorts;     ///< Sorts offered.
  size_t sort_count;                       ///< How many.
  const GDEFCORE_ViewDef_Arg * args;       ///< Arguments.
  size_t arg_count;                        ///< How many.
  /** Empty, or the action of a declared permission needed to run the view. */
  const char * permission;
  size_t permission_len; ///< Length of @ref permission.
  uint64_t page_size;    ///< Rows in a page, at least 1.
  /** Non-zero: the reader's row and field rules are off for the whole view. */
  int unchecked;
  const GDEFCORE_ViewDef_PathRule * rules; ///< Path rules.
  size_t rule_count; ///< At most ::GDEFCORE_VIEWDEF_MAX_RULES.
  /** The template the view is drawn with, by name; empty for
   * ::GDEFCORE_VIEWDEF_DEFAULT_TEMPLATE. A stored view's template must exist
   * and be of kind `core.viewresult`: an apply refuses a changeset that would
   * leave it without one. */
  const char * template_name;
  size_t template_name_len; ///< Length of @ref template_name.
  /** The actions a run answers for each row, no two alike. */
  const GDEFCORE_ViewDef_Action * actions;
  size_t action_count; ///< At most ::GDEFCORE_VIEWDEF_MAX_ACTIONS.
  /** What a run gives: ::GDEFCORE_VIEWDEF_PAGE, ::GDEFCORE_VIEWDEF_CSV or
   * ::GDEFCORE_VIEWDEF_JSON. */
  int format;
} GDEFCORE_ViewDef;

/** A definition that has been checked. Opaque. */
typedef struct GDEFCORE_ViewDef_Resolved GDEFCORE_ViewDef_Resolved;

/**
 * @brief Set @p def to an empty definition: page size 50 and one required
 * filter, `(= state "published")`, which a builder may remove or replace.
 *
 * `def->filters[0]` is that filter; a builder that adds filters copies it into
 * its own array. NULL is ignored.
 */
GDEFCORE_API void gdefcore_viewdef_init(GDEFCORE_ViewDef * def);

/**
 * @brief Check @p def against the schema and the enabled modules.
 *
 * ::GDEFCORE_ERR_INVALID is a refusal; @p why, when not NULL, then receives a
 * reason naming the path, filter or argument, at most @p why_cap bytes (NUL
 * included).
 */
GDEFCORE_API GDEFCORE_Result gdefcore_viewdef_validate(
    GDEFCORE_Catalog * catalog, const GDEFCORE_ViewDef * def, char * why,
    size_t why_cap);

/**
 * @brief A text that says everything @p def resolves to.
 *
 * Two definitions that differ in any member give two texts, except that a
 * condition is written canonically and a reverse step in full. Free
 * @p out_text with gdefcore_text_free() of @p catalog. Refuses as
 * gdefcore_viewdef_validate() does.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_viewdef_explain(
    GDEFCORE_Catalog * catalog, const GDEFCORE_ViewDef * def,
    char ** out_text, size_t * out_len, char * why, size_t why_cap);

/**
 * @brief Whether @p a and @p b say the same, member by member: every text
 * byte for byte and every array in order. A NULL text and an empty one are the
 * same.
 *
 * It asks nothing of the schema, so it compares definitions that no longer
 * resolve, which gdefcore_viewdef_explain() cannot. Where both resolve, that
 * is the wider sense of "the same": it writes a condition canonically. 0 for a
 * NULL argument or a `size` that is not the struct's.
 */
GDEFCORE_API int gdefcore_viewdef_same(const GDEFCORE_ViewDef * a,
    const GDEFCORE_ViewDef * b);

/**
 * @brief Whether the request's principal may run @p def: no permission is
 * named, or it is the action of a declared permission the principal holds
 * (gdefcore_access_permits(): a permission held under a condition on some
 * entity counts).
 */
GDEFCORE_API int gdefcore_viewdef_may_run(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_ViewDef * def);

/** @brief Release a resolved view. NULL is ignored. */
GDEFCORE_API void gdefcore_viewdef_resolved_destroy(
    GDEFCORE_ViewDef_Resolved * resolved);

/** @brief The explain text of @p resolved, as gdefcore_viewdef_explain()
 * writes it. */
GDEFCORE_API GDEFCORE_Result gdefcore_viewdef_explain_of(
    const GDEFCORE_ViewDef_Resolved * resolved, char ** out_text,
    size_t * out_len);

/* ---- who may write one -------------------------------------------------- */

/**
 * @brief Declare ::GDEFCORE_VIEW_EDIT and ::GDEFCORE_VIEW_UNCHECKED, once,
 * with the admin area's other permissions. Apart from
 * gdefcore_viewdef_declare(), which a save of a view calls and so must not
 * change the configuration epoch of the changeset it is in.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_view_declare_edit(
    GDEFCORE_Catalog * catalog);

/**
 * @brief Refuse a changeset that writes a view its request may not.
 *
 * The permission is ::GDEFCORE_VIEW_EDIT, asked once for the request when the
 * changeset touches a view, and then ::GDEFCORE_VIEW_UNCHECKED for a view
 * with access checks off. The refusal is one fixed sentence, whatever the
 * view holds. A view writes what a list shows to every reader who may see the
 * rows, so who may change one is a decision of its own, not implied by the
 * permission to edit a layout. Called by the apply.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_view_authorize(
    GDEFCORE_Changeset * changeset, GDEFCORE_Request * request);

/** @brief Whether the request's principal holds ::GDEFCORE_VIEW_EDIT. */
GDEFCORE_API int gdefcore_view_may_edit(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request);

/* ---- stored definitions ------------------------------------------------- */

/** @brief Declare ::GDEFCORE_VIEWDEF_TYPE, when it is not declared. */
GDEFCORE_API GDEFCORE_Result gdefcore_viewdef_declare(
    GDEFCORE_Catalog * catalog);

/**
 * @brief Stage @p def as the stored view of its name, replacing one that has
 * it. Reverse steps are saved in full and conditions canonically.
 *
 * A changeset made for a request (gdefcore_changeset_set_request()) whose
 * principal may not edit views (gdefcore_view_may_edit()) is refused before
 * anything is said about @p def. A definition that does not resolve against
 * the schema and modules as the changeset would leave them is refused with
 * the reason (gdefcore_changeset_refusal()).
 *
 * An apply checks every stored view a changeset writes the same way, however
 * it was written, refuses two views of one name (a name another view is
 * served under while only its draft is renamed counts), and refuses a type
 * change
 * that would break a stored view which resolves now. A changeset that
 * enables, disables or updates a module is not refused for a stored view.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_viewdef_stage(
    GDEFCORE_Changeset * changeset, const GDEFCORE_ViewDef * def);

/**
 * @brief Stage @p def as the stored view now called @p old_name, under the
 * name @p def has: the same entity, so its id, history, grants and schedules
 * stay. The old name is then free; what placed or linked the view by it is
 * not rewritten.
 *
 * It takes the permissions gdefcore_viewdef_stage() takes, decided before
 * anything is said about either name, and the one for checks off is decided
 * on the view being renamed. When the two names are the same it is
 * gdefcore_viewdef_stage().
 *
 * ::GDEFCORE_ERR_INVALID, with the reason in gdefcore_changeset_refusal(),
 * when @p def has an empty name, when there is no view called @p old_name, when
 * another view has the new
 * name (a view this changeset deletes has none), when the changeset already
 * writes a view of either name, or when @p def does not resolve.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_viewdef_rename(
    GDEFCORE_Changeset * changeset, const char * old_name, size_t old_len,
    const GDEFCORE_ViewDef * def);

/**
 * @brief Stage deleting the stored view called @p name (a clear of its entity:
 * gdefcore_entity_clear()). Applying it takes the type's name typed as the
 * confirmation, as a save does. Its name is then free. What placed the view
 * is not refused for this and shows nothing; running it is not found.
 *
 * It takes the permission a save takes: a changeset made for a request whose
 * principal may not edit views is refused before anything is said about
 * @p name.
 *
 * ::GDEFCORE_ERR_INVALID, with the reason in gdefcore_changeset_refusal(),
 * when there is no view of that name or the changeset already writes it.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_viewdef_delete(
    GDEFCORE_Changeset * changeset, const char * name, size_t name_len);

/**
 * @brief The operators a condition may use on a field of storage type
 * @p field_type (a ::GDEFSTOR_FieldType), one name each, NUL-terminated, in a
 * static array. The same rule the condition validator applies.
 */
GDEFCORE_API const char * const * gdefcore_view_operators(int field_type,
    size_t * out_count);

/**
 * @brief The stored view called @p name. ::GDEFCORE_ERR_INVALID when there is
 * none, or what is stored is not a definition. Free with
 * gdefcore_viewdef_def_free().
 */
GDEFCORE_API GDEFCORE_Result gdefcore_viewdef_get(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, GDEFCORE_ViewDef ** out_def);

/** @brief Release a definition gdefcore_viewdef_get() made. NULL is
 * ignored. */
GDEFCORE_API void gdefcore_viewdef_def_free(GDEFCORE_ViewDef * def);

/** @brief The names of the stored views, in byte order. Free with
 * gdefcore_viewdef_names_free(). */
GDEFCORE_API GDEFCORE_Result gdefcore_viewdef_names(
    GDEFCORE_Catalog * catalog, char *** out_names, size_t * out_count);

/** @brief Release what gdefcore_viewdef_names() made. */
GDEFCORE_API void gdefcore_viewdef_names_free(GDEFCORE_Catalog * catalog,
    char ** names, size_t count);

/** @brief Read the stored view @p name and resolve it, as
 * gdefcore_viewdef_validate() checks one. */
GDEFCORE_API GDEFCORE_Result gdefcore_viewdef_resolve(
    GDEFCORE_Catalog * catalog, const char * name, size_t name_len,
    GDEFCORE_ViewDef_Resolved ** out, char * why, size_t why_cap);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_VIEWDEF_H */
