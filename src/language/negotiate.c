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
static int method_name_shape(const char * s, size_t n) {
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
    if (!method_name_shape(word, word_len) ||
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

struct GDEFCORE_Language_Call {
  const GDEFCORE_Language_Input * input;
  const char * declared;
  size_t declared_len;
  const char * prefixes;
  size_t prefixes_len;
  int in_url;
  /* What this method reported. */
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t tag_len;
  size_t prefix_len;
  char vary[GDEFCORE_LANGUAGE_VARY_MAX][GDEFCORE_LANGUAGE_VARY_NAME_MAX + 1];
  size_t nvary;
  int uncacheable;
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

static GDEFCORE_Result detect_cookie(GDEFCORE_Language_Call * call,
    void * user) {
  const char * value = NULL;
  size_t len = 0;
  (void)user;
  gdefcore_language_report_vary(call, "Cookie", 6);
  if (gdefcore_language_call_cookie(call, GDEFCORE_LANGUAGE_COOKIE,
          sizeof GDEFCORE_LANGUAGE_COOKIE - 1, &value, &len)) {
    gdefcore_language_report_tag(call, value, len);
  }
  return GDEFCORE_OK;
}

#define METHOD(method_name, method_label, method_description, fn, url)        \
  {sizeof(GDEFCORE_Language_Method), method_name, sizeof method_name - 1,     \
      method_label, method_description, fn, url, NULL}

static const GDEFCORE_Language_Method kBuiltins[] = {
    METHOD(GDEFCORE_LANGUAGE_METHOD_URL_PREFIX, "URL path prefix",
        "The first part of the path, as in /fr/about.", detect_url_prefix, 1),
    METHOD(GDEFCORE_LANGUAGE_METHOD_BROWSER, "Browser setting",
        "The languages the visitor's browser asks for.", detect_browser, 0),
    METHOD(GDEFCORE_LANGUAGE_METHOD_QUERY, "Query parameter",
        "The language parameter of the URL, as in ?language=fr.",
        detect_query, 1),
    METHOD(GDEFCORE_LANGUAGE_METHOD_COOKIE, "Cookie",
        "The language the visitor chose before, kept in a cookie.",
        detect_cookie, 0),
};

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

/* Fill @p choice. @p request, which may be NULL, only remembers the declared
 * list it reads. */
static GDEFCORE_Result choose(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_Language_Input * input,
    GDEFCORE_Language_Choice * choice) {
  char declared[GDEFCORE_LANGUAGE_LIST_SIZE];
  size_t declared_len = 0;
  char methods[GDEFCORE_LANGUAGE_METHODS_SIZE];
  size_t methods_len = 0;
  char prefixes[GDEFCORE_LANGUAGE_PREFIXES_SIZE];
  size_t prefixes_len = 0;
  size_t at = 0;
  const char * name;
  size_t name_len;
  size_t first;
  GDEFCORE_Result rc;
  memset(choice, 0, sizeof *choice);
  choice->size = sizeof *choice;
  choice->path = "/";
  choice->path_len = 1;
  if (!gdefcore_language_path_relative(input->path, input->path_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  choice->path = input->path;
  choice->path_len = input->path_len;
  rc = gdefcore_lang_declared(catalog, request, declared, &declared_len);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (!gdefcore_language_path_excluded(input->path, input->path_len)) {
    rc = load_lists(catalog, methods, &methods_len, prefixes, &prefixes_len);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
  }
  while (next_word(methods, methods_len, &at, &name, &name_len)) {
    const GDEFCORE_Language_Method * m = find_builtin(name, name_len);
    GDEFCORE_Language_Call call;
    char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
    size_t tag_len = 0;
    size_t i;
    /* A name nothing answers to is skipped. A method that is not in the URL
     * has nothing to say once there is a winner. */
    if (m == NULL || (!m->in_url && choice->method_len > 0)) {
      continue;
    }
    memset(&call, 0, sizeof call);
    call.input = input;
    call.declared = declared;
    call.declared_len = declared_len;
    call.prefixes = prefixes;
    call.prefixes_len = prefixes_len;
    call.in_url = m->in_url;
    rc = m->detect(&call, m->user);
    if (rc == GDEFCORE_ERR_OOM) {
      return rc;
    }
    if (rc != GDEFCORE_OK) {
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
    if (call.tag_len == 0 || !match_in(declared, declared_len, call.tag,
                                 call.tag_len, tag, &tag_len)) {
      continue;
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
  if (word_count(declared, declared_len) < 2) {
    memset(choice->vary, 0, sizeof choice->vary);
    choice->nvary = 0;
  }
  if (choice->method_len == 0) {
    for (first = 0; first < declared_len && declared[first] != ' '; first++) {
    }
    memcpy(choice->tag, declared, first);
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

GDEFCORE_Result gdefcore_language_choose(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Language_Input * input, GDEFCORE_Language_Choice * choice) {
  if (catalog == NULL || input == NULL || input->size != sizeof *input ||
      choice == NULL || choice->size != sizeof *choice) {
    return GDEFCORE_ERR_INVALID;
  }
  return choose(catalog, NULL, input, choice);
}

GDEFCORE_Result gdefcore_language_negotiate(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_Language_Input * input,
    GDEFCORE_Language_Choice * choice) {
  GDEFCORE_Language_Input in;
  GDEFCORE_Language_Choice own;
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
  rc = choose(catalog, request, &in, &own);
  if (rc == GDEFCORE_OK && own.method_len > 0) {
    rc = gdefcore_request_set_language(request, own.tag, own.tag_len);
  }
  if (rc == GDEFCORE_OK && own.uncacheable) {
    gdefcore_request_mark_uncacheable(request);
  }
  if (choice != NULL) {
    *choice = own;
  }
  return rc;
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
