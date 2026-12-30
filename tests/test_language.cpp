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
#include <ghoti.io/defiant-storage/snapshot.h>
#include <ghoti.io/defiant-storage/store.h>

#include <ghoti.io/defiant-storage-sqlite/model.h>

#include <gtest/gtest.h>
#include <sqlite3.h>

#include "declare_languages.h"
#include "fail_nth.h"
#include "grants_fixture.h"
#include "portable.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <filesystem>
#include <functional>
#include <map>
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

struct Flat {
  const char * field;
  Strings texts;
};

/* A flat save of one language into record @p id, applied. */
GDEFCORE_Result SaveFlat(GDEFCORE_Catalog * catalog, const std::string & id,
    const char * lang, const std::vector<Flat> & flat) {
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
  GDEFCORE_Result rc = gdefcore_changeset_prepare(catalog, NULL, 0, &cs);
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_entity_save(cs, id.data(), id.size(), lang, strlen(lang),
        values.data(), values.size());
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_changeset_apply(cs, NULL, 0);
  }
  gdefcore_changeset_destroy(cs);
  return rc;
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

  GDEFCORE_Result Save(const char * lang, const std::vector<Flat> & flat) {
    return SaveFlat(catalog_, id_, lang, flat);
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
  ASSERT_EQ(GDEFCORE_OK, DeclareLanguages(catalog_, "en fr de"));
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

namespace {

/* ---- what a read falls back through ------------------------------------- */

const char kDoc[] = "site.doc";

/* Each value as "text@language", read resolved. */
typedef Strings Shown;

class Fallback : public gfx::GrantsFixture {
 protected:
  std::string reader_;
  int title_indexed_ = 0; /* set before SetUp() to index `title` */

  void SetUp() override {
    gfx::GrantsFixture::SetUp();
    GDEFCORE_Field fields[6] = {
        Field("title", 0, 1, 0, 1),
        Field("summary", 0, 1, 0),
        Field("body", 0, 1, 0),
        Field("code", 0, 0, 0),
        Field("tags", 1, 1, 0),
        Field("words", 1, 0, 1),
    };
    fields[0].indexed = title_indexed_;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_type_define(catalog_, kDoc, strlen(kDoc),
            GDEFCORE_TYPE_CONTENT, fields, 6));
    Declare(gfx::Perm("Read docs", "read", GDEFCORE_ACCESS_ANY, kDoc));
    Declare(gfx::Perm("Read history", GDEFCORE_ACTION_REVISIONS_READ,
        GDEFCORE_ACCESS_ANY, kDoc));
    Role("members");
    Grant("members", "Read docs");
    Grant("members", "Read history");
    reader_ = Principal("members");
  }

  std::string NewDoc() {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, kDoc, strlen(kDoc), id, NULL));
    return id;
  }

  GDEFCORE_Result Save(const std::string & id, const char * lang,
      const std::vector<Flat> & flat) {
    return SaveFlat(catalog_, id, lang, flat);
  }

  /* Store core.languages, saying why not in @p why. */
  GDEFCORE_Result Declared(const std::string & list,
      std::string * why = NULL) {
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Result rc = gdefcore_settings_declare(catalog_);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_prepare(catalog_, NULL, 0, &cs);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_settings_stage(cs, GDEFCORE_SETTING_LANGUAGES,
          strlen(GDEFCORE_SETTING_LANGUAGES), list.data(), list.size(), NULL);
    }
    if (why != NULL && cs != NULL) {
      size_t n = 0;
      const char * text = gdefcore_changeset_refusal(cs, &n);
      why->assign(text == NULL ? "" : text, n);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, "core.setting", 12);
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  GDEFCORE_Request * In(const char * lang) {
    GDEFCORE_Request * r = Req(reader_);
    if (lang != NULL) {
      EXPECT_EQ(GDEFCORE_OK,
          gdefcore_request_set_language(r, lang, strlen(lang)));
    }
    return r;
  }

  static Shown Zip(GDEFCORE_Catalog * catalog, char ** texts, size_t * lens,
      size_t count, char ** langs) {
    Shown out;
    for (size_t i = 0; i < count; i++) {
      out.push_back(std::string(texts[i], lens[i]) + "@" +
          (langs == NULL ? "" : langs[i]));
    }
    gdefcore_values_free(catalog, texts, lens, count);
    gdefcore_values_free(catalog, langs, NULL, langs == NULL ? 0 : count);
    return out;
  }

  Shown Get(GDEFCORE_Request * r, const std::string & id, const char * field,
      const char * lang = NULL) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t count = 0;
    char ** langs = NULL;
    GDEFCORE_Result rc = gdefcore_access_read(catalog_, r, id.data(),
        id.size(), lang, lang == NULL ? 0 : strlen(lang), field,
        strlen(field), &texts, &lens, &count, NULL, &langs);
    if (rc != GDEFCORE_OK) {
      return Shown{rc == GDEFCORE_ERR_INVALID ? "<invalid>" : "<error>"};
    }
    return Zip(catalog_, texts, lens, count, langs);
  }

  /* The language of per-language list `words` in a tree read, or "-" when the
   * tree has no list. */
  std::string ListLanguage(GDEFCORE_Request * r, const std::string & id,
      size_t * out_items = NULL) {
    GDEFCORE_Tree * t = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_access_tree(catalog_, r, id.data(), id.size(), NULL, 0, &t));
    if (t == NULL) {
      return "<none>";
    }
    std::string out = "-";
    const char * lang = NULL;
    size_t n = 0;
    if (gdefcore_tree_has_list(t, 0, "words", 5) &&
        gdefcore_tree_list_language(t, 0, "words", 5, &lang, &n) ==
            GDEFCORE_OK) {
      out = std::string(lang, n);
    }
    if (out_items != NULL) {
      *out_items = gdefcore_tree_child_count(t, 0, "words", 5);
    }
    gdefcore_tree_free(t);
    return out;
  }

  uint64_t Head(const std::string & id) {
    uint64_t seq = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_revision(catalog_, id.data(), id.size(), &seq));
    return seq;
  }

  GDEFCORE_Tree * Exact(const std::string & id, const char * lang) {
    GDEFCORE_Tree * t = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_tree(catalog_, NULL, GDEFCORE_VIEW_CURRENT, id.data(),
            id.size(), lang, strlen(lang), &t))
        << lang;
    return t;
  }

  /* Translate the @p k-th tag of the source into @p lang. */
  void TranslateTag(const std::string & id, const char * lang, size_t k,
      const std::string & text) {
    GDEFCORE_Tree * source = Exact(id, "en");
    ASSERT_NE(nullptr, source);
    size_t at = 0;
    GDEFCORE_TreeItem it;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_child(source, 0, "tags", 4, k, &at));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_item(source, at, &it));
    GDEFCORE_Tree * t = Exact(id, lang);
    ASSERT_NE(nullptr, t);
    size_t mine = 0;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_tree_add(t, 0, "tags", 4, it.id, &mine));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_tree_set(t, mine, NULL, 0, text.data(), text.size()));
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_tree_save(cs, id.data(), id.size(), lang, strlen(lang), t));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
    gdefcore_tree_free(source);
    gdefcore_tree_free(t);
  }

  Strings List(GDEFCORE_Request * r, const char * lang,
      const char * filter, const char * sort, int flags) {
    GDEFCORE_Access_List q;
    memset(&q, 0, sizeof q);
    q.size = sizeof q;
    q.type_name = kDoc;
    q.type_name_len = strlen(kDoc);
    q.lang = lang;
    q.lang_len = lang == NULL ? 0 : strlen(lang);
    if (filter != NULL) {
      q.filter_field = "title";
      q.filter_field_len = 5;
      q.filter_text = filter;
      q.filter_text_len = strlen(filter);
    }
    if (sort != NULL) {
      q.sort_field = sort;
      q.sort_field_len = strlen(sort);
    }
    q.flags = flags;
    char ** ids = NULL;
    size_t n = 0;
    Strings out;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_access_list(catalog_, r, &q, &ids, &n));
    for (size_t i = 0; i < n; i++) {
      out.push_back(ids[i]);
    }
    gdefcore_access_free(catalog_, ids, n);
    return out;
  }

  std::string Key(GDEFCORE_Request * r) {
    char * k = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_access_render_key(catalog_, r, NULL, 0, NULL, 0, &k, &n));
    std::string out(k == NULL ? "" : k, n);
    gdefcore_text_free(catalog_, k);
    return out;
  }
};

/* ---- saved language copies ---------------------------------------------- */

typedef std::vector<Strings> Answers;
typedef std::map<std::string, int> CopyStates;

/* A site of "en fr fr-CA" whose `title` is indexed, on the memory backend
 * and on SQLite. */
class SavedCopies : public Fallback,
                    public ::testing::WithParamInterface<bool> {
 protected:
  std::string car_, apple_, zebra_, plane_;

  void SetUp() override {
    use_sqlite_ = GetParam();
    title_indexed_ = 1;
    Fallback::SetUp();
    if (HasFatalFailure()) {
      return;
    }
    ASSERT_EQ(GDEFCORE_OK, Declared("en fr fr-CA"));
    car_ = Doc("en", "Car");
    apple_ = Doc("en", "Apple");
    zebra_ = Doc("en", "Zebra");
    plane_ = Doc("fr", "Avion");
  }

  std::string Doc(const char * lang, const char * title) {
    std::string id = NewDoc();
    EXPECT_EQ(GDEFCORE_OK, Save(id, lang, {{"title", {title}}}));
    return id;
  }

  void Translate() {
    ASSERT_EQ(GDEFCORE_OK, Save(car_, "fr", {{"title", {"Voiture"}}}));
    ASSERT_EQ(GDEFCORE_OK, Save(car_, "fr-CA", {{"title", {"Char"}}}));
    ASSERT_EQ(GDEFCORE_OK, Save(apple_, "fr", {{"title", {"Pomme"}}}));
  }

  GDEFCORE_Result Set(const char * name, const std::string & value) {
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Result rc = gdefcore_changeset_prepare(catalog_, NULL, 0, &cs);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_settings_stage(cs, name, strlen(name), value.data(),
          value.size(), NULL);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, "core.setting", 12);
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  /* The id of the entity that holds setting @p name. */
  std::string SettingId(const char * name) {
    char ** ids = NULL;
    size_t n = 0;
    std::string out;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_ids(catalog_, "core.setting", 12, &ids, &n));
    for (size_t i = 0; i < n && out.empty(); i++) {
      if (SettingField(ids[i], "name") == name) {
        out = ids[i];
      }
    }
    gdefcore_ids_free(catalog_, ids, n);
    EXPECT_FALSE(out.empty()) << name;
    return out;
  }

  std::string SettingField(const std::string & id, const char * field) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t n = 0;
    std::string out;
    if (gdefcore_entity_values(catalog_, NULL, GDEFCORE_VIEW_CURRENT,
            id.data(), id.size(), "en", 2, field, strlen(field), &texts, &lens,
            &n) == GDEFCORE_OK &&
        n > 0) {
      out.assign(texts[0], lens[0]);
    }
    gdefcore_values_free(catalog_, texts, lens, n);
    return out;
  }

  /* One changeset of what @p stage stages, applied. */
  GDEFCORE_Result Apply(
      const std::function<GDEFCORE_Result(GDEFCORE_Changeset *)> & stage) {
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Result rc = gdefcore_changeset_prepare(catalog_, NULL, 0, &cs);
    if (rc == GDEFCORE_OK) {
      rc = stage(cs);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, "core.setting", 12);
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  GDEFCORE_Result Unpublish(const std::string & id) {
    return Apply([&](GDEFCORE_Changeset * cs) {
      return gdefcore_entity_unpublish(cs, id.data(), id.size());
    });
  }

  GDEFCORE_Result Publish(const std::string & id) {
    return Apply([&](GDEFCORE_Changeset * cs) {
      return gdefcore_entity_publish(cs, id.data(), id.size());
    });
  }

  GDEFCORE_Result Clear(const std::string & id) {
    return Apply([&](GDEFCORE_Changeset * cs) {
      return gdefcore_entity_clear(cs, id.data(), id.size());
    });
  }

  GDEFCORE_Result DraftValue(const std::string & id,
      const std::string & value) {
    const char * text = value.data();
    size_t len = value.size();
    GDEFCORE_Value v;
    memset(&v, 0, sizeof v);
    v.size = sizeof v;
    v.field = "value";
    v.field_len = 5;
    v.texts = &text;
    v.text_lens = &len;
    v.count = 1;
    return Apply([&](GDEFCORE_Changeset * cs) {
      return gdefcore_entity_save_draft(cs, id.data(), id.size(), "en", 2, &v,
          1);
    });
  }

  static void OneState(void * user, const GDEFCORE_Language_Copy * c) {
    (*static_cast<CopyStates *>(user))[std::string(c->chain, c->chain_len)] =
        c->ready;
  }

  CopyStates State() {
    CopyStates out;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_language_copies_state(catalog_, OneState, &out));
    return out;
  }

  /* What each language lists, sorted by title, whole and filtered. */
  Answers Results() {
    Answers out;
    for (const char * lang : {"en", "fr", "fr-CA"}) {
      GDEFCORE_Request * r = In(lang);
      out.push_back(List(r, NULL, NULL, "title", 0));
      for (const char * text : {"Zebra", "Pomme", "Voiture", "Char", "Zzz"}) {
        out.push_back(List(r, NULL, text, "title", 0));
      }
    }
    return out;
  }

  /* Build to the end, a record at a time, the answers the same throughout. */
  void Run() {
    const Answers want = Results();
    int remaining = 1;
    for (int i = 0; remaining != 0; i++) {
      ASSERT_LT(i, 200);
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_language_copies_run(catalog_, 1, &remaining));
      EXPECT_EQ(want, Results()) << "after step " << i;
    }
  }
};

INSTANTIATE_TEST_SUITE_P(Stores, SavedCopies, ::testing::Bool(),
    [](const ::testing::TestParamInfo<bool> & p) {
      return std::string(p.param ? "Sqlite" : "Memory");
    });

TEST_P(SavedCopies, TheyFollowTheSettingsAndNeverChangeAnAnswer) {
  EXPECT_EQ(CopyStates{}, State()) << "nothing is translated yet";
  Translate();
  ASSERT_FALSE(HasFatalFailure());
  const CopyStates pending{{"fr", 0}, {"fr-CA,fr", 0}};
  const CopyStates ready{{"fr", 1}, {"fr-CA,fr", 1}};
  EXPECT_EQ(pending, State());
  GDEFCORE_Request * fr = In("fr");
  EXPECT_EQ(Strings{apple_}, List(fr, NULL, "Pomme", "title", 0));
  const Answers before = Results();
  Run();
  EXPECT_EQ(ready, State());
  EXPECT_EQ(before, Results());

  ASSERT_EQ(GDEFCORE_OK, Set(GDEFCORE_SETTING_LANGUAGE_COPIES, "false"));
  EXPECT_EQ(CopyStates{}, State());
  EXPECT_EQ(before, Results());
  Run();
  EXPECT_EQ(CopyStates{}, State()) << "a run with copies off builds none";

  ASSERT_EQ(GDEFCORE_OK, Set(GDEFCORE_SETTING_LANGUAGE_COPIES, "true"));
  EXPECT_EQ(pending, State());
  EXPECT_EQ(before, Results());
  Run();
  EXPECT_EQ(ready, State());

  ASSERT_EQ(GDEFCORE_OK, Declared("en fr"));
  EXPECT_EQ((CopyStates{{"fr", 1}}), State());
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr fr-CA"));
  EXPECT_EQ((CopyStates{{"fr", 1}, {"fr-CA,fr", 0}}), State());
  EXPECT_EQ(before, Results());
  Run();
  EXPECT_EQ(ready, State());
}

TEST_P(SavedCopies, ClearingAndUnpublishingTheSettingsChangeTheCopiesAtOnce) {
  Translate();
  ASSERT_FALSE(HasFatalFailure());
  const CopyStates pending{{"fr", 0}, {"fr-CA,fr", 0}};
  ASSERT_EQ(GDEFCORE_OK, Set(GDEFCORE_SETTING_LANGUAGE_COPIES, "false"));
  EXPECT_EQ(CopyStates{}, State());
  const std::string copies = SettingId(GDEFCORE_SETTING_LANGUAGE_COPIES);
  ASSERT_EQ(GDEFCORE_OK, Unpublish(copies));
  EXPECT_EQ(pending, State()) << "unpublished: the default, on";
  ASSERT_EQ(GDEFCORE_OK, Publish(copies));
  EXPECT_EQ(CopyStates{}, State()) << "published: off again";
  ASSERT_EQ(GDEFCORE_OK, Clear(copies));
  EXPECT_EQ(pending, State()) << "cleared: the default";

  const std::string languages = SettingId(GDEFCORE_SETTING_LANGUAGES);
  ASSERT_EQ(GDEFCORE_OK, Unpublish(languages));
  EXPECT_EQ(CopyStates{}, State()) << "no language is declared";
  ASSERT_EQ(GDEFCORE_OK, Publish(languages));
  EXPECT_EQ(pending, State());
  ASSERT_EQ(GDEFCORE_OK, Clear(languages));
  EXPECT_EQ(CopyStates{}, State());
}

/* A draft changes no setting, so it changes no copy until it is published. */
TEST_P(SavedCopies, ADraftOfASettingChangesNoCopy) {
  Translate();
  ASSERT_FALSE(HasFatalFailure());
  const CopyStates pending{{"fr", 0}, {"fr-CA,fr", 0}};
  const std::string languages = SettingId(GDEFCORE_SETTING_LANGUAGES);
  ASSERT_EQ(GDEFCORE_OK, DraftValue(languages, "en fr"));
  EXPECT_EQ(pending, State());
  ASSERT_EQ(GDEFCORE_OK, Publish(languages));
  EXPECT_EQ((CopyStates{{"fr", 0}}), State());

  ASSERT_EQ(GDEFCORE_OK, Set(GDEFCORE_SETTING_LANGUAGE_COPIES, "false"));
  const std::string copies = SettingId(GDEFCORE_SETTING_LANGUAGE_COPIES);
  ASSERT_EQ(GDEFCORE_OK, DraftValue(copies, "true"));
  EXPECT_EQ(CopyStates{}, State());
  ASSERT_EQ(GDEFCORE_OK, Publish(copies));
  EXPECT_EQ((CopyStates{{"fr", 0}}), State());
}

/* One record of a setting cleared and another saved, in either order: the
 * saved value is what is left. */
TEST_P(SavedCopies, TheOrderAChangesetTouchesASettingInDoesNotMatter) {
  Translate();
  ASSERT_FALSE(HasFatalFailure());
  ASSERT_EQ(GDEFCORE_OK, Set(GDEFCORE_SETTING_LANGUAGE_COPIES, "false"));
  std::string held = SettingId(GDEFCORE_SETTING_LANGUAGE_COPIES);
  const std::string group = SettingField(held, "group");
  for (const bool clear_first : {true, false}) {
    char made[GDEFCORE_PUBLIC_ID_LEN + 1];
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_create(catalog_, "core.setting", 12,
        made, NULL));
    const std::string next = made;
    const char * text[3] = {GDEFCORE_SETTING_LANGUAGE_COPIES, group.c_str(),
        "false"};
    size_t len[3] = {strlen(text[0]), group.size(), 5};
    const char * const field[3] = {"name", "group", "value"};
    GDEFCORE_Value v[3];
    memset(v, 0, sizeof v);
    for (int i = 0; i < 3; i++) {
      v[i].size = sizeof v[i];
      v[i].field = field[i];
      v[i].field_len = strlen(field[i]);
      v[i].texts = &text[i];
      v[i].text_lens = &len[i];
      v[i].count = 1;
    }
    ASSERT_EQ(GDEFCORE_OK, Apply([&](GDEFCORE_Changeset * cs) {
      GDEFCORE_Result rc = GDEFCORE_OK;
      for (int step = 0; rc == GDEFCORE_OK && step < 2; step++) {
        rc = (step == 0) == clear_first
                 ? gdefcore_entity_clear(cs, held.data(), held.size())
                 : gdefcore_entity_save(cs, next.data(), next.size(), "en", 2,
                       v, 3);
      }
      return rc;
    })) << clear_first;
    EXPECT_EQ(CopyStates{}, State()) << "clear first: " << clear_first;
    held = next;
  }
}

/* An import wants no chain: the first run takes them from the settings. */
TEST_P(SavedCopies, ARunAfterAnImportBuildsTheCopiesTheSettingsAskFor) {
  Translate();
  ASSERT_FALSE(HasFatalFailure());
  size_t tn = 0;
  const char * tenant = (const char *)gdefcore_catalog_tenant(catalog_, &tn);
  uint8_t * bytes = NULL;
  size_t len = 0;
  ASSERT_EQ(GDEFSTOR_OK,
      gdefstor_snapshot_export(store_, tenant, tn, NULL, &bytes, &len));
  GDEFSTOR_Store * copy = NULL;
  ASSERT_EQ(GDEFSMEMORY_OK, gdefsmemory_store_create(NULL, NULL, &copy));
  ASSERT_EQ(GDEFSTOR_OK,
      gdefstor_snapshot_import(copy, tenant, tn, bytes, len, NULL));
  GDEFCORE_Catalog * other = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_catalog_open(copy, (const uint8_t *)tenant,
      tn, NULL, NULL, &other));
  CopyStates state;
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_language_copies_state(other, OneState, &state));
  EXPECT_EQ(CopyStates{}, state);
  int remaining = 1;
  for (int i = 0; remaining != 0 && i < 200; i++) {
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_language_copies_run(other, 10, &remaining));
  }
  EXPECT_EQ(0, remaining);
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_language_copies_state(other, OneState, &state));
  EXPECT_EQ((CopyStates{{"fr", 1}, {"fr-CA,fr", 1}}), state);
  gdefcore_catalog_destroy(other);
  gdefstor_store_destroy(copy);
  gdefstor_bytes_free(NULL, bytes);
}

TEST_P(SavedCopies, ARunDuringAHeldWriteHasWorkLeft) {
  Translate();
  ASSERT_FALSE(HasFatalFailure());
  size_t tn = 0;
  const char * tenant = (const char *)gdefcore_catalog_tenant(catalog_, &tn);
  GDEFSTOR_Write * held = NULL;
  ASSERT_EQ(GDEFSTOR_OK,
      gdefstor_write_begin(store_, tenant, tn, NULL, &held));
  int remaining = 0;
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_language_copies_run(catalog_, 10, &remaining));
  EXPECT_NE(0, remaining);
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_abort(held));
}

/* What runs once, just before the wrapped backend begins a write. */
static std::function<void()> g_before_begin;
static decltype(GDEFSTOR_ModelBackend::begin) g_begin;

static GDEFSTOR_Result BeginAfterAnother(void * ctx, const char * tenant,
    size_t tenant_len, void ** out_txn) {
  if (g_before_begin) {
    std::function<void()> first;
    first.swap(g_before_begin);
    first();
  }
  return g_begin(ctx, tenant, tenant_len, out_txn);
}

/* Another process turns copies off after a run has started and before its
 * write reaches the database: the run must not put the older chains back. */
TEST_P(SavedCopies, ARunDoesNotPutBackWhatAnotherProcessJustChanged) {
  if (!GetParam()) {
    GTEST_SKIP() << "a memory store has one process";
  }
  Translate();
  ASSERT_FALSE(HasFatalFailure());
  size_t tn = 0;
  const uint8_t * tenant = gdefcore_catalog_tenant(catalog_, &tn);
  GDEFSSQLITE_ModelOptions o;
  gdefssqlite_model_options_default(&o);
  o.synchronous = GDEFSSQLITE_SYNC_OFF;
  GDEFSTOR_ModelBackend mb;
  ASSERT_EQ(GDEFSSQLITE_OK,
      gdefssqlite_model_backend(sqlite_dir_.c_str(), &o, NULL, &mb));
  g_begin = mb.begin;
  mb.begin = BeginAfterAnother;
  GDEFSTOR_Store * second = NULL;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_store_open(&mb, NULL, NULL, &second));
  GDEFCORE_Catalog * other = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_catalog_open(second, tenant, tn, NULL, NULL, &other));
  bool changed = false;
  g_before_begin = [&] {
    changed =
        Set(GDEFCORE_SETTING_LANGUAGE_COPIES, "false") == GDEFCORE_OK;
  };
  int remaining = 0;
  EXPECT_EQ(GDEFCORE_OK, gdefcore_language_copies_run(other, 10, &remaining));
  g_before_begin = nullptr;
  EXPECT_TRUE(changed);
  EXPECT_EQ(CopyStates{}, State());
  gdefcore_catalog_destroy(other);
  gdefstor_store_destroy(second);
}

/* A copy written over from outside changes what its languages filter by,
 * which is how the reading is seen; turning copies off stops the reading at
 * once. */
TEST_P(SavedCopies, AReadyCopyIsReadUntilCopiesAreTurnedOff) {
  if (!GetParam()) {
    GTEST_SKIP() << "the memory backend's queries read no copy";
  }
  Translate();
  ASSERT_FALSE(HasFatalFailure());
  Run();
  std::string file;
  for (const auto & e : std::filesystem::directory_iterator(sqlite_dir_)) {
    if (e.path().extension() == ".db") {
      file = e.path().string();
    }
  }
  sqlite3 * db = nullptr;
  ASSERT_EQ(SQLITE_OK,
      sqlite3_open_v2(file.c_str(), &db, SQLITE_OPEN_READWRITE, nullptr));
  auto column = [&](const std::string & sql, int at) {
    Strings out;
    sqlite3_stmt * st = nullptr;
    EXPECT_EQ(SQLITE_OK,
        sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr));
    while (st != nullptr && sqlite3_step(st) == SQLITE_ROW) {
      out.push_back((const char *)sqlite3_column_text(st, at));
    }
    sqlite3_finalize(st);
    return out;
  };
  Strings tables = column("SELECT name FROM sqlite_schema WHERE type = "
                          "'table' AND name GLOB 't[0-9]*_l[0-9]*'",
      0);
  ASSERT_FALSE(tables.empty());
  for (const std::string & t : tables) {
    for (const std::string & c : column("PRAGMA table_info(\"" + t + "\")", 1)) {
      if (c[0] != 'v') {
        continue;
      }
      std::string sql = "UPDATE \"" + t + "\" SET \"" + c + "\" = '" +
          (c.back() == 'f' ? "zzz" : "Zzz") + "'";
      EXPECT_EQ(SQLITE_OK,
          sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr));
    }
  }
  sqlite3_close_v2(db);
  for (const char * lang : {"fr", "fr-CA"}) {
    EXPECT_FALSE(List(In(lang), NULL, "Zzz", "title", 0).empty()) << lang;
  }
  EXPECT_TRUE(List(In("en"), NULL, "Zzz", "title", 0).empty())
      << "en is no translation";
  ASSERT_EQ(GDEFCORE_OK, Set(GDEFCORE_SETTING_LANGUAGE_COPIES, "false"));
  for (const char * lang : {"fr", "fr-CA"}) {
    EXPECT_TRUE(List(In(lang), NULL, "Zzz", "title", 0).empty()) << lang;
  }
}

TEST_F(Fallback, EachValueComesFromTheFirstLanguageThatHasIt) {
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr fr-CA de"));
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK,
      Save(id, "en", {{"title", {"T"}}, {"summary", {"S"}}, {"body", {"B"}},
                         {"code", {"c"}}, {"tags", {"a", "b", "c"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(id, "fr", {{"title", {"T-fr"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(id, "fr-CA", {{"summary", {"S-ca"}}}));
  TranslateTag(id, "fr", 1, "b-fr");
  GDEFCORE_Request * r = In("fr-CA");
  EXPECT_EQ((Shown{"T-fr@fr"}), Get(r, id, "title"));
  EXPECT_EQ((Shown{"S-ca@fr-CA"}), Get(r, id, "summary"));
  EXPECT_EQ((Shown{"B@en"}), Get(r, id, "body"));
  EXPECT_EQ((Shown{"c@en"}), Get(r, id, "code"));
  EXPECT_EQ((Shown{"a@en", "b-fr@fr", "c@en"}), Get(r, id, "tags"));
  /* The tree says the same. */
  GDEFCORE_Tree * t = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_access_tree(catalog_, r, id.data(), id.size(), NULL, 0, &t));
  const char * lang = NULL;
  size_t n = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_tree_value_language(t, 0, "title", 5, &lang, &n));
  EXPECT_EQ("fr", std::string(lang, n));
  size_t at = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_child(t, 0, "tags", 4, 1, &at));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_tree_value_language(t, at, NULL, 0, &lang, &n));
  EXPECT_EQ("fr", std::string(lang, n));
  gdefcore_tree_free(t);
  /* An exact read says nothing of languages, and reads no other. */
  t = Exact(id, "fr-CA");
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_tree_value_language(t, 0, "summary", 7, &lang, &n));
  const char * text = NULL;
  EXPECT_TRUE(gdefcore_tree_get(t, 0, "title", 5, &text, &n) != GDEFCORE_OK ||
      text == NULL);
  gdefcore_tree_free(t);
  /* Undeclared: es-MX reads the source, fr-BE the fr chain. */
  EXPECT_EQ((Shown{"T@en"}), Get(In("es-MX"), id, "title"));
  EXPECT_EQ((Shown{"T-fr@fr"}), Get(In("fr-BE"), id, "title"));
  /* A request with no language reads the site's default. */
  EXPECT_EQ((Shown{"T@en"}), Get(In(NULL), id, "title"));
}

TEST_F(Fallback, NothingDeclaredReadsAsEnglishOnly) {
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(id, "en", {{"title", {"T"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(id, "fr", {{"title", {"T-fr"}}}));
  EXPECT_EQ((Shown{"T@en"}), Get(In("fr"), id, "title"));
  /* The language of new records is English too. */
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t n = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_language_default(catalog_, tag, &n));
  EXPECT_STREQ("en", tag);
}

TEST_F(Fallback, TheSourceStopsTheChain) {
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr fr-CA de"));
  /* Source fr, translated into en only: fr-CA reads the fr value. */
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(id, "fr", {{"title", {"Titre"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(id, "en", {{"title", {"Title"}}}));
  EXPECT_EQ((Shown{"Titre@fr"}), Get(In("fr-CA"), id, "title"));
  EXPECT_EQ((Shown{"Title@en"}), Get(In("en"), id, "title"));
  /* Source fr-CA with no list of its own: fr's list is past the source. */
  std::string ca = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(ca, "fr-CA", {{"title", {"Titre"}}}));
  ASSERT_EQ(GDEFCORE_OK,
      Save(ca, "fr", {{"title", {"T"}}, {"words", {"a"}}}));
  EXPECT_EQ("-", ListLanguage(In("fr-CA"), ca));
  EXPECT_EQ((Shown{"Titre@fr-CA"}), Get(In("fr-CA"), ca, "title"));
  /* A value the source lacks: read where set, absent elsewhere. */
  std::string lacks = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(lacks, "en", {{"title", {"T"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(lacks, "fr", {{"summary", {"R"}}}));
  EXPECT_EQ((Shown{"R@fr"}), Get(In("fr"), lacks, "summary"));
  EXPECT_EQ((Shown{"<invalid>"}), Get(In("de"), lacks, "summary"));
}

TEST_F(Fallback, APerLanguageListFallsBackWhole) {
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr fr-CA"));
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK,
      Save(id, "en", {{"title", {"T"}}, {"words", {"x", "y"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(id, "fr", {{"words", {"a"}}}));
  size_t items = 9;
  EXPECT_EQ("fr", ListLanguage(In("fr-CA"), id, &items));
  EXPECT_EQ(1u, items);
  EXPECT_EQ((Shown{"a@fr"}), Get(In("fr-CA"), id, "words"));
  ASSERT_EQ(GDEFCORE_OK, Save(id, "fr-CA", {{"words", {}}}));
  EXPECT_EQ("fr-CA", ListLanguage(In("fr-CA"), id, &items));
  EXPECT_EQ(0u, items);
}

TEST_F(Fallback, ATagHasOneSpelling) {
  GDEFCORE_Request * r = In("FR-ca");
  size_t n = 0;
  const char * got = gdefcore_request_language(r, &n);
  ASSERT_NE(nullptr, got);
  EXPECT_EQ("fr-CA", std::string(got, n));
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr-ca es-mx"));
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(id, "en", {{"title", {"T"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(id, "ES-mx", {{"title", {"M"}}}));
  char ** langs = NULL;
  size_t * lens = NULL;
  size_t count = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_languages(catalog_, id.data(), id.size(), &langs, &lens,
          &count));
  Strings stored;
  for (size_t i = 0; i < count; i++) {
    stored.push_back(std::string(langs[i], lens[i]));
  }
  gdefcore_values_free(catalog_, langs, lens, count);
  EXPECT_NE(stored.end(), std::find(stored.begin(), stored.end(), "es-MX"));
  EXPECT_EQ(2u, stored.size());
  EXPECT_EQ((Shown{"M@es-MX"}), Get(In("es-mx"), id, "title", "es-MX"));

  /* A patch naming fr-ca stages fr-CA. */
  auto patched = [&](bool both) {
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Changeset * parsed = NULL;
    GDEFCORE_Patch * files = NULL;
    size_t nfiles = 0;
    GDEFCORE_Result rc = gdefcore_changeset_prepare(catalog_, NULL, 0, &cs);
    if (rc == GDEFCORE_OK) {
      std::vector<const char *> t = {"Ca", "Resume"};
      std::vector<size_t> tn = {2, 6};
      GDEFCORE_Value v[2];
      memset(v, 0, sizeof v);
      for (int i = 0; i < 2; i++) {
        v[i].size = sizeof v[i];
        v[i].field = i == 0 ? "title" : "summary";
        v[i].field_len = strlen(v[i].field);
        v[i].texts = &t[i];
        v[i].text_lens = &tn[i];
        v[i].count = 1;
      }
      rc = gdefcore_entity_save(cs, id.data(), id.size(), "fr-CA", 5, v, 2);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_serialize(cs, &files, &nfiles);
    }
    size_t renamed = 0;
    for (size_t f = 0; rc == GDEFCORE_OK && f < nfiles; f++) {
      std::string path(files[f].path, files[f].path_len);
      size_t at = path.find("/fr-CA/");
      if (at != std::string::npos && (!both || renamed == 0)) {
        memcpy(files[f].path + at, "/fr-ca/", 7);
        renamed++;
      }
    }
    EXPECT_GT(renamed, 0u);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_parse(catalog_, files, nfiles, NULL, &parsed);
    }
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(parsed, NULL, 0);
    }
    gdefcore_patch_free(catalog_, files, nfiles);
    gdefcore_changeset_destroy(parsed);
    gdefcore_changeset_destroy(cs);
    return rc;
  };
  /* Two spellings of one language in a changeset: refused. */
  EXPECT_EQ(GDEFCORE_ERR_CORRUPT, patched(true));
  ASSERT_EQ(GDEFCORE_OK, patched(false));
  EXPECT_EQ((Shown{"Ca@fr-CA"}), Get(In("fr-CA"), id, "title"));
}

TEST_F(Fallback, ABadTagIsRefusedAndNothingIsRead) {
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(id, "en", {{"title", {"T"}}}));
  GDEFCORE_Request * r = In("en");
  for (const std::string & bad :
      {std::string(), std::string(36, 'a'), std::string("fr_CA"),
          std::string("-fr"), std::string("fr-"), std::string("1a")}) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t count = 7;
    char ** langs = NULL;
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        gdefcore_access_read(catalog_, r, id.data(), id.size(), bad.data(),
            bad.size(), "title", 5, &texts, &lens, &count, NULL, &langs))
        << bad;
    EXPECT_EQ(nullptr, texts);
    GDEFCORE_Tree * t = NULL;
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        gdefcore_access_tree(catalog_, r, id.data(), id.size(), bad.data(),
            bad.size(), &t));
    EXPECT_EQ(nullptr, t);
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        gdefcore_request_set_language(r, bad.data(), bad.size()));
    EXPECT_EQ(GDEFCORE_ERR_INVALID, Save(id, bad.c_str(), {{"title", {"x"}}}))
        << bad;
  }
}

TEST_F(Fallback, ADeclarationThatIsNotOneIsNotSaved) {
  std::string many;
  for (int i = 0; i < 65; i++) {
    many += std::string(i == 0 ? "" : " ") + "a" +
        (char)('a' + i / 26) + (char)('a' + i % 26);
  }
  const std::pair<std::string, std::string> bad[] = {
      {"en f_r", "f_r"},
      {"en fr EN", "en"},
      {"", ""},
      {many, ""},
      {"en a-b1-c2-d3-e4-f5-g6-h7-i8", "a-b1-c2"},
  };
  for (const auto & c : bad) {
    std::string why;
    EXPECT_EQ(GDEFCORE_ERR_INVALID, Declared(c.first, &why)) << c.first;
    EXPECT_FALSE(why.empty()) << c.first;
    EXPECT_NE(std::string::npos, why.find(c.second)) << why;
  }
  ASSERT_EQ(GDEFCORE_OK, Declared("EN fr-ca"));
  char * value = NULL;
  size_t n = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_settings_get(catalog_, GDEFCORE_SETTING_LANGUAGES,
          strlen(GDEFCORE_SETTING_LANGUAGES), &value, &n, NULL));
  EXPECT_EQ("en fr-CA", std::string(value, n));
  gdefcore_text_free(catalog_, value);
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  ASSERT_EQ(GDEFCORE_OK, gdefcore_language_default(catalog_, tag, &n));
  EXPECT_STREQ("en", tag);
}

TEST_F(Fallback, ALanguageTakenOutOfTheListIsSkippedAndKept) {
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr fr-CA"));
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(id, "en", {{"title", {"T"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(id, "fr", {{"title", {"T-fr"}}}));
  EXPECT_EQ((Shown{"T-fr@fr"}), Get(In("fr-CA"), id, "title"));
  std::string before = Key(In("fr-CA"));
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr-CA"));
  EXPECT_EQ((Shown{"T@en"}), Get(In("fr-CA"), id, "title"));
  EXPECT_NE(before, Key(In("fr-CA")));
  GDEFCORE_Tree * t = Exact(id, "fr");
  const char * text = NULL;
  size_t n = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_get(t, 0, "title", 5, &text, &n));
  EXPECT_EQ("T-fr", std::string(text, n));
  gdefcore_tree_free(t);
}

TEST_F(Fallback, ARenderKeyCoversTheLanguageRead) {
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr"));
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(id, "en", {{"title", {"T"}}}));
  EXPECT_NE(Key(In("en")), Key(In("fr")));
  /* The request's own chain, however it is asked for. */
  GDEFCORE_Request * r = In("fr");
  Get(r, id, "title");
  Get(r, id, "title", "FR");
  EXPECT_EQ(1, gdefcore_request_cacheable(r));
  /* Another chain: no key of this request covers it. */
  Get(r, id, "title", "en");
  EXPECT_EQ(0, gdefcore_request_cacheable(r));
  GDEFCORE_Request * l = In("fr");
  List(l, "en", NULL, NULL, 0);
  EXPECT_EQ(0, gdefcore_request_cacheable(l));
}

TEST_F(Fallback, AListFiltersAndSortsByTheValueShown) {
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr fr-CA"));
  std::string a = NewDoc();
  std::string b = NewDoc();
  std::string c = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(a, "en", {{"title", {"m"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(b, "en", {{"title", {"n"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(c, "en", {{"title", {"o"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(c, "fr", {{"title", {"a"}}}));
  for (int flags : {0, (int)GDEFCORE_ACCESS_LIST_EVALUATE}) {
    EXPECT_EQ((Strings{c, a, b}), List(In("fr-CA"), NULL, NULL, "title", flags))
        << flags;
    EXPECT_EQ((Strings{a, b, c}), List(In("en"), NULL, NULL, "title", flags))
        << flags;
    EXPECT_EQ(Strings{c}, List(In("fr-CA"), NULL, "a", NULL, flags)) << flags;
    EXPECT_EQ(Strings(), List(In("fr-CA"), NULL, "o", NULL, flags)) << flags;
    EXPECT_EQ(Strings{a}, List(In("fr-CA"), NULL, "m", NULL, flags)) << flags;
  }
}

/* The store's query and core's composing of a tree are two implementations of
 * one rule: over generated records they give one answer. */
TEST_F(Fallback, TheStoreAndTheTreeAgreeOnWhatIsShown) {
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr fr-CA de"));
  const char * const langs[] = {"en", "fr", "fr-CA", "de"};
  uint32_t seed = 12345;
  auto next = [&](uint32_t n) {
    seed = seed * 1103515245u + 12345u;
    return (seed >> 16) % n;
  };
  std::vector<std::string> ids;
  for (int i = 0; i < 40; i++) {
    std::string id = NewDoc();
    const char * source = langs[next(4)];
    ASSERT_EQ(GDEFCORE_OK,
        Save(id, source, {{"title", {"v" + std::to_string(next(4))}}}));
    for (const char * lang : langs) {
      if (strcmp(lang, source) != 0 && next(2) == 0) {
        ASSERT_EQ(GDEFCORE_OK,
            Save(id, lang, {{"title", {"v" + std::to_string(next(4))}}}));
      }
    }
    ids.push_back(id);
  }
  for (const char * lang : {"en", "fr", "fr-CA", "de", "es"}) {
    GDEFCORE_Request * r = In(lang);
    std::map<std::string, std::string> shown;
    for (const std::string & id : ids) {
      Shown got = Get(r, id, "title");
      ASSERT_EQ(1u, got.size());
      shown[id] = got[0].substr(0, got[0].find('@'));
    }
    for (int v = 0; v < 4; v++) {
      std::string want = "v" + std::to_string(v);
      std::set<std::string> expect;
      for (const std::string & id : ids) {
        if (shown[id] == want) {
          expect.insert(id);
        }
      }
      for (int flags : {0, (int)GDEFCORE_ACCESS_LIST_EVALUATE}) {
        Strings got = List(r, NULL, want.c_str(), NULL, flags);
        EXPECT_EQ(expect, std::set<std::string>(got.begin(), got.end()))
            << lang << " " << want << " " << flags;
      }
    }
  }
}

TEST_F(Fallback, ARevisionIsReadOverTheLanguagesItHeld) {
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr"));
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(id, "en", {{"title", {"T"}}}));
  uint64_t first = Head(id);
  ASSERT_EQ(GDEFCORE_OK, Save(id, "fr", {{"title", {"T-fr"}}}));
  uint64_t second = Head(id);
  auto at = [&](uint64_t seq) {
    int status = 0;
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t count = 0;
    char ** languages = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_access_revision_values(catalog_, In("fr"), id.data(),
            id.size(), seq, NULL, 0, "title", 5, &status, &texts, &lens,
            &count, &languages));
    return Zip(catalog_, texts, lens, count, languages);
  };
  EXPECT_EQ((Shown{"T@en"}), at(first));
  EXPECT_EQ((Shown{"T-fr@fr"}), at(second));
}

TEST_F(Fallback, AResolvedTreeIsNeverSaved) {
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr"));
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK,
      Save(id, "en", {{"title", {"T"}}, {"body", {"B"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(id, "fr", {{"title", {"T-fr"}}}));
  uint64_t head = Head(id);
  GDEFCORE_Tree * t = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_access_tree(catalog_, In("fr"), id.data(), id.size(), NULL, 0,
          &t));
  for (int draft = 0; draft < 2; draft++) {
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        draft ? gdefcore_tree_save_draft(cs, id.data(), id.size(), "fr", 2, t)
              : gdefcore_tree_save(cs, id.data(), id.size(), "fr", 2, t));
    size_t n = 0;
    const char * why = gdefcore_changeset_refusal(cs, &n);
    ASSERT_NE(nullptr, why);
    EXPECT_NE(std::string::npos, std::string(why, n).find("resolved"));
    gdefcore_changeset_destroy(cs);
  }
  gdefcore_tree_free(t);
  EXPECT_EQ(head, Head(id));
  /* The language's own tree saved unchanged is no revision and no row. */
  t = Exact(id, "fr");
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_tree_save(cs, id.data(), id.size(), "fr", 2, t));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
  gdefcore_changeset_destroy(cs);
  gdefcore_tree_free(t);
  EXPECT_EQ(head, Head(id));
}

TEST_F(Fallback, ARecordWithNoTranslationReadsItsSource) {
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr"));
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(id, "en", {{"title", {"T"}}}));
  GDEFCORE_Tree * t = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_access_tree(catalog_, In("fr"), id.data(), id.size(), NULL, 0,
          &t));
  const char * text = NULL;
  size_t n = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_get(t, 0, "title", 5, &text, &n));
  EXPECT_EQ("T", std::string(text, n));
  gdefcore_tree_free(t);
  /* A record the principal may not see is still not there. */
  t = NULL;
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_access_tree(catalog_, Req(Principal()), id.data(), id.size(),
          "fr", 2, &t));
}

TEST_F(Fallback, AGrantDecidesTheSameForEveryRequestLanguage) {
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr"));
  Declare(gfx::Perm("Read the hello one", "read", GDEFCORE_ACCESS_ANY, kDoc));
  Role("hello");
  ASSERT_EQ(GDEFCORE_OK,
      GrantWhen("hello", "Read the hello one", "(= field.title \"Hello\")"));
  std::string who = Principal("hello");
  std::string yes = NewDoc();
  std::string no = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(yes, "en", {{"title", {"Hello"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(yes, "fr", {{"title", {"Bonjour"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(no, "en", {{"title", {"Bye"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(no, "fr", {{"title", {"Hello"}}}));
  for (const char * lang : {"en", "fr"}) {
    GDEFCORE_Request * r = Req(who);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_request_set_language(r, lang, 2));
    EXPECT_NE((Shown{"<invalid>"}), Get(r, yes, "title")) << lang;
    EXPECT_EQ((Shown{"<invalid>"}), Get(r, no, "title")) << lang;
    for (int flags : {0, (int)GDEFCORE_ACCESS_LIST_EVALUATE}) {
      EXPECT_EQ(Strings{yes}, List(r, NULL, NULL, NULL, flags))
          << lang << flags;
    }
  }
}

TEST_F(Language, ATagIsPutInItsOneSpelling) {
  const std::pair<const char *, const char *> cases[] = {
      {"zh-HANT-tw", "zh-Hant-TW"}, {"en-x-AB", "en-x-ab"}};
  for (const auto & c : cases) {
    char out[GDEFCORE_LANGUAGE_TAG_SIZE];
    size_t n = 0;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_language_tag(c.first, strlen(c.first), out, &n));
    EXPECT_EQ(c.second, std::string(out, n));
  }
}

/* A patch is held to the configured max_languages, and to no smaller count of
 * its own. */
TEST_F(Language, APatchSpellsAsManyLanguagesAsTheLimitAllows) {
  GDEFCORE_Limits limits;
  gdefcore_limits_default(&limits);
  limits.max_languages = 100;
  GDEFCORE_Catalog * c = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_catalog_open(store_,
      (const uint8_t *)kTenant, 1, &limits, NULL, &c));
  GDEFCORE_Changeset * cs = NULL;
  GDEFCORE_Changeset * parsed = NULL;
  GDEFCORE_Patch * files = NULL;
  size_t count = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(c, NULL, 0, &cs));
  for (int i = 0; i < 70; i++) {
    const char tag[3] = {(char)('a' + i / 26), (char)('a' + i % 26), '\0'};
    ASSERT_EQ(GDEFCORE_OK, Stage(cs, id_, tag, "title", {"t"})) << tag;
  }
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_serialize(cs, &files, &count));
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_changeset_parse(c, files, count, &limits, &parsed));
  gdefcore_patch_free(c, files, count);
  gdefcore_changeset_destroy(parsed);
  gdefcore_changeset_destroy(cs);
  gdefcore_catalog_destroy(c);
}

/* A group shared by every language holds a translated value and a list of each
 * language's own; beside it a group of each language's own holds a list. Each
 * is read from the first language of the chain that has it. */
TEST_F(Fallback, AGroupIsReadPartByPart) {
  const char * const kPg = "site.pg";
  GDEFCORE_Field part[1] = {Field("t", 0, 0, 0)};
  GDEFCORE_Field section[2] = {Field("label", 0, 1, 0),
      Field("notes", 1, 0, 1)};
  GDEFCORE_Field block[1] = {Field("parts", 1, 0, 0)};
  block[0].type = GDEFSTOR_FIELD_GROUP;
  block[0].children = part;
  block[0].child_count = 1;
  GDEFCORE_Field top[2] = {Field("sections", 1, 0, 0),
      Field("blocks", 1, 0, 1)};
  top[0].type = GDEFSTOR_FIELD_GROUP;
  top[0].children = section;
  top[0].child_count = 2;
  top[1].type = GDEFSTOR_FIELD_GROUP;
  top[1].children = block;
  top[1].child_count = 1;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog_, kPg, strlen(kPg),
      GDEFCORE_TYPE_CONTENT, top, 2));
  Declare(gfx::Perm("Read pages", "read", GDEFCORE_ACCESS_ANY, kPg));
  Grant("members", "Read pages");
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr fr-CA"));
  char made[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_create(catalog_, kPg, strlen(kPg), made, NULL));
  const std::string id = made;
  auto add = [](GDEFCORE_Tree * t, size_t parent, const char * field,
                 uint64_t item) {
    size_t at = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_add(t, parent, field, strlen(field),
        item, &at));
    return at;
  };
  auto set = [](GDEFCORE_Tree * t, size_t at, const char * field,
                 const char * v) {
    EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_set(t, at, field,
        field == NULL ? 0 : strlen(field), v, strlen(v)));
  };
  auto save = [&](const char * lang, GDEFCORE_Tree * t) {
    GDEFCORE_Changeset * cs = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    GDEFCORE_Result rc = gdefcore_tree_save(cs, id.data(), id.size(), lang,
        strlen(lang), t);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, NULL, 0);
    }
    gdefcore_changeset_destroy(cs);
    gdefcore_tree_free(t);
    return rc;
  };
  auto blocks = [&](GDEFCORE_Tree * t, const char * value) {
    set(t, add(t, add(t, 0, "blocks", 0), "parts", 0), "t", value);
  };
  GDEFCORE_Tree * t = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &t));
  for (const char * k : {"0", "1"}) {
    size_t at = add(t, 0, "sections", 0);
    set(t, at, "label", (std::string("en") + k).c_str());
    set(t, add(t, at, "notes", 0), NULL, (std::string("n-en") + k).c_str());
  }
  blocks(t, "t-en");
  ASSERT_EQ(GDEFCORE_OK, save("en", t));
  uint64_t item[2] = {0, 0};
  t = Exact(id, "en");
  ASSERT_NE(nullptr, t);
  for (size_t k = 0; k < 2; k++) {
    size_t at = 0;
    GDEFCORE_TreeItem it;
    memset(&it, 0, sizeof it);
    it.size = sizeof it;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_child(t, 0, "sections", 8, k, &at));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_item(t, at, &it));
    item[k] = it.id;
  }
  gdefcore_tree_free(t);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &t));
  set(t, add(t, 0, "sections", item[0]), "label", "fr0");
  size_t second = add(t, 0, "sections", item[1]);
  set(t, second, "label", "fr1");
  size_t first = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_child(t, 0, "sections", 8, 0, &first));
  set(t, add(t, first, "notes", 0), NULL, "n-fr0");
  blocks(t, "t-fr");
  ASSERT_EQ(GDEFCORE_OK, save("fr", t));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_tree_create(catalog_, &t));
  second = add(t, 0, "sections", item[1]);
  set(t, second, "label", "ca1");
  set(t, add(t, second, "notes", 0), NULL, "n-ca1");
  ASSERT_EQ(GDEFCORE_OK, save("fr-CA", t));

  t = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_tree(catalog_, In("fr-CA"),
      id.data(), id.size(), NULL, 0, &t));
  auto text = [&](size_t at, const char * field) {
    const char * v = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_tree_get(t, at, field,
        field == NULL ? 0 : strlen(field), &v, &n));
    return std::string(v == NULL ? "" : v, n);
  };
  auto listed = [&](size_t at, const char * field) {
    const char * v = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_tree_list_language(t, at, field, strlen(field), &v, &n));
    return std::string(v == NULL ? "" : v, n);
  };
  auto child = [&](size_t at, const char * field, size_t k) {
    size_t out = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_tree_child(t, at, field, strlen(field), k, &out));
    return out;
  };
  const char * const label[2] = {"fr0", "ca1"};
  const char * const note[2] = {"n-fr0", "n-ca1"};
  const char * const from[2] = {"fr", "fr-CA"};
  for (size_t k = 0; k < 2; k++) {
    size_t at = child(0, "sections", k);
    const char * lang = NULL;
    size_t n = 0;
    EXPECT_EQ(label[k], text(at, "label"));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_tree_value_language(t, at, "label", 5, &lang, &n));
    EXPECT_EQ(from[k], std::string(lang, n));
    ASSERT_EQ(1u, gdefcore_tree_child_count(t, at, "notes", 5));
    EXPECT_EQ(note[k], text(child(at, "notes", 0), NULL));
    EXPECT_EQ(from[k], listed(at, "notes"));
  }
  EXPECT_EQ("fr", listed(0, "blocks"));
  ASSERT_EQ(1u, gdefcore_tree_child_count(t, 0, "blocks", 6));
  EXPECT_EQ("t-fr", text(child(child(0, "blocks", 0), "parts", 0), "t"));
  gdefcore_tree_free(t);
}

TEST_F(Fallback, AListOfAFieldNotReadableNamesNoLanguage) {
  Declare(gfx::Perm("Read words", "read", GDEFCORE_ACCESS_ANY, kDoc,
      "words"));
  Role("editors");
  Grant("editors", "Read docs");
  Grant("editors", "Read words");
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr"));
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK,
      Save(id, "en", {{"title", {"T"}}, {"words", {"w"}}}));
  for (bool may : {false, true}) {
    GDEFCORE_Request * r = may ? Req(Principal("editors")) : In("fr");
    GDEFCORE_Tree * t = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_tree(catalog_, r, id.data(), id.size(), "fr", 2, &t));
    const char * lang = NULL;
    size_t n = 0;
    EXPECT_EQ(may, gdefcore_tree_has_list(t, 0, "words", 5) != 0);
    EXPECT_EQ(may,
        gdefcore_tree_list_language(t, 0, "words", 5, &lang, &n) ==
                GDEFCORE_OK &&
            n != 0);
    gdefcore_tree_free(t);
  }
}

TEST_F(Fallback, ARequestSeesTheDeclarationAsItIsNow) {
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr fr-CA"));
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(id, "en", {{"title", {"T"}}}));
  ASSERT_EQ(GDEFCORE_OK, Save(id, "fr", {{"title", {"T-fr"}}}));
  GDEFCORE_Request * r = In("fr-CA");
  EXPECT_EQ((Shown{"T-fr@fr"}), Get(r, id, "title"));
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr-CA"));
  EXPECT_EQ((Shown{"T@en"}), Get(r, id, "title"));
}

/* A type of the system's own reads the tag asked for, declared or not, so the
 * tag is part of a render key and another tag makes a request uncacheable. */
TEST_F(Fallback, TheTagAskedForIsPartOfTheRenderKey) {
  ASSERT_EQ(GDEFCORE_OK, Declared("en fr"));
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(id, "en", {{"title", {"T"}}}));
  EXPECT_NE(Key(In("fr")), Key(In("fr-BE")));
  GDEFCORE_Request * r = In("fr");
  Get(r, id, "title", "fr-BE");
  EXPECT_EQ(0, gdefcore_request_cacheable(r));
}

/* A revision read that fails says why: a value that could not be read is not
 * reported as absent. */
TEST_F(Fallback, ARevisionReadThatRunsOutOfMemorySaysSo) {
  std::string id = NewDoc();
  ASSERT_EQ(GDEFCORE_OK, Save(id, "en", {{"title", {"T"}}}));
  const uint64_t seq = Head(id);
  for (long at = 1;; at++) {
    ASSERT_LT(at, 100000);
    FailNth fail;
    GDEFCORE_Catalog * c = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_catalog_open(store_,
        (const uint8_t *)kTenant, 1, NULL, &fail.alloc, &c));
    gdefcore_catalog_bind_host(c, host_);
    int status = -1;
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t count = 0;
    char ** langs = NULL;
    fail.target = at;
    fail.armed = true;
    GDEFCORE_Result rc = gdefcore_access_revision_values(c, In("en"),
        id.data(), id.size(), seq, NULL, 0, "title", 5, &status, &texts,
        &lens, &count, &langs);
    bool hit = fail.seen >= at;
    fail.armed = false;
    if (rc == GDEFCORE_OK) {
      EXPECT_EQ(GDEFCORE_REVISION_SHOWN, status) << at;
      Zip(c, texts, lens, count, langs);
    }
    gdefcore_catalog_bind_host(c, NULL);
    gdefcore_catalog_destroy(c);
    if (!hit) {
      EXPECT_EQ(GDEFCORE_OK, rc);
      break;
    }
  }
}

/* A store whose reads of entities fail while the flag is set. */
bool g_fail_items = false;
GDEFSTOR_Result (*g_items)(void *, void *, const char *, size_t, uint64_t,
    uint64_t, const char *, size_t, const GDEFSTOR_ModelVisitor *) = NULL;

GDEFSTOR_Result FailingItems(void * ctx, void * txn, const char * tenant,
    size_t tenant_len, uint64_t row, uint64_t as_of, const char * language,
    size_t language_len, const GDEFSTOR_ModelVisitor * visitor) {
  return g_fail_items ? GDEFSTOR_ERR_IO
                      : g_items(ctx, txn, tenant, tenant_len, row, as_of,
                            language, language_len, visitor);
}

TEST(LanguageDeclaration, AReadOfItThatFailsIsNotTheDefault) {
  std::string dir =
      (std::filesystem::temp_directory_path() / "gdefcore-lang-XXXXXX")
          .string();
  ASSERT_NE(nullptr, mkdtemp(&dir[0]));
  GDEFSSQLITE_ModelOptions o;
  GDEFSTOR_ModelBackend mb;
  GDEFSTOR_Store * store = NULL;
  GDEFCORE_Catalog * catalog = NULL;
  gdefssqlite_model_options_default(&o);
  o.synchronous = GDEFSSQLITE_SYNC_OFF;
  ASSERT_EQ(GDEFSSQLITE_OK,
      gdefssqlite_model_backend(dir.c_str(), &o, NULL, &mb));
  g_fail_items = false;
  g_items = mb.items;
  mb.items = FailingItems;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_store_open(&mb, NULL, NULL, &store));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_catalog_open(store,
      (const uint8_t *)kTenant, 1, NULL, NULL, &catalog));
  ASSERT_EQ(GDEFCORE_OK, DeclareLanguages(catalog, "fr en"));
  char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t n = 0;
  g_fail_items = true;
  EXPECT_NE(GDEFCORE_OK, gdefcore_language_default(catalog, tag, &n));
  g_fail_items = false;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_language_default(catalog, tag, &n));
  EXPECT_STREQ("fr", tag);
  gdefcore_catalog_destroy(catalog);
  gdefstor_store_destroy(store);
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

} /* namespace */
