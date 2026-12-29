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
 * @file language.h
 * @brief The site's languages: how a tag is spelled, and what a read in one
 * falls back through.
 * @stability free
 *
 * A language tag is 1 to ::GDEFCORE_LANGUAGE_TAG_MAX bytes of subtags joined
 * by hyphens, each 1 to 8 ASCII letters and digits, the first starting with a
 * letter. Every call that takes a tag, for a read or a write, puts it in
 * RFC 5646 casing first (`fr-CA`, `zh-Hant-TW`; lower case after a
 * single-character subtag), so two casings of a tag are one language. A tag
 * that is not one is ::GDEFCORE_ERR_INVALID and nothing is read or written.
 *
 * A site declares its languages in the setting
 * ::GDEFCORE_SETTING_LANGUAGES: tags separated by spaces, the default first.
 * A site that has set nothing declares `en`. The first is the language of
 * new records and of a request that names none
 * (gdefcore_request_set_language()).
 *
 * **Two kinds of read.** A *resolved* read is for showing: every
 * `gdefcore_access_*` read, list filters, sorts and conditions, views and
 * rendering. A requested tag becomes the declared tags among itself and its
 * truncations (`zh-Hant-TW`, `zh-Hant`, `zh`; a trailing single-character
 * subtag goes too), and each record's source language after them. Each value
 * comes from the first of those that has one, each item of a shared list on
 * its own, and a per-language list whole from the first that has a list,
 * empty or not. No language after the source is consulted. An *exact* read is
 * one language's own content and nothing else: the `gdefcore_entity_*` reads,
 * a form's current values, diffs, drafts and exports. Only an exact read may
 * be saved back.
 */

#ifndef GHOTI_IO_GDEFCORE_LANGUAGE_H
#define GHOTI_IO_GDEFCORE_LANGUAGE_H

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/core.h>
#include <ghoti.io/defiant-core/entity.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Longest language tag, in bytes. */
#define GDEFCORE_LANGUAGE_TAG_MAX 35
/** Room for a language tag and its terminating NUL. */
#define GDEFCORE_LANGUAGE_TAG_SIZE (GDEFCORE_LANGUAGE_TAG_MAX + 1)
/** Most languages a site declares. */
#define GDEFCORE_LANGUAGES_MAX 64
/** Most subtags of a declared tag. */
#define GDEFCORE_LANGUAGE_SUBTAGS_MAX 8
/** Room for the declared languages as text, with its NUL. */
#define GDEFCORE_LANGUAGE_LIST_SIZE                                            \
  (GDEFCORE_LANGUAGES_MAX * GDEFCORE_LANGUAGE_TAG_SIZE)
/** The kernel setting that declares the site's languages. */
#define GDEFCORE_SETTING_LANGUAGES "core.languages"

/**
 * @brief @p tag in its one spelling, into @p out, NUL-terminated.
 *
 * ::GDEFCORE_ERR_INVALID, and @p out untouched, for a text that is not a tag.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_tag(const char * tag,
    size_t len, char out[GDEFCORE_LANGUAGE_TAG_SIZE], size_t * out_len);

/**
 * @brief The languages the site declares, in its spelling, separated by single
 * spaces, the default first. A stored list that cannot be read is `en`.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_declared(
    GDEFCORE_Catalog * catalog, char out[GDEFCORE_LANGUAGE_LIST_SIZE],
    size_t * out_len);

/**
 * @brief The site's default language: the first it declares.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_default(
    GDEFCORE_Catalog * catalog, char out[GDEFCORE_LANGUAGE_TAG_SIZE],
    size_t * out_len);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_LANGUAGE_H */
