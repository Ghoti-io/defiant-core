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
 * Choosing a request's language: the methods and their order, what each reads,
 * `Vary`, the paths that have no prefixed form, the settings and what a
 * language's prefix may not collide with.
 */

#include <ghoti.io/defiant-core/defiant-core.h>

#include <gtest/gtest.h>

#include "declare_languages.h"
#include "fail_nth.h"
#include "grants_fixture.h"
#include "size_structs.h"

#include <stdint.h>
#include <string.h>

#include <map>
#include <string>
#include <utility>
#include <vector>

using gfx::GrantsFixture;
using gfx::kTenant;
using gfx::ModDef;

namespace {

typedef std::vector<std::string> Strings;
typedef std::map<std::string, std::string> Headers;

const char kSettingType[] = "core.setting";
const char kSession[] = "sid";

/* One request, and the input that points into it. */
struct Ask {
  std::string path;
  std::string query;
  std::string host = "example.com";
  Headers headers; /* keys in lower case */
  GDEFCORE_Language_Input in;

  Ask(const std::string & p, const Headers & h = Headers(),
      const std::string & q = std::string())
      : path(p), query(q), headers(h) {}

  static int Header(void * data, const char * name, size_t n,
      const char ** value, size_t * len) {
    const Ask * a = static_cast<const Ask *>(data);
    std::string key(name, n);
    for (char & c : key) {
      c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    auto at = a->headers.find(key);
    if (at == a->headers.end()) {
      return 0;
    }
    *value = at->second.data();
    *len = at->second.size();
    return 1;
  }

  const GDEFCORE_Language_Input * Input() {
    memset(&in, 0, sizeof in);
    in.size = sizeof in;
    in.scheme = "https";
    in.scheme_len = 5;
    in.host = host.data();
    in.host_len = host.size();
    in.site_host = host.data();
    in.site_host_len = host.size();
    in.path = path.data();
    in.path_len = path.size();
    in.query = query.data();
    in.query_len = query.size();
    in.header = Header;
    in.header_data = this;
    in.session_cookie = kSession;
    in.session_cookie_len = sizeof kSession - 1;
    return &in;
  }
};

struct Got {
  GDEFCORE_Result rc = GDEFCORE_OK;
  std::string tag, method, path, vary;
  size_t prefix = 0;
  bool uncacheable = false;
};

Got Decode(GDEFCORE_Result rc, const GDEFCORE_Language_Choice & c) {
  Got g;
  g.rc = rc;
  if (rc != GDEFCORE_OK) {
    return g;
  }
  g.tag.assign(c.tag, c.tag_len);
  g.method.assign(c.method, c.method_len);
  g.path.assign(c.path, c.path_len);
  for (size_t i = 0; i < c.nvary; i++) {
    g.vary += (i == 0 ? "" : ", ") + std::string(c.vary[i]);
  }
  g.prefix = c.prefix_len;
  g.uncacheable = c.uncacheable != 0;
  return g;
}

Headers Accept(const std::string & value) {
  return Headers{{"accept-language", value}};
}

class Negotiate : public GrantsFixture {
 protected:
  void SetUp() override {
    GrantsFixture::SetUp();
    ASSERT_EQ(GDEFCORE_OK, DeclareLanguages(catalog_, "en fr pt-BR"));
  }

  /* A member, so that it outlives the catalog that allocates through it. */
  FailNth fail_;

  Got Choose(Ask a) {
    GDEFCORE_Language_Choice c;
    memset(&c, 0, sizeof c);
    c.size = sizeof c;
    GDEFCORE_Result rc = gdefcore_language_choose(catalog_, a.Input(), &c);
    return Decode(rc, c);
  }

  /* Stage one setting and apply. "" when it was saved, else the refusal. */
  std::string Set(const std::string & name, const std::string & value) {
    GDEFCORE_Changeset * cs = NULL;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_settings_declare(catalog_));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    GDEFCORE_Result rc = gdefcore_settings_stage(cs, name.data(), name.size(),
        value.data(), value.size(), NULL);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, kSettingType, strlen(kSettingType));
    }
    std::string why;
    if (rc != GDEFCORE_OK) {
      size_t n = 0;
      const char * r = gdefcore_changeset_refusal(cs, &n);
      why = r == NULL ? "refused" : std::string(r, n);
    }
    gdefcore_changeset_destroy(cs);
    return why;
  }

  void Methods(const std::string & list) {
    ASSERT_EQ("", Set(GDEFCORE_SETTING_LANGUAGE_METHODS, list));
  }

  /* Save the language hosts as somebody who may. "" or what was said. */
  std::string Hosts(const std::string & value) {
    if (editor_.empty()) {
      EXPECT_EQ(GDEFCORE_OK, gdefcore_settings_declare(catalog_));
      Role("settings-editors");
      Grant("settings-editors", GDEFCORE_SETTINGS_EDIT_LABEL);
      editor_ = Principal("settings-editors");
    }
    GDEFCORE_Setting_Change c;
    memset(&c, 0, sizeof c);
    c.size = sizeof c;
    c.name = GDEFCORE_SETTING_LANGUAGE_HOSTS;
    c.name_len = strlen(GDEFCORE_SETTING_LANGUAGE_HOSTS);
    c.value = value.data();
    c.value_len = value.size();
    char * msg = NULL;
    size_t n = 0;
    size_t written = 0;
    GDEFCORE_Result rc = gdefcore_settings_save(catalog_, Req(editor_),
        "core.language", 13, NULL, &c, 1, &written, &msg, &n);
    std::string why = msg == NULL ? "" : std::string(msg, n);
    gdefcore_text_free(catalog_, msg);
    if (rc != GDEFCORE_OK && why.empty()) {
      why = "refused " + std::to_string(rc);
    }
    return why;
  }
  std::string editor_;

  std::string Get(const std::string & name) {
    char * v = NULL;
    size_t n = 0;
    if (gdefcore_settings_get(catalog_, name.data(), name.size(), &v, &n,
            NULL) != GDEFCORE_OK) {
      return "<invalid>";
    }
    std::string out(v, n);
    gdefcore_text_free(catalog_, v);
    return out;
  }

  /* An alias entity as a form leaves it: a draft, or published. */
  std::string Alias(const std::string & path, bool published) {
    static const char kAlias[] = "core.alias";
    int kind = 0;
    if (gdefcore_type_kind(catalog_, kAlias, strlen(kAlias), &kind) !=
        GDEFCORE_OK) {
      GDEFCORE_Field f[3];
      const char * names[3] = {"path", "target", "lang"};
      memset(f, 0, sizeof f);
      for (int i = 0; i < 3; i++) {
        f[i].size = sizeof f[i];
        f[i].name = names[i];
        f[i].name_len = strlen(names[i]);
        f[i].required = 1;
      }
      EXPECT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog_, kAlias,
          strlen(kAlias), GDEFCORE_TYPE_CONTENT, f, 3));
    }
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog_, kAlias, strlen(kAlias), id, NULL));
    const char * names[3] = {"path", "target", "lang"};
    const char * texts[3] = {path.c_str(), id, "en"};
    size_t lens[3] = {path.size(), strlen(id), 2};
    GDEFCORE_Value v[3];
    memset(v, 0, sizeof v);
    for (int i = 0; i < 3; i++) {
      v[i].size = sizeof v[i];
      v[i].field = names[i];
      v[i].field_len = strlen(names[i]);
      v[i].texts = &texts[i];
      v[i].text_lens = &lens[i];
      v[i].count = 1;
    }
    GDEFCORE_Changeset * cs = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    GDEFCORE_Result rc = published
        ? gdefcore_entity_save(cs, id, GDEFCORE_PUBLIC_ID_LEN, "en", 2, v, 3)
        : gdefcore_entity_save_draft(cs, id, GDEFCORE_PUBLIC_ID_LEN, "en", 2,
              v, 3);
    EXPECT_EQ(GDEFCORE_OK, rc);
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
    return id;
  }
};

/* ---- the paths ---------------------------------------------------------------- */

TEST(NegotiatePaths, ASiteRelativePathStartsWithOneSlashAndHoldsNoControlSpaceOrBackslash) {
  for (const char * ok : {"/", "/a", "/a/b.c?d=e#f", "/fr/", "/%09/x", "/a//b"}) {
    EXPECT_TRUE(gdefcore_language_path_relative(ok, strlen(ok))) << ok;
  }
  for (const char * bad : {"", "a", "//e.x", "/\\e.x", "/a\\b", "/\t/e.x",
           "/a b", "/a\r\nX:", "https://e.x", "/\x7f"}) {
    EXPECT_FALSE(gdefcore_language_path_relative(bad, strlen(bad))) << bad;
  }
  EXPECT_FALSE(gdefcore_language_path_relative("/a\0b", 4));
  EXPECT_FALSE(gdefcore_language_path_relative(NULL, 0));
}

TEST(NegotiatePaths, TheExcludedSegmentsAreOneTableAndViewsMayNotBeAPrefix) {
  Strings all;
  for (size_t i = 0; i < gdefcore_language_excluded_count(); i++) {
    all.push_back(gdefcore_language_excluded_at(i));
  }
  EXPECT_EQ((Strings{"admin", "login", "logout", "language", "account",
                "assets", "files", "alive", "ready", "defiant.js",
                "defiant.css"}),
      all);
  EXPECT_EQ(nullptr, gdefcore_language_excluded_at(all.size()));
  for (const char * p : {"/admin", "/admin/", "/admin/x", "admin/x",
           "/defiant.css", "/assets/a"}) {
    EXPECT_TRUE(gdefcore_language_path_excluded(p, strlen(p))) << p;
  }
  for (const char * p : {"/", "/administrator", "/a/admin", "/v/x", "/Admin"}) {
    EXPECT_FALSE(gdefcore_language_path_excluded(p, strlen(p))) << p;
  }
  EXPECT_TRUE(gdefcore_language_segment_reserved("v", 1));
  EXPECT_TRUE(gdefcore_language_segment_reserved("files", 5));
  EXPECT_FALSE(gdefcore_language_segment_reserved("fr", 2));
}

/* ---- the default list: the prefix, then the browser --------------------------- */

TEST_F(Negotiate, APrefixWinsOverTheBrowserAndSaysNothingAboutVary) {
  Got g = Choose(Ask("/fr/about", Accept("en")));
  ASSERT_EQ(GDEFCORE_OK, g.rc);
  EXPECT_EQ("fr", g.tag);
  EXPECT_EQ(GDEFCORE_LANGUAGE_METHOD_URL_PREFIX, g.method);
  EXPECT_EQ("/about", g.path);
  EXPECT_EQ(3u, g.prefix);
  EXPECT_EQ("", g.vary);
  /* The default has a prefix too. */
  g = Choose(Ask("/en/about", Accept("fr")));
  EXPECT_EQ("en", g.tag);
  EXPECT_EQ("/about", g.path);
  /* A prefix is the tag in lower case, and matches exact bytes. */
  EXPECT_EQ("pt-BR", Choose(Ask("/pt-br/x")).tag);
  g = Choose(Ask("/pt-BR/x"));
  EXPECT_EQ("en", g.tag);
  EXPECT_EQ("/pt-BR/x", g.path);
}

TEST_F(Negotiate, TheFrontPageHasAPrefixedForm) {
  for (const char * p : {"/fr", "/fr/"}) {
    Got g = Choose(Ask(p));
    ASSERT_EQ(GDEFCORE_OK, g.rc) << p;
    EXPECT_EQ("fr", g.tag) << p;
    EXPECT_EQ("/", g.path) << p;
  }
}

TEST_F(Negotiate, TheBrowserIsAskedByWeightAndItsAnswerVaries) {
  Got g = Choose(Ask("/about", Accept("de, fr-CA;q=0.9, en;q=0.5")));
  ASSERT_EQ(GDEFCORE_OK, g.rc);
  EXPECT_EQ("fr", g.tag);
  EXPECT_EQ(GDEFCORE_LANGUAGE_METHOD_BROWSER, g.method);
  EXPECT_EQ("/about", g.path);
  EXPECT_EQ(0u, g.prefix);
  EXPECT_EQ("Accept-Language", g.vary);
  /* Weight before position, position between equals, any casing. */
  EXPECT_EQ("fr", Choose(Ask("/", Accept("en;q=0.1, FR;q=0.2"))).tag);
  EXPECT_EQ("fr", Choose(Ask("/", Accept("fr, en"))).tag);
  EXPECT_EQ("pt-BR", Choose(Ask("/", Accept("PT-br;Q=1.000"))).tag);
}

TEST_F(Negotiate, WhenNothingNamesALanguageItIsTheDefaultAndStillVaries) {
  for (const Headers & h : {Headers(), Accept("de"), Accept("*"), Accept("pt"),
           Accept("de, *, pt"), Accept("")}) {
    Got g = Choose(Ask("/about", h));
    ASSERT_EQ(GDEFCORE_OK, g.rc);
    EXPECT_EQ("en", g.tag);
    EXPECT_EQ("", g.method);
    EXPECT_EQ("Accept-Language", g.vary);
  }
}

TEST_F(Negotiate, ARefusedLanguageIsNeverChosen) {
  EXPECT_EQ("en", Choose(Ask("/", Accept("fr;q=0, en"))).tag);
  EXPECT_EQ("en", Choose(Ask("/", Accept("fr-CA, fr;q=0, en;q=0.1"))).tag);
  EXPECT_EQ("en", Choose(Ask("/", Accept("fr, fr;q=0.000"))).tag);
  /* Refusing a narrower range does not refuse its parent. */
  EXPECT_EQ("fr", Choose(Ask("/", Accept("fr-CA;q=0, fr"))).tag);
  /* A range that covers a declared language refuses it, and a more specific
   * one takes it back. */
  EXPECT_EQ("pt-BR", Choose(Ask("/", Accept("pt;q=0, pt-BR"))).tag);
  EXPECT_EQ("fr", Choose(Ask("/", Accept("pt;q=0, pt-BR-x-a, fr"))).tag);
}

TEST_F(Negotiate, AMalformedHeaderKeepsItsGoodItemsAndALongOneIsIgnored) {
  for (const char * h : {";;q=x, fr, <junk>", "en;q=2, fr", "en;q=1.001, fr",
           "en;level=1, fr", "en;q=, fr", ",,,fr,", "en;q=0.5555, fr",
           "  fr  ;  q=0.3 "}) {
    Got g = Choose(Ask("/", Accept(h)));
    ASSERT_EQ(GDEFCORE_OK, g.rc) << h;
    EXPECT_EQ("fr", g.tag) << h;
  }
  /* 64 ranges are read; the 65th is not. */
  std::string many;
  for (int i = 0; i < 63; i++) {
    many += "de,";
  }
  EXPECT_EQ("fr", Choose(Ask("/", Accept(many + "fr"))).tag);
  EXPECT_EQ("en", Choose(Ask("/", Accept(many + "de,fr"))).tag);
  std::string longest = "fr," + std::string(4096 - 3, ' ');
  EXPECT_EQ("fr", Choose(Ask("/", Accept(longest))).tag);
  Got g = Choose(Ask("/", Accept(longest + " ")));
  EXPECT_EQ("en", g.tag);
  EXPECT_EQ("Accept-Language", g.vary);
}

TEST_F(Negotiate, AnUndeclaredPrefixIsPartOfThePath) {
  Got g = Choose(Ask("/de/about"));
  ASSERT_EQ(GDEFCORE_OK, g.rc);
  EXPECT_EQ("en", g.tag);
  EXPECT_EQ("/de/about", g.path);
}

TEST_F(Negotiate, APrefixOnAnExcludedPathAndAPathThatLeavesTheSiteAreNotPages) {
  for (const char * p : {"/fr/admin", "/fr/assets/x/y", "/fr/defiant.css",
           "/en/login", "/fr//evil.example", "/fr/\\evil.example",
           "//evil.example", "/\\evil.example", "/a b", ""}) {
    EXPECT_EQ(GDEFCORE_ERR_INVALID, Choose(Ask(p)).rc) << p;
  }
}

TEST_F(Negotiate, AnExcludedPathIsNotNegotiated) {
  for (const char * p : {"/admin", "/defiant.css", "/files/x"}) {
    Got g = Choose(Ask(p, Accept("fr")));
    ASSERT_EQ(GDEFCORE_OK, g.rc) << p;
    EXPECT_EQ("en", g.tag);
    EXPECT_EQ("", g.method);
    EXPECT_EQ("", g.vary);
    EXPECT_EQ(p, g.path);
  }
}

/* ---- the other methods and the order ------------------------------------------ */

TEST_F(Negotiate, TheQueryParameterNamesALanguageAndJunkAsksTheNextMethod) {
  Methods("core.url_prefix core.query core.browser");
  Got g = Choose(Ask("/about", Accept("en"), "x=1&language=FR-ca"));
  EXPECT_EQ("fr", g.tag);
  EXPECT_EQ(GDEFCORE_LANGUAGE_METHOD_QUERY, g.method);
  EXPECT_EQ("", g.vary);
  EXPECT_EQ("fr", Choose(Ask("/", Headers(), "lang%75age=fr")).tag);
  for (const char * junk : {"language=%00", "language=", "language",
           "language=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
           "languages=fr", "language=de"}) {
    g = Choose(Ask("/about", Accept("pt-BR"), junk));
    EXPECT_EQ("pt-BR", g.tag) << junk;
    EXPECT_EQ("Accept-Language", g.vary) << junk;
  }
}

TEST_F(Negotiate, ACookieAboveTheBrowserWinsAndIsAlwaysNamedInVary) {
  Methods("core.url_prefix core.cookie core.browser");
  Headers h = Accept("en");
  h["cookie"] = "a=1; __Host-lang=fr; __Host-lang=en";
  Got g = Choose(Ask("/about", h));
  EXPECT_EQ("fr", g.tag);
  EXPECT_EQ("Cookie", g.vary);
  h["cookie"] = "__Host-lang=\"fr\"";
  EXPECT_EQ("fr", Choose(Ask("/", h)).tag);
  for (const char * bad : {"__Host-lang=de", "__Host-lang=",
           "x__Host-lang=fr", "__Host-lang", "lang=fr", ""}) {
    h["cookie"] = bad;
    g = Choose(Ask("/", h));
    EXPECT_EQ("en", g.tag) << bad;
    EXPECT_EQ("Cookie, Accept-Language", g.vary) << bad;
  }
}

TEST_F(Negotiate, TheSessionCookieIsNoLanguageCookie) {
  Methods("core.cookie");
  Headers h;
  h["cookie"] = "__Host-lang=fr";
  Ask a("/", h);
  GDEFCORE_Language_Choice c;
  memset(&c, 0, sizeof c);
  c.size = sizeof c;
  a.Input();
  a.in.session_cookie = "__Host-lang";
  a.in.session_cookie_len = 11;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_language_choose(catalog_, &a.in, &c));
  EXPECT_EQ(0u, c.method_len);
}

TEST_F(Negotiate, OverPlainHttpTheLanguageCookieHasThePlainName) {
  Methods("core.cookie");
  Headers h;
  h["cookie"] = "__Host-lang=fr; lang=pt-BR";
  Ask a("/", h);
  GDEFCORE_Language_Choice c;
  memset(&c, 0, sizeof c);
  c.size = sizeof c;
  a.Input();
  a.in.scheme = "http";
  a.in.scheme_len = 4;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_language_choose(catalog_, &a.in, &c));
  EXPECT_STREQ("pt-BR", c.tag);
}

TEST_F(Negotiate, TheAccountPreferenceIsAskedForASignedInPerson) {
  Methods("core.account core.browser");
  char who[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_principal_create(catalog_, who));
  Ask a("/about", Accept("fr"));
  GDEFCORE_Language_Choice c;
  memset(&c, 0, sizeof c);
  c.size = sizeof c;
  auto choose = [&](bool signed_in) {
    a.Input();
    if (signed_in) {
      a.in.principal = who;
      a.in.principal_len = strlen(who);
    }
    GDEFCORE_Result rc = gdefcore_language_choose(catalog_, &a.in, &c);
    return Decode(rc, c);
  };
  /* No preference yet: the next method. */
  Got g = choose(true);
  EXPECT_EQ("fr", g.tag);
  EXPECT_EQ("Cookie, Accept-Language", g.vary);
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_account_language_set(catalog_, who, strlen(who), "PT-br", 5));
  g = choose(true);
  EXPECT_EQ("pt-BR", g.tag);
  EXPECT_EQ(GDEFCORE_LANGUAGE_METHOD_ACCOUNT, g.method);
  EXPECT_EQ("Cookie", g.vary);
  /* Anonymous: nobody's preference. */
  EXPECT_EQ("fr", choose(false).tag);
  /* A preference given stands in for the stored one. */
  a.Input();
  a.in.principal = who;
  a.in.principal_len = strlen(who);
  a.in.account_language = "en";
  a.in.account_language_len = 2;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_language_choose(catalog_, &a.in, &c));
  EXPECT_STREQ("en", c.tag);
  int listed = 0;
  EXPECT_EQ(GDEFCORE_OK, gdefcore_language_method_listed(catalog_,
                             "core.account", 12, &listed));
  EXPECT_EQ(1, listed);
  EXPECT_EQ(GDEFCORE_OK, gdefcore_language_method_listed(catalog_,
                             "core.cookie", 11, &listed));
  EXPECT_EQ(0, listed);
}

TEST_F(Negotiate, TheBrowserAboveThePrefixWinsAndThePrefixIsStillTakenOff) {
  Methods("core.browser core.url_prefix");
  Got g = Choose(Ask("/fr/about", Accept("en")));
  EXPECT_EQ("en", g.tag);
  EXPECT_EQ(GDEFCORE_LANGUAGE_METHOD_BROWSER, g.method);
  EXPECT_EQ("/about", g.path);
  EXPECT_EQ(3u, g.prefix);
  EXPECT_EQ("Accept-Language", g.vary);
  g = Choose(Ask("/fr/about", Accept("de")));
  EXPECT_EQ("fr", g.tag);
}

TEST_F(Negotiate, AnEmptyListShowsTheDefaultAndAMethodThatIsGoneIsSkipped) {
  Methods("");
  EXPECT_EQ("", Get(GDEFCORE_SETTING_LANGUAGE_METHODS));
  Got g = Choose(Ask("/fr/about", Accept("fr")));
  EXPECT_EQ("en", g.tag);
  EXPECT_EQ("/fr/about", g.path);
  EXPECT_EQ("", g.vary);
  Methods("shop.geo core.browser");
  EXPECT_EQ("fr", Choose(Ask("/", Accept("fr"))).tag);
}

TEST_F(Negotiate, ASiteWithOneLanguageSendsNoVary) {
  ASSERT_EQ(GDEFCORE_OK, DeclareLanguages(catalog_, "en"));
  Methods("core.url_prefix core.cookie core.browser");
  Got g = Choose(Ask("/about", Accept("fr")));
  EXPECT_EQ("en", g.tag);
  EXPECT_EQ("", g.vary);
}

TEST_F(Negotiate, ARenamedPrefixReplacesTheTag) {
  ASSERT_EQ("", Set(GDEFCORE_SETTING_LANGUAGE_PREFIXES,
                    " FR=francais  pt-br=br "));
  EXPECT_EQ("fr=francais pt-BR=br", Get(GDEFCORE_SETTING_LANGUAGE_PREFIXES));
  EXPECT_EQ("fr", Choose(Ask("/francais/x")).tag);
  EXPECT_EQ("pt-BR", Choose(Ask("/br")).tag);
  Got g = Choose(Ask("/fr/x"));
  EXPECT_EQ("en", g.tag);
  EXPECT_EQ("/fr/x", g.path);
}

/* ---- the request -------------------------------------------------------------- */

TEST_F(Negotiate, TheRequestIsGivenTheDeclaredTagThatMatched) {
  GDEFCORE_Request * r = Req();
  Ask a("/about", Accept("FR-ca"));
  GDEFCORE_Language_Choice c;
  memset(&c, 0, sizeof c);
  c.size = sizeof c;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_language_negotiate(catalog_, r, a.Input(), &c));
  size_t n = 0;
  const char * lang = gdefcore_request_language(r, &n);
  ASSERT_NE(nullptr, lang);
  EXPECT_EQ("fr", std::string(lang, n));
  EXPECT_EQ("fr", std::string(c.tag, c.tag_len));
  /* Nothing named: the request is left without one. */
  GDEFCORE_Request * other = Req();
  Ask b("/about");
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_language_negotiate(catalog_, other, b.Input(), NULL));
  EXPECT_EQ(nullptr, gdefcore_request_language(other, &n));
  /* A path that is no page leaves it as it was. */
  Ask bad("/fr/admin", Accept("fr"));
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_language_negotiate(catalog_, other, bad.Input(), NULL));
  EXPECT_EQ(nullptr, gdefcore_request_language(other, &n));
}

/* ---- what the settings refuse -------------------------------------------------- */

TEST_F(Negotiate, AListOfMethodsOrPrefixesThatIsNotOneIsNotSaved) {
  for (const char * bad : {"core.nothing", "core.browser core.browser",
           "browser", "a..b", ".b", "a.", "A.b"}) {
    EXPECT_NE("", Set(GDEFCORE_SETTING_LANGUAGE_METHODS, bad)) << bad;
  }
  std::string many;
  for (int i = 0; i < 17; i++) {
    many += "m.n" + std::to_string(i) + " ";
  }
  EXPECT_NE("", Set(GDEFCORE_SETTING_LANGUAGE_METHODS, many));
  for (const char * bad : {"fr", "fr=", "=x", "fr=A", "fr=a/b",
           "fr=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "f_r=x", "fr=x en=x",
           "fr=x FR=y"}) {
    EXPECT_NE("", Set(GDEFCORE_SETTING_LANGUAGE_PREFIXES, bad)) << bad;
  }
  EXPECT_EQ(GDEFCORE_LANGUAGE_METHODS_DEFAULT,
      Get(GDEFCORE_SETTING_LANGUAGE_METHODS));
  EXPECT_EQ("", Get(GDEFCORE_SETTING_LANGUAGE_PREFIXES));
}

TEST_F(Negotiate, APrefixThatIsAReservedPathOrAnotherLanguagesIsRefused) {
  for (const char * word : {"admin", "v", "files", "language"}) {
    std::string why =
        Set(GDEFCORE_SETTING_LANGUAGE_PREFIXES, std::string("fr=") + word);
    EXPECT_NE(std::string::npos, why.find(word)) << why;
  }
  /* A pair for a language not declared yet is held to them too. */
  EXPECT_NE("", Set(GDEFCORE_SETTING_LANGUAGE_PREFIXES, "de=admin"));
  /* The default's own prefix, taken by another language. */
  std::string why = Set(GDEFCORE_SETTING_LANGUAGE_PREFIXES, "fr=en");
  EXPECT_NE(std::string::npos, why.find("both")) << why;
  /* Or by declaring a language whose tag another was renamed to. */
  ASSERT_EQ("", Set(GDEFCORE_SETTING_LANGUAGE_PREFIXES, "fr=de"));
  why = Set(GDEFCORE_SETTING_LANGUAGES, "en fr de");
  EXPECT_NE(std::string::npos, why.find("both")) << why;
  EXPECT_EQ("en fr pt-BR", Get(GDEFCORE_SETTING_LANGUAGES));
  /* And a language tag that is a reserved word. */
  why = Set(GDEFCORE_SETTING_LANGUAGES, "en admin");
  EXPECT_NE(std::string::npos, why.find("admin")) << why;
}

TEST_F(Negotiate, APrefixThatAnAliasBeginsWithIsRefusedADraftsIncluded) {
  Alias("de/uber", true);
  Alias("it/draft", false);
  std::string why = Set(GDEFCORE_SETTING_LANGUAGES, "en de");
  EXPECT_NE(std::string::npos, why.find("de/uber")) << why;
  why = Set(GDEFCORE_SETTING_LANGUAGES, "en it");
  EXPECT_NE(std::string::npos, why.find("it/draft")) << why;
  why = Set(GDEFCORE_SETTING_LANGUAGE_PREFIXES, "fr=it");
  EXPECT_NE(std::string::npos, why.find("it/draft")) << why;
  EXPECT_EQ("", Set(GDEFCORE_SETTING_LANGUAGES, "en fr es"));
}

TEST_F(Negotiate, ReturningThePrefixesToTheDefaultIsCheckedToo) {
  ASSERT_EQ("", Set(GDEFCORE_SETTING_LANGUAGE_PREFIXES, "fr=francais"));
  Alias("fr/page", true);
  std::string why = Set(GDEFCORE_SETTING_LANGUAGE_PREFIXES, "");
  EXPECT_NE(std::string::npos, why.find("fr/page")) << why;
  EXPECT_EQ("fr=francais", Get(GDEFCORE_SETTING_LANGUAGE_PREFIXES));
}

TEST_F(Negotiate, AModuleWhoseRouteIsAPrefixIsNotEnabledAndAShadowedOneStillDisables) {
  ModDef * shop = NewMod("shop");
  shop->Route("shop.deals", "/de/deals", "Deals");
  ASSERT_EQ(GDEFCORE_OK, Install(shop));
  ASSERT_EQ(GDEFCORE_OK, DeclareLanguages(catalog_, "en de"));
  EXPECT_NE(GDEFCORE_OK, Enable("shop", {}));
  EXPECT_NE(std::string::npos, last_error_.find("shop")) << last_error_;
  EXPECT_NE(std::string::npos, last_error_.find("\"de\"")) << last_error_;
  /* With no such language it enables; then the language is refused. */
  ASSERT_EQ(GDEFCORE_OK, DeclareLanguages(catalog_, "en"));
  ASSERT_EQ(GDEFCORE_OK, Enable("shop", {})) << last_error_;
  std::string why = Set(GDEFCORE_SETTING_LANGUAGES, "en de");
  EXPECT_NE(std::string::npos, why.find("shop")) << why;
  EXPECT_EQ(GDEFCORE_OK, Disable("shop"));
  EXPECT_EQ("", Set(GDEFCORE_SETTING_LANGUAGES, "en de"));
}

/* A local value the store cannot hand back. */
GDEFSTOR_Result (*g_local_get)(void *, void *, const char *, size_t,
    const char *, size_t, const char *, size_t,
    const GDEFSTOR_ModelVisitor *) = NULL;
bool g_damaged = false;

GDEFSTOR_Result DamagedGet(void * ctx, void * txn, const char * tenant,
    size_t tenant_len, const char * ns, size_t ns_len, const char * key,
    size_t key_len, const GDEFSTOR_ModelVisitor * visitor) {
  if (g_damaged &&
      std::string(key, key_len).find(GDEFCORE_SETTING_LANGUAGE_HOSTS) !=
          std::string::npos) {
    return GDEFSTOR_ERR_INVALID;
  }
  return g_local_get(ctx, txn, tenant, tenant_len, ns, ns_len, key, key_len,
      visitor);
}

void WrapDamaged(GDEFSTOR_ModelBackend * mb) {
  g_local_get = mb->record_get;
  mb->record_get = DamagedGet;
}

TEST_F(Negotiate, ADamagedStoredValueDoesNotBlockSavingTheLanguages) {
  Close();
  use_sqlite_ = true;
  wrap_ = WrapDamaged;
  Open();
  ASSERT_EQ(GDEFCORE_OK, DeclareLanguages(catalog_, "en fr"));
  g_damaged = true;
  EXPECT_EQ("", Set(GDEFCORE_SETTING_LANGUAGE_METHODS, "core.browser"));
  EXPECT_EQ("", Set(GDEFCORE_SETTING_LANGUAGES, "en fr es"));
  g_damaged = false;
}

TEST_F(Negotiate, ACollisionAlreadyThereDoesNotBlockSavingTheMethods) {
  /* Written past the forms, so nothing refused it. */
  Alias("fr/page", true);
  EXPECT_EQ("", Set(GDEFCORE_SETTING_LANGUAGE_METHODS, "core.browser"));
  EXPECT_NE("", Set(GDEFCORE_SETTING_LANGUAGES, "en fr es"));
}

TEST_F(Negotiate, TheDeclaredLanguagesAreReadAsTheCoreReadsThem) {
  char list[GDEFCORE_LANGUAGE_LIST_SIZE];
  size_t n = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_language_declared(catalog_, list, &n));
  EXPECT_EQ("en fr pt-BR", std::string(list, n));
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_language_declared(catalog_, NULL, &n));
}

/* ---- allocation failure -------------------------------------------------------- */

TEST_F(Negotiate, EveryFailedAllocationIsOutOfMemoryAndNeverAWrongLanguage) {
  FailNth & fail = fail_;
  Close();
  catalog_alloc_ = &fail.alloc;
  Open();
  ASSERT_EQ(GDEFCORE_OK, DeclareLanguages(catalog_, "en fr"));
  ASSERT_EQ("", Set(GDEFCORE_SETTING_LANGUAGE_PREFIXES, "fr=francais"));
  Methods("core.url_prefix core.cookie core.browser");
  long failures = 0;
  for (long n = 1; n < 5000; n++) {
    GDEFCORE_Request * r = Req();
    Ask a("/francais/about", Accept("en"));
    fail.seen = 0;
    fail.target = n;
    fail.armed = true;
    GDEFCORE_Result rc =
        gdefcore_language_negotiate(catalog_, r, a.Input(), NULL);
    fail.armed = false;
    size_t len = 0;
    const char * lang = gdefcore_request_language(r, &len);
    if (fail.seen < n) {
      ASSERT_EQ(GDEFCORE_OK, rc) << n;
      EXPECT_EQ("fr", std::string(lang == NULL ? "" : lang, len));
      break;
    }
    failures += 1;
    /* A read that survives its failed allocation may still succeed; then it
     * must be right. */
    if (rc == GDEFCORE_OK) {
      EXPECT_EQ("fr", std::string(lang == NULL ? "" : lang, len)) << n;
    } else {
      EXPECT_EQ(GDEFCORE_ERR_OOM, rc) << n;
      EXPECT_EQ(nullptr, lang) << n;
    }
  }
  EXPECT_GT(failures, 0);
}

/* ---- links ---------------------------------------------------------------------- */

class NegotiateLinks : public Negotiate {
 protected:
  /* A request negotiated from @p a. */
  GDEFCORE_Request * Visit(Ask a) {
    GDEFCORE_Request * r = Req();
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_language_negotiate(catalog_, r, a.Input(), NULL));
    return r;
  }

  std::string Link(GDEFCORE_Request * r, const std::string & ref,
      const char * tag = NULL, const GDEFCORE_Language_Input * in = NULL) {
    char * out = NULL;
    size_t n = 0;
    GDEFCORE_Result rc = gdefcore_language_link(catalog_, r, in, ref.data(),
        ref.size(), tag, tag == NULL ? 0 : strlen(tag), &out, &n);
    if (rc != GDEFCORE_OK) {
      return "<error " + std::to_string(rc) + ">";
    }
    std::string got(out, n);
    gdefcore_text_free(catalog_, out);
    return got;
  }
};

TEST_F(Negotiate, LanguageHostsAreSavedOnlyWhenEveryLanguageCanBeSaid) {
  Methods("core.subdomain core.browser");
  EXPECT_NE(std::string::npos,
      Hosts("fr=fr.example.com").find("default language"));
  EXPECT_NE(std::string::npos,
      Hosts("en=example.com fr=fr.example.com").find("pt-BR has no"));
  for (const char * bad : {"en", "en=a b", "en=a/b", "en=x:0", "en=x:99999",
           "en=x fr=X.", "en=x en=y", "en=..", "?=x"}) {
    EXPECT_NE("", Hosts(bad)) << bad;
  }
  EXPECT_EQ("", Get(GDEFCORE_SETTING_LANGUAGE_HOSTS));
  Methods("core.url_prefix core.subdomain");
  EXPECT_EQ("", Hosts("EN=Example.COM. fr=fr.example.com:8443"));
  EXPECT_EQ("en=example.com fr=fr.example.com:8443",
      Get(GDEFCORE_SETTING_LANGUAGE_HOSTS));
  /* Taking away what says pt-BR is refused where it is saved. */
  EXPECT_NE("", Set(GDEFCORE_SETTING_LANGUAGE_METHODS, "core.subdomain"));
  EXPECT_EQ("", Set(GDEFCORE_SETTING_LANGUAGE_METHODS,
                    "core.query core.subdomain"));
}

TEST_F(NegotiateLinks, ALanguageWithAHostIsLinkedThere) {
  Methods("core.url_prefix core.subdomain core.browser");
  ASSERT_EQ("", Hosts("en=example.com fr=fr.example.com:8443"));
  Ask fr("/about");
  fr.host = "FR.example.com.";
  Got g = Choose(fr);
  EXPECT_EQ("fr", g.tag);
  EXPECT_EQ(GDEFCORE_LANGUAGE_METHOD_SUBDOMAIN, g.method);
  GDEFCORE_Request * r = Visit(fr);
  EXPECT_EQ("/about", Link(r, "/about"));
  EXPECT_EQ("/about", Link(r, "/about", "fr"));
  EXPECT_EQ("https://example.com/about", Link(r, "/about", "en"));
  EXPECT_EQ("https://example.com/pt-br/about", Link(r, "/about", "pt-BR"));
  r = Visit(Ask("/about"));
  EXPECT_EQ("https://fr.example.com:8443/about", Link(r, "/about", "fr"));
  EXPECT_EQ("/pt-br/about", Link(r, "/about", "pt-BR"));
  /* The default's host names it only when nothing else in the URL does. */
  EXPECT_EQ("en", Choose(Ask("/about", Accept("fr"))).tag);
  EXPECT_EQ("fr", Choose(Ask("/fr/about")).tag);
  Ask other("/about", Accept("fr"));
  other.host = "other.example";
  g = Choose(other);
  EXPECT_EQ("fr", g.tag);
  EXPECT_EQ(GDEFCORE_LANGUAGE_METHOD_BROWSER, g.method);
}

TEST_F(NegotiateLinks, APrefixedVisitKeepsThePrefixOnEveryLink) {
  GDEFCORE_Request * r = Visit(Ask("/fr/about", Accept("en")));
  EXPECT_EQ("/fr/", Link(r, "/"));
  EXPECT_EQ("/fr/about", Link(r, "/about"));
  EXPECT_EQ("/fr/v/list?page=2#top", Link(r, "/v/list?page=2#top"));
  /* One that names a language already is left alone. */
  EXPECT_EQ("/en/about", Link(r, "/en/about"));
  EXPECT_EQ("/fr", Link(r, "/fr"));
}

TEST_F(NegotiateLinks, AReferenceThatIsNoPageIsGivenBackAsItWas) {
  GDEFCORE_Request * r = Visit(Ask("/fr/about"));
  for (const char * ref : {"", "about", "?page=2", "#x", "//e.x/a", "/\\e.x",
           "/a b", "https://e.x/", "/a\r\nX: y", "/admin", "/admin/x?y=1",
           "/assets/a", "/files/1", "/defiant.css", "/language", "/logout"}) {
    EXPECT_EQ(ref, Link(r, ref)) << ref;
    EXPECT_EQ(ref, Link(r, ref, "pt-BR")) << ref;
  }
}

TEST_F(NegotiateLinks, AVisitThatNamedNothingInTheUrlWritesPlainLinks) {
  EXPECT_EQ("/about", Link(Visit(Ask("/about", Accept("fr"))), "/about"));
  /* A request never negotiated changes nothing. */
  EXPECT_EQ("/about", Link(Req(), "/about"));
}

TEST_F(NegotiateLinks, AnotherLanguageTakesEveryMarkOffAndPutsOneOn) {
  Methods("core.url_prefix core.query core.browser");
  GDEFCORE_Request * r = Visit(Ask("/fr/about"));
  EXPECT_EQ("/en/about", Link(r, "/about", "en"));
  EXPECT_EQ("/pt-br/about?x=1#y", Link(r, "/fr/about?x=1&language=fr#y",
                                      "pt-BR"));
  EXPECT_EQ("/en/", Link(r, "/fr", "en"));
  /* A tag is matched as a request's would be; an undeclared one changes
   * nothing. */
  EXPECT_EQ("/fr/about", Link(r, "/about", "FR-ca"));
  EXPECT_EQ("/fr/about", Link(r, "/fr/about", "de"));
  /* Without its prefix the rest is no page of the site's. */
  EXPECT_EQ("/fr/admin", Link(r, "/fr/admin", "en"));
  EXPECT_EQ("/fr//e.x", Link(r, "/fr//e.x", "en"));
}

TEST_F(NegotiateLinks, TheQueryParameterIsWrittenWhenItWasUsed) {
  Methods("core.url_prefix core.query core.browser");
  GDEFCORE_Request * r = Visit(Ask("/about", Headers(), "language=FR-ca"));
  EXPECT_EQ("/about?language=fr", Link(r, "/about"));
  EXPECT_EQ("/v/list?page=2&language=fr#t", Link(r, "/v/list?page=2#t"));
  EXPECT_EQ("/about?language=en", Link(r, "/about?language=en"));
  size_t n = 0;
  const char * q = gdefcore_request_language_query(r, &n);
  EXPECT_EQ("language=FR-ca", std::string(q, n));
}

TEST_F(NegotiateLinks, TheFirstMethodInTheUrlWritesAnotherLanguage) {
  Methods("core.query core.url_prefix");
  GDEFCORE_Request * r = Visit(Ask("/about"));
  EXPECT_EQ("/about?language=fr", Link(r, "/about", "fr"));
  EXPECT_EQ("/about?language=en", Link(r, "/fr/about?language=fr", "en"));
}

TEST_F(NegotiateLinks, TheBrowserAboveThePrefixStillWritesAPrefix) {
  Methods("core.browser core.url_prefix");
  GDEFCORE_Request * r = Visit(Ask("/fr/about", Accept("en")));
  EXPECT_EQ("/en/about", Link(r, "/about"));
  size_t n = 0;
  const char * path = gdefcore_request_language_path(r, &n);
  EXPECT_EQ("/about", std::string(path, n));
}

TEST_F(NegotiateLinks, WithNoMethodInTheUrlAnotherLanguageCannotBeWritten) {
  Methods("core.cookie core.browser");
  GDEFCORE_Request * r = Visit(Ask("/about"));
  EXPECT_EQ("/about", Link(r, "/about", "fr"));
  EXPECT_EQ("/fr/about", Link(r, "/fr/about", "en"));
}

TEST_F(NegotiateLinks, ATagWorksOnARequestNeverNegotiatedGivenTheSite) {
  GDEFCORE_Request * r = Req();
  Ask a("/");
  EXPECT_EQ("/fr/about", Link(r, "/about", "fr", a.Input()));
  EXPECT_EQ("<error " + std::to_string(GDEFCORE_ERR_INVALID) + ">",
      Link(r, "/about", "fr"));
  /* Nothing was kept. */
  EXPECT_EQ("/about", Link(r, "/about"));
}

TEST_F(NegotiateLinks, ARenamedPrefixIsWrittenAndRead) {
  ASSERT_EQ("", Set(GDEFCORE_SETTING_LANGUAGE_PREFIXES, "fr=francais"));
  GDEFCORE_Request * r = Visit(Ask("/francais/about"));
  EXPECT_EQ("/francais/x", Link(r, "/x"));
  EXPECT_EQ("/en/x", Link(r, "/francais/x", "en"));
}

TEST_F(NegotiateLinks, EveryFailedAllocationIsOutOfMemoryAndNeverAWrongLink) {
  FailNth & fail = fail_;
  Close();
  catalog_alloc_ = &fail.alloc;
  Open();
  ASSERT_EQ(GDEFCORE_OK, DeclareLanguages(catalog_, "en fr"));
  Methods("core.url_prefix core.query");
  GDEFCORE_Request * r = Visit(Ask("/fr/about", Headers(), "language=fr"));
  long failures = 0;
  for (long n = 1; n < 5000; n++) {
    char * out = NULL;
    size_t len = 0;
    fail.seen = 0;
    fail.target = n;
    fail.armed = true;
    GDEFCORE_Result rc = gdefcore_language_link(
        catalog_, r, NULL, "/x?a=1", 6, "en", 2, &out, &len);
    fail.armed = false;
    if (rc == GDEFCORE_OK) {
      EXPECT_EQ("/en/x?a=1", std::string(out, len)) << n;
      gdefcore_text_free(catalog_, out);
    } else {
      EXPECT_EQ(GDEFCORE_ERR_OOM, rc) << n;
      EXPECT_EQ(nullptr, out) << n;
      failures += 1;
    }
    if (fail.seen < n) {
      break;
    }
  }
  EXPECT_GT(failures, 0);
}

/* ---- templates and the render key ---------------------------------------------- */

class NegotiateRender : public NegotiateLinks {
 protected:
  void SetUp() override {
    NegotiateLinks::SetUp();
    uint8_t * bytes = NULL;
    size_t n = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_render_kit(catalog_, &bytes, &n));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_render_install(catalog_, bytes, n));
    gdefcore_text_free(catalog_, reinterpret_cast<char *>(bytes));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_menu_declare(catalog_));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_fragment_cache_create(NULL, 0, &cache_));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_routes_create(NULL, &routes_));
    GDEFCORE_Route_Spec spec;
    memset(&spec, 0, sizeof spec);
    spec.size = sizeof spec;
    spec.machine = "core.start";
    spec.machine_len = 10;
    spec.path = "/start";
    spec.path_len = 6;
    spec.call_fn = ModDef::NoRoute;
    spec.title = "Start";
    spec.title_len = 5;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_route_add_spec(routes_, &spec, NULL, NULL));
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_menu_stage_entry(cs, "site.begin", 10, "main", 4, "Begin", 5,
            "core.start", 10, "", 0, 0));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_apply(cs, "core.menu-entry", 15));
    gdefcore_changeset_destroy(cs);
  }

  void TearDown() override {
    gdefcore_routes_destroy(routes_);
    gdefcore_fragment_cache_destroy(cache_);
    NegotiateLinks::TearDown();
  }

  /* The menu "main" as the request @p r is shown it, from the cache when it
   * holds it. */
  std::string Menu(GDEFCORE_Request * r) {
    char * out = NULL;
    size_t n = 0;
    GDEFCORE_Result rc = gdefcore_render_widget(catalog_, routes_, r, cache_,
        GDEFCORE_WIDGET_MENU, strlen(GDEFCORE_WIDGET_MENU), "main", 4,
        "/about", 6, GDEFCORE_RENDER_PAGE_FUEL, &out, &n);
    if (rc != GDEFCORE_OK) {
      return "<error " + std::to_string(rc) + ">";
    }
    std::string got(out, n);
    gdefcore_text_free(catalog_, out);
    return got;
  }

  /* Replace the body of the stored menu template. */
  void Restyle(const std::string & body) {
    char ** ids = NULL;
    size_t n = 0;
    std::string found;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_ids(catalog_, "core.template", 13, &ids, &n));
    for (size_t i = 0; i < n && found.empty(); i++) {
      char ** t = NULL;
      size_t * l = NULL;
      size_t c = 0;
      if (gdefcore_entity_values(catalog_, NULL, GDEFCORE_VIEW_PUBLISHED,
              ids[i], strlen(ids[i]), "en", 2, "name", 4, &t, &l, &c) ==
          GDEFCORE_OK) {
        if (c > 0 && std::string(t[0], l[0]) == "menu") {
          found = ids[i];
        }
        gdefcore_values_free(catalog_, t, l, c);
      }
    }
    gdefcore_ids_free(catalog_, ids, n);
    ASSERT_FALSE(found.empty());
    const char * fields[3] = {"name", "body", "kind"};
    const char * slots[3] = {"menu", body.c_str(), "core.menu"};
    size_t lens[3] = {4, body.size(), 9};
    GDEFCORE_Value values[3];
    memset(values, 0, sizeof values);
    for (int i = 0; i < 3; i++) {
      values[i].size = sizeof values[i];
      values[i].field = fields[i];
      values[i].field_len = strlen(fields[i]);
      values[i].texts = &slots[i];
      values[i].text_lens = &lens[i];
      values[i].count = 1;
    }
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_save(
            cs, found.data(), found.size(), "en", 2, values, 3));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_apply(cs, "core.template", 13));
    gdefcore_changeset_destroy(cs);
  }

  std::string Key(GDEFCORE_Request * r) {
    char * key = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_access_render_key(catalog_, r, NULL, 0, NULL, 0, &key, &n));
    std::string out(key == NULL ? "" : key, n);
    gdefcore_text_free(catalog_, key);
    return out;
  }

  GDEFCORE_FragmentCache * cache_ = NULL;
  GDEFCORE_Routes * routes_ = NULL;
};

TEST_F(NegotiateRender, UrlWritesTheRequestsLanguageAndUrlInAnother) {
  Restyle(
      "<% use url; use url_in; %>"
      "[<%= url(\"about\") %>][<%= url(\"?a\") %>]"
      "[<a href=\"<%= url(\"/about\") %>\">]"
      "[<a href=\"<%= url_in(\"/about\", \"en\") %>\">]"
      "[<a href=\"<%= url_in(\"/about\", \"de\") %>\">]"
      "[<%= url_in(\"javascript:x\", \"en\") %>]");
  EXPECT_EQ("[about][?a][<a href=\"/fr/about\">][<a href=\"/en/about\">]"
            "[<a href=\"/about\">][#]",
      Menu(Visit(Ask("/fr/page"))));
  /* A request never negotiated changes nothing. */
  EXPECT_EQ("[about][?a][<a href=\"/about\">][<a href=\"/about\">]"
            "[<a href=\"/about\">][#]",
      Menu(Req()));
}

TEST_F(NegotiateRender, AMenuFragmentIsKeptWithItsOwnLinks) {
  const std::string plain = Menu(Visit(Ask("/about", Accept("fr"))));
  EXPECT_NE(std::string::npos, plain.find("href=\"/start\"")) << plain;
  const std::string prefixed = Menu(Visit(Ask("/fr/about")));
  EXPECT_NE(std::string::npos, prefixed.find("href=\"/fr/start\""))
      << prefixed;
  /* From the cache, each its own again. */
  EXPECT_EQ(plain, Menu(Visit(Ask("/about", Accept("fr")))));
  EXPECT_EQ(prefixed, Menu(Visit(Ask("/fr/about"))));
}

/* What a kept fragment was made from is on the request that is given it, so
 * that what it is made part of is dropped with an erased person. */
TEST_F(NegotiateRender, AKeptMenuRecordsItsSubjectsOnTheRequest) {
  GDEFCORE_Request * first = Visit(Ask("/about"));
  char who[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK, gdefcore_id_generate(who));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_request_record_subject(first, who, strlen(who)));
  const std::string drawn = Menu(first);
  GDEFCORE_Request * second = Visit(Ask("/about"));
  ASSERT_EQ(0u, gdefcore_request_subject_count(second));
  EXPECT_EQ(drawn, Menu(second));
  ASSERT_EQ(1u, gdefcore_request_subject_count(second));
  const char * subject = NULL;
  size_t len = 0;
  ASSERT_EQ(1, gdefcore_request_subject_at(second, 0, &subject, &len));
  EXPECT_EQ(who, std::string(subject, len));
}

TEST_F(NegotiateRender, TheRenderKeyHoldsWhatTheLinksAreWrittenFrom) {
  /* The same language, reached two ways: the links differ. */
  GDEFCORE_Request * prefixed = Visit(Ask("/fr/about"));
  GDEFCORE_Request * browser = Visit(Ask("/about", Accept("fr")));
  size_t n = 0;
  EXPECT_STREQ("fr", gdefcore_request_language(prefixed, &n));
  EXPECT_STREQ("fr", gdefcore_request_language(browser, &n));
  EXPECT_NE(Key(prefixed), Key(browser));
  /* Another page of the same visit writes the same links. */
  EXPECT_EQ(Key(prefixed), Key(Visit(Ask("/fr/other", Accept("en")))));
  /* Another host is another key. */
  Ask elsewhere("/fr/about");
  elsewhere.host = "example.org";
  EXPECT_NE(Key(prefixed), Key(Visit(elsewhere)));
}

/* ---- the structs --------------------------------------------------------------- */

TEST_F(Negotiate, EveryStructTheNegotiationApiTakesIsCheckedAtItsOwnSize) {
  std::map<std::string, size_structs::Probe> probes;
  probes["GDEFCORE_Language_Input"] = [&, this](size_t size) {
    Ask a("/fr");
    GDEFCORE_Language_Choice c;
    memset(&c, 0, sizeof c);
    c.size = sizeof c;
    a.Input();
    a.in.size = size;
    return gdefcore_language_choose(catalog_, &a.in, &c) == GDEFCORE_OK;
  };
  probes["GDEFCORE_Language_Choice"] = [&, this](size_t size) {
    Ask a("/fr");
    GDEFCORE_Language_Choice c;
    memset(&c, 0, sizeof c);
    c.size = size;
    return gdefcore_language_choose(catalog_, a.Input(), &c) == GDEFCORE_OK;
  };
  probes["GDEFCORE_Language_Method"] = [](size_t size) {
    GDEFCORE_Language_Method m;
    memset(&m, 0, sizeof m);
    m.size = size;
    return gdefcore_language_method_builtin(GDEFCORE_LANGUAGE_METHOD_BROWSER,
               strlen(GDEFCORE_LANGUAGE_METHOD_BROWSER), &m) == GDEFCORE_OK;
  };
  probes["GDEFCORE_Module_Language_Method"] = [this](size_t size) {
    ModDef * def = NewMod("geo");
    def->LanguageMethod("region",
        [](GDEFCORE_Language_Call *, void *) { return GDEFCORE_OK; });
    def->language_methods[0].size = size;
    bool taken = Install(def) == GDEFCORE_OK;
    if (taken) {
      /* Installed once; the next probe is another host's. */
      Close();
      gfx::Defs().clear();
      Open();
      EXPECT_EQ(GDEFCORE_OK, DeclareLanguages(catalog_, "en fr pt-BR"));
    } else {
      gfx::Defs().clear();
    }
    return taken;
  };
  size_structs::Run("tests/test_negotiate.cpp", probes);
}

TEST(NegotiateMethods, EveryBuiltInIsFoundByItsNameAndSaysWhetherItIsInTheUrl) {
  const std::pair<const char *, int> all[] = {{"core.url_prefix", 1},
      {"core.browser", 0}, {"core.query", 1}, {"core.cookie", 0},
      {"core.account", 0}};
  for (const auto & one : all) {
    GDEFCORE_Language_Method m;
    memset(&m, 0, sizeof m);
    m.size = sizeof m;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_language_method_builtin(one.first,
                               strlen(one.first), &m));
    EXPECT_EQ(one.first, std::string(m.name, m.name_len));
    EXPECT_EQ(one.second, m.link != nullptr ? 1 : 0) << one.first;
    EXPECT_NE(nullptr, m.label);
    EXPECT_NE(nullptr, m.description);
  }
  GDEFCORE_Language_Method m;
  memset(&m, 0, sizeof m);
  m.size = sizeof m;
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_language_method_builtin("core.nothing", 12, &m));
}

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

/* ---- methods of modules and of the host program ------------------------------- */

namespace {

/* What the test's methods are told to report. */
struct Says {
  std::string tag;
  std::string vary;
  size_t prefix = 0;
  GDEFCORE_Result detect = GDEFCORE_OK;
  GDEFCORE_Result link = GDEFCORE_OK;
  /* What the accessors gave. */
  std::string seen;
  /* A host link() asks for. */
  std::string link_host;
};

GDEFCORE_Result DetectSays(GDEFCORE_Language_Call * call, void * user) {
  Says * s = static_cast<Says *>(user);
  if (!s->tag.empty()) {
    gdefcore_language_report_tag(call, s->tag.data(), s->tag.size());
  }
  if (!s->vary.empty()) {
    gdefcore_language_report_vary(call, s->vary.data(), s->vary.size());
  }
  if (s->prefix != 0) {
    gdefcore_language_report_prefix(call, s->prefix);
  }
  return s->detect;
}

/* A region header names the language. */
GDEFCORE_Result DetectRegion(GDEFCORE_Language_Call * call, void * user) {
  const char * v = NULL;
  size_t n = 0;
  (void)user;
  gdefcore_language_report_vary(call, "X-Region", 8);
  if (gdefcore_language_call_header(call, "x-region", 8, &v, &n)) {
    gdefcore_language_report_tag(call, v, n);
  }
  return GDEFCORE_OK;
}

/* Marks a link with `?region=<tag>`, or edits and then fails. */
GDEFCORE_Result LinkSays(const GDEFCORE_Language_Call * call, const char * tag,
    size_t tag_len, GDEFCORE_Language_Reference * reference, void * user) {
  Says * s = static_cast<Says *>(user);
  (void)call;
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_language_reference_set_parameter(reference, "region", 6, tag,
          tag_len));
  if (!s->link_host.empty()) {
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_language_reference_set_host(reference, s->link_host.data(),
            s->link_host.size()));
  }
  return s->link;
}

GDEFCORE_Result DetectSecrets(GDEFCORE_Language_Call * call, void * user) {
  Says * s = static_cast<Says *>(user);
  const char * v = NULL;
  size_t n = 0;
  for (const char * h : {"Cookie", "Authorization", "Proxy-Authorization"}) {
    if (gdefcore_language_call_header(call, h, strlen(h), &v, &n)) {
      s->seen += h;
    }
  }
  for (const char * c : {"session", "other"}) {
    if (gdefcore_language_call_cookie(call, c, strlen(c), &v, &n)) {
      s->seen += std::string(c) + "=" + std::string(v, n) + ";";
    }
  }
  return GDEFCORE_OK;
}

GDEFCORE_Language_Method HostMethod(const char * name,
    decltype(GDEFCORE_Language_Method::detect) detect, decltype(GDEFCORE_Language_Method::link) link,
    void * user) {
  GDEFCORE_Language_Method m;
  memset(&m, 0, sizeof m);
  m.size = sizeof m;
  m.name = name;
  m.name_len = strlen(name);
  m.label = "A host method";
  m.detect = detect;
  m.link = link;
  m.user = user;
  return m;
}

/* Twelve headers, and French. */
GDEFCORE_Result DetectMany(GDEFCORE_Language_Call * call, void * user) {
  (void)user;
  for (int i = 0; i < 12; i++) {
    const std::string name = "X-" + std::string(1, static_cast<char>('a' + i));
    gdefcore_language_report_vary(call, name.data(), name.size());
  }
  gdefcore_language_report_tag(call, "fr", 2);
  return GDEFCORE_OK;
}

} /* namespace */

TEST_F(Negotiate, AMethodMayConsultAsManyHeadersAsAChoiceHolds) {
  GDEFCORE_Language_Method m =
      HostMethod("host.many", DetectMany, NULL, NULL);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_host_add_language_method(host_, &m));
  Methods("host.many");
  Got g = Choose(Ask("/about"));
  EXPECT_EQ("fr", g.tag);
  EXPECT_FALSE(g.uncacheable);
  EXPECT_NE(std::string::npos, g.vary.find("X-l")) << g.vary;
}

TEST_F(NegotiateLinks, ADetectionThatFailsWhileALinkIsWrittenKeepsNothing) {
  Says says;
  GDEFCORE_Language_Method m =
      HostMethod("host.says", DetectSays, LinkSays, &says);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_host_add_language_method(host_, &m));
  Methods("core.url_prefix host.says");
  GDEFCORE_Request * r = Visit(Ask("/about"));
  ASSERT_NE(0, gdefcore_request_cacheable(r));
  says.detect = GDEFCORE_ERR_IO;
  EXPECT_EQ("/x", Link(r, "/x"));
  EXPECT_EQ(0, gdefcore_request_cacheable(r));
}

TEST_F(NegotiateLinks, AHostProgramsMethodTakesItsPlaceInTheList) {
  Says says;
  GDEFCORE_Language_Method m =
      HostMethod("host.says", DetectSays, LinkSays, &says);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_host_add_language_method(host_, &m));
  /* Once, under `host.`, with something to run and to show. */
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_host_add_language_method(host_, &m));
  GDEFCORE_Language_Method bad =
      HostMethod("core.says", DetectSays, NULL, &says);
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_host_add_language_method(host_, &bad));
  bad = HostMethod("host.other", NULL, NULL, &says);
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      gdefcore_host_add_language_method(host_, &bad));
  /* A name the settings could not list is not taken. */
  for (const char * name : {"host..x", "host.x.", "host.", "host.X"}) {
    bad = HostMethod(name, DetectSays, NULL, &says);
    EXPECT_EQ(GDEFCORE_ERR_INVALID,
        gdefcore_host_add_language_method(host_, &bad))
        << name;
  }

  /* It may be listed, and is not until somebody does. */
  says.tag = "FR";
  EXPECT_EQ("en", Choose(Ask("/about")).tag);
  Methods("host.says core.browser");
  Got g = Choose(Ask("/about", Accept("pt-BR")));
  EXPECT_EQ("fr", g.tag);
  EXPECT_EQ("host.says", g.method);
  Methods("core.browser host.says");
  EXPECT_EQ("pt-BR", Choose(Ask("/about", Accept("pt-BR"))).tag);

  Methods("host.says");
  GDEFCORE_Request * r = Visit(Ask("/about"));
  EXPECT_EQ("/x?region=pt-BR", Link(r, "/x", "pt-BR"));
  /* A host nobody configured is not linked to: the reference is left as it
   * was. */
  says.link_host = "evil.example";
  EXPECT_EQ("/x", Link(r, "/x", "pt-BR"));
  says.link_host.clear();
  /* A failed link() leaves the reference as it was, and nothing of the page
   * is kept. */
  says.link = GDEFCORE_ERR_IO;
  r = Visit(Ask("/about"));
  EXPECT_EQ("/x", Link(r, "/x", "pt-BR"));
  EXPECT_EQ(0, gdefcore_request_cacheable(r));
}

TEST_F(Negotiate, AMethodsBadAnswerChangesNothingAndKeepsNothing) {
  Says says;
  /* In the URL, so that it may take a prefix. */
  GDEFCORE_Language_Method m =
      HostMethod("host.says", DetectSays, LinkSays, &says);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_host_add_language_method(host_, &m));
  Methods("host.says core.browser");
  const auto expect_passed_over = [&](const char * what) {
    Got g = Choose(Ask("/abc/about", Accept("pt-BR")));
    EXPECT_EQ("pt-BR", g.tag) << what;
    EXPECT_EQ("/abc/about", g.path) << what;
    EXPECT_TRUE(g.uncacheable) << what;
    EXPECT_EQ("Accept-Language", g.vary) << what;
  };
  says.tag = "fr";
  says.detect = GDEFCORE_ERR_IO;
  expect_passed_over("a failed detect");
  says.detect = GDEFCORE_OK;
  says.vary = "Not A Token";
  expect_passed_over("a Vary name that is not a token");
  says.vary = std::string(65, 'a');
  expect_passed_over("a Vary name too long");
  says.vary.clear();
  says.prefix = 2;
  expect_passed_over("a prefix inside a segment");
  says.prefix = 4096;
  expect_passed_over("a prefix past the path");

  /* A prefix that ends on a boundary and leaves a page is taken. */
  says.prefix = 4;
  Got g = Choose(Ask("/abc/about"));
  EXPECT_EQ("fr", g.tag);
  EXPECT_EQ("/about", g.path);
  EXPECT_FALSE(g.uncacheable);
}

TEST_F(Negotiate, AMethodIsNeverGivenTheSessionOrACredential) {
  Says says;
  GDEFCORE_Language_Method m =
      HostMethod("host.secrets", DetectSecrets, NULL, &says);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_host_add_language_method(host_, &m));
  Methods("host.secrets");
  Ask a("/about", Headers{{"cookie", "session=s3cret; other=1"},
                      {"authorization", "Bearer x"},
                      {"proxy-authorization", "Basic y"}});
  GDEFCORE_Language_Choice c;
  memset(&c, 0, sizeof c);
  c.size = sizeof c;
  a.Input();
  a.in.session_cookie = "session";
  a.in.session_cookie_len = 7;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_language_choose(catalog_, &a.in, &c));
  EXPECT_EQ("other=1;", says.seen);
}

TEST_F(NegotiateLinks, AModulesMethodRunsWhileTheModuleIsEnabled) {
  static Says says;
  says = Says();
  ModDef * def = NewMod("geo");
  def->LanguageMethod("region", DetectRegion, LinkSays, &says);
  ASSERT_EQ(GDEFCORE_OK, Install(def));
  Methods("geo.region core.browser");
  const Headers region{{"x-region", "fr"}, {"accept-language", "pt-BR"}};

  /* Listed, and passed over while its module is not enabled. */
  EXPECT_EQ("pt-BR", Choose(Ask("/about", region)).tag);
  ASSERT_EQ(GDEFCORE_OK, Enable("geo", {})) << last_error_;
  Got g = Choose(Ask("/about", region));
  EXPECT_EQ("fr", g.tag);
  EXPECT_EQ("geo.region", g.method);
  EXPECT_EQ("X-Region", g.vary);
  /* Consulted and silent: the answer still varies on it. */
  g = Choose(Ask("/about", Accept("pt-BR")));
  EXPECT_EQ("core.browser", g.method);
  EXPECT_EQ("X-Region, Accept-Language", g.vary);

  GDEFCORE_Request * r = Visit(Ask("/about", region));
  EXPECT_EQ("/x?region=fr", Link(r, "/x"));
  /* What is rendered and kept names the module and its data's version. */
  char * key = NULL;
  size_t n = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_access_render_key(catalog_, r, NULL, 0, NULL, 0, &key, &n));
  EXPECT_NE(std::string::npos, std::string(key, n).find(";geo.region@"));
  gdefcore_text_free(catalog_, key);

  GDEFCORE_Language_Method all[16];
  size_t count = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_language_methods(catalog_, all, 16, &count));
  ASSERT_LE(count, 16u);
  EXPECT_EQ("geo.region", std::string(all[count - 1].name));
  EXPECT_EQ("Method region", std::string(all[count - 1].label));

  /* Disabling succeeds, and the listed name is passed over. */
  ASSERT_EQ(GDEFCORE_OK, Disable("geo")) << last_error_;
  EXPECT_EQ("pt-BR", Choose(Ask("/about", region)).tag);
  EXPECT_EQ("/x", Link(Visit(Ask("/about", region)), "/x"));
  size_t after = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_language_methods(catalog_, NULL, 0, &after));
  EXPECT_EQ(count - 1, after);

  /* The administrator's page keeps the listed one, and says it cannot run. */
  ASSERT_EQ("", Hosts(""));
  char * html = NULL;
  size_t html_n = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_settings_form_html(catalog_, Req(editor_), "core.language", 13,
          "/x", "t", &html, &html_n));
  const std::string page(html, html_n);
  gdefcore_text_free(catalog_, html);
  const size_t gone = page.find("name=\"m.on.geo.region\"");
  ASSERT_NE(std::string::npos, gone) << page;
  EXPECT_NE(std::string::npos, page.find("Unavailable")) << page;
  EXPECT_NE(std::string::npos,
      page.find("name=\"m.rows\" value=\"geo.region core.browser "))
      << page;
}

TEST_F(Negotiate, AModuleWhoseMethodHasNoHandlerIsRefused) {
  ModDef * def = NewMod("geo");
  def->LanguageMethod("region", NULL);
  ASSERT_EQ(GDEFCORE_OK, Install(def));
  EXPECT_NE(GDEFCORE_OK, Enable("geo", {}));
  EXPECT_NE(std::string::npos, last_error_.find("geo.region")) << last_error_;
}

/* Consults a header only for a French path, which only a switcher's trial of
 * an English page asks about. */
GDEFCORE_Result DetectFrenchPath(GDEFCORE_Language_Call * call, void * user) {
  size_t n = 0;
  const char * path = gdefcore_language_call_path(call, &n);
  (void)user;
  if (std::string(path, n).rfind("/fr/", 0) == 0) {
    gdefcore_language_report_vary(call, "X-Trial", 7);
  }
  return GDEFCORE_OK;
}

/* The switcher as the request @p a makes it is drawn. */
class NegotiateSwitcher : public NegotiateRender {
 protected:
  GDEFCORE_Result Draw(Ask & a, std::string * out,
      GDEFCORE_Request ** request = NULL) {
    GDEFCORE_Request * r = Req();
    char * html = NULL;
    size_t n = 0;
    GDEFCORE_Result rc =
        gdefcore_language_negotiate(catalog_, r, a.Input(), NULL);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_language_switcher_bind(r, a.Input(), NULL, NULL);
    }
    if (rc == GDEFCORE_OK) {
      if (subject_ != NULL) {
        EXPECT_EQ(GDEFCORE_OK,
            gdefcore_request_record_subject(r, subject_, strlen(subject_)));
      }
      rc = gdefcore_render_widget(catalog_, routes_, r, cache_,
          GDEFCORE_WIDGET_LANGUAGE, strlen(GDEFCORE_WIDGET_LANGUAGE), "", 0,
          a.path.data(), a.path.size(), GDEFCORE_RENDER_PAGE_FUEL, &html, &n);
    }
    out->assign(html == NULL ? "" : html, n);
    gdefcore_text_free(catalog_, html);
    if (request != NULL) {
      *request = r;
    }
    return rc;
  }

  static bool Has(const std::string & hay, const char * needle) {
    return hay.find(needle) != std::string::npos;
  }

  const char * subject_ = NULL; /* recorded before the switcher is drawn */
};

TEST_F(NegotiateSwitcher, AKeptSwitcherRecordsItsSubjectsOnTheRequest) {
  Ask about("/about");
  std::string first, second;
  GDEFCORE_Request * r = NULL;
  char who[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK, gdefcore_id_generate(who));
  subject_ = who;
  ASSERT_EQ(GDEFCORE_OK, Draw(about, &first));
  const size_t kept = gdefcore_fragment_count(cache_);
  subject_ = NULL;
  ASSERT_EQ(GDEFCORE_OK, Draw(about, &second, &r));
  EXPECT_EQ(first, second);
  ASSERT_EQ(kept, gdefcore_fragment_count(cache_)) << "CONTROL: it was a hit";
  ASSERT_EQ(1u, gdefcore_request_subject_count(r));
}

TEST_F(NegotiateSwitcher, ACachedSwitcherIsEachPagesAndEachVisitorsOwn) {
  Ask about("/about");
  Ask other("/other");
  Ask french("/about", Accept("fr"));
  std::string first, second, third;
  for (int round = 0; round < 2; round++) {
    ASSERT_EQ(GDEFCORE_OK, Draw(about, &first));
    ASSERT_EQ(GDEFCORE_OK, Draw(other, &second));
    ASSERT_EQ(GDEFCORE_OK, Draw(french, &third));
    EXPECT_TRUE(Has(first, "href=\"/fr/about\"")) << first;
    EXPECT_FALSE(Has(first, "href=\"/en/about\"")) << first;
    EXPECT_TRUE(Has(second, "href=\"/fr/other\"")) << second;
    EXPECT_FALSE(Has(second, "/about")) << second;
    EXPECT_TRUE(Has(third, "href=\"/en/about\"")) << third;
    EXPECT_FALSE(Has(third, "href=\"/fr/about\"")) << third;
  }
}

TEST_F(NegotiateSwitcher, ATrialsHeadersReachVary) {
  GDEFCORE_Language_Method m =
      HostMethod("host.trial", DetectFrenchPath, NULL, NULL);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_host_add_language_method(host_, &m));
  Methods("host.trial core.url_prefix");
  EXPECT_EQ("", Choose(Ask("/en/about")).vary);
  Ask a("/en/about");
  std::string out;
  GDEFCORE_Request * r = NULL;
  ASSERT_EQ(GDEFCORE_OK, Draw(a, &out, &r));
  char names[GDEFCORE_LANGUAGE_VARY_MAX]
            [GDEFCORE_LANGUAGE_VARY_NAME_MAX + 1];
  size_t n = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_language_switcher_vary(r, names, &n));
  ASSERT_EQ(1u, n) << out;
  EXPECT_STREQ("X-Trial", names[0]);
}

TEST_F(NegotiateSwitcher, ALongPageIsOfferedNoForm) {
  Methods("core.url_prefix core.cookie");
  Ask fits("/about", Headers(), "q=" + std::string(1900, 'a'));
  Ask long_("/about", Headers(), "q=" + std::string(2100, 'a'));
  std::string out;
  ASSERT_EQ(GDEFCORE_OK, Draw(fits, &out));
  EXPECT_TRUE(Has(out, "<form"));
  ASSERT_EQ(GDEFCORE_OK, Draw(long_, &out));
  EXPECT_EQ("", out);
}

TEST_F(NegotiateLinks, EveryFailedAllocationOfASwitcherIsOutOfMemory) {
  FailNth & fail = fail_;
  Close();
  catalog_alloc_ = &fail.alloc;
  Open();
  ASSERT_EQ(GDEFCORE_OK, DeclareLanguages(catalog_, "en fr"));
  Methods("core.cookie core.url_prefix");
  uint8_t * kit = NULL;
  size_t kit_n = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_render_kit(catalog_, &kit, &kit_n));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_render_install(catalog_, kit, kit_n));
  gdefcore_text_free(catalog_, reinterpret_cast<char *>(kit));
  GDEFCORE_Routes * routes = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_routes_create(NULL, &routes));
  Ask a("/about", Headers{{"cookie", "__Host-lang=en"}});
  GDEFCORE_Request * r = Visit(a);
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_language_switcher_bind(r, a.Input(), NULL, NULL));
  std::string whole;
  long failures = 0;
  for (long n = 0; n < 5000; n++) {
    char * html = NULL;
    size_t len = 0;
    fail.seen = 0;
    fail.target = n;
    fail.armed = n > 0;
    GDEFCORE_Result rc = gdefcore_render_widget(catalog_, routes, r, NULL,
        GDEFCORE_WIDGET_LANGUAGE, strlen(GDEFCORE_WIDGET_LANGUAGE), "", 0,
        "/about", 6, GDEFCORE_RENDER_PAGE_FUEL, &html, &len);
    fail.armed = false;
    const std::string got(html == NULL ? "" : html, len);
    gdefcore_text_free(catalog_, html);
    if (n == 0) {
      ASSERT_EQ(GDEFCORE_OK, rc);
      ASSERT_NE(std::string::npos, got.find("value=\"fr\"")) << got;
      whole = got;
      continue;
    }
    if (rc == GDEFCORE_OK) {
      EXPECT_EQ(whole, got) << n;
    } else {
      failures += 1;
    }
    if (fail.seen < n) {
      break;
    }
  }
  EXPECT_GT(failures, 0);
  gdefcore_routes_destroy(routes);
}
