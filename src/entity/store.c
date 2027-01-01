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
 * What core keeps on the storage port (model.h, AD-13, AD-14):
 *
 * - a type is a port declaration (each core field a field of the root group,
 *   in its logical type; a field that holds several values is MULTIPLE) and a
 *   record `core.type/<name>` with what the port does not hold: the kind,
 *   each field's constraints, the type's public id and a version that every
 *   definition bumps;
 * - an entity is a port entity: its creator, its revisions (who, when, why),
 *   its state (published, soft-deleted), one tree per language;
 * - a draft is the port's draft, which also reserves the public id of an
 *   entity never saved (its port entity is made when the draft is applied);
 * - an entity's version is the counter `core.v:<id>`, bumped by every write
 *   that touches the entity; the config epoch is the counter `core.epoch`.
 *
 * Values are texts at core's interface. Each is held in its field's logical
 * type, and read back in the one canonical text of that type, so a value
 * written as `07` to an integer field reads `7`.
 */

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/subject.h>

#include <ghoti.io/cutil/allocator.h>
#include <ghoti.io/defiant-storage/model.h>
#include <ghoti.io/defiant-storage/query.h>
#include <ghoti.io/security/random.h>
#include <ghoti.io/security/sha256.h>

#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "entity_internal.h"

/* ---- small helpers -------------------------------------------------------- */

const GDEFCORE_Allocator * gdefcore_ent_alloc(const GDEFCORE_Allocator * a) {
  return a == NULL ? gdefcore_allocator_default() : a;
}

GDEFCORE_Result gdefcore_ent_map(GDEFSTOR_Result rc) {
  switch (rc) {
  case GDEFSTOR_OK:
    return GDEFCORE_OK;
  case GDEFSTOR_ERR_BUSY:
    return GDEFCORE_ERR_BUSY;
  case GDEFSTOR_ERR_LIMIT:
    return GDEFCORE_ERR_LIMIT;
  case GDEFSTOR_ERR_OOM:
    return GDEFCORE_ERR_OOM;
  case GDEFSTOR_ERR_CORRUPT:
    return GDEFCORE_ERR_CORRUPT;
  case GDEFSTOR_ERR_INVALID:
  case GDEFSTOR_ERR_UNSUPPORTED:
    return GDEFCORE_ERR_INVALID;
  default:
    return GDEFCORE_ERR_IO;
  }
}

int gdefcore_ent_span_eq(const char * a, size_t an, const char * b, size_t bn) {
  return an == bn && (an == 0 || memcmp(a, b, an) == 0);
}

const GDEFCORE_Allocator * gdefcore_ent_catalog_allocator(
    const GDEFCORE_Catalog * cat) {
  return cat->alloc;
}

int gdefcore_ent_staged_type(const GDEFCORE_Changeset * changeset,
    const char * type, size_t type_len, int * out_kind,
    const GDEFCORE_Decl ** out_decls, size_t * out_count) {
  const GDEFCORE_Op * def = NULL;
  size_t i;
  for (i = 0; changeset != NULL && i < changeset->nops; i++) {
    const GDEFCORE_Op * op = &changeset->ops[i];
    if (op->kind == GDEFCORE_OP_DEFINE &&
        gdefcore_ent_span_eq(op->machine.p, op->machine.n, type, type_len)) {
      def = op;
    }
  }
  if (def == NULL) {
    return 0;
  }
  *out_kind = def->type_kind;
  *out_decls = def->decls;
  *out_count = def->ndecls;
  return 1;
}

char * gdefcore_ent_dup(const GDEFCORE_Allocator * alloc, const char * p,
    size_t n) {
  char * out = (char *)gcu_allocator_malloc(alloc, n + 1);
  if (out == NULL) {
    return NULL;
  }
  if (n > 0 && p != NULL) {
    memcpy(out, p, n);
  }
  out[n] = '\0';
  return out;
}

void gdefcore_ent_text_clear(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Text * t) {
  gcu_allocator_free(alloc, t->p);
  t->p = NULL;
  t->n = 0;
}

GDEFCORE_Result gdefcore_ent_text_set(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Text * t, const char * p, size_t n) {
  char * copy = gdefcore_ent_dup(alloc, p, n);
  if (copy == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  gdefcore_ent_text_clear(alloc, t);
  t->p = copy;
  t->n = n;
  return GDEFCORE_OK;
}

#define span_eq gdefcore_ent_span_eq
#define dup_span gdefcore_ent_dup
#define text_clear gdefcore_ent_text_clear
#define text_set gdefcore_ent_text_set

typedef struct Buf {
  const GDEFCORE_Allocator * alloc;
  char * p;
  size_t n;
  size_t cap;
  int oom;
} Buf;

static void buf_add(Buf * b, const char * s, size_t n) {
  size_t need;
  if (b->oom || n == 0) {
    return;
  }
  if (b->n > SIZE_MAX - n - 1) {
    b->oom = 1;
    return;
  }
  need = b->n + n + 1;
  if (need > b->cap) {
    size_t cap = b->cap == 0 ? 128 : b->cap;
    char * next;
    while (cap < need) {
      cap *= 2;
    }
    next = (char *)gcu_allocator_realloc(b->alloc, b->p, cap);
    if (next == NULL) {
      b->oom = 1;
      return;
    }
    b->p = next;
    b->cap = cap;
  }
  memcpy(b->p + b->n, s, n);
  b->n += n;
  b->p[b->n] = '\0';
}

static void buf_str(Buf * b, const char * s) {
  buf_add(b, s, strlen(s));
}

static void buf_u64(Buf * b, uint64_t v) {
  char text[32];
  int n = snprintf(text, sizeof text, "%llu", (unsigned long long)v);
  if (n > 0) {
    buf_add(b, text, (size_t)n);
  }
}

static void buf_i64(Buf * b, int64_t v) {
  char text[32];
  int n = snprintf(text, sizeof text, "%lld", (long long)v);
  if (n > 0) {
    buf_add(b, text, (size_t)n);
  }
}

/* ---- docs and declarations ----------------------------------------------- */

void gdefcore_ent_vals_clear(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Vals * f) {
  size_t k;
  for (k = 0; k < f->nvals; k++) {
    text_clear(alloc, &f->vals[k]);
    if (f->subjects != NULL) {
      text_clear(alloc, &f->subjects[k]);
    }
  }
  gcu_allocator_free(alloc, f->vals);
  gcu_allocator_free(alloc, f->ids);
  gcu_allocator_free(alloc, f->subjects);
  gcu_allocator_free(alloc, (void *)f->from);
  f->from = NULL;
  f->list_from = NULL;
  f->vals = NULL;
  f->ids = NULL;
  f->subjects = NULL;
  f->nvals = 0;
}

void gdefcore_ent_doc_free(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Doc * doc) {
  size_t i;
  size_t j;
  if (doc == NULL) {
    return;
  }
  for (i = 0; i < doc->nlangs; i++) {
    for (j = 0; j < doc->langs[i].nfields; j++) {
      gdefcore_ent_vals_clear(alloc, &doc->langs[i].fields[j]);
      text_clear(alloc, &doc->langs[i].fields[j].name);
    }
    gcu_allocator_free(alloc, doc->langs[i].fields);
    gdefcore_tree_free(doc->langs[i].groups);
    text_clear(alloc, &doc->langs[i].lang);
  }
  gcu_allocator_free(alloc, doc->langs);
  doc->langs = NULL;
  doc->nlangs = 0;
  text_clear(alloc, &doc->source);
}

GDEFCORE_Result gdefcore_ent_doc_source(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Doc * doc, const char * lang, size_t lang_len) {
  if (doc->source.n != 0 || lang_len == 0) {
    return GDEFCORE_OK;
  }
  return text_set(alloc, &doc->source, lang, lang_len);
}

GDEFCORE_Result gdefcore_ent_doc_clone(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Doc * in, GDEFCORE_Doc * out) {
  size_t i;
  size_t j;
  size_t k;
  memset(out, 0, sizeof *out);
  if (gdefcore_ent_doc_source(alloc, out, in->source.p, in->source.n) !=
      GDEFCORE_OK) {
    return GDEFCORE_ERR_OOM;
  }
  if (in->nlangs == 0) {
    return GDEFCORE_OK;
  }
  out->langs = (GDEFCORE_Lang *)gcu_allocator_calloc(alloc, in->nlangs,
      sizeof *out->langs);
  if (out->langs == NULL) {
    gdefcore_ent_doc_free(alloc, out);
    return GDEFCORE_ERR_OOM;
  }
  out->nlangs = in->nlangs;
  for (i = 0; i < in->nlangs; i++) {
    GDEFCORE_Lang * dst = &out->langs[i];
    const GDEFCORE_Lang * src = &in->langs[i];
    if (text_set(alloc, &dst->lang, src->lang.p, src->lang.n) != GDEFCORE_OK) {
      gdefcore_ent_doc_free(alloc, out);
      return GDEFCORE_ERR_OOM;
    }
    if (src->groups != NULL &&
        gdefcore_ent_tree_clone(src->groups, &dst->groups) != GDEFCORE_OK) {
      gdefcore_ent_doc_free(alloc, out);
      return GDEFCORE_ERR_OOM;
    }
    if (src->nfields == 0) {
      continue;
    }
    dst->fields = (GDEFCORE_Vals *)gcu_allocator_calloc(alloc, src->nfields,
        sizeof *dst->fields);
    if (dst->fields == NULL) {
      gdefcore_ent_doc_free(alloc, out);
      return GDEFCORE_ERR_OOM;
    }
    dst->nfields = src->nfields;
    for (j = 0; j < src->nfields; j++) {
      if (text_set(alloc, &dst->fields[j].name, src->fields[j].name.p,
              src->fields[j].name.n) != GDEFCORE_OK) {
        gdefcore_ent_doc_free(alloc, out);
        return GDEFCORE_ERR_OOM;
      }
      if (src->fields[j].nvals == 0) {
        continue;
      }
      dst->fields[j].vals = (GDEFCORE_Text *)gcu_allocator_calloc(alloc,
          src->fields[j].nvals, sizeof *dst->fields[j].vals);
      if (dst->fields[j].vals == NULL) {
        gdefcore_ent_doc_free(alloc, out);
        return GDEFCORE_ERR_OOM;
      }
      dst->fields[j].nvals = src->fields[j].nvals;
      if (src->fields[j].ids != NULL) {
        dst->fields[j].ids = (uint64_t *)gcu_allocator_malloc(alloc,
            src->fields[j].nvals * sizeof *dst->fields[j].ids);
        if (dst->fields[j].ids == NULL) {
          gdefcore_ent_doc_free(alloc, out);
          return GDEFCORE_ERR_OOM;
        }
        memcpy(dst->fields[j].ids, src->fields[j].ids,
            src->fields[j].nvals * sizeof *dst->fields[j].ids);
      }
      for (k = 0; k < src->fields[j].nvals; k++) {
        if (text_set(alloc, &dst->fields[j].vals[k], src->fields[j].vals[k].p,
                src->fields[j].vals[k].n) != GDEFCORE_OK) {
          gdefcore_ent_doc_free(alloc, out);
          return GDEFCORE_ERR_OOM;
        }
      }
      if (src->fields[j].subjects != NULL) {
        dst->fields[j].subjects = (GDEFCORE_Text *)gcu_allocator_calloc(alloc,
            src->fields[j].nvals, sizeof *dst->fields[j].subjects);
        if (dst->fields[j].subjects == NULL) {
          gdefcore_ent_doc_free(alloc, out);
          return GDEFCORE_ERR_OOM;
        }
        for (k = 0; k < src->fields[j].nvals; k++) {
          if (src->fields[j].subjects[k].n > 0 &&
              text_set(alloc, &dst->fields[j].subjects[k],
                  src->fields[j].subjects[k].p,
                  src->fields[j].subjects[k].n) != GDEFCORE_OK) {
            gdefcore_ent_doc_free(alloc, out);
            return GDEFCORE_ERR_OOM;
          }
        }
      }
    }
  }
  return GDEFCORE_OK;
}

static void targets_clear(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Decl * d) {
  size_t i;
  for (i = 0; i < d->ntargets; i++) {
    gcu_allocator_free(alloc, d->targets[i]);
    d->targets[i] = NULL;
  }
  d->ntargets = 0;
}

void gdefcore_ent_decls_free(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Decl * decls, size_t n) {
  size_t i;
  for (i = 0; i < n; i++) {
    text_clear(alloc, &decls[i].name);
    text_clear(alloc, &decls[i].pattern);
    text_clear(alloc, &decls[i].subject);
    targets_clear(alloc, &decls[i]);
  }
  gcu_allocator_free(alloc, decls);
}

GDEFCORE_Result gdefcore_ent_decls_copy(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * in, size_t n, GDEFCORE_Decl ** out) {
  GDEFCORE_Decl * copy;
  size_t i;
  *out = NULL;
  if (n == 0) {
    return GDEFCORE_OK;
  }
  copy = (GDEFCORE_Decl *)gcu_allocator_calloc(alloc, n, sizeof *copy);
  if (copy == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; i < n; i++) {
    copy[i] = in[i];
    copy[i].name.p = NULL;
    copy[i].name.n = 0;
    copy[i].pattern.p = NULL;
    copy[i].pattern.n = 0;
    copy[i].subject.p = NULL;
    copy[i].subject.n = 0;
    for (copy[i].ntargets = 0; copy[i].ntargets < in[i].ntargets;
        copy[i].ntargets++) {
      copy[i].targets[copy[i].ntargets] = gdefcore_ent_dup(alloc,
          in[i].targets[copy[i].ntargets],
          in[i].target_lens[copy[i].ntargets]);
      if (copy[i].targets[copy[i].ntargets] == NULL) {
        gdefcore_ent_decls_free(alloc, copy, i + 1);
        return GDEFCORE_ERR_OOM;
      }
    }
    if (text_set(alloc, &copy[i].name, in[i].name.p, in[i].name.n) !=
            GDEFCORE_OK ||
        (in[i].pattern.n > 0 &&
            text_set(alloc, &copy[i].pattern, in[i].pattern.p,
                in[i].pattern.n) != GDEFCORE_OK) ||
        (in[i].subject.n > 0 &&
            text_set(alloc, &copy[i].subject, in[i].subject.p,
                in[i].subject.n) != GDEFCORE_OK)) {
      gdefcore_ent_decls_free(alloc, copy, i + 1);
      return GDEFCORE_ERR_OOM;
    }
  }
  *out = copy;
  return GDEFCORE_OK;
}

void gdefcore_ent_type_free(const GDEFCORE_Allocator * alloc,
    GDEFCORE_EntType * t) {
  if (t == NULL) {
    return;
  }
  gdefcore_ent_decls_free(alloc, t->decls, t->ndecls);
  t->decls = NULL;
  t->ndecls = 0;
}

/* ---- the type record ------------------------------------------------------ */

/*
 * `core.type/<name>`, one line per fact, a field per `field` line:
 *
 *   defiant-core-type/1
 *   kind content
 *   subjects 1          (story S7: only for a type whose entities are subjects)
 *   id <public id>
 *   version <n>
 *   field <name> <required> <many> <personal> <type> <scale> <indexed>
 *     <translatable> <per_language>
 *         <min_len> <max_len> <has_range> <range_min> <range_max> <pattern hex or ->
 *         <targets or -> [<subject>]
 *
 * The port's declaration is the fields' shape; this is what only core reads.
 * A name is a field's path (story S6d: `lines.taxes.rate`), the fields in
 * pre-order, a group (type GROUP) before its fields. `targets` is a
 * reference's target types joined by `,`, byte-sorted. The last word is the
 * subject field of a personal field that names one (story S6d); a personal
 * field without it takes the entity's own subject (story S7), which only a
 * type with the `subjects` line has. The format stays `/1` (AD-34: replaced
 * in place before the first release).
 */

static const char kTypeFormat[] = "defiant-core-type/1";
static const char kHex[] = "0123456789abcdef";

static int hex_nibble(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  return -1;
}

static void type_text(Buf * b, const GDEFCORE_EntType * t) {
  size_t i;
  buf_str(b, kTypeFormat);
  buf_str(b, "\nkind ");
  buf_str(b, t->kind == GDEFCORE_TYPE_CONFIG ? "config" : "content");
  if (t->subjects) {
    buf_str(b, "\nsubjects 1");
  }
  buf_str(b, "\nid ");
  buf_str(b, t->id);
  buf_str(b, "\nversion ");
  buf_u64(b, t->version);
  for (i = 0; i < t->ndecls; i++) {
    const GDEFCORE_Decl * d = &t->decls[i];
    size_t k;
    buf_str(b, "\nfield ");
    buf_add(b, d->name.p, d->name.n);
    buf_str(b, d->required ? " 1" : " 0");
    buf_str(b, d->many ? " 1" : " 0");
    buf_str(b, d->personal ? " 1 " : " 0 ");
    buf_i64(b, d->type);
    buf_str(b, " ");
    buf_i64(b, d->scale);
    buf_str(b, d->indexed ? " 1" : " 0");
    buf_str(b, d->translatable ? " 1" : " 0");
    buf_str(b, d->per_language ? " 1 " : " 0 ");
    buf_u64(b, (uint64_t)d->min_len);
    buf_str(b, " ");
    buf_u64(b, (uint64_t)d->max_len);
    buf_str(b, d->has_range ? " 1 " : " 0 ");
    buf_i64(b, d->range_min);
    buf_str(b, " ");
    buf_i64(b, d->range_max);
    buf_str(b, " ");
    if (d->pattern.n == 0) {
      buf_str(b, "-");
    }
    for (k = 0; k < d->pattern.n; k++) {
      unsigned char c = (unsigned char)d->pattern.p[k];
      char two[2];
      two[0] = kHex[c >> 4];
      two[1] = kHex[c & 15u];
      buf_add(b, two, 2);
    }
    buf_str(b, d->ntargets == 0 ? " -" : " ");
    for (k = 0; k < d->ntargets; k++) {
      if (k > 0) {
        buf_str(b, ",");
      }
      buf_add(b, d->targets[k], d->target_lens[k]);
    }
    if (d->subject.n > 0) {
      buf_str(b, " ");
      buf_add(b, d->subject.p, d->subject.n);
    }
  }
  buf_str(b, "\n");
}

/* The next space-separated word of a line. */
static int word(const char ** p, const char * end, const char ** w,
    size_t * wn) {
  const char * s = *p;
  while (s < end && *s == ' ') {
    s += 1;
  }
  *w = s;
  while (s < end && *s != ' ') {
    s += 1;
  }
  *wn = (size_t)(s - *w);
  *p = s;
  return *wn > 0;
}

static int word_u64(const char ** p, const char * end, uint64_t * out) {
  const char * w;
  size_t n;
  size_t i;
  uint64_t v = 0;
  if (!word(p, end, &w, &n)) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    if (w[i] < '0' || w[i] > '9' || v > (UINT64_MAX - 9) / 10) {
      return 0;
    }
    v = v * 10 + (uint64_t)(w[i] - '0');
  }
  *out = v;
  return 1;
}

static int word_i64(const char ** p, const char * end, int64_t * out) {
  const char * w;
  size_t n;
  size_t i = 0;
  int neg = 0;
  uint64_t v = 0;
  if (!word(p, end, &w, &n)) {
    return 0;
  }
  if (w[0] == '-') {
    neg = 1;
    i = 1;
  }
  if (i == n) {
    return 0;
  }
  for (; i < n; i++) {
    if (w[i] < '0' || w[i] > '9' || v > (UINT64_MAX - 9) / 10) {
      return 0;
    }
    v = v * 10 + (uint64_t)(w[i] - '0');
  }
  if ((!neg && v > (uint64_t)INT64_MAX) ||
      (neg && v > (uint64_t)INT64_MAX + 1u)) {
    return 0;
  }
  *out = neg ? (v == (uint64_t)INT64_MAX + 1u ? INT64_MIN : -(int64_t)v)
             : (int64_t)v;
  return 1;
}

static int word_flag(const char ** p, const char * end, int * out) {
  uint64_t v = 0;
  if (!word_u64(p, end, &v) || v > 1) {
    return 0;
  }
  *out = (int)v;
  return 1;
}

/* The targets word of a field line: `-`, or names joined by `,`. */
static GDEFCORE_Result targets_parse(const GDEFCORE_Allocator * alloc,
    const char ** p, const char * end, GDEFCORE_Decl * d) {
  const char * w;
  size_t n;
  size_t at = 0;
  size_t i;
  if (!word(p, end, &w, &n)) {
    return GDEFCORE_ERR_CORRUPT;
  }
  if (n == 1 && w[0] == '-') {
    return GDEFCORE_OK;
  }
  for (i = 0; i <= n; i++) {
    if (i < n && w[i] != ',') {
      continue;
    }
    if (i == at || d->ntargets == GDEFSTOR_FIELD_MAX_TARGETS) {
      return GDEFCORE_ERR_CORRUPT;
    }
    d->targets[d->ntargets] = gdefcore_ent_dup(alloc, w + at, i - at);
    if (d->targets[d->ntargets] == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    d->target_lens[d->ntargets] = i - at;
    d->ntargets += 1;
    at = i + 1;
  }
  return GDEFCORE_OK;
}

static GDEFCORE_Result type_parse(const GDEFCORE_Allocator * alloc,
    const char * text, size_t n, GDEFCORE_EntType * out) {
  const char * p = text;
  const char * end = text + n;
  size_t line = 0;
  memset(out, 0, sizeof *out);
  while (p < end) {
    const char * eol = memchr(p, '\n', (size_t)(end - p));
    const char * q = p;
    const char * w;
    size_t wn;
    if (eol == NULL) {
      eol = end;
    }
    if (line == 0) {
      if (!span_eq(p, (size_t)(eol - p), kTypeFormat, sizeof kTypeFormat - 1)) {
        gdefcore_ent_type_free(alloc, out);
        return GDEFCORE_ERR_CORRUPT;
      }
    } else if (eol > p) {
      if (!word(&q, eol, &w, &wn)) {
        gdefcore_ent_type_free(alloc, out);
        return GDEFCORE_ERR_CORRUPT;
      }
      if (span_eq(w, wn, "kind", 4)) {
        if (!word(&q, eol, &w, &wn)) {
          gdefcore_ent_type_free(alloc, out);
          return GDEFCORE_ERR_CORRUPT;
        }
        if (span_eq(w, wn, "content", 7)) {
          out->kind = GDEFCORE_TYPE_CONTENT;
        } else if (span_eq(w, wn, "config", 6)) {
          out->kind = GDEFCORE_TYPE_CONFIG;
        } else {
          gdefcore_ent_type_free(alloc, out);
          return GDEFCORE_ERR_CORRUPT;
        }
      } else if (span_eq(w, wn, "subjects", 8)) {
        if (!word_flag(&q, eol, &out->subjects)) {
          gdefcore_ent_type_free(alloc, out);
          return GDEFCORE_ERR_CORRUPT;
        }
      } else if (span_eq(w, wn, "id", 2)) {
        if (!word(&q, eol, &w, &wn) || wn != GDEFCORE_PUBLIC_ID_LEN) {
          gdefcore_ent_type_free(alloc, out);
          return GDEFCORE_ERR_CORRUPT;
        }
        memcpy(out->id, w, wn);
        out->id[wn] = '\0';
      } else if (span_eq(w, wn, "version", 7)) {
        if (!word_u64(&q, eol, &out->version)) {
          gdefcore_ent_type_free(alloc, out);
          return GDEFCORE_ERR_CORRUPT;
        }
      } else if (span_eq(w, wn, "field", 5)) {
        GDEFCORE_Decl d;
        GDEFCORE_Decl * next;
        uint64_t min_len = 0;
        uint64_t max_len = 0;
        int64_t type = 0;
        int64_t scale = 0;
        const char * pat;
        size_t pn;
        memset(&d, 0, sizeof d);
        if (!word(&q, eol, &w, &wn) ||
            text_set(alloc, &d.name, w, wn) != GDEFCORE_OK) {
          gdefcore_ent_type_free(alloc, out);
          return GDEFCORE_ERR_CORRUPT;
        }
        if (!word_flag(&q, eol, &d.required) || !word_flag(&q, eol, &d.many) ||
            !word_flag(&q, eol, &d.personal) || !word_i64(&q, eol, &type) ||
            !word_i64(&q, eol, &scale) || !word_flag(&q, eol, &d.indexed) ||
            !word_flag(&q, eol, &d.translatable) ||
            !word_flag(&q, eol, &d.per_language) ||
            !word_u64(&q, eol, &min_len) || !word_u64(&q, eol, &max_len) ||
            !word_flag(&q, eol, &d.has_range) ||
            !word_i64(&q, eol, &d.range_min) ||
            !word_i64(&q, eol, &d.range_max) || !word(&q, eol, &pat, &pn) ||
            type < GDEFSTOR_FIELD_TEXT || type > GDEFSTOR_FIELD_GROUP ||
            scale < 0 || scale > GDEFSTOR_MODEL_MAX_SCALE) {
          text_clear(alloc, &d.name);
          gdefcore_ent_type_free(alloc, out);
          return GDEFCORE_ERR_CORRUPT;
        }
        d.type = (int)type;
        d.scale = (int)scale;
        d.min_len = (size_t)min_len;
        d.max_len = (size_t)max_len;
        if (!(pn == 1 && pat[0] == '-')) {
          size_t k;
          char * raw;
          if (pn % 2 != 0) {
            text_clear(alloc, &d.name);
            gdefcore_ent_type_free(alloc, out);
            return GDEFCORE_ERR_CORRUPT;
          }
          raw = (char *)gcu_allocator_malloc(alloc, pn / 2 + 1);
          if (raw == NULL) {
            text_clear(alloc, &d.name);
            gdefcore_ent_type_free(alloc, out);
            return GDEFCORE_ERR_OOM;
          }
          for (k = 0; k < pn; k += 2) {
            int hi = hex_nibble(pat[k]);
            int lo = hex_nibble(pat[k + 1]);
            if (hi < 0 || lo < 0) {
              gcu_allocator_free(alloc, raw);
              text_clear(alloc, &d.name);
              gdefcore_ent_type_free(alloc, out);
              return GDEFCORE_ERR_CORRUPT;
            }
            raw[k / 2] = (char)((hi << 4) | lo);
          }
          d.pattern.p = raw;
          d.pattern.n = pn / 2;
          raw[pn / 2] = '\0';
        }
        {
          GDEFCORE_Result trc = targets_parse(alloc, &q, eol, &d);
          if (trc != GDEFCORE_OK) {
            targets_clear(alloc, &d);
            text_clear(alloc, &d.name);
            text_clear(alloc, &d.pattern);
            gdefcore_ent_type_free(alloc, out);
            return trc;
          }
        }
        {
          const char * sw;
          size_t sn;
          if (word(&q, eol, &sw, &sn) &&
              text_set(alloc, &d.subject, sw, sn) != GDEFCORE_OK) {
            targets_clear(alloc, &d);
            text_clear(alloc, &d.name);
            text_clear(alloc, &d.pattern);
            gdefcore_ent_type_free(alloc, out);
            return GDEFCORE_ERR_OOM;
          }
        }
        next = (GDEFCORE_Decl *)gcu_allocator_realloc(alloc, out->decls,
            (out->ndecls + 1) * sizeof *next);
        if (next == NULL) {
          targets_clear(alloc, &d);
          text_clear(alloc, &d.name);
          text_clear(alloc, &d.pattern);
          text_clear(alloc, &d.subject);
          gdefcore_ent_type_free(alloc, out);
          return GDEFCORE_ERR_OOM;
        }
        out->decls = next;
        out->decls[out->ndecls++] = d;
      } else {
        gdefcore_ent_type_free(alloc, out);
        return GDEFCORE_ERR_CORRUPT;
      }
    }
    line += 1;
    p = eol < end ? eol + 1 : end;
  }
  if (line == 0 || out->kind == 0 || out->id[0] == '\0') {
    gdefcore_ent_type_free(alloc, out);
    return GDEFCORE_ERR_CORRUPT;
  }
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_ent_type_load(GDEFCORE_Catalog * cat,
    const char * name, size_t name_len, GDEFCORE_EntType * out) {
  int found = 0;
  uint8_t * bytes = NULL;
  size_t len = 0;
  GDEFCORE_Result rc;
  memset(out, 0, sizeof *out);
  if (name == NULL || name_len == 0 || name_len > GDEFSTOR_RECORD_MAX_KEY_BYTES) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_ent_map(gdefstor_record_get(cat->store,
      (const char *)cat->tenant, cat->tenant_len, GDEFCORE_ENT_TYPE_NS,
      sizeof GDEFCORE_ENT_TYPE_NS - 1, name, name_len, &found, &bytes, &len,
      NULL, NULL));
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (!found) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = type_parse(cat->alloc, (const char *)bytes, len, out);
  gdefstor_bytes_free(NULL, bytes);
  return rc;
}

/* The port specs of the fields directly inside group @p prefix (empty: the
 * root group), from a type's decls in pre-order. */
static void specs_free(const GDEFCORE_Allocator * alloc,
    GDEFSTOR_FieldSpec * specs, size_t n) {
  size_t i;
  for (i = 0; specs != NULL && i < n; i++) {
    specs_free(alloc, (GDEFSTOR_FieldSpec *)specs[i].children,
        specs[i].child_count);
  }
  gcu_allocator_free(alloc, specs);
}

/* The leaf name of @p name when it is a field directly inside @p prefix. */
static int child_of(const GDEFCORE_Text * name, const char * prefix, size_t pn,
    const char ** leaf, size_t * leaf_len) {
  const char * rest = name->p;
  size_t rn = name->n;
  if (pn > 0) {
    if (rn <= pn + 1 || memcmp(rest, prefix, pn) != 0 || rest[pn] != '.') {
      return 0;
    }
    rest += pn + 1;
    rn -= pn + 1;
  }
  if (rn == 0 || memchr(rest, '.', rn) != NULL) {
    return 0;
  }
  *leaf = rest;
  *leaf_len = rn;
  return 1;
}

static GDEFCORE_Result build_specs(GDEFCORE_Catalog * cat,
    const GDEFSTOR_Type * stored, const GDEFCORE_EntType * t,
    const char * prefix, size_t pn, int depth, GDEFSTOR_FieldSpec ** out,
    size_t * out_n) {
  GDEFSTOR_FieldSpec * specs;
  size_t n = 0;
  size_t at = 0;
  size_t i;
  *out = NULL;
  *out_n = 0;
  if (depth > GDEFSTOR_MODEL_MAX_DEPTH + 1) {
    return GDEFCORE_ERR_LIMIT;
  }
  for (i = 0; i < t->ndecls; i++) {
    const char * leaf;
    size_t ln;
    n += child_of(&t->decls[i].name, prefix, pn, &leaf, &ln) ? 1u : 0u;
  }
  if (n == 0) {
    return GDEFCORE_OK;
  }
  specs = (GDEFSTOR_FieldSpec *)gcu_allocator_calloc(cat->alloc, n,
      sizeof *specs);
  if (specs == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; i < t->ndecls && at < n; i++) {
    const GDEFCORE_Decl * d = &t->decls[i];
    const char * leaf = NULL;
    size_t ln = 0;
    int port_personal = d->personal;
    size_t fi = 0;
    GDEFSTOR_FieldSpec * sp;
    GDEFSTOR_FieldInfo info;
    if (!child_of(&d->name, prefix, pn, &leaf, &ln)) {
      continue;
    }
    sp = &specs[at++];
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    if (stored != NULL &&
        gdefstor_type_find(stored, d->name.p, d->name.n, &fi) == GDEFSTOR_OK &&
        gdefstor_type_field(stored, fi, &info) == GDEFSTOR_OK) {
      /* A port field keeps how it was first declared: making one personal
       * or not in place is a new field and a conversion (AD-15), so either
       * is refused. A value of a personal field is never stored without its
       * subject (story S7), which a field declared plain has no column for. */
      int was = (info.flags & GDEFSTOR_FIELD_PERSONAL) != 0;
      if (was != (d->personal != 0)) {
        specs_free(cat->alloc, specs, n);
        return GDEFCORE_ERR_INVALID;
      }
      port_personal = was;
    }
    sp->size = sizeof *sp;
    sp->name = leaf;
    sp->name_len = ln;
    sp->type = d->type == GDEFSTOR_FIELD_GROUP
                   ? GDEFSTOR_FIELD_GROUP
                   : (d->personal ? GDEFSTOR_FIELD_TEXT : d->type);
    sp->scale =
        !d->personal && d->type == GDEFSTOR_FIELD_DECIMAL ? d->scale : 0;
    sp->flags = (d->many ? GDEFSTOR_FIELD_MULTIPLE : 0u) |
                (d->indexed && !d->personal ? GDEFSTOR_FIELD_INDEXED : 0u) |
                /* Every reference too: the port index is what a reference
                 * followed backwards seeks in. The hint itself is not set
                 * for one, which would start language copies of it. */
                (d->type == GDEFSTOR_FIELD_REFERENCE && !port_personal
                        ? GDEFSTOR_FIELD_INDEXED
                        : 0u) |
                (d->translatable ? GDEFSTOR_FIELD_TRANSLATABLE : 0u) |
                (d->per_language ? GDEFSTOR_FIELD_PER_LANGUAGE : 0u) |
                /* The port refuses a commit that leaves a published record
                 * without one, which covers the writes staging does not ask
                 * about, a revert among them. */
                (d->required ? GDEFSTOR_FIELD_REQUIRED : 0u) |
                (port_personal ? GDEFSTOR_FIELD_PERSONAL : 0u);
    if (port_personal && d->subject.n > 0) {
      /* Story S6d: the sibling reference that names the value's subject. */
      sp->subject = d->subject.p;
      sp->subject_len = d->subject.n;
    }
    if (!port_personal && d->ntargets > 0) {
      sp->targets = (const char * const *)d->targets;
      sp->target_lens = d->target_lens;
      sp->target_count = d->ntargets;
    }
    if (d->type == GDEFSTOR_FIELD_GROUP) {
      GDEFSTOR_FieldSpec * kids = NULL;
      size_t nk = 0;
      GDEFCORE_Result rc = build_specs(cat, stored, t, d->name.p, d->name.n,
          depth + 1, &kids, &nk);
      if (rc != GDEFCORE_OK) {
        specs_free(cat->alloc, specs, n);
        return rc;
      }
      sp->children = kids;
      sp->child_count = nk;
    }
  }
  *out = specs;
  *out_n = n;
  return GDEFCORE_OK;
}

/* The indexes over two fields of one declaration. */
typedef struct Indexes {
  GDEFSTOR_IndexSpec v[GDEFSTOR_TYPE_MAX_INDEXES];
  size_t n;
} Indexes;

/* Whether @p x holds the pair of @p p, in either order. */
static int has_index(const Indexes * x, const GDEFSTOR_IndexSpec * p) {
  size_t i;
  for (i = 0; i < x->n; i++) {
    const GDEFSTOR_IndexSpec * q = &x->v[i];
    if ((gdefcore_ent_span_eq(q->first, q->first_len, p->first,
             p->first_len) &&
            gdefcore_ent_span_eq(q->second, q->second_len, p->second,
                p->second_len)) ||
        (gdefcore_ent_span_eq(q->first, q->first_len, p->second,
             p->second_len) &&
            gdefcore_ent_span_eq(q->second, q->second_len, p->first,
                p->first_len))) {
      return 1;
    }
  }
  return 0;
}

/* Whether the spec's root fields include @p name, which an index may name. */
static int in_spec(const GDEFSTOR_FieldSpec * specs, size_t n,
    const char * name, size_t len) {
  size_t i;
  for (i = 0; i < n; i++) {
    if (gdefcore_ent_span_eq(specs[i].name, specs[i].name_len, name, len)) {
      return 1;
    }
  }
  return 0;
}

/* Add @p p to @p x unless it is there, its fields are not both in the spec, or
 * there is no room: an index is a hint. */
static void take_index(Indexes * x, const GDEFSTOR_FieldSpec * specs,
    size_t n, const GDEFSTOR_IndexSpec * p) {
  if (x->n < GDEFSTOR_TYPE_MAX_INDEXES && !has_index(x, p) &&
      in_spec(specs, n, p->first, p->first_len) &&
      in_spec(specs, n, p->second, p->second_len)) {
    x->v[x->n++] = *p;
  }
}

/* The indexes of the stored declaration, their names borrowed from it. */
static GDEFCORE_Result stored_indexes(const GDEFSTOR_Type * stored,
    Indexes * out) {
  size_t i;
  memset(out, 0, sizeof *out);
  for (i = 0; stored != NULL && i < gdefstor_type_index_count(stored); i++) {
    size_t at[2] = {0, 0};
    GDEFSTOR_FieldInfo f[2];
    int k;
    if (gdefstor_type_index(stored, i, &at[0], &at[1]) != GDEFSTOR_OK) {
      return GDEFCORE_ERR_INTERNAL;
    }
    for (k = 0; k < 2; k++) {
      memset(&f[k], 0, sizeof f[k]);
      f[k].size = sizeof f[k];
      if (gdefstor_type_field(stored, at[k], &f[k]) != GDEFSTOR_OK) {
        return GDEFCORE_ERR_INTERNAL;
      }
    }
    out->v[i].first = f[0].name;
    out->v[i].first_len = f[0].name_len;
    out->v[i].second = f[1].name;
    out->v[i].second_len = f[1].name_len;
    out->n = i + 1;
  }
  return GDEFCORE_OK;
}

/* The port's declaration of a type: each core field a field of its group in
 * its logical type, a group a GROUP with its fields (story S6d), a field that
 * holds several values or items MULTIPLE. A personal field is a PERSONAL text
 * field: each value is the sealed text with its subject's public id beside it
 * (AD-14, AD-19), named by core on every value, or by the subject field its
 * declaration names, and its blind-index rows go in the port's blind table
 * (story S6c). */
GDEFCORE_Result gdefcore_ent_type_write(GDEFCORE_Catalog * cat,
    GDEFSTOR_Write * write, const char * name, size_t name_len,
    const GDEFCORE_EntType * t) {
  GDEFSTOR_FieldSpec * specs = NULL;
  size_t nspecs = 0;
  GDEFSTOR_TypeSpec spec;
  GDEFSTOR_Type * stored = NULL;
  Indexes had;
  Indexes indexes;
  size_t i;
  Buf b;
  GDEFCORE_Result rc;
  GDEFSTOR_Result src = gdefstor_type_get(cat->store, (const char *)cat->tenant,
      cat->tenant_len, name, name_len, &stored);
  if (src != GDEFSTOR_OK && src != GDEFSTOR_ERR_INVALID) {
    return gdefcore_ent_map(src);
  }
  rc = build_specs(cat, stored, t, NULL, 0, 0, &specs, &nspecs);
  if (rc != GDEFCORE_OK) {
    gdefstor_type_free(stored);
    return rc;
  }
  /* An account is found by its principal, once for every row that names one. */
  if (name_len == strlen("core.account") &&
      memcmp(name, "core.account", name_len) == 0) {
    for (i = 0; i < nspecs; i++) {
      if (specs[i].name_len == strlen("principal") &&
          memcmp(specs[i].name, "principal", specs[i].name_len) == 0 &&
          (specs[i].flags & GDEFSTOR_FIELD_PERSONAL) == 0) {
        specs[i].flags |= GDEFSTOR_FIELD_INDEXED;
      }
    }
  }
  rc = stored_indexes(stored, &had);
  if (rc != GDEFCORE_OK) {
    gdefstor_type_free(stored);
    specs_free(cat->alloc, specs, nspecs);
    return rc;
  }
  memset(&indexes, 0, sizeof indexes);
  for (i = 0; i < had.n; i++) {
    take_index(&indexes, specs, nspecs, &had.v[i]);
  }
  for (i = 0; i < t->nadd_indexes; i++) {
    take_index(&indexes, specs, nspecs, &t->add_indexes[i]);
  }
  memset(&spec, 0, sizeof spec);
  spec.size = sizeof spec;
  spec.name = name;
  spec.name_len = name_len;
  spec.fields = specs;
  spec.field_count = nspecs;
  spec.indexes = indexes.v;
  spec.index_count = indexes.n;
  rc = gdefcore_ent_map(gdefstor_type_declare(write, &spec));
  specs_free(cat->alloc, specs, nspecs);
  /* The stored indexes' names are its own. */
  gdefstor_type_free(stored);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  memset(&b, 0, sizeof b);
  b.alloc = cat->alloc;
  type_text(&b, t);
  if (b.oom) {
    gcu_allocator_free(cat->alloc, b.p);
    return GDEFCORE_ERR_OOM;
  }
  rc = gdefcore_ent_map(gdefstor_record_put(write, GDEFCORE_ENT_TYPE_NS,
      sizeof GDEFCORE_ENT_TYPE_NS - 1, name, name_len,
      GDEFCORE_SCHEMA_CORE_STAMP, sizeof GDEFCORE_SCHEMA_CORE_STAMP - 1,
      (const uint8_t *)b.p, b.n));
  gcu_allocator_free(cat->alloc, b.p);
  return rc;
}

GDEFCORE_Result gdefcore_ent_type_index(GDEFCORE_Catalog * cat,
    const char * name, size_t name_len, const GDEFSTOR_IndexSpec * want,
    size_t count) {
  GDEFSTOR_Type * stored = NULL;
  GDEFSTOR_Write * write = NULL;
  GDEFCORE_EntType t;
  Indexes had;
  size_t i;
  int missing = 0;
  GDEFCORE_Result rc = gdefcore_ent_map(gdefstor_type_get(cat->store,
      (const char *)cat->tenant, cat->tenant_len, name, name_len, &stored));
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = stored_indexes(stored, &had);
  for (i = 0; rc == GDEFCORE_OK && i < count; i++) {
    missing |= !has_index(&had, &want[i]);
  }
  gdefstor_type_free(stored);
  if (rc != GDEFCORE_OK || !missing) {
    return rc;
  }
  rc = gdefcore_ent_map(gdefstor_write_begin(cat->store,
      (const char *)cat->tenant, cat->tenant_len, NULL, &write));
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  gdefcore_ent_schema_reset(cat);
  rc = gdefcore_ent_core_check(cat, write);
  /* The declaration is read with the write held: a tenant has one writer at a
   * time, so what is written back cannot undo a change made since. */
  memset(&t, 0, sizeof t);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_type_load(cat, name, name_len, &t);
  }
  if (rc == GDEFCORE_OK) {
    t.add_indexes = want;
    t.nadd_indexes = count;
    rc = gdefcore_ent_type_write(cat, write, name, name_len, &t);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_map(gdefstor_write_commit(write));
  } else {
    gdefstor_write_abort(write);
  }
  gdefcore_ent_decls_free(cat->alloc, t.decls, t.ndecls);
  return rc;
}

/* ---- typed values -------------------------------------------------------- */

static int all_digits(const char * s, size_t n) {
  size_t i;
  if (n == 0) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    if (s[i] < '0' || s[i] > '9') {
      return 0;
    }
  }
  return 1;
}

/* A magnitude of digits, leading zeros allowed, at most 10^18 - 1. */
static int magnitude(const char * s, size_t n, uint64_t * out) {
  uint64_t v = 0;
  size_t i;
  if (!all_digits(s, n)) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    v = v * 10 + (uint64_t)(s[i] - '0');
    if (v > (uint64_t)GDEFSTOR_MODEL_MAX_DECIMAL) {
      return 0;
    }
  }
  *out = v;
  return 1;
}

static int parse_integer(const char * s, size_t n, int64_t * out) {
  uint64_t v = 0;
  int neg = n > 0 && s[0] == '-';
  if (!magnitude(s + neg, n - (size_t)neg, &v)) {
    return 0;
  }
  *out = neg ? -(int64_t)v : (int64_t)v;
  return 1;
}

static int parse_decimal(const char * s, size_t n, int scale, int64_t * out) {
  int neg = n > 0 && s[0] == '-';
  const char * dot;
  size_t ip;
  size_t fp = 0;
  uint64_t v = 0;
  int k;
  s += neg;
  n -= (size_t)neg;
  dot = memchr(s, '.', n);
  ip = dot == NULL ? n : (size_t)(dot - s);
  if (dot != NULL) {
    fp = n - ip - 1;
    if (fp == 0 || fp > (size_t)scale || !all_digits(dot + 1, fp)) {
      return 0;
    }
  }
  if (!magnitude(s, ip, &v)) {
    return 0;
  }
  for (k = 0; k < scale; k++) {
    unsigned digit = 0;
    if ((size_t)k < fp) {
      digit = (unsigned)(dot[1 + k] - '0');
    }
    if (v > ((uint64_t)GDEFSTOR_MODEL_MAX_DECIMAL - digit) / 10u) {
      return 0;
    }
    v = v * 10u + digit;
  }
  *out = neg ? -(int64_t)v : (int64_t)v;
  return 1;
}

/* A double, by the C rules of strtod but without the locale: the text is
 * spelled `-?digits(.digits)?([eE][+-]?digits)?` and converted with the
 * locale's own decimal point put in its place. */
static int parse_float(const char * s, size_t n, double * out) {
  char buf[400];
  const char * point = localeconv()->decimal_point;
  size_t pl = point == NULL || point[0] == '\0' ? 1 : strlen(point);
  size_t i = 0;
  size_t o = 0;
  char * end = NULL;
  double v;
  if (n == 0 || n > 300) {
    return 0;
  }
  if (s[i] == '-') {
    buf[o++] = '-';
    i += 1;
  }
  if (i >= n || s[i] < '0' || s[i] > '9') {
    return 0;
  }
  while (i < n && s[i] >= '0' && s[i] <= '9') {
    buf[o++] = s[i++];
  }
  if (i < n && s[i] == '.') {
    i += 1;
    if (i >= n || s[i] < '0' || s[i] > '9') {
      return 0;
    }
    memcpy(buf + o, point == NULL || point[0] == '\0' ? "." : point, pl);
    o += pl;
    while (i < n && s[i] >= '0' && s[i] <= '9') {
      buf[o++] = s[i++];
    }
  }
  if (i < n && (s[i] == 'e' || s[i] == 'E')) {
    buf[o++] = 'e';
    i += 1;
    if (i < n && (s[i] == '+' || s[i] == '-')) {
      buf[o++] = s[i++];
    }
    if (i >= n || s[i] < '0' || s[i] > '9') {
      return 0;
    }
    while (i < n && s[i] >= '0' && s[i] <= '9') {
      buf[o++] = s[i++];
    }
  }
  if (i != n) {
    return 0;
  }
  buf[o] = '\0';
  v = strtod(buf, &end);
  if (end == NULL || *end != '\0') {
    return 0;
  }
  {
    /* Infinity and NaN are the patterns with every exponent bit set. The bits
     * are read, not isfinite(): on mingw that macro converts the double to
     * float in a branch it never takes, and -Wfloat-conversion refuses it. */
    uint64_t bits;
    memcpy(&bits, &v, sizeof bits);
    if (((bits >> 52) & 0x7ffu) == 0x7ffu) {
      return 0;
    }
  }
  *out = v == 0.0 ? 0.0 : v;
  return 1;
}

/* Days from 1970-01-01 to a civil date (proleptic Gregorian). */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
  int64_t era;
  unsigned yoe;
  unsigned doy;
  unsigned doe;
  y -= m <= 2;
  era = (y >= 0 ? y : y - 399) / 400;
  yoe = (unsigned)(y - era * 400);
  doy = (153u * (m + (m > 2 ? (unsigned)-3 : 9u)) + 2u) / 5u + d - 1u;
  doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  return era * 146097 + (int64_t)doe - 719468;
}

static void civil_from_days(int64_t z, int64_t * y, unsigned * m,
    unsigned * d) {
  int64_t era;
  unsigned doe;
  unsigned yoe;
  unsigned doy;
  unsigned mp;
  z += 719468;
  era = (z >= 0 ? z : z - 146096) / 146097;
  doe = (unsigned)(z - era * 146097);
  yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
  *y = (int64_t)yoe + era * 400;
  doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
  mp = (5u * doy + 2u) / 153u;
  *d = doy - (153u * mp + 2u) / 5u + 1u;
  *m = mp < 10 ? mp + 3 : mp - 9;
  *y += *m <= 2;
}

static int digits_at(const char * s, size_t n, size_t at, size_t k,
    unsigned * out) {
  unsigned v = 0;
  size_t i;
  if (at + k > n) {
    return 0;
  }
  for (i = 0; i < k; i++) {
    if (s[at + i] < '0' || s[at + i] > '9') {
      return 0;
    }
    v = v * 10u + (unsigned)(s[at + i] - '0');
  }
  *out = v;
  return 1;
}

static unsigned month_days(unsigned y, unsigned m) {
  static const unsigned k[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) {
    return 29;
  }
  return k[m - 1];
}

/* `YYYY-MM-DD`, years 1 to 9999. */
static int parse_date_at(const char * s, size_t n, int64_t * out) {
  unsigned y;
  unsigned m;
  unsigned d;
  if (n < 10 || !digits_at(s, n, 0, 4, &y) || s[4] != '-' ||
      !digits_at(s, n, 5, 2, &m) || s[7] != '-' || !digits_at(s, n, 8, 2, &d) ||
      y < 1 || m < 1 || m > 12 || d < 1 || d > month_days(y, m)) {
    return 0;
  }
  *out = days_from_civil((int64_t)y, m, d);
  return 1;
}

/* `YYYY-MM-DDTHH:MM:SS` with an optional `.f` of one to three digits, then
 * `Z`: milliseconds since 1970-01-01T00:00Z. */
static int parse_datetime(const char * s, size_t n, int64_t * out) {
  int64_t days;
  unsigned hh;
  unsigned mm;
  unsigned ss;
  unsigned ms = 0;
  size_t at = 19;
  if (n < 20 || !parse_date_at(s, n, &days) || s[10] != 'T' ||
      !digits_at(s, n, 11, 2, &hh) || s[13] != ':' ||
      !digits_at(s, n, 14, 2, &mm) || s[16] != ':' ||
      !digits_at(s, n, 17, 2, &ss) || hh > 23 || mm > 59 || ss > 59) {
    return 0;
  }
  if (s[at] == '.') {
    size_t k = 0;
    size_t pad;
    at += 1;
    while (at + k < n && s[at + k] >= '0' && s[at + k] <= '9') {
      k += 1;
    }
    if (k < 1 || k > 3 || !digits_at(s, n, at, k, &ms)) {
      return 0;
    }
    for (pad = k; pad < 3; pad++) {
      ms *= 10u;
    }
    at += k;
  }
  if (at + 1 != n || s[at] != 'Z') {
    return 0;
  }
  *out = ((days * 24 + (int64_t)hh) * 60 + (int64_t)mm) * 60000 +
         (int64_t)ss * 1000 + (int64_t)ms;
  return 1;
}

static int text_ok(const char * s, size_t n) {
  size_t i = 0;
  while (i < n) {
    unsigned char c = (unsigned char)s[i];
    size_t need;
    uint32_t cp;
    uint32_t min;
    size_t j;
    if (c == 0) {
      return 0;
    }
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
      if (((unsigned char)s[i + j] & 0xc0u) != 0x80u) {
        return 0;
      }
      cp = (cp << 6) | ((unsigned char)s[i + j] & 0x3fu);
    }
    if (cp < min || cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu)) {
      return 0;
    }
    i += need;
  }
  return 1;
}

GDEFCORE_Result gdefcore_value_parse(int type, int scale, const char * text,
    size_t len, GDEFSTOR_Value * out) {
  if (out == NULL || (text == NULL && len != 0)) {
    return GDEFCORE_ERR_INVALID;
  }
  memset(out, 0, sizeof *out);
  if (text == NULL) {
    text = "";
  }
  if (type == 0) {
    type = GDEFSTOR_FIELD_TEXT;
  }
  out->type = type;
  switch (type) {
  case GDEFSTOR_FIELD_TEXT:
    if (len > GDEFSTOR_MODEL_MAX_VALUE_BYTES || !text_ok(text, len)) {
      return GDEFCORE_ERR_INVALID;
    }
    out->bytes = (const uint8_t *)text;
    out->len = len;
    return GDEFCORE_OK;
  case GDEFSTOR_FIELD_REFERENCE: {
    char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
    /* Core's references are its own public ids, held canonical. */
    if (gdefcore_id_canonical(text, len, canon) != GDEFCORE_OK ||
        memcmp(canon, text, GDEFCORE_PUBLIC_ID_LEN) != 0 ||
        len != GDEFCORE_PUBLIC_ID_LEN) {
      return GDEFCORE_ERR_INVALID;
    }
    out->bytes = (const uint8_t *)text;
    out->len = len;
    return GDEFCORE_OK;
  }
  case GDEFSTOR_FIELD_INTEGER:
    return parse_integer(text, len, &out->integer) ? GDEFCORE_OK
                                                    : GDEFCORE_ERR_INVALID;
  case GDEFSTOR_FIELD_DECIMAL:
    if (scale < 0 || scale > GDEFSTOR_MODEL_MAX_SCALE) {
      return GDEFCORE_ERR_INVALID;
    }
    return parse_decimal(text, len, scale, &out->integer) ? GDEFCORE_OK
                                                           : GDEFCORE_ERR_INVALID;
  case GDEFSTOR_FIELD_FLOAT:
    return parse_float(text, len, &out->real) ? GDEFCORE_OK
                                               : GDEFCORE_ERR_INVALID;
  case GDEFSTOR_FIELD_BOOLEAN:
    if (span_eq(text, len, "true", 4)) {
      out->integer = 1;
      return GDEFCORE_OK;
    }
    if (span_eq(text, len, "false", 5)) {
      out->integer = 0;
      return GDEFCORE_OK;
    }
    return GDEFCORE_ERR_INVALID;
  case GDEFSTOR_FIELD_DATE:
    return len == 10 && parse_date_at(text, len, &out->integer)
               ? GDEFCORE_OK
               : GDEFCORE_ERR_INVALID;
  case GDEFSTOR_FIELD_DATETIME:
    return parse_datetime(text, len, &out->integer) ? GDEFCORE_OK
                                                     : GDEFCORE_ERR_INVALID;
  default:
    return GDEFCORE_ERR_INVALID;
  }
}

int gdefcore_value_compare(const GDEFSTOR_Value * a, const GDEFSTOR_Value * b) {
  if (a == NULL || b == NULL) {
    return 0;
  }
  if (a->type == 0 || b->type == 0) {
    return (a->type != 0) - (b->type != 0);
  }
  switch (a->type) {
  case GDEFSTOR_FIELD_TEXT:
  case GDEFSTOR_FIELD_REFERENCE: {
    size_t n = a->len < b->len ? a->len : b->len;
    int c = n == 0 ? 0 : memcmp(a->bytes, b->bytes, n);
    if (c != 0) {
      return c < 0 ? -1 : 1;
    }
    return a->len < b->len ? -1 : (a->len > b->len ? 1 : 0);
  }
  case GDEFSTOR_FIELD_FLOAT:
    return a->real < b->real ? -1 : (a->real > b->real ? 1 : 0);
  default:
    return a->integer < b->integer ? -1 : (a->integer > b->integer ? 1 : 0);
  }
}

/* The canonical text of a value of a field of @p scale. */
static GDEFCORE_Result render(const GDEFCORE_Allocator * alloc,
    const GDEFSTOR_Value * v, int scale, GDEFCORE_Text * out) {
  char buf[64];
  int n = 0;
  memset(out, 0, sizeof *out);
  switch (v->type) {
  case GDEFSTOR_FIELD_TEXT:
  case GDEFSTOR_FIELD_REFERENCE:
    return text_set(alloc, out, (const char *)v->bytes, v->len);
  case GDEFSTOR_FIELD_INTEGER:
    n = snprintf(buf, sizeof buf, "%lld", (long long)v->integer);
    break;
  case GDEFSTOR_FIELD_DECIMAL: {
    uint64_t mag = v->integer < 0 ? (uint64_t)(-(v->integer + 1)) + 1u
                                  : (uint64_t)v->integer;
    uint64_t p = 1;
    int k;
    for (k = 0; k < scale; k++) {
      p *= 10u;
    }
    if (scale == 0) {
      n = snprintf(buf, sizeof buf, "%s%llu", v->integer < 0 ? "-" : "",
          (unsigned long long)mag);
    } else {
      n = snprintf(buf, sizeof buf, "%s%llu.%0*llu", v->integer < 0 ? "-" : "",
          (unsigned long long)(mag / p), scale, (unsigned long long)(mag % p));
    }
    break;
  }
  case GDEFSTOR_FIELD_FLOAT: {
    /* The shortest digits that read back as the same double, with the
     * locale's decimal point put back to a `.`. */
    const char * point = localeconv()->decimal_point;
    int prec;
    char tmp[64];
    for (prec = 1; prec <= 17; prec++) {
      double back;
      n = snprintf(buf, sizeof buf, "%.*g", prec, v->real);
      if (n <= 0 || (size_t)n >= sizeof buf) {
        return GDEFCORE_ERR_INTERNAL;
      }
      back = strtod(buf, NULL);
      if (back == v->real) {
        break;
      }
    }
    if (point != NULL && point[0] != '\0' && strcmp(point, ".") != 0) {
      const char * at = strstr(buf, point);
      if (at != NULL) {
        size_t pre = (size_t)(at - buf);
        int m = snprintf(tmp, sizeof tmp, "%.*s.%s", (int)pre, buf,
            at + strlen(point));
        if (m <= 0 || (size_t)m >= sizeof tmp) {
          return GDEFCORE_ERR_INTERNAL;
        }
        memcpy(buf, tmp, (size_t)m + 1);
        n = m;
      }
    }
    break;
  }
  case GDEFSTOR_FIELD_BOOLEAN:
    n = snprintf(buf, sizeof buf, "%s", v->integer ? "true" : "false");
    break;
  case GDEFSTOR_FIELD_DATE: {
    int64_t y;
    unsigned m;
    unsigned d;
    civil_from_days(v->integer, &y, &m, &d);
    n = snprintf(buf, sizeof buf, "%04lld-%02u-%02u", (long long)y, m, d);
    break;
  }
  case GDEFSTOR_FIELD_DATETIME: {
    int64_t ms = v->integer;
    int64_t days = ms >= 0 ? ms / 86400000 : -((-ms + 86399999) / 86400000);
    int64_t rest = ms - days * 86400000;
    int64_t y;
    unsigned m;
    unsigned d;
    civil_from_days(days, &y, &m, &d);
    if (rest % 1000 == 0) {
      n = snprintf(buf, sizeof buf, "%04lld-%02u-%02uT%02u:%02u:%02uZ",
          (long long)y, m, d, (unsigned)(rest / 3600000),
          (unsigned)(rest / 60000 % 60), (unsigned)(rest / 1000 % 60));
    } else {
      n = snprintf(buf, sizeof buf, "%04lld-%02u-%02uT%02u:%02u:%02u.%03uZ",
          (long long)y, m, d, (unsigned)(rest / 3600000),
          (unsigned)(rest / 60000 % 60), (unsigned)(rest / 1000 % 60),
          (unsigned)(rest % 1000));
    }
    break;
  }
  default:
    return GDEFCORE_ERR_CORRUPT;
  }
  if (n <= 0 || (size_t)n >= sizeof buf) {
    return GDEFCORE_ERR_INTERNAL;
  }
  return text_set(alloc, out, buf, (size_t)n);
}

GDEFCORE_Result gdefcore_ent_value_text(const GDEFCORE_Allocator * alloc,
    const GDEFSTOR_Value * value, int scale, GDEFCORE_Text * out) {
  return render(alloc, value, scale, out);
}

GDEFCORE_Result gdefcore_ent_value_check(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * decl, const char * text, size_t len,
    GDEFCORE_Text * out_canonical) {
  GDEFSTOR_Value v;
  GDEFCORE_Result rc;
  char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
  int type = decl->personal ? GDEFSTOR_FIELD_TEXT : decl->type;
  if (type == GDEFSTOR_FIELD_REFERENCE &&
      gdefcore_id_canonical(text, len, canon) == GDEFCORE_OK) {
    /* A reference is written in any spelling of an id, kept canonical. */
    text = canon;
    len = GDEFCORE_PUBLIC_ID_LEN;
  }
  rc = gdefcore_value_parse(type, decl->scale, text, len, &v);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  return render(alloc, &v, decl->scale, out_canonical);
}

/* ---- entities ------------------------------------------------------------- */

GDEFCORE_Result gdefcore_ent_lookup(GDEFCORE_Catalog * cat, const char * canon,
    GDEFCORE_EntLook * out) {
  GDEFSTOR_Entity * e = NULL;
  GDEFSTOR_Draft * d = NULL;
  GDEFSTOR_Result src;
  memset(out, 0, sizeof *out);
  src = gdefstor_entity_get(cat->store, (const char *)cat->tenant,
      cat->tenant_len, canon, GDEFCORE_PUBLIC_ID_LEN, &e);
  if (src == GDEFSTOR_OK) {
    GDEFSTOR_EntityInfo info;
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    if (gdefstor_entity_info(e, &info) != GDEFSTOR_OK ||
        info.type_len >= sizeof out->type ||
        info.creator_len >= sizeof out->creator ||
        info.source_language_len >= sizeof out->source) {
      gdefstor_entity_free(e);
      return GDEFCORE_ERR_CORRUPT;
    }
    out->exists = 1;
    memcpy(out->type, info.type, info.type_len);
    out->type_len = info.type_len;
    memcpy(out->creator, info.creator, info.creator_len);
    out->creator_len = info.creator_len;
    out->revision = info.revision;
    memcpy(out->source, info.source_language, info.source_language_len);
    out->source_len = info.source_language_len;
    out->published = info.published != 0;
    out->deleted = info.deleted != 0;
    out->created_ms = info.created_ms;
    gdefstor_entity_free(e);
  } else if (src != GDEFSTOR_ERR_INVALID) {
    return gdefcore_ent_map(src);
  }
  src = gdefstor_draft_get(cat->store, (const char *)cat->tenant,
      cat->tenant_len, canon, GDEFCORE_PUBLIC_ID_LEN, &d);
  if (src == GDEFSTOR_OK) {
    GDEFSTOR_DraftInfo info;
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    if (gdefstor_draft_info(d, &info) != GDEFSTOR_OK) {
      gdefstor_draft_free(d);
      return GDEFCORE_ERR_CORRUPT;
    }
    out->has_draft = 1;
    out->draft_base = info.base_revision;
    if (!out->exists) {
      if (info.type_len >= sizeof out->type) {
        gdefstor_draft_free(d);
        return GDEFCORE_ERR_CORRUPT;
      }
      out->reserved = 1;
      memcpy(out->type, info.type, info.type_len);
      out->type_len = info.type_len;
    }
    gdefstor_draft_free(d);
  } else if (src != GDEFSTOR_ERR_INVALID) {
    return gdefcore_ent_map(src);
  }
  if (!out->exists && !out->reserved) {
    return GDEFCORE_ERR_INVALID;
  }
  out->type[out->type_len] = '\0';
  out->creator[out->creator_len] = '\0';
  return GDEFCORE_OK;
}

static GDEFCORE_Lang * doc_lang(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Doc * doc, const char * lang, size_t lang_len, int add) {
  size_t i;
  GDEFCORE_Lang * next;
  for (i = 0; i < doc->nlangs; i++) {
    if (span_eq(doc->langs[i].lang.p, doc->langs[i].lang.n, lang, lang_len)) {
      return &doc->langs[i];
    }
  }
  if (!add) {
    return NULL;
  }
  next = (GDEFCORE_Lang *)gcu_allocator_realloc(alloc, doc->langs,
      (doc->nlangs + 1) * sizeof *next);
  if (next == NULL) {
    return NULL;
  }
  doc->langs = next;
  memset(&doc->langs[doc->nlangs], 0, sizeof doc->langs[doc->nlangs]);
  if (text_set(alloc, &doc->langs[doc->nlangs].lang, lang, lang_len) !=
      GDEFCORE_OK) {
    return NULL;
  }
  doc->nlangs += 1;
  if (gdefcore_ent_doc_source(alloc, doc, lang, lang_len) != GDEFCORE_OK) {
    return NULL;
  }
  return &doc->langs[doc->nlangs - 1];
}

/* Append a value to field @p name of a language; @p has_id: it is an item
 * of a multiple field, with id @p id. */
GDEFCORE_Result gdefcore_ent_lang_add(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Lang * l, const char * name, size_t name_len,
    const GDEFCORE_Text * value, int has_id, uint64_t id,
    const char * subject, size_t subject_len) {
  GDEFCORE_Vals * slot = NULL;
  GDEFCORE_Text * vals;
  size_t i;
  for (i = 0; i < l->nfields; i++) {
    if (span_eq(l->fields[i].name.p, l->fields[i].name.n, name, name_len)) {
      slot = &l->fields[i];
      break;
    }
  }
  if (slot == NULL) {
    GDEFCORE_Vals * next = (GDEFCORE_Vals *)gcu_allocator_realloc(alloc,
        l->fields, (l->nfields + 1) * sizeof *next);
    if (next == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    l->fields = next;
    slot = &l->fields[l->nfields];
    memset(slot, 0, sizeof *slot);
    if (text_set(alloc, &slot->name, name, name_len) != GDEFCORE_OK) {
      return GDEFCORE_ERR_OOM;
    }
    l->nfields += 1;
  }
  if (has_id && (slot->ids != NULL || slot->nvals == 0)) {
    uint64_t * ids = (uint64_t *)gcu_allocator_realloc(alloc, slot->ids,
        (slot->nvals + 1) * sizeof *ids);
    if (ids == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    slot->ids = ids;
    slot->ids[slot->nvals] = id;
  } else if (slot->ids != NULL) {
    return GDEFCORE_ERR_CORRUPT; /* a single value among items */
  }
  if (subject_len > 0 || slot->subjects != NULL) {
    /* One subject per value, kept beside the values once one has any. */
    GDEFCORE_Text * subs = (GDEFCORE_Text *)gcu_allocator_realloc(alloc,
        slot->subjects, (slot->nvals + 1) * sizeof *subs);
    if (subs == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    if (slot->subjects == NULL) {
      memset(subs, 0, (slot->nvals + 1) * sizeof *subs);
    }
    slot->subjects = subs;
    memset(&slot->subjects[slot->nvals], 0, sizeof *subs);
    if (subject_len > 0 &&
        text_set(alloc, &slot->subjects[slot->nvals], subject, subject_len) !=
            GDEFCORE_OK) {
      return GDEFCORE_ERR_OOM;
    }
  }
  vals = (GDEFCORE_Text *)gcu_allocator_realloc(alloc, slot->vals,
      (slot->nvals + 1) * sizeof *vals);
  if (vals == NULL) {
    if (slot->subjects != NULL) {
      text_clear(alloc, &slot->subjects[slot->nvals]);
    }
    return GDEFCORE_ERR_OOM;
  }
  slot->vals = vals;
  slot->vals[slot->nvals] = *value;
  slot->nvals += 1;
  return GDEFCORE_OK;
}

/* The port's description of the field at @p path, or CORRUPT. */
static GDEFCORE_Result field_at(const GDEFSTOR_Type * type, const char * path,
    size_t path_len, GDEFSTOR_FieldInfo * info) {
  size_t fi = 0;
  memset(info, 0, sizeof *info);
  info->size = sizeof *info;
  if (gdefstor_type_find(type, path, path_len, &fi) != GDEFSTOR_OK ||
      gdefstor_type_field(type, fi, info) != GDEFSTOR_OK) {
    return GDEFCORE_ERR_CORRUPT;
  }
  return GDEFCORE_OK;
}

/* The path of every item of a port tree: the path of the field it sits
 * under ("" for the root). A parent comes before its children. */
static GDEFCORE_Result port_paths(const GDEFCORE_Allocator * alloc,
    const GDEFSTOR_Tree * tree, GDEFCORE_Text ** out) {
  size_t n = gdefstor_tree_item_count(tree);
  GDEFCORE_Text * paths;
  size_t i;
  *out = NULL;
  paths = (GDEFCORE_Text *)gcu_allocator_calloc(alloc, n == 0 ? 1 : n,
      sizeof *paths);
  if (paths == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; i < n; i++) {
    GDEFSTOR_TreeItem it;
    const GDEFCORE_Text * up;
    size_t len;
    char * p;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    if (gdefstor_tree_item(tree, i, &it) != GDEFSTOR_OK ||
        (i > 0 && it.parent >= i)) {
      size_t k;
      for (k = 0; k < i; k++) {
        text_clear(alloc, &paths[k]);
      }
      gcu_allocator_free(alloc, paths);
      return GDEFCORE_ERR_CORRUPT;
    }
    up = i == 0 ? NULL : &paths[it.parent];
    len = i == 0 ? 0
                 : up->n + (up->n > 0 ? 1 : 0) + it.field_len;
    p = (char *)gcu_allocator_malloc(alloc, len + 1);
    if (p == NULL) {
      size_t k;
      for (k = 0; k < i; k++) {
        text_clear(alloc, &paths[k]);
      }
      gcu_allocator_free(alloc, paths);
      return GDEFCORE_ERR_OOM;
    }
    if (up != NULL && up->n > 0) {
      memcpy(p, up->p, up->n);
      p[up->n] = '.';
    }
    if (i > 0) {
      memcpy(p + len - it.field_len, it.field, it.field_len);
    }
    p[len] = '\0';
    paths[i].p = p;
    paths[i].n = len;
  }
  *out = paths;
  return GDEFCORE_OK;
}

static void paths_free(const GDEFCORE_Allocator * alloc, GDEFCORE_Text * paths,
    size_t n) {
  size_t i;
  for (i = 0; paths != NULL && i < n; i++) {
    text_clear(alloc, &paths[i]);
  }
  gcu_allocator_free(alloc, paths);
}

/* The path of value @p field of an item at @p item_path. */
static GDEFCORE_Result join_path(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Text * item_path, const char * field, size_t field_len,
    GDEFCORE_Text * out) {
  size_t n = item_path->n + (item_path->n > 0 && field_len > 0 ? 1 : 0) +
             field_len;
  char * p = (char *)gcu_allocator_malloc(alloc, n + 1);
  memset(out, 0, sizeof *out);
  if (p == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  if (item_path->n > 0) {
    memcpy(p, item_path->p, item_path->n);
  }
  if (item_path->n > 0 && field_len > 0) {
    p[item_path->n] = '.';
  }
  if (field_len > 0) {
    memcpy(p + n - field_len, field, field_len);
  }
  p[n] = '\0';
  out->p = p;
  out->n = n;
  return GDEFCORE_OK;
}

/* The per-language lists of item @p at of @p tree, an item of type field
 * @p of (::GDEFSTOR_TYPE_ROOT: the root), into @p l: onto item @p gi of its
 * groups, or (the root's lists of values) as a field with none. */
static GDEFCORE_Result lists_into(const GDEFCORE_Allocator * alloc,
    const GDEFSTOR_Type * type, const GDEFSTOR_Tree * tree, size_t at,
    size_t of, size_t gi, GDEFCORE_Lang * l) {
  size_t n = gdefstor_type_field_count(type);
  size_t f;
  GDEFCORE_Result rc = GDEFCORE_OK;
  for (f = 0; rc == GDEFCORE_OK && f < n; f++) {
    GDEFSTOR_FieldInfo info;
    int has = 0;
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    if (gdefstor_type_field(type, f, &info) != GDEFSTOR_OK) {
      return GDEFCORE_ERR_CORRUPT;
    }
    if (info.parent != of ||
        (info.flags & GDEFSTOR_FIELD_PER_LANGUAGE) == 0) {
      continue;
    }
    if (gdefstor_tree_has_list(tree, at, info.name, info.name_len, &has) !=
        GDEFSTOR_OK) {
      return GDEFCORE_ERR_CORRUPT;
    }
    if (!has) {
      continue;
    }
    if (at == 0 && info.type != GDEFSTOR_FIELD_GROUP) {
      rc = gdefcore_ent_lang_empty(alloc, l, info.name, info.name_len);
      continue;
    }
    if (l->groups == NULL) {
      rc = gdefcore_ent_tree_new(alloc, &l->groups);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_tree_set_list(l->groups, at == 0 ? 0 : gi, info.name,
          info.name_len);
    }
  }
  return rc;
}

/*
 * A tree's values into language @p l of a doc, each in its canonical text:
 * the root's values and the items of the root's multiple fields (with their
 * ids) as the language's fields, and every item of a group, at any depth,
 * into the language's group tree, under its id (story S6d).
 */
static GDEFCORE_Result tree_into(const GDEFCORE_Allocator * alloc,
    const GDEFSTOR_Type * type, const GDEFSTOR_Tree * tree, GDEFCORE_Lang * l) {
  size_t items = gdefstor_tree_item_count(tree);
  GDEFCORE_Text * paths = NULL;
  size_t * gmap = NULL;
  size_t i;
  GDEFCORE_Result rc = port_paths(alloc, tree, &paths);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  gmap = (size_t *)gcu_allocator_calloc(alloc, items == 0 ? 1 : items,
      sizeof *gmap);
  if (gmap == NULL) {
    paths_free(alloc, paths, items);
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; rc == GDEFCORE_OK && i < items; i++) {
    GDEFSTOR_TreeItem it;
    GDEFSTOR_FieldInfo under;
    size_t k;
    size_t gi = SIZE_MAX;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    gmap[i] = SIZE_MAX;
    if (gdefstor_tree_item(tree, i, &it) != GDEFSTOR_OK) {
      rc = GDEFCORE_ERR_CORRUPT;
      break;
    }
    memset(&under, 0, sizeof under);
    if (i > 0) {
      rc = field_at(type, paths[i].p, paths[i].n, &under);
      if (rc != GDEFCORE_OK) {
        break;
      }
    }
    if (i > 0 && (it.parent != 0 || under.type == GDEFSTOR_FIELD_GROUP)) {
      /* An item of a group, or anything under one: the language's groups. */
      size_t parent = it.parent == 0 ? 0 : gmap[it.parent];
      if (parent == SIZE_MAX) {
        rc = GDEFCORE_ERR_CORRUPT;
        break;
      }
      if (under.type != GDEFSTOR_FIELD_GROUP && it.value_count == 0) {
        continue; /* a shared list's item with no translation */
      }
      if (l->groups == NULL) {
        rc = gdefcore_ent_tree_new(alloc, &l->groups);
        if (rc != GDEFCORE_OK) {
          break;
        }
      }
      rc = gdefcore_tree_add(l->groups, parent, it.field, it.field_len, it.id,
          &gi);
      if (rc != GDEFCORE_OK) {
        break;
      }
      gmap[i] = gi;
    }
    if (rc == GDEFCORE_OK) {
      /* The item's per-language lists, empty ones included. */
      size_t of = GDEFSTOR_TYPE_ROOT;
      if (i == 0 ||
          gdefstor_type_find(type, paths[i].p, paths[i].n, &of) ==
              GDEFSTOR_OK) {
        rc = lists_into(alloc, type, tree, i, of, gi, l);
      }
    }
    for (k = 0; rc == GDEFCORE_OK && k < it.value_count; k++) {
      const char * field = NULL;
      size_t field_len = 0;
      GDEFSTOR_Value v;
      GDEFCORE_Text text;
      GDEFCORE_Text path;
      GDEFSTOR_FieldInfo info;
      memset(&v, 0, sizeof v);
      if (gdefstor_tree_value(tree, i, k, &field, &field_len, &v) !=
          GDEFSTOR_OK) {
        rc = GDEFCORE_ERR_CORRUPT;
        break;
      }
      if (v.type == 0) {
        continue;
      }
      rc = join_path(alloc, &paths[i], field, field_len, &path);
      if (rc != GDEFCORE_OK) {
        break;
      }
      rc = field_at(type, path.p, path.n, &info);
      text_clear(alloc, &path);
      if (rc != GDEFCORE_OK) {
        break;
      }
      rc = render(alloc, &v, info.scale, &text);
      if (rc != GDEFCORE_OK) {
        break;
      }
      if (gi != SIZE_MAX) {
        rc = gdefcore_ent_tree_put(l->groups, gi, field, field_len, text.p,
            text.n, (const char *)v.subject, v.subject_len);
        text_clear(alloc, &text);
      } else if (i > 0) {
        /* A multiple's item: its own value, under the field it sits in. */
        rc = gdefcore_ent_lang_add(alloc, l, it.field, it.field_len, &text, 1,
            it.id, (const char *)v.subject, v.subject_len);
        if (rc != GDEFCORE_OK) {
          text_clear(alloc, &text);
        }
      } else {
        rc = gdefcore_ent_lang_add(alloc, l, field, field_len, &text, 0, 0,
            (const char *)v.subject, v.subject_len);
        if (rc != GDEFCORE_OK) {
          text_clear(alloc, &text);
        }
      }
    }
  }
  gcu_allocator_free(alloc, gmap);
  paths_free(alloc, paths, items);
  return rc;
}

static GDEFCORE_Result load_port_type(GDEFCORE_Catalog * cat, const char * name,
    size_t name_len, GDEFSTOR_Type ** out) {
  return gdefcore_ent_map(gdefstor_type_get(cat->store,
      (const char *)cat->tenant, cat->tenant_len, name, name_len, out));
}

/* Replace (or add) language @p lang of @p doc with @p tree's values. */
static GDEFCORE_Result doc_put_tree(const GDEFCORE_Allocator * alloc,
    const GDEFSTOR_Type * type, GDEFCORE_Doc * doc, const char * lang,
    size_t lang_len, const GDEFSTOR_Tree * tree) {
  GDEFCORE_Lang * l = doc_lang(alloc, doc, lang, lang_len, 1);
  size_t j;
  if (l == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (j = 0; j < l->nfields; j++) {
    gdefcore_ent_vals_clear(alloc, &l->fields[j]);
    text_clear(alloc, &l->fields[j].name);
  }
  gcu_allocator_free(alloc, l->fields);
  l->fields = NULL;
  l->nfields = 0;
  gdefcore_tree_free(l->groups);
  l->groups = NULL;
  return tree_into(alloc, type, tree, l);
}

GDEFCORE_Result gdefcore_ent_read_doc(GDEFCORE_Catalog * cat,
    const char * canon, uint64_t revision, int draft, GDEFCORE_Doc * out) {
  GDEFCORE_EntLook look;
  GDEFCORE_Result rc;
  memset(out, 0, sizeof *out);
  rc = gdefcore_ent_lookup(cat, canon, &look);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  return gdefcore_ent_read_doc_look(cat, canon, &look, revision, draft, out);
}

GDEFCORE_Result gdefcore_ent_read_doc_look(GDEFCORE_Catalog * cat,
    const char * canon, const GDEFCORE_EntLook * known, uint64_t revision,
    int draft, GDEFCORE_Doc * out) {
  GDEFCORE_EntLook look = *known;
  GDEFSTOR_Type * type = NULL;
  GDEFSTOR_Languages * langs = NULL;
  GDEFSTOR_History * history = NULL;
  int upcasts;
  GDEFCORE_Result rc;
  size_t i;
  memset(out, 0, sizeof *out);
  gcu_atomic_size_fetch_add(&cat->doc_reads, 1);
  rc = load_port_type(cat, look.type, look.type_len, &type);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  /* A component that declares upcasters reads what was written at an older
   * version through them (AD-15): each tree is read in the shape of the
   * revision that wrote it, which its history's stamps say. */
  upcasts = gdefcore_ent_upcasts(cat, look.type, look.type_len);
  if (upcasts && look.exists && look.revision > 0) {
    rc = gdefcore_ent_map(gdefstor_entity_history(cat->store,
        (const char *)cat->tenant, cat->tenant_len, canon,
        GDEFCORE_PUBLIC_ID_LEN, NULL, 0, &history));
    if (rc != GDEFCORE_OK) {
      gdefstor_type_free(type);
      return rc;
    }
  }
  /* The stored source comes before any language is read. */
  rc = gdefcore_ent_doc_source(cat->alloc, out, look.source, look.source_len);
  if (rc != GDEFCORE_OK) {
    gdefstor_history_free(history);
    gdefstor_type_free(type);
    return rc;
  }
  /* A cleared entity reads as one with no content now; its history stays. */
  if (draft != GDEFCORE_READ_DRAFT_ONLY && look.exists && look.revision > 0 &&
      revision <= look.revision && !(revision == 0 && look.deleted)) {
    rc = gdefcore_ent_map(gdefstor_entity_languages(cat->store,
        (const char *)cat->tenant, cat->tenant_len, canon,
        GDEFCORE_PUBLIC_ID_LEN, revision, &langs));
    for (i = 0; rc == GDEFCORE_OK && i < gdefstor_languages_count(langs); i++) {
      const char * lang = NULL;
      size_t lang_len = 0;
      GDEFSTOR_Tree * tree = NULL;
      if (gdefstor_languages_get(langs, i, &lang, &lang_len) != GDEFSTOR_OK) {
        rc = GDEFCORE_ERR_CORRUPT;
        break;
      }
      rc = gdefcore_ent_map(gdefstor_entity_tree(cat->store,
          (const char *)cat->tenant, cat->tenant_len, canon,
          GDEFCORE_PUBLIC_ID_LEN, lang, lang_len, revision, &tree));
      if (rc == GDEFCORE_OK && history != NULL) {
        char stamp[GDEFSTOR_SCHEMA_MAX_BYTES + 1];
        size_t stamp_len = 0;
        rc = gdefcore_ent_tree_stamp(history,
            revision == 0 ? look.revision : revision, stamp, &stamp_len);
        if (rc == GDEFCORE_OK) {
          rc = gdefcore_ent_upcast(cat, look.type, look.type_len, type, stamp,
              stamp_len, tree);
        }
      }
      if (rc == GDEFCORE_OK) {
        rc = doc_put_tree(cat->alloc, type, out, lang, lang_len, tree);
      }
      gdefstor_tree_free(tree);
    }
    gdefstor_languages_free(langs);
  } else if (revision != 0 && (!look.exists || revision > look.revision)) {
    rc = GDEFCORE_ERR_INVALID;
  }
  if (rc == GDEFCORE_OK && draft && look.has_draft) {
    GDEFSTOR_Draft * d = NULL;
    GDEFSTOR_DraftInfo info;
    rc = gdefcore_ent_map(gdefstor_draft_get(cat->store,
        (const char *)cat->tenant, cat->tenant_len, canon,
        GDEFCORE_PUBLIC_ID_LEN, &d));
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    if (rc == GDEFCORE_OK && gdefstor_draft_info(d, &info) != GDEFSTOR_OK) {
      rc = GDEFCORE_ERR_CORRUPT;
    }
    if (rc == GDEFCORE_OK) {
      /* The draft's mark, before its trees are read: they come sorted by
       * tag, so their order does not say which was staged first. */
      rc = gdefcore_ent_doc_source(cat->alloc, out, info.source_language,
          info.source_language_len);
    }
    for (i = 0; rc == GDEFCORE_OK && i < info.language_count; i++) {
      GDEFSTOR_DraftTree dt;
      GDEFSTOR_Tree * tree = NULL;
      memset(&dt, 0, sizeof dt);
      dt.size = sizeof dt;
      if (gdefstor_draft_tree(d, i, &dt) != GDEFSTOR_OK) {
        rc = GDEFCORE_ERR_CORRUPT;
        break;
      }
      rc = gdefcore_ent_map(gdefstor_tree_from_json(type, dt.json, dt.json_len,
          NULL, &tree));
      if (rc == GDEFCORE_OK && upcasts) {
        /* A draft is in the shape of the version it was put at. */
        rc = gdefcore_ent_upcast(cat, look.type, look.type_len, type,
            info.schema, info.schema_len, tree);
      }
      if (rc == GDEFCORE_OK) {
        rc = doc_put_tree(cat->alloc, type, out, dt.language, dt.language_len,
            tree);
      }
      gdefstor_tree_free(tree);
    }
    gdefstor_draft_free(d);
  }
  gdefstor_history_free(history);
  gdefstor_type_free(type);
  if (rc != GDEFCORE_OK) {
    gdefcore_ent_doc_free(cat->alloc, out);
  }
  return rc;
}

/* ---- personal values on the port (stories S6c, S7) ----------------------- */

static const GDEFCORE_SealNote * find_note(const GDEFCORE_Seals * seals,
    const char * text, size_t len) {
  size_t i;
  for (i = 0; seals != NULL && i < seals->nnotes; i++) {
    if (span_eq(seals->notes[i].text.p, seals->notes[i].text.n, text, len)) {
      return &seals->notes[i];
    }
  }
  return NULL;
}

static int value_is(const GDEFSTOR_Value * v, const char * text, size_t len) {
  return v->type != 0 && v->subject_len == GDEFCORE_PUBLIC_ID_LEN &&
         span_eq((const char *)v->bytes, v->len, text, len);
}

/* Whether value @p field of an item at @p item_path is the field at @p path. */
static int path_is(const GDEFCORE_Text * item_path, const char * field,
    size_t field_len, const char * path, size_t path_len) {
  if (field_len == 0) {
    return span_eq(item_path->p, item_path->n, path, path_len);
  }
  if (item_path->n == 0) {
    return span_eq(field, field_len, path, path_len);
  }
  return path_len == item_path->n + 1 + field_len &&
         memcmp(path, item_path->p, item_path->n) == 0 &&
         path[item_path->n] == '.' &&
         memcmp(path + item_path->n + 1, field, field_len) == 0;
}

/* Calls @p fn with each value of @p tree of the field at @p path, at any
 * depth (story S6d: a field is its path, not its name), until it returns 1. */
typedef int (*ValueFn)(const GDEFSTOR_Value * v, void * user);

static int each_value_at(const GDEFCORE_Allocator * alloc,
    const GDEFSTOR_Tree * tree, const char * path, size_t path_len,
    ValueFn fn, void * user) {
  size_t n = tree == NULL ? 0 : gdefstor_tree_item_count(tree);
  GDEFCORE_Text * paths = NULL;
  size_t i;
  int hit = 0;
  if (n == 0 || port_paths(alloc, tree, &paths) != GDEFCORE_OK) {
    return 0;
  }
  for (i = 0; i < n && !hit; i++) {
    GDEFSTOR_TreeItem it;
    size_t k;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    if (gdefstor_tree_item(tree, i, &it) != GDEFSTOR_OK) {
      break;
    }
    for (k = 0; k < it.value_count && !hit; k++) {
      const char * f = NULL;
      size_t fn_len = 0;
      GDEFSTOR_Value v;
      memset(&v, 0, sizeof v);
      if (gdefstor_tree_value(tree, i, k, &f, &fn_len, &v) != GDEFSTOR_OK) {
        continue;
      }
      if (path_is(&paths[i], f, fn_len, path, path_len)) {
        hit = fn(&v, user);
      }
    }
  }
  paths_free(alloc, paths, n);
  return hit;
}

typedef struct SubjectAsk {
  const char * text;
  size_t len;
  char * out;
} SubjectAsk;

static int subject_of(const GDEFSTOR_Value * v, void * user) {
  SubjectAsk * a = (SubjectAsk *)user;
  if (!value_is(v, a->text, a->len)) {
    return 0;
  }
  memcpy(a->out, v->subject, GDEFCORE_PUBLIC_ID_LEN);
  a->out[GDEFCORE_PUBLIC_ID_LEN] = '\0';
  return 1;
}

/* The subject @p tree gives @p text as a value of the field at @p path, at
 * any depth, copied to @p out. 0 when it holds no such value. */
static int tree_subject(const GDEFCORE_Allocator * alloc,
    const GDEFSTOR_Tree * tree, const char * path, size_t path_len,
    const char * text, size_t len, char out[GDEFCORE_PUBLIC_ID_LEN + 1]) {
  SubjectAsk a;
  a.text = text;
  a.len = len;
  a.out = out;
  return each_value_at(alloc, tree, path, path_len, subject_of, &a);
}

GDEFCORE_Result gdefcore_ent_own_subject(GDEFCORE_Catalog * cat,
    const char * canon, char out[GDEFCORE_PUBLIC_ID_LEN + 1], int * out_found) {
  int found = 0;
  uint8_t * bytes = NULL;
  size_t len = 0;
  GDEFCORE_Result rc = gdefcore_ent_map(gdefstor_record_get(cat->store,
      (const char *)cat->tenant, cat->tenant_len, GDEFCORE_ENT_SUBJECT_NS,
      sizeof GDEFCORE_ENT_SUBJECT_NS - 1, canon, GDEFCORE_PUBLIC_ID_LEN, &found,
      &bytes, &len, NULL, NULL));
  *out_found = 0;
  out[0] = '\0';
  if (rc == GDEFCORE_OK && found) {
    char canon_sid[GDEFCORE_PUBLIC_ID_LEN + 1];
    if (len != GDEFCORE_PUBLIC_ID_LEN ||
        gdefcore_id_canonical((const char *)bytes, len, canon_sid) !=
            GDEFCORE_OK ||
        memcmp(canon_sid, bytes, GDEFCORE_PUBLIC_ID_LEN) != 0) {
      rc = GDEFCORE_ERR_CORRUPT;
    } else {
      memcpy(out, canon_sid, GDEFCORE_PUBLIC_ID_LEN + 1);
      *out_found = 1;
    }
  }
  gdefstor_bytes_free(NULL, bytes);
  return rc;
}

/*
 * The subject of personal value @p text of the field at @p path, and for a
 * save its MAC (GDEFCORE_Seals says where each comes from). The declaration
 * names the subject (AD-19, story S7): @p source, the value of the field's
 * subject reference in the same item (NULL when the field names none), else
 * the entity's own subject. @p was is the value the current tree holds at
 * this place, if any: @p text that is the same bytes is unchanged, and the
 * port carries its blind row if it gets a new version at all; @p text that
 * opens to the same plaintext as it, for the same subject, is unchanged too,
 * and *out_keep says to store @p was's ciphertext in its place, so that the
 * port sees no change (AD-19: encryption is randomized, and whether a value
 * changed is decided on the plaintext at write time).
 */
static GDEFCORE_Result seal_value(GDEFCORE_Seals * seals, const char * path,
    size_t path_len, const char * text, size_t len, const GDEFSTOR_Value * was,
    const GDEFCORE_Text * source, char subject[GDEFCORE_PUBLIC_ID_LEN + 1],
    uint8_t mac[GDEFSTOR_BLIND_MAC_BYTES], int * out_has_mac,
    int * out_keep) {
  const GDEFCORE_SealNote * note = find_note(seals, text, len);
  int erased = 0;
  GDEFCORE_Result rc;
  *out_has_mac = 0;
  *out_keep = 0;
  if (source != NULL) {
    /* The declaration names the subject: the reference in the same item. */
    if (source->n != GDEFCORE_PUBLIC_ID_LEN) {
      seals->unknown = 1;
      return GDEFCORE_ERR_INVALID;
    }
    memcpy(subject, source->p, GDEFCORE_PUBLIC_ID_LEN);
    subject[GDEFCORE_PUBLIC_ID_LEN] = '\0';
  } else if (seals->own[0] != '\0') {
    /* Else the entity's own subject, kept with it (story S7). */
    memcpy(subject, seals->own, GDEFCORE_PUBLIC_ID_LEN + 1);
  } else {
    /* A sealed text from nowhere: nothing says whose it is (AD-19). */
    seals->unknown = 1;
    return GDEFCORE_ERR_INVALID;
  }
  if (note != NULL &&
      !span_eq(note->subject, GDEFCORE_PUBLIC_ID_LEN, subject,
          GDEFCORE_PUBLIC_ID_LEN)) {
    /* Sealed for someone the declaration does not name here. */
    seals->unknown = 1;
    return GDEFCORE_ERR_INVALID;
  }
  if (was != NULL && value_is(was, text, len)) {
    /* The value the place holds, as it is stored: unchanged, as long as it
     * is still the person the declaration names (a reference that moved to
     * someone else needs the value sealed for them). */
    if (!span_eq((const char *)was->subject, was->subject_len, subject,
            GDEFCORE_PUBLIC_ID_LEN)) {
      seals->unknown = 1;
      return GDEFCORE_ERR_INVALID;
    }
    return GDEFCORE_OK;
  }
  if (!seals->index) {
    return GDEFCORE_OK;
  }
  /* A new text, so (unless it opens to what the place holds) a new version
   * and a new blind row, and only while the subject's key exists: asked
   * here, inside the write, so that an erasure whose blind deletion ran
   * before this write began is seen. */
  if (seals->subjects == NULL) {
    seals->unknown = 1;
    return GDEFCORE_ERR_INVALID;
  }
  rc = gdefcore_subject_erased(seals->subjects, subject, GDEFCORE_PUBLIC_ID_LEN,
      &erased);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (erased) {
    seals->erased = 1;
    return GDEFCORE_ERR_INVALID;
  }
  if (note != NULL && note->has_mac) {
    memcpy(mac, note->mac, GDEFSTOR_BLIND_MAC_BYTES);
  } else {
    rc = gdefcore_subject_mac_sealed(seals->subjects, subject,
        GDEFCORE_PUBLIC_ID_LEN, path, path_len, text, len, mac);
    if (rc == GDEFCORE_ERR_INVALID) {
      /* It does not open under the key of the subject the declaration
       * names, for this field: not that person's value (AD-19). */
      seals->unknown = 1;
      return GDEFCORE_ERR_INVALID;
    }
    if (rc != GDEFCORE_OK) {
      return rc;
    }
  }
  if (was != NULL && was->type != 0 && was->bytes != NULL &&
      span_eq((const char *)was->subject, was->subject_len, subject,
          GDEFCORE_PUBLIC_ID_LEN)) {
    /* Unchanged is decided on the plaintext: the MAC under the tenant's
     * blind-index key is a function of it, so the two values are the same
     * plaintext exactly when their MACs are equal. */
    uint8_t now_mac[GDEFSTOR_BLIND_MAC_BYTES];
    rc = gdefcore_subject_mac_sealed(seals->subjects, subject,
        GDEFCORE_PUBLIC_ID_LEN, path, path_len, (const char *)was->bytes,
        was->len, now_mac);
    if (rc == GDEFCORE_OK &&
        memcmp(now_mac, mac, GDEFSTOR_BLIND_MAC_BYTES) == 0) {
      *out_keep = 1;
      memset(now_mac, 0, sizeof now_mac);
      return GDEFCORE_OK;
    }
    memset(now_mac, 0, sizeof now_mac);
    if (rc != GDEFCORE_OK && rc != GDEFCORE_ERR_INVALID) {
      return rc;
    }
  }
  *out_has_mac = 1;
  return GDEFCORE_OK;
}

/* Set @p value on item @p item, as field @p at (NULL: the item's own value),
 * the field at @p path: for a personal field, with its subject and, where
 * seal_value() gives one, its MAC. @p was is what the current tree holds at
 * this place, or NULL. */
static GDEFCORE_Result set_value(GDEFSTOR_Tree * tree, size_t item,
    const GDEFSTOR_FieldInfo * info, const char * at, size_t at_len,
    const char * path, size_t path_len, GDEFSTOR_Value * v, const char * text,
    size_t len, GDEFCORE_Seals * seals, const GDEFSTOR_Value * was,
    const GDEFCORE_Text * source) {
  char subject[GDEFCORE_PUBLIC_ID_LEN + 1];
  uint8_t mac[GDEFSTOR_BLIND_MAC_BYTES];
  int has_mac = 0;
  int keep = 0;
  GDEFCORE_Result rc;
  if ((info->flags & GDEFSTOR_FIELD_PERSONAL) == 0) {
    return gdefcore_ent_map(gdefstor_tree_set(tree, item, at, at_len, v));
  }
  if (seals == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  rc = seal_value(seals, path, path_len, text, len, was, source, subject, mac,
      &has_mac, &keep);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (keep) {
    /* The same plaintext as the place holds: the stored ciphertext stays. */
    v->bytes = was->bytes;
    v->len = was->len;
  }
  v->subject = (const uint8_t *)subject;
  v->subject_len = GDEFCORE_PUBLIC_ID_LEN;
  rc = gdefcore_ent_map(gdefstor_tree_set(tree, item, at, at_len, v));
  if (rc == GDEFCORE_OK && has_mac) {
    GDEFSTOR_BlindMac m;
    memset(&m, 0, sizeof m);
    m.size = sizeof m;
    m.mac = mac;
    m.mac_len = sizeof mac;
    m.key_id = GDEFCORE_SUBJECT_MAC_KEY_ID;
    m.version = GDEFCORE_SUBJECT_MAC_VERSION;
    rc = gdefcore_ent_map(gdefstor_tree_set_blind(tree, item, at, at_len, &m));
  }
  memset(mac, 0, sizeof mac);
  return rc;
}

/* The ids of a current tree, sorted, each with its index. */
typedef struct IdAt {
  uint64_t id;
  size_t at;
} IdAt;

static int id_cmp(const void * a, const void * b) {
  uint64_t x = ((const IdAt *)a)->id;
  uint64_t y = ((const IdAt *)b)->id;
  return x < y ? -1 : (x > y ? 1 : 0);
}

static GDEFCORE_Result ids_of(const GDEFCORE_Allocator * alloc,
    const GDEFSTOR_Tree * now, IdAt ** out, size_t * out_n) {
  size_t n = now == NULL ? 0 : gdefstor_tree_item_count(now);
  IdAt * ids;
  size_t i;
  *out = NULL;
  *out_n = 0;
  if (n == 0) {
    return GDEFCORE_OK;
  }
  ids = (IdAt *)gcu_allocator_calloc(alloc, n, sizeof *ids);
  if (ids == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; i < n; i++) {
    GDEFSTOR_TreeItem it;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    if (gdefstor_tree_item(now, i, &it) != GDEFSTOR_OK) {
      gcu_allocator_free(alloc, ids);
      return GDEFCORE_ERR_CORRUPT;
    }
    ids[i].id = it.id;
    ids[i].at = i;
  }
  qsort(ids, n, sizeof *ids, id_cmp);
  *out = ids;
  *out_n = n;
  return GDEFCORE_OK;
}

static size_t index_of(const IdAt * ids, size_t n, uint64_t id) {
  IdAt key;
  const IdAt * hit;
  if (id == 0 || n == 0) {
    return SIZE_MAX;
  }
  key.id = id;
  key.at = 0;
  hit = (const IdAt *)bsearch(&key, ids, n, sizeof *ids, id_cmp);
  return hit == NULL ? SIZE_MAX : hit->at;
}

/* What item @p at of @p now holds as field @p f (NULL: its own value), in
 * @p out: NULL when the place is not there or holds nothing. */
static const GDEFSTOR_Value * now_value(const GDEFSTOR_Tree * now, size_t at,
    const char * f, size_t fn, GDEFSTOR_Value * out) {
  memset(out, 0, sizeof *out);
  if (now == NULL || at == SIZE_MAX ||
      gdefstor_tree_get(now, at, f, fn, out) != GDEFSTOR_OK || out->type == 0) {
    return NULL;
  }
  return out;
}

/* The text of the root's value of field @p name, or NULL. */
static const GDEFCORE_Text * root_value(const GDEFCORE_Lang * l,
    const char * name, size_t name_len) {
  size_t j;
  for (j = 0; j < l->nfields; j++) {
    if (span_eq(l->fields[j].name.p, l->fields[j].name.n, name, name_len) &&
        l->fields[j].nvals == 1) {
      return &l->fields[j].vals[0];
    }
  }
  return NULL;
}

/* The values of field @p name of @p l, or NULL. */
static const GDEFCORE_Vals * lang_vals(const GDEFCORE_Lang * l,
    const char * name, size_t name_len) {
  size_t j;
  for (j = 0; j < l->nfields; j++) {
    if (span_eq(l->fields[j].name.p, l->fields[j].name.n, name, name_len)) {
      return &l->fields[j];
    }
  }
  return NULL;
}

/* Where item @p parent of a language's groups @p l is in the composed tree:
 * a per-language item where it was put, a shared one where the source's item
 * of its id was; SIZE_MAX when it is not there. */
static size_t composed_parent(const GDEFCORE_Decl * decls, size_t ndecls,
    const GDEFCORE_Tree * l, size_t parent, const size_t * lmap,
    const IdAt * sids, size_t nsids, const size_t * smap) {
  GDEFCORE_TreeItem it;
  size_t at;
  if (parent == 0) {
    return 0;
  }
  memset(&it, 0, sizeof it);
  it.size = sizeof it;
  if (gdefcore_tree_item(l, parent, &it) != GDEFCORE_OK) {
    return SIZE_MAX;
  }
  if (gdefcore_ent_localized(decls, ndecls, it.path, it.path_len)) {
    return lmap[parent];
  }
  at = index_of(sids, nsids, it.id);
  return at == SIZE_MAX ? SIZE_MAX : smap[at];
}

/* ---- composing a language (model.h) --------------------------------------- */

int gdefcore_ent_localized(const GDEFCORE_Decl * decls, size_t ndecls,
    const char * path, size_t path_len) {
  size_t i;
  for (i = 1; i <= path_len; i++) {
    if (i == path_len || path[i] == '.') {
      const GDEFCORE_Decl * d = gdefcore_ent_decl_at(decls, ndecls, path, i);
      if (d != NULL && d->per_language) {
        return 1;
      }
    }
  }
  return 0;
}

GDEFCORE_Result gdefcore_ent_lang_empty(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Lang * l, const char * name, size_t name_len) {
  GDEFCORE_Vals * next;
  if (lang_vals(l, name, name_len) != NULL) {
    return GDEFCORE_OK;
  }
  next = (GDEFCORE_Vals *)gcu_allocator_realloc(alloc, l->fields,
      (l->nfields + 1) * sizeof *next);
  if (next == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  l->fields = next;
  memset(&next[l->nfields], 0, sizeof *next);
  if (text_set(alloc, &next[l->nfields].name, name, name_len) != GDEFCORE_OK) {
    return GDEFCORE_ERR_OOM;
  }
  l->nfields += 1;
  return GDEFCORE_OK;
}

/* Record that the last value of @p out's field @p name, or with none the
 * list, is from @p lang. */
static GDEFCORE_Result from_add(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Lang * out, const char * name, size_t name_len,
    const char * lang) {
  size_t i;
  for (i = 0; i < out->nfields; i++) {
    GDEFCORE_Vals * f = &out->fields[i];
    const char ** from;
    if (!span_eq(f->name.p, f->name.n, name, name_len)) {
      continue;
    }
    if (f->nvals <= 1) {
      f->list_from = lang;
    }
    if (f->nvals == 0) {
      return GDEFCORE_OK;
    }
    from = (const char **)gcu_allocator_realloc(alloc, (void *)f->from,
        f->nvals * sizeof *from);
    if (from == NULL) {
      return GDEFCORE_ERR_OOM;
    }
    f->from = from;
    from[f->nvals - 1] = lang;
    return GDEFCORE_OK;
  }
  return GDEFCORE_ERR_INTERNAL;
}

/* Value @p k of @p f, a field of language @p lang, appended to @p out's field
 * of the same name. */
static GDEFCORE_Result copy_value(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Lang * out, const GDEFCORE_Vals * f, size_t k,
    const char * lang) {
  GDEFCORE_Text text;
  GDEFCORE_Result rc;
  memset(&text, 0, sizeof text);
  rc = text_set(alloc, &text, f->vals[k].p, f->vals[k].n);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = gdefcore_ent_lang_add(alloc, out, f->name.p, f->name.n, &text,
      f->ids != NULL, f->ids != NULL ? f->ids[k] : 0,
      f->subjects != NULL ? f->subjects[k].p : NULL,
      f->subjects != NULL ? f->subjects[k].n : 0);
  if (rc != GDEFCORE_OK) {
    text_clear(alloc, &text);
    return rc;
  }
  return from_add(alloc, out, f->name.p, f->name.n, lang);
}

static GDEFCORE_Result copy_vals(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Lang * out, const GDEFCORE_Vals * f, const char * lang) {
  size_t k;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (f->nvals == 0) {
    rc = gdefcore_ent_lang_empty(alloc, out, f->name.p, f->name.n);
    return rc != GDEFCORE_OK
               ? rc
               : from_add(alloc, out, f->name.p, f->name.n, lang);
  }
  for (k = 0; rc == GDEFCORE_OK && k < f->nvals; k++) {
    rc = copy_value(alloc, out, f, k, lang);
  }
  return rc;
}

/* The root's fields as the source @p s gives their structure and shared
 * values, and the @p n languages of @p ls, earlier ones first, give the rest:
 * each translatable value, each item of a shared list, from the first that has
 * it, and each per-language list whole from the first that has one. */
static GDEFCORE_Result compose_root(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * decls, size_t ndecls, const GDEFCORE_Lang * s,
    const GDEFCORE_Lang * const * ls, size_t n, GDEFCORE_Lang * out) {
  GDEFCORE_Result rc = GDEFCORE_OK;
  size_t i;
  size_t k;
  size_t j;
  size_t t;
  for (i = 0; rc == GDEFCORE_OK && i < s->nfields; i++) {
    const GDEFCORE_Vals * f = &s->fields[i];
    const GDEFCORE_Decl * d = gdefcore_ent_decl_at(decls, ndecls, f->name.p,
        f->name.n);
    if (d != NULL && d->per_language) {
      continue;
    }
    if (d == NULL || !d->translatable) {
      rc = copy_vals(alloc, out, f, s->lang.p);
      continue;
    }
    if (!d->many || f->ids == NULL) {
      for (t = 0; t < n; t++) {
        const GDEFCORE_Vals * own = lang_vals(ls[t], f->name.p, f->name.n);
        if (own != NULL && (own->nvals > 0 || t + 1 == n)) {
          rc = copy_vals(alloc, out, own, ls[t]->lang.p);
          break;
        }
      }
      continue;
    }
    /* A list over shared items: the source's items, in its order, with the
     * first language's value where one has it. */
    for (k = 0; rc == GDEFCORE_OK && k < f->nvals; k++) {
      int done = 0;
      for (t = 0; !done && f->ids[k] != 0 && t < n; t++) {
        const GDEFCORE_Vals * own = lang_vals(ls[t], f->name.p, f->name.n);
        for (j = 0; own != NULL && own->ids != NULL && j < own->nvals; j++) {
          if (own->ids[j] == f->ids[k]) {
            rc = copy_value(alloc, out, own, j, ls[t]->lang.p);
            done = 1;
            break;
          }
        }
      }
    }
  }
  /* Per-language lists, and values the source lacks. */
  for (t = 0; rc == GDEFCORE_OK && t < n; t++) {
    for (i = 0; rc == GDEFCORE_OK && i < ls[t]->nfields; i++) {
      const GDEFCORE_Vals * f = &ls[t]->fields[i];
      const GDEFCORE_Decl * d = gdefcore_ent_decl_at(decls, ndecls, f->name.p,
          f->name.n);
      if (d == NULL || lang_vals(out, f->name.p, f->name.n) != NULL) {
        continue;
      }
      if (d->per_language ||
          (d->translatable && !d->many &&
              lang_vals(s, f->name.p, f->name.n) == NULL &&
              (f->nvals > 0 || t + 1 == n))) {
        rc = copy_vals(alloc, out, f, ls[t]->lang.p);
      }
    }
  }
  return rc;
}

static GDEFCORE_Result out_tree(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Lang * out) {
  return out->groups != NULL ? GDEFCORE_OK
                             : gdefcore_ent_tree_new(alloc, &out->groups);
}

/* Value @p k of item @p i of @p g, a tree of language @p lang, onto item
 * @p at of @p out's groups. */
static GDEFCORE_Result copy_item_value(const GDEFCORE_Tree * g, size_t i,
    size_t k, GDEFCORE_Tree * out, size_t at, const char * lang) {
  const char * f = NULL;
  size_t fn = 0;
  const char * text = NULL;
  size_t len = 0;
  size_t sn = 0;
  const char * sub;
  GDEFCORE_Result rc = gdefcore_tree_value(g, i, k, &f, &fn, &text, &len);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  sub = gdefcore_ent_tree_value_subject(g, i, k, &sn);
  rc = gdefcore_ent_tree_put(out, at, f, fn, text, len, sub, sn);
  return rc != GDEFCORE_OK
             ? rc
             : gdefcore_ent_tree_set_value_lang(out, at, f, fn, lang);
}

/* The declaration of value @p k of item @p i, and which field it is. */
static GDEFCORE_Result value_decl(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * decls, size_t ndecls, const GDEFCORE_Tree * g,
    size_t i, size_t k, const char ** field, size_t * field_len,
    const GDEFCORE_Decl ** out) {
  const char * text = NULL;
  size_t len = 0;
  GDEFCORE_Text path;
  GDEFCORE_Result rc = gdefcore_tree_value(g, i, k, field, field_len, &text,
      &len);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_tree_value_path(g, i, *field, *field_len, &path);
  }
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  *out = gdefcore_ent_decl_at(decls, ndecls, path.p, path.n);
  text_clear(alloc, &path);
  return GDEFCORE_OK;
}

/* The index of item @p i's value of @p field, or SIZE_MAX. */
static size_t item_value_at(const GDEFCORE_Tree * g, size_t i,
    const char * field, size_t field_len) {
  size_t k;
  const char * f = NULL;
  size_t fn = 0;
  const char * text = NULL;
  size_t len = 0;
  for (k = 0;
       gdefcore_tree_value(g, i, k, &f, &fn, &text, &len) == GDEFCORE_OK; k++) {
    if (fn == field_len && (fn == 0 || memcmp(f, field, fn) == 0)) {
      return k;
    }
  }
  return SIZE_MAX;
}

/* One per-language list and the layer whose it is. */
typedef struct Claim {
  const char * field;
  size_t field_len;
  size_t layer;
  size_t next; /* the next claim under the same item */
} Claim;

typedef struct Claims {
  size_t * head; /* by composed item */
  Claim * list;
  size_t n;
} Claims;

/* The layer of list @p field under composed item @p parent: @p layer when no
 * earlier call named it. */
static size_t claim(Claims * c, size_t parent, const char * field,
    size_t field_len, size_t layer) {
  size_t i;
  for (i = c->head[parent]; i != SIZE_MAX; i = c->list[i].next) {
    if (c->list[i].field_len == field_len &&
        memcmp(c->list[i].field, field, field_len) == 0) {
      return c->list[i].layer;
    }
  }
  c->list[c->n].field = field;
  c->list[c->n].field_len = field_len;
  c->list[c->n].layer = layer;
  c->list[c->n].next = c->head[parent];
  c->head[parent] = c->n++;
  return layer;
}

/* Whether item @p i of @p g is inside a per-language list. */
static int item_localized(const GDEFCORE_Decl * decls, size_t ndecls,
    const GDEFCORE_Tree * g, size_t i) {
  GDEFCORE_TreeItem it;
  memset(&it, 0, sizeof it);
  it.size = sizeof it;
  return i != 0 && gdefcore_tree_item(g, i, &it) == GDEFCORE_OK &&
         gdefcore_ent_localized(decls, ndecls, it.path, it.path_len);
}

/* The group items: the source's shared items with its shared values and each
 * translatable one from the first of the @p n languages of @p ls that has it
 * (by item id), then under the same parents each per-language list from the
 * first that has one. */
static GDEFCORE_Result compose_groups(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * decls, size_t ndecls, const GDEFCORE_Tree * s,
    const char * source, const GDEFCORE_Tree * const * ls,
    const char * const * tags, size_t n, GDEFCORE_Lang * out) {
  size_t sn = s == NULL ? 0 : gdefcore_tree_item_count(s);
  size_t * smap = NULL;
  IdAt * sids = NULL;
  size_t nsids = 0;
  size_t ** lmap = NULL;
  IdAt ** lids = NULL;
  size_t * nlids = NULL;
  Claims claims;
  size_t nclaims = 0;
  size_t i;
  size_t k;
  size_t t;
  GDEFCORE_Result rc = GDEFCORE_OK;
  memset(&claims, 0, sizeof claims);
  smap = (size_t *)gcu_allocator_calloc(alloc, sn + 1, sizeof *smap);
  lmap = (size_t **)gcu_allocator_calloc(alloc, n + 1, sizeof *lmap);
  lids = (IdAt **)gcu_allocator_calloc(alloc, n + 1, sizeof *lids);
  nlids = (size_t *)gcu_allocator_calloc(alloc, n + 1, sizeof *nlids);
  if (smap == NULL || lmap == NULL || lids == NULL || nlids == NULL) {
    rc = GDEFCORE_ERR_OOM;
  }
  if (rc == GDEFCORE_OK) {
    rc = ids_of(alloc, s == NULL ? NULL : s->t, &sids, &nsids);
  }
  for (t = 0; rc == GDEFCORE_OK && t < n; t++) {
    size_t ln = ls[t] == NULL ? 0 : gdefcore_tree_item_count(ls[t]);
    nclaims += ln + (ls[t] == NULL ? 0 : ls[t]->nlists);
    lmap[t] = (size_t *)gcu_allocator_calloc(alloc, ln + 1, sizeof **lmap);
    rc = lmap[t] == NULL
             ? GDEFCORE_ERR_OOM
             : ids_of(alloc, ls[t] == NULL ? NULL : ls[t]->t, &lids[t],
                   &nlids[t]);
  }
  for (i = 1; rc == GDEFCORE_OK && i < sn; i++) {
    GDEFCORE_TreeItem it;
    const GDEFCORE_Decl * d;
    size_t at = 0;
    int scalar;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    smap[i] = SIZE_MAX;
    rc = gdefcore_tree_item(s, i, &it);
    if (rc != GDEFCORE_OK || smap[it.parent] == SIZE_MAX ||
        gdefcore_ent_localized(decls, ndecls, it.path, it.path_len)) {
      continue;
    }
    d = gdefcore_ent_decl_at(decls, ndecls, it.path, it.path_len);
    scalar = d != NULL && d->type != GDEFSTOR_FIELD_GROUP;
    if (scalar && d->translatable) {
      size_t own = SIZE_MAX;
      /* The first language that translates this item of the list. */
      for (t = 0; t < n; t++) {
        own = index_of(lids[t], nlids[t], it.id);
        if (own != SIZE_MAX &&
            item_value_at(ls[t], own, NULL, 0) != SIZE_MAX) {
          break;
        }
      }
      if (t == n) {
        continue; /* a list's item with no translation */
      }
      rc = out_tree(alloc, out);
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_tree_add(out->groups, smap[it.parent], it.field,
            it.field_len, it.id, &at);
      }
      if (rc == GDEFCORE_OK) {
        smap[i] = at;
        rc = copy_item_value(ls[t], own, item_value_at(ls[t], own, NULL, 0),
            out->groups, at, tags[t]);
      }
      continue;
    }
    rc = out_tree(alloc, out);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_tree_add(out->groups, smap[it.parent], it.field,
          it.field_len, it.id, &at);
    }
    if (rc != GDEFCORE_OK) {
      break;
    }
    smap[i] = at;
    for (k = 0; rc == GDEFCORE_OK && k < it.value_count; k++) {
      const char * f = NULL;
      size_t fn = 0;
      const GDEFCORE_Decl * vd = NULL;
      if (scalar) {
        rc = copy_item_value(s, i, k, out->groups, at, source);
        continue;
      }
      rc = value_decl(alloc, decls, ndecls, s, i, k, &f, &fn, &vd);
      if (rc == GDEFCORE_OK && (vd == NULL || !vd->translatable)) {
        rc = copy_item_value(s, i, k, out->groups, at, source);
      }
    }
    for (t = 0; rc == GDEFCORE_OK && !scalar && t < n; t++) {
      size_t own = index_of(lids[t], nlids[t], it.id);
      for (k = 0; rc == GDEFCORE_OK && own != SIZE_MAX; k++) {
        const char * f = NULL;
        size_t fn = 0;
        const char * text = NULL;
        size_t len = 0;
        const GDEFCORE_Decl * vd = NULL;
        if (gdefcore_tree_value(ls[t], own, k, &f, &fn, &text, &len) !=
            GDEFCORE_OK) {
          break;
        }
        rc = value_decl(alloc, decls, ndecls, ls[t], own, k, &f, &fn, &vd);
        if (rc == GDEFCORE_OK && vd != NULL && vd->translatable &&
            item_value_at(out->groups, at, f, fn) == SIZE_MAX) {
          rc = copy_item_value(ls[t], own, k, out->groups, at, tags[t]);
        }
      }
    }
  }
  /* The per-language lists. A shared parent is matched by its id; a list
   * inside a per-language one follows its parent. */
  if (rc == GDEFCORE_OK && n > 0) {
    claims.head = (size_t *)gcu_allocator_calloc(alloc, sn + 1,
        sizeof *claims.head);
    claims.list = (Claim *)gcu_allocator_calloc(alloc, nclaims + 1,
        sizeof *claims.list);
    if (claims.head == NULL || claims.list == NULL) {
      rc = GDEFCORE_ERR_OOM;
    }
    else {
      for (i = 0; i <= sn; i++) {
        claims.head[i] = SIZE_MAX;
      }
    }
  }
  for (t = 0; rc == GDEFCORE_OK && t < n; t++) {
    const GDEFCORE_Tree * l = ls[t];
    size_t ln = l == NULL ? 0 : gdefcore_tree_item_count(l);
    for (i = 1; rc == GDEFCORE_OK && i < ln; i++) {
      GDEFCORE_TreeItem it;
      size_t at = 0;
      size_t parent = 0;
      memset(&it, 0, sizeof it);
      it.size = sizeof it;
      lmap[t][i] = SIZE_MAX;
      rc = gdefcore_tree_item(l, i, &it);
      if (rc != GDEFCORE_OK ||
          !gdefcore_ent_localized(decls, ndecls, it.path, it.path_len)) {
        continue;
      }
      parent = composed_parent(decls, ndecls, l, it.parent, lmap[t], sids,
          nsids, smap);
      if (parent == SIZE_MAX ||
          (!item_localized(decls, ndecls, l, it.parent) &&
              claim(&claims, parent, it.field, it.field_len, t) != t)) {
        continue;
      }
      rc = out_tree(alloc, out);
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_tree_add(out->groups, parent, it.field, it.field_len,
            it.id, &at);
      }
      if (rc != GDEFCORE_OK) {
        break;
      }
      lmap[t][i] = at;
      rc = gdefcore_ent_tree_set_list_lang(out->groups, parent, it.field,
          it.field_len, tags[t]);
      for (k = 0; rc == GDEFCORE_OK && k < it.value_count; k++) {
        rc = copy_item_value(l, i, k, out->groups, at, tags[t]);
      }
    }
    for (i = 0; rc == GDEFCORE_OK && l != NULL && i < l->nlists; i++) {
      size_t parent = composed_parent(decls, ndecls, l, l->lists[i].item,
          lmap[t], sids, nsids, smap);
      if (parent == SIZE_MAX ||
          (!item_localized(decls, ndecls, l, l->lists[i].item) &&
              claim(&claims, parent, l->lists[i].field,
                  l->lists[i].field_len, t) != t)) {
        continue;
      }
      rc = out_tree(alloc, out);
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_tree_set_list(out->groups, parent, l->lists[i].field,
            l->lists[i].field_len);
      }
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_ent_tree_set_list_lang(out->groups, parent,
            l->lists[i].field, l->lists[i].field_len, tags[t]);
      }
    }
  }
  for (t = 0; t < n; t++) {
    if (lmap != NULL) {
      gcu_allocator_free(alloc, lmap[t]);
    }
    if (lids != NULL) {
      gcu_allocator_free(alloc, lids[t]);
    }
  }
  gcu_allocator_free(alloc, claims.head);
  gcu_allocator_free(alloc, claims.list);
  gcu_allocator_free(alloc, smap);
  gcu_allocator_free(alloc, lmap);
  gcu_allocator_free(alloc, sids);
  gcu_allocator_free(alloc, lids);
  gcu_allocator_free(alloc, nlids);
  return rc;
}

/* Compose @p out, one language named @p lang, from the source @p s and the
 * @p n languages @p ls over it. */
static GDEFCORE_Result compose_layers(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * decls, size_t ndecls, const GDEFCORE_Doc * doc,
    const char * lang, size_t lang_len, const GDEFCORE_Lang * s,
    const GDEFCORE_Lang * const * ls, size_t n, GDEFCORE_Doc * out) {
  const GDEFCORE_Tree * trees[GDEFSTOR_QUERY_MAX_LANGUAGES + 1];
  const char * tags[GDEFSTOR_QUERY_MAX_LANGUAGES + 1];
  size_t i;
  GDEFCORE_Result rc = text_set(alloc, &out->source, doc->source.p,
      doc->source.n);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  out->langs = (GDEFCORE_Lang *)gcu_allocator_calloc(alloc, 1,
      sizeof *out->langs);
  if (out->langs == NULL) {
    gdefcore_ent_doc_free(alloc, out);
    return GDEFCORE_ERR_OOM;
  }
  out->nlangs = 1;
  for (i = 0; i < n; i++) {
    trees[i] = ls[i]->groups;
    tags[i] = ls[i]->lang.p;
  }
  rc = text_set(alloc, &out->langs[0].lang, lang, lang_len);
  if (rc == GDEFCORE_OK) {
    rc = compose_root(alloc, decls, ndecls, s, ls, n, &out->langs[0]);
  }
  if (rc == GDEFCORE_OK) {
    rc = compose_groups(alloc, decls, ndecls, s->groups, s->lang.p, trees,
        tags, n, &out->langs[0]);
  }
  if (rc != GDEFCORE_OK) {
    gdefcore_ent_doc_free(alloc, out);
  }
  return rc;
}

static const GDEFCORE_Lang * layer_of(const GDEFCORE_Doc * doc,
    const char * lang, size_t lang_len) {
  size_t i;
  for (i = 0; i < doc->nlangs; i++) {
    if (span_eq(doc->langs[i].lang.p, doc->langs[i].lang.n, lang, lang_len)) {
      return &doc->langs[i];
    }
  }
  return NULL;
}

GDEFCORE_Result gdefcore_ent_compose(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * decls, size_t ndecls, const GDEFCORE_Doc * doc,
    const char * lang, size_t lang_len, GDEFCORE_Doc * out) {
  const GDEFCORE_Lang * s = layer_of(doc, doc->source.p, doc->source.n);
  const GDEFCORE_Lang * l = layer_of(doc, lang, lang_len);
  memset(out, 0, sizeof *out);
  if (s == NULL || s == l) {
    GDEFCORE_Doc one = *doc;
    one.langs = (GDEFCORE_Lang *)l;
    one.nlangs = l == NULL ? 0 : 1;
    return gdefcore_ent_doc_clone(alloc, &one, out);
  }
  return compose_layers(alloc, decls, ndecls, doc, lang, lang_len, s, &l,
      l == NULL ? 0 : 1, out);
}

GDEFCORE_Result gdefcore_ent_compose_chain(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * decls, size_t ndecls, const GDEFCORE_Doc * doc,
    const GDEFSTOR_QueryLanguage * chain, size_t nchain, GDEFCORE_Doc * out) {
  const GDEFCORE_Lang * s = layer_of(doc, doc->source.p, doc->source.n);
  const GDEFCORE_Lang * ls[GDEFSTOR_QUERY_MAX_LANGUAGES + 1];
  const char * lang = nchain > 0 ? chain[0].tag : doc->source.p;
  size_t lang_len = nchain > 0 ? chain[0].len : doc->source.n;
  size_t n = 0;
  size_t i;
  memset(out, 0, sizeof *out);
  if (nchain > GDEFSTOR_QUERY_MAX_LANGUAGES || s == NULL) {
    return GDEFCORE_ERR_INVALID;
  }
  for (i = 0; i < nchain; i++) {
    const GDEFCORE_Lang * l;
    if (span_eq(chain[i].tag, chain[i].len, doc->source.p, doc->source.n)) {
      break;
    }
    l = layer_of(doc, chain[i].tag, chain[i].len);
    if (l != NULL) {
      ls[n++] = l;
    }
  }
  ls[n++] = s;
  return compose_layers(alloc, decls, ndecls, doc, lang, lang_len, s, ls, n,
      out);
}

/* ---- what a translation may write ----------------------------------------- */

/* Whether every value of @p f is, by its item id, one of @p r's. */
static int ids_among(const GDEFCORE_Vals * f, const GDEFCORE_Vals * r) {
  size_t k;
  size_t j;
  if (f->ids == NULL) {
    return 0;
  }
  for (k = 0; k < f->nvals; k++) {
    for (j = 0; r != NULL && r->ids != NULL && j < r->nvals; j++) {
      if (f->ids[k] != 0 && r->ids[j] == f->ids[k]) {
        break;
      }
    }
    if (r == NULL || r->ids == NULL || j == r->nvals) {
      return 0;
    }
  }
  return 1;
}

static int same_values(const GDEFCORE_Vals * f, const GDEFCORE_Vals * r) {
  size_t k;
  if (r == NULL || r->nvals != f->nvals) {
    return r == NULL && f->nvals == 0;
  }
  for (k = 0; k < f->nvals; k++) {
    if (!span_eq(f->vals[k].p, f->vals[k].n, r->vals[k].p, r->vals[k].n)) {
      return 0;
    }
  }
  return 1;
}

static GDEFCORE_Result refuse_path(const GDEFCORE_Allocator * alloc,
    const char * path, size_t len, GDEFCORE_Text * out) {
  GDEFCORE_Result rc = text_set(alloc, out, path, len);
  return rc == GDEFCORE_OK ? GDEFCORE_ERR_INVALID : rc;
}

GDEFCORE_Result gdefcore_ent_translation_ok(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * decls, size_t ndecls, const GDEFCORE_Lang * in,
    const GDEFCORE_Value * only, size_t nonly, const GDEFCORE_Lang * s,
    const GDEFCORE_Lang * b, GDEFCORE_Text * path, int * is_new) {
  IdAt * sids = NULL;
  IdAt * bids = NULL;
  size_t nsids = 0;
  size_t nbids = 0;
  size_t n;
  size_t i;
  size_t k;
  GDEFCORE_Result rc = GDEFCORE_OK;
  *is_new = 0;
  memset(path, 0, sizeof *path);
  for (i = 0; i < in->nfields; i++) {
    const GDEFCORE_Vals * f = &in->fields[i];
    const GDEFCORE_Decl * d = gdefcore_ent_decl_at(decls, ndecls, f->name.p,
        f->name.n);
    const GDEFCORE_Vals * now = lang_vals(s, f->name.p, f->name.n);
    const GDEFCORE_Vals * was = b == NULL
                                    ? NULL
                                    : lang_vals(b, f->name.p, f->name.n);
    for (k = 0; only != NULL && k < nonly; k++) {
      if (span_eq(only[k].field, only[k].field_len, f->name.p, f->name.n)) {
        break;
      }
    }
    if (d == NULL || d->per_language || (only != NULL && k == nonly) ||
        (d->translatable && !d->many)) {
      continue;
    }
    if (d->translatable) {
      /* A list over shared items: each value says which. */
      if (f->ids == NULL) {
        return refuse_path(alloc, f->name.p, f->name.n, path);
      }
      if (!ids_among(f, now) && !ids_among(f, was)) {
        *is_new = 1;
        return refuse_path(alloc, f->name.p, f->name.n, path);
      }
    } else if (!same_values(f, now) && !(was != NULL && same_values(f, was))) {
      return refuse_path(alloc, f->name.p, f->name.n, path);
    }
  }
  n = only != NULL || in->groups == NULL
          ? 0
          : gdefcore_tree_item_count(in->groups);
  if (n <= 1) {
    return GDEFCORE_OK;
  }
  rc = ids_of(alloc, s->groups == NULL ? NULL : s->groups->t, &sids, &nsids);
  if (rc == GDEFCORE_OK) {
    rc = ids_of(alloc, b == NULL || b->groups == NULL ? NULL : b->groups->t,
        &bids, &nbids);
  }
  for (i = 1; rc == GDEFCORE_OK && i < n; i++) {
    GDEFCORE_TreeItem it;
    const GDEFCORE_Decl * d;
    size_t now;
    size_t was;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    rc = gdefcore_tree_item(in->groups, i, &it);
    if (rc != GDEFCORE_OK ||
        gdefcore_ent_localized(decls, ndecls, it.path, it.path_len)) {
      continue;
    }
    d = gdefcore_ent_decl_at(decls, ndecls, it.path, it.path_len);
    now = index_of(sids, nsids, it.id);
    was = index_of(bids, nbids, it.id);
    if (now == SIZE_MAX && was == SIZE_MAX) {
      *is_new = 1;
      rc = refuse_path(alloc, it.path, it.path_len, path);
      break;
    }
    for (k = 0; rc == GDEFCORE_OK && k < it.value_count; k++) {
      const char * f = NULL;
      size_t fn = 0;
      const char * text = NULL;
      size_t len = 0;
      const char * a = NULL;
      size_t an = 0;
      const GDEFCORE_Decl * vd = d;
      GDEFCORE_Text at;
      int same = 0;
      rc = gdefcore_tree_value(in->groups, i, k, &f, &fn, &text, &len);
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_ent_tree_value_path(in->groups, i, f, fn, &at);
      }
      if (rc != GDEFCORE_OK) {
        break;
      }
      if (fn != 0) {
        vd = gdefcore_ent_decl_at(decls, ndecls, at.p, at.n);
      }
      if (vd != NULL && !vd->translatable) {
        size_t x = item_value_at(s->groups, now, f, fn);
        if (now != SIZE_MAX && x != SIZE_MAX &&
            gdefcore_tree_value(s->groups, now, x, &f, &fn, &a, &an) ==
                GDEFCORE_OK) {
          same = span_eq(a, an, text, len);
        }
        if (!same && was != SIZE_MAX &&
            (x = item_value_at(b->groups, was, f, fn)) != SIZE_MAX &&
            gdefcore_tree_value(b->groups, was, x, &f, &fn, &a, &an) ==
                GDEFCORE_OK) {
          same = span_eq(a, an, text, len);
        }
        if (!same) {
          rc = refuse_path(alloc, at.p, at.n, path);
        }
      }
      text_clear(alloc, &at);
    }
  }
  gcu_allocator_free(alloc, sids);
  gcu_allocator_free(alloc, bids);
  return rc;
}

/* Whether port field @p info is per-language or sits under one. */
static int port_localized(const GDEFSTOR_Type * type,
    const GDEFSTOR_FieldInfo * info) {
  GDEFSTOR_FieldInfo at = *info;
  for (;;) {
    size_t parent = at.parent;
    if ((at.flags & GDEFSTOR_FIELD_PER_LANGUAGE) != 0) {
      return 1;
    }
    if (parent == GDEFSTOR_TYPE_ROOT) {
      return 0;
    }
    memset(&at, 0, sizeof at);
    at.size = sizeof at;
    if (gdefstor_type_field(type, parent, &at) != GDEFSTOR_OK) {
      return 0;
    }
  }
}

/* Whether a translation's tree leaves out a value of the shared text @p src,
 * a personal value recorded for another subject (NULL or empty: none was
 * recorded): the subject changed, and the translation was of the old one. */
static int old_subject(const GDEFSTOR_FieldInfo * info,
    const char * recorded, size_t len, const GDEFCORE_Text * src) {
  return (info->flags & GDEFSTOR_FIELD_PERSONAL) != 0 && len > 0 &&
         src != NULL && !span_eq(recorded, len, src->p, src->n);
}

/*
 * The items of a language's groups into port tree @p tree, under their ids
 * (story S6d): each item is added under the item its parent became, so an
 * item named by its id whose values and place are unchanged is unchanged,
 * and one that only moved gets a new order key and nothing else. A retired
 * field, and everything under a retired group, is left out, which keeps it.
 */
static GDEFCORE_Result build_groups(GDEFCORE_Catalog * cat,
    const GDEFSTOR_Type * type, const GDEFCORE_Lang * l, GDEFCORE_Seals * seals,
    const GDEFSTOR_Tree * now, const IdAt * ids, size_t nids,
    int translation, GDEFSTOR_Tree * tree) {
  const GDEFCORE_Tree * g = l->groups;
  size_t n = gdefcore_tree_item_count(g);
  size_t * map;
  size_t i;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (g == NULL) {
    return GDEFCORE_OK;
  }
  map = (size_t *)gcu_allocator_calloc(cat->alloc, n, sizeof *map);
  if (map == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  map[0] = 0;
  for (i = 1; rc == GDEFCORE_OK && i < n; i++) {
    GDEFCORE_TreeItem it;
    GDEFSTOR_FieldInfo under;
    size_t parent;
    size_t item = 0;
    size_t was;
    size_t k;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    map[i] = SIZE_MAX;
    if (gdefcore_tree_item(g, i, &it) != GDEFCORE_OK) {
      rc = GDEFCORE_ERR_INTERNAL;
      break;
    }
    parent = map[it.parent];
    if (parent == SIZE_MAX) {
      continue; /* under a retired group */
    }
    if (field_at(type, it.path, it.path_len, &under) != GDEFCORE_OK) {
      rc = GDEFCORE_ERR_INVALID;
      break;
    }
    if (under.retired) {
      continue;
    }
    if (translation && it.id == 0 && !port_localized(type, &under)) {
      continue; /* a new shared item: the source's to add */
    }
    rc = gdefcore_ent_map(gdefstor_tree_add(tree, parent, it.field,
        it.field_len, it.id, &item));
    if (rc != GDEFCORE_OK) {
      break;
    }
    map[i] = item;
    was = index_of(ids, nids, it.id);
    for (k = 0; rc == GDEFCORE_OK && k < it.value_count; k++) {
      const char * f = NULL;
      size_t fn = 0;
      const char * text = NULL;
      size_t len = 0;
      GDEFCORE_Text path;
      GDEFSTOR_FieldInfo info;
      GDEFSTOR_Value v;
      GDEFSTOR_Value held;
      GDEFCORE_Text source;
      const GDEFCORE_Text * src = NULL;
      if (gdefcore_tree_value(g, i, k, &f, &fn, &text, &len) != GDEFCORE_OK) {
        rc = GDEFCORE_ERR_INTERNAL;
        break;
      }
      rc = gdefcore_ent_tree_value_path(g, i, f, fn, &path);
      if (rc != GDEFCORE_OK) {
        break;
      }
      if (field_at(type, path.p, path.n, &info) != GDEFCORE_OK) {
        text_clear(cat->alloc, &path);
        rc = GDEFCORE_ERR_INVALID;
        break;
      }
      if (info.retired ||
          (translation && !port_localized(type, &info) &&
              (info.flags & GDEFSTOR_FIELD_TRANSLATABLE) == 0)) {
        text_clear(cat->alloc, &path);
        continue;
      }
      if ((info.flags & GDEFSTOR_FIELD_PERSONAL) != 0 && info.subject != NULL) {
        const char * st = NULL;
        size_t sn = 0;
        if (gdefcore_tree_get(g, fn == 0 ? it.parent : i, info.subject,
                info.subject_len, &st, &sn) == GDEFCORE_OK && st != NULL) {
          source.p = (char *)st;
          source.n = sn;
          src = &source;
        } else {
          source.p = NULL;
          source.n = 0;
          src = &source; /* named, and missing: refused */
        }
      }
      if (translation && !port_localized(type, &info)) {
        size_t sn = 0;
        const char * sub = gdefcore_ent_tree_value_subject(g, i, k, &sn);
        if (old_subject(&info, sub, sn, src)) {
          text_clear(cat->alloc, &path);
          continue;
        }
      }
      rc = gdefcore_value_parse(info.type, info.scale, text, len, &v);
      if (rc == GDEFCORE_OK) {
        rc = set_value(tree, item, &info, fn == 0 ? NULL : f, fn, path.p,
            path.n, &v, text, len, seals,
            now_value(now, was, fn == 0 ? NULL : f, fn, &held), src);
      }
      text_clear(cat->alloc, &path);
    }
  }
  for (i = 0; rc == GDEFCORE_OK && i < g->nlists; i++) {
    const GDEFCORE_TreeLocked * m = &g->lists[i];
    GDEFCORE_Text path;
    GDEFSTOR_FieldInfo info;
    if (m->item >= n || map[m->item] == SIZE_MAX) {
      continue;
    }
    rc = join_path(cat->alloc, &g->paths[m->item], m->field, m->field_len,
        &path);
    if (rc != GDEFCORE_OK) {
      break;
    }
    if (field_at(type, path.p, path.n, &info) != GDEFCORE_OK) {
      rc = GDEFCORE_ERR_INVALID;
    } else if (!info.retired) {
      rc = gdefcore_ent_map(gdefstor_tree_set_list(tree, map[m->item],
          m->field, m->field_len));
    }
    text_clear(cat->alloc, &path);
  }
  gcu_allocator_free(cat->alloc, map);
  return rc;
}

/* Whether the value item @p at of @p now holds equals @p v. */
static int value_at_is(const GDEFSTOR_Tree * now, size_t at,
    const GDEFSTOR_Value * v) {
  GDEFSTOR_Value held;
  return now_value(now, at, NULL, 0, &held) != NULL && held.type == v->type &&
         gdefcore_value_compare(&held, v) == 0;
}

/*
 * The items of @p now that the id-less values of translatable list @p f are,
 * by value in order (@p id, one per value of @p f; 0: a new item). The
 * translations belong to the items, so where the values do not say which item
 * stays the list is ::GDEFCORE_ERR_INVALID: a value held by items translated
 * differently, of which fewer are kept, and a personal value, which is sealed
 * anew and so matches by its sealed text alone, when an item that is not kept
 * has a translation.
 */
static GDEFCORE_Result match_by_value(GDEFCORE_Catalog * cat,
    const char * canon, const GDEFSTOR_FieldInfo * info,
    const GDEFCORE_Vals * f, const GDEFSTOR_Tree * now, uint64_t * id,
    size_t * place) {
  size_t count = now == NULL ? 0 : gdefstor_tree_item_count(now);
  int personal = (info->flags & GDEFSTOR_FIELD_PERSONAL) != 0;
  size_t * at;
  uint64_t * ids;
  unsigned char * used;
  GDEFSTOR_Languages * langs = NULL;
  size_t n = 0;
  size_t i;
  size_t k;
  size_t j;
  GDEFCORE_Result rc = GDEFCORE_OK;
  at = (size_t *)gcu_allocator_calloc(cat->alloc, count + 1, sizeof *at);
  ids = (uint64_t *)gcu_allocator_calloc(cat->alloc, count + 1, sizeof *ids);
  used = (unsigned char *)gcu_allocator_calloc(cat->alloc, count + 1, 1);
  if (at == NULL || ids == NULL || used == NULL) {
    rc = GDEFCORE_ERR_OOM;
  }
  for (i = 1; rc == GDEFCORE_OK && i < count; i++) {
    GDEFSTOR_TreeItem it;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    if (gdefstor_tree_item(now, i, &it) == GDEFSTOR_OK && it.parent == 0 &&
        span_eq(it.field, it.field_len, f->name.p, f->name.n)) {
      at[n] = i;
      ids[n++] = it.id;
    }
  }
  for (k = 0; rc == GDEFCORE_OK && k < f->nvals; k++) {
    GDEFSTOR_Value v;
    id[k] = 0;
    place[k] = SIZE_MAX;
    if (personal) {
      for (j = 0; j < n; j++) {
        GDEFSTOR_Value held;
        if (!used[j] && now_value(now, at[j], NULL, 0, &held) != NULL &&
            span_eq((const char *)held.bytes, held.len, f->vals[k].p,
                f->vals[k].n)) {
          break;
        }
      }
    } else {
      rc = gdefcore_value_parse(info->type, info->scale, f->vals[k].p,
          f->vals[k].n, &v);
      if (rc != GDEFCORE_OK) {
        break;
      }
      for (j = 0; j < n; j++) {
        if (!used[j] && value_at_is(now, at[j], &v)) {
          break;
        }
      }
    }
    if (j < n) {
      used[j] = 1;
      id[k] = ids[j];
      place[k] = at[j];
    }
  }
  /* What the items not kept have in other languages. */
  for (j = 0; rc == GDEFCORE_OK && j < n && used[j]; j++) {
    /* every item kept: nothing to ask */
  }
  if (rc == GDEFCORE_OK && j < n) {
    rc = gdefcore_ent_map(gdefstor_entity_languages(cat->store,
        (const char *)cat->tenant, cat->tenant_len, canon,
        GDEFCORE_PUBLIC_ID_LEN, 0, &langs));
  }
  for (i = 0; rc == GDEFCORE_OK && i < gdefstor_languages_count(langs); i++) {
    const char * lang = NULL;
    size_t lang_len = 0;
    GDEFSTOR_Tree * other = NULL;
    IdAt * oids = NULL;
    size_t noids = 0;
    if (gdefstor_languages_get(langs, i, &lang, &lang_len) != GDEFSTOR_OK) {
      rc = GDEFCORE_ERR_CORRUPT;
      break;
    }
    rc = gdefcore_ent_map(gdefstor_entity_tree(cat->store,
        (const char *)cat->tenant, cat->tenant_len, canon,
        GDEFCORE_PUBLIC_ID_LEN, lang, lang_len, 0, &other));
    if (rc == GDEFCORE_OK) {
      rc = ids_of(cat->alloc, other, &oids, &noids);
    }
    for (j = 0; rc == GDEFCORE_OK && j < n; j++) {
      GDEFSTOR_Value mine;
      GDEFSTOR_Value held;
      size_t m;
      int differs;
      if (used[j] || now_value(now, at[j], NULL, 0, &mine) == NULL) {
        continue;
      }
      differs = now_value(other, index_of(oids, noids, ids[j]), NULL, 0,
                    &held) != NULL;
      /* The source's tree shows its own values, not translations. */
      if (differs && held.type == mine.type &&
          gdefcore_value_compare(&held, &mine) == 0) {
        differs = 0;
      }
      if (personal) {
        if (differs) {
          rc = GDEFCORE_ERR_INVALID;
        }
        continue;
      }
      /* Another item of this value is kept: which of the two stays matters
       * when they are translated differently. */
      for (m = 0; rc == GDEFCORE_OK && m < n; m++) {
        GDEFSTOR_Value a;
        GDEFSTOR_Value b;
        const GDEFSTOR_Value * pa;
        const GDEFSTOR_Value * pb;
        if (!used[m] || !value_at_is(now, at[m], &mine)) {
          continue;
        }
        pa = now_value(other, index_of(oids, noids, ids[j]), NULL, 0, &a);
        pb = now_value(other, index_of(oids, noids, ids[m]), NULL, 0, &b);
        if ((pa == NULL) != (pb == NULL) ||
            (pa != NULL && gdefcore_value_compare(pa, pb) != 0)) {
          rc = GDEFCORE_ERR_INVALID;
        }
      }
    }
    gcu_allocator_free(cat->alloc, oids);
    gdefstor_tree_free(other);
  }
  gdefstor_languages_free(langs);
  gcu_allocator_free(cat->alloc, at);
  gcu_allocator_free(cat->alloc, ids);
  gcu_allocator_free(cat->alloc, used);
  return rc;
}

/* The items of the root's multiple field @p f into @p tree. */
static GDEFCORE_Result build_list(GDEFCORE_Catalog * cat, const char * canon,
    const GDEFSTOR_FieldInfo * info, const GDEFCORE_Vals * f, int translation,
    const GDEFCORE_Text * src, GDEFCORE_Seals * seals,
    const GDEFSTOR_Tree * now, const IdAt * byid, size_t nbyid,
    GDEFSTOR_Tree * tree) {
  uint64_t * ids;
  size_t * at;
  size_t nids = 0;
  size_t count = now == NULL ? 0 : gdefstor_tree_item_count(now);
  size_t cap = (f->nvals > count ? f->nvals : count) + 1;
  size_t i;
  size_t k;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (translation && f->ids == NULL) {
    return GDEFCORE_OK; /* nothing says which shared item a value is */
  }
  ids = (uint64_t *)gcu_allocator_calloc(cat->alloc, cap, sizeof *ids);
  at = (size_t *)gcu_allocator_calloc(cat->alloc, cap, sizeof *at);
  if (ids == NULL || at == NULL) {
    rc = GDEFCORE_ERR_OOM;
  }
  if (rc == GDEFCORE_OK && f->ids == NULL &&
      (info->flags & GDEFSTOR_FIELD_TRANSLATABLE) != 0) {
    rc = match_by_value(cat, canon, info, f, now, ids, at);
    nids = f->nvals;
  } else {
    /* The ids of the items the field holds now, in order. */
    for (i = 1; rc == GDEFCORE_OK && f->ids == NULL && i < count; i++) {
      GDEFSTOR_TreeItem it;
      memset(&it, 0, sizeof it);
      it.size = sizeof it;
      if (gdefstor_tree_item(now, i, &it) == GDEFSTOR_OK && it.parent == 0 &&
          span_eq(it.field, it.field_len, f->name.p, f->name.n)) {
        at[nids] = i;
        ids[nids++] = it.id;
      }
    }
  }
  for (k = 0; rc == GDEFCORE_OK && k < f->nvals; k++) {
    GDEFSTOR_Value v;
    GDEFSTOR_Value held;
    size_t item = 0;
    uint64_t id = 0;
    size_t place = SIZE_MAX;
    if (f->ids != NULL) {
      /* By id: a value that moved keeps its item (story S6d). */
      id = f->ids[k];
      place = index_of(byid, nbyid, id);
    } else if (k < nids) {
      id = ids[k];
      place = at[k];
    }
    if (translation &&
        (id == 0 || (f->subjects != NULL &&
                        old_subject(info, f->subjects[k].p, f->subjects[k].n,
                            src)))) {
      continue;
    }
    rc = gdefcore_value_parse(info->type, info->scale, f->vals[k].p,
        f->vals[k].n, &v);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_ent_map(gdefstor_tree_add(tree, 0, f->name.p, f->name.n,
          id, &item));
    }
    if (rc == GDEFCORE_OK) {
      rc = set_value(tree, item, info, NULL, 0, f->name.p, f->name.n, &v,
          f->vals[k].p, f->vals[k].n, seals,
          now_value(now, place, NULL, 0, &held), src);
    }
  }
  gcu_allocator_free(cat->alloc, ids);
  gcu_allocator_free(cat->alloc, at);
  return rc;
}

/* The tree of one language of a doc for a save or a draft. A multiple of the
 * root keeps its items by id when the doc has them (a tree save, a read), else
 * by position: the k-th value goes in the item that holds the k-th value now,
 * so an unchanged list is unchanged. Group items keep their ids (story S6d).
 * Retired fields are left out, which keeps them.
 *
 * With @p translation, @p l is a language composed over the source
 * (gdefcore_ent_compose()) and the tree is what that language may write: the
 * shared items that have an id, by their id, with its translatable values, and
 * its own lists. Shared values and new shared items are the source's tree's,
 * and so are left out, as is a translation of a personal value whose subject
 * has changed. */
static GDEFCORE_Result build_tree(GDEFCORE_Catalog * cat,
    const GDEFSTOR_Type * type, const char * canon, int exists,
    const GDEFCORE_Lang * l, int translation, GDEFCORE_Seals * seals,
    GDEFSTOR_Tree ** out) {
  GDEFSTOR_Tree * tree = NULL;
  GDEFSTOR_Tree * now = NULL;
  IdAt * byid = NULL;
  size_t nbyid = 0;
  GDEFCORE_Result rc;
  size_t j;
  *out = NULL;
  rc = gdefcore_ent_map(gdefstor_tree_create(NULL, &tree));
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (exists) {
    GDEFSTOR_Result src = gdefstor_entity_tree(cat->store,
        (const char *)cat->tenant, cat->tenant_len, canon,
        GDEFCORE_PUBLIC_ID_LEN, l->lang.p, l->lang.n, 0, &now);
    if (src != GDEFSTOR_OK && src != GDEFSTOR_ERR_INVALID) {
      gdefstor_tree_free(tree);
      return gdefcore_ent_map(src);
    }
  }
  rc = ids_of(cat->alloc, now, &byid, &nbyid);
  for (j = 0; rc == GDEFCORE_OK && j < l->nfields; j++) {
    const GDEFCORE_Vals * f = &l->fields[j];
    GDEFSTOR_FieldInfo info;
    const GDEFCORE_Text * src = NULL;
    GDEFCORE_Text none;
    if (field_at(type, f->name.p, f->name.n, &info) != GDEFCORE_OK) {
      rc = GDEFCORE_ERR_INVALID;
      break;
    }
    if (info.retired ||
        (translation && !port_localized(type, &info) &&
            (info.flags & GDEFSTOR_FIELD_TRANSLATABLE) == 0)) {
      continue;
    }
    if ((info.flags & GDEFSTOR_FIELD_PERSONAL) != 0 && info.subject != NULL) {
      /* Story S6d: the subject is the root's value of its subject field. */
      src = root_value(l, info.subject, info.subject_len);
      if (src == NULL) {
        none.p = NULL;
        none.n = 0;
        src = &none;
      }
    }
    if ((info.flags & GDEFSTOR_FIELD_MULTIPLE) == 0) {
      GDEFSTOR_Value v;
      GDEFSTOR_Value held;
      if (f->nvals == 0) {
        continue; /* cleared: the tree leaves it out */
      }
      if (f->nvals > 1) {
        rc = GDEFCORE_ERR_INVALID;
        break;
      }
      if (translation && !port_localized(type, &info) && f->subjects != NULL &&
          old_subject(&info, f->subjects[0].p, f->subjects[0].n, src)) {
        continue;
      }
      rc = gdefcore_value_parse(info.type, info.scale, f->vals[0].p,
          f->vals[0].n, &v);
      if (rc == GDEFCORE_OK) {
        rc = set_value(tree, 0, &info, f->name.p, f->name.n, f->name.p,
            f->name.n, &v, f->vals[0].p, f->vals[0].n, seals,
            now_value(now, 0, f->name.p, f->name.n, &held), src);
      }
      continue;
    }
    if ((info.flags & GDEFSTOR_FIELD_PER_LANGUAGE) != 0) {
      /* The language has this list, which may be empty. */
      rc = gdefcore_ent_map(gdefstor_tree_set_list(tree, 0, f->name.p,
          f->name.n));
      if (rc != GDEFCORE_OK) {
        break;
      }
    }
    rc = build_list(cat, canon, &info, f,
        translation && !port_localized(type, &info), src, seals, now, byid,
        nbyid, tree);
  }
  if (rc == GDEFCORE_OK) {
    rc = build_groups(cat, type, l, seals, now, byid, nbyid, translation,
        tree);
  }
  gcu_allocator_free(cat->alloc, byid);
  gdefstor_tree_free(now);
  if (rc != GDEFCORE_OK) {
    gdefstor_tree_free(tree);
    return rc;
  }
  *out = tree;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_ent_value_subject(GDEFCORE_Catalog * cat,
    const char * canon, const char * lang, size_t lang_len, const char * field,
    size_t field_len, const char * text, size_t len,
    char out[GDEFCORE_PUBLIC_ID_LEN + 1], int * out_found) {
  GDEFSTOR_Tree * tree = NULL;
  GDEFSTOR_Draft * d = NULL;
  GDEFSTOR_Result src;
  GDEFCORE_Result rc = GDEFCORE_OK;
  *out_found = 0;
  src = gdefstor_entity_tree(cat->store, (const char *)cat->tenant,
      cat->tenant_len, canon, GDEFCORE_PUBLIC_ID_LEN, lang, lang_len, 0, &tree);
  if (src == GDEFSTOR_OK) {
    *out_found = tree_subject(cat->alloc, tree, field, field_len, text, len,
        out);
  } else if (src != GDEFSTOR_ERR_INVALID) {
    return gdefcore_ent_map(src);
  }
  gdefstor_tree_free(tree);
  tree = NULL;
  if (*out_found) {
    return GDEFCORE_OK;
  }
  src = gdefstor_draft_get(cat->store, (const char *)cat->tenant,
      cat->tenant_len, canon, GDEFCORE_PUBLIC_ID_LEN, &d);
  if (src == GDEFSTOR_OK) {
    GDEFSTOR_DraftInfo info;
    GDEFSTOR_Type * type = NULL;
    size_t i;
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    if (gdefstor_draft_info(d, &info) != GDEFSTOR_OK) {
      rc = GDEFCORE_ERR_CORRUPT;
    } else {
      rc = load_port_type(cat, info.type, info.type_len, &type);
    }
    for (i = 0; rc == GDEFCORE_OK && !*out_found && i < info.language_count;
         i++) {
      GDEFSTOR_DraftTree dt;
      memset(&dt, 0, sizeof dt);
      dt.size = sizeof dt;
      if (gdefstor_draft_tree(d, i, &dt) != GDEFSTOR_OK) {
        rc = GDEFCORE_ERR_CORRUPT;
        break;
      }
      if (!span_eq(dt.language, dt.language_len, lang, lang_len)) {
        continue;
      }
      rc = gdefcore_ent_map(gdefstor_tree_from_json(type, dt.json, dt.json_len,
          NULL, &tree));
      if (rc == GDEFCORE_OK) {
        *out_found = tree_subject(cat->alloc, tree, field, field_len, text,
            len, out);
      }
      gdefstor_tree_free(tree);
      tree = NULL;
    }
    gdefstor_type_free(type);
    gdefstor_draft_free(d);
  } else if (src != GDEFSTOR_ERR_INVALID) {
    rc = gdefcore_ent_map(src);
  }
  return rc;
}

/* Every language of a doc as a tree, borrowed by @p out for one call. */
typedef struct Trees {
  GDEFSTOR_Tree ** trees;
  GDEFSTOR_LanguageTree * langs;
  size_t n;
} Trees;

static void trees_free(const GDEFCORE_Allocator * alloc, Trees * t) {
  size_t i;
  for (i = 0; i < t->n; i++) {
    gdefstor_tree_free(t->trees[i]);
  }
  gcu_allocator_free(alloc, t->trees);
  gcu_allocator_free(alloc, t->langs);
  memset(t, 0, sizeof *t);
}

static GDEFCORE_Result doc_trees(GDEFCORE_Catalog * cat,
    const GDEFSTOR_Type * type, const char * type_name, size_t type_len,
    const char * canon, int exists, const GDEFCORE_Doc * doc,
    GDEFCORE_Seals * seals, Trees * out) {
  GDEFCORE_EntType decl;
  int loaded = 0;
  size_t i;
  GDEFCORE_Result rc = GDEFCORE_OK;
  memset(&decl, 0, sizeof decl);
  memset(out, 0, sizeof *out);
  if (doc->nlangs == 0) {
    return GDEFCORE_OK;
  }
  out->trees = (GDEFSTOR_Tree **)gcu_allocator_calloc(cat->alloc, doc->nlangs,
      sizeof *out->trees);
  out->langs = (GDEFSTOR_LanguageTree *)gcu_allocator_calloc(cat->alloc,
      doc->nlangs, sizeof *out->langs);
  if (out->trees == NULL || out->langs == NULL) {
    trees_free(cat->alloc, out);
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; i < doc->nlangs; i++) {
    const GDEFCORE_Text * lang = &doc->langs[i].lang;
    if (doc->source.n == 0 ||
        span_eq(doc->source.p, doc->source.n, lang->p, lang->n)) {
      rc = build_tree(cat, type, canon, exists, &doc->langs[i], 0, seals,
          &out->trees[i]);
    } else {
      GDEFCORE_Doc composed;
      memset(&composed, 0, sizeof composed);
      if (!loaded) {
        rc = gdefcore_ent_type_load(cat, type_name, type_len, &decl);
        loaded = rc == GDEFCORE_OK;
      }
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_ent_compose(cat->alloc, decl.decls, decl.ndecls, doc,
            lang->p, lang->n, &composed);
      }
      if (rc == GDEFCORE_OK) {
        rc = build_tree(cat, type, canon, exists, &composed.langs[0], 1, seals,
            &out->trees[i]);
        gdefcore_ent_doc_free(cat->alloc, &composed);
      }
    }
    if (rc != GDEFCORE_OK) {
      break;
    }
    out->n = i + 1;
    out->langs[i].size = sizeof out->langs[i];
    out->langs[i].language = doc->langs[i].lang.p;
    out->langs[i].language_len = doc->langs[i].lang.n;
    out->langs[i].tree = out->trees[i];
    out->langs[i].is_source = span_eq(doc->source.p, doc->source.n,
        doc->langs[i].lang.p, doc->langs[i].lang.n);
  }
  if (loaded) {
    gdefcore_ent_type_free(cat->alloc, &decl);
  }
  if (rc != GDEFCORE_OK) {
    trees_free(cat->alloc, out);
  }
  return rc;
}

GDEFCORE_Result gdefcore_ent_save_doc(GDEFCORE_Catalog * cat,
    GDEFSTOR_Write * write, const char * canon, const char * type_name,
    size_t type_len, uint64_t base, const GDEFSTOR_RevisionMeta * meta,
    const GDEFCORE_Doc * doc, GDEFCORE_Seals * seals, uint64_t * out_revision,
    int * out_conflict) {
  GDEFSTOR_Type * type = NULL;
  Trees t;
  GDEFSTOR_Result src;
  GDEFCORE_Result rc = load_port_type(cat, type_name, type_len, &type);
  *out_revision = 0;
  *out_conflict = 0;
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = doc_trees(cat, type, type_name, type_len, canon, 1, doc, seals, &t);
  gdefstor_type_free(type);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  src = gdefstor_entity_save_languages(write, canon, GDEFCORE_PUBLIC_ID_LEN,
      base, meta, t.langs, t.n, out_revision);
  trees_free(cat->alloc, &t);
  if (src == GDEFSTOR_ERR_CONFLICT) {
    /* The head moved since the op was staged: nothing was written. */
    *out_conflict = 1;
    return GDEFCORE_OK;
  }
  return gdefcore_ent_map(src);
}

GDEFCORE_Result gdefcore_ent_put_draft(GDEFCORE_Catalog * cat,
    GDEFSTOR_Write * write, const char * canon, const char * type_name,
    size_t type_len, uint64_t base, const GDEFCORE_Doc * doc,
    GDEFCORE_Seals * seals, const char * stamp, size_t stamp_len) {
  GDEFSTOR_Type * type = NULL;
  GDEFSTOR_DraftTree * drafts = NULL;
  uint8_t ** jsons = NULL;
  Trees t;
  size_t i;
  GDEFCORE_Result rc = load_port_type(cat, type_name, type_len, &type);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = doc_trees(cat, type, type_name, type_len, canon, base > 0, doc, seals,
      &t);
  if (rc == GDEFCORE_OK && t.n > 0) {
    drafts = (GDEFSTOR_DraftTree *)gcu_allocator_calloc(cat->alloc, t.n,
        sizeof *drafts);
    jsons = (uint8_t **)gcu_allocator_calloc(cat->alloc, t.n, sizeof *jsons);
    if (drafts == NULL || jsons == NULL) {
      rc = GDEFCORE_ERR_OOM;
    }
  }
  for (i = 0; rc == GDEFCORE_OK && i < t.n; i++) {
    size_t len = 0;
    rc = gdefcore_ent_map(gdefstor_tree_to_json(type, t.trees[i], &jsons[i],
        &len));
    drafts[i].size = sizeof drafts[i];
    drafts[i].language = t.langs[i].language;
    drafts[i].language_len = t.langs[i].language_len;
    drafts[i].json = jsons[i];
    drafts[i].json_len = len;
    drafts[i].is_source = t.langs[i].is_source;
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_map(gdefstor_draft_put(write, type_name, type_len, canon,
        GDEFCORE_PUBLIC_ID_LEN, base, stamp, stamp_len, drafts, t.n));
  }
  for (i = 0; jsons != NULL && i < t.n; i++) {
    gdefstor_bytes_free(NULL, jsons[i]);
  }
  gcu_allocator_free(cat->alloc, jsons);
  gcu_allocator_free(cat->alloc, drafts);
  trees_free(cat->alloc, &t);
  gdefstor_type_free(type);
  return rc;
}

/* ---- revisions, versions, ids --------------------------------------------- */

GDEFCORE_Result gdefcore_ent_history(GDEFCORE_Catalog * cat,
    const char * canon, size_t * out_count, size_t index, uint64_t * out_seq,
    char ** out_who, size_t * out_who_len) {
  GDEFSTOR_History * h = NULL;
  GDEFSTOR_RevisionInfo r;
  GDEFCORE_Result rc = gdefcore_ent_map(gdefstor_entity_history(cat->store,
      (const char *)cat->tenant, cat->tenant_len, canon, GDEFCORE_PUBLIC_ID_LEN,
      NULL, 0, &h));
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (out_count != NULL) {
    *out_count = gdefstor_history_revision_count(h);
  }
  if (out_seq != NULL) {
    memset(&r, 0, sizeof r);
    r.size = sizeof r;
    if (index >= gdefstor_history_revision_count(h) ||
        gdefstor_history_revision(h, index, &r) != GDEFSTOR_OK) {
      gdefstor_history_free(h);
      return GDEFCORE_ERR_INVALID;
    }
    *out_seq = r.revision;
    if (out_who != NULL) {
      *out_who = NULL;
      if (out_who_len != NULL) {
        *out_who_len = 0;
      }
      if (r.who_len > 0) {
        *out_who = dup_span(cat->alloc, r.who, r.who_len);
        if (*out_who == NULL) {
          gdefstor_history_free(h);
          return GDEFCORE_ERR_OOM;
        }
        if (out_who_len != NULL) {
          *out_who_len = r.who_len;
        }
      }
    }
  }
  gdefstor_history_free(h);
  return GDEFCORE_OK;
}

static int version_name(const char * canon, char out[40], size_t * out_len) {
  int n = snprintf(out, 40, "core.v:%.*s", GDEFCORE_PUBLIC_ID_LEN, canon);
  if (n <= 0 || n >= 40) {
    return 0;
  }
  *out_len = (size_t)n;
  return 1;
}

GDEFCORE_Result gdefcore_ent_version(GDEFCORE_Catalog * cat,
    const char * canon, uint64_t * out) {
  char name[40];
  size_t n = 0;
  if (!version_name(canon, name, &n)) {
    return GDEFCORE_ERR_INTERNAL;
  }
  return gdefcore_ent_map(gdefstor_counter_peek(cat->store,
      (const char *)cat->tenant, cat->tenant_len, name, n, out));
}

/* Zero at start, being static. */
static GCU_Atomic_Size versions_stamp;

size_t gdefcore_ent_versions_stamp(void) {
  return gcu_atomic_size_load(&versions_stamp);
}

void gdefcore_ent_versions_moved(void) {
  gcu_atomic_size_fetch_add(&versions_stamp, 1);
}

GDEFCORE_Result gdefcore_ent_versions(GDEFCORE_Catalog * cat,
    const char * const * ids, size_t count, uint64_t * out) {
  char (*names)[40];
  const char ** at;
  size_t * lens;
  size_t * which;
  uint64_t * got;
  size_t i;
  size_t n = 0;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (count == 0) {
    return GDEFCORE_OK;
  }
  names = (char (*)[40])gcu_allocator_calloc(cat->alloc, count, sizeof *names);
  at = (const char **)gcu_allocator_calloc(cat->alloc, count, sizeof *at);
  lens = (size_t *)gcu_allocator_calloc(cat->alloc, count, sizeof *lens);
  which = (size_t *)gcu_allocator_calloc(cat->alloc, count, sizeof *which);
  got = (uint64_t *)gcu_allocator_calloc(cat->alloc, count, sizeof *got);
  if (names == NULL || at == NULL || lens == NULL || which == NULL ||
      got == NULL) {
    rc = GDEFCORE_ERR_OOM;
  }
  for (i = 0; rc == GDEFCORE_OK && i < count; i++) {
    char canon[GDEFCORE_PUBLIC_ID_LEN + 1];
    out[i] = 0;
    if (ids[i] == NULL ||
        gdefcore_id_canonical(ids[i], strlen(ids[i]), canon) != GDEFCORE_OK) {
      continue;
    }
    if (!version_name(canon, names[n], &lens[n])) {
      rc = GDEFCORE_ERR_INTERNAL;
      break;
    }
    at[n] = names[n];
    which[n] = i;
    n += 1;
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_map(gdefstor_counter_peek_many(cat->store,
        (const char *)cat->tenant, cat->tenant_len, at, lens, n, got));
  }
  for (i = 0; rc == GDEFCORE_OK && i < n; i++) {
    out[which[i]] = got[i];
  }
  gcu_allocator_free(cat->alloc, names);
  gcu_allocator_free(cat->alloc, (void *)at);
  gcu_allocator_free(cat->alloc, lens);
  gcu_allocator_free(cat->alloc, which);
  gcu_allocator_free(cat->alloc, got);
  return rc;
}

GDEFCORE_Result gdefcore_ent_bump(GDEFSTOR_Write * write, const char * canon,
    uint64_t * out) {
  char name[40];
  size_t n = 0;
  uint64_t v = 0;
  if (!version_name(canon, name, &n)) {
    return GDEFCORE_ERR_INTERNAL;
  }
  if (out == NULL) {
    out = &v;
  }
  gdefcore_ent_versions_moved();
  return gdefcore_ent_map(gdefstor_counter_next(write, name, n, out));
}

/* ---- writes counted by type ---------------------------------------------- */

GDEFCORE_Result gdefcore_ent_type_mark(const char * type, size_t len,
    char out[GDEFCORE_PUBLIC_ID_LEN + 1]) {
  static const char kSalt[] = "core.type"; /* its NUL separates */
  GSEC_Sha256 ctx;
  uint8_t digest[GSEC_SHA256_DIGEST_LEN];
  if (type == NULL || len == 0) {
    return GDEFCORE_ERR_INVALID;
  }
  if (gsec_sha256_init(&ctx) != GSEC_OK ||
      gsec_sha256_update(&ctx, kSalt, sizeof kSalt) != GSEC_OK ||
      gsec_sha256_update(&ctx, type, len) != GSEC_OK ||
      gsec_sha256_final(&ctx, digest) != GSEC_OK) {
    return GDEFCORE_ERR_INTERNAL;
  }
  return gdefcore_id_encode(digest, out);
}

#define TYPE_COUNTER_BYTES (GDEFCORE_PUBLIC_ID_LEN + 8)

static int type_counter_name(const char * mark, char out[TYPE_COUNTER_BYTES],
    size_t * out_len) {
  int n = snprintf(out, TYPE_COUNTER_BYTES, "core.t:%.*s",
      GDEFCORE_PUBLIC_ID_LEN, mark);
  if (n <= 0 || n >= TYPE_COUNTER_BYTES) {
    return 0;
  }
  *out_len = (size_t)n;
  return 1;
}

GDEFCORE_Result gdefcore_ent_type_written(GDEFSTOR_Write * write,
    const char * type, size_t len) {
  char mark[GDEFCORE_PUBLIC_ID_LEN + 1];
  char name[TYPE_COUNTER_BYTES];
  size_t n = 0;
  uint64_t v = 0;
  GDEFCORE_Result rc = gdefcore_ent_type_mark(type, len, mark);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  if (!type_counter_name(mark, name, &n)) {
    return GDEFCORE_ERR_INTERNAL;
  }
  return gdefcore_ent_map(gdefstor_counter_next(write, name, n, &v));
}

GDEFCORE_Result gdefcore_ent_type_writes(GDEFCORE_Catalog * cat,
    const char (*marks)[GDEFCORE_PUBLIC_ID_LEN + 1], size_t count,
    uint64_t * out) {
  char (*names)[TYPE_COUNTER_BYTES];
  const char ** at;
  size_t * lens;
  size_t i;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (count == 0) {
    return GDEFCORE_OK;
  }
  names = (char (*)[TYPE_COUNTER_BYTES])gcu_allocator_calloc(cat->alloc, count,
      sizeof *names);
  at = (const char **)gcu_allocator_calloc(cat->alloc, count, sizeof *at);
  lens = (size_t *)gcu_allocator_calloc(cat->alloc, count, sizeof *lens);
  if (names == NULL || at == NULL || lens == NULL) {
    rc = GDEFCORE_ERR_OOM;
  }
  for (i = 0; rc == GDEFCORE_OK && i < count; i++) {
    if (!type_counter_name(marks[i], names[i], &lens[i])) {
      rc = GDEFCORE_ERR_INTERNAL;
    }
    at[i] = names[i];
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_ent_map(gdefstor_counter_peek_many(cat->store,
        (const char *)cat->tenant, cat->tenant_len, at, lens, count, out));
  }
  gcu_allocator_free(cat->alloc, names);
  gcu_allocator_free(cat->alloc, (void *)at);
  gcu_allocator_free(cat->alloc, lens);
  return rc;
}

/* ---- the rewrite mark ---------------------------------------------------- */

static const char kRewriteNs[] = "core.rewrite-mark";
static const char kRewriteKey[] = "mark";

static GDEFCORE_Result rewrite_mark_new(char mark[GDEFCORE_ENT_REWRITE_LEN]) {
  static const char hexd[] = "0123456789abcdef";
  uint8_t random[GDEFCORE_ENT_REWRITE_LEN / 2];
  size_t i;
  if (gsec_random_bytes(random, sizeof random, NULL) != GSEC_OK) {
    return GDEFCORE_ERR_INTERNAL;
  }
  for (i = 0; i < sizeof random; i++) {
    mark[2 * i] = hexd[random[i] >> 4];
    mark[2 * i + 1] = hexd[random[i] & 0x0fu];
  }
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_ent_rewrite_mark_record(
    GDEFSTOR_SnapshotRecord * record, char mark[GDEFCORE_ENT_REWRITE_LEN]) {
  memset(record, 0, sizeof *record);
  record->size = sizeof *record;
  record->ns = kRewriteNs;
  record->ns_len = sizeof kRewriteNs - 1;
  record->key = kRewriteKey;
  record->key_len = sizeof kRewriteKey - 1;
  record->schema = GDEFCORE_SCHEMA_CORE_STAMP;
  record->schema_len = sizeof GDEFCORE_SCHEMA_CORE_STAMP - 1;
  record->bytes = (const uint8_t *)mark;
  record->len = GDEFCORE_ENT_REWRITE_LEN;
  return rewrite_mark_new(mark);
}

GDEFCORE_Result gdefcore_ent_rewrite_mark_put(GDEFSTOR_Write * write) {
  char mark[GDEFCORE_ENT_REWRITE_LEN];
  GDEFSTOR_SnapshotRecord r;
  GDEFCORE_Result rc = gdefcore_ent_rewrite_mark_record(&r, mark);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  return gdefcore_ent_map(gdefstor_record_put(write, r.ns, r.ns_len, r.key,
      r.key_len, r.schema, r.schema_len, r.bytes, r.len));
}

GDEFCORE_Result gdefcore_ent_rewrite_mark(GDEFCORE_Catalog * cat,
    char out[GDEFCORE_ENT_REWRITE_LEN + 1]) {
  uint8_t * bytes = NULL;
  size_t len = 0;
  int found = 0;
  GDEFCORE_Result rc = gdefcore_ent_map(gdefstor_record_get(cat->store,
      (const char *)cat->tenant, cat->tenant_len, kRewriteNs,
      sizeof kRewriteNs - 1, kRewriteKey, sizeof kRewriteKey - 1, &found,
      &bytes, &len, NULL, NULL));
  out[0] = '\0';
  if (rc == GDEFCORE_OK && found) {
    if (len != GDEFCORE_ENT_REWRITE_LEN) {
      rc = GDEFCORE_ERR_CORRUPT;
    } else {
      memcpy(out, bytes, len);
      out[len] = '\0';
    }
  }
  gdefstor_bytes_free(NULL, bytes);
  return rc;
}

/* ---- what the kit made --------------------------------------------------- */

static const char kKitNs[] = "core.kit";
static const char kKitKey[] = "grant:site.post";

GDEFCORE_Result gdefcore_ent_kit_note(GDEFCORE_Catalog * cat, int on) {
  GDEFSTOR_Write * write = NULL;
  int deleted = 0;
  GDEFCORE_Result rc = gdefcore_ent_map(gdefstor_write_begin(cat->store,
      (const char *)cat->tenant, cat->tenant_len, NULL, &write));
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  rc = gdefcore_ent_map(on
          ? gdefstor_record_put(write, kKitNs, sizeof kKitNs - 1, kKitKey,
                sizeof kKitKey - 1, GDEFCORE_SCHEMA_CORE_STAMP,
                sizeof GDEFCORE_SCHEMA_CORE_STAMP - 1, (const uint8_t *)"1", 1)
          : gdefstor_record_delete(write, kKitNs, sizeof kKitNs - 1, kKitKey,
                sizeof kKitKey - 1, &deleted));
  if (rc != GDEFCORE_OK) {
    gdefstor_write_abort(write);
    return rc;
  }
  return gdefcore_ent_map(gdefstor_write_commit(write));
}

GDEFCORE_Result gdefcore_ent_kit_noted(GDEFCORE_Catalog * cat, int * out) {
  uint8_t * bytes = NULL;
  size_t len = 0;
  int found = 0;
  GDEFCORE_Result rc = gdefcore_ent_map(gdefstor_record_get(cat->store,
      (const char *)cat->tenant, cat->tenant_len, kKitNs, sizeof kKitNs - 1,
      kKitKey, sizeof kKitKey - 1, &found, &bytes, &len, NULL, NULL));
  gdefstor_bytes_free(NULL, bytes);
  *out = rc == GDEFCORE_OK && found;
  return rc;
}

GDEFCORE_Result gdefcore_ent_ids(GDEFCORE_Catalog * cat, const char * type,
    size_t type_len, char *** out_ids, size_t * out_count) {
  GDEFSTOR_Query q;
  GDEFSTOR_QueryResult * r = NULL;
  GDEFSTOR_Result src;
  char ** ids;
  size_t n;
  size_t i;
  *out_ids = NULL;
  *out_count = 0;
  memset(&q, 0, sizeof q);
  q.size = sizeof q;
  src = gdefstor_entity_query(cat->store, (const char *)cat->tenant,
      cat->tenant_len, type, type_len, &q, &r);
  if (src == GDEFSTOR_ERR_INVALID) {
    /* A type that was never declared has no entity. */
    return GDEFCORE_OK;
  }
  if (src != GDEFSTOR_OK) {
    return gdefcore_ent_map(src);
  }
  n = gdefstor_query_result_rows(r);
  ids = (char **)gcu_allocator_calloc(cat->alloc, n > 0 ? n : 1, sizeof *ids);
  if (ids == NULL) {
    gdefstor_query_result_free(r);
    return GDEFCORE_ERR_OOM;
  }
  for (i = 0; i < n; i++) {
    const char * e = NULL;
    size_t en = 0;
    if (gdefstor_query_result_entity(r, i, &e, &en) != GDEFSTOR_OK ||
        en != GDEFCORE_PUBLIC_ID_LEN) {
      gdefcore_ids_free(cat, ids, i);
      gdefstor_query_result_free(r);
      return GDEFCORE_ERR_CORRUPT;
    }
    ids[i] = dup_span(cat->alloc, e, en);
    if (ids[i] == NULL) {
      gdefcore_ids_free(cat, ids, i);
      gdefstor_query_result_free(r);
      return GDEFCORE_ERR_OOM;
    }
  }
  gdefstor_query_result_free(r);
  *out_ids = ids;
  *out_count = n;
  return GDEFCORE_OK;
}
