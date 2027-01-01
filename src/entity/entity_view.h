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
 * @file entity_view.h
 *
 * What the other subsystems use of src/entity. entity_internal.h is
 * src/entity's own and includes this; another subsystem includes this and not
 * that.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_ENTITY_ENTITY_VIEW_H
#define GHOTI_IO_GDEFCORE_SRC_ENTITY_ENTITY_VIEW_H

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-storage/snapshot.h>
#include <ghoti.io/defiant-storage/model.h>

#include <stddef.h>
#include <stdint.h>

typedef struct GDEFCORE_Text {
  char * p;
  size_t n;
} GDEFCORE_Text;

/* A field. @ref name is its path: a field of the root group is its name, one
 * inside a group `group.field` (story S6d). A type's decls are in pre-order,
 * each group before its fields. */
typedef struct GDEFCORE_Decl {
  GDEFCORE_Text name;
  int required;
  int many;
  int personal;
  size_t min_len;
  size_t max_len;
  int has_range;
  int64_t range_min;
  int64_t range_max;
  GDEFCORE_Text pattern;
  int type;    /* a GDEFSTOR_FieldType, never 0 */
  int scale;   /* DECIMAL */
  int indexed;
  int translatable;
  int per_language;
  GDEFCORE_Text subject; /* PERSONAL: the sibling reference naming the subject */
  /* REFERENCE: its target types, byte-sorted; the port's spec borrows both
   * arrays. */
  char * targets[GDEFSTOR_FIELD_MAX_TARGETS];
  size_t target_lens[GDEFSTOR_FIELD_MAX_TARGETS];
  size_t ntargets;
} GDEFCORE_Decl;

/* A field tree in texts (story S6d): the public GDEFCORE_Tree. Values are
 * canonical texts held as text values of a port tree; each item knows the
 * path of the field it sits under. */
/* A field of an item that a filtered read marked locked (story A6). */
typedef struct GDEFCORE_TreeLocked {
  size_t item;
  char * field;
  size_t field_len;
} GDEFCORE_TreeLocked;

struct GDEFCORE_Chain; /* language_internal.h */

/* The language a value, or a list, of a resolved tree was taken from. */
typedef struct GDEFCORE_TreeLang {
  size_t item;
  char field[65];
  size_t field_len;
  char lang[36];
} GDEFCORE_TreeLang;

struct GDEFCORE_Tree {
  const GDEFCORE_Allocator * alloc;
  GDEFSTOR_Tree * t;
  GDEFCORE_Text * paths;
  size_t npaths;
  size_t cap;
  GDEFCORE_TreeLocked * locked;
  size_t nlocked;
  /* The per-language lists an item has, empty ones included. */
  GDEFCORE_TreeLocked * lists;
  size_t nlists;
  /* A read that fell back through languages: never saved. */
  int resolved;
  /* Where each value and list was read from; the values' in item order. */
  GDEFCORE_TreeLang * value_langs;
  size_t nvalue_langs;
  size_t cap_value_langs;
  GDEFCORE_TreeLang * list_langs;
  size_t nlist_langs;
  size_t cap_list_langs;
};

/* Record where a value, or a list, was read from. A NULL @p lang records
 * nothing. */
GDEFCORE_Result gdefcore_ent_tree_set_value_lang(struct GDEFCORE_Tree * t,
    size_t item, const char * field, size_t field_len, const char * lang);
GDEFCORE_Result gdefcore_ent_tree_set_list_lang(struct GDEFCORE_Tree * t,
    size_t item, const char * field, size_t field_len, const char * lang);
/* The recorded language of a value, or NULL. */
const char * gdefcore_ent_tree_value_lang(const struct GDEFCORE_Tree * t,
    size_t item, const char * field, size_t field_len);

/* An entity as the port has it: a port entity, or an id its draft reserves. */
typedef struct GDEFCORE_EntLook {
  int exists;       /* a port entity */
  int reserved;     /* no port entity; a draft holds the id */
  char type[160];
  size_t type_len;
  char creator[130];
  size_t creator_len;
  uint64_t revision;
  int published;
  int deleted;
  int64_t created_ms;  /* when the port entity was made */
  int has_draft;
  uint64_t draft_base;
  char source[36];  /* the source language, once it has a revision */
  size_t source_len;
} GDEFCORE_EntLook;

/* Whether a reference field or a relation column may name @p s as a target
 * type: a machine name, not one of the kernel's two that hold no records. */
int gdefcore_ent_target_name_ok(const char * s, size_t n);

/* The canonical text of @p value, as a read gives it, a decimal at @p scale.
 * @p out->p is freed with @p alloc. */
GDEFCORE_Result gdefcore_ent_value_text(const GDEFCORE_Allocator * alloc,
    const GDEFSTOR_Value * value, int scale, GDEFCORE_Text * out);

/* An entity, a reservation or nothing (::GDEFCORE_ERR_INVALID). @p canon is
 * the canonical id. */
GDEFCORE_Result gdefcore_ent_lookup(GDEFCORE_Catalog * cat, const char * canon,
    GDEFCORE_EntLook * out);

/*
 * A stored entity as a read in @p chain shows it (language.h): the @p view of
 * it, or with @p seq not 0 that revision. Built-in types, whose values are all
 * in one language, read the tag asked for, else the source. The tree is marked
 * resolved and says where each value came from.
 */
GDEFCORE_Result gdefcore_ent_resolved_tree(GDEFCORE_Catalog * catalog,
    int view, uint64_t seq, const char * id, size_t id_len,
    const struct GDEFCORE_Chain * chain, struct GDEFCORE_Tree ** out_tree);

/*
 * The values of root field @p field of a resolved tree, as
 * gdefcore_entity_values() gives them: ERR_INVALID when it has none.
 * @p out_langs, when not NULL, takes the language of each.
 */
GDEFCORE_Result gdefcore_ent_tree_values(GDEFCORE_Catalog * catalog,
    const struct GDEFCORE_Tree * tree, const char * field, size_t field_len,
    char *** out_texts, size_t ** out_lens, size_t * out_count,
    char *** out_langs);

/*
 * gdefcore_ent_resolved_tree() and gdefcore_ent_tree_values() of one field of
 * the current view or the published one. A NULL @p chain reads the source.
 */
GDEFCORE_Result gdefcore_ent_values_resolved(GDEFCORE_Catalog * catalog,
    int view, const char * id, size_t id_len,
    const struct GDEFCORE_Chain * chain, const char * field, size_t field_len,
    char *** out_texts, size_t ** out_lens, size_t * out_count);

/* The versions of @p count entities in one read of the counters: 0 for an id
 * no write has touched, or that is no id. */
GDEFCORE_Result gdefcore_ent_versions(GDEFCORE_Catalog * cat,
    const char * const * ids, size_t count, uint64_t * out);
/* A number that changes whenever a write of this process moves a version, so
 * that versions held onto are read again. gdefcore_ent_versions_moved() says
 * that one has: after the commit, when the new version can be read. */
size_t gdefcore_ent_versions_stamp(void);
void gdefcore_ent_versions_moved(void);

/* ---- the rewrite mark ---------------------------------------------------- */

#define GDEFCORE_ENT_REWRITE_LEN 32

/* The write counters and the config epoch tell a cache what has changed, and
 * some changes move neither: a restore repeats their values, and an erasure,
 * a ledger replay and a re-index change stored rows without an entity apply.
 * Each of those writes a fresh random mark, which render keys carry. */

/* Put a fresh mark in @p write. */
GDEFCORE_Result gdefcore_ent_rewrite_mark_put(GDEFSTOR_Write * write);
/* A fresh mark as the record an import carries; @p mark holds its bytes and
 * must outlive @p record. */
GDEFCORE_Result gdefcore_ent_rewrite_mark_record(
    GDEFSTOR_SnapshotRecord * record, char mark[GDEFCORE_ENT_REWRITE_LEN]);
/* The mark of @p cat's store, or "" when nothing has written one. */
GDEFCORE_Result gdefcore_ent_rewrite_mark(GDEFCORE_Catalog * cat,
    char out[GDEFCORE_ENT_REWRITE_LEN + 1]);

/* ---- what the kit made --------------------------------------------------- */

/* Keep (@p on) or drop the note that the kit created the type `site.post` and
 * has not yet granted the reading of it. */
GDEFCORE_Result gdefcore_ent_kit_note(GDEFCORE_Catalog * cat, int on);
/* Whether the note is there. */
GDEFCORE_Result gdefcore_ent_kit_noted(GDEFCORE_Catalog * cat, int * out);

/* The allocator @p cat was opened with. */
const GDEFCORE_Allocator * gdefcore_ent_catalog_allocator(
    const GDEFCORE_Catalog * cat);

/* Whether the two spans are the same bytes. */
int gdefcore_ent_span_eq(const char * a, size_t an, const char * b, size_t bn);

/* The type @p changeset defines under the machine name @p type, by the last
 * operation that does: its kind, and its fields borrowed from the changeset.
 * 0 when none defines it (@p changeset may be NULL). */
int gdefcore_ent_staged_type(const GDEFCORE_Changeset * changeset,
    const char * type, size_t type_len, int * out_kind,
    const GDEFCORE_Decl ** out_decls, size_t * out_count);

#endif /* GHOTI_IO_GDEFCORE_SRC_ENTITY_ENTITY_VIEW_H */
