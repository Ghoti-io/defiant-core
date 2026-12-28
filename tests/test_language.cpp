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
 * Shared, translatable and per-language fields through core: what a language
 * reads, what a translation may write, and that a value list's translations
 * follow its source values.
 */

#include <ghoti.io/defiant-core/defiant-core.h>
#include <ghoti.io/defiant-storage-memory/memory.h>
#include <ghoti.io/defiant-storage/store.h>

#include <gtest/gtest.h>

#include <stdint.h>
#include <string.h>

#include <string>
#include <utility>
#include <vector>

namespace {

const char kTenant[] = "t";
const char kType[] = "site.doc";

typedef std::vector<std::string> Strings;
/* A value list's items as (id, text). */
typedef std::vector<std::pair<uint64_t, std::string>> Items;

GDEFCORE_Field Field(const char * name, int many, int translatable,
    int per_language, int required = 0) {
  GDEFCORE_Field f;
  memset(&f, 0, sizeof f);
  f.size = sizeof f;
  f.name = name;
  f.name_len = strlen(name);
  f.many = many;
  f.translatable = translatable;
  f.per_language = per_language;
  f.required = required;
  return f;
}

class Language : public ::testing::Test {
 protected:
  GDEFSTOR_Store * store_ = NULL;
  GDEFCORE_Catalog * catalog_ = NULL;
  std::string id_;

  void SetUp() override {
    ASSERT_EQ(GDEFSMEMORY_OK, gdefsmemory_store_create(NULL, NULL, &store_));
    GDEFCORE_Limits limits;
    gdefcore_limits_default(&limits);
    limits.max_values = 1000; /* a list longer than the default holds */
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_catalog_open(store_, (const uint8_t *)kTenant, 1, &limits, NULL,
            &catalog_));
    GDEFCORE_Field fields[4] = {
        Field("title", 0, 1, 0, 1),
        Field("code", 0, 0, 0),
        Field("tags", 1, 1, 0),
        Field("words", 1, 0, 1),
    };
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_type_define(catalog_, kType, strlen(kType),
            GDEFCORE_TYPE_CONTENT, fields, 4));
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, kType, strlen(kType), id, NULL));
    id_ = id;
  }

  void TearDown() override {
    gdefcore_catalog_destroy(catalog_);
    gdefstor_store_destroy(store_);
  }

  uint64_t Head() {
    uint64_t seq = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_revision(catalog_, id_.data(), id_.size(), &seq));
    return seq;
  }

  /* One field's values through a flat save of one language, applied. */
  struct Flat {
    const char * field;
    Strings texts;
  };

  GDEFCORE_Result Save(const char * lang, const std::vector<Flat> & flat) {
    std::vector<std::vector<const char *>> texts(flat.size());
    std::vector<std::vector<size_t>> lens(flat.size());
    std::vector<GDEFCORE_Value> values(flat.size());
    for (size_t i = 0; i < flat.size(); i++) {
      for (const std::string & t : flat[i].texts) {
        texts[i].push_back(t.data());
        lens[i].push_back(t.size());
      }
      memset(&values[i], 0, sizeof values[i]);
      values[i].size = sizeof values[i];
      values[i].field = flat[i].field;
      values[i].field_len = strlen(flat[i].field);
      values[i].texts = texts[i].data();
      values[i].text_lens = lens[i].data();
      values[i].count = texts[i].size();
    }
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Result rc = gdefcore_changeset_prepare(catalog_, NULL, 0, &cs);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_entity_save(cs, id_.data(), id_.size(), lang,
          strlen(lang), values.data(), values.size());
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, NULL, 0);
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  GDEFCORE_Result SaveTree(const char * lang, const GDEFCORE_Tree * tree) {
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Result rc = gdefcore_changeset_prepare(catalog_, NULL, 0, &cs);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_tree_save(cs, id_.data(), id_.size(), lang, strlen(lang),
          tree);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, NULL, 0);
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  GDEFCORE_Tree * Read(const char * lang) {
    GDEFCORE_Tree * t = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_tree(catalog_, NULL, GDEFCORE_VIEW_CURRENT,
            id_.data(), id_.size(), lang, strlen(lang), &t))
        << lang;
    return t;
  }

  Strings Values(const char * lang, const char * field) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t count = 0;
    Strings out;
    /* A field with no value in the language is ERR_INVALID. */
    GDEFCORE_Result rc = gdefcore_entity_values(catalog_, NULL,
        GDEFCORE_VIEW_CURRENT, id_.data(), id_.size(), lang, strlen(lang),
        field, strlen(field), &texts, &lens, &count);
    EXPECT_TRUE(rc == GDEFCORE_OK || rc == GDEFCORE_ERR_INVALID) << rc;
    for (size_t i = 0; i < count; i++) {
      out.push_back(std::string(texts[i], lens[i]));
    }
    gdefcore_values_free(catalog_, texts, lens, count);
    return out;
  }

  Items TagItems(const char * lang) {
    Items out;
    GDEFCORE_Tree * t = Read(lang);
    if (t == NULL) {
      return out;
    }
    size_t n = gdefcore_tree_child_count(t, 0, "tags", 4);
    for (size_t k = 0; k < n; k++) {
      size_t at = 0;
      const char * text = NULL;
      size_t len = 0;
      GDEFCORE_TreeItem it;
      memset(&it, 0, sizeof it);
      it.size = sizeof it;
      EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_child(t, 0, "tags", 4, k, &at));
      EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_item(t, at, &it));
      EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_get(t, at, NULL, 0, &text, &len));
      out.push_back(std::make_pair(it.id,
          text == NULL ? std::string() : std::string(text, len)));
    }
    gdefcore_tree_free(t);
    return out;
  }

  /* Translate the tags of the source into @p lang, item by item, by id. */
  GDEFCORE_Result Translate(const char * lang, const Strings & texts) {
    Items source = TagItems("en");
    EXPECT_EQ(source.size(), texts.size());
    GDEFCORE_Tree * t = NULL;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &t));
    for (size_t i = 0; t != NULL && i < source.size() && i < texts.size();
         i++) {
      size_t at = 0;
      EXPECT_EQ(GDEFCORE_OK,
          gdefcore_tree_add(t, 0, "tags", 4, source[i].first, &at));
      EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_set(t, at, NULL, 0,
          texts[i].data(), texts[i].size()));
    }
    GDEFCORE_Result rc = SaveTree(lang, t);
    gdefcore_tree_free(t);
    return rc;
  }
};

TEST_F(Language, OnlyTheSourceMustFillARequiredField) {
  EXPECT_EQ(GDEFCORE_ERR_INVALID, Save("en", {{"code", {"c1"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save("en", {{"title", {"Hello"}}, {"code", {"c1"}}}));
  GDEFCORE_Tree * t = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &t));
  EXPECT_EQ(GDEFCORE_OK, SaveTree("fr", t));
  gdefcore_tree_free(t);
  EXPECT_EQ(Strings(), Values("fr", "title"));
  EXPECT_EQ(Strings{"c1"}, Values("fr", "code"));
}

TEST_F(Language, ASharedValueIsChangedInTheSourceOnly) {
  ASSERT_EQ(GDEFCORE_OK, Save("en", {{"title", {"Hello"}}, {"code", {"c1"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save("fr", {{"title", {"Bonjour"}}}));
  uint64_t head = Head();
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      Save("fr", {{"title", {"Bonjour"}}, {"code", {"c2"}}}));
  EXPECT_EQ(head, Head());
  /* Restating it is no change. */
  EXPECT_EQ(GDEFCORE_OK,
      Save("fr", {{"title", {"Bonjour"}}, {"code", {"c1"}}}));
  EXPECT_EQ(head, Head());
  ASSERT_EQ(GDEFCORE_OK, Save("en", {{"title", {"Hello"}}, {"code", {"c2"}}}));
  EXPECT_EQ(Strings{"c2"}, Values("fr", "code"));
  EXPECT_EQ(Strings{"Bonjour"}, Values("fr", "title"));
  EXPECT_EQ(Strings{"Hello"}, Values("en", "title"));
}

TEST_F(Language, APerLanguageListIsEachLanguagesOwn) {
  ASSERT_EQ(GDEFCORE_OK,
      Save("en", {{"title", {"Hello"}}, {"words", {"one", "two"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save("fr", {{"title", {"Bonjour"}}}));
  GDEFCORE_Tree * de = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &de));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_set_list(de, 0, "words", 5));
  ASSERT_EQ(GDEFCORE_OK, SaveTree("de", de));
  gdefcore_tree_free(de);
  EXPECT_EQ((Strings{"one", "two"}), Values("en", "words"));
  EXPECT_EQ(Strings(), Values("fr", "words"));
  EXPECT_EQ(Strings(), Values("de", "words"));
  /* No list and an empty one are two things, and stay so over a save. */
  ASSERT_EQ(GDEFCORE_OK,
      Save("en", {{"title", {"Hi"}}, {"words", {"one", "two"}}}));
  GDEFCORE_Tree * t = Read("fr");
  ASSERT_NE(nullptr, t);
  EXPECT_EQ(0, gdefcore_tree_has_list(t, 0, "words", 5));
  gdefcore_tree_free(t);
  t = Read("de");
  ASSERT_NE(nullptr, t);
  EXPECT_NE(0, gdefcore_tree_has_list(t, 0, "words", 5));
  gdefcore_tree_free(t);
}

TEST_F(Language, ATranslationFollowsItsSourceValue) {
  ASSERT_EQ(GDEFCORE_OK,
      Save("en", {{"title", {"Hello"}}, {"tags", {"a", "b", "c"}}}));
  ASSERT_EQ(GDEFCORE_OK, Translate("fr", {"A", "B", "C"}));
  EXPECT_EQ((Strings{"A", "B", "C"}), Values("fr", "tags"));
  /* The source's values written back are no change. */
  uint64_t head = Head();
  EXPECT_EQ(GDEFCORE_OK,
      Save("en", {{"title", {"Hello"}}, {"tags", {"a", "b", "c"}}}));
  EXPECT_EQ(head, Head());
  /* A flat write in a translation has no ids to say which item it means. */
  EXPECT_EQ(GDEFCORE_ERR_INVALID, Save("fr", {{"tags", {"C", "B", "A"}}}));
  /* The first one removed. */
  ASSERT_EQ(GDEFCORE_OK,
      Save("en", {{"title", {"Hello"}}, {"tags", {"b", "c"}}}));
  EXPECT_EQ((Strings{"B", "C"}), Values("fr", "tags"));
  /* Reordered. */
  ASSERT_EQ(GDEFCORE_OK,
      Save("en", {{"title", {"Hello"}}, {"tags", {"c", "b"}}}));
  EXPECT_EQ((Strings{"C", "B"}), Values("fr", "tags"));
  /* One edited: it is a new value, not yet translated. */
  ASSERT_EQ(GDEFCORE_OK,
      Save("en", {{"title", {"Hello"}}, {"tags", {"c", "x"}}}));
  EXPECT_EQ(Strings{"C"}, Values("fr", "tags"));
}

TEST_F(Language, EqualSourceValuesAreMatchedInOrder) {
  ASSERT_EQ(GDEFCORE_OK,
      Save("en", {{"title", {"Hello"}}, {"tags", {"a", "a", "b"}}}));
  ASSERT_EQ(GDEFCORE_OK, Translate("fr", {"A1", "A2", "B"}));
  uint64_t head = Head();
  EXPECT_EQ(GDEFCORE_OK,
      Save("en", {{"title", {"Hello"}}, {"tags", {"a", "a", "b"}}}));
  EXPECT_EQ(head, Head());
  /* One of the two goes, and they were translated differently: which one
   * cannot be told. */
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      Save("en", {{"title", {"Hello"}}, {"tags", {"a", "b"}}}));
  EXPECT_EQ(head, Head());
  ASSERT_EQ(GDEFCORE_OK, Translate("fr", {"A", "A", "B"}));
  ASSERT_EQ(GDEFCORE_OK,
      Save("en", {{"title", {"Hello"}}, {"tags", {"a", "b"}}}));
  EXPECT_EQ((Strings{"A", "B"}), Values("fr", "tags"));
}

TEST_F(Language, AListLongerThan256KeepsItsIds) {
  Strings many;
  Strings translated;
  for (int i = 0; i < 300; i++) {
    many.push_back("v" + std::to_string(i));
    translated.push_back("w" + std::to_string(i));
  }
  ASSERT_EQ(GDEFCORE_OK, Save("en", {{"title", {"Hello"}}, {"tags", many}}));
  ASSERT_EQ(GDEFCORE_OK, Translate("fr", translated));
  Items before = TagItems("en");
  ASSERT_EQ(300u, before.size());
  many.erase(many.begin());
  translated.erase(translated.begin());
  before.erase(before.begin());
  ASSERT_EQ(GDEFCORE_OK, Save("en", {{"title", {"Hello"}}, {"tags", many}}));
  EXPECT_EQ(before, TagItems("en"));
  EXPECT_EQ(translated, Values("fr", "tags"));
}

} /* namespace */

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
