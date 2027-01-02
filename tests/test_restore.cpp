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
 * Story S8: the restore of a backup pair through core, end to end, as AD-23
 * and AD-37 say. A tenant is taken on the memory backend and restored through
 * gdefcore_subject_restore() into an empty tenant of another backend: memory
 * and SQLite here, and Postgres alone when GDEFCORE_TEST_RESTORE=postgres
 * (make test-restore-postgres, through defiant-storage-postgres's
 * tools/pg-test.sh). One test per row of the story's matrix:
 *
 *  - cross-backend: entities, revisions, records, drafts, subjects, lists and
 *    blind lookups agree with the source;
 *  - order: every step has run when the restore returns (keys merged, data
 *    imported, modules migrated, ledger replayed, blind index rebuilt), and an
 *    erased subject stays erased;
 *  - modules: a data set whose data for a module is newer than the module
 *    installed is refused, naming the module and both versions;
 *  - grants: a restored grant to anonymous (or authenticated) is reported for
 *    its typed confirmation and not applied, and applies with it.
 *
 * Each refusal is asserted beside the control that passes. tools/check-restore.sh
 * plants each defect the story names in the real source and requires these
 * tests to fail by name.
 */

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/defiant-core.h>
#include <ghoti.io/defiant-storage-memory/memory.h>
#include <ghoti.io/defiant-storage-sqlite/model.h>
#include <ghoti.io/defiant-storage/model.h>
#include <ghoti.io/defiant-storage/snapshot.h>
#ifdef GDEFCORE_TEST_HAVE_PG
#include <ghoti.io/defiant-storage-postgres/model.h>
#endif

#include <gtest/gtest.h>

#include "keystore_rig.h"
#include "size_structs.h"
#include "view_templates.h"
extern "C" {
#include "../src/entity/entity_internal.h"
}

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#define RESTORE_STR2(x) #x
#define RESTORE_STR(x) RESTORE_STR2(x)

namespace {

/* When a restore's forward migrations are dated (core story S11). */
constexpr int64_t kRestoreMs = 1700000000000;

const char kTenant[] = "t";
const char kPerson[] = "site.person";
const char kPost[] = "site.post";
const char kEdition[] = "defiant-edition/1";
const char kCoreToken[] = RESTORE_STR(GHOTIIO_DEFCORE_NAME);

/* ---- the module `blog`, at the stored-data schema version a test asks ---- */

/* A step with nothing to bring forward: blog's data here has no shape that
 * changes between versions. */
GDEFCORE_Result NoStep(GDEFCORE_Migration *, void *) { return GDEFCORE_OK; }

/* Blog at version V, with a step from every version below it. */
template <uint32_t V>
const GDEFCORE_Module_Manifest * Blog() {
  static GDEFCORE_Module_Manifest m;
  static GDEFCORE_Module_Step steps[8];
  uint32_t i;
  memset(&m, 0, sizeof m);
  memset(steps, 0, sizeof steps);
  for (i = 1; i < V && i <= 8; i++) {
    steps[i - 1].size = sizeof steps[i - 1];
    steps[i - 1].from = i;
    steps[i - 1].fn = NoStep;
  }
  m.steps = steps;
  m.nsteps = V > 1 ? V - 1 : 0;
  m.size = sizeof m;
  m.core_token = kCoreToken;
  m.core_token_len = strlen(kCoreToken);
  m.name = "blog";
  m.name_len = 4;
  m.label = "Blog";
  m.label_len = 4;
  m.schema_version = V;
  return &m;
}

/* ---- the module `paywall`: a callback that decides a post's group -------- */

extern "C" GDEFCORE_Result PaywallAnswer(GDEFCORE_Callback_Call *,
    GDEFCORE_Request *, const GDEFCORE_Callback_Question * q,
    GDEFCORE_Callback_Answer * a, void *) {
  for (size_t i = 0; i < q->count; i++) {
    a->granted[i] = 0;
  }
  snprintf(a->token, sizeof a->token, "v1");
  a->token_len = 2;
  return GDEFCORE_OK;
}

const GDEFCORE_Module_Manifest * Paywall() {
  static GDEFCORE_Module_Manifest m;
  static GDEFCORE_Module_Perm perm;
  static GDEFCORE_Module_Access_Callback table;
  static GDEFCORE_Module_Service svc;
  static GDEFCORE_Module_Callback cb;
  memset(&perm, 0, sizeof perm);
  perm.size = sizeof perm;
  perm.label = "Read group";
  perm.label_len = 10;
  perm.action = "read";
  perm.action_len = 4;
  perm.condition = GDEFCORE_ACCESS_ANY;
  perm.type_name = kPost;
  perm.type_name_len = strlen(kPost);
  perm.field = "group";
  perm.field_len = 5;
  memset(&table, 0, sizeof table);
  table.size = sizeof table;
  table.fn = PaywallAnswer;
  memset(&svc, 0, sizeof svc);
  svc.size = sizeof svc;
  svc.name = "paywall.paid";
  svc.name_len = 12;
  svc.version = GDEFCORE_MODULE_ACCESS_CALLBACK_VERSION;
  svc.table = &table;
  memset(&cb, 0, sizeof cb);
  cb.size = sizeof cb;
  cb.name = "paid";
  cb.name_len = 4;
  cb.scope = GDEFCORE_CALLBACK_FIELD;
  cb.permission = "Read group";
  cb.permission_len = 10;
  cb.type_name = kPost;
  cb.type_name_len = strlen(kPost);
  cb.field = "group";
  cb.field_len = 5;
  cb.service = "paywall.paid";
  cb.service_len = 12;
  cb.fuel = 10;
  cb.timeout_ms = 50;
  cb.cache = GDEFCORE_CALLBACK_CACHE_TOKEN;
  memset(&m, 0, sizeof m);
  m.size = sizeof m;
  m.core_token = kCoreToken;
  m.core_token_len = strlen(kCoreToken);
  m.schema_version = 1;
  m.name = "paywall";
  m.name_len = 7;
  m.label = "Paywall";
  m.label_len = 7;
  m.perms = &perm;
  m.nperms = 1;
  m.services = &svc;
  m.nservices = 1;
  m.callbacks = &cb;
  m.ncallbacks = 1;
  return &m;
}

enum { kMemory = 0, kSqlite = 1, kPostgres = 2 };

const char * BackendName(int b) {
  return b == kPostgres ? "postgres" : b == kSqlite ? "sqlite" : "memory";
}

/* The backends a restore goes into: memory and SQLite, or Postgres alone
 * when GDEFCORE_TEST_RESTORE=postgres (it needs a server, so it is a target
 * of its own). */
std::vector<int> Backends() {
  const char * v = getenv("GDEFCORE_TEST_RESTORE");
  if (v != NULL && strcmp(v, "postgres") == 0) {
    return {kPostgres};
  }
  return {kMemory, kSqlite};
}

/* An empty store of one backend, removed with it. */
struct Dest {
  int backend;
  GDEFSTOR_Store * store = NULL;
  GDEFCORE_Host * host = NULL;
  std::string dir;
  std::string prefix;

  explicit Dest(int which) : backend(which) {
    if (backend == kPostgres) {
#ifdef GDEFCORE_TEST_HAVE_PG
      static unsigned n = 0;
      char buf[32];
      const char * ci = getenv("GDEFSPG_TEST_CONNINFO");
      EXPECT_TRUE(ci != NULL && ci[0] != '\0');
      snprintf(buf, sizeof buf, "rs%x_%u_", (unsigned)getpid() & 0xfffffu, ++n);
      prefix = buf;
      GDEFSPG_Options o;
      gdefspg_options_default(&o);
      o.conninfo = ci;
      o.schema_prefix = prefix.c_str();
      EXPECT_EQ(GDEFSPG_OK, gdefspg_model_store_create(&o, NULL, NULL, &store));
#else
      ADD_FAILURE() << "the Postgres arm needs defiant-storage-postgres";
#endif
    } else if (backend == kSqlite) {
      std::error_code ec;
      std::filesystem::path base = std::filesystem::temp_directory_path(ec);
      std::random_device entropy;
      for (int i = 0; i < 100 && dir.empty(); i++) {
        std::filesystem::path p =
            base / ("gdefcore-restore-" + std::to_string(entropy()));
        if (std::filesystem::create_directory(p, ec) && !ec) {
          dir = p.string();
        }
      }
      EXPECT_FALSE(dir.empty());
      GDEFSSQLITE_ModelOptions o;
      gdefssqlite_model_options_default(&o);
      o.synchronous = GDEFSSQLITE_SYNC_OFF; /* many stores; not about the disk */
      EXPECT_EQ(GDEFSSQLITE_OK,
          gdefssqlite_model_store_create(dir.c_str(), &o, NULL, NULL, &store));
    } else {
      EXPECT_EQ(GDEFSMEMORY_OK, gdefsmemory_store_create(NULL, NULL, &store));
    }
    if (store != NULL) {
      EXPECT_EQ(GDEFCORE_OK, gdefcore_host_open(store, NULL, &host));
    }
  }

  ~Dest() {
    gdefcore_host_destroy(host);
    gdefstor_store_destroy(store);
    if (!dir.empty()) {
      std::error_code ec;
      std::filesystem::remove_all(dir, ec);
    }
  }

  void Install(GDEFCORE_Module_Entry entry) {
    ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host, entry));
  }
};

GDEFCORE_Field Plain(const char * name) {
  GDEFCORE_Field f;
  memset(&f, 0, sizeof f);
  f.size = sizeof f;
  f.name = name;
  f.name_len = strlen(name);
  return f;
}

GDEFCORE_Permission Perm(const char * label, const char * action) {
  GDEFCORE_Permission p;
  memset(&p, 0, sizeof p);
  p.size = sizeof p;
  p.label = label;
  p.label_len = strlen(label);
  p.module_name = "site";
  p.module_name_len = 4;
  p.action = action;
  p.action_len = strlen(action);
  p.condition = GDEFCORE_ACCESS_ANY;
  p.type_name = kPost;
  p.type_name_len = strlen(kPost);
  return p;
}

typedef std::string Bytes;

const uint8_t * U(const Bytes & b) {
  return reinterpret_cast<const uint8_t *>(b.data());
}

std::string HexOf(const std::string & s) {
  static const char kHex[] = "0123456789abcdef";
  std::string out;
  for (unsigned char c : s) {
    out += kHex[c >> 4];
    out += kHex[c & 0x0f];
  }
  return out;
}

class Restore : public ::testing::Test {
 protected:
  GDEFSTOR_Store * site_ = NULL;
  GDEFSTOR_KeyStore * keys_ = NULL;
  ksrig::Counts counts_;
  GDEFCORE_Keyring * ring_ = NULL;
  GDEFCORE_Host * host_ = NULL;
  GDEFCORE_Catalog * catalog_ = NULL;
  GDEFCORE_Subjects * subjects_ = NULL;
  GDEFCORE_FragmentCache * cache_ = NULL;
  uint8_t root_[GDEFCORE_ACCOUNT_ROOT_LEN];
  std::vector<GDEFCORE_Request *> reqs_;
  std::string editor_;
  std::string ann_, sann_, bob_, sbob_;
  std::vector<std::string> posts_;

  void SetUp() override {
    memset(root_, 0x42, sizeof root_);
    ASSERT_EQ(GDEFSMEMORY_OK, gdefsmemory_store_create(NULL, NULL, &site_));
    ASSERT_EQ(GDEFSTOR_OK, ksrig::Open(ksrig::Chosen(), &counts_, &keys_));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_keyring_create(root_, sizeof root_, NULL, &ring_));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_host_open(site_, NULL, &host_));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_catalog_open(site_,
        (const uint8_t *)kTenant, 1, NULL, NULL, &catalog_));
    gdefcore_catalog_bind_host(catalog_, host_);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_subject_open(keys_, site_,
        (const uint8_t *)kTenant, 1, root_, sizeof root_, ring_, NULL,
        &subjects_));
    gdefcore_catalog_bind_subjects(catalog_, subjects_);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache_));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_subject_bind_cache(subjects_, cache_));
  }

  void TearDown() override {
    for (GDEFCORE_Request * r : reqs_) {
      gdefcore_request_destroy(r);
    }
    gdefcore_subject_bind_cache(subjects_, NULL);
    gdefcore_fragment_cache_destroy(cache_);
    gdefcore_catalog_bind_subjects(catalog_, NULL);
    gdefcore_catalog_bind_host(catalog_, NULL);
    gdefcore_subject_destroy(subjects_);
    gdefcore_catalog_destroy(catalog_);
    gdefcore_host_destroy(host_);
    gdefstor_keystore_destroy(keys_);
    gdefcore_keyring_destroy(ring_);
    gdefstor_store_destroy(site_);
  }

  GDEFCORE_Request * Req(const std::string & who = std::string()) {
    GDEFCORE_Request * r = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_request_create((const uint8_t *)kTenant, 1, 0, 0, NULL, &r));
    if (!who.empty()) {
      EXPECT_EQ(GDEFCORE_OK,
          gdefcore_request_set_principal(r, who.data(), who.size()));
    }
    reqs_.push_back(r);
    return r;
  }

  /* Enable `blog` on the source, at the version @p entry declares. */
  void EnableBlog(GDEFCORE_Module_Entry entry) {
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, entry));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_module_enable(host_, cs, "blog", 4));
    GDEFCORE_Result rc = gdefcore_changeset_apply(cs, "blog", 4);
    gdefcore_changeset_destroy(cs);
    ASSERT_EQ(GDEFCORE_OK, rc);
  }

  GDEFCORE_Result SaveValues(const std::string & id,
      const std::vector<std::pair<const char *, std::string>> & values) {
    GDEFCORE_Changeset * cs = NULL;
    std::vector<GDEFCORE_Value> vs(values.size());
    std::vector<const char *> texts(values.size());
    std::vector<size_t> lens(values.size());
    for (size_t i = 0; i < values.size(); i++) {
      texts[i] = values[i].second.c_str();
      lens[i] = values[i].second.size();
      memset(&vs[i], 0, sizeof vs[i]);
      vs[i].size = sizeof vs[i];
      vs[i].field = values[i].first;
      vs[i].field_len = strlen(values[i].first);
      vs[i].texts = &texts[i];
      vs[i].text_lens = &lens[i];
      vs[i].count = 1;
    }
    GDEFCORE_Result rc = gdefcore_changeset_prepare(catalog_, NULL, 0, &cs);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_entity_save(cs, id.data(), id.size(), "en", 2, vs.data(),
          vs.size());
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, NULL, 0);
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  std::string NewPost(const std::string & title, const std::string & group) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, kPost, strlen(kPost), id, NULL));
    EXPECT_EQ(GDEFCORE_OK, SaveValues(id, {{"title", title}, {"group", group}}));
    return id;
  }

  std::string NewPerson(const std::string & name, std::string * out_subject) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    char sid[GDEFCORE_PUBLIC_ID_LEN + 1];
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, kPerson, strlen(kPerson), id, NULL));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_subject(catalog_, id, strlen(id), sid));
    *out_subject = sid;
    EXPECT_EQ(GDEFCORE_OK, Say(id, name));
    return id;
  }

  GDEFCORE_Result Say(const std::string & id, const std::string & plain) {
    return gdefcore_subject_save(subjects_, catalog_, NULL, 0, id.data(),
        id.size(), "name", 4, "en", 2, plain.data(), plain.size());
  }

  /* A draft of @p id whose name is @p plain, sealed for @p subject. */
  void DraftName(const std::string & id, const std::string & subject,
      const std::string & title, const std::string & plain) {
    char * sealed = NULL;
    size_t sealed_len = 0;
    uint8_t mac[GDEFCORE_SUBJECT_MAC_LEN];
    GDEFCORE_Tree * t = NULL;
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_subject_seal(subjects_, subject.data(),
        subject.size(), "name", 4, plain.data(), plain.size(), &sealed,
        &sealed_len, mac));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &t));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_set(t, 0, "title", 5, title.data(),
        title.size()));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_set(t, 0, "name", 4, sealed,
        sealed_len));
    GDEFCORE_Result rc = gdefcore_changeset_prepare(catalog_, NULL, 0, &cs);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_accept_sealed(cs);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_tree_save_draft(cs, id.data(), id.size(), "en", 2, t);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, NULL, 0);
    }
    gdefcore_changeset_destroy(cs);
    gdefcore_tree_free(t);
    gdefcore_subject_free(subjects_, sealed);
    ASSERT_EQ(GDEFCORE_OK, rc);
  }

  /* The source tenant: two types, a role with grants and a principal in it,
   * posts, two people (one with a name changed, so with history), a draft of
   * a personal value, and the module `blog` enabled at @p blog's version. */
  void Populate(GDEFCORE_Module_Entry blog = Blog<1>) {
    GDEFCORE_Field person[2] = {Plain("title"), Plain("name")};
    person[1].personal = 1;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog_, kPerson,
        strlen(kPerson), GDEFCORE_TYPE_CONTENT | GDEFCORE_TYPE_SUBJECTS, person,
        2));
    GDEFCORE_Field post[2] = {Plain("title"), Plain("group")};
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog_, kPost, strlen(kPost),
        GDEFCORE_TYPE_CONTENT, post, 2));
    for (const GDEFCORE_Permission & p :
        {Perm("Read posts", "read"), Perm("Edit posts", "update")}) {
      ASSERT_EQ(GDEFCORE_OK, gdefcore_access_declare(catalog_, &p));
    }
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_role_create(catalog_, "editors", 7, NULL));
    for (const char * label : {"Read posts", "Edit posts"}) {
      ASSERT_EQ(GDEFCORE_OK, gdefcore_access_grant(catalog_, "editors", 7,
          label, strlen(label), "core.role", 9));
    }
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_principal_create(catalog_, id));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_principal_add_role(catalog_, id,
        strlen(id), "editors", 7));
    editor_ = id;
    posts_.push_back(NewPost("Charlie", "b"));
    posts_.push_back(NewPost("Alpha", "a"));
    posts_.push_back(NewPost("Bravo", "a"));
    ann_ = NewPerson("Ann", &sann_);
    ASSERT_EQ(GDEFCORE_OK, Say(ann_, "Anne"));
    bob_ = NewPerson("Bob", &sbob_);
    DraftName(ann_, sann_, "draft", "Annie");
    ASSERT_FALSE(HasFatalFailure());
    EnableBlog(blog);
  }

  Bytes Snapshot(const char * edition = kEdition) {
    uint8_t * zip = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_subject_snapshot(subjects_, site_, edition,
        edition == NULL ? 0 : strlen(edition), &zip, &n));
    Bytes out(reinterpret_cast<const char *>(zip), zip == NULL ? 0 : n);
    gdefstor_bytes_free(NULL, zip);
    return out;
  }

  /* Until the clock has moved on: a key set taken after this is newer than
   * a data set taken before. */
  static void NextMillisecond() {
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
  }

  Bytes Keyset() {
    uint8_t * set = NULL;
    size_t n = 0;
    NextMillisecond();
    EXPECT_EQ(GDEFCORE_OK, gdefcore_subject_keyset(subjects_, &set, &n));
    Bytes out(reinterpret_cast<const char *>(set), set == NULL ? 0 : n);
    gdefstor_bytes_free(NULL, set);
    return out;
  }

  GDEFCORE_Result RestoreInto(Dest * d, const Bytes & data, const Bytes & keys,
      GDEFCORE_Restore ** report) {
    return gdefcore_subject_restore(subjects_, d->host, d->store, U(data),
        data.size(), U(keys), keys.size(), kRestoreMs, report);
  }

  static std::string Reason(const GDEFCORE_Restore * r) {
    size_t n = 0;
    const char * why = gdefcore_restore_reason(r, &n);
    return why == NULL ? std::string() : std::string(why, n);
  }

  std::string KeyIn(GDEFCORE_Catalog * catalog) {
    char * key = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_access_render_key(catalog, Req(), NULL, 0,
                               NULL, 0, &key, &n));
    std::string out(key == NULL ? "" : std::string(key, n));
    gdefcore_text_free(catalog, key);
    return out;
  }

  /* Take the rewrite mark out of a restored tenant, which is the one record it
   * has that the data set did not; returns it. */
  static std::string Unmark(GDEFSTOR_Store * store) {
    const std::string mark = Record(store, "core.rewrite-mark", "mark");
    EXPECT_EQ(32u, mark.size());
    GDEFSTOR_Write * write = NULL;
    EXPECT_EQ(GDEFSTOR_OK,
        gdefstor_write_begin(store, kTenant, 1, NULL, &write));
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_record_delete(write, "core.rewrite-mark",
                               17, "mark", 4, NULL));
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_write_commit(write));
    return mark;
  }

  /* The tenant's truth, as its snapshot holds it: the same truth gives the
   * same bytes, whichever backend holds it. */
  static Bytes Truth(GDEFSTOR_Store * store) {
    uint8_t * zip = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFSTOR_OK,
        gdefstor_snapshot_export(store, kTenant, 1, NULL, &zip, &n));
    Bytes out(reinterpret_cast<const char *>(zip), zip == NULL ? 0 : n);
    gdefstor_bytes_free(NULL, zip);
    return out;
  }

  static std::string Dump(GDEFSTOR_Store * store) {
    uint8_t * text = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_model_dump(store, kTenant, 1,
        GDEFSTOR_MODEL_TRUTH, &text, &n));
    std::string out(reinterpret_cast<const char *>(text), text == NULL ? 0 : n);
    gdefstor_bytes_free(NULL, text);
    return out;
  }

  /* The blind rows of a store that name @p subject, read from the store. */
  static size_t BlindLines(GDEFSTOR_Store * store, const std::string & subject) {
    std::istringstream in(Dump(store));
    std::string line;
    size_t n = 0;
    while (std::getline(in, line)) {
      if (line.compare(0, 2, "B ") != 0) {
        continue;
      }
      std::istringstream words(line);
      std::vector<std::string> w;
      std::string word;
      while (words >> word) {
        w.push_back(word);
      }
      n += w.size() > 5 && w[5] == HexOf(subject);
    }
    return n;
  }

  std::vector<std::string> Find(GDEFCORE_Catalog * catalog,
      const std::string & plain) {
    char ** ids = NULL;
    size_t n = 0;
    std::vector<std::string> out;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_subject_find(subjects_, catalog, kPerson,
        strlen(kPerson), "name", 4, "en", 2, plain.data(), plain.size(), &ids,
        &n));
    for (size_t i = 0; i < n; i++) {
      out.push_back(ids[i]);
    }
    gdefcore_ids_free(catalog, ids, n);
    return out;
  }

  std::string NameOf(GDEFCORE_Catalog * catalog, const std::string & subject,
      const std::string & id) {
    char * text = NULL;
    size_t n = 0;
    GDEFCORE_Result rc = gdefcore_subject_read(subjects_, catalog,
        subject.data(), subject.size(), id.data(), id.size(), "name", 4, "en",
        2, &text, &n);
    if (rc != GDEFCORE_OK) {
      return "<" + std::string(gdefcore_result_string(rc)) + ">";
    }
    std::string out(text, n);
    gdefcore_subject_free(subjects_, text);
    return out;
  }

  static std::string ExportOf(GDEFCORE_Subjects * subjects,
      GDEFCORE_Catalog * catalog, const std::string & subject) {
    char * json = NULL;
    size_t n = 0;
    GDEFCORE_Result rc = gdefcore_subject_export(subjects, catalog,
        subject.data(), subject.size(), &json, &n);
    if (rc != GDEFCORE_OK) {
      return "<" + std::string(gdefcore_result_string(rc)) + ">";
    }
    std::string out(json, n);
    gdefcore_subject_free(subjects, json);
    return out;
  }

  /* The posts @p who may list, sorted by title, as ids. */
  std::vector<std::string> List(GDEFCORE_Catalog * catalog,
      const std::string & who) {
    GDEFCORE_Access_List q;
    char ** ids = NULL;
    size_t count = 0;
    std::vector<std::string> out;
    memset(&q, 0, sizeof q);
    q.size = sizeof q;
    q.type_name = kPost;
    q.type_name_len = strlen(kPost);
    q.lang = "en";
    q.lang_len = 2;
    q.sort_field = "title";
    q.sort_field_len = 5;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_access_list(catalog, Req(who), &q, &ids, &count));
    for (size_t i = 0; i < count; i++) {
      out.push_back(ids[i]);
    }
    gdefcore_access_free(catalog, ids, count);
    return out;
  }

  /* The title @p who reads, or "<denied>". */
  std::string ReadTitle(GDEFCORE_Catalog * catalog, const std::string & who,
      const std::string & id) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t n = 0;
    GDEFCORE_Result rc = gdefcore_access_read(catalog, Req(who), id.data(),
        id.size(), "en", 2, "title", 5, &texts, &lens, &n, NULL, NULL);
    if (rc != GDEFCORE_OK) {
      return "<denied>";
    }
    std::string out = n == 0 ? "<absent>" : std::string(texts[0], lens[0]);
    gdefcore_values_free(catalog, texts, lens, n);
    return out;
  }

  static std::string Record(GDEFSTOR_Store * store, const char * ns,
      const char * key) {
    int found = 0;
    uint8_t * bytes = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_record_get(store, kTenant, 1, ns,
        strlen(ns), key, strlen(key), &found, &bytes, &n, NULL, NULL));
    std::string out = found ? std::string(reinterpret_cast<const char *>(bytes),
                                  n)
                            : std::string("<none>");
    gdefstor_bytes_free(NULL, bytes);
    return out;
  }

  static std::vector<std::string> RoleGrants(GDEFCORE_Catalog * catalog,
      const char * role) {
    char ** labels = NULL;
    size_t n = 0;
    std::vector<std::string> out;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_access_role_grants(catalog, role,
        strlen(role), &labels, &n));
    for (size_t i = 0; i < n; i++) {
      out.push_back(labels[i]);
    }
    gdefcore_access_free(catalog, labels, n);
    return out;
  }

  GDEFCORE_Catalog * OpenCatalog(GDEFSTOR_Store * store) {
    GDEFCORE_Catalog * c = NULL;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_catalog_open(store,
        (const uint8_t *)kTenant, 1, NULL, NULL, &c));
    if (c != NULL) {
      gdefcore_catalog_bind_subjects(c, subjects_);
    }
    return c;
  }
};

}  // namespace

/* ---- cross-backend ------------------------------------------------------- */

/* A tenant taken on memory comes back through core on every backend: the
 * truth (entities, their states, revisions and item versions, the draft, the
 * records, counters) exports to the same bytes; each person reads as they did
 * and "everything about this person" is the same document, history and draft
 * included; a list is the same list in the same order; blind lookups find the
 * same entities, the blind index having been rebuilt from what can be
 * decrypted; and the report says the edition and that nothing was held. */
TEST_F(Restore, ATenantTakenOnMemoryComesBackThroughCoreOnEveryBackend) {
  Populate();
  ASSERT_FALSE(HasFatalFailure());
  Bytes data = Snapshot();
  Bytes keys = Keyset();
  Bytes truth = Truth(site_);
  std::string ann_doc = ExportOf(subjects_, catalog_, sann_);
  std::vector<std::string> listed = List(catalog_, editor_);
  ASSERT_EQ(3u, listed.size());
  ASSERT_EQ(std::vector<std::string>({ann_}), Find(catalog_, "Anne"));
  ASSERT_EQ(std::vector<std::string>({bob_}), Find(catalog_, "Bob"));
  ASSERT_NE(std::string::npos, ann_doc.find("\"text\":\"Annie\""));
  std::set<std::string> marks;
  for (int backend : Backends()) {
    SCOPED_TRACE(BackendName(backend));
    Dest d(backend);
    ASSERT_NE(nullptr, d.store);
    d.Install(Blog<1>);
    GDEFCORE_Restore * report = NULL;
    ASSERT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, &report))
        << Reason(report);
    EXPECT_EQ("", Reason(report));
    EXPECT_EQ(0u, gdefcore_restore_held_count(report));
    EXPECT_EQ(0u, gdefcore_restore_migrated_count(report));
    size_t en = 0;
    const char * ed = gdefcore_restore_edition(report, &en);
    EXPECT_EQ(std::string(kEdition), std::string(ed, en));
    gdefcore_restore_free(report);
    /* What the counters repeat, the rewrite mark tells apart in a render
     * key; the store it was taken from has none. */
    {
      GDEFCORE_Catalog * dc = OpenCatalog(d.store);
      ASSERT_NE(nullptr, dc);
      EXPECT_EQ(std::string::npos, KeyIn(catalog_).find("\nrewrite:"));
      const std::string restored = KeyIn(dc);
      EXPECT_NE(std::string::npos, restored.find("\nrewrite:")) << restored;
      EXPECT_EQ(restored, KeyIn(dc));
      const std::string mark = Unmark(d.store);
      EXPECT_EQ(0u, marks.count(mark)) << "each restore has its own";
      marks.insert(mark);
      gdefcore_catalog_bind_subjects(dc, NULL);
      gdefcore_catalog_destroy(dc);
    }
    /* Entities, revisions, records, drafts: the same truth. */
    EXPECT_EQ(truth, Truth(d.store));
    EXPECT_EQ("1", Record(d.store, GDEFCORE_SCHEMA_TYPE, "blog"));
    EXPECT_EQ("", Record(d.store, GDEFCORE_MODULE_ENABLED_TYPE, "blog"));
    GDEFCORE_Catalog * dc = OpenCatalog(d.store);
    ASSERT_NE(nullptr, dc);
    /* Subjects. */
    EXPECT_EQ("Anne", NameOf(dc, sann_, ann_));
    EXPECT_EQ("Bob", NameOf(dc, sbob_, bob_));
    {
      GDEFCORE_Subjects * ds = NULL;
      ASSERT_EQ(GDEFCORE_OK, gdefcore_subject_open(keys_, d.store,
          (const uint8_t *)kTenant, 1, root_, sizeof root_, ring_, NULL, &ds));
      EXPECT_EQ(ann_doc, ExportOf(ds, dc, sann_));
      EXPECT_EQ(ExportOf(subjects_, catalog_, sbob_), ExportOf(ds, dc, sbob_));
      gdefcore_subject_destroy(ds);
    }
    /* Lists, compiled into the backend's query over its current tables. */
    EXPECT_EQ(listed, List(dc, editor_));
    /* Blind lookups: the index a data set does not carry, rebuilt. */
    EXPECT_EQ(std::vector<std::string>({ann_}), Find(dc, "Anne"));
    EXPECT_EQ(std::vector<std::string>({bob_}), Find(dc, "Bob"));
    EXPECT_TRUE(Find(dc, "Ann").empty()) << "an older value is not current";
    EXPECT_TRUE(Find(dc, "Annie").empty()) << "a draft has no blind row";
    EXPECT_EQ(BlindLines(site_, sann_), BlindLines(d.store, sann_));
    EXPECT_EQ(BlindLines(site_, sbob_), BlindLines(d.store, sbob_));
    gdefcore_catalog_bind_subjects(dc, NULL);
    gdefcore_catalog_destroy(dc);
  }
}

/* ---- order --------------------------------------------------------------- */

/* Every step has run when the restore returns, and the tenant may then be
 * served: the key set merged (a person reads), the data imported, the module
 * whose data is older than the one installed recorded at the installed
 * version, the merged ledger replayed (an erasure cut short after its key
 * step, newer than the data set, is finished: the live store's blind rows of
 * the person go and the fragment cache is purged of them), and the blind index
 * rebuilt from what can be decrypted, the erased person staying erased. */
TEST_F(Restore, EveryStepRunsInOrderBeforeTheRestoreReturns) {
  Populate();
  ASSERT_FALSE(HasFatalFailure());
  GDEFCORE_Request * seen = Req(editor_);
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_request_record_subject(seen, sbob_.data(), sbob_.size()));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_put(cache_, seen, "bob", 3, "Bob",
      3));
  Bytes data = Snapshot();
  /* Erased after the data set, and cut short after the key step, as a crash
   * would leave it: the key and the ledger row are gone and written, the
   * blind rows and the fragment are still there. */
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_keystore_erase(keys_, kTenant, 1,
      sbob_.data(), sbob_.size(), 1));
  ASSERT_GT(BlindLines(site_, sbob_), 0u);
  ASSERT_EQ(1u, gdefcore_fragment_count(cache_));
  Bytes keys = Keyset();
  for (int backend : Backends()) {
    SCOPED_TRACE(BackendName(backend));
    Dest d(backend);
    ASSERT_NE(nullptr, d.store);
    d.Install(Blog<2>);
    GDEFCORE_Restore * report = NULL;
    ASSERT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, &report))
        << Reason(report);
    /* Migrated: the data was at 1, the module here is at 2. */
    EXPECT_EQ(1u, gdefcore_restore_migrated_count(report));
    gdefcore_restore_free(report);
    EXPECT_EQ("2", Record(d.store, GDEFCORE_SCHEMA_TYPE, "blog"));
    /* Replayed: the erasure is finished in the live store and the cache. */
    EXPECT_EQ(0u, BlindLines(site_, sbob_));
    EXPECT_EQ(0u, gdefcore_fragment_count(cache_));
    /* Merged and imported: a person with a key reads; rebuilt: their blind
     * rows are back, and the erased person has none and reads erased. */
    GDEFCORE_Catalog * dc = OpenCatalog(d.store);
    ASSERT_NE(nullptr, dc);
    EXPECT_EQ("Anne", NameOf(dc, sann_, ann_));
    EXPECT_EQ(GDEFCORE_SUBJECT_ERASED, NameOf(dc, sbob_, bob_));
    EXPECT_EQ(std::vector<std::string>({ann_}), Find(dc, "Anne"));
    EXPECT_TRUE(Find(dc, "Bob").empty());
    EXPECT_GT(BlindLines(d.store, sann_), 0u);
    EXPECT_EQ(0u, BlindLines(d.store, sbob_));
    gdefcore_catalog_bind_subjects(dc, NULL);
    gdefcore_catalog_destroy(dc);
    /* The next restore finds the cache empty and the live store clean
     * again: put the fragment back for it. */
    ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_put(cache_, seen, "bob", 3,
        "Bob", 3));
  }
}

/* A restore goes only into a tenant that holds no data (documentation/
 * accounts.md): a tenant that has been seeded, as the program's first start
 * does with gdefcore_admin_seed(), is refused, in words, and nothing is
 * written. The control is the same backup pair into an empty tenant of the
 * same backend, which restores. */
TEST_F(Restore, ARestoreIntoATenantThatHasBeenSeededIsRefusedAndWritesNothing) {
  Populate();
  ASSERT_FALSE(HasFatalFailure());
  Bytes data = Snapshot();
  Bytes keys = Keyset();
  for (int backend : Backends()) {
    SCOPED_TRACE(BackendName(backend));
    {
      /* The control: an empty tenant takes the pair. */
      Dest empty(backend);
      ASSERT_NE(nullptr, empty.store);
      empty.Install(Blog<1>);
      GDEFCORE_Restore * report = NULL;
      ASSERT_EQ(GDEFCORE_OK, RestoreInto(&empty, data, keys, &report))
          << Reason(report);
      gdefcore_restore_free(report);
    }
    Dest d(backend);
    ASSERT_NE(nullptr, d.store);
    d.Install(Blog<1>);
    GDEFCORE_Catalog * dc = OpenCatalog(d.store);
    ASSERT_NE(nullptr, dc);
    char admin[GDEFCORE_PUBLIC_ID_LEN + 1];
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_admin_principal(dc, admin));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_admin_seed(dc));
    gdefcore_catalog_bind_subjects(dc, NULL);
    gdefcore_catalog_destroy(dc);
    const Bytes seeded = Truth(d.store);
    ASSERT_FALSE(seeded.empty());
    GDEFCORE_Restore * report = NULL;
    const GDEFCORE_Result rc = RestoreInto(&d, data, keys, &report);
    EXPECT_NE(GDEFCORE_OK, rc) << "a restore went into a seeded tenant";
    const std::string why = Reason(report);
    gdefcore_restore_free(report);
    EXPECT_NE(std::string::npos,
        why.find("the tenant already holds data, and a snapshot is imported "
                 "only into an empty tenant, so nothing was written"))
        << "the refusal is not in words: " << why;
    /* Nothing written: the tenant is byte for byte what the seed left. */
    EXPECT_EQ(seeded, Truth(d.store));
    dc = OpenCatalog(d.store);
    ASSERT_NE(nullptr, dc);
    char ** posts = NULL;
    size_t n = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_ids(dc, kPost, strlen(kPost), &posts, &n));
    EXPECT_EQ(0u, n) << "the backup's posts were merged into a seeded tenant";
    gdefcore_ids_free(dc, posts, n);
    gdefcore_catalog_bind_subjects(dc, NULL);
    gdefcore_catalog_destroy(dc);
  }
}

/* ---- modules ------------------------------------------------------------- */

/* A data set whose data for a module is at a stored-data schema version newer
 * than the module installed here is refused, in words naming the module and
 * both versions, and nothing is written; so is one needing a module that is
 * not installed here. The controls: the same version here restores, and a
 * newer one here restores and records the module at it. */
TEST_F(Restore, ADataSetNewerThanAModuleHereIsRefusedNamingItsVersions) {
  Populate(Blog<3>);
  ASSERT_FALSE(HasFatalFailure());
  Bytes data = Snapshot();
  Bytes keys = Keyset();
  int backend = Backends()[0];
  {
    Dest d(backend);
    d.Install(Blog<2>);
    GDEFCORE_Restore * report = NULL;
    EXPECT_EQ(GDEFCORE_ERR_UNSUPPORTED, RestoreInto(&d, data, keys, &report));
    std::string why = Reason(report);
    gdefcore_restore_free(report);
    EXPECT_NE(std::string::npos, why.find("module blog")) << why;
    EXPECT_NE(std::string::npos, why.find("version 3")) << why;
    EXPECT_NE(std::string::npos, why.find("version 2")) << why;
    EXPECT_NE(std::string::npos, why.find("nothing was restored")) << why;
    EXPECT_EQ("", Dump(d.store)) << "a refused restore wrote to the tenant";
  }
  {
    Dest d(backend);
    GDEFCORE_Restore * report = NULL;
    EXPECT_EQ(GDEFCORE_ERR_UNSUPPORTED, RestoreInto(&d, data, keys, &report));
    std::string why = Reason(report);
    gdefcore_restore_free(report);
    EXPECT_NE(std::string::npos, why.find("not installed here")) << why;
    EXPECT_NE(std::string::npos, why.find("blog")) << why;
    EXPECT_EQ("", Dump(d.store));
  }
  {
    Dest d(backend);
    d.Install(Blog<3>);
    GDEFCORE_Restore * report = NULL;
    EXPECT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, &report))
        << Reason(report);
    EXPECT_EQ(0u, gdefcore_restore_migrated_count(report));
    gdefcore_restore_free(report);
    EXPECT_EQ("3", Record(d.store, GDEFCORE_SCHEMA_TYPE, "blog"));
  }
  {
    Dest d(backend);
    d.Install(Blog<4>);
    EXPECT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, NULL));
    EXPECT_EQ("4", Record(d.store, GDEFCORE_SCHEMA_TYPE, "blog"));
  }
}

/* A data set whose manifest does not say what its records enable is refused
 * before anything is written: a manifest that leaves an enabled module out,
 * one naming a module the records do not enable, one at another version, and
 * a plain storage snapshot that names no module at all. */
TEST_F(Restore, AManifestThatDisagreesWithItsRecordsIsRefused) {
  Populate();
  ASSERT_FALSE(HasFatalFailure());
  auto exported = [&](const std::vector<GDEFSTOR_SnapshotModule> & mods) {
    uint8_t * zip = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_snapshot_export_tenant(site_, kTenant, 1,
        NULL, 1, NULL, 0, mods.empty() ? NULL : mods.data(), mods.size(), &zip,
        &n));
    Bytes out(reinterpret_cast<const char *>(zip), zip == NULL ? 0 : n);
    gdefstor_bytes_free(NULL, zip);
    return out;
  };
  Bytes keys = Keyset();
  int backend = Backends()[0];
  const std::vector<std::vector<GDEFSTOR_SnapshotModule>> bad = {{},
      {{"blog", 4, 1}}, {{"blog", 4, 1}, {"core", 4, 1}, {"shop", 4, 1}},
      {{"blog", 4, 2}, {"core", 4, 1}}};
  for (const auto & mods : bad) {
    Dest d(backend);
    d.Install(Blog<4>);
    GDEFCORE_Restore * report = NULL;
    EXPECT_EQ(GDEFCORE_ERR_CORRUPT,
        RestoreInto(&d, exported(mods), keys, &report));
    EXPECT_NE(std::string::npos, Reason(report).find("records"))
        << Reason(report);
    gdefcore_restore_free(report);
    EXPECT_EQ("", Dump(d.store));
  }
  {
    Dest d(backend);
    d.Install(Blog<4>);
    EXPECT_EQ(GDEFCORE_OK,
        RestoreInto(&d, exported({{"blog", 4, 1}, {"core", 4, 1}}), keys,
            NULL));
  }
  {
    Dest d(backend);
    d.Install(Blog<4>);
    uint8_t * zip = NULL;
    size_t n = 0;
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_export_at(site_, kTenant, 1, NULL,
        1, &zip, &n));
    Bytes plain(reinterpret_cast<const char *>(zip), n);
    gdefstor_bytes_free(NULL, zip);
    GDEFCORE_Restore * report = NULL;
    EXPECT_EQ(GDEFCORE_ERR_FORMAT, RestoreInto(&d, plain, keys, &report));
    EXPECT_NE(std::string::npos, Reason(report).find("not the data set"))
        << Reason(report);
    gdefcore_restore_free(report);
    EXPECT_EQ("", Dump(d.store));
  }
}

/* ---- grants -------------------------------------------------------------- */

/* A grant the restored data gives a state is rated like the admin edit,
 * reported in words for its typed confirmation and not applied, whether or
 * not anyone asked for the report; a grant to any other role is restored as
 * it was. The caller applies a held grant with the admin edit and the same
 * confirmation, which nothing else satisfies. */
TEST_F(Restore, ARestoredGrantToAStateIsHeldForItsTypedConfirmation) {
  Populate();
  ASSERT_FALSE(HasFatalFailure());
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_grant(catalog_, "anonymous", 9,
      "Read posts", 10, GDEFCORE_ACCESS_CONFIRM_ANONYMOUS,
      strlen(GDEFCORE_ACCESS_CONFIRM_ANONYMOUS)));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_grant(catalog_, "authenticated", 13,
      "Edit posts", 10, GDEFCORE_ACCESS_CONFIRM_AUTHENTICATED,
      strlen(GDEFCORE_ACCESS_CONFIRM_AUTHENTICATED)));
  /* The control on the source: anyone at all reads a post. */
  ASSERT_EQ("Charlie", ReadTitle(catalog_, std::string(), posts_[0]));
  std::map<std::string, int> source_risk;
  {
    char admin[GDEFCORE_PUBLIC_ID_LEN + 1];
    GDEFCORE_Access_Matrix_Row * rows = NULL;
    size_t n = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_admin_principal(catalog_, admin));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_admin_declare(catalog_));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_grant(catalog_, "admin", 5, GDEFCORE_ACCESS_READ_LABEL,
            sizeof GDEFCORE_ACCESS_READ_LABEL - 1, "core.role", 9));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_matrix(catalog_, Req(admin), &rows, &n));
    for (size_t i = 0; i < n; i++) {
      source_risk[std::string(rows[i].source, rows[i].source_len) + "|" +
                  std::string(rows[i].permission, rows[i].permission_len)] =
          rows[i].risk;
    }
    gdefcore_access_matrix_free(catalog_, rows, n);
    ASSERT_EQ(1u, source_risk.count("role anonymous|Read posts"));
    ASSERT_EQ(1u, source_risk.count("role authenticated|Edit posts"));
  }
  Bytes data = Snapshot();
  Bytes keys = Keyset();
  for (int backend : Backends()) {
    SCOPED_TRACE(BackendName(backend));
    Dest d(backend);
    d.Install(Blog<1>);
    GDEFCORE_Restore * report = NULL;
    ASSERT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, &report))
        << Reason(report);
    ASSERT_EQ(2u, gdefcore_restore_held_count(report));
    bool saw_anonymous = false;
    bool saw_authenticated = false;
    for (size_t i = 0; i < gdefcore_restore_held_count(report); i++) {
      GDEFCORE_Restore_Held h;
      memset(&h, 0, sizeof h);
      h.size = sizeof h;
      ASSERT_EQ(GDEFCORE_OK, gdefcore_restore_held(report, i, &h));
      std::string role(h.role, h.role_len);
      std::string perm(h.permission, h.permission_len);
      std::string confirm(h.confirmation, h.confirmation_len);
      std::string words(h.sentence, h.sentence_len);
      EXPECT_NE(std::string::npos, words.find(perm)) << words;
      EXPECT_NE(std::string::npos, words.find("to " + role)) << words;
      EXPECT_NE(std::string::npos, words.find("not applied")) << words;
      EXPECT_NE(std::string::npos, words.find(confirm)) << words;
      EXPECT_NE(std::string::npos,
          words.find(std::string(gdefcore_access_risk_name(h.risk)) + " risk"))
          << words;
      if (role == "anonymous") {
        saw_anonymous = true;
        EXPECT_EQ("Read posts", perm);
        EXPECT_EQ(GDEFCORE_ACCESS_CONFIRM_ANONYMOUS, confirm);
      } else {
        saw_authenticated = role == "authenticated";
        EXPECT_EQ("Edit posts", perm);
        EXPECT_EQ(GDEFCORE_ACCESS_CONFIRM_AUTHENTICATED, confirm);
      }
      /* Rated as the admin's matrix rated the same grant on the source. */
      EXPECT_EQ(source_risk["role " + role + "|" + perm], h.risk) << words;
    }
    EXPECT_TRUE(saw_anonymous && saw_authenticated);
    GDEFCORE_Restore_Held past;
    memset(&past, 0, sizeof past);
    past.size = sizeof past;
    EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_restore_held(report, 2, &past));
    gdefcore_restore_free(report);
    GDEFCORE_Catalog * dc = OpenCatalog(d.store);
    ASSERT_NE(nullptr, dc);
    /* Not applied: nobody without an account reads a post, and the states
     * hold nothing; the editors' grants came back as they were. */
    EXPECT_EQ("<denied>", ReadTitle(dc, std::string(), posts_[0]));
    EXPECT_TRUE(RoleGrants(dc, "anonymous").empty());
    EXPECT_TRUE(RoleGrants(dc, "authenticated").empty());
    EXPECT_EQ(2u, RoleGrants(dc, "editors").size());
    EXPECT_EQ("Charlie", ReadTitle(dc, editor_, posts_[0]));
    /* Applied with the admin edit: the role change's own confirmation is not
     * the state's, and the state's is. */
    EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_access_grant(dc, "anonymous", 9,
        "Read posts", 10, "core.role", 9));
    EXPECT_EQ("<denied>", ReadTitle(dc, std::string(), posts_[0]));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_access_grant(dc, "anonymous", 9,
        "Read posts", 10, GDEFCORE_ACCESS_CONFIRM_ANONYMOUS,
        strlen(GDEFCORE_ACCESS_CONFIRM_ANONYMOUS)));
    EXPECT_EQ("Charlie", ReadTitle(dc, std::string(), posts_[0]));
    gdefcore_catalog_bind_subjects(dc, NULL);
    gdefcore_catalog_destroy(dc);
  }
  /* Unattended: no report asked for, and still nothing applied. */
  Dest d(Backends()[0]);
  d.Install(Blog<1>);
  ASSERT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, NULL));
  GDEFCORE_Catalog * dc = OpenCatalog(d.store);
  ASSERT_NE(nullptr, dc);
  EXPECT_EQ("<denied>", ReadTitle(dc, std::string(), posts_[0]));
  EXPECT_TRUE(RoleGrants(dc, "anonymous").empty());
  gdefcore_catalog_bind_subjects(dc, NULL);
  gdefcore_catalog_destroy(dc);
}

/* A grant whose condition names a field an enabled module decides per entity
 * holds nothing (access-conditions story A7). What a restore brings in is
 * not applied silently: it is taken out of its role, reported in words and
 * applied only when someone grants it again; the role keeps the rest. */
/* Stores and publishes a view named `open` of the posts, with access checks
 * off. */
static void StoreOpenView(GDEFCORE_Catalog * catalog) {
  vdfx::StoreViewTemplates(catalog, {"view-table", "view-list"});
  GDEFCORE_ViewDef_Field field = {sizeof field, "title", 5, NULL, 0, NULL, 0, 0};
  GDEFCORE_ViewDef def;
  gdefcore_viewdef_init(&def);
  def.name = "open";
  def.name_len = 4;
  def.base = kPost;
  def.base_len = strlen(kPost);
  def.fields = &field;
  def.field_count = 1;
  def.unchecked = 1;
  const GDEFCORE_ViewDef_Action action = {sizeof action, "update", 6};
  def.template_name = "view-list";
  def.template_name_len = 9;
  def.actions = &action;
  def.action_count = 1;
  GDEFCORE_Changeset * cs = NULL;
  const char * confirm =
      "core.viewdef\nView `open`: access checks are off for the whole view.";
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &def));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_apply(cs, confirm, strlen(confirm)));
  gdefcore_changeset_destroy(cs);
}

/* A stored view with access checks off comes back with them on: nobody
 * confirmed it here. */
TEST_F(Restore, ARestoredViewWithChecksOffIsHeldWithThemOn) {
  Populate();
  ASSERT_FALSE(HasFatalFailure());
  StoreOpenView(catalog_);
  ASSERT_FALSE(HasFatalFailure());
  Bytes data = Snapshot();
  Bytes keys = Keyset();
  for (int backend : Backends()) {
    SCOPED_TRACE(BackendName(backend));
    Dest d(backend);
    d.Install(Blog<1>);
    GDEFCORE_Restore * report = NULL;
    ASSERT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, &report))
        << Reason(report);
    ASSERT_EQ(1u, gdefcore_restore_held_view_count(report));
    GDEFCORE_Restore_Held_View held;
    memset(&held, 0, sizeof held);
    held.size = sizeof held;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_restore_held_view(report, 0, &held));
    EXPECT_EQ("open", std::string(held.view, held.view_len));
    EXPECT_NE(std::string::npos,
        std::string(held.sentence, held.sentence_len)
            .find("core.view.unchecked"));
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        gdefcore_restore_held_view(report, 1, &held));
    gdefcore_restore_free(report);
    GDEFCORE_Catalog * there = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_catalog_open(d.store,
        (const uint8_t *)kTenant, 1, NULL, NULL, &there));
    GDEFCORE_ViewDef * got = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_get(there, "open", 4, &got));
    EXPECT_EQ(0, got->unchecked);
    EXPECT_EQ("view-list",
        std::string(got->template_name, got->template_name_len));
    ASSERT_EQ(1u, got->action_count);
    EXPECT_EQ("update",
        std::string(got->actions[0].name, got->actions[0].name_len));
    gdefcore_viewdef_def_free(got);
    gdefcore_catalog_destroy(there);
  }
}

/* Turning checks back on keeps everything else: a view's other path rules, a
 * draft that does not read as a definition, and a view that no longer
 * resolves. */
TEST_F(Restore, AHeldViewKeepsItsDraftAndTheRestOfIt) {
  Populate();
  ASSERT_FALSE(HasFatalFailure());
  vdfx::StoreViewTemplates(catalog_, {"view-table", "view-list"});
  const struct {
    const char * name, * base, * shown;
    int whole;
  } views[] = {{"ruled", kPost, "title", 0}, {"stale", kPost, "title", 1}};
  for (const auto & v : views) {
    GDEFCORE_ViewDef_Field field = {sizeof field, v.shown, strlen(v.shown),
        NULL, 0, NULL, 0, 0};
    GDEFCORE_ViewDef_PathRule rule = {sizeof rule, "title", 5, 1, 0};
    GDEFCORE_ViewDef def;
    gdefcore_viewdef_init(&def);
    def.name = v.name;
    def.name_len = strlen(v.name);
    def.base = v.base;
    def.base_len = strlen(v.base);
    def.fields = &field;
    def.field_count = 1;
    def.unchecked = v.whole;
    def.rules = v.whole ? NULL : &rule;
    def.rule_count = v.whole ? 0 : 1;
    const std::string confirm = std::string("core.viewdef\nView `") + v.name +
        "`: access checks are off for " +
        (v.whole ? "the whole view" : "`title`") + ".";
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &def));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_apply(cs, confirm.data(), confirm.size()))
        << v.name;
    gdefcore_changeset_destroy(cs);
  }
  /* A draft of `ruled` that is no definition here: its page size is no number.
   * No apply takes one, so it is written as a restore writes, unvetted. */
  char ** ids = NULL;
  size_t count = 0;
  std::string ruled;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_ids(catalog_, "core.viewdef", 12, &ids, &count));
  for (size_t i = 0; i < count; i++) {
    GDEFCORE_Tree * tree = NULL;
    const char * text = NULL;
    size_t len = 0;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_tree(catalog_, NULL, GDEFCORE_VIEW_CURRENT, ids[i],
            strlen(ids[i]), "en", 2, &tree));
    if (gdefcore_tree_get(tree, 0, "name", 4, &text, &len) == GDEFCORE_OK &&
        std::string(text, len) == "ruled") {
      ruled = ids[i];
      GDEFCORE_Changeset * cs = NULL;
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_tree_set(tree, 0, "page_size", 9, "many", 4));
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
      cs->views_held = 1;
      ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_save_draft(cs, ids[i],
          strlen(ids[i]), "en", 2, tree));
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_changeset_apply(cs, "core.viewdef", 12));
      gdefcore_changeset_destroy(cs);
    }
    if (ruled != ids[i]) {
      /* `stale` is over a type that is not there: it resolves no more, as a
       * view a removed module left behind does not. */
      GDEFCORE_Changeset * cs = NULL;
      const char * confirm =
          "core.viewdef\nView `stale`: access checks are off for the whole "
          "view.";
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_tree_set(tree, 0, "base", 4, "site.gone", 9));
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
      cs->views_held = 1;
      ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_save(cs, ids[i], strlen(ids[i]),
          "en", 2, tree));
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_changeset_apply(cs, confirm, strlen(confirm)));
      gdefcore_changeset_destroy(cs);
    }
    gdefcore_tree_free(tree);
  }
  gdefcore_ids_free(catalog_, ids, count);
  ASSERT_FALSE(ruled.empty());
  Bytes data = Snapshot();
  Bytes keys = Keyset();
  for (int backend : Backends()) {
    SCOPED_TRACE(BackendName(backend));
    Dest d(backend);
    d.Install(Blog<1>);
    GDEFCORE_Restore * report = NULL;
    ASSERT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, &report))
        << Reason(report);
    EXPECT_EQ(2u, gdefcore_restore_held_view_count(report));
    gdefcore_restore_free(report);
    GDEFCORE_Catalog * there = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_catalog_open(d.store,
        (const uint8_t *)kTenant, 1, NULL, NULL, &there));
    for (const auto & v : views) {
      GDEFCORE_ViewDef * got = NULL;
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_viewdef_get(there, v.name, strlen(v.name), &got))
          << v.name;
      EXPECT_EQ(0, got->unchecked) << v.name;
      EXPECT_EQ(0u, got->rule_count) << v.name;
      gdefcore_viewdef_def_free(got);
    }
    GDEFCORE_Tree * draft = NULL;
    const char * text = NULL;
    size_t len = 0;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_tree(there, NULL, GDEFCORE_VIEW_DRAFT, ruled.data(),
            ruled.size(), "en", 2, &draft));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_tree_get(draft, 0, "page_size", 9, &text, &len));
    EXPECT_EQ("many", std::string(text == NULL ? "" : text, len));
    gdefcore_tree_free(draft);
    gdefcore_catalog_destroy(there);
  }
}

TEST_F(Restore, ARestoredGrantNamingAGovernedFieldIsHeldAndReportedInWords) {
  Populate();
  ASSERT_FALSE(HasFatalFailure());
  static const char kCond[] = "(= field.group \"a\")";
  char * base = NULL;
  size_t base_len = 0;
  GDEFCORE_Condition * parsed = NULL;
  char * words = NULL;
  size_t words_len = 0;
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_grant_when(catalog_, "editors", 7,
      "Read posts", 10, kCond, strlen(kCond), "core.role", 9));
  /* The grant's own words: the permission's condition and the one it was
   * given, held together. */
  ASSERT_EQ(GDEFCORE_OK, gdefcore_condition_builtin(
      GDEFCORE_CONDITION_BUILTIN_ANY, kPost, strlen(kPost), &base, &base_len));
  const std::string composite =
      "(and " + std::string(base, base_len) + " " + kCond + ")";
  gdefcore_condition_text_free(base);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_condition_parse(composite.data(),
      composite.size(), &parsed, NULL));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_condition_explain(parsed, &words, &words_len));
  const std::string explain(words, words_len);
  gdefcore_condition_text_free(words);
  gdefcore_condition_free(parsed);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, Paywall));
  const std::string confirm =
      "paywall\nModule paywall decides Read group per entity with its callback "
      "paid (field scope, high risk): its breadth cannot be judged.\n"
      "Module paywall suspends role editors's grant Read posts (" + explain +
      "): its condition names field group of site.post, which that module "
      "decides per entity with its callback paid, so the grant holds nothing "
      "until no enabled module decides that field.\nRead group";
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_enable(host_, cs, "paywall", 7));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_apply(cs, confirm.data(), confirm.size()));
  gdefcore_changeset_destroy(cs);
  Bytes data = Snapshot();
  Bytes keys = Keyset();
  for (int backend : Backends()) {
    SCOPED_TRACE(BackendName(backend));
    Dest d(backend);
    d.Install(Blog<1>);
    d.Install(Paywall);
    GDEFCORE_Restore * report = NULL;
    ASSERT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, &report))
        << Reason(report);
    ASSERT_EQ(1u, gdefcore_restore_held_count(report));
    GDEFCORE_Restore_Held h;
    memset(&h, 0, sizeof h);
    h.size = sizeof h;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_restore_held(report, 0, &h));
    const std::string role(h.role, h.role_len);
    const std::string perm(h.permission, h.permission_len);
    const std::string confirmation(h.confirmation, h.confirmation_len);
    const std::string sentence(h.sentence, h.sentence_len);
    EXPECT_EQ("editors", role);
    EXPECT_NE(std::string::npos, sentence.find("Read posts")) << sentence;
    EXPECT_NE(std::string::npos, sentence.find("paywall")) << sentence;
    EXPECT_NE(std::string::npos, sentence.find("decides per entity")) << sentence;
    EXPECT_NE(std::string::npos, sentence.find("it would hold nothing")) << sentence;
    EXPECT_NE(std::string::npos, sentence.find("it was not applied")) << sentence;
    EXPECT_EQ("core.role", confirmation);
    gdefcore_restore_free(report);
    GDEFCORE_Catalog * dc = OpenCatalog(d.store);
    ASSERT_NE(nullptr, dc);
    /* Held: the role carries no conditional grant, and keeps the others. */
    std::vector<std::string> grants = RoleGrants(dc, "editors");
    EXPECT_EQ(2u, grants.size());
    for (const std::string & g : grants) {
      EXPECT_EQ(std::string::npos, g.find("#when:")) << g;
    }
    EXPECT_EQ("Charlie", ReadTitle(dc, editor_, posts_[0]));
    /* Applied only when granted again, which the role's own confirmation
     * does; the report says how. */
    EXPECT_EQ(GDEFCORE_OK, gdefcore_access_grant(dc, "editors", 7, perm.data(),
        perm.size(), confirmation.data(), confirmation.size()));
    EXPECT_EQ(3u, RoleGrants(dc, "editors").size());
    gdefcore_catalog_bind_subjects(dc, NULL);
    gdefcore_catalog_destroy(dc);
  }
}

/* ---- the version a module says ------------------------------------------ */

/* An installed module answers the stored-data schema version its manifest
 * says, and core answers its own, host or no host; an unknown module and no
 * host answer nothing; a manifest that says no version (0) is refused at
 * install, in words; and enabling a module records the version its data is
 * at as the tenant's (the record a snapshot carries). */
TEST_F(Restore, AModuleSaysItsStoredDataSchemaVersion) {
  uint32_t v = 0;
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_module_schema(host_, "blog", 4, &v));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_module_schema(NULL, "blog", 4, &v));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_schema(NULL, "core", 4, &v));
  EXPECT_EQ((uint32_t)GDEFCORE_SCHEMA_VERSION, v);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_module_install_guest(host_,
      Blog<0>));
  {
    size_t n = 0;
    const char * why = gdefcore_module_error(host_, &n);
    ASSERT_NE(nullptr, why);
    EXPECT_NE(std::string::npos,
        std::string(why, n).find("no stored-data schema version"))
        << std::string(why, n);
  }
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_module_schema(host_, "blog", 4, &v));
  EnableBlog(Blog<1>);
  ASSERT_FALSE(HasFatalFailure());
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_schema(host_, "blog", 4, &v));
  EXPECT_EQ(1u, v);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_module_schema(host_, "shop", 4, &v));
  EXPECT_EQ("1", Record(site_, GDEFCORE_SCHEMA_TYPE, "blog"));
  EXPECT_EQ("", Record(site_, GDEFCORE_MODULE_ENABLED_TYPE, "blog"));
  Dest d(Backends()[0]);
  d.Install(Blog<7>);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_schema(d.host, "blog", 4, &v));
  EXPECT_EQ(7u, v);
}

/* ---- forward migrations (story S11) -------------------------------------- */

namespace {

const char kItem[] = "news.item";

/* The module `news`, whose one type is news.item:
 *  - version 1: title and body;
 *  - version 2 declares slug (step 1 -> 2 is the declaration; a version-1
 *    item is a version-2 one with no slug yet, so there is no upcaster);
 *  - version 3: every item has its slug, the title in lower case (step 2 -> 3
 *    gives each current item one; the upcaster from 2 does the same for a
 *    tree read from history). */
std::string Lower(std::string s) {
  for (char & c : s) {
    if (c >= 'A' && c <= 'Z') {
      c = (char)(c - 'A' + 'a');
    }
  }
  return s;
}

GDEFCORE_Field NewsField(const char * name) {
  GDEFCORE_Field f;
  memset(&f, 0, sizeof f);
  f.size = sizeof f;
  f.name = name;
  f.name_len = strlen(name);
  f.translatable = strcmp(name, "title") == 0;
  return f;
}

/* What every step the test ran saw: "<component> <from>-><to>". */
std::vector<std::string> g_steps;

GDEFCORE_Result DeclareSlug(GDEFCORE_Migration * m, void *) {
  const char * comp = NULL;
  size_t comp_len = 0;
  uint32_t from = 0;
  uint32_t to = 0;
  gdefcore_migration_step_of(m, &comp, &comp_len, &from, &to);
  g_steps.push_back(std::string(comp, comp_len) + " " + std::to_string(from) +
                    "->" + std::to_string(to));
  GDEFCORE_Catalog * cat = gdefcore_migration_catalog(m);
  GDEFCORE_Field f[3] = {NewsField("title"), NewsField("body"),
      NewsField("slug")};
  GDEFCORE_Changeset * cs = NULL;
  GDEFCORE_Result rc = gdefcore_changeset_prepare(cat, NULL, 0, &cs);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_changeset_define(cs, kItem, strlen(kItem),
        GDEFCORE_TYPE_CONTENT, f, 3);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_migration_apply(m, cs);
  }
  gdefcore_changeset_destroy(cs);
  return rc;
}

GDEFCORE_Result FillSlugs(GDEFCORE_Migration * m, void *) {
  const char * comp = NULL;
  size_t comp_len = 0;
  uint32_t from = 0;
  uint32_t to = 0;
  gdefcore_migration_step_of(m, &comp, &comp_len, &from, &to);
  g_steps.push_back(std::string(comp, comp_len) + " " + std::to_string(from) +
                    "->" + std::to_string(to));
  GDEFCORE_Catalog * cat = gdefcore_migration_catalog(m);
  char ** ids = NULL;
  size_t n = 0;
  GDEFCORE_Changeset * cs = NULL;
  GDEFCORE_Result rc = gdefcore_entity_ids(cat, kItem, strlen(kItem), &ids,
      &n);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_changeset_prepare(cat, NULL, 0, &cs);
  }
  for (size_t i = 0; rc == GDEFCORE_OK && i < n; i++) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t count = 0;
    rc = gdefcore_entity_values(cat, NULL, GDEFCORE_VIEW_CURRENT, ids[i],
        strlen(ids[i]), "en", 2, "title", 5, &texts, &lens, &count);
    if (rc != GDEFCORE_OK) {
      break;
    }
    std::string slug = count == 0 ? std::string() : Lower(std::string(
        texts[0], lens[0]));
    gdefcore_values_free(cat, texts, lens, count);
    if (slug.empty()) {
      continue;
    }
    const char * t = slug.c_str();
    size_t tl = slug.size();
    GDEFCORE_Value v;
    memset(&v, 0, sizeof v);
    v.size = sizeof v;
    v.field = "slug";
    v.field_len = 4;
    v.texts = &t;
    v.text_lens = &tl;
    v.count = 1;
    rc = gdefcore_entity_save(cs, ids[i], strlen(ids[i]), "en", 2, &v, 1);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_migration_apply(m, cs);
  }
  gdefcore_changeset_destroy(cs);
  gdefcore_ids_free(cat, ids, n);
  return rc;
}

/* A version-2 tree into version 3's shape: the slug a version-3 item has. */
GDEFCORE_Result SlugUp(const char *, size_t, const GDEFSTOR_Type *,
    GDEFSTOR_Tree * tree, void *) {
  GDEFSTOR_Value title;
  GDEFSTOR_Value slug;
  memset(&title, 0, sizeof title);
  memset(&slug, 0, sizeof slug);
  if (gdefstor_tree_get(tree, 0, "slug", 4, &slug) != GDEFSTOR_OK ||
      gdefstor_tree_get(tree, 0, "title", 5, &title) != GDEFSTOR_OK) {
    return GDEFCORE_ERR_CORRUPT;
  }
  if (slug.type != 0 || title.type == 0) {
    return GDEFCORE_OK;
  }
  std::string lower = Lower(std::string(
      reinterpret_cast<const char *>(title.bytes), title.len));
  GDEFSTOR_Value v;
  memset(&v, 0, sizeof v);
  v.type = GDEFSTOR_FIELD_TEXT;
  v.bytes = reinterpret_cast<const uint8_t *>(lower.data());
  v.len = lower.size();
  return gdefstor_tree_set(tree, 0, "slug", 4, &v) == GDEFSTOR_OK
             ? GDEFCORE_OK
             : GDEFCORE_ERR_CORRUPT;
}

/* News at version V (1 to 3): its steps and its upcaster, the step from 1
 * left out when @p gap. */
template <uint32_t V, bool Gap = false>
const GDEFCORE_Module_Manifest * News() {
  static GDEFCORE_Module_Manifest m;
  static GDEFCORE_Module_Step steps[2];
  static GDEFCORE_Module_Upcaster ups[1];
  memset(&m, 0, sizeof m);
  memset(steps, 0, sizeof steps);
  memset(ups, 0, sizeof ups);
  steps[0].size = sizeof steps[0];
  steps[0].from = 1;
  steps[0].fn = DeclareSlug;
  steps[1].size = sizeof steps[1];
  steps[1].from = 2;
  steps[1].fn = FillSlugs;
  ups[0].size = sizeof ups[0];
  ups[0].from = 2;
  ups[0].fn = SlugUp;
  m.size = sizeof m;
  m.core_token = kCoreToken;
  m.core_token_len = strlen(kCoreToken);
  m.name = "news";
  m.name_len = 4;
  m.schema_version = V;
  m.steps = Gap ? &steps[1] : steps;
  m.nsteps = V <= 1 ? 0 : Gap ? 1 : V - 1;
  m.upcasters = ups;
  m.nupcasters = V >= 3 ? 1 : 0;
  return &m;
}

/* When a live upgrade's steps run: the same as kRestoreMs, so the same
 * tenant upgraded and restored is written alike. */
constexpr int64_t kUpgradeMs = kRestoreMs;

class Migration : public Restore {
 protected:
  std::vector<std::string> items_;

  /* A tenant that holds news at version 1: two items, one saved twice, and
   * a draft of the other, all at news/1. */
  void PopulateNews() {
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, News<1>));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_module_enable(host_, cs, "news", 4));
    GDEFCORE_Result rc = gdefcore_changeset_apply(cs, "news", 4);
    gdefcore_changeset_destroy(cs);
    ASSERT_EQ(GDEFCORE_OK, rc);
    GDEFCORE_Field f[2] = {NewsField("title"), NewsField("body")};
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog_, kItem, strlen(kItem),
        GDEFCORE_TYPE_CONTENT, f, 2));
    for (const char * title : {"Hello World", "Second Item"}) {
      char id[GDEFCORE_PUBLIC_ID_LEN + 1];
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_entity_create(catalog_, kItem, strlen(kItem), id, NULL));
      ASSERT_EQ(GDEFCORE_OK, Put(catalog_, id, "title", title));
      ASSERT_EQ(GDEFCORE_OK, Put(catalog_, id, "body", "text"));
      items_.push_back(id);
    }
  }

  static GDEFCORE_Result Put(GDEFCORE_Catalog * cat, const std::string & id,
      const char * field, const std::string & text) {
    GDEFCORE_Changeset * cs = NULL;
    const char * t = text.c_str();
    size_t tl = text.size();
    GDEFCORE_Value v;
    memset(&v, 0, sizeof v);
    v.size = sizeof v;
    v.field = field;
    v.field_len = strlen(field);
    v.texts = &t;
    v.text_lens = &tl;
    v.count = 1;
    GDEFCORE_Result rc = gdefcore_changeset_prepare(cat, NULL, 0, &cs);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_entity_save(cs, id.data(), id.size(), "en", 2, &v, 1);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, NULL, 0);
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  /* A field of revision @p seq (0: the current one), as read: "<none>",
   * "<error>", or the text. */
  static std::string Field(GDEFCORE_Catalog * cat, const std::string & id,
      uint64_t seq, const char * field) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t n = 0;
    GDEFCORE_Result rc = seq == 0
        ? gdefcore_entity_values(cat, NULL, GDEFCORE_VIEW_CURRENT, id.data(),
              id.size(), "en", 2, field, strlen(field), &texts, &lens, &n)
        : gdefcore_entity_revision_values(cat, id.data(), id.size(), seq, "en",
              2, field, strlen(field), &texts, &lens, &n);
    if (rc != GDEFCORE_OK) {
      return "<error " + std::string(gdefcore_result_string(rc)) + ">";
    }
    std::string out = n == 0 ? "<none>" : std::string(texts[0], lens[0]);
    gdefcore_values_free(cat, texts, lens, n);
    return out;
  }

  /* The stamps of an entity's revisions, oldest first. */
  static std::string Stamps(GDEFSTOR_Store * store, const std::string & id) {
    GDEFSTOR_History * h = NULL;
    if (gdefstor_entity_history(store, kTenant, 1, id.data(), id.size(), NULL,
            0, &h) != GDEFSTOR_OK) {
      return "<failed>";
    }
    std::string out;
    for (size_t i = 0; i < gdefstor_history_revision_count(h); i++) {
      GDEFSTOR_RevisionInfo r;
      memset(&r, 0, sizeof r);
      r.size = sizeof r;
      gdefstor_history_revision(h, i, &r);
      out += (i == 0 ? "" : " ") + std::string(r.schema, r.schema_len);
    }
    gdefstor_history_free(h);
    return out;
  }

  static std::string RecordStamp(GDEFSTOR_Store * store, const char * ns,
      const std::string & key) {
    int found = 0;
    uint8_t * bytes = NULL;
    size_t n = 0;
    char stamp[GDEFSTOR_SCHEMA_MAX_BYTES + 1];
    size_t stamp_len = 0;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_record_get(store, kTenant, 1, ns,
        strlen(ns), key.data(), key.size(), &found, &bytes, &n, stamp,
        &stamp_len));
    gdefstor_bytes_free(NULL, bytes);
    return found ? std::string(stamp, stamp_len) : std::string("<none>");
  }

  /* The migration table, one "<key>=<text>" per row. */
  static std::vector<std::string> Table(GDEFSTOR_Store * store) {
    GDEFSTOR_RecordList * l = NULL;
    std::vector<std::string> out;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_record_list(store, kTenant, 1,
        GDEFCORE_MIGRATION_TYPE, strlen(GDEFCORE_MIGRATION_TYPE), "", 0, 0,
        100, &l));
    for (size_t i = 0; i < gdefstor_record_list_count(l); i++) {
      const char * k = NULL;
      size_t kn = 0;
      const uint8_t * b = NULL;
      size_t bn = 0;
      gdefstor_record_list_item(l, i, &k, &kn, &b, &bn, NULL, NULL);
      out.push_back(std::string(k, kn) + "=" +
                    std::string(reinterpret_cast<const char *>(b), bn));
    }
    gdefstor_record_list_free(l);
    return out;
  }

  /* gdefcore_schema_migrate() and its reason. */
  static GDEFCORE_Result Migrate(GDEFCORE_Host * host, GDEFSTOR_Store * store,
      std::string * why, size_t * moved = NULL) {
    char * text = NULL;
    size_t n = 0;
    GDEFCORE_Result rc = gdefcore_schema_migrate(host, store,
        (const uint8_t *)kTenant, 1, kUpgradeMs, moved, &text, &n);
    *why = text == NULL ? std::string() : std::string(text, n);
    gdefcore_schema_text_free(text);
    return rc;
  }

  static GDEFCORE_Result Status(GDEFCORE_Host * host, GDEFSTOR_Store * store,
      std::string * why) {
    char * text = NULL;
    size_t n = 0;
    GDEFCORE_Result rc = gdefcore_schema_status(host, store,
        (const uint8_t *)kTenant, 1, &text, &n);
    *why = text == NULL ? std::string() : std::string(text, n);
    gdefcore_schema_text_free(text);
    return rc;
  }
};

}  // namespace

/* A restore of data at news/1 into an installation with news at 3, which
 * steps from 1 to 2 and from 2 to 3: the restore runs both, in order, before
 * it returns, records version 3 and each step in the migration table; the
 * current items have their slugs as version 3 writes them; and a revision
 * written at version 1 reads through the upcaster in the shape of 3. */
TEST_F(Migration, ARestoreOfOlderDataRunsEveryStepAndReadsHistoryThroughTheUpcasters) {
  PopulateNews();
  ASSERT_FALSE(HasFatalFailure());
  Bytes data = Snapshot();
  Bytes keys = Keyset();
  for (int backend : Backends()) {
    SCOPED_TRACE(BackendName(backend));
    Dest d(backend);
    d.Install(News<3>);
    g_steps.clear();
    GDEFCORE_Restore * report = NULL;
    ASSERT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, &report))
        << Reason(report);
    EXPECT_EQ(2u, gdefcore_restore_migrated_count(report));
    gdefcore_restore_free(report);
    EXPECT_EQ(std::vector<std::string>({"news 1->2", "news 2->3"}), g_steps);
    EXPECT_EQ("3", Record(d.store, GDEFCORE_SCHEMA_TYPE, "news"));
    EXPECT_EQ(std::vector<std::string>({"news:0000000001=1 2",
                  "news:0000000002=2 3"}),
        Table(d.store));
    std::string why;
    EXPECT_EQ(GDEFCORE_OK, Status(d.host, d.store, &why)) << why;
    GDEFCORE_Catalog * dc = OpenCatalog(d.store);
    ASSERT_NE(nullptr, dc);
    gdefcore_catalog_bind_host(dc, d.host);
    /* Current data: written at version 3 by the step, read as it is. */
    EXPECT_EQ("hello world", Field(dc, items_[0], 0, "slug"));
    EXPECT_EQ("second item", Field(dc, items_[1], 0, "slug"));
    EXPECT_EQ("news/1 news/1 news/3", Stamps(d.store, items_[0]));
    /* History: revision 1 was written at version 1, before slug existed,
     * and reads in version 3's shape. */
    EXPECT_EQ("hello world", Field(dc, items_[0], 1, "slug"));
    EXPECT_EQ("Hello World", Field(dc, items_[0], 1, "title"));
    EXPECT_EQ("text", Field(dc, items_[0], 2, "body"));
    gdefcore_catalog_bind_subjects(dc, NULL);
    gdefcore_catalog_destroy(dc);
  }
}

/* An upgrade's step saves one language; the other still reads, before the
 * upgrade and after it, and a revert to either brings it back. */
TEST_F(Migration, ALanguageTheUpgradeDidNotSaveIsReadAndRevertedAroundIt) {
  PopulateNews();
  ASSERT_FALSE(HasFatalFailure());
  const std::string id = items_[0];
  {
    GDEFCORE_Changeset * cs = NULL;
    const char * t = "Bonjour";
    size_t tl = 7;
    GDEFCORE_Value v;
    memset(&v, 0, sizeof v);
    v.size = sizeof v;
    v.field = "title";
    v.field_len = 5;
    v.texts = &t;
    v.text_lens = &tl;
    v.count = 1;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_save(cs, id.data(), id.size(), "fr", 2, &v, 1));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
  }
  GDEFCORE_Host * up = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_host_open(site_, NULL, &up));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(up, News<3>));
  std::string why;
  size_t moved = 0;
  ASSERT_EQ(GDEFCORE_OK, Migrate(up, site_, &why, &moved)) << why;
  GDEFCORE_Catalog * c = OpenCatalog(site_);
  ASSERT_NE(nullptr, c);
  gdefcore_catalog_bind_host(c, up);
  auto read = [&](const char * lang, uint64_t seq, const char * field) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t n = 0;
    GDEFCORE_Result rc = seq == 0
        ? gdefcore_entity_values(c, NULL, GDEFCORE_VIEW_CURRENT, id.data(),
              id.size(), lang, 2, field, strlen(field), &texts, &lens, &n)
        : gdefcore_entity_revision_values(c, id.data(), id.size(), seq, lang,
              2, field, strlen(field), &texts, &lens, &n);
    std::string out = rc != GDEFCORE_OK || n == 0
        ? std::string("<none>")
        : std::string(texts[0], lens[0]);
    gdefcore_values_free(c, texts, lens, n);
    return out;
  };
  auto expect = [&](uint64_t seq) {
    EXPECT_EQ("Bonjour", read("fr", seq, "title")) << seq;
    EXPECT_EQ("hello world", read("fr", seq, "slug")) << seq;
    EXPECT_EQ("text", read("fr", seq, "body")) << seq;
    EXPECT_EQ("Hello World", read("en", seq, "title")) << seq;
  };
  expect(0);
  expect(3); /* before the upgrade */
  expect(4); /* after it */
  for (uint64_t seq : {(uint64_t)3, (uint64_t)4}) {
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_revert_to(c, id.data(),
        id.size(), seq, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
    expect(0);
  }
  gdefcore_catalog_bind_subjects(c, NULL);
  gdefcore_catalog_destroy(c);
  gdefcore_host_destroy(up);
}

/* The same tenant on a live installation upgraded from news at 1 to news at
 * 3 is under maintenance until migrated, then runs the same steps, through
 * the same code, and ends byte-identical to the one a restore brought to 3:
 * the same truth, row for row, and the same snapshot bytes. */
TEST_F(Migration, ALiveUpgradeAndARestoreEndByteIdentical) {
  PopulateNews();
  ASSERT_FALSE(HasFatalFailure());
  Bytes data = Snapshot();
  Bytes keys = Keyset();
  Dest d(Backends()[0] == kPostgres ? kPostgres : kMemory);
  d.Install(News<3>);
  ASSERT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, NULL));
  /* The live installation: the same store, a host with news at 3. */
  GDEFCORE_Host * up = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_host_open(site_, NULL, &up));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(up, News<3>));
  std::string why;
  EXPECT_EQ(GDEFCORE_ERR_MAINTENANCE, Status(up, site_, &why));
  EXPECT_NE(std::string::npos, why.find("module news")) << why;
  EXPECT_NE(std::string::npos, why.find("version 1")) << why;
  EXPECT_NE(std::string::npos, why.find("version 3")) << why;
  g_steps.clear();
  size_t moved = 0;
  ASSERT_EQ(GDEFCORE_OK, Migrate(up, site_, &why, &moved)) << why;
  EXPECT_EQ(2u, moved);
  EXPECT_EQ(std::vector<std::string>({"news 1->2", "news 2->3"}), g_steps);
  EXPECT_EQ(GDEFCORE_OK, Status(up, site_, &why)) << why;
  /* Migrated again: nothing is due, and nothing is written. */
  std::string live = Dump(site_);
  ASSERT_EQ(GDEFCORE_OK, Migrate(up, site_, &why, &moved)) << why;
  EXPECT_EQ(0u, moved);
  EXPECT_EQ(live, Dump(site_));
  (void)Unmark(d.store);
  EXPECT_EQ(live, Dump(d.store));
  EXPECT_EQ(Truth(site_), Truth(d.store));
  gdefcore_host_destroy(up);
}

/* Data at news/1 where news at 3 declares no step from 1 to 2 is refused in
 * words naming the module and both versions, and nothing is written: by a
 * restore, before the import, and by a live migration. */
TEST_F(Migration, AGapIsRefusedInWordsAndWritesNothing) {
  PopulateNews();
  ASSERT_FALSE(HasFatalFailure());
  Bytes data = Snapshot();
  Bytes keys = Keyset();
  {
    Dest d(Backends()[0]);
    d.Install(News<3, true>);
    GDEFCORE_Restore * report = NULL;
    EXPECT_EQ(GDEFCORE_ERR_UNSUPPORTED, RestoreInto(&d, data, keys, &report));
    std::string why = Reason(report);
    gdefcore_restore_free(report);
    for (const char * words : {"module news", "version 1", "version 3",
             "no step from version 1 to 2", "nothing was restored"}) {
      EXPECT_NE(std::string::npos, why.find(words)) << why;
    }
    EXPECT_EQ("", Dump(d.store)) << "a refused restore wrote to the tenant";
  }
  GDEFCORE_Host * up = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_host_open(site_, NULL, &up));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(up, News<3, true>));
  std::string before = Dump(site_);
  std::string why;
  EXPECT_EQ(GDEFCORE_ERR_UNSUPPORTED, Migrate(up, site_, &why));
  for (const char * words : {"module news", "version 1", "version 3",
           "no step from version 1 to 2", "nothing was written"}) {
    EXPECT_NE(std::string::npos, why.find(words)) << why;
  }
  EXPECT_EQ(before, Dump(site_));
  gdefcore_host_destroy(up);
}

/* Every revision keeps the version it was written at, through an export, an
 * import and the migration: the stamps of the source's history are the
 * restored tenant's, the step's revision comes after them at its own, each
 * revision reads as of itself in the installed shape, and the migration
 * table keeps a row for every step applied, a later migration adding to it
 * and rewriting none. */
TEST_F(Migration, EveryRevisionKeepsTheVersionItWasWrittenAt) {
  PopulateNews();
  ASSERT_FALSE(HasFatalFailure());
  std::string source_stamps = Stamps(site_, items_[0]);
  ASSERT_EQ("news/1 news/1", source_stamps);
  /* A live upgrade to 2 first, then a save at 2, then a restore to 3. */
  GDEFCORE_Host * two = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_host_open(site_, NULL, &two));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(two, News<2>));
  std::string why;
  ASSERT_EQ(GDEFCORE_OK, Migrate(two, site_, &why)) << why;
  gdefcore_catalog_bind_host(catalog_, two);
  ASSERT_EQ(GDEFCORE_OK, Put(catalog_, items_[1], "body", "edited at 2"));
  gdefcore_catalog_bind_host(catalog_, host_);
  EXPECT_EQ("news/1 news/1 news/2", Stamps(site_, items_[1]));
  EXPECT_EQ(std::vector<std::string>({"news:0000000001=1 2"}), Table(site_));
  Bytes data = Snapshot();
  Bytes keys = Keyset();
  Dest d(Backends()[0]);
  d.Install(News<3>);
  ASSERT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, NULL));
  gdefcore_host_destroy(two);
  /* Imported as written, and the step's revisions after them. */
  EXPECT_EQ("news/1 news/1 news/3", Stamps(d.store, items_[0]));
  EXPECT_EQ("news/1 news/1 news/2 news/3", Stamps(d.store, items_[1]));
  EXPECT_EQ(std::vector<std::string>({"news:0000000001=1 2",
                "news:0000000002=2 3"}),
      Table(d.store));
  GDEFCORE_Catalog * dc = OpenCatalog(d.store);
  ASSERT_NE(nullptr, dc);
  gdefcore_catalog_bind_host(dc, d.host);
  /* Each revision as of itself: 1 and 2 were written before any slug, 3 at
   * version 2 (the edit), 4 by the step. */
  for (uint64_t seq = 1; seq <= 4; seq++) {
    SCOPED_TRACE(seq);
    EXPECT_EQ("second item", Field(dc, items_[1], seq, "slug"));
  }
  EXPECT_EQ("text", Field(dc, items_[1], 2, "body"));
  EXPECT_EQ("edited at 2", Field(dc, items_[1], 3, "body"));
  gdefcore_catalog_bind_subjects(dc, NULL);
  gdefcore_catalog_destroy(dc);
}

/* A tenant whose data is behind the modules installed is under maintenance:
 * its status says so in words, and a write of a behind module's data is
 * refused and records nothing, its recorded version staying where its data
 * stands; data newer than the module here is refused the same way. Core's
 * own data is not behind, and its writes go through. */
TEST_F(Migration, ATenantBehindItsModulesAnswersMaintenanceAndRecordsNothing) {
  PopulateNews();
  ASSERT_FALSE(HasFatalFailure());
  GDEFCORE_Host * up = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_host_open(site_, NULL, &up));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(up, News<3>));
  gdefcore_catalog_bind_host(catalog_, up);
  std::string before = Dump(site_);
  EXPECT_EQ(GDEFCORE_ERR_MAINTENANCE, Put(catalog_, items_[0], "body", "x"));
  EXPECT_EQ(before, Dump(site_));
  EXPECT_EQ("1", Record(site_, GDEFCORE_SCHEMA_TYPE, "news"));
  std::string why;
  EXPECT_EQ(GDEFCORE_ERR_MAINTENANCE, Status(up, site_, &why));
  /* Once migrated, the write goes through, at news/3. */
  ASSERT_EQ(GDEFCORE_OK, Migrate(up, site_, &why)) << why;
  EXPECT_EQ(GDEFCORE_OK, Put(catalog_, items_[0], "body", "x"));
  EXPECT_EQ("news/1 news/1 news/3 news/3", Stamps(site_, items_[0]));
  gdefcore_catalog_bind_host(catalog_, host_);
  gdefcore_host_destroy(up);
  /* Newer than here: the host at 1 neither writes nor serves it. */
  before = Dump(site_);
  EXPECT_EQ(GDEFCORE_ERR_UNSUPPORTED, Put(catalog_, items_[0], "body", "y"));
  EXPECT_EQ(before, Dump(site_));
  EXPECT_EQ(GDEFCORE_ERR_UNSUPPORTED, Status(host_, site_, &why));
  EXPECT_NE(std::string::npos, why.find("newer")) << why;
}

/* Core's own records and declarations carry core's version, the tenant
 * records where core's data stands beside its modules', and core goes
 * through the same checks a module does: a data set that says core's data
 * is newer than this core is refused, naming core and both versions. */
TEST_F(Migration, CoresOwnDataCarriesCoresVersionAndIsCheckedTheSameWay) {
  PopulateNews();
  ASSERT_FALSE(HasFatalFailure());
  EXPECT_EQ(std::to_string(GDEFCORE_SCHEMA_VERSION),
      Record(site_, GDEFCORE_SCHEMA_TYPE, "core"));
  EXPECT_EQ(GDEFCORE_SCHEMA_CORE_STAMP,
      RecordStamp(site_, "core.type", kItem));
  EXPECT_EQ(GDEFCORE_SCHEMA_CORE_STAMP,
      RecordStamp(site_, GDEFCORE_SCHEMA_TYPE, "news"));
  EXPECT_EQ(GDEFCORE_SCHEMA_CORE_STAMP,
      RecordStamp(site_, GDEFCORE_MODULE_ENABLED_TYPE, "news"));
  uint32_t v = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_schema(host_, "core", 4, &v));
  EXPECT_EQ((uint32_t)GDEFCORE_SCHEMA_VERSION, v);
  GDEFCORE_Step_Fn fn = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_step(host_, "core", 4, 1, &fn, NULL));
  EXPECT_EQ(nullptr, fn);
  /* A data set from a newer core: its manifest and its records say core is
   * at 2. */
  uint8_t * zip = NULL;
  size_t n = 0;
  {
    GDEFSTOR_Write * w = NULL;
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_begin(site_, kTenant, 1, NULL, &w));
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_record_put(w, GDEFCORE_SCHEMA_TYPE,
        strlen(GDEFCORE_SCHEMA_TYPE), "core", 4, "core/2", 6,
        reinterpret_cast<const uint8_t *>("2"), 1));
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_commit(w));
  }
  std::string why;
  EXPECT_EQ(GDEFCORE_ERR_UNSUPPORTED, Status(host_, site_, &why));
  EXPECT_NE(std::string::npos, why.find("core's data")) << why;
  EXPECT_EQ(GDEFCORE_ERR_UNSUPPORTED, Put(catalog_, items_[0], "body", "z"));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_subject_snapshot(subjects_, site_, kEdition,
      strlen(kEdition), &zip, &n));
  Bytes data(reinterpret_cast<const char *>(zip), n);
  gdefstor_bytes_free(NULL, zip);
  Bytes keys = Keyset();
  Dest d(Backends()[0]);
  d.Install(News<1>);
  GDEFCORE_Restore * report = NULL;
  EXPECT_EQ(GDEFCORE_ERR_UNSUPPORTED, RestoreInto(&d, data, keys, &report));
  why = Reason(report);
  gdefcore_restore_free(report);
  EXPECT_NE(std::string::npos, why.find("core's data")) << why;
  EXPECT_NE(std::string::npos, why.find("version 2")) << why;
  EXPECT_NE(std::string::npos, why.find("version 1")) << why;
  EXPECT_EQ("", Dump(d.store));
}

/* What gdefcore_access_hold_for_confirmation() told its callback. */
/* ---- revoked sessions (story 17) ---------------------------------------- */

/* The revocation list is part of the tenant's data (AD-23): the records go
 * into the data set and come back with it, on every backend. A session
 * revoked before the backup point is refused after the restore, and the
 * session beside it, never revoked, is live there. */
TEST_F(Restore, ASessionRevokedBeforeTheBackupIsStillRevokedAfterARestore) {
  Populate();
  ASSERT_FALSE(HasFatalFailure());
  char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
  char account[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK, gdefcore_account_create(catalog_, ring_, root_,
      sizeof root_, "ada", 3, "secret", 6, principal, account));
  auto login = [&]() {
    char * token = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_account_login(catalog_, ring_, root_,
        sizeof root_, "ada", 3, "secret", 6, 3600, &token, &n));
    std::string out(token == NULL ? "" : token, n);
    gdefcore_text_free(catalog_, token);
    return out;
  };
  std::string revoked = login();
  std::string live = login();
  GDEFCORE_Request * request = Req();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_account_session_revoke(catalog_, request,
      ring_, root_, sizeof root_, revoked.data(), revoked.size()));
  Bytes data = Snapshot();
  Bytes keys = Keyset();
  for (int backend : Backends()) {
    SCOPED_TRACE(BackendName(backend));
    Dest d(backend);
    ASSERT_NE(nullptr, d.store);
    d.Install(Blog<1>);
    GDEFCORE_Restore * report = NULL;
    ASSERT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, &report))
        << Reason(report);
    gdefcore_restore_free(report);
    GDEFCORE_Catalog * dc = OpenCatalog(d.store);
    ASSERT_NE(nullptr, dc);
    GDEFCORE_Request * seen = Req(editor_);
    size_t n = 0;
    /* The control: the session that was never revoked is live here, so
     * "refused" below is the list and not a restore that lost the account. */
    ASSERT_EQ(GDEFCORE_OK, gdefcore_account_check(dc, seen, ring_, root_,
        sizeof root_, live.data(), live.size()));
    const char * who = gdefcore_request_principal(seen, &n);
    ASSERT_NE(nullptr, who);
    EXPECT_EQ(std::string(principal), std::string(who, n));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_request_set_principal(seen, editor_.data(),
        editor_.size()));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_account_check(dc, seen, ring_, root_,
        sizeof root_, revoked.data(), revoked.size()));
    EXPECT_EQ(nullptr, gdefcore_request_principal(seen, &n))
        << "a restore brought a revoked session back";
    gdefcore_catalog_destroy(dc);
  }
}

/* The restore contract for a revocation made AFTER the backup point: the
 * restore brings the tenant back as it was at that point, so the session is
 * live again at the destination (its token is still inside its expiry and
 * its account and epoch are as they were), exactly as a session ended by a
 * later log-out-everywhere is. Nothing at the source is changed. Revoking it
 * again at the destination ends it there. This is documented in
 * documentation/accounts.md; the test holds the documentation to it. */
TEST_F(Restore, ASessionRevokedAfterTheBackupIsLiveAtTheDestinationUntilRevokedAgain) {
  Populate();
  ASSERT_FALSE(HasFatalFailure());
  char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
  char account[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK, gdefcore_account_create(catalog_, ring_, root_,
      sizeof root_, "ada", 3, "secret", 6, principal, account));
  char * token_text = NULL;
  size_t token_len = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_account_login(catalog_, ring_, root_,
      sizeof root_, "ada", 3, "secret", 6, 3600, &token_text, &token_len));
  std::string token(token_text, token_len);
  gdefcore_text_free(catalog_, token_text);
  Bytes data = Snapshot();
  Bytes keys = Keyset();
  GDEFCORE_Request * request = Req();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_account_session_revoke(catalog_, request,
      ring_, root_, sizeof root_, token.data(), token.size()));
  size_t n = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_request_set_principal(request, editor_.data(),
      editor_.size()));
  EXPECT_EQ(GDEFCORE_OK, gdefcore_account_check(catalog_, request, ring_, root_,
      sizeof root_, token.data(), token.size()));
  EXPECT_EQ(nullptr, gdefcore_request_principal(request, &n))
      << "the source forgot a revocation";
  for (int backend : Backends()) {
    SCOPED_TRACE(BackendName(backend));
    Dest d(backend);
    ASSERT_NE(nullptr, d.store);
    d.Install(Blog<1>);
    GDEFCORE_Restore * report = NULL;
    ASSERT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, &report))
        << Reason(report);
    gdefcore_restore_free(report);
    GDEFCORE_Catalog * dc = OpenCatalog(d.store);
    ASSERT_NE(nullptr, dc);
    GDEFCORE_Request * seen = Req();
    ASSERT_EQ(GDEFCORE_OK, gdefcore_account_check(dc, seen, ring_, root_,
        sizeof root_, token.data(), token.size()));
    const char * who = gdefcore_request_principal(seen, &n);
    ASSERT_NE(nullptr, who) << "the restored list holds a revocation made later";
    EXPECT_EQ(std::string(principal), std::string(who, n));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_account_session_revoke(dc, seen, ring_,
        root_, sizeof root_, token.data(), token.size()));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_request_set_principal(seen, editor_.data(),
        editor_.size()));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_account_check(dc, seen, ring_, root_,
        sizeof root_, token.data(), token.size()));
    EXPECT_EQ(nullptr, gdefcore_request_principal(seen, &n));
    gdefcore_catalog_destroy(dc);
  }
}

struct HeldSeen {
  size_t size = 0;
  int calls = 0;
};

GDEFCORE_Result OnHeldSize(void * ctx, const GDEFCORE_Access_Held * held) {
  HeldSeen * seen = static_cast<HeldSeen *>(ctx);
  seen->size = held->size;
  seen->calls += 1;
  return GDEFCORE_OK;
}

/* AD-34: a struct with a size member is accepted at exactly its own size. The
 * here are the restore's: the held grants and views it reports
 * (size_structs.h lists every struct). */
TEST_F(Restore, TheStructsHereAreAcceptedAtOnlyTheirOwnSize) {
  Populate();
  ASSERT_FALSE(HasFatalFailure());
  const char * confirm = GDEFCORE_ACCESS_CONFIRM_ANONYMOUS;
  auto grant = [&]() {
    EXPECT_EQ(GDEFCORE_OK, gdefcore_access_grant(catalog_, "anonymous", 9,
        "Read posts", 10, confirm, strlen(confirm)));
  };
  grant();
  StoreOpenView(catalog_);
  ASSERT_FALSE(HasFatalFailure());
  Bytes data = Snapshot();
  Bytes keys = Keyset();
  Dest d(Backends()[0]);
  d.Install(Blog<1>);
  GDEFCORE_Restore * report = NULL;
  ASSERT_EQ(GDEFCORE_OK, RestoreInto(&d, data, keys, &report)) << Reason(report);
  ASSERT_GE(gdefcore_restore_held_count(report), 1u);
  const std::map<std::string, size_structs::Probe> probes = {
      GDEFCORE_SIZE_PROBE(GDEFCORE_Restore_Held, {
        GDEFCORE_Restore_Held h;
        memset(&h, 0, sizeof h);
        h.size = size;
        return gdefcore_restore_held(report, 0, &h) == GDEFCORE_OK;
      }),
      GDEFCORE_SIZE_PROBE(GDEFCORE_Restore_Held_View, {
        GDEFCORE_Restore_Held_View h;
        memset(&h, 0, sizeof h);
        h.size = size;
        return gdefcore_restore_held_view(report, 0, &h) == GDEFCORE_OK;
      }),
      /* The core fills it: whether it filled the size asked about. */
      GDEFCORE_SIZE_PROBE(GDEFCORE_Access_Held, {
        HeldSeen seen;
        grant();
        EXPECT_EQ(GDEFCORE_OK,
            gdefcore_access_hold_for_confirmation(catalog_, OnHeldSize, &seen));
        EXPECT_EQ(1, seen.calls);
        return seen.calls == 1 && seen.size == size;
      }),
  };
  size_structs::Run("tests/test_restore.cpp", probes);
  gdefcore_restore_free(report);
}

/* What the Postgres arm needs, else the backends of the default run. */
int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  const char * v = getenv("GDEFCORE_TEST_RESTORE");
  if (v != NULL && strcmp(v, "postgres") == 0) {
#ifndef GDEFCORE_TEST_HAVE_PG
    fprintf(stderr, "the Postgres arm of the restore needs "
                    "defiant-storage-postgres, which builds in its derived "
                    "image (libpq): run make test-restore-postgres there, "
                    "through that library's tools/pg-test.sh\n");
    return 1;
#else
    const char * ci = getenv("GDEFSPG_TEST_CONNINFO");
    if (ci == NULL || ci[0] == '\0') {
      fprintf(stderr, "GDEFSPG_TEST_CONNINFO is not set: the Postgres arm of "
                      "the restore needs a server; run it through "
                      "defiant-storage-postgres's tools/pg-test.sh\n");
      return 1;
    }
#endif
  }
  printf("restore into: ");
  for (int b : Backends()) {
    printf("%s ", BackendName(b));
  }
  printf("\n");
  fflush(stdout);
  return ksrig::RunAll();
}

/* ---- a step and the rule of a reference's targets ------------------------ */

namespace {

/* The step's refusal, as its changeset gave it. */
std::string g_step_refusal;

/* Define the news item with a `rel` reference to @p target. */
GDEFCORE_Result DefineRel(GDEFCORE_Migration * m, const char * target) {
  GDEFCORE_Catalog * cat = gdefcore_migration_catalog(m);
  const char * targets[1] = {target};
  const size_t lens[1] = {strlen(target)};
  GDEFCORE_Field f[3] = {NewsField("title"), NewsField("body"),
      NewsField("rel")};
  f[2].type = GDEFSTOR_FIELD_REFERENCE;
  f[2].targets = targets;
  f[2].target_lens = lens;
  f[2].target_count = 1;
  GDEFCORE_Changeset * cs = NULL;
  GDEFCORE_Result rc = gdefcore_changeset_prepare(cat, NULL, 0, &cs);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_changeset_define(cs, kItem, strlen(kItem),
        GDEFCORE_TYPE_CONTENT, f, 3);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_migration_apply(m, cs);
    size_t len = 0;
    const char * why = gdefcore_changeset_refusal(cs, &len);
    g_step_refusal = why == NULL ? std::string() : std::string(why, len);
  }
  gdefcore_changeset_destroy(cs);
  return rc;
}

GDEFCORE_Result NameAGhost(GDEFCORE_Migration * m, void *) {
  return DefineRel(m, "site.ghost");
}

/* A value of `rel` that names nothing. */
GDEFCORE_Result PointAtNothing(GDEFCORE_Migration * m, void *) {
  GDEFCORE_Catalog * cat = gdefcore_migration_catalog(m);
  GDEFCORE_Result rc = DefineRel(m, kItem);
  char ** ids = NULL;
  size_t n = 0;
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_entity_ids(cat, kItem, strlen(kItem), &ids, &n);
  }
  GDEFCORE_Changeset * cs = NULL;
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_changeset_prepare(cat, NULL, 0, &cs);
  }
  char nothing[GDEFCORE_PUBLIC_ID_LEN + 1];
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_id_generate(nothing);
  }
  if (rc == GDEFCORE_OK && n > 0) {
    const char * t = nothing;
    size_t tl = GDEFCORE_PUBLIC_ID_LEN;
    GDEFCORE_Value v;
    memset(&v, 0, sizeof v);
    v.size = sizeof v;
    v.field = "rel";
    v.field_len = 3;
    v.texts = &t;
    v.text_lens = &tl;
    v.count = 1;
    rc = gdefcore_entity_save(cs, ids[0], strlen(ids[0]), "en", 2, &v, 1);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_migration_apply(m, cs);
  }
  gdefcore_changeset_destroy(cs);
  gdefcore_ids_free(cat, ids, n);
  return rc;
}

/* News at version 2, its one step being @p Fn. */
template <decltype(GDEFCORE_Module_Step::fn) Fn>
const GDEFCORE_Module_Manifest * NewsStep() {
  static GDEFCORE_Module_Manifest m;
  static GDEFCORE_Module_Step step;
  m = *News<2>();
  step = m.steps[0];
  step.fn = Fn;
  m.steps = &step;
  return &m;
}

}  // namespace

TEST_F(Migration, AStepThatBreaksAReferencesTargetsWritesNothing) {
  PopulateNews();
  ASSERT_FALSE(HasFatalFailure());
  for (GDEFCORE_Module_Entry entry :
      {NewsStep<NameAGhost>, NewsStep<PointAtNothing>}) {
    GDEFCORE_Host * up = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_host_open(site_, NULL, &up));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(up, entry));
    const std::string before = Dump(site_);
    g_step_refusal.clear();
    std::string why;
    EXPECT_EQ(GDEFCORE_ERR_INVALID, Migrate(up, site_, &why)) << why;
    EXPECT_EQ(before, Dump(site_));
    if (entry == NewsStep<NameAGhost>) {
      EXPECT_NE(std::string::npos, g_step_refusal.find("site.ghost"))
          << g_step_refusal;
    }
    gdefcore_host_destroy(up);
  }
}
