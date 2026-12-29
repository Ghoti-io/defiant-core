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
 * Language tags, the site's declared list and the order a read falls back
 * through. See language.h.
 */

#include <ghoti.io/defiant-core/macros.h>

#include "language_internal.h"

#include <ghoti.io/defiant-core/settings.h>

#include <stdio.h>
#include <string.h>

static const char kDefault[] = "en";

static int is_alpha(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static char lower(char c) {
  return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static char upper(char c) {
  return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
}

int gdefcore_lang_canon(const char * tag, size_t len,
    char out[GDEFCORE_LANGUAGE_TAG_SIZE], size_t * out_len) {
  char buf[GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t start = 0;
  size_t i;
  int singleton = 0;
  if (tag == NULL || len == 0 || len > GDEFCORE_LANGUAGE_TAG_MAX ||
      !is_alpha(tag[0])) {
    return 0;
  }
  for (i = 0; i <= len; i++) {
    size_t n;
    size_t k;
    if (i < len && tag[i] != '-') {
      if (!is_alpha(tag[i]) && !(tag[i] >= '0' && tag[i] <= '9')) {
        return 0;
      }
      continue;
    }
    n = i - start;
    if (n == 0 || n > 8) {
      return 0;
    }
    for (k = start; k < i; k++) {
      buf[k] = lower(tag[k]);
    }
    /* RFC 5646, 2.1.1: a region is upper case and a script title case, but
     * not in first place and not after a single-character subtag. */
    if (start > 0 && !singleton) {
      if (n == 2) {
        buf[start] = upper(buf[start]);
        buf[start + 1] = upper(buf[start + 1]);
      } else if (n == 4) {
        buf[start] = upper(buf[start]);
      }
    }
    singleton |= n == 1;
    if (i < len) {
      buf[i] = '-';
    }
    start = i + 1;
  }
  buf[len] = '\0';
  memcpy(out, buf, len + 1);
  if (out_len != NULL) {
    *out_len = len;
  }
  return 1;
}

GDEFCORE_Result gdefcore_language_tag(const char * tag, size_t len,
    char out[GDEFCORE_LANGUAGE_TAG_SIZE], size_t * out_len) {
  if (out == NULL || !gdefcore_lang_canon(tag, len, out, out_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  return GDEFCORE_OK;
}

static int is_space(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* Whether the space-separated @p list holds exactly @p tag. */
static int list_has(const char * list, size_t len, const char * tag,
    size_t tag_len) {
  size_t at = 0;
  while (at < len) {
    size_t end = at;
    while (end < len && list[end] != ' ') {
      end += 1;
    }
    if (end - at == tag_len && memcmp(list + at, tag, tag_len) == 0) {
      return 1;
    }
    at = end + 1;
  }
  return 0;
}

int gdefcore_lang_list(const char * in, size_t len,
    char out[GDEFCORE_LANGUAGE_LIST_SIZE], size_t * out_len, char * why,
    size_t why_cap) {
  size_t at = 0;
  size_t n = 0;
  size_t count = 0;
  out[0] = '\0';
  while (at < len) {
    char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
    size_t tag_len = 0;
    size_t end;
    size_t subtags = 1;
    size_t i;
    if (is_space(in[at])) {
      at += 1;
      continue;
    }
    for (end = at; end < len && !is_space(in[end]); end++) {
      subtags += in[end] == '-' ? 1u : 0u;
    }
    if (!gdefcore_lang_canon(in + at, end - at, tag, &tag_len)) {
      size_t shown = end - at > 64 ? 64 : end - at;
      char safe[65];
      for (i = 0; i < shown; i++) {
        safe[i] = (unsigned char)in[at + i] < 0x20 ||
                          (unsigned char)in[at + i] >= 0x7f
                      ? '?'
                      : in[at + i];
      }
      safe[shown] = '\0';
      snprintf(why, why_cap, "\"%s\" is not a language tag", safe);
      return 0;
    }
    if (subtags > GDEFCORE_LANGUAGE_SUBTAGS_MAX) {
      snprintf(why, why_cap, "\"%s\" has more than %d subtags", tag,
          GDEFCORE_LANGUAGE_SUBTAGS_MAX);
      return 0;
    }
    if (list_has(out, n, tag, tag_len)) {
      snprintf(why, why_cap, "\"%s\" is listed twice", tag);
      return 0;
    }
    if (count == GDEFCORE_LANGUAGES_MAX) {
      snprintf(why, why_cap, "\"%s\" is past the %d languages a site may have",
          tag, GDEFCORE_LANGUAGES_MAX);
      return 0;
    }
    if (n > 0) {
      out[n++] = ' ';
    }
    memcpy(out + n, tag, tag_len);
    n += tag_len;
    out[n] = '\0';
    count += 1;
    at = end;
  }
  if (count == 0) {
    snprintf(why, why_cap, "needs at least one language tag");
    return 0;
  }
  *out_len = n;
  return 1;
}

/* The declaration in force, into @p out. A stored value that cannot be read
 * as one reads as the default. */
GDEFCORE_Result gdefcore_lang_declared(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, char out[GDEFCORE_LANGUAGE_LIST_SIZE],
    size_t * out_len) {
  char why[128];
  char * value = NULL;
  size_t len = 0;
  uint64_t epoch = 0;
  int have_epoch = 0;
  GDEFCORE_Result rc;
  if (request != NULL) {
    const char * kept;
    size_t kept_len = 0;
    rc = gdefcore_epoch(catalog, &epoch);
    if (rc == GDEFCORE_ERR_OOM) {
      return rc;
    }
    have_epoch = rc == GDEFCORE_OK;
    kept = have_epoch ? gdefcore_request_declared(request, catalog, epoch,
                            &kept_len)
                      : NULL;
    if (kept != NULL && kept_len < GDEFCORE_LANGUAGE_LIST_SIZE) {
      memcpy(out, kept, kept_len + 1);
      *out_len = kept_len;
      return GDEFCORE_OK;
    }
  }
  rc = gdefcore_settings_get(catalog, GDEFCORE_SETTING_LANGUAGES,
      sizeof GDEFCORE_SETTING_LANGUAGES - 1, &value, &len, NULL);
  /* The default stands for a value that is not there (INVALID) or does not
   * parse. Any other failure is the caller's: a default kept on the request
   * would outlive it. */
  if (rc != GDEFCORE_OK && rc != GDEFCORE_ERR_INVALID) {
    return rc;
  }
  if (rc != GDEFCORE_OK ||
      !gdefcore_lang_list(value, len, out, out_len, why, sizeof why)) {
    memcpy(out, kDefault, sizeof kDefault);
    *out_len = sizeof kDefault - 1;
  }
  gdefcore_text_free(catalog, value);
  if (have_epoch) {
    gdefcore_request_keep_declared(request, catalog, epoch, out, *out_len);
  }
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_language_declared(GDEFCORE_Catalog * catalog,
    char out[GDEFCORE_LANGUAGE_LIST_SIZE], size_t * out_len) {
  if (catalog == NULL || out == NULL || out_len == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  return gdefcore_lang_declared(catalog, NULL, out, out_len);
}

GDEFCORE_Result gdefcore_language_default(GDEFCORE_Catalog * catalog,
    char out[GDEFCORE_LANGUAGE_TAG_SIZE], size_t * out_len) {
  char list[GDEFCORE_LANGUAGE_LIST_SIZE];
  size_t len = 0;
  size_t n = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || out == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_lang_declared(catalog, NULL, list, &len);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  while (n < len && list[n] != ' ') {
    n += 1;
  }
  memcpy(out, list, n);
  out[n] = '\0';
  if (out_len != NULL) {
    *out_len = n;
  }
  return GDEFCORE_OK;
}

void gdefcore_lang_chain_in(const char * list, size_t len,
    GDEFCORE_Chain * out) {
  size_t n;
  n = out->asked_len;
  while (n > 0) {
    if (out->n < GDEFSTOR_QUERY_MAX_LANGUAGES &&
        list_has(list, len, out->asked, n)) {
      memcpy(out->text[out->n], out->asked, n);
      out->text[out->n][n] = '\0';
      out->tags[out->n].tag = out->text[out->n];
      out->tags[out->n].len = n;
      out->n += 1;
    }
    /* One subtag off the end, and a single-character one left there with it. */
    do {
      while (n > 0 && out->asked[n - 1] != '-') {
        n -= 1;
      }
      n = n > 0 ? n - 1 : 0;
    } while (n > 0 && (n == 1 || out->asked[n - 2] == '-'));
  }
}

GDEFCORE_Result gdefcore_lang_chain(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * lang, size_t lang_len,
    GDEFCORE_Chain * out) {
  char list[GDEFCORE_LANGUAGE_LIST_SIZE];
  size_t len = 0;
  size_t n;
  GDEFCORE_Result rc;
  out->asked_len = 0;
  out->asked[0] = '\0';
  out->n = 0;
  if (lang != NULL &&
      !gdefcore_lang_canon(lang, lang_len, out->asked, &out->asked_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_lang_declared(catalog, request, list, &len);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (lang == NULL) {
    const char * own = gdefcore_request_language(request, &n);
    if (own == NULL) {
      own = list;
      n = 0;
      while (n < len && list[n] != ' ') {
        n += 1;
      }
    }
    memcpy(out->asked, own, n);
    out->asked[n] = '\0';
    out->asked_len = n;
  }
  gdefcore_lang_chain_in(list, len, out);
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_lang_read_chain(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * lang, size_t lang_len,
    GDEFCORE_Chain * out) {
  GDEFCORE_Chain own;
  size_t i;
  int same;
  GDEFCORE_Result rc = gdefcore_lang_chain(catalog, request, lang, lang_len,
      out);
  if (rc != GDEFCORE_OK || lang == NULL || request == NULL) {
    return rc;
  }
  rc = gdefcore_lang_chain(catalog, request, NULL, 0, &own);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* The tag asked for counts as well as the chain: a type of the system's own
   * is read in it whether or not it is declared. */
  same = own.n == out->n && strcmp(own.asked, out->asked) == 0;
  for (i = 0; same && i < own.n; i++) {
    same = strcmp(own.text[i], out->text[i]) == 0;
  }
  if (!same) {
    gdefcore_request_mark_uncacheable(request);
  }
  return GDEFCORE_OK;
}
