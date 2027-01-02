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
 * Entities, revisions and changesets. A changeset is staged in memory and
 * applied as one write of the storage port: every entity save, draft, state
 * change and revert it holds, the type declarations and module records it
 * changes, and the config epoch's next value commit together or not at all
 * (store.c says what each is on the port).
 */

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/access.h>
#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-core/request.h>
#include <ghoti.io/defiant-core/subject.h>
#include <ghoti.io/defiant-core/menu.h>
#include <ghoti.io/defiant-core/layout.h>
#include <ghoti.io/defiant-core/siteasset.h>
#include <ghoti.io/defiant-core/viewdef.h>
#include <ghoti.io/defiant-core/region.h>
#include <ghoti.io/defiant-core/structure.h>
#include <ghoti.io/defiant-core/settings.h>
#include <ghoti.io/defiant-core/template.h>

#include <ghoti.io/cutil/allocator.h>
#include <ghoti.io/defiant-storage/model.h>
#include <ghoti.io/defiant-storage/query.h>
#include <ghoti.io/regex/compile.h>
#include <ghoti.io/regex/exec.h>
#include <ghoti.io/security/random.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "entity_internal.h"
#include "../view/viewdef_internal.h"
#include "../language/language_internal.h"
#include "layers.h"

#define span_eq gdefcore_ent_span_eq
#define dup_span gdefcore_ent_dup
#define text_clear gdefcore_ent_text_clear
#define text_set gdefcore_ent_text_set
#define map_stor gdefcore_ent_map
#define doc_free gdefcore_ent_doc_free
#define doc_clone gdefcore_ent_doc_clone
#define decls_free gdefcore_ent_decls_free
#define decls_copy gdefcore_ent_decls_copy

/* A refusal's sentence: a field path and a type name, with room to spare. */
enum { kReasonBytes = 1024 };

static const char kAlpha[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

static void limits_fill(GDEFCORE_Limits * limits) {
  limits->max_patch_files = 128;
  limits->max_patch_path = 256;
  limits->max_patch_file = 65536;
  limits->max_patch_total = 1048576;
  limits->max_fields = 64;
  limits->max_values = 32;
  limits->max_value_bytes = 4096;
  limits->max_languages = 32;
}

void gdefcore_limits_default(GDEFCORE_Limits * limits) {
  if (limits == NULL) {
    return;
  }
  limits_fill(limits);
}

static const GDEFCORE_Allocator * use_alloc(const GDEFCORE_Allocator * alloc) {
  return alloc == NULL ? gdefcore_allocator_default() : alloc;
}

static void * mem(const GDEFCORE_Allocator * alloc, size_t n) {
  if (n == 0) {
    n = 1;
  }
  return gcu_allocator_malloc(alloc, n);
}

static void * mem0(const GDEFCORE_Allocator * alloc, size_t n) {
  void * p = mem(alloc, n);
  if (p != NULL) {
    memset(p, 0, n);
  }
  return p;
}

static int u64_put(uint64_t v, char * buf, size_t cap, size_t * out_n) {
  int n = snprintf(buf, cap, "%llu", (unsigned long long)v);
  if (n <= 0 || (size_t)n >= cap) {
    return 0;
  }
  *out_n = (size_t)n;
  return 1;
}

static int u64_get(const char * s, size_t n, uint64_t * out) {
  uint64_t v = 0;
  size_t i;
  if (n == 0) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    unsigned digit;
    if (s[i] < '0' || s[i] > '9') {
      return 0;
    }
    digit = (unsigned)(s[i] - '0');
    if (v > (UINT64_MAX - digit) / 10u) {
      return 0;
    }
    v = v * 10u + digit;
  }
  *out = v;
  return 1;
}

static uint16_t crc10(const uint8_t * p, size_t n) {
  uint16_t crc = 0;
  size_t i;
  int b;
  for (i = 0; i < n; i++) {
    crc = (uint16_t)(crc ^ ((uint16_t)p[i] << 2));
    for (b = 0; b < 8; b++) {
      if ((crc & 0x200u) != 0) {
        crc = (uint16_t)((crc << 1) ^ 0x233u);
      } else {
        crc = (uint16_t)(crc << 1);
      }
      crc = (uint16_t)(crc & 0x3ffu);
    }
  }
  return crc;
}

static int alpha_index(char c) {
  const char * found = strchr(kAlpha, c);
  if (found == NULL) {
    return -1;
  }
  return (int)(found - kAlpha);
}

GDEFCORE_Result gdefcore_id_encode(const uint8_t raw[16],
    char out[GDEFCORE_PUBLIC_ID_LEN + 1]) {
  unsigned acc = 0;
  int bits = 2;
  int k = 0;
  int i;
  uint16_t check;
  if (raw == NULL || out == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  for (i = 0; i < 16; i++) {
    acc = (acc << 8) | raw[i];
    bits += 8;
    while (bits >= 5) {
      bits -= 5;
      out[k++] = kAlpha[(acc >> bits) & 31u];
    }
  }
  check = crc10(raw, 16);
  out[k++] = kAlpha[(check >> 5) & 31u];
  out[k++] = kAlpha[check & 31u];
  out[k] = '\0';
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_id_generate(char out[GDEFCORE_PUBLIC_ID_LEN + 1]) {
  uint8_t raw[16];
  GSEC_Result rc;
  if (out == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gsec_random_bytes(raw, sizeof raw, NULL);
  if (rc == GSEC_ERR_LIMIT) {
    return GDEFCORE_ERR_LIMIT;
  }
  if (rc != GSEC_OK) {
    return GDEFCORE_ERR_IO;
  }
  return gdefcore_id_encode(raw, out);
}

static int decode_body(const char symbols[26], uint8_t raw[16]) {
  uint8_t bits[17];
  int pos = 0;
  int i;
  int b;
  memset(bits, 0, sizeof bits);
  for (i = 0; i < 26; i++) {
    int v = alpha_index(symbols[i]);
    if (v < 0) {
      return 0;
    }
    for (b = 4; b >= 0; b--) {
      if ((v & (1 << b)) != 0) {
        bits[pos / 8] = (uint8_t)(bits[pos / 8] | (uint8_t)(1u << (7 - (pos % 8))));
      }
      pos += 1;
    }
  }
  if ((bits[0] & 0xc0u) != 0) {
    return 0;
  }
  for (i = 0; i < 16; i++) {
    int src = 2 + i * 8;
    unsigned value = 0;
    for (b = 0; b < 8; b++) {
      int at = src + b;
      unsigned bit = (bits[at / 8] >> (7 - (at % 8))) & 1u;
      value = (value << 1) | bit;
    }
    raw[i] = (uint8_t)value;
  }
  return 1;
}

GDEFCORE_Result gdefcore_id_canonical(const char * text, size_t len,
    char out[GDEFCORE_PUBLIC_ID_LEN + 1]) {
  char folded[GDEFCORE_PUBLIC_ID_LEN];
  uint8_t raw[16];
  size_t n = 0;
  size_t i;
  uint16_t check;
  int hi;
  int lo;
  if (text == NULL || out == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  for (i = 0; i < len; i++) {
    unsigned char c = (unsigned char)text[i];
    if (c == '-') {
      continue;
    }
    if (c >= 'a' && c <= 'z') {
      c = (unsigned char)(c - 'a' + 'A');
    }
    if (c == 'I' || c == 'L') {
      c = '1';
    } else if (c == 'O') {
      c = '0';
    }
    if (n >= GDEFCORE_PUBLIC_ID_LEN) {
      return GDEFCORE_ERR_INVALID;
    }
    folded[n++] = (char)c;
  }
  if (n != GDEFCORE_PUBLIC_ID_LEN) {
    return GDEFCORE_ERR_INVALID;
  }
  if (!decode_body(folded, raw)) {
    return GDEFCORE_ERR_INVALID;
  }
  check = crc10(raw, 16);
  hi = alpha_index(folded[26]);
  lo = alpha_index(folded[27]);
  if (hi < 0 || lo < 0 || hi != ((check >> 5) & 31) || lo != (check & 31)) {
    return GDEFCORE_ERR_INVALID;
  }
  return gdefcore_id_encode(raw, out);
}

static int utf8_ok(const uint8_t * s, size_t n) {
  size_t i = 0;
  while (i < n) {
    uint8_t c = s[i];
    size_t need;
    uint32_t cp;
    size_t j;
    uint32_t min;
    if (c <= 0x7fu) {
      i += 1;
      continue;
    }
    if ((c & 0xe0u) == 0xc0u) {
      need = 2;
      cp = c & 0x1fu;
      min = 0x80u;
    } else if ((c & 0xf0u) == 0xe0u) {
      need = 3;
      cp = c & 0x0fu;
      min = 0x800u;
    } else if ((c & 0xf8u) == 0xf0u) {
      need = 4;
      cp = c & 0x07u;
      min = 0x10000u;
    } else {
      return 0;
    }
    if (i + need > n) {
      return 0;
    }
    for (j = 1; j < need; j++) {
      if ((s[i + j] & 0xc0u) != 0x80u) {
        return 0;
      }
      cp = (cp << 6) | (s[i + j] & 0x3fu);
    }
    if (cp < min || cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu)) {
      return 0;
    }
    i += need;
  }
  return 1;
}

static int path_ok(const char * path, size_t n) {
  size_t i;
  size_t start = 0;
  if (path == NULL || n == 0 || path[0] == '/' || path[0] == '\\') {
    return 0;
  }
  for (i = 0; i <= n; i++) {
    if (i == n || path[i] == '/') {
      size_t len = i - start;
      if (len == 0) {
        return 0;
      }
      if (len == 1 && path[start] == '.') {
        return 0;
      }
      if (len == 2 && path[start] == '.' && path[start + 1] == '.') {
        return 0;
      }
      start = i + 1;
    } else if (path[i] == '\\' || path[i] == '\0') {
      return 0;
    }
  }
  return 1;
}

static int module_name_ok(const char * s, size_t n) {
  size_t i;
  if (s == NULL || n == 0 || n > 64) {
    return 0;
  }
  if (s[0] < 'a' || s[0] > 'z') {
    return 0;
  }
  for (i = 1; i < n; i++) {
    char c = s[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
      return 0;
    }
  }
  return 1;
}

static int machine_ok(const char * s, size_t n) {
  size_t dot = n;
  size_t i;
  if (n < 3 || n > 128) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    char c = s[i];
    if (c == '.') {
      if (dot != n) {
        return 0;
      }
      dot = i;
      continue;
    }
    /* A hyphen is allowed in the local part, after the dot and not first or
     * last: `core.template-kind`. The module part keeps to letters, digits
     * and underscore. */
    if (c == '-' && dot != n && i > dot + 1 && i + 1 < n) {
      continue;
    }
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_')) {
      return 0;
    }
  }
  return dot > 0 && dot + 1 < n;
}

static int field_name_ok(const char * s, size_t n) {
  size_t i;
  if (n == 0 || n > 64) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    char c = s[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_')) {
      return 0;
    }
  }
  return 1;
}

static int builtin_name(const char * s, size_t n) {
  return span_eq(s, n, "core.entity_type", 16) ||
         span_eq(s, n, "core.changeset", 14);
}

int gdefcore_ent_target_name_ok(const char * s, size_t n) {
  return machine_ok(s, n) && !builtin_name(s, n);
}

static void op_free(const GDEFCORE_Allocator * alloc, GDEFCORE_Op * op) {
  text_clear(alloc, &op->id);
  text_clear(alloc, &op->type_name);
  text_clear(alloc, &op->machine);
  doc_free(alloc, &op->staged);
  doc_free(alloc, &op->base);
  doc_free(alloc, &op->draft);
  decls_free(alloc, op->decls, op->ndecls);
  op->decls = NULL;
  op->ndecls = 0;
}

typedef struct Grow {
  const GDEFCORE_Allocator * alloc;
  char * p;
  size_t n;
  size_t cap;
  int oom;
} Grow;

static void grow_add(Grow * g, const char * s, size_t n) {
  size_t need;
  char * next;
  if (g->oom || n == 0) {
    return;
  }
  if (g->n > SIZE_MAX - n - 1) {
    g->oom = 1;
    return;
  }
  need = g->n + n + 1;
  if (need > g->cap) {
    size_t cap = g->cap == 0 ? 64 : g->cap;
    while (cap < need) {
      if (cap > SIZE_MAX / 2) {
        g->oom = 1;
        return;
      }
      cap *= 2;
    }
    next = (char *)gcu_allocator_realloc(g->alloc, g->p, cap);
    if (next == NULL) {
      g->oom = 1;
      return;
    }
    g->p = next;
    g->cap = cap;
  }
  memcpy(g->p + g->n, s, n);
  g->n += n;
  g->p[g->n] = '\0';
}

static GDEFCORE_Vals * doc_field(GDEFCORE_Doc * doc, const char * lang,
    size_t lang_len, const char * field, size_t field_len) {
  size_t i;
  size_t j;
  for (i = 0; i < doc->nlangs; i++) {
    if (!span_eq(doc->langs[i].lang.p, doc->langs[i].lang.n, lang, lang_len)) {
      continue;
    }
    for (j = 0; j < doc->langs[i].nfields; j++) {
      if (span_eq(doc->langs[i].fields[j].name.p,
              doc->langs[i].fields[j].name.n, field, field_len)) {
        return &doc->langs[i].fields[j];
      }
    }
  }
  return NULL;
}

static GDEFCORE_Result doc_set_field(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Doc * doc, const GDEFCORE_Limits * limits, const char * lang,
    size_t lang_len, const char * field, size_t field_len,
    const char * const * texts, const size_t * lens, size_t count) {
  size_t i;
  GDEFCORE_Lang * bucket = NULL;
  GDEFCORE_Vals * slot = NULL;
  GDEFCORE_Text * vals;
  for (i = 0; i < doc->nlangs; i++) {
    if (span_eq(doc->langs[i].lang.p, doc->langs[i].lang.n, lang, lang_len)) {
      bucket = &doc->langs[i];
      break;
    }
  }
  if (bucket == NULL) {
    GDEFCORE_Lang * langs;
    if (doc->nlangs >= limits->max_languages) {
      return GDEFCORE_ERR_LIMIT;
    }
    langs = (GDEFCORE_Lang *)gcu_allocator_realloc(
        alloc, doc->langs, (doc->nlangs + 1) * sizeof *langs);
    if (langs == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    doc->langs = langs;
    bucket = &doc->langs[doc->nlangs];
    memset(bucket, 0, sizeof *bucket);
    if (text_set(alloc, &bucket->lang, lang, lang_len) != GDEFCORE_OK) {
      return GDEFCORE_ERR_OOM;
    }
    doc->nlangs += 1;
    if (gdefcore_ent_doc_source(alloc, doc, lang, lang_len) != GDEFCORE_OK) {
      return GDEFCORE_ERR_OOM;
    }
  }
  for (i = 0; i < bucket->nfields; i++) {
    if (span_eq(bucket->fields[i].name.p, bucket->fields[i].name.n, field,
            field_len)) {
      slot = &bucket->fields[i];
      break;
    }
  }
  if (slot == NULL) {
    GDEFCORE_Vals * fields;
    if (bucket->nfields >= limits->max_fields) {
      return GDEFCORE_ERR_LIMIT;
    }
    fields = (GDEFCORE_Vals *)gcu_allocator_realloc(
        alloc, bucket->fields, (bucket->nfields + 1) * sizeof *fields);
    if (fields == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    bucket->fields = fields;
    slot = &bucket->fields[bucket->nfields];
    memset(slot, 0, sizeof *slot);
    if (text_set(alloc, &slot->name, field, field_len) != GDEFCORE_OK) {
      return GDEFCORE_ERR_OOM;
    }
    bucket->nfields += 1;
  }
  vals = (GDEFCORE_Text *)mem0(alloc, (count == 0 ? 1 : count) * sizeof *vals);
  if (vals == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; i < count; i++) {
    if (text_set(alloc, &vals[i], texts[i], lens[i]) != GDEFCORE_OK) {
      size_t k;
      for (k = 0; k <= i; k++) {
        text_clear(alloc, &vals[k]);
      }
      gcu_allocator_free(alloc, vals);
      return GDEFCORE_ERR_OOM;
    }
  }
  /* Values set by the flat API are matched by position (story S6d keeps
   * that for flat callers); only a tree names items by id. Whose a personal
   * value is, is its declaration's to say (story S7), not the read's. */
  gdefcore_ent_vals_clear(alloc, slot);
  slot->vals = vals;
  slot->nvals = count;
  return GDEFCORE_OK;
}

/* Whether @p path is a field directly inside the group at @p group ("" the
 * root group). */
static int directly_in(const GDEFCORE_Text * path, const char * group,
    size_t group_len, const char ** leaf, size_t * leaf_len) {
  const char * rest = path->p;
  size_t rn = path->n;
  if (group_len > 0) {
    if (rn <= group_len + 1 || memcmp(rest, group, group_len) != 0 ||
        rest[group_len] != '.') {
      return 0;
    }
    rest += group_len + 1;
    rn -= group_len + 1;
  }
  if (rn == 0 || memchr(rest, '.', rn) != NULL) {
    return 0;
  }
  *leaf = rest;
  *leaf_len = rn;
  return 1;
}

/* The required groups of the root, and the required fields and items of
 * every group item, are there (story S6d). @p missing receives the name of
 * one that is not, or NULL. */
static int groups_have_required(const GDEFCORE_Lang * l,
    const GDEFCORE_Decl * decls, size_t ndecls, int localized_only,
    const GDEFCORE_Text ** missing) {
  const GDEFCORE_Tree * g = l->groups;
  size_t n = gdefcore_tree_item_count(g);
  size_t d;
  size_t i;
  for (d = 0; d < ndecls; d++) {
    const char * leaf;
    size_t ln;
    if (decls[d].required && decls[d].type == GDEFSTOR_FIELD_GROUP &&
        directly_in(&decls[d].name, NULL, 0, &leaf, &ln) &&
        gdefcore_tree_child_count(g, 0, leaf, ln) == 0) {
      *missing = &decls[d].name;
      return 0;
    }
  }
  for (i = 1; i < n; i++) {
    GDEFCORE_TreeItem it;
    const GDEFCORE_Decl * under;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    if (gdefcore_tree_item(g, i, &it) != GDEFCORE_OK) {
      return 0;
    }
    under = gdefcore_ent_decl_at(decls, ndecls, it.path, it.path_len);
    if (under == NULL || under->type != GDEFSTOR_FIELD_GROUP) {
      continue; /* an item of a multiple field: its value is required by the port */
    }
    if (localized_only &&
        !gdefcore_ent_localized(decls, ndecls, it.path, it.path_len)) {
      continue; /* a shared item: the source's to fill */
    }
    for (d = 0; d < ndecls; d++) {
      const char * leaf;
      size_t ln;
      if (!decls[d].required ||
          !directly_in(&decls[d].name, it.path, it.path_len, &leaf, &ln)) {
        continue;
      }
      if (decls[d].type == GDEFSTOR_FIELD_GROUP || decls[d].many) {
        if (gdefcore_tree_child_count(g, i, leaf, ln) == 0) {
          *missing = &decls[d].name;
          return 0;
        }
      } else {
        const char * text = NULL;
        size_t len = 0;
        if (gdefcore_tree_get(g, i, leaf, ln, &text, &len) != GDEFCORE_OK ||
            text == NULL) {
          *missing = &decls[d].name;
          return 0;
        }
      }
    }
  }
  return 1;
}

/* Whether @p doc has what @p decls require of a published record. @p missing
 * receives the name of a field it lacks, or NULL. */
static int doc_has_required(const GDEFCORE_Doc * doc, const GDEFCORE_Decl * decls,
    size_t ndecls, const GDEFCORE_Text ** missing) {
  size_t i;
  size_t j;
  size_t d;
  *missing = NULL;
  if (doc->nlangs == 0) {
    for (d = 0; d < ndecls; d++) {
      if (decls[d].required &&
          memchr(decls[d].name.p, '.', decls[d].name.n) == NULL) {
        *missing = &decls[d].name;
        return 0;
      }
    }
    return 1;
  }
  for (i = 0; i < doc->nlangs; i++) {
    /* Required of the source language alone, but inside a language's own
     * lists, which are each language's to fill. */
    int source = doc->source.n == 0 ||
                 span_eq(doc->source.p, doc->source.n, doc->langs[i].lang.p,
                     doc->langs[i].lang.n);
    for (d = 0; source && d < ndecls; d++) {
      int found = 0;
      if (!decls[d].required || !gdefcore_ent_decl_flat(&decls[d])) {
        continue;
      }
      for (j = 0; j < doc->langs[i].nfields; j++) {
        if (span_eq(doc->langs[i].fields[j].name.p,
                doc->langs[i].fields[j].name.n, decls[d].name.p,
                decls[d].name.n) &&
            doc->langs[i].fields[j].nvals > 0) {
          found = 1;
          break;
        }
      }
      if (!found) {
        *missing = &decls[d].name;
        return 0;
      }
    }
    if (!groups_have_required(&doc->langs[i], decls, ndecls, !source,
            missing)) {
      return 0;
    }
  }
  return 1;
}

static GDEFCORE_Result join_vals(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Vals * field, char ** out, size_t * out_len) {
  Grow g;
  size_t i;
  memset(&g, 0, sizeof g);
  g.alloc = alloc;
  if (field == NULL) {
    *out = dup_span(alloc, "", 0);
    if (*out == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    *out_len = 0;
    return GDEFCORE_OK;
  }
  for (i = 0; i < field->nvals; i++) {
    if (i > 0) {
      grow_add(&g, ",", 1);
    }
    grow_add(&g, field->vals[i].p, field->vals[i].n);
  }
  if (g.oom) {
    gcu_allocator_free(alloc, g.p);
    return GDEFCORE_ERR_OOM;
  }
  if (g.p == NULL) {
    g.p = dup_span(alloc, "", 0);
    if (g.p == NULL) {
      return GDEFCORE_ERR_OOM;
    }
  }
  *out = g.p;
  *out_len = g.n;
  return GDEFCORE_OK;
}

static int hex_nibble(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  return -1;
}

static char * hex_encode(const GDEFCORE_Allocator * alloc, const char * bytes,
    size_t n) {
  static const char kHex[] = "0123456789abcdef";
  char * out;
  size_t i;
  out = (char *)gcu_allocator_malloc(alloc, n * 2 + 1);
  if (out == NULL) {
    return NULL;
  }
  for (i = 0; i < n; i++) {
    unsigned char c = (unsigned char)bytes[i];
    out[i * 2] = kHex[c >> 4];
    out[i * 2 + 1] = kHex[c & 0x0f];
  }
  out[n * 2] = '\0';
  return out;
}

static int decl_constrained(const GDEFCORE_Decl * decl) {
  return decl->min_len != 0 || decl->max_len != 0 || decl->has_range ||
         decl->pattern.n > 0;
}

/* A logical type's word in a patch's field line (text is the default and is
 * not written). */
static const char * const kTypeWords[] = {NULL, "text", "integer", "decimal",
    "float", "boolean", "date", "datetime", "reference", "group"};

static const char * type_word(int type) {
  return type > GDEFSTOR_FIELD_TEXT && type <= GDEFSTOR_FIELD_GROUP
             ? kTypeWords[type]
             : NULL;
}

/* Strip a trailing ` <word>` from @p body: 1 when it was there. */
static int strip_word(const uint8_t * body, size_t * len, const char * word) {
  size_t n = strlen(word);
  if (*len > n && body[*len - n - 1] == ' ' &&
      memcmp(body + *len - n, word, n) == 0) {
    *len -= n + 1;
    return 1;
  }
  return 0;
}

static GDEFCORE_Result constraint_suffix(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * decl, char ** out, size_t * out_len) {
  char * hex;
  char * text;
  int kn;
  *out = NULL;
  *out_len = 0;
  if (!decl_constrained(decl)) {
    return GDEFCORE_OK;
  }
  hex = hex_encode(alloc, decl->pattern.p == NULL ? "" : decl->pattern.p,
      decl->pattern.n);
  if (hex == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  kn = snprintf(NULL, 0, "|%zu|%zu|%d|%lld|%lld|%s", decl->min_len,
      decl->max_len, decl->has_range ? 1 : 0, (long long)decl->range_min,
      (long long)decl->range_max, hex);
  if (kn < 0) {
    gcu_allocator_free(alloc, hex);
    return GDEFCORE_ERR_LIMIT;
  }
  text = (char *)gcu_allocator_malloc(alloc, (size_t)kn + 1);
  if (text == NULL) {
    gcu_allocator_free(alloc, hex);
    return GDEFCORE_ERR_OOM;
  }
  snprintf(text, (size_t)kn + 1, "|%zu|%zu|%d|%lld|%lld|%s", decl->min_len,
      decl->max_len, decl->has_range ? 1 : 0, (long long)decl->range_min,
      (long long)decl->range_max, hex);
  gcu_allocator_free(alloc, hex);
  *out = text;
  *out_len = (size_t)kn;
  return GDEFCORE_OK;
}

static int parse_u64_span(const char * text, size_t n, uint64_t * out) {
  char buf[32];
  char * end = NULL;
  unsigned long long v;
  if (n == 0 || n >= sizeof buf) {
    return 0;
  }
  memcpy(buf, text, n);
  buf[n] = '\0';
  errno = 0;
  v = strtoull(buf, &end, 10);
  if (end != buf + n || errno == ERANGE) {
    return 0;
  }
  *out = (uint64_t)v;
  return 1;
}

static int parse_i64_span(const char * text, size_t n, int64_t * out) {
  char buf[32];
  char * end = NULL;
  long long v;
  if (n == 0 || n >= sizeof buf) {
    return 0;
  }
  memcpy(buf, text, n);
  buf[n] = '\0';
  errno = 0;
  v = strtoll(buf, &end, 10);
  if (end != buf + n || errno == ERANGE) {
    return 0;
  }
  *out = (int64_t)v;
  return 1;
}

static int split_pipe(const char * text, size_t n, const char ** parts,
    size_t * lens, size_t expect) {
  size_t i;
  size_t start = 0;
  size_t found = 0;
  for (i = 0; i <= n; i++) {
    if (i == n || text[i] == '|') {
      if (found >= expect) {
        return 0;
      }
      parts[found] = text + start;
      lens[found] = i - start;
      found += 1;
      start = i + 1;
    }
  }
  return found == expect;
}

static GDEFCORE_Result fill_constraints(const GDEFCORE_Allocator * alloc,
    const char * text, size_t n, GDEFCORE_Decl * decl) {
  const char * parts[6];
  size_t lens[6];
  uint64_t min_len = 0;
  uint64_t max_len = 0;
  uint64_t has = 0;
  int64_t lo = 0;
  int64_t hi = 0;
  char * pattern = NULL;
  size_t i;
  if (!split_pipe(text, n, parts, lens, 6) ||
      !parse_u64_span(parts[0], lens[0], &min_len) ||
      !parse_u64_span(parts[1], lens[1], &max_len) ||
      !parse_u64_span(parts[2], lens[2], &has) || (has != 0 && has != 1) ||
      !parse_i64_span(parts[3], lens[3], &lo) ||
      !parse_i64_span(parts[4], lens[4], &hi)) {
    return GDEFCORE_ERR_CORRUPT;
  }
  if ((lens[5] % 2) != 0) {
    return GDEFCORE_ERR_CORRUPT;
  }
  if (lens[5] > 0) {
    pattern = (char *)gcu_allocator_malloc(alloc, lens[5] / 2);
    if (pattern == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    for (i = 0; i < lens[5]; i += 2) {
      int hi_n = hex_nibble(parts[5][i]);
      int lo_n = hex_nibble(parts[5][i + 1]);
      if (hi_n < 0 || lo_n < 0) {
        gcu_allocator_free(alloc, pattern);
        return GDEFCORE_ERR_CORRUPT;
      }
      pattern[i / 2] = (char)((hi_n << 4) | lo_n);
    }
    if (text_set(alloc, &decl->pattern, pattern, lens[5] / 2) != GDEFCORE_OK) {
      gcu_allocator_free(alloc, pattern);
      return GDEFCORE_ERR_OOM;
    }
    gcu_allocator_free(alloc, pattern);
  }
  decl->min_len = (size_t)min_len;
  decl->max_len = (size_t)max_len;
  decl->has_range = has ? 1 : 0;
  decl->range_min = lo;
  decl->range_max = hi;
  return GDEFCORE_OK;
}

/* A stored type: the kind, the fields, its public id and its version. A
 * built-in name has no record: it is configuration with no fields. */
static GDEFCORE_Result load_type(GDEFCORE_Catalog * cat, const char * name,
    size_t name_len, int * out_kind, GDEFCORE_Decl ** out_decls,
    size_t * out_n, char ** out_id, size_t * out_id_len,
    uint64_t * out_version) {
  GDEFCORE_EntType t;
  GDEFCORE_Result rc;
  if (out_decls != NULL) {
    *out_decls = NULL;
    *out_n = 0;
  }
  if (out_id != NULL) {
    *out_id = NULL;
    *out_id_len = 0;
  }
  if (out_version != NULL) {
    *out_version = 0;
  }
  if (builtin_name(name, name_len)) {
    if (out_kind != NULL) {
      *out_kind = GDEFCORE_TYPE_CONFIG;
    }
    return GDEFCORE_OK;
  }
  if (!machine_ok(name, name_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_ent_type_load(cat, name, name_len, &t);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (out_kind != NULL) {
    *out_kind = t.kind;
  }
  if (out_version != NULL) {
    *out_version = t.version;
  }
  if (out_id != NULL) {
    *out_id = dup_span(cat->alloc, t.id, GDEFCORE_PUBLIC_ID_LEN);
    if (*out_id == NULL) {
      gdefcore_ent_type_free(cat->alloc, &t);
      return GDEFCORE_ERR_OOM;
    }
    *out_id_len = GDEFCORE_PUBLIC_ID_LEN;
  }
  if (out_decls != NULL) {
    *out_decls = t.decls;
    *out_n = t.ndecls;
    t.decls = NULL;
    t.ndecls = 0;
  }
  gdefcore_ent_type_free(cat->alloc, &t);
  return GDEFCORE_OK;
}

/* Whether a stored type's entities are subjects (story S7). A built-in name
 * has no record and keeps none. */
static GDEFCORE_Result type_subjects_of(GDEFCORE_Catalog * cat,
    const char * name, size_t name_len, int * out) {
  GDEFCORE_EntType t;
  GDEFCORE_Result rc;
  *out = 0;
  if (builtin_name(name, name_len)) {
    return GDEFCORE_OK;
  }
  if (!machine_ok(name, name_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_ent_type_load(cat, name, name_len, &t);
  if (rc == GDEFCORE_OK) {
    *out = t.subjects;
    gdefcore_ent_type_free(cat->alloc, &t);
  }
  return rc;
}

static int field_personal(const GDEFCORE_Field * field) {
  return field->personal ? 1 : 0;
}

static GDEFCORE_Result copy_constraints(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Field * field, GDEFCORE_Decl * decl) {
  decl->min_len = field->min_len;
  decl->max_len = field->max_len;
  decl->has_range = field->has_range ? 1 : 0;
  decl->range_min = field->range_min;
  decl->range_max = field->range_max;
  decl->pattern.p = NULL;
  decl->pattern.n = 0;
  if (field->pattern_len == 0) {
    return GDEFCORE_OK;
  }
  if (field->pattern == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  return text_set(alloc, &decl->pattern, field->pattern, field->pattern_len);
}

static GDEFCORE_Result pattern_compiles(const char * pattern, size_t len) {
  GRX_Regex * re = NULL;
  GRX_Result rr;
  if (len == 0) {
    return GDEFCORE_OK;
  }
  rr = grx_regex_compile_with_allocator(pattern, len, GRX_SYNTAX_ECMASCRIPT,
      GRX_OPT_NONE, NULL, NULL, NULL, &re);
  if (rr == GRX_OK) {
    grx_regex_free(re);
    return GDEFCORE_OK;
  }
  if (rr == GRX_ERR_OOM) {
    return GDEFCORE_ERR_OOM;
  }
  if (rr == GRX_ERR_LIMIT) {
    return GDEFCORE_ERR_LIMIT;
  }
  return GDEFCORE_ERR_INVALID;
}

static int field_type_of(const GDEFCORE_Field * field) {
  return field->type == 0 ? GDEFSTOR_FIELD_TEXT : field->type;
}

static int field_scale_of(const GDEFCORE_Field * field) {
  return field->scale;
}

static int field_indexed_of(const GDEFCORE_Field * field) {
  return field->indexed ? 1 : 0;
}

static const GDEFCORE_Field * field_children(const GDEFCORE_Field * field,
    size_t * out_count) {
  *out_count = field->child_count;
  return field->children;
}

static size_t field_subject(const GDEFCORE_Field * field, const char ** out) {
  if (field->subject_len == 0) {
    *out = NULL;
    return 0;
  }
  *out = field->subject;
  return field->subject_len;
}

/* A field's target types as given: only a reference that is not personal
 * names any, each a type name, once. Which references must name one is
 * check_required_targets()'s. */
static GDEFCORE_Result check_targets(const GDEFCORE_Field * field, int type) {
  size_t i;
  size_t j;
  if (field->target_count == 0) {
    return GDEFCORE_OK;
  }
  if (type != GDEFSTOR_FIELD_REFERENCE || field_personal(field) ||
      field->targets == NULL || field->target_lens == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  if (field->target_count > GDEFSTOR_FIELD_MAX_TARGETS) {
    return GDEFCORE_ERR_LIMIT;
  }
  for (i = 0; i < field->target_count; i++) {
    const char * name = field->targets[i];
    size_t n = field->target_lens[i];
    if (name == NULL || !gdefcore_ent_target_name_ok(name, n)) {
      return GDEFCORE_ERR_INVALID;
    }
    for (j = 0; j < i; j++) {
      if (span_eq(name, n, field->targets[j], field->target_lens[j])) {
        return GDEFCORE_ERR_INVALID;
      }
    }
  }
  return GDEFCORE_OK;
}

/* One group's fields (the root group's at @p depth 0), and every group below
 * them (story S6d). @p total counts the fields at every depth. @p subjects:
 * the type's entities are subjects (::GDEFCORE_TYPE_SUBJECTS). */
static GDEFCORE_Result check_level(const GDEFCORE_Field * fields, size_t count,
    const GDEFCORE_Limits * limits, int depth, size_t * total, int subjects,
    int localized) {
  size_t i;
  size_t j;
  if (fields == NULL && count != 0) {
    return GDEFCORE_ERR_INVALID;
  }
  for (i = 0; i < count; i++) {
    int type;
    int scale;
    const GDEFCORE_Field * kids;
    size_t nkids = 0;
    const char * subject = NULL;
    size_t subject_len;
    if (fields[i].size != sizeof(GDEFCORE_Field) ||
        !field_name_ok(fields[i].name, fields[i].name_len)) {
      return GDEFCORE_ERR_INVALID;
    }
    *total += 1;
    if (*total > limits->max_fields) {
      return GDEFCORE_ERR_LIMIT;
    }
    type = field_type_of(&fields[i]);
    scale = field_scale_of(&fields[i]);
    kids = field_children(&fields[i], &nkids);
    subject_len = field_subject(&fields[i], &subject);
    /* A logical type of the port's. A scale is a decimal's. A group holds
     * fields, and needs the members that say which. */
    if (type < GDEFSTOR_FIELD_TEXT || type > GDEFSTOR_FIELD_GROUP ||
        (type == GDEFSTOR_FIELD_DECIMAL
                ? (scale < 0 || scale > GDEFSTOR_MODEL_MAX_SCALE)
                : scale != 0)) {
      return GDEFCORE_ERR_INVALID;
    }
    {
      GDEFCORE_Result tr = check_targets(&fields[i], type);
      if (tr != GDEFCORE_OK) {
        return tr;
      }
    }
    if (type == GDEFSTOR_FIELD_GROUP) {
      GDEFCORE_Result gr;
      /* A group has no value: nothing personal, indexed or constrained. */
      if (kids == NULL || nkids == 0 || field_personal(&fields[i]) ||
          field_indexed_of(&fields[i]) || subject_len != 0 ||
          fields[i].translatable ||
          fields[i].min_len != 0 || fields[i].max_len != 0 ||
          fields[i].has_range || fields[i].pattern_len != 0) {
        return GDEFCORE_ERR_INVALID;
      }
      if (depth + 1 > GDEFSTOR_MODEL_MAX_DEPTH) {
        return GDEFCORE_ERR_LIMIT;
      }
      gr = check_level(kids, nkids, limits, depth + 1, total, subjects,
          localized || fields[i].per_language);
      if (gr != GDEFCORE_OK) {
        return gr;
      }
    } else if (kids != NULL || nkids != 0) {
      return GDEFCORE_ERR_INVALID;
    }
    if (subject_len != 0) {
      /* The subject source: a single, non-personal reference among its
       * siblings (the port's rule too). */
      int found = 0;
      if (!field_personal(&fields[i]) || subject == NULL ||
          !field_name_ok(subject, subject_len)) {
        return GDEFCORE_ERR_INVALID;
      }
      for (j = 0; j < count; j++) {
        if (j != i && span_eq(fields[j].name, fields[j].name_len, subject,
                          subject_len)) {
          /* It holds a subject id, not a record's: it names no target. */
          if (field_type_of(&fields[j]) != GDEFSTOR_FIELD_REFERENCE ||
              fields[j].many || field_personal(&fields[j]) ||
              fields[j].target_count != 0) {
            return GDEFCORE_ERR_INVALID;
          }
          found = 1;
        }
      }
      if (!found) {
        return GDEFCORE_ERR_INVALID;
      }
    } else if (depth > 0 && field_personal(&fields[i])) {
      /* A personal field inside a group names its subject source (story
       * S6d): a group's item is not the entity, and nothing else says whose
       * the value is. */
      return GDEFCORE_ERR_INVALID;
    } else if (field_personal(&fields[i]) && !subjects) {
      /* A personal field of the root that names no reference takes the
       * entity's own subject (AD-19, story S7), which only a type whose
       * entities are subjects has: with neither, whose the value is would
       * be nobody's to say. */
      return GDEFCORE_ERR_INVALID;
    }
    /* What a language may have of its own (model.h's rules): a value of a
     * scalar, or a list; never both, and neither twice on one path. */
    if ((fields[i].translatable && (fields[i].per_language || localized)) ||
        (fields[i].per_language && (!fields[i].many || localized))) {
      return GDEFCORE_ERR_INVALID;
    }
    if (fields[i].translatable) {
      for (j = 0; j < count; j++) {
        const char * s = NULL;
        size_t n = field_subject(&fields[j], &s);
        if (n > 0 && s != NULL &&
            span_eq(s, n, fields[i].name, fields[i].name_len)) {
          return GDEFCORE_ERR_INVALID;
        }
      }
    }
    if (fields[i].pattern_len > 0) {
      GDEFCORE_Result pr;
      if (fields[i].pattern == NULL ||
          fields[i].pattern_len > limits->max_value_bytes) {
        return fields[i].pattern_len > limits->max_value_bytes
                   ? GDEFCORE_ERR_LIMIT
                   : GDEFCORE_ERR_INVALID;
      }
      pr = pattern_compiles(fields[i].pattern, fields[i].pattern_len);
      if (pr != GDEFCORE_OK) {
        return pr;
      }
    }
    for (j = 0; j < i; j++) {
      if (span_eq(fields[i].name, fields[i].name_len, fields[j].name,
              fields[j].name_len)) {
        return GDEFCORE_ERR_INVALID;
      }
    }
  }
  return GDEFCORE_OK;
}

static GDEFCORE_Result check_fields(const GDEFCORE_Field * fields,
    size_t count, const GDEFCORE_Limits * limits, int subjects) {
  size_t total = 0;
  if (count > limits->max_fields || (fields == NULL && count != 0)) {
    return count > limits->max_fields ? GDEFCORE_ERR_LIMIT
                                      : GDEFCORE_ERR_INVALID;
  }
  return check_level(fields, count, limits, 0, &total, subjects, 0);
}

/* The kind a definition names, without ::GDEFCORE_TYPE_SUBJECTS; 0 when it
 * names none of the kinds. */
static int kind_of(int kind) {
  int base = kind & ~GDEFCORE_TYPE_SUBJECTS;
  return base == GDEFCORE_TYPE_CONTENT || base == GDEFCORE_TYPE_CONFIG ? base
                                                                        : 0;
}

/* Fields at every depth: what fields_to_decls() makes. */
static size_t fields_total(const GDEFCORE_Field * fields, size_t count) {
  size_t n = 0;
  size_t i;
  for (i = 0; i < count; i++) {
    const GDEFCORE_Field * kids;
    size_t nkids = 0;
    n += 1;
    kids = field_children(&fields[i], &nkids);
    if (field_type_of(&fields[i]) == GDEFSTOR_FIELD_GROUP && kids != NULL) {
      n += fields_total(kids, nkids);
    }
  }
  return n;
}

static int span_order(const char * a, size_t an, const char * b, size_t bn) {
  size_t n = an < bn ? an : bn;
  int c = n == 0 ? 0 : memcmp(a, b, n);
  if (c != 0) {
    return c;
  }
  return an < bn ? -1 : (an > bn ? 1 : 0);
}

/* A field's targets into its decl, sorted by bytes. */
static GDEFCORE_Result copy_targets(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Field * field, GDEFCORE_Decl * decl) {
  size_t i;
  size_t j;
  for (i = 0; i < field->target_count; i++) {
    char * copy = dup_span(alloc, field->targets[i], field->target_lens[i]);
    if (copy == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    for (j = i; j > 0 && span_order(decl->targets[j - 1],
                             decl->target_lens[j - 1], copy,
                             field->target_lens[i]) > 0;
        j--) {
      decl->targets[j] = decl->targets[j - 1];
      decl->target_lens[j] = decl->target_lens[j - 1];
    }
    decl->targets[j] = copy;
    decl->target_lens[j] = field->target_lens[i];
    decl->ntargets = i + 1;
  }
  return GDEFCORE_OK;
}

/* Where a path's own name starts. */
static size_t leaf_at(const char * path, size_t n) {
  while (n > 0 && path[n - 1] != '.') {
    n -= 1;
  }
  return n;
}

/* Whether a personal field, one of @p decls or one @p stored keeps (retired
 * ones too), names the field at @p d's path as its subject. */
static int names_a_subject(const GDEFCORE_Decl * decls, size_t n,
    const GDEFSTOR_Type * stored, const GDEFCORE_Decl * d) {
  size_t at = leaf_at(d->name.p, d->name.n);
  const char * leaf = d->name.p + at;
  size_t leaf_len = d->name.n - at;
  size_t count = stored == NULL ? 0 : gdefstor_type_field_count(stored);
  size_t i;
  for (i = 0; i < n; i++) {
    if (decls[i].personal &&
        span_eq(decls[i].name.p, leaf_at(decls[i].name.p, decls[i].name.n),
            d->name.p, at) &&
        span_eq(decls[i].subject.p, decls[i].subject.n, leaf, leaf_len)) {
      return 1;
    }
  }
  for (i = 0; i < count; i++) {
    GDEFSTOR_FieldInfo info;
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    if (gdefstor_type_field(stored, i, &info) == GDEFSTOR_OK &&
        (info.flags & GDEFSTOR_FIELD_PERSONAL) != 0 && info.subject != NULL &&
        span_eq(info.path, leaf_at(info.path, info.path_len), d->name.p, at) &&
        span_eq(info.subject, info.subject_len, leaf, leaf_len)) {
      return 1;
    }
  }
  return 0;
}

/* Every reference names a target, except a personal one and one that holds a
 * subject id, which name none. @p name is the type, whose stored declaration
 * keeps the retired personal fields. */
static GDEFCORE_Result check_required_targets(GDEFCORE_Catalog * cat,
    const char * name, size_t name_len, const GDEFCORE_Decl * decls,
    size_t n) {
  GDEFSTOR_Type * stored = NULL;
  GDEFCORE_Result rc = GDEFCORE_OK;
  GDEFSTOR_Result src = gdefstor_type_get(cat->store,
      (const char *)cat->tenant, cat->tenant_len, name, name_len, &stored);
  size_t i;
  if (src != GDEFSTOR_OK && src != GDEFSTOR_ERR_INVALID) {
    return map_stor(src);
  }
  for (i = 0; rc == GDEFCORE_OK && i < n; i++) {
    const GDEFCORE_Decl * d = &decls[i];
    if (d->type != GDEFSTOR_FIELD_REFERENCE || d->personal) {
      continue;
    }
    if (names_a_subject(decls, n, stored, d) ? d->ntargets != 0
                                              : d->ntargets == 0) {
      rc = GDEFCORE_ERR_INVALID;
    }
  }
  gdefstor_type_free(stored);
  return rc;
}

/* That every target of a type's references is a type @p write can see: one
 * defined before, or one it has defined itself. ::GDEFCORE_ERR_INVALID names
 * the field and the type in @p reason. */
static GDEFCORE_Result check_targets_exist(GDEFSTOR_Write * write,
    const char * name, size_t name_len, const GDEFCORE_Decl * decls, size_t n,
    char * reason, size_t cap) {
  size_t i;
  size_t k;
  for (i = 0; i < n; i++) {
    for (k = 0; k < decls[i].ntargets; k++) {
      GDEFSTOR_Type * t = NULL;
      GDEFSTOR_Result src = gdefstor_write_type_get(write, decls[i].targets[k],
          decls[i].target_lens[k], &t);
      gdefstor_type_free(t);
      if (src == GDEFSTOR_ERR_INVALID) {
        snprintf(reason, cap,
            "field %.*s of %.*s: target type %.*s is not defined",
            (int)decls[i].name.n, decls[i].name.p, (int)name_len, name,
            (int)decls[i].target_lens[k], decls[i].targets[k]);
        return GDEFCORE_ERR_INVALID;
      }
      if (src != GDEFSTOR_OK) {
        return map_stor(src);
      }
    }
  }
  return GDEFCORE_OK;
}

/* check_targets_exist() for every definition of a changeset, once all its
 * operations are in the write; a refusal says which field and type. */
static GDEFCORE_Result changeset_targets_exist(GDEFCORE_Changeset * cs,
    GDEFSTOR_Write * write) {
  char reason[kReasonBytes];
  size_t i;
  for (i = 0; i < cs->nops; i++) {
    const GDEFCORE_Op * op = &cs->ops[i];
    GDEFCORE_Result rc;
    if (op->kind != GDEFCORE_OP_DEFINE) {
      continue;
    }
    reason[0] = '\0';
    rc = check_targets_exist(write, op->machine.p, op->machine.n, op->decls,
        op->ndecls, reason, sizeof reason);
    if (rc != GDEFCORE_OK) {
      if (reason[0] != '\0' && gdefcore_changeset_set_refusal(cs, reason,
                                   strlen(reason)) != GDEFCORE_OK) {
        return GDEFCORE_ERR_OOM;
      }
      return rc;
    }
  }
  return GDEFCORE_OK;
}

static GDEFCORE_Result fill_decls(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Field * fields, size_t count, const char * prefix,
    size_t prefix_len, GDEFCORE_Decl * decls, size_t * at) {
  size_t i;
  for (i = 0; i < count; i++) {
    GDEFCORE_Decl * d = &decls[*at];
    const char * subject = NULL;
    size_t subject_len = field_subject(&fields[i], &subject);
    size_t n = prefix_len + (prefix_len > 0 ? 1 : 0) + fields[i].name_len;
    char * path = (char *)mem(alloc, n + 1);
    GDEFCORE_Result cr;
    if (path == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    if (prefix_len > 0) {
      memcpy(path, prefix, prefix_len);
      path[prefix_len] = '.';
    }
    memcpy(path + n - fields[i].name_len, fields[i].name, fields[i].name_len);
    path[n] = '\0';
    d->name.p = path;
    d->name.n = n;
    *at += 1;
    d->required = fields[i].required ? 1 : 0;
    d->many = fields[i].many ? 1 : 0;
    d->personal = field_personal(&fields[i]);
    d->type = field_type_of(&fields[i]);
    d->scale = field_scale_of(&fields[i]);
    d->indexed = field_indexed_of(&fields[i]);
    d->translatable = fields[i].translatable ? 1 : 0;
    d->per_language = fields[i].per_language ? 1 : 0;
    cr = copy_constraints(alloc, &fields[i], d);
    if (cr == GDEFCORE_OK) {
      cr = copy_targets(alloc, &fields[i], d);
    }
    if (cr == GDEFCORE_OK && subject_len > 0) {
      cr = text_set(alloc, &d->subject, subject, subject_len);
    }
    if (cr != GDEFCORE_OK) {
      return cr;
    }
    if (d->type == GDEFSTOR_FIELD_GROUP) {
      size_t nkids = 0;
      const GDEFCORE_Field * kids = field_children(&fields[i], &nkids);
      cr = fill_decls(alloc, kids, nkids, path, n, decls, at);
      if (cr != GDEFCORE_OK) {
        return cr;
      }
    }
  }
  return GDEFCORE_OK;
}

/* A type's fields as decls: every field at every depth, in pre-order, each
 * named by its path (story S6d). */
static GDEFCORE_Result fields_to_decls(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Field * fields, size_t count, GDEFCORE_Decl ** out,
    size_t * out_n) {
  GDEFCORE_Decl * decls;
  size_t total = fields_total(fields, count);
  size_t at = 0;
  GDEFCORE_Result rc;
  *out = NULL;
  *out_n = 0;
  if (total == 0) {
    return GDEFCORE_OK;
  }
  decls = (GDEFCORE_Decl *)mem0(alloc, total * sizeof *decls);
  if (decls == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  rc = fill_decls(alloc, fields, count, NULL, 0, decls, &at);
  if (rc != GDEFCORE_OK || at != total) {
    decls_free(alloc, decls, total);
    return rc != GDEFCORE_OK ? rc : GDEFCORE_ERR_INTERNAL;
  }
  *out = decls;
  *out_n = total;
  return GDEFCORE_OK;
}

int gdefcore_ent_decl_flat(const GDEFCORE_Decl * d) {
  return d->type != GDEFSTOR_FIELD_GROUP &&
         memchr(d->name.p, '.', d->name.n) == NULL;
}

const GDEFCORE_Decl * gdefcore_ent_decl_at(const GDEFCORE_Decl * decls,
    size_t n, const char * path, size_t path_len) {
  size_t i;
  for (i = 0; i < n; i++) {
    if (span_eq(decls[i].name.p, decls[i].name.n, path, path_len)) {
      return &decls[i];
    }
  }
  return NULL;
}

/* The @p index th field the flat calls see: a field of the root group that
 * holds values (story S6d). NULL past the end. */
static const GDEFCORE_Decl * flat_decl(const GDEFCORE_Decl * decls, size_t n,
    size_t index) {
  size_t i;
  for (i = 0; i < n; i++) {
    if (gdefcore_ent_decl_flat(&decls[i])) {
      if (index == 0) {
        return &decls[i];
      }
      index -= 1;
    }
  }
  return NULL;
}

static size_t flat_count(const GDEFCORE_Decl * decls, size_t n) {
  size_t i;
  size_t c = 0;
  for (i = 0; i < n; i++) {
    c += gdefcore_ent_decl_flat(&decls[i]) ? 1u : 0u;
  }
  return c;
}

GDEFCORE_Result gdefcore_catalog_open(GDEFSTOR_Store * store,
    const uint8_t * tenant, size_t tenant_len, const GDEFCORE_Limits * limits,
    const GDEFCORE_Allocator * allocator, GDEFCORE_Catalog ** out_catalog) {
  GDEFCORE_Catalog * cat;
  if (store == NULL || tenant == NULL || tenant_len == 0 ||
      out_catalog == NULL || (tenant_len == 1 && tenant[0] == 0x01)) {
    return GDEFCORE_ERR_INVALID;
  }
  allocator = use_alloc(allocator);
  cat = (GDEFCORE_Catalog *)mem0(allocator, sizeof *cat);
  if (cat == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  cat->tenant = (uint8_t *)mem(allocator, tenant_len);
  if (cat->tenant == NULL) {
    gcu_allocator_free(allocator, cat);
    return GDEFCORE_ERR_OOM;
  }
  memcpy(cat->tenant, tenant, tenant_len);
  cat->tenant_len = tenant_len;
  cat->store = store;
  cat->alloc = allocator;
  if (limits == NULL) {
    limits_fill(&cat->limits);
  } else {
    cat->limits = *limits;
  }
  if (GCU_MUTEX_CREATE(cat->cache_lock) != 0) {
    gcu_allocator_free(allocator, cat->tenant);
    gcu_allocator_free(allocator, cat);
    return GDEFCORE_ERR_OOM;
  }
  cat->cache_lock_made = 1;
  gcu_atomic_size_init(&cat->doc_reads, 0);
  *out_catalog = cat;
  return GDEFCORE_OK;
}

size_t gdefcore_catalog_doc_reads(const GDEFCORE_Catalog * catalog) {
  return catalog == NULL ? 0 : gcu_atomic_size_load(&catalog->doc_reads);
}

GDEFCORE_Result gdefcore_catalog_cache(GDEFCORE_Catalog * catalog,
    const char * name, GDEFCORE_Catalog_Create_Fn create,
    GDEFCORE_Catalog_Release_Fn release, void * ctx, void ** out_object) {
  size_t i;
  size_t n;
  void * object;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (catalog == NULL || name == NULL || create == NULL || out_object == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  n = strlen(name);
  if (n == 0 || n >= sizeof catalog->caches[0].name) {
    return GDEFCORE_ERR_INVALID;
  }
  if (GCU_MUTEX_LOCK(catalog->cache_lock) != 0) {
    return GDEFCORE_ERR_INTERNAL;
  }
  for (i = 0; i < catalog->ncaches; i++) {
    if (strcmp(catalog->caches[i].name, name) == 0) {
      *out_object = catalog->caches[i].object;
      (void)GCU_MUTEX_UNLOCK(catalog->cache_lock);
      return GDEFCORE_OK;
    }
  }
  if (catalog->ncaches >= sizeof catalog->caches / sizeof catalog->caches[0]) {
    rc = GDEFCORE_ERR_LIMIT;
  } else {
    object = create(ctx);
    if (object == NULL) {
      rc = GDEFCORE_ERR_OOM;
    } else {
      memcpy(catalog->caches[catalog->ncaches].name, name, n + 1);
      catalog->caches[catalog->ncaches].object = object;
      catalog->caches[catalog->ncaches].release = release;
      catalog->ncaches += 1;
      *out_object = object;
    }
  }
  (void)GCU_MUTEX_UNLOCK(catalog->cache_lock);
  return rc;
}

static GDEFCORE_Result read_epoch(GDEFCORE_Catalog * cat, uint64_t * out) {
  return map_stor(gdefstor_counter_peek(cat->store, (const char *)cat->tenant,
      cat->tenant_len, GDEFCORE_ENT_EPOCH, sizeof GDEFCORE_ENT_EPOCH - 1, out));
}

GDEFCORE_Result gdefcore_epoch(GDEFCORE_Catalog * catalog, uint64_t * out_epoch) {
  if (catalog == NULL || out_epoch == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  return read_epoch(catalog, out_epoch);
}

/* The port's clock for a write: the request's, else the wall's. */
static int64_t now_ms(const GDEFCORE_Changeset * cs) {
  if (cs != NULL && cs->job_key.p != NULL) {
    return cs->job_now; /* a scheduled publish runs at its runner's now */
  }
  if (cs != NULL && cs->request != NULL) {
    return gdefcore_request_time(cs->request) * 1000;
  }
  return (int64_t)time(NULL) * 1000;
}

/* A type written, new or again: its record and its port declaration. A new
 * type gets a public id; every definition moves its version. */
static GDEFCORE_Result write_type(GDEFCORE_Catalog * cat, GDEFSTOR_Write * write,
    const char * name, size_t name_len, int kind, int subjects,
    const GDEFCORE_Decl * decls, size_t ndecls, const char * existing_id,
    uint64_t existing_version) {
  GDEFCORE_EntType t;
  GDEFCORE_Result rc;
  memset(&t, 0, sizeof t);
  t.kind = kind;
  t.subjects = subjects ? 1 : 0;
  if (existing_id != NULL) {
    memcpy(t.id, existing_id, GDEFCORE_PUBLIC_ID_LEN);
    t.id[GDEFCORE_PUBLIC_ID_LEN] = '\0';
  } else {
    rc = gdefcore_id_generate(t.id);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
  }
  if (existing_version == UINT64_MAX) {
    return GDEFCORE_ERR_LIMIT;
  }
  t.version = existing_version + 1;
  t.decls = (GDEFCORE_Decl *)decls;
  t.ndecls = ndecls;
  return gdefcore_ent_type_write(cat, write, name, name_len, &t);
}

GDEFCORE_Result gdefcore_type_define(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, int kind, const GDEFCORE_Field * fields,
    size_t field_count) {
  GDEFSTOR_Write * write = NULL;
  GDEFCORE_Decl * decls = NULL;
  size_t ndecls = 0;
  GDEFCORE_Result rc;
  int existing = 0;
  if (catalog == NULL || !machine_ok(name, name_len) || kind_of(kind) == 0 ||
      builtin_name(name, name_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = check_fields(fields, field_count, &catalog->limits,
      (kind & GDEFCORE_TYPE_SUBJECTS) != 0);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = load_type(catalog, name, name_len, &existing, NULL, NULL, NULL, NULL,
      NULL);
  if (rc == GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  if (rc != GDEFCORE_ERR_INVALID) {
    return rc;
  }
  rc = fields_to_decls(catalog->alloc, fields, field_count, &decls, &ndecls);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = check_required_targets(catalog, name, name_len, decls, ndecls);
  if (rc != GDEFCORE_OK) {
    decls_free(catalog->alloc, decls, ndecls);
    return rc;
  }
  rc = map_stor(gdefstor_write_begin(catalog->store, (const char *)catalog->tenant,
      catalog->tenant_len, NULL, &write));
  if (rc != GDEFCORE_OK) {
    decls_free(catalog->alloc, decls, ndecls);
    return rc;
  }
  gdefcore_ent_schema_reset(catalog);
  rc = gdefcore_ent_core_check(catalog, write);
  if (rc != GDEFCORE_OK) {
    decls_free(catalog->alloc, decls, ndecls);
    gdefstor_write_abort(write);
    return rc;
  }
  rc = write_type(catalog, write, name, name_len, kind_of(kind),
      (kind & GDEFCORE_TYPE_SUBJECTS) != 0, decls, ndecls, NULL, 0);
  if (rc == GDEFCORE_OK) {
    /* Read through the write, so a type may name itself. */
    char reason[kReasonBytes];
    rc = check_targets_exist(write, name, name_len, decls, ndecls, reason,
        sizeof reason);
  }
  decls_free(catalog->alloc, decls, ndecls);
  if (rc != GDEFCORE_OK) {
    gdefstor_write_abort(write);
    return rc;
  }
  return map_stor(gdefstor_write_commit(write));
}

GDEFCORE_Result gdefcore_type_field_type(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, size_t index, int * out_type,
    int * out_scale) {
  GDEFCORE_Decl * decls = NULL;
  size_t n = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_type == NULL || out_scale == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = load_type(catalog, name, name_len, NULL, &decls, &n, NULL, NULL, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  {
    const GDEFCORE_Decl * d = flat_decl(decls, n, index);
    if (d == NULL) {
      decls_free(catalog->alloc, decls, n);
      return GDEFCORE_ERR_INVALID;
    }
    *out_type = d->type;
    *out_scale = d->scale;
  }
  decls_free(catalog->alloc, decls, n);
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_entity_create(GDEFCORE_Catalog * catalog,
    const char * type_name, size_t type_len,
    char out_id[GDEFCORE_PUBLIC_ID_LEN + 1], uint64_t * out_row) {
  int kind = 0;
  int subjects = 0;
  GDEFSTOR_Write * write = NULL;
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  char sid[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_Result rc;
  if (catalog == NULL || out_id == NULL || builtin_name(type_name, type_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = load_type(catalog, type_name, type_len, &kind, NULL, NULL, NULL, NULL,
      NULL);
  if (rc == GDEFCORE_OK) {
    rc = type_subjects_of(catalog, type_name, type_len, &subjects);
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (subjects && catalog->subjects == NULL) {
    /* The entity's own subject is made with it, and needs the keys. */
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_id_generate(id);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (subjects) {
    /* Story S7: a type whose entities are subjects gets one per entity, its
     * key made in the key store now (a subject's creation is one of the
     * writes the key store takes, AD-19), kept with the entity below. */
    rc = gdefcore_subject_create(catalog->subjects, sid);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
  }
  rc = map_stor(gdefstor_write_begin(catalog->store,
      (const char *)catalog->tenant, catalog->tenant_len, NULL, &write));
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* The id is reserved by a draft with no content: the entity, with its
   * creator, is made at its first save (story S6b). The empty draft is the
   * type's data like any other, stamped as such (AD-15). */
  gdefcore_ent_schema_reset(catalog);
  rc = gdefcore_ent_core_check(catalog, write);
  {
    char stamp[GDEFSTOR_SCHEMA_MAX_BYTES + 1];
    size_t stamp_len = 0;
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_ent_type_stamp(catalog, write, type_name, type_len, stamp,
          &stamp_len);
    }
    if (rc == GDEFCORE_OK) {
      rc = map_stor(gdefstor_draft_put(write, type_name, type_len, id,
          GDEFCORE_PUBLIC_ID_LEN, 0, stamp, stamp_len, NULL, 0));
    }
  }
  if (rc == GDEFCORE_OK && subjects) {
    rc = map_stor(gdefstor_record_put(write, GDEFCORE_ENT_SUBJECT_NS,
        sizeof GDEFCORE_ENT_SUBJECT_NS - 1, id, GDEFCORE_PUBLIC_ID_LEN,
        GDEFCORE_SCHEMA_CORE_STAMP, sizeof GDEFCORE_SCHEMA_CORE_STAMP - 1,
        (const uint8_t *)sid, GDEFCORE_PUBLIC_ID_LEN));
  }
  if (rc != GDEFCORE_OK) {
    gdefstor_write_abort(write);
    return rc;
  }
  rc = map_stor(gdefstor_write_commit(write));
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  memcpy(out_id, id, GDEFCORE_PUBLIC_ID_LEN + 1);
  if (out_row != NULL) {
    *out_row = 0;
  }
  return GDEFCORE_OK;
}

void gdefcore_catalog_bind_subjects(GDEFCORE_Catalog * catalog,
    struct GDEFCORE_Subjects * subjects) {
  if (catalog != NULL) {
    catalog->subjects = subjects;
  }
}

struct GDEFCORE_Subjects * gdefcore_catalog_subjects(
    const GDEFCORE_Catalog * catalog) {
  return catalog == NULL ? NULL : catalog->subjects;
}

GDEFCORE_Result gdefcore_entity_subject(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len,
    char out_subject[GDEFCORE_PUBLIC_ID_LEN + 1]) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  char sid[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  int found = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_subject == NULL ||
      gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_ent_lookup(catalog, canon, &look);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_own_subject(catalog, canon, sid, &found);
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (!found) {
    return GDEFCORE_ERR_INVALID;
  }
  memcpy(out_subject, sid, GDEFCORE_PUBLIC_ID_LEN + 1);
  return GDEFCORE_OK;
}

void gdefcore_catalog_destroy(GDEFCORE_Catalog * catalog) {
  if (catalog == NULL) {
    return;
  }
  {
    size_t i;
    for (i = 0; i < catalog->ncaches; i++) {
      if (catalog->caches[i].release != NULL) {
        catalog->caches[i].release(catalog->caches[i].object);
      }
    }
  }
  if (catalog->cache_lock_made) {
    (void)GCU_MUTEX_DESTROY(catalog->cache_lock);
  }
  gcu_allocator_free(catalog->alloc, catalog->tenant);
  gcu_allocator_free(catalog->alloc, catalog);
}

void gdefcore_text_free(GDEFCORE_Catalog * catalog, char * text) {
  if (catalog == NULL) {
    return;
  }
  gcu_allocator_free(catalog->alloc, text);
}

GDEFCORE_Result gdefcore_type_kind(GDEFCORE_Catalog * catalog, const char * name,
    size_t name_len, int * out_kind) {
  if (catalog == NULL || out_kind == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  return load_type(catalog, name, name_len, out_kind, NULL, NULL, NULL, NULL,
      NULL);
}

GDEFCORE_Result gdefcore_type_names(GDEFCORE_Catalog * catalog, int kind, char *** out_names,
    size_t ** out_lens, size_t * out_count) {
  char ** names = NULL;
  size_t * lens = NULL;
  size_t n = 0;
  size_t cap = 0;
  uint64_t offset = 0;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (catalog == NULL || out_names == NULL || out_lens == NULL || out_count == NULL ||
      (kind != GDEFCORE_TYPE_CONTENT && kind != GDEFCORE_TYPE_CONFIG)) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_names = NULL;
  *out_lens = NULL;
  *out_count = 0;
  for (;;) {
    GDEFSTOR_RecordList * list = NULL;
    size_t count;
    size_t i;
    rc = gdefcore_ent_map(gdefstor_record_list(catalog->store, (const char *)catalog->tenant,
        catalog->tenant_len, GDEFCORE_ENT_TYPE_NS, sizeof GDEFCORE_ENT_TYPE_NS - 1, "", 0, offset,
        GDEFSTOR_RECORD_MAX_PAGE, &list));
    if (rc != GDEFCORE_OK) {
      break;
    }
    count = gdefstor_record_list_count(list);
    for (i = 0; rc == GDEFCORE_OK && i < count; i++) {
      const char * key = NULL;
      size_t key_len = 0;
      const uint8_t * bytes = NULL;
      size_t blen = 0;
      GDEFCORE_EntType t;
      char * copy;
      rc = gdefcore_ent_map(gdefstor_record_list_item(list, i, &key, &key_len, &bytes, &blen, NULL, NULL));
      if (rc != GDEFCORE_OK) {
        break;
      }
      rc = gdefcore_ent_type_load(catalog, key, key_len, &t);
      if (rc == GDEFCORE_ERR_INVALID) {
        rc = GDEFCORE_OK;   /* a record that is not a type of this tenant's */
        continue;
      }
      if (rc != GDEFCORE_OK) {
        break;
      }
      if (t.kind != kind) {
        gdefcore_ent_type_free(catalog->alloc, &t);
        continue;
      }
      gdefcore_ent_type_free(catalog->alloc, &t);
      if (n == cap) {
        size_t next = cap == 0 ? 16 : cap * 2;
        char ** nn = (char **)gcu_allocator_realloc(catalog->alloc, names, next * sizeof *nn);
        size_t * nl;
        if (nn == NULL) {
          rc = GDEFCORE_ERR_OOM;
          break;
        }
        names = nn;
        nl = (size_t *)gcu_allocator_realloc(catalog->alloc, lens, next * sizeof *nl);
        if (nl == NULL) {
          rc = GDEFCORE_ERR_OOM;
          break;
        }
        lens = nl;
        cap = next;
      }
      copy = dup_span(catalog->alloc, key, key_len);
      if (copy == NULL) {
        rc = GDEFCORE_ERR_OOM;
        break;
      }
      names[n] = copy;
      lens[n] = key_len;
      n += 1;
    }
    gdefstor_record_list_free(list);
    if (rc != GDEFCORE_OK || count < GDEFSTOR_RECORD_MAX_PAGE) {
      break;
    }
    offset += count;
  }
  if (rc != GDEFCORE_OK) {
    gdefcore_values_free(catalog, names, lens, n);
    return rc;
  }
  *out_names = names;
  *out_lens = lens;
  *out_count = n;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_type_subjects(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, int * out_subjects) {
  int subjects = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_subjects == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = load_type(catalog, name, name_len, NULL, NULL, NULL, NULL, NULL, NULL);
  if (rc == GDEFCORE_OK) {
    rc = type_subjects_of(catalog, name, name_len, &subjects);
  }
  if (rc == GDEFCORE_OK) {
    *out_subjects = subjects;
  }
  return rc;
}

GDEFCORE_Result gdefcore_type_field_count(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, size_t * out_count) {
  GDEFCORE_Decl * decls = NULL;
  size_t n = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_count == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = load_type(catalog, name, name_len, NULL, &decls, &n, NULL, NULL, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  *out_count = flat_count(decls, n);
  decls_free(catalog->alloc, decls, n);
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_type_field(GDEFCORE_Catalog * catalog, const char * name,
    size_t name_len, size_t index, char ** out_name, size_t * out_name_len,
    int * out_required, int * out_many) {
  GDEFCORE_Decl * decls = NULL;
  size_t n = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_name == NULL || out_name_len == NULL ||
      out_required == NULL || out_many == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = load_type(catalog, name, name_len, NULL, &decls, &n, NULL, NULL, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  {
    const GDEFCORE_Decl * d = flat_decl(decls, n, index);
    if (d == NULL) {
      decls_free(catalog->alloc, decls, n);
      return GDEFCORE_ERR_INVALID;
    }
    *out_name = dup_span(catalog->alloc, d->name.p, d->name.n);
    if (*out_name == NULL) {
      decls_free(catalog->alloc, decls, n);
      return GDEFCORE_ERR_OOM;
    }
    *out_name_len = d->name.n;
    *out_required = d->required;
    *out_many = d->many;
  }
  decls_free(catalog->alloc, decls, n);
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_type_field_personal(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, size_t index, int * out_personal) {
  GDEFCORE_Decl * decls = NULL;
  size_t n = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_personal == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = load_type(catalog, name, name_len, NULL, &decls, &n, NULL, NULL, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (flat_decl(decls, n, index) == NULL) {
    decls_free(catalog->alloc, decls, n);
    return GDEFCORE_ERR_INVALID;
  }
  *out_personal = flat_decl(decls, n, index)->personal ? 1 : 0;
  decls_free(catalog->alloc, decls, n);
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_type_field_constraints(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, size_t index, size_t * out_min_len,
    size_t * out_max_len, int * out_has_range, int64_t * out_range_min,
    int64_t * out_range_max, char ** out_pattern, size_t * out_pattern_len) {
  GDEFCORE_Decl * decls = NULL;
  size_t n = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_min_len == NULL || out_max_len == NULL ||
      out_has_range == NULL || out_range_min == NULL || out_range_max == NULL ||
      out_pattern == NULL || out_pattern_len == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = load_type(catalog, name, name_len, NULL, &decls, &n, NULL, NULL, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (flat_decl(decls, n, index) == NULL) {
    decls_free(catalog->alloc, decls, n);
    return GDEFCORE_ERR_INVALID;
  }
  {
    const GDEFCORE_Decl * d = flat_decl(decls, n, index);
    char * pattern = NULL;
    size_t pattern_len = 0;
    if (d->pattern.n > 0) {
      pattern = dup_span(catalog->alloc, d->pattern.p, d->pattern.n);
      if (pattern == NULL) {
        decls_free(catalog->alloc, decls, n);
        return GDEFCORE_ERR_OOM;
      }
      pattern_len = d->pattern.n;
    }
    *out_min_len = d->min_len;
    *out_max_len = d->max_len;
    *out_has_range = d->has_range ? 1 : 0;
    *out_range_min = d->range_min;
    *out_range_max = d->range_max;
    *out_pattern = pattern;
    *out_pattern_len = pattern_len;
  }
  decls_free(catalog->alloc, decls, n);
  return GDEFCORE_OK;
}

static void changeset_free_ops(GDEFCORE_Changeset * cs) {
  size_t i;
  for (i = 0; i < cs->nops; i++) {
    op_free(cs->catalog->alloc, &cs->ops[i]);
  }
  gcu_allocator_free(cs->catalog->alloc, cs->ops);
  cs->ops = NULL;
  cs->nops = 0;
  for (i = 0; i < cs->nlines; i++) {
    text_clear(cs->catalog->alloc, &cs->lines[i]);
  }
  gcu_allocator_free(cs->catalog->alloc, cs->lines);
  cs->lines = NULL;
  cs->nlines = 0;
  text_clear(cs->catalog->alloc, &cs->conflict);
  text_clear(cs->catalog->alloc, &cs->refusal);
  text_clear(cs->catalog->alloc, &cs->actor);
  text_clear(cs->catalog->alloc, &cs->why);
}

static void notes_free(GDEFCORE_Changeset * cs) {
  size_t i;
  for (i = 0; i < cs->nnotes; i++) {
    text_clear(cs->catalog->alloc, &cs->notes[i].text);
  }
  gcu_allocator_free(cs->catalog->alloc, cs->notes);
  cs->notes = NULL;
  cs->nnotes = 0;
}

void gdefcore_changeset_destroy(GDEFCORE_Changeset * changeset) {
  if (changeset == NULL) {
    return;
  }
  gdefcore_access_clear_staged(changeset);
  changeset_free_ops(changeset);
  notes_free(changeset);
  text_clear(changeset->catalog->alloc, &changeset->job_key);
  text_clear(changeset->catalog->alloc, &changeset->dropped);
  gcu_allocator_free(changeset->catalog->alloc, changeset);
}

GDEFCORE_Result gdefcore_changeset_prepare(GDEFCORE_Catalog * catalog,
    const char * actor, size_t actor_len, GDEFCORE_Changeset ** out_changeset) {
  GDEFCORE_Changeset * cs;
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  uint64_t epoch = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_changeset == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  if (actor != NULL || actor_len != 0) {
    if (gdefcore_id_canonical(actor, actor_len, canon) != GDEFCORE_OK) {
      return GDEFCORE_ERR_INVALID;
    }
  }
  rc = read_epoch(catalog, &epoch);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  cs = (GDEFCORE_Changeset *)mem0(catalog->alloc, sizeof *cs);
  if (cs == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  cs->catalog = catalog;
  cs->epoch = epoch;
  if (actor != NULL && actor_len != 0) {
    if (text_set(catalog->alloc, &cs->actor, canon, GDEFCORE_PUBLIC_ID_LEN) !=
        GDEFCORE_OK) {
      gcu_allocator_free(catalog->alloc, cs);
      return GDEFCORE_ERR_OOM;
    }
  }
  *out_changeset = cs;
  return GDEFCORE_OK;
}

static GDEFCORE_Op * find_op_id(GDEFCORE_Changeset * cs, const char * id,
    size_t id_len) {
  size_t i;
  for (i = 0; i < cs->nops; i++) {
    if (cs->ops[i].id.p != NULL &&
        span_eq(cs->ops[i].id.p, cs->ops[i].id.n, id, id_len)) {
      return &cs->ops[i];
    }
  }
  return NULL;
}

static GDEFCORE_Op * find_op_machine(GDEFCORE_Changeset * cs, const char * name,
    size_t name_len) {
  size_t i;
  for (i = 0; i < cs->nops; i++) {
    if (cs->ops[i].kind == GDEFCORE_OP_DEFINE &&
        span_eq(cs->ops[i].machine.p, cs->ops[i].machine.n, name, name_len)) {
      return &cs->ops[i];
    }
  }
  return NULL;
}

static GDEFCORE_Result add_op(GDEFCORE_Changeset * cs, GDEFCORE_Op ** out) {
  GDEFCORE_Op * ops = (GDEFCORE_Op *)gcu_allocator_realloc(
      cs->catalog->alloc, cs->ops, (cs->nops + 1) * sizeof *ops);
  if (ops == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  cs->ops = ops;
  memset(&cs->ops[cs->nops], 0, sizeof cs->ops[cs->nops]);
  *out = &cs->ops[cs->nops];
  cs->nops += 1;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_changeset_define(GDEFCORE_Changeset * changeset,
    const char * name, size_t name_len, int kind, const GDEFCORE_Field * fields,
    size_t field_count) {
  GDEFCORE_Op * op;
  GDEFCORE_Decl * decls = NULL;
  size_t ndecls = 0;
  GDEFCORE_Result rc;
  char * existing_id = NULL;
  size_t existing_id_len = 0;
  uint64_t version = 0;
  int have = 0;
  if (changeset == NULL || changeset->applied ||
      !machine_ok(name, name_len) || builtin_name(name, name_len) ||
      kind_of(kind) == 0) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = check_fields(fields, field_count, &changeset->catalog->limits,
      (kind & GDEFCORE_TYPE_SUBJECTS) != 0);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (find_op_machine(changeset, name, name_len) != NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = load_type(changeset->catalog, name, name_len, NULL, NULL, NULL,
      &existing_id, &existing_id_len, &version);
  if (rc == GDEFCORE_OK) {
    int stored = 0;
    have = 1;
    /* Whether its entities are subjects is part of what a type is: each
     * one's subject was made with it, or was not (story S7). */
    rc = type_subjects_of(changeset->catalog, name, name_len, &stored);
    if (rc == GDEFCORE_OK &&
        stored != ((kind & GDEFCORE_TYPE_SUBJECTS) != 0)) {
      rc = GDEFCORE_ERR_INVALID;
    }
    if (rc != GDEFCORE_OK) {
      gcu_allocator_free(changeset->catalog->alloc, existing_id);
      return rc;
    }
  } else if (rc != GDEFCORE_ERR_INVALID) {
    return rc;
  }
  rc = fields_to_decls(changeset->catalog->alloc, fields, field_count, &decls,
      &ndecls);
  if (rc != GDEFCORE_OK) {
    gcu_allocator_free(changeset->catalog->alloc, existing_id);
    return rc;
  }
  rc = check_required_targets(changeset->catalog, name, name_len, decls,
      ndecls);
  if (rc != GDEFCORE_OK) {
    decls_free(changeset->catalog->alloc, decls, ndecls);
    gcu_allocator_free(changeset->catalog->alloc, existing_id);
    return rc;
  }
  rc = add_op(changeset, &op);
  if (rc != GDEFCORE_OK) {
    decls_free(changeset->catalog->alloc, decls, ndecls);
    gcu_allocator_free(changeset->catalog->alloc, existing_id);
    return rc;
  }
  op->kind = GDEFCORE_OP_DEFINE;
  op->type_kind = kind_of(kind);
  op->type_subjects = (kind & GDEFCORE_TYPE_SUBJECTS) != 0;
  op->decls = decls;
  op->ndecls = ndecls;
  if (text_set(changeset->catalog->alloc, &op->machine, name, name_len) !=
          GDEFCORE_OK ||
      text_set(changeset->catalog->alloc, &op->type_name, "core.entity_type",
          16) != GDEFCORE_OK) {
    op_free(changeset->catalog->alloc, op);
    changeset->nops -= 1;
    gcu_allocator_free(changeset->catalog->alloc, existing_id);
    return GDEFCORE_ERR_OOM;
  }
  if (have) {
    /* A definition of a stored type is a change of it: staged against its
     * version, so a definition applied in between is a conflict. */
    op->have_row = 1;
    op->base_seq = version;
    if (text_set(changeset->catalog->alloc, &op->id, existing_id,
            existing_id_len) != GDEFCORE_OK) {
      op_free(changeset->catalog->alloc, op);
      changeset->nops -= 1;
      gcu_allocator_free(changeset->catalog->alloc, existing_id);
      return GDEFCORE_ERR_OOM;
    }
  }
  gcu_allocator_free(changeset->catalog->alloc, existing_id);
  return GDEFCORE_OK;
}

/* A field the flat calls take a value for: one of the root group that holds
 * values. A group, and a field inside one, is not (story S6d). */
static const GDEFCORE_Decl * decl_named(const GDEFCORE_Decl * decls, size_t n,
    const char * name, size_t name_len) {
  size_t i;
  for (i = 0; i < n; i++) {
    if (span_eq(decls[i].name.p, decls[i].name.n, name, name_len)) {
      return gdefcore_ent_decl_flat(&decls[i]) ? &decls[i] : NULL;
    }
  }
  return NULL;
}

/* What gdefcore_subject_save and the subject form route store for a personal
 * field: "s1:" and the hex of nonce (12), ciphertext and tag (16). The entity
 * layer holds no key, so this is the whole of what it can check: a plaintext
 * is refused, and so is anything not shaped like a sealed value. The shape is
 * the subject subsystem's (encrypt_value); keep the two in step. */
static int sealed_ok(const char * text, size_t n) {
  size_t i;
  if (text == NULL || n < 3 + 2 * (12 + 16) || memcmp(text, "s1:", 3) != 0 ||
      ((n - 3) % 2) != 0) {
    return 0;
  }
  for (i = 3; i < n; i++) {
    char c = text[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
      return 0;
    }
  }
  return 1;
}

/* A personal field takes only a sealed value, and only from a changeset that
 * was told to accept sealed values (AD-19). A field that is cleared (no
 * value) carries nothing and is let through. */
static int personal_value_ok(const GDEFCORE_Changeset * changeset,
    const GDEFCORE_Decl * decl, const GDEFCORE_Value * value) {
  size_t v;
  if (!decl->personal || value->count == 0) {
    return 1;
  }
  if (!changeset->accept_sealed) {
    return 0;
  }
  for (v = 0; v < value->count; v++) {
    if (!sealed_ok(value->texts[v], value->text_lens[v])) {
      return 0;
    }
  }
  return 1;
}

/* Every personal value in a document restored from a stored revision or a
 * draft must already be sealed. Used where no value passes through
 * stage_values: a revert and a publish. */
static int groups_personal_sealed(const GDEFCORE_Tree * g,
    const GDEFCORE_Decl * decls, size_t ndecls) {
  size_t n = gdefcore_tree_item_count(g);
  size_t i;
  for (i = 1; i < n; i++) {
    GDEFCORE_TreeItem it;
    size_t k;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    if (gdefcore_tree_item(g, i, &it) != GDEFCORE_OK) {
      return 0;
    }
    for (k = 0; k < it.value_count; k++) {
      const char * f = NULL;
      size_t fn = 0;
      const char * text = NULL;
      size_t len = 0;
      GDEFCORE_Text path;
      const GDEFCORE_Decl * d;
      if (gdefcore_tree_value(g, i, k, &f, &fn, &text, &len) != GDEFCORE_OK ||
          gdefcore_ent_tree_value_path(g, i, f, fn, &path) != GDEFCORE_OK) {
        return 0;
      }
      d = gdefcore_ent_decl_at(decls, ndecls, path.p, path.n);
      gcu_allocator_free(g->alloc, path.p);
      if (d != NULL && d->personal && !sealed_ok(text, len)) {
        return 0;
      }
    }
  }
  return 1;
}

static int doc_personal_sealed(const GDEFCORE_Doc * doc,
    const GDEFCORE_Decl * decls, size_t ndecls) {
  size_t li;
  size_t fi;
  size_t vi;
  for (li = 0; li < doc->nlangs; li++) {
    if (!groups_personal_sealed(doc->langs[li].groups, decls, ndecls)) {
      return 0;
    }
    for (fi = 0; fi < doc->langs[li].nfields; fi++) {
      const GDEFCORE_Vals * f = &doc->langs[li].fields[fi];
      const GDEFCORE_Decl * decl = decl_named(decls, ndecls, f->name.p, f->name.n);
      if (decl == NULL || !decl->personal) {
        continue;
      }
      for (vi = 0; vi < f->nvals; vi++) {
        if (!sealed_ok(f->vals[vi].p, f->vals[vi].n)) {
          return 0;
        }
      }
    }
  }
  return 1;
}

/* Whether a field is the access kernel's list of a role's grants. */
static int is_role_grants(const char * type, size_t type_len, const char * field,
    size_t field_len) {
  return span_eq(type, type_len, "core.role", 9) &&
         span_eq(field, field_len, "grant", 5);
}

/* The values one field of a type may be given: the catalog's max_values,
 * except for the access kernel's list of a role's grants, whose own bound
 * (access.h) replaces it in both directions. It holds a site's whole set of
 * permissions, and a stored list past it grants nothing, so no write may make
 * one whatever the catalog allows. Every write path asks here. */
static size_t field_values_max(const GDEFCORE_Catalog * cat, const char * type,
    size_t type_len, const char * field, size_t field_len) {
  if (is_role_grants(type, type_len, field, field_len)) {
    return GDEFCORE_ACCESS_ROLE_GRANTS_MAX;
  }
  return cat->limits.max_values;
}

/* What an op on an entity is staged against: the entity as the store has it
 * now, its type and its current values. */
typedef struct Staging {
  GDEFCORE_EntLook look;
  int kind;
  GDEFCORE_Decl * decls;
  size_t ndecls;
  uint64_t version;
} Staging;

static void staging_free(GDEFCORE_Catalog * cat, Staging * s) {
  decls_free(cat->alloc, s->decls, s->ndecls);
  s->decls = NULL;
  s->ndecls = 0;
}

static GDEFCORE_Result staging_load(GDEFCORE_Catalog * cat, const char * canon,
    Staging * out) {
  GDEFCORE_Result rc;
  memset(out, 0, sizeof *out);
  rc = gdefcore_ent_lookup(cat, canon, &out->look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = load_type(cat, out->look.type, out->look.type_len, &out->kind,
      &out->decls, &out->ndecls, NULL, NULL, NULL);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_version(cat, canon, &out->version);
  }
  if (rc != GDEFCORE_OK) {
    staging_free(cat, out);
  }
  return rc;
}

/* The entity's current values, or none for one with no revision or cleared. */
static GDEFCORE_Result current_doc(GDEFCORE_Catalog * cat, const char * canon,
    const GDEFCORE_EntLook * look, GDEFCORE_Doc * out) {
  memset(out, 0, sizeof *out);
  if (!look->exists || look->revision == 0 || look->deleted) {
    return GDEFCORE_OK;
  }
  return gdefcore_ent_read_doc(cat, canon, 0, 0, out);
}

/* Fill a new op on an entity from what it was staged against. */
static GDEFCORE_Result op_from_staging(GDEFCORE_Catalog * cat, GDEFCORE_Op * op,
    const char * canon, Staging * st) {
  op->have_row = 1;
  op->reserved = st->look.reserved;
  op->type_kind = st->kind;
  op->base_seq = st->look.revision;
  op->base_ver = st->version;
  op->have_ver = 1;
  op->draft_base = st->look.has_draft ? st->look.draft_base : st->look.revision;
  op->decls = st->decls;
  op->ndecls = st->ndecls;
  st->decls = NULL;
  st->ndecls = 0;
  if (text_set(cat->alloc, &op->id, canon, GDEFCORE_PUBLIC_ID_LEN) !=
          GDEFCORE_OK ||
      text_set(cat->alloc, &op->type_name, st->look.type, st->look.type_len) !=
          GDEFCORE_OK) {
    return GDEFCORE_ERR_OOM;
  }
  return GDEFCORE_OK;
}

/* One staged value in its canonical text: a personal value as the sealed
 * text it is, any other as its type spells it. */
static GDEFCORE_Result canonical_values(GDEFCORE_Catalog * cat,
    const GDEFCORE_Decl * decl, const GDEFCORE_Value * value,
    GDEFCORE_Text ** out) {
  GDEFCORE_Text * texts;
  size_t v;
  *out = NULL;
  texts = (GDEFCORE_Text *)mem0(cat->alloc,
      (value->count == 0 ? 1 : value->count) * sizeof *texts);
  if (texts == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (v = 0; v < value->count; v++) {
    GDEFCORE_Result rc = gdefcore_ent_value_check(cat->alloc, decl,
        value->texts[v], value->text_lens[v], &texts[v]);
    if (rc != GDEFCORE_OK) {
      size_t k;
      for (k = 0; k < v; k++) {
        text_clear(cat->alloc, &texts[k]);
      }
      gcu_allocator_free(cat->alloc, texts);
      return rc;
    }
  }
  *out = texts;
  return GDEFCORE_OK;
}

/*
 * What a save or a draft of an entity builds on: the doc the changeset
 * already stages for it (@p out_op is that op), or, for the entity's first op
 * in the changeset, the draft or what it is now. A draft builds on the draft
 * the entity has, else on what it is now. A save builds on the draft too when
 * the draft was made from the newest revision (it saves the working copy, as
 * a publish of it would), else on what the entity is now; either way the save
 * consumes the draft.
 */
static GDEFCORE_Result staged_base(GDEFCORE_Changeset * changeset,
    const char * canon, const Staging * st, int draft, GDEFCORE_Op ** out_op,
    GDEFCORE_Doc * tentative) {
  GDEFCORE_Catalog * cat = changeset->catalog;
  GDEFCORE_Op * op = find_op_id(changeset, canon, GDEFCORE_PUBLIC_ID_LEN);
  GDEFCORE_Result rc = GDEFCORE_OK;
  memset(tentative, 0, sizeof *tentative);
  *out_op = op;
  if (op != NULL && op->kind != GDEFCORE_OP_CLEAR) {
    rc = doc_clone(cat->alloc, &op->staged, tentative);
  } else if (op == NULL) {
    if (st->look.has_draft &&
        (draft || st->look.draft_base == st->look.revision)) {
      rc = gdefcore_ent_read_doc(cat, canon, 0, 1, tentative);
    } else {
      rc = current_doc(cat, canon, &st->look, tentative);
    }
  }
  return rc;
}

/* The refusal of a write that would publish a record without field @p name:
 * ::GDEFCORE_ERR_INVALID, or ::GDEFCORE_ERR_OOM. */
static GDEFCORE_Result refuse_required(GDEFCORE_Changeset * changeset,
    const GDEFCORE_Text * name) {
  char why[224];
  int n = snprintf(why, sizeof why,
      "%.*s: required, and a published record cannot be without it",
      name == NULL ? 7 : (int)name->n, name == NULL ? "a field" : name->p);
  if (n > 0 && gdefcore_changeset_set_refusal(changeset, why,
                   strlen(why)) == GDEFCORE_ERR_OOM) {
    return GDEFCORE_ERR_OOM;
  }
  return GDEFCORE_ERR_INVALID;
}

static GDEFCORE_Lang * doc_lang_reset(GDEFCORE_Catalog * cat,
    GDEFCORE_Doc * doc, const char * lang, size_t lang_len);

/* Stage @p tentative (taken, whatever the result) as what the op on the
 * entity writes, making the op when the changeset has none for it. @p lang is
 * the language the call wrote. A save that publishes (not @p draft) must have
 * the required fields; a save without publishing need not. */
static GDEFCORE_Result stage_finish(GDEFCORE_Changeset * changeset,
    const char * canon, Staging * st, GDEFCORE_Op * op,
    GDEFCORE_Doc * tentative, const char * lang, size_t lang_len, int draft) {
  GDEFCORE_Catalog * cat = changeset->catalog;
  GDEFCORE_Result rc = GDEFCORE_OK;
  int created = 0;
  const GDEFCORE_Text * missing = NULL;
  /* A record has a tree from its first revision, whatever it holds: one with
   * no language gets an empty one, in its source. */
  if (tentative->nlangs == 0) {
    const char * tag = st->look.source_len != 0 ? st->look.source : lang;
    size_t tag_len =
        st->look.source_len != 0 ? st->look.source_len : lang_len;
    if (doc_lang_reset(cat, tentative, tag, tag_len) == NULL ||
        gdefcore_ent_doc_source(cat->alloc, tentative, tag, tag_len) !=
            GDEFCORE_OK) {
      rc = GDEFCORE_ERR_OOM;
    }
  }
  if (rc == GDEFCORE_OK && !draft && !changeset->unchecked &&
      !doc_has_required(tentative, st->decls, st->ndecls, &missing)) {
    rc = refuse_required(changeset, missing);
  }
  if (rc != GDEFCORE_OK) {
    doc_free(cat->alloc, tentative);
    staging_free(cat, st);
    return rc;
  }
  if (op == NULL) {
    rc = add_op(changeset, &op);
    if (rc == GDEFCORE_OK) {
      created = 1;
      rc = op_from_staging(cat, op, canon, st);
    }
    if (rc == GDEFCORE_OK) {
      rc = current_doc(cat, canon, &st->look, &op->base);
    }
    if (rc != GDEFCORE_OK) {
      if (created) {
        op_free(cat->alloc, op);
        changeset->nops -= 1;
      }
      doc_free(cat->alloc, tentative);
      staging_free(cat, st);
      return rc;
    }
  }
  /* The stored source, whatever the values were staged on. */
  if (st->look.source_len != 0 &&
      text_set(cat->alloc, &tentative->source, st->look.source,
          st->look.source_len) != GDEFCORE_OK) {
    if (created) {
      op_free(cat->alloc, op);
      changeset->nops -= 1;
    }
    doc_free(cat->alloc, tentative);
    staging_free(cat, st);
    return GDEFCORE_ERR_OOM;
  }
  staging_free(cat, st);
  doc_free(cat->alloc, &op->staged);
  op->staged = *tentative;
  memset(tentative, 0, sizeof *tentative);
  op->kind = draft ? GDEFCORE_OP_DRAFT : GDEFCORE_OP_SAVE;
  return GDEFCORE_OK;
}

static const GDEFCORE_Lang * lang_of(const GDEFCORE_Doc * doc,
    const GDEFCORE_Text * lang);

typedef struct Refuse {
  char text[224];
} Refuse;

/* Refuse, with a reason, a write of language @p lang that changes what every
 * language shares (gdefcore_ent_translation_ok()). @p in is what the call
 * writes, @p tentative the doc it is staged onto. */
static GDEFCORE_Result translation_check(GDEFCORE_Changeset * changeset,
    const char * canon, const Staging * st, const GDEFCORE_Op * op,
    const GDEFCORE_Doc * tentative, const char * lang, size_t lang_len,
    const GDEFCORE_Lang * in, const GDEFCORE_Value * only, size_t nonly) {
  GDEFCORE_Catalog * cat = changeset->catalog;
  GDEFCORE_Doc now;
  const GDEFCORE_Doc * stored;
  GDEFCORE_Text source;
  const GDEFCORE_Lang * s;
  GDEFCORE_Text path = {0};
  int is_new = 0;
  GDEFCORE_Result rc = GDEFCORE_OK;
  memset(&now, 0, sizeof now);
  if (st->look.source_len != 0) {
    source.p = (char *)st->look.source;
    source.n = st->look.source_len;
  } else {
    source = tentative->source;
  }
  if (source.n == 0 || span_eq(source.p, source.n, lang, lang_len)) {
    return GDEFCORE_OK;
  }
  s = lang_of(tentative, &source);
  if (s == NULL) {
    return GDEFCORE_OK;
  }
  stored = op == NULL ? &now : &op->base;
  if (op == NULL) {
    rc = current_doc(cat, canon, &st->look, &now);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_translation_ok(cat->alloc, st->decls, st->ndecls, in,
        only, nonly, s, lang_of(stored, &source), &path, &is_new);
  }
  if (rc == GDEFCORE_ERR_INVALID && path.p != NULL) {
    Refuse why;
    int n = snprintf(why.text, sizeof why.text,
        is_new ? "%.*s: a new item is added in the source language (%.*s)"
               : "%.*s: shared by every language; change it in the source "
                 "language (%.*s)",
        (int)path.n, path.p, (int)source.n, source.p);
    if (n > 0) {
      (void)gdefcore_changeset_set_refusal(changeset, why.text,
          strlen(why.text));
    }
  }
  text_clear(cat->alloc, &path);
  doc_free(cat->alloc, &now);
  return rc;
}

/* @p ids, when not NULL, holds for each value the item id of each of its
 * texts, or NULL: a parsed patch names the items a list's values are. */
static GDEFCORE_Result stage_values(GDEFCORE_Changeset * changeset,
    const char * id, size_t id_len, const char * lang, size_t lang_len,
    const GDEFCORE_Value * values, size_t value_count,
    const uint64_t * const * ids, int draft) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_Catalog * cat;
  GDEFCORE_Op * op;
  GDEFCORE_Doc tentative;
  Staging st;
  GDEFCORE_Result rc;
  size_t i;
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  if (changeset == NULL || changeset->applied ||
      !gdefcore_lang_canon(lang, lang_len, tag, &lang_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  lang = tag;
  if (gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  cat = changeset->catalog;
  if (value_count > cat->limits.max_fields ||
      (values == NULL && value_count != 0)) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = staging_load(cat, canon, &st);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  for (i = 0; i < value_count; i++) {
    const GDEFCORE_Decl * decl;
    size_t v;
    /* The bound on a role's grants is a limit, as it is to a grant and to a
     * tree save; every other count past its bound is a bad value. */
    if (values[i].size == sizeof(GDEFCORE_Value) &&
        is_role_grants(st.look.type, st.look.type_len, values[i].field,
            values[i].field_len) &&
        values[i].count > GDEFCORE_ACCESS_ROLE_GRANTS_MAX) {
      staging_free(cat, &st);
      return GDEFCORE_ERR_LIMIT;
    }
    if (values[i].size != sizeof(GDEFCORE_Value) ||
        values[i].count > field_values_max(cat, st.look.type,
                              st.look.type_len, values[i].field,
                              values[i].field_len) ||
        (values[i].texts == NULL && values[i].count != 0) ||
        (values[i].text_lens == NULL && values[i].count != 0)) {
      staging_free(cat, &st);
      return GDEFCORE_ERR_INVALID;
    }
    decl = decl_named(st.decls, st.ndecls, values[i].field, values[i].field_len);
    if (decl == NULL || !personal_value_ok(changeset, decl, &values[i])) {
      staging_free(cat, &st);
      return GDEFCORE_ERR_INVALID;
    }
    /* No values clear a field. A single field takes at most one. A required
     * field is asked for when the record is published. */
    if (!decl->many && values[i].count > 1) {
      staging_free(cat, &st);
      return GDEFCORE_ERR_INVALID;
    }
    for (v = 0; v < values[i].count; v++) {
      if (values[i].texts[v] == NULL ||
          values[i].text_lens[v] > cat->limits.max_value_bytes) {
        staging_free(cat, &st);
        return values[i].text_lens[v] > cat->limits.max_value_bytes
                   ? GDEFCORE_ERR_LIMIT
                   : GDEFCORE_ERR_INVALID;
      }
    }
  }
  rc = staged_base(changeset, canon, &st, draft, &op, &tentative);
  if (rc != GDEFCORE_OK) {
    doc_free(cat->alloc, &tentative);
    staging_free(cat, &st);
    return rc;
  }
  for (i = 0; i < value_count; i++) {
    const GDEFCORE_Decl * decl = decl_named(st.decls, st.ndecls,
        values[i].field, values[i].field_len);
    GDEFCORE_Text * canonical = NULL;
    const char ** texts = NULL;
    size_t * lens = NULL;
    size_t v;
    rc = canonical_values(cat, decl, &values[i], &canonical);
    if (rc == GDEFCORE_OK && values[i].count > 0) {
      texts = (const char **)mem0(cat->alloc, values[i].count * sizeof *texts);
      lens = (size_t *)mem0(cat->alloc, values[i].count * sizeof *lens);
      if (texts == NULL || lens == NULL) {
        rc = GDEFCORE_ERR_OOM;
      }
    }
    for (v = 0; rc == GDEFCORE_OK && v < values[i].count; v++) {
      texts[v] = canonical[v].p;
      lens[v] = canonical[v].n;
    }
    if (rc == GDEFCORE_OK) {
      rc = doc_set_field(cat->alloc, &tentative, &cat->limits, lang, lang_len,
          values[i].field, values[i].field_len, texts, lens, values[i].count);
    }
    if (rc == GDEFCORE_OK && ids != NULL && ids[i] != NULL) {
      GDEFCORE_Vals * slot = doc_field(&tentative, lang, lang_len,
          values[i].field, values[i].field_len);
      slot->ids = (uint64_t *)mem0(cat->alloc,
          (values[i].count == 0 ? 1 : values[i].count) * sizeof *slot->ids);
      if (slot->ids == NULL) {
        rc = GDEFCORE_ERR_OOM;
      } else if (values[i].count > 0) {
        memcpy(slot->ids, ids[i], values[i].count * sizeof *slot->ids);
      }
    }
    for (v = 0; canonical != NULL && v < values[i].count; v++) {
      text_clear(cat->alloc, &canonical[v]);
    }
    gcu_allocator_free(cat->alloc, canonical);
    gcu_allocator_free(cat->alloc, (void *)texts);
    gcu_allocator_free(cat->alloc, lens);
    if (rc != GDEFCORE_OK) {
      doc_free(cat->alloc, &tentative);
      staging_free(cat, &st);
      return rc;
    }
  }
  if (value_count > 0) {
    GDEFCORE_Text written;
    const GDEFCORE_Lang * in;
    written.p = (char *)lang;
    written.n = lang_len;
    in = lang_of(&tentative, &written);
    rc = translation_check(changeset, canon, &st, op, &tentative, lang,
        lang_len, in, values, value_count);
    if (rc != GDEFCORE_OK) {
      doc_free(cat->alloc, &tentative);
      staging_free(cat, &st);
      return rc;
    }
  }
  return stage_finish(changeset, canon, &st, op, &tentative, lang, lang_len,
      draft);
}

GDEFCORE_Result gdefcore_entity_save(GDEFCORE_Changeset * changeset,
    const char * id, size_t id_len, const char * lang, size_t lang_len,
    const GDEFCORE_Value * values, size_t value_count) {
  return stage_values(changeset, id, id_len, lang, lang_len, values,
      value_count, NULL, 0);
}

GDEFCORE_Result gdefcore_entity_save_draft(GDEFCORE_Changeset * changeset,
    const char * id, size_t id_len, const char * lang, size_t lang_len,
    const GDEFCORE_Value * values, size_t value_count) {
  return stage_values(changeset, id, id_len, lang, lang_len, values,
      value_count, NULL, 1);
}

/* The doc @p view reads of an entity: gdefcore_entity_values() and
 * gdefcore_entity_tree() (story S6d) read through this one rule. */
static GDEFCORE_Result view_doc(GDEFCORE_Catalog * catalog, const char * canon,
    int view, GDEFCORE_EntLook * out_look, GDEFCORE_Doc * doc) {
  GDEFCORE_EntLook look;
  GDEFCORE_Result rc;
  memset(doc, 0, sizeof *doc);
  rc = gdefcore_ent_lookup(catalog, canon, &look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (out_look != NULL) {
    *out_look = look;
  }
  if (view == GDEFCORE_VIEW_DRAFT && look.has_draft) {
    /* An editor's view: the draft, over what the entity is now. */
    rc = gdefcore_ent_read_doc_look(catalog, canon, &look, 0, 1, doc);
  } else {
    /* A reader's view is the newest revision, and only while the flag is
     * set. The unpublished entity answers as one that is not there; so
     * does a cleared one, and one never saved. */
    if (!look.exists || look.revision == 0 || look.deleted ||
        (view == GDEFCORE_VIEW_PUBLISHED && !look.published)) {
      return GDEFCORE_ERR_INVALID;
    }
    rc = gdefcore_ent_read_doc_look(catalog, canon, &look, 0, 0, doc);
  }
  return rc;
}

/* ---- field trees (story S6d) --------------------------------------------- */

/* One value of a tree for field @p d in its canonical text: a personal value
 * as the sealed text it is (and only when the caller may hand one over), any
 * other as its type spells it. */
static GDEFCORE_Result canon_one(GDEFCORE_Catalog * cat, int accept_personal,
    const GDEFCORE_Decl * d, const char * text, size_t len,
    GDEFCORE_Text * out) {
  memset(out, 0, sizeof *out);
  if (text == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  if (len > cat->limits.max_value_bytes) {
    return GDEFCORE_ERR_LIMIT;
  }
  if (d->personal) {
    if (!accept_personal || !sealed_ok(text, len)) {
      return GDEFCORE_ERR_INVALID;
    }
    return text_set(cat->alloc, out, text, len);
  }
  return gdefcore_ent_value_check(cat->alloc, d, text, len, out);
}

/* A refusal's words, kept for the changeset: the path of the field and what
 * it broke. */

static void refuse_set(Refuse * why, const char * path, size_t path_len,
    const char * what) {
  int n;
  if (why == NULL) {
    return;
  }
  n = snprintf(why->text, sizeof why->text, "%.*s: %s", (int)path_len, path,
      what);
  if (n < 0) {
    why->text[0] = '\0';
  }
}

/* A whole base-10 integer, the form's reading of a range (form.c). */
static int range_i64(const char * text, size_t len, int64_t * out) {
  size_t i = 0;
  int neg = 0;
  uint64_t acc = 0;
  const uint64_t limit = (uint64_t)INT64_MAX;
  if (text == NULL || len == 0) {
    return 0;
  }
  if (text[0] == '-') {
    neg = 1;
    i = 1;
    if (len == 1) {
      return 0;
    }
  }
  for (; i < len; i++) {
    unsigned d;
    if (text[i] < '0' || text[i] > '9') {
      return 0;
    }
    d = (unsigned)(text[i] - '0');
    if (acc > (limit + (neg ? 1u : 0u) - d) / 10) {
      return 0;
    }
    acc = acc * 10 + d;
  }
  *out = neg ? (int64_t)(0 - acc) : (int64_t)acc;
  return 1;
}

/* The constraints the type declares for field @p d (a length, a range, a
 * pattern that must match the whole value), checked on a value as it was
 * handed over, with the same reading the form's check gives a root value. A
 * personal value is sealed here and is checked where it was open. */
static GDEFCORE_Result constraint_check(const GDEFCORE_Decl * d, const char * text,
    size_t len, const char ** what) {
  if (d->personal) {
    return GDEFCORE_OK;
  }
  if (d->min_len != 0 && len < d->min_len) {
    *what = "shorter than the field allows";
    return GDEFCORE_ERR_INVALID;
  }
  if (d->max_len != 0 && len > d->max_len) {
    *what = "longer than the field allows";
    return GDEFCORE_ERR_INVALID;
  }
  if (d->has_range) {
    int64_t number = 0;
    if (!range_i64(text, len, &number) || number < d->range_min ||
        number > d->range_max) {
      *what = "outside the range the field allows";
      return GDEFCORE_ERR_INVALID;
    }
  }
  if (d->pattern.n > 0) {
    GRX_Regex * re = NULL;
    GRX_Match * match = NULL;
    GRX_Capture span;
    GRX_Result rr;
    int matched = 0;
    rr = grx_regex_compile_with_allocator(d->pattern.p, d->pattern.n,
        GRX_SYNTAX_ECMASCRIPT, GRX_OPT_NONE, NULL, NULL, NULL, &re);
    if (rr == GRX_OK) {
      rr = grx_match_create(re, NULL, &match);
    }
    if (rr == GRX_OK) {
      rr = grx_regex_match(re, text == NULL ? "" : text, len, 0,
          GRX_ENGINE_AUTO, NULL, match, &matched);
    }
    if (rr == GRX_OK && matched &&
        (grx_match_span(match, &span) != GRX_OK || span.start != 0 ||
            span.end != len)) {
      matched = 0;
    }
    if (match != NULL) {
      grx_match_destroy(match);
    }
    if (re != NULL) {
      grx_regex_free(re);
    }
    if (rr == GRX_ERR_OOM) {
      return GDEFCORE_ERR_OOM;
    }
    if (rr == GRX_ERR_LIMIT) {
      return GDEFCORE_ERR_LIMIT;
    }
    if (rr != GRX_OK || !matched) {
      *what = "does not match the pattern the field requires";
      return GDEFCORE_ERR_INVALID;
    }
  }
  return GDEFCORE_OK;
}

/* canon_one() after the field's declared constraints, which a tree save
 * enforces at every depth: a refusal is ::GDEFCORE_ERR_INVALID and @p why
 * says which field and what it broke. */
static GDEFCORE_Result canon_checked(GDEFCORE_Catalog * cat, int accept_personal,
    const GDEFCORE_Decl * d, const char * path, size_t path_len,
    const char * text, size_t len, GDEFCORE_Text * out, Refuse * why) {
  const char * what = NULL;
  GDEFCORE_Result rc = canon_one(cat, accept_personal, d, text, len, out);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = constraint_check(d, text, len, &what);
  if (rc == GDEFCORE_ERR_INVALID) {
    refuse_set(why, path, path_len, what);
  }
  if (rc != GDEFCORE_OK) {
    text_clear(cat->alloc, out);
  }
  return rc;
}

/* Items of a tree keyed by parent and field, to count siblings once. */
typedef struct Sib {
  size_t parent;
  const char * field;
  size_t field_len;
} Sib;

static int sib_cmp(const void * a, const void * b) {
  const Sib * x = (const Sib *)a;
  const Sib * y = (const Sib *)b;
  size_t n;
  int c;
  if (x->parent != y->parent) {
    return x->parent < y->parent ? -1 : 1;
  }
  n = x->field_len < y->field_len ? x->field_len : y->field_len;
  c = n == 0 ? 0 : memcmp(x->field, y->field, n);
  if (c != 0) {
    return c;
  }
  return x->field_len < y->field_len ? -1 : (x->field_len > y->field_len);
}

/* No field holds more items under one parent than it may: one for a field
 * that is not multiple, field_values_max() for one that is. @p type is the
 * record's, or NULL for a tree of group items alone. */
static GDEFCORE_Result sibling_counts(GDEFCORE_Catalog * cat,
    const char * type, size_t type_len, const GDEFCORE_Decl * decls,
    size_t ndecls, const GDEFCORE_Tree * in) {
  size_t n = gdefcore_tree_item_count(in);
  Sib * sibs;
  size_t i;
  size_t run = 0;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (n <= 1) {
    return GDEFCORE_OK;
  }
  sibs = (Sib *)mem0(cat->alloc, (n - 1) * sizeof *sibs);
  if (sibs == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (i = 1; i < n; i++) {
    GDEFCORE_TreeItem it;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    if (gdefcore_tree_item(in, i, &it) != GDEFCORE_OK) {
      gcu_allocator_free(cat->alloc, sibs);
      return GDEFCORE_ERR_INVALID;
    }
    sibs[i - 1].parent = it.parent;
    sibs[i - 1].field = it.path;
    sibs[i - 1].field_len = it.path_len;
  }
  qsort(sibs, n - 1, sizeof *sibs, sib_cmp);
  for (i = 0; rc == GDEFCORE_OK && i < n - 1; i++) {
    run = i > 0 && sib_cmp(&sibs[i], &sibs[i - 1]) == 0 ? run + 1 : 1;
    {
      const GDEFCORE_Decl * d = gdefcore_ent_decl_at(decls, ndecls,
          sibs[i].field, sibs[i].field_len);
      if (d == NULL) {
        rc = GDEFCORE_ERR_INVALID;
      } else if (!d->many && run > 1) {
        rc = GDEFCORE_ERR_INVALID;
      } else if (run > field_values_max(cat, type, type_len, sibs[i].field,
                           sibs[i].field_len)) {
        rc = GDEFCORE_ERR_LIMIT;
      }
    }
  }
  gcu_allocator_free(cat->alloc, sibs);
  return rc;
}

/*
 * A tree checked against the type's decls, into language @p l: the root's
 * values (with @p with_root) and the items of its multiple fields as @p l's
 * fields, with their ids, and every group item, at any depth, into @p l's
 * groups, each value in its canonical text. Anything the type does not
 * declare where it sits is ::GDEFCORE_ERR_INVALID.
 */
static GDEFCORE_Result tree_to_lang(GDEFCORE_Catalog * cat, int accept_personal,
    const char * type, size_t type_len, const GDEFCORE_Decl * decls, size_t ndecls, const GDEFCORE_Tree * in,
    int with_root, GDEFCORE_Lang * l, Refuse * why) {
  size_t n = gdefcore_tree_item_count(in);
  size_t * map = NULL;
  size_t i;
  GDEFCORE_Result rc;
  const size_t kScalarItem = SIZE_MAX - 1;
  if (in == NULL || n == 0) {
    return GDEFCORE_ERR_INVALID;
  }
  if (n > GDEFSTOR_MODEL_MAX_ITEMS) {
    return GDEFCORE_ERR_LIMIT;
  }
  rc = sibling_counts(cat, type, type_len, decls, ndecls, in);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  map = (size_t *)mem0(cat->alloc, n * sizeof *map);
  if (map == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; rc == GDEFCORE_OK && i < n; i++) {
    GDEFCORE_TreeItem it;
    const GDEFCORE_Decl * under = NULL;
    size_t gi = 0;
    size_t k;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    if (gdefcore_tree_item(in, i, &it) != GDEFCORE_OK) {
      rc = GDEFCORE_ERR_INVALID;
      break;
    }
    if (i == 0) {
      if (!with_root && it.value_count > 0) {
        rc = GDEFCORE_ERR_INVALID;
        break;
      }
      for (k = 0; rc == GDEFCORE_OK && k < it.value_count; k++) {
        const char * f = NULL;
        size_t fn = 0;
        const char * text = NULL;
        size_t len = 0;
        const GDEFCORE_Decl * d;
        GDEFCORE_Text canon;
        rc = gdefcore_tree_value(in, 0, k, &f, &fn, &text, &len);
        if (rc != GDEFCORE_OK) {
          break;
        }
        d = decl_named(decls, ndecls, f, fn);
        if (d == NULL || d->many) {
          rc = GDEFCORE_ERR_INVALID;
          break;
        }
        rc = canon_checked(cat, accept_personal, d, f, fn, text, len, &canon, why);
        if (rc == GDEFCORE_OK) {
          rc = gdefcore_ent_lang_add(cat->alloc, l, f, fn, &canon, 0, 0,
              NULL, 0);
          if (rc != GDEFCORE_OK) {
            text_clear(cat->alloc, &canon);
          }
        }
      }
      map[0] = 0;
      continue;
    }
    under = gdefcore_ent_decl_at(decls, ndecls, it.path, it.path_len);
    if (under == NULL || it.parent >= i ||
        (under->type != GDEFSTOR_FIELD_GROUP && !under->many) ||
        map[it.parent] == kScalarItem) {
      rc = GDEFCORE_ERR_INVALID;
      break;
    }
    if (under->type != GDEFSTOR_FIELD_GROUP) {
      /* An item of a multiple field: its one value, its own. */
      const char * f = NULL;
      size_t fn = 0;
      const char * text = NULL;
      size_t len = 0;
      GDEFCORE_Text canon;
      if (it.value_count != 1 ||
          gdefcore_tree_value(in, i, 0, &f, &fn, &text, &len) != GDEFCORE_OK ||
          fn != 0) {
        rc = GDEFCORE_ERR_INVALID;
        break;
      }
      rc = canon_checked(cat, accept_personal, under, it.path, it.path_len, text,
          len, &canon, why);
      if (rc != GDEFCORE_OK) {
        break;
      }
      if (it.parent == 0) {
        if (!with_root) {
          text_clear(cat->alloc, &canon);
          rc = GDEFCORE_ERR_INVALID;
          break;
        }
        rc = gdefcore_ent_lang_add(cat->alloc, l, it.field, it.field_len,
            &canon, 1, it.id, NULL, 0);
        if (rc != GDEFCORE_OK) {
          text_clear(cat->alloc, &canon);
        }
        map[i] = kScalarItem;
        continue;
      }
      if (l->groups == NULL) {
        rc = gdefcore_ent_tree_new(cat->alloc, &l->groups);
      }
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_tree_add(l->groups, map[it.parent], it.field,
            it.field_len, it.id, &gi);
      }
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_ent_tree_put(l->groups, gi, NULL, 0, canon.p, canon.n,
            NULL, 0);
      }
      text_clear(cat->alloc, &canon);
      map[i] = kScalarItem;
      continue;
    }
    if (l->groups == NULL) {
      rc = gdefcore_ent_tree_new(cat->alloc, &l->groups);
      if (rc != GDEFCORE_OK) {
        break;
      }
    }
    rc = gdefcore_tree_add(l->groups, map[it.parent], it.field, it.field_len,
        it.id, &gi);
    if (rc != GDEFCORE_OK) {
      break;
    }
    map[i] = gi;
    for (k = 0; rc == GDEFCORE_OK && k < it.value_count; k++) {
      const char * f = NULL;
      size_t fn = 0;
      const char * text = NULL;
      size_t len = 0;
      GDEFCORE_Text path;
      GDEFCORE_Text canon;
      const GDEFCORE_Decl * d;
      rc = gdefcore_tree_value(in, i, k, &f, &fn, &text, &len);
      if (rc != GDEFCORE_OK) {
        break;
      }
      if (fn == 0) {
        rc = GDEFCORE_ERR_INVALID; /* a group has no value of its own */
        break;
      }
      rc = gdefcore_ent_tree_value_path(in, i, f, fn, &path);
      if (rc != GDEFCORE_OK) {
        break;
      }
      d = gdefcore_ent_decl_at(decls, ndecls, path.p, path.n);
      if (d == NULL || d->type == GDEFSTOR_FIELD_GROUP || d->many) {
        text_clear(cat->alloc, &path);
        rc = GDEFCORE_ERR_INVALID;
        break;
      }
      rc = canon_checked(cat, accept_personal, d, path.p, path.n, text, len,
          &canon, why);
      text_clear(cat->alloc, &path);
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_ent_tree_put(l->groups, gi, f, fn, canon.p, canon.n,
            NULL, 0);
        text_clear(cat->alloc, &canon);
      }
    }
  }
  /* The per-language lists the tree names, empty ones included. */
  for (i = 0; rc == GDEFCORE_OK && i < in->nlists; i++) {
    const GDEFCORE_TreeLocked * m = &in->lists[i];
    const GDEFCORE_Decl * d;
    GDEFCORE_Text path;
    if (m->item >= n || map[m->item] == kScalarItem) {
      rc = GDEFCORE_ERR_INVALID;
      break;
    }
    rc = gdefcore_ent_tree_value_path(in, m->item, m->field, m->field_len,
        &path);
    if (rc != GDEFCORE_OK) {
      break;
    }
    d = gdefcore_ent_decl_at(decls, ndecls, path.p, path.n);
    text_clear(cat->alloc, &path);
    if (d == NULL || !d->per_language ||
        (m->item == 0 && !with_root && d->type != GDEFSTOR_FIELD_GROUP)) {
      rc = GDEFCORE_ERR_INVALID;
      break;
    }
    if (m->item == 0 && d->type != GDEFSTOR_FIELD_GROUP) {
      if (gdefcore_tree_child_count(in, 0, m->field, m->field_len) == 0) {
        rc = gdefcore_ent_lang_empty(cat->alloc, l, m->field, m->field_len);
      }
      continue;
    }
    if (l->groups == NULL) {
      rc = gdefcore_ent_tree_new(cat->alloc, &l->groups);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_tree_set_list(l->groups, map[m->item], m->field,
          m->field_len);
    }
  }
  gcu_allocator_free(cat->alloc, map);
  return rc;
}

/* Free what one language holds and empty it, leaving the struct itself. */
static void lang_clear(const GDEFCORE_Allocator * alloc, GDEFCORE_Lang * l) {
  size_t j;
  for (j = 0; j < l->nfields; j++) {
    gdefcore_ent_vals_clear(alloc, &l->fields[j]);
    text_clear(alloc, &l->fields[j].name);
  }
  gcu_allocator_free(alloc, l->fields);
  gdefcore_tree_free(l->groups);
  text_clear(alloc, &l->lang);
  memset(l, 0, sizeof *l);
}

/* The language @p lang of @p doc, emptied, or added empty. */
static GDEFCORE_Lang * doc_lang_reset(GDEFCORE_Catalog * cat,
    GDEFCORE_Doc * doc, const char * lang, size_t lang_len) {
  size_t i;
  GDEFCORE_Lang * l = NULL;
  for (i = 0; i < doc->nlangs; i++) {
    if (span_eq(doc->langs[i].lang.p, doc->langs[i].lang.n, lang, lang_len)) {
      l = &doc->langs[i];
      break;
    }
  }
  if (l == NULL) {
    GDEFCORE_Lang * langs;
    if (doc->nlangs >= cat->limits.max_languages) {
      return NULL;
    }
    langs = (GDEFCORE_Lang *)gcu_allocator_realloc(cat->alloc, doc->langs,
        (doc->nlangs + 1) * sizeof *langs);
    if (langs == NULL) {
      return NULL;
    }
    doc->langs = langs;
    l = &doc->langs[doc->nlangs];
    memset(l, 0, sizeof *l);
    if (text_set(cat->alloc, &l->lang, lang, lang_len) != GDEFCORE_OK) {
      return NULL;
    }
    doc->nlangs += 1;
    if (gdefcore_ent_doc_source(cat->alloc, doc, lang, lang_len) !=
        GDEFCORE_OK) {
      return NULL;
    }
    return l;
  }
  {
    /* Free what the language held, then keep the slot with its tag. */
    GDEFCORE_Text keep = l->lang;
    l->lang.p = NULL;
    l->lang.n = 0;
    lang_clear(cat->alloc, l);
    l->lang = keep;
  }
  return l;
}

static GDEFCORE_Result stage_tree(GDEFCORE_Changeset * changeset,
    const char * id, size_t id_len, const char * lang, size_t lang_len,
    const GDEFCORE_Tree * tree, int draft) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_Catalog * cat;
  GDEFCORE_Op * op = NULL;
  GDEFCORE_Doc tentative;
  GDEFCORE_Lang fresh;
  GDEFCORE_Lang * slot;
  Staging st;
  Refuse refused;
  GDEFCORE_Result rc;
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  refused.text[0] = '\0';
  if (changeset == NULL || changeset->applied || tree == NULL ||
      !gdefcore_lang_canon(lang, lang_len, tag, &lang_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  lang = tag;
  if (tree->resolved) {
    static const char why[] =
        "This tree was read resolved, with values from other languages, and "
        "cannot be saved. Read the language's own tree with "
        "gdefcore_entity_tree().";
    (void)gdefcore_changeset_set_refusal(changeset, why, sizeof why - 1);
    return GDEFCORE_ERR_INVALID;
  }
  if (gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  cat = changeset->catalog;
  rc = staging_load(cat, canon, &st);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  memset(&fresh, 0, sizeof fresh);
  rc = tree_to_lang(cat, changeset->accept_sealed, st.look.type,
      st.look.type_len, st.decls, st.ndecls, tree, 1, &fresh, &refused);
  if (rc == GDEFCORE_ERR_INVALID && refused.text[0] != '\0') {
    (void)gdefcore_changeset_set_refusal(changeset, refused.text,
        strlen(refused.text));
  }
  if (rc == GDEFCORE_OK) {
    rc = staged_base(changeset, canon, &st, draft, &op, &tentative);
  } else {
    memset(&tentative, 0, sizeof tentative);
  }
  if (rc == GDEFCORE_OK) {
    rc = translation_check(changeset, canon, &st, op, &tentative, lang,
        lang_len, &fresh, NULL, 0);
  }
  if (rc == GDEFCORE_OK) {
    slot = doc_lang_reset(cat, &tentative, lang, lang_len);
    if (slot == NULL) {
      rc = tentative.nlangs >= cat->limits.max_languages ? GDEFCORE_ERR_LIMIT
                                                         : GDEFCORE_ERR_OOM;
    } else {
      /* The tree is the language's whole content (AD-14). */
      slot->fields = fresh.fields;
      slot->nfields = fresh.nfields;
      slot->groups = fresh.groups;
      memset(&fresh, 0, sizeof fresh);
    }
  }
  if (rc != GDEFCORE_OK) {
    lang_clear(cat->alloc, &fresh);
    doc_free(cat->alloc, &tentative);
    staging_free(cat, &st);
    return rc;
  }
  return stage_finish(changeset, canon, &st, op, &tentative, lang, lang_len,
      draft);
}

GDEFCORE_Result gdefcore_tree_save(GDEFCORE_Changeset * changeset,
    const char * id, size_t id_len, const char * lang, size_t lang_len,
    const GDEFCORE_Tree * tree) {
  return stage_tree(changeset, id, id_len, lang, lang_len, tree, 0);
}

GDEFCORE_Result gdefcore_tree_save_draft(GDEFCORE_Changeset * changeset,
    const char * id, size_t id_len, const char * lang, size_t lang_len,
    const GDEFCORE_Tree * tree) {
  return stage_tree(changeset, id, id_len, lang, lang_len, tree, 1);
}

/* Language @p l as a public tree: the root's values on the root item, the
 * items of its multiple fields (with their ids) and its group items. With
 * @p resolved, the tree says where each value and per-language list is from:
 * a composed language's own record of it, else @p l's tag. */
static GDEFCORE_Result lang_to_tree(GDEFCORE_Catalog * cat,
    const GDEFCORE_Decl * decls, size_t ndecls, const GDEFCORE_Lang * l,
    int resolved, GDEFCORE_Tree ** out) {
  GDEFCORE_Tree * t = NULL;
  size_t * map = NULL;
  size_t gn = gdefcore_tree_item_count(l->groups);
  size_t j;
  size_t k;
  GDEFCORE_Result rc = gdefcore_ent_tree_new(cat->alloc, &t);
  for (j = 0; rc == GDEFCORE_OK && j < l->nfields; j++) {
    const GDEFCORE_Vals * f = &l->fields[j];
    const GDEFCORE_Decl * d = decl_named(decls, ndecls, f->name.p, f->name.n);
    int items = f->ids != NULL || (d != NULL ? d->many : f->nvals != 1);
    if (d != NULL && d->per_language) {
      rc = gdefcore_tree_set_list(t, 0, f->name.p, f->name.n);
      if (rc == GDEFCORE_OK && resolved) {
        rc = gdefcore_ent_tree_set_list_lang(t, 0, f->name.p, f->name.n,
            f->list_from != NULL ? f->list_from : l->lang.p);
      }
    }
    for (k = 0; rc == GDEFCORE_OK && k < f->nvals; k++) {
      size_t item = 0;
      /* A personal value read from storage keeps the subject stored with
       * it (story S7), for the read path to open it with. */
      const char * sub = f->subjects != NULL ? f->subjects[k].p : NULL;
      size_t sub_len = f->subjects != NULL ? f->subjects[k].n : 0;
      if (items) {
        rc = gdefcore_tree_add(t, 0, f->name.p, f->name.n,
            f->ids != NULL ? f->ids[k] : 0, &item);
        if (rc == GDEFCORE_OK) {
          rc = gdefcore_ent_tree_put(t, item, NULL, 0, f->vals[k].p,
              f->vals[k].n, sub, sub_len);
        }
        if (rc == GDEFCORE_OK && resolved) {
          rc = gdefcore_ent_tree_set_value_lang(t, item, NULL, 0,
              f->from != NULL ? f->from[k] : l->lang.p);
        }
      } else {
        rc = gdefcore_ent_tree_put(t, 0, f->name.p, f->name.n, f->vals[k].p,
            f->vals[k].n, sub, sub_len);
        if (rc == GDEFCORE_OK && resolved) {
          rc = gdefcore_ent_tree_set_value_lang(t, 0, f->name.p, f->name.n,
              f->from != NULL ? f->from[k] : l->lang.p);
        }
      }
    }
  }
  if (rc == GDEFCORE_OK && gn > 0) {
    map = (size_t *)mem0(cat->alloc, gn * sizeof *map);
    if (map == NULL) {
      rc = GDEFCORE_ERR_OOM;
    }
  }
  for (j = 1; rc == GDEFCORE_OK && j < gn; j++) {
    GDEFCORE_TreeItem it;
    size_t item = 0;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    rc = gdefcore_tree_item(l->groups, j, &it);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_tree_add(t, it.parent == 0 ? 0 : map[it.parent], it.field,
          it.field_len, it.id, &item);
    }
    map[j] = item;
    for (k = 0; rc == GDEFCORE_OK && k < it.value_count; k++) {
      const char * f = NULL;
      size_t fn = 0;
      const char * text = NULL;
      size_t len = 0;
      rc = gdefcore_tree_value(l->groups, j, k, &f, &fn, &text, &len);
      if (rc == GDEFCORE_OK) {
        size_t sub_len = 0;
        const char * sub = gdefcore_ent_tree_value_subject(l->groups, j, k,
            &sub_len);
        rc = gdefcore_ent_tree_put(t, item, f, fn, text, len, sub, sub_len);
      }
      if (rc == GDEFCORE_OK && resolved) {
        const char * from = gdefcore_ent_tree_value_lang(l->groups, j, f, fn);
        rc = gdefcore_ent_tree_set_value_lang(t, item, f, fn,
            from != NULL ? from : l->lang.p);
      }
    }
  }
  for (j = 0; rc == GDEFCORE_OK && l->groups != NULL && j < l->groups->nlists;
       j++) {
    const GDEFCORE_TreeLocked * m = &l->groups->lists[j];
    rc = gdefcore_tree_set_list(t, m->item == 0 ? 0 : map[m->item], m->field,
        m->field_len);
    /* An exact layer's list is its own; a composed one says below. */
    if (rc == GDEFCORE_OK && resolved) {
      rc = gdefcore_ent_tree_set_list_lang(t,
          m->item == 0 ? 0 : map[m->item], m->field, m->field_len,
          l->lang.p);
    }
  }
  for (j = 0; rc == GDEFCORE_OK && resolved && l->groups != NULL &&
       j < l->groups->nlist_langs; j++) {
    const GDEFCORE_TreeLang * m = &l->groups->list_langs[j];
    rc = gdefcore_ent_tree_set_list_lang(t, m->item == 0 ? 0 : map[m->item],
        m->field, m->field_len, m->lang);
  }
  if (rc == GDEFCORE_OK) {
    t->resolved = resolved;
  }
  gcu_allocator_free(cat->alloc, map);
  if (rc != GDEFCORE_OK) {
    gdefcore_tree_free(t);
    return rc;
  }
  *out = t;
  return GDEFCORE_OK;
}

static GDEFCORE_Result doc_tree(GDEFCORE_Catalog * cat, const char * type,
    size_t type_len, const GDEFCORE_Doc * doc, const char * lang,
    size_t lang_len, GDEFCORE_Tree ** out) {
  GDEFCORE_Decl * decls = NULL;
  size_t ndecls = 0;
  size_t i;
  GDEFCORE_Result rc;
  for (i = 0; i < doc->nlangs; i++) {
    if (span_eq(doc->langs[i].lang.p, doc->langs[i].lang.n, lang, lang_len)) {
      break;
    }
  }
  if (i == doc->nlangs) {
    return GDEFCORE_ERR_INVALID; /* no content in that language */
  }
  rc = load_type(cat, type, type_len, NULL, &decls, &ndecls, NULL, NULL, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  {
    GDEFCORE_Doc composed;
    rc = gdefcore_ent_compose(cat->alloc, decls, ndecls, doc, lang, lang_len,
        &composed);
    if (rc == GDEFCORE_OK) {
      rc = lang_to_tree(cat, decls, ndecls, &composed.langs[0], 0, out);
      doc_free(cat->alloc, &composed);
    }
  }
  decls_free(cat->alloc, decls, ndecls);
  return rc;
}

static int touch_op(int kind);

GDEFCORE_Result gdefcore_ent_written_tree(const GDEFCORE_Changeset * cs,
    size_t index, GDEFCORE_Tree ** out_tree) {
  GDEFCORE_Catalog * cat = cs->catalog;
  const GDEFCORE_Op * op = NULL;
  const GDEFCORE_Doc * from = NULL;
  GDEFCORE_EntLook look;
  GDEFCORE_Doc doc;
  GDEFCORE_Result rc = GDEFCORE_OK;
  size_t seen = 0;
  size_t i;
  int read = 0;
  *out_tree = NULL;
  for (i = 0; op == NULL && i < cs->nops; i++) {
    if (touch_op(cs->ops[i].kind) && seen++ == index) {
      op = &cs->ops[i];
    }
  }
  if (op == NULL || op->id.p == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  memset(&doc, 0, sizeof doc);
  switch (op->kind) {
  case GDEFCORE_OP_SAVE:
  case GDEFCORE_OP_DRAFT:
    from = &op->staged;
    break;
  case GDEFCORE_OP_REVERT:
    rc = gdefcore_ent_read_doc(cat, op->id.p, op->target_seq, 0, &doc);
    read = 1;
    break;
  case GDEFCORE_OP_PUBLISH:
  case GDEFCORE_OP_UNPUBLISH:
    rc = gdefcore_ent_lookup(cat, op->id.p, &look);
    if (rc == GDEFCORE_OK && look.has_draft) {
      rc = gdefcore_ent_read_doc(cat, op->id.p, 0, 1, &doc);
      read = 1;
    } else if (rc == GDEFCORE_OK && op->kind == GDEFCORE_OP_PUBLISH &&
               look.exists && look.revision > 0) {
      rc = gdefcore_ent_read_doc(cat, op->id.p, 0, 0, &doc);
      read = 1;
    } else if (rc == GDEFCORE_ERR_INVALID) {
      return GDEFCORE_OK;
    }
    break;
  default:
    return GDEFCORE_OK;
  }
  if (rc == GDEFCORE_OK && (read || from != NULL)) {
    rc = doc_tree(cat, op->type_name.p, op->type_name.n,
        read ? &doc : from, "en", 2, out_tree);
    if (rc == GDEFCORE_ERR_INVALID) {
      rc = GDEFCORE_OK; /* no values: nothing to judge */
    }
  }
  if (read) {
    doc_free(cat->alloc, &doc);
  }
  return rc;
}

GDEFCORE_Result gdefcore_entity_tree(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * changeset, int view, const char * id,
    size_t id_len, const char * lang, size_t lang_len,
    GDEFCORE_Tree ** out_tree) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  GDEFCORE_Doc doc;
  GDEFCORE_Result rc;
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  if (catalog == NULL || out_tree == NULL ||
      !gdefcore_lang_canon(lang, lang_len, tag, &lang_len) ||
      (view != GDEFCORE_VIEW_PUBLISHED && view != GDEFCORE_VIEW_DRAFT &&
          view != GDEFCORE_VIEW_CURRENT)) {
    return GDEFCORE_ERR_INVALID;
  }
  lang = tag;
  if (gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  if (changeset != NULL) {
    size_t i;
    for (i = 0; i < changeset->nops; i++) {
      const GDEFCORE_Op * op = &changeset->ops[i];
      if (op->id.p != NULL &&
          span_eq(op->id.p, op->id.n, canon, GDEFCORE_PUBLIC_ID_LEN) &&
          op->kind != GDEFCORE_OP_DEFINE) {
        if (op->kind == GDEFCORE_OP_CLEAR) {
          return GDEFCORE_ERR_INVALID;
        }
        return doc_tree(catalog, op->type_name.p, op->type_name.n, &op->staged,
            lang, lang_len, out_tree);
      }
    }
  }
  rc = view_doc(catalog, canon, view, &look, &doc);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = doc_tree(catalog, look.type, look.type_len, &doc, lang, lang_len,
      out_tree);
  doc_free(catalog->alloc, &doc);
  return rc;
}

GDEFCORE_Result gdefcore_entity_source_language(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * changeset, int view, const char * id,
    size_t id_len, char ** out_lang, size_t * out_len) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  const GDEFCORE_Doc * from = NULL;
  GDEFCORE_Doc doc;
  GDEFCORE_Result rc = GDEFCORE_OK;
  char * name = NULL;
  size_t i;
  if (catalog == NULL || out_lang == NULL || out_len == NULL ||
      (view != GDEFCORE_VIEW_PUBLISHED && view != GDEFCORE_VIEW_DRAFT &&
          view != GDEFCORE_VIEW_CURRENT) ||
      gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  memset(&doc, 0, sizeof doc);
  for (i = 0; changeset != NULL && from == NULL && i < changeset->nops; i++) {
    const GDEFCORE_Op * op = &changeset->ops[i];
    if (op->id.p != NULL &&
        span_eq(op->id.p, op->id.n, canon, GDEFCORE_PUBLIC_ID_LEN) &&
        op->kind != GDEFCORE_OP_DEFINE) {
      if (op->kind == GDEFCORE_OP_CLEAR) {
        return GDEFCORE_ERR_INVALID;
      }
      from = &op->staged;
    }
  }
  if (from == NULL) {
    rc = view_doc(catalog, canon, view, NULL, &doc);
    from = &doc;
  }
  if (rc == GDEFCORE_OK && from->source.n > 0) {
    name = gdefcore_ent_dup(catalog->alloc, from->source.p, from->source.n);
    rc = name == NULL ? GDEFCORE_ERR_OOM : GDEFCORE_OK;
  }
  if (rc == GDEFCORE_OK) {
    *out_lang = name;
    *out_len = name == NULL ? 0 : from->source.n;
  }
  doc_free(catalog->alloc, &doc);
  return rc;
}

GDEFCORE_Result gdefcore_ent_own_layer(GDEFCORE_Catalog * catalog,
    const char * type, size_t type_len, const char * path, size_t path_len,
    int * out_own) {
  GDEFCORE_Decl * decls = NULL;
  size_t ndecls = 0;
  const GDEFCORE_Decl * d;
  GDEFCORE_Result rc = load_type(catalog, type, type_len, NULL, &decls,
      &ndecls, NULL, NULL, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  d = gdefcore_ent_decl_at(decls, ndecls, path, path_len);
  *out_own = (d != NULL && d->translatable) ||
      gdefcore_ent_localized(decls, ndecls, path, path_len);
  decls_free(catalog->alloc, decls, ndecls);
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_ent_draft_languages(GDEFCORE_Catalog * catalog,
    const char * canon, char *** out_langs, size_t ** out_lens,
    size_t * out_count) {
  GDEFCORE_Doc doc;
  char ** names;
  size_t * lens;
  size_t i;
  GDEFCORE_Result rc = view_doc(catalog, canon, GDEFCORE_VIEW_DRAFT, NULL,
      &doc);
  *out_langs = NULL;
  *out_lens = NULL;
  *out_count = 0;
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  names = (char **)gcu_allocator_calloc(catalog->alloc, doc.nlangs + 1,
      sizeof *names);
  lens = (size_t *)gcu_allocator_calloc(catalog->alloc, doc.nlangs + 1,
      sizeof *lens);
  rc = names == NULL || lens == NULL ? GDEFCORE_ERR_OOM : GDEFCORE_OK;
  for (i = 0; rc == GDEFCORE_OK && i < doc.nlangs; i++) {
    names[i] = gdefcore_ent_dup(catalog->alloc, doc.langs[i].lang.p,
        doc.langs[i].lang.n);
    lens[i] = doc.langs[i].lang.n;
    rc = names[i] == NULL ? GDEFCORE_ERR_OOM : GDEFCORE_OK;
  }
  if (rc != GDEFCORE_OK) {
    gdefcore_values_free(catalog, names, lens, names == NULL ? 0 : doc.nlangs);
  } else {
    *out_langs = names;
    *out_lens = lens;
    *out_count = doc.nlangs;
  }
  doc_free(catalog->alloc, &doc);
  return rc;
}

GDEFCORE_Result gdefcore_entity_revision_tree(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len, uint64_t seq, const char * lang,
    size_t lang_len, GDEFCORE_Tree ** out_tree) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  GDEFCORE_Doc doc;
  GDEFCORE_Result rc;
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  if (catalog == NULL || out_tree == NULL || seq == 0 ||
      !gdefcore_lang_canon(lang, lang_len, tag, &lang_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  lang = tag;
  if (gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_ent_lookup(catalog, canon, &look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (!look.exists || seq > look.revision) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_ent_read_doc(catalog, canon, seq, 0, &doc);
  if (rc != GDEFCORE_OK) {
    /* A revision that cannot be read is not one that was never recorded. */
    return rc;
  }
  rc = doc_tree(catalog, look.type, look.type_len, &doc, lang, lang_len,
      out_tree);
  doc_free(catalog->alloc, &doc);
  return rc;
}

GDEFCORE_Result gdefcore_type_tree_field_count(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, size_t * out_count) {
  GDEFCORE_Decl * decls = NULL;
  size_t n = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_count == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = load_type(catalog, name, name_len, NULL, &decls, &n, NULL, NULL, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  decls_free(catalog->alloc, decls, n);
  *out_count = n;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_type_tree_field(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, size_t index, GDEFCORE_FieldInfo * out) {
  GDEFCORE_Decl * decls = NULL;
  size_t n = 0;
  size_t k;
  const GDEFCORE_Decl * d;
  GDEFCORE_FieldInfo info;
  GDEFCORE_Result rc;
  if (catalog == NULL || out == NULL || out->size != sizeof *out) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = load_type(catalog, name, name_len, NULL, &decls, &n, NULL, NULL, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (index >= n || decls[index].name.n > GDEFCORE_FIELD_PATH_MAX ||
      decls[index].subject.n >= sizeof info.subject) {
    decls_free(catalog->alloc, decls, n);
    return GDEFCORE_ERR_INVALID;
  }
  d = &decls[index];
  memset(&info, 0, sizeof info);
  info.size = sizeof info;
  memcpy(info.path, d->name.p, d->name.n);
  info.path_len = d->name.n;
  info.parent = GDEFCORE_TREE_ROOT;
  for (k = d->name.n; k > 0; k--) {
    if (d->name.p[k - 1] == '.') {
      size_t g;
      info.name_at = k;
      for (g = 0; g < index; g++) {
        if (span_eq(decls[g].name.p, decls[g].name.n, d->name.p, k - 1)) {
          info.parent = g;
        }
      }
      break;
    }
  }
  for (k = 0; k < d->name.n; k++) {
    info.depth += d->name.p[k] == '.' ? 1u : 0u;
  }
  info.type = d->type;
  info.scale = d->scale;
  info.many = d->many;
  info.required = d->required;
  info.personal = d->personal;
  info.indexed = d->indexed;
  info.translatable = d->translatable;
  info.per_language = d->per_language;
  info.target_count = d->ntargets;
  if (d->subject.n > 0) {
    memcpy(info.subject, d->subject.p, d->subject.n);
    info.subject_len = d->subject.n;
  }
  decls_free(catalog->alloc, decls, n);
  *out = info;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_type_tree_field_target(GDEFCORE_Catalog * catalog,
    const char * name, size_t name_len, size_t index, size_t target,
    char ** out_name, size_t * out_len) {
  GDEFCORE_Decl * decls = NULL;
  size_t n = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_name == NULL || out_len == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = load_type(catalog, name, name_len, NULL, &decls, &n, NULL, NULL, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (index >= n || target >= decls[index].ntargets) {
    rc = GDEFCORE_ERR_INVALID;
  } else {
    char * copy = dup_span(catalog->alloc, decls[index].targets[target],
        decls[index].target_lens[target]);
    if (copy == NULL) {
      rc = GDEFCORE_ERR_OOM;
    } else {
      *out_name = copy;
      *out_len = decls[index].target_lens[target];
    }
  }
  decls_free(catalog->alloc, decls, n);
  return rc;
}

GDEFCORE_Result gdefcore_changeset_accept_sealed(
    GDEFCORE_Changeset * changeset) {
  if (changeset == NULL || changeset->applied) {
    return GDEFCORE_ERR_INVALID;
  }
  changeset->accept_sealed = 1;
  return GDEFCORE_OK;
}

/* Record whose sealed @p text is; @p subjects NULL leaves the changeset's
 * keys as they are (a parsed patch: the catalog's keys index it). */
static GDEFCORE_Result note_add(GDEFCORE_Changeset * changeset,
    struct GDEFCORE_Subjects * subjects, const char * text, size_t text_len,
    const char * subject, size_t subject_len,
    const uint8_t mac[GDEFSTOR_BLIND_MAC_BYTES]) {
  char sid[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_SealNote * next;
  GDEFCORE_SealNote * n;
  if (changeset == NULL || changeset->applied || text == NULL ||
      text_len == 0 ||
      gdefcore_id_canonical(subject, subject_len, sid) != GDEFCORE_OK ||
      (subjects != NULL && changeset->subjects != NULL &&
          changeset->subjects != subjects)) {
    return GDEFCORE_ERR_INVALID;
  }
  next = (GDEFCORE_SealNote *)gcu_allocator_realloc(changeset->catalog->alloc,
      changeset->notes, (changeset->nnotes + 1) * sizeof *next);
  if (next == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  changeset->notes = next;
  n = &changeset->notes[changeset->nnotes];
  memset(n, 0, sizeof *n);
  if (text_set(changeset->catalog->alloc, &n->text, text, text_len) !=
      GDEFCORE_OK) {
    return GDEFCORE_ERR_OOM;
  }
  memcpy(n->subject, sid, sizeof sid);
  if (mac != NULL) {
    memcpy(n->mac, mac, sizeof n->mac);
    n->has_mac = 1;
  }
  changeset->nnotes += 1;
  if (subjects != NULL) {
    changeset->subjects = subjects;
  }
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_changeset_note_sealed(GDEFCORE_Changeset * changeset,
    struct GDEFCORE_Subjects * subjects, const char * text, size_t text_len,
    const char * subject, size_t subject_len,
    const uint8_t mac[GDEFSTOR_BLIND_MAC_BYTES]) {
  if (subjects == NULL || text == NULL || !sealed_ok(text, text_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  return note_add(changeset, subjects, text, text_len, subject, subject_len,
      mac);
}

/* The note a changeset holds for sealed @p text, or NULL. */
static const GDEFCORE_SealNote * note_of(const GDEFCORE_Changeset * cs,
    const char * text, size_t len) {
  size_t i;
  for (i = 0; i < cs->nnotes; i++) {
    if (span_eq(cs->notes[i].text.p, cs->notes[i].text.n, text, len)) {
      return &cs->notes[i];
    }
  }
  return NULL;
}

static GDEFCORE_Result draft_fits(GDEFCORE_Changeset * cs,
    const GDEFCORE_Op * op, int required);

/* Leave the record's current values as what @p op stages. */
static GDEFCORE_Result stage_current(GDEFCORE_Catalog * cat,
    GDEFCORE_Op * op) {
  GDEFCORE_Doc now;
  GDEFCORE_Result rc;
  memset(&now, 0, sizeof now);
  rc = doc_clone(cat->alloc, &op->base, &now);
  if (rc == GDEFCORE_OK && op->staged.source.n != 0) {
    rc = text_set(cat->alloc, &now.source, op->staged.source.p,
        op->staged.source.n);
  }
  if (rc != GDEFCORE_OK) {
    doc_free(cat->alloc, &now);
    return rc;
  }
  doc_free(cat->alloc, &op->staged);
  op->staged = now;
  return GDEFCORE_OK;
}

/*
 * What the unpublish @p op does with the record's draft, since only published
 * content has drafts (GDEFCORE_Op::unpublish), and what it stages: the draft
 * when that becomes the current values, the current values otherwise, so that
 * hooks and vets see what is written. A draft becomes the current values of a
 * content record when it was made from the newest revision and fits its type;
 * a stale one, or one of a configuration or system type (whose current values
 * are vetted as what is in force), goes into the history only.
 */
static GDEFCORE_Result decide_unpublish(GDEFCORE_Changeset * cs,
    GDEFCORE_Op * op, const GDEFCORE_EntLook * look, int kind) {
  GDEFCORE_Catalog * cat = cs->catalog;
  GDEFCORE_Doc whole;
  GDEFCORE_Result rc;
  op->unpublish = GDEFCORE_UNPUBLISH_PLAIN;
  doc_free(cat->alloc, &op->draft);
  memset(&op->draft, 0, sizeof op->draft);
  if (!look->exists || !look->has_draft) {
    return GDEFCORE_OK;
  }
  memset(&whole, 0, sizeof whole);
  rc = gdefcore_ent_read_doc(cat, op->id.p, 0, 1, &whole);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_read_doc(cat, op->id.p, 0, GDEFCORE_READ_DRAFT_ONLY,
        &op->draft);
  }
  if (rc == GDEFCORE_OK && look->source_len != 0) {
    rc = text_set(cat->alloc, &whole.source, look->source, look->source_len);
    if (rc == GDEFCORE_OK) {
      rc = text_set(cat->alloc, &op->draft.source, look->source,
          look->source_len);
    }
  }
  if (rc != GDEFCORE_OK) {
    doc_free(cat->alloc, &whole);
    return rc;
  }
  doc_free(cat->alloc, &op->staged);
  op->staged = whole;
  rc = draft_fits(cs, op, 0);
  if (rc == GDEFCORE_ERR_INVALID) {
    text_clear(cat->alloc, &cs->refusal);
    op->unpublish = GDEFCORE_UNPUBLISH_DROP;
  } else if (rc != GDEFCORE_OK) {
    return rc;
  } else if (!builtin_name(op->type_name.p, op->type_name.n) &&
             kind_of(kind) != GDEFCORE_TYPE_CONFIG &&
             look->draft_base == look->revision) {
    op->unpublish = GDEFCORE_UNPUBLISH_CURRENT;
    return GDEFCORE_OK;
  } else {
    op->unpublish = GDEFCORE_UNPUBLISH_HISTORY;
  }
  return stage_current(cat, op);
}

/*
 * Stage an operation on an entity that carries no field values of its own:
 * a publish (its draft applied, if it has one), an unpublish or a clear. The
 * op holds the current values as its base and, as what it stages, what the
 * entity's content becomes, so the diff, the template vet and the
 * personal-value check see the change as the changeset leaves it.
 */
static GDEFCORE_Result stage_record_op(GDEFCORE_Changeset * changeset,
    const char * id, size_t id_len, int kind) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_Catalog * cat;
  GDEFCORE_Op * op = NULL;
  GDEFCORE_Doc staged;
  GDEFCORE_Doc base;
  Staging st;
  GDEFCORE_Result rc;
  if (changeset == NULL || changeset->applied) {
    return GDEFCORE_ERR_INVALID;
  }
  if (gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  if (find_op_id(changeset, canon, GDEFCORE_PUBLIC_ID_LEN) != NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  cat = changeset->catalog;
  memset(&staged, 0, sizeof staged);
  memset(&base, 0, sizeof base);
  rc = staging_load(cat, canon, &st);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = current_doc(cat, canon, &st.look, &base);
  if (rc == GDEFCORE_OK && kind == GDEFCORE_OP_PUBLISH) {
    if (st.look.has_draft) {
      rc = gdefcore_ent_read_doc(cat, canon, 0, 1, &staged);
      /* A reservation with nothing in it is not something to publish. */
      if (rc == GDEFCORE_OK && st.look.reserved && staged.nlangs == 0) {
        rc = GDEFCORE_ERR_INVALID;
      }
    } else if (!st.look.exists || st.look.revision == 0) {
      rc = GDEFCORE_ERR_INVALID;
    } else {
      rc = doc_clone(cat->alloc, &base, &staged);
    }
    /* What is published must hold personal values only sealed. */
    if (rc == GDEFCORE_OK && !doc_personal_sealed(&staged, st.decls, st.ndecls)) {
      rc = GDEFCORE_ERR_INVALID;
    }
  } else if (rc == GDEFCORE_OK && kind != GDEFCORE_OP_CLEAR) {
    rc = doc_clone(cat->alloc, &base, &staged);
  }
  if (rc == GDEFCORE_OK && st.look.source_len != 0) {
    rc = text_set(cat->alloc, &staged.source, st.look.source,
        st.look.source_len);
  }
  if (rc == GDEFCORE_OK) {
    rc = add_op(changeset, &op);
  }
  if (rc == GDEFCORE_OK) {
    op->kind = kind;
    op->staged = staged;
    op->base = base;
    memset(&staged, 0, sizeof staged);
    memset(&base, 0, sizeof base);
    rc = op_from_staging(cat, op, canon, &st);
    if (rc == GDEFCORE_OK && kind == GDEFCORE_OP_UNPUBLISH) {
      rc = decide_unpublish(changeset, op, &st.look, st.kind);
    }
    if (rc != GDEFCORE_OK) {
      op_free(cat->alloc, op);
      changeset->nops -= 1;
    }
  }
  doc_free(cat->alloc, &staged);
  doc_free(cat->alloc, &base);
  staging_free(cat, &st);
  return rc;
}

GDEFCORE_Result gdefcore_entity_publish(GDEFCORE_Changeset * changeset,
    const char * id, size_t id_len) {
  return stage_record_op(changeset, id, id_len, GDEFCORE_OP_PUBLISH);
}

GDEFCORE_Result gdefcore_entity_unpublish(GDEFCORE_Changeset * changeset,
    const char * id, size_t id_len) {
  return stage_record_op(changeset, id, id_len, GDEFCORE_OP_UNPUBLISH);
}

GDEFCORE_Result gdefcore_entity_clear(GDEFCORE_Changeset * changeset,
    const char * id, size_t id_len) {
  return stage_record_op(changeset, id, id_len, GDEFCORE_OP_CLEAR);
}

/* ---- reading an entity ---------------------------------------------------- */

GDEFCORE_Result gdefcore_entity_revision_count(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len, size_t * out_count) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_count == NULL ||
      gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_ent_lookup(catalog, canon, &look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (!look.exists) {
    *out_count = 0;
    return GDEFCORE_OK;
  }
  return gdefcore_ent_history(catalog, canon, out_count, 0, NULL, NULL, NULL);
}

GDEFCORE_Result gdefcore_entity_revision_at(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len, size_t index, uint64_t * out_seq,
    char ** out_actor, size_t * out_actor_len) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  uint64_t seq = 0;
  char * who = NULL;
  size_t who_len = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_seq == NULL || out_actor == NULL ||
      gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_ent_lookup(catalog, canon, &look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (!look.exists) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_ent_history(catalog, canon, NULL, index, &seq, &who, &who_len);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  *out_seq = seq;
  *out_actor = who;
  if (out_actor_len != NULL) {
    *out_actor_len = who_len;
  }
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_entity_revision(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len, uint64_t * out_seq) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_seq == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  if (gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_ent_lookup(catalog, canon, &look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  *out_seq = look.revision;
  return GDEFCORE_OK;
}

static GDEFCORE_Result values_of(GDEFCORE_Catalog * cat,
    const GDEFCORE_Vals * slot, char *** out_texts, size_t ** out_lens,
    size_t * out_count) {
  char ** texts;
  size_t * lens;
  size_t i;
  if (slot == NULL || slot->nvals == 0) {
    return GDEFCORE_ERR_INVALID;
  }
  texts = (char **)mem0(cat->alloc, slot->nvals * sizeof *texts);
  lens = (size_t *)mem0(cat->alloc, slot->nvals * sizeof *lens);
  if (texts == NULL || lens == NULL) {
    gcu_allocator_free(cat->alloc, texts);
    gcu_allocator_free(cat->alloc, lens);
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; i < slot->nvals; i++) {
    texts[i] = dup_span(cat->alloc, slot->vals[i].p, slot->vals[i].n);
    if (texts[i] == NULL) {
      size_t k;
      for (k = 0; k < i; k++) {
        gcu_allocator_free(cat->alloc, texts[k]);
      }
      gcu_allocator_free(cat->alloc, texts);
      gcu_allocator_free(cat->alloc, lens);
      return GDEFCORE_ERR_OOM;
    }
    lens[i] = slot->vals[i].n;
  }
  *out_texts = texts;
  *out_lens = lens;
  *out_count = slot->nvals;
  return GDEFCORE_OK;
}

/* The values of @p field in language @p lang of @p doc, an entity of type
 * @p type, as that language reads (gdefcore_ent_compose()). */
static GDEFCORE_Result values_from(GDEFCORE_Catalog * cat, const char * type,
    size_t type_len, const GDEFCORE_Doc * doc, const char * lang,
    size_t lang_len, const char * field, size_t field_len, char *** out_texts,
    size_t ** out_lens, size_t * out_count) {
  GDEFCORE_Decl * decls = NULL;
  size_t ndecls = 0;
  GDEFCORE_Doc composed;
  GDEFCORE_Result rc;
  size_t i;
  int translated = 0;
  /* Only a language other than the source reads differently from what it
   * holds, so only that needs the declaration. */
  for (i = 0; i < doc->nlangs; i++) {
    translated |= span_eq(doc->langs[i].lang.p, doc->langs[i].lang.n,
        doc->source.p, doc->source.n);
  }
  translated = translated &&
      !span_eq(lang, lang_len, doc->source.p, doc->source.n);
  if (!translated || builtin_name(type, type_len)) {
    return values_of(cat, doc_field((GDEFCORE_Doc *)doc, lang, lang_len,
                              field, field_len),
        out_texts, out_lens, out_count);
  }
  rc = load_type(cat, type, type_len, NULL, &decls, &ndecls, NULL, NULL, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = gdefcore_ent_compose(cat->alloc, decls, ndecls, doc, lang, lang_len,
      &composed);
  if (rc == GDEFCORE_OK) {
    rc = values_of(cat, doc_field(&composed, lang, lang_len, field, field_len),
        out_texts, out_lens, out_count);
    doc_free(cat->alloc, &composed);
  }
  decls_free(cat->alloc, decls, ndecls);
  return rc;
}

/* The layer of @p doc in language @p lang, or NULL. */
static const GDEFCORE_Lang * doc_layer(const GDEFCORE_Doc * doc,
    const char * lang, size_t lang_len) {
  size_t i;
  for (i = 0; i < doc->nlangs; i++) {
    if (span_eq(doc->langs[i].lang.p, doc->langs[i].lang.n, lang, lang_len)) {
      return &doc->langs[i];
    }
  }
  return NULL;
}

/* @p doc, an entity of type @p type, as a read in @p chain shows it. */
static GDEFCORE_Result resolved_tree(GDEFCORE_Catalog * catalog,
    const char * type, size_t type_len, const GDEFCORE_Doc * doc,
    const GDEFCORE_Chain * chain, GDEFCORE_Tree ** out) {
  const GDEFCORE_Lang * source = doc_layer(doc, doc->source.p, doc->source.n);
  const GDEFCORE_Lang * one = NULL;
  GDEFCORE_Decl * decls = NULL;
  size_t ndecls = 0;
  GDEFCORE_Result rc;
  size_t i;
  if (builtin_name(type, type_len) || source == NULL) {
    /* A type whose values are all in one language, or a record with no source
     * to fall back to: one language whole. */
    for (i = 0; source == NULL && one == NULL && i < chain->n; i++) {
      one = doc_layer(doc, chain->tags[i].tag, chain->tags[i].len);
    }
    if (one == NULL) {
      one = doc_layer(doc, chain->asked, chain->asked_len);
    }
    if (one == NULL) {
      one = source;
    }
    if (one == NULL) {
      return GDEFCORE_ERR_INVALID;
    }
  }
  rc = load_type(catalog, type, type_len, NULL, &decls, &ndecls, NULL, NULL,
      NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (one != NULL) {
    rc = lang_to_tree(catalog, decls, ndecls, one, 1, out);
  } else {
    GDEFCORE_Doc composed;
    rc = gdefcore_ent_compose_chain(catalog->alloc, decls, ndecls, doc,
        chain->tags, chain->n, &composed);
    if (rc == GDEFCORE_OK) {
      rc = lang_to_tree(catalog, decls, ndecls, &composed.langs[0], 1, out);
      doc_free(catalog->alloc, &composed);
    }
  }
  decls_free(catalog->alloc, decls, ndecls);
  return rc;
}

GDEFCORE_Result gdefcore_ent_resolved_tree(GDEFCORE_Catalog * catalog,
    int view, uint64_t seq, const char * id, size_t id_len,
    const GDEFCORE_Chain * chain, GDEFCORE_Tree ** out_tree) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  GDEFCORE_Doc doc;
  GDEFCORE_Result rc;
  *out_tree = NULL;
  if (gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  if (seq == 0) {
    rc = view_doc(catalog, canon, view, &look, &doc);
  } else {
    rc = gdefcore_ent_lookup(catalog, canon, &look);
    if (rc == GDEFCORE_OK && (!look.exists || seq > look.revision)) {
      return GDEFCORE_ERR_INVALID;
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_ent_read_doc(catalog, canon, seq, 0, &doc);
    }
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = resolved_tree(catalog, look.type, look.type_len, &doc, chain, out_tree);
  doc_free(catalog->alloc, &doc);
  return rc;
}

GDEFCORE_Result gdefcore_ent_tree_values(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Tree * tree, const char * field, size_t field_len,
    char *** out_texts, size_t ** out_lens, size_t * out_count,
    char *** out_langs) {
  char ** texts = NULL;
  size_t * lens = NULL;
  char ** langs = NULL;
  const char * text = NULL;
  size_t len = 0;
  size_t n;
  size_t i;
  int single;
  GDEFCORE_Result rc = GDEFCORE_OK;
  *out_texts = NULL;
  *out_lens = NULL;
  *out_count = 0;
  if (out_langs != NULL) {
    *out_langs = NULL;
  }
  /* A single value is the root's own; a multiple field's are its items'. */
  single = gdefcore_tree_get(tree, 0, field, field_len, &text, &len) ==
               GDEFCORE_OK &&
           text != NULL;
  n = single ? 1 : gdefcore_tree_child_count(tree, 0, field, field_len);
  if (n == 0 || field_len == 0) {
    return GDEFCORE_ERR_INVALID;
  }
  texts = (char **)mem0(catalog->alloc, n * sizeof *texts);
  lens = (size_t *)mem0(catalog->alloc, n * sizeof *lens);
  langs = (char **)mem0(catalog->alloc, n * sizeof *langs);
  if (texts == NULL || lens == NULL || langs == NULL) {
    rc = GDEFCORE_ERR_OOM;
  }
  for (i = 0; rc == GDEFCORE_OK && i < n; i++) {
    size_t at = 0;
    const char * from;
    if (!single) {
      rc = gdefcore_tree_child(tree, 0, field, field_len, i, &at);
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_tree_get(tree, at, NULL, 0, &text, &len);
      }
      if (rc == GDEFCORE_OK && text == NULL) {
        rc = GDEFCORE_ERR_INVALID; /* a group's items are no values */
      }
    }
    if (rc != GDEFCORE_OK) {
      break;
    }
    from = gdefcore_ent_tree_value_lang(tree, at, single ? field : NULL,
        single ? field_len : 0);
    texts[i] = dup_span(catalog->alloc, text, len);
    lens[i] = len;
    langs[i] = from == NULL ? NULL : dup_span(catalog->alloc, from,
                                         strlen(from));
    if (texts[i] == NULL || (from != NULL && langs[i] == NULL)) {
      rc = GDEFCORE_ERR_OOM;
    }
  }
  if (rc != GDEFCORE_OK) {
    gdefcore_values_free(catalog, texts, lens, texts == NULL ? 0 : n);
    gdefcore_values_free(catalog, langs, NULL, langs == NULL ? 0 : n);
    return rc;
  }
  if (out_langs != NULL) {
    *out_langs = langs;
  } else {
    gdefcore_values_free(catalog, langs, NULL, n);
  }
  *out_texts = texts;
  *out_lens = lens;
  *out_count = n;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_ent_values_resolved(GDEFCORE_Catalog * catalog,
    int view, const char * id, size_t id_len, const GDEFCORE_Chain * chain,
    const char * field, size_t field_len, char *** out_texts,
    size_t ** out_lens, size_t * out_count) {
  GDEFCORE_Chain source;
  GDEFCORE_Tree * tree = NULL;
  GDEFCORE_Result rc;
  *out_texts = NULL;
  *out_lens = NULL;
  *out_count = 0;
  if (chain == NULL) {
    source.asked_len = 0;
    source.asked[0] = '\0';
    source.n = 0;
    chain = &source;
  }
  rc = gdefcore_ent_resolved_tree(catalog, view, 0, id, id_len, chain, &tree);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_tree_values(catalog, tree, field, field_len, out_texts,
        out_lens, out_count, NULL);
  }
  gdefcore_tree_free(tree);
  return rc;
}

void gdefcore_values_free(GDEFCORE_Catalog * catalog, char ** texts,
    size_t * lens, size_t count) {
  size_t i;
  if (catalog == NULL) {
    return;
  }
  for (i = 0; i < count; i++) {
    gcu_allocator_free(catalog->alloc, texts == NULL ? NULL : texts[i]);
  }
  gcu_allocator_free(catalog->alloc, texts);
  gcu_allocator_free(catalog->alloc, lens);
}

GDEFCORE_Result gdefcore_entity_languages(GDEFCORE_Catalog * catalog, const char * id,
    size_t id_len, char *** out_langs, size_t ** out_lens, size_t * out_count) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFSTOR_Languages * langs = NULL;
  char ** names = NULL;
  size_t * lens = NULL;
  size_t n;
  size_t i;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_langs == NULL || out_lens == NULL || out_count == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_langs = NULL;
  *out_lens = NULL;
  *out_count = 0;
  if (gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = map_stor(gdefstor_entity_languages(catalog->store, (const char *)catalog->tenant,
      catalog->tenant_len, canon, GDEFCORE_PUBLIC_ID_LEN, 0, &langs));
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  n = gdefstor_languages_count(langs);
  if (n > 0) {
    names = (char **)gcu_allocator_realloc(catalog->alloc, NULL, n * sizeof *names);
    lens = (size_t *)gcu_allocator_realloc(catalog->alloc, NULL, n * sizeof *lens);
    if (names == NULL || lens == NULL) {
      gcu_allocator_free(catalog->alloc, names);
      gcu_allocator_free(catalog->alloc, lens);
      gdefstor_languages_free(langs);
      return GDEFCORE_ERR_OOM;
    }
    memset(names, 0, n * sizeof *names);
  }
  for (i = 0; i < n; i++) {
    const char * lang = NULL;
    size_t lang_len = 0;
    if (gdefstor_languages_get(langs, i, &lang, &lang_len) != GDEFSTOR_OK) {
      rc = GDEFCORE_ERR_CORRUPT;
      break;
    }
    names[i] = (char *)gcu_allocator_realloc(catalog->alloc, NULL, lang_len + 1);
    if (names[i] == NULL) {
      rc = GDEFCORE_ERR_OOM;
      break;
    }
    memcpy(names[i], lang, lang_len);
    names[i][lang_len] = '\0';
    lens[i] = lang_len;
  }
  gdefstor_languages_free(langs);
  if (rc != GDEFCORE_OK) {
    gdefcore_values_free(catalog, names, lens, n);
    return rc;
  }
  *out_langs = names;
  *out_lens = lens;
  *out_count = n;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_entity_values(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * changeset, int view, const char * id,
    size_t id_len, const char * lang, size_t lang_len, const char * field,
    size_t field_len, char *** out_texts, size_t ** out_lens,
    size_t * out_count) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  const GDEFCORE_Op * op;
  GDEFCORE_EntLook look;
  GDEFCORE_Doc doc;
  GDEFCORE_Result rc;
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  if (catalog == NULL || out_texts == NULL || out_lens == NULL ||
      out_count == NULL ||
      !gdefcore_lang_canon(lang, lang_len, tag, &lang_len) ||
      (view != GDEFCORE_VIEW_PUBLISHED && view != GDEFCORE_VIEW_DRAFT &&
          view != GDEFCORE_VIEW_CURRENT)) {
    return GDEFCORE_ERR_INVALID;
  }
  if (gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  lang = tag;
  if (changeset != NULL) {
    size_t i;
    for (i = 0; i < changeset->nops; i++) {
      op = &changeset->ops[i];
      if (op->id.p != NULL &&
          span_eq(op->id.p, op->id.n, canon, GDEFCORE_PUBLIC_ID_LEN) &&
          op->kind != GDEFCORE_OP_DEFINE) {
        if (op->kind == GDEFCORE_OP_CLEAR) {
          return GDEFCORE_ERR_INVALID;
        }
        return values_from(catalog, op->type_name.p, op->type_name.n,
            &op->staged, lang, lang_len, field, field_len, out_texts, out_lens,
            out_count);
      }
    }
  }
  rc = view_doc(catalog, canon, view, &look, &doc);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = values_from(catalog, look.type, look.type_len, &doc, lang, lang_len,
      field, field_len, out_texts, out_lens, out_count);
  doc_free(catalog->alloc, &doc);
  return rc;
}

GDEFCORE_Result gdefcore_entity_values_many(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * changeset, int view, const char * id,
    size_t id_len, const char * lang, size_t lang_len,
    GDEFCORE_Field_Values * fields, size_t field_count) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  GDEFCORE_Doc doc;
  GDEFCORE_Result rc = GDEFCORE_OK;
  size_t i;
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  if (catalog == NULL ||
      !gdefcore_lang_canon(lang, lang_len, tag, &lang_len) ||
      (fields == NULL && field_count != 0) ||
      (view != GDEFCORE_VIEW_PUBLISHED && view != GDEFCORE_VIEW_DRAFT &&
          view != GDEFCORE_VIEW_CURRENT)) {
    return GDEFCORE_ERR_INVALID;
  }
  lang = tag;
  for (i = 0; i < field_count; i++) {
    if (fields[i].size != sizeof fields[i] || fields[i].field == NULL) {
      return GDEFCORE_ERR_INVALID;
    }
    fields[i].texts = NULL;
    fields[i].lens = NULL;
    fields[i].count = 0;
  }
  if (gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  if (changeset != NULL) {
    /* A changeset that touches the entity answers from what it staged: the
     * single read decides that, field by field. */
    for (i = 0; rc == GDEFCORE_OK && i < field_count; i++) {
      rc = gdefcore_entity_values(catalog, changeset, view, canon,
          GDEFCORE_PUBLIC_ID_LEN, lang, lang_len, fields[i].field,
          fields[i].field_len, &fields[i].texts, &fields[i].lens,
          &fields[i].count);
      if (rc == GDEFCORE_ERR_INVALID) {
        fields[i].texts = NULL;
        fields[i].lens = NULL;
        fields[i].count = 0;
        rc = GDEFCORE_OK;
      }
    }
  } else {
    rc = view_doc(catalog, canon, view, &look, &doc);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    for (i = 0; rc == GDEFCORE_OK && i < field_count; i++) {
      rc = values_from(catalog, look.type, look.type_len, &doc, lang, lang_len,
          fields[i].field, fields[i].field_len, &fields[i].texts,
          &fields[i].lens, &fields[i].count);
      if (rc == GDEFCORE_ERR_INVALID) {
        fields[i].texts = NULL;
        fields[i].lens = NULL;
        fields[i].count = 0;
        rc = GDEFCORE_OK;
      }
    }
    doc_free(catalog->alloc, &doc);
  }
  if (rc != GDEFCORE_OK) {
    for (i = 0; i < field_count; i++) {
      gdefcore_values_free(catalog, fields[i].texts, fields[i].lens,
          fields[i].count);
      fields[i].texts = NULL;
      fields[i].lens = NULL;
      fields[i].count = 0;
    }
  }
  return rc;
}

GDEFCORE_Result gdefcore_entity_revision_values(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len, uint64_t seq, const char * lang,
    size_t lang_len, const char * field, size_t field_len, char *** out_texts,
    size_t ** out_lens, size_t * out_count) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  GDEFCORE_Doc doc;
  GDEFCORE_Result rc;
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  if (catalog == NULL || out_texts == NULL || out_lens == NULL ||
      out_count == NULL || field == NULL || seq == 0 ||
      !gdefcore_lang_canon(lang, lang_len, tag, &lang_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  lang = tag;
  if (gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_ent_lookup(catalog, canon, &look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (!look.exists || seq > look.revision) {
    /* A sequence that was never recorded is no revision of this entity. */
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_ent_read_doc(catalog, canon, seq, 0, &doc);
  if (rc != GDEFCORE_OK) {
    /* A revision that cannot be read is not one that was never recorded. */
    return rc;
  }
  rc = values_from(catalog, look.type, look.type_len, &doc, lang, lang_len,
      field, field_len, out_texts, out_lens, out_count);
  doc_free(catalog->alloc, &doc);
  return rc;
}

static int cmp_cstr(const void * a, const void * b) {
  return strcmp(*(char *const *)a, *(char *const *)b);
}

static void free_cstrs(const GDEFCORE_Allocator * alloc, char ** items,
    size_t n) {
  size_t i;
  if (items == NULL) {
    return;
  }
  for (i = 0; i < n; i++) {
    gcu_allocator_free(alloc, items[i]);
  }
  gcu_allocator_free(alloc, items);
}

static const GDEFCORE_Lang * lang_of(const GDEFCORE_Doc * doc,
    const GDEFCORE_Text * lang) {
  size_t i;
  for (i = 0; i < doc->nlangs; i++) {
    if (span_eq(doc->langs[i].lang.p, doc->langs[i].lang.n, lang->p, lang->n)) {
      return &doc->langs[i];
    }
  }
  return NULL;
}

/* One line per language and group field of the root whose items changed
 * (story S6d): `en lines: 2 items -> 3 items`. A group's items are compared
 * whole, ids, order and values; the line counts them. */
static GDEFCORE_Result group_lines(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Op * op, char *** lines, size_t * nlines) {
  size_t pass;
  for (pass = 0; pass < 2; pass++) {
    const GDEFCORE_Doc * doc = pass == 0 ? &op->base : &op->staged;
    const GDEFCORE_Doc * other = pass == 0 ? &op->staged : &op->base;
    size_t li;
    for (li = 0; li < doc->nlangs; li++) {
      const GDEFCORE_Lang * l = &doc->langs[li];
      const GDEFCORE_Lang * o = lang_of(other, &l->lang);
      size_t n = gdefcore_tree_item_count(l->groups);
      size_t i;
      for (i = 1; i < n; i++) {
        GDEFCORE_TreeItem it;
        const GDEFCORE_Tree * before;
        const GDEFCORE_Tree * after;
        size_t j;
        int seen = 0;
        char * line;
        int kn;
        memset(&it, 0, sizeof it);
        it.size = sizeof it;
        if (gdefcore_tree_item(l->groups, i, &it) != GDEFCORE_OK) {
          return GDEFCORE_ERR_INTERNAL;
        }
        if (it.parent != 0) {
          continue;
        }
        /* Each field once: its first item, and in the second pass only a
         * field the first did not see. */
        for (j = 1; j < i && !seen; j++) {
          GDEFCORE_TreeItem e;
          memset(&e, 0, sizeof e);
          e.size = sizeof e;
          seen = gdefcore_tree_item(l->groups, j, &e) == GDEFCORE_OK &&
                 e.parent == 0 &&
                 span_eq(e.field, e.field_len, it.field, it.field_len);
        }
        if (seen || (pass == 1 && o != NULL &&
                        gdefcore_tree_child_count(o->groups, 0, it.field,
                            it.field_len) > 0)) {
          continue;
        }
        before = pass == 0 ? l->groups : (o == NULL ? NULL : o->groups);
        after = pass == 0 ? (o == NULL ? NULL : o->groups) : l->groups;
        if (gdefcore_ent_tree_field_equal(before, after, it.field,
                it.field_len)) {
          continue;
        }
        line = (char *)mem(alloc, l->lang.n + it.field_len + 64);
        if (line == NULL) {
          return GDEFCORE_ERR_OOM;
        }
        kn = snprintf(line, l->lang.n + it.field_len + 64,
            "%.*s %.*s: %zu items -> %zu items", (int)l->lang.n, l->lang.p,
            (int)it.field_len, it.field,
            gdefcore_tree_child_count(before, 0, it.field, it.field_len),
            gdefcore_tree_child_count(after, 0, it.field, it.field_len));
        if (kn <= 0) {
          gcu_allocator_free(alloc, line);
          return GDEFCORE_ERR_LIMIT;
        }
        {
          char ** next = (char **)gcu_allocator_realloc(alloc, *lines,
              (*nlines + 1) * sizeof *next);
          if (next == NULL) {
            gcu_allocator_free(alloc, line);
            return GDEFCORE_ERR_OOM;
          }
          *lines = next;
          (*lines)[(*nlines)++] = line;
        }
      }
    }
  }
  return GDEFCORE_OK;
}

/* Every language of @p in and of @p other, each as it reads over @p in
 * (gdefcore_ent_compose()), into @p out. */
static GDEFCORE_Result composed_side(GDEFCORE_Catalog * cat,
    const GDEFCORE_Decl * decls, size_t ndecls, const GDEFCORE_Doc * in,
    const GDEFCORE_Doc * other, GDEFCORE_Doc * out) {
  size_t pass;
  size_t i;
  GDEFCORE_Result rc = GDEFCORE_OK;
  memset(out, 0, sizeof *out);
  out->langs = (GDEFCORE_Lang *)mem0(cat->alloc,
      (in->nlangs + other->nlangs + 1) * sizeof *out->langs);
  if (out->langs == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (pass = 0; rc == GDEFCORE_OK && pass < 2; pass++) {
    const GDEFCORE_Doc * from = pass == 0 ? in : other;
    for (i = 0; rc == GDEFCORE_OK && i < from->nlangs; i++) {
      const GDEFCORE_Text * lang = &from->langs[i].lang;
      GDEFCORE_Doc one;
      if (pass == 1 && lang_of(in, lang) != NULL) {
        continue;
      }
      rc = gdefcore_ent_compose(cat->alloc, decls, ndecls, in, lang->p,
          lang->n, &one);
      if (rc == GDEFCORE_OK && one.nlangs > 0) {
        out->langs[out->nlangs++] = one.langs[0];
        memset(&one.langs[0], 0, sizeof one.langs[0]);
        one.nlangs = 0;
      }
      if (rc == GDEFCORE_OK) {
        doc_free(cat->alloc, &one);
      }
    }
  }
  if (rc != GDEFCORE_OK) {
    doc_free(cat->alloc, out);
  }
  return rc;
}

static void composed_op_free(GDEFCORE_Catalog * cat, GDEFCORE_Op * shown) {
  doc_free(cat->alloc, &shown->base);
  doc_free(cat->alloc, &shown->staged);
}

/* @p op with its base and staged docs composed, borrowed but for those. */
static GDEFCORE_Result composed_op(GDEFCORE_Catalog * cat,
    const GDEFCORE_Op * op, GDEFCORE_Op * out) {
  GDEFCORE_Decl * decls = NULL;
  size_t ndecls = 0;
  GDEFCORE_Result rc = GDEFCORE_OK;
  *out = *op;
  memset(&out->base, 0, sizeof out->base);
  memset(&out->staged, 0, sizeof out->staged);
  if (!builtin_name(op->type_name.p, op->type_name.n) && op->type_name.n > 0) {
    rc = load_type(cat, op->type_name.p, op->type_name.n, NULL, &decls,
        &ndecls, NULL, NULL, NULL);
  }
  if (rc == GDEFCORE_OK) {
    rc = composed_side(cat, decls, ndecls, &op->base, &op->staged,
        &out->base);
  }
  if (rc == GDEFCORE_OK) {
    rc = composed_side(cat, decls, ndecls, &op->staged, &op->base,
        &out->staged);
  }
  decls_free(cat->alloc, decls, ndecls);
  if (rc != GDEFCORE_OK) {
    composed_op_free(cat, out);
  }
  return rc;
}

GDEFCORE_Result gdefcore_changeset_diff(const GDEFCORE_Changeset * changeset,
    char ** out_text, size_t * out_len) {
  const GDEFCORE_Allocator * alloc;
  char ** lines = NULL;
  size_t nlines = 0;
  size_t i;
  Grow g;
  if (changeset == NULL || out_text == NULL || out_len == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  alloc = changeset->catalog->alloc;
  for (i = 0; i < changeset->nops; i++) {
    const GDEFCORE_Op * op = &changeset->ops[i];
    GDEFCORE_Op shown;
    GDEFCORE_Result cr;
    if (op->kind == GDEFCORE_OP_DEFINE) {
      continue;
    }
    /* What each language reads before and after: a shared value that
     * changes, changes in every one of them. */
    cr = composed_op(changeset->catalog, op, &shown);
    if (cr != GDEFCORE_OK) {
      free_cstrs(alloc, lines, nlines);
      return cr;
    }
    op = &shown;
    {
      size_t pass;
      for (pass = 0; pass < 2; pass++) {
        const GDEFCORE_Doc * doc = pass == 0 ? &op->base : &op->staged;
        size_t li;
        size_t fi;
        for (li = 0; li < doc->nlangs; li++) {
          for (fi = 0; fi < doc->langs[li].nfields; fi++) {
            const GDEFCORE_Vals * other;
            const GDEFCORE_Doc * other_doc = pass == 0 ? &op->staged : &op->base;
            int seen = 0;
            size_t s;
            char * left = NULL;
            char * right = NULL;
            size_t ln = 0;
            size_t rn = 0;
            char * line;
            int kn;
            if (pass == 1) {
              other = NULL;
              for (s = 0; s < op->base.nlangs; s++) {
                if (span_eq(op->base.langs[s].lang.p, op->base.langs[s].lang.n,
                        doc->langs[li].lang.p, doc->langs[li].lang.n)) {
                  size_t f;
                  for (f = 0; f < op->base.langs[s].nfields; f++) {
                    if (span_eq(op->base.langs[s].fields[f].name.p,
                            op->base.langs[s].fields[f].name.n,
                            doc->langs[li].fields[fi].name.p,
                            doc->langs[li].fields[fi].name.n)) {
                      seen = 1;
                    }
                  }
                }
              }
              if (seen) {
                continue;
              }
            }
            other = NULL;
            (void)other;
            (void)other_doc;
            if (join_vals(alloc, pass == 0
                                     ? &op->base.langs[li].fields[fi]
                                     : doc_field((GDEFCORE_Doc *)&op->base,
                                           doc->langs[li].lang.p,
                                           doc->langs[li].lang.n,
                                           doc->langs[li].fields[fi].name.p,
                                           doc->langs[li].fields[fi].name.n),
                    &left, &ln) != GDEFCORE_OK) {
              composed_op_free(changeset->catalog, &shown);
              free_cstrs(alloc, lines, nlines);
              return GDEFCORE_ERR_OOM;
            }
            if (join_vals(alloc, pass == 0
                                     ? doc_field((GDEFCORE_Doc *)&op->staged,
                                           op->base.langs[li].lang.p,
                                           op->base.langs[li].lang.n,
                                           op->base.langs[li].fields[fi].name.p,
                                           op->base.langs[li].fields[fi].name.n)
                                     : &doc->langs[li].fields[fi],
                    &right, &rn) != GDEFCORE_OK) {
              gcu_allocator_free(alloc, left);
              composed_op_free(changeset->catalog, &shown);
              free_cstrs(alloc, lines, nlines);
              return GDEFCORE_ERR_OOM;
            }
            if (span_eq(left, ln, right, rn)) {
              gcu_allocator_free(alloc, left);
              gcu_allocator_free(alloc, right);
              continue;
            }
            line = (char *)mem(alloc, ln + rn +
                                         (pass == 0 ? op->base.langs[li].lang.n
                                                    : doc->langs[li].lang.n) +
                                         (pass == 0
                                                 ? op->base.langs[li]
                                                       .fields[fi]
                                                       .name.n
                                                 : doc->langs[li]
                                                       .fields[fi]
                                                       .name.n) +
                                         8);
            if (line == NULL) {
              gcu_allocator_free(alloc, left);
              gcu_allocator_free(alloc, right);
              composed_op_free(changeset->catalog, &shown);
              free_cstrs(alloc, lines, nlines);
              return GDEFCORE_ERR_OOM;
            }
            if (pass == 0) {
              kn = snprintf(line, ln + rn + op->base.langs[li].lang.n +
                                       op->base.langs[li].fields[fi].name.n + 8,
                  "%.*s %.*s: %s -> %s", (int)op->base.langs[li].lang.n,
                  op->base.langs[li].lang.p,
                  (int)op->base.langs[li].fields[fi].name.n,
                  op->base.langs[li].fields[fi].name.p, left, right);
            } else {
              kn = snprintf(line, ln + rn + doc->langs[li].lang.n +
                                       doc->langs[li].fields[fi].name.n + 8,
                  "%.*s %.*s: %s -> %s", (int)doc->langs[li].lang.n,
                  doc->langs[li].lang.p,
                  (int)doc->langs[li].fields[fi].name.n,
                  doc->langs[li].fields[fi].name.p, left, right);
            }
            gcu_allocator_free(alloc, left);
            gcu_allocator_free(alloc, right);
            if (kn <= 0) {
              gcu_allocator_free(alloc, line);
              composed_op_free(changeset->catalog, &shown);
              free_cstrs(alloc, lines, nlines);
              return GDEFCORE_ERR_LIMIT;
            }
            {
              char ** next = (char **)gcu_allocator_realloc(
                  alloc, lines, (nlines + 1) * sizeof *next);
              if (next == NULL) {
                gcu_allocator_free(alloc, line);
                composed_op_free(changeset->catalog, &shown);
                free_cstrs(alloc, lines, nlines);
                return GDEFCORE_ERR_OOM;
              }
              lines = next;
              lines[nlines++] = line;
            }
          }
        }
      }
    }
    {
      GDEFCORE_Result gr = group_lines(alloc, op, &lines, &nlines);
      composed_op_free(changeset->catalog, &shown);
      if (gr != GDEFCORE_OK) {
        free_cstrs(alloc, lines, nlines);
        return gr;
      }
    }
  }
  if (nlines > 1) {
    qsort(lines, nlines, sizeof *lines, cmp_cstr);
  }
  memset(&g, 0, sizeof g);
  g.alloc = alloc;
  for (i = 0; i < nlines; i++) {
    if (i > 0) {
      grow_add(&g, "\n", 1);
    }
    grow_add(&g, lines[i], strlen(lines[i]));
    gcu_allocator_free(alloc, lines[i]);
  }
  gcu_allocator_free(alloc, lines);
  if (g.oom) {
    gcu_allocator_free(alloc, g.p);
    return GDEFCORE_ERR_OOM;
  }
  if (g.p == NULL) {
    g.p = dup_span(alloc, "", 0);
    if (g.p == NULL) {
      return GDEFCORE_ERR_OOM;
    }
  }
  *out_text = g.p;
  *out_len = g.n;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_changeset_rate(const GDEFCORE_Changeset * changeset,
    int * out_risk) {
  size_t i;
  int high = 0;
  if (changeset == NULL || out_risk == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  for (i = 0; i < changeset->nops; i++) {
    if (changeset->ops[i].kind == GDEFCORE_OP_DEFINE ||
        changeset->ops[i].kind == GDEFCORE_OP_ENABLE ||
        changeset->ops[i].kind == GDEFCORE_OP_DISABLE ||
        changeset->ops[i].type_kind == GDEFCORE_TYPE_CONFIG) {
      high = 1;
    }
  }
  *out_risk = high ? GDEFCORE_RISK_HIGH : GDEFCORE_RISK_LOW;
  return GDEFCORE_OK;
}

static GDEFCORE_Result append_confirm_lines(Grow * g,
    const GDEFCORE_Changeset * cs) {
  char ** lines;
  size_t i;
  size_t n = 0;
  char * prev = NULL;
  const GDEFCORE_Allocator * alloc = cs->catalog->alloc;
  if (cs->nlines == 0) {
    return GDEFCORE_OK;
  }
  lines = (char **)mem0(alloc, cs->nlines * sizeof *lines);
  if (lines == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; i < cs->nlines; i++) {
    lines[n] = dup_span(alloc, cs->lines[i].p, cs->lines[i].n);
    if (lines[n] == NULL) {
      free_cstrs(alloc, lines, n);
      return GDEFCORE_ERR_OOM;
    }
    n += 1;
  }
  if (n > 1) {
    qsort(lines, n, sizeof *lines, cmp_cstr);
  }
  for (i = 0; i < n; i++) {
    if (prev != NULL && strcmp(lines[i], prev) == 0) {
      gcu_allocator_free(alloc, lines[i]);
      continue;
    }
    if (g->n > 0) {
      grow_add(g, "\n", 1);
    }
    grow_add(g, lines[i], strlen(lines[i]));
    gcu_allocator_free(alloc, prev);
    prev = lines[i];
  }
  gcu_allocator_free(alloc, prev);
  gcu_allocator_free(alloc, lines);
  if (g->oom) {
    return GDEFCORE_ERR_OOM;
  }
  return GDEFCORE_OK;
}

static void confirm_line(void * ctx, const char * line, size_t len) {
  Grow * g = (Grow *)ctx;
  if (g->n > 0) {
    grow_add(g, "\n", 1);
  }
  grow_add(g, line, len);
}

static GDEFCORE_Result confirm_text(const GDEFCORE_Changeset * cs, char ** out,
    size_t * out_len) {
  char ** names = NULL;
  size_t n = 0;
  size_t i;
  Grow g;
  const GDEFCORE_Allocator * alloc = cs->catalog->alloc;
  for (i = 0; i < cs->nops; i++) {
    const char * name = NULL;
    size_t name_len = 0;
    if (cs->ops[i].kind == GDEFCORE_OP_DEFINE ||
        cs->ops[i].kind == GDEFCORE_OP_ENABLE ||
        cs->ops[i].kind == GDEFCORE_OP_DISABLE) {
      name = cs->ops[i].machine.p;
      name_len = cs->ops[i].machine.n;
    } else if (cs->ops[i].type_kind == GDEFCORE_TYPE_CONFIG &&
               cs->ops[i].type_name.p != NULL) {
      name = cs->ops[i].type_name.p;
      name_len = cs->ops[i].type_name.n;
    }
    if (name != NULL) {
      char * copy = dup_span(alloc, name, name_len);
      char ** next;
      if (copy == NULL) {
        free_cstrs(alloc, names, n);
        return GDEFCORE_ERR_OOM;
      }
      next = (char **)gcu_allocator_realloc(alloc, names, (n + 1) * sizeof *next);
      if (next == NULL) {
        gcu_allocator_free(alloc, copy);
        free_cstrs(alloc, names, n);
        return GDEFCORE_ERR_OOM;
      }
      names = next;
      names[n++] = copy;
    }
  }
  if (n > 1) {
    qsort(names, n, sizeof *names, cmp_cstr);
  }
  memset(&g, 0, sizeof g);
  g.alloc = alloc;
  {
    char * kept = NULL;
    for (i = 0; i < n; i++) {
      if (kept != NULL && strcmp(names[i], kept) == 0) {
        gcu_allocator_free(alloc, names[i]);
        continue;
      }
      if (g.n > 0) {
        grow_add(&g, "\n", 1);
      }
      grow_add(&g, names[i], strlen(names[i]));
      gcu_allocator_free(alloc, kept);
      kept = names[i];
    }
    gcu_allocator_free(alloc, kept);
  }
  gcu_allocator_free(alloc, names);
  if (g.oom) {
    gcu_allocator_free(alloc, g.p);
    return GDEFCORE_ERR_OOM;
  }
  {
    /* Each stored view the changeset leaves with access checks off, derived
     * from the values it will have, however they were staged. */
    GDEFCORE_Result rc = append_confirm_lines(&g, cs);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_viewdef_confirm(cs, confirm_line, &g);
    }
    if (rc == GDEFCORE_OK && g.oom) {
      rc = GDEFCORE_ERR_OOM;
    }
    if (rc != GDEFCORE_OK) {
      gcu_allocator_free(alloc, g.p);
      return rc;
    }
  }
  if (g.p == NULL) {
    g.p = dup_span(alloc, "", 0);
    if (g.p == NULL) {
      return GDEFCORE_ERR_OOM;
    }
  }
  *out = g.p;
  *out_len = g.n;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_changeset_confirmation(
    const GDEFCORE_Changeset * changeset, char ** out_text, size_t * out_len) {
  if (changeset == NULL || out_text == NULL || out_len == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_text = NULL;
  *out_len = 0;
  if (changeset->applied) {
    return GDEFCORE_ERR_INVALID;
  }
  return confirm_text(changeset, out_text, out_len);
}

static GDEFCORE_Result name_list(GDEFCORE_Changeset * cs) {
  Grow g;
  char ** names = NULL;
  size_t n = 0;
  size_t i;
  const GDEFCORE_Allocator * alloc = cs->catalog->alloc;
  text_clear(alloc, &cs->conflict);
  for (i = 0; i < cs->nops; i++) {
    const char * name = cs->ops[i].id.p != NULL ? cs->ops[i].id.p
                                                : cs->ops[i].machine.p;
    size_t name_len =
        cs->ops[i].id.p != NULL ? cs->ops[i].id.n : cs->ops[i].machine.n;
    char * copy;
    char ** next;
    if (name == NULL) {
      continue;
    }
    copy = dup_span(alloc, name, name_len);
    if (copy == NULL) {
      free_cstrs(alloc, names, n);
      return GDEFCORE_ERR_OOM;
    }
    next = (char **)gcu_allocator_realloc(alloc, names, (n + 1) * sizeof *next);
    if (next == NULL) {
      gcu_allocator_free(alloc, copy);
      free_cstrs(alloc, names, n);
      return GDEFCORE_ERR_OOM;
    }
    names = next;
    names[n++] = copy;
  }
  if (n > 1) {
    qsort(names, n, sizeof *names, cmp_cstr);
  }
  memset(&g, 0, sizeof g);
  g.alloc = alloc;
  {
    char * kept = NULL;
    for (i = 0; i < n; i++) {
      if (kept != NULL && strcmp(names[i], kept) == 0) {
        gcu_allocator_free(alloc, names[i]);
        continue;
      }
      if (g.n > 0) {
        grow_add(&g, "\n", 1);
      }
      grow_add(&g, names[i], strlen(names[i]));
      gcu_allocator_free(alloc, kept);
      kept = names[i];
    }
    gcu_allocator_free(alloc, kept);
  }
  gcu_allocator_free(alloc, names);
  if (g.oom) {
    gcu_allocator_free(alloc, g.p);
    return GDEFCORE_ERR_OOM;
  }
  cs->conflict.p = g.p == NULL ? dup_span(alloc, "", 0) : g.p;
  cs->conflict.n = g.p == NULL ? 0 : g.n;
  if (cs->conflict.p == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  return GDEFCORE_ERR_INVALID;
}

GDEFSTOR_Store * gdefcore_catalog_store(const GDEFCORE_Catalog * catalog) {
  return catalog == NULL ? NULL : catalog->store;
}

const uint8_t * gdefcore_catalog_tenant(const GDEFCORE_Catalog * catalog,
    size_t * out_len) {
  if (catalog == NULL) {
    if (out_len != NULL) {
      *out_len = 0;
    }
    return NULL;
  }
  if (out_len != NULL) {
    *out_len = catalog->tenant_len;
  }
  return catalog->tenant;
}

void gdefcore_catalog_bind_host(GDEFCORE_Catalog * catalog,
    GDEFCORE_Host * host) {
  if (catalog == NULL) {
    return;
  }
  catalog->host = host;
}

void gdefcore_changeset_set_request(GDEFCORE_Changeset * changeset,
    GDEFCORE_Request * request) {
  if (changeset == NULL) {
    return;
  }
  changeset->request = request;
}

GDEFCORE_Result gdefcore_changeset_stage_module(GDEFCORE_Changeset * changeset,
    const char * name, size_t name_len, int enable) {
  GDEFCORE_Op * op;
  GDEFCORE_Result rc;
  if (changeset == NULL || changeset->applied ||
      !module_name_ok(name, name_len)) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = add_op(changeset, &op);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  op->kind = enable ? GDEFCORE_OP_ENABLE : GDEFCORE_OP_DISABLE;
  op->type_kind = GDEFCORE_TYPE_CONFIG;
  op->have_row = 0;
  if (text_set(changeset->catalog->alloc, &op->machine, name, name_len) !=
      GDEFCORE_OK) {
    op_free(changeset->catalog->alloc, op);
    changeset->nops -= 1;
    return GDEFCORE_ERR_OOM;
  }
  return GDEFCORE_OK;
}

size_t gdefcore_changeset_module_count(const GDEFCORE_Changeset * changeset) {
  size_t i;
  size_t n = 0;
  if (changeset == NULL) {
    return 0;
  }
  for (i = 0; i < changeset->nops; i++) {
    if (changeset->ops[i].kind == GDEFCORE_OP_ENABLE ||
        changeset->ops[i].kind == GDEFCORE_OP_DISABLE) {
      n += 1;
    }
  }
  return n;
}

GDEFCORE_Result gdefcore_changeset_module_at(const GDEFCORE_Changeset * changeset,
    size_t index, const char ** out_name, size_t * out_len, int * out_enable) {
  size_t i;
  size_t seen = 0;
  if (changeset == NULL || out_name == NULL || out_len == NULL ||
      out_enable == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  for (i = 0; i < changeset->nops; i++) {
    if (changeset->ops[i].kind != GDEFCORE_OP_ENABLE &&
        changeset->ops[i].kind != GDEFCORE_OP_DISABLE) {
      continue;
    }
    if (seen == index) {
      *out_name = changeset->ops[i].machine.p;
      *out_len = changeset->ops[i].machine.n;
      *out_enable = changeset->ops[i].kind == GDEFCORE_OP_ENABLE;
      return GDEFCORE_OK;
    }
    seen += 1;
  }
  return GDEFCORE_ERR_INVALID;
}

static int module_op_kind(int kind) {
  return kind == GDEFCORE_OP_ENABLE || kind == GDEFCORE_OP_DISABLE;
}

/* An operation that appends a revision. */
static int revision_op(int kind) {
  return kind == GDEFCORE_OP_SAVE || kind == GDEFCORE_OP_DRAFT ||
         kind == GDEFCORE_OP_REVERT;
}

/* An operation the write-path hooks are told about. Unpublish writes no
 * revision and no values, and has no hook of its own. */
static int hooked_op(int kind) {
  return revision_op(kind) || kind == GDEFCORE_OP_CLEAR ||
         kind == GDEFCORE_OP_PUBLISH;
}

static GDEFCORE_Result fire_named(GDEFCORE_Changeset * changeset,
    const GDEFCORE_Op * op, const char * hook) {
  GDEFCORE_Write_Hook args;
  if (changeset->catalog->host == NULL) {
    return GDEFCORE_OK;
  }
  memset(&args, 0, sizeof args);
  args.size = sizeof args;
  args.entity_id = op->id.p;
  args.entity_id_len = op->id.n;
  args.type_name = op->type_name.p;
  args.type_name_len = op->type_name.n;
  args.base_seq = op->base_seq;
  return gdefcore_module_fire_write(changeset->catalog->host,
      changeset->request, changeset->catalog, hook, strlen(hook), &args);
}

/* Whether @p op is an unpublish that is to write a revision. */
static int unpublish_writes(const GDEFCORE_Op * op) {
  return op->kind == GDEFCORE_OP_UNPUBLISH &&
         (op->unpublish == GDEFCORE_UNPUBLISH_CURRENT ||
             op->unpublish == GDEFCORE_UNPUBLISH_HISTORY);
}

/* The write-path hooks before @p op is written. An unpublish that writes a
 * revision fires them as a save does, but is never refused by one: a draft the
 * hooks will not have as the current values goes into the history only. */
static GDEFCORE_Result fire_before(GDEFCORE_Changeset * changeset,
    GDEFCORE_Op * op) {
  GDEFCORE_Result rc;
  if (!hooked_op(op->kind) && !unpublish_writes(op)) {
    return GDEFCORE_OK;
  }
  rc = fire_named(changeset, op, GDEFCORE_HOOK_PRESAVE);
  if (rc == GDEFCORE_OK) {
    rc = fire_named(changeset, op, GDEFCORE_HOOK_VALIDATE);
  }
  if (rc == GDEFCORE_ERR_INVALID && unpublish_writes(op)) {
    text_clear(changeset->catalog->alloc, &changeset->refusal);
    rc = GDEFCORE_OK;
    if (op->unpublish == GDEFCORE_UNPUBLISH_CURRENT) {
      rc = stage_current(changeset->catalog, op);
      op->unpublish = GDEFCORE_UNPUBLISH_HISTORY;
    }
  }
  return rc;
}

/* The write-path hooks once @p op is written. */
static GDEFCORE_Result fire_after(GDEFCORE_Changeset * changeset,
    const GDEFCORE_Op * op) {
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (revision_op(op->kind) ||
      (op->kind == GDEFCORE_OP_UNPUBLISH && op->written > 0)) {
    rc = fire_named(changeset, op, GDEFCORE_HOOK_SAVE);
    if (rc == GDEFCORE_OK) {
      rc = fire_named(changeset, op, GDEFCORE_HOOK_REVISION);
    }
  }
  if (rc == GDEFCORE_OK && op->kind == GDEFCORE_OP_CLEAR) {
    rc = fire_named(changeset, op, GDEFCORE_HOOK_DELETE);
  }
  return rc;
}

/* Room for the records an apply may drop a draft of, taken before the write so
 * that reporting them cannot fail after it. */
static GDEFCORE_Result dropped_room(GDEFCORE_Changeset * cs) {
  size_t n = 0;
  size_t i;
  text_clear(cs->catalog->alloc, &cs->dropped);
  for (i = 0; i < cs->nops; i++) {
    n += cs->ops[i].kind == GDEFCORE_OP_UNPUBLISH &&
         cs->ops[i].unpublish != GDEFCORE_UNPUBLISH_PLAIN;
    cs->ops[i].draft_dropped = 0;
  }
  if (n == 0) {
    return GDEFCORE_OK;
  }
  cs->dropped.p =
      (char *)mem0(cs->catalog->alloc, n * (GDEFCORE_PUBLIC_ID_LEN + 1) + 1);
  return cs->dropped.p == NULL ? GDEFCORE_ERR_OOM : GDEFCORE_OK;
}

/* Name the records whose drafts a committed apply dropped. */
static void dropped_name(GDEFCORE_Changeset * cs) {
  size_t i;
  for (i = 0; cs->dropped.p != NULL && i < cs->nops; i++) {
    if (cs->ops[i].draft_dropped) {
      memcpy(cs->dropped.p + cs->dropped.n, cs->ops[i].id.p,
          GDEFCORE_PUBLIC_ID_LEN);
      cs->dropped.n += GDEFCORE_PUBLIC_ID_LEN;
      cs->dropped.p[cs->dropped.n++] = '\n';
    }
  }
  if (cs->dropped.n == 0) {
    text_clear(cs->catalog->alloc, &cs->dropped);
  }
}

/* Who, when and why for the revisions a changeset writes. */
static GDEFSTOR_RevisionMeta revision_meta(const GDEFCORE_Changeset * cs,
    int64_t when) {
  GDEFSTOR_RevisionMeta m;
  memset(&m, 0, sizeof m);
  m.size = sizeof m;
  m.who = cs->actor.p == NULL ? "" : cs->actor.p;
  m.who_len = cs->actor.n;
  m.when_ms = when;
  m.why = cs->why.p == NULL ? "" : cs->why.p;
  m.why_len = cs->why.n;
  return m;
}

static GDEFCORE_Result set_state(GDEFSTOR_Write * write, const GDEFCORE_Op * op,
    const GDEFCORE_Changeset * cs, int published, int deleted, int64_t when,
    int * changed) {
  int appended = 0;
  GDEFCORE_Result rc = map_stor(gdefstor_entity_set_state(write, op->id.p,
      op->id.n, published, deleted, cs->actor.p == NULL ? "" : cs->actor.p,
      cs->actor.n, when, &appended));
  if (rc == GDEFCORE_OK && appended) {
    *changed = 1;
  }
  return rc;
}

/* The author of the entity's draft, as recorded when it was written: the
 * changeset's actor then, or the system (empty). @p out holds at most a
 * public id. */
static GDEFCORE_Result draft_author(GDEFCORE_Catalog * cat, const GDEFCORE_Op * op,
    char * out, size_t cap, size_t * out_len) {
  int found = 0;
  uint8_t * bytes = NULL;
  size_t len = 0;
  GDEFCORE_Result rc = map_stor(gdefstor_record_get(cat->store,
      (const char *)cat->tenant, cat->tenant_len, GDEFCORE_ENT_DRAFT_NS,
      sizeof GDEFCORE_ENT_DRAFT_NS - 1, op->id.p, op->id.n, &found, &bytes,
      &len, NULL, NULL));
  *out_len = 0;
  if (rc == GDEFCORE_OK && found) {
    if (len >= cap) {
      rc = GDEFCORE_ERR_CORRUPT;
    } else {
      if (len > 0) {
        memcpy(out, bytes, len);
      }
      *out_len = len;
    }
  }
  gdefstor_bytes_free(NULL, bytes);
  return rc;
}

static GDEFCORE_Result put_draft_author(GDEFSTOR_Write * write,
    const GDEFCORE_Changeset * cs, const GDEFCORE_Op * op) {
  return map_stor(gdefstor_record_put(write, GDEFCORE_ENT_DRAFT_NS,
      sizeof GDEFCORE_ENT_DRAFT_NS - 1, op->id.p, op->id.n,
      GDEFCORE_SCHEMA_CORE_STAMP, sizeof GDEFCORE_SCHEMA_CORE_STAMP - 1,
      (const uint8_t *)(cs->actor.p == NULL ? "" : cs->actor.p), cs->actor.n));
}

static GDEFCORE_Result drop_draft_author(GDEFSTOR_Write * write,
    const GDEFCORE_Op * op) {
  return map_stor(gdefstor_record_delete(write, GDEFCORE_ENT_DRAFT_NS,
      sizeof GDEFCORE_ENT_DRAFT_NS - 1, op->id.p, op->id.n, NULL));
}

/* Where the trees of an op find their subjects and MACs (GDEFCORE_Seals):
 * the notes, the keys, and the entity's own subject, kept with it (story
 * S7), for a personal field that names no subject reference. */
static GDEFCORE_Result seals_for(const GDEFCORE_Changeset * cs,
    const GDEFCORE_Op * op, int index, GDEFCORE_Seals * out) {
  int found = 0;
  GDEFCORE_Result rc;
  memset(out, 0, sizeof *out);
  out->notes = cs->notes;
  out->nnotes = cs->nnotes;
  out->subjects = cs->subjects != NULL ? cs->subjects : cs->catalog->subjects;
  out->index = index;
  rc = gdefcore_ent_own_subject(cs->catalog, op->id.p, out->own, &found);
  if (rc == GDEFCORE_OK && !found) {
    out->own[0] = '\0';
  }
  return rc;
}

/* Say in words why the trees were refused, when it was a personal value. */
static GDEFCORE_Result seals_refuse(GDEFCORE_Changeset * cs,
    const GDEFCORE_Seals * seals, GDEFCORE_Result rc) {
  static const char kErased[] =
      "a personal value names an erased subject: their key is gone, and no "
      "new value of theirs is written (the draft or the change is kept; "
      "replace or remove that value and apply again)";
  static const char kUnknown[] =
      "a personal value has no subject this changeset can name, or there are "
      "no subjects to index it with";
  if (rc != GDEFCORE_OK && seals->erased) {
    (void)gdefcore_changeset_set_refusal(cs, kErased, sizeof kErased - 1);
  } else if (rc != GDEFCORE_OK && seals->unknown) {
    (void)gdefcore_changeset_set_refusal(cs, kUnknown, sizeof kUnknown - 1);
  }
  return rc;
}

/* The values of field @p name in language @p lang of @p doc, or NULL. */
static const GDEFCORE_Vals * doc_vals(const GDEFCORE_Doc * doc,
    const GDEFCORE_Text * lang, const GDEFCORE_Text * name) {
  size_t i;
  size_t j;
  for (i = 0; i < doc->nlangs; i++) {
    if (!span_eq(doc->langs[i].lang.p, doc->langs[i].lang.n, lang->p, lang->n)) {
      continue;
    }
    for (j = 0; j < doc->langs[i].nfields; j++) {
      if (span_eq(doc->langs[i].fields[j].name.p, doc->langs[i].fields[j].name.n,
              name->p, name->n)) {
        return &doc->langs[i].fields[j];
      }
    }
  }
  return NULL;
}

static int vals_equal(const GDEFCORE_Vals * a, const GDEFCORE_Vals * b) {
  size_t k;
  size_t an = a == NULL ? 0 : a->nvals;
  size_t bn = b == NULL ? 0 : b->nvals;
  if (an != bn) {
    return 0;
  }
  for (k = 0; k < an; k++) {
    if (!span_eq(a->vals[k].p, a->vals[k].n, b->vals[k].p, b->vals[k].n)) {
      return 0;
    }
  }
  return 1;
}

/*
 * A draft is validated against its type as it is when it is applied (AD-14),
 * not as it was when the draft was written: every value it changes must be
 * of a field the type has now, of that field's type, and, with @p required
 * (the draft is to be published), the fields the type requires now must be
 * there. A field the type no longer has may only hold what the entity holds
 * there now (the port keeps a retired field's data).
 */
static GDEFCORE_Result draft_fits(GDEFCORE_Changeset * cs,
    const GDEFCORE_Op * op, int required) {
  static const char kFits[] =
      "the draft does not fit its type as the type is now";
  GDEFCORE_Catalog * cat = cs->catalog;
  GDEFCORE_Decl * decls = NULL;
  size_t ndecls = 0;
  size_t i;
  size_t j;
  size_t k;
  int ok = 1;
  GDEFCORE_Result rc;
  if (builtin_name(op->type_name.p, op->type_name.n)) {
    return GDEFCORE_OK;
  }
  rc = load_type(cat, op->type_name.p, op->type_name.n, NULL, &decls, &ndecls,
      NULL, NULL, NULL);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  for (i = 0; ok && i < op->staged.nlangs; i++) {
    const GDEFCORE_Lang * l = &op->staged.langs[i];
    for (j = 0; ok && j < l->nfields; j++) {
      const GDEFCORE_Vals * f = &l->fields[j];
      const GDEFCORE_Decl * decl = decl_named(decls, ndecls, f->name.p, f->name.n);
      if (decl == NULL) {
        ok = vals_equal(f, doc_vals(&op->base, &l->lang, &f->name));
        continue;
      }
      if (!decl->many && f->nvals > 1) {
        ok = 0;
      }
      for (k = 0; ok && k < f->nvals; k++) {
        GDEFCORE_Text canon;
        memset(&canon, 0, sizeof canon);
        if (decl->personal) {
          ok = sealed_ok(f->vals[k].p, f->vals[k].n);
          continue;
        }
        rc = gdefcore_ent_value_check(cat->alloc, decl, f->vals[k].p,
            f->vals[k].n, &canon);
        text_clear(cat->alloc, &canon);
        if (rc == GDEFCORE_ERR_OOM) {
          decls_free(cat->alloc, decls, ndecls);
          return rc;
        }
        ok = rc == GDEFCORE_OK;
      }
    }
  }
  for (i = 0; ok && i < op->staged.nlangs; i++) {
    /* The group items of a language, checked as a tree save checks them
     * (story S6d); a language whose groups are what the entity has now is
     * kept as it is, retired fields and all. */
    const GDEFCORE_Lang * l = &op->staged.langs[i];
    GDEFCORE_Lang tmp;
    GDEFCORE_Result gr;
    if (l->groups == NULL) {
      continue;
    }
    memset(&tmp, 0, sizeof tmp);
    gr = tree_to_lang(cat, 1, NULL, 0, decls, ndecls, l->groups, 0, &tmp,
        NULL);
    lang_clear(cat->alloc, &tmp);
    if (gr == GDEFCORE_ERR_OOM) {
      decls_free(cat->alloc, decls, ndecls);
      return gr;
    }
    if (gr != GDEFCORE_OK) {
      size_t b;
      ok = 0;
      for (b = 0; b < op->base.nlangs; b++) {
        if (span_eq(op->base.langs[b].lang.p, op->base.langs[b].lang.n,
                l->lang.p, l->lang.n)) {
          ok = gdefcore_ent_tree_equal(l->groups, op->base.langs[b].groups);
        }
      }
    }
  }
  if (ok && required) {
    const GDEFCORE_Text * missing = NULL;
    if (!doc_has_required(&op->staged, decls, ndecls, &missing)) {
      rc = refuse_required(cs, missing);
      decls_free(cat->alloc, decls, ndecls);
      return rc;
    }
  }
  decls_free(cat->alloc, decls, ndecls);
  if (!ok) {
    (void)gdefcore_changeset_set_refusal(cs, kFits, sizeof kFits - 1);
    return GDEFCORE_ERR_INVALID;
  }
  return GDEFCORE_OK;
}

/* Publishing with no draft publishes the current values: they must have the
 * fields the type requires now. */
static GDEFCORE_Result current_complete(GDEFCORE_Changeset * cs,
    const GDEFCORE_Op * op, const GDEFCORE_EntLook * look) {
  GDEFCORE_Catalog * cat = cs->catalog;
  GDEFCORE_Decl * decls = NULL;
  size_t ndecls = 0;
  GDEFCORE_Doc now;
  const GDEFCORE_Text * missing = NULL;
  GDEFCORE_Result rc;
  if (builtin_name(op->type_name.p, op->type_name.n)) {
    return GDEFCORE_OK;
  }
  memset(&now, 0, sizeof now);
  rc = load_type(cat, op->type_name.p, op->type_name.n, NULL, &decls, &ndecls,
      NULL, NULL, NULL);
  if (rc == GDEFCORE_OK) {
    /* By revision, so that a cleared record's values are read too: publishing
     * one brings them back. */
    rc = gdefcore_ent_read_doc(cat, op->id.p, look->revision, 0, &now);
  }
  if (rc == GDEFCORE_OK && look->source_len != 0) {
    rc = text_set(cat->alloc, &now.source, look->source, look->source_len);
  }
  if (rc == GDEFCORE_OK &&
      !doc_has_required(&now, decls, ndecls, &missing)) {
    rc = refuse_required(cs, missing);
  }
  doc_free(cat->alloc, &now);
  decls_free(cat->alloc, decls, ndecls);
  return rc;
}

/* The stamp of revision @p op->target_seq's trees. */
static GDEFCORE_Result revert_stamp(GDEFCORE_Catalog * cat,
    const GDEFCORE_Op * op, char out[GDEFSTOR_SCHEMA_MAX_BYTES + 1],
    size_t * out_len) {
  GDEFSTOR_History * h = NULL;
  GDEFCORE_Result rc = map_stor(gdefstor_entity_history(cat->store,
      (const char *)cat->tenant, cat->tenant_len, op->id.p, op->id.n, NULL, 0,
      &h));
  *out_len = 0;
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_tree_stamp(h, op->target_seq, out, out_len);
  }
  if (rc == GDEFCORE_OK && *out_len == 0) {
    rc = GDEFCORE_ERR_CORRUPT; /* a revision with no stamp */
  }
  gdefstor_history_free(h);
  return rc;
}

/* @p doc as revision @p base + 1 of the op's record, with the blind rows of a
 * save. @p refused is set when it cannot be written as it is (it does not fit
 * the type, or names an erased subject), which leaves the write usable. */
static GDEFCORE_Result save_draft_doc(GDEFCORE_Changeset * cs,
    GDEFSTOR_Write * write, const GDEFCORE_Op * op, const GDEFCORE_Doc * doc,
    uint64_t base, const GDEFSTOR_RevisionMeta * meta, uint64_t * out_rev,
    int * conflict, int * refused) {
  GDEFCORE_Seals seals;
  GDEFCORE_Result rc = seals_for(cs, op, 1, &seals);
  *out_rev = 0;
  *refused = 0;
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = gdefcore_ent_save_doc(cs->catalog, write, op->id.p, op->type_name.p,
      op->type_name.n, base, meta, doc, &seals, out_rev, conflict);
  /* With no subjects to index a personal value it is the catalog that is
   * wrong, not the draft, which is kept. */
  if (rc == GDEFCORE_ERR_INVALID && (seals.erased || !seals.unknown)) {
    *refused = seals.erased ? 1 : 2;
    return GDEFCORE_OK;
  }
  return seals_refuse(cs, &seals, rc);
}

/* The port's revert of the op's record from revision @p base to @p to.
 * @p out_rev is 0 when nothing differed. */
static GDEFCORE_Result revert_to(GDEFCORE_Catalog * cat, GDEFSTOR_Write * write,
    const GDEFCORE_Op * op, uint64_t base, uint64_t to,
    const GDEFSTOR_RevisionMeta * meta, uint64_t * out_rev, int * conflict) {
  GDEFCORE_Op target = *op;
  GDEFSTOR_RevisionMeta m = *meta;
  char stamp[GDEFSTOR_SCHEMA_MAX_BYTES + 1];
  size_t stamp_len = 0;
  GDEFSTOR_Result src;
  GDEFCORE_Result rc;
  *out_rev = 0;
  target.target_seq = to;
  rc = revert_stamp(cat, &target, stamp, &stamp_len);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  m.schema = stamp;
  m.schema_len = stamp_len;
  src = gdefstor_entity_revert(write, op->id.p, op->id.n, base, to, &m,
      out_rev);
  if (src == GDEFSTOR_ERR_CONFLICT) {
    *conflict = 1;
    return GDEFCORE_OK;
  }
  return map_stor(src);
}

/*
 * What becomes of the draft of a record being unpublished, since only
 * published content has drafts (op->unpublish, decided at staging).
 *
 * CURRENT: saved, by its author, as the next revision and the current values.
 * HISTORY: saved by its author and the current values put back on top, so the
 * history holds it and nothing shown changes. A stale draft may name items the
 * head no longer has: the record is then taken back to the revision the draft
 * was made from, where it applies as it was written, and put back the same way.
 * DROP, or a save refused: the draft is deleted and reported.
 */
static GDEFCORE_Result unpublish_draft(GDEFCORE_Changeset * cs,
    GDEFSTOR_Write * write, GDEFCORE_Op * op, const GDEFCORE_EntLook * look,
    const GDEFSTOR_RevisionMeta * meta, uint64_t * out_rev, int * conflict) {
  GDEFCORE_Catalog * cat = cs->catalog;
  GDEFSTOR_RevisionMeta authored = *meta;
  char who[GDEFCORE_PUBLIC_ID_LEN + 2];
  size_t who_len = 0;
  uint64_t head = look->revision;
  uint64_t rev = 0;
  int refused = 0;
  GDEFCORE_Result rc = draft_author(cat, op, who, sizeof who, &who_len);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  authored.who = who;
  authored.who_len = who_len;
  if (op->unpublish == GDEFCORE_UNPUBLISH_CURRENT) {
    rc = save_draft_doc(cs, write, op, &op->staged, head, &authored, &rev,
        conflict, &refused);
    if (rev > 0) {
      head = rev;
    }
  } else if (op->unpublish == GDEFCORE_UNPUBLISH_HISTORY) {
    rc = save_draft_doc(cs, write, op, &op->draft, head, &authored, &rev,
        conflict, &refused);
    if (rc == GDEFCORE_OK && !*conflict && refused == 2 &&
        look->draft_base > 0 &&
        look->draft_base < look->revision) {
      rc = revert_to(cat, write, op, head, look->draft_base, meta, &rev,
          conflict);
      if (rev > 0) {
        head = rev;
      }
      if (rc == GDEFCORE_OK && !*conflict) {
        rc = save_draft_doc(cs, write, op, &op->draft, head, &authored, &rev,
            conflict, &refused);
      }
    }
    if (rc == GDEFCORE_OK && !*conflict && rev > 0) {
      head = rev;
    }
    if (rc == GDEFCORE_OK && !*conflict && head != look->revision) {
      rc = revert_to(cat, write, op, head, look->revision, meta, &rev,
          conflict);
      if (rev > 0) {
        head = rev;
      }
    }
  } else {
    refused = 1;
  }
  if (rc != GDEFCORE_OK || *conflict) {
    return rc;
  }
  if (head != look->revision) {
    *out_rev = head;
  }
  op->draft_dropped = refused != 0;
  rc = map_stor(gdefstor_draft_delete(write, op->id.p, op->id.n));
  if (rc == GDEFCORE_OK) {
    rc = drop_draft_author(write, op);
  }
  return rc;
}

/*
 * One op, in the changeset's write. The op was staged against the entity's
 * revision, version and (for a draft) the revision its draft was made from;
 * when any of them has moved, @p conflict is set and nothing is written.
 */
static GDEFCORE_Result apply_op(GDEFCORE_Changeset * cs, GDEFSTOR_Write * write,
    GDEFCORE_Op * op, int64_t when, int * conflict) {
  GDEFCORE_Catalog * cat = cs->catalog;
  GDEFCORE_EntLook look;
  GDEFSTOR_RevisionMeta meta = revision_meta(cs, when);
  char stamp[GDEFSTOR_SCHEMA_MAX_BYTES + 1];
  size_t stamp_len = 0;
  uint64_t version = 0;
  uint64_t rev = 0;
  int changed = 0;
  int moved = 0;
  GDEFCORE_Result rc;
  *conflict = 0;
  op->written = 0;
  if (op->kind == GDEFCORE_OP_DEFINE) {
    char * existing_id = NULL;
    size_t existing_id_len = 0;
    uint64_t existing_version = 0;
    int is_new = 1;
    rc = load_type(cat, op->machine.p, op->machine.n, NULL, NULL, NULL,
        &existing_id, &existing_id_len, &existing_version);
    if (rc == GDEFCORE_OK) {
      int stored = 0;
      is_new = 0;
      if (op->have_row && existing_version != op->base_seq) {
        gcu_allocator_free(cat->alloc, existing_id);
        *conflict = 1;
        return GDEFCORE_OK;
      }
      rc = type_subjects_of(cat, op->machine.p, op->machine.n, &stored);
      if (rc == GDEFCORE_OK && stored != op->type_subjects) {
        rc = GDEFCORE_ERR_INVALID; /* a type defined since, the other way */
      }
      if (rc != GDEFCORE_OK) {
        gcu_allocator_free(cat->alloc, existing_id);
        return rc;
      }
    } else if (rc != GDEFCORE_ERR_INVALID) {
      return rc;
    } else if (op->have_row) {
      *conflict = 1;
      return GDEFCORE_OK;
    }
    rc = write_type(cat, write, op->machine.p, op->machine.n, op->type_kind,
        op->type_subjects, op->decls, op->ndecls, is_new ? NULL : existing_id,
        existing_version);
    gcu_allocator_free(cat->alloc, existing_id);
    return rc;
  }
  rc = gdefcore_ent_lookup(cat, op->id.p, &look);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_version(cat, op->id.p, &version);
  }
  if (rc == GDEFCORE_OK) {
    /* Whose data the entity is, and the version its writes are stamped
     * with: refused while the tenant waits for a migration (AD-15). */
    rc = gdefcore_ent_type_stamp(cat, write,
        look.exists || look.reserved ? look.type : op->type_name.p,
        look.exists || look.reserved ? look.type_len : op->type_name.n, stamp,
        &stamp_len);
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  meta.schema = stamp;
  meta.schema_len = stamp_len;
  /* Every write that touches the entity moves its version, including the
   * ones that move no revision (a draft, a publish, an unpublish, a clear). */
  if (look.revision != op->base_seq || (op->have_ver && version != op->base_ver) ||
      (op->reserved && look.exists)) {
    *conflict = 1;
    return GDEFCORE_OK;
  }
  switch (op->kind) {
  case GDEFCORE_OP_DRAFT:
    /* A draft holds unfinished edits to published content. A save without
     * publishing of a record that is not published is its next revision, and
     * is written below as a save is, only not published. */
    if (look.exists && look.published && !look.deleted) {
      GDEFCORE_Seals seals;
      rc = seals_for(cs, op, 0, &seals);
      if (rc != GDEFCORE_OK) {
        return rc;
      }
      /* A draft is not a revision (AD-14): the values go in the draft, which
       * records the revision it is made from, and nothing else is written. */
      if (look.has_draft && look.draft_base != op->draft_base) {
        *conflict = 1;
        return GDEFCORE_OK;
      }
      rc = seals_refuse(cs, &seals, gdefcore_ent_put_draft(cat, write, op->id.p,
          op->type_name.p, op->type_name.n, op->draft_base,
          &op->staged, &seals, stamp, stamp_len));
      if (rc == GDEFCORE_OK) {
        rc = put_draft_author(write, cs, op);
      }
      changed = 1;
      break;
    }
    /* fall through */
  case GDEFCORE_OP_SAVE: {
    GDEFCORE_Seals seals;
    rc = seals_for(cs, op, 1, &seals);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    if (!look.exists) {
      /* The first save of an entity its draft reserves: the reservation
       * gives way to the entity, made with the actor as its creator, and
       * the values are its first revision, written as any save is, so that
       * their personal values get their blind rows (story S6c). */
      rc = map_stor(gdefstor_draft_delete(write, op->id.p, op->id.n));
      if (rc == GDEFCORE_OK) {
        rc = map_stor(gdefstor_entity_create(write, op->type_name.p,
            op->type_name.n, op->id.p, op->id.n, meta.who, meta.who_len, when,
            NULL));
      }
      if (rc == GDEFCORE_OK) {
        rc = seals_refuse(cs, &seals, gdefcore_ent_save_doc(cat, write,
            op->id.p, op->type_name.p, op->type_name.n, 0, &meta, &op->staged,
            &seals, &rev, &moved));
      }
      if (rc == GDEFCORE_OK && moved) {
        *conflict = 1;
        return GDEFCORE_OK;
      }
      if (rc == GDEFCORE_OK) {
        rc = drop_draft_author(write, op);
      }
      changed = 1;
    } else {
      rc = seals_refuse(cs, &seals, gdefcore_ent_save_doc(cat, write, op->id.p,
          op->type_name.p, op->type_name.n, op->base_seq, &meta, &op->staged,
          &seals, &rev, &moved));
      if (rc == GDEFCORE_OK && moved) {
        *conflict = 1;
        return GDEFCORE_OK;
      }
      if (rc == GDEFCORE_OK && look.has_draft) {
        /* The save consumed the draft (stage_values()). */
        rc = map_stor(gdefstor_draft_delete(write, op->id.p, op->id.n));
        if (rc == GDEFCORE_OK) {
          rc = drop_draft_author(write, op);
        }
        changed = 1;
      }
    }
    if (rc == GDEFCORE_OK && op->kind == GDEFCORE_OP_SAVE) {
      rc = set_state(write, op, cs, 1, 0, when, &changed);
    } else if (rc == GDEFCORE_OK && look.exists && look.deleted) {
      /* A cleared record saved without publishing comes back unpublished. */
      rc = set_state(write, op, cs, 0, 0, when, &changed);
    }
    break;
  }
  case GDEFCORE_OP_PUBLISH:
    if (look.has_draft) {
      /* Applied only on the revision it was made from (CAP-S4). */
      if (look.exists && look.draft_base != look.revision) {
        *conflict = 1;
        return GDEFCORE_OK;
      }
      {
        /* The revision is the draft's author's, not the publisher's (defect
         * 1.5.3): publishing does not make the publisher the author. */
        char who[GDEFCORE_PUBLIC_ID_LEN + 2];
        size_t who_len = 0;
        GDEFSTOR_RevisionMeta authored = meta;
        GDEFCORE_Seals seals;
        memset(&seals, 0, sizeof seals);
        rc = draft_author(cat, op, who, sizeof who, &who_len);
        if (rc != GDEFCORE_OK) {
          return rc;
        }
        authored.who = who;
        authored.who_len = who_len;
        /* Validated against the type as it is now, and applied as a save
         * of the draft's values on the revision it was made from: core
         * gives each changed personal value its blind-index MAC (the port's
         * draft apply takes none, story S6c), and refuses one of an erased
         * subject. */
        rc = draft_fits(cs, op, 1);
        if (rc == GDEFCORE_OK) {
          rc = seals_for(cs, op, 1, &seals);
        }
        if (rc == GDEFCORE_OK && !look.exists) {
          rc = map_stor(gdefstor_draft_delete(write, op->id.p, op->id.n));
          if (rc == GDEFCORE_OK) {
            rc = map_stor(gdefstor_entity_create(write, op->type_name.p,
                op->type_name.n, op->id.p, op->id.n, who, who_len, when,
                NULL));
          }
        }
        if (rc == GDEFCORE_OK) {
          rc = seals_refuse(cs, &seals, gdefcore_ent_save_doc(cat, write,
              op->id.p, op->type_name.p, op->type_name.n, look.revision,
              &authored, &op->staged, &seals, &rev, &moved));
        }
        if (rc == GDEFCORE_OK && moved) {
          *conflict = 1;
          return GDEFCORE_OK;
        }
        if (rc == GDEFCORE_OK && look.exists) {
          rc = map_stor(gdefstor_draft_delete(write, op->id.p, op->id.n));
        }
      }
      if (rc == GDEFCORE_OK) {
        rc = drop_draft_author(write, op);
      }
      changed = 1;
    } else if (!look.exists || look.revision == 0) {
      rc = GDEFCORE_ERR_INVALID;
    } else {
      rc = current_complete(cs, op, &look);
    }
    if (rc == GDEFCORE_OK) {
      rc = set_state(write, op, cs, 1, 0, when, &changed);
    }
    break;
  case GDEFCORE_OP_UNPUBLISH:
    op->draft_dropped = 0;
    /* A draft written since staging, which decided there was none. */
    if (look.exists && look.has_draft &&
        op->unpublish == GDEFCORE_UNPUBLISH_PLAIN) {
      *conflict = 1;
      return GDEFCORE_OK;
    }
    if (look.exists) {
      rc = set_state(write, op, cs, 0, look.deleted, when, &changed);
      if (rc == GDEFCORE_OK && look.has_draft) {
        rc = unpublish_draft(cs, write, op, &look, &meta, &rev, conflict);
        if (rc == GDEFCORE_OK && *conflict) {
          return GDEFCORE_OK;
        }
        changed = 1;
      }
    }
    break;
  case GDEFCORE_OP_CLEAR:
    /* A cleared entity is not published at a later time either. */
    rc = gdefcore_ent_job_drop(cat, write, op->id.p);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    if (look.exists) {
      rc = set_state(write, op, cs, 0, 1, when, &changed);
      if (rc == GDEFCORE_OK && look.has_draft) {
        rc = map_stor(gdefstor_draft_delete(write, op->id.p, op->id.n));
        if (rc == GDEFCORE_OK) {
          rc = drop_draft_author(write, op);
        }
        changed = 1;
      }
    } else if (look.reserved) {
      /* Nothing was saved: the reservation keeps the id and holds nothing. */
      GDEFCORE_Doc none;
      memset(&none, 0, sizeof none);
      rc = gdefcore_ent_put_draft(cat, write, op->id.p, op->type_name.p,
          op->type_name.n, 0, &none, NULL, stamp, stamp_len);
      changed = 1;
    }
    break;
  case GDEFCORE_OP_REVERT: {
    /* The port's revert (AD-14): a new revision whose rows copy the old
     * values; no old row is touched. A cleared entity is no longer deleted. */
    GDEFSTOR_Result src;
    if (!look.exists) {
      return GDEFCORE_ERR_INVALID;
    }
    /* The revision is a copy of the target's trees, so it is data of the
     * shape they were written in (AD-15): the target's stamp, never this
     * write's. Trees of the target written at different versions have no
     * one stamp, and the revert is refused. */
    rc = revert_stamp(cat, op, stamp, &stamp_len);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    meta.schema = stamp;
    meta.schema_len = stamp_len;
    src = gdefstor_entity_revert(write, op->id.p, op->id.n, op->base_seq,
        op->target_seq, &meta, &rev);
    if (src == GDEFSTOR_ERR_CONFLICT) {
      *conflict = 1;
      return GDEFCORE_OK;
    }
    rc = map_stor(src);
    if (rc == GDEFCORE_OK && look.deleted) {
      rc = set_state(write, op, cs, look.published, 0, when, &changed);
    }
    break;
  }
  default:
    return GDEFCORE_ERR_INTERNAL;
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (rev > 0) {
    changed = 1;
  }
  op->written = rev;
  if (changed) {
    rc = gdefcore_ent_bump(write, op->id.p, NULL);
  }
  if (changed && rc == GDEFCORE_OK) {
    /* The same write counts it under the type it is stored as. */
    rc = gdefcore_ent_type_written(write,
        look.exists || look.reserved ? look.type : op->type_name.p,
        look.exists || look.reserved ? look.type_len : op->type_name.n);
  }
  return rc;
}

GDEFCORE_Result gdefcore_changeset_apply(GDEFCORE_Changeset * changeset,
    const char * confirmation, size_t confirmation_len) {
  int risk = 0;
  uint64_t epoch = 0;
  uint64_t next_epoch = 0;
  GDEFSTOR_Write * write = NULL;
  GDEFCORE_Result rc;
  size_t i;
  GDEFCORE_ViewSizes * sizes = NULL;
  char * expect = NULL;
  size_t expect_len = 0;
  int conflict = 0;
  int64_t when;
  if (changeset == NULL || changeset->applied) {
    return GDEFCORE_ERR_INVALID;
  }
  /*
   * Who may edit a template is decided first, before the confirmation, the
   * conflict check or the validation can say anything about it: a principal
   * who may not edit gets the same answer whatever the template holds. A
   * changeset with no request is the operator's, and is not asked.
   */
  if (changeset->request != NULL) {
    rc = gdefcore_template_authorize(changeset, changeset->request);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    /* Who may edit a menu entry or an override is decided the same way. */
    rc = gdefcore_menu_authorize(changeset, changeset->request);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    /* So is who may edit a layout or a rule that chooses one. */
    rc = gdefcore_layout_authorize(changeset, changeset->request);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    /* And who may change a setting. */
    rc = gdefcore_settings_authorize(changeset, changeset->request);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    /* And who may write a site stylesheet or script. */
    rc = gdefcore_siteasset_authorize(changeset, changeset->request);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    /* And who may write a view. */
    rc = gdefcore_view_authorize(changeset, changeset->request);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    /* And who may write a shared region descriptor. */
    rc = gdefcore_region_authorize(changeset, changeset->request);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
  }
  rc = gdefcore_changeset_rate(changeset, &risk);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (risk == GDEFCORE_RISK_HIGH) {
    rc = confirm_text(changeset, &expect, &expect_len);
    if (rc != GDEFCORE_OK) {
      return rc;
    }
    if (confirmation == NULL ||
        !span_eq(expect, expect_len, confirmation, confirmation_len)) {
      gcu_allocator_free(changeset->catalog->alloc, expect);
      return GDEFCORE_ERR_INVALID;
    }
    gcu_allocator_free(changeset->catalog->alloc, expect);
  }
  rc = read_epoch(changeset->catalog, &epoch);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (epoch != changeset->epoch) {
    return name_list(changeset);
  }
  /*
   * Templates are checked against the contract in force once the changeset's
   * module operations have been applied (AD-16: a failing template refuses the
   * changeset). This is the second check; the first is the preview.
   */
  rc = gdefcore_template_vet(changeset);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* A layout that names a region its page template does not declare, or a
   * widget nobody offers, and a rule that is not a rule, are refused here, with
   * nothing written (layout.h). */
  rc = gdefcore_layout_vet(changeset);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* A setting that nobody declares, or that holds a value it may not, is
   * refused here with nothing written (settings.h). */
  rc = gdefcore_settings_vet(changeset);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* A site file with a name or text it may not have, or a name used twice, is
   * refused here with nothing written (siteasset.h). */
  rc = gdefcore_siteasset_vet(changeset);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* A region descriptor that is not one is refused here (region.h). */
  rc = gdefcore_region_vet(changeset);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* A structured template is what its structure makes, and so is its
   * stylesheet (structure.h). */
  /* A stored view that does not resolve, or that a type change would break,
   * is refused here (viewdef.h). */
  rc = gdefcore_viewdef_vet(changeset);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = gdefcore_structure_vet(changeset);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (gdefcore_changeset_module_count(changeset) > 0) {
    if (changeset->catalog->host == NULL) {
      return GDEFCORE_ERR_INVALID;
    }
    rc = gdefcore_module_vet(changeset->catalog->host,
        changeset->catalog->tenant, changeset->catalog->tenant_len, changeset);
    /* A module is not enabled over a language's path prefix; disabling and
     * updating one are never refused for it (negotiate.h). */
    if (rc == GDEFCORE_OK) {
      char why[400];
      rc = gdefcore_lang_module_collision(changeset, why, sizeof why);
      if (rc == GDEFCORE_OK && why[0] != '\0') {
        (void)gdefcore_changeset_set_refusal(changeset, why, strlen(why));
        rc = GDEFCORE_ERR_INVALID;
      }
    }
    if (rc != GDEFCORE_OK) {
      gdefcore_module_clear_pending(changeset->catalog->host);
      return rc;
    }
  }
  /* A module's permissions go to the admin role after the commit, so its
   * room for them is asked for before anything is written. The epoch check
   * above and inside the write holds what is read here. */
  if (risk == GDEFCORE_RISK_HIGH) {
    rc = gdefcore_access_check_staged(changeset);
    if (rc != GDEFCORE_OK) {
      if (changeset->catalog->host != NULL) {
        gdefcore_module_clear_pending(changeset->catalog->host);
      }
      return rc;
    }
  }
  /* The queries of the views and grants this writes, lowered before the
   * write begins and checked inside it. */
  rc = gdefcore_viewdef_size_prepare(changeset, &sizes);
  if (rc == GDEFCORE_OK) {
    rc = dropped_room(changeset);
  }
  if (rc == GDEFCORE_OK) {
    rc = map_stor(gdefstor_write_begin(changeset->catalog->store,
        (const char *)changeset->catalog->tenant,
        changeset->catalog->tenant_len, NULL, &write));
  }
  if (rc != GDEFCORE_OK) {
    if (changeset->catalog->host != NULL) {
      gdefcore_module_clear_pending(changeset->catalog->host);
    }
    gdefcore_viewdef_size_free(sizes);
    return rc;
  }
  /* The tenant's writes queue behind this one now: what is committed cannot
   * move until it commits, so this is the epoch it applies on, and where
   * core's data stands is what it writes on (AD-15). */
  gdefcore_ent_schema_reset(changeset->catalog);
  rc = gdefcore_ent_core_check(changeset->catalog, write);
  if (rc == GDEFCORE_OK) {
    rc = read_epoch(changeset->catalog, &epoch);
  }
  if (rc == GDEFCORE_OK && epoch != changeset->epoch) {
    conflict = 1;
  }
  if (rc == GDEFCORE_OK && !conflict && changeset->job_key.p != NULL) {
    /* A scheduled publish: its job row is read again inside the write, so
     * that it is applied once, and not before its time (story S6c). */
    int claimed = 0;
    rc = gdefcore_ent_job_claim(changeset, &claimed);
    if (rc == GDEFCORE_OK && !claimed) {
      gdefstor_write_abort(write);
      if (changeset->catalog->host != NULL) {
        gdefcore_module_clear_pending(changeset->catalog->host);
      }
      gdefcore_viewdef_size_free(sizes);
      return GDEFCORE_OK;
    }
  }
  when = now_ms(changeset);
  for (i = 0; rc == GDEFCORE_OK && !conflict && i < changeset->nops; i++) {
    GDEFCORE_Op * op = &changeset->ops[i];
    if (module_op_kind(op->kind)) {
      continue;
    }
    rc = fire_before(changeset, op);
    if (rc == GDEFCORE_OK) {
      rc = apply_op(changeset, write, op, when, &conflict);
    }
    if (rc == GDEFCORE_OK && !conflict) {
      rc = fire_after(changeset, op);
    }
  }
  if (rc == GDEFCORE_OK && !conflict &&
      gdefcore_changeset_module_count(changeset) > 0) {
    rc = gdefcore_module_write_enables(changeset->catalog->host,
        changeset->catalog->tenant, changeset->catalog->tenant_len, write,
        changeset);
  }
  if (rc == GDEFCORE_OK && !conflict && changeset->job_key.p != NULL) {
    rc = gdefcore_ent_job_done(changeset, write);
  }
  if (rc == GDEFCORE_OK && !conflict) {
    rc = changeset_targets_exist(changeset, write);
  }
  if (rc == GDEFCORE_OK && !conflict) {
    /* A setting written here may change which language copies are wanted. */
    rc = gdefcore_language_copies_apply(changeset, write);
  }
  if (rc == GDEFCORE_OK && !conflict) {
    /* A view or a grant too large alone is refused now, not when run. */
    rc = gdefcore_viewdef_size_check(changeset, sizes, write);
  }
  gdefcore_viewdef_size_free(sizes);
  sizes = NULL;
  if (rc == GDEFCORE_OK && !conflict) {
    /* The config epoch moves in the write that applies the changeset
     * (AD-31). An aborted write may leave a gap; only committed values
     * are compared. */
    rc = map_stor(gdefstor_counter_next(write, GDEFCORE_ENT_EPOCH,
        sizeof GDEFCORE_ENT_EPOCH - 1, &next_epoch));
  }
  /* Another writer won (PostgreSQL says so of any statement): a conflict, to
   * be tried again. */
  if (rc == GDEFCORE_ERR_BUSY) {
    rc = GDEFCORE_OK;
    conflict = 1;
  }
  if (rc == GDEFCORE_OK && !conflict) {
    /* The port's target rule, asked before the commit for the reason it
     * gives. A writer that lost to another (PostgreSQL says BUSY) is a
     * conflict, to be tried again. */
    char reason[kReasonBytes];
    GDEFSTOR_Result src = gdefstor_write_check(write, reason, sizeof reason);
    if (src == GDEFSTOR_ERR_BUSY) {
      conflict = 1;
    } else {
      rc = map_stor(src);
      if (src == GDEFSTOR_ERR_INVALID && reason[0] != '\0' &&
          gdefcore_changeset_set_refusal(changeset, reason,
              strlen(reason)) != GDEFCORE_OK) {
        rc = GDEFCORE_ERR_OOM;
      }
    }
  }
  if (rc != GDEFCORE_OK || conflict) {
    gdefstor_write_abort(write);
  } else {
    GDEFSTOR_Result src = gdefstor_write_commit(write);
    if (src == GDEFSTOR_ERR_BUSY) {
      conflict = 1;
    } else {
      rc = map_stor(src);
    }
    /* A version read before the commit is the old one. */
    gdefcore_ent_versions_moved();
  }
  if (rc != GDEFCORE_OK || conflict) {
    if (changeset->catalog->host != NULL) {
      gdefcore_module_clear_pending(changeset->catalog->host);
    }
    for (i = 0; i < changeset->nops; i++) {
      changeset->ops[i].written = 0;
    }
    return rc != GDEFCORE_OK ? rc : name_list(changeset);
  }
  changeset->applied = 1;
  changeset->epoch = next_epoch;
  dropped_name(changeset);
  {
    GDEFCORE_Result grant_rc = gdefcore_access_commit_staged(changeset);
    GDEFCORE_Result first = grant_rc;
    if (changeset->catalog->host != NULL) {
      GDEFCORE_Result hook_rc = GDEFCORE_OK;
      if (gdefcore_changeset_module_count(changeset) > 0) {
        hook_rc = gdefcore_module_after_apply(changeset->catalog->host,
            changeset->catalog->tenant, changeset->catalog->tenant_len,
            changeset);
        if (hook_rc != GDEFCORE_OK && first == GDEFCORE_OK) {
          first = hook_rc;
        }
      }
      for (i = 0; i < changeset->nops; i++) {
        GDEFCORE_Op * op = &changeset->ops[i];
        if (hooked_op(op->kind) ||
            (op->kind == GDEFCORE_OP_UNPUBLISH && op->written > 0)) {
          hook_rc = fire_named(changeset, op, GDEFCORE_HOOK_AFTER_COMMIT);
          if (hook_rc != GDEFCORE_OK && first == GDEFCORE_OK) {
            first = hook_rc;
          }
        }
      }
    }
    if (first != GDEFCORE_OK) {
      return first;
    }
  }
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_ent_apply_in(GDEFCORE_Changeset * changeset,
    GDEFSTOR_Write * write, int64_t when) {
  uint64_t epoch = 0;
  uint64_t next_epoch = 0;
  int conflict = 0;
  size_t i;
  GDEFCORE_Result rc;
  if (changeset == NULL || write == NULL || changeset->applied ||
      changeset->job_key.p != NULL ||
      gdefcore_changeset_module_count(changeset) > 0) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = read_epoch(changeset->catalog, &epoch);
  if (rc == GDEFCORE_OK && epoch != changeset->epoch) {
    conflict = 1;
  }
  for (i = 0; rc == GDEFCORE_OK && !conflict && i < changeset->nops; i++) {
    GDEFCORE_Op * op = &changeset->ops[i];
    if (module_op_kind(op->kind)) {
      continue;
    }
    rc = apply_op(changeset, write, op, when, &conflict);
  }
  if (rc == GDEFCORE_OK && !conflict) {
    rc = changeset_targets_exist(changeset, write);
  }
  if (rc == GDEFCORE_OK && !conflict) {
    rc = map_stor(gdefstor_counter_next(write, GDEFCORE_ENT_EPOCH,
        sizeof GDEFCORE_ENT_EPOCH - 1, &next_epoch));
  }
  if (rc != GDEFCORE_OK || conflict) {
    for (i = 0; i < changeset->nops; i++) {
      changeset->ops[i].written = 0;
    }
    return rc != GDEFCORE_OK ? rc : name_list(changeset);
  }
  changeset->applied = 1;
  changeset->epoch = next_epoch;
  return GDEFCORE_OK;
}

GDEFCORE_Host * gdefcore_catalog_host(const GDEFCORE_Catalog * catalog) {
  return catalog == NULL ? NULL : catalog->host;
}

static int touch_op(int kind) {
  return kind == GDEFCORE_OP_SAVE || kind == GDEFCORE_OP_DRAFT ||
         kind == GDEFCORE_OP_PUBLISH || kind == GDEFCORE_OP_CLEAR ||
         kind == GDEFCORE_OP_UNPUBLISH || kind == GDEFCORE_OP_REVERT;
}

size_t gdefcore_changeset_touched_count(const GDEFCORE_Changeset * changeset) {
  size_t i;
  size_t n = 0;
  if (changeset == NULL) {
    return 0;
  }
  for (i = 0; i < changeset->nops; i++) {
    if (touch_op(changeset->ops[i].kind)) {
      n += 1;
    }
  }
  return n;
}

GDEFCORE_Result gdefcore_changeset_touched_at(
    const GDEFCORE_Changeset * changeset, size_t index, const char ** out_id,
    size_t * out_id_len, const char ** out_type, size_t * out_type_len,
    int * out_op) {
  size_t i;
  size_t seen = 0;
  if (changeset == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  for (i = 0; i < changeset->nops; i++) {
    const GDEFCORE_Op * op = &changeset->ops[i];
    if (!touch_op(op->kind)) {
      continue;
    }
    if (seen == index) {
      if (out_id != NULL) {
        *out_id = op->id.p;
      }
      if (out_id_len != NULL) {
        *out_id_len = op->id.n;
      }
      if (out_type != NULL) {
        *out_type = op->type_name.p;
      }
      if (out_type_len != NULL) {
        *out_type_len = op->type_name.n;
      }
      if (out_op != NULL) {
        /* A revert is a save of an earlier revision's content: it reports as
         * one, so that what reads the touched list for content (the template
         * vet) keeps seeing it. */
        *out_op = op->kind == GDEFCORE_OP_SAVE    ? GDEFCORE_TOUCH_SAVE
                  : op->kind == GDEFCORE_OP_REVERT ? GDEFCORE_TOUCH_SAVE
                  : op->kind == GDEFCORE_OP_DRAFT ? GDEFCORE_TOUCH_DRAFT
                  : op->kind == GDEFCORE_OP_PUBLISH ? GDEFCORE_TOUCH_PUBLISH
                  : op->kind == GDEFCORE_OP_UNPUBLISH
                      ? GDEFCORE_TOUCH_UNPUBLISH
                      : GDEFCORE_TOUCH_CLEAR;
      }
      return GDEFCORE_OK;
    }
    seen += 1;
  }
  return GDEFCORE_ERR_INVALID;
}

const char * gdefcore_changeset_refusal(const GDEFCORE_Changeset * changeset,
    size_t * out_len) {
  if (changeset == NULL || changeset->refusal.p == NULL) {
    if (out_len != NULL) {
      *out_len = 0;
    }
    return NULL;
  }
  if (out_len != NULL) {
    *out_len = changeset->refusal.n;
  }
  return changeset->refusal.p;
}

GDEFCORE_Result gdefcore_changeset_set_refusal(GDEFCORE_Changeset * changeset,
    const char * text, size_t len) {
  if (changeset == NULL || (text == NULL && len != 0)) {
    return GDEFCORE_ERR_INVALID;
  }
  text_clear(changeset->catalog->alloc, &changeset->refusal);
  if (text == NULL) {
    return GDEFCORE_OK;
  }
  return text_set(changeset->catalog->alloc, &changeset->refusal, text, len) ==
                 GDEFCORE_OK
      ? GDEFCORE_OK
      : GDEFCORE_ERR_OOM;
}

const char * gdefcore_changeset_draft_dropped(
    const GDEFCORE_Changeset * changeset, size_t * out_len) {
  if (out_len != NULL) {
    *out_len = changeset == NULL ? 0 : changeset->dropped.n;
  }
  return changeset == NULL ? NULL : changeset->dropped.p;
}

const char * gdefcore_changeset_conflict(const GDEFCORE_Changeset * changeset,
    size_t * out_len) {
  if (changeset == NULL || changeset->conflict.p == NULL) {
    if (out_len != NULL) {
      *out_len = 0;
    }
    return NULL;
  }
  if (out_len != NULL) {
    *out_len = changeset->conflict.n;
  }
  return changeset->conflict.p;
}

GDEFCORE_Result gdefcore_changeset_rebase(GDEFCORE_Changeset * changeset) {
  uint64_t epoch = 0;
  size_t i;
  GDEFCORE_Result rc;
  if (changeset == NULL || changeset->applied) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = read_epoch(changeset->catalog, &epoch);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  changeset->epoch = epoch;
  for (i = 0; i < changeset->nops; i++) {
    GDEFCORE_Op * op = &changeset->ops[i];
    if (!op->have_row) {
      continue;
    }
    if (op->kind == GDEFCORE_OP_DEFINE) {
      rc = load_type(changeset->catalog, op->machine.p, op->machine.n, NULL,
          NULL, NULL, NULL, NULL, &op->base_seq);
    } else {
      GDEFCORE_EntLook look;
      rc = gdefcore_ent_lookup(changeset->catalog, op->id.p, &look);
      if (rc == GDEFCORE_OK) {
        op->base_seq = look.revision;
        op->reserved = look.reserved;
        op->draft_base = look.has_draft ? look.draft_base : look.revision;
      }
      if (rc == GDEFCORE_OK && op->have_ver) {
        rc = gdefcore_ent_version(changeset->catalog, op->id.p, &op->base_ver);
      }
    }
    if (rc == GDEFCORE_OK && op->kind == GDEFCORE_OP_UNPUBLISH) {
      /* The record, and its draft, may not be what they were. */
      Staging st;
      rc = staging_load(changeset->catalog, op->id.p, &st);
      if (rc == GDEFCORE_OK) {
        GDEFCORE_Doc now;
        memset(&now, 0, sizeof now);
        rc = current_doc(changeset->catalog, op->id.p, &st.look, &now);
        if (rc == GDEFCORE_OK) {
          doc_free(changeset->catalog->alloc, &op->base);
          op->base = now;
          rc = stage_current(changeset->catalog, op);
        }
        if (rc == GDEFCORE_OK) {
          rc = decide_unpublish(changeset, op, &st.look, st.kind);
        }
        staging_free(changeset->catalog, &st);
      }
    }
    if (rc != GDEFCORE_OK) {
      return rc;
    }
  }
  text_clear(changeset->catalog->alloc, &changeset->conflict);
  text_clear(changeset->catalog->alloc, &changeset->refusal);
  return GDEFCORE_OK;
}

uint64_t gdefcore_changeset_epoch(const GDEFCORE_Changeset * changeset) {
  return changeset == NULL ? 0 : changeset->epoch;
}

GDEFCORE_Result gdefcore_changeset_base_seq(const GDEFCORE_Changeset * changeset,
    const char * id, size_t id_len, uint64_t * out_seq) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  size_t i;
  if (changeset == NULL || out_seq == NULL ||
      gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  for (i = 0; i < changeset->nops; i++) {
    if (changeset->ops[i].id.p != NULL &&
        span_eq(changeset->ops[i].id.p, changeset->ops[i].id.n, canon,
            GDEFCORE_PUBLIC_ID_LEN)) {
      *out_seq = changeset->ops[i].base_seq;
      return GDEFCORE_OK;
    }
  }
  return GDEFCORE_ERR_INVALID;
}

/*
 * A changeset that writes a copy of an earlier revision as the newest,
 * leaving the flag alone: the port's revert. With no explicit target it
 * restores the revision before the newest, and clears when the newest is the
 * first.
 */
static GDEFCORE_Result revert_changeset(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len, int explicit_target, uint64_t target,
    const char * actor, size_t actor_len, GDEFCORE_Changeset ** out_changeset) {
  GDEFCORE_Changeset * cs = NULL;
  GDEFCORE_Op * op;
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  Staging st;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_changeset == NULL ||
      gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_changeset_prepare(catalog, actor, actor_len, &cs);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = staging_load(catalog, canon, &st);
  if (rc != GDEFCORE_OK) {
    gdefcore_changeset_destroy(cs);
    return rc;
  }
  /* The legacy form needs a current revision to step back from; naming the
   * target does not (it is how a cleared entity is restored). */
  if (!st.look.exists || st.look.revision == 0 ||
      (!explicit_target && st.look.deleted) ||
      (explicit_target && (target == 0 || target > st.look.revision))) {
    staging_free(catalog, &st);
    gdefcore_changeset_destroy(cs);
    return GDEFCORE_ERR_INVALID;
  }
  rc = add_op(cs, &op);
  if (rc == GDEFCORE_OK) {
    rc = current_doc(catalog, canon, &st.look, &op->base);
  }
  if (rc == GDEFCORE_OK) {
    if (!explicit_target && st.look.revision <= 1) {
      op->kind = GDEFCORE_OP_CLEAR;
    } else {
      op->kind = GDEFCORE_OP_REVERT;
      op->target_seq = explicit_target ? target : st.look.revision - 1;
      rc = gdefcore_ent_read_doc(catalog, canon, op->target_seq, 0, &op->staged);
      if (rc == GDEFCORE_OK &&
          !doc_personal_sealed(&op->staged, st.decls, st.ndecls)) {
        rc = GDEFCORE_ERR_INVALID;
      }
    }
  }
  if (rc == GDEFCORE_OK) {
    rc = op_from_staging(catalog, op, canon, &st);
  }
  staging_free(catalog, &st);
  if (rc != GDEFCORE_OK) {
    gdefcore_changeset_destroy(cs);
    return rc;
  }
  *out_changeset = cs;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_changeset_revert(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len, const char * actor, size_t actor_len,
    GDEFCORE_Changeset ** out_changeset) {
  return revert_changeset(catalog, id, id_len, 0, 0, actor, actor_len,
      out_changeset);
}

GDEFCORE_Result gdefcore_changeset_revert_to(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len, uint64_t seq, const char * actor,
    size_t actor_len, GDEFCORE_Changeset ** out_changeset) {
  return revert_changeset(catalog, id, id_len, 1, seq, actor, actor_len,
      out_changeset);
}

static GDEFCORE_Result patch_add(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Patch ** files, size_t * count, const char * path,
    const char * bytes, size_t len) {
  GDEFCORE_Patch * next;
  GDEFCORE_Patch * slot;
  next = (GDEFCORE_Patch *)gcu_allocator_realloc(
      alloc, *files, (*count + 1) * sizeof *next);
  if (next == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  *files = next;
  slot = &(*files)[*count];
  memset(slot, 0, sizeof *slot);
  slot->size = sizeof *slot;
  slot->path = dup_span(alloc, path, strlen(path));
  slot->bytes = (uint8_t *)dup_span(alloc, bytes, len);
  if (slot->path == NULL || slot->bytes == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  slot->path_len = strlen(path);
  slot->len = len;
  *count += 1;
  return GDEFCORE_OK;
}

static int cmp_patch(const void * a, const void * b) {
  const GDEFCORE_Patch * pa = a;
  const GDEFCORE_Patch * pb = b;
  size_t n = pa->path_len < pb->path_len ? pa->path_len : pb->path_len;
  int cmp = memcmp(pa->path, pb->path, n);
  if (cmp != 0) {
    return cmp;
  }
  if (pa->path_len < pb->path_len) {
    return -1;
  }
  if (pa->path_len > pb->path_len) {
    return 1;
  }
  return 0;
}

void gdefcore_patch_free(GDEFCORE_Catalog * catalog, GDEFCORE_Patch * files,
    size_t count) {
  size_t i;
  if (catalog == NULL || files == NULL) {
    return;
  }
  for (i = 0; i < count; i++) {
    gcu_allocator_free(catalog->alloc, files[i].path);
    gcu_allocator_free(catalog->alloc, files[i].bytes);
  }
  gcu_allocator_free(catalog->alloc, files);
}

/*
 * A personal value in a patch is its sealed text and, beside it at
 * `entity/<id>/subject/<lang>/<field>/<index>`, its subject's public id (story
 * S6c: on the port a personal value is both). The subject is the note's, else
 * the one the entity's current tree or draft records with the text; a value
 * neither names is written without one, and the patch's apply refuses it.
 */
static GDEFCORE_Result subject_file(const GDEFCORE_Changeset * cs,
    const GDEFCORE_Op * op, const GDEFCORE_Lang * l, const GDEFCORE_Vals * f,
    size_t vi, const char * index, GDEFCORE_Patch ** files, size_t * count) {
  const GDEFCORE_Decl * decl = decl_named(op->decls, op->ndecls, f->name.p,
      f->name.n);
  const GDEFCORE_SealNote * note;
  char sid[GDEFCORE_PUBLIC_ID_LEN + 1];
  char path[512];
  int found = 0;
  int kn;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (decl == NULL || !decl->personal) {
    return GDEFCORE_OK;
  }
  note = note_of(cs, f->vals[vi].p, f->vals[vi].n);
  if (note != NULL) {
    memcpy(sid, note->subject, sizeof sid);
    found = 1;
  } else {
    rc = gdefcore_ent_value_subject(cs->catalog, op->id.p, l->lang.p, l->lang.n,
        f->name.p, f->name.n, f->vals[vi].p, f->vals[vi].n, sid, &found);
  }
  if (rc != GDEFCORE_OK || !found) {
    return rc;
  }
  kn = snprintf(path, sizeof path, "entity/%.*s/subject/%.*s/%.*s/%s",
      (int)op->id.n, op->id.p, (int)l->lang.n, l->lang.p, (int)f->name.n,
      f->name.p, index);
  if (kn <= 0 || (size_t)kn >= sizeof path) {
    return GDEFCORE_ERR_LIMIT;
  }
  return patch_add(cs->catalog->alloc, files, count, path, sid,
      GDEFCORE_PUBLIC_ID_LEN);
}

/* One file of an entity's, its path `entity/<id>/<kind>[/<lang>/<field>]`. */
static GDEFCORE_Result layer_file(const GDEFCORE_Changeset * cs,
    const GDEFCORE_Op * op, const char * kind, const GDEFCORE_Text * lang,
    const char * field, size_t field_len, const size_t * index,
    const char * body, size_t body_len, GDEFCORE_Patch ** files,
    size_t * count) {
  char path[512];
  int kn;
  if (lang == NULL) {
    kn = snprintf(path, sizeof path, "entity/%.*s/%s", (int)op->id.n, op->id.p,
        kind);
  } else if (index == NULL) {
    kn = snprintf(path, sizeof path, "entity/%.*s/%s/%.*s/%.*s",
        (int)op->id.n, op->id.p, kind, (int)lang->n, lang->p, (int)field_len,
        field);
  } else {
    kn = snprintf(path, sizeof path, "entity/%.*s/%s/%.*s/%.*s/%zu",
        (int)op->id.n, op->id.p, kind, (int)lang->n, lang->p, (int)field_len,
        field, *index);
  }
  if (kn <= 0 || (size_t)kn >= sizeof path) {
    return GDEFCORE_ERR_LIMIT;
  }
  return patch_add(cs->catalog->alloc, files, count, path, body, body_len);
}

/* Whether the root of @p t has items under the group @p field, or says that it
 * has that list. */
static int root_group_has(const GDEFCORE_Tree * t, const char * field,
    size_t field_len) {
  size_t i;
  if (t == NULL) {
    return 0;
  }
  if (gdefcore_tree_child_count(t, 0, field, field_len) > 0) {
    return 1;
  }
  for (i = 0; i < t->nlists; i++) {
    if (t->lists[i].item == 0 &&
        span_eq(t->lists[i].field, t->lists[i].field_len, field, field_len)) {
      return 1;
    }
  }
  return 0;
}

/* What the values' own files do not say of an entity's languages: which one a
 * new record's source is, the item each value of a translatable or
 * per-language list is, a list that is empty, and a field the language no
 * longer has. */
static GDEFCORE_Result layer_files(const GDEFCORE_Changeset * cs,
    const GDEFCORE_Op * op, GDEFCORE_Patch ** files, size_t * count) {
  GDEFCORE_Result rc = GDEFCORE_OK;
  size_t li;
  size_t fi;
  size_t vi;
  /* The source is named when the language files cannot say it: a new record
   * in several languages, or a record holding nothing. */
  int holds = 0;
  for (li = 0; li < op->staged.nlangs; li++) {
    holds = holds || op->staged.langs[li].nfields != 0 ||
            (op->staged.langs[li].groups != NULL &&
                op->staged.langs[li].groups->nlists != 0);
  }
  if (op->staged.source.n > 0 &&
      (!holds || (op->base_seq == 0 && op->staged.nlangs > 1))) {
    rc = layer_file(cs, op, "source", NULL, NULL, 0, NULL, op->staged.source.p,
        op->staged.source.n, files, count);
  }
  for (li = 0; rc == GDEFCORE_OK && li < op->staged.nlangs; li++) {
    const GDEFCORE_Lang * l = &op->staged.langs[li];
    for (fi = 0; rc == GDEFCORE_OK && fi < l->nfields; fi++) {
      const GDEFCORE_Vals * f = &l->fields[fi];
      const GDEFCORE_Decl * d = decl_named(op->decls, op->ndecls, f->name.p,
          f->name.n);
      if (d == NULL) {
        continue;
      }
      if (f->nvals == 0) {
        rc = layer_file(cs, op, "empty", &l->lang, f->name.p, f->name.n, NULL,
            "", 0, files, count);
      }
      for (vi = 0; rc == GDEFCORE_OK && f->ids != NULL &&
                   (d->translatable || d->per_language) && vi < f->nvals;
           vi++) {
        char id[32];
        size_t idn = 0;
        if (!u64_put(f->ids[vi], id, sizeof id, &idn)) {
          return GDEFCORE_ERR_LIMIT;
        }
        rc = layer_file(cs, op, "item", &l->lang, f->name.p, f->name.n, &vi,
            id, idn, files, count);
      }
    }
    /* A per-language group with a list and no item: the root's is the only
     * one, a changeset with group items being refused. */
    for (fi = 0; rc == GDEFCORE_OK && l->groups != NULL &&
                 fi < l->groups->nlists;
         fi++) {
      const GDEFCORE_TreeLocked * m = &l->groups->lists[fi];
      if (m->item == 0) {
        rc = layer_file(cs, op, "empty", &l->lang, m->field, m->field_len,
            NULL, "", 0, files, count);
      }
    }
  }
  /* A field the language had and no longer has: no file of its own says so,
   * and the values it had would stay. */
  for (li = 0; rc == GDEFCORE_OK && li < op->staged.nlangs; li++) {
    const GDEFCORE_Lang * l = &op->staged.langs[li];
    const GDEFCORE_Lang * b = lang_of(&op->base, &l->lang);
    size_t di;
    if (b == NULL) {
      continue;
    }
    for (fi = 0; rc == GDEFCORE_OK && fi < b->nfields; fi++) {
      const GDEFCORE_Vals * f = &b->fields[fi];
      const GDEFCORE_Decl * d = decl_named(op->decls, op->ndecls, f->name.p,
          f->name.n);
      if (d == NULL || (f->nvals == 0 && !d->per_language)) {
        continue;
      }
      for (vi = 0; vi < l->nfields; vi++) {
        if (span_eq(l->fields[vi].name.p, l->fields[vi].name.n, f->name.p,
                f->name.n)) {
          break;
        }
      }
      if (vi == l->nfields) {
        rc = layer_file(cs, op, "clear", &l->lang, f->name.p, f->name.n, NULL,
            "", 0, files, count);
      }
    }
    /* The root's groups: the staged language holds no group item (a changeset
     * with one is refused), so each the base had is gone. */
    for (di = 0; rc == GDEFCORE_OK && di < op->ndecls; di++) {
      const GDEFCORE_Decl * d = &op->decls[di];
      if (d->type != GDEFSTOR_FIELD_GROUP ||
          memchr(d->name.p, '.', d->name.n) != NULL ||
          !root_group_has(b->groups, d->name.p, d->name.n) ||
          root_group_has(l->groups, d->name.p, d->name.n)) {
        continue;
      }
      rc = layer_file(cs, op, "clear", &l->lang, d->name.p, d->name.n, NULL,
          "", 0, files, count);
    }
  }
  return rc;
}

/* ` to:site.page,site.post`, or nothing for a field that names no target. */
static int targets_word(const GDEFCORE_Decl * d, char * out, size_t cap) {
  size_t at = 0;
  size_t i;
  out[0] = '\0';
  for (i = 0; i < d->ntargets; i++) {
    int n = snprintf(out + at, cap - at, "%s%.*s", i == 0 ? " to:" : ",",
        (int)d->target_lens[i], d->targets[i]);
    if (n < 0 || (size_t)n >= cap - at) {
      return 0;
    }
    at += (size_t)n;
  }
  return 1;
}

GDEFCORE_Result gdefcore_changeset_serialize(const GDEFCORE_Changeset * changeset,
    GDEFCORE_Patch ** out_files, size_t * out_count) {
  const GDEFCORE_Allocator * alloc;
  GDEFCORE_Patch * files = NULL;
  size_t count = 0;
  char epoch[32];
  size_t en = 0;
  size_t i;
  GDEFCORE_Result rc;
  if (changeset == NULL || out_files == NULL || out_count == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  alloc = changeset->catalog->alloc;
  if (!u64_put(changeset->epoch, epoch, sizeof epoch, &en)) {
    return GDEFCORE_ERR_LIMIT;
  }
  rc = patch_add(alloc, &files, &count, "format", "defiant-changeset/1", 19);
  if (rc == GDEFCORE_OK) {
    rc = patch_add(alloc, &files, &count, "epoch", epoch, en);
  }
  if (rc == GDEFCORE_OK && changeset->actor.p != NULL) {
    rc = patch_add(alloc, &files, &count, "actor", changeset->actor.p,
        changeset->actor.n);
  }
  for (i = 0; rc == GDEFCORE_OK && i < changeset->nops; i++) {
    const GDEFCORE_Op * op = &changeset->ops[i];
    char path[256];
    char base[32];
    size_t bn = 0;
    int kn;
    {
      /* The patch form has no file for a group's items yet (story S6d
       * leaves it to the site-admin stories, with forms for groups): such a
       * changeset is refused, never written without them. A definition with
       * groups is written: each field by its path, a group as type `group`. */
      size_t k;
      for (k = 0; k < op->staged.nlangs; k++) {
        if (gdefcore_tree_item_count(op->staged.langs[k].groups) > 1) {
          rc = GDEFCORE_ERR_UNSUPPORTED;
        }
      }
      if (rc != GDEFCORE_OK) {
        break;
      }
    }
    if (op->kind == GDEFCORE_OP_DEFINE) {
      /* `content` or `config`, and ` subjects` for a type whose entities
       * are subjects (story S7). */
      const char * kind = op->type_kind == GDEFCORE_TYPE_CONFIG
                              ? (op->type_subjects ? "config subjects"
                                                   : "config")
                              : (op->type_subjects ? "content subjects"
                                                   : "content");
      size_t f;
      kn = snprintf(path, sizeof path, "type/%.*s/kind", (int)op->machine.n,
          op->machine.p);
      if (kn <= 0 || (size_t)kn >= sizeof path) {
        rc = GDEFCORE_ERR_LIMIT;
        break;
      }
      rc = patch_add(alloc, &files, &count, path, kind, strlen(kind));
      for (f = 0; rc == GDEFCORE_OK && f < op->ndecls; f++) {
        const char * word = op->decls[f].required
                                ? (op->decls[f].many ? "required many"
                                                     : "required one")
                                : (op->decls[f].many ? "optional many"
                                                     : "optional one");
        /* The words, and `to:` with every target a field may name. */
        char flag[160 + 4 + GDEFSTOR_FIELD_MAX_TARGETS * 129];
        char to[5 + GDEFSTOR_FIELD_MAX_TARGETS * 129];
        char personal[80];
        char scale[8];
        char * suffix = NULL;
        size_t suffix_len = 0;
        const char * tw = type_word(op->decls[f].type);
        int fn;
        /* The logical type, its scale and the index hint follow the shape
         * (story S6b): `optional one decimal 2 indexed`. A personal field
         * that takes its subject from a reference names it (story S7):
         * `optional one personal:who`. */
        scale[0] = '\0';
        if (op->decls[f].type == GDEFSTOR_FIELD_DECIMAL) {
          snprintf(scale, sizeof scale, " %d", op->decls[f].scale);
        }
        personal[0] = '\0';
        if (op->decls[f].personal && op->decls[f].subject.n > 0) {
          snprintf(personal, sizeof personal, " personal:%.*s",
              (int)op->decls[f].subject.n, op->decls[f].subject.p);
        } else if (op->decls[f].personal) {
          snprintf(personal, sizeof personal, " personal");
        }
        if (!targets_word(&op->decls[f], to, sizeof to)) {
          rc = GDEFCORE_ERR_LIMIT;
          break;
        }
        fn = snprintf(flag, sizeof flag, "%s%s%s%s%s%s%s%s%s", word, personal,
            tw != NULL ? " " : "", tw != NULL ? tw : "", scale, to,
            op->decls[f].indexed ? " indexed" : "",
            op->decls[f].translatable ? " translatable" : "",
            op->decls[f].per_language ? " per-language" : "");
        if (fn <= 0 || (size_t)fn >= sizeof flag) {
          rc = GDEFCORE_ERR_LIMIT;
          break;
        }
        rc = constraint_suffix(alloc, &op->decls[f], &suffix, &suffix_len);
        if (rc != GDEFCORE_OK) {
          break;
        }
        kn = snprintf(path, sizeof path, "type/%.*s/field/%.*s",
            (int)op->machine.n, op->machine.p, (int)op->decls[f].name.n,
            op->decls[f].name.p);
        if (kn <= 0 || (size_t)kn >= sizeof path) {
          gcu_allocator_free(alloc, suffix);
          rc = GDEFCORE_ERR_LIMIT;
          break;
        }
        if (suffix_len == 0) {
          rc = patch_add(alloc, &files, &count, path, flag, (size_t)fn);
        } else {
          char * both = (char *)gcu_allocator_malloc(
              alloc, (size_t)fn + suffix_len);
          if (both == NULL) {
            gcu_allocator_free(alloc, suffix);
            rc = GDEFCORE_ERR_OOM;
            break;
          }
          memcpy(both, flag, (size_t)fn);
          memcpy(both + fn, suffix, suffix_len);
          rc = patch_add(alloc, &files, &count, path, both,
              (size_t)fn + suffix_len);
          gcu_allocator_free(alloc, both);
        }
        gcu_allocator_free(alloc, suffix);
      }
      continue;
    }
    if (op->kind == GDEFCORE_OP_ENABLE || op->kind == GDEFCORE_OP_DISABLE) {
      const char * word =
          op->kind == GDEFCORE_OP_ENABLE ? "enable" : "disable";
      kn = snprintf(path, sizeof path, "module/%.*s/op", (int)op->machine.n,
          op->machine.p);
      if (kn <= 0 || (size_t)kn >= sizeof path) {
        rc = GDEFCORE_ERR_LIMIT;
        break;
      }
      rc = patch_add(alloc, &files, &count, path, word, strlen(word));
      continue;
    }
    kn = snprintf(path, sizeof path, "entity/%.*s/type", (int)op->id.n, op->id.p);
    if (kn <= 0 || (size_t)kn >= sizeof path) {
      rc = GDEFCORE_ERR_LIMIT;
      break;
    }
    rc = patch_add(alloc, &files, &count, path, op->type_name.p, op->type_name.n);
    if (rc != GDEFCORE_OK) {
      break;
    }
    if (!u64_put(op->base_seq, base, sizeof base, &bn)) {
      rc = GDEFCORE_ERR_LIMIT;
      break;
    }
    kn = snprintf(path, sizeof path, "entity/%.*s/base", (int)op->id.n, op->id.p);
    if (kn <= 0 || (size_t)kn >= sizeof path) {
      rc = GDEFCORE_ERR_LIMIT;
      break;
    }
    rc = patch_add(alloc, &files, &count, path, base, bn);
    if (rc != GDEFCORE_OK) {
      break;
    }
    if (op->have_ver) {
      /* The version the op was staged against: a patch made against a
       * version the entity has since left is a conflict, as a stale base
       * sequence is. */
      char ver[32];
      size_t vn = 0;
      if (!u64_put(op->base_ver, ver, sizeof ver, &vn)) {
        rc = GDEFCORE_ERR_LIMIT;
        break;
      }
      kn = snprintf(path, sizeof path, "entity/%.*s/ver", (int)op->id.n,
          op->id.p);
      if (kn <= 0 || (size_t)kn >= sizeof path) {
        rc = GDEFCORE_ERR_LIMIT;
        break;
      }
      rc = patch_add(alloc, &files, &count, path, ver, vn);
      if (rc != GDEFCORE_OK) {
        break;
      }
    }
    if (op->kind == GDEFCORE_OP_REVERT) {
      /* A revert names the revision it copies. */
      char target[32];
      size_t tn = 0;
      if (!u64_put(op->target_seq, target, sizeof target, &tn)) {
        rc = GDEFCORE_ERR_LIMIT;
        break;
      }
      kn = snprintf(path, sizeof path, "entity/%.*s/target", (int)op->id.n,
          op->id.p);
      if (kn <= 0 || (size_t)kn >= sizeof path) {
        rc = GDEFCORE_ERR_LIMIT;
        break;
      }
      rc = patch_add(alloc, &files, &count, path, target, tn);
      if (rc != GDEFCORE_OK) {
        break;
      }
    }
    kn = snprintf(path, sizeof path, "entity/%.*s/op", (int)op->id.n, op->id.p);
    if (kn <= 0 || (size_t)kn >= sizeof path) {
      rc = GDEFCORE_ERR_LIMIT;
      break;
    }
    if (op->kind == GDEFCORE_OP_CLEAR) {
      rc = patch_add(alloc, &files, &count, path, "clear", 5);
    } else if (op->kind == GDEFCORE_OP_UNPUBLISH) {
      rc = patch_add(alloc, &files, &count, path, "unpublish", 9);
    } else {
      const char * word = "save";
      size_t word_n = 4;
      size_t li;
      if (op->kind == GDEFCORE_OP_DRAFT) {
        word = "draft";
        word_n = 5;
      } else if (op->kind == GDEFCORE_OP_PUBLISH) {
        word = "publish";
        word_n = 7;
      } else if (op->kind == GDEFCORE_OP_REVERT) {
        word = "revert";
        word_n = 6;
      }
      rc = patch_add(alloc, &files, &count, path, word, word_n);
      size_t fi;
      size_t vi;
      if (rc == GDEFCORE_OK) {
        rc = layer_files(changeset, op, &files, &count);
      }
      for (li = 0; rc == GDEFCORE_OK && li < op->staged.nlangs; li++) {
        for (fi = 0; rc == GDEFCORE_OK && fi < op->staged.langs[li].nfields;
             fi++) {
          for (vi = 0; rc == GDEFCORE_OK &&
                       vi < op->staged.langs[li].fields[fi].nvals;
               vi++) {
            char index[32];
            size_t in = 0;
            if (!u64_put(vi, index, sizeof index, &in)) {
              rc = GDEFCORE_ERR_LIMIT;
              break;
            }
            kn = snprintf(path, sizeof path, "entity/%.*s/lang/%.*s/%.*s/%s",
                (int)op->id.n, op->id.p,
                (int)op->staged.langs[li].lang.n, op->staged.langs[li].lang.p,
                (int)op->staged.langs[li].fields[fi].name.n,
                op->staged.langs[li].fields[fi].name.p, index);
            if (kn <= 0 || (size_t)kn >= sizeof path) {
              rc = GDEFCORE_ERR_LIMIT;
              break;
            }
            rc = patch_add(alloc, &files, &count, path,
                op->staged.langs[li].fields[fi].vals[vi].p,
                op->staged.langs[li].fields[fi].vals[vi].n);
            if (rc == GDEFCORE_OK) {
              rc = subject_file(changeset, op, &op->staged.langs[li],
                  &op->staged.langs[li].fields[fi], vi, index, &files, &count);
            }
          }
        }
      }
    }
  }
  if (rc != GDEFCORE_OK) {
    gdefcore_patch_free(changeset->catalog, files, count);
    return rc;
  }
  if (count > 1) {
    qsort(files, count, sizeof *files, cmp_patch);
  }
  *out_files = files;
  *out_count = count;
  return GDEFCORE_OK;
}

static const GDEFCORE_Patch * find_file(const GDEFCORE_Patch * files, size_t count,
    const char * path) {
  size_t i;
  size_t n = strlen(path);
  for (i = 0; i < count; i++) {
    if (span_eq(files[i].path, files[i].path_len, path, n)) {
      return &files[i];
    }
  }
  return NULL;
}

static const char * span_chr(const char * s, size_t n, char c) {
  size_t i;
  for (i = 0; i < n; i++) {
    if (s[i] == c) {
      return s + i;
    }
  }
  return NULL;
}

static const char * span_find(const char * s, size_t n, const char * w,
    size_t wn) {
  size_t i;
  for (i = 0; wn > 0 && i + wn <= n; i++) {
    if (memcmp(s + i, w, wn) == 0) {
      return s + i;
    }
  }
  return NULL;
}

static const char * span_rchr(const char * s, size_t n, char c) {
  size_t i = n;
  while (i > 0) {
    i -= 1;
    if (s[i] == c) {
      return s + i;
    }
  }
  return NULL;
}

static int entity_canon(const char * path, size_t path_len, char * canon,
    const char ** tail, size_t * tail_len) {
  size_t slash = 0;
  size_t n;
  if (path == NULL || path_len < 8 || memcmp(path, "entity/", 7) != 0) {
    return 0;
  }
  n = path_len - 7;
  while (slash < n && path[7 + slash] != '/') {
    slash += 1;
  }
  if (slash == 0 || slash >= n) {
    return 0;
  }
  if (gdefcore_id_canonical(path + 7, slash, canon) != GDEFCORE_OK) {
    return 0;
  }
  *tail = path + 7 + slash;
  *tail_len = n - slash;
  return 1;
}

static const GDEFCORE_Patch * find_entity_tail(const GDEFCORE_Patch * files,
    size_t count, const char * canon, const char * tail, size_t tail_len) {
  size_t i;
  for (i = 0; i < count; i++) {
    char got[GDEFCORE_PUBLIC_ID_LEN + 1];
    const char * file_tail;
    size_t file_tail_len;
    if (!entity_canon(files[i].path, files[i].path_len, got, &file_tail,
            &file_tail_len)) {
      continue;
    }
    if (memcmp(got, canon, GDEFCORE_PUBLIC_ID_LEN) != 0) {
      continue;
    }
    if (file_tail_len == tail_len && memcmp(file_tail, tail, tail_len) == 0) {
      return &files[i];
    }
  }
  return NULL;
}

static int lang_tail(const char * tail, size_t tail_len, const char ** lang,
    size_t * lang_len, const char ** field, size_t * field_len,
    const char ** index, size_t * index_len) {
  const char * slash;
  const char * rest;
  const char * last;
  size_t rest_n;
  if (tail == NULL || tail_len < 7 || memcmp(tail, "/lang/", 6) != 0) {
    return 0;
  }
  slash = span_chr(tail + 6, tail_len - 6, '/');
  if (slash == NULL || slash == tail + 6) {
    return 0;
  }
  *lang = tail + 6;
  *lang_len = (size_t)(slash - (tail + 6));
  rest = slash + 1;
  rest_n = (size_t)((tail + tail_len) - rest);
  last = span_rchr(rest, rest_n, '/');
  if (last == NULL || last == rest) {
    return 0;
  }
  *field = rest;
  *field_len = (size_t)(last - rest);
  *index = last + 1;
  *index_len = (size_t)((rest + rest_n) - (last + 1));
  return *field_len > 0 && *index_len > 0 && *lang_len > 0;
}

/* The language a patch path of an entity names: `/lang/<lang>/<field>/<n>`
 * or `/empty/<lang>/<field>` or `/clear/<lang>/<field>`. Returns 0 for any
 * other path. */
static int patch_lang(const char * tail, size_t tail_len, const char ** lang,
    size_t * lang_len, const char ** field, size_t * field_len) {
  const char * slash;
  if (tail_len > 7 && (memcmp(tail, "/empty/", 7) == 0 ||
                          memcmp(tail, "/clear/", 7) == 0)) {
    slash = span_chr(tail + 7, tail_len - 7, '/');
    if (slash == NULL || slash == tail + 7 || slash + 1 == tail + tail_len) {
      return 0;
    }
    *lang = tail + 7;
    *lang_len = (size_t)(slash - (tail + 7));
    *field = slash + 1;
    *field_len = (size_t)((tail + tail_len) - (slash + 1));
    return 1;
  }
  {
    const char * index;
    size_t index_len;
    return lang_tail(tail, tail_len, lang, lang_len, field, field_len, &index,
        &index_len);
  }
}

/* Whether @p file is a @p kind (`/empty/` or `/clear/`) file of entity
 * @p canon, and of which language and field. */
static int marker_file(const GDEFCORE_Patch * file, const char * canon,
    const char * kind, const char ** lang, size_t * lang_len, const char ** field,
    size_t * field_len) {
  char got[GDEFCORE_PUBLIC_ID_LEN + 1];
  const char * tail;
  size_t tail_len;
  return entity_canon(file->path, file->path_len, got, &tail, &tail_len) &&
         memcmp(got, canon, GDEFCORE_PUBLIC_ID_LEN) == 0 && tail_len > 7 &&
         memcmp(tail, kind, 7) == 0 &&
         patch_lang(tail, tail_len, lang, lang_len, field, field_len);
}

/* The values one language of a patch gives an entity. */
typedef struct Bunch {
  const char * name;
  size_t name_len;
  const char ** texts; /* cap of each, grown as the files name indexes */
  size_t * lens;
  uint64_t * ids;
  size_t cap;
  int has_ids;
  size_t nvals;
} Bunch;

/* Room in @p b for value @p n: 0 when there is no memory. */
static int bunch_room(const GDEFCORE_Allocator * alloc, Bunch * b, size_t n) {
  size_t cap = b->cap == 0 ? 8 : b->cap;
  const char ** texts;
  size_t * lens;
  uint64_t * ids;
  if (n < b->cap) {
    return 1;
  }
  while (cap <= n) {
    cap *= 2;
  }
  texts = (const char **)mem0(alloc, cap * sizeof *texts);
  lens = (size_t *)mem0(alloc, cap * sizeof *lens);
  ids = (uint64_t *)mem0(alloc, cap * sizeof *ids);
  if (texts == NULL || lens == NULL || ids == NULL) {
    gcu_allocator_free(alloc, (void *)texts);
    gcu_allocator_free(alloc, lens);
    gcu_allocator_free(alloc, ids);
    return 0;
  }
  if (b->cap > 0) {
    memcpy((void *)texts, b->texts, b->cap * sizeof *texts);
    memcpy(lens, b->lens, b->cap * sizeof *lens);
    memcpy(ids, b->ids, b->cap * sizeof *ids);
  }
  gcu_allocator_free(alloc, (void *)b->texts);
  gcu_allocator_free(alloc, b->lens);
  gcu_allocator_free(alloc, b->ids);
  b->texts = texts;
  b->lens = lens;
  b->ids = ids;
  b->cap = cap;
  return 1;
}

/* Stage language @p lang of the entity @p canon from the patch. */
static GDEFCORE_Result stage_parsed_lang(GDEFCORE_Changeset * cs,
    const GDEFCORE_Patch * files, size_t count, const char * canon,
    const GDEFCORE_Limits * cap, const char * lang, size_t lang_len) {
  GDEFCORE_Catalog * cat = cs->catalog;
  Bunch * bunch;
  GDEFCORE_Value values[64];
  const uint64_t * ids[64] = {0};
  size_t nb = 0;
  size_t g;
  Staging st;
  char spelled[GDEFCORE_LANGUAGE_TAG_SIZE];
  int loaded = 0;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (!gdefcore_lang_canon(lang, lang_len, spelled, NULL)) {
    return GDEFCORE_ERR_CORRUPT;
  }
  bunch = (Bunch *)mem0(cat->alloc, 64 * sizeof *bunch);
  if (bunch == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  /* The record's type first: it says how many values a field may be given. */
  rc = staging_load(cat, canon, &st);
  loaded = rc == GDEFCORE_OK;
  for (g = 0; rc == GDEFCORE_OK && g < count; g++) {
    char other_id[GDEFCORE_PUBLIC_ID_LEN + 1];
    const char * tail;
    size_t tail_len;
    const char * other_lang;
    size_t other_lang_len;
    const char * field;
    size_t field_len;
    const char * index;
    size_t index_len;
    uint64_t n = 0;
    size_t slot;
    if (!entity_canon(files[g].path, files[g].path_len, other_id, &tail,
            &tail_len) ||
        memcmp(other_id, canon, GDEFCORE_PUBLIC_ID_LEN) != 0 ||
        !lang_tail(tail, tail_len, &other_lang, &other_lang_len, &field,
            &field_len, &index, &index_len) ||
        other_lang_len != lang_len ||
        memcmp(other_lang, lang, lang_len) != 0) {
      continue;
    }
    for (slot = 0; slot < nb; slot++) {
      if (bunch[slot].name_len == field_len &&
          memcmp(bunch[slot].name, field, field_len) == 0) {
        break;
      }
    }
    if (slot == nb) {
      if (nb >= 64 || nb >= cap->max_fields) {
        rc = GDEFCORE_ERR_LIMIT;
        break;
      }
      bunch[nb].name = field;
      bunch[nb].name_len = field_len;
      nb += 1;
    }
    {
      /* The caller's limit, or the access kernel's own for a role's grants. */
      size_t most = cap->max_values;
      if (field_values_max(cat, st.look.type, st.look.type_len, field,
              field_len) > cat->limits.max_values) {
        most = field_values_max(cat, st.look.type, st.look.type_len, field,
            field_len);
      }
      /* Each value is a file and the indexes have no gap, so one at or past
       * the number of files is no patch. It also keeps the room made for the
       * list (bunch_room()) within what is held already, whatever the
       * caller's limit is. */
      if (most > count) {
        most = count;
      }
      if (!u64_get(index, index_len, &n) || n >= most ||
          (n < bunch[slot].cap && bunch[slot].texts[n] != NULL)) {
        rc = GDEFCORE_ERR_CORRUPT;
        break;
      }
      if (!bunch_room(cat->alloc, &bunch[slot], (size_t)n)) {
        rc = GDEFCORE_ERR_OOM;
        break;
      }
    }
    bunch[slot].texts[n] = (const char *)files[g].bytes;
    bunch[slot].lens[n] = files[g].len;
    if (n + 1 > bunch[slot].nvals) {
      bunch[slot].nvals = (size_t)n + 1;
    }
    {
      char item[512];
      int kn = snprintf(item, sizeof item, "/item/%.*s/%.*s/%.*s",
          (int)lang_len, lang, (int)field_len, field, (int)index_len, index);
      const GDEFCORE_Patch * named =
          kn <= 0 || (size_t)kn >= sizeof item
              ? NULL
              : find_entity_tail(files, count, canon, item, (size_t)kn);
      if (named != NULL) {
        if (!u64_get((const char *)named->bytes, named->len,
                &bunch[slot].ids[n])) {
          rc = GDEFCORE_ERR_CORRUPT;
        }
        bunch[slot].has_ids = 1;
      }
    }
  }
  /* A per-language list that is empty is a flat value of no texts, or, a
   * group's, a list set on the language once its values are staged. */
  for (g = 0; rc == GDEFCORE_OK && g < count; g++) {
    const GDEFCORE_Decl * d;
    const char * other_lang;
    size_t other_lang_len;
    const char * field;
    size_t field_len;
    size_t slot;
    if (!marker_file(&files[g], canon, "/empty/", &other_lang, &other_lang_len, &field,
            &field_len) ||
        !span_eq(other_lang, other_lang_len, lang, lang_len)) {
      continue;
    }
    d = gdefcore_ent_decl_at(st.decls, st.ndecls, field, field_len);
    if (d == NULL) {
      rc = GDEFCORE_ERR_CORRUPT;
      break;
    }
    if (d->type == GDEFSTOR_FIELD_GROUP) {
      continue;
    }
    for (slot = 0; slot < nb; slot++) {
      if (bunch[slot].name_len == field_len &&
          memcmp(bunch[slot].name, field, field_len) == 0) {
        break;
      }
    }
    if (slot < nb) {
      rc = GDEFCORE_ERR_CORRUPT;
    } else if (nb >= 64 || nb >= cap->max_fields) {
      rc = GDEFCORE_ERR_LIMIT;
    } else {
      bunch[nb].name = field;
      bunch[nb].name_len = field_len;
      /* No values, so no items to name: a translation's list still says
       * which it means. */
      bunch[nb].has_ids = d->translatable && d->many;
      nb += 1;
    }
  }
  for (g = 0; rc == GDEFCORE_OK && g < nb; g++) {
    size_t v;
    for (v = 0; v < bunch[g].nvals; v++) {
      if (bunch[g].texts[v] == NULL) {
        rc = GDEFCORE_ERR_CORRUPT;
        break;
      }
    }
    memset(&values[g], 0, sizeof values[g]);
    values[g].size = sizeof values[g];
    values[g].field = bunch[g].name;
    values[g].field_len = bunch[g].name_len;
    values[g].texts = (const char * const *)bunch[g].texts;
    values[g].text_lens = bunch[g].lens;
    values[g].count = bunch[g].nvals;
    ids[g] = bunch[g].has_ids ? bunch[g].ids : NULL;
  }
  if (rc == GDEFCORE_OK) {
    rc = stage_values(cs, canon, GDEFCORE_PUBLIC_ID_LEN, lang, lang_len,
        values, nb, ids, 0);
  }
  /* The language is staged, also when the patch gives it no value. */
  if (rc == GDEFCORE_OK) {
    GDEFCORE_Op * op = find_op_id(cs, canon, GDEFCORE_PUBLIC_ID_LEN);
    GDEFCORE_Lang * l = NULL;
    size_t i;
    for (i = 0; op != NULL && i < op->staged.nlangs; i++) {
      if (span_eq(op->staged.langs[i].lang.p, op->staged.langs[i].lang.n,
              spelled, lang_len)) {
        l = &op->staged.langs[i];
      }
    }
    if (op == NULL) {
      rc = GDEFCORE_ERR_INTERNAL;
    } else if (l == NULL) {
      l = doc_lang_reset(cat, &op->staged, spelled, lang_len);
      rc = l == NULL ? GDEFCORE_ERR_OOM : GDEFCORE_OK;
    }
    for (g = 0; rc == GDEFCORE_OK && g < count; g++) {
      const GDEFCORE_Decl * d;
      const char * other_lang;
      size_t other_lang_len;
      const char * field;
      size_t field_len;
      size_t k;
      if (!marker_file(&files[g], canon, "/clear/", &other_lang,
              &other_lang_len, &field, &field_len) ||
          !span_eq(other_lang, other_lang_len, lang, lang_len)) {
        continue;
      }
      d = gdefcore_ent_decl_at(st.decls, st.ndecls, field, field_len);
      if (d == NULL) {
        rc = GDEFCORE_ERR_CORRUPT;
      } else if (d->type == GDEFSTOR_FIELD_GROUP) {
        /* The language holds no group item: the lists it does have are set
         * again below. */
        gdefcore_tree_free(l->groups);
        l->groups = NULL;
      } else {
        for (k = 0; k < l->nfields; k++) {
          if (span_eq(l->fields[k].name.p, l->fields[k].name.n, field,
                  field_len)) {
            gdefcore_ent_vals_clear(cat->alloc, &l->fields[k]);
            text_clear(cat->alloc, &l->fields[k].name);
            memmove(&l->fields[k], &l->fields[k + 1],
                (l->nfields - k - 1) * sizeof *l->fields);
            l->nfields -= 1;
            break;
          }
        }
      }
    }
    for (g = 0; rc == GDEFCORE_OK && g < count; g++) {
      const GDEFCORE_Decl * d;
      const char * other_lang;
      size_t other_lang_len;
      const char * field;
      size_t field_len;
      if (!marker_file(&files[g], canon, "/empty/", &other_lang, &other_lang_len, &field,
              &field_len) ||
          !span_eq(other_lang, other_lang_len, lang, lang_len)) {
        continue;
      }
      d = gdefcore_ent_decl_at(st.decls, st.ndecls, field, field_len);
      if (d == NULL || d->type != GDEFSTOR_FIELD_GROUP) {
        continue;
      }
      if (l->groups == NULL) {
        rc = gdefcore_ent_tree_new(cat->alloc, &l->groups);
      }
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_tree_set_list(l->groups, 0, field, field_len);
      }
    }
  }
  if (loaded) {
    staging_free(cat, &st);
  }
  for (g = 0; g < 64; g++) {
    gcu_allocator_free(cat->alloc, (void *)bunch[g].texts);
    gcu_allocator_free(cat->alloc, bunch[g].lens);
    gcu_allocator_free(cat->alloc, bunch[g].ids);
  }
  gcu_allocator_free(cat->alloc, bunch);
  return rc;
}

/* The language tags a patch spells for one entity, each once. */
typedef struct Spelling {
  char raw[GDEFCORE_LANGUAGE_TAG_SIZE];
  char canon[GDEFCORE_LANGUAGE_TAG_SIZE];
} Spelling;

typedef struct Spellings {
  Spelling * v;
  size_t n;
  size_t cap;
} Spellings;

static GDEFCORE_Result spelling_add(Spellings * s, const char * tag,
    size_t len) {
  char canon[GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t i;
  if (!gdefcore_lang_canon(tag, len, canon, NULL)) {
    return GDEFCORE_ERR_CORRUPT;
  }
  for (i = 0; i < s->n; i++) {
    if (strcmp(s->v[i].canon, canon) == 0) {
      /* One language, two spellings: which file speaks for it? */
      return strlen(s->v[i].raw) == len && memcmp(s->v[i].raw, tag, len) == 0
                 ? GDEFCORE_OK
                 : GDEFCORE_ERR_CORRUPT;
    }
  }
  if (s->n == s->cap) {
    return GDEFCORE_ERR_LIMIT;
  }
  memcpy(s->v[s->n].raw, tag, len);
  s->v[s->n].raw[len] = '\0';
  memcpy(s->v[s->n].canon, canon, len + 1);
  s->n += 1;
  return GDEFCORE_OK;
}

static GDEFCORE_Result one_spelling(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Patch * files, size_t count, const char * canon,
    const GDEFCORE_Patch * source, size_t max_languages) {
  Spellings s = {NULL, 0, 0};
  GDEFCORE_Result rc = GDEFCORE_OK;
  size_t f;
  /* A patch names at most each language the entity ends with and each one it
   * clears, and never more than one for each of its files and the source. */
  s.cap = count + 1;
  if (max_languages < s.cap / 2) {
    s.cap = 2 * max_languages;
  }
  s.v = (Spelling *)mem0(alloc, (s.cap == 0 ? 1 : s.cap) * sizeof *s.v);
  if (s.v == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  if (source != NULL) {
    rc = spelling_add(&s, (const char *)source->bytes, source->len);
  }
  for (f = 0; rc == GDEFCORE_OK && f < count; f++) {
    char got[GDEFCORE_PUBLIC_ID_LEN + 1];
    const char * tail;
    size_t tail_len;
    const char * lang;
    size_t lang_len;
    const char * field;
    size_t field_len;
    if (!entity_canon(files[f].path, files[f].path_len, got, &tail,
            &tail_len) ||
        memcmp(got, canon, GDEFCORE_PUBLIC_ID_LEN) != 0) {
      continue;
    }
    if (tail_len > 6 && memcmp(tail, "/item/", 6) == 0) {
      const char * slash = span_chr(tail + 6, tail_len - 6, '/');
      if (slash != NULL) {
        rc = spelling_add(&s, tail + 6, (size_t)(slash - (tail + 6)));
      }
    } else if (patch_lang(tail, tail_len, &lang, &lang_len, &field,
                   &field_len)) {
      rc = spelling_add(&s, lang, lang_len);
    }
  }
  gcu_allocator_free(alloc, s.v);
  return rc;
}

static GDEFCORE_Result stage_parsed_saves(GDEFCORE_Changeset * cs,
    const GDEFCORE_Patch * files, size_t count, const char * canon,
    const GDEFCORE_Limits * cap) {
  const GDEFCORE_Patch * source =
      find_entity_tail(files, count, canon, "/source", 7);
  GDEFCORE_Result rc;
  size_t f;
  rc = one_spelling(cs->catalog->alloc, files, count, canon, source,
      cap->max_languages);
  /* The source's first: a new record's source is the first language staged. */
  if (rc == GDEFCORE_OK && source != NULL) {
    rc = stage_parsed_lang(cs, files, count, canon, cap,
        (const char *)source->bytes, source->len);
  }
  for (f = 0; rc == GDEFCORE_OK && f < count; f++) {
    char got[GDEFCORE_PUBLIC_ID_LEN + 1];
    const char * tail;
    size_t tail_len;
    const char * lang;
    size_t lang_len;
    const char * field;
    size_t field_len;
    size_t g;
    int seen = 0;
    if (!entity_canon(files[f].path, files[f].path_len, got, &tail, &tail_len) ||
        memcmp(got, canon, GDEFCORE_PUBLIC_ID_LEN) != 0 ||
        !((tail_len >= 6 && memcmp(tail, "/lang/", 6) == 0) ||
            (tail_len >= 7 && (memcmp(tail, "/empty/", 7) == 0 ||
                                  memcmp(tail, "/clear/", 7) == 0)))) {
      continue;
    }
    if (!patch_lang(tail, tail_len, &lang, &lang_len, &field, &field_len)) {
      return GDEFCORE_ERR_CORRUPT;
    }
    if (source != NULL &&
        span_eq((const char *)source->bytes, source->len, lang, lang_len)) {
      continue;
    }
    for (g = 0; !seen && g < f; g++) {
      const char * earlier;
      size_t earlier_len;
      seen = entity_canon(files[g].path, files[g].path_len, got, &tail,
                 &tail_len) &&
             memcmp(got, canon, GDEFCORE_PUBLIC_ID_LEN) == 0 &&
             patch_lang(tail, tail_len, &earlier, &earlier_len, &field,
                 &field_len) &&
             span_eq(earlier, earlier_len, lang, lang_len);
    }
    if (!seen) {
      rc = stage_parsed_lang(cs, files, count, canon, cap, lang, lang_len);
    }
  }
  return rc;
}

/* A patch's field path: names joined by `.`, no deeper than a type may be. */
static GDEFCORE_Result field_path_check(const char * path, size_t n) {
  size_t start = 0;
  size_t parts = 0;
  size_t i;
  for (i = 0; i <= n; i++) {
    if (i == n || path[i] == '.') {
      if (!field_name_ok(path + start, i - start)) {
        return GDEFCORE_ERR_CORRUPT;
      }
      parts += 1;
      if (parts > GDEFSTOR_MODEL_MAX_DEPTH + 1) {
        return GDEFCORE_ERR_LIMIT;
      }
      start = i + 1;
    }
  }
  return GDEFCORE_OK;
}

/* The fields a patch's field files gave, each named by its path, with what
 * they own. */
static void patch_fields_free(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Field * fields, size_t count) {
  size_t i;
  for (i = 0; i < count; i++) {
    gcu_allocator_free(alloc, (void *)fields[i].pattern);
    gcu_allocator_free(alloc, (void *)fields[i].targets);
  }
  gcu_allocator_free(alloc, fields);
}

/* What a field line's `to:` holds, one past the limit so that the definition
 * is the one to refuse it. @ref names comes first: freeing it frees both. */
typedef struct PatchTargets {
  const char * names[GDEFSTOR_FIELD_MAX_TARGETS + 1];
  size_t lens[GDEFSTOR_FIELD_MAX_TARGETS + 1];
} PatchTargets;

/* Take a trailing ` to:<type>,<type>` off a field line into @p field, whose
 * target names are borrowed from the line. */
static GDEFCORE_Result strip_targets(const GDEFCORE_Allocator * alloc,
    const uint8_t * body, size_t * len, GDEFCORE_Field * field) {
  const char * list;
  PatchTargets * block;
  size_t at = *len;
  size_t n;
  size_t count = 1;
  size_t start = 0;
  size_t i;
  size_t k = 0;
  while (at > 0 && body[at - 1] != ' ') {
    at -= 1;
  }
  if (at == 0 || *len - at < 3 || memcmp(body + at, "to:", 3) != 0) {
    return GDEFCORE_OK;
  }
  list = (const char *)body + at + 3;
  n = *len - at - 3;
  for (i = 0; i < n; i++) {
    count += list[i] == ',' ? 1u : 0u;
  }
  if (count > GDEFSTOR_FIELD_MAX_TARGETS + 1) {
    return GDEFCORE_ERR_LIMIT;
  }
  block = (PatchTargets *)mem0(alloc, sizeof *block);
  if (block == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; i <= n; i++) {
    if (i < n && list[i] != ',') {
      continue;
    }
    if (!machine_ok(list + start, i - start)) {
      gcu_allocator_free(alloc, block);
      return GDEFCORE_ERR_CORRUPT;
    }
    block->names[k] = list + start;
    block->lens[k] = i - start;
    k += 1;
    start = i + 1;
  }
  field->targets = block->names;
  field->target_lens = block->lens;
  field->target_count = count;
  *len = at - 1;
  return GDEFCORE_OK;
}

/* The field tree of @p flat, in whatever order its paths came: each level's
 * fields together, the root group's first. A field whose group has no line of
 * its own is ::GDEFCORE_ERR_CORRUPT; what a group may be and hold is the
 * definition's to check. The names of @p out are the fields' own. */
static GDEFCORE_Result patch_fields_nest(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Field * flat, size_t count, GDEFCORE_Field ** out,
    size_t * out_roots) {
  GDEFCORE_Field * tree;
  size_t * up;
  size_t * order;
  size_t placed = 0;
  size_t roots = 0;
  size_t i;
  size_t j;
  GDEFCORE_Result rc = GDEFCORE_OK;
  *out = NULL;
  *out_roots = 0;
  if (count == 0) {
    return GDEFCORE_OK;
  }
  tree = (GDEFCORE_Field *)mem0(alloc, count * sizeof *tree);
  up = (size_t *)mem(alloc, count * sizeof *up);
  order = (size_t *)mem(alloc, count * sizeof *order);
  if (tree == NULL || up == NULL || order == NULL) {
    rc = GDEFCORE_ERR_OOM;
  }
  for (i = 0; rc == GDEFCORE_OK && i < count; i++) {
    size_t dot = flat[i].name_len;
    while (dot > 0 && flat[i].name[dot - 1] != '.') {
      dot -= 1;
    }
    up[i] = SIZE_MAX;
    if (dot == 0) {
      order[placed++] = i;
      roots += 1;
      continue;
    }
    for (j = 0; j < count; j++) {
      if (flat[j].type == GDEFSTOR_FIELD_GROUP &&
          span_eq(flat[j].name, flat[j].name_len, flat[i].name, dot - 1)) {
        up[i] = j;
        break;
      }
    }
    if (up[i] == SIZE_MAX) {
      rc = GDEFCORE_ERR_CORRUPT;
    }
  }
  /* Breadth first, so that one group's fields are next to each other. */
  for (i = 0; rc == GDEFCORE_OK && i < placed; i++) {
    const GDEFCORE_Field * f = &flat[order[i]];
    size_t dot = f->name_len;
    size_t first = placed;
    while (dot > 0 && f->name[dot - 1] != '.') {
      dot -= 1;
    }
    tree[i] = *f;
    tree[i].name = f->name + dot;
    tree[i].name_len = f->name_len - dot;
    if (f->type != GDEFSTOR_FIELD_GROUP) {
      continue;
    }
    for (j = 0; j < count; j++) {
      if (up[j] == order[i]) {
        order[placed++] = j;
      }
    }
    if (placed > first) {
      tree[i].children = &tree[first];
      tree[i].child_count = placed - first;
    }
  }
  gcu_allocator_free(alloc, up);
  gcu_allocator_free(alloc, order);
  if (rc != GDEFCORE_OK) {
    gcu_allocator_free(alloc, tree);
    return rc;
  }
  *out = tree;
  *out_roots = roots;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_changeset_parse(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Patch * files, size_t count, const GDEFCORE_Limits * limits,
    GDEFCORE_Changeset ** out_changeset) {
  GDEFCORE_Limits cap;
  GDEFCORE_Changeset * cs = NULL;
  const GDEFCORE_Patch * format;
  size_t total = 0;
  size_t i;
  GDEFCORE_Result rc;
  uint64_t epoch = 0;
  if (catalog == NULL || out_changeset == NULL || (files == NULL && count != 0)) {
    return GDEFCORE_ERR_INVALID;
  }
  if (limits == NULL) {
    limits_fill(&cap);
  } else {
    cap = *limits;
  }
  if (count > cap.max_patch_files) {
    return GDEFCORE_ERR_LIMIT;
  }
  for (i = 0; i < count; i++) {
    if (files[i].size != sizeof(GDEFCORE_Patch) || files[i].path == NULL ||
        (files[i].bytes == NULL && files[i].len != 0)) {
      return GDEFCORE_ERR_INVALID;
    }
    if (files[i].path_len > cap.max_patch_path ||
        files[i].len > cap.max_patch_file ||
        total > cap.max_patch_total ||
        files[i].len > cap.max_patch_total - total) {
      return GDEFCORE_ERR_LIMIT;
    }
    total += files[i].len;
    if (!path_ok(files[i].path, files[i].path_len) ||
        !utf8_ok((const uint8_t *)files[i].path, files[i].path_len) ||
        !utf8_ok(files[i].bytes, files[i].len)) {
      return GDEFCORE_ERR_CORRUPT;
    }
    if (files[i].path_len >= 7 && memcmp(files[i].path, "entity/", 7) == 0) {
      const char * rest = files[i].path + 7;
      size_t rest_len = files[i].path_len - 7;
      size_t slash = 0;
      char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
      while (slash < rest_len && rest[slash] != '/') {
        slash += 1;
      }
      if (gdefcore_id_canonical(rest, slash, canon) != GDEFCORE_OK) {
        return GDEFCORE_ERR_INVALID;
      }
      if (slash >= rest_len) {
        return GDEFCORE_ERR_CORRUPT;
      }
      {
        const char * suffix = rest + slash;
        size_t suffix_len = rest_len - slash;
        int known = span_eq(suffix, suffix_len, "/type", 5) ||
                    span_eq(suffix, suffix_len, "/base", 5) ||
                    span_eq(suffix, suffix_len, "/op", 3) ||
                    span_eq(suffix, suffix_len, "/ver", 4) ||
                    span_eq(suffix, suffix_len, "/target", 7) ||
                    (suffix_len >= 6 && memcmp(suffix, "/lang/", 6) == 0) ||
                    (suffix_len >= 7 && memcmp(suffix, "/empty/", 7) == 0) ||
                    (suffix_len >= 7 && memcmp(suffix, "/clear/", 7) == 0) ||
                    (suffix_len >= 6 && memcmp(suffix, "/item/", 6) == 0) ||
                    span_eq(suffix, suffix_len, "/source", 7) ||
                    (suffix_len >= 9 && memcmp(suffix, "/subject/", 9) == 0);
        if (!known) {
          return GDEFCORE_ERR_CORRUPT;
        }
      }
    } else if (files[i].path_len >= 7 &&
               memcmp(files[i].path, "module/", 7) == 0) {
      const char * rest = files[i].path + 7;
      size_t rest_len = files[i].path_len - 7;
      size_t slash = 0;
      while (slash < rest_len && rest[slash] != '/') {
        slash += 1;
      }
      if (slash == 0 || slash >= rest_len || !module_name_ok(rest, slash) ||
          !span_eq(rest + slash, rest_len - slash, "/op", 3) ||
          (!span_eq((const char *)files[i].bytes, files[i].len, "enable", 6) &&
              !span_eq((const char *)files[i].bytes, files[i].len, "disable",
                  7))) {
        return GDEFCORE_ERR_CORRUPT;
      }
    } else if (!span_eq(files[i].path, files[i].path_len, "format", 6) &&
               !span_eq(files[i].path, files[i].path_len, "epoch", 5) &&
               !span_eq(files[i].path, files[i].path_len, "actor", 5) &&
               !(files[i].path_len >= 5 &&
                   memcmp(files[i].path, "type/", 5) == 0)) {
      return GDEFCORE_ERR_CORRUPT;
    }
  }
  format = find_file(files, count, "format");
  if (format == NULL ||
      !span_eq((const char *)format->bytes, format->len, "defiant-changeset/1",
          19)) {
    return GDEFCORE_ERR_FORMAT;
  }
  {
    const GDEFCORE_Patch * epoch_file = find_file(files, count, "epoch");
    if (epoch_file == NULL ||
        !u64_get((const char *)epoch_file->bytes, epoch_file->len, &epoch)) {
      return GDEFCORE_ERR_CORRUPT;
    }
  }
  rc = gdefcore_changeset_prepare(catalog, NULL, 0, &cs);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  cs->epoch = epoch;
  {
    const GDEFCORE_Patch * actor = find_file(files, count, "actor");
    char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
    if (actor != NULL) {
      if (gdefcore_id_canonical((const char *)actor->bytes, actor->len, canon) !=
          GDEFCORE_OK) {
        gdefcore_changeset_destroy(cs);
        return GDEFCORE_ERR_INVALID;
      }
      if (text_set(catalog->alloc, &cs->actor, canon, GDEFCORE_PUBLIC_ID_LEN) !=
          GDEFCORE_OK) {
        gdefcore_changeset_destroy(cs);
        return GDEFCORE_ERR_OOM;
      }
    }
  }
  for (i = 0; i < count; i++) {
    /*
     * `type/<name>/kind` says what a type is. `type/<name>/field/kind` is a
     * field that happens to be called kind: the name between the slashes has
     * no slash in it, which tells them apart.
     */
    if (files[i].path_len >= 5 && memcmp(files[i].path, "type/", 5) == 0 &&
        files[i].path_len >= 10 &&
        memcmp(files[i].path + files[i].path_len - 5, "/kind", 5) == 0 &&
        memchr(files[i].path + 5, '/', files[i].path_len - 10) == NULL) {
      const char * name = files[i].path + 5;
      size_t name_len = files[i].path_len - 10;
      int kind;
      GDEFCORE_Field * flat = NULL;
      size_t nfields = 0;
      size_t fields_cap = 0;
      size_t f;
      if (!machine_ok(name, name_len)) {
        gdefcore_changeset_destroy(cs);
        return GDEFCORE_ERR_CORRUPT;
      }
      if (span_eq((const char *)files[i].bytes, files[i].len, "content", 7)) {
        kind = GDEFCORE_TYPE_CONTENT;
      } else if (span_eq((const char *)files[i].bytes, files[i].len, "config",
                     6)) {
        kind = GDEFCORE_TYPE_CONFIG;
      } else if (span_eq((const char *)files[i].bytes, files[i].len,
                     "content subjects", 16)) {
        kind = GDEFCORE_TYPE_CONTENT | GDEFCORE_TYPE_SUBJECTS;
      } else if (span_eq((const char *)files[i].bytes, files[i].len,
                     "config subjects", 15)) {
        kind = GDEFCORE_TYPE_CONFIG | GDEFCORE_TYPE_SUBJECTS;
      } else {
        gdefcore_changeset_destroy(cs);
        return GDEFCORE_ERR_CORRUPT;
      }
      for (f = 0; f < count; f++) {
        char prefix[160];
        int kn = snprintf(prefix, sizeof prefix, "type/%.*s/field/",
            (int)name_len, name);
        if (kn <= 0) {
          gdefcore_changeset_destroy(cs);
          return GDEFCORE_ERR_LIMIT;
        }
        if (files[f].path_len > (size_t)kn &&
            memcmp(files[f].path, prefix, (size_t)kn) == 0) {
          const char * fname = files[f].path + kn;
          size_t flen = files[f].path_len - (size_t)kn;
          int required = 0;
          int many = 0;
          int personal = 0;
          int indexed = 0;
          int translatable = 0;
          int per_language = 0;
          int ftype = 0;
          int fscale = 0;
          const char * subject_at = NULL;
          size_t subject_len = 0;
          const uint8_t * body = files[f].bytes;
          size_t body_len = files[f].len;
          const uint8_t * pipe = NULL;
          size_t flag_len;
          GDEFCORE_Decl extra;
          rc = field_path_check(fname, flen);
          if (rc == GDEFCORE_OK && nfields >= cap.max_fields) {
            rc = GDEFCORE_ERR_LIMIT;
          }
          if (rc == GDEFCORE_OK && nfields == fields_cap) {
            size_t want = fields_cap == 0 ? 16 : fields_cap * 2;
            GDEFCORE_Field * grown = (GDEFCORE_Field *)gcu_allocator_realloc(
                catalog->alloc, flat, want * sizeof *grown);
            if (grown == NULL) {
              rc = GDEFCORE_ERR_OOM;
            } else {
              flat = grown;
              fields_cap = want;
            }
          }
          if (rc != GDEFCORE_OK) {
            patch_fields_free(catalog->alloc, flat, nfields);
            gdefcore_changeset_destroy(cs);
            return rc;
          }
          memset(&flat[nfields], 0, sizeof flat[nfields]);
          memset(&extra, 0, sizeof extra);
          pipe = memchr(body, '|', body_len);
          flag_len = pipe == NULL ? body_len : (size_t)(pipe - body);
          if (pipe != NULL) {
            GDEFCORE_Result crc = fill_constraints(catalog->alloc,
                (const char *)pipe + 1, body_len - flag_len - 1, &extra);
            if (crc != GDEFCORE_OK) {
              text_clear(catalog->alloc, &extra.pattern);
              patch_fields_free(catalog->alloc, flat, nfields);
              gdefcore_changeset_destroy(cs);
              return crc;
            }
          }
          body_len = flag_len;
          {
            /* Read back in the reverse of the order they are written. */
            size_t t;
            int scale = 0;
            per_language = strip_word(body, &body_len, "per-language");
            translatable = strip_word(body, &body_len, "translatable");
            indexed = strip_word(body, &body_len, "indexed");
            rc = strip_targets(catalog->alloc, body, &body_len,
                &flat[nfields]);
            if (rc != GDEFCORE_OK) {
              text_clear(catalog->alloc, &extra.pattern);
              patch_fields_free(catalog->alloc, flat, nfields);
              gdefcore_changeset_destroy(cs);
              return rc;
            }
            if (body_len > 2) {
              size_t sp = body_len;
              while (sp > 0 && body[sp - 1] >= '0' && body[sp - 1] <= '9') {
                sp -= 1;
              }
              if (sp < body_len && sp > 0 && body[sp - 1] == ' ' &&
                  body_len - sp <= 2) {
                size_t z;
                for (z = sp; z < body_len; z++) {
                  scale = scale * 10 + (body[z] - '0');
                }
                body_len = sp - 1;
                if (!strip_word(body, &body_len, "decimal")) {
                  text_clear(catalog->alloc, &extra.pattern);
                  patch_fields_free(catalog->alloc, flat, nfields + 1);
                  gdefcore_changeset_destroy(cs);
                  return GDEFCORE_ERR_CORRUPT;
                }
                ftype = GDEFSTOR_FIELD_DECIMAL;
                fscale = scale;
              }
            }
            for (t = GDEFSTOR_FIELD_INTEGER; ftype == 0 && t <= GDEFSTOR_FIELD_GROUP;
                 t++) {
              if (t != GDEFSTOR_FIELD_DECIMAL && strip_word(body, &body_len, kTypeWords[t])) {
                ftype = (int)t;
              }
            }
          }
          if (body_len >= 9 && memcmp(body + body_len - 9, " personal", 9) == 0) {
            personal = 1;
            body_len -= 9;
          } else {
            /* ` personal:<reference>` (story S7): the subject source. */
            size_t at = body_len;
            while (at > 0 && body[at - 1] != ' ') {
              at -= 1;
            }
            if (at > 0 && body_len - at > 9 &&
                memcmp(body + at, "personal:", 9) == 0) {
              if (!field_name_ok((const char *)body + at + 9,
                      body_len - at - 9)) {
                text_clear(catalog->alloc, &extra.pattern);
                patch_fields_free(catalog->alloc, flat, nfields + 1);
                gdefcore_changeset_destroy(cs);
                return GDEFCORE_ERR_CORRUPT;
              }
              personal = 1;
              subject_at = (const char *)body + at + 9;
              subject_len = body_len - at - 9;
              body_len = at - 1;
            }
          }
          if (span_eq((const char *)body, body_len, "required one", 12)) {
            required = 1;
          } else if (span_eq((const char *)body, body_len, "required many",
                         13)) {
            required = 1;
            many = 1;
          } else if (span_eq((const char *)body, body_len, "optional one", 12)) {
          } else if (span_eq((const char *)body, body_len, "optional many",
                         13)) {
            many = 1;
          } else {
            text_clear(catalog->alloc, &extra.pattern);
            patch_fields_free(catalog->alloc, flat, nfields + 1);
            gdefcore_changeset_destroy(cs);
            return GDEFCORE_ERR_CORRUPT;
          }
          flat[nfields].size = sizeof flat[nfields];
          flat[nfields].name = fname;
          flat[nfields].name_len = flen;
          flat[nfields].required = required;
          flat[nfields].many = many;
          flat[nfields].personal = personal;
          flat[nfields].min_len = extra.min_len;
          flat[nfields].max_len = extra.max_len;
          flat[nfields].has_range = extra.has_range;
          flat[nfields].range_min = extra.range_min;
          flat[nfields].range_max = extra.range_max;
          flat[nfields].pattern = extra.pattern.p;
          flat[nfields].pattern_len = extra.pattern.n;
          flat[nfields].type = ftype;
          flat[nfields].scale = fscale;
          flat[nfields].indexed = indexed;
          flat[nfields].translatable = translatable;
          flat[nfields].per_language = per_language;
          if (subject_at != NULL) {
            /* Borrowed from the patch file, which outlives the define. */
            flat[nfields].subject = subject_at;
            flat[nfields].subject_len = subject_len;
          }
          nfields += 1;
        }
      }
      {
        GDEFCORE_Field * tree = NULL;
        size_t roots = 0;
        rc = patch_fields_nest(catalog->alloc, flat, nfields, &tree, &roots);
        if (rc == GDEFCORE_OK) {
          rc = gdefcore_changeset_define(cs, name, name_len, kind, tree,
              roots);
        }
        gcu_allocator_free(catalog->alloc, tree);
      }
      patch_fields_free(catalog->alloc, flat, nfields);
      if (rc != GDEFCORE_OK) {
        gdefcore_changeset_destroy(cs);
        return rc;
      }
    }
  }
  for (i = 0; i < count; i++) {
    const char * rest;
    size_t slash = 0;
    int enable;
    if (files[i].path_len < 11 || memcmp(files[i].path, "module/", 7) != 0) {
      continue;
    }
    rest = files[i].path + 7;
    while (slash < files[i].path_len - 7 && rest[slash] != '/') {
      slash += 1;
    }
    enable = span_eq((const char *)files[i].bytes, files[i].len, "enable", 6);
    rc = gdefcore_changeset_stage_module(cs, rest, slash, enable);
    if (rc != GDEFCORE_OK) {
      gdefcore_changeset_destroy(cs);
      return rc;
    }
  }
  for (i = 0; i < count; i++) {
    char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
    const char * id;
    size_t id_len;
    const GDEFCORE_Patch * type_file;
    const GDEFCORE_Patch * base_file;
    const GDEFCORE_Patch * ver_file;
    GDEFCORE_EntLook look;
    GDEFCORE_Op * op = NULL;
    if (files[i].path_len < 12 || memcmp(files[i].path, "entity/", 7) != 0) {
      continue;
    }
    if (memcmp(files[i].path + files[i].path_len - 3, "/op", 3) != 0) {
      continue;
    }
    id = files[i].path + 7;
    id_len = files[i].path_len - 10;
    if (gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
      gdefcore_changeset_destroy(cs);
      return GDEFCORE_ERR_INVALID;
    }
    type_file = find_entity_tail(files, count, canon, "/type", 5);
    if (type_file == NULL) {
      gdefcore_changeset_destroy(cs);
      return GDEFCORE_ERR_CORRUPT;
    }
    rc = gdefcore_ent_lookup(catalog, canon, &look);
    if (rc != GDEFCORE_OK) {
      gdefcore_changeset_destroy(cs);
      return rc;
    }
    if (!span_eq((const char *)type_file->bytes, type_file->len, look.type,
            look.type_len)) {
      gdefcore_changeset_destroy(cs);
      return GDEFCORE_ERR_CORRUPT;
    }
    base_file = find_entity_tail(files, count, canon, "/base", 5);
    if (base_file == NULL) {
      gdefcore_changeset_destroy(cs);
      return GDEFCORE_ERR_CORRUPT;
    }
    if (span_eq((const char *)files[i].bytes, files[i].len, "clear", 5) ||
        span_eq((const char *)files[i].bytes, files[i].len, "unpublish", 9)) {
      /* No values: the op is staged by the public call, so it takes the same
       * checks, then the patch's own base and version are put back on it. */
      rc = span_eq((const char *)files[i].bytes, files[i].len, "clear", 5)
          ? gdefcore_entity_clear(cs, canon, GDEFCORE_PUBLIC_ID_LEN)
          : gdefcore_entity_unpublish(cs, canon, GDEFCORE_PUBLIC_ID_LEN);
      op = rc == GDEFCORE_OK ? find_op_id(cs, canon, GDEFCORE_PUBLIC_ID_LEN)
                             : NULL;
      if (op == NULL) {
        gdefcore_changeset_destroy(cs);
        return rc != GDEFCORE_OK ? rc : GDEFCORE_ERR_CORRUPT;
      }
    } else if (span_eq((const char *)files[i].bytes, files[i].len, "save", 4) ||
        span_eq((const char *)files[i].bytes, files[i].len, "draft", 5) ||
        span_eq((const char *)files[i].bytes, files[i].len, "publish", 7) ||
        span_eq((const char *)files[i].bytes, files[i].len, "revert", 6)) {
      int drafted = span_eq((const char *)files[i].bytes, files[i].len, "draft",
          5);
      int publishing =
          span_eq((const char *)files[i].bytes, files[i].len, "publish", 7);
      int reverting =
          span_eq((const char *)files[i].bytes, files[i].len, "revert", 6);
      cs->accept_sealed = 1;
      cs->unchecked = !span_eq((const char *)files[i].bytes, files[i].len,
          "save", 4);
      rc = stage_parsed_saves(cs, files, count, canon, &cap);
      cs->accept_sealed = 0;
      cs->unchecked = 0;
      if (rc != GDEFCORE_OK) {
        gdefcore_changeset_destroy(cs);
        return rc;
      }
      op = find_op_id(cs, canon, GDEFCORE_PUBLIC_ID_LEN);
      if (op == NULL) {
        gdefcore_changeset_destroy(cs);
        return GDEFCORE_ERR_CORRUPT;
      }
      if (drafted) {
        op->kind = GDEFCORE_OP_DRAFT;
      } else if (publishing) {
        op->kind = GDEFCORE_OP_PUBLISH;
      } else if (reverting) {
        /* A revert names the revision it copies. */
        const GDEFCORE_Patch * target_file =
            find_entity_tail(files, count, canon, "/target", 7);
        if (target_file == NULL ||
            !u64_get((const char *)target_file->bytes, target_file->len,
                &op->target_seq) ||
            op->target_seq == 0) {
          gdefcore_changeset_destroy(cs);
          return GDEFCORE_ERR_CORRUPT;
        }
        op->kind = GDEFCORE_OP_REVERT;
      }
    } else {
      gdefcore_changeset_destroy(cs);
      return GDEFCORE_ERR_CORRUPT;
    }
    if (!u64_get((const char *)base_file->bytes, base_file->len,
            &op->base_seq)) {
      gdefcore_changeset_destroy(cs);
      return GDEFCORE_ERR_CORRUPT;
    }
    ver_file = find_entity_tail(files, count, canon, "/ver", 4);
    if (ver_file != NULL &&
        !u64_get((const char *)ver_file->bytes, ver_file->len, &op->base_ver)) {
      gdefcore_changeset_destroy(cs);
      return GDEFCORE_ERR_CORRUPT;
    }
  }
  /* Whose each personal value is: a subject file names the value file of
   * the same language, field and index. A save of the patch opens the value
   * with that subject's key to index it, so a subject that is not the
   * value's is refused then. */
  for (i = 0; i < count; i++) {
    const char * at;
    size_t pre;
    char value_path[600];
    const GDEFCORE_Patch * value_file;
    int kn;
    if (files[i].path_len < 7 || memcmp(files[i].path, "entity/", 7) != 0) {
      continue;
    }
    at = files[i].path_len > 7 + GDEFCORE_PUBLIC_ID_LEN
             ? span_find(files[i].path, files[i].path_len, "/subject/", 9)
             : NULL;
    if (at == NULL) {
      continue;
    }
    pre = (size_t)(at - files[i].path);
    kn = snprintf(value_path, sizeof value_path, "%.*s/lang/%.*s", (int)pre,
        files[i].path, (int)(files[i].path_len - pre - 9), at + 9);
    value_file = kn > 0 && (size_t)kn < sizeof value_path
                     ? find_file(files, count, value_path)
                     : NULL;
    rc = value_file == NULL
             ? GDEFCORE_ERR_CORRUPT
             : note_add(cs, NULL, (const char *)value_file->bytes,
                   value_file->len, (const char *)files[i].bytes, files[i].len,
                   NULL);
    if (rc != GDEFCORE_OK) {
      gdefcore_changeset_destroy(cs);
      return rc == GDEFCORE_ERR_OOM ? rc : GDEFCORE_ERR_CORRUPT;
    }
  }
  *out_changeset = cs;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_entity_ids(GDEFCORE_Catalog * catalog,
    const char * type_name, size_t type_name_len, char *** out_ids,
    size_t * out_count) {
  if (catalog == NULL || type_name == NULL || type_name_len == 0 ||
      out_ids == NULL || out_count == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_ids = NULL;
  *out_count = 0;
  if (builtin_name(type_name, type_name_len) ||
      !machine_ok(type_name, type_name_len)) {
    return GDEFCORE_OK;
  }
  return gdefcore_ent_ids(catalog, type_name, type_name_len, out_ids, out_count);
}

void gdefcore_catalog_limits(const GDEFCORE_Catalog * catalog,
    GDEFCORE_Limits * out) {
  if (catalog == NULL || out == NULL) {
    return;
  }
  *out = catalog->limits;
}

GDEFCORE_Result gdefcore_entity_query_current(GDEFCORE_Catalog * catalog,
    const char * type_name, size_t type_name_len, const GDEFSTOR_Query * query,
    char *** out_ids, size_t * out_count, uint64_t * out_total) {
  GDEFSTOR_Query q;
  GDEFSTOR_Value no;
  GDEFSTOR_Value one;
  GDEFSTOR_QueryNode live;
  GDEFSTOR_QueryNode saved;
  GDEFSTOR_QueryNode both;
  const GDEFSTOR_QueryNode * kids[3];
  size_t nkids = 0;
  char tags[GDEFSTOR_QUERY_MAX_LANGUAGES][GDEFCORE_LANGUAGE_TAG_SIZE];
  GDEFSTOR_QueryLanguage spelled[GDEFSTOR_QUERY_MAX_LANGUAGES];
  GDEFSTOR_QueryResult * result = NULL;
  GDEFSTOR_Type * type = NULL;
  GDEFSTOR_Result src;
  char ** ids = NULL;
  size_t n;
  size_t i;
  if (catalog == NULL || type_name == NULL || type_name_len == 0 ||
      query == NULL || query->size != sizeof q ||
      out_ids == NULL || out_count == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_ids = NULL;
  *out_count = 0;
  if (out_total != NULL) {
    *out_total = 0;
  }
  /* An unknown type is an empty list, not a refused query. */
  if (builtin_name(type_name, type_name_len) ||
      !machine_ok(type_name, type_name_len)) {
    return GDEFCORE_OK;
  }
  src = gdefstor_type_get(catalog->store, (const char *)catalog->tenant,
      catalog->tenant_len, type_name, type_name_len, &type);
  if (src == GDEFSTOR_ERR_INVALID) {
    return GDEFCORE_OK;
  }
  if (src != GDEFSTOR_OK) {
    return map_stor(src);
  }
  gdefstor_type_free(type);
  /* The entities that are something now: saved, and not cleared. */
  memset(&no, 0, sizeof no);
  no.type = GDEFSTOR_FIELD_BOOLEAN;
  memset(&one, 0, sizeof one);
  one.type = GDEFSTOR_FIELD_INTEGER;
  one.integer = 1;
  memset(&live, 0, sizeof live);
  live.op = GDEFSTOR_QUERY_EQ;
  live.left.kind = GDEFSTOR_QUERY_META;
  live.left.meta = GDEFSTOR_META_DELETED;
  live.right.kind = GDEFSTOR_QUERY_VALUES;
  live.right.values = &no;
  live.right.value_count = 1;
  memset(&saved, 0, sizeof saved);
  saved.op = GDEFSTOR_QUERY_GE;
  saved.left.kind = GDEFSTOR_QUERY_META;
  saved.left.meta = GDEFSTOR_META_REVISION;
  saved.right.kind = GDEFSTOR_QUERY_VALUES;
  saved.right.values = &one;
  saved.right.value_count = 1;
  kids[nkids++] = &live;
  kids[nkids++] = &saved;
  if (query->where != NULL) {
    kids[nkids++] = query->where;
  }
  memset(&both, 0, sizeof both);
  both.op = GDEFSTOR_QUERY_AND;
  both.children = kids;
  both.child_count = nkids;
  q = *query;
  q.where = &both;
  /* The port compares tags byte for byte; here each has one spelling. More
   * than the port takes is its refusal to make. */
  if (q.language_count > 0 &&
      q.language_count <= GDEFSTOR_QUERY_MAX_LANGUAGES) {
    size_t l;
    if (q.languages == NULL) {
      return GDEFCORE_ERR_INVALID;
    }
    for (l = 0; l < q.language_count; l++) {
      if (!gdefcore_lang_canon(q.languages[l].tag, q.languages[l].len, tags[l],
              &spelled[l].len)) {
        return GDEFCORE_ERR_INVALID;
      }
      spelled[l].tag = tags[l];
    }
    q.languages = spelled;
  }
  src = gdefstor_entity_query(catalog->store, (const char *)catalog->tenant,
      catalog->tenant_len, type_name, type_name_len, &q, &result);
  if (src != GDEFSTOR_OK) {
    return map_stor(src);
  }
  n = gdefstor_query_result_rows(result);
  ids = (char **)mem0(catalog->alloc, (n == 0 ? 1 : n) * sizeof *ids);
  if (ids == NULL) {
    gdefstor_query_result_free(result);
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; i < n; i++) {
    const char * e = NULL;
    size_t en = 0;
    if (gdefstor_query_result_entity(result, i, &e, &en) != GDEFSTOR_OK ||
        en != GDEFCORE_PUBLIC_ID_LEN) {
      gdefcore_ids_free(catalog, ids, i);
      gdefstor_query_result_free(result);
      return GDEFCORE_ERR_CORRUPT;
    }
    ids[i] = dup_span(catalog->alloc, e, en);
    if (ids[i] == NULL) {
      gdefcore_ids_free(catalog, ids, i);
      gdefstor_query_result_free(result);
      return GDEFCORE_ERR_OOM;
    }
  }
  if (out_total != NULL) {
    *out_total = gdefstor_query_result_total(result);
  }
  gdefstor_query_result_free(result);
  *out_ids = ids;
  *out_count = n;
  return GDEFCORE_OK;
}

void gdefcore_ids_free(GDEFCORE_Catalog * catalog, char ** ids, size_t count) {
  size_t i;
  if (catalog == NULL || ids == NULL) {
    return;
  }
  for (i = 0; i < count; i++) {
    gcu_allocator_free(catalog->alloc, ids[i]);
  }
  gcu_allocator_free(catalog->alloc, ids);
}

/* The record of an entity, for the accessors below. */
static GDEFCORE_Result entity_record(GDEFCORE_Catalog * catalog, const char * id,
    size_t id_len, char canon[GDEFCORE_PUBLIC_ID_LEN + 1],
    GDEFCORE_EntLook * out) {
  if (gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  return gdefcore_ent_lookup(catalog, canon, out);
}

GDEFCORE_Result gdefcore_entity_type(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len, char ** out_type, size_t * out_len) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_type == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = entity_record(catalog, id, id_len, canon, &look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  *out_type = dup_span(catalog->alloc, look.type, look.type_len);
  if (*out_type == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  if (out_len != NULL) {
    *out_len = look.type_len;
  }
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_entity_actor(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len, char ** out_actor, size_t * out_len) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  size_t count = 0;
  uint64_t seq = 0;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_actor == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_actor = NULL;
  if (out_len != NULL) {
    *out_len = 0;
  }
  rc = entity_record(catalog, id, id_len, canon, &look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (!look.exists || look.revision == 0 || look.deleted) {
    return GDEFCORE_OK;
  }
  rc = gdefcore_ent_history(catalog, canon, &count, 0, NULL, NULL, NULL);
  if (rc != GDEFCORE_OK || count == 0) {
    return rc;
  }
  return gdefcore_ent_history(catalog, canon, NULL, count - 1, &seq, out_actor,
      out_len);
}

GDEFCORE_Result gdefcore_entity_creator(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len, char ** out_creator, size_t * out_len) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_creator == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  *out_creator = NULL;
  if (out_len != NULL) {
    *out_len = 0;
  }
  rc = entity_record(catalog, id, id_len, canon, &look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (look.creator_len > 0) {
    *out_creator = dup_span(catalog->alloc, look.creator, look.creator_len);
    if (*out_creator == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    if (out_len != NULL) {
      *out_len = look.creator_len;
    }
  }
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_entity_state(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len, int * out_state) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_state == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = entity_record(catalog, id, id_len, canon, &look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  *out_state = look.published && !look.deleted ? GDEFCORE_STATE_PUBLISHED
                                               : GDEFCORE_STATE_DRAFT;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_entity_version(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len, uint64_t * out_version) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_version == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = entity_record(catalog, id, id_len, canon, &look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  return gdefcore_ent_version(catalog, canon, out_version);
}

GDEFCORE_Result gdefcore_entity_current_revision(GDEFCORE_Catalog * catalog,
    const char * id, size_t id_len, int * out_has, uint64_t * out_seq) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_EntLook look;
  GDEFCORE_Result rc;
  if (catalog == NULL || out_has == NULL || out_seq == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = entity_record(catalog, id, id_len, canon, &look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  *out_has = look.exists && look.revision > 0 && !look.deleted;
  *out_seq = *out_has ? look.revision : 0;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_changeset_set_why(GDEFCORE_Changeset * changeset,
    const char * why, size_t why_len) {
  if (changeset == NULL || changeset->applied || (why == NULL && why_len != 0) ||
      why_len > GDEFSTOR_MODEL_MAX_WHY_BYTES ||
      (why != NULL && !utf8_ok((const uint8_t *)why, why_len))) {
    return GDEFCORE_ERR_INVALID;
  }
  if (why == NULL) {
    text_clear(changeset->catalog->alloc, &changeset->why);
    return GDEFCORE_OK;
  }
  return text_set(changeset->catalog->alloc, &changeset->why, why, why_len);
}

GDEFCORE_Result gdefcore_changeset_revision(const GDEFCORE_Changeset * changeset,
    const char * id, size_t id_len, uint64_t * out_revision) {
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  size_t i;
  if (changeset == NULL || out_revision == NULL || !changeset->applied ||
      gdefcore_id_canonical(id, id_len, canon) != GDEFCORE_OK) {
    return GDEFCORE_ERR_INVALID;
  }
  for (i = 0; i < changeset->nops; i++) {
    const GDEFCORE_Op * op = &changeset->ops[i];
    if (op->kind != GDEFCORE_OP_DEFINE && op->id.p != NULL &&
        span_eq(op->id.p, op->id.n, canon, GDEFCORE_PUBLIC_ID_LEN)) {
      *out_revision = op->written;
      return GDEFCORE_OK;
    }
  }
  return GDEFCORE_ERR_INVALID;
}

GDEFCORE_Result gdefcore_text_dup(GDEFCORE_Catalog * catalog, const char * text,
    size_t len, char ** out) {
  char * copy;
  if (catalog == NULL || out == NULL || (text == NULL && len != 0)) {
    return GDEFCORE_ERR_INVALID;
  }
  copy = dup_span(catalog->alloc, text == NULL ? "" : text, len);
  if (copy == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  *out = copy;
  return GDEFCORE_OK;
}

GDEFCORE_Catalog * gdefcore_changeset_catalog(
    const GDEFCORE_Changeset * changeset) {
  return changeset == NULL ? NULL : changeset->catalog;
}

GDEFCORE_Result gdefcore_changeset_add_confirm_line(
    GDEFCORE_Changeset * changeset, const char * line, size_t len) {
  GDEFCORE_Text * next;
  size_t i;
  if (changeset == NULL || changeset->applied || line == NULL || len == 0) {
    return GDEFCORE_ERR_INVALID;
  }
  for (i = 0; i < len; i++) {
    if (line[i] == '\n' || line[i] == '\r') {
      return GDEFCORE_ERR_INVALID;
    }
  }
  next = (GDEFCORE_Text *)gcu_allocator_realloc(changeset->catalog->alloc,
      changeset->lines, (changeset->nlines + 1) * sizeof *next);
  if (next == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  changeset->lines = next;
  memset(&next[changeset->nlines], 0, sizeof next[changeset->nlines]);
  if (text_set(changeset->catalog->alloc, &next[changeset->nlines], line,
          len) != GDEFCORE_OK) {
    return GDEFCORE_ERR_OOM;
  }
  changeset->nlines += 1;
  return GDEFCORE_OK;
}
