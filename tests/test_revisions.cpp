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
 * The entity record on the storage port (story A5b, SPEC decisions 9-11, as
 * decision 13 and story S6b leave them): the published flag, the version and
 * the creator, beside the append-only revisions, and the draft, which is never
 * a revision. The newest revision is always the entity's content; there is no
 * active-revision pointer. One test per row of the transition table, each
 * with a control (the same call on the other side of the rule answers
 * differently). Run by tools/check-revisions.sh, which plants a defect for
 * each named rule.
 */

#include <ghoti.io/defiant-core/macros.h>
#include <ghoti.io/defiant-core/defiant-core.h>
#include <ghoti.io/defiant-storage/model.h>
#include <ghoti.io/defiant-storage/snapshot.h>
#include <ghoti.io/defiant-storage-memory/memory.h>

#include <gtest/gtest.h>

#include "fail_nth.h"

#include <stdint.h>
#include <string.h>

#include <map>
#include <string>
#include <vector>

namespace {

const char kTenant[] = "t";

std::string PrincipalId(uint8_t seed) {
  uint8_t raw[16];
  char out[GDEFCORE_PUBLIC_ID_LEN + 1];
  memset(raw, seed, sizeof raw);
  raw[0] = 0;
  EXPECT_EQ(GDEFCORE_OK, gdefcore_id_encode(raw, out));
  return std::string(out);
}

class Revisions : public ::testing::Test {
 protected:
  GDEFSTOR_Store * store_ = NULL;
  GDEFCORE_Catalog * catalog_ = NULL;
  std::string alice_ = PrincipalId(1);
  std::string bob_ = PrincipalId(2);
  std::string carol_ = PrincipalId(3);

  void SetUp() override {
    ASSERT_EQ(GDEFSMEMORY_OK, gdefsmemory_store_create(NULL, NULL, &store_));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_catalog_open(store_, (const uint8_t *)kTenant, 1, NULL, NULL,
            &catalog_));
    GDEFCORE_Field fields[2];
    memset(fields, 0, sizeof fields);
    fields[0].size = sizeof fields[0];
    fields[0].name = "title";
    fields[0].name_len = 5;
    fields[0].required = 1;
    fields[1].size = sizeof fields[1];
    fields[1].name = "tags";
    fields[1].name_len = 4;
    fields[1].many = 1;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_type_define(catalog_, "site.note", 9, GDEFCORE_TYPE_CONTENT,
            fields, 2));
  }

  void TearDown() override {
    gdefcore_catalog_destroy(catalog_);
    gdefstor_store_destroy(store_);
  }

  std::string Create() {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, "site.note", 9, id, NULL));
    return std::string(id);
  }

  GDEFCORE_Changeset * Prepare(const std::string & actor) {
    GDEFCORE_Changeset * cs = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, actor.empty() ? NULL : actor.c_str(),
            actor.size(), &cs));
    return cs;
  }

  /* What apply asks to be typed, for a type that asks. */
  std::string confirm_;

  GDEFCORE_Result Write(const std::string & actor, const std::string & id,
      const std::string & title, bool draft) {
    GDEFCORE_Changeset * cs = Prepare(actor);
    const char * texts[1] = {title.c_str()};
    size_t lens[1] = {title.size()};
    GDEFCORE_Value value;
    memset(&value, 0, sizeof value);
    value.size = sizeof value;
    value.field = "title";
    value.field_len = 5;
    value.texts = texts;
    value.text_lens = lens;
    value.count = 1;
    GDEFCORE_Result rc = (draft ? gdefcore_entity_save_draft
                                : gdefcore_entity_save)(
        cs, id.c_str(), id.size(), "en", 2, &value, 1);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, confirm_.c_str(), confirm_.size());
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  void Save(const std::string & actor, const std::string & id,
      const std::string & title) {
    ASSERT_EQ(GDEFCORE_OK, Write(actor, id, title, false));
  }

  void Draft(const std::string & actor, const std::string & id,
      const std::string & title) {
    ASSERT_EQ(GDEFCORE_OK, Write(actor, id, title, true));
  }

  void Publish(const std::string & actor, const std::string & id) {
    GDEFCORE_Changeset * cs = Prepare(actor);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_publish(cs, id.c_str(), id.size()));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
  }

  GDEFCORE_Result Unpublish(const std::string & actor, const std::string & id) {
    GDEFCORE_Changeset * cs = Prepare(actor);
    GDEFCORE_Result rc = gdefcore_entity_unpublish(cs, id.c_str(), id.size());
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, confirm_.c_str(), confirm_.size());
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  GDEFCORE_Result RevertTo(const std::string & actor, const std::string & id,
      uint64_t seq) {
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Result rc = gdefcore_changeset_revert_to(catalog_, id.c_str(),
        id.size(), seq, actor.empty() ? NULL : actor.c_str(), actor.size(), &cs);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, confirm_.c_str(), confirm_.size());
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  size_t Count(const std::string & id) {
    size_t n = 99;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_revision_count(catalog_, id.c_str(), id.size(), &n));
    return n;
  }

  /* An entity with one revision is cleared by reverting it. */
  void Clear(const std::string & id) {
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_revert(catalog_, id.c_str(), id.size(), NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
  }

  /* The title in a view, or "<none>" when the view has no such entity. */
  std::string Title(int view, const std::string & id) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t count = 0;
    GDEFCORE_Result rc = gdefcore_entity_values(catalog_, NULL, view, id.c_str(),
        id.size(), "en", 2, "title", 5, &texts, &lens, &count);
    if (rc != GDEFCORE_OK) {
      return rc == GDEFCORE_ERR_INVALID ? "<none>" : "<error>";
    }
    std::string out(texts[0], lens[0]);
    gdefcore_values_free(catalog_, texts, lens, count);
    return out;
  }

  std::string Actor(const std::string & id) {
    char * actor = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_actor(catalog_, id.c_str(), id.size(), &actor, &n));
    std::string out = actor == NULL ? "<none>" : std::string(actor, n);
    gdefcore_text_free(catalog_, actor);
    return out;
  }

  std::string Creator(const std::string & id) {
    char * creator = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_creator(catalog_, id.c_str(), id.size(), &creator, &n));
    std::string out = creator == NULL ? "<none>" : std::string(creator, n);
    gdefcore_text_free(catalog_, creator);
    return out;
  }

  bool Published(const std::string & id) {
    int state = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_state(catalog_, id.c_str(), id.size(), &state));
    return state == GDEFCORE_STATE_PUBLISHED;
  }

  /* The current revision's sequence, 0 when there is none. */
  uint64_t Current(const std::string & id) {
    int has = 0;
    uint64_t seq = 99;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_current_revision(catalog_, id.c_str(), id.size(), &has,
            &seq));
    EXPECT_EQ(has ? 1 : 0, seq != 0 ? 1 : 0);
    return seq;
  }

  uint64_t Head(const std::string & id) {
    uint64_t seq = 99;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_revision(catalog_, id.c_str(), id.size(), &seq));
    return seq;
  }

  uint64_t Version(const std::string & id) {
    uint64_t v = 99;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_version(catalog_, id.c_str(), id.size(), &v));
    return v;
  }

  /* What the port's entity record says: "" when there is none. */
  struct Port {
    bool exists = false;
    std::string creator;
    uint64_t revision = 0;
    int published = -1;
    int deleted = -1;
  };
  Port PortEntity(const std::string & id) {
    Port out;
    GDEFSTOR_Entity * e = NULL;
    if (gdefstor_entity_get(store_, kTenant, 1, id.c_str(), id.size(), &e) !=
        GDEFSTOR_OK) {
      return out;
    }
    GDEFSTOR_EntityInfo info;
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_entity_info(e, &info));
    out.exists = true;
    out.creator.assign(info.creator, info.creator_len);
    out.revision = info.revision;
    out.published = info.published;
    out.deleted = info.deleted;
    gdefstor_entity_free(e);
    return out;
  }

  /* The base revision of the port's draft of @p id, or -1 for none. */
  int64_t DraftBase(const std::string & id) {
    GDEFSTOR_Draft * d = NULL;
    if (gdefstor_draft_get(store_, kTenant, 1, id.c_str(), id.size(), &d) !=
        GDEFSTOR_OK) {
      return -1;
    }
    GDEFSTOR_DraftInfo info;
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_draft_info(d, &info));
    gdefstor_draft_free(d);
    return (int64_t)info.base_revision;
  }

  /* Whether @p id is in a query of its type's entities that are something now. */
  bool Listed(const std::string & id) {
    GDEFSTOR_Query q;
    char ** ids = NULL;
    size_t n = 0;
    bool found = false;
    memset(&q, 0, sizeof q);
    q.size = sizeof q;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_query_current(catalog_, "site.note", 9, &q, &ids, &n,
            NULL));
    for (size_t i = 0; i < n; i++) {
      found = found || id == ids[i];
    }
    gdefcore_ids_free(catalog_, ids, n);
    return found;
  }

  /* Save title and tags; the revision the save wrote. */
  uint64_t SaveTagged(const std::string & id, const std::string & title,
      const std::vector<std::string> & tags) {
    GDEFCORE_Changeset * cs = Prepare(alice_);
    const char * t[1] = {title.c_str()};
    size_t tl[1] = {title.size()};
    std::vector<const char *> g;
    std::vector<size_t> gl;
    for (const std::string & x : tags) {
      g.push_back(x.c_str());
      gl.push_back(x.size());
    }
    GDEFCORE_Value values[2];
    memset(values, 0, sizeof values);
    values[0].size = sizeof values[0];
    values[0].field = "title";
    values[0].field_len = 5;
    values[0].texts = t;
    values[0].text_lens = tl;
    values[0].count = 1;
    values[1].size = sizeof values[1];
    values[1].field = "tags";
    values[1].field_len = 4;
    values[1].texts = g.data();
    values[1].text_lens = gl.data();
    values[1].count = g.size();
    uint64_t written = 99;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_save(cs, id.c_str(), id.size(), "en", 2, values, 2));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_changeset_revision(cs, id.c_str(), id.size(), &written));
    gdefcore_changeset_destroy(cs);
    return written;
  }
};

}  // namespace

TEST_F(Revisions, CreateReservesTheIdWithADraft) {
  std::string id = Create();
  /* The id is held by an empty draft; there is no port entity yet. */
  EXPECT_FALSE(PortEntity(id).exists);
  EXPECT_EQ(0, DraftBase(id));
  int state = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_state(catalog_, id.c_str(), id.size(), &state));
  EXPECT_EQ(GDEFCORE_STATE_DRAFT, state);
  EXPECT_EQ(0u, Current(id));
  EXPECT_EQ(0u, Head(id));
  EXPECT_EQ(0u, Version(id));
  EXPECT_EQ("<none>", Creator(id));
  EXPECT_EQ("<none>", Actor(id));
  EXPECT_EQ("<none>", Title(GDEFCORE_VIEW_CURRENT, id));
  EXPECT_EQ("<none>", Title(GDEFCORE_VIEW_PUBLISHED, id));
  EXPECT_EQ("<none>", Title(GDEFCORE_VIEW_DRAFT, id));
  EXPECT_FALSE(Listed(id));
  /* Control: the first save makes the entity, and the reservation is gone. */
  Save(alice_, id, "x");
  Port p = PortEntity(id);
  EXPECT_TRUE(p.exists);
  EXPECT_EQ(alice_, p.creator);
  EXPECT_EQ(1u, p.revision);
  EXPECT_EQ(1, p.published);
  EXPECT_EQ(-1, DraftBase(id));
  EXPECT_TRUE(Listed(id));
}

TEST_F(Revisions, TheFirstSaveWithoutPublishingWritesTheFirstRevision) {
  std::string id = Create();
  Draft(alice_, id, "first");
  Port p = PortEntity(id);
  EXPECT_TRUE(p.exists);
  EXPECT_EQ(alice_, p.creator);
  EXPECT_EQ(1u, p.revision);
  EXPECT_EQ(0, p.published);
  EXPECT_EQ(-1, DraftBase(id));    /* drafts are for published content only */
  EXPECT_EQ(1u, Count(id));
  EXPECT_EQ(1u, Version(id));
  EXPECT_EQ(alice_, Creator(id));
  EXPECT_EQ(alice_, Actor(id));
  EXPECT_EQ("first", Title(GDEFCORE_VIEW_DRAFT, id));
  EXPECT_EQ("first", Title(GDEFCORE_VIEW_CURRENT, id));
  EXPECT_EQ("<none>", Title(GDEFCORE_VIEW_PUBLISHED, id));
  EXPECT_TRUE(Listed(id));
  /* A second save is the next revision, still with no draft. */
  Draft(bob_, id, "second");
  EXPECT_EQ(2u, Head(id));
  EXPECT_EQ(-1, DraftBase(id));
  EXPECT_FALSE(Published(id));
  EXPECT_EQ(bob_, Actor(id));
  EXPECT_EQ(alice_, Creator(id));
  /* Publishing writes no revision: there is no draft to apply. */
  Publish(carol_, id);
  EXPECT_TRUE(Published(id));
  EXPECT_EQ(2u, Head(id));
  EXPECT_EQ("second", Title(GDEFCORE_VIEW_PUBLISHED, id));
  /* control: once published, the same save is a draft */
  Draft(alice_, id, "third");
  EXPECT_EQ(2u, Head(id));
  EXPECT_EQ(2, DraftBase(id));
}

TEST_F(Revisions, ASaveWithoutPublishingOfAnUnpublishedRecordIsARevision) {
  /* Unpublished since, and cleared since: neither has a draft. */
  std::string id = Create();
  Save(alice_, id, "one");
  ASSERT_EQ(GDEFCORE_OK, Unpublish("", id));
  Draft(bob_, id, "two");
  EXPECT_EQ(2u, Head(id));
  EXPECT_EQ(-1, DraftBase(id));
  EXPECT_FALSE(Published(id));
  std::string gone = Create();
  Save(alice_, gone, "one");
  Clear(gone);
  ASSERT_EQ(1, PortEntity(gone).deleted);
  Draft(bob_, gone, "back");
  EXPECT_EQ(0, PortEntity(gone).deleted);
  EXPECT_FALSE(Published(gone));
  EXPECT_EQ(2u, Head(gone));
  EXPECT_EQ(-1, DraftBase(gone));
  EXPECT_EQ("back", Title(GDEFCORE_VIEW_CURRENT, gone));
}

TEST_F(Revisions, RequiredFieldsAreAskedAtPublishNotAtSave) {
  std::string id = Create();
  GDEFCORE_Value none;
  memset(&none, 0, sizeof none);
  none.size = sizeof none;
  none.field = "title";
  none.field_len = 5;
  /* A save that publishes asks for it. */
  GDEFCORE_Changeset * cs = Prepare(alice_);
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_entity_save(cs, id.c_str(), id.size(), "en", 2, &none, 1));
  size_t n = 0;
  const char * why = gdefcore_changeset_refusal(cs, &n);
  ASSERT_NE(nullptr, why);
  EXPECT_NE(std::string::npos, std::string(why, n).find("title"));
  gdefcore_changeset_destroy(cs);
  /* A save without publishing does not, and a record holding nothing is a
   * revision. */
  cs = Prepare(alice_);
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_save_draft(cs, id.c_str(), id.size(), "en", 2, &none, 1));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
  gdefcore_changeset_destroy(cs);
  EXPECT_EQ(1u, Head(id));
  EXPECT_EQ(1u, Count(id));
  EXPECT_FALSE(Published(id));
  /* Publishing it is refused, naming the field, and nothing changes. */
  uint64_t version = Version(id);
  cs = Prepare(alice_);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_publish(cs, id.c_str(), id.size()));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_changeset_apply(cs, NULL, 0));
  why = gdefcore_changeset_refusal(cs, &n);
  ASSERT_NE(nullptr, why);
  EXPECT_NE(std::string::npos,
      std::string(why, n).find("title: required, and a published record"));
  gdefcore_changeset_destroy(cs);
  EXPECT_FALSE(Published(id));
  EXPECT_EQ(version, Version(id));
  /* control: with the field, it publishes */
  Draft(alice_, id, "now");
  Publish("", id);
  EXPECT_TRUE(Published(id));
  /* A draft of a published record may leave it out, and is refused at
   * publish. */
  cs = Prepare(alice_);
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_save_draft(cs, id.c_str(), id.size(), "en", 2, &none, 1));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
  gdefcore_changeset_destroy(cs);
  cs = Prepare(alice_);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_publish(cs, id.c_str(), id.size()));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_changeset_apply(cs, NULL, 0));
  gdefcore_changeset_destroy(cs);
  EXPECT_EQ("now", Title(GDEFCORE_VIEW_PUBLISHED, id));
  EXPECT_EQ(2, DraftBase(id));
  /* A revert that would leave a published record without it is refused. */
  Draft(alice_, id, "now");
  Publish("", id);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, RevertTo("", id, 1));
  EXPECT_EQ("now", Title(GDEFCORE_VIEW_PUBLISHED, id));
}

TEST_F(Revisions, ASaveOfNothingRoundTripsThroughAPatch) {
  std::string id = Create();
  GDEFCORE_Changeset * cs = Prepare(alice_);
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_save_draft(cs, id.c_str(), id.size(), "en", 2, NULL, 0));
  GDEFCORE_Patch * files = NULL;
  size_t count = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_serialize(cs, &files, &count));
  gdefcore_changeset_destroy(cs);
  GDEFCORE_Changeset * parsed = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_parse(catalog_, files, count, NULL, &parsed));
  gdefcore_patch_free(catalog_, files, count);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(parsed, NULL, 0));
  gdefcore_changeset_destroy(parsed);
  EXPECT_EQ(1u, Count(id));
  EXPECT_FALSE(Published(id));
}

TEST_F(Revisions, AnUnpublishMakesACurrentDraftTheContent) {
  std::string id = Create();
  Save(alice_, id, "one");
  Draft(bob_, id, "drafted");
  GDEFCORE_Changeset * cs = Prepare(carol_);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_unpublish(cs, id.c_str(), id.size()));
  /* what is staged is what will be written, so the diff shows it */
  char * diff = NULL;
  size_t diff_len = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_diff(cs, &diff, &diff_len));
  EXPECT_NE(std::string::npos, std::string(diff, diff_len).find("drafted"));
  gdefcore_text_free(catalog_, diff);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
  EXPECT_EQ(nullptr, gdefcore_changeset_draft_dropped(cs, NULL));
  uint64_t written = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_revision(cs, id.c_str(), id.size(), &written));
  EXPECT_EQ(2u, written);
  gdefcore_changeset_destroy(cs);
  EXPECT_FALSE(Published(id));
  EXPECT_EQ(-1, DraftBase(id));
  EXPECT_EQ(2u, Count(id));
  EXPECT_EQ("drafted", Title(GDEFCORE_VIEW_CURRENT, id));
  EXPECT_EQ(bob_, Actor(id));   /* the draft's author, not the unpublisher */
  /* A draft that says what the content says writes nothing. */
  std::string same = Create();
  Save(alice_, same, "one");
  Draft(bob_, same, "one");
  ASSERT_EQ(GDEFCORE_OK, Unpublish("", same));
  EXPECT_EQ(1u, Count(same));
  EXPECT_EQ(-1, DraftBase(same));
}

TEST_F(Revisions, AnUnpublishKeepsAStaleDraftInTheHistory) {
  std::string id = Create();
  Save(alice_, id, "one");
  Save(alice_, id, "two");
  Draft(bob_, id, "drafted");
  ASSERT_EQ(GDEFCORE_OK, RevertTo(alice_, id, 1));
  ASSERT_EQ(3u, Head(id));
  ASSERT_EQ(GDEFCORE_OK, Unpublish(carol_, id));
  EXPECT_FALSE(Published(id));
  EXPECT_EQ(-1, DraftBase(id));
  EXPECT_EQ("one", Title(GDEFCORE_VIEW_CURRENT, id));
  ASSERT_EQ(5u, Head(id));
  /* revision 4 is the draft */
  ASSERT_EQ(GDEFCORE_OK, RevertTo("", id, 4));
  EXPECT_EQ("drafted", Title(GDEFCORE_VIEW_CURRENT, id));
}

TEST_F(Revisions, AnUnpublishRebasedOntoALaterDraftMakesItTheContent) {
  std::string id = Create();
  Save(alice_, id, "one");
  GDEFCORE_Changeset * cs = Prepare(carol_);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_unpublish(cs, id.c_str(), id.size()));
  Draft(bob_, id, "drafted");
  EXPECT_NE(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
  EXPECT_TRUE(Published(id));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_rebase(cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
  EXPECT_EQ(nullptr, gdefcore_changeset_draft_dropped(cs, NULL));
  gdefcore_changeset_destroy(cs);
  EXPECT_FALSE(Published(id));
  EXPECT_EQ(-1, DraftBase(id));
  EXPECT_EQ(2u, Head(id));
  EXPECT_EQ("drafted", Title(GDEFCORE_VIEW_CURRENT, id));
  EXPECT_EQ(bob_, Actor(id));
}

/* What is in force is vetted, so a configuration's draft never becomes the
 * current values on the way to being unpublished. */
TEST_F(Revisions, AnUnpublishKeepsAConfigurationDraftInTheHistoryOnly) {
  GDEFCORE_Field field;
  memset(&field, 0, sizeof field);
  field.size = sizeof field;
  field.name = "title";
  field.name_len = 5;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_type_define(catalog_, "site.banner", 11, GDEFCORE_TYPE_CONFIG,
          &field, 1));
  char made[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_create(catalog_, "site.banner", 11, made, NULL));
  std::string id(made);
  confirm_ = "site.banner";
  Save(alice_, id, "one");
  Draft(bob_, id, "drafted");
  ASSERT_EQ(GDEFCORE_OK, Unpublish(carol_, id));
  EXPECT_FALSE(Published(id));
  EXPECT_EQ(-1, DraftBase(id));
  EXPECT_EQ("one", Title(GDEFCORE_VIEW_CURRENT, id));
  ASSERT_EQ(3u, Head(id));
  ASSERT_EQ(GDEFCORE_OK, RevertTo("", id, 2));
  EXPECT_EQ("drafted", Title(GDEFCORE_VIEW_CURRENT, id));
}

TEST_F(Revisions, ASaveThatClearsASingleFieldRoundTripsThroughAPatch) {
  GDEFCORE_Field fields[2];
  memset(fields, 0, sizeof fields);
  fields[0].size = sizeof fields[0];
  fields[0].name = "title";
  fields[0].name_len = 5;
  fields[0].required = 1;
  fields[1].size = sizeof fields[1];
  fields[1].name = "sub";
  fields[1].name_len = 3;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_type_define(catalog_, "site.card", 9, GDEFCORE_TYPE_CONTENT,
          fields, 2));
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_create(catalog_, "site.card", 9, id, NULL));
  const char * text = "kept";
  size_t len = 4;
  GDEFCORE_Value values[2];
  memset(values, 0, sizeof values);
  values[0].size = sizeof values[0];
  values[0].field = "title";
  values[0].field_len = 5;
  values[0].texts = &text;
  values[0].text_lens = &len;
  values[0].count = 1;
  values[1] = values[0];
  values[1].field = "sub";
  values[1].field_len = 3;
  GDEFCORE_Changeset * cs = Prepare(alice_);
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_save(cs, id, GDEFCORE_PUBLIC_ID_LEN, "en", 2, values, 2));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
  gdefcore_changeset_destroy(cs);
  auto held = [&]() {
    GDEFCORE_Field_Values read;
    memset(&read, 0, sizeof read);
    read.size = sizeof read;
    read.field = "sub";
    read.field_len = 3;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_values_many(catalog_, NULL, GDEFCORE_VIEW_CURRENT, id,
            GDEFCORE_PUBLIC_ID_LEN, "en", 2, &read, 1));
    size_t count = read.count;
    gdefcore_values_free(catalog_, read.texts, read.lens, read.count);
    return count;
  };
  ASSERT_EQ(1u, held());
  values[1].count = 0;
  cs = Prepare(alice_);
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_save(cs, id, GDEFCORE_PUBLIC_ID_LEN, "en", 2, &values[1], 1));
  GDEFCORE_Patch * files = NULL;
  size_t count = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_serialize(cs, &files, &count));
  gdefcore_changeset_destroy(cs);
  GDEFCORE_Changeset * parsed = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_parse(catalog_, files, count, NULL, &parsed));
  gdefcore_patch_free(catalog_, files, count);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(parsed, NULL, 0));
  gdefcore_changeset_destroy(parsed);
  EXPECT_EQ(0u, held());
  EXPECT_EQ(2u, Head(id));
}

TEST_F(Revisions, AnUnpublishDropsADraftThatDoesNotFitAndSaysSo) {
  std::string id = Create();
  SaveTagged(id, "one", {"t"});
  {
    GDEFCORE_Changeset * cs = Prepare(bob_);
    const char * tag = "drafted";
    size_t len = 7;
    GDEFCORE_Value value;
    memset(&value, 0, sizeof value);
    value.size = sizeof value;
    value.field = "tags";
    value.field_len = 4;
    value.texts = &tag;
    value.text_lens = &len;
    value.count = 1;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_save_draft(cs, id.c_str(), id.size(), "en", 2, &value,
            1));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
  }
  /* the type loses its tags, so the draft's change of them cannot be written */
  GDEFCORE_Field fields[1];
  memset(fields, 0, sizeof fields);
  fields[0].size = sizeof fields[0];
  fields[0].name = "title";
  fields[0].name_len = 5;
  fields[0].required = 1;
  {
    GDEFCORE_Changeset * cs = Prepare(alice_);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_define(cs, "site.note", 9,
        GDEFCORE_TYPE_CONTENT, fields, 1));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "site.note", 9));
    gdefcore_changeset_destroy(cs);
  }
  uint64_t head = Head(id);
  GDEFCORE_Changeset * cs = Prepare("");
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_unpublish(cs, id.c_str(), id.size()));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
  size_t n = 0;
  const char * dropped = gdefcore_changeset_draft_dropped(cs, &n);
  ASSERT_NE(nullptr, dropped);
  EXPECT_EQ(id + "\n", std::string(dropped, n));
  gdefcore_changeset_destroy(cs);
  EXPECT_FALSE(Published(id));
  EXPECT_EQ(-1, DraftBase(id));
  EXPECT_EQ(head, Head(id));
}

/* Running out of memory anywhere in an unpublish leaves the draft. */
TEST_F(Revisions, AnUnpublishThatFailsKeepsTheDraft) {
  FailNth fail;
  GDEFCORE_Catalog * other = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_catalog_open(store_, (const uint8_t *)kTenant, 1, NULL,
          &fail.alloc, &other));
  std::string id = Create();
  Save(alice_, id, "one");
  Draft(bob_, id, "drafted");
  int failed = 0;
  for (long target = 1; target < 20000; target++) {
    fail.armed = true;
    fail.target = target;
    fail.seen = 0;
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Result rc = gdefcore_changeset_prepare(other, NULL, 0, &cs);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_entity_unpublish(cs, id.c_str(), id.size());
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, NULL, 0);
    }
    fail.armed = false;
    gdefcore_changeset_destroy(cs);
    if (rc == GDEFCORE_OK) {
      break;
    }
    failed++;
    ASSERT_EQ(1, DraftBase(id)) << "allocation " << target;
    ASSERT_TRUE(Published(id)) << "allocation " << target;
  }
  EXPECT_GT(failed, 0);
  EXPECT_FALSE(Published(id));
  EXPECT_EQ("drafted", Title(GDEFCORE_VIEW_CURRENT, id));
  gdefcore_catalog_destroy(other);
}

TEST_F(Revisions, ADraftIsNeverARevision) {
  std::string id = Create();
  Save(alice_, id, "first");
  uint64_t version = Version(id);
  Draft(bob_, id, "second");
  EXPECT_EQ(1u, Head(id));
  EXPECT_EQ(1u, Count(id));
  EXPECT_EQ(1, DraftBase(id));
  EXPECT_EQ("first", Title(GDEFCORE_VIEW_CURRENT, id));
  EXPECT_EQ("first", Title(GDEFCORE_VIEW_PUBLISHED, id));
  EXPECT_EQ("second", Title(GDEFCORE_VIEW_DRAFT, id));
  EXPECT_EQ(alice_, Actor(id));
  EXPECT_EQ(version + 1, Version(id));
  /* A second draft builds on the first and replaces it. */
  Draft(carol_, id, "third");
  EXPECT_EQ(1u, Count(id));
  EXPECT_EQ(1, DraftBase(id));
  EXPECT_EQ("third", Title(GDEFCORE_VIEW_DRAFT, id));
  /* control: a publish is what makes it a revision, by the draft's last
   * author */
  Publish(alice_, id);
  EXPECT_EQ(2u, Head(id));
  EXPECT_EQ("third", Title(GDEFCORE_VIEW_PUBLISHED, id));
  EXPECT_EQ(carol_, Actor(id));
}

TEST_F(Revisions, SaveIsSaveAndPublish) {
  std::string id = Create();
  Save(alice_, id, "hello");
  EXPECT_TRUE(Published(id));
  EXPECT_EQ(1u, Current(id));
  EXPECT_EQ("hello", Title(GDEFCORE_VIEW_PUBLISHED, id));
  EXPECT_EQ("hello", Title(GDEFCORE_VIEW_CURRENT, id));
  /* a save of an unpublished entity publishes it */
  ASSERT_EQ(GDEFCORE_OK, Unpublish("", id));
  EXPECT_FALSE(Published(id));
  Save(bob_, id, "s");
  EXPECT_TRUE(Published(id));
  EXPECT_EQ(2u, Current(id));
  /* a save on top of a draft saves the working copy and consumes it */
  std::string other = Create();
  Save(alice_, other, "a");
  Draft(alice_, other, "d");
  Save(bob_, other, "s");
  EXPECT_TRUE(Published(other));
  EXPECT_EQ(2u, Head(other));
  EXPECT_EQ(-1, DraftBase(other));
  EXPECT_EQ("s", Title(GDEFCORE_VIEW_DRAFT, other));
  EXPECT_EQ(alice_, Creator(other));
}

TEST_F(Revisions, PublishAppliesTheDraftAsOneRevision) {
  std::string id = Create();
  Save(alice_, id, "one");
  ASSERT_EQ(GDEFCORE_OK, Unpublish("", id));
  Draft(alice_, id, "two");
  EXPECT_FALSE(Published(id));
  uint64_t before = Version(id);
  Publish(bob_, id);
  EXPECT_TRUE(Published(id));
  EXPECT_EQ(2u, Head(id));
  EXPECT_EQ(2u, Count(id));
  EXPECT_EQ(-1, DraftBase(id));
  EXPECT_EQ("two", Title(GDEFCORE_VIEW_PUBLISHED, id));
  EXPECT_EQ(before + 1, Version(id));
  /* control: with no draft, a publish only sets the flag */
  ASSERT_EQ(GDEFCORE_OK, Unpublish("", id));
  Publish(bob_, id);
  EXPECT_TRUE(Published(id));
  EXPECT_EQ(2u, Head(id));
}

TEST_F(Revisions, ADraftOnAMovedHeadIsRefused) {
  /* A save consumes a draft, so the head moves past one by a revert (or by
   * another writer between the draft and its publish). */
  std::string id = Create();
  Save(alice_, id, "one");
  Save(alice_, id, "two");
  Draft(alice_, id, "draft of two");
  ASSERT_EQ(GDEFCORE_OK, RevertTo(bob_, id, 1));
  ASSERT_EQ(3u, Head(id));
  ASSERT_EQ(2, DraftBase(id));
  GDEFCORE_Changeset * cs = Prepare(carol_);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_publish(cs, id.c_str(), id.size()));
  EXPECT_NE(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
  gdefcore_changeset_destroy(cs);
  /* nothing was written, and the draft is still there to be looked at */
  EXPECT_EQ(3u, Head(id));
  EXPECT_EQ("one", Title(GDEFCORE_VIEW_CURRENT, id));
  EXPECT_EQ(2, DraftBase(id));
  /* control: a draft made on the head it is applied on publishes */
  std::string other = Create();
  Save(alice_, other, "one");
  Draft(alice_, other, "draft of one");
  Publish(carol_, other);
  EXPECT_EQ(2u, Head(other));
  EXPECT_EQ("draft of one", Title(GDEFCORE_VIEW_PUBLISHED, other));
}

TEST_F(Revisions, ANoOpSaveWritesNoRevisionAndSaysSo) {
  std::string id = Create();
  EXPECT_EQ(1u, SaveTagged(id, "t", {"a", "b"}));
  uint64_t version = Version(id);
  /* the same values: nothing is written, and the changeset says 0 */
  EXPECT_EQ(0u, SaveTagged(id, "t", {"a", "b"}));
  EXPECT_EQ(1u, Head(id));
  EXPECT_EQ(1u, Count(id));
  EXPECT_EQ(version, Version(id));
  /* control: one value changed is one revision */
  EXPECT_EQ(2u, SaveTagged(id, "t", {"a", "c"}));
  EXPECT_EQ(2u, Head(id));
}

TEST_F(Revisions, TheVersionMovesWhereTheRevisionDoesNot) {
  /* Defect 1.5.2: publish and clear do not move the revision number, which
   * can()'s memo and the render read set were keyed on. Neither does a
   * draft. */
  std::string id = Create();
  EXPECT_EQ(0u, Version(id));
  Draft(alice_, id, "a");
  EXPECT_EQ(1u, Version(id));
  EXPECT_EQ(1u, Head(id));
  Publish("", id);
  EXPECT_EQ(2u, Version(id));
  EXPECT_EQ(1u, Head(id));
  Save(alice_, id, "b");
  EXPECT_EQ(3u, Version(id));
  EXPECT_EQ(2u, Head(id));
  Draft(alice_, id, "c");
  EXPECT_EQ(4u, Version(id));
  EXPECT_EQ(2u, Head(id));
  ASSERT_EQ(GDEFCORE_OK, Unpublish("", id));
  EXPECT_EQ(5u, Version(id));
  EXPECT_EQ(3u, Head(id));             /* the draft became the content */
  std::string one = Create();
  Save(alice_, one, "x");
  uint64_t before = Version(one);
  Clear(one);
  EXPECT_EQ(before + 1, Version(one));
  EXPECT_EQ(1u, Head(one));
}

TEST_F(Revisions, ClearUnpublishesDeletesAndDropsTheDraft) {
  std::string id = Create();
  Save(alice_, id, "x");
  Draft(bob_, id, "y");
  ASSERT_TRUE(Published(id));
  Clear(id);
  EXPECT_FALSE(Published(id));
  EXPECT_EQ(0u, Current(id));
  EXPECT_EQ("<none>", Title(GDEFCORE_VIEW_PUBLISHED, id));
  EXPECT_EQ("<none>", Title(GDEFCORE_VIEW_CURRENT, id));
  EXPECT_EQ("<none>", Title(GDEFCORE_VIEW_DRAFT, id));
  EXPECT_EQ(-1, DraftBase(id));
  EXPECT_FALSE(Listed(id));
  Port p = PortEntity(id);
  EXPECT_EQ(1, p.deleted);
  EXPECT_EQ(0, p.published);
  /* the identity and the history stay */
  EXPECT_EQ(alice_, Creator(id));
  EXPECT_EQ(1u, Head(id));
  EXPECT_EQ(1u, Count(id));
  /* control: a revert to its revision brings it back, still unpublished.
   * The clear removed no content (it is a soft delete), so the content is
   * already that revision's and no revision is written. */
  ASSERT_EQ(GDEFCORE_OK, RevertTo("", id, 1));
  EXPECT_EQ(0, PortEntity(id).deleted);
  EXPECT_FALSE(Published(id));
  EXPECT_EQ("x", Title(GDEFCORE_VIEW_CURRENT, id));
  EXPECT_EQ(1u, Head(id));
  EXPECT_TRUE(Listed(id));
}

TEST_F(Revisions, TheCreatorIsSetOnce) {
  std::string id = Create();
  EXPECT_EQ("<none>", Creator(id));
  Draft(alice_, id, "a");
  EXPECT_EQ(alice_, Creator(id));
  Save(bob_, id, "b");
  Draft(carol_, id, "c");
  Publish(carol_, id);
  EXPECT_EQ(alice_, Creator(id));
  EXPECT_EQ(carol_, Actor(id));
  /* not even after a clear and a new save by someone else */
  std::string one = Create();
  Save(alice_, one, "x");
  Clear(one);
  Save(bob_, one, "y");
  EXPECT_EQ(alice_, Creator(one));
  EXPECT_EQ(bob_, Actor(one));
  /* control: an entity made with no actor never gets a creator, and a later
   * actor does not become its creator. */
  std::string anon = Create();
  Save("", anon, "x");
  EXPECT_EQ("<none>", Creator(anon));
  Save(bob_, anon, "y");
  EXPECT_EQ("<none>", Creator(anon));
  EXPECT_EQ(bob_, Actor(anon));
}

TEST_F(Revisions, TheRecordSurvivesASnapshotRoundTrip) {
  std::string id = Create();
  Draft(alice_, id, "first");
  Save(bob_, id, "second");
  Draft(carol_, id, "third");
  std::string other = Create();
  Draft(alice_, other, "only");
  std::string reserved = Create();
  uint8_t * bytes = NULL;
  size_t len = 0;
  ASSERT_EQ(GDEFSTOR_OK,
      gdefstor_snapshot_export(store_, kTenant, 1, NULL, &bytes, &len));
  GDEFSTOR_Store * copy = NULL;
  ASSERT_EQ(GDEFSMEMORY_OK, gdefsmemory_store_create(NULL, NULL, &copy));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_import(copy, kTenant, 1, bytes, len, NULL));
  GDEFCORE_Catalog * cat2 = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_catalog_open(copy, (const uint8_t *)kTenant, 1, NULL, NULL, &cat2));
  for (const std::string & e : {id, other, reserved}) {
    int s1 = 0, s2 = 0, h1 = 0, h2 = 0;
    uint64_t a1 = 0, a2 = 0, v1 = 0, v2 = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_state(catalog_, e.c_str(), e.size(), &s1));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_state(cat2, e.c_str(), e.size(), &s2));
    EXPECT_EQ(s1, s2);
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_current_revision(catalog_, e.c_str(), e.size(), &h1, &a1));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_current_revision(cat2, e.c_str(), e.size(), &h2, &a2));
    EXPECT_EQ(h1, h2);
    EXPECT_EQ(a1, a2);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_version(catalog_, e.c_str(), e.size(), &v1));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_version(cat2, e.c_str(), e.size(), &v2));
    EXPECT_EQ(v1, v2);
    char * c1 = NULL;
    char * c2 = NULL;
    size_t n1 = 0, n2 = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_creator(catalog_, e.c_str(), e.size(), &c1, &n1));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_creator(cat2, e.c_str(), e.size(), &c2, &n2));
    EXPECT_EQ(c1 == NULL, c2 == NULL);
    if (c1 != NULL && c2 != NULL) {
      EXPECT_EQ(std::string(c1, n1), std::string(c2, n2));
    }
    gdefcore_text_free(catalog_, c1);
    gdefcore_text_free(cat2, c2);
    /* the draft comes back too */
    for (int view : {GDEFCORE_VIEW_DRAFT, GDEFCORE_VIEW_CURRENT}) {
      char ** t1 = NULL;
      char ** t2 = NULL;
      size_t * l1 = NULL;
      size_t * l2 = NULL;
      size_t k1 = 0, k2 = 0;
      GDEFCORE_Result r1 = gdefcore_entity_values(catalog_, NULL, view, e.c_str(),
          e.size(), "en", 2, "title", 5, &t1, &l1, &k1);
      GDEFCORE_Result r2 = gdefcore_entity_values(cat2, NULL, view, e.c_str(),
          e.size(), "en", 2, "title", 5, &t2, &l2, &k2);
      EXPECT_EQ(r1, r2) << view;
      ASSERT_EQ(k1, k2) << view;
      for (size_t i = 0; i < k1; i++) {
        EXPECT_EQ(std::string(t1[i], l1[i]), std::string(t2[i], l2[i]));
      }
      gdefcore_values_free(catalog_, t1, l1, k1);
      gdefcore_values_free(cat2, t2, l2, k2);
    }
  }
  /* a reserved id is still reserved: a save makes it, with its type */
  {
    GDEFCORE_Changeset * cs = NULL;
    const char * texts[1] = {"made"};
    size_t lens[1] = {4};
    GDEFCORE_Value value;
    memset(&value, 0, sizeof value);
    value.size = sizeof value;
    value.field = "title";
    value.field_len = 5;
    value.texts = texts;
    value.text_lens = lens;
    value.count = 1;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(cat2, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_save(cs, reserved.c_str(), reserved.size(), "en", 2,
            &value, 1));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
  }
  gdefcore_catalog_destroy(cat2);
  gdefstor_store_destroy(copy);
  gdefstor_bytes_free(NULL, bytes);
}

TEST_F(Revisions, UnpublishClearsTheFlagAndNothingElse) {
  std::string id = Create();
  Save(alice_, id, "one");
  Save(bob_, id, "two");
  ASSERT_TRUE(Published(id));
  uint64_t version = Version(id);
  ASSERT_EQ(GDEFCORE_OK, Unpublish(carol_, id));
  EXPECT_FALSE(Published(id));
  /* the content, the history and the people stay */
  EXPECT_EQ(2u, Current(id));
  EXPECT_EQ(2u, Head(id));
  EXPECT_EQ(2u, Count(id));
  EXPECT_EQ(alice_, Creator(id));
  EXPECT_EQ(bob_, Actor(id));
  EXPECT_EQ("two", Title(GDEFCORE_VIEW_CURRENT, id));
  EXPECT_EQ("two", Title(GDEFCORE_VIEW_DRAFT, id));
  EXPECT_EQ(version + 1, Version(id));
  /* but readers no longer see it */
  EXPECT_EQ("<none>", Title(GDEFCORE_VIEW_PUBLISHED, id));
  /* control: publishing brings the same content back */
  Publish("", id);
  EXPECT_EQ("two", Title(GDEFCORE_VIEW_PUBLISHED, id));
  EXPECT_EQ(version + 2, Version(id));
}

TEST_F(Revisions, RevertToCopiesATargetAndKeepsTheFlag) {
  std::string id = Create();
  Save(alice_, id, "one");
  Save(bob_, id, "two");
  uint64_t version = Version(id);
  ASSERT_EQ(GDEFCORE_OK, RevertTo(carol_, id, 1));
  EXPECT_EQ(3u, Head(id));
  EXPECT_EQ(3u, Count(id));            /* a revert writes a revision */
  EXPECT_EQ(3u, Current(id));
  EXPECT_EQ("one", Title(GDEFCORE_VIEW_CURRENT, id));
  EXPECT_EQ("one", Title(GDEFCORE_VIEW_DRAFT, id));
  /* the copy is a new revision, so its author is the one who reverted */
  EXPECT_EQ(carol_, Actor(id));
  EXPECT_EQ(alice_, Creator(id));
  EXPECT_TRUE(Published(id));
  EXPECT_EQ(version + 1, Version(id));
  /* control: the flag is the revert's to leave alone, down as well as up */
  std::string down = Create();
  Save(alice_, down, "d1");
  Save(alice_, down, "d2");
  ASSERT_EQ(GDEFCORE_OK, Unpublish("", down));
  ASSERT_EQ(GDEFCORE_OK, RevertTo(bob_, down, 1));
  EXPECT_FALSE(Published(down));
  EXPECT_EQ(3u, Current(down));
  EXPECT_EQ("d1", Title(GDEFCORE_VIEW_CURRENT, down));
  /* a target that was not recorded, and an entity that has none */
  GDEFCORE_Changeset * cs = NULL;
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_changeset_revert_to(catalog_, id.c_str(), id.size(), 0, NULL, 0, &cs));
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_changeset_revert_to(catalog_, id.c_str(), id.size(), 9, NULL, 0, &cs));
  std::string none = Create();
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_changeset_revert_to(catalog_, none.c_str(), none.size(), 1, NULL, 0,
          &cs));
}

TEST_F(Revisions, TheLegacyRevertStepsBackFromTheNewest) {
  std::string id = Create();
  Save(alice_, id, "one");
  Save(bob_, id, "two");
  Save(carol_, id, "three");
  Clear(id);                           /* revision 4: a copy of 2 */
  EXPECT_EQ(4u, Head(id));
  EXPECT_EQ("two", Title(GDEFCORE_VIEW_CURRENT, id));
  Clear(id);                           /* revision 5: a copy of 3, one less than 4 */
  EXPECT_EQ(5u, Head(id));
  EXPECT_EQ("three", Title(GDEFCORE_VIEW_CURRENT, id));
  /* and it needs a revision to step back from */
  std::string none = Create();
  GDEFCORE_Changeset * cs = NULL;
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_changeset_revert(catalog_, none.c_str(), none.size(), NULL, 0, &cs));
}

TEST_F(Revisions, TheNewOperationsRoundTripThroughAPatch) {
  std::string id = Create();
  Save(alice_, id, "one");
  Save(bob_, id, "two");
  /* serialize -> parse -> apply gives what applying the original gives */
  for (int which = 0; which < 3; which++) {
    GDEFCORE_Changeset * cs = Prepare(carol_);
    const char * word = "unpublish";
    if (which == 0) {
      ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_unpublish(cs, id.c_str(), id.size()));
    } else if (which == 1) {
      word = "draft";
      const char * texts[1] = {"drafted"};
      size_t lens[1] = {7};
      GDEFCORE_Value value;
      memset(&value, 0, sizeof value);
      value.size = sizeof value;
      value.field = "title";
      value.field_len = 5;
      value.texts = texts;
      value.text_lens = lens;
      value.count = 1;
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_entity_save_draft(cs, id.c_str(), id.size(), "en", 2, &value, 1));
    } else {
      word = "revert";
      gdefcore_changeset_destroy(cs);
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_changeset_revert_to(catalog_, id.c_str(), id.size(), 1,
              carol_.c_str(), carol_.size(), &cs));
    }
    GDEFCORE_Patch * files = NULL;
    size_t count = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_serialize(cs, &files, &count));
    bool saw_op = false;
    bool saw_ver = false;
    for (size_t i = 0; i < count; i++) {
      std::string path(files[i].path, files[i].path_len);
      std::string bytes((const char *)files[i].bytes, files[i].len);
      if (path == "entity/" + id + "/op") {
        saw_op = bytes == word;
      }
      if (path == "entity/" + id + "/ver") {
        saw_ver = true;
      }
    }
    EXPECT_TRUE(saw_op) << word;
    EXPECT_TRUE(saw_ver) << word;
    GDEFCORE_Changeset * parsed = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_parse(catalog_, files, count, NULL, &parsed))
        << word;
    gdefcore_patch_free(catalog_, files, count);
    gdefcore_changeset_destroy(cs);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(parsed, NULL, 0)) << word;
    gdefcore_changeset_destroy(parsed);
    if (which == 0) {
      EXPECT_FALSE(Published(id));
      Publish("", id);
    } else if (which == 1) {
      EXPECT_EQ(2u, Head(id));
      EXPECT_EQ("drafted", Title(GDEFCORE_VIEW_DRAFT, id));
      EXPECT_EQ("two", Title(GDEFCORE_VIEW_CURRENT, id));
    } else {
      EXPECT_EQ(3u, Head(id));
      EXPECT_EQ(3u, Count(id));
      EXPECT_EQ("one", Title(GDEFCORE_VIEW_CURRENT, id));
    }
  }
}

TEST_F(Revisions, AStalePatchOfTheNewOperationsIsAConflict) {
  std::string id = Create();
  Save(alice_, id, "one");
  Save(bob_, id, "two");
  GDEFCORE_Changeset * cs = Prepare("");
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_unpublish(cs, id.c_str(), id.size()));
  GDEFCORE_Patch * files = NULL;
  size_t count = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_serialize(cs, &files, &count));
  gdefcore_changeset_destroy(cs);
  /* the same patch, as it would be if the entity's version were one behind:
   * the epoch is the patch's own (so the epoch check cannot be what refuses) */
  int edited = 0;
  for (size_t i = 0; i < count; i++) {
    std::string path(files[i].path, files[i].path_len);
    if (path == "entity/" + id + "/ver") {
      ASSERT_EQ(1u, files[i].len);
      files[i].bytes[0] = '1';
      edited++;
    }
  }
  ASSERT_EQ(1, edited);
  GDEFCORE_Changeset * parsed = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_parse(catalog_, files, count, NULL, &parsed));
  EXPECT_NE(GDEFCORE_OK, gdefcore_changeset_apply(parsed, NULL, 0));
  EXPECT_TRUE(Published(id));           /* nothing was written */
  /* control: rebased onto the entity as it is, the same changeset applies */
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_rebase(parsed));
  EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(parsed, NULL, 0));
  EXPECT_FALSE(Published(id));
  gdefcore_changeset_destroy(parsed);
  gdefcore_patch_free(catalog_, files, count);
}

TEST_F(Revisions, TheTouchedListNamesTheNewOperations) {
  std::string id = Create();
  Save(alice_, id, "one");
  Save(alice_, id, "two");
  const int want[3] = {GDEFCORE_TOUCH_UNPUBLISH, GDEFCORE_TOUCH_DRAFT,
      GDEFCORE_TOUCH_SAVE};
  for (int which = 0; which < 3; which++) {
    GDEFCORE_Changeset * cs = Prepare("");
    if (which == 0) {
      ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_unpublish(cs, id.c_str(), id.size()));
    } else if (which == 1) {
      const char * texts[1] = {"d"};
      size_t lens[1] = {1};
      GDEFCORE_Value value;
      memset(&value, 0, sizeof value);
      value.size = sizeof value;
      value.field = "title";
      value.field_len = 5;
      value.texts = texts;
      value.text_lens = lens;
      value.count = 1;
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_entity_save_draft(cs, id.c_str(), id.size(), "en", 2, &value, 1));
    } else {
      gdefcore_changeset_destroy(cs);
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_changeset_revert_to(catalog_, id.c_str(), id.size(), 1, NULL, 0, &cs));
    }
    EXPECT_EQ(1u, gdefcore_changeset_touched_count(cs));
    int op = 0;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_touched_at(cs, 0, NULL, NULL, NULL, NULL, &op));
    EXPECT_EQ(want[which], op);
    gdefcore_changeset_destroy(cs);
  }
}

/* ---- scheduled publish (story S6c) ------------------------------------- */

/* The scheduled-publish tests run with a permission system: the job asks its
 * scheduler's right to publish again when it runs, so every scheduler in
 * these tests is a principal that holds, or has lost, a grant. alice_, bob_
 * and carol_ are principals of the `publishers` role, which may publish any
 * note; an `editors` principal may publish a note only while it is not
 * published. */
class Schedule : public Revisions {
 protected:
  std::string editor_;

  std::string NewPrincipal(const char * role) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    EXPECT_EQ(GDEFCORE_OK, gdefcore_access_principal_create(catalog_, id));
    if (role != NULL) {
      EXPECT_EQ(GDEFCORE_OK, gdefcore_access_principal_add_role(catalog_, id,
          strlen(id), role, strlen(role)));
    }
    return std::string(id);
  }

  void SetUp() override {
    Revisions::SetUp();
    GDEFCORE_Permission perm;
    const char kLabel[] = "Publish notes";
    const char kDraftOnly[] = "(= state \"draft\")";
    memset(&perm, 0, sizeof perm);
    perm.size = sizeof perm;
    perm.label = kLabel;
    perm.label_len = sizeof kLabel - 1;
    perm.module_name = "site";
    perm.module_name_len = 4;
    perm.action = "publish";
    perm.action_len = 7;
    perm.condition = GDEFCORE_ACCESS_ANY;
    perm.type_name = "site.note";
    perm.type_name_len = 9;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_declare(catalog_, &perm));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_role_create(catalog_, "publishers", 10, NULL));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_grant(catalog_, "publishers", 10,
        kLabel, sizeof kLabel - 1, "core.role", 9));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_role_create(catalog_, "editors", 7, NULL));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_grant_when(catalog_, "editors", 7,
        kLabel, sizeof kLabel - 1, kDraftOnly, sizeof kDraftOnly - 1, "core.role",
        9));
    alice_ = NewPrincipal("publishers");
    bob_ = NewPrincipal("publishers");
    carol_ = NewPrincipal("publishers");
    editor_ = NewPrincipal("editors");
  }

  GDEFCORE_Result PublishNow(const std::string & actor, const std::string & id) {
    GDEFCORE_Changeset * cs = Prepare(actor);
    GDEFCORE_Result rc = gdefcore_entity_publish(cs, id.c_str(), id.size());
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, NULL, 0);
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  int State(const std::string & id, int64_t * at = NULL) {
    int state = -1;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_entity_schedule_state(catalog_, id.c_str(),
        id.size(), &state, at));
    return state;
  }

  size_t Run(int64_t now, size_t * ended = NULL) {
    size_t applied = 99;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_schedule_run(catalog_, now, 100, &applied, ended));
    return applied;
  }

  int Apply(const std::string & id, int64_t at, int64_t now) {
    int outcome = -1;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_schedule_apply(catalog_, id.c_str(),
        id.size(), at, now, &outcome));
    return outcome;
  }

  size_t Due(int64_t now) {
    GDEFCORE_ScheduleJob jobs[8];
    size_t n = 99;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_schedule_due(catalog_, now, jobs, 8, &n));
    return n;
  }

  void At(const std::string & actor, const std::string & id, int64_t at) {
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_schedule_publish(catalog_,
        actor.empty() ? NULL : actor.c_str(), actor.size(), id.c_str(),
        id.size(), at));
  }
};

/* A draft scheduled for T is applied by the runner at or after T, once: not
 * before T, not again, and a draft written after it ran is not published by
 * the job that already ran. The revision is the draft's author's. */
TEST_F(Schedule, ADraftScheduledForTIsAppliedAtOrAfterTOnce) {
  const int64_t kT = 1000000;
  std::string id = Create();
  Save(alice_, id, "first");
  Draft(bob_, id, "second");
  At(carol_, id, kT);
  int64_t at = 0;
  EXPECT_EQ(GDEFCORE_SCHEDULE_PENDING, State(id, &at));
  EXPECT_EQ(kT, at);
  /* Before T: the runner takes nothing, and an apply is refused as early. */
  EXPECT_EQ(0u, Due(kT - 1));
  EXPECT_EQ(0u, Run(kT - 1));
  EXPECT_EQ(GDEFCORE_SCHEDULE_EARLY, Apply(id, kT, kT - 1));
  EXPECT_EQ("first", Title(GDEFCORE_VIEW_PUBLISHED, id));
  EXPECT_EQ(1u, Count(id));
  EXPECT_EQ("second", Title(GDEFCORE_VIEW_DRAFT, id));
  /* At T. */
  EXPECT_EQ(1u, Due(kT));
  EXPECT_EQ(1u, Run(kT));
  EXPECT_EQ("second", Title(GDEFCORE_VIEW_PUBLISHED, id));
  EXPECT_EQ(2u, Count(id));
  EXPECT_EQ(bob_, Actor(id));
  EXPECT_EQ(GDEFCORE_SCHEDULE_DONE, State(id));
  /* Once: the job is gone, and the next draft waits for its own publish. */
  EXPECT_EQ(0u, Due(kT + 5000));
  EXPECT_EQ(0u, Run(kT + 5000));
  EXPECT_EQ(GDEFCORE_SCHEDULE_GONE, Apply(id, kT, kT + 5000));
  Draft(bob_, id, "third");
  EXPECT_EQ(0u, Run(kT + 9000));
  EXPECT_EQ(GDEFCORE_SCHEDULE_GONE, Apply(id, kT, kT + 9000));
  EXPECT_EQ(2u, Count(id));
  EXPECT_EQ("second", Title(GDEFCORE_VIEW_PUBLISHED, id));
  EXPECT_EQ("third", Title(GDEFCORE_VIEW_DRAFT, id));
  /* The control: a job at a later time publishes "third". */
  At(carol_, id, kT + 10000);
  EXPECT_EQ(1u, Run(kT + 10000));
  EXPECT_EQ("third", Title(GDEFCORE_VIEW_PUBLISHED, id));
}

/* A job listed by one runner and applied, or cancelled, before another runner
 * gets to it: the second finds it gone inside its own write and writes
 * nothing. */
TEST_F(Schedule, AJobGoneSinceItWasListedIsNotApplied) {
  const int64_t kT = 5000;
  std::string id = Create();
  Save(alice_, id, "first");
  Draft(bob_, id, "second");
  At(carol_, id, kT);
  GDEFCORE_ScheduleJob jobs[4];
  size_t n = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_schedule_due(catalog_, kT, jobs, 4, &n));
  ASSERT_EQ(1u, n);
  EXPECT_EQ(id, std::string(jobs[0].id));
  EXPECT_EQ(kT, jobs[0].at_ms);
  /* Cancelled after it was listed. */
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_unschedule(catalog_, id.c_str(), id.size()));
  EXPECT_EQ(GDEFCORE_SCHEDULE_NONE, State(id));
  EXPECT_EQ(GDEFCORE_SCHEDULE_GONE, Apply(id, jobs[0].at_ms, kT));
  EXPECT_EQ(1u, Count(id));
  EXPECT_EQ("first", Title(GDEFCORE_VIEW_PUBLISHED, id));
  /* Moved to another time after it was listed: the old listing is gone, the
   * new time is the one that applies. */
  At(carol_, id, kT);
  At(carol_, id, kT + 100);
  EXPECT_EQ(GDEFCORE_SCHEDULE_GONE, Apply(id, kT, kT + 200));
  EXPECT_EQ(1u, Count(id));
  EXPECT_EQ(GDEFCORE_SCHEDULE_DONE, Apply(id, kT + 100, kT + 200));
  EXPECT_EQ(2u, Count(id));
}

/* A moved head is a conflict when the job runs: the draft was made from a
 * revision a revert has since superseded. Nothing is written, the draft is
 * kept, the job ends and says so. */
TEST_F(Schedule, AScheduledPublishOnAMovedHeadIsAConflict) {
  const int64_t kT = 7000;
  std::string id = Create();
  Save(alice_, id, "first");
  Save(alice_, id, "second");
  Draft(bob_, id, "third");
  ASSERT_EQ(GDEFCORE_OK, RevertTo(alice_, id, 1));
  ASSERT_EQ(3u, Count(id));
  At(carol_, id, kT);
  size_t ended = 0;
  EXPECT_EQ(0u, Run(kT, &ended));
  EXPECT_EQ(1u, ended);
  EXPECT_EQ(GDEFCORE_SCHEDULE_CONFLICT, State(id));
  EXPECT_EQ(3u, Count(id));
  EXPECT_EQ("first", Title(GDEFCORE_VIEW_PUBLISHED, id));
  EXPECT_EQ("third", Title(GDEFCORE_VIEW_DRAFT, id));
  EXPECT_EQ(0u, Due(kT + 1000));
}

/* The draft is validated against its type as the type is when the job runs:
 * a field made required since is refused, the draft kept, the job ended. */
TEST_F(Schedule, AScheduledDraftIsValidatedWhenItIsApplied) {
  const int64_t kT = 9000;
  /* A draft that changed a field the type no longer has. Only the check of
   * the draft against its type can see this one: the store keeps a retired
   * field's data. */
  std::string retired = Create();
  Save(alice_, retired, "first");
  Draft(bob_, retired, "second");
  At(carol_, retired, kT - 1);
  {
    GDEFCORE_Field tags;
    memset(&tags, 0, sizeof tags);
    tags.size = sizeof tags;
    tags.name = "tags";
    tags.name_len = 4;
    tags.many = 1;
    GDEFCORE_Changeset * cs = Prepare(alice_);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_define(cs, "site.note", 9,
        GDEFCORE_TYPE_CONTENT, &tags, 1));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "site.note", 9));
    gdefcore_changeset_destroy(cs);
  }
  size_t refused = 0;
  EXPECT_EQ(0u, Run(kT - 1, &refused));
  EXPECT_EQ(1u, refused);
  EXPECT_EQ(GDEFCORE_SCHEDULE_REFUSED, State(retired));
  EXPECT_EQ(1u, Count(retired));
  EXPECT_NE(-1, DraftBase(retired));
  {
    /* The field is back, so that the next record can be written. */
    GDEFCORE_Field fields[2];
    memset(fields, 0, sizeof fields);
    fields[0].size = sizeof fields[0];
    fields[0].name = "title";
    fields[0].name_len = 5;
    fields[0].required = 1;
    fields[1].size = sizeof fields[1];
    fields[1].name = "tags";
    fields[1].name_len = 4;
    fields[1].many = 1;
    GDEFCORE_Changeset * cs = Prepare(alice_);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_define(cs, "site.note", 9,
        GDEFCORE_TYPE_CONTENT, fields, 2));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "site.note", 9));
    gdefcore_changeset_destroy(cs);
  }
  /* A draft without a field the type has required since. */
  std::string id = Create();
  Save(alice_, id, "first");
  Draft(bob_, id, "second");
  At(carol_, id, kT);
  GDEFCORE_Field fields[3];
  memset(fields, 0, sizeof fields);
  fields[0].size = sizeof fields[0];
  fields[0].name = "title";
  fields[0].name_len = 5;
  fields[0].required = 1;
  fields[1].size = sizeof fields[1];
  fields[1].name = "tags";
  fields[1].name_len = 4;
  fields[1].many = 1;
  fields[2].size = sizeof fields[2];
  fields[2].name = "body";
  fields[2].name_len = 4;
  fields[2].required = 1;
  {
    GDEFCORE_Changeset * cs = Prepare(alice_);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_define(cs, "site.note", 9,
        GDEFCORE_TYPE_CONTENT, fields, 3));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "site.note", 9));
    gdefcore_changeset_destroy(cs);
  }
  size_t ended = 0;
  EXPECT_EQ(0u, Run(kT, &ended));
  EXPECT_EQ(1u, ended);
  EXPECT_EQ(GDEFCORE_SCHEDULE_REFUSED, State(id));
  EXPECT_EQ(1u, Count(id));
  EXPECT_EQ("first", Title(GDEFCORE_VIEW_PUBLISHED, id));
  EXPECT_EQ("second", Title(GDEFCORE_VIEW_DRAFT, id));
}

/* Clearing an entity cancels its schedule: a cleared entity is not published
 * later. */
TEST_F(Schedule, ClearingAnEntityCancelsItsSchedule) {
  const int64_t kT = 11000;
  std::string id = Create();
  Save(alice_, id, "first");
  At(carol_, id, kT);
  Clear(id);
  EXPECT_EQ(GDEFCORE_SCHEDULE_NONE, State(id));
  EXPECT_EQ(0u, Run(kT));
  EXPECT_EQ("<none>", Title(GDEFCORE_VIEW_PUBLISHED, id));
}

/* The scheduler is asked again when the job runs. A person who lost the right
 * between scheduling and the run does not publish through the job they left:
 * it ends refused, the draft is kept and no revision is written. The control
 * is the same job of a scheduler who kept the right. */
TEST_F(Schedule, ASchedulerWhoLostTheRightIsRefusedWhenTheJobRuns) {
  const int64_t kT = 13000;
  std::string kept = Create();
  Save(alice_, kept, "first");
  Draft(bob_, kept, "second");
  At(bob_, kept, kT);
  std::string lost = Create();
  Save(alice_, lost, "first");
  Draft(bob_, lost, "second");
  At(carol_, lost, kT);
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_access_principal_remove_role(catalog_, carol_.c_str(),
          carol_.size(), "publishers", 10));
  /* Not yet due: nothing is asked and nothing ends, so the job waits. */
  EXPECT_EQ(GDEFCORE_SCHEDULE_EARLY, Apply(lost, kT, kT - 1));
  EXPECT_EQ(GDEFCORE_SCHEDULE_PENDING, State(lost));
  size_t ended = 0;
  EXPECT_EQ(1u, Run(kT, &ended));
  EXPECT_EQ(1u, ended);
  /* The control published. */
  EXPECT_EQ(GDEFCORE_SCHEDULE_DONE, State(kept));
  EXPECT_EQ("second", Title(GDEFCORE_VIEW_PUBLISHED, kept));
  EXPECT_EQ(2u, Count(kept));
  /* The one that lost the right did not. */
  EXPECT_EQ(GDEFCORE_SCHEDULE_REFUSED, State(lost));
  EXPECT_EQ(1u, Count(lost));
  EXPECT_EQ("first", Title(GDEFCORE_VIEW_PUBLISHED, lost));
  EXPECT_EQ("second", Title(GDEFCORE_VIEW_DRAFT, lost));
  EXPECT_EQ(0u, Due(kT + 1000));
}

/* A job that names nobody is asked as the anonymous principal, which holds
 * nothing here: it is refused. Once anonymous is granted the right, the same
 * job publishes. */
TEST_F(Schedule, AJobThatNamesNobodyIsAskedAsAnonymous) {
  const int64_t kT = 15000;
  std::string refused = Create();
  Save(alice_, refused, "first");
  Draft(bob_, refused, "second");
  At("", refused, kT);
  size_t ended = 0;
  EXPECT_EQ(0u, Run(kT, &ended));
  EXPECT_EQ(1u, ended);
  EXPECT_EQ(GDEFCORE_SCHEDULE_REFUSED, State(refused));
  EXPECT_EQ(1u, Count(refused));
  EXPECT_EQ("second", Title(GDEFCORE_VIEW_DRAFT, refused));
  /* The control: anonymous may publish notes. */
  const char kLabel[] = "Publish notes";
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_grant(catalog_, "anonymous", 9, kLabel,
      sizeof kLabel - 1, GDEFCORE_ACCESS_CONFIRM_ANONYMOUS,
      strlen(GDEFCORE_ACCESS_CONFIRM_ANONYMOUS)));
  std::string allowed = Create();
  Save(alice_, allowed, "first");
  Draft(bob_, allowed, "second");
  At("", allowed, kT + 1);
  EXPECT_EQ(1u, Run(kT + 1));
  EXPECT_EQ(GDEFCORE_SCHEDULE_DONE, State(allowed));
  EXPECT_EQ("second", Title(GDEFCORE_VIEW_PUBLISHED, allowed));
}

/* A scheduler whose right depends on the entity is judged on the entity as it
 * is stored when the job runs, not as it was when it was scheduled: an editor
 * may publish a note only while it is unpublished, so a note someone else
 * published in the meantime is refused to them. The control is a note nobody
 * touched. */
TEST_F(Schedule, ASchedulersConditionalRightIsJudgedOnTheEntityAsStoredNow) {
  const int64_t kT = 17000;
  std::string moved = Create();
  Save(alice_, moved, "first");
  ASSERT_EQ(GDEFCORE_OK, Unpublish(alice_, moved));
  At(editor_, moved, kT);
  std::string untouched = Create();
  Save(alice_, untouched, "first");
  ASSERT_EQ(GDEFCORE_OK, Unpublish(alice_, untouched));
  At(editor_, untouched, kT);
  /* A note that stays a draft and is never scheduled. The two jobs share a
   * time and run in the order of their random ids; when the untouched one
   * runs first it is published, and nothing of the type is left that the
   * editor could publish. The question about the type, which the plant
   * asks in place of the one about the note, would then answer no and the
   * plant would go unseen in half the runs. This note keeps it a yes. */
  std::string spare = Create();
  Save(alice_, spare, "first");
  ASSERT_EQ(GDEFCORE_OK, Unpublish(alice_, spare));
  /* Both were the editor's to publish when scheduled; one is published since. */
  ASSERT_EQ(GDEFCORE_OK, PublishNow(alice_, moved));
  size_t ended = 0;
  EXPECT_EQ(1u, Run(kT, &ended));
  EXPECT_EQ(1u, ended);
  EXPECT_EQ(GDEFCORE_SCHEDULE_REFUSED, State(moved));
  EXPECT_EQ(GDEFCORE_SCHEDULE_DONE, State(untouched));
  EXPECT_EQ("first", Title(GDEFCORE_VIEW_PUBLISHED, untouched));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
