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
#include <ghoti.io/defiant-core/negotiate.h>
#include <ghoti.io/defiant-core/request.h>
#include <ghoti.io/defiant-storage/query.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The longest stored declaration: every tag at its longest, and spaces. */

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
 * The declaration in force, into @p out: tags one space apart, the default
 * first. @p request, which may be NULL, remembers it for the epoch.
 */
GDEFCORE_Result gdefcore_lang_declared(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, char out[GDEFCORE_LANGUAGE_LIST_SIZE],
    size_t * out_len);

/*
 * The tags of the declared @p list among @p out's asked tag and its
 * truncations, the longest first, appended to @p out.
 */
void gdefcore_lang_chain_in(const char * list, size_t len,
    GDEFCORE_Chain * out);

/* The two stored lists of negotiate.h at their longest. */
#define GDEFCORE_LANGUAGE_PREFIXES_SIZE                                        \
  (GDEFCORE_LANGUAGES_MAX *                                                    \
          (GDEFCORE_LANGUAGE_TAG_SIZE + GDEFCORE_LANGUAGE_PREFIX_MAX + 1) +    \
      1)
#define GDEFCORE_LANGUAGE_METHODS_SIZE                                         \
  (GDEFCORE_LANGUAGE_METHODS_MAX * (GDEFCORE_LANGUAGE_METHOD_NAME_MAX + 1) + 1)

/*
 * core.language_methods and core.language_prefixes as they are stored, from
 * @p in. 0, with a sentence naming what is wrong in @p why, for one that may
 * not be saved. An empty list is one.
 */
int gdefcore_lang_method_list(const char * in, size_t len,
    char out[GDEFCORE_LANGUAGE_METHODS_SIZE], size_t * out_len, char * why,
    size_t why_cap);
int gdefcore_lang_prefix_list(const char * in, size_t len,
    char out[GDEFCORE_LANGUAGE_PREFIXES_SIZE], size_t * out_len, char * why,
    size_t why_cap);

/* core.language_hosts as it is stored, at its longest, with its NUL; and one
 * host of it, `name:port`. */
#define GDEFCORE_LANGUAGE_HOSTS_SIZE 1025
#define GDEFCORE_LANGUAGE_HOST_SIZE 262

/* Call @p fn for each language method the host program added, then for each
 * one of the modules enabled for the tenant, in AD-10 order. @p schema is the
 * module's stored-data schema version, 0 for the host program's. */
typedef void (*GDEFCORE_Module_Language_Visit_Fn)(void * user,
    const GDEFCORE_Language_Method * method, uint32_t schema);
GDEFCORE_Result gdefcore_module_language_visit(GDEFCORE_Host * host,
    const uint8_t * tenant, size_t tenant_len,
    GDEFCORE_Module_Language_Visit_Fn fn, void * user);

/* Whether @p n bytes of @p s are the shape of a `<module>.<name>` or
 * `host.<name>` method. */
int gdefcore_lang_method_name_shape(const char * s, size_t n);

int gdefcore_lang_host_list(const char * in, size_t len,
    char out[GDEFCORE_LANGUAGE_HOSTS_SIZE], size_t * out_len, char * why,
    size_t why_cap);
/*
 * The rule that makes every language expressible once hosts are set, over the
 * canonical lists: @p why is empty when they keep it.
 */
GDEFCORE_Result gdefcore_lang_hosts_rule(GDEFCORE_Catalog * catalog,
    const char * declared, size_t declared_len, const char * methods,
    size_t methods_len, const char * hosts, size_t hosts_len, char * why,
    size_t why_cap);

/* The bytes of a link state's render-key text. */
#define GDEFCORE_LANGUAGE_LINKS_KEY_SIZE                                       \
  (512 + GDEFCORE_LANGUAGE_HOSTS_SIZE +                                       \
      GDEFCORE_LANGUAGE_METHODS_MAX *                                          \
          (GDEFCORE_LANGUAGE_METHOD_NAME_MAX + 14) + GDEFCORE_LANGUAGE_METHODS_MAX *                                       \
             (GDEFCORE_LANGUAGE_METHOD_NAME_MAX + GDEFCORE_LANGUAGE_TAG_SIZE + \
                 4))

/*
 * What changes a request's links, as text: the scheme, the configured host and
 * port, and each method that writes with its tag. Empty for a request never
 * negotiated.
 */
GDEFCORE_Result gdefcore_lang_links_key(const GDEFCORE_Request * request,
    char out[GDEFCORE_LANGUAGE_LINKS_KEY_SIZE], size_t * out_len);

/* One range of an Accept-Language: it points into the header. */
typedef struct GDEFCORE_Accept_Range {
  const char * tag; /* a tag, or "*" */
  size_t len;
  int q; /* in thousandths */
} GDEFCORE_Accept_Range;

/* The ranges of @p in, at most the first 64 that are ones; none of a header
 * that is too long. */
size_t gdefcore_lang_accept_parse(const char * in, size_t len,
    GDEFCORE_Accept_Range out[GDEFCORE_ACCEPT_LANGUAGE_RANGES_MAX]);

/*
 * The collisions of a language's prefix. Each leaves @p why, a buffer of
 * @p why_cap bytes, empty when there is none, and otherwise holding a sentence
 * that names it.
 */
/* The declaration @p declared with the pairs @p pairs, both as stored, against
 * the reserved paths, each other, the enabled modules' routes as @p projection
 * would leave them, and every alias. */
GDEFCORE_Result gdefcore_lang_prefix_collision(GDEFCORE_Catalog * catalog,
    const GDEFCORE_Changeset * projection, const char * declared,
    size_t declared_len, const char * pairs, size_t pairs_len, char * why,
    size_t why_cap);
/* The routes of the modules @p changeset enables, against the prefixes. */
GDEFCORE_Result gdefcore_lang_module_collision(GDEFCORE_Changeset * changeset,
    char * why, size_t why_cap);
/* A path alias against the reserved paths and the prefixes. */
GDEFCORE_Result gdefcore_lang_alias_collision(GDEFCORE_Catalog * catalog,
    const char * alias, size_t alias_len, char * why, size_t why_cap);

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

/*
 * Inside the write that applies a changeset which writes a setting: want the
 * copies the settings it leaves ask for.
 */
GDEFCORE_Result gdefcore_language_copies_apply(GDEFCORE_Changeset * changeset,
    GDEFSTOR_Write * write);

#ifdef __cplusplus
}
#endif

/* A token in base64url, with its NUL. */
#define GDEFCORE_LANGUAGE_TOKEN_SIZE 4097
/* More than a site declares. */
#define GDEFCORE_LANGUAGE_SWITCH_MAX 64

/* One language the switcher offers. */
typedef struct GDEFCORE_Switch_Item {
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  /* The reference written for it. */
  char * href;
} GDEFCORE_Switch_Item;

typedef struct GDEFCORE_Switch {
  GDEFCORE_Switch_Item items[GDEFCORE_LANGUAGE_SWITCH_MAX];
  size_t count;
  /* Whether the items are posted to /language rather than followed. */
  int post;
  /* Whether somebody is signed in, and their form token. */
  int signed_in;
  char token[GDEFCORE_LANGUAGE_TOKEN_SIZE];
  /* The page being shown, without its language prefix, and its query. */
  char * to;
} GDEFCORE_Switch;

/* What the switcher offers this request's visitor, into a zeroed @p out. A
 * request that was never bound is offered nothing. Release with
 * gdefcore_lang_switch_free() whatever it returns. */
GDEFCORE_Result gdefcore_lang_switch(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, GDEFCORE_Switch * out);
void gdefcore_lang_switch_free(GDEFCORE_Catalog * catalog,
    GDEFCORE_Switch * sw);

#endif /* GHOTI_IO_GDEFCORE_SRC_LANGUAGE_LANGUAGE_INTERNAL_H */
