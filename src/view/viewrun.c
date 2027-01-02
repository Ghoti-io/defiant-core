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
 * A view run (viewrun.h): prepare, the one data statement, what the callbacks
 * take out, the budgets, then the page (its render key, the cache, and on a
 * miss the personal values opened, the draw, the key again and the put) or the
 * file (the personal values opened and written out).
 */

#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/negotiate.h>
#include <ghoti.io/defiant-core/settings.h>
#include <ghoti.io/defiant-core/subject.h>
#include <ghoti.io/defiant-core/viewrun.h>

#include <ghoti.io/security/secret.h>

#include <stdio.h>
#include <string.h>

#include "../entity/entity_internal.h"
#include "../language/language_internal.h"
#include "../render/viewdraw.h"
#include "view_module.h"
#include "viewdef_query.h"
#include "viewexport.h"

static const char kOverBudget[] =
    "The view returns more rows than the site allows in one run.";
static const char kResultTooLarge[] =
    "The view's result is more than a template can be given.";
static const char kRunTooLarge[] =
    "The view needs more than one run holds.";
static const char kPageCut[] =
    "The view's page is more than its template has the budget to draw.";

static GDEFCORE_Result refuse(GDEFCORE_ViewRun_Result * out, int kind,
    const char * text) {
  out->refusal = kind;
  (void)snprintf(out->refusal_text, sizeof out->refusal_text, "%s", text);
  return kind == GDEFCORE_VIEWRUN_NOT_FOUND ||
                 kind == GDEFCORE_VIEWRUN_BAD_ARGUMENT ||
                 kind == GDEFCORE_VIEWRUN_TEMPLATE_FAILED
             ? GDEFCORE_ERR_INVALID
             : GDEFCORE_ERR_LIMIT;
}

/* Every reason a reader is shown nothing gives this one answer. */
static GDEFCORE_Result not_found(GDEFCORE_ViewRun_Result * out) {
  return refuse(out, GDEFCORE_VIEWRUN_NOT_FOUND, "");
}

void gdefcore_viewrun_result_free(GDEFCORE_Catalog * catalog,
    GDEFCORE_ViewRun_Result * result) {
  size_t size;
  if (result == NULL || result->size != sizeof *result) {
    return;
  }
  size = result->size;
  if (result->body != NULL) {
    /* A page can hold a person's plaintext. */
    gsec_wipe(result->body, result->body_len);
    gdefcore_text_free(catalog, result->body);
  }
  if (result->key != NULL) {
    gdefcore_text_free(catalog, result->key);
  }
  memset(result, 0, sizeof *result);
  result->size = size;
}

/* ---- the row budget ------------------------------------------------------ */

/* The site's row budget: a number of at least 1, its fraction dropped, one
 * past 64 bits the largest there is. */
static GDEFCORE_Result site_budget(GDEFCORE_Catalog * catalog,
    uint64_t * out) {
  char * text = NULL;
  size_t len = 0;
  size_t i;
  uint64_t value = 0;
  GDEFCORE_Result rc = gdefcore_settings_get(catalog,
      GDEFCORE_SETTING_VIEW_ROW_BUDGET,
      strlen(GDEFCORE_SETTING_VIEW_ROW_BUDGET), &text, &len, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  for (i = 0; i < len && text[i] >= '0' && text[i] <= '9'; i++) {
    const unsigned digit = (unsigned)(text[i] - '0');
    value = value > (UINT64_MAX - digit) / 10 ? UINT64_MAX
                                              : value * 10 + digit;
  }
  /* The store reads 0 as no budget, so what is not at least 1 fails. */
  if (value == 0 || (i < len && text[i] != '.')) {
    rc = GDEFCORE_ERR_CORRUPT;
  } else {
    *out = value;
  }
  gdefcore_text_free(catalog, text);
  return rc;
}

/* The host's budgets at one step of a run. */
static GDEFCORE_Result host_budgets(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_ViewDef * def, int after,
    uint64_t rows, GDEFCORE_ViewRun_Result * out) {
  GDEFCORE_Host * host = gdefcore_catalog_host(catalog);
  const GDEFCORE_ViewRun_Budget * budget;
  size_t i;
  for (i = 0; (budget = gdefcore_module_view_budget(host, i)) != NULL; i++) {
    GDEFCORE_ViewRun_BudgetFn fn = after ? budget->after : budget->before;
    char why[GDEFCORE_VIEWRUN_REFUSAL_MAX];
    GDEFCORE_Result rc;
    if (fn == NULL) {
      continue;
    }
    why[0] = '\0';
    rc = fn(budget->user, request, def->name, def->name_len, rows, why,
        sizeof why);
    why[sizeof why - 1] = '\0';
    if (rc == GDEFCORE_ERR_LIMIT) {
      return refuse(out, GDEFCORE_VIEWRUN_OVER_BUDGET,
          why[0] != '\0' ? why : kOverBudget);
    }
    if (rc != GDEFCORE_OK) {
      return rc;
    }
  }
  return GDEFCORE_OK;
}

/* ---- the page ------------------------------------------------------------ */

/* A subject erased while the page was being made has purged the cache before
 * the page was in it. Erasure destroys the key before it purges, so a subject
 * that is not erased here purges this page itself. */
static void drop_erased(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, GDEFCORE_FragmentCache * cache) {
  GDEFCORE_Subjects * subjects = gdefcore_catalog_subjects(catalog);
  const char * subject = NULL;
  size_t len = 0;
  size_t i;
  if (subjects == NULL) {
    return;
  }
  for (i = 0; gdefcore_request_subject_at(request, i, &subject, &len); i++) {
    int erased = 0;
    /* One that cannot be told is taken out too. */
    if (gdefcore_subject_erased(subjects, subject, len, &erased) !=
            GDEFCORE_OK ||
        erased) {
      (void)gdefcore_fragment_purge_subject(cache, subject, len, NULL);
    }
  }
}

static GDEFCORE_Result kept_page(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, GDEFCORE_FragmentCache * cache,
    GDEFCORE_ViewRun_Result * out, int * found) {
  char * bytes = NULL;
  size_t len = 0;
  GDEFCORE_Result rc = gdefcore_fragment_get_recording(cache, request,
      out->key, out->key_len, &bytes, &len, found);
  if (rc != GDEFCORE_OK || !*found) {
    return rc;
  }
  rc = gdefcore_text_dup(catalog, bytes, len, &out->body);
  if (rc == GDEFCORE_OK) {
    out->body_len = len;
  }
  gsec_wipe(bytes, len);
  gdefcore_fragment_free(cache, bytes);
  return rc;
}

static GDEFCORE_Result page(GDEFCORE_Catalog * catalog,
    const VdQuery * query, VdRows * rows,
    GDEFCORE_FragmentCache * cache, GDEFCORE_ViewRun_Result * out) {
  GDEFCORE_Request * request = query->request;
  int found = 0;
  int cut = 0;
  GDEFCORE_Result rc = gdefcore_viewdraw_key(catalog, query, &out->key,
      &out->key_len);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* A request that may not be cached may share its key with another state. */
  if (cache != NULL && gdefcore_request_cacheable(request)) {
    rc = kept_page(catalog, request, cache, out, &found);
    if (rc != GDEFCORE_OK || found) {
      return rc;
    }
  }
  /* Only a page that is drawn decrypts. */
  rc = gdefcore_viewdef_open(catalog, query, rows);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = gdefcore_viewdraw(catalog, query, rows, 0, &out->body, &out->body_len,
      &cut);
  if (rc == GDEFCORE_ERR_INVALID) {
    return not_found(out);
  }
  if (rc == GDEFCORE_ERR_LIMIT) {
    return refuse(out, GDEFCORE_VIEWRUN_TOO_LARGE, kResultTooLarge);
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* A page its template could not finish is not given in part. */
  if (cut) {
    return refuse(out, GDEFCORE_VIEWRUN_TOO_LARGE, kPageCut);
  }
  /* The draw can find that the page depends on who asks. */
  gdefcore_text_free(catalog, out->key);
  out->key = NULL;
  rc = gdefcore_viewdraw_key(catalog, query, &out->key, &out->key_len);
  if (rc != GDEFCORE_OK || cache == NULL) {
    return rc;
  }
  rc = gdefcore_fragment_put(cache, request, out->key, out->key_len, out->body,
      out->body_len);
  if (rc == GDEFCORE_ERR_LIMIT) {
    return GDEFCORE_OK; /* a page that may not be kept */
  }
  if (rc == GDEFCORE_OK) {
    drop_erased(catalog, request, cache);
  }
  return rc;
}

/* ---- the file ------------------------------------------------------------ */

/* The refusal of a column whose template failed: it names the column by its
 * heading, and no row and no value. */
static GDEFCORE_Result template_failed(const VdQuery * query, size_t field,
    GDEFCORE_ViewRun_Result * out) {
  const VdShown * shown = &query->view->fields[field];
  const char * heading = shown->label != NULL && shown->label[0] != '\0'
                             ? shown->label
                             : shown->path;
  char text[GDEFCORE_VIEWRUN_REFUSAL_MAX];
  /* A path can be long: cut at a character. */
  size_t n = strlen(heading);
  if (n > 160) {
    for (n = 160; n > 0 && ((unsigned char)heading[n] & 0xc0u) == 0x80u; n--) {
    }
  }
  (void)snprintf(text, sizeof text, "The template for column `%.*s` failed.",
      (int)n, heading);
  return refuse(out, GDEFCORE_VIEWRUN_TEMPLATE_FAILED, text);
}

/* A file has no render key and no place in a cache, and no template but those
 * its columns name. */
static GDEFCORE_Result file(GDEFCORE_Catalog * catalog, const VdQuery * query,
    VdRows * rows, GDEFCORE_ViewRun_Result * out) {
  VdValueFailure failure;
  GDEFCORE_Result rc = gdefcore_viewdef_open(catalog, query, rows);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* Nor does a fragment made around it. */
  gdefcore_request_mark_uncacheable(query->request);
  memset(&failure, 0, sizeof failure);
  rc = gdefcore_viewexport(catalog, query, rows, &out->body, &out->body_len,
      &failure);
  switch (failure.why) {
  case VD_VALUE_MISSING:
    return not_found(out);
  case VD_VALUE_FAILED:
    return template_failed(query, failure.field, out);
  case VD_VALUE_TOO_LARGE:
    return refuse(out, GDEFCORE_VIEWRUN_TOO_LARGE, kRunTooLarge);
  default:
    return rc;
  }
}

/* ---- the run ------------------------------------------------------------- */

static int result_ok(GDEFCORE_ViewRun_Result * out) {
  size_t size;
  if (out == NULL || out->size != sizeof *out) {
    return 0;
  }
  size = out->size;
  memset(out, 0, sizeof *out);
  out->size = size;
  return 1;
}

static int options_ok(const GDEFCORE_ViewRun_Options * o) {
  size_t i;
  if (o->size != sizeof *o || (o->values == NULL && o->value_count != 0) ||
      (o->sort == NULL && o->sort_len != 0) ||
      (o->actions == NULL && o->action_count != 0) ||
      (o->base_path == NULL && o->base_path_len != 0) ||
      o->value_count > GDEFCORE_VIEWDEF_MAX_ARGS * 4 ||
      o->action_count > GDEFCORE_VIEWDEF_MAX_ACTIONS) {
    return 0;
  }
  for (i = 0; i < o->action_count; i++) {
    if (o->actions[i] == NULL || o->actions[i][0] == '\0') {
      return 0;
    }
  }
  /* A page's links add their own query to it. */
  if (o->base_path_len != 0 &&
      (!gdefcore_language_path_relative(o->base_path, o->base_path_len) ||
          memchr(o->base_path, '?', o->base_path_len) != NULL ||
          memchr(o->base_path, '#', o->base_path_len) != NULL)) {
    return 0;
  }
  for (i = 0; i < o->value_count; i++) {
    const GDEFCORE_ViewRun_Value * v = &o->values[i];
    if (v->size != sizeof *v || (v->name == NULL && v->name_len != 0) ||
        (v->value == NULL && v->value_len != 0)) {
      return 0;
    }
  }
  return 1;
}

static GDEFCORE_Result run(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_ViewDef * def,
    const GDEFCORE_ViewRun_Options * options, GDEFCORE_ViewRun_Result * out) {
  GDEFCORE_Chain chain;
  VdValue values[GDEFCORE_VIEWDEF_MAX_ARGS * 4];
  VdRequest q;
  VdQuery * query = NULL;
  VdRows * rows = NULL;
  GDEFSTOR_NestedResult * result = NULL;
  GDEFSTOR_Result stored;
  char why[400];
  uint64_t budget = 0;
  const int exporting = gdefcore_viewdef_exports(def, options->as_page);
  size_t fetched = 0;
  size_t i;
  GDEFCORE_Result rc = gdefcore_lang_chain(catalog, request, NULL, 0, &chain);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  memset(&q, 0, sizeof q);
  for (i = 0; i < options->value_count; i++) {
    values[i].name = options->values[i].name;
    values[i].name_len = options->values[i].name_len;
    values[i].value = options->values[i].value;
    values[i].value_len = options->values[i].value_len;
  }
  q.values = values;
  q.value_count = options->value_count;
  q.subjects = gdefcore_catalog_subjects(catalog);
  q.sort = options->sort;
  q.sort_len = options->sort_len;
  q.page = options->page;
  q.cap = options->list_cap;
  q.languages = chain.tags;
  q.language_count = chain.n;
  q.request = request;
  q.actions = options->actions;
  q.action_count = options->action_count;
  q.as_page = options->as_page;
  q.keep_bad = 1;

  /* The first budget is the site's, which the store holds the query to. */
  rc = site_budget(catalog, &budget);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (options->row_budget != 0 && options->row_budget < budget) {
    budget = options->row_budget;
  }
  /* A file cannot say it was cut: only a cap the definition or the caller
   * states cuts a list, and the budget refuses the rest. */
  if (exporting) {
    q.default_cap = budget;
  }

  /* The view's permission is decided in here, before anything that can
   * answer a limit. */
  why[0] = '\0';
  rc = gdefcore_viewdef_prepare(catalog, def, &q, &query, why, sizeof why);
  if (rc == GDEFCORE_ERR_INVALID) {
    return not_found(out);
  }
  if (rc == GDEFCORE_ERR_LIMIT) {
    return refuse(out, GDEFCORE_VIEWRUN_TOO_LARGE, why);
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }

  query->fuel = options->fuel;
  query->base_path = options->base_path;
  query->base_path_len = options->base_path_len;
  query->query.row_budget = budget;
  query->row_budget = budget;
  rc = host_budgets(catalog, request, def, 0, 0, out);
  if (rc == GDEFCORE_OK) {
    stored = gdefstor_nested_query(catalog->store,
        (const char *)catalog->tenant, catalog->tenant_len, &query->query,
        &result);
    if (stored == GDEFSTOR_ERR_BUDGET) {
      rc = refuse(out, GDEFCORE_VIEWRUN_OVER_BUDGET, kOverBudget);
    } else if (stored == GDEFSTOR_ERR_LIMIT) {
      rc = refuse(out, GDEFCORE_VIEWRUN_TOO_LARGE,
          gdefcore_viewdef_limit_reason(catalog, def, &q));
    } else {
      rc = gdefcore_ent_map(stored);
    }
  }
  if (rc == GDEFCORE_OK) {
    fetched = gdefstor_nested_result_rows(result);
    rc = gdefcore_viewdef_fetched(catalog, query, result, &rows);
  }
  if (rc == GDEFCORE_OK) {
    rc = host_budgets(catalog, request, def, 1, fetched, out);
  }
  if (rc == GDEFCORE_OK) {
    for (i = 0; i < rows->count; i++) {
      out->rows += rows->rows[i].node == 0;
    }
    out->total = rows->has_total ? rows->total : out->rows;
    if (query->exporting) {
      out->format = query->view->format;
      if (query->bad_arg == 0) {
        rc = file(catalog, query, rows, out);
      }
    } else {
      out->format = GDEFCORE_VIEWRUN_PAGE;
      /* A page that says a value is wrong is not one to keep. */
      if (query->bad_arg != 0) {
        gdefcore_request_mark_uncacheable(request);
      }
      rc = page(catalog, query, rows,
          query->bad_arg != 0 ? NULL : options->cache, out);
    }
  }
  if (rc == GDEFCORE_OK && query->bad_arg != 0) {
    char text[GDEFCORE_VIEWRUN_REFUSAL_MAX];
    (void)snprintf(text, sizeof text,
        "The value given for `%s` cannot be used.",
        query->view->args[query->bad_arg - 1].name);
    /* The page is given to be shown, never to be kept. */
    gdefcore_text_free(catalog, out->key);
    out->key = NULL;
    out->key_len = 0;
    rc = refuse(out, GDEFCORE_VIEWRUN_BAD_ARGUMENT, text);
  }
  /* A limit found past the permission is the run's, whoever found it. */
  if (rc == GDEFCORE_ERR_LIMIT &&
      out->refusal == GDEFCORE_VIEWRUN_REFUSED_NONE) {
    (void)refuse(out, GDEFCORE_VIEWRUN_TOO_LARGE, kRunTooLarge);
  }
  gdefcore_viewdef_rows_free(catalog, rows);
  gdefcore_viewdef_query_free(query);
  if (rc != GDEFCORE_OK && out->refusal != GDEFCORE_VIEWRUN_BAD_ARGUMENT) {
    const int refusal = out->refusal;
    char text[GDEFCORE_VIEWRUN_REFUSAL_MAX];
    memcpy(text, out->refusal_text, sizeof text);
    gdefcore_viewrun_result_free(catalog, out);
    out->refusal = refusal;
    memcpy(out->refusal_text, text, sizeof text);
  }
  return rc;
}

static const GDEFCORE_ViewRun_Options kNoOptions = {
    sizeof(GDEFCORE_ViewRun_Options), NULL, 0, NULL, 0, 0, 0, 0, NULL, 0,
    NULL, 0, NULL, 0, 0};

GDEFCORE_Result gdefcore_viewrun_def(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_ViewDef * def,
    const GDEFCORE_ViewRun_Options * options, GDEFCORE_ViewRun_Result * out) {
  if (options == NULL) {
    options = &kNoOptions;
  }
  if (!result_ok(out) || catalog == NULL || request == NULL || def == NULL ||
      def->size != sizeof *def || !options_ok(options)) {
    return GDEFCORE_ERR_INVALID;
  }
  return run(catalog, request, def, options, out);
}

GDEFCORE_Result gdefcore_viewrun(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * name, size_t name_len,
    const GDEFCORE_ViewRun_Options * options, GDEFCORE_ViewRun_Result * out) {
  GDEFCORE_ViewDef * def = NULL;
  GDEFCORE_Result rc;
  if (options == NULL) {
    options = &kNoOptions;
  }
  if (!result_ok(out) || catalog == NULL || request == NULL || name == NULL ||
      !options_ok(options)) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_viewdef_published(catalog, name, name_len, &def);
  if (rc == GDEFCORE_ERR_INVALID) {
    return not_found(out);
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = run(catalog, request, def, options, out);
  gdefcore_viewdef_def_free(def);
  return rc;
}
