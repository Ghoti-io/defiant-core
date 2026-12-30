/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io defiant-core.
 *
 * Ghoti.io defiant-core is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, version 3 of the License.
 *
 * Ghoti.io defiant-core is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
 * or FITNESS FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public
 * License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Ghoti.io defiant-core. If not, see
 * <https://www.gnu.org/licenses/>.
 */

/*
 * Which saved language copies the settings ask for, and one batch of the work
 * (language.h). The copies themselves are the storage's.
 */

#include <ghoti.io/defiant-core/macros.h>

#include "language_internal.h"

#include <ghoti.io/cutil/allocator.h>

#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/settings.h>
#include <ghoti.io/defiant-storage/model.h>
#include <string.h>

#include "../entity/entity_internal.h"
#include "../settings/settings_internal.h"

_Static_assert((size_t)GDEFCORE_LANGUAGES_MAX <=
                   (size_t)GDEFSTOR_COPIES_MAX_CHAINS,
    "every declared language can have its chain");

/* The chains of a declared list, as the storage takes them. */
typedef struct Wanted {
  GDEFCORE_Chain chain[GDEFCORE_LANGUAGES_MAX];
  GDEFSTOR_CopyChain set[GDEFCORE_LANGUAGES_MAX];
  size_t n;
} Wanted;

/* The distinct chains a view run could ask for: that of each language of
 * @p list, made as a run makes it. */
static void chains_of(const char * list, size_t len, Wanted * w) {
  size_t at = 0;
  w->n = 0;
  while (at < len && w->n < GDEFCORE_LANGUAGES_MAX) {
    GDEFCORE_Chain * c = &w->chain[w->n];
    size_t from;
    size_t i;
    size_t k;
    while (at < len && list[at] == ' ') {
      at += 1;
    }
    for (from = at; at < len && list[at] != ' '; at++) {
    }
    if (at == from || at - from >= sizeof c->asked) {
      continue;
    }
    memcpy(c->asked, list + from, at - from);
    c->asked[at - from] = '\0';
    c->asked_len = at - from;
    c->n = 0;
    gdefcore_lang_chain_in(list, len, c);
    for (i = 0; c->n > 0 && i < w->n; i++) {
      for (k = 0; k < c->n && w->chain[i].n == c->n &&
                  strcmp(c->text[k], w->chain[i].text[k]) == 0;
          k++) {
      }
      if (k == c->n) {
        break;
      }
    }
    if (c->n > 0 && i == w->n) {
      w->set[w->n].languages = c->tags;
      w->set[w->n].language_count = c->n;
      w->n += 1;
    }
  }
}

/* Want in @p write the chains of the declared languages @p languages (NULL:
 * the default), or none with copies off (@p copies `false`; NULL: on). */
static GDEFCORE_Result want(GDEFCORE_Catalog * catalog, GDEFSTOR_Write * write,
    const char * languages, size_t languages_len, const char * copies,
    size_t copies_len) {
  char list[GDEFCORE_LANGUAGE_LIST_SIZE];
  char why[400];
  size_t len = 0;
  Wanted * w;
  GDEFSTOR_Result rc;
  if (languages == NULL ||
      !gdefcore_lang_list(languages, languages_len, list, &len, why,
          sizeof why)) {
    len = 2;
    memcpy(list, "en", 3);
  }
  w = (Wanted *)gcu_allocator_malloc(catalog->alloc, sizeof *w);
  if (w == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  w->n = 0;
  if (copies == NULL || copies_len != 5 || memcmp(copies, "false", 5) != 0) {
    chains_of(list, len, w);
  }
  rc = gdefstor_copies_set(write, w->set, w->n);
  gcu_allocator_free(catalog->alloc, w);
  return rc == GDEFSTOR_ERR_UNSUPPORTED ? GDEFCORE_OK : gdefcore_ent_map(rc);
}

GDEFCORE_Result gdefcore_language_copies_apply(GDEFCORE_Changeset * changeset,
    GDEFSTOR_Write * write) {
  GDEFCORE_Catalog * catalog = gdefcore_changeset_catalog(changeset);
  size_t touched = gdefcore_changeset_touched_count(changeset);
  char * languages = NULL;
  char * copies = NULL;
  size_t languages_len = 0;
  size_t copies_len = 0;
  size_t i;
  GDEFCORE_Result rc;
  for (i = 0; i < touched; i++) {
    const char * id = NULL;
    size_t id_len = 0;
    const char * type = NULL;
    size_t type_len = 0;
    int op = 0;
    if (gdefcore_changeset_touched_at(changeset, i, &id, &id_len, &type,
            &type_len, &op) == GDEFCORE_OK &&
        type != NULL && type_len == sizeof GDEFCORE_SETTING_TYPE - 1 &&
        memcmp(type, GDEFCORE_SETTING_TYPE, type_len) == 0) {
      break;
    }
  }
  if (i == touched) {
    return GDEFCORE_OK;
  }
  rc = gdefcore_settings_left(changeset, GDEFCORE_SETTING_LANGUAGES,
      &languages, &languages_len);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_settings_left(changeset, GDEFCORE_SETTING_LANGUAGE_COPIES,
        &copies, &copies_len);
  }
  if (rc == GDEFCORE_OK) {
    rc = want(catalog, write, languages, languages_len, copies, copies_len);
  }
  gdefcore_text_free(catalog, languages);
  gdefcore_text_free(catalog, copies);
  return rc;
}

/* The committed value of built-in setting @p name, NULL for the default. */
static GDEFCORE_Result stored(GDEFCORE_Catalog * catalog, const char * name,
    char ** out, size_t * out_len) {
  GDEFCORE_Result rc = gdefcore_settings_get(catalog, name, strlen(name), out,
      out_len, NULL);
  if (rc == GDEFCORE_ERR_INVALID) {
    *out = NULL;
    *out_len = 0;
    return GDEFCORE_OK;
  }
  return rc;
}

/*
 * Open the backend's transaction under @p write before the settings are read.
 * gdefstor_write_begin() takes only the store's own gate: the engine's
 * transaction starts with the first call made through the write, and until
 * then another process can commit a change that the older values read here
 * would then overwrite. From this call on an engine that locks holds the
 * change back, and one that detects conflicts fails this write.
 */
static GDEFCORE_Result hold(GDEFSTOR_Write * write) {
  GDEFSTOR_Type * type = NULL;
  GDEFSTOR_Result rc = gdefstor_write_type_get(write, GDEFCORE_SETTING_TYPE,
      sizeof GDEFCORE_SETTING_TYPE - 1, &type);
  gdefstor_type_free(type);
  /* A tenant with no setting declared has no such type to read. */
  return rc == GDEFSTOR_ERR_INVALID ? GDEFCORE_OK : gdefcore_ent_map(rc);
}

GDEFCORE_Result gdefcore_language_copies_run(GDEFCORE_Catalog * catalog,
    size_t max_records, int * out_remaining) {
  GDEFSTOR_Write * write = NULL;
  char * languages = NULL;
  char * copies = NULL;
  size_t languages_len = 0;
  size_t copies_len = 0;
  GDEFSTOR_Result src;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_remaining == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_remaining = 0;
  src = gdefstor_write_begin(catalog->store, (const char *)catalog->tenant,
      catalog->tenant_len, NULL, &write);
  if (src == GDEFSTOR_ERR_BUSY) {
    *out_remaining = 1;
    return GDEFCORE_OK;
  }
  if (src != GDEFSTOR_OK) {
    return gdefcore_ent_map(src);
  }
  rc = hold(write);
  if (rc == GDEFCORE_OK) {
    rc = stored(catalog, GDEFCORE_SETTING_LANGUAGES, &languages,
        &languages_len);
  }
  if (rc == GDEFCORE_OK) {
    rc = stored(catalog, GDEFCORE_SETTING_LANGUAGE_COPIES, &copies,
        &copies_len);
  }
  if (rc == GDEFCORE_OK) {
    rc = want(catalog, write, languages, languages_len, copies, copies_len);
  }
  gdefcore_text_free(catalog, languages);
  gdefcore_text_free(catalog, copies);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_map(gdefstor_write_commit(write));
  } else {
    gdefstor_write_abort(write);
  }
  if (rc == GDEFCORE_OK) {
    src = gdefstor_copies_build(catalog->store, (const char *)catalog->tenant,
        catalog->tenant_len,
        max_records == 0 ? GDEFCORE_LANGUAGE_COPIES_BATCH : max_records,
        out_remaining);
    if (src != GDEFSTOR_ERR_UNSUPPORTED) {
      rc = gdefcore_ent_map(src);
    }
  }
  if (rc == GDEFCORE_ERR_BUSY) {
    *out_remaining = 1;
    rc = GDEFCORE_OK;
  }
  return rc;
}

GDEFCORE_Result gdefcore_language_copies_state(GDEFCORE_Catalog * catalog,
    GDEFCORE_Language_Copy_Fn fn, void * user) {
  GDEFSTOR_CopyList * list = NULL;
  GDEFSTOR_Result src;
  size_t n;
  size_t i;
  if (catalog == NULL || fn == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  src = gdefstor_copies_state(catalog->store, (const char *)catalog->tenant,
      catalog->tenant_len, &list);
  if (src == GDEFSTOR_ERR_UNSUPPORTED) {
    return GDEFCORE_OK;
  }
  n = src == GDEFSTOR_OK ? gdefstor_copies_count(list) : 0;
  for (i = 0; src == GDEFSTOR_OK && i < n; i++) {
    GDEFCORE_Language_Copy c;
    memset(&c, 0, sizeof c);
    src = gdefstor_copies_entry(list, i, &c.type, &c.type_len, &c.chain,
        &c.chain_len, &c.ready);
    if (src == GDEFSTOR_OK) {
      fn(user, &c);
    }
  }
  gdefstor_copies_free(list);
  return gdefcore_ent_map(src);
}
