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

#include "fail_nth.h"
#include "grants_fixture.h"

#include <ghoti.io/defiant-core/entity.h>

#include <limits>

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

/* Roles whose lists are written as records, for lists no test could grant one
 * at a time. */
class LongList : public GrantsFixture {
 protected:
  static std::vector<std::string> Texts(size_t n, const char * stem = "g") {
    std::vector<std::string> out;
    for (size_t i = 0; i < n; i++) {
      out.push_back(std::string(stem) + std::to_string(i) +
                    "\x1f" "read\x1f" "core\x1f" "any\x1f"
                    "many.none\x1f");
    }
    return out;
  }

  std::string NewRole(const char * name) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_access_role_create(catalog_, name, strlen(name), id));
    return std::string(id);
  }

  /* Stage the role's list, and apply it when it was staged. */
  GDEFCORE_Result SetList(const std::string & id,
      const std::vector<std::string> & values) {
    std::vector<const char *> texts;
    std::vector<size_t> lens;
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
    GDEFCORE_Result rc = gdefcore_changeset_prepare(catalog_, NULL, 0, &cs);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_entity_save(cs, id.data(), id.size(), "en", 2, &value, 1);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, "core.role", 9);
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  size_t ListSize(const std::string & id) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_values(catalog_, NULL, GDEFCORE_VIEW_CURRENT,
            id.data(), id.size(), "en", 2, "grant", 5, &texts, &lens, &n));
    gdefcore_values_free(catalog_, texts, lens, n);
    return n;
  }

  /* Save the role as the tree it reads as, with @p more items added. */
  GDEFCORE_Result SaveTree(const std::string & id, size_t more) {
    GDEFCORE_Tree * tree = NULL;
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Result rc = gdefcore_entity_tree(catalog_, NULL,
        GDEFCORE_VIEW_CURRENT, id.data(), id.size(), "en", 2, &tree);
    for (size_t i = 0; rc == GDEFCORE_OK && i < more; i++) {
      size_t item = 0;
      const std::string v = Texts(1, ("more" + std::to_string(i)).c_str())[0];
      rc = gdefcore_tree_add(tree, 0, "grant", 5, 0, &item);
      if (rc == GDEFCORE_OK) {
        rc = gdefcore_tree_set(tree, item, "", 0, v.data(), v.size());
      }
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_prepare(catalog_, NULL, 0, &cs);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_tree_save(cs, id.data(), id.size(), "en", 2, tree);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, "core.role", 9);
    }
    gdefcore_changeset_destroy(cs);
    gdefcore_tree_free(tree);
    return rc;
  }

  std::string AdminRole() {
    char ** ids = NULL;
    size_t n = 0;
    std::string out;
    (void)Admin();
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_ids(catalog_, "core.role", 9, &ids, &n));
    for (size_t i = 0; i < n; i++) {
      char ** texts = NULL;
      size_t * lens = NULL;
      size_t count = 0;
      EXPECT_EQ(GDEFCORE_OK,
          gdefcore_entity_values(catalog_, NULL, GDEFCORE_VIEW_CURRENT, ids[i],
              strlen(ids[i]), "en", 2, "name", 4, &texts, &lens, &count));
      if (count == 1 && std::string(texts[0], lens[0]) == "admin") {
        out = ids[i];
      }
      gdefcore_values_free(catalog_, texts, lens, count);
    }
    gdefcore_ids_free(catalog_, ids, n);
    return out;
  }
};

TEST_F(LongList, ATreeSaveTakesALongGrantList) {
  const std::string role = NewRole("editor");
  ASSERT_EQ(GDEFCORE_OK, SetList(role, Texts(100)));
  EXPECT_EQ(GDEFCORE_OK, SaveTree(role, 1));
  EXPECT_EQ(101u, ListSize(role));
}

TEST_F(LongList, NoCatalogLimitLetsAWritePassTheRolesBound) {
  GDEFCORE_Limits limits;
  gdefcore_limits_default(&limits);
  limits.max_values = 2 * GDEFCORE_ACCESS_ROLE_GRANTS_MAX;
  Close();
  catalog_limits_ = &limits;
  Open();
  const std::string role = NewRole("editor");
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      SetList(role, Texts(GDEFCORE_ACCESS_ROLE_GRANTS_MAX + 1)));
  ASSERT_EQ(GDEFCORE_OK,
      SetList(role, Texts(GDEFCORE_ACCESS_ROLE_GRANTS_MAX)));
  EXPECT_EQ(GDEFCORE_ERR_LIMIT, SaveTree(role, 1));
  EXPECT_EQ((size_t)GDEFCORE_ACCESS_ROLE_GRANTS_MAX, ListSize(role));
}

TEST_F(LongList, AnEnableTheAdminRoleHasNoRoomForWritesNothing) {
  DefinePost();
  ModDef * m = NewMod("blog");
  m->Perm("blog.read", "read", GDEFCORE_ACCESS_ANY, kPost);
  m->Perm("blog.edit", "update", GDEFCORE_ACCESS_ANY, kPost);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  const std::string admin = AdminRole();
  ASSERT_FALSE(admin.empty());
  ASSERT_EQ(GDEFCORE_OK,
      SetList(admin, Texts(GDEFCORE_ACCESS_ROLE_GRANTS_MAX - 1)));
  EXPECT_EQ(GDEFCORE_ERR_LIMIT, Enable("blog", {}));
  int on = 1;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_module_enabled(host_, Req(), "blog", 4, &on));
  EXPECT_EQ(0, on);
  EXPECT_EQ((size_t)GDEFCORE_ACCESS_ROLE_GRANTS_MAX - 1, ListSize(admin));
  /* Room for exactly both: the control. */
  ASSERT_EQ(GDEFCORE_OK,
      SetList(admin, Texts(GDEFCORE_ACCESS_ROLE_GRANTS_MAX - 2)));
  ASSERT_EQ(GDEFCORE_OK, Enable("blog", {})) << last_error_;
  EXPECT_EQ((size_t)GDEFCORE_ACCESS_ROLE_GRANTS_MAX, ListSize(admin));
}

TEST_F(LongList, APatchIndexPastItsFilesIsNoPatchUnderAnyLimit) {
  DefinePost();
  char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_create(catalog_, kPost, strlen(kPost), id, NULL));
  const char * texts = "A";
  const size_t len = 1;
  GDEFCORE_Value value;
  memset(&value, 0, sizeof value);
  value.size = sizeof value;
  value.field = "title";
  value.field_len = 5;
  value.texts = &texts;
  value.text_lens = &len;
  value.count = 1;
  GDEFCORE_Changeset * cs = NULL;
  GDEFCORE_Patch * files = NULL;
  size_t count = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_save(cs, id, strlen(id), "en", 2, &value, 1));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_serialize(cs, &files, &count));
  GDEFCORE_Limits limits;
  gdefcore_limits_default(&limits);
  limits.max_values = std::numeric_limits<size_t>::max();
  size_t hit = count;
  for (size_t i = 0; i < count; i++) {
    const std::string path((const char *)files[i].path, files[i].path_len);
    if (path.size() > 8 &&
        path.compare(path.size() - 8, 8, "/title/0") == 0) {
      hit = i;
    }
  }
  ASSERT_LT(hit, count);
  const auto path = files[hit].path;
  const size_t path_len = files[hit].path_len;
  const std::string stem((const char *)path, path_len - 1);
  /* 2^40 asks for more room than there is; 2^63 for more than a size holds. */
  for (const char * index : {"1099511627776", "9223372036854775808"}) {
    const std::string far = stem + index;
    files[hit].path = (decltype(files[hit].path))far.c_str();
    files[hit].path_len = far.size();
    GDEFCORE_Changeset * parsed = NULL;
    ASSERT_EQ(GDEFCORE_ERR_CORRUPT,
        gdefcore_changeset_parse(catalog_, files, count, &limits, &parsed))
        << index;
    gdefcore_changeset_destroy(parsed);
  }
  files[hit].path = path;
  files[hit].path_len = path_len;
  gdefcore_patch_free(catalog_, files, count);
  gdefcore_changeset_destroy(cs);
}

TEST_F(LongList, AModelOfLongListsIsNotKeptBetweenRequests) {
  FailNth counting; /* target 0: counts, fails none */
  Close();
  catalog_alloc_ = &counting.alloc;
  Open();
  Role("reader");
  const std::string who = Principal("reader");
  auto asked = [&](GDEFCORE_Request * req) {
    counting.seen = 0;
    counting.armed = true;
    EXPECT_EQ(0, gdefcore_access_permits(catalog_, req, "read", 4));
    counting.armed = false;
    return counting.seen;
  };
  (void)asked(Req(who));
  EXPECT_LT(asked(Req(who)), 1000); /* the control: kept, nothing read */
  /* Four full lists: with the roles and permissions, past what is kept. */
  for (int i = 0; i < 4; i++) {
    const std::string name = "long" + std::to_string(i);
    ASSERT_EQ(GDEFCORE_OK, SetList(NewRole(name.c_str()),
                               Texts(GDEFCORE_ACCESS_ROLE_GRANTS_MAX)));
  }
  (void)asked(Req(who));
  GDEFCORE_Request * req = Req(who);
  EXPECT_GT(asked(req), 60000); /* read again */
  EXPECT_LT(asked(req), 1000);  /* and once for a request */
  Close(); /* before the counter goes out of scope */
}

class WideType : public GrantsFixture {};

TEST_F(WideType, AFieldLookupThatFailsRefusesAListConditionOverThatField) {
  FailNth fail;
  Close();
  catalog_alloc_ = &fail.alloc;
  Open();
  DefinePost();
  Role("editor");
  Declare(gfx::Perm("read posts", "read", GDEFCORE_ACCESS_ANY));
  Grant("editor", "read posts");
  Declare(gfx::Perm("read rank", "read", GDEFCORE_ACCESS_ANY, kPost, "rank"));
  const std::string who = Principal("editor");
  (void)Save(Admin(), "A", "a");
  const std::string cond = "(= field.rank \"1\")";
  GDEFCORE_Access_List q;
  memset(&q, 0, sizeof q);
  q.size = sizeof q;
  q.type_name = kPost;
  q.type_name_len = strlen(kPost);
  q.lang = "en";
  q.lang_len = 2;
  q.condition = cond.data();
  q.condition_len = cond.size();
  bool failed_one = true;
  for (long at = 1; failed_one; at++) {
    GDEFCORE_Request * req = Req(who);
    char ** ids = NULL;
    size_t count = 0;
    fail.target = at;
    fail.seen = 0;
    fail.armed = true;
    GDEFCORE_Result rc =
        gdefcore_access_list(catalog_, req, &q, &ids, &count);
    fail.armed = false;
    failed_one = fail.seen >= at;
    /* The field is closed to the asker, so no failure lets the list run. */
    ASSERT_NE(GDEFCORE_OK, rc) << "allocation " << at;
  }
  Close();
}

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
