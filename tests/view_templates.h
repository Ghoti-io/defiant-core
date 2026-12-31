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
 * The templates a test stores for its views to draw with.
 */

#ifndef GHOTI_DEFCORE_TEST_VIEW_TEMPLATES_H
#define GHOTI_DEFCORE_TEST_VIEW_TEMPLATES_H

#include <ghoti.io/defiant-core/defiant-core.h>

#include <gtest/gtest.h>

#include <string.h>

#include <initializer_list>
#include <string>

namespace vdfx {

/* The id of the stored template called @p name, or "". */
inline std::string TemplateId(GDEFCORE_Catalog * catalog,
    const std::string & name) {
  char ** ids = NULL;
  size_t count = 0;
  std::string out;
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_entity_ids(catalog, "core.template", 13, &ids, &count));
  for (size_t i = 0; i < count && out.empty(); i++) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t n = 0;
    if (gdefcore_entity_values(catalog, NULL, GDEFCORE_VIEW_CURRENT, ids[i],
            strlen(ids[i]), "en", 2, "name", 4, &texts, &lens,
            &n) == GDEFCORE_OK &&
        n == 1 && name == std::string(texts[0], lens[0])) {
      out = ids[i];
    }
    gdefcore_values_free(catalog, texts, lens, n);
  }
  gdefcore_ids_free(catalog, ids, count);
  return out;
}

/* Stage what the template @p id holds. */
inline void StageTemplate(GDEFCORE_Changeset * cs, const std::string & id,
    const std::string & name, const std::string & body,
    const std::string & kind, bool draft = false) {
  static const char * const fields[3] = {"name", "body", "kind"};
  const char * texts[3] = {name.c_str(), body.c_str(), kind.c_str()};
  const size_t lens[3] = {name.size(), body.size(), kind.size()};
  GDEFCORE_Value values[3];
  memset(values, 0, sizeof values);
  for (int i = 0; i < 3; i++) {
    values[i].size = sizeof values[i];
    values[i].field = fields[i];
    values[i].field_len = strlen(fields[i]);
    values[i].texts = &texts[i];
    values[i].text_lens = &lens[i];
    values[i].count = 1;
  }
  ASSERT_EQ(GDEFCORE_OK,
      (draft ? gdefcore_entity_save_draft : gdefcore_entity_save)(cs,
          id.data(), id.size(), "en", 2, values, 3));
}

/* A template of its own, applied. */
inline std::string NewTemplate(GDEFCORE_Catalog * catalog,
    const std::string & name, const std::string & kind = "core.viewresult") {
  char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
  GDEFCORE_Changeset * cs = NULL;
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_entity_create(catalog, "core.template", 13, id, NULL));
  EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
  StageTemplate(cs, id, name, "x", kind);
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_changeset_apply(cs, "core.template", 13))
      << name;
  gdefcore_changeset_destroy(cs);
  return id;
}

/* Declare the type @p type with the text fields @p names, unless it is one. */
inline void DeclareTexts(GDEFCORE_Catalog * catalog, const char * type,
    std::initializer_list<const char *> names,
    std::initializer_list<const char *> many = {}) {
  int kind = 0;
  if (gdefcore_type_kind(catalog, type, strlen(type), &kind) == GDEFCORE_OK) {
    return;
  }
  GDEFCORE_Field fields[8];
  size_t n = 0;
  memset(fields, 0, sizeof fields);
  for (int list = 0; list < 2; list++) {
    for (const char * name : list ? many : names) {
      fields[n].size = sizeof fields[n];
      fields[n].name = name;
      fields[n].name_len = strlen(name);
      fields[n].many = list;
      n++;
    }
  }
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_type_define(catalog, type, strlen(type), GDEFCORE_TYPE_CONFIG,
          fields, n));
}

/* A template kind with one variable, unless one has the name. */
inline void DeclareKind(GDEFCORE_Catalog * catalog, const char * kind,
    const char * variable) {
  DeclareTexts(catalog, "core.template", {"name", "body", "kind"});
  DeclareTexts(catalog, "core.template-kind", {"name", "label", "version"},
      {"variables", "functions"});
  char ** ids = NULL;
  size_t count = 0;
  int there = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_ids(catalog, "core.template-kind", 18, &ids, &count));
  for (size_t i = 0; i < count; i++) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t n = 0;
    if (gdefcore_entity_values(catalog, NULL, GDEFCORE_VIEW_CURRENT, ids[i],
            strlen(ids[i]), "en", 2, "name", 4, &texts, &lens,
            &n) == GDEFCORE_OK &&
        n == 1 && std::string(kind) == std::string(texts[0], lens[0])) {
      there = 1;
    }
    gdefcore_values_free(catalog, texts, lens, n);
  }
  gdefcore_ids_free(catalog, ids, count);
  if (there) {
    return;
  }
  static const char * const fields[5] = {
      "name", "label", "version", "variables", "functions"};
  static const char * const functions[] = {
      "url 1", "url_in 2", "asset 1", "upper any", "lower any"};
  const char * const one = "1";
  const char * const * const texts[5] = {
      &kind, &kind, &one, &variable, functions};
  const size_t counts[5] = {1, 1, 1, 1, 5};
  size_t lens[5][5];
  GDEFCORE_Value values[5];
  memset(values, 0, sizeof values);
  for (int i = 0; i < 5; i++) {
    for (size_t k = 0; k < counts[i]; k++) {
      lens[i][k] = strlen(texts[i][k]);
    }
    values[i].size = sizeof values[i];
    values[i].field = fields[i];
    values[i].field_len = strlen(fields[i]);
    values[i].texts = texts[i];
    values[i].text_lens = lens[i];
    values[i].count = counts[i];
  }
  char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_create(catalog, "core.template-kind", 18, id, NULL));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_save(cs, id, strlen(id), "en", 2, values, 5));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_changeset_apply(cs, "core.template-kind", 18));
  gdefcore_changeset_destroy(cs);
}

/* The kind of a view's result, and a template of it under each of @p names
 * that has none. The render kit is installed only before a test has types of
 * its own, so this declares no more than a template needs. */
inline void StoreViewTemplates(GDEFCORE_Catalog * catalog,
    std::initializer_list<const char *> names = {"view-table"}) {
  DeclareKind(catalog, "core.viewresult", "view structure The result.");
  for (const char * name : names) {
    if (TemplateId(catalog, name).empty()) {
      NewTemplate(catalog, name);
    }
  }
}

} // namespace vdfx

#endif
