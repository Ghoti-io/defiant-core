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
 * @file entity_internal.h
 *
 * Private to src/entity. Another subsystem includes entity.h, not this.
 *
 * entity.c holds changesets: staging, the diff, the rating, the patch form,
 * apply. store.c holds what core keeps on the storage port (model.h): the
 * type records, the typed values, the field trees of each language, drafts,
 * revisions and the reads.
 */

#ifndef GHOTI_IO_GDEFCORE_SRC_ENTITY_ENTITY_INTERNAL_H
#define GHOTI_IO_GDEFCORE_SRC_ENTITY_ENTITY_INTERNAL_H

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-storage/query.h>
#include <ghoti.io/defiant-storage/snapshot.h>
#include <ghoti.io/defiant-storage/model.h>

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/cutil/mutex.h>

enum {
  GDEFCORE_OP_SAVE = 1,
  GDEFCORE_OP_CLEAR = 2,
  GDEFCORE_OP_DEFINE = 3,
  GDEFCORE_OP_ENABLE = 4,
  GDEFCORE_OP_DISABLE = 5,
  GDEFCORE_OP_DRAFT = 6,
  GDEFCORE_OP_PUBLISH = 7,
  GDEFCORE_OP_UNPUBLISH = 8,
  GDEFCORE_OP_REVERT = 10
};

typedef struct GDEFCORE_Text {
  char * p;
  size_t n;
} GDEFCORE_Text;

/* The values of one field of the root group. A multiple field's values are
 * the items of that field, in order: @ref ids, when it is not NULL, holds each
 * one's item id (0 for a new item), so a save keeps them by id and a reorder
 * moves order keys only (story S6d). With no ids (the flat API, a patch) the
 * k-th value goes in the item that holds the k-th value now. */
typedef struct GDEFCORE_Vals {
  GDEFCORE_Text name;
  GDEFCORE_Text * vals;
  size_t nvals;
  uint64_t * ids;
  /* A read's personal values: the subject the port keeps beside each one
   * (story S7), one per value; NULL when none was read with one. */
  GDEFCORE_Text * subjects;
  /* A composed doc's: the language each value was taken from, and the list
   * itself, borrowed from the doc it was composed of. NULL elsewhere. */
  const char ** from;
  const char * list_from;
} GDEFCORE_Vals;

struct GDEFCORE_Tree;

/* One language: the root group's values (@ref fields), and the items of its
 * group fields, at every depth (@ref groups: a tree whose root item holds no
 * value; NULL when there are none). */
typedef struct GDEFCORE_Lang {
  GDEFCORE_Text lang;
  GDEFCORE_Vals * fields;
  size_t nfields;
  struct GDEFCORE_Tree * groups;
} GDEFCORE_Lang;

/* An entity's values in every language, each as the canonical text of its
 * field's logical type. */
typedef struct GDEFCORE_Doc {
  GDEFCORE_Lang * langs;
  size_t nlangs;
  /* The record's source language: the stored entity's, else the draft's, else
   * the first language staged; empty while the doc holds none of these. A
   * save and a draft mark that language's tree (gdefcore_ent_doc_source()). */
  GDEFCORE_Text source;
} GDEFCORE_Doc;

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

/* A field's place: one of the root group that holds values (what the flat
 * calls see), or a group or a field inside one. */
int gdefcore_ent_decl_flat(const GDEFCORE_Decl * d);
/* The decl at @p path, or NULL. */
const GDEFCORE_Decl * gdefcore_ent_decl_at(const GDEFCORE_Decl * decls,
    size_t n, const char * path, size_t path_len);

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

GDEFCORE_Result gdefcore_ent_tree_new(const GDEFCORE_Allocator * alloc,
    struct GDEFCORE_Tree ** out);
GDEFCORE_Result gdefcore_ent_tree_clone(const struct GDEFCORE_Tree * in,
    struct GDEFCORE_Tree ** out);
/* Same items (ids, parents, fields, order) and the same values. */
int gdefcore_ent_tree_equal(const struct GDEFCORE_Tree * a,
    const struct GDEFCORE_Tree * b);
/* Whether the items under root field @p field (and below) are the same. */
int gdefcore_ent_tree_field_equal(const struct GDEFCORE_Tree * a,
    const struct GDEFCORE_Tree * b, const char * field, size_t field_len);
/* Items directly under the root of @p t at @p field. */
size_t gdefcore_ent_tree_count_under(const struct GDEFCORE_Tree * t,
    size_t item, const char * field, size_t field_len);
/* Set a value, with the subject a personal value names (may be NULL). */
GDEFCORE_Result gdefcore_ent_tree_put(struct GDEFCORE_Tree * t, size_t item,
    const char * field, size_t field_len, const char * text, size_t len,
    const char * subject, size_t subject_len);
/* Append @p value (taken over on success) to field @p name of @p l; with
 * @p has_id, as the item @p id of a multiple field; with @p subject (may be
 * NULL), the subject a personal value was read with. */
GDEFCORE_Result gdefcore_ent_lang_add(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Lang * l, const char * name, size_t name_len,
    const GDEFCORE_Text * value, int has_id, uint64_t id,
    const char * subject, size_t subject_len);
/* Free a field's values, ids and subjects (not its name). */
void gdefcore_ent_vals_clear(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Vals * f);
/* The subject of value @p k of item @p item of @p t, or NULL. */
const char * gdefcore_ent_tree_value_subject(const struct GDEFCORE_Tree * t,
    size_t item, size_t k, size_t * out_len);
/* The path of a value of item @p item: @p field under the item's path. */
GDEFCORE_Result gdefcore_ent_tree_value_path(const struct GDEFCORE_Tree * t,
    size_t item, const char * field, size_t field_len, GDEFCORE_Text * out);


typedef struct GDEFCORE_Op {
  int kind;
  GDEFCORE_Text id;
  int have_row;        /* the op names an entity (or a stored type) */
  int reserved;        /* the entity has no port entity: its draft reserves it */
  GDEFCORE_Text type_name;
  int type_kind;
  int type_subjects;   /* DEFINE: the type's entities are subjects (story S7) */
  GDEFCORE_Text machine;
  GDEFCORE_Doc staged;
  GDEFCORE_Doc base;
  uint64_t base_seq;   /* the revision when staged (a type: its version) */
  uint64_t base_ver;   /* the entity's version when the op was staged */
  int have_ver;
  uint64_t target_seq; /* REVERT: the revision copied */
  uint64_t draft_base; /* DRAFT: the revision the draft is made from */
  uint64_t written;    /* after apply: the revision the op wrote, 0 for none */
  int unpublish;       /* UNPUBLISH: what becomes of the record's draft */
  GDEFCORE_Doc draft;  /* UNPUBLISH: the languages the draft holds */
  int draft_dropped;   /* after apply: the draft could not be written */
  GDEFCORE_Decl * decls;
  size_t ndecls;
} GDEFCORE_Op;

/* A sealed value a changeset was handed with its subject and, from the seal,
 * its blind-index MAC (gdefcore_changeset_note_sealed()). */
typedef struct GDEFCORE_SealNote {
  GDEFCORE_Text text;
  char subject[GDEFCORE_PUBLIC_ID_LEN + 1];
  uint8_t mac[GDEFSTOR_BLIND_MAC_BYTES];
  int has_mac;
} GDEFCORE_SealNote;

struct GDEFCORE_Catalog {
  GDEFSTOR_Store * store;
  uint8_t * tenant;
  size_t tenant_len;
  const GDEFCORE_Allocator * alloc;
  GDEFCORE_Limits limits;
  GDEFCORE_Host * host;
  struct GDEFCORE_Subjects * subjects; /* the keys that index its values */
  /* Whole-entity reads from the store (gdefcore_catalog_doc_reads()). */
  GCU_Atomic_Size doc_reads;
  /* What parts of the library keep per catalog (gdefcore_catalog_cache()). */
  GCU_MUTEX_T cache_lock;
  int cache_lock_made;
  struct {
    char name[24];
    void * object;
    GDEFCORE_Catalog_Release_Fn release;
  } caches[4];
  size_t ncaches;
  /* A migration's catalog (migrate.c): its step's write, the component the
   * step brings forward and the version it writes, and the step's clock.
   * NULL outside a step. */
  GDEFSTOR_Write * mig_write;
  char mig_comp[GDEFSTOR_SCHEMA_COMPONENT_MAX + 1];
  size_t mig_comp_len;
  uint32_t mig_to;
  int64_t mig_now;
  /* The components a write has checked already (schema.c): where the
   * tenant's data of each stands, for the write's stamps. */
  const GDEFSTOR_Write * checked_write;
  struct {
    char name[GDEFSTOR_SCHEMA_COMPONENT_MAX + 1];
    size_t len;
    uint32_t version;
  } checked[8];
  size_t nchecked;
};

struct GDEFCORE_Changeset {
  GDEFCORE_Catalog * catalog;
  uint64_t epoch;
  GDEFCORE_Text actor;
  GDEFCORE_Text why;
  GDEFCORE_Op * ops;
  size_t nops;
  GDEFCORE_Text conflict;
  GDEFCORE_Text refusal;
  GDEFCORE_Text * lines;
  size_t nlines;
  int applied;
  GDEFCORE_Request * request;
  int accept_sealed;
  /* Set while a parsed patch stages an op that is not a plain save: its
   * required fields are asked when it is applied. */
  int unchecked;
  /* A restore taking checks-off out of stored views: they are written as
   * they are, resolving or not (viewdef.c). */
  int views_held;
  /* The records whose drafts the last apply dropped, one per line. */
  GDEFCORE_Text dropped;
  GDEFCORE_SealNote * notes;
  size_t nnotes;
  struct GDEFCORE_Subjects * subjects; /* over the catalog's, when set */
  /* A scheduled publish (schedule.c): its job row's key, the runner's now,
   * which is also the write's clock, and what the apply found. */
  GDEFCORE_Text job_key;
  int64_t job_now;
  int job_outcome;
};

/* The values the @p index-th touched record of @p changeset will have once
 * its op is applied: what a save or a draft stages, the revision a revert
 * copies, the draft a publish applies (or what is published when there is
 * none), and the draft an unpublish writes. *out_tree is NULL when the op
 * leaves no values. Free with gdefcore_tree_free(). */
GDEFCORE_Result gdefcore_ent_written_tree(const GDEFCORE_Changeset * changeset,
    size_t index, GDEFCORE_Tree ** out_tree);

/* GDEFCORE_Op::unpublish. */
#define GDEFCORE_UNPUBLISH_PLAIN 0   /* no draft */
#define GDEFCORE_UNPUBLISH_CURRENT 1 /* the draft becomes the current values */
#define GDEFCORE_UNPUBLISH_HISTORY 2 /* the draft goes into the history, the
                                      * current values stay */
#define GDEFCORE_UNPUBLISH_DROP 3    /* the draft cannot be written */

/* ---- store.c ------------------------------------------------------------- */

/* The `draft` argument of gdefcore_ent_read_doc(): 1 reads the draft over the
 * revision; this reads only what the draft holds. */
#define GDEFCORE_READ_DRAFT_ONLY 2

/* The record namespace of type declarations, keyed by machine name, and the
 * counter of the config epoch. */
#define GDEFCORE_ENT_TYPE_NS "core.type"
#define GDEFCORE_ENT_EPOCH "core.epoch"
/* Who wrote an entity's draft, keyed by public id: the author of the revision
 * a publish applies it as (defect 1.5.3: the publisher is not the author). */
#define GDEFCORE_ENT_DRAFT_NS "core.draft"
/* An entity's own subject (story S7), keyed by its public id: the subject's
 * public id, for an entity of a type whose entities are subjects. */
#define GDEFCORE_ENT_SUBJECT_NS "core.subject"

/* The entity's own subject, copied to @p out; *out_found 0 when it has none. */
GDEFCORE_Result gdefcore_ent_own_subject(GDEFCORE_Catalog * cat,
    const char * canon, char out[GDEFCORE_PUBLIC_ID_LEN + 1], int * out_found);

/* What a stored type says (a record, beside its port declaration). */
typedef struct GDEFCORE_EntType {
  int kind;
  int subjects; /* its entities are subjects (story S7) */
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  uint64_t version;
  GDEFCORE_Decl * decls;
  size_t ndecls;
  /* For a write only: indexes over two root fields to declare beside the ones
   * the port's declaration holds already, which every write keeps. */
  const GDEFSTOR_IndexSpec * add_indexes;
  size_t nadd_indexes;
} GDEFCORE_EntType;

/* Declare each of @p want the stored type lacks, the type otherwise as it is;
 * nothing is written where it holds them all. */
GDEFCORE_Result gdefcore_ent_type_index(GDEFCORE_Catalog * cat,
    const char * name, size_t name_len, const GDEFSTOR_IndexSpec * want,
    size_t count);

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

/* Make @p lang the source language of @p doc, unless it has one. */
GDEFCORE_Result gdefcore_ent_doc_source(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Doc * doc, const char * lang, size_t lang_len);

const GDEFCORE_Allocator * gdefcore_ent_alloc(const GDEFCORE_Allocator * a);
GDEFCORE_Result gdefcore_ent_map(GDEFSTOR_Result rc);

/* Whether a reference field or a relation column may name @p s as a target
 * type: a machine name, not one of the kernel's two that hold no records. */
int gdefcore_ent_target_name_ok(const char * s, size_t n);
void gdefcore_ent_text_clear(const GDEFCORE_Allocator * alloc, GDEFCORE_Text * t);
GDEFCORE_Result gdefcore_ent_text_set(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Text * t, const char * p, size_t n);
char * gdefcore_ent_dup(const GDEFCORE_Allocator * alloc, const char * p,
    size_t n);
int gdefcore_ent_span_eq(const char * a, size_t an, const char * b, size_t bn);

void gdefcore_ent_doc_free(const GDEFCORE_Allocator * alloc, GDEFCORE_Doc * doc);
GDEFCORE_Result gdefcore_ent_doc_clone(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Doc * in, GDEFCORE_Doc * out);
void gdefcore_ent_decls_free(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Decl * decls, size_t n);
GDEFCORE_Result gdefcore_ent_decls_copy(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * in, size_t n, GDEFCORE_Decl ** out);
void gdefcore_ent_type_free(const GDEFCORE_Allocator * alloc,
    GDEFCORE_EntType * t);

/* A type's record: ::GDEFCORE_ERR_INVALID when there is none. */
GDEFCORE_Result gdefcore_ent_type_load(GDEFCORE_Catalog * cat,
    const char * name, size_t name_len, GDEFCORE_EntType * out);
/* Write a type's record and declare it on the port, in @p write. */
GDEFCORE_Result gdefcore_ent_type_write(GDEFCORE_Catalog * cat,
    GDEFSTOR_Write * write, const char * name, size_t name_len,
    const GDEFCORE_EntType * t);

/* The canonical text of @p value, as a read gives it, a decimal at @p scale.
 * @p out->p is freed with @p alloc. */
GDEFCORE_Result gdefcore_ent_value_text(const GDEFCORE_Allocator * alloc,
    const GDEFSTOR_Value * value, int scale, GDEFCORE_Text * out);

/* Parse @p text as a value of @p decl's type, in place: the canonical text
 * replaces it. ::GDEFCORE_ERR_INVALID when it is not one. */
GDEFCORE_Result gdefcore_ent_value_check(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * decl, const char * text, size_t len,
    GDEFCORE_Text * out_canonical);

/* An entity, a reservation or nothing (::GDEFCORE_ERR_INVALID). @p canon is
 * the canonical id. */
GDEFCORE_Result gdefcore_ent_lookup(GDEFCORE_Catalog * cat, const char * canon,
    GDEFCORE_EntLook * out);

/* The values of an entity: the current trees (@p revision 0) or as of a
 * revision, or (@p draft) its draft over the current trees. */
GDEFCORE_Result gdefcore_ent_read_doc(GDEFCORE_Catalog * cat,
    const char * canon, uint64_t revision, int draft, GDEFCORE_Doc * out);

/* gdefcore_ent_read_doc() for a caller that has just looked the entity up
 * (@p known is gdefcore_ent_lookup()'s answer for @p canon): the lookup is not
 * made again, which is two storage reads and a draft read. */
GDEFCORE_Result gdefcore_ent_read_doc_look(GDEFCORE_Catalog * cat,
    const char * canon, const GDEFCORE_EntLook * known, uint64_t revision,
    int draft, GDEFCORE_Doc * out);

/*
 * Where the trees of a save or a draft find each personal value's subject,
 * and how a save gives a changed one its blind-index MAC (stories S6c, S7). A
 * personal value is a sealed text in a doc; on the port it is that text and
 * its subject. The subject of a value is the one its field's declaration
 * names (AD-19): the field's subject reference in the same item, else the
 * entity's own subject (@ref own); a value with neither is refused
 * (@ref unknown), and so is one a note says was sealed for someone else. A
 * save (@ref index) decides whether a value changed by its plaintext: a value
 * whose sealed text differs from the current one at its place but opens to
 * the same plaintext for the same subject keeps the stored ciphertext, so it
 * writes no item version and no blind row (AD-19: encryption is randomized).
 * Every personal value that does change gets a MAC: the note's, else one
 * computed from the value with @ref subjects. Neither is given for a subject
 * that is erased, and the save is refused (@ref erased): an erased subject's
 * key is gone, and with it every new value of theirs (AD-19). A draft gets
 * no MAC (AD-14).
 */
typedef struct GDEFCORE_Seals {
  const GDEFCORE_SealNote * notes;
  size_t nnotes;
  struct GDEFCORE_Subjects * subjects;
  int index;
  char own[GDEFCORE_PUBLIC_ID_LEN + 1]; /* the entity's own subject, or "" */
  int erased;     /* out */
  int unknown;    /* out */
} GDEFCORE_Seals;

/* The trees of a doc for a save, items keyed to the current trees so an
 * unchanged value stays unchanged. */
GDEFCORE_Result gdefcore_ent_save_doc(GDEFCORE_Catalog * cat,
    GDEFSTOR_Write * write, const char * canon, const char * type,
    size_t type_len, uint64_t base, const GDEFSTOR_RevisionMeta * meta,
    const GDEFCORE_Doc * doc, GDEFCORE_Seals * seals, uint64_t * out_revision,
    int * out_conflict);
/* The doc as the draft of the entity, made from revision @p base. */
GDEFCORE_Result gdefcore_ent_put_draft(GDEFCORE_Catalog * cat,
    GDEFSTOR_Write * write, const char * canon, const char * type,
    size_t type_len, uint64_t base, const GDEFCORE_Doc * doc,
    GDEFCORE_Seals * seals, const char * stamp, size_t stamp_len);

/* Whether @p path is a per-language field or sits under one. */
int gdefcore_ent_localized(const GDEFCORE_Decl * decls, size_t ndecls,
    const char * path, size_t path_len);
/* Field @p name of @p l with no value: an empty per-language list. Nothing
 * when the field is there. */
GDEFCORE_Result gdefcore_ent_lang_empty(const GDEFCORE_Allocator * alloc,
    GDEFCORE_Lang * l, const char * name, size_t name_len);
/*
 * The one composing function: language @p lang of @p doc as it reads, into
 * @p out, a doc of that one language. The source's items and shared values,
 * overlaid with the language's translatable values by item id and with its
 * own lists. The source language reads as it is; a language @p doc lacks
 * reads the shared values alone.
 */
GDEFCORE_Result gdefcore_ent_compose(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * decls, size_t ndecls, const GDEFCORE_Doc * doc,
    const char * lang, size_t lang_len, GDEFCORE_Doc * out);

/*
 * @p doc resolved by a fallback order, into @p out, a doc of one language
 * named by the order's first tag (the source when it is empty): each value
 * from the first language of @p chain that has it, the source's after them,
 * and no language after the source. A per-language list is taken whole from
 * the first that has one. ERR_INVALID for a doc with no source tree.
 */
GDEFCORE_Result gdefcore_ent_compose_chain(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * decls, size_t ndecls, const GDEFCORE_Doc * doc,
    const GDEFSTOR_QueryLanguage * chain, size_t nchain, GDEFCORE_Doc * out);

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

/*
 * Whether @p in, staged in a language that is not the source, changes nothing
 * every language shares: each shared value is the source's as staged (@p s) or
 * as stored (@p b, may be NULL), each shared item one of theirs. With @p only,
 * the @p nonly fields written and no groups. ::GDEFCORE_ERR_INVALID with the
 * field in @p path (the caller's to free), *is_new for a new item.
 */
GDEFCORE_Result gdefcore_ent_translation_ok(const GDEFCORE_Allocator * alloc,
    const GDEFCORE_Decl * decls, size_t ndecls, const GDEFCORE_Lang * in,
    const GDEFCORE_Value * only, size_t nonly, const GDEFCORE_Lang * s,
    const GDEFCORE_Lang * b, GDEFCORE_Text * path, int * is_new);

/* The subject the entity's current tree, else its draft, records for sealed
 * text @p text of personal field @p field in @p lang; *out_found 0 when
 * neither holds it. */
GDEFCORE_Result gdefcore_ent_value_subject(GDEFCORE_Catalog * cat,
    const char * canon, const char * lang, size_t lang_len, const char * field,
    size_t field_len, const char * text, size_t len,
    char out[GDEFCORE_PUBLIC_ID_LEN + 1], int * out_found);

/* ---- schema.c (AD-15, module.h) ------------------------------------------ */

/* Apply @p changeset's ops in @p write, dated @p when, and move the config
 * epoch there: a migration's step (migrate.c). No confirmation, no hook, no
 * commit. A changeset that touches a module's enablement, or a scheduled
 * publish's, is ::GDEFCORE_ERR_INVALID. */
GDEFCORE_Result gdefcore_ent_apply_in(GDEFCORE_Changeset * changeset,
    GDEFSTOR_Write * write, int64_t when);

/* A positive decimal of at most 32 bits without leading zeros. */
int gdefcore_ent_schema_text(const char * p, size_t n, uint32_t * out);
/* Where the tenant's data of @p comp stands (::GDEFCORE_SCHEMA_TYPE), as of
 * the last commit: *out_found 0 when it holds none. */
GDEFCORE_Result gdefcore_ent_recorded(GDEFCORE_Catalog * cat,
    const char * comp, size_t comp_len, int * out_found,
    uint32_t * out_version);
/* The component whose data entities of @p type are: the module the type's
 * namespace names, when the host has it installed or the tenant holds its
 * data; core otherwise (core.*, site.*, and any other namespace). */
GDEFCORE_Result gdefcore_ent_owner(GDEFCORE_Catalog * cat, const char * type,
    size_t type_len, char out[GDEFSTOR_SCHEMA_COMPONENT_MAX + 1],
    size_t * out_len);
/* The schema stamp a write of @p comp's data takes in @p write, once the
 * tenant's data of it is seen to stand where the component writes it: its
 * first data records it at the installed version, in @p write; data at an
 * older version is ::GDEFCORE_ERR_MAINTENANCE, at a newer one
 * ::GDEFCORE_ERR_UNSUPPORTED. Inside a migration's step, the step's target. */
GDEFCORE_Result gdefcore_ent_stamp(GDEFCORE_Catalog * cat,
    GDEFSTOR_Write * write, const char * comp, size_t comp_len,
    char out[GDEFSTOR_SCHEMA_MAX_BYTES + 1], size_t * out_len);
/* gdefcore_ent_stamp() of the owner of @p type. */
GDEFCORE_Result gdefcore_ent_type_stamp(GDEFCORE_Catalog * cat,
    GDEFSTOR_Write * write, const char * type, size_t type_len,
    char out[GDEFSTOR_SCHEMA_MAX_BYTES + 1], size_t * out_len);
/* gdefcore_ent_stamp() of core: every write of a tenant's data checks it. */
GDEFCORE_Result gdefcore_ent_core_check(GDEFCORE_Catalog * cat,
    GDEFSTOR_Write * write);
/* Forget what earlier writes checked. */
void gdefcore_ent_schema_reset(GDEFCORE_Catalog * cat);
/* Whether a read of @p type has upcasters to run: the module its namespace
 * names is installed and declares any. */
int gdefcore_ent_upcasts(GDEFCORE_Catalog * cat, const char * type,
    size_t type_len);
/* Bring @p tree, written as @p stamp says, to the installed version of the
 * stamp's component through its upcasters, in place. */
GDEFCORE_Result gdefcore_ent_upcast(GDEFCORE_Catalog * cat, const char * type,
    size_t type_len, const GDEFSTOR_Type * decl, const char * stamp,
    size_t stamp_len, GDEFSTOR_Tree * tree);
/* The stamp of a tree as of @p revision (0: now): that of the newest
 * revision up to it. */
GDEFCORE_Result gdefcore_ent_tree_stamp(const GDEFSTOR_History * h,
    uint64_t revision, char out[GDEFSTOR_SCHEMA_MAX_BYTES + 1],
    size_t * out_len);

/* ---- schedule.c ---------------------------------------------------------- */

/* The record namespaces of scheduled publishes (story S6c): the queue, keyed
 * `<20-digit time>.<public id>` and holding the scheduling actor, and each
 * entity's one schedule, keyed by public id, holding `<state> <time>`. */
#define GDEFCORE_ENT_SCHED_NS "core.sched"
#define GDEFCORE_ENT_SCHED_ID_NS "core.sched.id"

/* Inside a scheduled publish's write: whether its job row is still there and
 * due. *out_claimed 0 leaves the outcome in the changeset. */
GDEFCORE_Result gdefcore_ent_job_claim(GDEFCORE_Changeset * cs,
    int * out_claimed);
/* In the same write as the publish: the job row goes and the entity's
 * schedule says it was applied. */
GDEFCORE_Result gdefcore_ent_job_done(GDEFCORE_Changeset * cs,
    GDEFSTOR_Write * write);
/* In the write of a clear: the entity's pending schedule goes with it. */
GDEFCORE_Result gdefcore_ent_job_drop(GDEFCORE_Catalog * cat,
    GDEFSTOR_Write * write, const char * canon);

/* Revision @p index (oldest first) and its author, or the count. */
GDEFCORE_Result gdefcore_ent_history(GDEFCORE_Catalog * cat,
    const char * canon, size_t * out_count, size_t index, uint64_t * out_seq,
    char ** out_who, size_t * out_who_len);

/* The entity's version: the counter every write that touches it bumps. */
GDEFCORE_Result gdefcore_ent_version(GDEFCORE_Catalog * cat,
    const char * canon, uint64_t * out);
/* The versions of @p count entities in one read of the counters: 0 for an id
 * no write has touched, or that is no id. */
GDEFCORE_Result gdefcore_ent_versions(GDEFCORE_Catalog * cat,
    const char * const * ids, size_t count, uint64_t * out);
/* A number that changes whenever a write of this process moves a version, so
 * that versions held onto are read again. gdefcore_ent_versions_moved() says
 * that one has: after the commit, when the new version can be read. */
size_t gdefcore_ent_versions_stamp(void);
void gdefcore_ent_versions_moved(void);
GDEFCORE_Result gdefcore_ent_bump(GDEFSTOR_Write * write, const char * canon,
    uint64_t * out);

/* ---- writes counted by type --------------------------------------------- */

/* The id a request records a dependency on the type @p type under, and that
 * names its write counter: made from a hash of the name, which may be longer
 * than the port's counter names allow. */
GDEFCORE_Result gdefcore_ent_type_mark(const char * type, size_t len,
    char out[GDEFCORE_PUBLIC_ID_LEN + 1]);
/* Count a write of an entity of @p type, in the write that makes it. */
GDEFCORE_Result gdefcore_ent_type_written(GDEFSTOR_Write * write,
    const char * type, size_t len);
/* How many writes each of the types with the marks @p marks has had. */
GDEFCORE_Result gdefcore_ent_type_writes(GDEFCORE_Catalog * cat,
    const char (*marks)[GDEFCORE_PUBLIC_ID_LEN + 1], size_t count,
    uint64_t * out);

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

/* The ids of a type's port entities, in creation order. */
GDEFCORE_Result gdefcore_ent_ids(GDEFCORE_Catalog * cat, const char * type,
    size_t type_len, char *** out_ids, size_t * out_count);

#endif /* GHOTI_IO_GDEFCORE_SRC_ENTITY_ENTITY_INTERNAL_H */
