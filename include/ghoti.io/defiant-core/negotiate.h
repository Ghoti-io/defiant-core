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
 * @file negotiate.h
 * @brief Which language a web request is answered in.
 * @stability free
 *
 * An ordered list of **methods**, named in the setting
 * ::GDEFCORE_SETTING_LANGUAGE_METHODS, picks it. The first method in list
 * order that names a declared language (language.h), or a tag whose parent is
 * declared, wins; when none does, the request is shown in the site's default.
 * The declared tag that matched is what the request is given, never the text
 * the request sent. Input that is malformed or names no declared language
 * names nothing: the next method is asked.
 *
 * A method is **in the URL** (a path prefix, a query parameter) or it is not (a
 * header, a cookie). Every enabled method that is in the URL runs, so that a
 * prefix is taken off the path even when a method above it wins; the others run
 * in order until there is a winner. The response's `Vary` is the union of what
 * every method that ran consulted, whether or not it won; a site that declares
 * one language sends none. A name in the list that no method has is skipped.
 *
 * The built-in methods:
 *
 * | name | reads | `Vary` |
 * |---|---|---|
 * | `core.url_prefix` | the first segment of the path, when it is a declared language's prefix (::GDEFCORE_SETTING_LANGUAGE_PREFIXES) | none |
 * | `core.browser` | `Accept-Language` | `Accept-Language` |
 * | `core.query` | the query parameter `language` | none |
 * | `core.cookie` | the cookie `__Host-lang`, `lang` over plain HTTP | `Cookie` |
 * | `core.account` | the signed-in person's preference (gdefcore_account_language_get()) | `Cookie` |
 * | `core.subdomain` | the host (::GDEFCORE_SETTING_LANGUAGE_HOSTS) | |
 *
 * The core reads no socket: the caller hands the request over as strings, in a
 * ::GDEFCORE_Language_Input.
 */

#ifndef GHOTI_IO_GDEFCORE_NEGOTIATE_H
#define GHOTI_IO_GDEFCORE_NEGOTIATE_H

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/core.h>
#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/language.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-core/request.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief The setting that lists the enabled methods: their names, separated by
 * spaces, the first to be asked first.
 *
 * Empty is allowed and means that every request is shown in the default
 * language. A stored value that cannot be read reads as
 * ::GDEFCORE_LANGUAGE_METHODS_DEFAULT.
 */
#define GDEFCORE_SETTING_LANGUAGE_METHODS "core.language_methods"
/**
 * @brief The setting that renames languages' path prefixes: `tag=prefix` pairs
 * separated by spaces.
 *
 * A declared language without a pair uses its tag in lower case.
 */
#define GDEFCORE_SETTING_LANGUAGE_PREFIXES "core.language_prefixes"
/** @brief The settings group of the languages, their methods and prefixes. */
#define GDEFCORE_SETTINGS_LANGUAGE_GROUP "core.language"

#define GDEFCORE_LANGUAGE_METHOD_URL_PREFIX "core.url_prefix"
#define GDEFCORE_LANGUAGE_METHOD_BROWSER "core.browser"
#define GDEFCORE_LANGUAGE_METHOD_QUERY "core.query"
#define GDEFCORE_LANGUAGE_METHOD_COOKIE "core.cookie"
#define GDEFCORE_LANGUAGE_METHOD_ACCOUNT "core.account"
#define GDEFCORE_LANGUAGE_METHOD_SUBDOMAIN "core.subdomain"
/** @brief The methods of a site that has set none. */
#define GDEFCORE_LANGUAGE_METHODS_DEFAULT "core.url_prefix core.browser"

/** @brief The most methods a site may list. */
#define GDEFCORE_LANGUAGE_METHODS_MAX 16
/** @brief The longest method name, `<module>.<name>`, in bytes. */
#define GDEFCORE_LANGUAGE_METHOD_NAME_MAX 128
/** @brief The longest path prefix, in bytes. A prefix is `[a-z0-9-]`. */
#define GDEFCORE_LANGUAGE_PREFIX_MAX 35
/** @brief The query parameter `core.query` reads. */
#define GDEFCORE_LANGUAGE_QUERY "language"
/**
 * @brief The setting naming the host each language is served at, for
 * `core.subdomain`: `tag=host` or `tag=host:port` pairs separated by spaces,
 * each host for one language. It is local to an environment.
 *
 * Hosts are compared without regard to case, a trailing dot or a port; a port
 * is what links are written with. The default language's host is a fallback: it
 * names that language only when no other method in the URL matched. Once any
 * host is set the default language has one, and every declared language has a
 * host or there is another enabled method in the URL to say it.
 */
#define GDEFCORE_SETTING_LANGUAGE_HOSTS "core.language_hosts"

/** @brief The cookie `core.cookie` reads when the scheme is `http`. */
#define GDEFCORE_LANGUAGE_COOKIE "lang"
/** @brief The cookie `core.cookie` reads otherwise. A plain `lang` cookie,
 * which another host of the domain could set, is then nothing. */
#define GDEFCORE_LANGUAGE_COOKIE_SECURE "__Host-lang"
/** @brief The longest `Accept-Language` that is read, in bytes; a longer one is
 * ignored. */
#define GDEFCORE_ACCEPT_LANGUAGE_MAX 4096
/** @brief The most ranges of an `Accept-Language` that are read. */
#define GDEFCORE_ACCEPT_LANGUAGE_RANGES_MAX 64
/** @brief The most `Vary` names of one choice. */
#define GDEFCORE_LANGUAGE_VARY_MAX 16
/** @brief The longest `Vary` name, in bytes. */
#define GDEFCORE_LANGUAGE_VARY_NAME_MAX 64
/** Longest page, with its query, the language switcher's forms post back. A
 * longer one is offered no form. */
#define GDEFCORE_LANGUAGE_PATH_MAX 2047

/**
 * @brief A header of the request, by name and without regard to case.
 *
 * @return 1 with @p value and @p value_len set when the request has it, all its
 *   lines joined with ", "; 0 otherwise. The text need only live until the call
 *   that was given the input returns.
 */
typedef int (*GDEFCORE_Language_Header_Fn)(void * data, const char * name,
    size_t name_len, const char ** value, size_t * value_len);

/**
 * @brief What a request says, as strings. Zero it and set
 * @ref size to `sizeof`.
 *
 * The strings are the caller's and are not kept beyond the call, except where
 * the call says it copies them. A NULL string is an empty one.
 */
typedef struct GDEFCORE_Language_Input {
  size_t size; ///< `sizeof(GDEFCORE_Language_Input)`.
  /** `https` or `http`; NULL is `https`. */
  const char * scheme;
  size_t scheme_len; ///< Length of @ref scheme.
  /** The host the request came to, as sent. */
  const char * host;
  size_t host_len; ///< Length of @ref host.
  /** The configured host that generated links are written for. */
  const char * site_host;
  size_t site_host_len; ///< Length of @ref site_host.
  /** The configured port, or 0 for the scheme's own. */
  uint32_t site_port;
  /** The path, not percent-decoded, without the query. */
  const char * path;
  size_t path_len; ///< Length of @ref path.
  /** The query, without the `?`. */
  const char * query;
  size_t query_len; ///< Length of @ref query.
  /** Looks a header up; NULL when there are none. */
  GDEFCORE_Language_Header_Fn header;
  void * header_data; ///< Passed to @ref header.
  /** The signed-in principal, or NULL. gdefcore_language_negotiate() takes the
   * request's when this is NULL. */
  const char * principal;
  size_t principal_len; ///< Length of @ref principal.
  /** The name of the session cookie, which no method is given. */
  const char * session_cookie;
  size_t session_cookie_len; ///< Length of @ref session_cookie.
  /** The principal's preferred language. NULL reads the stored one
   * (gdefcore_account_language_get()); a text, the empty one too, stands in
   * for it, to ask what a visitor who had it would be shown. */
  const char * account_language;
  size_t account_language_len; ///< Length of @ref account_language.
} GDEFCORE_Language_Input;

/**
 * @brief The language chosen, and what was consulted to choose it. Set
 * @ref size to `sizeof` before the call; the core fills the rest.
 */
typedef struct GDEFCORE_Language_Choice {
  size_t size; ///< `sizeof(GDEFCORE_Language_Choice)`.
  /** The declared tag the request is shown in; the default when no method
   * named one. NUL-terminated. */
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t tag_len; ///< Length of @ref tag.
  /** The method that named it, empty when none did. NUL-terminated. */
  char method[GDEFCORE_LANGUAGE_METHOD_NAME_MAX + 1];
  size_t method_len; ///< Length of @ref method.
  /** How many bytes at the front of the input's path are a language prefix. */
  size_t prefix_len;
  /** The path without that prefix, `/` when nothing is left. It points into the
   * input's path, or at a constant. */
  const char * path;
  size_t path_len; ///< Length of @ref path.
  /** The `Vary` names, each NUL-terminated, none twice. */
  char vary[GDEFCORE_LANGUAGE_VARY_MAX][GDEFCORE_LANGUAGE_VARY_NAME_MAX + 1];
  size_t nvary; ///< How many of @ref vary are set.
  /** The response may not be cached. */
  int uncacheable;
} GDEFCORE_Language_Choice;

/**
 * @brief What a method's @ref GDEFCORE_Language_Method.detect is handed: the
 * request's parts, and the calls that say what it found.
 */
typedef struct GDEFCORE_Language_Call GDEFCORE_Language_Call;

/**
 * @brief The reference a method's @ref GDEFCORE_Language_Method.link edits: a
 * site-relative path, then maybe a query and a fragment.
 */
typedef struct GDEFCORE_Language_Reference GDEFCORE_Language_Reference;

/**
 * @brief One method. Built-ins and code's methods are the same struct.
 *
 * @ref detect reads the request through the `gdefcore_language_call_*`
 * accessors and says what it found with the `gdefcore_language_report_*` calls.
 * It reports a tag in any spelling; the core canonicalizes it and matches it
 * against the declared list, and a method never sets the request's language.
 * A method that returns anything but ::GDEFCORE_OK changes nothing and makes
 * the response uncacheable; ::GDEFCORE_ERR_OOM ends the choice.
 */
typedef struct GDEFCORE_Language_Method {
  size_t size; ///< `sizeof(GDEFCORE_Language_Method)`.
  /** `<module>.<name>`: what the setting lists. */
  const char * name;
  size_t name_len; ///< Length of @ref name.
  const char * label; ///< What an administrator is shown. NUL-terminated.
  const char * description; ///< One sentence about it. NUL-terminated.
  /** Read the request. */
  GDEFCORE_Result (*detect)(GDEFCORE_Language_Call * call, void * user);
  /**
   * Non-NULL when the method puts the language in the URL: mark @p reference
   * as being in the declared language @p tag, or with @p tag_len 0 take the
   * method's mark off it. A reference never carries the mark when a mark is
   * asked for. ::GDEFCORE_ERR_INVALID says the method cannot express the tag.
   * It edits through the `gdefcore_language_reference_*` calls, and must be a
   * function of the reference, the tag, the site's lists and the host, scheme
   * and port of @p call alone, because what is made with it is cached under
   * those.
   */
  GDEFCORE_Result (*link)(const GDEFCORE_Language_Call * call, const char * tag,
      size_t tag_len, GDEFCORE_Language_Reference * reference, void * user);
  void * user; ///< Passed to @ref detect and @ref link.
} GDEFCORE_Language_Method;

/**
 * @brief The built-in method named @p name, into @p out, whose `size` the
 * caller has set.
 *
 * @return ::GDEFCORE_OK, or ::GDEFCORE_ERR_INVALID when there is none or
 *   @p out is not of this size.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_method_builtin(
    const char * name, size_t name_len, GDEFCORE_Language_Method * out);

/** @brief The host the request came to. */
GDEFCORE_API const char * gdefcore_language_call_host(
    const GDEFCORE_Language_Call * call, size_t * out_len);
/** @brief The scheme, `https` when the input gave none. */
GDEFCORE_API const char * gdefcore_language_call_scheme(
    const GDEFCORE_Language_Call * call, size_t * out_len);
/** @brief The configured port, 0 for the scheme's own. */
GDEFCORE_API uint32_t gdefcore_language_call_port(
    const GDEFCORE_Language_Call * call);
/** @brief The path, not percent-decoded. */
GDEFCORE_API const char * gdefcore_language_call_path(
    const GDEFCORE_Language_Call * call, size_t * out_len);
/** @brief The query, without the `?`. */
GDEFCORE_API const char * gdefcore_language_call_query(
    const GDEFCORE_Language_Call * call, size_t * out_len);
/**
 * @brief The first value of the query parameter @p name, percent-decoded, `+`
 * as a space, into @p out of @p cap bytes.
 *
 * @return 1 when the query has the parameter and its value fits with a
 *   terminating NUL; 0 otherwise.
 */
GDEFCORE_API int gdefcore_language_call_parameter(
    const GDEFCORE_Language_Call * call, const char * name, size_t name_len,
    char * out, size_t cap, size_t * out_len);
/**
 * @brief The first cookie named @p name. The session cookie is never given.
 *
 * @return 1 when there is one.
 */
GDEFCORE_API int gdefcore_language_call_cookie(
    const GDEFCORE_Language_Call * call, const char * name, size_t name_len,
    const char ** out, size_t * out_len);
/**
 * @brief The request header @p name. `Cookie`, `Authorization` and
 * `Proxy-Authorization` are never given.
 *
 * @return 1 when the request has it.
 */
GDEFCORE_API int gdefcore_language_call_header(
    const GDEFCORE_Language_Call * call, const char * name, size_t name_len,
    const char ** out, size_t * out_len);
/** @brief The signed-in principal, or NULL. */
GDEFCORE_API const char * gdefcore_language_call_principal(
    const GDEFCORE_Language_Call * call, size_t * out_len);
/**
 * @brief The signed-in principal's preferred language, into @p out, with
 * @p out_len 0 when there is none or nobody is signed in.
 *
 * @return ::GDEFCORE_OK, or the failure to read it, which a method returns as
 *   its own.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_call_account(
    const GDEFCORE_Language_Call * call, char out[GDEFCORE_LANGUAGE_TAG_SIZE],
    size_t * out_len);
/**
 * @brief Point the reference at another of the site's hosts, `name` or
 * `name:port`; the scheme is the request's.
 *
 * A link to a host that is not the request's or one of
 * ::GDEFCORE_SETTING_LANGUAGE_HOSTS is not written.
 *
 * @return ::GDEFCORE_OK, or ::GDEFCORE_ERR_INVALID for text that is no host.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_reference_set_host(
    GDEFCORE_Language_Reference * reference, const char * host, size_t len);
/**
 * @brief The declared language that @p tag, in any spelling, is shown as: the
 * tag, or its nearest declared parent.
 *
 * For a method that has several candidates to choose among. @p out is
 * NUL-terminated.
 *
 * @return 1 when there is one.
 */
GDEFCORE_API int gdefcore_language_call_match(
    const GDEFCORE_Language_Call * call, const char * tag, size_t len,
    char out[GDEFCORE_LANGUAGE_TAG_SIZE], size_t * out_len);

/** @brief The language the method found. Text that is not a declared tag or a
 * declared tag's child names nothing. */
GDEFCORE_API void gdefcore_language_report_tag(GDEFCORE_Language_Call * call,
    const char * tag, size_t len);
/**
 * @brief The first @p len bytes of the path are the method's prefix.
 *
 * It must end on a segment boundary. Only a method that is in the URL may
 * report one.
 */
GDEFCORE_API void gdefcore_language_report_prefix(GDEFCORE_Language_Call * call,
    size_t len);
/**
 * @brief The method consulted the request header @p name, so the response
 * varies with it. A name that is not an HTTP token of at most
 * ::GDEFCORE_LANGUAGE_VARY_NAME_MAX bytes, or more than
 * ::GDEFCORE_LANGUAGE_VARY_MAX names, makes the response uncacheable.
 */
GDEFCORE_API void gdefcore_language_report_vary(GDEFCORE_Language_Call * call,
    const char * name, size_t len);
/** @brief What the method found holds for this request only. */
GDEFCORE_API void gdefcore_language_report_uncacheable(
    GDEFCORE_Language_Call * call);

/**
 * @brief Whether the site's list of methods names @p name, into @p out.
 *
 * A stored list that cannot be read is the default one.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_method_listed(
    GDEFCORE_Catalog * catalog, const char * name, size_t name_len, int * out);

/**
 * @brief Writes into @p out the signed form token the switcher's form posts for
 * a signed-in person, as text with its NUL.
 *
 * @return 1, or 0 when there is none to give.
 */
typedef int (*GDEFCORE_Language_Token_Fn)(void * user, char * out, size_t cap);

/**
 * @brief Let the `core.language_switcher` widget draw for a request that
 * gdefcore_language_negotiate() has been asked about.
 *
 * The widget offers a language only when choosing it would show it to this
 * visitor, which it asks gdefcore_language_choose() with the request's input.
 * Without this call it draws nothing. Nothing of @p input is copied but the
 * struct: its strings, its header lookup and @p user must live until the
 * request is destroyed.
 *
 * @param token NULL for a host that has no signed forms; a signed-in person is
 *   then offered nothing.
 * @return ::GDEFCORE_OK, or ::GDEFCORE_ERR_INVALID for a request that was not
 *   negotiated.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_switcher_bind(
    GDEFCORE_Request * request, const GDEFCORE_Language_Input * input,
    GDEFCORE_Language_Token_Fn token, void * user);

/**
 * @brief The request headers the switcher's questions consulted while the page
 * was drawn, for the response's `Vary`.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_switcher_vary(
    const GDEFCORE_Request * request,
    char names[GDEFCORE_LANGUAGE_VARY_MAX][GDEFCORE_LANGUAGE_VARY_NAME_MAX + 1],
    size_t * out_count);

/**
 * @brief Add a language method of the host program's own, named
 * `host.<name>`, which every tenant may then list.
 *
 * The struct and its text are copied; @p method's functions and `user` must
 * live as long as @p host. Add before the host serves requests.
 *
 * @return ::GDEFCORE_OK; ::GDEFCORE_ERR_INVALID for a name that is not
 *   `host.<name>`, one already added, or a method without a `detect` or a
 *   label; ::GDEFCORE_ERR_LIMIT past ::GDEFCORE_MODULE_LANGUAGE_METHODS_MAX.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_host_add_language_method(
    GDEFCORE_Host * host, const GDEFCORE_Language_Method * method);

/**
 * @brief The methods that may be listed for this tenant: the built-in ones,
 * the host program's, then those of the enabled modules.
 *
 * Their strings live while the host and its modules do.
 *
 * @param out Receives up to @p cap of them.
 * @param out_count Receives how many there are, which may be more than
 *   @p cap.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_methods(
    GDEFCORE_Catalog * catalog, GDEFCORE_Language_Method * out, size_t cap,
    size_t * out_count);

/**
 * @brief Which language @p input's request would be shown in.
 *
 * It reads the site's settings and @p input, and changes nothing, so it can be
 * asked about a request that has not been made.
 *
 * An unprefixed path whose first segment is excluded
 * (gdefcore_language_path_excluded()) is not negotiated: the choice is the
 * default, with no method and no `Vary`.
 *
 * @return ::GDEFCORE_OK; ::GDEFCORE_ERR_INVALID when the path is not one a
 *   page can have: it is not site-relative
 *   (gdefcore_language_path_relative()), either before or after its prefix is
 *   taken off, or a prefix stands before an excluded path. Also
 *   ::GDEFCORE_ERR_INVALID for an argument that is not of its size;
 *   ::GDEFCORE_ERR_OOM; or a settings read's failure.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_choose(
    GDEFCORE_Catalog * catalog, const GDEFCORE_Language_Input * input,
    GDEFCORE_Language_Choice * choice);

/**
 * @brief Choose @p request's language from @p input and set it.
 *
 * Call it once, before any read that resolves a value. It chooses as
 * gdefcore_language_choose() does, sets the request's language when a method
 * named one (gdefcore_request_set_language()), and keeps on the request, as
 * copies, what links are written from.
 *
 * @param choice Filled as by gdefcore_language_choose(); may be NULL.
 * @return As gdefcore_language_choose(); on failure the request is unchanged.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_negotiate(
    GDEFCORE_Catalog * catalog, GDEFCORE_Request * request,
    const GDEFCORE_Language_Input * input, GDEFCORE_Language_Choice * choice);

/**
 * @brief Whether a path is site-relative: it starts with exactly one `/` and
 * holds no byte at or below 0x20, no 0x7F and no backslash.
 *
 * A browser resolves such a path against the site it is on; `//host`, `/\host`
 * and a path with a tab or newline in it can name another one.
 */
GDEFCORE_API int gdefcore_language_path_relative(const char * path, size_t len);

/** @brief How many first path segments are excluded from negotiation. */
GDEFCORE_API size_t gdefcore_language_excluded_count(void);
/** @brief The @p index'th excluded segment, without slashes; NULL past the
 * end. */
GDEFCORE_API const char * gdefcore_language_excluded_at(size_t index);
/**
 * @brief Whether the first segment of @p path, with or without its leading
 * `/`, is excluded: it is never negotiated and has no prefixed form.
 */
GDEFCORE_API int gdefcore_language_path_excluded(const char * path, size_t len);
/**
 * @brief Whether @p segment may not be a language's prefix: an excluded
 * segment, or `v`, under which public views are served.
 */
GDEFCORE_API int gdefcore_language_segment_reserved(const char * segment,
    size_t len);

/** @brief The path of @p reference, without its query and fragment. */
GDEFCORE_API const char * gdefcore_language_reference_path(
    const GDEFCORE_Language_Reference * reference, size_t * out_len);
/** @brief Put the segment @p segment, `[a-z0-9-]`, in front of the path. */
GDEFCORE_API GDEFCORE_Result gdefcore_language_reference_add_prefix(
    GDEFCORE_Language_Reference * reference, const char * segment, size_t len);
/**
 * @brief Take @p len bytes, ending on a segment boundary, off the front of the
 * path; `/` is left when nothing is.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_reference_remove_prefix(
    GDEFCORE_Language_Reference * reference, size_t len);
/**
 * @brief Set the query parameter @p name to @p value, both percent-encoded
 * here, in place of any it has; NULL @p value removes it.
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_reference_set_parameter(
    GDEFCORE_Language_Reference * reference, const char * name,
    size_t name_len, const char * value, size_t value_len);

/**
 * @brief Write the reference @p reference as a link of this request.
 *
 * With @p tag NULL, the reference is marked as the request's own links are:
 * by the method that chose the language when it is in the URL, and by every
 * method in the URL that the request itself was marked by. One that names a
 * language already is not changed, and a request never negotiated changes
 * nothing.
 *
 * With a declared @p tag, every mark is taken off, the first enabled method in
 * the URL that can express @p tag writes it, and any method above that one
 * which would read another language from the result writes it too. A request
 * never negotiated needs @p input, for its scheme, site host and port.
 *
 * A negotiated request writes its links from the lists as they were when it
 * was negotiated.
 *
 * The query and fragment are kept. A reference that is not site-relative
 * (gdefcore_language_path_relative()) or starts with an excluded segment is
 * given back unchanged, as is one no method can write.
 *
 * Keeps nothing on the request. Free @p out with gdefcore_text_free().
 */
GDEFCORE_API GDEFCORE_Result gdefcore_language_link(GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const GDEFCORE_Language_Input * input,
    const char * reference, size_t reference_len, const char * tag,
    size_t tag_len, char ** out, size_t * out_len);

/** @brief The path of a negotiated request without its language prefix; empty
 * for one that was not. */
GDEFCORE_API const char * gdefcore_request_language_path(
    const GDEFCORE_Request * request, size_t * out_len);
/** @brief The query of a negotiated request, without the `?`. */
GDEFCORE_API const char * gdefcore_request_language_query(
    const GDEFCORE_Request * request, size_t * out_len);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFCORE_NEGOTIATE_H */
