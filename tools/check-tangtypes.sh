#!/bin/sh
#
# SPDX-License-Identifier: LGPL-3.0-only
# Copyright (C) 2026 Corey Pennycuff
# This file is part of Ghoti.io Defiant Core.
#
# The Tang-types gate: a module's own lang-tang types, declared in its
# manifest, reach the pages of a tenant that has it enabled, through `value`
# template variables, and render the same interpreted and compiled with no exit
# of their own; what is not a type the module may declare is refused at enable,
# by name; a value variable is lazy, null when its
# provider fails, and marks the request unless it is principal_free; and the
# template checker lets a call through an attribute only where the name holds
# a module's value at every binding.
#
# Runs the TangTypes tests on the real tree, then plants each defect in a COPY
# of the source by an exact text edit and requires the named test to fail:
#
#   types-not-attached              TangTypes.AModulesTypesRenderTheSameInterpretedAndCompiled
#   value-variable-not-bound        TangTypes.AModulesTypesRenderTheSameInterpretedAndCompiled
#   empty-manifest-drops-types      TangTypes.AnEnableRefusesATypeThatIsNotOneAndSaysWhich
#   refused-descriptor-kept         TangTypes.AnEnableRefusesATypeThatIsNotOneAndSaysWhich
#   name-not-under-module           TangTypes.AnEnableRefusesATypeThatIsNotOneAndSaysWhich
#   thread-safe-unchecked           TangTypes.AnEnableRefusesATypeThatIsNotOneAndSaysWhich
#   type-twice-across-modules       TangTypes.TwoModulesCannotDeclareOneType
#   failed-provider-not-null        TangTypes.AValueProviderThatFailsIsNull
#   value-never-marks-principal     TangTypes.AValueMarksTheRequestUnlessItIsPrincipalFree
#   reassigned-value-still-callable TangTypes.OnlyAModulesValueIsCalledThroughAnAttribute
#   parameter-callable              TangTypes.OnlyAModulesValueIsCalledThroughAnAttribute
#
# Every test has a control (the bank module renders; a well-formed module of
# the same shape enables; a principal_free value
# leaves the request alone; the accepted pages save), so a plant turning one
# red is a test seeing the defect, not a build failure.
#
# Usage: check-tangtypes.sh <make> <build-dir> [make args]

set -u

. "$(dirname "$0")/plant-load.sh"
plant_setup "$@"

plant_control testTangtypes 'TangTypes.*'

T_BOTH='TangTypes.AModulesTypesRenderTheSameInterpretedAndCompiled'
T_REFUSE='TangTypes.AnEnableRefusesATypeThatIsNotOneAndSaysWhich'
T_TWICE='TangTypes.TwoModulesCannotDeclareOneType'
T_NULL='TangTypes.AValueProviderThatFailsIsNull'
T_MARK='TangTypes.AValueMarksTheRequestUnlessItIsPrincipalFree'
T_CALL='TangTypes.OnlyAModulesValueIsCalledThroughAnAttribute'

plant_stale stale-object src/render/render_ctx.c testTangtypes "$T_BOTH" \
  '    GLTANG_Result attached = gltang_execution_attach_types(execution, types[i]);' \
  '    GLTANG_Result attached = types[i] != NULL ? GLTANG_OK : GLTANG_OK;'

# A render does not attach the enabled modules' registries: no instance of a
# module's type can be made, and every value is null.
plant types-not-attached src/render/render_ctx.c testTangtypes "$T_BOTH" \
  '    GLTANG_Result attached = gltang_execution_attach_types(execution, types[i]);' \
  '    GLTANG_Result attached = types[i] != NULL ? GLTANG_OK : GLTANG_OK;'

# A `value` variable is never bound to the library, so a page reads null.
# (Binding it as a scalar factory instead is no plant: that calls a NULL
# scalar provider, and a crash is not a test catching anything.)
plant value-variable-not-bound src/render/render.c testTangtypes "$T_BOTH" \
  '                  ? gltang_library_add_handle_factory(groups[g].lib, local,
                        value_factory, &adapters[used])' \
  '                  ? GLTANG_OK'

# The declarations of a manifest with nothing but types are not built, so its
# types are neither checked nor rendered (the drift this story found: the
# emptiness test did not count the new table).
plant empty-manifest-drops-types src/module/decl.c testTangtypes "$T_REFUSE" \
  '      man->nassets == 0 && man->nregions == 0 && man->ntypes == 0) {' \
  '      man->nassets == 0 && man->nregions == 0) {'

# A descriptor lang-tang refused is not reported.
plant refused-descriptor-kept src/module/decl.c testTangtypes "$T_REFUSE" \
  '      if (t->problem == kTypeRefused) {' \
  '      if (0) {'

# A type need not be named under its module.
plant name-not-under-module src/module/decl.c testTangtypes "$T_REFUSE" \
  '      if (!type_name_under(t->name, t->pub.name_len, d->module,
              d->module_len)) {' \
  '      if (0 && !type_name_under(t->name, t->pub.name_len, d->module,
              d->module_len)) {'

# A type whose header lacks the thread-safe flag is taken.
plant thread-safe-unchecked src/module/decl.c testTangtypes "$T_REFUSE" \
  '    if ((t.descriptor->header.flags & GRCORE_HOST_TYPE_THREAD_SAFE) == 0) {' \
  '    if (0 && (t.descriptor->header.flags & GRCORE_HOST_TYPE_THREAD_SAFE) == 0) {'

# Two enabled modules may declare one type.
plant type-twice-across-modules src/module/decl.c testTangtypes "$T_TWICE" \
  '        duplicates(types, ntypes, refs, "Tang type", &say);' \
  '        (types == NULL && ntypes > 0);'

# A provider's failure is ignored: the engine is told the value is there.
plant failed-provider-not-null src/render/render.c testTangtypes "$T_NULL" \
  '  return a->item->value_provider(a->request, a->item->user, call) ==
      GDEFCORE_OK;
}' \
  '  (void)a->item->value_provider(a->request, a->item->user, call);
  return true;
}'

# Reading a value never marks the request principal-dependent.
plant value-never-marks-principal src/render/render.c testTangtypes "$T_MARK" \
  'static bool value_factory(GLTANG_NativeCall * call, void * user) {
  Adapter * a = (Adapter *)user;
  if (!a->item->principal_free) {' \
  'static bool value_factory(GLTANG_NativeCall * call, void * user) {
  Adapter * a = (Adapter *)user;
  if (0 && !a->item->principal_free) {'

# A name bound to a value and then assigned still allows a call through it.
plant reassigned-value-still-callable src/template/template.c testTangtypes "$T_CALL" \
  '      scope_add(ctx, sc, id, strlen(id), NULL, 0, 0, 0);
      mark_plain(sc, id, strlen(id));
    } else {
      walk_push(w, WALK_COLLECT, sc, lhs);' \
  '      scope_add(ctx, sc, id, strlen(id), NULL, 0, 0, 0);
    } else {
      walk_push(w, WALK_COLLECT, sc, lhs);'

# A function parameter that shares a `use`'s name is callable.
plant parameter-callable src/template/template.c testTangtypes "$T_CALL" \
  '      mark_plain(fs, id, strlen(id));' \
  '      (void)fs;'

plant_finish
