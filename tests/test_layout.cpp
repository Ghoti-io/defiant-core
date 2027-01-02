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
 * Widget types and layouts chosen through the route trie (site admin story
 * 7). A layout places widgets into the regions its page template declares; a
 * rule or a module's contributor chooses it by path, most specific first, in an
 * order that does not depend on registration; an alter hook may refine the
 * choice and can deny nothing.
 *
 * Every test carries a CONTROL: the viewer, the module or the order that DOES
 * get the thing the others do not, so a refusal is a refusal and not an empty
 * page. The real-source plants are in tools/check-layout.sh, and each names the
 * test that must turn red.
 */

#include "fail_nth.h"
#include "grants_fixture.h"
#include "size_structs.h"

namespace {

using namespace gfx;

const char kRule[] = "core.layout-rule";
const char kDisplay[] = "core.display";

/* A route handler that owns the request, as a page does. */
void OwnPage(const GDEFCORE_Route_Call * call) {
  const char * v = NULL;
  size_t n = 0;
  if (gdefcore_route_call_capture(call, "id", 2, &v, &n)) {
    gdefcore_request_set_resolution(call->request, v, n);
  }
}

/* ---- contributors, widget providers and hooks the tests install ---------- */

struct Offering {
  const char * layout;
  int calls = 0;
  /* What the contributor tries besides offering. */
  const char * hijack = NULL;   /* a resolution to set */
  size_t seen_size = 0;         /* the size the call carried */
  GDEFCORE_Result own_offer = GDEFCORE_OK;
  bool sized = false;           /* offer at offer_size, not at sizeof */
  size_t offer_size = 0;
};

void Offer(const GDEFCORE_Contributor_Call * call) {
  Offering * o = (Offering *)call->data;
  GDEFCORE_Offer offer;
  o->calls += 1;
  o->seen_size = call->size;
  if (o->hijack != NULL) {
    (void)gdefcore_request_set_resolution(call->request, o->hijack,
        strlen(o->hijack));
    (void)gdefcore_request_set_note(call->request, "hijack", 6, "yes", 3);
  }
  memset(&offer, 0, sizeof offer);
  offer.size = o->sized ? o->offer_size : sizeof offer;
  offer.value = o->layout;
  offer.value_len = strlen(o->layout);
  o->own_offer = gdefcore_contributor_offer(call, &offer);
}

struct Ticker {
  int calls = 0;
  std::string target;
};

GDEFCORE_Result TickerFn(GDEFCORE_Request * request, const char * target,
    size_t target_len, GDEFCORE_Widget_Sink * sink, void * user) {
  Ticker * t = (Ticker *)user;
  std::string text = "Ticker:" + std::string(target, target_len);
  (void)request;
  t->calls += 1;
  t->target.assign(target, target_len);
  return gdefcore_widget_bind_text(sink, "title", 5, text.data(), text.size());
}

/* A refinement of the layout: for the principal named, another layout; with
 * `deny`, every wrong thing a hook could try. */
struct Refine {
  std::string who;       /* the principal it refines for ("" for everyone) */
  std::string when;      /* the layout it refines (""  for any) */
  std::string to;        /* the layout it names */
  int deny = 0;          /* report a denial as well */
  int fail = 0;          /* fail */
  int calls = 0;
  size_t seen_size = 0;
  std::string saw_path;
};

GDEFCORE_Result RefineFn(GDEFCORE_Request * request, const void * args,
    GDEFCORE_Alter * alter, GDEFCORE_Hook_Out * out, void * user) {
  Refine * r = (Refine *)user;
  const GDEFCORE_Layout_Hook * hook = (const GDEFCORE_Layout_Hook *)args;
  size_t n = 0;
  const char * who = gdefcore_request_principal(request, &n);
  const char * text = NULL;
  size_t text_len = 0;
  r->calls += 1;
  r->seen_size = hook->size;
  r->saw_path.assign(hook->path, hook->path_len);
  if (r->deny) {
    out->decision = GDEFCORE_DECISION_DENY;
  }
  if (r->fail) {
    return GDEFCORE_ERR_INTERNAL;
  }
  (void)gdefcore_alter_text(alter, &text, &text_len);
  if ((r->who.empty() || (who != NULL && r->who == std::string(who, n))) &&
      (r->when.empty() || r->when == std::string(text, text_len))) {
    return gdefcore_alter_set(alter, r->to.data(), r->to.size());
  }
  return GDEFCORE_OK;
}

class Layouts : public GrantsFixture {
 protected:
  std::vector<GDEFCORE_Routes *> tables_;
  std::string alpha_, beta_;
  std::string reader_, vip_, layouter_;
  std::string refusal_;

  void SetUp() override {
    GrantsFixture::SetUp();
    uint8_t * bytes = NULL;
    size_t n = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_render_kit(catalog_, &bytes, &n));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_render_install(catalog_, bytes, n));
    gdefcore_text_free(catalog_, (char *)bytes);
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_grant(catalog_, "authenticated", 13, "Read posts", 10,
            GDEFCORE_ACCESS_CONFIRM_AUTHENTICATED,
            strlen(GDEFCORE_ACCESS_CONFIRM_AUTHENTICATED)));
    Declare(Perm("Read news", "news.read", GDEFCORE_ACCESS_ANY));
    Role("layouters");
    Grant("layouters", GDEFCORE_LAYOUT_EDIT_DISPLAY_LABEL);
    Grant("layouters", GDEFCORE_LAYOUT_EDIT_RULE_LABEL);
    Role("newsreaders");
    Grant("newsreaders", "Read news");
    layouter_ = Principal("layouters");
    vip_ = Principal("newsreaders");
    reader_ = Principal();
    alpha_ = SaveNode("Alpha", "Alpha body");
    beta_ = SaveNode("Beta", "Beta body");
  }

  /* A world of its own with the kit installed, for a probe that wants one. */
  void Fresh() {
    for (GDEFCORE_Routes * t : tables_) {
      gdefcore_routes_destroy(t);
    }
    tables_.clear();
    Close();
    Defs().clear();
    Open();
    uint8_t * bytes = NULL;
    size_t n = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_render_kit(catalog_, &bytes, &n));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_render_install(catalog_, bytes, n));
    gdefcore_text_free(catalog_, (char *)bytes);
  }

  void TearDown() override {
    for (GDEFCORE_Routes * t : tables_) {
      gdefcore_routes_destroy(t);
    }
    tables_.clear();
    GrantsFixture::TearDown();
  }

  std::string SaveNode(const char * title, const char * body,
      GDEFCORE_Catalog * catalog = NULL) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Value values[2];
    const char * slots[2] = {title, body};
    size_t lens[2] = {strlen(title), strlen(body)};
    GDEFCORE_Catalog * c = catalog != NULL ? catalog : catalog_;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_entity_create(c, kPost, strlen(kPost), id, NULL));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(c, NULL, 0, &cs));
    for (int i = 0; i < 2; i++) {
      memset(&values[i], 0, sizeof values[i]);
      values[i].size = sizeof values[i];
      values[i].field = i == 0 ? "title" : "body";
      values[i].field_len = i == 0 ? 5 : 4;
      values[i].texts = &slots[i];
      values[i].text_lens = &lens[i];
      values[i].count = 1;
    }
    EXPECT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, id, strlen(id), "en", 2, values, 2));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
    return std::string(id);
  }

  /* A route table with the pages the tests go to: /page/<id> and /news/<id>
   * own the request and resolve to the entity, as a content handler does. The
   * enabled modules' contributors are added to it. */
  GDEFCORE_Routes * Table() {
    GDEFCORE_Routes * routes = NULL;
    char * err = NULL;
    size_t err_len = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_routes_create(NULL, &routes));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_routes_set_check(routes,
                               gdefcore_access_route_check, catalog_));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_module_add_routes(host_, (const uint8_t *)kTenant,
                               1, NULL, routes, &err, &err_len))
        << (err == NULL ? "" : std::string(err, err_len));
    gdefcore_routes_free(routes, err);
    for (const char * path : {"/page/:id", "/news/:id"}) {
      GDEFCORE_Route_Spec spec;
      memset(&spec, 0, sizeof spec);
      spec.size = sizeof spec;
      std::string machine = std::string("test.") + (path[1] == 'p' ? "page" : "news");
      spec.machine = machine.c_str();
      spec.machine_len = machine.size();
      spec.path = path;
      spec.path_len = strlen(path);
      spec.call_fn = OwnPage;
      spec.title = "Page";
      spec.title_len = 4;
      spec.permission = "read";
      spec.permission_len = 4;
      spec.entity_capture = "id";
      spec.entity_capture_len = 2;
      EXPECT_EQ(GDEFCORE_OK, gdefcore_route_add_spec(routes, &spec, NULL, NULL));
    }
    tables_.push_back(routes);
    return routes;
  }

  GDEFCORE_Request * TenantReq(const char * tenant, size_t tenant_len,
      const std::string & who = std::string()) {
    GDEFCORE_Request * r = NULL;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_request_create((const uint8_t *)tenant,
                               tenant_len, 0, 0, NULL, &r));
    requests_.push_back(r);
    if (!who.empty()) {
      EXPECT_EQ(GDEFCORE_OK, gdefcore_request_set_principal(r, who.data(), who.size()));
    }
    return r;
  }

  /* The page as @p who sees it, "<error ...>" when there is none. */
  std::string Show(const std::string & who, const std::string & path,
      GDEFCORE_Routes * routes = NULL, GDEFCORE_Catalog * catalog = NULL,
      GDEFCORE_Request * request = NULL) {
    char * bytes = NULL;
    size_t n = 0;
    GDEFCORE_Catalog * c = catalog != NULL ? catalog : catalog_;
    GDEFCORE_Result rc = gdefcore_render_page(c, routes, request != NULL ? request : Req(who),
        path.data(), path.size(), GDEFCORE_RENDER_PAGE_FUEL, &bytes, &n);
    if (rc != GDEFCORE_OK) {
      return std::string("<error ") + gdefcore_result_string(rc) + ">";
    }
    std::string out(bytes, n);
    gdefcore_text_free(c, bytes);
    return out;
  }

  /* The layout chosen for a page, "<none>" when no layout applies. */
  std::string Chosen(const std::string & who, const std::string & path,
      GDEFCORE_Routes * routes) {
    GDEFCORE_Request * req = Req(who);
    char * resolved = NULL;
    size_t resolved_len = 0;
    char * name = NULL;
    size_t name_len = 0;
    std::string out = "<none>";
    if (path != "/") {
      if (gdefcore_form_resolve(routes, catalog_, req, path.data(), path.size(),
              &resolved, &resolved_len) == GDEFCORE_OK) {
        gdefcore_request_set_resolution(req, resolved, resolved_len);
        gdefcore_text_free(catalog_, resolved);
      }
    }
    if (gdefcore_layout_select(catalog_, routes, req, path.data(), path.size(),
            &name, &name_len) == GDEFCORE_OK) {
      out.assign(name, name_len);
      gdefcore_text_free(catalog_, name);
    }
    return out;
  }

  std::string IdOf(const char * type, const char * name,
      GDEFCORE_Catalog * catalog = NULL) {
    GDEFCORE_Catalog * c = catalog != NULL ? catalog : catalog_;
    char ** ids = NULL;
    size_t n = 0;
    std::string found;
    if (gdefcore_entity_ids(c, type, strlen(type), &ids, &n) != GDEFCORE_OK) {
      return found;
    }
    for (size_t i = 0; i < n && found.empty(); i++) {
      char ** t = NULL;
      size_t * l = NULL;
      size_t cnt = 0;
      if (gdefcore_entity_values(c, NULL, GDEFCORE_VIEW_PUBLISHED, ids[i],
              strlen(ids[i]), "en", 2, "name", 4, &t, &l, &cnt) != GDEFCORE_OK) {
        continue;
      }
      if (cnt > 0 && std::string(t[0], l[0]) == name) {
        found = ids[i];
      }
      gdefcore_values_free(c, t, l, cnt);
    }
    gdefcore_ids_free(c, ids, n);
    return found;
  }

  /* Save a core.template, made if there is none. */
  GDEFCORE_Result PutTemplate(const char * name, const char * kind,
      const std::string & body) {
    std::string id = IdOf("core.template", name);
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Value values[3];
    const char * slots[3] = {name, body.c_str(), kind};
    size_t lens[3] = {strlen(name), body.size(), strlen(kind)};
    const char * fields[3] = {"name", "body", "kind"};
    char fresh[GDEFCORE_PUBLIC_ID_LEN + 1];
    if (id.empty()) {
      EXPECT_EQ(GDEFCORE_OK, gdefcore_entity_create(catalog_, "core.template", 13,
                                 fresh, NULL));
      id = fresh;
    }
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    for (int i = 0; i < 3; i++) {
      memset(&values[i], 0, sizeof values[i]);
      values[i].size = sizeof values[i];
      values[i].field = fields[i];
      values[i].field_len = strlen(fields[i]);
      values[i].texts = &slots[i];
      values[i].text_lens = &lens[i];
      values[i].count = 1;
    }
    EXPECT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, id.data(), id.size(), "en", 2,
                               values, 3));
    GDEFCORE_Result rc = gdefcore_changeset_apply(cs, "core.template", 13);
    Remember(cs);
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  void Remember(GDEFCORE_Changeset * cs) {
    size_t n = 0;
    const char * why = gdefcore_changeset_refusal(cs, &n);
    refusal_ = why == NULL ? "" : std::string(why, n);
  }

  /* Save a layout (`core.display`) of page template @p tmpl with @p panes,
   * made if there is none. The result is apply's. */
  GDEFCORE_Result PutLayout(const char * name, const char * tmpl,
      const std::vector<std::string> & panes, GDEFCORE_Request * request = NULL,
      bool create = true) {
    std::string id = IdOf(kDisplay, name);
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Value values[3];
    const char * slots1[1] = {name};
    size_t lens1[1] = {strlen(name)};
    const char * slots2[1] = {tmpl};
    size_t lens2[1] = {strlen(tmpl)};
    std::vector<const char *> slots3;
    std::vector<size_t> lens3;
    char fresh[GDEFCORE_PUBLIC_ID_LEN + 1];
    if (id.empty()) {
      if (!create) {
        return GDEFCORE_ERR_INVALID;
      }
      EXPECT_EQ(GDEFCORE_OK, gdefcore_entity_create(catalog_, kDisplay, strlen(kDisplay),
                                 fresh, NULL));
      id = fresh;
    }
    for (const std::string & p : panes) {
      slots3.push_back(p.c_str());
      lens3.push_back(p.size());
    }
    memset(values, 0, sizeof values);
    values[0].size = sizeof values[0];
    values[0].field = "name";
    values[0].field_len = 4;
    values[0].texts = slots1;
    values[0].text_lens = lens1;
    values[0].count = 1;
    values[1].size = sizeof values[1];
    values[1].field = "layout";
    values[1].field_len = 6;
    values[1].texts = slots2;
    values[1].text_lens = lens2;
    values[1].count = 1;
    values[2].size = sizeof values[2];
    values[2].field = "panes";
    values[2].field_len = 5;
    values[2].texts = slots3.data();
    values[2].text_lens = lens3.data();
    values[2].count = slots3.size();
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    if (request != NULL) {
      gdefcore_changeset_set_request(cs, request);
    }
    GDEFCORE_Result rc = gdefcore_entity_save(cs, id.data(), id.size(), "en", 2,
        values, 3);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, kDisplay, strlen(kDisplay));
    }
    Remember(cs);
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  /* The panes of a stored layout, one per line. */
  std::string PanesOf(const char * name) {
    std::string id = IdOf(kDisplay, name);
    char ** t = NULL;
    size_t * l = NULL;
    size_t c = 0;
    std::string out;
    if (id.empty() || gdefcore_entity_values(catalog_, NULL, GDEFCORE_VIEW_PUBLISHED,
                          id.data(), id.size(), "en", 2, "panes", 5, &t, &l, &c) !=
                          GDEFCORE_OK) {
      return "<none>";
    }
    for (size_t i = 0; i < c; i++) {
      out += std::string(t[i], l[i]) + "\n";
    }
    gdefcore_values_free(catalog_, t, l, c);
    return out;
  }

  /* A rule of the site. */
  GDEFCORE_Result PutRule(const char * name, const char * path, const char * layout,
      const char * type = NULL, int exact = 0, int weight = 0,
      GDEFCORE_Catalog * catalog = NULL, GDEFCORE_Request * request = NULL) {
    GDEFCORE_Catalog * c = catalog != NULL ? catalog : catalog_;
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Layout_Rule rule;
    memset(&rule, 0, sizeof rule);
    rule.size = sizeof rule;
    rule.path = path;
    rule.path_len = strlen(path);
    rule.layout = layout;
    rule.layout_len = strlen(layout);
    rule.type = type;
    rule.type_len = type == NULL ? 0 : strlen(type);
    rule.exact = exact;
    rule.weight = weight;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(c, NULL, 0, &cs));
    if (request != NULL) {
      gdefcore_changeset_set_request(cs, request);
    }
    GDEFCORE_Result rc = gdefcore_layout_stage_rule(cs, name, strlen(name), &rule);
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, kRule, strlen(kRule));
    }
    Remember(cs);
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  GDEFCORE_Result Forget(const char * name) {
    GDEFCORE_Changeset * cs = NULL;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    GDEFCORE_Result rc = gdefcore_layout_stage_forget(cs, name, strlen(name));
    if (rc == GDEFCORE_OK) {
      rc = gdefcore_changeset_apply(cs, kRule, strlen(kRule));
    }
    gdefcore_changeset_destroy(cs);
    return rc;
  }

  /* The offers for a path, "value@source" in order. */
  std::string Offers(GDEFCORE_Routes * routes, const std::string & path,
      const std::string & who = std::string()) {
    GDEFCORE_Offers * offers = NULL;
    std::string out;
    GDEFCORE_Result rc = gdefcore_routes_offers(routes, catalog_, Req(who),
        GDEFCORE_CONTRIBUTOR_LAYOUT, sizeof GDEFCORE_CONTRIBUTOR_LAYOUT - 1,
        path.data(), path.size(), &offers);
    if (rc != GDEFCORE_OK) {
      return std::string("<error ") + gdefcore_result_string(rc) + ">";
    }
    for (size_t i = 0; i < gdefcore_offers_count(offers); i++) {
      const char * v = NULL;
      const char * s = NULL;
      size_t vl = 0;
      size_t sl = 0;
      EXPECT_EQ(GDEFCORE_OK, gdefcore_offers_at(offers, i, &v, &vl, &s, &sl));
      out += (i > 0 ? " " : "") + std::string(v, vl) + "@" + std::string(s, sl);
    }
    gdefcore_offers_free(offers);
    return out;
  }

  GDEFCORE_Result AddContributor(GDEFCORE_Routes * routes, const char * machine,
      const char * path, GDEFCORE_Contributor_Fn fn, void * data, int exact = 0,
      int weight = 0, const char * kind = GDEFCORE_CONTRIBUTOR_LAYOUT) {
    GDEFCORE_Contributor_Spec spec;
    memset(&spec, 0, sizeof spec);
    spec.size = sizeof spec;
    spec.kind = kind;
    spec.kind_len = strlen(kind);
    spec.machine = machine;
    spec.machine_len = strlen(machine);
    spec.path = path;
    spec.path_len = strlen(path);
    spec.exact = exact;
    spec.weight = weight;
    spec.fn = fn;
    spec.data = data;
    return gdefcore_routes_add_contributor(routes, &spec, NULL, NULL);
  }
};

/* ---- the catalog ------------------------------------------------------------ */

TEST_F(Layouts, TheKitMovesTheFrontAndPostDisplaysOntoLayoutsChosenByRules) {
  GDEFCORE_Routes * routes = Table();
  /* The rules are data, and the displays are layouts. */
  EXPECT_FALSE(IdOf(kRule, "site.front").empty());
  EXPECT_FALSE(IdOf(kRule, "site.post").empty());
  EXPECT_EQ("front", Chosen("", "/", routes));
  EXPECT_EQ("post", Chosen("", "/page/" + alpha_, routes));
  std::string front = Show("", "/", routes);
  EXPECT_NE(std::string::npos, front.find("class=\"recent\"")) << front;
  EXPECT_NE(std::string::npos, front.find("Alpha")) << front;
  std::string post = Show("", "/page/" + alpha_, routes);
  EXPECT_NE(std::string::npos, post.find("<article class=\"post\"><h1>Alpha</h1>")) << post;
  EXPECT_EQ(std::string::npos, post.find("class=\"recent\"")) << post;
  /* CONTROL: no route table at all is the same two pages. */
  EXPECT_EQ(front, Show("", "/"));
  /* A page no rule reaches is what an unknown path is. */
  ASSERT_EQ(GDEFCORE_OK, Forget("site.post"));
  EXPECT_EQ("<none>", Chosen("", "/page/" + alpha_, routes));
  EXPECT_EQ("<error Invalid argument>", Show("", "/page/" + alpha_, routes));
  EXPECT_EQ(front, Show("", "/", routes)) << "the front page is a rule of its own";
}

TEST_F(Layouts, TheCatalogHasTenTypesAndAModuleAddsMore) {
  EXPECT_EQ(10u, gdefcore_layout_widget_count(catalog_));
  const char * kinds[10][2] = {{"sitename", "core.sitename"}, {"title", "core.title"},
      {"content", "core.pane"}, {"menu", "core.menu"}, {"tabs", "core.tabs"},
      {"breadcrumbs", "core.breadcrumbs"}, {"messages", "core.messages"},
      {"recent", "core.pane"}, {"view", "core.viewresult"},
      {"core.language_switcher", "core.language"}};
  for (size_t i = 0; i < 10; i++) {
    GDEFCORE_Layout_Widget w;
    memset(&w, 0, sizeof w);
    w.size = sizeof w;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_layout_widget_at(catalog_, i, &w));
    EXPECT_EQ(kinds[i][0], std::string(w.name, w.name_len));
    EXPECT_EQ(kinds[i][1], std::string(w.kind, w.kind_len));
    EXPECT_EQ(static_cast<int>(i) + 1, w.builtin);
    /* Each type's template kind and its default template are stored data. */
    EXPECT_FALSE(IdOf("core.template-kind", kinds[i][1]).empty()) << kinds[i][1];
    EXPECT_FALSE(IdOf("core.template", std::string(w.template_name, w.template_len).c_str()).empty())
        << std::string(w.template_name, w.template_len);
  }
  GDEFCORE_Layout_Widget past;
  memset(&past, 0, sizeof past);
  past.size = sizeof past;
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_layout_widget_at(catalog_, 10, &past));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_layout_widget_find(catalog_, "news.ticker", 11, &past));
  /* A module adds one, with no change to the kernel; it is the module's while
   * it is enabled. */
  Ticker ticker;
  ModDef * news = NewMod("news");
  news->Widget("ticker", "core.pane", TickerFn, &ticker);
  ASSERT_EQ(GDEFCORE_OK, Install(news));
  EXPECT_EQ(10u, gdefcore_layout_widget_count(catalog_)) << "installed, not enabled";
  ASSERT_EQ(GDEFCORE_OK, Enable("news", {})) << last_error_;
  EXPECT_EQ(11u, gdefcore_layout_widget_count(catalog_));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_layout_widget_find(catalog_, "news.ticker", 11, &past));
  EXPECT_EQ("news", std::string(past.module, past.module_len));
  EXPECT_EQ(0, past.builtin);
  EXPECT_EQ("news.ticker", std::string(past.template_name, past.template_len));
  ASSERT_EQ(GDEFCORE_OK, Disable("news"));
  EXPECT_EQ(10u, gdefcore_layout_widget_count(catalog_));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_layout_widget_find(catalog_, "news.ticker", 11, &past));
}

TEST_F(Layouts, AModuleWidgetAndSelectorChangeAPageWithNoKernelChange) {
  Ticker ticker;
  Offering offering;
  offering.layout = "news";
  ModDef * news = NewMod("news");
  news->Widget("ticker", "core.pane", TickerFn, &ticker);
  news->Contributor("skin", GDEFCORE_CONTRIBUTOR_LAYOUT, "/news", Offer, &offering);
  ASSERT_EQ(GDEFCORE_OK, Install(news));
  /* A layout cannot place a module's widget before the module is enabled. */
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      PutLayout("news", "layout", {"main content", "side news.ticker"})) << refusal_;
  EXPECT_NE(std::string::npos, refusal_.find("news.ticker")) << refusal_;
  ASSERT_EQ(GDEFCORE_OK, Enable("news", {})) << last_error_;
  ASSERT_EQ(GDEFCORE_OK, PutTemplate("news.ticker", "core.pane",
      "<% use title; %><aside class=\"ticker\"><%= title %></aside>")) << refusal_;
  ASSERT_EQ(GDEFCORE_OK,
      PutLayout("news", "layout", {"main content", "side news.ticker"})) << refusal_;
  GDEFCORE_Routes * routes = Table();
  std::string plain = Show("", "/page/" + alpha_, routes);
  std::string news_page = Show("", "/news/" + alpha_, routes);
  EXPECT_EQ("news", Chosen("", "/news/" + alpha_, routes));
  EXPECT_EQ("post", Chosen("", "/page/" + alpha_, routes));
  EXPECT_NE(std::string::npos, news_page.find("<aside class=\"ticker\">Ticker:</aside>"))
      << news_page;
  EXPECT_EQ(std::string::npos, plain.find("ticker")) << "CONTROL: the other page";
  EXPECT_EQ(std::string::npos, plain.find("site-name")) << "CONTROL: the default layout has none";
  EXPECT_EQ(1, ticker.calls);
  /* The main content is the same bytes on both: the contributor and the widget
   * add around it. */
  const std::string article = "<article class=\"post\"><h1>Alpha</h1>";
  EXPECT_NE(std::string::npos, plain.find(article)) << plain;
  EXPECT_NE(std::string::npos, news_page.find(article)) << news_page;
  /* A placement's target goes to the provider. */
  ASSERT_EQ(GDEFCORE_OK,
      PutLayout("news", "layout", {"main content", "side news.ticker headlines"}));
  EXPECT_NE(std::string::npos,
      Show("", "/news/" + alpha_, routes).find("Ticker:headlines")) << "the target is the provider's";
  EXPECT_EQ("headlines", ticker.target);
  /* The module off is never refused for a layout that places its widget: the
   * disable may be a security decision. The page is built without the widget,
   * the rest of the layout still draws, and the placement stays, unavailable. */
  ASSERT_EQ(GDEFCORE_OK,
      PutLayout("post", "layout", {"main content", "side news.ticker headlines", "side sitename"}))
      << refusal_;
  const int calls_before = ticker.calls;
  ASSERT_NE(std::string::npos, Show("", "/page/" + alpha_, Table()).find("Ticker:headlines"));
  EXPECT_EQ(calls_before + 1, ticker.calls);
  ASSERT_EQ(GDEFCORE_OK, Disable("news")) << last_error_;
  GDEFCORE_Routes * after = Table();
  EXPECT_EQ("post", Chosen("", "/news/" + alpha_, after)) << "no contributor, no skin";
  const std::string gone = Show("", "/page/" + alpha_, after);
  EXPECT_EQ(std::string::npos, gone.find("ticker")) << gone;
  EXPECT_NE(std::string::npos, gone.find("<span class=\"site-name\">")) << "the rest of the layout draws: " << gone;
  EXPECT_NE(std::string::npos, gone.find("<article class=\"post\"><h1>Alpha</h1>")) << gone;
  EXPECT_EQ(calls_before + 1, ticker.calls) << "a disabled module's widget never runs";
  EXPECT_EQ("main content\nside news.ticker headlines\nside sitename\n", PanesOf("post"))
      << "the placement is kept";
  /* The layout can still be edited around the kept placement... */
  EXPECT_EQ(GDEFCORE_OK,
      PutLayout("post", "layout",
          {"main content", "side news.ticker headlines", "side sitename", "side recent"}))
      << refusal_;
  /* ...but a new placement of the gone widget is refused (CONTROL). */
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      PutLayout("post", "layout", {"main content", "side news.other"}));
  /* The module on again: the widget draws as before. */
  ASSERT_EQ(GDEFCORE_OK, Enable("news", {})) << last_error_;
  EXPECT_NE(std::string::npos,
      Show("", "/page/" + alpha_, Table()).find("Ticker:headlines"));
}

TEST_F(Layouts, MessagesAndTheSiteNameAndTitleAreWidgets) {
  /* Messages has an empty source: it draws nothing, and not even a wrapper. */
  ASSERT_EQ(GDEFCORE_OK, PutLayout("post", "layout",
      {"main content", "side messages", "side sitename", "main title"}));
  std::string page = Show("", "/page/" + alpha_, Table());
  EXPECT_EQ(std::string::npos, page.find("message")) << page;
  EXPECT_NE(std::string::npos, page.find("<span class=\"site-name\">My site</span>")) << page;
  /* The site name is the setting core.site_title (settings.h). */
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_settings_stage(cs, GDEFCORE_SETTING_SITE_TITLE,
                             sizeof GDEFCORE_SETTING_SITE_TITLE - 1, "Gadget Works", 12, NULL));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.setting", 12));
  gdefcore_changeset_destroy(cs);
  page = Show("", "/page/" + alpha_, Table());
  EXPECT_NE(std::string::npos, page.find("<span class=\"site-name\">Gadget Works</span>")) << page;
  /* The title is the entity's own, inert. */
  EXPECT_NE(std::string::npos, page.find("<h1>Alpha</h1>")) << page;
  std::string hostile = SaveNode("<script>t</script>", "b");
  std::string bad = Show("", "/page/" + hostile, Table());
  EXPECT_NE(std::string::npos, bad.find("&lt;script&gt;t&lt;/script&gt;")) << bad;
  EXPECT_EQ(std::string::npos, bad.find("<script")) << bad;
  /* The front page has no entity: its title is empty, and it is not a failure. */
  ASSERT_EQ(GDEFCORE_OK, PutLayout("front", "layout", {"side recent", "main title"}));
  EXPECT_NE(std::string::npos, Show("", "/", Table()).find("class=\"recent\""));
}

/* ---- layouts and rules are checked when they are saved ------------------------- */

TEST_F(Layouts, AnUnknownRegionIsRefusedAndNothingIsWritten) {
  const std::string before = PanesOf("post");
  ASSERT_NE("<none>", before);
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      PutLayout("post", "layout", {"main content", "footer sitename"}));
  EXPECT_NE(std::string::npos, refusal_.find("footer")) << refusal_;
  EXPECT_NE(std::string::npos, refusal_.find("region")) << refusal_;
  EXPECT_EQ(before, PanesOf("post")) << "nothing was written";
  /* A new layout is not made either. */
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutLayout("fresh", "layout", {"nowhere content"}));
  EXPECT_TRUE(IdOf(kDisplay, "fresh").empty());
  /* CONTROL: the regions the page template does declare. */
  EXPECT_EQ(GDEFCORE_OK, PutLayout("fresh", "layout", {"main content", "side recent"}))
      << refusal_;
  EXPECT_FALSE(IdOf(kDisplay, "fresh").empty());
  /* A widget nobody offers, a template that is not there, and a placement that
   * is not one. */
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutLayout("fresh", "layout", {"main nothing"}));
  EXPECT_NE(std::string::npos, refusal_.find("nothing")) << refusal_;
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutLayout("fresh", "nowhere", {"main content"}));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutLayout("fresh", "layout", {"maincontent"}));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutLayout("fresh", "layout", {"main  content"}));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutLayout("fresh", "layout", {"main content a b"}));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutLayout("fresh", "layout", {""}));
  EXPECT_EQ("main content\nside recent\n", PanesOf("fresh")) << "still what it was";
  /* A layout holds at most 32 placements. */
  std::vector<std::string> many(33, "main sitename");
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutLayout("fresh", "layout", many));
  many.pop_back();
  EXPECT_EQ(GDEFCORE_OK, PutLayout("fresh", "layout", many));
}

TEST_F(Layouts, ChangingAPageTemplateCannotLeaveALayoutBroken) {
  ASSERT_EQ(GDEFCORE_OK, PutTemplate("narrow", "core.page",
      "<% use region; %><div><%= region(\"main\") %></div>"));
  ASSERT_EQ(GDEFCORE_OK, PutLayout("slim", "narrow", {"main content"}));
  ASSERT_EQ(GDEFCORE_OK, PutLayout("slim", "narrow", {"main content"}));
  /* The template that gives up the region the layout places into. */
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutTemplate("narrow", "core.page",
      "<% use region; %><div>none</div>"));
  EXPECT_NE(std::string::npos, refusal_.find("slim")) << refusal_;
  EXPECT_NE(std::string::npos, refusal_.find("main")) << refusal_;
  /* The kit's layout is used by the front and post layouts, and keeps both. */
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutTemplate("layout", "core.page",
      "<% use region; %><i><%= region(\"main\") %></i>"));
  EXPECT_NE(std::string::npos, refusal_.find("side")) << refusal_;
  /* CONTROL: a template nobody places into, or one that keeps its regions. */
  EXPECT_EQ(GDEFCORE_OK, PutTemplate("narrow", "core.page",
      "<% use region; %><section><%= region(\"main\") %></section>"));
  EXPECT_EQ(GDEFCORE_OK, PutTemplate("unused", "core.page", "<% use region; %>x"));
  EXPECT_EQ(GDEFCORE_OK, PutTemplate("layout", "core.page",
      "<% use region; %><i><%= region(\"main\") %><%= region(\"side\") %></i>"));
}

/* A read that fails while the layouts that use a template are looked for refuses
 * the change: it does not pass over the layout. */
TEST_F(Layouts, ATemplateChangeIsRefusedWhenALayoutThatUsesItCannotBeRead) {
  const std::string kept = "<% use region; %><div><%= region(\"main\") %></div>";
  const std::string gone = "<% use region; %><div>none</div>";
  ASSERT_EQ(GDEFCORE_OK, PutTemplate("narrow", "core.page", kept));
  ASSERT_EQ(GDEFCORE_OK, PutLayout("slim", "narrow", {"main content"}));
  const std::string tid = IdOf("core.template", "narrow");
  ASSERT_FALSE(tid.empty());
  for (long at = 1;; at++) {
    ASSERT_LT(at, 100000);
    FailNth fail;
    GDEFCORE_Catalog * c = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_catalog_open(store_,
        (const uint8_t *)gfx::kTenant, 1, NULL, &fail.alloc, &c));
    gdefcore_catalog_bind_host(c, host_);
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Value value;
    const char * slot = gone.c_str();
    size_t len = gone.size();
    memset(&value, 0, sizeof value);
    value.size = sizeof value;
    value.field = "body";
    value.field_len = 4;
    value.texts = &slot;
    value.text_lens = &len;
    value.count = 1;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(c, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_save(cs, tid.data(), tid.size(), "en", 2, &value, 1));
    fail.target = at;
    fail.armed = true;
    const GDEFCORE_Result rc = gdefcore_changeset_apply(cs, "core.template", 13);
    const bool hit = fail.seen >= at;
    fail.armed = false;
    gdefcore_changeset_destroy(cs);
    gdefcore_catalog_bind_host(c, NULL);
    gdefcore_catalog_destroy(c);
    ASSERT_NE(GDEFCORE_OK, rc) << "allocation " << at;
    if (!hit) {
      break;
    }
  }
}

TEST_F(Layouts, ARuleIsCheckedWhenItIsSavedAndPassedOverWhenItsLayoutIsGone) {
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutRule("site.bad", "nopath", "front"));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutRule("site.bad", "/a/:/b", "front"));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutRule("site.bad", "/a/:x/:x", "front"));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutRule("site.bad", "/a", "Front Page"));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutRule("bad", "/a", "front"));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutRule("site.bad", "/a", "front", "notatype"));
  EXPECT_TRUE(IdOf(kRule, "site.bad").empty());
  /* The same through the entity port, where the helper does not stand guard. */
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_create(catalog_, kRule, strlen(kRule), id, NULL));
  GDEFCORE_Value v[4];
  const char * s[4] = {"site.raw", "nopath", "front", "yes"};
  size_t l[4] = {8, 6, 5, 3};
  const char * f[4] = {"name", "path", "layout", "exact"};
  memset(v, 0, sizeof v);
  for (int i = 0; i < 4; i++) {
    v[i].size = sizeof v[i];
    v[i].field = f[i];
    v[i].field_len = strlen(f[i]);
    v[i].texts = &s[i];
    v[i].text_lens = &l[i];
    v[i].count = 1;
  }
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, id, strlen(id), "en", 2, v, 3));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_changeset_apply(cs, kRule, strlen(kRule)));
  gdefcore_changeset_destroy(cs);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  s[1] = "/ok";
  l[1] = 3;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, id, strlen(id), "en", 2, v, 4));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_changeset_apply(cs, kRule, strlen(kRule)))
      << "exact is true or absent";
  gdefcore_changeset_destroy(cs);
  /* CONTROL: a rule that is well formed. */
  EXPECT_EQ(GDEFCORE_OK, PutRule("site.fine", "/a/:x/*", "front", "site.post", 1, -3))
      << refusal_;
  /* A rule whose layout is not there is not an error to save (a rule may be
   * staged ahead of its layout) and is passed over by a page it reaches. */
  GDEFCORE_Routes * routes = Table();
  EXPECT_EQ(GDEFCORE_OK, PutRule("site.later", "/page", "later"));
  EXPECT_EQ("post", Chosen("", "/page/" + alpha_, routes)) << "passed over";
  ASSERT_EQ(GDEFCORE_OK, PutLayout("later", "layout", {"main content", "side recent"}));
  EXPECT_EQ("later", Chosen("", "/page/" + alpha_, routes));
}

/* ---- selection through the trie ------------------------------------------------ */

TEST_F(Layouts, TheMoreSpecificRuleWinsAndTheOffersAreInOneOrder) {
  GDEFCORE_Routes * routes = Table();
  for (const char * name : {"a", "b", "ab"}) {
    ASSERT_EQ(GDEFCORE_OK, PutLayout(name, "layout", {"main content", "side recent"}));
  }
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.a", "/page/*", "a"));
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.ab", "/page/x/*", "ab"));
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.b", "/page", "b"));
  std::string ox = Offers(routes, "/page/x/y");
  EXPECT_EQ(0u, ox.find("ab@site.ab")) << ox;
  EXPECT_LT(ox.find("ab@site.ab"), ox.find("a@site.a")) << ox;
  EXPECT_LT(ox.find("a@site.a"), ox.find("b@site.b")) << ox;
  EXPECT_EQ(std::string::npos, ox.find("front@site.front"))
      << "the kit's front page rule is for the root alone";
  EXPECT_NE(std::string::npos, Offers(routes, "/").find("front@site.front"));
  /* The deeper path reaches the deeper rule; the shallower does not. */
  EXPECT_EQ(std::string::npos, Offers(routes, "/page/q").find("ab@")) << Offers(routes, "/page/q");
  EXPECT_NE(std::string::npos, Offers(routes, "/page/q").find("a@site.a"));
  /* An exact rule is for that path alone. */
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.only", "/page/q", "b", NULL, 1));
  EXPECT_NE(std::string::npos, Offers(routes, "/page/q").find("b@site.only"));
  EXPECT_EQ(std::string::npos, Offers(routes, "/page/q/r").find("b@site.only"))
      << Offers(routes, "/page/q/r");
  /* A named segment is any one segment; a rule of a type applies to a page of
   * that type and outranks the same pattern without one. */
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.named", "/page/:id", "a"));
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.typed", "/page/:id", "b", "site.post"));
  GDEFCORE_Request * req = Req();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_request_set_resolution(req, alpha_.data(), alpha_.size()));
  GDEFCORE_Offers * with = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_routes_offers(routes, catalog_, req,
                             GDEFCORE_CONTRIBUTOR_LAYOUT, 6, "/page/zz", 8, &with));
  std::string seq;
  for (size_t i = 0; i < gdefcore_offers_count(with); i++) {
    const char * src = NULL;
    size_t sl = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_offers_at(with, i, NULL, NULL, &src, &sl));
    seq += std::string(src, sl) + " ";
  }
  gdefcore_offers_free(with);
  EXPECT_LT(seq.find("site.typed"), seq.find("site.named")) << seq;
  EXPECT_EQ(std::string::npos, Offers(routes, "/page/zz").find("site.typed"))
      << "CONTROL: a page with no entity is not of that type";
  /* The weight breaks a tie of specificity, lowest first. */
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.heavy", "/w", "a", NULL, 0, 5));
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.light", "/w", "b", NULL, 0, -5));
  std::string ow = Offers(routes, "/w/x");
  EXPECT_LT(ow.find("site.light"), ow.find("site.heavy")) << ow;
}

TEST_F(Layouts, OverlappingContributorsResolveTheSameWayWhateverTheRegistrationOrder) {
  Offering a, b, c, d;
  a.layout = "la";
  b.layout = "lb";
  c.layout = "lc";
  d.layout = "ld";
  /* Four contributors on one path, tied but for weight and name; and one that
   * is more specific. */
  struct Reg {
    const char * machine;
    const char * path;
    Offering * o;
    int weight;
  };
  std::vector<Reg> regs = {{"m.alpha", "/x", &a, 0}, {"m.beta", "/x", &b, 0},
      {"m.gamma", "/x", &c, -1}, {"m.delta", "/x/y", &d, 0}};
  std::string first;
  for (int order = 0; order < 6; order++) {
    std::vector<Reg> perm = regs;
    std::rotate(perm.begin(), perm.begin() + (order % 4), perm.end());
    if (order >= 4) {
      std::reverse(perm.begin(), perm.end());
    }
    GDEFCORE_Routes * t = Table();
    for (const Reg & r : perm) {
      ASSERT_EQ(GDEFCORE_OK, AddContributor(t, r.machine, r.path, Offer, r.o, 0, r.weight));
    }
    std::string got = Offers(t, "/x/y/z");
    if (order == 0) {
      first = got;
      EXPECT_EQ(0u, got.find("ld@m.delta")) << got;
      EXPECT_LT(got.find("lc@m.gamma"), got.find("la@m.alpha")) << got;
      EXPECT_LT(got.find("la@m.alpha"), got.find("lb@m.beta")) << got;
    }
    EXPECT_EQ(first, got) << "registration order " << order;
  }
  /* Two contributors may not share a machine name, and the error names them. */
  GDEFCORE_Routes * t = Table();
  char * err = NULL;
  size_t err_len = 0;
  GDEFCORE_Contributor_Spec spec;
  memset(&spec, 0, sizeof spec);
  spec.size = sizeof spec;
  spec.kind = "layout";
  spec.kind_len = 6;
  spec.machine = "m.alpha";
  spec.machine_len = 7;
  spec.path = "/x";
  spec.path_len = 2;
  spec.fn = Offer;
  spec.data = &a;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_routes_add_contributor(t, &spec, NULL, NULL));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_routes_add_contributor(t, &spec, &err, &err_len));
  EXPECT_NE(nullptr, err);
  EXPECT_NE(std::string::npos, std::string(err, err_len).find("m.alpha"));
  gdefcore_routes_free(t, err);
  /* A kind or a pattern the table would refuse. */
  spec.machine = "m.other";
  spec.machine_len = 7;
  spec.kind = "Layout";
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_routes_add_contributor(t, &spec, NULL, NULL));
  spec.kind = "layout";
  spec.path = "x";
  spec.path_len = 1;
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_routes_add_contributor(t, &spec, NULL, NULL));
  spec.path = "/x";
  spec.path_len = 2;
  EXPECT_EQ(GDEFCORE_OK, gdefcore_routes_add_contributor(t, &spec, NULL, NULL)) << "CONTROL";
  /* A contributor is not a route: it is not listed, not a page, not a tab. */
  GDEFCORE_Route_Info * list = NULL;
  size_t nlist = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_routes_list(t, &list, &nlist));
  EXPECT_EQ(2u, nlist) << "the table's own two pages";
  gdefcore_routes_free(t, list);
}

TEST_F(Layouts, ModulesEnabledInAnyOrderGiveTheSameOffersAndTheSiteBeatsAModule) {
  Offering ma, mb;
  ma.layout = "fromA";
  mb.layout = "fromB";
  ModDef * a = NewMod("moda");
  a->Contributor("pick", GDEFCORE_CONTRIBUTOR_LAYOUT, "/x", Offer, &ma);
  ASSERT_EQ(GDEFCORE_OK, Install(a));
  ModDef * b = NewMod("modb");
  b->Contributor("pick", GDEFCORE_CONTRIBUTOR_LAYOUT, "/x", Offer, &mb);
  ASSERT_EQ(GDEFCORE_OK, Install(b));
  std::vector<std::string> seen;
  for (int round = 0; round < 3; round++) {
    const char * order[2] = {round == 1 ? "modb" : "moda", round == 1 ? "moda" : "modb"};
    ASSERT_EQ(GDEFCORE_OK, Enable(order[0], {})) << last_error_;
    ASSERT_EQ(GDEFCORE_OK, Enable(order[1], {})) << last_error_;
    if (round == 2) {
      /* Off and on again, twice. */
      ASSERT_EQ(GDEFCORE_OK, Disable("moda"));
      ASSERT_EQ(GDEFCORE_OK, Enable("moda", {})) << last_error_;
    }
    seen.push_back(Offers(Table(), "/x/y"));
    ASSERT_EQ(GDEFCORE_OK, Disable("moda"));
    ASSERT_EQ(GDEFCORE_OK, Disable("modb"));
    EXPECT_EQ("front@site.front", Offers(Table(), "/") + "")
        << "CONTROL: nothing of theirs is left";
  }
  EXPECT_EQ(seen[0], seen[1]);
  EXPECT_EQ(seen[0], seen[2]);
  EXPECT_NE(std::string::npos, seen[0].find("fromA@moda.pick")) << seen[0];
  EXPECT_NE(std::string::npos, seen[0].find("fromB@modb.pick")) << seen[0];
  EXPECT_LT(seen[0].find("fromA@"), seen[0].find("fromB@")) << seen[0];
  /* A rule of the site and a module's contributor on the same pattern: the
   * site's is first. */
  ASSERT_EQ(GDEFCORE_OK, Enable("moda", {}));
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.mine", "/x", "mine"));
  std::string both = Offers(Table(), "/x/y");
  EXPECT_LT(both.find("mine@site.mine"), both.find("fromA@moda.pick")) << both;
}

TEST_F(Layouts, TheMainContentIsTheSameWithAndWithoutAContributor) {
  ASSERT_EQ(GDEFCORE_OK, PutLayout("wide", "layout", {"main content", "side sitename"}));
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.wide", "/page", "wide"));
  const std::string article = "<article class=\"post\"><h1>Alpha</h1><div class=\"body\">Alpha body</div></article>";
  GDEFCORE_Routes * bare = Table();
  std::string without = Show("", "/page/" + alpha_, bare);
  ASSERT_NE(std::string::npos, without.find(article)) << without;
  /* Contributors that try everything: offer a layout, hijack the resolution,
   * leave notes. The page shows the same entity's bytes. */
  Offering polite, hijack;
  polite.layout = "wide";
  hijack.layout = "wide";
  hijack.hijack = beta_.c_str();
  GDEFCORE_Routes * t = Table();
  ASSERT_EQ(GDEFCORE_OK, AddContributor(t, "x.polite", "/page", Offer, &polite));
  ASSERT_EQ(GDEFCORE_OK, AddContributor(t, "x.hijack", "/page", Offer, &hijack, 0, -9));
  std::string with = Show("", "/page/" + alpha_, t);
  EXPECT_EQ(without, with) << with;
  EXPECT_EQ(std::string::npos, with.find("Beta")) << with;
  EXPECT_GT(hijack.calls, 0) << "CONTROL: the contributor ran";
  EXPECT_EQ(GDEFCORE_OK, hijack.own_offer);
  EXPECT_EQ(sizeof(GDEFCORE_Contributor_Call), hijack.seen_size);
  /* An offer carries a layout name and nothing else: a name that cannot be
   * applied is passed over. */
  Offering junk;
  junk.layout = "no-such-layout";
  ASSERT_EQ(GDEFCORE_OK, AddContributor(t, "x.junk", "/page/", Offer, &junk, 0, -50));
  EXPECT_EQ(without, Show("", "/page/" + alpha_, t));
  EXPECT_EQ("wide", Chosen("", "/page/" + alpha_, t));
}

/* ---- the alter hook ---------------------------------------------------------- */

/* ---- which layout a path gets, and why ----------------------------------------------- */

namespace {
struct Why {
  std::vector<std::string> offers;   /* "layout@source:why" in the engine's order */
  std::vector<int64_t> ranks;
  std::string ordered;
  std::string final;
  bool refined = false;
};
}  // namespace

TEST_F(Layouts, TheCheckerNamesTheWinnerAndWhyEachOtherOfferLost) {
  GDEFCORE_Routes * routes = Table();
  for (const char * name : {"a", "b", "c", "d"}) {
    ASSERT_EQ(GDEFCORE_OK, PutLayout(name, "layout", {"main content"}));
  }
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.deep", "/page/x/*", "a"));
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.mid", "/page/*", "b"));
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.light", "/page", "c", NULL, 0, 1));
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.heavy", "/page", "d", NULL, 0, 5));
  const auto why = [&](const std::string & path) {
    GDEFCORE_Layout_Why w;
    memset(&w, 0, sizeof w);
    w.size = sizeof w;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_layout_why(catalog_, routes, Req(), path.data(), path.size(), &w));
    Why out;
    for (size_t i = 0; i < w.noffers; i++) {
      out.offers.push_back(std::string(w.offers[i].layout) + "@" + w.offers[i].source + ":" +
          std::to_string(w.offers[i].why));
      out.ranks.push_back(w.offers[i].rank);
    }
    out.ordered = w.ordered;
    out.final = w.final;
    out.refined = w.refined != 0;
    gdefcore_layout_why_free(&w);
    return out;
  };
  const std::string chosen = std::to_string(GDEFCORE_WHY_CHOSEN);
  const std::string less = std::to_string(GDEFCORE_WHY_LESS_SPECIFIC);
  const std::string heavier = std::to_string(GDEFCORE_WHY_HEAVIER);
  Why deep = why("/page/x/y");
  ASSERT_EQ(4u, deep.offers.size()) << "the deep, the mid and the two of /page";
  EXPECT_EQ("a@site.deep:" + chosen, deep.offers[0]);
  EXPECT_EQ("b@site.mid:" + less, deep.offers[1]);
  EXPECT_EQ("a", deep.final);
  EXPECT_EQ("a", deep.ordered);
  EXPECT_FALSE(deep.refined);
  /* The rank a rule's pattern is given, before any page, is the rank its offer has. */
  int64_t rank = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_route_pattern_rank("/page/x/*", 9, 0, 0, &rank));
  EXPECT_EQ(rank, deep.ranks[0]);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_route_pattern_rank("/page/*", 7, 0, 0, &rank));
  EXPECT_EQ(rank, deep.ranks[1]);
  int64_t exact = 0;
  int64_t typed = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_route_pattern_rank("/page", 5, 0, 0, &rank));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_route_pattern_rank("/page", 5, 1, 0, &exact));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_route_pattern_rank("/page", 5, 0, 1, &typed));
  EXPECT_GT(exact, rank) << "an exact pattern outranks the same one that is not";
  EXPECT_GT(typed, rank) << "a rule that names a type outranks the same one without";
  EXPECT_GT(deep.ranks[0], deep.ranks[1]);
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_route_pattern_rank("no-slash", 8, 0, 0, &rank));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_route_pattern_rank("/a", 2, 0, 0, NULL));
  /* Equal rank: the lighter weight wins, the heavier says so. */
  Why shallow = why("/page");
  ASSERT_EQ(2u, shallow.offers.size());
  EXPECT_EQ("c@site.light:" + chosen, shallow.offers[0]);
  EXPECT_EQ("d@site.heavy:" + heavier, shallow.offers[1]);
  EXPECT_EQ("c", shallow.final);
  /* Equal rank and weight: the order of the engine, and the reason is "later". */
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.tie", "/page", "b", NULL, 0, 1));
  Why tie = why("/page");
  bool saw_later = false;
  for (const std::string & o : tie.offers) {
    saw_later = saw_later || o.find(":" + std::to_string(GDEFCORE_WHY_LATER)) != std::string::npos;
  }
  EXPECT_TRUE(saw_later) << "a tie is broken by the engine's order and the checker says so";
  /* An offer whose layout cannot be applied is said to be unusable and never chosen. */
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.ghost", "/page/x/*", "no-such-layout"));
  Why ghost = why("/page/x/y");
  bool unusable = false;
  for (const std::string & o : ghost.offers) {
    if (o.find("no-such-layout@") == 0) {
      unusable = o.find(":" + std::to_string(GDEFCORE_WHY_UNUSABLE)) != std::string::npos;
    }
  }
  EXPECT_TRUE(unusable);
  EXPECT_EQ("a", ghost.final);
  /* A path nothing reaches has no winner and says so without an error. */
  GDEFCORE_Layout_Why none;
  memset(&none, 0, sizeof none);
  none.size = sizeof none;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_layout_why(catalog_, routes, Req(), "/nowhere", 8, &none));
  EXPECT_EQ(0u, none.noffers);
  EXPECT_STREQ("", none.final);
  gdefcore_layout_why_free(&none);
  /* Arguments that are not. */
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_layout_why(catalog_, routes, Req(), "/", 1, NULL));
  none.size = 1;
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_layout_why(catalog_, routes, Req(), "/", 1, &none));
  none.size = sizeof none;
  EXPECT_EQ(GDEFCORE_ERR_INVALID, gdefcore_layout_why(catalog_, routes, Req(), "", 0, &none));
}

TEST_F(Layouts, TheCheckerAgreesWithTheRendererForEveryPathAndViewer) {
  ASSERT_EQ(GDEFCORE_OK, PutLayout("vip", "layout", {"main content", "side sitename"}));
  ASSERT_EQ(GDEFCORE_OK, PutLayout("deep", "layout", {"main content"}));
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.deep", "/page/*/x", "deep"));
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.pages", "/page", "post"));
  Refine r1;
  r1.who = vip_;
  r1.to = "vip";
  ModDef * m = NewMod("hookone");
  m->Sub(GDEFCORE_HOOK_LAYOUT, GDEFCORE_HOOK_ALTER, RefineFn, &r1);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Enable("hookone", {})) << last_error_;
  GDEFCORE_Routes * routes = Table();
  const std::vector<std::string> paths = {"/", "/page/" + alpha_, "/page/" + beta_,
      "/news/" + alpha_, "/page/" + alpha_ + "/x", "/page", "/nowhere", "/page/none", "page",
      "/page/" + alpha_ + "/y/z"};
  const std::vector<std::string> viewers = {"", reader_, vip_, layouter_};
  size_t refined = 0;
  size_t compared = 0;
  for (const std::string & path : paths) {
    for (const std::string & who : viewers) {
      /* One request for each, with the resolution the renderer would set. */
      GDEFCORE_Request * why_req = Req(who);
      GDEFCORE_Request * pick_req = Req(who);
      char * resolved = NULL;
      size_t resolved_len = 0;
      if (path != "/" && gdefcore_form_resolve(routes, catalog_, pick_req, path.data(), path.size(),
              &resolved, &resolved_len) == GDEFCORE_OK) {
        gdefcore_request_set_resolution(pick_req, resolved, resolved_len);
        gdefcore_request_set_resolution(why_req, resolved, resolved_len);
        gdefcore_text_free(catalog_, resolved);
      }
      char * name = NULL;
      size_t name_len = 0;
      GDEFCORE_Result picked = gdefcore_layout_select(catalog_, routes, pick_req, path.data(),
          path.size(), &name, &name_len);
      GDEFCORE_Layout_Why w;
      memset(&w, 0, sizeof w);
      w.size = sizeof w;
      ASSERT_EQ(GDEFCORE_OK, gdefcore_layout_why(catalog_, routes, why_req, path.data(), path.size(), &w))
          << path;
      const std::string seen = picked == GDEFCORE_OK ? std::string(name, name_len) : std::string();
      EXPECT_EQ(seen, std::string(w.final)) << "for " << path << " as '" << who << "'";
      if (picked == GDEFCORE_OK) {
        /* The first that can be applied is what the offers chose, before the hook. */
        bool found = false;
        for (size_t i = 0; i < w.noffers && !found; i++) {
          if (w.offers[i].usable) {
            EXPECT_STREQ(w.offers[i].layout, w.ordered);
            EXPECT_EQ(GDEFCORE_WHY_CHOSEN, w.offers[i].why);
            found = true;
          }
        }
        EXPECT_TRUE(found);
      }
      refined += w.refined ? 1 : 0;
      compared += 1;
      gdefcore_layout_why_free(&w);
      gdefcore_text_free(catalog_, name);
    }
  }
  EXPECT_EQ(paths.size() * viewers.size(), compared);
  EXPECT_GT(refined, 0u) << "CONTROL: the hook changed some answer, so a checker that left it out would differ";
}

TEST_F(Layouts, AnAlterHookRefinesTheLayoutForARoleAndCannotDenyAPage) {
  ASSERT_EQ(GDEFCORE_OK, PutLayout("vip", "layout", {"main content", "side sitename"}));
  ASSERT_EQ(GDEFCORE_OK, PutLayout("vip2", "layout", {"main content", "side title"}));
  Refine r1;
  r1.who = vip_;
  r1.to = "vip";
  ModDef * m = NewMod("hookone");
  m->Sub(GDEFCORE_HOOK_LAYOUT, GDEFCORE_HOOK_ALTER, RefineFn, &r1);
  ASSERT_EQ(GDEFCORE_OK, Install(m));
  ASSERT_EQ(GDEFCORE_OK, Enable("hookone", {})) << last_error_;
  GDEFCORE_Routes * routes = Table();
  const std::string page = "/page/" + alpha_;
  EXPECT_EQ("vip", Chosen(vip_, page, routes));
  EXPECT_EQ("post", Chosen(reader_, page, routes)) << "CONTROL: the others";
  EXPECT_EQ("post", Chosen("", page, routes));
  EXPECT_EQ(sizeof(GDEFCORE_Layout_Hook), r1.seen_size);
  EXPECT_EQ(page, r1.saw_path);
  std::string main_vip = Show(vip_, page, routes);
  std::string main_other = Show(reader_, page, routes);
  EXPECT_NE(std::string::npos, main_vip.find("class=\"site-name\"")) << main_vip;
  EXPECT_EQ(std::string::npos, main_other.find("class=\"site-name\""));
  const std::string article = "<article class=\"post\"><h1>Alpha</h1>";
  EXPECT_NE(std::string::npos, main_vip.find(article)) << "the main content is not touched";
  /* Another module's refinement composes in the host's one order: a later
   * module sees what the earlier one named. */
  Refine r2;
  r2.when = "vip";
  r2.to = "vip2";
  ModDef * m2 = NewMod("hooktwo");
  m2->Sub(GDEFCORE_HOOK_LAYOUT, GDEFCORE_HOOK_ALTER, RefineFn, &r2);
  ASSERT_EQ(GDEFCORE_OK, Install(m2));
  ASSERT_EQ(GDEFCORE_OK, Enable("hooktwo", {})) << last_error_;
  EXPECT_EQ("vip2", Chosen(vip_, page, routes)) << "hookone, then hooktwo";
  EXPECT_EQ("post", Chosen(reader_, page, routes));
  /* The checker names the module whose subscriber made the last change, and nobody when none did. */
  {
    GDEFCORE_Request * asked = Req(vip_);
    char * resolved = NULL;
    size_t resolved_len = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_form_resolve(routes, catalog_, asked, page.data(), page.size(),
                               &resolved, &resolved_len));
    gdefcore_request_set_resolution(asked, resolved, resolved_len);
    gdefcore_text_free(catalog_, resolved);
    GDEFCORE_Layout_Why w;
    memset(&w, 0, sizeof w);
    w.size = sizeof w;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_layout_why(catalog_, routes, asked, page.data(), page.size(), &w));
    EXPECT_EQ(1, w.refined);
    EXPECT_STREQ("vip2", w.final);
    EXPECT_STREQ("hooktwo", w.refined_by) << "the last module to change it, not the first";
    gdefcore_layout_why_free(&w);
    GDEFCORE_Request * other = Req(reader_);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_form_resolve(routes, catalog_, other, page.data(), page.size(),
                               &resolved, &resolved_len));
    gdefcore_request_set_resolution(other, resolved, resolved_len);
    gdefcore_text_free(catalog_, resolved);
    memset(&w, 0, sizeof w);
    w.size = sizeof w;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_layout_why(catalog_, routes, other, page.data(), page.size(), &w));
    EXPECT_EQ(0, w.refined);
    EXPECT_STREQ("", w.refined_by) << "CONTROL: nobody refined it for this viewer";
    gdefcore_layout_why_free(&w);
  }
  /* Every wrong thing a hook can do: report a denial, fail, name a layout that
   * cannot be applied, name nothing. The page is drawn, as chosen. */
  r2.deny = 1;
  EXPECT_EQ("vip2", Chosen(vip_, page, routes));
  EXPECT_NE(std::string::npos, Show(vip_, page, routes).find(article));
  r2.fail = 1;
  EXPECT_EQ("vip", Chosen(vip_, page, routes)) << "a failing subscriber is skipped";
  EXPECT_NE(std::string::npos, Show(vip_, page, routes).find(article));
  r2.fail = 0;
  r2.deny = 0;
  r2.to = "no-such-layout";
  EXPECT_EQ("post", Chosen(vip_, page, routes))
      << "a final name that cannot be applied is ignored: the choice before the hook stands";
  EXPECT_NE(std::string::npos, Show(vip_, page, routes).find(article));
  r2.to = "";
  EXPECT_EQ("post", Chosen(vip_, page, routes)) << "an empty name denies nothing";
  EXPECT_NE(std::string::npos, Show(vip_, page, routes).find(article));
  r2.to = "main";
  EXPECT_EQ("post", Chosen(vip_, page, routes));
  r2.to = "vip2";
  EXPECT_EQ("vip2", Chosen(vip_, page, routes)) << "CONTROL: a layout that can be applied";
  /* A hook that is not an alter is not fired as one: it changes nothing. */
  ASSERT_EQ(GDEFCORE_OK, Disable("hooktwo"));
  ASSERT_EQ(GDEFCORE_OK, Disable("hookone"));
  EXPECT_EQ("post", Chosen(vip_, page, routes)) << "disabled, the refinement is gone";
  ModDef * m3 = NewMod("hookevent");
  m3->Sub(GDEFCORE_HOOK_LAYOUT, GDEFCORE_HOOK_EVENT, RefineFn, &r1);
  ASSERT_EQ(GDEFCORE_OK, Install(m3));
  ASSERT_EQ(GDEFCORE_OK, Enable("hookevent", {})) << last_error_;
  EXPECT_EQ("post", Chosen(vip_, page, routes));
  EXPECT_NE(std::string::npos, Show(vip_, page, routes).find(article));
}

/* ---- visibility ---------------------------------------------------------------- */

TEST_F(Layouts, AHiddenWidgetRendersNothingAndRevealsNothing) {
  Ticker ticker;
  ModDef * news = NewMod("news");
  news->Widget("ticker", "core.pane", TickerFn, &ticker, "news.read");
  ASSERT_EQ(GDEFCORE_OK, Install(news));
  ASSERT_EQ(GDEFCORE_OK, Enable("news", {})) << last_error_;
  ASSERT_EQ(GDEFCORE_OK, PutTemplate("news.ticker", "core.pane",
      "<% use title; %><aside class=\"ticker\"><%= title %></aside>"));
  ASSERT_EQ(GDEFCORE_OK, PutLayout("post", "layout", {"main content", "side news.ticker"}));
  GDEFCORE_Routes * routes = Table();
  const std::string page = "/page/" + alpha_;
  std::string anon = Show("", page, routes);
  EXPECT_EQ(std::string::npos, anon.find("ticker")) << anon;
  EXPECT_EQ(std::string::npos, anon.find("Ticker")) << anon;
  EXPECT_EQ(0, ticker.calls) << "the provider is not even asked";
  std::string reader = Show(reader_, page, routes);
  EXPECT_EQ(anon, reader);
  EXPECT_EQ(0, ticker.calls);
  std::string vip = Show(vip_, page, routes);
  EXPECT_NE(std::string::npos, vip.find("<aside class=\"ticker\">Ticker:</aside>")) << vip;
  EXPECT_EQ(1, ticker.calls) << "CONTROL: whoever holds the permission is shown it";
  /* The main content is the same either way. */
  EXPECT_NE(std::string::npos, anon.find("<article class=\"post\"><h1>Alpha</h1>"));
  /* A provider that fails, and a template that is not of the widget's kind,
   * draw nothing and do not take the page down. */
  ASSERT_EQ(GDEFCORE_OK, PutTemplate("news.ticker", "core.title", "<% use title; %>x"));
  std::string wrong = Show(vip_, page, routes);
  EXPECT_EQ(std::string::npos, wrong.find("Ticker")) << wrong;
  EXPECT_NE(std::string::npos, wrong.find("<article class=\"post\">")) << wrong;
  /* A post the viewer may not read is no page at all (its title and content
   * are the entity's, through the access filter). */
  ASSERT_EQ(GDEFCORE_OK, Forget("site.post"));
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.post", "/page", "post", "site.post"));
  EXPECT_NE(std::string::npos, Show("", page, routes).find("Alpha"));
}

/* ---- what a placement says beyond its region, widget and target ------------------- */

TEST_F(Layouts, APlacementIsDrawnOnlyForTheRolesItNamesAndIsNotAskedToDrawForOthers) {
  Ticker ticker;
  ModDef * news = NewMod("news");
  news->Widget("ticker", "core.pane", TickerFn, &ticker);
  ASSERT_EQ(GDEFCORE_OK, Install(news));
  ASSERT_EQ(GDEFCORE_OK, Enable("news", {})) << last_error_;
  ASSERT_EQ(GDEFCORE_OK, PutTemplate("news.ticker", "core.pane",
      "<% use title; %><aside class=\"ticker\"><%= title %></aside>"));
  GDEFCORE_Routes * routes = Table();
  const std::string page = "/page/" + alpha_;
  const auto shown = [&](const std::string & who) {
    ticker.calls = 0;
    std::string out = Show(who, page, routes);
    return out.find("class=\"ticker\"") != std::string::npos;
  };
  ASSERT_EQ(GDEFCORE_OK,
      PutLayout("post", "layout", {"main content", "side news.ticker ~role=newsreaders"}))
      << refusal_;
  EXPECT_TRUE(shown(vip_)) << "CONTROL: the role is held";
  EXPECT_EQ(1, ticker.calls);
  EXPECT_FALSE(shown(reader_));
  EXPECT_EQ(0, ticker.calls) << "the widget is not even asked";
  EXPECT_FALSE(shown(""));
  EXPECT_EQ(0, ticker.calls);
  /* The built-in roles are anybody signed in, and nobody. */
  ASSERT_EQ(GDEFCORE_OK,
      PutLayout("post", "layout", {"main content", "side news.ticker ~role=authenticated"}));
  EXPECT_TRUE(shown(reader_));
  EXPECT_TRUE(shown(vip_));
  EXPECT_FALSE(shown(""));
  ASSERT_EQ(GDEFCORE_OK,
      PutLayout("post", "layout", {"main content", "side news.ticker ~role=anonymous"}));
  EXPECT_TRUE(shown(""));
  EXPECT_FALSE(shown(reader_));
  EXPECT_FALSE(shown(vip_));
  /* Any one of several roles. */
  ASSERT_EQ(GDEFCORE_OK,
      PutLayout("post", "layout",
          {"main content", "side news.ticker ~role=layouters ~role=newsreaders"}));
  EXPECT_TRUE(shown(vip_));
  EXPECT_TRUE(shown(layouter_));
  EXPECT_FALSE(shown(reader_));
}

TEST_F(Layouts, ARoleConditionGrantsNothingTheWidgetsOwnCheckStillDecides) {
  Ticker ticker;
  ModDef * news = NewMod("news");
  news->Widget("ticker", "core.pane", TickerFn, &ticker, "news.read");
  ASSERT_EQ(GDEFCORE_OK, Install(news));
  ASSERT_EQ(GDEFCORE_OK, Enable("news", {})) << last_error_;
  ASSERT_EQ(GDEFCORE_OK, PutTemplate("news.ticker", "core.pane",
      "<% use title; %><aside class=\"ticker\"><%= title %></aside>"));
  ASSERT_EQ(GDEFCORE_OK,
      PutLayout("post", "layout", {"main content", "side news.ticker ~role=layouters"}));
  GDEFCORE_Routes * routes = Table();
  const std::string page = "/page/" + alpha_;
  /* The layouter holds the role the placement names and not the permission the
   * widget needs. */
  std::string out = Show(layouter_, page, routes);
  EXPECT_EQ(std::string::npos, out.find("ticker")) << out;
  EXPECT_EQ(0, ticker.calls);
  /* CONTROL: someone who holds both is shown it. */
  Role("both");
  Grant("both", "Read news");
  Grant("both", GDEFCORE_LAYOUT_EDIT_DISPLAY_LABEL);
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_principal_add_role(catalog_, layouter_.c_str(),
                             layouter_.size(), "both", 4));
  EXPECT_NE(std::string::npos, Show(layouter_, page, routes).find("class=\"ticker\""));
}

TEST_F(Layouts, APlacementCanBeLimitedToAPathOrToTheTypeOfThePage) {
  Ticker ticker;
  ModDef * news = NewMod("news");
  news->Widget("ticker", "core.pane", TickerFn, &ticker);
  ASSERT_EQ(GDEFCORE_OK, Install(news));
  ASSERT_EQ(GDEFCORE_OK, Enable("news", {})) << last_error_;
  ASSERT_EQ(GDEFCORE_OK, PutTemplate("news.ticker", "core.pane",
      "<% use title; %><aside class=\"ticker\"><%= title %></aside>"));
  GDEFCORE_Routes * routes = Table();
  const auto shown_on = [&](const std::string & panes, const std::string & path) {
    EXPECT_EQ(GDEFCORE_OK, PutLayout("post", "layout", {"main content", panes}))
        << panes << " " << refusal_;
    EXPECT_EQ(GDEFCORE_OK, PutLayout("front", "layout", {"main content", panes}));
    return Show("", path, routes).find("class=\"ticker\"") != std::string::npos;
  };
  const std::string page = "/page/" + alpha_;
  const std::string other = "/news/" + alpha_;
  EXPECT_TRUE(shown_on("side news.ticker ~path=/page/:id", page));
  EXPECT_FALSE(shown_on("side news.ticker ~path=/page/:id", other));
  EXPECT_TRUE(shown_on("side news.ticker ~path=/page/**", page));
  EXPECT_FALSE(shown_on("side news.ticker ~path=/page/**", other));
  EXPECT_TRUE(shown_on("side news.ticker ~path=/**", other));
  EXPECT_TRUE(shown_on("side news.ticker ~path=/*/*", page));
  EXPECT_FALSE(shown_on("side news.ticker ~path=/*", page)) << "one segment is not two";
  EXPECT_FALSE(shown_on("side news.ticker ~path=/page", page)) << "no prefix match";
  EXPECT_FALSE(shown_on("side news.ticker ~path=/", page));
  EXPECT_TRUE(shown_on("side news.ticker ~path=/", "/"));
  EXPECT_TRUE(shown_on("side news.ticker ~type=site.post", page));
  EXPECT_FALSE(shown_on("side news.ticker ~type=site.other", page));
  /* Every given part must hold. */
  EXPECT_TRUE(shown_on("side news.ticker ~type=site.post ~path=/page/:id", page));
  EXPECT_FALSE(shown_on("side news.ticker ~type=site.post ~path=/news/:id", page));
  EXPECT_FALSE(shown_on("side news.ticker ~type=site.other ~path=/page/:id", page));
  /* A page that resolves to no entity has no type to match. */
  EXPECT_FALSE(shown_on("side news.ticker ~type=site.post", "/"));
}

TEST_F(Layouts, APlacementsTitleIsDrawnEscapedAboveItAndAPlacementWithoutOneIsBare) {
  Ticker ticker;
  ModDef * news = NewMod("news");
  news->Widget("ticker", "core.pane", TickerFn, &ticker);
  ASSERT_EQ(GDEFCORE_OK, Install(news));
  ASSERT_EQ(GDEFCORE_OK, Enable("news", {})) << last_error_;
  ASSERT_EQ(GDEFCORE_OK, PutTemplate("news.ticker", "core.pane",
      "<% use title; %><aside class=\"ticker\"><%= title %></aside>"));
  GDEFCORE_Routes * routes = Table();
  const std::string page = "/page/" + alpha_;
  ASSERT_EQ(GDEFCORE_OK,
      PutLayout("post", "layout", {"main content", "side news.ticker"}));
  std::string bare = Show("", page, routes);
  EXPECT_NE(std::string::npos, bare.find("<aside class=\"ticker\">"));
  EXPECT_EQ(std::string::npos, bare.find("pane-title")) << "CONTROL: no title, no wrapper";
  ASSERT_EQ(GDEFCORE_OK,
      PutLayout("post", "layout",
          {"main content", "side news.ticker ~title=A%20%3Cb%3E%26%22q%22%20%27s%27%20caf%C3%A9"}))
      << refusal_;
  std::string titled = Show("", page, routes);
  EXPECT_NE(std::string::npos,
      titled.find("<section class=\"pane\"><h2 class=\"pane-title\">A &lt;b&gt;&amp;&quot;q&quot; "
                  "&#39;s&#39; caf\xC3\xA9</h2><aside class=\"ticker\">"))
      << titled;
  EXPECT_EQ(std::string::npos, titled.find("<b>"));
  /* A title and a target together. */
  ASSERT_EQ(GDEFCORE_OK,
      PutLayout("post", "layout", {"main content", "side news.ticker mine ~title=T"}));
  Show("", page, routes);
  EXPECT_EQ("mine", ticker.target);
}

TEST_F(Layouts, APlacementPartThatIsNotOneIsRefusedWhenALayoutIsSaved) {
  Ticker ticker;
  ModDef * news = NewMod("news");
  news->Widget("ticker", "core.pane", TickerFn, &ticker);
  ASSERT_EQ(GDEFCORE_OK, Install(news));
  ASSERT_EQ(GDEFCORE_OK, Enable("news", {})) << last_error_;
  const std::string big(GDEFCORE_LAYOUT_NAME_MAX + 200, 'a');
  const char * bad[] = {
      "side news.ticker ~foo=1", "side news.ticker ~title", "side news.ticker ~title=",
      "side news.ticker ~title=a ~title=b", "side news.ticker ~path=admin",
      "side news.ticker ~path=/a//b", "side news.ticker ~path=/**/a",
      "side news.ticker ~path=/a?b", "side news.ticker ~type=post",
      "side news.ticker ~type=a.b.c", "side news.ticker ~role=Bad",
      "side news.ticker ~role=a ~role=a", "side news.ticker ~title=%zz",
      "side news.ticker ~title=%2", "side news.ticker ~title=%00x",
      "side news.ticker ~title=%07x", "side news.ticker ~title=%FF",
      "side news.ticker ~ ", "side news.ticker  ~title=a", "side news.ticker ~title=a ",
      "side news.ticker ~title=a target", "side news.ticker one two ~title=a",
      "side news.ticker ~~title=a"};
  for (const char * line : bad) {
    EXPECT_EQ(GDEFCORE_ERR_INVALID, PutLayout("post", "layout", {"main content", line}))
        << line;
  }
  std::string many = "side news.ticker";
  for (int i = 0; i < 9; i++) {
    many += " ~role=r" + std::to_string(i);
  }
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutLayout("post", "layout", {"main content", many}));
  std::string long_title = "side news.ticker ~title=" + std::string(129, 'a');
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutLayout("post", "layout", {"main content", long_title}));
  std::string ok_title = "side news.ticker ~title=" + std::string(128, 'a');
  EXPECT_EQ(GDEFCORE_OK, PutLayout("post", "layout", {"main content", ok_title}))
      << "CONTROL: the longest title";
  EXPECT_EQ(GDEFCORE_OK, PutLayout("post", "layout",
                             {"main content", "side news.ticker ~role=a ~title=t ~path=/ "
                                              "~type=site.post"}))
      << refusal_;
}

TEST_F(Layouts, ARenderThatDependsOnRoleIsMarkedAsDependingOnThePrincipal) {
  Ticker ticker;
  ModDef * news = NewMod("news");
  news->Widget("ticker", "core.pane", TickerFn, &ticker);
  ASSERT_EQ(GDEFCORE_OK, Install(news));
  ASSERT_EQ(GDEFCORE_OK, Enable("news", {})) << last_error_;
  ASSERT_EQ(GDEFCORE_OK, PutTemplate("news.ticker", "core.pane",
      "<% use title; %><aside class=\"ticker\"><%= title %></aside>"));
  GDEFCORE_Routes * routes = Table();
  const std::string page = "/";
  /* Whether a host must keep a page for each principal is observed while
   * rendering (the render key then names the principal), so a placement that
   * depends on role has to say so, whoever happens to see it. */
  const auto depends = [&](const std::string & who) {
    GDEFCORE_Request * req = Req(who);
    char * out = NULL;
    size_t out_n = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_render_page(catalog_, routes, req, page.data(),
                               page.size(), GDEFCORE_RENDER_PAGE_FUEL, &out, &out_n));
    gdefcore_text_free(catalog_, out);
    return gdefcore_request_principal_dependent(req) != 0;
  };
  ASSERT_EQ(GDEFCORE_OK, PutLayout("front", "layout", {"main content", "side news.ticker"}));
  EXPECT_FALSE(depends(reader_)) << "CONTROL: nothing in the layout depends on who asks";
  EXPECT_FALSE(depends(""));
  ASSERT_EQ(GDEFCORE_OK,
      PutLayout("front", "layout", {"main content", "side news.ticker ~role=newsreaders"}));
  EXPECT_TRUE(depends(reader_)) << "who is not shown it";
  EXPECT_TRUE(depends(vip_)) << "and who is";
  EXPECT_TRUE(depends(""));
  /* A path or a type depends on the page, which a host keys by already. */
  ASSERT_EQ(GDEFCORE_OK,
      PutLayout("front", "layout", {"main content", "side news.ticker ~path=/page/:id"}));
  EXPECT_FALSE(depends(reader_));
}

TEST_F(Layouts, TwoTenantsLayoutsNeverMix) {
  GDEFCORE_Catalog * tenants[2] = {NULL, NULL};
  const char * names[2] = {"ta", "tb"};
  std::string posts[2];
  GDEFCORE_Routes * shared = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_routes_create(NULL, &shared));
  tables_.push_back(shared);
  GDEFCORE_Route_Spec spec;
  memset(&spec, 0, sizeof spec);
  spec.size = sizeof spec;
  spec.machine = "test.page";
  spec.machine_len = 9;
  spec.path = "/page/:id";
  spec.path_len = 9;
  spec.call_fn = OwnPage;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_route_add_spec(shared, &spec, NULL, NULL));
  for (int i = 0; i < 2; i++) {
    uint8_t * bytes = NULL;
    size_t n = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_catalog_open(store_, (const uint8_t *)names[i], 2,
                               NULL, NULL, &tenants[i]));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_render_kit(tenants[i], &bytes, &n));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_render_install(tenants[i], bytes, n));
    gdefcore_text_free(tenants[i], (char *)bytes);
    posts[i] = SaveNode(i == 0 ? "Alpha tenant post" : "Beta tenant post", "b", tenants[i]);
  }
  /* Both tenants have layouts of the same two names, and the rules of each
   * choose a different one: what leaks is a rule, and the name it chooses
   * exists on both sides. */
  GDEFCORE_Changeset * cs = NULL;
  const char * layout_names[2] = {"only-a", "only-b"};
  for (int i = 0; i < 2; i++) {
    for (int j = 0; j < 2; j++) {
      char fresh[GDEFCORE_PUBLIC_ID_LEN + 1];
      const char * panes[2] = {"main content", j == 0 ? "side sitename" : "side title"};
      size_t plens[2] = {strlen(panes[0]), strlen(panes[1])};
      const char * nm[1] = {layout_names[j]};
      size_t nl[1] = {strlen(layout_names[j])};
      const char * tm[1] = {"layout"};
      size_t tl[1] = {6};
      GDEFCORE_Value v[3];
      ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_create(tenants[i], kDisplay, strlen(kDisplay), fresh, NULL));
      memset(v, 0, sizeof v);
      v[0].size = sizeof v[0];
      v[0].field = "name";
      v[0].field_len = 4;
      v[0].texts = nm;
      v[0].text_lens = nl;
      v[0].count = 1;
      v[1].size = sizeof v[1];
      v[1].field = "layout";
      v[1].field_len = 6;
      v[1].texts = tm;
      v[1].text_lens = tl;
      v[1].count = 1;
      v[2].size = sizeof v[2];
      v[2].field = "panes";
      v[2].field_len = 5;
      v[2].texts = panes;
      v[2].text_lens = plens;
      v[2].count = 2;
      ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(tenants[i], NULL, 0, &cs));
      ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, fresh, strlen(fresh), "en", 2, v, 3));
      ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, kDisplay, strlen(kDisplay)));
      gdefcore_changeset_destroy(cs);
    }
    ASSERT_EQ(GDEFCORE_OK, PutRule("site.mine", "/page", layout_names[i], NULL, 0, 0, tenants[i]));
    /* The front page is each tenant's own, by the one rule name the kit uses. */
    ASSERT_EQ(GDEFCORE_OK, PutRule("site.front", "/", layout_names[i], NULL, 1, 0, tenants[i]));
  }
  for (int round = 0; round < 2; round++) {
    for (int i = 0; i < 2; i++) {
      int o = 1 - i;
      /* One route table serves both tenants, in either order. */
      GDEFCORE_Request * req = TenantReq(names[i], 2);
      std::string page = Show("", "/page/" + posts[i], shared, tenants[i], req);
      EXPECT_EQ(i == 0, page.find("class=\"site-name\"") != std::string::npos)
          << names[i] << ": " << page;
      EXPECT_NE(std::string::npos, page.find(i == 0 ? "Alpha tenant post" : "Beta tenant post"))
          << page;
      EXPECT_EQ(std::string::npos, page.find(i == 0 ? "Beta tenant post" : "Alpha tenant post"))
          << page;
      GDEFCORE_Request * r2 = TenantReq(names[i], 2);
      char * name = NULL;
      size_t name_len = 0;
      char * resolved = NULL;
      size_t resolved_len = 0;
      std::string path = "/page/" + posts[i];
      ASSERT_EQ(GDEFCORE_OK, gdefcore_form_resolve(shared, tenants[i], r2, path.data(),
                                 path.size(), &resolved, &resolved_len));
      gdefcore_request_set_resolution(r2, resolved, resolved_len);
      gdefcore_text_free(tenants[i], resolved);
      ASSERT_EQ(GDEFCORE_OK, gdefcore_layout_select(tenants[i], shared, r2, path.data(),
                                 path.size(), &name, &name_len));
      EXPECT_EQ(layout_names[i], std::string(name, name_len));
      EXPECT_NE(layout_names[o], std::string(name, name_len));
      gdefcore_text_free(tenants[i], name);
    }
  }
  for (int round = 0; round < 2; round++) {
    for (int k = 0; k < 2; k++) {
      int i = round == 0 ? k : 1 - k;
      std::string front = Show("", "/", shared, tenants[i], TenantReq(names[i], 2));
      EXPECT_EQ(i == 0, front.find("class=\"site-name\"") != std::string::npos)
          << names[i] << " front page: " << front;
    }
  }
  /* The default tenant has neither rule. */
  EXPECT_TRUE(IdOf(kRule, "site.mine").empty());
  EXPECT_FALSE(IdOf(kRule, "site.mine", tenants[0]).empty());
  for (int i = 0; i < 2; i++) {
    gdefcore_catalog_destroy(tenants[i]);
  }
}

/* ---- who may edit, and the key -------------------------------------------------- */

TEST_F(Layouts, EditingLayoutsIsOnePermissionCheckedAtApplyForAChangesetWithARequest) {
  GDEFCORE_Request * nobody = Req(reader_);
  GDEFCORE_Request * layouter = Req(layouter_);
  const std::string before = PanesOf("front");
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      PutLayout("front", "layout", {"main content"}, nobody));
  EXPECT_NE(std::string::npos, refusal_.find("not allowed")) << refusal_;
  EXPECT_EQ(before, PanesOf("front"));
  EXPECT_EQ(GDEFCORE_ERR_INVALID, PutRule("site.mine", "/m", "front", NULL, 0, 0, NULL, nobody));
  EXPECT_TRUE(IdOf(kRule, "site.mine").empty());
  EXPECT_EQ(GDEFCORE_OK, PutLayout("front", "layout", {"main content"}, layouter))
      << refusal_;
  EXPECT_EQ("main content\n", PanesOf("front")) << "CONTROL: the layouter";
  EXPECT_EQ(GDEFCORE_OK, PutRule("site.mine", "/m", "front", NULL, 0, 0, NULL, layouter));
  /* The decision the editor's button asks, the same permission. */
  EXPECT_TRUE(gdefcore_layout_may_edit(catalog_, layouter));
  EXPECT_FALSE(gdefcore_layout_may_edit(catalog_, nobody));
  /* A grant narrowed to one layout edits that layout and not another. */
  Role("frontonly");
  EXPECT_EQ(GDEFCORE_OK, GrantWhen("frontonly", GDEFCORE_LAYOUT_EDIT_DISPLAY_LABEL,
                             "(= field.name \"front\")"));
  std::string fronter = Principal("frontonly");
  EXPECT_EQ(GDEFCORE_OK, PutLayout("front", "layout", {"main content", "side recent"},
                             Req(fronter))) << refusal_;
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      PutLayout("post", "layout", {"main content", "side recent"}, Req(fronter)));
  EXPECT_EQ(GDEFCORE_ERR_INVALID,
      PutLayout("brandnew", "layout", {"main content"}, Req(fronter)));
}

TEST_F(Layouts, AChangeToALayoutIsAChangeToTheKey) {
  GDEFCORE_Request * req = Req();
  char * key1 = NULL;
  char * key2 = NULL;
  size_t n1 = 0;
  size_t n2 = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_render_key(catalog_, req, NULL, 0, NULL, 0, &key1, &n1));
  ASSERT_EQ(GDEFCORE_OK, PutRule("site.z", "/z", "front"));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_render_key(catalog_, req, NULL, 0, NULL, 0, &key2, &n2));
  EXPECT_NE(std::string(key1, n1), std::string(key2, n2));
  /* CONTROL: nothing written, the same key. */
  char * key3 = NULL;
  size_t n3 = 0;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_render_key(catalog_, req, NULL, 0, NULL, 0, &key3, &n3));
  EXPECT_EQ(std::string(key2, n2), std::string(key3, n3));
  gdefcore_text_free(catalog_, key1);
  gdefcore_text_free(catalog_, key2);
  gdefcore_text_free(catalog_, key3);
}

/* ---- sizes ------------------------------------------------------------------------ */

TEST_F(Layouts, TheStructsHereAreAcceptedAtOnlyTheirOwnSize) {
  using size_structs::Probe;
  std::map<std::string, Probe> probes;
  /* A manifest entry is accepted at install at its own size only. */
  auto entry = [&, this](std::function<void(ModDef *, size_t)> mutate,
                   const char * struct_name) {
    return [=, this](size_t size) {
      Fresh();
      ModDef * m = NewMod("szm");
      Ticker t;
      Offering o;
      o.layout = "x";
      m->Widget("w", "core.pane", TickerFn, &t);
      m->Contributor("c", GDEFCORE_CONTRIBUTOR_LAYOUT, "/x", Offer, &o);
      m->Finish();
      mutate(m, size);
      GDEFCORE_Result rc = gdefcore_module_install_guest(host_, kEntries[0]);
      if (size != 0 && rc != GDEFCORE_OK) {
        const char * err = gdefcore_module_error(host_, NULL);
        EXPECT_NE(nullptr, err);
        if (err != NULL) {
          EXPECT_NE(std::string::npos, std::string(err).find(struct_name)) << err;
        }
      }
      return rc == GDEFCORE_OK;
    };
  };
  /* A service table is read when the module is enabled. */
  auto table = [&, this](std::function<void(ModDef *, size_t)> mutate) {
    return [=, this](size_t size) {
      Fresh();
      ModDef * m = NewMod("szt");
      Ticker t;
      Offering o;
      o.layout = "x";
      m->Widget("w", "core.pane", TickerFn, &t);
      m->Contributor("c", GDEFCORE_CONTRIBUTOR_LAYOUT, "/x", Offer, &o);
      m->Finish();
      mutate(m, size);
      EXPECT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, kEntries[0]));
      return Enable("szt", {}) == GDEFCORE_OK;
    };
  };
  /* What the host enumerates, once the module is enabled. */
  auto enabled = [&, this](std::function<bool(size_t)> look) {
    return [=, this](size_t size) {
      Fresh();
      ModDef * m = NewMod("sze");
      Ticker t;
      Offering o;
      o.layout = "x";
      m->Widget("w", "core.pane", TickerFn, &t);
      m->Contributor("c", GDEFCORE_CONTRIBUTOR_LAYOUT, "/x", Offer, &o);
      EXPECT_EQ(GDEFCORE_OK, Install(m));
      EXPECT_EQ(GDEFCORE_OK, Enable("sze", {})) << last_error_;
      return look(size);
    };
  };
  const uint8_t tenant[] = {'t'};
  probes["GDEFCORE_Module_Contributor"] = entry(
      [](ModDef * m, size_t size) { m->contributors[0].size = size; },
      "GDEFCORE_Module_Contributor");
  probes["GDEFCORE_Module_Widget"] = entry(
      [](ModDef * m, size_t size) { m->widgets[0].size = size; },
      "GDEFCORE_Module_Widget");
  probes["GDEFCORE_Module_Contributor_Handler"] = table(
      [](ModDef * m, size_t size) { m->contributor_handlers.front().size = size; });
  probes["GDEFCORE_Module_Widget_Provider"] = table(
      [](ModDef * m, size_t size) { m->widget_providers.front().size = size; });
  probes["GDEFCORE_Module_Declared_Contributor"] = enabled([&](size_t size) {
    const GDEFCORE_Module_Declared_Contributor ** items = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_module_contributors(host_, tenant, 1, NULL, &items, &n));
    EXPECT_GT(n, 0u);
    bool filled = n > 0 && items[0]->size == size;
    gdefcore_module_declared_free(host_, items);
    return filled;
  });
  probes["GDEFCORE_Module_Declared_Widget"] = enabled([&](size_t size) {
    const GDEFCORE_Module_Declared_Widget ** items = NULL;
    size_t n = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_module_widgets(host_, tenant, 1, NULL, &items, &n));
    EXPECT_GT(n, 0u);
    bool filled = n > 0 && items[0]->size == size;
    gdefcore_module_declared_free(host_, items);
    return filled;
  });
  probes["GDEFCORE_Layout_Widget"] = [&, this](size_t size) {
    Fresh();
    GDEFCORE_Layout_Widget w;
    memset(&w, 0, sizeof w);
    w.size = size;
    return gdefcore_layout_widget_at(catalog_, 0, &w) == GDEFCORE_OK &&
           gdefcore_layout_widget_find(catalog_, "menu", 4, &w) == GDEFCORE_OK;
  };
  probes["GDEFCORE_Layout_Rule"] = [&, this](size_t size) {
    Fresh();
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Layout_Rule rule;
    memset(&rule, 0, sizeof rule);
    rule.size = size;
    rule.path = "/x";
    rule.path_len = 2;
    rule.layout = "front";
    rule.layout_len = 5;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    bool ok = gdefcore_layout_stage_rule(cs, "site.sz", 7, &rule) == GDEFCORE_OK;
    gdefcore_changeset_destroy(cs);
    return ok;
  };
  /* The ones the core fills, in a call to a function of the test's. */
  probes["GDEFCORE_Contributor_Call"] = [&, this](size_t size) {
    Fresh();
    Offering o;
    o.layout = "x";
    GDEFCORE_Routes * t = Table();
    EXPECT_EQ(GDEFCORE_OK, AddContributor(t, "sz.call", "/x", Offer, &o));
    (void)Offers(t, "/x");
    return o.seen_size == size;
  };
  probes["GDEFCORE_Contributor_Spec"] = [&, this](size_t size) {
    Fresh();
    GDEFCORE_Routes * t = Table();
    GDEFCORE_Contributor_Spec spec;
    Offering o;
    memset(&spec, 0, sizeof spec);
    spec.size = size;
    spec.kind = "layout";
    spec.kind_len = 6;
    spec.machine = "sz.spec";
    spec.machine_len = 7;
    spec.path = "/x";
    spec.path_len = 2;
    spec.fn = Offer;
    spec.data = &o;
    return gdefcore_routes_add_contributor(t, &spec, NULL, NULL) == GDEFCORE_OK;
  };
  probes["GDEFCORE_Offer"] = [&, this](size_t size) {
    Fresh();
    Offering o;
    o.layout = "x";
    o.sized = true;
    o.offer_size = size;
    GDEFCORE_Routes * t = Table();
    EXPECT_EQ(GDEFCORE_OK, AddContributor(t, "sz.offer", "/x", Offer, &o));
    (void)Offers(t, "/x");
    return o.own_offer == GDEFCORE_OK;
  };
  probes["GDEFCORE_Layout_Hook"] = [&, this](size_t size) {
    Fresh();
    Refine r;
    r.to = "front";
    ModDef * m = NewMod("szh");
    m->Sub(GDEFCORE_HOOK_LAYOUT, GDEFCORE_HOOK_ALTER, RefineFn, &r);
    EXPECT_EQ(GDEFCORE_OK, Install(m));
    EXPECT_EQ(GDEFCORE_OK, Enable("szh", {})) << last_error_;
    GDEFCORE_Request * req = Req();
    char * name = NULL;
    size_t name_len = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_layout_select(catalog_, NULL, req, "/", 1, &name, &name_len));
    gdefcore_text_free(catalog_, name);
    return r.seen_size == size;
  };
  /* The which-layout answer is taken at its own size only. */
  probes["GDEFCORE_Layout_Why"] = [&, this](size_t size) {
    GDEFCORE_Layout_Why w;
    memset(&w, 0, sizeof w);
    w.size = size;
    GDEFCORE_Result rc = gdefcore_layout_why(catalog_, NULL, Req(), "/", 1, &w);
    if (rc == GDEFCORE_OK) {
      gdefcore_layout_why_free(&w);
    }
    return rc == GDEFCORE_OK;
  };
  size_structs::Run("tests/test_layout.cpp", probes);
}

}  // namespace

/* ---- files a module ships, named by a template (site admin story 18) ----- */

TEST_F(Layouts, AFileAModuleShipsHasAnAddressWithItsHashAndAPageUsesIt) {
  const std::string body =
      "<% use region; use asset; %><link rel=\"stylesheet\" href=\"<%= "
      "asset(\"skin/site.css\") %>\"><%= region(\"main\") %>";
  ModDef * skin = NewMod("skin");
  skin->Asset("site.css", GDEFCORE_ASSET_CSS, "abc");
  ASSERT_EQ(GDEFCORE_OK, Install(skin));
  /* Installed is not enabled: the file is not the tenant's yet, so a template
   * that names it is refused when it is saved, and the refusal names it. */
  EXPECT_NE(GDEFCORE_OK, PutTemplate("skinpage", "core.page", body));
  EXPECT_NE(std::string::npos, refusal_.find("skin/site.css")) << refusal_;
  ASSERT_EQ(GDEFCORE_OK, Enable("skin", {})) << last_error_;
  ASSERT_EQ(GDEFCORE_OK, PutTemplate("skinpage", "core.page", body)) << refusal_;
  ASSERT_EQ(GDEFCORE_OK, PutLayout("post", "skinpage", {"main content"})) << refusal_;
  GDEFCORE_Routes * routes = Table();
  std::string page = Show("", "/page/" + alpha_, routes);
  EXPECT_NE(std::string::npos,
      page.find("href=\"/assets/skin/site.css?v=ba7816bf8f01cfea414140de5dae2223\""))
      << page;
  /* The same page with the module off draws no address: a link that goes
   * nowhere is empty, not a guess. */
  ASSERT_EQ(GDEFCORE_OK, Disable("skin"));
  page = Show("", "/page/" + alpha_, routes);
  EXPECT_NE(std::string::npos, page.find("href=\"\"")) << page;
  EXPECT_EQ(std::string::npos, page.find("/assets/")) << page;
}

TEST_F(Layouts, AnAssetNameIsCheckedWhenATemplateIsSavedAndMustBeWrittenOut) {
  ModDef * skin = NewMod("skin");
  skin->Asset("site.css", GDEFCORE_ASSET_CSS, "abc");
  ASSERT_EQ(GDEFCORE_OK, Install(skin));
  ASSERT_EQ(GDEFCORE_OK, Enable("skin", {})) << last_error_;
  auto issues = [&](const std::string & call) {
    std::string body = "<% use region; use asset; %><%= " + call + " %>";
    GDEFCORE_Template_Report * rep = NULL;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_template_validate(catalog_, NULL, "core.page", 9,
                               body.data(), body.size(), &rep));
    size_t n = 0;
    const char * t = gdefcore_template_report_text(rep, &n);
    std::string text = t == NULL ? "" : std::string(t, n);
    gdefcore_template_report_free(rep);
    return text;
  };
  EXPECT_EQ("", issues("asset(\"skin/site.css\")")) << "CONTROL: a file the module ships";
  EXPECT_NE(std::string::npos,
      issues("asset(\"skin/missing.css\")").find("no enabled module or the site ships"));
  EXPECT_NE(std::string::npos,
      issues("asset(\"other/site.css\")").find("no enabled module or the site ships"))
      << "the owner is part of the name";
  EXPECT_NE(std::string::npos, issues("asset(\"site.css\")").find("no enabled module or the site ships"))
      << "no owner";
  EXPECT_NE(std::string::npos, issues("asset(\"skin/\")").find("no enabled module or the site ships"));
  EXPECT_NE(std::string::npos,
      issues("asset(\"skin/site.css/x\")").find("no enabled module or the site ships"));
  EXPECT_NE(std::string::npos, issues("asset(region(\"main\"))").find("plain text"))
      << "a name that is computed cannot be checked";
  EXPECT_NE(std::string::npos, issues("asset()").find("takes 1 argument"));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

/* ---- a stored view as a widget (web content administration, story 7) ---------------- */

TEST_F(Layouts, AViewPlacedInARegionIsDrawnForWhoMaySeeItsRowsAndForNoOneElse) {
  /* A type only the note readers may read, so a visitor's page shows nothing of it. */
  GDEFCORE_Field title;
  memset(&title, 0, sizeof title);
  title.size = sizeof title;
  title.name = "title";
  title.name_len = 5;
  title.required = 1;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_type_define(catalog_, "site.note", 9, GDEFCORE_TYPE_CONTENT, &title, 1));
  Declare(Perm("Read notes", "read", GDEFCORE_ACCESS_ANY, "site.note"));
  Role("noteviewers");
  Grant("noteviewers", "Read notes");
  const std::string viewer = Principal("noteviewers");
  auto note = [&](const char * text) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1];
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Value v;
    const char * slot = text;
    size_t len = strlen(text);
    EXPECT_EQ(GDEFCORE_OK, gdefcore_entity_create(catalog_, "site.note", 9, id, NULL));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    memset(&v, 0, sizeof v);
    v.size = sizeof v;
    v.field = "title";
    v.field_len = 5;
    v.texts = &slot;
    v.text_lens = &len;
    v.count = 1;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, id, strlen(id), "en", 2, &v, 1));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
  };
  note("First note");
  note("<script>alert(1)</script>");
  /* The view, saved as an administrator would. Its format is a file's, which
   * the widget shows as a page and without an export grant. */
  const std::string admin = Admin();
  GDEFCORE_ViewDef_Field shown = {sizeof shown, "title", 5, "Note", 4, NULL, 0, 0};
  GDEFCORE_ViewDef def;
  gdefcore_viewdef_init(&def);
  def.filter_count = 0;
  def.name = "notes";
  def.name_len = 5;
  def.base = "site.note";
  def.base_len = 9;
  def.fields = &shown;
  def.field_count = 1;
  auto save = [&]() {
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_prepare(catalog_, admin.data(), admin.size(), &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &def));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_apply(cs, "core.viewdef", 12));
    gdefcore_changeset_destroy(cs);
  };
  save();
  ASSERT_EQ(GDEFCORE_OK, PutLayout("front", "layout", {"main sitename", "side view notes"}))
      << refusal_;
  GDEFCORE_Routes * routes = Table();
  /* Whether the page drawn for @p who said a view was refused, whether it
   * failed, and whether the page may be kept. */
  std::string page, failed;
  int kept = -1;
  auto show = [&](const std::string & who,
                  uint64_t fuel = GDEFCORE_RENDER_PAGE_FUEL) {
    GDEFCORE_Request * request = Req(who);
    char * bytes = NULL;
    size_t len = 0;
    GDEFCORE_Result rc = gdefcore_render_page(catalog_, routes, request, "/",
        1, fuel, &bytes, &len);
    page = rc == GDEFCORE_OK ? std::string(bytes, len) : "<error>";
    gdefcore_text_free(catalog_, bytes);
    kept = gdefcore_request_cacheable(request);
    auto noted = [&](const char * name) {
      size_t n = 0;
      const char * note =
          gdefcore_request_note(request, name, strlen(name), &n);
      return std::string(note == NULL ? "" : note, note == NULL ? 0 : n);
    };
    failed = noted("defiant.view.failed");
    return noted("defiant.view.refused");
  };
  const std::string kTable =
      "<table class=\"view\"><thead><tr><th>Note</th></tr></thead>";
  EXPECT_EQ("", show(viewer));
  EXPECT_NE(std::string::npos, page.find(kTable)) << page;
  EXPECT_NE(std::string::npos, page.find("<td>First note</td>")) << page;
  /* The text of a row is escaped; a note that is markup is shown, not run. */
  EXPECT_NE(std::string::npos, page.find("&lt;script&gt;alert(1)&lt;/script&gt;")) << page;
  EXPECT_EQ(std::string::npos, page.find("<script>")) << page;
  /* A visitor the grant does not reach sees the page without the view: no table,
   * no heading, nothing that says it was there. CONTROL: the viewer's page above
   * has it. */
  EXPECT_EQ("", show(""));
  EXPECT_EQ(std::string::npos, page.find("class=\"view\"")) << page;
  EXPECT_EQ(std::string::npos, page.find("First note")) << page;
  EXPECT_EQ(std::string::npos, page.find("Note")) << page;
  /* No row to show is not a failure. */
  EXPECT_EQ("", failed);
  EXPECT_NE(std::string::npos, page.find("class=\"site-name\"")) << "the rest of the page is there";
  /* Nothing is cached: a row added is on the next render. */
  note("Third note");
  show(viewer);
  EXPECT_NE(std::string::npos, page.find("<td>Third note</td>")) << page;

  /* Over the row budget: nothing is cut, the widget is empty, the rest of the
   * page is there and the request says which view. */
  auto budget = [&](const char * value) {
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_settings_stage(cs, GDEFCORE_SETTING_VIEW_ROW_BUDGET,
            strlen(GDEFCORE_SETTING_VIEW_ROW_BUDGET), value, strlen(value),
            NULL));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.setting", 12));
    gdefcore_changeset_destroy(cs);
  };
  show(viewer);
  EXPECT_EQ(1, kept) << "CONTROL: a view that is drawn leaves the page as it was";
  budget("2");
  EXPECT_EQ("notes", show(viewer));
  EXPECT_EQ(0, kept);
  EXPECT_EQ("", failed);
  EXPECT_EQ(std::string::npos, page.find("class=\"view\"")) << page;
  EXPECT_EQ(std::string::npos, page.find("First note")) << page;
  EXPECT_NE(std::string::npos, page.find("class=\"site-name\"")) << page;
  budget("10000");

  /* The template's own work has the layout's budget, and a view it stops is
   * not shown in part. */
  ASSERT_EQ(GDEFCORE_OK,
      PutTemplate("spin", "core.viewresult",
          "<% i = 0; while (i < 20000) { i = i + 1; } %>spun"))
      << refusal_;
  def.template_name = "spin";
  def.template_name_len = 4;
  save();
  EXPECT_EQ("", show(viewer));
  EXPECT_NE(std::string::npos, page.find("spun")) << "CONTROL: " << page;
  EXPECT_EQ("notes", show(viewer, 50000));
  EXPECT_EQ(std::string::npos, page.find("spun")) << page;
  EXPECT_NE(std::string::npos, page.find("class=\"site-name\"")) << page;
  EXPECT_EQ(0, kept);
  def.template_name = NULL;
  def.template_name_len = 0;
  save();

  /* A view that fails is said apart from one that is refused. */
  GDEFCORE_ViewRun_Budget broken = {sizeof broken,
      [](void * user, GDEFCORE_Request *, const char *, size_t, uint64_t,
          char *, size_t) {
        return *static_cast<GDEFCORE_Result *>(user);
      },
      NULL, NULL};
  static GDEFCORE_Result answer;
  answer = GDEFCORE_OK;
  broken.user = &answer;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewrun_add_budget(host_, &broken));
  answer = GDEFCORE_ERR_IO;
  EXPECT_EQ("", show(viewer));
  EXPECT_EQ("notes", failed);
  EXPECT_EQ(0, kept);
  EXPECT_EQ(std::string::npos, page.find("First note")) << page;
  EXPECT_NE(std::string::npos, page.find("class=\"site-name\"")) << page;
  answer = GDEFCORE_OK;

  /* The definition names the template. */
  def.template_name = "view-list";
  def.template_name_len = 9;
  def.format = GDEFCORE_VIEWDEF_CSV;
  save();
  show(viewer);
  EXPECT_NE(std::string::npos, page.find("<ul class=\"view\">")) << page;
  EXPECT_EQ(std::string::npos, page.find("<table class=\"view\">")) << page;

  /* A view that is taken down draws nothing; so does a deleted one, and a
   * placement of a view that never was. */
  char ** ids = NULL;
  size_t count = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_ids(catalog_, "core.viewdef", 12, &ids, &count));
  ASSERT_EQ(1u, count);
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_entity_unpublish(cs, ids[0], strlen(ids[0])));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.viewdef", 12));
  gdefcore_changeset_destroy(cs);
  gdefcore_ids_free(catalog_, ids, count);
  auto gone = [&]() {
    EXPECT_EQ("", show(viewer));
    EXPECT_EQ(std::string::npos, page.find("class=\"view\"")) << page;
    EXPECT_EQ(std::string::npos, page.find("First note")) << page;
    EXPECT_NE(std::string::npos, page.find("class=\"site-name\"")) << page;
  };
  gone();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_delete(cs, "notes", 5));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.viewdef", 12));
  gdefcore_changeset_destroy(cs);
  gone();
  ASSERT_EQ(GDEFCORE_OK, PutLayout("front", "layout", {"main sitename", "side view ghost"}))
      << refusal_;
  gone();
}
