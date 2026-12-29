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
 * @file module_internal.h
 *
 * Private to src/module. Another subsystem includes module.h, not this.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_MODULE_MODULE_INTERNAL_H
#define GHOTI_IO_GDEFCORE_SRC_MODULE_MODULE_INTERNAL_H

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/allocator.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-core/negotiate.h>
#include <ghoti.io/defiant-storage/model.h>

#include <stddef.h>
#include <stdint.h>

/*
 * The tables a manifest declares (routes, menu links, settings, template
 * variables, grants), as the host holds them. module.c owns the modules and their
 * order; decl.c owns what a table means: copying it, resolving a handler or a
 * provider through the module's services, validating a set of modules, and
 * handing out the records an enumeration reports.
 *
 * Every string is a NUL-terminated copy the Decl owns, so the public records
 * point into it and stay valid until the host is destroyed: a Decl that a
 * reload replaces is retired onto the host's list, not freed.
 */

/** A service of the declaring module, as the host copied it. */
typedef struct DeclSvc {
  const char * name;
  size_t name_len;
  uint32_t version;
  const void * table;
} DeclSvc;

/** Why a handler or provider service could not be resolved. */
enum {
  kDeclResolved = 0,
  kDeclNoName = 1,
  kDeclNoService = 2,
  kDeclBadVersion = 3,
  kDeclBadTable = 4,
  kDeclBadSize = 5
};

typedef struct DeclPath {
  GDEFCORE_Module_Path pub;
  GDEFCORE_Module_Hop hops[GDEFCORE_MODULE_PATH_HOPS_MAX];
  GDEFCORE_Module_Hop_Value
      where[GDEFCORE_MODULE_PATH_HOPS_MAX][GDEFCORE_MODULE_HOP_VALUES_MAX];
} DeclPath;

typedef struct DeclFilter {
  GDEFCORE_Module_Filter pub;
  GDEFCORE_Module_Filter_Param params[GDEFCORE_MODULE_FILTER_PARAMS_MAX];
} DeclFilter;

typedef struct DeclRoute {
  GDEFCORE_Module_Declared_Route pub;
  const char * handler;
  size_t handler_len;
  int resolved;
  size_t index;
} DeclRoute;

typedef struct DeclLink {
  GDEFCORE_Module_Declared_Link pub;
  size_t index;
} DeclLink;

typedef struct DeclSetting {
  GDEFCORE_Module_Declared_Setting pub;
  size_t index;
} DeclSetting;

typedef struct DeclVar {
  GDEFCORE_Module_Contributed pub;
  const char * provider;
  size_t provider_len;
  int resolved;
  size_t index;
} DeclVar;

typedef struct DeclGrant {
  GDEFCORE_Module_Declared_Grant pub;
  size_t index;
} DeclGrant;

typedef struct DeclCallback {
  GDEFCORE_Module_Declared_Callback pub;
  size_t index;
} DeclCallback;

typedef struct DeclContributor {
  GDEFCORE_Module_Declared_Contributor pub;
  const char * handler;
  size_t handler_len;
  int resolved;
  size_t index;
} DeclContributor;

typedef struct DeclWidget {
  GDEFCORE_Module_Declared_Widget pub;
  const char * provider;
  size_t provider_len;
  int resolved;
  size_t index;
} DeclWidget;

typedef struct DeclLanguage {
  GDEFCORE_Language_Method pub;
  const char * handler;
  size_t handler_len;
  int resolved;
  size_t index;
} DeclLanguage;

typedef struct DeclRegion {
  GDEFCORE_Module_Declared_Region pub;
  size_t index;
} DeclRegion;

typedef struct DeclAsset {
  GDEFCORE_Module_Declared_Asset pub;
  size_t given_media_len; /* what the manifest named, before kind decides */
  size_t index;
} DeclAsset;

typedef struct DeclRelation {
  GDEFCORE_Module_Declared_Relation pub;
  GDEFCORE_Module_Relation_Column cols[GDEFCORE_RELATION_COLUMNS_MAX];
  /* What each column's targets point into. */
  const char * targets[GDEFCORE_RELATION_COLUMNS_MAX][GDEFSTOR_FIELD_MAX_TARGETS];
  size_t target_lens[GDEFCORE_RELATION_COLUMNS_MAX][GDEFSTOR_FIELD_MAX_TARGETS];
  size_t index;
} DeclRelation;

/* What is wrong with a declared Tang type, found at install and said at
 * enable (check_types in decl.c). */
enum {
  kTypeOk = 0,
  kTypeNoDescriptor = 1,  /* the entry's descriptor is NULL */
  kTypeRefused = 2,       /* gltang_type_registry_add refused it: lang-tang
                           * judges its size, name and every count */
  kTypeNotShared = 3,     /* the thread-safe flag is not set */
  kTypeTwice = 4          /* the same name and version earlier in the table */
};

typedef struct DeclType {
  GDEFCORE_Module_Declared_Type pub;
  char name[GLTANG_TYPE_NAME_MAX + 1];
  /* The version as decimal text: the key duplicates() compares beside the
   * name, so two versions of one name are two types. */
  char version[12];
  size_t version_len;
  int problem;
  size_t index;
} DeclType;

typedef struct Decl Decl;

struct Decl {
  const GDEFCORE_Allocator * alloc;
  Decl * next;
  char module[65];
  size_t module_len;
  void ** blocks;
  size_t nblocks;
  size_t cap_blocks;
  DeclRoute * routes;
  size_t nroutes;
  DeclLink * links;
  size_t nlinks;
  DeclSetting * settings;
  size_t nsettings;
  DeclVar * vars;
  size_t nvars;
  DeclGrant * grants;
  size_t ngrants;
  DeclRelation * relations;
  size_t nrelations;
  DeclCallback * callbacks;
  size_t ncallbacks;
  DeclContributor * contributors;
  size_t ncontributors;
  DeclWidget * widgets;
  size_t nwidgets;
  DeclAsset * assets;
  size_t nassets;
  DeclRegion * regions;
  size_t nregions;
  DeclType * types;
  size_t ntypes;
  DeclLanguage * languages;
  size_t nlanguages;
  DeclPath * paths;
  size_t npaths;
  DeclFilter * filters;
  size_t nfilters;
  /* The module's path provider: its service name, how it resolved (a
   * `kDecl...` value) and, when it did, its table. */
  const char * path_provider;
  size_t path_provider_len;
  int provider_resolved;
  GDEFCORE_Module_Path_Provider provider;
  /* The module's own registry of its types, made at install, sealed by the
   * first render that attaches it and shared by every render after; NULL
   * when the module declares none. Released with the Decl; a render that
   * still holds it keeps it alive. */
  GLTANG_TypeRegistry * registry;
};

/** The declarations of the modules in force, already in module order. */
typedef struct DeclRef {
  const Decl * decl;
} DeclRef;

/**
 * Copy the tables of @p man (a manifest already read at the size the module
 * filled). @p out is NULL when the module declares nothing. A table past its
 * maximum, a NULL pointer with a count, or a string past 64 KiB is refused
 * with @p err set; no meaning is checked here.
 */
GDEFCORE_Result gdefcore_decl_build(const GDEFCORE_Allocator * alloc,
    const char * module, size_t module_len,
    const GDEFCORE_Module_Manifest * man, const DeclSvc * svcs, size_t nsvcs,
    Decl ** out, char * err, size_t cap);

/** Free a Decl and its strings. NULL is ignored. */
void gdefcore_decl_free(Decl * decl);

/**
 * Check a set of modules' declarations as one site: every name, every
 * reference between entries, every duplicate, and the routes as a route table
 * would take them. 0 when valid; otherwise 1 and @p err names the entry and
 * its module. With @p local, the references that leave a module (a tab's
 * parent, a link's route and parent) are not followed, because the enable
 * that stages one module cannot know what the rest of its changeset will
 * add or take away; apply checks the whole set.
 */
int gdefcore_decl_validate(const DeclRef * refs, size_t n, int local,
    char * err, size_t cap);

GDEFCORE_Result gdefcore_decl_routes(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Route *** out, size_t * count);
GDEFCORE_Result gdefcore_decl_links(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Link *** out, size_t * count);
GDEFCORE_Result gdefcore_decl_settings(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Setting *** out, size_t * count);
GDEFCORE_Result gdefcore_decl_variables(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n, const GDEFCORE_Module_Contributed *** out,
    size_t * count);
GDEFCORE_Result gdefcore_decl_grants(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Grant *** out, size_t * count);

GDEFCORE_Result gdefcore_decl_callbacks(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Callback *** out, size_t * count);

GDEFCORE_Result gdefcore_decl_contributors(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Contributor *** out, size_t * count);

GDEFCORE_Result gdefcore_decl_regions(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Region *** out, size_t * count);
GDEFCORE_Result gdefcore_decl_widgets(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Widget *** out, size_t * count);

GDEFCORE_Result gdefcore_decl_types(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Type *** out, size_t * count);

/* The registries of the modules in @p refs that declare types, each retained:
 * the caller releases each with gltang_type_registry_release() and frees the
 * array with gcu_allocator_free(). */
GDEFCORE_Result gdefcore_decl_registries(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n, GLTANG_TypeRegistry *** out,
    size_t * count);

GDEFCORE_Result gdefcore_decl_assets(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Asset *** out, size_t * count);

/**
 * Add the contributors of @p refs to @p routes. On a refusal @p out_error (when
 * not NULL) holds the route table's own message.
 */
GDEFCORE_Result gdefcore_decl_add_contributors(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n, GDEFCORE_Routes * routes, char ** out_error,
    size_t * out_error_len,
    const GDEFCORE_Module_Declared_Contributor ** failed);

GDEFCORE_Result gdefcore_decl_relations(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Relation *** out, size_t * count);

/**
 * Add the routes of @p refs to @p routes, a tab after its parent. On a refusal
 * @p out_error (when not NULL) holds the route table's own message, and
 * @p failed (when not NULL) the route it refused. With @p local, a tab whose
 * parent is not among @p refs, and what hangs from it, is left out.
 */
GDEFCORE_Result gdefcore_decl_add_routes(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n, GDEFCORE_Routes * routes, char ** out_error,
    size_t * out_error_len, const GDEFCORE_Module_Declared_Route ** failed,
    int local);

/* Whether @p path is shaped as a named path of @p module may be: its own
 * name, its type, and hops each with the members its kind uses. Reads
 * nothing of the site. 0, or nonzero with a static @p why. */
int gdefcore_decl_path_check(const GDEFCORE_Module_Path * path,
    const char * module, size_t module_len, const char ** why);

GDEFCORE_Result gdefcore_decl_paths(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n, const GDEFCORE_Module_Path *** out,
    size_t * count);
GDEFCORE_Result gdefcore_decl_filters(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n, const GDEFCORE_Module_Filter *** out,
    size_t * count);

/* The provider of the module in force whose namespace holds @p name, with the
 * module's name in @p module, or NULL in @p out. */
GDEFCORE_Result gdefcore_module_path_provider(GDEFCORE_Host * host,
    const uint8_t * tenant, size_t tenant_len,
    const GDEFCORE_Changeset * projection, const char * name, size_t name_len,
    const GDEFCORE_Module_Path_Provider ** out, const char ** module);

#endif /* GHOTI_IO_GDEFCORE_SRC_MODULE_MODULE_INTERNAL_H */
