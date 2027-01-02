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
 * @file viewrun.h
 * @brief Running a view definition: one call from a request to a page.
 * @stability free
 *
 * gdefcore_viewrun() runs the stored view of a name, its **published**
 * revision only, so unpublishing a view takes it down;
 * gdefcore_viewrun_def() runs a definition built in code. Both run the
 * definition the same way: one data statement with the reader's access rules
 * in it (viewdef.h), the access callbacks over the rows fetched, the row
 * budgets, and then, as GDEFCORE_ViewDef::format says, the draw by the
 * definition's template into an HTML fragment, or a CSV or JSON file.
 *
 * **Files.** A CSV or JSON run needs an `export` grant on the base type, with
 * access checks on or off; without one it is not found. With checks on, its
 * base rows are those the reader may both read and export. It holds every
 * match, whatever the page size and GDEFCORE_ViewRun_Options::page, and every
 * item of a list that neither the definition nor the caller caps: what does
 * not fit the row budget is refused. It has no render key and is never cached.
 * GDEFCORE_ViewRun_Options::as_page draws such a view as a page instead, which
 * needs no grant.
 *
 * - CSV is RFC 4180, a header row first, lines ending CR LF. A value that a
 *   spreadsheet would read as a formula (it starts with `=`, `+`, `-`, `@`,
 *   a tab, CR, LF, NUL, a byte order mark, or a full-width form of the first
 *   four) is quoted and begins with an added `'`. One that holds `;`, a tab,
 *   CR or LF is quoted too, and an `'` is added after such a character where
 *   what follows would be a formula to a reader that splits there.
 * - JSON is an array of objects keyed by column label, `<`, `>`, `&` and
 *   control bytes escaped.
 * - A value is its canonical text, and empty or refused is `""`. A path
 *   through lists is an array of strings in item order in JSON and one cell,
 *   its items joined by `, `, in CSV.
 * - A column that names a value template (GDEFCORE_ViewDef_Field::
 *   value_template) holds what the template prints, as plain text, which the
 *   writer guards, quotes and escapes as any value. With `value_each` the
 *   template is run for each item and the column keeps its shape; without it a
 *   list's template is given the whole list and the column is one string.
 *   Every template is run before the file is written: a file is whole or
 *   there is none.
 *
 * **Refusals.** A refused run says why in GDEFCORE_ViewRun_Result::refusal:
 *
 * - ::GDEFCORE_VIEWRUN_NOT_FOUND (::GDEFCORE_ERR_INVALID, no text): there is
 *   no such view, it is unpublished, the reader may not run it, it filters or
 *   sorts by a field the reader may read on no row, the sort is not one the
 *   view offers, it no longer resolves, or its template, or a column's value
 *   template, is gone or of another kind. These are the same answer in every byte. A value given under a name
 *   that is no argument of the view is ignored;
 * - ::GDEFCORE_VIEWRUN_BAD_ARGUMENT (::GDEFCORE_ERR_INVALID): a value that
 *   does not read as its argument's type, said only to a reader the view is
 *   not otherwise refused to. A page is drawn with no row and with its
 *   controls, so the value can be put right; a file has no body;
 * - ::GDEFCORE_VIEWRUN_OVER_BUDGET (::GDEFCORE_ERR_LIMIT): a row budget;
 * - ::GDEFCORE_VIEWRUN_TOO_LARGE (::GDEFCORE_ERR_LIMIT): the query, the
 *   result, the page, or a file's value templates (their fuel, their memory,
 *   one result over 1 MiB, or over 64 MiB of templated text) are more than one
 *   run holds: a page its template's budget stops is not given in part;
 * - ::GDEFCORE_VIEWRUN_TEMPLATE_FAILED (::GDEFCORE_ERR_INVALID): a value
 *   template failed, handled errors included, no longer validates (a module
 *   that contributed a name it reads was disabled), or a contribution it reads
 *   failed. The text names the column and no row or value.
 *
 * Nothing is cut to fit and nothing is read row by row. The view's permission
 * is decided before anything that can answer ::GDEFCORE_ERR_LIMIT.
 *
 * **The row budget** is the setting ::GDEFCORE_SETTING_VIEW_ROW_BUDGET, which
 * the site's operator changes at run time. It counts base rows and list items
 * together, before an access callback hides any. A caller's
 * GDEFCORE_ViewRun_Options::row_budget can only lower it. A host adds budgets
 * of its own with gdefcore_viewrun_add_budget(); they apply to every run,
 * with no change to any definition.
 *
 * **Lists** show at most 100 items, or the definition's cap for the list, or,
 * where given, the caller's GDEFCORE_ViewRun_Options::list_cap, which
 * replaces both, upward too.
 *
 * **Controls.** With GDEFCORE_ViewRun_Options::base_path set, a page's
 * template is given `view.nav`: addresses under that path for the previous and
 * next pages and for each offered sort, and the parts of a form for the
 * `exposed` arguments. The addresses carry only what the visitor gave of the
 * `url` and `exposed` arguments, the sort and the page; never the principal or
 * a fixed value. The stored templates draw a pager, a sort choice and that
 * form from it. Without a base path it is null and they draw none.
 *
 * **Personal values** are opened, for a page that is drawn and for a file, with the subjects
 * bound to the catalog (gdefcore_catalog_bind_subjects()), each subject
 * recorded on the request. An erased one reads ::GDEFCORE_SUBJECT_ERASED; with
 * no subjects bound the value is empty, never the ciphertext. A stored value
 * that does not open is ::GDEFCORE_ERR_CORRUPT.
 *
 * **The fragment cache** (render.h) is the caller's, and optional. A page is
 * looked for under its render key after the fetch, and kept there when it was
 * drawn. A page found records on the request the subjects the kept fragment
 * names, so a fragment composed around it is purged with it. A host that
 * binds subject keys (subject.h) also binds its cache to them
 * (gdefcore_subject_bind_cache()).
 */

#ifndef GHOTI_IO_GDEFCORE_VIEWRUN_H
#define GHOTI_IO_GDEFCORE_VIEWRUN_H

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/core.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-core/render.h>
#include <ghoti.io/defiant-core/request.h>
#include <ghoti.io/defiant-core/viewdef.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The output is a page: an HTML fragment drawn by the view's template. */
#define GDEFCORE_VIEWRUN_PAGE GDEFCORE_VIEWDEF_PAGE
/** The output is a CSV file. */
#define GDEFCORE_VIEWRUN_CSV GDEFCORE_VIEWDEF_CSV
/** The output is a JSON file. */
#define GDEFCORE_VIEWRUN_JSON GDEFCORE_VIEWDEF_JSON

/** The run was not refused. */
#define GDEFCORE_VIEWRUN_REFUSED_NONE 0
/** There is nothing here for this reader. */
#define GDEFCORE_VIEWRUN_NOT_FOUND 1
/** A row budget refuses the result. */
#define GDEFCORE_VIEWRUN_OVER_BUDGET 2
/** The query or the result is more than one run holds. */
#define GDEFCORE_VIEWRUN_TOO_LARGE 3

/** An argument's value does not read as its type. */
#define GDEFCORE_VIEWRUN_BAD_ARGUMENT 4
/** The value template of a file's column failed. */
#define GDEFCORE_VIEWRUN_TEMPLATE_FAILED 5

/** Room for a refusal's text, its NUL included. */
#define GDEFCORE_VIEWRUN_REFUSAL_MAX 256
/** Most budgets a host adds. */
#define GDEFCORE_VIEWRUN_BUDGETS_MAX 8

/** One argument's value, of a `url` or `exposed` argument. */
typedef struct GDEFCORE_ViewRun_Value {
  size_t size;        ///< `sizeof(GDEFCORE_ViewRun_Value)`.
  const char * name;  ///< The argument.
  size_t name_len;    ///< Length of @ref name.
  const char * value; ///< Its value; empty is no value.
  size_t value_len;   ///< Length of @ref value.
} GDEFCORE_ViewRun_Value;

/** What one run is asked. Zero it, set @ref size, and set what is wanted. */
typedef struct GDEFCORE_ViewRun_Options {
  size_t size; ///< `sizeof(GDEFCORE_ViewRun_Options)`.
  const GDEFCORE_ViewRun_Value * values; ///< The arguments given.
  size_t value_count;                    ///< How many in @ref values.
  const char * sort; ///< A sort's name; NULL or empty is the first offered.
  size_t sort_len;   ///< Length of @ref sort.
  uint64_t page;     ///< From 1; 0 is 1.
  /** The most items every list shows, in place of the definition's caps; 0
   * leaves those. */
  uint64_t list_cap;
  /** A row budget below the site's; 0, and a larger one, change nothing. */
  uint64_t row_budget;
  /** Actions to answer for each row beside the definition's, at most
   * ::GDEFCORE_VIEWDEF_MAX_ACTIONS together. */
  const char * const * actions;
  size_t action_count;    ///< How many in @ref actions.
  /** The site path a page's links are under, such as `/v/posts`, without a
   * language: they are written in the request's. Site-relative, with no query
   * and no fragment, else the call is wrong. NULL or empty: no controls. It is
   * part of the render key. */
  const char * base_path;
  size_t base_path_len; ///< Length of @ref base_path.
  GDEFCORE_FragmentCache * cache; ///< Where drawn pages are kept, or NULL.
  int as_page; ///< Non-zero: a page whatever the definition's format.
  /** The template's budget for its own work; copying the result into the
   * template is paid for beside it. For a file it is the budget of each call
   * of a value template, within the run's total. 0 is the library's
   * default. */
  uint64_t fuel;
} GDEFCORE_ViewRun_Options;

/** What a run gave. Set @ref size; the call sets the rest. Release what it
 * holds with gdefcore_viewrun_result_free(). */
typedef struct GDEFCORE_ViewRun_Result {
  size_t size;     ///< `sizeof(GDEFCORE_ViewRun_Result)`.
  int format;      ///< A GDEFCORE_VIEWRUN_PAGE, _CSV or _JSON.
  /** The output, or NULL on a refusal or a failure; the page of a
   * ::GDEFCORE_VIEWRUN_BAD_ARGUMENT is the exception. */
  char * body;
  size_t body_len; ///< Length of @ref body.
  uint64_t rows;   ///< Base rows in the output.
  uint64_t total;  ///< Base rows that match, on every page.
  char * key;      ///< The page's render key (access.h), or NULL.
  size_t key_len;  ///< Length of @ref key.
  int refusal;     ///< A GDEFCORE_VIEWRUN_* refusal.
  /** What a refused reader may be told, NUL-terminated; empty for
   * ::GDEFCORE_VIEWRUN_NOT_FOUND. */
  char refusal_text[GDEFCORE_VIEWRUN_REFUSAL_MAX];
} GDEFCORE_ViewRun_Result;

/**
 * @brief One step of a host's budget: whether a run of @p view may go on.
 *
 * @p rows is 0 before the query, and after it the rows fetched, base rows and
 * list items together. ::GDEFCORE_OK lets the run go on.
 * ::GDEFCORE_ERR_LIMIT refuses it as over budget, with the NUL-terminated text
 * written to @p why (at most @p why_cap bytes) or, where none is, the
 * library's own. Any other result fails the run. It is called on whichever
 * thread runs the view.
 */
typedef GDEFCORE_Result (*GDEFCORE_ViewRun_BudgetFn)(void * user,
    GDEFCORE_Request * request, const char * view, size_t view_len,
    uint64_t rows, char * why, size_t why_cap);

/** A budget a host adds. At least one function is set. */
typedef struct GDEFCORE_ViewRun_Budget {
  size_t size; ///< `sizeof(GDEFCORE_ViewRun_Budget)`.
  GDEFCORE_ViewRun_BudgetFn before; ///< Before the query, or NULL.
  GDEFCORE_ViewRun_BudgetFn after;  ///< After the fetch, or NULL.
  void * user;                      ///< Passed to both.
} GDEFCORE_ViewRun_Budget;

/**
 * @brief Add a budget to every view run of the catalogs bound to @p host
 * (gdefcore_catalog_bind_host()). It is asked after the budgets added before
 * it. Add them before any run.
 *
 * ::GDEFCORE_ERR_INVALID for a wrong `size` or no function;
 * ::GDEFCORE_ERR_LIMIT past ::GDEFCORE_VIEWRUN_BUDGETS_MAX.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_viewrun_add_budget(GDEFCORE_Host * host,
    const GDEFCORE_ViewRun_Budget * budget);

/**
 * @brief Run the published stored view called @p name for @p request, in the
 * request's language.
 *
 * @p options may be NULL for none. On ::GDEFCORE_OK @p out holds the output;
 * on a refusal it says which, and holds no output except the page of a
 * ::GDEFCORE_VIEWRUN_BAD_ARGUMENT; on any other result it holds nothing.
 * ::GDEFCORE_ERR_INVALID with GDEFCORE_ViewRun_Result::refusal
 * ::GDEFCORE_VIEWRUN_REFUSED_NONE is a wrong argument of the call.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_viewrun(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * name, size_t name_len,
    const GDEFCORE_ViewRun_Options * options, GDEFCORE_ViewRun_Result * out);

/**
 * @brief gdefcore_viewrun() of a definition built in code.
 *
 * @p def is trusted: its GDEFCORE_ViewDef::unchecked and its path rules are
 * honored. Never build one from what a request sent.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_viewrun_def(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_ViewDef * def,
    const GDEFCORE_ViewRun_Options * options, GDEFCORE_ViewRun_Result * out);

/** @brief Release what @p result holds and zero all but its `size`. NULL is
 * ignored. */
GDEFCORE_API void gdefcore_viewrun_result_free(GDEFCORE_Catalog * catalog,
    GDEFCORE_ViewRun_Result * result);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_VIEWRUN_H */
