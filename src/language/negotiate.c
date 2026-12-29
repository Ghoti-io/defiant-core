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
 * @file negotiate.c
 *
 * Choosing a request's language (negotiate.h): the methods, the settings that
 * list and rename them, and what a language's prefix may not collide with.
 */

#include "language_internal.h"
#include "../entity/entity_internal.h"
#include "../request/request_internal.h"

#include <ghoti.io/defiant-core/account.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-core/negotiate.h>
#include <ghoti.io/defiant-core/settings.h>

#include <stdio.h>
#include <string.h>

static const char * const kExcluded[] = {"admin", "login", "logout",
    "language", "account", "assets", "files", "alive", "ready", "defiant.js",
    "defiant.css"};

/* Public views are served under it, so a prefix of that name would make two
 * meanings of one path. */
static const char kViews[] = "v";

static int span_eq(const char * a, size_t an, const char * b, size_t bn) {
  return an == bn && (an == 0 || memcmp(a, b, an) == 0);
}

static char lower(char c) {
  return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static int ieq(const char * a, size_t an, const char * b, size_t bn) {
  size_t i;
  if (an != bn) {
    return 0;
  }
  for (i = 0; i < an; i++) {
    if (lower(a[i]) != lower(b[i])) {
      return 0;
    }
  }
  return 1;
}

static int is_space(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* The next word of a space-separated text from *at, or 0 at the end. */
static int next_word(const char * s, size_t n, size_t * at, const char ** word,
    size_t * len) {
  size_t i = *at;
  size_t end;
  while (i < n && is_space(s[i])) {
    i += 1;
  }
  if (i >= n) {
    *at = n;
    return 0;
  }
  for (end = i; end < n && !is_space(s[end]); end++) {
  }
  *word = s + i;
  *len = end - i;
  *at = end;
  return 1;
}

/* @p in as a sentence may show it: at most 64 bytes, none of them a control. */
static void shown(const char * in, size_t len, char out[65]) {
  size_t i;
  size_t n = len > 64 ? 64 : len;
  for (i = 0; i < n; i++) {
    out[i] = (unsigned char)in[i] < 0x20 || (unsigned char)in[i] >= 0x7f
                 ? '?'
                 : in[i];
  }
  out[n] = '\0';
}

/* ---- paths -------------------------------------------------------------------- */

int gdefcore_language_path_relative(const char * path, size_t len) {
  size_t i;
  if (path == NULL || len == 0 || path[0] != '/' ||
      (len > 1 && path[1] == '/')) {
    return 0;
  }
  for (i = 0; i < len; i++) {
    unsigned char c = (unsigned char)path[i];
    if (c <= 0x20 || c == 0x7f || c == '\\') {
      return 0;
    }
  }
  return 1;
}

size_t gdefcore_language_excluded_count(void) {
  return sizeof kExcluded / sizeof kExcluded[0];
}

const char * gdefcore_language_excluded_at(size_t index) {
  return index < gdefcore_language_excluded_count() ? kExcluded[index] : NULL;
}

/* The first segment of @p path, with or without its leading slashes. */
static void first_segment(const char * path, size_t len, const char ** seg,
    size_t * seg_len) {
  size_t at = 0;
  size_t end;
  while (at < len && path[at] == '/') {
    at += 1;
  }
  for (end = at; end < len && path[end] != '/' && path[end] != '?' &&
                 path[end] != '#';
      end++) {
  }
  *seg = len == 0 ? "" : path + at;
  *seg_len = end - at;
}

static int excluded_segment(const char * seg, size_t len) {
  size_t i;
  for (i = 0; i < gdefcore_language_excluded_count(); i++) {
    if (span_eq(seg, len, kExcluded[i], strlen(kExcluded[i]))) {
      return 1;
    }
  }
  return 0;
}

int gdefcore_language_path_excluded(const char * path, size_t len) {
  const char * seg;
  size_t n;
  if (path == NULL) {
    return 0;
  }
  first_segment(path, len, &seg, &n);
  return excluded_segment(seg, n);
}

int gdefcore_language_segment_reserved(const char * segment, size_t len) {
  if (segment == NULL) {
    return 0;
  }
  return excluded_segment(segment, len) ||
         span_eq(segment, len, kViews, sizeof kViews - 1);
}

/* ---- the lists the settings hold ---------------------------------------------- */

static int prefix_text_ok(const char * s, size_t n) {
  size_t i;
  if (n == 0 || n > GDEFCORE_LANGUAGE_PREFIX_MAX) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') ||
            s[i] == '-')) {
      return 0;
    }
  }
  return 1;
}

/* One `tag=prefix` pair of a canonical list, from *at. */
static int next_pair(const char * s, size_t n, size_t * at, const char ** tag,
    size_t * tag_len, const char ** prefix, size_t * prefix_len) {
  const char * word;
  size_t len;
  size_t eq;
  if (!next_word(s, n, at, &word, &len)) {
    return 0;
  }
  for (eq = 0; eq < len && word[eq] != '='; eq++) {
  }
  *tag = word;
  *tag_len = eq;
  *prefix = eq < len ? word + eq + 1 : word + len;
  *prefix_len = eq < len ? len - eq - 1 : 0;
  return 1;
}

int gdefcore_lang_prefix_list(const char * in, size_t len,
    char out[GDEFCORE_LANGUAGE_PREFIXES_SIZE], size_t * out_len, char * why,
    size_t why_cap) {
  size_t at = 0;
  size_t n = 0;
  size_t pairs = 0;
  const char * word;
  size_t word_len;
  out[0] = '\0';
  while (next_word(in, len, &at, &word, &word_len)) {
    char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
    size_t tag_len = 0;
    char safe[65];
    size_t eq;
    const char * prefix;
    size_t prefix_len;
    size_t seen = 0;
    const char * other_tag;
    size_t other_tag_len;
    const char * other;
    size_t other_len;
    shown(word, word_len, safe);
    for (eq = 0; eq < word_len && word[eq] != '='; eq++) {
    }
    if (eq == word_len ||
        !gdefcore_lang_canon(word, eq, tag, &tag_len)) {
      snprintf(why, why_cap, "\"%s\" is not a tag=prefix pair", safe);
      return 0;
    }
    prefix = word + eq + 1;
    prefix_len = word_len - eq - 1;
    if (!prefix_text_ok(prefix, prefix_len)) {
      snprintf(why, why_cap,
          "\"%s\": a prefix is 1 to %d lower-case letters, digits and hyphens",
          safe, GDEFCORE_LANGUAGE_PREFIX_MAX);
      return 0;
    }
    while (next_pair(out, n, &seen, &other_tag, &other_tag_len, &other,
        &other_len)) {
      if (span_eq(other_tag, other_tag_len, tag, tag_len)) {
        snprintf(why, why_cap, "\"%s\" is given two prefixes", tag);
        return 0;
      }
      if (span_eq(other, other_len, prefix, prefix_len)) {
        snprintf(why, why_cap, "two languages are given the prefix \"%.*s\"",
            (int)prefix_len, prefix);
        return 0;
      }
    }
    if (pairs == GDEFCORE_LANGUAGES_MAX) {
      snprintf(why, why_cap, "there are more than %d pairs",
          GDEFCORE_LANGUAGES_MAX);
      return 0;
    }
    if (n > 0) {
      out[n++] = ' ';
    }
    memcpy(out + n, tag, tag_len);
    n += tag_len;
    out[n++] = '=';
    memcpy(out + n, prefix, prefix_len);
    n += prefix_len;
    out[n] = '\0';
    pairs += 1;
  }
  *out_len = n;
  return 1;
}

/* A module's or the host program's method: `<module>.<name>`. */
int gdefcore_lang_method_name_shape(const char * s, size_t n) {
  size_t i;
  size_t dot = 0;
  if (n == 0 || n > GDEFCORE_LANGUAGE_METHOD_NAME_MAX) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    if (s[i] == '.') {
      if (i == 0 || i + 1 == n || s[i - 1] == '.') {
        return 0;
      }
      dot += 1;
    } else if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') ||
                   s[i] == '_' || s[i] == '-')) {
      return 0;
    }
  }
  return dot > 0;
}

static const GDEFCORE_Language_Method * find_builtin(const char * name,
    size_t len);

int gdefcore_lang_method_list(const char * in, size_t len,
    char out[GDEFCORE_LANGUAGE_METHODS_SIZE], size_t * out_len, char * why,
    size_t why_cap) {
  size_t at = 0;
  size_t n = 0;
  size_t count = 0;
  const char * word;
  size_t word_len;
  out[0] = '\0';
  while (next_word(in, len, &at, &word, &word_len)) {
    char safe[65];
    size_t seen = 0;
    const char * other;
    size_t other_len;
    shown(word, word_len, safe);
    if (!gdefcore_lang_method_name_shape(word, word_len) ||
        (word_len > 5 && memcmp(word, "core.", 5) == 0 &&
            find_builtin(word, word_len) == NULL)) {
      snprintf(why, why_cap, "there is no method called \"%s\"", safe);
      return 0;
    }
    while (next_word(out, n, &seen, &other, &other_len)) {
      if (span_eq(other, other_len, word, word_len)) {
        snprintf(why, why_cap, "\"%s\" is listed twice", safe);
        return 0;
      }
    }
    if (count == GDEFCORE_LANGUAGE_METHODS_MAX) {
      snprintf(why, why_cap, "there are more than %d methods",
          GDEFCORE_LANGUAGE_METHODS_MAX);
      return 0;
    }
    if (n > 0) {
      out[n++] = ' ';
    }
    memcpy(out + n, word, word_len);
    n += word_len;
    out[n] = '\0';
    count += 1;
  }
  *out_len = n;
  return 1;
}

/* The prefix of the declared language @p tag: its pair's, or the tag in lower
 * case. */
static void prefix_of(const char * pairs, size_t pairs_len, const char * tag,
    size_t tag_len, char out[GDEFCORE_LANGUAGE_PREFIX_MAX + 1],
    size_t * out_len) {
  size_t at = 0;
  const char * other_tag;
  size_t other_tag_len;
  const char * prefix;
  size_t prefix_len;
  size_t i;
  while (next_pair(pairs, pairs_len, &at, &other_tag, &other_tag_len, &prefix,
      &prefix_len)) {
    if (span_eq(other_tag, other_tag_len, tag, tag_len) &&
        prefix_len <= GDEFCORE_LANGUAGE_PREFIX_MAX) {
      memcpy(out, prefix, prefix_len);
      out[prefix_len] = '\0';
      *out_len = prefix_len;
      return;
    }
  }
  for (i = 0; i < tag_len && i < GDEFCORE_LANGUAGE_PREFIX_MAX; i++) {
    out[i] = lower(tag[i]);
  }
  out[i] = '\0';
  *out_len = i;
}

/* ---- Accept-Language ---------------------------------------------------------- */

static int ows(char c) {
  return c == ' ' || c == '\t';
}

/* A qvalue of RFC 9110, in thousandths, or -1. */
static int qvalue(const char * s, size_t n) {
  int q;
  int scale = 100;
  size_t i;
  if (n == 0 || n > 5 || (s[0] != '0' && s[0] != '1') ||
      (n > 1 && s[1] != '.')) {
    return -1;
  }
  q = (s[0] - '0') * 1000;
  for (i = 2; i < n; i++) {
    if (s[i] < '0' || s[i] > '9') {
      return -1;
    }
    q += (s[i] - '0') * scale;
    scale /= 10;
  }
  return q > 1000 ? -1 : q;
}

/* One element of the list: a range and, at most, its weight. */
static int accept_item(const char * s, size_t n, GDEFCORE_Accept_Range * out) {
  char canon[GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t canon_len = 0;
  size_t semi;
  size_t end;
  size_t at;
  for (semi = 0; semi < n && s[semi] != ';'; semi++) {
  }
  for (end = semi; end > 0 && ows(s[end - 1]); end--) {
  }
  if (!(end == 1 && s[0] == '*') &&
      !gdefcore_lang_canon(s, end, canon, &canon_len)) {
    return 0;
  }
  out->tag = s;
  out->len = end;
  out->q = 1000;
  if (semi == n) {
    return 1;
  }
  for (at = semi + 1; at < n && ows(s[at]); at++) {
  }
  if (n - at < 2 || (s[at] != 'q' && s[at] != 'Q') || s[at + 1] != '=') {
    return 0;
  }
  out->q = qvalue(s + at + 2, n - at - 2);
  return out->q >= 0;
}

size_t gdefcore_lang_accept_parse(const char * in, size_t len,
    GDEFCORE_Accept_Range out[GDEFCORE_ACCEPT_LANGUAGE_RANGES_MAX]) {
  size_t at = 0;
  size_t n = 0;
  if (in == NULL || len > GDEFCORE_ACCEPT_LANGUAGE_MAX) {
    return 0;
  }
  while (at < len && n < GDEFCORE_ACCEPT_LANGUAGE_RANGES_MAX) {
    size_t comma;
    size_t start = at;
    size_t end;
    for (comma = at; comma < len && in[comma] != ','; comma++) {
    }
    end = comma;
    while (start < end && ows(in[start])) {
      start += 1;
    }
    while (end > start && ows(in[end - 1])) {
      end -= 1;
    }
    if (end > start && accept_item(in + start, end - start, &out[n])) {
      n += 1;
    }
    at = comma + 1;
  }
  return n;
}

/* ---- what a method is handed -------------------------------------------------- */

/* The declaration and the two lists, as one choice or link reads them. */
/* A listed method that something answers to. */
typedef struct Listed {
  GDEFCORE_Language_Method m;
  /* Set for one of the built-in ones; else a module's schema version, or 0 for
   * the host program's. */
  int builtin;
  uint32_t schema;
} Listed;

typedef struct Lists {
  char declared[GDEFCORE_LANGUAGE_LIST_SIZE];
  size_t declared_len;
  char methods[GDEFCORE_LANGUAGE_METHODS_SIZE];
  size_t methods_len;
  char prefixes[GDEFCORE_LANGUAGE_PREFIXES_SIZE];
  size_t prefixes_len;
  char hosts[GDEFCORE_LANGUAGE_HOSTS_SIZE];
  size_t hosts_len;
  /* The listed methods, in order. */
  Listed listed[GDEFCORE_LANGUAGE_METHODS_MAX];
  size_t nlisted;
} Lists;

struct GDEFCORE_Language_Call {
  GDEFCORE_Catalog * catalog;
  const GDEFCORE_Language_Input * input;
  const char * declared;
  size_t declared_len;
  const char * prefixes;
  size_t prefixes_len;
  const char * hosts;
  size_t hosts_len;
  /* Whether another method in the URL names a language for this request. */
  int other_url;
  int in_url;
  /* What this method reported. */
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t tag_len;
  size_t prefix_len;
  char vary[GDEFCORE_LANGUAGE_VARY_MAX][GDEFCORE_LANGUAGE_VARY_NAME_MAX + 1];
  size_t nvary;
  int uncacheable;
  /* It reported something no method may. */
  int bad;
};

static const char * span_of(const char * s, size_t n, size_t * out_len) {
  if (out_len != NULL) {
    *out_len = s == NULL ? 0 : n;
  }
  return s == NULL ? "" : s;
}

const char * gdefcore_language_call_host(const GDEFCORE_Language_Call * call,
    size_t * out_len) {
  return span_of(call == NULL ? NULL : call->input->host,
      call == NULL ? 0 : call->input->host_len, out_len);
}

const char * gdefcore_language_call_scheme(
    const GDEFCORE_Language_Call * call, size_t * out_len) {
  if (call != NULL && call->input->scheme != NULL) {
    return span_of(call->input->scheme, call->input->scheme_len, out_len);
  }
  return span_of("https", 5, out_len);
}

uint32_t gdefcore_language_call_port(const GDEFCORE_Language_Call * call) {
  return call == NULL ? 0 : call->input->site_port;
}

const char * gdefcore_language_call_path(const GDEFCORE_Language_Call * call,
    size_t * out_len) {
  return span_of(call == NULL ? NULL : call->input->path,
      call == NULL ? 0 : call->input->path_len, out_len);
}

const char * gdefcore_language_call_query(const GDEFCORE_Language_Call * call,
    size_t * out_len) {
  return span_of(call == NULL ? NULL : call->input->query,
      call == NULL ? 0 : call->input->query_len, out_len);
}

static int hex_of(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (lower(c) >= 'a' && lower(c) <= 'f') {
    return lower(c) - 'a' + 10;
  }
  return -1;
}

/* Percent-decode, `+` a space. 0 when it does not fit with a NUL. A `%` that
 * starts no escape stays itself. */
static int decode(const char * in, size_t n, char * out, size_t cap,
    size_t * out_len) {
  size_t i;
  size_t w = 0;
  for (i = 0; i < n; i++) {
    char c = in[i];
    if (c == '+') {
      c = ' ';
    } else if (c == '%' && i + 2 < n && hex_of(in[i + 1]) >= 0 &&
               hex_of(in[i + 2]) >= 0) {
      c = (char)(hex_of(in[i + 1]) * 16 + hex_of(in[i + 2]));
      i += 2;
    }
    if (w + 1 >= cap) {
      return 0;
    }
    out[w++] = c;
  }
  if (cap == 0) {
    return 0;
  }
  out[w] = '\0';
  *out_len = w;
  return 1;
}

int gdefcore_language_call_parameter(const GDEFCORE_Language_Call * call,
    const char * name, size_t name_len, char * out, size_t cap,
    size_t * out_len) {
  const char * q;
  size_t n = 0;
  size_t at = 0;
  size_t got = 0;
  if (call == NULL || name == NULL || out == NULL) {
    return 0;
  }
  q = gdefcore_language_call_query(call, &n);
  while (at < n) {
    size_t end;
    size_t eq;
    char key[64];
    size_t key_len = 0;
    for (end = at; end < n && q[end] != '&'; end++) {
    }
    for (eq = at; eq < end && q[eq] != '='; eq++) {
    }
    if (decode(q + at, eq - at, key, sizeof key, &key_len) &&
        span_eq(key, key_len, name, name_len)) {
      size_t from = eq < end ? eq + 1 : end;
      if (!decode(q + from, end - from, out, cap, &got)) {
        return 0;
      }
      if (out_len != NULL) {
        *out_len = got;
      }
      return 1;
    }
    at = end + 1;
  }
  return 0;
}

static int input_header(const GDEFCORE_Language_Input * input,
    const char * name, size_t name_len, const char ** out, size_t * out_len) {
  const char * value = NULL;
  size_t len = 0;
  if (input->header == NULL ||
      !input->header(input->header_data, name, name_len, &value, &len) ||
      value == NULL) {
    return 0;
  }
  *out = value;
  *out_len = len;
  return 1;
}

int gdefcore_language_call_header(const GDEFCORE_Language_Call * call,
    const char * name, size_t name_len, const char ** out, size_t * out_len) {
  if (call == NULL || name == NULL || out == NULL || out_len == NULL ||
      ieq(name, name_len, "cookie", 6) ||
      ieq(name, name_len, "authorization", 13) ||
      ieq(name, name_len, "proxy-authorization", 19)) {
    return 0;
  }
  return input_header(call->input, name, name_len, out, out_len);
}

int gdefcore_language_call_cookie(const GDEFCORE_Language_Call * call,
    const char * name, size_t name_len, const char ** out, size_t * out_len) {
  const char * line = NULL;
  size_t n = 0;
  size_t at = 0;
  if (call == NULL || name == NULL || out == NULL || out_len == NULL ||
      name_len == 0 ||
      span_eq(name, name_len, call->input->session_cookie,
          call->input->session_cookie_len) ||
      !input_header(call->input, "Cookie", 6, &line, &n)) {
    return 0;
  }
  while (at < n) {
    size_t end;
    size_t eq;
    size_t start;
    for (end = at; end < n && line[end] != ';'; end++) {
    }
    for (start = at; start < end && ows(line[start]); start++) {
    }
    for (eq = start; eq < end && line[eq] != '='; eq++) {
    }
    if (eq < end && span_eq(line + start, eq - start, name, name_len)) {
      size_t from = eq + 1;
      size_t to = end;
      while (to > from && ows(line[to - 1])) {
        to -= 1;
      }
      if (to - from >= 2 && line[from] == '"' && line[to - 1] == '"') {
        from += 1;
        to -= 1;
      }
      *out = line + from;
      *out_len = to - from;
      return 1;
    }
    at = end + 1;
  }
  return 0;
}

const char * gdefcore_language_call_principal(
    const GDEFCORE_Language_Call * call, size_t * out_len) {
  if (call == NULL || call->input->principal == NULL ||
      call->input->principal_len == 0) {
    if (out_len != NULL) {
      *out_len = 0;
    }
    return NULL;
  }
  if (out_len != NULL) {
    *out_len = call->input->principal_len;
  }
  return call->input->principal;
}

GDEFCORE_Result gdefcore_language_call_account(
    const GDEFCORE_Language_Call * call, char out[GDEFCORE_LANGUAGE_TAG_SIZE],
    size_t * out_len) {
  const GDEFCORE_Language_Input * input;
  if (call == NULL || out == NULL || out_len == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  out[0] = '\0';
  *out_len = 0;
  input = call->input;
  if (input->principal == NULL || input->principal_len == 0) {
    return GDEFCORE_OK;
  }
  if (input->account_language != NULL) {
    if (input->account_language_len <= GDEFCORE_LANGUAGE_TAG_MAX) {
      memcpy(out, input->account_language, input->account_language_len);
      out[input->account_language_len] = '\0';
      *out_len = input->account_language_len;
    }
    return GDEFCORE_OK;
  }
  return call->catalog == NULL
             ? GDEFCORE_OK
             : gdefcore_account_language_get(call->catalog, input->principal,
                   input->principal_len, out, out_len);
}

/* The declared match of @p tag in the list @p declared. */
static int match_in(const char * declared, size_t declared_len,
    const char * tag, size_t len, char out[GDEFCORE_LANGUAGE_TAG_SIZE],
    size_t * out_len) {
  GDEFCORE_Chain chain;
  if (!gdefcore_lang_canon(tag, len, chain.asked, &chain.asked_len)) {
    return 0;
  }
  chain.n = 0;
  gdefcore_lang_chain_in(declared, declared_len, &chain);
  if (chain.n == 0) {
    return 0;
  }
  memcpy(out, chain.text[0], chain.tags[0].len + 1);
  *out_len = chain.tags[0].len;
  return 1;
}

int gdefcore_language_call_match(const GDEFCORE_Language_Call * call,
    const char * tag, size_t len, char out[GDEFCORE_LANGUAGE_TAG_SIZE],
    size_t * out_len) {
  size_t n = 0;
  if (call == NULL || tag == NULL || out == NULL ||
      !match_in(call->declared, call->declared_len, tag, len, out, &n)) {
    return 0;
  }
  if (out_len != NULL) {
    *out_len = n;
  }
  return 1;
}

void gdefcore_language_report_tag(GDEFCORE_Language_Call * call,
    const char * tag, size_t len) {
  if (call == NULL || tag == NULL || len > GDEFCORE_LANGUAGE_TAG_MAX) {
    return;
  }
  memcpy(call->tag, tag, len);
  call->tag[len] = '\0';
  call->tag_len = len;
}

void gdefcore_language_report_prefix(GDEFCORE_Language_Call * call,
    size_t len) {
  const char * path;
  size_t n = 0;
  if (call == NULL) {
    return;
  }
  path = gdefcore_language_call_path(call, &n);
  if (!call->in_url || len == 0 || len > n || (len < n && path[len] != '/')) {
    call->uncacheable = 1;
    call->bad = 1;
    return;
  }
  call->prefix_len = len;
}

/* RFC 9110's tchar. */
static int token_ok(const char * s, size_t n) {
  size_t i;
  if (n == 0 || n > GDEFCORE_LANGUAGE_VARY_NAME_MAX) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    char c = lower(s[i]);
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            (c != '\0' && strchr("!#$%&'*+-.^_`|~", c) != NULL))) {
      return 0;
    }
  }
  return 1;
}

/* Add to a list of Vary names; 0 when there is no room. */
static int vary_add(
    char vary[GDEFCORE_LANGUAGE_VARY_MAX][GDEFCORE_LANGUAGE_VARY_NAME_MAX + 1],
    size_t * n, const char * name, size_t len) {
  size_t i;
  for (i = 0; i < *n; i++) {
    if (ieq(vary[i], strlen(vary[i]), name, len)) {
      return 1;
    }
  }
  if (*n == GDEFCORE_LANGUAGE_VARY_MAX) {
    return 0;
  }
  memcpy(vary[*n], name, len);
  vary[*n][len] = '\0';
  *n += 1;
  return 1;
}

void gdefcore_language_report_vary(GDEFCORE_Language_Call * call,
    const char * name, size_t len) {
  if (call == NULL) {
    return;
  }
  if (name == NULL || !token_ok(name, len) ||
      !vary_add(call->vary, &call->nvary, name, len)) {
    call->uncacheable = 1;
    call->bad = 1;
  }
}

void gdefcore_language_report_uncacheable(GDEFCORE_Language_Call * call) {
  if (call != NULL) {
    call->uncacheable = 1;
  }
}

/* ---- the built-in methods ----------------------------------------------------- */

static GDEFCORE_Result detect_url_prefix(GDEFCORE_Language_Call * call,
    void * user) {
  const char * path;
  size_t n = 0;
  size_t end;
  size_t at = 0;
  const char * tag;
  size_t tag_len;
  (void)user;
  path = gdefcore_language_call_path(call, &n);
  if (n < 2 || path[0] != '/') {
    return GDEFCORE_OK;
  }
  for (end = 1; end < n && path[end] != '/'; end++) {
  }
  while (next_word(call->declared, call->declared_len, &at, &tag, &tag_len)) {
    char prefix[GDEFCORE_LANGUAGE_PREFIX_MAX + 1];
    size_t prefix_len = 0;
    prefix_of(call->prefixes, call->prefixes_len, tag, tag_len, prefix,
        &prefix_len);
    if (span_eq(path + 1, end - 1, prefix, prefix_len)) {
      gdefcore_language_report_tag(call, tag, tag_len);
      gdefcore_language_report_prefix(call, end);
      break;
    }
  }
  return GDEFCORE_OK;
}

/* Whether the request refuses the declared language @p tag: of the ranges that
 * cover it, the most specific has weight 0. So `fr;q=0` refuses `fr`, and
 * `fr-CA;q=0` leaves it to be asked for. */
static int refused(const GDEFCORE_Accept_Range * ranges, size_t n,
    const char * tag, size_t tag_len) {
  size_t i;
  size_t best = 0;
  int no = 0;
  for (i = 0; i < n; i++) {
    size_t len = ranges[i].len;
    if (len > tag_len || len < best || !ieq(ranges[i].tag, len, tag, len) ||
        (len < tag_len && tag[len] != '-')) {
      continue;
    }
    if (len > best) {
      best = len;
      no = 0;
    }
    no = no || ranges[i].q == 0;
  }
  return no;
}

static GDEFCORE_Result detect_browser(GDEFCORE_Language_Call * call,
    void * user) {
  GDEFCORE_Accept_Range ranges[GDEFCORE_ACCEPT_LANGUAGE_RANGES_MAX];
  unsigned char tried[GDEFCORE_ACCEPT_LANGUAGE_RANGES_MAX];
  const char * value = NULL;
  size_t len = 0;
  size_t n;
  (void)user;
  gdefcore_language_report_vary(call, "Accept-Language", 15);
  if (!gdefcore_language_call_header(call, "Accept-Language", 15, &value,
          &len)) {
    return GDEFCORE_OK;
  }
  n = gdefcore_lang_accept_parse(value, len, ranges);
  memset(tried, 0, sizeof tried);
  for (;;) {
    size_t i;
    size_t next = n;
    char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
    size_t tag_len = 0;
    /* The heaviest not yet tried, the earlier of two equals. */
    for (i = 0; i < n; i++) {
      if (!tried[i] && ranges[i].q > 0 &&
          (next == n || ranges[i].q > ranges[next].q)) {
        next = i;
      }
    }
    if (next == n) {
      break;
    }
    tried[next] = 1;
    if (gdefcore_language_call_match(call, ranges[next].tag, ranges[next].len,
            tag, &tag_len) &&
        !refused(ranges, n, tag, tag_len)) {
      gdefcore_language_report_tag(call, tag, tag_len);
      break;
    }
  }
  return GDEFCORE_OK;
}

static GDEFCORE_Result detect_query(GDEFCORE_Language_Call * call,
    void * user) {
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t len = 0;
  (void)user;
  if (gdefcore_language_call_parameter(call, GDEFCORE_LANGUAGE_QUERY,
          sizeof GDEFCORE_LANGUAGE_QUERY - 1, tag, sizeof tag, &len)) {
    gdefcore_language_report_tag(call, tag, len);
  }
  return GDEFCORE_OK;
}

/* The language cookie's name under the input's scheme. */
static const char * cookie_name(const GDEFCORE_Language_Input * input) {
  return input->scheme != NULL &&
                 span_eq(input->scheme, input->scheme_len, "http", 4)
             ? GDEFCORE_LANGUAGE_COOKIE
             : GDEFCORE_LANGUAGE_COOKIE_SECURE;
}

static GDEFCORE_Result detect_account(GDEFCORE_Language_Call * call,
    void * user) {
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t len = 0;
  GDEFCORE_Result rc;
  (void)user;
  /* Who is signed in is what the session cookie says. */
  gdefcore_language_report_vary(call, "Cookie", 6);
  rc = gdefcore_language_call_account(call, tag, &len);
  if (rc == GDEFCORE_OK && len > 0) {
    gdefcore_language_report_tag(call, tag, len);
  }
  return rc;
}

static GDEFCORE_Result detect_cookie(GDEFCORE_Language_Call * call,
    void * user) {
  const char * value = NULL;
  size_t len = 0;
  (void)user;
  gdefcore_language_report_vary(call, "Cookie", 6);
  if (gdefcore_language_call_cookie(call, cookie_name(call->input),
          strlen(cookie_name(call->input)), &value, &len)) {
    gdefcore_language_report_tag(call, value, len);
  }
  return GDEFCORE_OK;
}

/* ---- links -------------------------------------------------------------------- */

/* One reference being rewritten: path, then `?query`, then `#fragment`. */
struct GDEFCORE_Language_Reference {
  const GDEFCORE_Allocator * alloc;
  char * s;
  size_t n;
  int oom;
  /* Another host for the link, `name` or `name:port`; empty for none. */
  char host[GDEFCORE_LANGUAGE_HOST_SIZE];
  /* A module's or the host program's link() failed. */
  int failed;
  /* A detection run on it failed, so what it is written from is not cached. */
  int unsure;
};

/* Where the path ends and where the query does. */
static void reference_parts(const GDEFCORE_Language_Reference * r,
    size_t * path_end, size_t * query_end) {
  size_t i = 0;
  while (i < r->n && r->s[i] != '?' && r->s[i] != '#') {
    i += 1;
  }
  *path_end = i;
  if (i < r->n && r->s[i] == '?') {
    while (i < r->n && r->s[i] != '#') {
      i += 1;
    }
  }
  *query_end = i;
}

/* Replace bytes [from, to) with @p len bytes of @p text. */
static int reference_splice(GDEFCORE_Language_Reference * r, size_t from,
    size_t to, const char * text, size_t len) {
  size_t n = r->n - (to - from) + len;
  char * s = (char *)gcu_allocator_malloc(r->alloc, n + 1);
  if (s == NULL) {
    r->oom = 1;
    return 0;
  }
  if (from > 0) {
    memcpy(s, r->s, from);
  }
  if (len > 0) {
    memcpy(s + from, text, len);
  }
  if (r->n > to) {
    memcpy(s + from + len, r->s + to, r->n - to);
  }
  s[n] = '\0';
  gcu_allocator_free(r->alloc, r->s);
  r->s = s;
  r->n = n;
  return 1;
}

static int reference_set(GDEFCORE_Language_Reference * r, const char * s,
    size_t n) {
  return reference_splice(r, 0, r->n, s, n);
}

const char * gdefcore_language_reference_path(
    const GDEFCORE_Language_Reference * reference, size_t * out_len) {
  size_t path_end;
  size_t query_end;
  if (reference == NULL) {
    return span_of(NULL, 0, out_len);
  }
  reference_parts(reference, &path_end, &query_end);
  return span_of(reference->s, path_end, out_len);
}

GDEFCORE_Result gdefcore_language_reference_add_prefix(
    GDEFCORE_Language_Reference * reference, const char * segment,
    size_t len) {
  char text[GDEFCORE_LANGUAGE_PREFIX_MAX + 1];
  if (reference == NULL || segment == NULL || !prefix_text_ok(segment, len)) {
    return GDEFCORE_ERR_INVALID;
  }
  text[0] = '/';
  memcpy(text + 1, segment, len);
  return reference_splice(reference, 0, 0, text, len + 1) ? GDEFCORE_OK
                                                          : GDEFCORE_ERR_OOM;
}

GDEFCORE_Result gdefcore_language_reference_remove_prefix(
    GDEFCORE_Language_Reference * reference, size_t len) {
  size_t path_end;
  size_t query_end;
  if (reference == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  reference_parts(reference, &path_end, &query_end);
  if (len == 0 || len > path_end ||
      (len < path_end && reference->s[len] != '/')) {
    return GDEFCORE_ERR_INVALID;
  }
  return reference_splice(reference, 0, len, "/", len == path_end ? 1 : 0)
             ? GDEFCORE_OK
             : GDEFCORE_ERR_OOM;
}

/* Append @p s percent-encoded: all but the unreserved bytes. */
static size_t encode(const char * s, size_t n, char * out) {
  static const char hex[] = "0123456789ABCDEF";
  size_t i;
  size_t w = 0;
  for (i = 0; i < n; i++) {
    unsigned char c = (unsigned char)s[i];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
        c == '~') {
      out[w++] = (char)c;
    } else {
      out[w++] = '%';
      out[w++] = hex[c >> 4];
      out[w++] = hex[c & 15];
    }
  }
  return w;
}

GDEFCORE_Result gdefcore_language_reference_set_parameter(
    GDEFCORE_Language_Reference * reference, const char * name,
    size_t name_len, const char * value, size_t value_len) {
  size_t path_end;
  size_t query_end;
  size_t at;
  size_t w = 0;
  char * query;
  int ok;
  if (reference == NULL || name == NULL || name_len == 0 ||
      (value == NULL && value_len != 0)) {
    return GDEFCORE_ERR_INVALID;
  }
  reference_parts(reference, &path_end, &query_end);
  query = (char *)gcu_allocator_malloc(reference->alloc,
      query_end - path_end + 3 * (name_len + value_len) + 4);
  if (query == NULL) {
    reference->oom = 1;
    return GDEFCORE_ERR_OOM;
  }
  /* The pairs that are not this parameter, as they were. */
  for (at = path_end + 1; at < query_end;) {
    size_t end;
    size_t eq;
    char key[64];
    size_t key_len = 0;
    for (end = at; end < query_end && reference->s[end] != '&'; end++) {
    }
    for (eq = at; eq < end && reference->s[eq] != '='; eq++) {
    }
    if (end > at && !(decode(reference->s + at, eq - at, key, sizeof key,
                          &key_len) &&
                        span_eq(key, key_len, name, name_len))) {
      query[w] = w == 0 ? '?' : '&';
      w += 1;
      memcpy(query + w, reference->s + at, end - at);
      w += end - at;
    }
    at = end + 1;
  }
  if (value != NULL) {
    query[w] = w == 0 ? '?' : '&';
    w += 1;
    w += encode(name, name_len, query + w);
    query[w++] = '=';
    w += encode(value, value_len, query + w);
  }
  ok = reference_splice(reference, path_end, query_end, query, w);
  gcu_allocator_free(reference->alloc, query);
  return ok ? GDEFCORE_OK : GDEFCORE_ERR_OOM;
}

static int is_prefix(const char * declared, size_t declared_len,
    const char * pairs, size_t pairs_len, const char * segment, size_t len);

static GDEFCORE_Result link_url_prefix(const GDEFCORE_Language_Call * call,
    const char * tag, size_t tag_len, GDEFCORE_Language_Reference * reference,
    void * user) {
  char prefix[GDEFCORE_LANGUAGE_PREFIX_MAX + 1];
  size_t prefix_len = 0;
  (void)user;
  if (tag_len > 0) {
    prefix_of(call->prefixes, call->prefixes_len, tag, tag_len, prefix,
        &prefix_len);
    return gdefcore_language_reference_add_prefix(reference, prefix,
        prefix_len);
  }
  {
    const char * path;
    size_t n = 0;
    size_t end;
    path = gdefcore_language_reference_path(reference, &n);
    if (n < 2) {
      return GDEFCORE_OK;
    }
    for (end = 1; end < n && path[end] != '/'; end++) {
    }
    if (!is_prefix(call->declared, call->declared_len, call->prefixes,
            call->prefixes_len, path + 1, end - 1)) {
      return GDEFCORE_OK;
    }
    return gdefcore_language_reference_remove_prefix(reference, end);
  }
}

static GDEFCORE_Result link_query(const GDEFCORE_Language_Call * call,
    const char * tag, size_t tag_len, GDEFCORE_Language_Reference * reference,
    void * user) {
  (void)call;
  (void)user;
  return gdefcore_language_reference_set_parameter(reference,
      GDEFCORE_LANGUAGE_QUERY, sizeof GDEFCORE_LANGUAGE_QUERY - 1,
      tag_len > 0 ? tag : NULL, tag_len);
}

/* ---- language hosts ----------------------------------------------------- */

/*
 * @p in, `name` or `name:port`, into its lower-cased name without a trailing
 * dot, and its port (0 for none). 0 for text that is not one.
 */
static int host_split(const char * in, size_t n,
    char name[GDEFCORE_LANGUAGE_HOST_SIZE], uint32_t * out_port) {
  size_t end = n;
  size_t i;
  size_t label = 0;
  uint32_t port = 0;
  for (i = 0; i < n && in[i] != ':'; i++) {
  }
  if (i < n) {
    size_t at = i + 1;
    if (at == n || n - at > 5) {
      return 0;
    }
    for (; at < n; at++) {
      if (in[at] < '0' || in[at] > '9') {
        return 0;
      }
      port = port * 10 + (uint32_t)(in[at] - '0');
    }
    if (port == 0 || port > 65535) {
      return 0;
    }
    end = i;
  }
  if (end > 0 && in[end - 1] == '.') {
    end -= 1;
  }
  if (end == 0 || end > 253) {
    return 0;
  }
  for (i = 0; i < end; i++) {
    char c = in[i];
    if (c >= 'A' && c <= 'Z') {
      c = (char)(c - 'A' + 'a');
    }
    if (c == '.') {
      if (label == 0) {
        return 0;
      }
      label = 0;
    } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') {
      label += 1;
    } else {
      return 0;
    }
    name[i] = c;
  }
  name[end] = '\0';
  if (out_port != NULL) {
    *out_port = port;
  }
  return label > 0;
}

/* The next `tag=host` of a canonical list. */
static int next_host(const char * hosts, size_t hosts_len, size_t * at,
    const char ** tag, size_t * tag_len, const char ** host,
    size_t * host_len) {
  const char * word;
  size_t len;
  size_t eq;
  if (!next_word(hosts, hosts_len, at, &word, &len)) {
    return 0;
  }
  for (eq = 0; eq < len && word[eq] != '='; eq++) {
  }
  *tag = word;
  *tag_len = eq;
  *host = eq < len ? word + eq + 1 : word + len;
  *host_len = eq < len ? len - eq - 1 : 0;
  return 1;
}

/* The host the list gives @p tag, `name` or `name:port`. */
static int host_of_tag(const char * hosts, size_t hosts_len, const char * tag,
    size_t tag_len, const char ** out, size_t * out_len) {
  size_t at = 0;
  const char * t;
  size_t tn;
  const char * h;
  size_t hn;
  while (next_host(hosts, hosts_len, &at, &t, &tn, &h, &hn)) {
    if (ieq(t, tn, tag, tag_len)) {
      *out = h;
      *out_len = hn;
      return 1;
    }
  }
  return 0;
}

/* The language whose host @p name (split) is. */
static int tag_of_host(const char * hosts, size_t hosts_len,
    const char * name, const char ** out, size_t * out_len) {
  size_t at = 0;
  const char * t;
  size_t tn;
  const char * h;
  size_t hn;
  char split[GDEFCORE_LANGUAGE_HOST_SIZE];
  while (next_host(hosts, hosts_len, &at, &t, &tn, &h, &hn)) {
    if (host_split(h, hn, split, NULL) && strcmp(split, name) == 0) {
      *out = t;
      *out_len = tn;
      return 1;
    }
  }
  return 0;
}

int gdefcore_lang_host_list(const char * in, size_t len,
    char out[GDEFCORE_LANGUAGE_HOSTS_SIZE], size_t * out_len, char * why,
    size_t why_cap) {
  size_t at = 0;
  size_t n = 0;
  const char * word;
  size_t wn;
  out[0] = '\0';
  *out_len = 0;
  while (next_word(in, len, &at, &word, &wn)) {
    char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
    size_t tag_len = 0;
    char name[GDEFCORE_LANGUAGE_HOST_SIZE];
    uint32_t port = 0;
    char text[GDEFCORE_LANGUAGE_TAG_SIZE + GDEFCORE_LANGUAGE_HOST_SIZE + 2];
    const char * found;
    size_t found_len;
    size_t eq;
    int k;
    for (eq = 0; eq < wn && word[eq] != '='; eq++) {
    }
    if (eq == wn || !gdefcore_lang_canon(word, eq, tag, &tag_len) ||
        !host_split(word + eq + 1, wn - eq - 1, name, &port)) {
      snprintf(why, why_cap, "must be tag=host pairs separated by spaces");
      return 0;
    }
    if (host_of_tag(out, n, tag, tag_len, &found, &found_len) ||
        tag_of_host(out, n, name, &found, &found_len)) {
      snprintf(why, why_cap, "names a language or a host twice");
      return 0;
    }
    k = port == 0
            ? snprintf(text, sizeof text, "%s=%s", tag, name)
            : snprintf(text, sizeof text, "%s=%s:%u", tag, name,
                  (unsigned)port);
    if (k < 0 || n + (size_t)k + 2 > GDEFCORE_LANGUAGE_HOSTS_SIZE) {
      snprintf(why, why_cap, "is longer than allowed");
      return 0;
    }
    if (n > 0) {
      out[n++] = ' ';
    }
    memcpy(out + n, text, (size_t)k + 1);
    n += (size_t)k;
  }
  *out_len = n;
  return 1;
}

static GDEFCORE_Result detect_subdomain(GDEFCORE_Language_Call * call,
    void * user) {
  char name[GDEFCORE_LANGUAGE_HOST_SIZE];
  const char * tag;
  size_t tag_len;
  size_t first;
  (void)user;
  if (call->input->host == NULL ||
      !host_split(call->input->host, call->input->host_len, name, NULL) ||
      !tag_of_host(call->hosts, call->hosts_len, name, &tag, &tag_len)) {
    return GDEFCORE_OK;
  }
  for (first = 0; first < call->declared_len && call->declared[first] != ' ';
       first++) {
  }
  /* The default language's host is where the others' URLs are too. */
  if (call->other_url && ieq(tag, tag_len, call->declared, first)) {
    return GDEFCORE_OK;
  }
  gdefcore_language_report_tag(call, tag, tag_len);
  return GDEFCORE_OK;
}

static GDEFCORE_Result link_subdomain(const GDEFCORE_Language_Call * call,
    const char * tag, size_t tag_len, GDEFCORE_Language_Reference * reference,
    void * user) {
  const char * host;
  size_t host_len;
  (void)user;
  /* A reference has no host of its own, so there is no mark to take off. */
  if (tag_len == 0) {
    return GDEFCORE_OK;
  }
  if (!host_of_tag(call->hosts, call->hosts_len, tag, tag_len, &host,
          &host_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  return gdefcore_language_reference_set_host(reference, host, host_len);
}

GDEFCORE_Result gdefcore_language_reference_set_host(
    GDEFCORE_Language_Reference * reference, const char * host, size_t len) {
  char name[GDEFCORE_LANGUAGE_HOST_SIZE];
  if (reference == NULL || host == NULL || len >= sizeof reference->host ||
      !host_split(host, len, name, NULL)) {
    return GDEFCORE_ERR_INVALID;
  }
  memcpy(reference->host, host, len);
  reference->host[len] = '\0';
  return GDEFCORE_OK;
}

#define METHOD(method_name, method_label, method_description, detect, link)   \
  {sizeof(GDEFCORE_Language_Method), method_name, sizeof method_name - 1,     \
      method_label, method_description, detect, link, NULL}

static const GDEFCORE_Language_Method kBuiltins[] = {
    METHOD(GDEFCORE_LANGUAGE_METHOD_URL_PREFIX, "URL path prefix",
        "The first part of the path, as in /fr/about.", detect_url_prefix,
        link_url_prefix),
    METHOD(GDEFCORE_LANGUAGE_METHOD_BROWSER, "Browser setting",
        "The languages the visitor's browser asks for.", detect_browser, NULL),
    METHOD(GDEFCORE_LANGUAGE_METHOD_QUERY, "Query parameter",
        "The language parameter of the URL, as in ?language=fr.",
        detect_query, link_query),
    METHOD(GDEFCORE_LANGUAGE_METHOD_COOKIE, "Cookie",
        "The language the visitor chose before, kept in a cookie.",
        detect_cookie, NULL),
    METHOD(GDEFCORE_LANGUAGE_METHOD_ACCOUNT, "Account preference",
        "The language a signed-in person chose for their account.",
        detect_account, NULL),
    METHOD(GDEFCORE_LANGUAGE_METHOD_SUBDOMAIN, "Host name",
        "The host the site was asked for at, as in fr.example.com.",
        detect_subdomain, link_subdomain),
};

/* Whether the list of methods names @p name. */
static int listed_in(const char * methods, size_t methods_len,
    const char * name) {
  size_t at = 0;
  const char * word;
  size_t len;
  while (next_word(methods, methods_len, &at, &word, &len)) {
    if (span_eq(word, len, name, strlen(name))) {
      return 1;
    }
  }
  return 0;
}

static void hosts_rule(const char * declared, size_t declared_len,
    int other, const char * hosts, size_t hosts_len, char * why,
    size_t why_cap) {
  size_t at = 0;
  const char * tag;
  size_t tag_len;
  int first = 1;
  why[0] = '\0';
  if (hosts_len == 0) {
    return;
  }
  while (next_word(declared, declared_len, &at, &tag, &tag_len)) {
    const char * host;
    size_t host_len;
    if (!host_of_tag(hosts, hosts_len, tag, tag_len, &host, &host_len)) {
      if (first) {
        snprintf(why, why_cap,
            "Language hosts need one for the default language, %.*s. Nothing "
            "was saved.", (int)tag_len, tag);
        return;
      }
      if (!other) {
        snprintf(why, why_cap,
            "%.*s has no language host, and no other method in the URL could "
            "say it. Nothing was saved.", (int)tag_len, tag);
        return;
      }
    }
    first = 0;
  }
}

static const GDEFCORE_Language_Method * find_builtin(const char * name,
    size_t len) {
  size_t i;
  for (i = 0; i < sizeof kBuiltins / sizeof kBuiltins[0]; i++) {
    if (span_eq(kBuiltins[i].name, kBuiltins[i].name_len, name, len)) {
      return &kBuiltins[i];
    }
  }
  return NULL;
}

GDEFCORE_Result gdefcore_language_method_builtin(const char * name,
    size_t name_len, GDEFCORE_Language_Method * out) {
  const GDEFCORE_Language_Method * m;
  if (name == NULL || out == NULL || out->size != sizeof *out) {
    return GDEFCORE_ERR_INVALID;
  }
  m = find_builtin(name, name_len);
  if (m == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out = *m;
  return GDEFCORE_OK;
}

/* ---- choosing ----------------------------------------------------------------- */

/* A setting's text, or NULL with ::GDEFCORE_OK when it cannot be read as one:
 * the caller's default stands. Any other failure is the caller's. */
static GDEFCORE_Result setting_text(GDEFCORE_Catalog * catalog,
    const char * name, char ** out, size_t * out_len) {
  GDEFCORE_Result rc = gdefcore_settings_get(catalog, name, strlen(name), out,
      out_len, NULL);
  if (rc == GDEFCORE_ERR_INVALID) {
    *out = NULL;
    *out_len = 0;
    return GDEFCORE_OK;
  }
  return rc;
}

/* The enabled methods and the renamed prefixes, as they are stored. */
static GDEFCORE_Result load_lists(GDEFCORE_Catalog * catalog,
    char methods[GDEFCORE_LANGUAGE_METHODS_SIZE], size_t * methods_len,
    char prefixes[GDEFCORE_LANGUAGE_PREFIXES_SIZE], size_t * prefixes_len) {
  char why[160];
  char * value = NULL;
  size_t len = 0;
  GDEFCORE_Result rc = setting_text(catalog, GDEFCORE_SETTING_LANGUAGE_METHODS,
      &value, &len);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (value == NULL || !gdefcore_lang_method_list(value, len, methods,
                           methods_len, why, sizeof why)) {
    memcpy(methods, GDEFCORE_LANGUAGE_METHODS_DEFAULT,
        sizeof GDEFCORE_LANGUAGE_METHODS_DEFAULT);
    *methods_len = sizeof GDEFCORE_LANGUAGE_METHODS_DEFAULT - 1;
  }
  gdefcore_text_free(catalog, value);
  value = NULL;
  rc = setting_text(catalog, GDEFCORE_SETTING_LANGUAGE_PREFIXES, &value, &len);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (value == NULL || !gdefcore_lang_prefix_list(value, len, prefixes,
                           prefixes_len, why, sizeof why)) {
    prefixes[0] = '\0';
    *prefixes_len = 0;
  }
  gdefcore_text_free(catalog, value);
  return GDEFCORE_OK;
}

static size_t word_count(const char * s, size_t n) {
  size_t at = 0;
  size_t count = 0;
  const char * word;
  size_t len;
  while (next_word(s, n, &at, &word, &len)) {
    count += 1;
  }
  return count;
}

typedef struct Resolve {
  Lists * lists;
  Listed found[GDEFCORE_LANGUAGE_METHODS_MAX];
  int have[GDEFCORE_LANGUAGE_METHODS_MAX];
} Resolve;

static void resolve_one(void * user, const GDEFCORE_Language_Method * m,
    uint32_t schema) {
  Resolve * r = (Resolve *)user;
  size_t at = 0;
  size_t i = 0;
  const char * name;
  size_t len;
  while (next_word(r->lists->methods, r->lists->methods_len, &at, &name,
             &len) &&
         i < GDEFCORE_LANGUAGE_METHODS_MAX) {
    if (!r->have[i] && span_eq(name, len, m->name, m->name_len)) {
      r->found[i].m = *m;
      r->found[i].schema = schema;
      r->have[i] = 1;
    }
    i += 1;
  }
}

/* The methods of @p lists->methods that something answers to, in order. */
static GDEFCORE_Result resolve_listed(GDEFCORE_Catalog * catalog,
    Lists * lists) {
  Resolve * r = (Resolve *)gcu_allocator_calloc(catalog->alloc, 1, sizeof *r);
  size_t at = 0;
  size_t i = 0;
  const char * name;
  size_t len;
  int others = 0;
  GDEFCORE_Result rc = GDEFCORE_OK;
  lists->nlisted = 0;
  if (r == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  r->lists = lists;
  while (next_word(lists->methods, lists->methods_len, &at, &name, &len) &&
         i < GDEFCORE_LANGUAGE_METHODS_MAX) {
    const GDEFCORE_Language_Method * m = find_builtin(name, len);
    if (m != NULL) {
      r->found[i].m = *m;
      r->found[i].builtin = 1;
      r->have[i] = 1;
    } else {
      others = 1;
    }
    i += 1;
  }
  if (others) {
    GDEFCORE_Host * host = gdefcore_catalog_host(catalog);
    size_t tenant_len = 0;
    const uint8_t * tenant = gdefcore_catalog_tenant(catalog, &tenant_len);
    if (host != NULL) {
      rc = gdefcore_module_language_visit(host, tenant, tenant_len,
          resolve_one, r);
    }
  }
  if (rc == GDEFCORE_OK) {
    for (i = 0; i < GDEFCORE_LANGUAGE_METHODS_MAX; i++) {
      if (r->have[i]) {
        lists->listed[lists->nlisted++] = r->found[i];
      }
    }
  }
  gcu_allocator_free(catalog->alloc, r);
  return rc;
}

typedef struct Listing {
  GDEFCORE_Language_Method * out;
  size_t cap;
  size_t count;
} Listing;

static void listing_one(void * user, const GDEFCORE_Language_Method * m,
    uint32_t schema) {
  Listing * l = (Listing *)user;
  (void)schema;
  if (l->count < l->cap) {
    l->out[l->count] = *m;
  }
  l->count += 1;
}

GDEFCORE_Result gdefcore_language_methods(GDEFCORE_Catalog * catalog,
    GDEFCORE_Language_Method * out, size_t cap, size_t * out_count) {
  Listing l = {out, cap, 0};
  GDEFCORE_Host * host;
  size_t i;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (catalog == NULL || out_count == NULL || (out == NULL && cap != 0)) {
    return GDEFCORE_ERR_INVALID;
  }
  for (i = 0; i < sizeof kBuiltins / sizeof kBuiltins[0]; i++) {
    listing_one(&l, &kBuiltins[i], 0);
  }
  host = gdefcore_catalog_host(catalog);
  if (host != NULL) {
    size_t tenant_len = 0;
    const uint8_t * tenant = gdefcore_catalog_tenant(catalog, &tenant_len);
    rc = gdefcore_module_language_visit(host, tenant, tenant_len, listing_one,
        &l);
  }
  *out_count = l.count;
  return rc;
}

/* Whether what a method that is not the kernel's reported is something a
 * method may report: its Vary names, and a consumed prefix that ends on a
 * segment's boundary and leaves a page's path. */
static int report_ok(const GDEFCORE_Language_Call * call) {
  const char * path = call->input->path;
  size_t n = call->input->path_len;
  size_t at = call->prefix_len;
  if (call->bad) {
    return 0;
  }
  if (at == 0 || !call->in_url) {
    return 1;
  }
  if (at > n || (at < n && path[at] != '/')) {
    return 0;
  }
  return at == n ||
         (gdefcore_language_path_relative(path + at, n - at) &&
             !gdefcore_language_path_excluded(path + at, n - at));
}

GDEFCORE_Result gdefcore_lang_hosts_rule(GDEFCORE_Catalog * catalog,
    const char * declared, size_t declared_len, const char * methods,
    size_t methods_len, const char * hosts, size_t hosts_len, char * why,
    size_t why_cap) {
  Lists * lists;
  size_t i;
  int other = 0;
  GDEFCORE_Result rc;
  why[0] = '\0';
  if (hosts_len == 0) {
    return GDEFCORE_OK;
  }
  if (methods_len >= GDEFCORE_LANGUAGE_METHODS_SIZE) {
    return GDEFCORE_ERR_LIMIT;
  }
  lists = (Lists *)gcu_allocator_calloc(catalog->alloc, 1, sizeof *lists);
  if (lists == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  memcpy(lists->methods, methods, methods_len);
  lists->methods_len = methods_len;
  rc = resolve_listed(catalog, lists);
  for (i = 0; rc == GDEFCORE_OK && i < lists->nlisted; i++) {
    other = other || (lists->listed[i].m.link != NULL &&
                         lists->listed[i].m.link != link_subdomain);
  }
  if (rc == GDEFCORE_OK) {
    hosts_rule(declared, declared_len, other, hosts, hosts_len, why, why_cap);
  }
  gcu_allocator_free(catalog->alloc, lists);
  return rc;
}

static GDEFCORE_Result load_all(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, Lists * lists) {
  GDEFCORE_Result rc = gdefcore_lang_declared(catalog, request,
      lists->declared, &lists->declared_len);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = load_lists(catalog, lists->methods, &lists->methods_len,
      lists->prefixes, &lists->prefixes_len);
  if (rc == GDEFCORE_OK) {
    char why[160];
    char * value = NULL;
    size_t len = 0;
    rc = setting_text(catalog, GDEFCORE_SETTING_LANGUAGE_HOSTS, &value, &len);
    if (rc == GDEFCORE_OK &&
        (value == NULL || !gdefcore_lang_host_list(value, len, lists->hosts,
                              &lists->hosts_len, why, sizeof why))) {
      lists->hosts[0] = '\0';
      lists->hosts_len = 0;
    }
    gdefcore_text_free(catalog, value);
  }
  if (rc == GDEFCORE_OK) {
    rc = resolve_listed(catalog, lists);
  }
  return rc;
}

/*
 * Fill @p choice and @p lists. @p request, which may be NULL, only remembers
 * the declared list it reads. @p writers receives the methods in the URL that
 * named a declared language.
 */
static GDEFCORE_Result choose(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_Language_Input * input,
    GDEFCORE_Language_Choice * choice, Lists * lists,
    const GDEFCORE_Language_Method * writers[GDEFCORE_LANGUAGE_METHODS_MAX],
    size_t * nwriters) {
  size_t at = 0;
  size_t first;
  size_t methods_len;
  GDEFCORE_Result rc;
  int other_url = 0;
  *nwriters = 0;
  memset(choice, 0, sizeof *choice);
  choice->size = sizeof *choice;
  choice->path = "/";
  choice->path_len = 1;
  if (!gdefcore_language_path_relative(input->path, input->path_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  choice->path = input->path;
  choice->path_len = input->path_len;
  rc = load_all(catalog, request, lists);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* No method is asked about an excluded path. */
  methods_len = gdefcore_language_path_excluded(input->path, input->path_len)
                    ? 0
                    : lists->nlisted;
  if (listed_in(lists->methods, lists->methods_len,
          GDEFCORE_LANGUAGE_METHOD_SUBDOMAIN)) {
    for (at = 0; !other_url && at < methods_len; at++) {
      const GDEFCORE_Language_Method * m = &lists->listed[at].m;
      GDEFCORE_Language_Call call;
      char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
      size_t tag_len = 0;
      if (m->link == NULL || m->link == link_subdomain) {
        continue;
      }
      memset(&call, 0, sizeof call);
      call.catalog = catalog;
      call.input = input;
      call.declared = lists->declared;
      call.declared_len = lists->declared_len;
      call.prefixes = lists->prefixes;
      call.prefixes_len = lists->prefixes_len;
      call.in_url = 1;
      rc = m->detect(&call, m->user);
      if (rc == GDEFCORE_ERR_OOM) {
        return rc;
      }
      other_url = rc == GDEFCORE_OK && call.tag_len > 0 &&
                  (lists->listed[at].builtin || report_ok(&call)) &&
                  match_in(lists->declared, lists->declared_len, call.tag,
                      call.tag_len, tag, &tag_len);
    }
    rc = GDEFCORE_OK;
  }
  for (at = 0; at < methods_len; at++) {
    const GDEFCORE_Language_Method * m = &lists->listed[at].m;
    GDEFCORE_Language_Call call;
    char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
    size_t tag_len = 0;
    size_t i;
    /* A method that is not in the URL has nothing to say once there is a
     * winner. */
    if (m->link == NULL && choice->method_len > 0) {
      continue;
    }
    memset(&call, 0, sizeof call);
    call.catalog = catalog;
    call.input = input;
    call.declared = lists->declared;
    call.declared_len = lists->declared_len;
    call.prefixes = lists->prefixes;
    call.prefixes_len = lists->prefixes_len;
    call.hosts = lists->hosts;
    call.hosts_len = lists->hosts_len;
    call.other_url = other_url;
    call.in_url = m->link != NULL;
    rc = m->detect(&call, m->user);
    if (rc == GDEFCORE_ERR_OOM) {
      return rc;
    }
    if (rc != GDEFCORE_OK ||
        (!lists->listed[at].builtin && !report_ok(&call))) {
      choice->uncacheable = 1;
      continue;
    }
    choice->uncacheable = choice->uncacheable || call.uncacheable;
    for (i = 0; i < call.nvary; i++) {
      if (!vary_add(choice->vary, &choice->nvary, call.vary[i],
              strlen(call.vary[i]))) {
        choice->uncacheable = 1;
      }
    }
    if (call.tag_len == 0 ||
        !match_in(lists->declared, lists->declared_len, call.tag, call.tag_len,
            tag, &tag_len)) {
      continue;
    }
    if (m->link != NULL) {
      writers[(*nwriters)++] = m;
    }
    if (choice->prefix_len == 0) {
      choice->prefix_len = call.prefix_len;
    }
    if (choice->method_len == 0) {
      memcpy(choice->tag, tag, tag_len + 1);
      choice->tag_len = tag_len;
      memcpy(choice->method, m->name, m->name_len);
      choice->method[m->name_len] = '\0';
      choice->method_len = m->name_len;
    }
  }
  /* A site with one language answers every request alike. */
  if (word_count(lists->declared, lists->declared_len) < 2) {
    memset(choice->vary, 0, sizeof choice->vary);
    choice->nvary = 0;
  }
  if (choice->method_len == 0) {
    for (first = 0;
         first < lists->declared_len && lists->declared[first] != ' ';
         first++) {
    }
    memcpy(choice->tag, lists->declared, first);
    choice->tag[first] = '\0';
    choice->tag_len = first;
  }
  if (choice->prefix_len > 0) {
    choice->path = input->path + choice->prefix_len;
    choice->path_len = input->path_len - choice->prefix_len;
    if (choice->path_len == 0) {
      choice->path = "/";
      choice->path_len = 1;
    } else if (!gdefcore_language_path_relative(choice->path,
                   choice->path_len) ||
               gdefcore_language_path_excluded(choice->path,
                   choice->path_len)) {
      return GDEFCORE_ERR_INVALID;
    }
  }
  return GDEFCORE_OK;
}

/* What a negotiated request's links are written from. */
typedef struct Links {
  const GDEFCORE_Allocator * alloc;
  const GDEFCORE_Catalog * catalog;
  Lists lists;
  char scheme[8];
  char host[256];
  uint32_t port;
  /* The declared tag chosen, and the methods in the URL that write it. */
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t tag_len;
  const GDEFCORE_Language_Method * writers[GDEFCORE_LANGUAGE_METHODS_MAX];
  size_t nwriters;
  /* The request's path, without its prefix, and its query. */
  char * path;
  size_t path_len;
  char * query;
  size_t query_len;
  /* What the switcher asks with (gdefcore_language_switcher_bind()), and what
   * its questions consulted. */
  int bound;
  GDEFCORE_Language_Input input;
  GDEFCORE_Language_Token_Fn token;
  void * token_user;
  char vary[GDEFCORE_LANGUAGE_VARY_MAX][GDEFCORE_LANGUAGE_VARY_NAME_MAX + 1];
  size_t nvary;
} Links;

static Links * links_new(const GDEFCORE_Catalog * catalog) {
  Links * links =
      (Links *)gcu_allocator_calloc(catalog->alloc, 1, sizeof *links);
  if (links != NULL) {
    links->alloc = catalog->alloc;
    links->catalog = catalog;
  }
  return links;
}

static void links_free(void * data) {
  Links * links = (Links *)data;
  if (links != NULL) {
    gcu_allocator_free(links->alloc, links->path);
    gcu_allocator_free(links->alloc, links->query);
    gcu_allocator_free(links->alloc, links);
  }
}

static char * dup_bytes(const GDEFCORE_Allocator * alloc, const char * s,
    size_t n) {
  char * out;
  if (s == NULL) {
    n = 0;
  }
  out = (char *)gcu_allocator_malloc(alloc, n + 1);
  if (out != NULL) {
    if (n > 0) {
      memcpy(out, s, n);
    }
    out[n] = '\0';
  }
  return out;
}

/* The scheme, host and port of @p input. ERR_LIMIT for one too long to be
 * configured. */
static GDEFCORE_Result links_origin(Links * links,
    const GDEFCORE_Language_Input * input) {
  const char * scheme = input->scheme != NULL ? input->scheme : "https";
  size_t scheme_len = input->scheme != NULL ? input->scheme_len : 5;
  if (scheme_len >= sizeof links->scheme ||
      input->site_host_len >= sizeof links->host) {
    return GDEFCORE_ERR_LIMIT;
  }
  memcpy(links->scheme, scheme, scheme_len);
  links->scheme[scheme_len] = '\0';
  if (input->site_host != NULL && input->site_host_len > 0) {
    memcpy(links->host, input->site_host, input->site_host_len);
    links->host[input->site_host_len] = '\0';
  } else {
    links->host[0] = '\0';
  }
  /* A link to the host being visited stays relative, so which of the
   * languages' hosts that is changes the links. */
  if (input->host != NULL) {
    char name[GDEFCORE_LANGUAGE_HOST_SIZE];
    const char * tag;
    size_t tag_len;
    if (host_split(input->host, input->host_len, name, NULL) &&
        tag_of_host(links->lists.hosts, links->lists.hosts_len, name, &tag,
            &tag_len)) {
      memcpy(links->host, name, strlen(name) + 1);
    }
  }
  links->port = input->site_port;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_language_method_listed(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, int * out) {
  char methods[GDEFCORE_LANGUAGE_METHODS_SIZE];
  size_t methods_len = 0;
  char prefixes[GDEFCORE_LANGUAGE_PREFIXES_SIZE];
  size_t prefixes_len = 0;
  size_t at = 0;
  const char * word;
  size_t len;
  GDEFCORE_Result rc;
  if (catalog == NULL || name == NULL || out == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out = 0;
  rc = load_lists(catalog, methods, &methods_len, prefixes, &prefixes_len);
  while (rc == GDEFCORE_OK &&
         next_word(methods, methods_len, &at, &word, &len)) {
    *out = *out || span_eq(word, len, name, name_len);
  }
  return rc;
}

GDEFCORE_Result gdefcore_language_choose(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Language_Input * input, GDEFCORE_Language_Choice * choice) {
  Lists lists;
  const GDEFCORE_Language_Method * writers[GDEFCORE_LANGUAGE_METHODS_MAX];
  size_t nwriters = 0;
  if (catalog == NULL || input == NULL || input->size != sizeof *input ||
      choice == NULL || choice->size != sizeof *choice) {
    return GDEFCORE_ERR_INVALID;
  }
  return choose(catalog, NULL, input, choice, &lists, writers, &nwriters);
}

GDEFCORE_Result gdefcore_language_negotiate(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_Language_Input * input,
    GDEFCORE_Language_Choice * choice) {
  GDEFCORE_Language_Input in;
  GDEFCORE_Language_Choice own;
  Links * links;
  GDEFCORE_Result rc;
  if (catalog == NULL || request == NULL || input == NULL ||
      input->size != sizeof *input ||
      (choice != NULL && choice->size != sizeof *choice)) {
    return GDEFCORE_ERR_INVALID;
  }
  in = *input;
  if (in.principal == NULL) {
    in.principal = gdefcore_request_principal(request, &in.principal_len);
  }
  memset(&own, 0, sizeof own);
  own.size = sizeof own;
  links = links_new(catalog);
  if (links == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  rc = choose(catalog, request, &in, &own, &links->lists, links->writers,
      &links->nwriters);
  if (rc == GDEFCORE_OK) {
    rc = links_origin(links, &in);
  }
  if (rc == GDEFCORE_OK) {
    memcpy(links->tag, own.tag, own.tag_len + 1);
    links->tag_len = own.tag_len;
    links->path = dup_bytes(links->alloc, own.path, own.path_len);
    links->path_len = own.path_len;
    links->query = dup_bytes(links->alloc, in.query, in.query_len);
    links->query_len = in.query == NULL ? 0 : in.query_len;
    if (links->path == NULL || links->query == NULL) {
      rc = GDEFCORE_ERR_OOM;
    }
  }
  if (rc == GDEFCORE_OK && own.method_len > 0) {
    rc = gdefcore_request_set_language(request, own.tag, own.tag_len);
  }
  if (rc == GDEFCORE_OK && own.uncacheable) {
    gdefcore_request_mark_uncacheable(request);
  }
  if (rc == GDEFCORE_OK) {
    gdefcore_request_keep_links(request, links, links_free);
  } else {
    links_free(links);
  }
  if (choice != NULL) {
    *choice = own;
  }
  return rc;
}

const char * gdefcore_request_language_path(const GDEFCORE_Request * request,
    size_t * out_len) {
  const Links * links = (const Links *)gdefcore_request_links(request);
  return span_of(links == NULL ? NULL : links->path,
      links == NULL ? 0 : links->path_len, out_len);
}

const char * gdefcore_request_language_query(const GDEFCORE_Request * request,
    size_t * out_len) {
  const Links * links = (const Links *)gdefcore_request_links(request);
  return span_of(links == NULL ? NULL : links->query,
      links == NULL ? 0 : links->query_len, out_len);
}

/* ---- what a prefix may not collide with --------------------------------------- */

/* Whether @p segment is a declared language's prefix. */
static int is_prefix(const char * declared, size_t declared_len,
    const char * pairs, size_t pairs_len, const char * segment, size_t len) {
  size_t at = 0;
  const char * tag;
  size_t tag_len;
  while (next_word(declared, declared_len, &at, &tag, &tag_len)) {
    char prefix[GDEFCORE_LANGUAGE_PREFIX_MAX + 1];
    size_t prefix_len = 0;
    prefix_of(pairs, pairs_len, tag, tag_len, prefix, &prefix_len);
    if (span_eq(segment, len, prefix, prefix_len)) {
      return 1;
    }
  }
  return 0;
}

/* A module's route whose first segment is a prefix. @p only, when not NULL,
 * names the one module to look at. */
static GDEFCORE_Result route_collision(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection, const char * only, size_t only_len,
    const char * declared, size_t declared_len, const char * pairs,
    size_t pairs_len, char * why, size_t why_cap) {
  const GDEFCORE_Module_Declared_Route ** routes = NULL;
  size_t n = 0;
  size_t i;
  size_t tenant_len = 0;
  const uint8_t * tenant = gdefcore_catalog_tenant(catalog, &tenant_len);
  GDEFCORE_Host * host = gdefcore_catalog_host(catalog);
  GDEFCORE_Result rc;
  if (host == NULL || tenant == NULL) {
    return GDEFCORE_OK;
  }
  rc = gdefcore_module_routes(host, tenant, tenant_len, projection, &routes,
      &n);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  for (i = 0; i < n && why[0] == '\0'; i++) {
    const char * seg;
    size_t seg_len;
    if ((only != NULL && !span_eq(routes[i]->module, routes[i]->module_len,
                             only, only_len)) ||
        routes[i]->spec.path == NULL) {
      continue;
    }
    first_segment(routes[i]->spec.path, routes[i]->spec.path_len, &seg,
        &seg_len);
    if (is_prefix(declared, declared_len, pairs, pairs_len, seg, seg_len)) {
      snprintf(why, why_cap,
          "The language prefix \"%.*s\" is also where a route of the module "
          "%.*s begins.",
          (int)seg_len, seg, (int)routes[i]->module_len, routes[i]->module);
    }
  }
  gdefcore_module_declared_free(host, routes);
  return GDEFCORE_OK;
}

/* An alias, published or draft, whose first segment is a prefix. */
static GDEFCORE_Result alias_collision(GDEFCORE_Catalog * catalog,
    const char * declared, size_t declared_len, const char * pairs,
    size_t pairs_len, char * why, size_t why_cap) {
  static const char kAlias[] = "core.alias";
  static const int kViewsOf[] = {GDEFCORE_VIEW_PUBLISHED, GDEFCORE_VIEW_DRAFT};
  char ** ids = NULL;
  size_t count = 0;
  size_t i;
  GDEFCORE_Result rc = gdefcore_entity_ids(catalog, kAlias, sizeof kAlias - 1,
      &ids, &count);
  if (rc != GDEFCORE_OK) {
    /* No alias has ever been saved. */
    return rc == GDEFCORE_ERR_INVALID ? GDEFCORE_OK : rc;
  }
  for (i = 0; rc == GDEFCORE_OK && i < count && why[0] == '\0'; i++) {
    size_t v;
    for (v = 0; v < 2 && why[0] == '\0'; v++) {
      char ** texts = NULL;
      size_t * lens = NULL;
      size_t n = 0;
      const char * seg;
      size_t seg_len;
      rc = gdefcore_entity_values(catalog, NULL, kViewsOf[v], ids[i],
          strlen(ids[i]), "en", 2, "path", 4, &texts, &lens, &n);
      if (rc == GDEFCORE_ERR_INVALID) {
        rc = GDEFCORE_OK;
        continue;
      }
      if (rc != GDEFCORE_OK) {
        break;
      }
      if (n > 0) {
        first_segment(texts[0], lens[0], &seg, &seg_len);
        if (is_prefix(declared, declared_len, pairs, pairs_len, seg,
                seg_len)) {
          char safe[65];
          shown(texts[0], lens[0], safe);
          snprintf(why, why_cap,
              "The language prefix \"%.*s\" is also where the path alias "
              "\"%s\" begins.",
              (int)seg_len, seg, safe);
        }
      }
      gdefcore_values_free(catalog, texts, lens, n);
    }
  }
  gdefcore_ids_free(catalog, ids, count);
  return rc;
}

GDEFCORE_Result gdefcore_lang_prefix_collision(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection, const char * declared,
    size_t declared_len, const char * pairs, size_t pairs_len, char * why,
    size_t why_cap) {
  size_t at = 0;
  const char * tag;
  size_t tag_len;
  const char * prefix;
  size_t prefix_len;
  GDEFCORE_Result rc;
  why[0] = '\0';
  /* A pair for a language that is not declared takes effect the day it is, so
   * it is held to the reserved names now. */
  while (next_pair(pairs, pairs_len, &at, &tag, &tag_len, &prefix,
      &prefix_len)) {
    if (gdefcore_language_segment_reserved(prefix, prefix_len)) {
      snprintf(why, why_cap,
          "\"%.*s\" is a path the site serves itself and cannot be a "
          "language's prefix.",
          (int)prefix_len, prefix);
      return GDEFCORE_OK;
    }
  }
  at = 0;
  while (next_word(declared, declared_len, &at, &tag, &tag_len)) {
    char own[GDEFCORE_LANGUAGE_PREFIX_MAX + 1];
    size_t own_len = 0;
    size_t after = at;
    const char * other;
    size_t other_len;
    prefix_of(pairs, pairs_len, tag, tag_len, own, &own_len);
    if (gdefcore_language_segment_reserved(own, own_len)) {
      snprintf(why, why_cap,
          "\"%s\", the prefix of %.*s, is a path the site serves itself.", own,
          (int)tag_len, tag);
      return GDEFCORE_OK;
    }
    while (next_word(declared, declared_len, &after, &other, &other_len)) {
      char theirs[GDEFCORE_LANGUAGE_PREFIX_MAX + 1];
      size_t theirs_len = 0;
      prefix_of(pairs, pairs_len, other, other_len, theirs, &theirs_len);
      if (span_eq(own, own_len, theirs, theirs_len)) {
        snprintf(why, why_cap, "%.*s and %.*s would both have the prefix "
                               "\"%s\".",
            (int)tag_len, tag, (int)other_len, other, own);
        return GDEFCORE_OK;
      }
    }
  }
  rc = route_collision(catalog, projection, NULL, 0, declared, declared_len,
      pairs, pairs_len, why, why_cap);
  if (rc == GDEFCORE_OK && why[0] == '\0') {
    rc = alias_collision(catalog, declared, declared_len, pairs, pairs_len,
        why, why_cap);
  }
  return rc;
}

GDEFCORE_Result gdefcore_lang_module_collision(GDEFCORE_Changeset * changeset,
    char * why, size_t why_cap) {
  GDEFCORE_Catalog * catalog = gdefcore_changeset_catalog(changeset);
  char declared[GDEFCORE_LANGUAGE_LIST_SIZE];
  size_t declared_len = 0;
  char methods[GDEFCORE_LANGUAGE_METHODS_SIZE];
  size_t methods_len = 0;
  char pairs[GDEFCORE_LANGUAGE_PREFIXES_SIZE];
  size_t pairs_len = 0;
  size_t count = gdefcore_changeset_module_count(changeset);
  size_t i;
  GDEFCORE_Result rc = GDEFCORE_OK;
  why[0] = '\0';
  for (i = 0; rc == GDEFCORE_OK && i < count && why[0] == '\0'; i++) {
    const char * name = NULL;
    size_t name_len = 0;
    int enable = 0;
    rc = gdefcore_changeset_module_at(changeset, i, &name, &name_len, &enable);
    if (rc != GDEFCORE_OK || !enable) {
      continue;
    }
    rc = gdefcore_lang_declared(catalog, NULL, declared, &declared_len);
    if (rc == GDEFCORE_OK) {
      rc = load_lists(catalog, methods, &methods_len, pairs, &pairs_len);
    }
    if (rc == GDEFCORE_OK) {
      rc = route_collision(catalog, changeset, name, name_len, declared,
          declared_len, pairs, pairs_len, why, why_cap);
    }
  }
  return rc;
}

GDEFCORE_Result gdefcore_lang_alias_collision(GDEFCORE_Catalog * catalog,
    const char * alias, size_t alias_len, char * why, size_t why_cap) {
  char declared[GDEFCORE_LANGUAGE_LIST_SIZE];
  size_t declared_len = 0;
  char methods[GDEFCORE_LANGUAGE_METHODS_SIZE];
  size_t methods_len = 0;
  char pairs[GDEFCORE_LANGUAGE_PREFIXES_SIZE];
  size_t pairs_len = 0;
  const char * seg;
  size_t seg_len;
  char safe[65];
  GDEFCORE_Result rc;
  why[0] = '\0';
  first_segment(alias, alias_len, &seg, &seg_len);
  shown(seg, seg_len, safe);
  if (gdefcore_language_segment_reserved(seg, seg_len)) {
    snprintf(why, why_cap,
        "A path cannot begin with \"%s\": the site serves that itself.", safe);
    return GDEFCORE_OK;
  }
  rc = gdefcore_lang_declared(catalog, NULL, declared, &declared_len);
  if (rc == GDEFCORE_OK) {
    rc = load_lists(catalog, methods, &methods_len, pairs, &pairs_len);
  }
  if (rc == GDEFCORE_OK &&
      is_prefix(declared, declared_len, pairs, pairs_len, seg, seg_len)) {
    snprintf(why, why_cap,
        "A path cannot begin with \"%s\": it is a language's prefix.", safe);
  }
  return rc;
}

/* ---- writing a link ----------------------------------------------------------- */

/* A call that reads @p reference as a request's path and query. */
static void call_for(const Links * links, const GDEFCORE_Language_Method * m,
    const GDEFCORE_Language_Input * input, GDEFCORE_Language_Call * call) {
  memset(call, 0, sizeof *call);
  call->input = input;
  call->declared = links->lists.declared;
  call->declared_len = links->lists.declared_len;
  call->prefixes = links->lists.prefixes;
  call->prefixes_len = links->lists.prefixes_len;
  call->hosts = links->lists.hosts;
  call->hosts_len = links->lists.hosts_len;
  call->in_url = m->link != NULL;
}

static void input_for(const Links * links,
    const GDEFCORE_Language_Reference * reference,
    GDEFCORE_Language_Input * input) {
  size_t path_end;
  size_t query_end;
  reference_parts(reference, &path_end, &query_end);
  memset(input, 0, sizeof *input);
  input->size = sizeof *input;
  input->scheme = links->scheme;
  input->scheme_len = strlen(links->scheme);
  input->host = links->host;
  input->host_len = strlen(links->host);
  input->site_host = input->host;
  input->site_host_len = input->host_len;
  input->site_port = links->port;
  input->path = reference->s;
  input->path_len = path_end;
  if (query_end > path_end) {
    input->query = reference->s + path_end + 1;
    input->query_len = query_end - path_end - 1;
  }
}

/* The declared language the method @p m reads from @p reference, if any. */
static GDEFCORE_Result reads(const Links * links,
    const GDEFCORE_Language_Method * m,
    GDEFCORE_Language_Reference * reference,
    char tag[GDEFCORE_LANGUAGE_TAG_SIZE], size_t * tag_len) {
  GDEFCORE_Language_Input input;
  GDEFCORE_Language_Call call;
  GDEFCORE_Result rc;
  *tag_len = 0;
  input_for(links, reference, &input);
  call_for(links, m, &input, &call);
  rc = m->detect(&call, m->user);
  /* What was rendered around a failed detection is not cached. */
  reference->unsure =
      reference->unsure || rc != GDEFCORE_OK || call.bad || call.uncacheable;
  if (rc != GDEFCORE_OK) {
    return rc == GDEFCORE_ERR_OOM ? rc : GDEFCORE_OK;
  }
  if (call.tag_len > 0 && !match_in(links->lists.declared,
                              links->lists.declared_len, call.tag,
                              call.tag_len, tag, tag_len)) {
    *tag_len = 0;
  }
  return GDEFCORE_OK;
}

/* Have @p m mark the reference with @p tag, or with an empty one take its mark
 * off. */
static GDEFCORE_Result write_mark(const Links * links,
    const GDEFCORE_Language_Method * m, const char * tag, size_t tag_len,
    GDEFCORE_Language_Reference * reference) {
  GDEFCORE_Language_Input input;
  GDEFCORE_Language_Call call;
  GDEFCORE_Result rc;
  input_for(links, reference, &input);
  /* The method edits the reference; the call shows it only the site. */
  input.path = NULL;
  input.path_len = 0;
  input.query = NULL;
  input.query_len = 0;
  call_for(links, m, &input, &call);
  if (find_builtin(m->name, m->name_len) != NULL) {
    rc = m->link(&call, tag, tag_len, reference, m->user);
    return reference->oom ? GDEFCORE_ERR_OOM : rc;
  }
  {
    char * before =
        dup_bytes(reference->alloc, reference->s, reference->n);
    size_t before_n = reference->n;
    char host[sizeof reference->host];
    memcpy(host, reference->host, sizeof host);
    if (before == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    rc = m->link(&call, tag, tag_len, reference, m->user);
    if (reference->oom) {
      rc = GDEFCORE_ERR_OOM;
    } else if (rc != GDEFCORE_OK) {
      reference->failed = reference->failed || rc != GDEFCORE_ERR_INVALID;
      gcu_allocator_free(reference->alloc, reference->s);
      reference->s = before;
      reference->n = before_n;
      before = NULL;
      memcpy(reference->host, host, sizeof host);
      rc = rc == GDEFCORE_ERR_OOM ? rc : GDEFCORE_ERR_INVALID;
    }
    gcu_allocator_free(reference->alloc, before);
    return rc;
  }
}

/* The enabled methods that mark a path or a query, in order. */
static size_t url_methods(const Links * links,
    const GDEFCORE_Language_Method * out[GDEFCORE_LANGUAGE_METHODS_MAX]) {
  size_t i;
  size_t n = 0;
  for (i = 0; i < links->lists.nlisted; i++) {
    const GDEFCORE_Language_Method * m = &links->lists.listed[i].m;
    if (m->link != NULL && m->link != link_subdomain) {
      out[n++] = m;
    }
  }
  return n;
}

/*
 * Rewrite @p r: with no @p tag, mark it as the request's links are marked,
 * unless it names a language itself; with a tag, so that it is read as that
 * language. ERR_INVALID when it is to be left as it was.
 */
static GDEFCORE_Result rewrite(const Links * links, const char * tag,
    size_t tag_len, GDEFCORE_Language_Reference * r) {
  const GDEFCORE_Language_Method * url[GDEFCORE_LANGUAGE_METHODS_MAX];
  char wanted[GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t wanted_len = 0;
  char got[GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t got_len = 0;
  size_t n = url_methods(links, url);
  size_t i;
  size_t writer;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (tag == NULL) {
    for (i = 0; i < n; i++) {
      rc = reads(links, url[i], r, got, &got_len);
      if (rc != GDEFCORE_OK || got_len > 0) {
        return rc != GDEFCORE_OK ? rc : GDEFCORE_ERR_INVALID;
      }
    }
    for (i = 0; rc == GDEFCORE_OK && i < links->nwriters; i++) {
      if (links->writers[i]->link == link_subdomain) {
        continue; /* a relative link stays on this host */
      }
      rc = write_mark(links, links->writers[i], links->tag, links->tag_len, r);
    }
    return rc;
  }
  if (!match_in(links->lists.declared, links->lists.declared_len, tag, tag_len,
          wanted, &wanted_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  for (i = 0; rc == GDEFCORE_OK && i < n; i++) {
    rc = write_mark(links, url[i], "", 0, r);
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (links->lists.hosts_len > 0 &&
      listed_in(links->lists.methods, links->lists.methods_len,
          GDEFCORE_LANGUAGE_METHOD_SUBDOMAIN)) {
    const char * host = NULL;
    size_t host_len = 0;
    char name[GDEFCORE_LANGUAGE_HOST_SIZE];
    size_t first;
    int own = host_of_tag(links->lists.hosts, links->lists.hosts_len, wanted,
        wanted_len, &host, &host_len);
    for (first = 0; first < links->lists.declared_len &&
                    links->lists.declared[first] != ' ';
         first++) {
    }
    /* A language without a host is said on the default's. */
    if (!own) {
      (void)host_of_tag(links->lists.hosts, links->lists.hosts_len,
          links->lists.declared, first, &host, &host_len);
    }
    if (host != NULL && host_split(host, host_len, name, NULL) &&
        strcmp(name, links->host) != 0) {
      rc = gdefcore_language_reference_set_host(r, host, host_len);
    }
    if (rc != GDEFCORE_OK || own) {
      return rc;
    }
  }
  if (n == 0) {
    return GDEFCORE_OK;
  }
  /* What the marks covered may be no page of the site's. */
  if (!gdefcore_language_path_relative(r->s, r->n) ||
      gdefcore_language_path_excluded(r->s, r->n)) {
    return GDEFCORE_ERR_INVALID;
  }
  /* The first that can express the tag writes it. */
  for (writer = 0; writer < n; writer++) {
    rc = write_mark(links, url[writer], wanted, wanted_len, r);
    if (rc != GDEFCORE_ERR_INVALID) {
      break;
    }
  }
  if (writer == n) {
    return GDEFCORE_ERR_INVALID;
  }
  /* A method above it that reads another language from the result writes
   * too. */
  for (i = 0; rc == GDEFCORE_OK && i < writer; i++) {
    rc = reads(links, url[i], r, got, &got_len);
    if (rc == GDEFCORE_OK && got_len > 0 &&
        !span_eq(got, got_len, wanted, wanted_len)) {
      rc = write_mark(links, url[i], wanted, wanted_len, r);
    }
  }
  return rc;
}

GDEFCORE_Result gdefcore_language_link(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_Language_Input * input,
    const char * reference, size_t reference_len, const char * tag,
    size_t tag_len, char ** out, size_t * out_len) {
  const Links * kept;
  Links * own = NULL;
  GDEFCORE_Language_Reference r;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (out == NULL || out_len == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out = NULL;
  *out_len = 0;
  if (catalog == NULL || request == NULL ||
      (reference == NULL && reference_len != 0) ||
      (tag == NULL && tag_len != 0) ||
      (input != NULL && input->size != sizeof *input)) {
    return GDEFCORE_ERR_INVALID;
  }
  if (reference == NULL) {
    reference = "";
  }
  kept = (const Links *)gdefcore_request_links(request);
  if (kept != NULL && kept->catalog != catalog) {
    kept = NULL;
  }
  if (kept == NULL && tag != NULL) {
    if (input == NULL) {
      return GDEFCORE_ERR_INVALID;
    }
    own = links_new(catalog);
    if (own == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    rc = load_all(catalog, request, &own->lists);
    if (rc == GDEFCORE_OK) {
      rc = links_origin(own, input);
    }
    kept = own;
  }
  memset(&r, 0, sizeof r);
  r.alloc = catalog->alloc;
  if (rc == GDEFCORE_OK && kept != NULL &&
      gdefcore_language_path_relative(reference, reference_len) &&
      !gdefcore_language_path_excluded(reference, reference_len)) {
    if (!reference_set(&r, reference, reference_len)) {
      rc = GDEFCORE_ERR_OOM;
    } else {
      rc = rewrite(kept, tag, tag_len, &r);
      if (r.unsure) {
        gdefcore_request_mark_uncacheable(request);
      }
      if (r.failed) {
        gdefcore_request_mark_uncacheable(request);
        rc = rc == GDEFCORE_ERR_OOM ? rc : GDEFCORE_ERR_INVALID;
      }
      if (rc == GDEFCORE_ERR_INVALID) {
        rc = GDEFCORE_OK;
        gcu_allocator_free(r.alloc, r.s);
        r.s = NULL;
      } else if (rc == GDEFCORE_OK &&
                 (!gdefcore_language_path_relative(r.s, r.n) ||
                     gdefcore_language_path_excluded(r.s, r.n))) {
        gcu_allocator_free(r.alloc, r.s);
        r.s = NULL;
      }
    }
  }
  if (rc == GDEFCORE_OK && r.s != NULL && r.host[0] != '\0') {
    char name[GDEFCORE_LANGUAGE_HOST_SIZE];
    const char * tag_of;
    size_t tag_of_len;
    int known = host_split(r.host, strlen(r.host), name, NULL) &&
                (strcmp(name, kept->host) == 0 ||
                    tag_of_host(kept->lists.hosts, kept->lists.hosts_len,
                        name, &tag_of, &tag_of_len));
    if (known) {
      char origin[sizeof kept->scheme + sizeof r.host + 4];
      int k = snprintf(origin, sizeof origin, "%s://%s", kept->scheme,
          r.host);
      if (k < 0 || !reference_splice(&r, 0, 0, origin, (size_t)k)) {
        rc = GDEFCORE_ERR_OOM;
      }
    } else {
      gcu_allocator_free(r.alloc, r.s);
      r.s = NULL;
    }
  }
  if (rc == GDEFCORE_OK) {
    const char * text = r.s != NULL ? r.s : reference;
    size_t n = r.s != NULL ? r.n : reference_len;
    rc = gdefcore_text_dup(catalog, text, n, out);
    if (rc == GDEFCORE_OK) {
      *out_len = n;
    }
  }
  gcu_allocator_free(r.alloc, r.s);
  links_free(own);
  return rc;
}

GDEFCORE_Result gdefcore_lang_links_key(const GDEFCORE_Request * request,
    char out[GDEFCORE_LANGUAGE_LINKS_KEY_SIZE], size_t * out_len) {
  const Links * links = (const Links *)gdefcore_request_links(request);
  size_t at = 0;
  size_t i;
  int k;
  out[0] = '\0';
  *out_len = 0;
  if (links == NULL) {
    return GDEFCORE_OK;
  }
  k = snprintf(out, GDEFCORE_LANGUAGE_LINKS_KEY_SIZE, "%s;%s;%u", links->scheme,
      links->host, (unsigned)links->port);
  if (k < 0 || (size_t)k >= GDEFCORE_LANGUAGE_LINKS_KEY_SIZE) {
    return GDEFCORE_ERR_LIMIT;
  }
  at = (size_t)k;
  for (i = 0; i < links->nwriters; i++) {
    k = snprintf(out + at, GDEFCORE_LANGUAGE_LINKS_KEY_SIZE - at,
        ";%.*s=%s", (int)links->writers[i]->name_len, links->writers[i]->name,
        links->tag);
    if (k < 0 || (size_t)k >= GDEFCORE_LANGUAGE_LINKS_KEY_SIZE - at) {
      return GDEFCORE_ERR_LIMIT;
    }
    at += (size_t)k;
  }
  for (i = 0; i < links->lists.nlisted; i++) {
    const Listed * l = &links->lists.listed[i];
    if (l->builtin || l->m.link == NULL) {
      continue;
    }
    k = snprintf(out + at, GDEFCORE_LANGUAGE_LINKS_KEY_SIZE - at, ";%.*s@%u",
        (int)l->m.name_len, l->m.name, (unsigned)l->schema);
    if (k < 0 || (size_t)k >= GDEFCORE_LANGUAGE_LINKS_KEY_SIZE - at) {
      return GDEFCORE_ERR_LIMIT;
    }
    at += (size_t)k;
  }
  if (links->lists.hosts_len > 0 &&
      listed_in(links->lists.methods, links->lists.methods_len,
          GDEFCORE_LANGUAGE_METHOD_SUBDOMAIN)) {
    k = snprintf(out + at, GDEFCORE_LANGUAGE_LINKS_KEY_SIZE - at, ";hosts=%s",
        links->lists.hosts);
    if (k < 0 || (size_t)k >= GDEFCORE_LANGUAGE_LINKS_KEY_SIZE - at) {
      return GDEFCORE_ERR_LIMIT;
    }
    at += (size_t)k;
  }
  *out_len = at;
  return GDEFCORE_OK;
}

/* ---- the switcher ------------------------------------------------------- */

GDEFCORE_Result gdefcore_language_switcher_bind(GDEFCORE_Request * request,
    const GDEFCORE_Language_Input * input, GDEFCORE_Language_Token_Fn token,
    void * user) {
  Links * links;
  if (request == NULL || input == NULL || input->size != sizeof *input) {
    return GDEFCORE_ERR_INVALID;
  }
  links = (Links *)gdefcore_request_links(request);
  if (links == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  links->input = *input;
  links->token = token;
  links->token_user = user;
  links->bound = 1;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_language_switcher_vary(
    const GDEFCORE_Request * request,
    char names[GDEFCORE_LANGUAGE_VARY_MAX][GDEFCORE_LANGUAGE_VARY_NAME_MAX + 1],
    size_t * out_count) {
  const Links * links;
  size_t i;
  if (request == NULL || names == NULL || out_count == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  links = (const Links *)gdefcore_request_links(request);
  *out_count = links == NULL ? 0 : links->nvary;
  for (i = 0; i < *out_count; i++) {
    memcpy(names[i], links->vary[i], sizeof links->vary[i]);
  }
  return GDEFCORE_OK;
}

/* The request's headers, with the language cookie the form would set ahead of
 * what the visitor sent. */
typedef struct Trial {
  const GDEFCORE_Language_Input * input;
  const char * cookie;
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  const GDEFCORE_Allocator * alloc;
  char * line;
  /* Set for another language's host, which no cookie of this one reaches. */
  int away;
  int oom;
} Trial;

static int trial_header(void * data, const char * name, size_t name_len,
    const char ** value, size_t * value_len) {
  Trial * trial = (Trial *)data;
  const GDEFCORE_Language_Input * input = trial->input;
  const char * sent = NULL;
  size_t sent_len = 0;
  int have = input->header != NULL &&
             input->header(input->header_data, name, name_len, &sent,
                 &sent_len);
  if (name_len == 6 && ieq(name, name_len, "cookie", 6)) {
    size_t cap = strlen(trial->cookie) + strlen(trial->tag) + sent_len + 4;
    int n;
    if (trial->away) {
      return 0;
    }
    gcu_allocator_free(trial->alloc, trial->line);
    trial->line = (char *)gcu_allocator_malloc(trial->alloc, cap);
    if (trial->line == NULL) {
      trial->oom = 1;
      return 0;
    }
    n = snprintf(trial->line, cap, "%s=%s; %.*s", trial->cookie, trial->tag,
        have ? (int)sent_len : 0, have ? sent : "");
    if (n < 0) {
      return 0;
    }
    *value = trial->line;
    *value_len = (size_t)n;
    return 1;
  }
  if (have) {
    *value = sent;
    *value_len = sent_len;
  }
  return have;
}

/* Point @p sim at the request a visitor following @p dest would make. */
static void trial_destination(GDEFCORE_Language_Input * sim, const char * dest,
    size_t n) {
  size_t at = 0;
  size_t end;
  if (n > 0 && dest[0] != '/') {
    for (at = 0; at < n && dest[at] != ':'; at++) {
    }
    sim->scheme = dest;
    sim->scheme_len = at;
    at = at + 3 < n ? at + 3 : n;
    for (end = at; end < n && dest[end] != '/' && dest[end] != '?'; end++) {
    }
    sim->host = dest + at;
    sim->host_len = end - at;
    at = end;
  }
  for (end = at; end < n && dest[end] != '?'; end++) {
  }
  sim->path = end > at ? dest + at : "/";
  sim->path_len = end > at ? end - at : 1;
  sim->query = end < n ? dest + end + 1 : "";
  sim->query_len = end < n ? n - end - 1 : 0;
}

/* Whether a visitor who took @p item would be shown its language. */
static GDEFCORE_Result trial_takes(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, Links * links, const char * who, int post, int cookie,
    const GDEFCORE_Switch_Item * item, int * out) {
  GDEFCORE_Language_Input sim = links->input;
  GDEFCORE_Language_Choice choice;
  Trial trial;
  GDEFCORE_Result rc;
  size_t i;
  *out = 0;
  memset(&trial, 0, sizeof trial);
  trial.input = &links->input;
  trial.alloc = catalog->alloc;
  trial.away = item->href[0] != '/';
  trial_destination(&sim, item->href, strlen(item->href));
  /* Neither session nor cookie crosses to another host. */
  if (trial.away) {
    who = NULL;
  }
  sim.principal = who;
  sim.principal_len = who == NULL ? 0 : strlen(who);
  if (who != NULL) {
    sim.account_language = item->tag;
    sim.account_language_len = strlen(item->tag);
  }
  if (trial.away || (post && cookie)) {
    trial.cookie = cookie_name(&sim);
    memcpy(trial.tag, item->tag, sizeof trial.tag);
    sim.header = trial_header;
    sim.header_data = &trial;
  }
  memset(&choice, 0, sizeof choice);
  choice.size = sizeof choice;
  rc = gdefcore_language_choose(catalog, &sim, &choice);
  gcu_allocator_free(trial.alloc, trial.line);
  if (trial.oom) {
    return GDEFCORE_ERR_OOM;
  }
  if (rc == GDEFCORE_ERR_INVALID) {
    return GDEFCORE_OK;
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (choice.uncacheable) {
    gdefcore_request_mark_uncacheable(request);
  }
  for (i = 0; i < choice.nvary; i++) {
    if (!vary_add(links->vary, &links->nvary, choice.vary[i],
            strlen(choice.vary[i]))) {
      return GDEFCORE_ERR_LIMIT;
    }
  }
  *out = strcmp(choice.tag, item->tag) == 0;
  return GDEFCORE_OK;
}

void gdefcore_lang_switch_free(GDEFCORE_Catalog * catalog,
    GDEFCORE_Switch * sw) {
  size_t i;
  for (i = 0; i < sw->count; i++) {
    gdefcore_text_free(catalog, sw->items[i].href);
  }
  gcu_allocator_free(catalog->alloc, sw->to);
  sw->count = 0;
  sw->to = NULL;
}

GDEFCORE_Result gdefcore_lang_switch(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, GDEFCORE_Switch * out) {
  Links * links = (Links *)gdefcore_request_links(request);
  char who[GDEFCORE_PUBLIC_ID_LEN + 1];
  const char * principal;
  size_t who_n = 0;
  int cookie = 0;
  size_t at = 0;
  const char * tag;
  size_t tag_len;
  size_t n;
  GDEFCORE_Result rc;
  if (links == NULL || !links->bound || links->catalog != catalog) {
    return GDEFCORE_OK;
  }
  principal = gdefcore_request_principal(request, &who_n);
  out->signed_in = principal != NULL && who_n == GDEFCORE_PUBLIC_ID_LEN;
  if (out->signed_in) {
    memcpy(who, principal, who_n);
    who[who_n] = '\0';
  }
  n = links->path_len + links->query_len + 2;
  out->to = (char *)gcu_allocator_malloc(catalog->alloc, n);
  if (out->to == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  snprintf(out->to, n, "%s%s%s", links->path, links->query_len > 0 ? "?" : "",
      links->query);
  if (!gdefcore_language_path_relative(out->to, strlen(out->to)) ||
      gdefcore_language_path_excluded(out->to, strlen(out->to))) {
    return GDEFCORE_OK;
  }
  rc = gdefcore_language_method_listed(catalog,
      GDEFCORE_LANGUAGE_METHOD_COOKIE,
      sizeof GDEFCORE_LANGUAGE_METHOD_COOKIE - 1, &cookie);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  out->post = out->signed_in || cookie;
  /* A form posts the page back, and a longer one would be refused. */
  if (out->post && strlen(out->to) > GDEFCORE_LANGUAGE_PATH_MAX) {
    return GDEFCORE_OK;
  }
  while (rc == GDEFCORE_OK && out->count < GDEFCORE_LANGUAGE_SWITCH_MAX &&
         next_word(links->lists.declared, links->lists.declared_len, &at, &tag,
             &tag_len)) {
    GDEFCORE_Switch_Item * item = &out->items[out->count];
    size_t href_len = 0;
    int takes = 0;
    if (span_eq(tag, tag_len, links->tag, links->tag_len) ||
        tag_len >= sizeof item->tag) {
      continue;
    }
    memcpy(item->tag, tag, tag_len);
    item->tag[tag_len] = '\0';
    rc = gdefcore_language_link(catalog, request, NULL, out->to,
        strlen(out->to), tag, tag_len, &item->href, &href_len);
    if (rc == GDEFCORE_OK) {
      rc = trial_takes(catalog, request, links, out->signed_in ? who : NULL,
          out->post, cookie, item, &takes);
    }
    if (rc == GDEFCORE_OK && takes) {
      out->count += 1;
    } else {
      gdefcore_text_free(catalog, item->href);
      item->href = NULL;
    }
  }
  if (rc == GDEFCORE_OK && out->count > 0 && out->signed_in &&
      (links->token == NULL ||
          !links->token(links->token_user, out->token, sizeof out->token))) {
    /* A choice that could not be saved would not take. */
    gdefcore_request_mark_uncacheable(request);
    gdefcore_lang_switch_free(catalog, out);
  }
  return rc;
}
