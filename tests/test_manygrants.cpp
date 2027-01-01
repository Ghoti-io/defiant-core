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
 * A site with hundreds of content types: roles, decisions, lists and the
 * matrix with hundreds of grants, and the bound each leaves.
 */

#include "grants_fixture.h"

#include <ghoti.io/defiant-core/entity.h>

using namespace gfx;

namespace {

const int kTypes = 100;

std::string TypeName(int i) {
  char buf[32];
  snprintf(buf, sizeof buf, "many.t%03d", i);
  return buf;
}

class ManyGrants : public GrantsFixture,
                   public ::testing::WithParamInterface<bool> {
 protected:
  void SetUp() override {
    use_sqlite_ = GetParam();
    GrantsFixture::SetUp();
  }

  void Allow(const std::string & label, const char * action,
      const std::string & type, const char * field = NULL,
      const std::string & condition = std::string()) {
    Declare(gfx::Perm(label.c_str(), action,
        condition.empty() ? GDEFCORE_ACCESS_ANY : 0, type.c_str(), field,
        condition.empty() ? NULL : condition.c_str()));
  }

  std::vector<std::string> Held(const char * role) {
    char ** labels = NULL;
    size_t n = 0;
    std::vector<std::string> out;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_access_role_grants(catalog_, role,
                               strlen(role), &labels, &n));
    for (size_t i = 0; i < n; i++) {
      out.push_back(labels[i]);
    }
    gdefcore_access_free(catalog_, labels, n);
    return out;
  }

  int Can(const std::string & who, const char * action,
      const std::string & type, const std::string & id) {
    int allowed = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_access_can(catalog_, Req(who), action, strlen(action),
            type.data(), type.size(), id.c_str(), &allowed));
    return allowed;
  }

  int CanNew(GDEFCORE_Request * req, const std::string & type) {
    int allowed = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_access_can_new(catalog_, req, "create", 6,
                               type.data(), type.size(), &allowed));
    return allowed;
  }
};

TEST_P(ManyGrants, ARoleHoldsAGrantForEachOfAHundredTypes) {
  const int types = GetParam() ? 30 : kTypes;
  GDEFCORE_Field f = Field("title");
  Role("editor");
  for (int i = 0; i < types; i++) {
    const std::string t = TypeName(i);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog_, t.data(), t.size(),
                               GDEFCORE_TYPE_CONTENT, &f, 1));
    for (const char * action : {"read", "create", "update"}) {
      const std::string label = std::string(action) + " " + t;
      Allow(label, action, t);
      Grant("editor", label.c_str());
    }
  }
  const size_t all = (size_t)types * 3;
  ASSERT_EQ(all, Held("editor").size());
  const std::string who = Principal("editor");
  const std::string last = TypeName(types - 1);
  EXPECT_EQ(1, Permits(who, "update"));
  EXPECT_EQ(0, Permits(who, "delete"));
  for (const std::string & t : {TypeName(0), TypeName(types / 2), last}) {
    EXPECT_EQ(1, CanNew(Req(who), t)) << t;
  }
  std::vector<Row> rows = Matrix();
  size_t listed = 0;
  for (const Row & r : rows) {
    listed += r.type.rfind("many.", 0) == 0 ? 1 : 0;
  }
  EXPECT_EQ(all, listed);

  /* An agent's ceiling with as many grants is the intersection still. */
  Role("agent");
  for (int i = types - 2; i < types; i++) {
    Grant("agent", ("create " + TypeName(i)).c_str());
  }
  const std::string agent = Principal("agent");
  const std::string other = Principal("editor");
  EXPECT_EQ(1, CanNew(Req(who, agent), last));
  EXPECT_EQ(0, CanNew(Req(who, agent), TypeName(0)));
  EXPECT_EQ(1, CanNew(Req(who, other), last));

  const std::string label = "create " + last;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_revoke(catalog_, "editor", 6,
                             label.data(), label.size()));
  EXPECT_EQ(all - 1, Held("editor").size());
  EXPECT_EQ(0, CanNew(Req(who), last));
  EXPECT_EQ(1, CanNew(Req(who), TypeName(0)));
}

TEST_P(ManyGrants, AListIsDecidedOverMoreConditionsThanOneQueryHolds) {
  DefinePost();
  Role("editor");
  /* 160 grants of 40 values each: past what a query's nodes hold, so the list
   * is decided entity by entity, and by every one of the conditions. */
  for (int i = 0; i < 160; i++) {
    std::string text = "(or";
    for (int k = 0; k < 40; k++) {
      text += " (= field.group \"g" + std::to_string(i * 100 + k) + "\")";
    }
    text += ")";
    const std::string label = "Wide " + std::to_string(i);
    Allow(label, "read", kPost, NULL, text);
    Grant("editor", label.c_str());
  }
  const std::string who = Principal("editor");
  Save(Admin(), "A-first", "g0");
  Save(Admin(), "B-last", "g15939");
  Save(Admin(), "C-none", "nobody");
  const std::vector<std::string> want = {"A-first", "B-last"};
  EXPECT_EQ(want, List(who));
}

TEST_P(ManyGrants, AListThatFitsOneQueryTakesEveryCondition) {
  DefinePost();
  Role("editor");
  for (int i = 0; i < 150; i++) {
    const std::string label = "Group " + std::to_string(i);
    Allow(label, "read", kPost, NULL,
        "(= field.group \"g" + std::to_string(i) + "\")");
    Grant("editor", label.c_str());
  }
  const std::string who = Principal("editor");
  const std::string first = Save(Admin(), "A-first", "g0");
  const std::string last = Save(Admin(), "B-last", "g149");
  const std::string none = Save(Admin(), "C-none", "nobody");
  const std::vector<std::string> want = {"A-first", "B-last"};
  EXPECT_EQ(want, List(who));
  EXPECT_EQ("B-last", Read(who, last));
  EXPECT_EQ("<denied>", Read(who, none));
  EXPECT_EQ(1, Can(who, "read", kPost, first));
  EXPECT_EQ(0, Can(who, "read", kPost, none));
}

TEST_P(ManyGrants, APatchCarriesARolesWholeList) {
  char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_access_role_create(catalog_, "editor", 6, id));
  /* Not applied: what is held here is how many values the list may be given,
   * to a save and to a patch read back. */
  std::vector<std::string> values;
  std::vector<const char *> texts;
  std::vector<size_t> lens;
  for (int i = 0; i < 100; i++) {
    values.push_back("line " + std::to_string(i));
  }
  for (const std::string & v : values) {
    texts.push_back(v.data());
    lens.push_back(v.size());
  }
  GDEFCORE_Value value;
  memset(&value, 0, sizeof value);
  value.size = sizeof value;
  value.field = "grant";
  value.field_len = 5;
  value.texts = texts.data();
  value.text_lens = lens.data();
  value.count = texts.size();
  GDEFCORE_Changeset * cs = NULL;
  GDEFCORE_Changeset * parsed = NULL;
  GDEFCORE_Patch * files = NULL;
  size_t count = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, id, strlen(id), "en", 2,
                             &value, 1));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_serialize(cs, &files, &count));
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_changeset_parse(catalog_, files, count, NULL, &parsed));
  gdefcore_changeset_destroy(parsed);
  gdefcore_patch_free(catalog_, files, count);
  gdefcore_changeset_destroy(cs);
  /* And the list's own bound. */
  texts.assign(GDEFCORE_ACCESS_ROLE_GRANTS_MAX + 1, values[0].data());
  lens.assign(texts.size(), values[0].size());
  value.texts = texts.data();
  value.text_lens = lens.data();
  value.count = texts.size();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_entity_save(cs, id, strlen(id),
                                      "en", 2, &value, 1));
  gdefcore_changeset_destroy(cs);
}

class WideType : public GrantsFixture {};

TEST_F(WideType, EveryFieldPermissionKeepsItsFieldClosed) {
  /* Two permissions on each of forty fields: more declarations than a
   * decision once held. None may be dropped, or its field is open. */
  const int fields = 40;
  std::vector<std::string> names;
  std::vector<GDEFCORE_Field> f;
  for (int i = 0; i < fields; i++) {
    names.push_back("f" + std::to_string(i));
  }
  for (const std::string & n : names) {
    f.push_back(Field(n.c_str()));
  }
  ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog_, "many.wide", 9,
                             GDEFCORE_TYPE_CONTENT, f.data(), f.size()));
  Role("editor");
  Declare(gfx::Perm("read wide", "read", GDEFCORE_ACCESS_ANY, "many.wide"));
  Grant("editor", "read wide");
  for (const std::string & n : names) {
    Declare(gfx::Perm(("read " + n).c_str(), "read",
        GDEFCORE_ACCESS_ANY, "many.wide", n.c_str()));
    Declare(gfx::Perm(("update " + n).c_str(), "update",
        GDEFCORE_ACCESS_ANY, "many.wide", n.c_str()));
  }
  const std::string who = Principal("editor");
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_create(catalog_, "many.wide", 9, id, NULL));
  for (const std::string & n : names) {
    int allowed = 1;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_can_field(catalog_, Req(who), "read", 4, "many.wide",
            9, NULL, n.data(), n.size(), &allowed));
    EXPECT_EQ(0, allowed) << n;
  }
}

INSTANTIATE_TEST_SUITE_P(Backends, ManyGrants, ::testing::Bool(),
    [](const ::testing::TestParamInfo<bool> & info) {
      return info.param ? "Sqlite" : "Memory";
    });

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
