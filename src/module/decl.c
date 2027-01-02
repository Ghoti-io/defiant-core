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
 * What a manifest declares besides hooks: routes, menu links, settings and
 * template variables. A manifest is copied once, at install, into a Decl whose
 * tables are sorted by machine name. Whether a set of Decls is acceptable is
 * decided here, in one function, for the enable that stages a module and for
 * the apply that commits it. The order of modules is not decided here: the
 * caller hands the Decls over in AD-10 order.
 */

#include <ghoti.io/defiant-core/macros.h>

#include "../core/size.h"
#include "module_internal.h"
#include "../entity/entity_view.h"

#include <ghoti.io/defiant-core/region.h>
#include <ghoti.io/defiant-core/settings.h>

#include <ghoti.io/cutil/allocator.h>
#include "../core/asset_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
  kCopyMax = 65536,
  kMenuMax = 64,
  kKindMax = 64,
  kVarDescMax = 256,
  kShow = 48
};

static const char kEmpty[] = "";

static int span_is(const char * a, size_t an, const char * b, size_t bn) {
  return an == bn && (an == 0 || memcmp(a, b, an) == 0);
}

static int span_cmp(const char * a, size_t an, const char * b, size_t bn) {
  size_t n = an < bn ? an : bn;
  int c = n == 0 ? 0 : memcmp(a, b, n);
  if (c != 0) {
    return c;
  }
  return an < bn ? -1 : (an > bn ? 1 : 0);
}

/* -------------------------------------------------------------- build */

typedef struct Build {
  Decl * d;
  char * err;
  size_t cap;
  GDEFCORE_Result rc;
} Build;

static void build_fail(Build * b, GDEFCORE_Result rc, const char * what,
    size_t index) {
  if (b->rc != GDEFCORE_OK) {
    return;
  }
  b->rc = rc;
  if (b->err != NULL && b->cap > 0) {
    if (rc == GDEFCORE_ERR_LIMIT) {
      snprintf(b->err, b->cap, "Module %s: %s %zu is past a limit.",
          b->d->module, what, index + 1);
    } else if (rc == GDEFCORE_ERR_OOM) {
      snprintf(b->err, b->cap, "Module %s: out of memory.", b->d->module);
    } else {
      snprintf(b->err, b->cap, "Module %s: %s %zu is malformed.", b->d->module,
          what, index + 1);
    }
  }
}

/* Copy one declaration the module handed over. Its size must be this build's;
 * any other is refused, and the error names the struct and both sizes. */
static int take_exact(Build * b, void * dst, size_t n, const void * src,
    const char * name, size_t index) {
  size_t got;
  memcpy(&got, src, sizeof got);
  if (got != n) {
    memset(dst, 0, n);
    if (b->rc == GDEFCORE_OK) {
      b->rc = GDEFCORE_ERR_INVALID;
      if (b->err != NULL && b->cap > 0) {
        char said[160];
        gdefcore_size_say(said, sizeof said, name, got, n);
        snprintf(b->err, b->cap, "Module %s: %s %zu: %s", b->d->module, name,
            index + 1, said);
      }
    }
    return 0;
  }
  memcpy(dst, src, n);
  return 1;
}

#define TAKE_EXACT(b, type, dst, src, index) \
  take_exact((b), &(dst), sizeof(type), (src), #type, (index))

/* Allocate @p n bytes owned by the Decl and freed with it. */
static void * keep_alloc(Build * b, size_t n, const char * what, size_t index) {
  void * block;
  if (b->d->nblocks == b->d->cap_blocks) {
    size_t cap = b->d->cap_blocks == 0 ? 32 : b->d->cap_blocks * 2;
    void ** next = (void **)gcu_allocator_realloc(b->d->alloc, b->d->blocks,
        cap * sizeof *next);
    if (next == NULL) {
      build_fail(b, GDEFCORE_ERR_OOM, what, index);
      return NULL;
    }
    b->d->blocks = next;
    b->d->cap_blocks = cap;
  }
  block = gcu_allocator_malloc(b->d->alloc, n);
  if (block == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, what, index);
    return NULL;
  }
  b->d->blocks[b->d->nblocks++] = block;
  return block;
}

/* Copy a string into the Decl. A NULL pointer is fine for length 0 only. */
static const char * dup_str(Build * b, const char * p, size_t n,
    const char * what, size_t index) {
  char * copy;
  if (b->rc != GDEFCORE_OK) {
    return kEmpty;
  }
  if (n == 0) {
    return kEmpty;
  }
  if (p == NULL) {
    build_fail(b, GDEFCORE_ERR_INVALID, what, index);
    return kEmpty;
  }
  if (n > kCopyMax) {
    build_fail(b, GDEFCORE_ERR_LIMIT, what, index);
    return kEmpty;
  }
  copy = (char *)keep_alloc(b, n + 1, what, index);
  if (copy == NULL) {
    return kEmpty;
  }
  memcpy(copy, p, n);
  copy[n] = '\0';
  return copy;
}

/* Copy @p n bytes of an asset into the Decl, up to the asset maximum. */
static const uint8_t * dup_bytes(Build * b, const uint8_t * p, size_t n,
    const char * what, size_t index) {
  uint8_t * copy;
  if (b->rc != GDEFCORE_OK) {
    return NULL;
  }
  if (p == NULL || n == 0) {
    build_fail(b, GDEFCORE_ERR_INVALID, what, index);
    return NULL;
  }
  if (n > GDEFCORE_ASSET_BYTES_MAX) {
    build_fail(b, GDEFCORE_ERR_LIMIT, what, index);
    return NULL;
  }
  copy = (uint8_t *)keep_alloc(b, n, what, index);
  if (copy == NULL) {
    return NULL;
  }
  memcpy(copy, p, n);
  return copy;
}

/*
 * Resolve @p name among the module's own services. The same data
 * gdefcore_module_service() reads, limited to the declaring module: a handler
 * or a provider is the module's, not whichever module answers to the name.
 */
static int resolve(const DeclSvc * svcs, size_t nsvcs, const char * name,
    size_t name_len, uint32_t version, size_t need, const void ** table) {
  size_t i;
  *table = NULL;
  if (name_len == 0) {
    return kDeclNoName;
  }
  for (i = 0; i < nsvcs; i++) {
    if (span_is(svcs[i].name, svcs[i].name_len, name, name_len)) {
      size_t got;
      if (svcs[i].version != version) {
        return kDeclBadVersion;
      }
      if (svcs[i].table == NULL) {
        return kDeclBadTable;
      }
      memcpy(&got, svcs[i].table, sizeof got);
      if (got != need) {
        return kDeclBadSize;
      }
      *table = svcs[i].table;
      return kDeclResolved;
    }
  }
  return kDeclNoService;
}

static int cmp_route(const void * a, const void * b) {
  const DeclRoute * x = (const DeclRoute *)a;
  const DeclRoute * y = (const DeclRoute *)b;
  int c = span_cmp(x->pub.spec.machine, x->pub.spec.machine_len,
      y->pub.spec.machine, y->pub.spec.machine_len);
  return c != 0 ? c : (x->index < y->index ? -1 : (x->index > y->index));
}

static int cmp_link(const void * a, const void * b) {
  const DeclLink * x = (const DeclLink *)a;
  const DeclLink * y = (const DeclLink *)b;
  int c = span_cmp(x->pub.name, x->pub.name_len, y->pub.name, y->pub.name_len);
  return c != 0 ? c : (x->index < y->index ? -1 : (x->index > y->index));
}

static int cmp_setting(const void * a, const void * b) {
  const DeclSetting * x = (const DeclSetting *)a;
  const DeclSetting * y = (const DeclSetting *)b;
  int c = span_cmp(x->pub.name, x->pub.name_len, y->pub.name, y->pub.name_len);
  return c != 0 ? c : (x->index < y->index ? -1 : (x->index > y->index));
}

static int cmp_grant(const void * a, const void * b) {
  const DeclGrant * x = (const DeclGrant *)a;
  const DeclGrant * y = (const DeclGrant *)b;
  int c = span_cmp(x->pub.permission, x->pub.permission_len, y->pub.permission,
      y->pub.permission_len);
  if (c == 0) {
    c = span_cmp(x->pub.type_name, x->pub.type_name_len, y->pub.type_name,
        y->pub.type_name_len);
  }
  if (c == 0) {
    c = span_cmp(x->pub.field, x->pub.field_len, y->pub.field,
        y->pub.field_len);
  }
  if (c == 0) {
    c = span_cmp(x->pub.condition, x->pub.condition_len, y->pub.condition,
        y->pub.condition_len);
  }
  return c != 0 ? c : (x->index < y->index ? -1 : (x->index > y->index));
}

static int cmp_relation(const void * a, const void * b) {
  const DeclRelation * x = (const DeclRelation *)a;
  const DeclRelation * y = (const DeclRelation *)b;
  int c = span_cmp(x->pub.name, x->pub.name_len, y->pub.name, y->pub.name_len);
  return c != 0 ? c : (x->index < y->index ? -1 : (x->index > y->index));
}

static int cmp_callback(const void * a, const void * b) {
  const DeclCallback * x = (const DeclCallback *)a;
  const DeclCallback * y = (const DeclCallback *)b;
  int c = span_cmp(x->pub.name, x->pub.name_len, y->pub.name, y->pub.name_len);
  return c != 0 ? c : (x->index < y->index ? -1 : (x->index > y->index));
}

static int cmp_var(const void * a, const void * b) {
  const DeclVar * x = (const DeclVar *)a;
  const DeclVar * y = (const DeclVar *)b;
  int c = span_cmp(x->pub.kind, x->pub.kind_len, y->pub.kind, y->pub.kind_len);
  if (c == 0) {
    c = span_cmp(x->pub.name, x->pub.name_len, y->pub.name, y->pub.name_len);
  }
  return c != 0 ? c : (x->index < y->index ? -1 : (x->index > y->index));
}

void gdefcore_decl_free(Decl * d) {
  size_t i;
  if (d == NULL) {
    return;
  }
  for (i = 0; i < d->nblocks; i++) {
    gcu_allocator_free(d->alloc, d->blocks[i]);
  }
  gcu_allocator_free(d->alloc, d->blocks);
  gcu_allocator_free(d->alloc, d->routes);
  gcu_allocator_free(d->alloc, d->links);
  gcu_allocator_free(d->alloc, d->settings);
  gcu_allocator_free(d->alloc, d->vars);
  gcu_allocator_free(d->alloc, d->grants);
  gcu_allocator_free(d->alloc, d->relations);
  gcu_allocator_free(d->alloc, d->callbacks);
  gcu_allocator_free(d->alloc, d->contributors);
  gcu_allocator_free(d->alloc, d->widgets);
  gcu_allocator_free(d->alloc, d->assets);
  gcu_allocator_free(d->alloc, d->regions);
  gcu_allocator_free(d->alloc, d->types);
  gcu_allocator_free(d->alloc, d->languages);
  gcu_allocator_free(d->alloc, d->paths);
  gcu_allocator_free(d->alloc, d->filters);
  gltang_type_registry_release(d->registry);
  gcu_allocator_free(d->alloc, d);
}

static void build_routes(Build * b, const GDEFCORE_Module_Manifest * m,
    const DeclSvc * svcs, size_t nsvcs) {
  Decl * d = b->d;
  size_t i;
  d->routes = (DeclRoute *)gcu_allocator_calloc(d->alloc, m->nroutes,
      sizeof *d->routes);
  if (d->routes == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, "route", 0);
    return;
  }
  for (i = 0; i < m->nroutes && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Route r;
    DeclRoute * dr = &d->routes[i];
    GDEFCORE_Route_Spec * spec = &dr->pub.spec;
    const void * table = NULL;
    if (!TAKE_EXACT(b, GDEFCORE_Module_Route, r, &m->routes[i], i)) {
      break;
    }
    dr->index = i;
    dr->pub.size = sizeof dr->pub;
    dr->pub.module = d->module;
    dr->pub.module_len = d->module_len;
    dr->pub.admin = r.admin != 0;
    spec->size = sizeof *spec;
    spec->machine = dup_str(b, r.name, r.name_len, "route", i);
    spec->machine_len = r.name_len;
    spec->path = dup_str(b, r.path, r.path_len, "route", i);
    spec->path_len = r.path_len;
    spec->weight = r.weight;
    spec->after = r.after != 0;
    spec->permission = r.permission_len == 0
        ? NULL : dup_str(b, r.permission, r.permission_len, "route", i);
    spec->permission_len = r.permission_len;
    spec->title = r.title_len == 0
        ? NULL : dup_str(b, r.title, r.title_len, "route", i);
    spec->title_len = r.title_len;
    spec->kind = r.kind;
    spec->parent = r.parent_len == 0
        ? NULL : dup_str(b, r.parent, r.parent_len, "route", i);
    spec->parent_len = r.parent_len;
    spec->is_default = r.is_default != 0;
    spec->entity_capture = r.entity_capture_len == 0
        ? NULL : dup_str(b, r.entity_capture, r.entity_capture_len, "route", i);
    spec->entity_capture_len = r.entity_capture_len;
    dr->handler = dup_str(b, r.handler, r.handler_len, "route", i);
    dr->handler_len = r.handler_len;
    if (b->rc != GDEFCORE_OK) {
      break; /* a string did not copy: the lengths no longer match them */
    }
    dr->resolved = resolve(svcs, nsvcs, dr->handler, dr->handler_len,
        GDEFCORE_MODULE_ROUTE_HANDLER_VERSION,
        sizeof(GDEFCORE_Module_Route_Handler), &table);
    if (dr->resolved == kDeclResolved) {
      GDEFCORE_Module_Route_Handler h;
      memcpy(&h, table, sizeof h);
      if (h.call_fn == NULL) {
        dr->resolved = kDeclBadTable;
      } else {
        spec->call_fn = h.call_fn;
        spec->data = h.data;
      }
    }
    d->nroutes = i + 1;
  }
  if (b->rc == GDEFCORE_OK && d->nroutes > 1) {
    qsort(d->routes, d->nroutes, sizeof *d->routes, cmp_route);
  }
}

static void build_links(Build * b, const GDEFCORE_Module_Manifest * m) {
  Decl * d = b->d;
  size_t i;
  d->links = (DeclLink *)gcu_allocator_calloc(d->alloc, m->nlinks,
      sizeof *d->links);
  if (d->links == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, "link", 0);
    return;
  }
  for (i = 0; i < m->nlinks && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Link l;
    DeclLink * dl = &d->links[i];
    if (!TAKE_EXACT(b, GDEFCORE_Module_Link, l, &m->links[i], i)) {
      break;
    }
    dl->index = i;
    dl->pub.size = sizeof dl->pub;
    dl->pub.module = d->module;
    dl->pub.module_len = d->module_len;
    dl->pub.name = dup_str(b, l.name, l.name_len, "link", i);
    dl->pub.name_len = l.name_len;
    dl->pub.menu = dup_str(b, l.menu, l.menu_len, "link", i);
    dl->pub.menu_len = l.menu_len;
    dl->pub.label = dup_str(b, l.label, l.label_len, "link", i);
    dl->pub.label_len = l.label_len;
    dl->pub.route = dup_str(b, l.route, l.route_len, "link", i);
    dl->pub.route_len = l.route_len;
    dl->pub.weight = l.weight;
    dl->pub.parent = dup_str(b, l.parent, l.parent_len, "link", i);
    dl->pub.parent_len = l.parent_len;
    dl->pub.kind = l.kind;
    d->nlinks = i + 1;
  }
  if (b->rc == GDEFCORE_OK && d->nlinks > 1) {
    qsort(d->links, d->nlinks, sizeof *d->links, cmp_link);
  }
}

static void build_settings(Build * b, const GDEFCORE_Module_Manifest * m) {
  Decl * d = b->d;
  size_t i;
  d->settings = (DeclSetting *)gcu_allocator_calloc(d->alloc, m->nsettings,
      sizeof *d->settings);
  if (d->settings == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, "setting", 0);
    return;
  }
  for (i = 0; i < m->nsettings && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Setting s;
    DeclSetting * ds = &d->settings[i];
    if (!TAKE_EXACT(b, GDEFCORE_Module_Setting, s, &m->settings[i], i)) {
      break;
    }
    ds->index = i;
    ds->pub.size = sizeof ds->pub;
    ds->pub.module = d->module;
    ds->pub.module_len = d->module_len;
    ds->pub.name = dup_str(b, s.name, s.name_len, "setting", i);
    ds->pub.name_len = s.name_len;
    ds->pub.type = dup_str(b, s.type, s.type_len, "setting", i);
    ds->pub.type_len = s.type_len;
    ds->pub.default_value = dup_str(b, s.default_value, s.default_len,
        "setting", i);
    ds->pub.default_len = s.default_len;
    ds->pub.label = dup_str(b, s.label, s.label_len, "setting", i);
    ds->pub.label_len = s.label_len;
    ds->pub.description = dup_str(b, s.description, s.description_len,
        "setting", i);
    ds->pub.description_len = s.description_len;
    ds->pub.environment_local = s.environment_local != 0;
    ds->pub.group = dup_str(b, s.group, s.group_len, "setting", i);
    ds->pub.group_len = s.group_len;
    ds->pub.minimum = dup_str(b, s.minimum, s.minimum_len, "setting", i);
    ds->pub.minimum_len = s.minimum_len;
    ds->pub.maximum = dup_str(b, s.maximum, s.maximum_len, "setting", i);
    ds->pub.maximum_len = s.maximum_len;
    ds->pub.max_length = s.max_length;
    ds->pub.secret = s.secret != 0;
    d->nsettings = i + 1;
  }
  if (b->rc == GDEFCORE_OK && d->nsettings > 1) {
    qsort(d->settings, d->nsettings, sizeof *d->settings, cmp_setting);
  }
}

static void build_vars(Build * b, const GDEFCORE_Module_Manifest * m,
    const DeclSvc * svcs, size_t nsvcs) {
  Decl * d = b->d;
  size_t i;
  d->vars = (DeclVar *)gcu_allocator_calloc(d->alloc, m->nvariables,
      sizeof *d->vars);
  if (d->vars == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, "variable", 0);
    return;
  }
  for (i = 0; i < m->nvariables && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Variable v;
    DeclVar * dv = &d->vars[i];
    const void * table = NULL;
    if (!TAKE_EXACT(b, GDEFCORE_Module_Variable, v, &m->variables[i], i)) {
      break;
    }
    dv->index = i;
    dv->pub.size = sizeof dv->pub;
    dv->pub.module = d->module;
    dv->pub.module_len = d->module_len;
    dv->pub.kind = dup_str(b, v.kind, v.kind_len, "variable", i);
    dv->pub.kind_len = v.kind_len;
    dv->pub.name = dup_str(b, v.name, v.name_len, "variable", i);
    dv->pub.name_len = v.name_len;
    dv->pub.type = dup_str(b, v.type, v.type_len, "variable", i);
    dv->pub.type_len = v.type_len;
    dv->pub.description = dup_str(b, v.description, v.description_len,
        "variable", i);
    dv->pub.description_len = v.description_len;
    dv->pub.principal_free = v.principal_free != 0;
    dv->provider = dup_str(b, v.provider, v.provider_len, "variable", i);
    dv->provider_len = v.provider_len;
    if (b->rc != GDEFCORE_OK) {
      break;
    }
    /* A `value` names a value provider; every other type a variable
     * provider. The type is checked at enable; a type that is neither gets
     * the variable provider's table, and is refused there for its type. */
    if (span_is(dv->pub.type, dv->pub.type_len, "value", 5)) {
      dv->resolved = resolve(svcs, nsvcs, dv->provider, dv->provider_len,
          GDEFCORE_MODULE_VALUE_PROVIDER_VERSION,
          sizeof(GDEFCORE_Module_Value_Provider), &table);
      if (dv->resolved == kDeclResolved) {
        GDEFCORE_Module_Value_Provider p;
        memcpy(&p, table, sizeof p);
        if (p.provider == NULL) {
          dv->resolved = kDeclBadTable;
        } else {
          dv->pub.value_provider = p.provider;
          dv->pub.user = p.user;
        }
      }
    } else {
      dv->resolved = resolve(svcs, nsvcs, dv->provider, dv->provider_len,
          GDEFCORE_MODULE_VARIABLE_PROVIDER_VERSION,
          sizeof(GDEFCORE_Module_Variable_Provider), &table);
      if (dv->resolved == kDeclResolved) {
        GDEFCORE_Module_Variable_Provider p;
        memcpy(&p, table, sizeof p);
        if (p.provider == NULL) {
          dv->resolved = kDeclBadTable;
        } else {
          dv->pub.provider = p.provider;
          dv->pub.user = p.user;
        }
      }
    }
    d->nvars = i + 1;
  }
  if (b->rc == GDEFCORE_OK && d->nvars > 1) {
    qsort(d->vars, d->nvars, sizeof *d->vars, cmp_var);
  }
}

static int cmp_contributor(const void * a, const void * b) {
  const DeclContributor * x = (const DeclContributor *)a;
  const DeclContributor * y = (const DeclContributor *)b;
  int c = span_cmp(x->pub.name, x->pub.name_len, y->pub.name, y->pub.name_len);
  return c != 0 ? c : (x->index < y->index ? -1 : (x->index > y->index));
}

static int cmp_widget(const void * a, const void * b) {
  const DeclWidget * x = (const DeclWidget *)a;
  const DeclWidget * y = (const DeclWidget *)b;
  int c = span_cmp(x->pub.name, x->pub.name_len, y->pub.name, y->pub.name_len);
  return c != 0 ? c : (x->index < y->index ? -1 : (x->index > y->index));
}

static void build_contributors(Build * b, const GDEFCORE_Module_Manifest * m,
    const DeclSvc * svcs, size_t nsvcs) {
  Decl * d = b->d;
  size_t i;
  d->contributors = (DeclContributor *)gcu_allocator_calloc(d->alloc,
      m->ncontributors, sizeof *d->contributors);
  if (d->contributors == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, "contributor", 0);
    return;
  }
  for (i = 0; i < m->ncontributors && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Contributor c;
    DeclContributor * dc = &d->contributors[i];
    const void * table = NULL;
    if (!TAKE_EXACT(b, GDEFCORE_Module_Contributor, c, &m->contributors[i], i)) {
      break;
    }
    dc->index = i;
    dc->pub.size = sizeof dc->pub;
    dc->pub.module = d->module;
    dc->pub.module_len = d->module_len;
    dc->pub.name = dup_str(b, c.name, c.name_len, "contributor", i);
    dc->pub.name_len = c.name_len;
    dc->pub.kind = dup_str(b, c.kind, c.kind_len, "contributor", i);
    dc->pub.kind_len = c.kind_len;
    dc->pub.path = dup_str(b, c.path, c.path_len, "contributor", i);
    dc->pub.path_len = c.path_len;
    dc->pub.exact = c.exact != 0;
    dc->pub.weight = c.weight;
    dc->handler = dup_str(b, c.handler, c.handler_len, "contributor", i);
    dc->handler_len = c.handler_len;
    if (b->rc != GDEFCORE_OK) {
      break;
    }
    dc->resolved = resolve(svcs, nsvcs, dc->handler, dc->handler_len,
        GDEFCORE_MODULE_CONTRIBUTOR_HANDLER_VERSION,
        sizeof(GDEFCORE_Module_Contributor_Handler), &table);
    if (dc->resolved == kDeclResolved) {
      GDEFCORE_Module_Contributor_Handler h;
      memcpy(&h, table, sizeof h);
      if (h.fn == NULL) {
        dc->resolved = kDeclBadTable;
      } else {
        dc->pub.fn = h.fn;
        dc->pub.data = h.data;
      }
    }
    d->ncontributors = i + 1;
  }
  if (b->rc == GDEFCORE_OK && d->ncontributors > 1) {
    qsort(d->contributors, d->ncontributors, sizeof *d->contributors,
        cmp_contributor);
  }
}

static void build_languages(Build * b, const GDEFCORE_Module_Manifest * m,
    const DeclSvc * svcs, size_t nsvcs) {
  Decl * d = b->d;
  size_t i;
  d->languages = (DeclLanguage *)gcu_allocator_calloc(d->alloc,
      m->nlanguage_methods, sizeof *d->languages);
  if (d->languages == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, "language method", 0);
    return;
  }
  for (i = 0; i < m->nlanguage_methods && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Language_Method c;
    DeclLanguage * dl = &d->languages[i];
    const void * table = NULL;
    if (!TAKE_EXACT(b, GDEFCORE_Module_Language_Method, c,
            &m->language_methods[i], i)) {
      break;
    }
    dl->index = i;
    dl->pub.size = sizeof dl->pub;
    dl->pub.name = dup_str(b, c.name, c.name_len, "language method", i);
    dl->pub.name_len = c.name_len;
    dl->pub.label = dup_str(b, c.label, c.label_len, "language method", i);
    dl->pub.description =
        dup_str(b, c.description, c.description_len, "language method", i);
    dl->handler = dup_str(b, c.handler, c.handler_len, "language method", i);
    dl->handler_len = c.handler_len;
    if (b->rc != GDEFCORE_OK) {
      break;
    }
    dl->resolved = resolve(svcs, nsvcs, dl->handler, dl->handler_len,
        GDEFCORE_MODULE_LANGUAGE_HANDLER_VERSION,
        sizeof(GDEFCORE_Language_Method), &table);
    if (dl->resolved == kDeclResolved) {
      GDEFCORE_Language_Method h;
      memcpy(&h, table, sizeof h);
      if (h.detect == NULL) {
        dl->resolved = kDeclBadTable;
      } else {
        dl->pub.detect = h.detect;
        dl->pub.link = h.link;
        dl->pub.user = h.user;
      }
    }
    d->nlanguages = i + 1;
  }
}

static const char * copy_text(Build * b, const char * s, size_t n,
    const char * what, size_t index) {
  return s == NULL ? NULL : dup_str(b, s, n, what, index);
}

static void build_paths(Build * b, const GDEFCORE_Module_Manifest * m) {
  static const char what[] = "named path";
  Decl * d = b->d;
  size_t i;
  size_t h;
  size_t w;
  d->paths = (DeclPath *)gcu_allocator_calloc(d->alloc, m->npaths,
      sizeof *d->paths);
  if (d->paths == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, what, 0);
    return;
  }
  for (i = 0; i < m->npaths && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Path p;
    DeclPath * dp = &d->paths[i];
    if (!TAKE_EXACT(b, GDEFCORE_Module_Path, p, &m->paths[i], i)) {
      break;
    }
    if (p.nhops == 0 || p.nhops > GDEFCORE_MODULE_PATH_HOPS_MAX ||
        p.hops == NULL) {
      build_fail(b, p.nhops > GDEFCORE_MODULE_PATH_HOPS_MAX
                        ? GDEFCORE_ERR_LIMIT
                        : GDEFCORE_ERR_INVALID,
          what, i);
      break;
    }
    dp->pub.size = sizeof dp->pub;
    dp->pub.name = dup_str(b, p.name, p.name_len, what, i);
    dp->pub.name_len = p.name_len;
    dp->pub.type = dup_str(b, p.type, p.type_len, what, i);
    dp->pub.type_len = p.type_len;
    dp->pub.hops = dp->hops;
    dp->pub.nhops = p.nhops;
    for (h = 0; h < p.nhops && b->rc == GDEFCORE_OK; h++) {
      GDEFCORE_Module_Hop in;
      GDEFCORE_Module_Hop * out = &dp->hops[h];
      if (!TAKE_EXACT(b, GDEFCORE_Module_Hop, in, &p.hops[h], i)) {
        break;
      }
      *out = in;
      out->field = copy_text(b, in.field, in.field_len, what, i);
      out->type = copy_text(b, in.type, in.type_len, what, i);
      out->relation = copy_text(b, in.relation, in.relation_len, what, i);
      out->near = copy_text(b, in.near, in.near_len, what, i);
      out->far = copy_text(b, in.far, in.far_len, what, i);
      out->condition = copy_text(b, in.condition, in.condition_len, what, i);
      out->where = dp->where[h];
      if (in.where_count > GDEFCORE_MODULE_HOP_VALUES_MAX ||
          (in.where_count > 0 && in.where == NULL)) {
        build_fail(b, in.where != NULL ? GDEFCORE_ERR_LIMIT
                                       : GDEFCORE_ERR_INVALID,
            what, i);
        break;
      }
      for (w = 0; w < in.where_count && b->rc == GDEFCORE_OK; w++) {
        GDEFCORE_Module_Hop_Value v;
        if (!TAKE_EXACT(b, GDEFCORE_Module_Hop_Value, v, &in.where[w], i)) {
          break;
        }
        dp->where[h][w] = v;
        dp->where[h][w].column =
            copy_text(b, v.column, v.column_len, what, i);
        dp->where[h][w].value = copy_text(b, v.value, v.value_len, what, i);
      }
    }
    d->npaths = i + 1;
  }
}

static void build_filters(Build * b, const GDEFCORE_Module_Manifest * m) {
  static const char what[] = "named filter";
  Decl * d = b->d;
  size_t i;
  size_t k;
  d->filters = (DeclFilter *)gcu_allocator_calloc(d->alloc, m->nfilters,
      sizeof *d->filters);
  if (d->filters == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, what, 0);
    return;
  }
  for (i = 0; i < m->nfilters && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Filter f;
    DeclFilter * df = &d->filters[i];
    if (!TAKE_EXACT(b, GDEFCORE_Module_Filter, f, &m->filters[i], i)) {
      break;
    }
    if (f.nparams > GDEFCORE_MODULE_FILTER_PARAMS_MAX ||
        (f.nparams > 0 && f.params == NULL)) {
      build_fail(b, f.params != NULL ? GDEFCORE_ERR_LIMIT
                                     : GDEFCORE_ERR_INVALID,
          what, i);
      break;
    }
    df->pub.size = sizeof df->pub;
    df->pub.name = dup_str(b, f.name, f.name_len, what, i);
    df->pub.name_len = f.name_len;
    df->pub.type = dup_str(b, f.type, f.type_len, what, i);
    df->pub.type_len = f.type_len;
    df->pub.condition = dup_str(b, f.condition, f.condition_len, what, i);
    df->pub.condition_len = f.condition_len;
    df->pub.params = df->params;
    df->pub.nparams = f.nparams;
    for (k = 0; k < f.nparams && b->rc == GDEFCORE_OK; k++) {
      GDEFCORE_Module_Filter_Param p;
      if (!TAKE_EXACT(b, GDEFCORE_Module_Filter_Param, p, &f.params[k], i)) {
        break;
      }
      df->params[k] = p;
      df->params[k].name = dup_str(b, p.name, p.name_len, what, i);
    }
    d->nfilters = i + 1;
  }
}

static void build_path_provider(Build * b, const GDEFCORE_Module_Manifest * m,
    const DeclSvc * svcs, size_t nsvcs) {
  Decl * d = b->d;
  const void * table = NULL;
  d->path_provider =
      dup_str(b, m->path_provider, m->path_provider_len, "path provider", 0);
  d->path_provider_len = m->path_provider_len;
  if (b->rc != GDEFCORE_OK) {
    return;
  }
  d->provider_resolved = resolve(svcs, nsvcs, d->path_provider,
      d->path_provider_len, GDEFCORE_MODULE_PATH_PROVIDER_VERSION,
      sizeof(GDEFCORE_Module_Path_Provider), &table);
  if (d->provider_resolved == kDeclResolved) {
    memcpy(&d->provider, table, sizeof d->provider);
    if (d->provider.get == NULL || d->provider.each == NULL) {
      d->provider_resolved = kDeclBadTable;
    }
  }
}

static void build_widgets(Build * b, const GDEFCORE_Module_Manifest * m,
    const DeclSvc * svcs, size_t nsvcs) {
  Decl * d = b->d;
  size_t i;
  d->widgets = (DeclWidget *)gcu_allocator_calloc(d->alloc, m->nwidgets,
      sizeof *d->widgets);
  if (d->widgets == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, "widget", 0);
    return;
  }
  for (i = 0; i < m->nwidgets && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Widget w;
    DeclWidget * dw = &d->widgets[i];
    const void * table = NULL;
    if (!TAKE_EXACT(b, GDEFCORE_Module_Widget, w, &m->widgets[i], i)) {
      break;
    }
    dw->index = i;
    dw->pub.size = sizeof dw->pub;
    dw->pub.module = d->module;
    dw->pub.module_len = d->module_len;
    dw->pub.name = dup_str(b, w.name, w.name_len, "widget", i);
    dw->pub.name_len = w.name_len;
    dw->pub.kind = dup_str(b, w.kind, w.kind_len, "widget", i);
    dw->pub.kind_len = w.kind_len;
    /* A placement that names no template draws the widget's own name. */
    if (w.template_len == 0) {
      dw->pub.template_name = dw->pub.name;
      dw->pub.template_len = w.name_len;
    } else {
      dw->pub.template_name = dup_str(b, w.template_name, w.template_len,
          "widget", i);
      dw->pub.template_len = w.template_len;
    }
    dw->pub.permission = dup_str(b, w.permission, w.permission_len, "widget", i);
    dw->pub.permission_len = w.permission_len;
    dw->pub.description = dup_str(b, w.description, w.description_len, "widget",
        i);
    dw->pub.description_len = w.description_len;
    dw->provider = dup_str(b, w.provider, w.provider_len, "widget", i);
    dw->provider_len = w.provider_len;
    if (b->rc != GDEFCORE_OK) {
      break;
    }
    dw->resolved = resolve(svcs, nsvcs, dw->provider, dw->provider_len,
        GDEFCORE_MODULE_WIDGET_PROVIDER_VERSION,
        sizeof(GDEFCORE_Module_Widget_Provider), &table);
    if (dw->resolved == kDeclResolved) {
      GDEFCORE_Module_Widget_Provider p;
      memcpy(&p, table, sizeof p);
      if (p.fn == NULL) {
        dw->resolved = kDeclBadTable;
      } else {
        dw->pub.fn = p.fn;
        dw->pub.user = p.user;
      }
    }
    d->nwidgets = i + 1;
  }
  if (b->rc == GDEFCORE_OK && d->nwidgets > 1) {
    qsort(d->widgets, d->nwidgets, sizeof *d->widgets, cmp_widget);
  }
}

static int cmp_region(const void * a, const void * b) {
  const DeclRegion * x = (const DeclRegion *)a;
  const DeclRegion * y = (const DeclRegion *)b;
  size_t n = x->pub.name_len < y->pub.name_len ? x->pub.name_len : y->pub.name_len;
  int c = memcmp(x->pub.name, y->pub.name, n);
  if (c != 0) {
    return c;
  }
  return x->pub.name_len < y->pub.name_len ? -1 : x->pub.name_len > y->pub.name_len;
}

static void build_regions(Build * b, const GDEFCORE_Module_Manifest * m) {
  Decl * d = b->d;
  size_t i;
  d->regions = (DeclRegion *)gcu_allocator_calloc(d->alloc, m->nregions, sizeof *d->regions);
  if (d->regions == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, "region", 0);
    return;
  }
  for (i = 0; i < m->nregions && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Region r;
    DeclRegion * dr = &d->regions[i];
    if (!TAKE_EXACT(b, GDEFCORE_Module_Region, r, &m->regions[i], i)) {
      break;
    }
    dr->index = i;
    dr->pub.size = sizeof dr->pub;
    dr->pub.module = d->module;
    dr->pub.module_len = d->module_len;
    dr->pub.name = dup_str(b, r.name, r.name_len, "region", i);
    dr->pub.name_len = r.name_len;
    dr->pub.label = dup_str(b, r.label, r.label_len, "region", i);
    dr->pub.label_len = r.label_len;
    dr->pub.description = dup_str(b, r.description, r.description_len, "region", i);
    dr->pub.description_len = r.description_len;
    if (b->rc != GDEFCORE_OK) {
      break;
    }
    d->nregions = i + 1;
  }
  if (b->rc == GDEFCORE_OK && d->nregions > 1) {
    qsort(d->regions, d->nregions, sizeof *d->regions, cmp_region);
  }
}

static int cmp_type(const void * a, const void * b) {
  const DeclType * x = (const DeclType *)a;
  const DeclType * y = (const DeclType *)b;
  int c = strcmp(x->name, y->name);
  if (c == 0 && x->pub.version != y->pub.version) {
    c = x->pub.version < y->pub.version ? -1 : 1;
  }
  return c != 0 ? c : (x->index < y->index ? -1 : (x->index > y->index));
}

/*
 * The module's Tang types (GDEFCORE_Module_Type). Each descriptor is read
 * here, at install, and added to a registry of the module's own, which copies
 * it; what is wrong with one is recorded and said at enable, as for every
 * other table, so that an install never half-succeeds on a type.
 *
 * lang-tang decides whether a descriptor is one: its size (the descriptor is
 * lang-tang's, versioned by a prefix of its size, which this library never
 * reads itself), its name and every count. So each is first added to a
 * registry of its own; only a descriptor lang-tang took is read here, and
 * then only for what lang-tang leaves to its host (the header's thread-safe flag), with the
 * name and version taken from the type lang-tang made.
 */
static void build_types(Build * b, const GDEFCORE_Module_Manifest * m) {
  Decl * d = b->d;
  size_t i;
  d->types = (DeclType *)gcu_allocator_calloc(d->alloc, m->ntypes,
      sizeof *d->types);
  if (d->types == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, "type", 0);
    return;
  }
  if (gltang_type_registry_create(&d->registry) != GLTANG_OK) {
    build_fail(b, GDEFCORE_ERR_OOM, "type", 0);
    return;
  }
  for (i = 0; i < m->ntypes && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Type t;
    DeclType * dt = &d->types[i];
    GLTANG_TypeRegistry * alone = NULL;
    const GLTANG_Type * probe = NULL;
    const GLTANG_Type * type = NULL;
    GLTANG_Result lr;
    if (!TAKE_EXACT(b, GDEFCORE_Module_Type, t, &m->types[i], i)) {
      break;
    }
    d->ntypes = i + 1;
    dt->index = i;
    dt->pub.size = sizeof dt->pub;
    dt->pub.module = d->module;
    dt->pub.module_len = d->module_len;
    if (t.descriptor == NULL) {
      dt->problem = kTypeNoDescriptor;
      continue;
    }
    if (gltang_type_registry_create(&alone) != GLTANG_OK) {
      build_fail(b, GDEFCORE_ERR_OOM, "type", i);
      break;
    }
    lr = gltang_type_registry_add(alone, t.descriptor, &probe);
    if (lr == GLTANG_ERR_OOM) {
      gltang_type_registry_release(alone);
      build_fail(b, GDEFCORE_ERR_OOM, "type", i);
      break;
    }
    if (lr != GLTANG_OK) {
      gltang_type_registry_release(alone);
      dt->problem = kTypeRefused;
      continue;
    }
    /* Taken, so at least lang-tang's first version: its name is held to
     * GLTANG_TYPE_NAME_MAX identifier characters. */
    dt->pub.name_len = strlen(gltang_type_name(probe));
    memcpy(dt->name, gltang_type_name(probe), dt->pub.name_len + 1);
    dt->pub.version = gltang_type_version(probe);
    dt->version_len = (size_t)snprintf(dt->version, sizeof dt->version, "%u",
        (unsigned)dt->pub.version);
    gltang_type_registry_release(alone);
    if ((t.descriptor->header.flags & GRCORE_HOST_TYPE_THREAD_SAFE) == 0) {
      dt->problem = kTypeNotShared;
      continue;
    }
    if (gltang_type_registry_find(d->registry, dt->name, dt->pub.version) !=
        NULL) {
      dt->problem = kTypeTwice;
      continue;
    }
    lr = gltang_type_registry_add(d->registry, t.descriptor, &type);
    if (lr != GLTANG_OK) {
      /* Taken alone, and not a duplicate: only memory refuses it here. */
      build_fail(b, GDEFCORE_ERR_OOM, "type", i);
      break;
    }
    dt->pub.type = type;
    dt->pub.slot_count = gltang_type_slot_count(type);
    dt->pub.byte_count = gltang_type_byte_count(type);
  }
  if (b->rc == GDEFCORE_OK && d->ntypes > 1) {
    qsort(d->types, d->ntypes, sizeof *d->types, cmp_type);
  }
  /* The name is the entry's own copy, which the sort moved. */
  for (i = 0; i < d->ntypes; i++) {
    d->types[i].pub.name = d->types[i].name;
  }
}

static int cmp_asset(const void * a, const void * b) {
  const DeclAsset * x = (const DeclAsset *)a;
  const DeclAsset * y = (const DeclAsset *)b;
  int c = span_cmp(x->pub.name, x->pub.name_len, y->pub.name, y->pub.name_len);
  return c != 0 ? c : (x->index < y->index ? -1 : (x->index > y->index));
}

static void build_assets(Build * b, const GDEFCORE_Module_Manifest * m) {
  Decl * d = b->d;
  size_t i;
  d->assets = (DeclAsset *)gcu_allocator_calloc(d->alloc, m->nassets,
      sizeof *d->assets);
  if (d->assets == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, "asset", 0);
    return;
  }
  for (i = 0; i < m->nassets && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Asset a;
    DeclAsset * da = &d->assets[i];
    if (!TAKE_EXACT(b, GDEFCORE_Module_Asset, a, &m->assets[i], i)) {
      break;
    }
    da->index = i;
    da->pub.size = sizeof da->pub;
    da->pub.module = d->module;
    da->pub.module_len = d->module_len;
    da->pub.name = dup_str(b, a.name, a.name_len, "asset", i);
    da->pub.name_len = a.name_len;
    da->pub.kind = a.kind;
    /* A stylesheet or script takes its type from its kind; an image or font
     * keeps the one the module named. Whether that is allowed is decided in
     * validation, where the error can name the asset. */
    da->given_media_len = a.media_type_len;
    da->pub.media_type = dup_str(b, a.media_type, a.media_type_len, "asset", i);
    da->pub.media_type_len = a.media_type_len;
    if (a.media_type_len == 0 &&
        (a.kind == GDEFCORE_ASSET_CSS || a.kind == GDEFCORE_ASSET_JS)) {
      da->pub.media_type = a.kind == GDEFCORE_ASSET_CSS
                               ? "text/css; charset=utf-8"
                               : "text/javascript; charset=utf-8";
      da->pub.media_type_len = strlen(da->pub.media_type);
    }
    da->pub.bytes = dup_bytes(b, a.bytes, a.bytes_len, "asset", i);
    da->pub.bytes_len = a.bytes_len;
    if (b->rc != GDEFCORE_OK) {
      break;
    }
    if (gdefcore_asset_hash(da->pub.bytes, da->pub.bytes_len, da->pub.hash) !=
        GDEFCORE_OK) {
      build_fail(b, GDEFCORE_ERR_INTERNAL, "asset", i);
      break;
    }
    d->nassets = i + 1;
  }
  if (b->rc == GDEFCORE_OK && d->nassets > 1) {
    qsort(d->assets, d->nassets, sizeof *d->assets, cmp_asset);
  }
}

static void build_grants(Build * b, const GDEFCORE_Module_Manifest * m) {
  Decl * d = b->d;
  size_t i;
  d->grants = (DeclGrant *)gcu_allocator_calloc(d->alloc, m->ngrants,
      sizeof *d->grants);
  if (d->grants == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, "grant", 0);
    return;
  }
  for (i = 0; i < m->ngrants && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Grant g;
    DeclGrant * dg = &d->grants[i];
    if (!TAKE_EXACT(b, GDEFCORE_Module_Grant, g, &m->grants[i], i)) {
      break;
    }
    dg->index = i;
    dg->pub.size = sizeof dg->pub;
    dg->pub.module = d->module;
    dg->pub.module_len = d->module_len;
    dg->pub.permission = dup_str(b, g.permission, g.permission_len, "grant", i);
    dg->pub.permission_len = g.permission_len;
    dg->pub.type_name = dup_str(b, g.type_name, g.type_name_len, "grant", i);
    dg->pub.type_name_len = g.type_name_len;
    dg->pub.field = dup_str(b, g.field, g.field_len, "grant", i);
    dg->pub.field_len = g.field_len;
    dg->pub.condition = dup_str(b, g.condition, g.condition_len, "grant", i);
    dg->pub.condition_len = g.condition_len;
    if (b->rc == GDEFCORE_OK && (g.permission_len == 0 || g.type_name_len == 0 ||
            g.condition_len == 0)) {
      build_fail(b, GDEFCORE_ERR_INVALID, "grant", i);
    }
    d->ngrants = i + 1;
  }
  if (b->rc == GDEFCORE_OK && d->ngrants > 1) {
    qsort(d->grants, d->ngrants, sizeof *d->grants, cmp_grant);
  }
}

static void build_relations(Build * b, const GDEFCORE_Module_Manifest * m) {
  Decl * d = b->d;
  size_t i;
  size_t c;
  d->relations = (DeclRelation *)gcu_allocator_calloc(d->alloc, m->nrelations,
      sizeof *d->relations);
  if (d->relations == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, "relation", 0);
    return;
  }
  for (i = 0; i < m->nrelations && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Relation r;
    DeclRelation * dr = &d->relations[i];
    if (!TAKE_EXACT(b, GDEFCORE_Module_Relation, r, &m->relations[i], i)) {
      break;
    }
    dr->index = i;
    dr->pub.size = sizeof dr->pub;
    dr->pub.module = d->module;
    dr->pub.module_len = d->module_len;
    dr->pub.name = dup_str(b, r.name, r.name_len, "relation", i);
    dr->pub.name_len = r.name_len;
    if (b->rc == GDEFCORE_OK &&
        (r.ncolumns == 0 || r.ncolumns > GDEFCORE_RELATION_COLUMNS_MAX ||
            r.columns == NULL)) {
      build_fail(b, r.ncolumns > GDEFCORE_RELATION_COLUMNS_MAX
                        ? GDEFCORE_ERR_LIMIT
                        : GDEFCORE_ERR_INVALID,
          "relation", i);
    }
    for (c = 0; b->rc == GDEFCORE_OK && c < r.ncolumns; c++) {
      GDEFCORE_Module_Relation_Column col;
      if (!TAKE_EXACT(b, GDEFCORE_Module_Relation_Column, col, &r.columns[c], i)) {
        break;
      }
      dr->cols[c].size = sizeof dr->cols[c];
      dr->cols[c].name = dup_str(b, col.name, col.name_len, "relation", i);
      dr->cols[c].name_len = col.name_len;
      dr->cols[c].kind = col.kind;
      if (col.target_count > GDEFSTOR_FIELD_MAX_TARGETS) {
        build_fail(b, GDEFCORE_ERR_LIMIT, "relation", i);
        break;
      }
      if (col.target_count > 0 &&
          (col.targets == NULL || col.target_lens == NULL)) {
        build_fail(b, GDEFCORE_ERR_INVALID, "relation", i);
        break;
      }
      {
        size_t k;
        for (k = 0; k < col.target_count; k++) {
          dr->targets[c][k] = dup_str(b, col.targets[k], col.target_lens[k],
              "relation", i);
          dr->target_lens[c][k] = col.target_lens[k];
        }
      }
      dr->cols[c].targets = dr->targets[c];
      dr->cols[c].target_lens = dr->target_lens[c];
      dr->cols[c].target_count = col.target_count;
    }
    dr->pub.columns = dr->cols;
    dr->pub.ncolumns = r.ncolumns;
    d->nrelations = i + 1;
  }
  if (b->rc == GDEFCORE_OK && d->nrelations > 1) {
    qsort(d->relations, d->nrelations, sizeof *d->relations, cmp_relation);
  }
  /* The sort moved the rows; each still points at its own columns and their
   * targets. */
  for (i = 0; b->rc == GDEFCORE_OK && i < d->nrelations; i++) {
    DeclRelation * dr = &d->relations[i];
    size_t k;
    dr->pub.columns = dr->cols;
    for (k = 0; k < dr->pub.ncolumns; k++) {
      dr->cols[k].targets = dr->targets[k];
      dr->cols[k].target_lens = dr->target_lens[k];
    }
  }
}

/* A callback's name: `[a-z][a-z0-9_]*`, at most 64 bytes. */
static int callback_name_ok(const char * s, size_t n) {
  size_t i;
  if (s == NULL || n == 0 || n > 64 || s[0] < 'a' || s[0] > 'z') {
    return 0;
  }
  for (i = 1; i < n; i++) {
    if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') ||
            s[i] == '_')) {
      return 0;
    }
  }
  return 1;
}

/* Refuse callback @p i in words: the host error says which and why. */
static void callback_fail(Build * b, size_t i, const char * name,
    size_t name_len, const char * why) {
  if (b->rc != GDEFCORE_OK) {
    return;
  }
  b->rc = GDEFCORE_ERR_INVALID;
  if (b->err != NULL && b->cap > 0) {
    char a[kShow + 8];
    size_t n = name_len < kShow ? name_len : kShow;
    size_t k;
    for (k = 0; k < n; k++) {
      unsigned char c = (unsigned char)name[k];
      a[k] = c < 0x20 || c >= 0x7f ? '?' : (char)c;
    }
    a[n] = '\0';
    snprintf(b->err, b->cap, "Module %s: access callback %zu ('%s') %s",
        b->d->module, i + 1, a, why);
  }
}

/*
 * The access callbacks a module registers (access SPEC CAP-A5). Registration
 * is where row scope is refused: whether an entity is in a list, or counted,
 * is decided by conditions, which compile into the list's query, and never
 * by a callback. The rest of a callback's shape is checked here too, so a
 * malformed one is never installed; what its permission is, and whether the
 * module may grant it, is the enable's to judge (module.c).
 */
static void build_callbacks(Build * b, const GDEFCORE_Module_Manifest * m,
    const DeclSvc * svcs, size_t nsvcs) {
  Decl * d = b->d;
  size_t i;
  size_t k;
  d->callbacks = (DeclCallback *)gcu_allocator_calloc(d->alloc,
      m->ncallbacks, sizeof *d->callbacks);
  if (d->callbacks == NULL) {
    build_fail(b, GDEFCORE_ERR_OOM, "callback", 0);
    return;
  }
  for (i = 0; i < m->ncallbacks && b->rc == GDEFCORE_OK; i++) {
    GDEFCORE_Module_Callback c;
    DeclCallback * dc = &d->callbacks[i];
    const void * table = NULL;
    int resolved;
    if (!TAKE_EXACT(b, GDEFCORE_Module_Callback, c, &m->callbacks[i], i)) {
      break;
    }
    dc->index = i;
    dc->pub.size = sizeof dc->pub;
    dc->pub.module = d->module;
    dc->pub.module_len = d->module_len;
    dc->pub.name = dup_str(b, c.name, c.name_len, "callback", i);
    dc->pub.name_len = c.name_len;
    dc->pub.scope = c.scope;
    dc->pub.permission = dup_str(b, c.permission, c.permission_len,
        "callback", i);
    dc->pub.permission_len = c.permission_len;
    dc->pub.type_name = dup_str(b, c.type_name, c.type_name_len, "callback", i);
    dc->pub.type_name_len = c.type_name_len;
    dc->pub.field = dup_str(b, c.field, c.field_len, "callback", i);
    dc->pub.field_len = c.field_len;
    dc->pub.fuel = c.fuel;
    dc->pub.timeout_ms = c.timeout_ms;
    dc->pub.cache = c.cache;
    dc->pub.ttl_seconds = c.ttl_seconds;
    dc->pub.flags = c.flags;
    d->ncallbacks = i + 1;
    if (b->rc != GDEFCORE_OK) {
      break;
    }
    if (c.scope == GDEFCORE_CALLBACK_ROW) {
      callback_fail(b, i, c.name, c.name_len,
          "is of row scope. Whether an entity is in a list, or counted, is "
          "decided by conditions, which compile into the list's query, and "
          "never by a callback.");
      break;
    }
    if (!callback_name_ok(c.name, c.name_len)) {
      callback_fail(b, i, c.name, c.name_len,
          "has a name that is not [a-z][a-z0-9_]* of at most 64 bytes.");
      break;
    }
    if (c.scope != GDEFCORE_CALLBACK_FIELD &&
        c.scope != GDEFCORE_CALLBACK_OPERATION) {
      callback_fail(b, i, c.name, c.name_len,
          "has a scope that is neither field nor operation.");
      break;
    }
    if (c.permission_len == 0 || c.type_name_len == 0) {
      callback_fail(b, i, c.name, c.name_len, "names no permission or type.");
      break;
    }
    if ((c.scope == GDEFCORE_CALLBACK_FIELD) != (c.field_len > 0)) {
      callback_fail(b, i, c.name, c.name_len,
          c.scope == GDEFCORE_CALLBACK_FIELD
              ? "is of field scope and names no field."
              : "is of operation scope and names a field.");
      break;
    }
    if (c.fuel == 0 || c.fuel > GDEFCORE_CALLBACK_FUEL_MAX ||
        c.timeout_ms == 0 || c.timeout_ms > GDEFCORE_CALLBACK_TIMEOUT_MAX_MS) {
      callback_fail(b, i, c.name, c.name_len,
          "has no fuel or no timeout, or more than a call may have.");
      break;
    }
    if (!(c.cache == GDEFCORE_CALLBACK_CACHE_NONE ||
            c.cache == GDEFCORE_CALLBACK_CACHE_TOKEN ||
            c.cache == GDEFCORE_CALLBACK_CACHE_TTL) ||
        (c.cache == GDEFCORE_CALLBACK_CACHE_TTL) !=
            (c.ttl_seconds > 0) ||
        c.ttl_seconds > GDEFCORE_CALLBACK_TTL_MAX) {
      callback_fail(b, i, c.name, c.name_len,
          "declares a cacheability that is not none, a token, or a time to "
          "live of 1 to 86400 seconds.");
      break;
    }
    if ((c.flags & ~GDEFCORE_CALLBACK_LOCKED) != 0 ||
        ((c.flags & GDEFCORE_CALLBACK_LOCKED) != 0 &&
            c.scope != GDEFCORE_CALLBACK_FIELD)) {
      callback_fail(b, i, c.name, c.name_len,
          "has a flag other than locked, or is locked and not of field "
          "scope.");
      break;
    }
    resolved = resolve(svcs, nsvcs, c.service, c.service_len,
        GDEFCORE_MODULE_ACCESS_CALLBACK_VERSION,
        sizeof(GDEFCORE_Module_Access_Callback), &table);
    if (resolved == kDeclResolved) {
      GDEFCORE_Module_Access_Callback t;
      memcpy(&t, table, sizeof t);
      if (t.fn == NULL) {
        resolved = kDeclBadTable;
      } else {
        dc->pub.fn = t.fn;
        dc->pub.user = t.user;
      }
    }
    if (resolved != kDeclResolved) {
      callback_fail(b, i, c.name, c.name_len,
          resolved == kDeclNoName
              ? "names no service."
              : (resolved == kDeclNoService
                        ? "names a service the module does not declare."
                        : (resolved == kDeclBadVersion
                                  ? "names a service declared at another "
                                    "version."
                                  : (resolved == kDeclBadSize
                                            ? "names a service whose table has "
                                              "another size than this build's."
                                            : "names a service whose table "
                                              "does not carry the function."))));
      break;
    }
    for (k = 0; k < i; k++) {
      if (span_is(d->callbacks[k].pub.name, d->callbacks[k].pub.name_len,
              c.name, c.name_len)) {
        callback_fail(b, i, c.name, c.name_len,
            "has the name of another callback of the module.");
        break;
      }
    }
  }
  if (b->rc == GDEFCORE_OK && d->ncallbacks > 1) {
    qsort(d->callbacks, d->ncallbacks, sizeof *d->callbacks, cmp_callback);
  }
}

GDEFCORE_Result gdefcore_decl_build(const GDEFCORE_Allocator * alloc,
    const char * module, size_t module_len,
    const GDEFCORE_Module_Manifest * man, const DeclSvc * svcs, size_t nsvcs,
    Decl ** out, char * err, size_t cap) {
  Build b;
  Decl * d;
  *out = NULL;
  if (man->nroutes == 0 && man->nlinks == 0 && man->nsettings == 0 &&
      man->nvariables == 0 && man->ngrants == 0 && man->nrelations == 0 &&
      man->ncallbacks == 0 && man->ncontributors == 0 && man->nwidgets == 0 &&
      man->nlanguage_methods == 0 && man->npaths == 0 &&
      man->nfilters == 0 && man->path_provider == NULL &&
      man->nassets == 0 && man->nregions == 0 && man->ntypes == 0) {
    return GDEFCORE_OK;
  }
  if (module_len > 64) {
    return GDEFCORE_ERR_INVALID;
  }
  d = (Decl *)gcu_allocator_calloc(alloc, 1, sizeof *d);
  if (d == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  d->alloc = alloc;
  memcpy(d->module, module, module_len);
  d->module[module_len] = '\0';
  d->module_len = module_len;
  b.d = d;
  b.err = err;
  b.cap = cap;
  b.rc = GDEFCORE_OK;
  if (man->nroutes > GDEFCORE_MODULE_ROUTES_MAX ||
      man->nlinks > GDEFCORE_MODULE_LINKS_MAX ||
      man->nsettings > GDEFCORE_MODULE_SETTINGS_MAX ||
      man->nvariables > GDEFCORE_MODULE_VARIABLES_MAX ||
      man->ngrants > GDEFCORE_MODULE_GRANTS_MAX ||
      man->nrelations > GDEFCORE_MODULE_RELATIONS_MAX ||
      man->ncallbacks > GDEFCORE_MODULE_CALLBACKS_MAX ||
      man->ncontributors > GDEFCORE_MODULE_CONTRIBUTORS_MAX ||
      man->nwidgets > GDEFCORE_MODULE_WIDGETS_MAX ||
      man->nassets > GDEFCORE_MODULE_ASSETS_MAX ||
      man->nregions > GDEFCORE_MODULE_REGIONS_MAX ||
      man->ntypes > GDEFCORE_MODULE_TYPES_MAX) {
    b.rc = GDEFCORE_ERR_LIMIT;
    if (err != NULL && cap > 0) {
      snprintf(err, cap,
          "Module %s declares more than %d routes, %d links, %d settings, "
          "%d variables, %d grants, %d relations, %d access callbacks, "
          "%d contributors, %d widget types, %d assets, %d region descriptors "
          "or %d Tang types.",
          d->module, GDEFCORE_MODULE_ROUTES_MAX, GDEFCORE_MODULE_LINKS_MAX,
          GDEFCORE_MODULE_SETTINGS_MAX, GDEFCORE_MODULE_VARIABLES_MAX,
          GDEFCORE_MODULE_GRANTS_MAX, GDEFCORE_MODULE_RELATIONS_MAX,
          GDEFCORE_MODULE_CALLBACKS_MAX, GDEFCORE_MODULE_CONTRIBUTORS_MAX,
          GDEFCORE_MODULE_WIDGETS_MAX, GDEFCORE_MODULE_ASSETS_MAX,
          GDEFCORE_MODULE_REGIONS_MAX, GDEFCORE_MODULE_TYPES_MAX);
    }
  } else if (man->nlanguage_methods > GDEFCORE_MODULE_LANGUAGE_METHODS_MAX) {
    b.rc = GDEFCORE_ERR_LIMIT;
    if (err != NULL && cap > 0) {
      snprintf(err, cap, "Module %s declares more than %d language methods.",
          d->module, GDEFCORE_MODULE_LANGUAGE_METHODS_MAX);
    }
  } else if (man->npaths > GDEFCORE_MODULE_PATHS_MAX ||
             man->nfilters > GDEFCORE_MODULE_FILTERS_MAX) {
    b.rc = GDEFCORE_ERR_LIMIT;
    if (err != NULL && cap > 0) {
      snprintf(err, cap,
          "Module %s declares more than %d named paths or %d named filters.",
          d->module, GDEFCORE_MODULE_PATHS_MAX, GDEFCORE_MODULE_FILTERS_MAX);
    }
  } else if ((man->npaths > 0 && man->paths == NULL) ||
             (man->nfilters > 0 && man->filters == NULL) ||
             (man->nroutes > 0 && man->routes == NULL) ||
             (man->nlinks > 0 && man->links == NULL) ||
             (man->nsettings > 0 && man->settings == NULL) ||
             (man->nvariables > 0 && man->variables == NULL) ||
             (man->ngrants > 0 && man->grants == NULL) ||
             (man->nrelations > 0 && man->relations == NULL) ||
             (man->ncallbacks > 0 && man->callbacks == NULL) ||
             (man->ncontributors > 0 && man->contributors == NULL) ||
             (man->nwidgets > 0 && man->widgets == NULL) ||
             (man->nassets > 0 && man->assets == NULL) ||
             (man->nregions > 0 && man->regions == NULL) ||
             (man->ntypes > 0 && man->types == NULL) ||
             (man->nlanguage_methods > 0 && man->language_methods == NULL)) {
    b.rc = GDEFCORE_ERR_INVALID;
    if (err != NULL && cap > 0) {
      snprintf(err, cap, "Module %s: a declared table has a count and no data.",
          d->module);
    }
  }
  if (b.rc == GDEFCORE_OK && man->nroutes > 0) {
    build_routes(&b, man, svcs, nsvcs);
  }
  if (b.rc == GDEFCORE_OK && man->nlinks > 0) {
    build_links(&b, man);
  }
  if (b.rc == GDEFCORE_OK && man->nsettings > 0) {
    build_settings(&b, man);
  }
  if (b.rc == GDEFCORE_OK && man->nvariables > 0) {
    build_vars(&b, man, svcs, nsvcs);
  }
  if (b.rc == GDEFCORE_OK && man->ngrants > 0) {
    build_grants(&b, man);
  }
  if (b.rc == GDEFCORE_OK && man->nrelations > 0) {
    build_relations(&b, man);
  }
  if (b.rc == GDEFCORE_OK && man->ncallbacks > 0) {
    build_callbacks(&b, man, svcs, nsvcs);
  }
  if (b.rc == GDEFCORE_OK && man->ncontributors > 0) {
    build_contributors(&b, man, svcs, nsvcs);
  }
  if (b.rc == GDEFCORE_OK && man->nwidgets > 0) {
    build_widgets(&b, man, svcs, nsvcs);
  }
  if (b.rc == GDEFCORE_OK && man->nassets > 0) {
    build_assets(&b, man);
  }
  if (b.rc == GDEFCORE_OK && man->nregions > 0) {
    build_regions(&b, man);
  }
  if (b.rc == GDEFCORE_OK && man->ntypes > 0) {
    build_types(&b, man);
  }
  if (b.rc == GDEFCORE_OK && man->nlanguage_methods > 0) {
    build_languages(&b, man, svcs, nsvcs);
  }
  if (b.rc == GDEFCORE_OK && man->npaths > 0) {
    build_paths(&b, man);
  }
  if (b.rc == GDEFCORE_OK && man->nfilters > 0) {
    build_filters(&b, man);
  }
  if (b.rc == GDEFCORE_OK && man->path_provider != NULL) {
    build_path_provider(&b, man, svcs, nsvcs);
  }
  if (b.rc != GDEFCORE_OK) {
    gdefcore_decl_free(d);
    return b.rc;
  }
  *out = d;
  return GDEFCORE_OK;
}

/* ----------------------------------------------------------- validation */

#define text_ok gdefcore_text_ok

/* A short, printable rendering of a name for a message. Hostile bytes and
 * long names never reach the message whole. */
static const char * show(char * buf, const char * s, size_t n) {
  size_t i;
  size_t take = n < kShow ? n : kShow;
  for (i = 0; i < take; i++) {
    unsigned char c = (unsigned char)s[i];
    buf[i] = (c >= 0x20 && c < 0x7f && c != '\'') ? (char)c : '?';
  }
  if (n > take) {
    buf[take++] = '.';
    buf[take++] = '.';
    buf[take++] = '.';
  }
  buf[take] = '\0';
  return buf;
}

static int machine_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' ||
         c == '_' || c == '-';
}

/* 0 fine, 1 not under the module, 2 bad length or characters. */
static int machine_check(const char * name, size_t n, const char * module,
    size_t mlen) {
  size_t i;
  if (n <= mlen + 1 || memcmp(name, module, mlen) != 0 || name[mlen] != '.') {
    return 1;
  }
  if (n > GDEFCORE_MODULE_DECL_NAME_MAX) {
    return 2;
  }
  for (i = 0; i < n; i++) {
    if (!machine_char(name[i])) {
      return 2;
    }
  }
  return 0;
}

/* `menu` and `group`: lowercase letters, digits, '.', '_' and '-'. */
static int ident_ok(const char * s, size_t n, size_t max) {
  size_t i;
  if (n == 0 || n > max || s[0] < 'a' || s[0] > 'z') {
    return 0;
  }
  for (i = 1; i < n; i++) {
    if (!machine_char(s[i])) {
      return 0;
    }
  }
  return 1;
}

/* A dotted Tang identifier path: `core.page`. */
static int path_ok(const char * s, size_t n) {
  size_t i;
  int start = 1;
  if (n == 0 || n > kKindMax) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    char c = s[i];
    if (c == '.') {
      if (start || i + 1 == n) {
        return 0;
      }
      start = 1;
      continue;
    }
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
            (!start && c >= '0' && c <= '9'))) {
      return 0;
    }
    start = 0;
  }
  return 1;
}

/* `m.count`, a hyphen of the module spelled '_', and no further dot. */
static int variable_name_ok(const char * name, size_t n, const char * module,
    size_t mlen) {
  size_t i;
  if (n <= mlen + 1 || name[mlen] != '.' || !path_ok(name, n)) {
    return 0;
  }
  for (i = 0; i < mlen; i++) {
    char want = module[i] == '-' ? '_' : module[i];
    if (name[i] != want) {
      return 0;
    }
  }
  return memchr(name + mlen + 1, '.', n - mlen - 1) == NULL;
}

static int number_ok(const char * s, size_t n) {
  size_t i = 0;
  size_t digits = 0;
  if (n == 0 || n > 40) {
    return 0;
  }
  if (s[i] == '-') {
    i += 1;
  }
  while (i < n && s[i] >= '0' && s[i] <= '9') {
    i += 1;
    digits += 1;
  }
  if (digits == 0) {
    return 0;
  }
  if (i < n && s[i] == '.') {
    size_t frac = 0;
    i += 1;
    while (i < n && s[i] >= '0' && s[i] <= '9') {
      i += 1;
      frac += 1;
    }
    if (frac == 0) {
      return 0;
    }
  }
  return i == n;
}

typedef struct Entry {
  const char * p;
  size_t n;
  const char * kind;
  size_t kind_n;
  size_t mod;
  size_t idx;
} Entry;

static int cmp_entry(const void * a, const void * b) {
  const Entry * x = (const Entry *)a;
  const Entry * y = (const Entry *)b;
  int c = span_cmp(x->kind, x->kind_n, y->kind, y->kind_n);
  if (c == 0) {
    c = span_cmp(x->p, x->n, y->p, y->n);
  }
  if (c != 0) {
    return c;
  }
  if (x->mod != y->mod) {
    return x->mod < y->mod ? -1 : 1;
  }
  return x->idx < y->idx ? -1 : (x->idx > y->idx);
}

static const Entry * find_entry(const Entry * sorted, size_t n, const char * p,
    size_t len) {
  size_t lo = 0;
  size_t hi = n;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    int c = span_cmp(sorted[mid].p, sorted[mid].n, p, len);
    if (c == 0) {
      return &sorted[mid];
    }
    if (c < 0) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return NULL;
}

typedef struct Say {
  char * err;
  size_t cap;
} Say;

#define SAY(say, ...)                                                          \
  do {                                                                         \
    if ((say)->err != NULL && (say)->cap > 0) {                                \
      snprintf((say)->err, (say)->cap, __VA_ARGS__);                           \
    }                                                                          \
  } while (0)

/* Names may repeat within a table, in one module or across two. */
static int duplicates(const Entry * sorted, size_t n, const DeclRef * refs,
    const char * what, Say * say) {
  size_t i;
  for (i = 1; i < n; i++) {
    char a[kShow + 8];
    if (span_is(sorted[i].kind, sorted[i].kind_n, sorted[i - 1].kind,
            sorted[i - 1].kind_n) &&
        span_is(sorted[i].p, sorted[i].n, sorted[i - 1].p, sorted[i - 1].n)) {
      const Decl * x = refs[sorted[i - 1].mod].decl;
      const Decl * y = refs[sorted[i].mod].decl;
      if (sorted[i].mod == sorted[i - 1].mod) {
        SAY(say, "Module %s: %s '%s' is declared twice.", x->module, what,
            show(a, sorted[i].p, sorted[i].n));
      } else {
        SAY(say, "Module %s and module %s both declare %s '%s'.", x->module,
            y->module, what, show(a, sorted[i].p, sorted[i].n));
      }
      return 1;
    }
  }
  return 0;
}

static const char * why_service(int status) {
  switch (status) {
  case kDeclNoName:
    return "names no service";
  case kDeclNoService:
    return "names a service the module does not declare";
  case kDeclBadVersion:
    return "names a service declared at another version";
  case kDeclBadSize:
    return "names a service whose table has another size than this build's";
  default:
    return "names a service whose table does not carry the function";
  }
}

static int check_routes(const DeclRef * refs, size_t n, const Entry * routes,
    size_t nroutes, int local, Say * say) {
  size_t m;
  size_t i;
  for (m = 0; m < n; m++) {
    const Decl * d = refs[m].decl;
    for (i = 0; i < d->nroutes; i++) {
      const DeclRoute * r = &d->routes[i];
      const GDEFCORE_Route_Spec * s = &r->pub.spec;
      char a[kShow + 8];
      int mc;
      if (s->machine_len == 0) {
        SAY(say, "Module %s: a route has an empty name.", d->module);
        return 1;
      }
      mc = machine_check(s->machine, s->machine_len, d->module, d->module_len);
      if (mc == 1) {
        SAY(say, "Module %s: route '%s' is not named %s.<name>.", d->module,
            show(a, s->machine, s->machine_len), d->module);
        return 1;
      }
      if (mc == 2) {
        SAY(say,
            "Module %s: route '%s' has a name over %d bytes or with a "
            "character outside a-z, 0-9, '.', '_' and '-'.",
            d->module, show(a, s->machine, s->machine_len),
            GDEFCORE_MODULE_DECL_NAME_MAX);
        return 1;
      }
      if (r->resolved != kDeclResolved) {
        char b[kShow + 8];
        SAY(say, "Module %s: route '%s' handler %s ('%s').", d->module,
            show(a, s->machine, s->machine_len), why_service(r->resolved),
            show(b, r->handler, r->handler_len));
        return 1;
      }
      if (s->kind != GDEFCORE_ROUTE_PAGE && s->kind != GDEFCORE_ROUTE_TAB &&
          s->kind != GDEFCORE_ROUTE_ACTION) {
        SAY(say, "Module %s: route '%s' has an unknown kind %d.", d->module,
            show(a, s->machine, s->machine_len), s->kind);
        return 1;
      }
      if (!local && s->kind == GDEFCORE_ROUTE_TAB && s->parent_len > 0 &&
          find_entry(routes, nroutes, s->parent, s->parent_len) == NULL) {
        char b[kShow + 8];
        SAY(say, "Module %s: route '%s' is a tab of '%s', which no enabled "
                 "module declares as a route.",
            d->module, show(a, s->machine, s->machine_len),
            show(b, s->parent, s->parent_len));
        return 1;
      }
    }
  }
  return 0;
}

static int check_links(const DeclRef * refs, size_t n, const Entry * routes,
    size_t nroutes, const Entry * links, size_t nlinks, int local, Say * say) {
  size_t m;
  size_t i;
  for (m = 0; m < n; m++) {
    const Decl * d = refs[m].decl;
    for (i = 0; i < d->nlinks; i++) {
      const GDEFCORE_Module_Declared_Link * l = &d->links[i].pub;
      char a[kShow + 8];
      char b[kShow + 8];
      int mc;
      if (l->name_len == 0) {
        SAY(say, "Module %s: a menu link has an empty name.", d->module);
        return 1;
      }
      mc = machine_check(l->name, l->name_len, d->module, d->module_len);
      if (mc == 1) {
        SAY(say, "Module %s: menu link '%s' is not named %s.<name>.", d->module,
            show(a, l->name, l->name_len), d->module);
        return 1;
      }
      if (mc == 2) {
        SAY(say,
            "Module %s: menu link '%s' has a name over %d bytes or with a "
            "character outside a-z, 0-9, '.', '_' and '-'.",
            d->module, show(a, l->name, l->name_len),
            GDEFCORE_MODULE_DECL_NAME_MAX);
        return 1;
      }
      if (!ident_ok(l->menu, l->menu_len, kMenuMax)) {
        SAY(say, "Module %s: menu link '%s' names a menu that is not 1 to %d "
                 "bytes of a-z, 0-9, '.', '_' and '-' starting with a letter.",
            d->module, show(a, l->name, l->name_len), kMenuMax);
        return 1;
      }
      if (l->label_len == 0 || l->label_len > GDEFCORE_MODULE_DECL_LABEL_MAX ||
          !text_ok(l->label, l->label_len, 0)) {
        SAY(say, "Module %s: menu link '%s' has no label, or one that is over "
                 "%d bytes or not UTF-8 text.",
            d->module, show(a, l->name, l->name_len),
            GDEFCORE_MODULE_DECL_LABEL_MAX);
        return 1;
      }
      if (l->kind != GDEFCORE_ROUTE_PAGE && l->kind != GDEFCORE_ROUTE_TAB &&
          l->kind != GDEFCORE_ROUTE_ACTION) {
        SAY(say, "Module %s: menu link '%s' has an unknown kind %d.", d->module,
            show(a, l->name, l->name_len), l->kind);
        return 1;
      }
      if (local) {
        continue;
      }
      /* A menu entry is known by its machine name (AD-35), and a tab route is
       * an entry too: a link may not take a route's name, or an override
       * keyed by that name would be about two entries. */
      if (find_entry(routes, nroutes, l->name, l->name_len) != NULL) {
        SAY(say, "Module %s: menu link '%s' has the name of a route.",
            d->module, show(a, l->name, l->name_len));
        return 1;
      }
      if (find_entry(routes, nroutes, l->route, l->route_len) == NULL) {
        SAY(say, "Module %s: menu link '%s' targets route '%s', which no "
                 "enabled module declares.",
            d->module, show(a, l->name, l->name_len),
            show(b, l->route, l->route_len));
        return 1;
      }
      if (l->parent_len > 0) {
        const Entry * up = find_entry(links, nlinks, l->parent, l->parent_len);
        size_t hops = 0;
        if (up == NULL) {
          SAY(say, "Module %s: menu link '%s' has parent link '%s', which no "
                   "enabled module declares.",
              d->module, show(a, l->name, l->name_len),
              show(b, l->parent, l->parent_len));
          return 1;
        }
        /* Same menu, and no loop on the way up. */
        while (up != NULL) {
          const GDEFCORE_Module_Declared_Link * u =
              &refs[up->mod].decl->links[up->idx].pub;
          if (!span_is(u->menu, u->menu_len, l->menu, l->menu_len)) {
            SAY(say, "Module %s: menu link '%s' has a parent in another menu.",
                d->module, show(a, l->name, l->name_len));
            return 1;
          }
          if (u->parent_len == 0) {
            break;
          }
          hops += 1;
          if (hops > nlinks) {
            SAY(say, "Module %s: menu link '%s' is its own ancestor.",
                d->module, show(a, l->name, l->name_len));
            return 1;
          }
          up = find_entry(links, nlinks, u->parent, u->parent_len);
        }
      }
    }
  }
  return 0;
}

static int check_settings(const DeclRef * refs, size_t n, Say * say) {
  size_t m;
  size_t i;
  for (m = 0; m < n; m++) {
    const Decl * d = refs[m].decl;
    for (i = 0; i < d->nsettings; i++) {
      const GDEFCORE_Module_Declared_Setting * s = &d->settings[i].pub;
      char a[kShow + 8];
      int mc;
      int is_text;
      int is_number;
      int is_bool;
      if (s->name_len == 0) {
        SAY(say, "Module %s: a setting has an empty name.", d->module);
        return 1;
      }
      mc = machine_check(s->name, s->name_len, d->module, d->module_len);
      if (mc == 1) {
        SAY(say, "Module %s: setting '%s' is not named %s.<name>.", d->module,
            show(a, s->name, s->name_len), d->module);
        return 1;
      }
      if (mc == 2) {
        SAY(say,
            "Module %s: setting '%s' has a name over %d bytes or with a "
            "character outside a-z, 0-9, '.', '_' and '-'.",
            d->module, show(a, s->name, s->name_len),
            GDEFCORE_MODULE_DECL_NAME_MAX);
        return 1;
      }
      is_text = span_is(s->type, s->type_len, "text", 4);
      is_number = span_is(s->type, s->type_len, "number", 6);
      is_bool = span_is(s->type, s->type_len, "boolean", 7);
      if (!is_text && !is_number && !is_bool) {
        SAY(say, "Module %s: setting '%s' has a type that is not text, number "
                 "or boolean.",
            d->module, show(a, s->name, s->name_len));
        return 1;
      }
      if (s->default_len > GDEFCORE_MODULE_DECL_TEXT_MAX ||
          !text_ok(s->default_value, s->default_len, 1) ||
          (is_number && !number_ok(s->default_value, s->default_len)) ||
          (is_bool && !span_is(s->default_value, s->default_len, "true", 4) &&
              !span_is(s->default_value, s->default_len, "false", 5))) {
        SAY(say, "Module %s: setting '%s' has a default that is not a valid %s.",
            d->module, show(a, s->name, s->name_len),
            is_text ? "text" : (is_number ? "number" : "boolean"));
        return 1;
      }
      if (s->label_len == 0 || s->label_len > GDEFCORE_MODULE_DECL_LABEL_MAX ||
          !text_ok(s->label, s->label_len, 0)) {
        SAY(say, "Module %s: setting '%s' has no label, or one that is over "
                 "%d bytes or not UTF-8 text.",
            d->module, show(a, s->name, s->name_len),
            GDEFCORE_MODULE_DECL_LABEL_MAX);
        return 1;
      }
      if (s->description_len > GDEFCORE_MODULE_DECL_TEXT_MAX ||
          !text_ok(s->description, s->description_len, 1)) {
        SAY(say, "Module %s: setting '%s' has a description that is over %d "
                 "bytes or not UTF-8 text.",
            d->module, show(a, s->name, s->name_len),
            GDEFCORE_MODULE_DECL_TEXT_MAX);
        return 1;
      }
      if (s->group_len > 0 && !ident_ok(s->group, s->group_len, kMenuMax)) {
        SAY(say, "Module %s: setting '%s' has a group that is not 1 to %d "
                 "bytes of a-z, 0-9, '.', '_' and '-' starting with a letter.",
            d->module, show(a, s->name, s->name_len), kMenuMax);
        return 1;
      }
      if ((s->minimum_len > 0 || s->maximum_len > 0) && !is_number) {
        SAY(say, "Module %s: setting '%s' has bounds, which only a number "
                 "can have.",
            d->module, show(a, s->name, s->name_len));
        return 1;
      }
      if ((s->minimum_len > 0 && !number_ok(s->minimum, s->minimum_len)) ||
          (s->maximum_len > 0 && !number_ok(s->maximum, s->maximum_len)) ||
          (s->minimum_len > 0 && s->maximum_len > 0 &&
              gdefcore_settings_decimal_cmp(s->minimum, s->minimum_len,
                  s->maximum, s->maximum_len) == 1)) {
        SAY(say, "Module %s: setting '%s' has a bound that is not a number, or "
                 "a minimum above its maximum.",
            d->module, show(a, s->name, s->name_len));
        return 1;
      }
      if (s->max_length > 0 && (!is_text || s->max_length > 65536)) {
        SAY(say, "Module %s: setting '%s' has a length limit, which only a "
                 "text of at most 65536 bytes can have.",
            d->module, show(a, s->name, s->name_len));
        return 1;
      }
      if (s->secret && !is_text) {
        SAY(say, "Module %s: setting '%s' is secret, which only a text can be.",
            d->module, show(a, s->name, s->name_len));
        return 1;
      }
      if (!gdefcore_settings_check(s->type, s->type_len, s->minimum,
              s->minimum_len, s->maximum, s->maximum_len, s->max_length,
              s->default_value, s->default_len, NULL)) {
        SAY(say, "Module %s: setting '%s' has a default outside its own bounds "
                 "or length.",
            d->module, show(a, s->name, s->name_len));
        return 1;
      }
    }
  }
  return 0;
}

static int column_name_ok(const char * s, size_t n) {
  size_t i;
  if (n == 0 || n > GDEFCORE_RELATION_COLUMN_NAME_MAX || s[0] < 'a' || s[0] > 'z') {
    return 0;
  }
  for (i = 1; i < n; i++) {
    if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') ||
            s[i] == '_')) {
      return 0;
    }
  }
  return 1;
}

/* The longest type name (a machine name). */
enum { kTargetNameMax = 128 };

/* A member a hop's kind does not use. */
static int unused(const char * s, size_t n) {
  return s == NULL && n == 0;
}

static int used(const char * s, size_t n) {
  return s != NULL && n > 0 && memchr(s, '\0', n) == NULL;
}

int gdefcore_decl_path_check(const GDEFCORE_Module_Path * path,
    const char * module, size_t module_len, const char ** why) {
  size_t h;
  size_t w;
  size_t k;
  *why = NULL;
  if (path == NULL || path->size != sizeof *path ||
      !used(path->name, path->name_len) ||
      machine_check(path->name, path->name_len, module, module_len) != 0) {
    *why = "its name is not the module's `module.name`";
  } else if (!used(path->type, path->type_len) ||
             !gdefcore_ent_target_name_ok(path->type, path->type_len)) {
    *why = "it has no type to start from";
  } else if (path->nhops == 0 ||
             path->nhops > GDEFCORE_MODULE_PATH_HOPS_MAX ||
             path->hops == NULL) {
    *why = "it has no hops, or more than a path may";
  }
  for (h = 0; *why == NULL && h < path->nhops; h++) {
    const GDEFCORE_Module_Hop * hop = &path->hops[h];
    int plain;
    int no_relation;
    if (hop->size != sizeof *hop) {
      *why = "a hop is not a whole struct";
      break;
    }
    plain = unused(hop->type, hop->type_len);
    no_relation = unused(hop->relation, hop->relation_len) &&
                  unused(hop->near, hop->near_len) &&
                  unused(hop->far, hop->far_len) && hop->where_count == 0;
    if (hop->kind == GDEFCORE_HOP_FIELD) {
      if (!used(hop->field, hop->field_len) || !plain || !no_relation) {
        *why = "a field hop names a field and nothing else";
      }
    } else if (hop->kind == GDEFCORE_HOP_REVERSE) {
      if (!used(hop->field, hop->field_len) ||
          !used(hop->type, hop->type_len) || !no_relation ||
          !gdefcore_ent_target_name_ok(hop->type, hop->type_len)) {
        *why = "a reverse hop names a type and its field and nothing else";
      }
    } else if (hop->kind == GDEFCORE_HOP_RELATION) {
      if (!unused(hop->field, hop->field_len) || !plain ||
          !used(hop->relation, hop->relation_len) ||
          !used(hop->near, hop->near_len) || !used(hop->far, hop->far_len) ||
          hop->where_count > GDEFCORE_MODULE_HOP_VALUES_MAX ||
          (hop->where_count > 0 && hop->where == NULL)) {
        *why = "a relation hop names a relation, a near and a far column";
      }
      for (w = 0; *why == NULL && w < hop->where_count; w++) {
        const GDEFCORE_Module_Hop_Value * v = &hop->where[w];
        if (v->size != sizeof *v || !used(v->column, v->column_len) ||
            !used(v->value, v->value_len)) {
          *why = "a constant of a relation hop names a column and a value";
        }
        for (k = 0; *why == NULL && k < w; k++) {
          if (span_is(hop->where[k].column, hop->where[k].column_len,
                  v->column, v->column_len)) {
            *why = "a relation hop holds one column to two constants";
          }
        }
      }
    } else {
      *why = "a hop is of no kind";
    }
    if (*why == NULL && !unused(hop->condition, hop->condition_len) &&
        !used(hop->condition, hop->condition_len)) {
      *why = "a hop's condition is empty";
    }
  }
  return *why != NULL;
}

static int param_name_ok(const char * s, size_t n) {
  size_t i;
  if (s == NULL || n == 0 || n > 64) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') ||
            s[i] == '-' || s[i] == '_')) {
      return 0;
    }
  }
  return 1;
}

static int check_paths(const DeclRef * refs, size_t n, Say * say) {
  size_t m;
  size_t i;
  size_t k;
  size_t j;
  for (m = 0; m < n; m++) {
    const Decl * d = refs[m].decl;
    char a[kShow + 8];
    for (i = 0; i < d->npaths; i++) {
      const GDEFCORE_Module_Path * p = &d->paths[i].pub;
      const char * why = NULL;
      if (gdefcore_decl_path_check(p, d->module, d->module_len, &why) != 0) {
        SAY(say, "Module %s: named path '%s' is refused: %s.", d->module,
            show(a, p->name, p->name_len), why);
        return 1;
      }
    }
    for (i = 0; i < d->nfilters; i++) {
      const GDEFCORE_Module_Filter * f = &d->filters[i].pub;
      const char * why = NULL;
      if (f->name_len == 0 ||
          machine_check(f->name, f->name_len, d->module, d->module_len) != 0) {
        why = "its name is not the module's `module.name`";
      } else if (!gdefcore_ent_target_name_ok(f->type, f->type_len)) {
        why = "it has no type to filter";
      } else if (f->condition_len == 0) {
        why = "it has no condition";
      }
      for (k = 0; why == NULL && k < f->nparams; k++) {
        const GDEFCORE_Module_Filter_Param * q = &f->params[k];
        if (!param_name_ok(q->name, q->name_len)) {
          why = "a parameter's name is not one";
        } else if (q->type < GDEFSTOR_FIELD_TEXT ||
                   q->type >= GDEFSTOR_FIELD_GROUP || q->scale < 0 ||
                   (q->scale != 0 && q->type != GDEFSTOR_FIELD_DECIMAL)) {
          why = "a parameter is of no type a value may be";
        }
        for (j = 0; why == NULL && j < k; j++) {
          if (span_is(f->params[j].name, f->params[j].name_len, q->name,
                  q->name_len)) {
            why = "two parameters have one name";
          }
        }
      }
      if (why != NULL) {
        SAY(say, "Module %s: named filter '%s' is refused: %s.", d->module,
            show(a, f->name, f->name_len), why);
        return 1;
      }
    }
    if (d->path_provider != NULL && d->provider_resolved != kDeclResolved) {
      SAY(say,
          "Module %s: the path provider '%s' is not a service of the module "
          "of this version and size with both its functions.",
          d->module, show(a, d->path_provider, d->path_provider_len));
      return 1;
    }
  }
  return 0;
}

static int check_relations(const DeclRef * refs, size_t n, Say * say) {
  size_t m;
  size_t i;
  size_t c;
  size_t k;
  for (m = 0; m < n; m++) {
    const Decl * d = refs[m].decl;
    for (i = 0; i < d->nrelations; i++) {
      const GDEFCORE_Module_Declared_Relation * r = &d->relations[i].pub;
      char a[kShow + 8];
      int mc;
      if (r->name_len == 0) {
        SAY(say, "Module %s: a relation has an empty name.", d->module);
        return 1;
      }
      mc = machine_check(r->name, r->name_len, d->module, d->module_len);
      if (mc == 1) {
        SAY(say, "Module %s: relation '%s' is not named %s.<name>.", d->module,
            show(a, r->name, r->name_len), d->module);
        return 1;
      }
      if (mc == 2) {
        SAY(say,
            "Module %s: relation '%s' has a name over %d bytes or with a "
            "character outside a-z, 0-9, '.', '_' and '-'.",
            d->module, show(a, r->name, r->name_len),
            GDEFCORE_MODULE_DECL_NAME_MAX);
        return 1;
      }
      for (c = 0; c < r->ncolumns; c++) {
        const GDEFCORE_Module_Relation_Column * col = &r->columns[c];
        char b[kShow + 8];
        if (!column_name_ok(col->name, col->name_len)) {
          SAY(say,
              "Module %s: relation '%s' has a column named '%s', which is not "
              "1 to %d bytes of a-z, 0-9 and '_' starting with a letter.",
              d->module, show(a, r->name, r->name_len),
              show(b, col->name, col->name_len),
              GDEFCORE_RELATION_COLUMN_NAME_MAX);
          return 1;
        }
        for (k = 0; k < c; k++) {
          if (span_is(r->columns[k].name, r->columns[k].name_len, col->name,
                  col->name_len)) {
            SAY(say, "Module %s: relation '%s' has two columns named '%s'.",
                d->module, show(a, r->name, r->name_len),
                show(b, col->name, col->name_len));
            return 1;
          }
        }
        if (col->kind != GDEFCORE_RELATION_ENTITY &&
            col->kind != GDEFCORE_RELATION_TEXT &&
            col->kind != GDEFCORE_RELATION_INTEGER) {
          SAY(say,
              "Module %s: relation '%s' column '%s' is not an entity, a text "
              "or an integer.",
              d->module, show(a, r->name, r->name_len),
              show(b, col->name, col->name_len));
          return 1;
        }
        for (k = 0; k < col->target_count; k++) {
          size_t j;
          if (col->kind != GDEFCORE_RELATION_ENTITY) {
            SAY(say,
                "Module %s: relation '%s' column '%s' names a type, which only "
                "an entity column may.",
                d->module, show(a, r->name, r->name_len),
                show(b, col->name, col->name_len));
            return 1;
          }
          for (j = 0; j < k; j++) {
            if (span_is(col->targets[j], col->target_lens[j], col->targets[k],
                    col->target_lens[k])) {
              break;
            }
          }
          if (j < k || col->target_lens[k] == 0 ||
              col->target_lens[k] > kTargetNameMax ||
              !gdefcore_ent_target_name_ok(col->targets[k],
                  col->target_lens[k])) {
            SAY(say,
                "Module %s: relation '%s' column '%s' names a type that is "
                "not a type name, over %d bytes, never a target or named "
                "twice.",
                d->module, show(a, r->name, r->name_len),
                show(b, col->name, col->name_len), kTargetNameMax);
            return 1;
          }
        }
      }
    }
  }
  return 0;
}

static int check_vars(const DeclRef * refs, size_t n, Say * say) {
  size_t m;
  size_t i;
  for (m = 0; m < n; m++) {
    const Decl * d = refs[m].decl;
    for (i = 0; i < d->nvars; i++) {
      const DeclVar * v = &d->vars[i];
      const GDEFCORE_Module_Contributed * p = &v->pub;
      char a[kShow + 8];
      char b[kShow + 8];
      if (p->name_len == 0) {
        SAY(say, "Module %s: a template variable has an empty name.", d->module);
        return 1;
      }
      if (!variable_name_ok(p->name, p->name_len, d->module, d->module_len)) {
        SAY(say, "Module %s: template variable '%s' is not named %s.<name>, "
                 "letters, digits and underscore.",
            d->module, show(a, p->name, p->name_len), d->module);
        return 1;
      }
      if (!path_ok(p->kind, p->kind_len)) {
        SAY(say, "Module %s: template variable '%s' names a kind that is not a "
                 "dotted identifier.",
            d->module, show(a, p->name, p->name_len));
        return 1;
      }
      if (!span_is(p->type, p->type_len, "text", 4) &&
          !span_is(p->type, p->type_len, "markup", 6) &&
          !span_is(p->type, p->type_len, "number", 6) &&
          !span_is(p->type, p->type_len, "value", 5)) {
        SAY(say, "Module %s: template variable '%s' is not text, markup, "
                 "number or value.",
            d->module, show(a, p->name, p->name_len));
        return 1;
      }
      /* As gdefcore_module_contribute() refuses it. */
      if (span_is(p->type, p->type_len, "value", 5) &&
          span_is(p->kind, p->kind_len, "core.viewvalue", 14)) {
        SAY(say, "Module %s: template variable '%s' is a value variable, which "
                 "core.viewvalue does not take.",
            d->module, show(a, p->name, p->name_len));
        return 1;
      }
      if (p->description_len > kVarDescMax ||
          !text_ok(p->description, p->description_len, 1)) {
        SAY(say, "Module %s: template variable '%s' has a description over %d "
                 "bytes or not UTF-8 text.",
            d->module, show(a, p->name, p->name_len), kVarDescMax);
        return 1;
      }
      if (v->resolved != kDeclResolved) {
        SAY(say, "Module %s: template variable '%s' provider %s ('%s').",
            d->module, show(a, p->name, p->name_len), why_service(v->resolved),
            show(b, v->provider, v->provider_len));
        return 1;
      }
    }
  }
  return 0;
}

/* `blog_extra_card` for module blog-extra: the module, a hyphen spelled '_',
 * then '_' and at least one more character. */
static int type_name_under(const char * name, size_t n, const char * module,
    size_t mlen) {
  size_t i;
  if (n <= mlen + 1 || name[mlen] != '_') {
    return 0;
  }
  for (i = 0; i < mlen; i++) {
    if (name[i] != (module[i] == '-' ? '_' : module[i])) {
      return 0;
    }
  }
  return 1;
}

static int check_types(const DeclRef * refs, size_t n, Say * say) {
  size_t m;
  size_t i;
  for (m = 0; m < n; m++) {
    const Decl * d = refs[m].decl;
    for (i = 0; i < d->ntypes; i++) {
      const DeclType * t = &d->types[i];
      if (t->problem == kTypeNoDescriptor) {
        SAY(say, "Module %s: Tang type %zu has no descriptor.", d->module,
            t->index + 1);
        return 1;
      }
      if (t->problem == kTypeRefused) {
        SAY(say, "Module %s: Tang type %zu is refused by lang-tang: its "
                 "descriptor's size, its name (1 to %u letters, digits and "
                 "underscores), its slot or byte count, copy semantics, weak "
                 "slots or continuations.",
            d->module, t->index + 1, (unsigned)GLTANG_TYPE_NAME_MAX);
        return 1;
      }
      if (!type_name_under(t->name, t->pub.name_len, d->module,
              d->module_len)) {
        SAY(say, "Module %s: Tang type '%s' is not named %s_<name> (a hyphen "
                 "of the module spelled _).",
            d->module, t->name, d->module);
        return 1;
      }
      if (t->problem == kTypeNotShared) {
        SAY(say, "Module %s: Tang type '%s' is not thread_safe, and a page is "
                 "rendered on any thread.",
            d->module, t->name);
        return 1;
      }
      /* kTypeTwice is a duplicate, which duplicates() names. */
    }
  }
  return 0;
}

static int check_contributors(const DeclRef * refs, size_t n, Say * say) {
  size_t m;
  size_t i;
  for (m = 0; m < n; m++) {
    const Decl * d = refs[m].decl;
    for (i = 0; i < d->ncontributors; i++) {
      const DeclContributor * c = &d->contributors[i];
      const GDEFCORE_Module_Declared_Contributor * p = &c->pub;
      char a[kShow + 8];
      char b[kShow + 8];
      const char * why = NULL;
      int mc;
      if (p->name_len == 0) {
        SAY(say, "Module %s: a contributor has an empty name.", d->module);
        return 1;
      }
      mc = machine_check(p->name, p->name_len, d->module, d->module_len);
      if (mc == 1) {
        SAY(say, "Module %s: contributor '%s' is not named %s.<name>.", d->module,
            show(a, p->name, p->name_len), d->module);
        return 1;
      }
      if (mc == 2) {
        SAY(say,
            "Module %s: contributor '%s' has a name over %d bytes or with a "
            "character outside a-z, 0-9, '.', '_' and '-'.",
            d->module, show(a, p->name, p->name_len),
            GDEFCORE_MODULE_DECL_NAME_MAX);
        return 1;
      }
      if (!ident_ok(p->kind, p->kind_len, GDEFCORE_CONTRIBUTOR_KIND_MAX)) {
        SAY(say, "Module %s: contributor '%s' has a kind that is not 1 to %d "
                 "bytes of a-z, 0-9, '.', '_' and '-' starting with a letter.",
            d->module, show(a, p->name, p->name_len),
            GDEFCORE_CONTRIBUTOR_KIND_MAX);
        return 1;
      }
      if (!gdefcore_route_pattern_ok(p->path, p->path_len, &why)) {
        SAY(say, "Module %s: contributor '%s' has a pattern the route table "
                 "refuses: %s.",
            d->module, show(a, p->name, p->name_len),
            why == NULL ? "not a pattern" : why);
        return 1;
      }
      if (c->resolved != kDeclResolved) {
        SAY(say, "Module %s: contributor '%s' handler %s ('%s').", d->module,
            show(a, p->name, p->name_len), why_service(c->resolved),
            show(b, c->handler, c->handler_len));
        return 1;
      }
    }
  }
  return 0;
}

static int check_widgets(const DeclRef * refs, size_t n, Say * say) {
  size_t m;
  size_t i;
  for (m = 0; m < n; m++) {
    const Decl * d = refs[m].decl;
    for (i = 0; i < d->nwidgets; i++) {
      const DeclWidget * w = &d->widgets[i];
      const GDEFCORE_Module_Declared_Widget * p = &w->pub;
      char a[kShow + 8];
      char b[kShow + 8];
      int mc;
      if (p->name_len == 0) {
        SAY(say, "Module %s: a widget type has an empty name.", d->module);
        return 1;
      }
      mc = machine_check(p->name, p->name_len, d->module, d->module_len);
      if (mc == 1) {
        SAY(say, "Module %s: widget type '%s' is not named %s.<name>.",
            d->module, show(a, p->name, p->name_len), d->module);
        return 1;
      }
      if (mc == 2) {
        SAY(say,
            "Module %s: widget type '%s' has a name over %d bytes or with a "
            "character outside a-z, 0-9, '.', '_' and '-'.",
            d->module, show(a, p->name, p->name_len),
            GDEFCORE_MODULE_DECL_NAME_MAX);
        return 1;
      }
      if (!ident_ok(p->kind, p->kind_len, GDEFCORE_MODULE_DECL_NAME_MAX)) {
        SAY(say, "Module %s: widget type '%s' has a template kind that is not "
                 "a name of a-z, 0-9, '.', '_' and '-' starting with a letter.",
            d->module, show(a, p->name, p->name_len));
        return 1;
      }
      if (!ident_ok(p->template_name, p->template_len,
              GDEFCORE_MODULE_DECL_NAME_MAX)) {
        SAY(say, "Module %s: widget type '%s' has a default template that is "
                 "not a name of a-z, 0-9, '.', '_' and '-' starting with a "
                 "letter.",
            d->module, show(a, p->name, p->name_len));
        return 1;
      }
      if (p->permission_len > 0 &&
          (p->permission_len > GDEFCORE_MODULE_DECL_LABEL_MAX ||
              !text_ok(p->permission, p->permission_len, 0))) {
        SAY(say, "Module %s: widget type '%s' has a permission over %d bytes "
                 "or not UTF-8 text.",
            d->module, show(a, p->name, p->name_len),
            GDEFCORE_MODULE_DECL_LABEL_MAX);
        return 1;
      }
      if (p->description_len > kVarDescMax ||
          !text_ok(p->description, p->description_len, 1)) {
        SAY(say, "Module %s: widget type '%s' has a description over %d bytes "
                 "or not UTF-8 text.",
            d->module, show(a, p->name, p->name_len), kVarDescMax);
        return 1;
      }
      if (w->resolved != kDeclResolved) {
        SAY(say, "Module %s: widget type '%s' provider %s ('%s').", d->module,
            show(a, p->name, p->name_len), why_service(w->resolved),
            show(b, w->provider, w->provider_len));
        return 1;
      }
    }
  }
  return 0;
}

static int check_languages(const DeclRef * refs, size_t n, Say * say) {
  size_t m;
  size_t i;
  size_t j;
  for (m = 0; m < n; m++) {
    const Decl * d = refs[m].decl;
    for (i = 0; i < d->nlanguages; i++) {
      const DeclLanguage * l = &d->languages[i];
      const GDEFCORE_Language_Method * p = &l->pub;
      char a[kShow + 8];
      char b[kShow + 8];
      /* Those two prefixes are the kernel's and the host program's. */
      if (strcmp(d->module, "core") == 0 || strcmp(d->module, "host") == 0) {
        SAY(say, "Module %s: a module of that name declares no language method.",
            d->module);
        return 1;
      }
      if (p->name_len == 0 ||
          machine_check(p->name, p->name_len, d->module, d->module_len) != 0) {
        SAY(say, "Module %s: language method '%s' is not named %s.<name> in "
                 "a-z, 0-9, '.', '_' and '-'.",
            d->module, show(a, p->name, p->name_len), d->module);
        return 1;
      }
      for (j = 0; j < i; j++) {
        if (span_is(p->name, p->name_len, d->languages[j].pub.name,
                d->languages[j].pub.name_len)) {
          SAY(say, "Module %s: language method '%s' is declared twice.",
              d->module, show(a, p->name, p->name_len));
          return 1;
        }
      }
      if (p->label[0] == '\0' ||
          strlen(p->label) > GDEFCORE_MODULE_DECL_LABEL_MAX ||
          !text_ok(p->label, strlen(p->label), 0) ||
          strlen(p->description) > GDEFCORE_MODULE_DECL_TEXT_MAX ||
          !text_ok(p->description, strlen(p->description), 1)) {
        SAY(say, "Module %s: language method '%s' needs a label, and a label "
                 "and description that are UTF-8 text of no great length.",
            d->module, show(a, p->name, p->name_len));
        return 1;
      }
      if (l->resolved != kDeclResolved) {
        SAY(say, "Module %s: language method '%s' handler %s ('%s').",
            d->module, show(a, p->name, p->name_len), why_service(l->resolved),
            show(b, l->handler, l->handler_len));
        return 1;
      }
    }
  }
  return 0;
}

#define asset_name_ok gdefcore_asset_name_ok

static const char * const kImageTypes[] = {"image/png", "image/jpeg",
    "image/gif", "image/webp", "image/avif", "image/svg+xml", NULL};
static const char * const kFontTypes[] = {"font/woff2", "font/woff", NULL};

static int type_listed(const char * const * list, const char * t, size_t n) {
  size_t i;
  for (i = 0; list[i] != NULL; i++) {
    if (strlen(list[i]) == n && memcmp(list[i], t, n) == 0) {
      return 1;
    }
  }
  return 0;
}

static int check_regions(const DeclRef * refs, size_t n, Say * say) {
  size_t m;
  size_t i;
  size_t j;
  for (m = 0; m < n; m++) {
    const Decl * d = refs[m].decl;
    for (i = 0; i < d->nregions; i++) {
      const GDEFCORE_Module_Declared_Region * p = &d->regions[i].pub;
      char a[kShow + 8];
      if (!gdefcore_region_name_ok(p->name, p->name_len)) {
        SAY(say, "Module %s: region '%s' has a name that is not a region name (a-z first, then a-z, "
                 "0-9, '_' and '-', at most %d bytes).",
            d->module, show(a, p->name, p->name_len), GDEFCORE_REGION_NAME_MAX);
        return 1;
      }
      if (p->label_len == 0 || p->label_len > GDEFCORE_REGION_LABEL_MAX ||
          !text_ok(p->label, p->label_len, 0)) {
        SAY(say, "Module %s: region '%s' has a label that is not 1 to %d bytes of UTF-8 text with no "
                 "control character.",
            d->module, show(a, p->name, p->name_len), GDEFCORE_REGION_LABEL_MAX);
        return 1;
      }
      if (p->description_len > GDEFCORE_REGION_DESCRIPTION_MAX ||
          !text_ok(p->description, p->description_len, 0)) {
        SAY(say, "Module %s: region '%s' has a description that is not up to %d bytes of UTF-8 text "
                 "with no control character.",
            d->module, show(a, p->name, p->name_len), GDEFCORE_REGION_DESCRIPTION_MAX);
        return 1;
      }
      for (j = i + 1; j < d->nregions; j++) {
        const GDEFCORE_Module_Declared_Region * q = &d->regions[j].pub;
        if (q->name_len == p->name_len && memcmp(q->name, p->name, p->name_len) == 0) {
          SAY(say, "Module %s: region '%s' is described twice.", d->module,
              show(a, p->name, p->name_len));
          return 1;
        }
      }
    }
  }
  return 0;
}

static int check_assets(const DeclRef * refs, size_t n, Say * say) {
  size_t m;
  size_t i;
  size_t j;
  for (m = 0; m < n; m++) {
    const Decl * d = refs[m].decl;
    if (d->nassets > 0 && d->module_len == 4 && memcmp(d->module, "site", 4) == 0) {
      SAY(say, "Module site: the owner name 'site' is the site's own files, so "
               "a module of that name ships none.");
      return 1;
    }
    for (i = 0; i < d->nassets; i++) {
      const GDEFCORE_Module_Declared_Asset * p = &d->assets[i].pub;
      char a[kShow + 8];
      if (!asset_name_ok(p->name, p->name_len)) {
        SAY(say,
            "Module %s: asset '%s' has a name that is not 1 to %d bytes of "
            "a-z, 0-9, '.', '_' and '-', starting with a letter or digit, with "
            "no '..'.",
            d->module, show(a, p->name, p->name_len), GDEFCORE_ASSET_NAME_MAX);
        return 1;
      }
      switch (p->kind) {
      case GDEFCORE_ASSET_CSS:
      case GDEFCORE_ASSET_JS:
        if (d->assets[i].given_media_len != 0) {
          SAY(say, "Module %s: asset '%s' names a media type, which a "
                   "stylesheet or script takes from its kind.",
              d->module, show(a, p->name, p->name_len));
          return 1;
        }
        if (!text_ok((const char *)p->bytes, p->bytes_len, 2)) {
          SAY(say, "Module %s: asset '%s' is a stylesheet or script and is not "
                   "UTF-8 text.",
              d->module, show(a, p->name, p->name_len));
          return 1;
        }
        break;
      case GDEFCORE_ASSET_IMAGE:
        if (!type_listed(kImageTypes, p->media_type, p->media_type_len)) {
          SAY(say, "Module %s: asset '%s' is an image and names a media type "
                   "outside image/png, image/jpeg, image/gif, image/webp, "
                   "image/avif and image/svg+xml.",
              d->module, show(a, p->name, p->name_len));
          return 1;
        }
        break;
      case GDEFCORE_ASSET_FONT:
        if (!type_listed(kFontTypes, p->media_type, p->media_type_len)) {
          SAY(say, "Module %s: asset '%s' is a font and names a media type "
                   "outside font/woff2 and font/woff.",
              d->module, show(a, p->name, p->name_len));
          return 1;
        }
        break;
      default:
        SAY(say, "Module %s: asset '%s' has a kind that is not a stylesheet, "
                 "a script, an image or a font.",
            d->module, show(a, p->name, p->name_len));
        return 1;
      }
      for (j = i + 1; j < d->nassets; j++) {
        if (span_is(p->name, p->name_len, d->assets[j].pub.name,
                d->assets[j].pub.name_len)) {
          SAY(say, "Module %s: asset '%s' is declared twice.", d->module,
              show(a, p->name, p->name_len));
          return 1;
        }
      }
    }
  }
  return 0;
}

static size_t table_count(const Decl * d, int table) {
  switch (table) {
  case 0:
    return d->nroutes;
  case 1:
    return d->nlinks;
  case 2:
    return d->nsettings;
  case 3:
    return d->nvars;
  case 4:
    return d->nrelations;
  case 5:
    return d->ncontributors;
  case 7:
    return d->ntypes;
  case 8:
    return d->npaths;
  case 9:
    return d->nfilters;
  default:
    return d->nwidgets;
  }
}

/* Fill an Entry table; the caller sorts it. */
static Entry * collect(const GDEFCORE_Allocator * alloc, const DeclRef * refs,
    size_t n, int table, size_t * out_n) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  Entry * e;
  for (m = 0; m < n; m++) {
    total += table_count(refs[m].decl, table);
  }
  e = (Entry *)gcu_allocator_calloc(alloc, total == 0 ? 1 : total, sizeof *e);
  if (e == NULL) {
    return NULL;
  }
  for (m = 0; m < n; m++) {
    const Decl * d = refs[m].decl;
    size_t count = table_count(d, table);
    for (i = 0; i < count; i++) {
      e[at].mod = m;
      e[at].idx = i;
      e[at].kind = kEmpty;
      if (table == 0) {
        e[at].p = d->routes[i].pub.spec.machine;
        e[at].n = d->routes[i].pub.spec.machine_len;
      } else if (table == 1) {
        e[at].p = d->links[i].pub.name;
        e[at].n = d->links[i].pub.name_len;
      } else if (table == 2) {
        e[at].p = d->settings[i].pub.name;
        e[at].n = d->settings[i].pub.name_len;
      } else if (table == 3) {
        e[at].p = d->vars[i].pub.name;
        e[at].n = d->vars[i].pub.name_len;
        e[at].kind = d->vars[i].pub.kind;
        e[at].kind_n = d->vars[i].pub.kind_len;
      } else if (table == 4) {
        e[at].p = d->relations[i].pub.name;
        e[at].n = d->relations[i].pub.name_len;
      } else if (table == 5) {
        e[at].p = d->contributors[i].pub.name;
        e[at].n = d->contributors[i].pub.name_len;
      } else if (table == 8) {
        e[at].p = d->paths[i].pub.name;
        e[at].n = d->paths[i].pub.name_len;
      } else if (table == 9) {
        e[at].p = d->filters[i].pub.name;
        e[at].n = d->filters[i].pub.name_len;
      } else if (table == 7) {
        /* A name with its version: two versions of a name are two types. */
        e[at].p = d->types[i].name;
        e[at].n = d->types[i].pub.name_len;
        e[at].kind = d->types[i].version;
        e[at].kind_n = d->types[i].version_len;
      } else {
        e[at].p = d->widgets[i].pub.name;
        e[at].n = d->widgets[i].pub.name_len;
      }
      at += 1;
    }
  }
  if (at > 1) {
    qsort(e, at, sizeof *e, cmp_entry);
  }
  *out_n = at;
  return e;
}

int gdefcore_decl_validate(const DeclRef * refs, size_t n, int local,
    char * err, size_t cap) {
  const GDEFCORE_Allocator * alloc;
  Entry * routes = NULL;
  Entry * links = NULL;
  Entry * settings = NULL;
  Entry * vars = NULL;
  Entry * relations = NULL;
  Entry * contributors = NULL;
  Entry * widgets = NULL;
  Entry * types = NULL;
  Entry * paths = NULL;
  Entry * filters = NULL;
  size_t npaths = 0;
  size_t nfilters = 0;
  size_t ntypes = 0;
  size_t ncontributors = 0;
  size_t nwidgets = 0;
  size_t nroutes = 0;
  size_t nlinks = 0;
  size_t nsettings = 0;
  size_t nvars = 0;
  size_t nrelations = 0;
  Say say;
  GDEFCORE_Routes * scratch = NULL;
  int bad = 0;
  say.err = err;
  say.cap = cap;
  if (n == 0) {
    return 0;
  }
  alloc = refs[0].decl->alloc;
  routes = collect(alloc, refs, n, 0, &nroutes);
  links = collect(alloc, refs, n, 1, &nlinks);
  settings = collect(alloc, refs, n, 2, &nsettings);
  vars = collect(alloc, refs, n, 3, &nvars);
  relations = collect(alloc, refs, n, 4, &nrelations);
  contributors = collect(alloc, refs, n, 5, &ncontributors);
  widgets = collect(alloc, refs, n, 6, &nwidgets);
  types = collect(alloc, refs, n, 7, &ntypes);
  paths = collect(alloc, refs, n, 8, &npaths);
  filters = collect(alloc, refs, n, 9, &nfilters);
  if (routes == NULL || links == NULL || settings == NULL || vars == NULL ||
      relations == NULL || contributors == NULL || widgets == NULL ||
      types == NULL || paths == NULL || filters == NULL) {
    SAY(&say, "Out of memory while checking the declarations.");
    bad = 1;
    goto done;
  }
  /* Field checks first, so a malformed entry is named for what it is and a
   * duplicate is only reported among entries that are otherwise sound. */
  bad = check_routes(refs, n, routes, nroutes, local, &say) ||
        check_links(refs, n, routes, nroutes, links, nlinks, local, &say) ||
        check_settings(refs, n, &say) || check_vars(refs, n, &say) ||
        check_relations(refs, n, &say) || check_contributors(refs, n, &say) ||
        check_widgets(refs, n, &say) || check_assets(refs, n, &say) ||
        check_regions(refs, n, &say) || check_types(refs, n, &say) ||
        check_languages(refs, n, &say) || check_paths(refs, n, &say) ||
        duplicates(paths, npaths, refs, "named path", &say) ||
        duplicates(filters, nfilters, refs, "named filter", &say) ||
        duplicates(routes, nroutes, refs, "route", &say) ||
        duplicates(links, nlinks, refs, "menu link", &say) ||
        duplicates(settings, nsettings, refs, "setting", &say) ||
        duplicates(vars, nvars, refs, "template variable", &say) ||
        duplicates(relations, nrelations, refs, "relation", &say) ||
        duplicates(contributors, ncontributors, refs, "contributor", &say) ||
        duplicates(widgets, nwidgets, refs, "widget type", &say) ||
        duplicates(types, ntypes, refs, "Tang type", &say);
  if (bad) {
    goto done;
  }
  /* The routes as a route table would take them: patterns, titles, a second
   * default tab, a default tab that captures what its parent does not. The
   * table decides, so this cannot drift from what dispatch accepts. */
  if (nroutes > 0) {
    char * text = NULL;
    size_t text_n = 0;
    const GDEFCORE_Module_Declared_Route * failed = NULL;
    GDEFCORE_Result rc = gdefcore_routes_create(alloc, &scratch);
    if (rc != GDEFCORE_OK) {
      SAY(&say, "Out of memory while checking the routes.");
      bad = 1;
      goto done;
    }
    rc = gdefcore_decl_add_routes(alloc, refs, n, scratch, &text, &text_n,
        &failed, local);
    if (rc != GDEFCORE_OK) {
      char a[kShow + 8];
      char why[160];
      size_t k = 0;
      /* The table's first line, without the route's own path. */
      while (text != NULL && k < text_n && text[k] != '\n' && k < sizeof why - 1) {
        why[k] = (text[k] >= 0x20 && text[k] < 0x7f) ? text[k] : '?';
        k += 1;
      }
      why[k] = '\0';
      if (failed != NULL) {
        SAY(&say, "Module %s: route '%s' is refused as a route: %s.",
            failed->module,
            show(a, failed->spec.machine, failed->spec.machine_len),
            k > 0 ? why : "the route table refused it");
      } else {
        SAY(&say, "The routes are refused as a route table: %s.",
            k > 0 ? why : "out of memory");
      }
      gdefcore_routes_free(scratch, text);
      bad = 1;
      goto done;
    }
    gdefcore_routes_free(scratch, text);
  }
done:
  gdefcore_routes_destroy(scratch);
  gcu_allocator_free(alloc, routes);
  gcu_allocator_free(alloc, links);
  gcu_allocator_free(alloc, settings);
  gcu_allocator_free(alloc, vars);
  gcu_allocator_free(alloc, relations);
  gcu_allocator_free(alloc, contributors);
  gcu_allocator_free(alloc, widgets);
  gcu_allocator_free(alloc, types);
  gcu_allocator_free(alloc, paths);
  gcu_allocator_free(alloc, filters);
  return bad;
}

/* ---------------------------------------------------------- enumeration */

GDEFCORE_Result gdefcore_decl_routes(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Route *** out, size_t * count) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  const GDEFCORE_Module_Declared_Route ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    total += refs[m].decl->nroutes;
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (const GDEFCORE_Module_Declared_Route **)gcu_allocator_calloc(alloc,
      total, sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    for (i = 0; i < refs[m].decl->nroutes; i++) {
      items[at++] = &refs[m].decl->routes[i].pub;
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_links(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Link *** out, size_t * count) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  const GDEFCORE_Module_Declared_Link ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    total += refs[m].decl->nlinks;
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (const GDEFCORE_Module_Declared_Link **)gcu_allocator_calloc(alloc,
      total, sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    for (i = 0; i < refs[m].decl->nlinks; i++) {
      items[at++] = &refs[m].decl->links[i].pub;
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_settings(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Setting *** out, size_t * count) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  const GDEFCORE_Module_Declared_Setting ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    total += refs[m].decl->nsettings;
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (const GDEFCORE_Module_Declared_Setting **)gcu_allocator_calloc(alloc,
      total, sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    for (i = 0; i < refs[m].decl->nsettings; i++) {
      items[at++] = &refs[m].decl->settings[i].pub;
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_grants(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Grant *** out, size_t * count) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  const GDEFCORE_Module_Declared_Grant ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    total += refs[m].decl->ngrants;
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (const GDEFCORE_Module_Declared_Grant **)gcu_allocator_calloc(alloc,
      total, sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    for (i = 0; i < refs[m].decl->ngrants; i++) {
      items[at++] = &refs[m].decl->grants[i].pub;
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_callbacks(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Callback *** out, size_t * count) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  const GDEFCORE_Module_Declared_Callback ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    total += refs[m].decl->ncallbacks;
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (const GDEFCORE_Module_Declared_Callback **)gcu_allocator_calloc(
      alloc, total, sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    for (i = 0; i < refs[m].decl->ncallbacks; i++) {
      items[at++] = &refs[m].decl->callbacks[i].pub;
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_relations(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Relation *** out, size_t * count) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  const GDEFCORE_Module_Declared_Relation ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    total += refs[m].decl->nrelations;
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (const GDEFCORE_Module_Declared_Relation **)gcu_allocator_calloc(
      alloc, total, sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    for (i = 0; i < refs[m].decl->nrelations; i++) {
      items[at++] = &refs[m].decl->relations[i].pub;
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_paths(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n, const GDEFCORE_Module_Path *** out, size_t * count) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  const GDEFCORE_Module_Path ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    total += refs[m].decl->npaths;
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (const GDEFCORE_Module_Path **)gcu_allocator_calloc(alloc, total, sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    for (i = 0; i < refs[m].decl->npaths; i++) {
      items[at++] = &refs[m].decl->paths[i].pub;
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_filters(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n, const GDEFCORE_Module_Filter *** out, size_t * count) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  const GDEFCORE_Module_Filter ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    total += refs[m].decl->nfilters;
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (const GDEFCORE_Module_Filter **)gcu_allocator_calloc(alloc, total, sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    for (i = 0; i < refs[m].decl->nfilters; i++) {
      items[at++] = &refs[m].decl->filters[i].pub;
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_variables(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n, const GDEFCORE_Module_Contributed *** out,
    size_t * count) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  const GDEFCORE_Module_Contributed ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    total += refs[m].decl->nvars;
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (const GDEFCORE_Module_Contributed **)gcu_allocator_calloc(alloc,
      total, sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    for (i = 0; i < refs[m].decl->nvars; i++) {
      items[at++] = &refs[m].decl->vars[i].pub;
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_contributors(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Contributor *** out, size_t * count) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  const GDEFCORE_Module_Declared_Contributor ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    total += refs[m].decl->ncontributors;
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (const GDEFCORE_Module_Declared_Contributor **)gcu_allocator_calloc(
      alloc, total, sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    for (i = 0; i < refs[m].decl->ncontributors; i++) {
      items[at++] = &refs[m].decl->contributors[i].pub;
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_regions(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Region *** out, size_t * count) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  const GDEFCORE_Module_Declared_Region ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    total += refs[m].decl->nregions;
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (const GDEFCORE_Module_Declared_Region **)gcu_allocator_calloc(alloc, total, sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    for (i = 0; i < refs[m].decl->nregions; i++) {
      items[at++] = &refs[m].decl->regions[i].pub;
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_types(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Type *** out, size_t * count) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  const GDEFCORE_Module_Declared_Type ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    total += refs[m].decl->ntypes;
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (const GDEFCORE_Module_Declared_Type **)gcu_allocator_calloc(alloc,
      total, sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    for (i = 0; i < refs[m].decl->ntypes; i++) {
      items[at++] = &refs[m].decl->types[i].pub;
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_registries(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n, GLTANG_TypeRegistry *** out,
    size_t * count) {
  size_t m;
  size_t total = 0;
  size_t at = 0;
  GLTANG_TypeRegistry ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    if (refs[m].decl->registry != NULL && refs[m].decl->ntypes > 0) {
      total += 1;
    }
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (GLTANG_TypeRegistry **)gcu_allocator_calloc(alloc, total,
      sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    if (refs[m].decl->registry != NULL && refs[m].decl->ntypes > 0) {
      items[at++] = gltang_type_registry_retain(refs[m].decl->registry);
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_widgets(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Widget *** out, size_t * count) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  const GDEFCORE_Module_Declared_Widget ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    total += refs[m].decl->nwidgets;
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (const GDEFCORE_Module_Declared_Widget **)gcu_allocator_calloc(alloc,
      total, sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    for (i = 0; i < refs[m].decl->nwidgets; i++) {
      items[at++] = &refs[m].decl->widgets[i].pub;
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_assets(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n,
    const GDEFCORE_Module_Declared_Asset *** out, size_t * count) {
  size_t m;
  size_t i;
  size_t total = 0;
  size_t at = 0;
  const GDEFCORE_Module_Declared_Asset ** items;
  *out = NULL;
  *count = 0;
  for (m = 0; m < n; m++) {
    total += refs[m].decl->nassets;
  }
  if (total == 0) {
    return GDEFCORE_OK;
  }
  items = (const GDEFCORE_Module_Declared_Asset **)gcu_allocator_calloc(alloc,
      total, sizeof *items);
  if (items == NULL) {
    return GDEFCORE_ERR_OOM;
  }
  for (m = 0; m < n; m++) {
    for (i = 0; i < refs[m].decl->nassets; i++) {
      items[at++] = &refs[m].decl->assets[i].pub;
    }
  }
  *out = items;
  *count = total;
  return GDEFCORE_OK;
}

GDEFCORE_Result gdefcore_decl_add_contributors(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n, GDEFCORE_Routes * routes, char ** out_error,
    size_t * out_error_len,
    const GDEFCORE_Module_Declared_Contributor ** failed) {
  const GDEFCORE_Module_Declared_Contributor ** items = NULL;
  size_t count = 0;
  size_t i;
  GDEFCORE_Result rc;
  if (failed != NULL) {
    *failed = NULL;
  }
  rc = gdefcore_decl_contributors(alloc, refs, n, &items, &count);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  for (i = 0; i < count; i++) {
    GDEFCORE_Contributor_Spec spec;
    memset(&spec, 0, sizeof spec);
    spec.size = sizeof spec;
    spec.kind = items[i]->kind;
    spec.kind_len = items[i]->kind_len;
    spec.machine = items[i]->name;
    spec.machine_len = items[i]->name_len;
    spec.path = items[i]->path;
    spec.path_len = items[i]->path_len;
    spec.exact = items[i]->exact;
    spec.weight = items[i]->weight;
    spec.fn = items[i]->fn;
    spec.data = items[i]->data;
    rc = gdefcore_routes_add_contributor(routes, &spec, out_error,
        out_error_len);
    if (rc != GDEFCORE_OK) {
      if (failed != NULL) {
        *failed = items[i];
      }
      break;
    }
  }
  gcu_allocator_free(alloc, (void *)items);
  return rc;
}

/* ------------------------------------------------------------ add routes */

GDEFCORE_Result gdefcore_decl_add_routes(const GDEFCORE_Allocator * alloc,
    const DeclRef * refs, size_t n, GDEFCORE_Routes * routes, char ** out_error,
    size_t * out_error_len,
    const GDEFCORE_Module_Declared_Route ** failed, int local) {
  const GDEFCORE_Module_Declared_Route ** items = NULL;
  unsigned char * done;
  size_t count = 0;
  size_t left;
  size_t i;
  size_t j;
  GDEFCORE_Result rc;
  if (out_error != NULL) {
    *out_error = NULL;
  }
  if (out_error_len != NULL) {
    *out_error_len = 0;
  }
  if (failed != NULL) {
    *failed = NULL;
  }
  rc = gdefcore_decl_routes(alloc, refs, n, &items, &count);
  if (rc != GDEFCORE_OK || count == 0) {
    return rc;
  }
  done = (unsigned char *)gcu_allocator_calloc(alloc, count, 1);
  if (done == NULL) {
    gcu_allocator_free(alloc, (void *)items);
    return GDEFCORE_ERR_OOM;
  }
  left = count;
  if (local) {
    /* A tab whose parent is not here is another module's to answer for, and so
     * is a tab of that tab: count them as done until nothing more changes. */
    int changed = 1;
    while (changed) {
      changed = 0;
      for (i = 0; i < count; i++) {
        const GDEFCORE_Route_Spec * s = &items[i]->spec;
        int found = 0;
        if (done[i] || s->kind != GDEFCORE_ROUTE_TAB || s->parent_len == 0) {
          continue;
        }
        for (j = 0; j < count; j++) {
          if (done[j] == 0 && j != i &&
              span_is(items[j]->spec.machine, items[j]->spec.machine_len,
                  s->parent, s->parent_len)) {
            found = 1;
            break;
          }
        }
        if (!found) {
          done[i] = 2;
          left -= 1;
          changed = 1;
        }
      }
    }
  }
  while (left > 0) {
    size_t added = 0;
    for (i = 0; i < count; i++) {
      const GDEFCORE_Route_Spec * s;
      int wait = 0;
      if (done[i]) {
        continue;
      }
      s = &items[i]->spec;
      /* A tab waits for its parent when the parent is in this set. */
      if (s->kind == GDEFCORE_ROUTE_TAB) {
        for (j = 0; j < count; j++) {
          if (!done[j] && j != i &&
              span_is(items[j]->spec.machine, items[j]->spec.machine_len,
                  s->parent, s->parent_len)) {
            wait = 1;
            break;
          }
        }
      }
      if (wait) {
        continue;
      }
      rc = gdefcore_route_add_spec(routes, s, out_error, out_error_len);
      if (rc != GDEFCORE_OK) {
        if (failed != NULL) {
          *failed = items[i];
        }
        gcu_allocator_free(alloc, done);
        gcu_allocator_free(alloc, (void *)items);
        return rc;
      }
      done[i] = 1;
      left -= 1;
      added += 1;
    }
    if (added == 0) {
      /* Tabs that wait on each other: let the table say what is missing. */
      for (i = 0; i < count; i++) {
        if (!done[i]) {
          rc = gdefcore_route_add_spec(routes, &items[i]->spec, out_error,
              out_error_len);
          if (rc == GDEFCORE_OK) {
            rc = GDEFCORE_ERR_INVALID;
          }
          if (failed != NULL) {
            *failed = items[i];
          }
          gcu_allocator_free(alloc, done);
          gcu_allocator_free(alloc, (void *)items);
          return rc;
        }
      }
    }
  }
  gcu_allocator_free(alloc, done);
  gcu_allocator_free(alloc, (void *)items);
  return GDEFCORE_OK;
}
