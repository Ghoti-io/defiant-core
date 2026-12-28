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

#include "fail_nth.h"

#include <stdint.h>
#include <string.h>

#include <functional>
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

/* Prepare, stage, serialize, parse the patch and apply that. */
GDEFCORE_Result ThroughPatch(GDEFCORE_Catalog * catalog,
    const std::function<GDEFCORE_Result(GDEFCORE_Changeset *)> & stage) {
  GDEFCORE_Changeset * cs = NULL;
  GDEFCORE_Changeset * parsed = NULL;
  GDEFCORE_Patch * files = NULL;
  size_t count = 0;
  GDEFCORE_Result rc = gdefcore_changeset_prepare(catalog, NULL, 0, &cs);
  if (rc == GDEFCORE_OK) {
    rc = stage(cs);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_changeset_serialize(cs, &files, &count);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_changeset_parse(catalog, files, count, NULL, &parsed);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_changeset_apply(parsed, NULL, 0);
  }
  gdefcore_patch_free(catalog, files, count);
  gdefcore_changeset_destroy(parsed);
  gdefcore_changeset_destroy(cs);
  return rc;
}

/* A flat save of one field into a changeset. */
GDEFCORE_Result Stage(GDEFCORE_Changeset * cs, const std::string & id,
    const char * lang, const char * field, const Strings & texts) {
  std::vector<const char *> p;
  std::vector<size_t> n;
  for (const std::string & t : texts) {
    p.push_back(t.data());
    n.push_back(t.size());
  }
  GDEFCORE_Value v;
  memset(&v, 0, sizeof v);
  v.size = sizeof v;
  v.field = field;
  v.field_len = strlen(field);
  v.texts = p.data();
  v.text_lens = n.data();
  v.count = texts.size();
  return gdefcore_entity_save(cs, id.data(), id.size(), lang, strlen(lang), &v,
      1);
}

/* A new record's source is the first language staged, not the first path of
 * the patch. */
TEST_F(Language, APatchKeepsANewRecordsSource) {
  ASSERT_EQ(GDEFCORE_OK,
      ThroughPatch(catalog_, [&](GDEFCORE_Changeset * cs) {
        GDEFCORE_Result rc = Stage(cs, id_, "fr", "title", {"Bonjour"});
        return rc != GDEFCORE_OK ? rc
                                 : Stage(cs, id_, "de", "title", {"Hallo"});
      }));
  char * source = NULL;
  size_t len = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_source_language(catalog_, NULL, GDEFCORE_VIEW_CURRENT,
          id_.data(), id_.size(), &source, &len));
  EXPECT_EQ("fr", std::string(source, len));
  gdefcore_text_free(catalog_, source);
  EXPECT_EQ(Strings{"Hallo"}, Values("de", "title"));
}

TEST_F(Language, APatchKeepsWhichItemATranslationSays) {
  ASSERT_EQ(GDEFCORE_OK,
      Save("en", {{"title", {"Hello"}}, {"tags", {"a", "b", "c"}}}));
  Items source = TagItems("en");
  ASSERT_EQ(3u, source.size());
  ASSERT_EQ(GDEFCORE_OK,
      ThroughPatch(catalog_, [&](GDEFCORE_Changeset * cs) {
        GDEFCORE_Tree * t = NULL;
        GDEFCORE_Result rc = gdefcore_tree_create(catalog_, &t);
        const char * fr[3] = {"A", "B", "C"};
        for (size_t i = 0; rc == GDEFCORE_OK && i < 3; i++) {
          size_t at = 0;
          rc = gdefcore_tree_add(t, 0, "tags", 4, source[i].first, &at);
          if (rc == GDEFCORE_OK) {
            rc = gdefcore_tree_set(t, at, NULL, 0, fr[i], 1);
          }
        }
        if (rc == GDEFCORE_OK) {
          rc = gdefcore_tree_save(cs, id_.data(), id_.size(), "fr", 2, t);
        }
        gdefcore_tree_free(t);
        return rc;
      }));
  EXPECT_EQ((Strings{"A", "B", "C"}), Values("fr", "tags"));
  /* The same again, of a record that has the translation. */
  ASSERT_EQ(GDEFCORE_OK,
      ThroughPatch(catalog_, [&](GDEFCORE_Changeset * cs) {
        return Stage(cs, id_, "en", "title", {"Hi"});
      }));
  EXPECT_EQ((Strings{"A", "B", "C"}), Values("fr", "tags"));
}

TEST_F(Language, APatchKeepsAnEmptyPerLanguageList) {
  ASSERT_EQ(GDEFCORE_OK,
      Save("en", {{"title", {"Hello"}}, {"words", {"one"}}}));
  ASSERT_EQ(GDEFCORE_OK,
      ThroughPatch(catalog_, [&](GDEFCORE_Changeset * cs) {
        return Stage(cs, id_, "en", "words", {});
      }));
  EXPECT_EQ(Strings(), Values("en", "words"));
  ASSERT_EQ(GDEFCORE_OK,
      ThroughPatch(catalog_, [&](GDEFCORE_Changeset * cs) {
        GDEFCORE_Tree * t = NULL;
        GDEFCORE_Result rc = gdefcore_tree_create(catalog_, &t);
        if (rc == GDEFCORE_OK) {
          rc = gdefcore_tree_set_list(t, 0, "words", 5);
        }
        if (rc == GDEFCORE_OK) {
          rc = gdefcore_tree_save(cs, id_.data(), id_.size(), "de", 2, t);
        }
        gdefcore_tree_free(t);
        return rc;
      }));
  for (const char * lang : {"en", "de"}) {
    GDEFCORE_Tree * t = Read(lang);
    ASSERT_NE(nullptr, t);
    EXPECT_NE(0, gdefcore_tree_has_list(t, 0, "words", 5)) << lang;
    gdefcore_tree_free(t);
  }
}

/* Every allocation of a translation's save is failed once: a failure is out
 * of memory, and nothing uninitialised is freed. */
TEST_F(Language, ATranslationSaveThatRunsOutOfMemorySaysSo) {
  ASSERT_EQ(GDEFCORE_OK, Save("en", {{"title", {"Hello"}}, {"code", {"c"}}}));
  for (long at = 1;; at++) {
    ASSERT_LT(at, 100000);
    FailNth fail;
    GDEFCORE_Catalog * c = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_catalog_open(store_,
        (const uint8_t *)kTenant, 1, NULL, &fail.alloc, &c));
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(c, NULL, 0, &cs));
    fail.target = at;
    fail.armed = true;
    GDEFCORE_Result rc = Stage(cs, id_, "fr", "title", {"Bonjour"});
    bool hit = fail.seen >= at;
    fail.armed = false;
    gdefcore_changeset_destroy(cs);
    gdefcore_catalog_destroy(c);
    if (!hit) {
      EXPECT_EQ(GDEFCORE_OK, rc);
      break;
    }
  }
}

TEST_F(Language, TheDiffTextNamesWhatEachLanguageReads) {
  ASSERT_EQ(GDEFCORE_OK, Save("en", {{"title", {"Hello"}}, {"code", {"c1"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save("fr", {{"title", {"Bonjour"}}}));
  auto diff = [&](const char * lang, const char * field,
                  const std::string & to) {
    GDEFCORE_Changeset * cs = NULL;
    char * text = NULL;
    size_t len = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    EXPECT_EQ(GDEFCORE_OK, Stage(cs, id_, lang, field, {to}));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_diff(cs, &text, &len));
    std::string out(text == NULL ? "" : text, len);
    gdefcore_text_free(catalog_, text);
    gdefcore_changeset_destroy(cs);
    return out;
  };
  EXPECT_EQ("en code: c1 -> c2\nfr code: c1 -> c2", diff("en", "code", "c2"));
  EXPECT_EQ("fr title: Bonjour -> Salut", diff("fr", "title", "Salut"));
}

/* A group shared by every language holding a shared, a translatable and a
 * per-language field, and a per-language group beside it. */
TEST_F(Language, ASharedGroupWithPerLanguagePartsReadsAsOne) {
  const char * const kBook = "site.book";
  GDEFCORE_Field line[3] = {Field("sku", 0, 0, 0), Field("label", 0, 1, 0),
      Field("notes", 1, 0, 1)};
  GDEFCORE_Field block[1] = {Field("text", 0, 0, 0)};
  GDEFCORE_Field book[2] = {Field("lines", 1, 0, 0), Field("blocks", 1, 0, 1)};
  book[0].type = GDEFSTOR_FIELD_GROUP;
  book[0].children = line;
  book[0].child_count = 3;
  book[1].type = GDEFSTOR_FIELD_GROUP;
  book[1].children = block;
  book[1].child_count = 1;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog_, kBook, strlen(kBook),
      GDEFCORE_TYPE_CONTENT, book, 2));
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_create(catalog_, kBook, strlen(kBook), id, NULL));
  id_ = id;
  auto set = [](GDEFCORE_Tree * t, size_t at, const char * field,
                 const std::string & v) {
    EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_set(t, at, field, strlen(field),
        v.data(), v.size()));
  };
  auto add = [](GDEFCORE_Tree * t, size_t parent, const char * field,
                 uint64_t item) {
    size_t at = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_add(t, parent, field, strlen(field),
        item, &at));
    return at;
  };
  auto save = [&](const char * lang, const GDEFCORE_Tree * t,
                  std::string * why = nullptr) {
    GDEFCORE_Changeset * cs = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    GDEFCORE_Result rc = gdefcore_tree_save(cs, id_.data(), id_.size(), lang,
        strlen(lang), t);
    if (why != nullptr) {
      const char * text = gdefcore_changeset_refusal(cs, NULL);
      *why = text == NULL ? "" : text;
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, NULL, 0);
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  };
  /* The ids of the items under @p field, and one of their values. */
  auto items = [&](GDEFCORE_Tree * t, const char * field, const char * value) {
    Items out;
    size_t n = gdefcore_tree_child_count(t, 0, field, strlen(field));
    for (size_t k = 0; k < n; k++) {
      size_t at = 0;
      const char * text = NULL;
      size_t len = 0;
      GDEFCORE_TreeItem it;
      memset(&it, 0, sizeof it);
      it.size = sizeof it;
      EXPECT_EQ(GDEFCORE_OK,
          gdefcore_tree_child(t, 0, field, strlen(field), k, &at));
      EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_item(t, at, &it));
      (void)gdefcore_tree_get(t, at, value, strlen(value), &text, &len);
      out.push_back(std::make_pair(it.id,
          text == NULL ? std::string() : std::string(text, len)));
    }
    return out;
  };
  GDEFCORE_Tree * en = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &en));
  for (const char * sku : {"a", "b"}) {
    size_t at = add(en, 0, "lines", 0);
    set(en, at, "sku", sku);
    set(en, at, "label", std::string("en ") + sku);
    set(en, add(en, at, "notes", 0), "", std::string("note ") + sku);
  }
  set(en, add(en, 0, "blocks", 0), "text", "english");
  ASSERT_EQ(GDEFCORE_OK, save("en", en));
  gdefcore_tree_free(en);
  GDEFCORE_Tree * t = Read("en");
  Items lines = items(t, "lines", "sku");
  gdefcore_tree_free(t);
  ASSERT_EQ(2u, lines.size());

  GDEFCORE_Tree * fr = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &fr));
  set(fr, add(fr, 0, "lines", lines[0].first), "label", "fr a");
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_tree_set_list(fr, 0, "blocks", 6));
  ASSERT_EQ(GDEFCORE_OK, save("fr", fr));
  gdefcore_tree_free(fr);
  t = Read("fr");
  EXPECT_EQ((Items{{lines[0].first, "a"}, {lines[1].first, "b"}}),
      items(t, "lines", "sku"));
  EXPECT_EQ((Items{{lines[0].first, "fr a"}, {lines[1].first, ""}}),
      items(t, "lines", "label"));
  size_t first = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_child(t, 0, "lines", 5, 0, &first));
  EXPECT_EQ(0u, gdefcore_tree_child_count(t, first, "notes", 5));
  EXPECT_EQ(0u, gdefcore_tree_child_count(t, 0, "blocks", 6));
  EXPECT_NE(0, gdefcore_tree_has_list(t, 0, "blocks", 6));
  gdefcore_tree_free(t);

  /* A new item, and a shared value, are the source's to write. */
  std::string why;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &fr));
  add(fr, 0, "lines", 0);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, save("fr", fr, &why));
  EXPECT_EQ("lines: a new item is added in the source language (en)", why);
  gdefcore_tree_free(fr);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &fr));
  set(fr, add(fr, 0, "lines", lines[0].first), "sku", "z");
  EXPECT_EQ(GDEFCORE_ERR_INVALID, save("fr", fr, &why));
  EXPECT_EQ("lines.sku: shared by every language; change it in the source "
            "language (en)", why);
  gdefcore_tree_free(fr);

  /* The source reorders, then removes: the translation follows. */
  auto source = [&](const std::vector<size_t> & order) {
    GDEFCORE_Tree * next = NULL;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &next));
    for (size_t k : order) {
      size_t at = add(next, 0, "lines", lines[k].first);
      set(next, at, "sku", lines[k].second);
      set(next, at, "label", "en " + lines[k].second);
    }
    EXPECT_EQ(GDEFCORE_OK, save("en", next));
    gdefcore_tree_free(next);
  };
  source({1, 0});
  t = Read("fr");
  EXPECT_EQ((Items{{lines[1].first, ""}, {lines[0].first, "fr a"}}),
      items(t, "lines", "label"));
  gdefcore_tree_free(t);
  source({1});
  t = Read("fr");
  EXPECT_EQ((Items{{lines[1].first, ""}}), items(t, "lines", "label"));
  gdefcore_tree_free(t);

  /* A per-language group's empty list is carried by a patch too. */
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_create(catalog_, kBook, strlen(kBook), id, NULL));
  id_ = id;
  ASSERT_EQ(GDEFCORE_OK,
      ThroughPatch(catalog_, [&](GDEFCORE_Changeset * cs) {
        GDEFCORE_Tree * empty = NULL;
        GDEFCORE_Result rc = gdefcore_tree_create(catalog_, &empty);
        if (rc == GDEFCORE_OK) {
          rc = gdefcore_tree_set_list(empty, 0, "blocks", 6);
        }
        if (rc == GDEFCORE_OK) {
          rc = gdefcore_tree_save(cs, id_.data(), id_.size(), "en", 2, empty);
        }
        gdefcore_tree_free(empty);
        return rc;
      }));
  t = Read("en");
  ASSERT_NE(nullptr, t);
  EXPECT_NE(0, gdefcore_tree_has_list(t, 0, "blocks", 6));
  gdefcore_tree_free(t);
}

/* What a tree or a flat save leaves out or empties is gone after a patch
 * too: a single field, a list, a group. */
TEST_F(Language, APatchKeepsWhatWasCleared) {
  const char * const kRows = "site.rows";
  GDEFCORE_Field line[1] = {Field("sku", 0, 0, 0)};
  GDEFCORE_Field fields[7] = {Field("title", 0, 1, 0), Field("code", 0, 0, 0),
      Field("nums", 1, 0, 0), Field("words", 1, 0, 1),
      Field("tags", 1, 1, 0), Field("lines", 1, 0, 0),
      Field("blocks", 1, 0, 1)};
  for (int i : {5, 6}) {
    fields[i].type = GDEFSTOR_FIELD_GROUP;
    fields[i].children = line;
    fields[i].child_count = 1;
  }
  ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog_, kRows, strlen(kRows),
      GDEFCORE_TYPE_CONTENT, fields, 7));
  auto fill = [&]() {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, kRows, strlen(kRows), id, NULL));
    id_ = id;
    GDEFCORE_Tree * t = NULL;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &t));
    size_t at = 0;
    for (const char * f : {"title", "code"}) {
      EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_set(t, 0, f, strlen(f), "x", 1));
    }
    for (const char * f : {"nums", "words", "tags", "lines", "blocks"}) {
      EXPECT_EQ(GDEFCORE_OK,
          gdefcore_tree_add(t, 0, f, strlen(f), 0, &at));
      const bool group = f[0] == 'l' || f[0] == 'b';
      EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_set(t, at, group ? "sku" : NULL,
          group ? 3 : 0, "x", 1));
    }
    EXPECT_EQ(GDEFCORE_OK, SaveTree("en", t));
    gdefcore_tree_free(t);
  };
  auto gone = [&](const char * lang) {
    GDEFCORE_Tree * t = Read(lang);
    ASSERT_NE(nullptr, t);
    for (const char * f : {"code", "nums", "words", "tags", "lines",
             "blocks"}) {
      const char * text = NULL;
      size_t len = 0;
      (void)gdefcore_tree_get(t, 0, f, strlen(f), &text, &len);
      EXPECT_EQ(nullptr, text) << f;
      EXPECT_EQ(0u, gdefcore_tree_child_count(t, 0, f, strlen(f))) << f;
    }
    EXPECT_EQ(0, gdefcore_tree_has_list(t, 0, "words", 5));
    EXPECT_EQ(0, gdefcore_tree_has_list(t, 0, "blocks", 6));
    gdefcore_tree_free(t);
  };

  /* A tree that leaves everything out. */
  fill();
  ASSERT_EQ(GDEFCORE_OK,
      ThroughPatch(catalog_, [&](GDEFCORE_Changeset * cs) {
        GDEFCORE_Tree * t = NULL;
        GDEFCORE_Result rc = gdefcore_tree_create(catalog_, &t);
        if (rc == GDEFCORE_OK) {
          rc = gdefcore_tree_save(cs, id_.data(), id_.size(), "en", 2, t);
        }
        gdefcore_tree_free(t);
        return rc;
      }));
  gone("en");
  EXPECT_EQ(Strings(), Values("en", "title"));

  /* A flat save that empties a shared list. */
  ASSERT_EQ(GDEFCORE_OK,
      ThroughPatch(catalog_, [&](GDEFCORE_Changeset * cs) {
        return Stage(cs, id_, "en", "nums", {"7"});
      }));
  ASSERT_EQ(Strings{"7"}, Values("en", "nums"));
  ASSERT_EQ(GDEFCORE_OK,
      ThroughPatch(catalog_, [&](GDEFCORE_Changeset * cs) {
        return Stage(cs, id_, "en", "nums", {});
      }));
  EXPECT_EQ(Strings(), Values("en", "nums"));

  /* A translation that leaves out what it had said. */
  ASSERT_EQ(GDEFCORE_OK, Save("en", {{"title", {"Hi"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save("fr", {{"title", {"Salut"}}}));
  ASSERT_EQ(GDEFCORE_OK,
      ThroughPatch(catalog_, [&](GDEFCORE_Changeset * cs) {
        GDEFCORE_Tree * t = NULL;
        GDEFCORE_Result rc = gdefcore_tree_create(catalog_, &t);
        if (rc == GDEFCORE_OK) {
          rc = gdefcore_tree_save(cs, id_.data(), id_.size(), "fr", 2, t);
        }
        gdefcore_tree_free(t);
        return rc;
      }));
  EXPECT_EQ(Strings(), Values("fr", "title"));
  EXPECT_EQ(Strings{"Hi"}, Values("en", "title"));
}

} /* namespace */

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}/* A condition reads a language's own value where the record has one and the
 * source's where it has none, list item by list item and per-language list by
 * list; with no language it reads the source. */
TEST_F(Language, AConditionFallsBackToTheSource) {
  ASSERT_EQ(GDEFCORE_OK,
      Save("en", {{"title", {"Hello"}}, {"code", {"c1"}}, {"tags", {"a", "b"}},
                     {"words", {"one"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save("fr", {{"title", {"Bonjour"}}}));
  Items source = TagItems("en");
  ASSERT_EQ(2u, source.size());
  GDEFCORE_Tree * t = Read("fr");
  ASSERT_NE(nullptr, t);
  size_t at = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_tree_add(t, 0, "tags", 4, source[1].first, &at));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_set(t, at, NULL, 0, "B-fr", 4));
  ASSERT_EQ(GDEFCORE_OK, SaveTree("fr", t));
  gdefcore_tree_free(t);
  GDEFCORE_Request * req = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_request_create((const uint8_t *)kTenant, 1, 0,
      0, NULL, &req));
  auto holds = [&](const char * lang, const std::string & text) {
    GDEFCORE_Condition * cond = NULL;
    GDEFCORE_Condition_Error err;
    memset(&err, 0, sizeof err);
    err.size = sizeof err;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_condition_parse(text.data(), text.size(),
        &cond, &err)) << text;
    GDEFCORE_Condition_Subject subject;
    memset(&subject, 0, sizeof subject);
    subject.size = sizeof subject;
    subject.entity = id_.data();
    subject.entity_len = id_.size();
    subject.lang = lang;
    subject.lang_len = lang == NULL ? 0 : strlen(lang);
    int failed = 0;
    int out = gdefcore_condition_eval(catalog_, req, cond, &subject, &failed);
    EXPECT_EQ(0, failed) << text;
    gdefcore_condition_free(cond);
    return out;
  };
  EXPECT_TRUE(holds("fr", "(= field.title \"Bonjour\")"));
  EXPECT_FALSE(holds("fr", "(= field.title \"Hello\")"));
  EXPECT_TRUE(holds(NULL, "(= field.title \"Hello\")"));
  EXPECT_TRUE(holds("de", "(= field.title \"Hello\")"));
  EXPECT_TRUE(holds("fr", "(= field.code \"c1\")"));
  /* fr translates the second tag only, and has no words of its own. */
  EXPECT_TRUE(holds("fr", "(= field.tags \"a\")"));
  EXPECT_TRUE(holds("fr", "(= field.tags \"B-fr\")"));
  EXPECT_FALSE(holds("fr", "(= field.tags \"b\")"));
  EXPECT_TRUE(holds(NULL, "(= field.tags \"b\")"));
  EXPECT_TRUE(holds("fr", "(= field.words \"one\")"));
  /* An empty list of its own hides the source's. */
  t = Read("fr");
  ASSERT_NE(nullptr, t);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_set_list(t, 0, "words", 5));
  ASSERT_EQ(GDEFCORE_OK, SaveTree("fr", t));
  gdefcore_tree_free(t);
  EXPECT_FALSE(holds("fr", "(= field.words \"one\")"));
  EXPECT_TRUE(holds("de", "(= field.words \"one\")"));
  gdefcore_request_destroy(req);
}


