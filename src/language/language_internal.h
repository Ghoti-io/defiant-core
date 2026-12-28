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
 * @file language_internal.h
 *
 * Private to defiant-core: tags, the declared list and the fallback order.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_LANGUAGE_LANGUAGE_INTERNAL_H
#define GHOTI_IO_GDEFCORE_SRC_LANGUAGE_LANGUAGE_INTERNAL_H

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/language.h>
#include <ghoti.io/defiant-core/request.h>
#include <ghoti.io/defiant-storage/query.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The longest stored declaration: every tag at its longest, and spaces. */
#define GDEFCORE_LANGUAGE_LIST_SIZE                                            \
  (GDEFCORE_LANGUAGES_MAX * GDEFCORE_LANGUAGE_TAG_SIZE)

/* A resolved fallback order. @ref tags point into @ref text, so a chain is
 * filled where it lives and never copied. */
typedef struct GDEFCORE_Chain {
  char asked[GDEFCORE_LANGUAGE_TAG_SIZE]; /* the tag asked for */
  size_t asked_len;
  GDEFSTOR_QueryLanguage tags[GDEFSTOR_QUERY_MAX_LANGUAGES];
  char text[GDEFSTOR_QUERY_MAX_LANGUAGES][GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t n;
} GDEFCORE_Chain;

/* Whether @p tag is a tag; if so, its one spelling into @p out. */
int gdefcore_lang_canon(const char * tag, size_t len,
    char out[GDEFCORE_LANGUAGE_TAG_SIZE], size_t * out_len);

/*
 * A declaration as it is stored: the tags of @p in, in one spelling, one space
 * apart, into @p out. 0, with a sentence naming what is wrong in @p why, for
 * one that may not be saved.
 */
int gdefcore_lang_list(const char * in, size_t len,
    char out[GDEFCORE_LANGUAGE_LIST_SIZE], size_t * out_len, char * why,
    size_t why_cap);

/*
 * The order a read in @p lang falls back through. NULL @p lang is the
 * request's language, or with no request, or none set on it, the site's
 * default. ERR_INVALID for a @p lang that is not a tag.
 */
GDEFCORE_Result gdefcore_lang_chain(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * lang, size_t lang_len,
    GDEFCORE_Chain * out);

/*
 * gdefcore_lang_chain() for a read whose answer is shown: one whose order is
 * not the request's own marks the request uncacheable, since its render key
 * carries the request's.
 */
GDEFCORE_Result gdefcore_lang_read_chain(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * lang, size_t lang_len,
    GDEFCORE_Chain * out);

/* The declaration remembered on a request for one catalog and epoch
 * (src/request). NULL when there is none. */
const char * gdefcore_request_declared(const GDEFCORE_Request * request,
    const GDEFCORE_Catalog * catalog, uint64_t epoch, size_t * out_len);
void gdefcore_request_keep_declared(GDEFCORE_Request * request,
    const GDEFCORE_Catalog * catalog, uint64_t epoch, const char * list,
    size_t len);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_SRC_LANGUAGE_LANGUAGE_INTERNAL_H */
