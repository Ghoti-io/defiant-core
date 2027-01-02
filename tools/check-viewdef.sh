#!/bin/sh
#
# The view definition gate: a definition reaches nothing that is closed, keeps
# personal and governed values where they may be, treats a missing value as
# missing, and is checked at apply however it was written.
#
# Runs the view definition tests on the real tree, then plants each defect in a
# COPY of the source by an exact text edit and requires the named test to fail:
#
#   apply-check-skipped        StoredViews.AnApplyChecksAViewHoweverItWasWritten
#   type-change-unchecked      StoredViews.ATypeChangeThatWouldBreakAViewIsRefused
#   grant-accepts-path         Cond.PathsAndArgumentsAreOnlyAViews
#   closed-field-open          ViewDefs.ClosedTypesAndFieldsAreClosed
#   governed-field-filterable  ViewDefs.AGovernedFieldIsShownButNeverFilteredOrSorted
#   empty-argument-is-a-value  ViewDefs.ARequiredFilterWithoutAValueGivesNoRows
#   operator-table-wrong       ViewDefs.TheOperatorTableIsWhatADefinitionMayCompare
#
# `field.x` and `(path "x")` reach a field by one road, so the closed field is
# one plant and the test asks both ways.
#
# A run's access rules, against testViewdef_access:
#
#   node-without-where            a node kind reads records the reader may not
#   reverse-without-condition     a referring field is not asked of its records
#   match-without-condition       nor the field an account is found by
#   false-condition-omitted       a field readable on no record is shown
#   group-prefix-omitted          a group's own rule is not asked
#   rows-ceiling-dropped          an acting principal reads past its ceiling
#   callback-ceiling-dropped      so does a callback's grant
#   action-ceiling-dropped        so does an action
#   follow-not-published          an unpublished record is read through
#   unpublished-needs-checks-off  the rule does nothing while checks are on
#   unpublished-drops-the-rows    the rule drops the reader's grants with it
#   grant-read-in-language        a grant's condition reads a translation
#   unapplied-filter-unchecked    AD-11 skips a filter nobody applied
#   personal-refused-first        AD-11 comes after the personal refusal
#   governed-list-kept            a refused list is still listed
#   governed-reverse-accepted     a callback chooses which records are listed
#   relation-not-noted            a link's relation is no dependency
#
# Checks off, what a write is refused, and a restore:
#
#   value-rule-lifts-rows         a rule on a value lifts the row rules
#   checked-shares-unchecked      a checked use reads an unchecked node
#   callback-asked-unchecked      a guard is made where checks are off
#   publish-not-asked             a publish needs no permission for checks off
#   revert-not-asked              nor a revert
#   confirmation-line-dropped     nothing says what was turned off
#   size-check-skipped            a view over one query is saved
#   size-without-actions          the measure has no action tests
#   restore-not-held              a restored view runs with checks off
#
# What a result carries:
#
#   refused-id-yielded            a refused reference still gives its id
#   measure-without-ids           the measure has no id columns
#   definition-actions-dropped    a run asks only the caller's actions
#   refused-lock-needs-a-value    a cell under a refused record is locked only
#                                 when it had a value
#
# A view's draw, against testViewdraw and testViewdef_access: the value a
# template reads is inert, hides what is locked and has the reader's shape:
#
#   text-tagged-trusted           a string of the value is not escaped
#   key-tagged-trusted            nor a key
#   locked-value-drawn            a locked cell is drawn with its value
#   items-under-the-wrong-row     a list's items hang under another record
#   total-counts-the-items        `total` is what was kept, not what there is
#   empty-record-lacks-keys       a record that is not there has no cells
#   default-template-fallback     a template that is gone draws the default
#
# and a string or key made anywhere but through the one helper of each, which a
# check of the source finds (and is seen to find, on a copy with one more).
#
# Its render key and what goes into it:
#
#   state-change-not-counted      an unpublish does not count its type
#   joined-type-not-a-dependency  only the base's type is recorded
#   counters-read-late            a type's writes are counted after the query
#   epoch-read-late               the config epoch is read after the fetch
#   languages-not-keyed           the query's languages are left out
#   sort-not-keyed                nor the sort
#   definition-not-keyed          nor the definition
#   principal-mark-dropped        a definition that reads who asks keys nobody
#   truncated-cacheable           a page cut short is cached
#   template-removal-unchecked    a view is left without its template
#   rewrite-mark-left-out         a restored tenant repeats its keys
#   kit-keeps-its-epoch           the kit installs only where it was built
#
# A rename, what is refused for a browser form's sake, and the confirmation an
# editor shows:
#
#   rename-makes-a-new-view       a rename creates a second entity
#   rename-not-asked              a rename needs no permission to edit views
#   rename-judged-on-a-new-view   checks off is judged as for a new view
#   served-name-not-compared      a draft rename frees a name still served
#   value-cr-accepted             an argument's value holds a carriage return
#   constant-cr-accepted          so does a bound constant
#   cap-too-large-accepted        a list cap is stored and not read back
#   confirmation-without-views    the public confirmation omits the view lines
#
# And what else may not be served stale, or to another reader:
#
#   relation-rows-not-counted     a relation row's write moves no view's key
#   mark-not-in-view-key          a view's key ignores the mark it ran under
#   erasure-writes-no-mark        an erased subject's rows still answer a cache
#   reindex-writes-no-mark        so does a re-index
#   forgotten-principal-kept      a page is kept under a key naming nobody
#   module-op-excuses-removal     a module operation hides a template removal
#   kit-grants-a-site-type        the kit grants a type the site declared
#   refused-memory-unnoticed      a page drawn with a value it could not make
#
# A column's value template:
#
#   value-template-not-stored     the stored view forgets it
#   value-each-not-explained      two views differing in `each` explain alike
#   value-template-on-a-page      a page view takes one, and never runs it
#   value-each-on-a-single-value  a column with no items takes them one by one
#   value-removal-unchecked       a view is left without a column's template
#   value-of-any-kind             a column is written by a template of another
#   kit-without-value-kind        no template of the kind can be made
#   kit-without-a-value-template  a format a column could be given is gone
#
# The template's name is in the key twice over, the definition's explain text
# naming it too, so no one edit of where it is hashed can be seen.
#
# Usage: check-viewdef.sh <make> <build-dir> [make args]

set -u

. "$(dirname "$0")/plant-load.sh"
plant_setup "$@"

plant_control testViewdef 'ViewDefs.*'
plant_control testViewdef 'StoredViews.*'
plant_control testCondition 'Cond.PathsAndArgumentsAreOnlyAViews'
plant_control testViewdef 'UncheckedViews.*'
plant_control testViewdef 'LargeViews.*'
plant_control testViewdef 'Changeset.*'
plant_control testViewdef_access '*'
plant_control testRestore 'Restore.*View*'
plant_control testRestore 'Restore.ATenantTakenOnMemory*'
plant_control testViewdraw '*'
plant_control testSubject 'Subject.AChangeNoCounter*'
plant_control testRender 'Render.Kit*'

# The one function that makes a string, and the one that sets a key.
one_maker() {
  [ "$(grep -c 'gltang_value_string(' "$1")" = 1 ] &&
    [ "$(grep -c 'gltang_value_map_set(' "$1")" = 1 ]
}
D=src/render/viewdraw.c
if ! one_maker "$D"; then
  echo "FAIL: $D makes a string or a key outside its one helper" >&2
  exit 1
fi
for call in gltang_value_string gltang_value_map_set; do
  planted=$(mktemp)
  { cat "$D"; printf '  %s(b->d);\n' "$call"; } > "$planted"
  if one_maker "$planted"; then
    echo "FAIL: a second $call in $D is not seen" >&2
    rm -f "$planted"
    exit 1
  fi
  rm -f "$planted"
done

R=src/view/viewdef_resolve.c

plant apply-check-skipped src/entity/entity.c testViewdef \
  'StoredViews.AnApplyChecksAViewHoweverItWasWritten' \
  '  rc = gdefcore_viewdef_vet(changeset);' \
  '  rc = GDEFCORE_OK;'

plant type-change-unchecked src/view/viewdef.c testViewdef \
  'StoredViews.ATypeChangeThatWouldBreakAViewIsRefused' \
  '      rc = vet_stored(changeset, ids[i]);' \
  '      rc = GDEFCORE_OK;'

plant grant-accepts-path src/condition/condition.c testCondition \
  'Cond.PathsAndArgumentsAreOnlyAViews' \
  'set_error(out_error, first, kMsgViewOnly);
    return GDEFCORE_ERR_INVALID;' \
  'set_error(out_error, first, kMsgViewOnly);'

plant closed-field-open "$R" testViewdef \
  'ViewDefs.ClosedTypesAndFieldsAreClosed' \
  'return strcmp(field, "password") == 0 || strcmp(field, "epoch_id") == 0;' \
  'return 0;'

plant governed-field-filterable "$R" testViewdef \
  'ViewDefs.AGovernedFieldIsShownButNeverFilteredOrSorted' \
  '    out->governed = use->leaf.governed;' \
  '    out->governed = 0;'

plant empty-argument-is-a-value "$R" testViewdef \
  'ViewDefs.ARequiredFilterWithoutAValueGivesNoRows' \
  '    if (len == 0) {
      missing |= (uint32_t)1 << i;' \
  '    if (value == NULL) {
      missing |= (uint32_t)1 << i;'

Q=src/view/viewdef_query.c
F=src/view/viewdef_access.c
A=src/access/access.c
# A test that runs over both stores is named as gtest prints it, with the comma
# that follows its name; a plant runs the whole program.
PLANT_RUN_FILTER='*'
SWEEP='Stores/AccessRuns.EveryNodeKindIsTheOneAtATimeAnswer/0,'
HIDDEN='Stores/AccessRuns.AHiddenFieldIsAMissingOneInEveryUse/0,'

plant node-without-where "$Q" testViewdef_access "$SWEEP" \
  '      target->where = where;' \
  '      target->where =
          l->nodes[at].kind == GDEFSTOR_NESTED_LINK ? NULL : where;'

plant reverse-without-condition "$Q" testViewdef_access "$SWEEP" \
  '      reads(l, at, n->field, n->lift, &l->out->node_guards[at]);' \
  '      ;'

plant match-without-condition "$Q" testViewdef_access "$SWEEP" \
  '        reads(l, at, "principal", n->lift, &l->out->node_guards[at]);' \
  '        ;'

plant false-condition-omitted "$Q" testViewdef_access \
  'Stores/AccessRuns.WhatAReaderMayNotSeeIsEmptyOrAbsent/0,' \
  'f.state == GDEFCORE_VIEW_FIELD_NONE ||' \
  '0 ||'

plant group-prefix-omitted "$Q" testViewdef_access "$SWEEP" \
  "      if (i < len && path[i] != '.') {" \
  '      if (i < len) {'

plant rows-ceiling-dropped "$A" testViewdef_access "$SWEEP" \
  '  pair[1] = va->ev.has_ceiling
' \
  '  pair[1] = va->ev.has_ceiling && !(field_len == 0 && action_len == 4)
'

plant action-ceiling-dropped "$A" testViewdef_access "$SWEEP" \
  '  pair[1] = va->ev.has_ceiling
' \
  '  pair[1] = va->ev.has_ceiling && !(field_len == 0 && action_len == 6)
'

plant callback-ceiling-dropped "$F" testViewdef_access \
  'Stores/CallbackRuns.CallbacksDecideCellsListsAndActions/0,' \
  'guard->callback[t] && is_true(f, r, guard->ceiling_col)' \
  'guard->callback[t]'

plant follow-not-published "$Q" testViewdef_access "$SWEEP" \
  'if (at != 0 && !l->unpublished[at] &&' \
  'if (at != 0 && !l->unpublished[at] &&
          l->nodes[at].kind != GDEFSTOR_NESTED_FOLLOW &&'

plant unpublished-needs-checks-off "$Q" testViewdef_access \
  'Stores/AccessRuns.AWholeViewUncheckedKeepsPublication/0,' \
  'if (at != 0 && !l->unpublished[at] &&' \
  'if (at != 0 && !(l->unpublished[at] && l->unchecked[at]) &&'

plant unpublished-drops-the-rows "$Q" testViewdef_access \
  'Stores/AccessRuns.AnUnpublishedRuleKeepsTheReadersGrants/0,' \
  'if (l->access != NULL && !l->unchecked[at]) {' \
  'if (l->access != NULL && !l->unchecked[at] && !l->unpublished[at]) {'

plant stored-id-given "$Q" testViewdef_access \
  'Stores/AccessRuns.APersonalOrUntargetedReferenceIsNotGivenToACheckedReader/0,' \
  '(leaf->personal || leaf->target_count == 0);' \
  '0;'

plant governed-group-reverse "$R" testViewdef_access \
  'Stores/CallbackRuns.AListIsNotChosenByAFieldOfAGovernedGroup/0,' \
  '  if (governed_within(r, type, found->path)) {' \
  '  if (governed(r, type, found->path)) {'

plant grant-read-in-language "$A" testViewdef_access "$SWEEP" \
  '  gdefcore_plan_read_source(va->plan, 1);
  pair[0] = view_any(' \
  '  pair[0] = view_any('

plant unapplied-filter-unchecked "$R" testViewdef_access "$HIDDEN" \
  '      out->cond = condition(r, 0, o->base, f->condition, f->condition_len,
          what);' \
  '      r->using_ -= out->optional;
      out->cond = condition(r, 0, o->base, f->condition, f->condition_len,
          what);
      r->using_ += out->optional;'

plant personal-refused-first "$R" testViewdef_access "$HIDDEN" \
  '    has = 1;
    if (!unreadable(r, c->types[i], checked)) {' \
  '    has = !field_at(t, path)->personal;
    if (!unreadable(r, c->types[i], checked)) {'

plant governed-list-kept "$F" testViewdef_access \
  'Stores/CallbackRuns.CallbacksDecideCellsListsAndActions/0,' \
  'if (refused(f, in->parent, &f->q->node_guards[m], &locks) != NULL) {' \
  'if (refused(f, in->parent, &f->q->node_guards[m], &locks) != NULL && !m) {'

plant governed-reverse-accepted "$R" testViewdef_access \
  'Stores/CallbackRuns.AListIsNotChosenByAGovernedField/0,' \
  '  if (governed_within(r, type, found->path)) {
    refuse(r,' \
  '  if (governed_within(r, type, found->path) && !r) {
    refuse(r,'

plant relation-not-noted "$Q" testViewdef_access \
  'Stores/AccessRuns.TheRequestIsToldWhatTheRunRead/0,' \
  '    gdefcore_view_access_relation(l->access, n->field, strlen(n->field));' \
  '    ;'

plant value-rule-lifts-rows "$R" testViewdef_access \
  'Stores/AccessRuns.ARuleOnAValueLiftsThatFieldAndNotItsRecordsRules/0,' \
  '  r->out->unchecked = def->unchecked != 0;' \
  '  r->out->unchecked = def->unchecked != 0 || def->rule_count != 0;'

plant checked-shares-unchecked "$R" testViewdef_access \
  'Stores/AccessRuns.ARuleOnAPathShowsAndFiltersThatPathOnly/0,' \
  '        n->unchecked != want->unchecked ||
        n->unpublished != want->unpublished || n->lift != want->lift ||
' \
  ''

plant callback-asked-unchecked "$Q" testViewdef_access \
  'Stores/CallbackRuns.ACallbackIsNotAskedWhereChecksAreOff/0,' \
  '      if (i >= lift) {' \
  '      if (i >= lift && guards == NULL) {'

E=src/entity/entity.c
plant publish-not-asked "$E" testViewdef \
  'UncheckedViews.PublishRevertAndScheduleAreAskedAsASaveIs' \
  '    rc = gdefcore_ent_lookup(cat, op->id.p, &look);
    if (rc == GDEFCORE_OK && look.has_draft) {' \
  '    rc = gdefcore_ent_lookup(cat, op->id.p, &look);
    if (rc == GDEFCORE_OK && look.has_draft &&
        op->kind != GDEFCORE_OP_PUBLISH) {'

plant revert-not-asked "$E" testViewdef \
  'UncheckedViews.PublishRevertAndScheduleAreAskedAsASaveIs' \
  '    rc = gdefcore_ent_read_doc(cat, op->id.p, op->target_seq, 0, &doc);
    read = 1;' \
  '    ;'

plant confirmation-line-dropped "$E" testViewdef \
  'UncheckedViews.TheConfirmationNamesWhatIsUnchecked' \
  '      rc = gdefcore_viewdef_confirm(cs, confirm_line, &g);' \
  '      rc = GDEFCORE_OK;'

plant size-check-skipped "$E" testViewdef \
  'LargeViews.AViewOverOneQueryAloneIsNotSaved' \
  '    rc = gdefcore_viewdef_size_check(changeset, sizes, write);' \
  '    rc = GDEFCORE_OK;'

plant size-without-actions src/view/viewdef_apply.c testViewdef \
  'LargeViews.WhatIsSavedRunsWithEightActions' \
  '    q.action_count = VD_MAX_ACTIONS;' \
  '    q.action_count = 0;'

plant restore-not-held src/subject/subject.c testRestore \
  'Restore.ARestoredViewWithChecksOffIsHeldWithThemOn' \
  '      rc = gdefcore_viewdef_hold_unchecked(catalog, on_held_view, report);' \
  '      rc = GDEFCORE_OK;'

plant measured-without-callbacks "$Q" testViewdef_access \
  'Stores/CallbackRuns.AViewIsMeasuredAsARunIsBuilt/0,' \
  '  if (l.rc == GDEFCORE_OK && access == NULL && request->measure &&' \
  '  if (l.rc == GDEFCORE_OK && access == NULL && !request->measure &&'

plant enable-not-named src/view/viewdef_apply.c testViewdef_access \
  'Stores/CallbackRuns.AnEnableNamesTheStoredViewsItWouldStop/0,' \
  '    rc = confirm_enabled(changeset, line, ctx);' \
  '    (void)confirm_enabled;'

plant versions-kept-across-runs "$F" testViewdef_access \
  'CountedRuns.TheNextRunReadsTheVersionsAgain' \
  '  gdefcore_access_versions_drop(query->request);' \
  '  ;'

plant unpublish-asked-of-its-draft src/view/viewdef_apply.c testViewdef \
  'UncheckedViews.UnpublishingIsNeverRefusedForTheDraft' \
  '      op == GDEFCORE_TOUCH_UNPUBLISH ||' \
  ''

plant unpublish-hides-from-type-change src/view/viewdef_apply.c testViewdef \
  'LargeViews.ATypeChangeThatWouldMakeAViewTooLargeIsRefused' \
  '                   changeset->ops[k].kind != GDEFCORE_OP_UNPUBLISH &&' \
  ''

plant restore-loses-a-draft src/view/viewdef_apply.c testRestore \
  'Restore.AHeldViewKeepsItsDraftAndTheRestOfIt' \
  '  if (out_tree != NULL) {' \
  '  if (out_tree != NULL && *out != NULL) {'

plant refused-id-yielded "$F" testViewdef_access \
  'Stores/CarriedRuns.ARefusedReferenceLocksAllThatIsUnderIt/0,' \
  '    if (under_refused(f, row, node, list, &r->locked)) {
      continue;
    }' \
  '    (void)under_refused(f, row, node, list, &r->locked);'

plant measure-without-ids "$Q" testViewdef_access \
  'Stores/CallbackRuns.AViewIsMeasuredAsARunIsBuilt/0,' \
  '      asked_columns(l, i);' \
  '      if (!l->q->measure) {
        asked_columns(l, i);
      }'

plant definition-actions-dropped "$Q" testViewdef_access \
  'Stores/CarriedRuns.TheDefinitionsActionsAndTheCallersAreBothAsked/0,' \
  '        q.actions = actions;
        q.action_count = count;' \
  '        ;'

plant refused-lock-needs-a-value "$F" testViewdef_access \
  'Stores/CarriedRuns.ARefusedReferenceLocksAllThatIsUnderIt/0,' \
  '  if (under_refused(f, row, node, list, &locks)) {
    out->locked = locks;' \
  '  if (under_refused(f, row, node, list, &locks)) {
    out->locked = locks && value_at(f, row, column).value.type != 0;'

K=src/view/viewdef_query.c
DRAW='Stores/ViewDraw'

plant text-tagged-trusted "$D" testViewdraw "$DRAW.HostileTextIsInert/0," \
  'GLTANG_UNICODE_STRING_TYPE_HTML_ATTRIBUTE, &out));' \
  'GLTANG_UNICODE_STRING_TYPE_TRUSTED, &out));'

plant key-tagged-trusted "$D" testViewdraw "$DRAW.HostileTextIsInert/0," \
  'GLTANG_UNICODE_STRING_TYPE_HTML_ATTRIBUTE, value));' \
  'GLTANG_UNICODE_STRING_TYPE_TRUSTED, value));'

plant locked-value-drawn "$D" testViewdraw \
  "$DRAW.ALockedCellIsDrawnWithoutItsValue/0," \
  '  if (cell->locked) {
    set(b, map, "value", null_of(b));' \
  '  if (cell->locked && cell->value.type == 0) {
    set(b, map, "value", null_of(b));'

plant items-under-the-wrong-row "$D" testViewdef_access \
  'Stores/AccessRuns.ATemplateWalksWhatTheReaderReads/0,' \
  '    holder = stack[d - 1];' \
  '    holder = d == 1 ? 0 : stack[d - 1];'

plant total-counts-the-items "$D" testViewdraw \
  "$DRAW.CutListsEmptyPagesAndLanguages/0," \
  '    total = b->rows->rows[item].list_total;' \
  '    total++;'

plant empty-record-lacks-keys "$D" testViewdraw \
  "$DRAW.TheWalkerPrintsEveryNodeOfTheBlog/0," \
  '  keys_of(b, row, at, map);
  return map;' \
  '  if (id != NULL || node == NONE) {
    keys_of(b, row, at, map);
  }
  return map;'

plant default-template-fallback "$D" testViewdraw \
  "$DRAW.WhatCannotBeDrawnWritesNothing/0," \
  '      "core.viewresult", "view", value, fuel, &html, &len, &truncated);' \
  '      "core.viewresult", "view", value, fuel, &html, &len, &truncated);
  if (rc == GDEFCORE_ERR_INVALID) {
    rc = gdefcore_render_described(catalog, query->request, "view-table", 10,
        "core.viewresult", "view", value, fuel, &html, &len, &truncated);
  }'

plant state-change-not-counted "$E" testViewdraw \
  "$DRAW.EveryKindOfWriteCountsItsType/0," \
  '  if (changed && rc == GDEFCORE_OK) {' \
  '  if (changed && rc == GDEFCORE_OK && op->kind != GDEFCORE_OP_UNPUBLISH) {'

plant joined-type-not-a-dependency "$K" testViewdraw \
  "$DRAW.EveryNodesTypeIsADependency/0," \
  '    for (t = 0; t < out->query.nodes[i].target_count; t++) {
      const GDEFSTOR_NestedTarget * target' \
  '    for (t = 0; i == 0 && t < out->query.nodes[i].target_count; t++) {
      const GDEFSTOR_NestedTarget * target'

plantm counters-read-late testViewdraw \
  "$DRAW.TheCountersAreInTheKeyItself/0," \
  "$D" '#include "../entity/entity_view.h"' \
  '#include "../entity/entity_internal.h"' \
  "$D" '    put_number(&h, query->type_writes[i]);' \
  '    {
      char mark[1][GDEFCORE_PUBLIC_ID_LEN + 1];
      uint64_t late = 0;
      (void)gdefcore_ent_type_mark(query->type_names[i],
          strlen(query->type_names[i]), mark[0]);
      (void)gdefcore_ent_type_writes(catalog,
          (const char(*)[GDEFCORE_PUBLIC_ID_LEN + 1])mark, 1, &late);
      put_number(&h, late);
    }'

plant epoch-read-late "$D" testViewdraw \
  "$DRAW.AWriteDuringARunGivesAKeyNoLaterRequestHas/0," \
  '  put_number(&h, query->epoch);' \
  '  {
    uint64_t late = 0;
    (void)gdefcore_epoch(catalog, &late);
    put_number(&h, late);
  }'

plant languages-not-keyed "$D" testViewdraw \
  "$DRAW.EachInputOfARunChangesTheKey/0," \
  '  put_number(&h, query->language_count);
  for (i = 0; i < query->language_count; i++) {' \
  '  for (i = query->language_count; i < query->language_count; i++) {'

plant sort-not-keyed "$D" testViewdraw \
  "$DRAW.EachInputOfARunChangesTheKey/0," \
  '  put_name(&h, query->sort_name);' \
  '  ;'

plant definition-not-keyed "$D" testViewdraw \
  "$DRAW.EachMemberOfADefinitionChangesTheKey/0," \
  '  put_text(&h, explain, explain_len);' \
  '  ;'

plant principal-mark-dropped "$K" testViewdraw \
  "$DRAW.ADefinitionThatReadsThePrincipalOrTheTimeKeysThem/0," \
  '    gdefcore_request_mark_principal_dependent(q->request);' \
  '    ;'

plant truncated-cacheable "$D" testViewdraw \
  "$DRAW.LargePagesLimitsAndTruncation/0," \
  '    gdefcore_request_mark_uncacheable(query->request);
  }
  if (out_truncated' \
  '    ;
  }
  if (out_truncated'

plant template-removal-unchecked src/view/viewdef.c testViewdef \
  'TemplateViews.ATemplateAViewNamesIsNotTakenAway' \
  '    rc = gdefcore_viewdef_templates_lost(changeset, refuse_lost, changeset);' \
  '    rc = GDEFCORE_OK;'

plant rewrite-mark-left-out "$A" testRestore \
  'Restore.ATenantTakenOnMemoryComesBackThroughCoreOnEveryBackend' \
  "    if (rewritten[0] != '\\0') {" \
  '    if (0) {'

plant kit-keeps-its-epoch src/render/render.c testViewdraw \
  "$DRAW.AKitInstallsAtAnyConfigEpoch/0," \
  '  rc = gdefcore_changeset_rebase(cs);' \
  '  rc = GDEFCORE_OK;'

plant relation-rows-not-counted "$Q" testViewdraw \
  "$DRAW.RelationRowsAreADependency/0," \
  '  if (reads_relations(out)) {' \
  '  if (0 && reads_relations(out)) {'

plant mark-not-in-view-key "$D" testViewdraw \
  "$DRAW.ARewriteMarkChangesTheKey/0," \
  '  put_name(&h, query->rewrite_mark);' \
  '  ;'

S=src/subject/subject.c
plant erasure-writes-no-mark "$S" testSubject \
  'Subject.AChangeNoCounterSeesWritesARewriteMark' \
  '      rc = gdefcore_ent_rewrite_mark_put(write);
    }
  }
  if (rc == GDEFCORE_OK) {' \
  '      ;
    }
  }
  if (rc == GDEFCORE_OK) {'

plant reindex-writes-no-mark "$S" testSubject \
  'Subject.AChangeNoCounterSeesWritesARewriteMark' \
  '    /* Rows a filter reads were put and no entity was written. */
    if (rc == GDEFCORE_OK) {' \
  '    if (0) {'

plant forgotten-principal-kept src/render/fragment.c testViewdraw \
  "$DRAW.AKeyTakenBeforeTheDrawKeepsNoReadersPage/0," \
  '  if (key_forgot_the_principal(request, key, key_len)) {' \
  '  if (0 && key_forgot_the_principal(request, key, key_len)) {'

plant module-op-excuses-removal src/view/viewdef_apply.c testViewdef \
  'TemplateViews.AModuleOperationExcusesNoRemovalBesideIt' \
  '  if (changeset->views_held) {
    return GDEFCORE_OK;
  }
  for (i = 0; i < touched; i++) {' \
  '  if (changeset->views_held ||
      gdefcore_changeset_module_count(changeset) > 0) {
    return GDEFCORE_OK;
  }
  for (i = 0; i < touched; i++) {'

plant kit-grants-a-site-type src/render/render.c testRender \
  'Render.KitGrantsNothingOnASitePostItDidNotMake' \
  '  if (rc != GDEFCORE_OK || !made) {' \
  '  if (rc != GDEFCORE_OK) {'

plant refused-memory-unnoticed src/render/render_ctx.c testViewdraw \
  "$DRAW.MemoryRefusedInADrawIsNeverAPage/0," \
  '  if (block == NULL) {
    ctx->refused = 1;' \
  '  if (block == NULL) {
    ctx->refused = 0;'

# The table that tells an editor what a boolean may be compared with is not what
# a definition is accepted with.
plant operator-table-wrong src/view/viewdef.c testViewdef \
  'ViewDefs.TheOperatorTableIsWhatADefinitionMayCompare' \
  'static const char * const kOpsBool[] = {"=", "!=", "in", NULL};' \
  'static const char * const kOpsBool[] = {"=", "!=", NULL};'

T_RENAME='StoredViews.ARenameIsOneEntityAndNoNameIsTwiceCurrentOrPublished'
V=src/view/viewdef.c

plant rename-makes-a-new-view "$V" testViewdef "$T_RENAME" \
  '    /* Onto the entity the view is: its id, history and grants stay. */
    rc = save_view(changeset, def, tree, id);' \
  '    rc = gdefcore_entity_create(catalog, kType, sizeof kType - 1, id, NULL);
    if (rc == GDEFCORE_OK) {
      rc = save_view(changeset, def, tree, id);
    }'

plant rename-not-asked "$V" testViewdef "$T_RENAME" \
  '  /* A rename is asked what a save is, before either name is looked at. */
  if (changeset->request != NULL &&' \
  '  if (0 &&'

plant rename-judged-on-a-new-view "$V" testViewdef "$T_RENAME" \
  '    /* Judged on the view being renamed. */
    rc = unchecked_allowed(changeset, def, id);' \
  '    rc = unchecked_allowed(changeset, def, "");'

plant served-name-not-compared "$V" testViewdef "$T_RENAME" \
  '    if (how == kReplaced) {' \
  '    if (how != kUnwritten) {'

plant value-cr-accepted "$R" testViewdef 'ViewDefs.ACarriageReturnIsRefused' \
  "memchr(a->value, '\\r', a->value_len) != NULL) {" \
  'a->value == NULL) {'

plant constant-cr-accepted "$R" testViewdef 'ViewDefs.ACarriageReturnIsRefused' \
  "memchr(b->constant, '\\r', b->constant_len) != NULL) {" \
  'b->constant == NULL) {'

plant condition-cr-stored "$V" testViewdef \
  'StoredViews.AStoredDefinitionHoldsNoLineBreakAFormCannotGiveBack' \
  '    if (rc == GDEFCORE_OK && holds_return(def)) {' \
  '    if (0 && holds_return(def)) {'

plant empty-rename-unsaid "$V" testViewdef "$T_RENAME" \
  '  if (def->name_len == 0) {' \
  '  if (0) {'

plant cap-too-large-accepted "$R" testViewdef \
  'ViewDefs.AListCapPastWhatIsReadBackIsRefused' \
  '    if (l->cap > (uint64_t)INT64_MAX) {' \
  '    if (0) {'

plant confirmation-without-views src/entity/entity.c testViewdef \
  'Changeset.TheConfirmationIsWhatApplyAsks' \
  '  return confirm_text(changeset, out_text, out_len);' \
  '  {
    GDEFCORE_Result rc = confirm_text(changeset, out_text, out_len);
    char * at = rc == GDEFCORE_OK ? strstr(*out_text, "\nView ") : NULL;
    if (at != NULL) {
      *at = 0;
      *out_len = (size_t)(at - *out_text);
    }
    return rc;
  }'

plant value-template-not-stored "$V" testViewdef \
  'StoredViews.AValueTemplateIsStoredAndReadBack' \
  '    put(p, at, "template", def->fields[i].value_template,
        def->fields[i].value_template_len);' \
  ''

VALUEFORM='ViewDefs.AValueTemplateIsCheckedByItsFormAndItsColumn'
plant value-each-not-explained src/view/viewdef_explain.c testViewdef \
  "$VALUEFORM" \
  '      str(t, r->fields[i].value_each ? " each" : "");' \
  ''

plant value-template-on-a-page "$R" testViewdef "$VALUEFORM" \
  'def->format == GDEFCORE_VIEWDEF_PAGE) {
      refuse(r, "Path `%s`: only a CSV' \
  '0) {
      refuse(r, "Path `%s`: only a CSV'

plant value-each-on-a-single-value "$R" testViewdef "$VALUEFORM" \
  '    if (f->value_each && lists == 0) {' \
  '    if (0) {'

VALUEGONE='StoredViews.AValueTemplateCannotBeTakenFromAView'
plant value-removal-unchecked src/view/viewdef_apply.c testViewdef \
  "$VALUEGONE" \
  '    if (f->value_template_len > 0 && !named_before(def, i)) {' \
  '    if (0 && !named_before(def, i)) {'

plant value-of-any-kind src/view/viewdef_apply.c testViewdef "$VALUEGONE" \
  'return d != NULL && (value ? d->writes : d->draws);' \
  'return d != NULL && (value || d->draws);'

plant_control testTemplates 'Templates.BuiltInsAndContracts'
plant kit-without-value-kind src/render/render.c testTemplates \
  'Templates.BuiltInsAndContracts' \
  '    rc = ensure_kind(catalog, "core.viewvalue", "View value", kViewValueVars, 2,
        kViewValueFns, 4);' \
  '    (void)kViewValueVars;
    (void)kViewValueFns;'

plant kit-without-a-value-template src/render/render.c testTemplates \
  'Templates.BuiltInsAndContracts' \
  '        {"value-join", kValueJoinBody}, {"value-count", kValueCountBody}};' \
  '        {"value-count", kValueCountBody}};
    (void)kValueJoinBody;'

plant_finish
