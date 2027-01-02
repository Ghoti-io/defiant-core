#!/bin/sh
#
# SPDX-License-Identifier: LGPL-3.0-only
# Copyright (C) 2026 Corey Pennycuff
# This file is part of Ghoti.io Defiant Core.
#
# The view run gate: a run serves the published view, refuses and never cuts,
# gives one answer for everything a reader may not have, keeps no page it
# should not, and gives a personal value to nobody it should not.
#
# It first fails if a name of the removed view runner is back in the tree. Then it
# runs testViewrun and testViewexport on the real tree, then plants each defect in a COPY of the
# source by an exact text edit and requires the named test to fail:
#
#   budget-not-on-the-query       the site's budget never reaches the store
#   caller-raises-the-budget      a caller's budget replaces the site's
#   budget-of-none-passed-on      a caller who gives none gets no budget
#   over-budget-is-empty          the store's refusal is an empty success
#   added-budget-before-skipped   a host's budget is not asked before
#   added-budget-after-skipped    nor after
#   unpublished-read-as-current   an unpublished view is still served
#   not-found-says-why            one refusal differs from the others
#   limit-reason-replaced         a view too large says it is over budget
#   definition-cap-beats-callers  a caller cannot raise a list's cap
#   hit-records-no-subjects       a kept page loses its subjects
#   erasure-check-after-put-gone  an erased subject's page stays kept
#   put-under-the-first-key       the key taken before the draw keeps the page
#   subject-not-recorded          a page does not say whose values it holds
#   ciphertext-with-no-subjects   a catalog without keys is given ciphertext
#   bad-value-is-not-found        a value that does not open reads as a 404
#   key-forgets-the-subjects      a page drawn with keys serves one without
#   rows-not-wiped                plaintext stays in freed memory
#   erased-during-draw-kept       a person erased during the draw stays cached
#   export-gate-skipped           a file is written with no export grant
#   export-gate-skipped-with-checks-off  or with none where checks are off
#   export-gate-asked-type-blind  a grant on another type opens the export
#   export-predicate-left-off-the-base   rows not exportable leave
#   export-keeps-the-page-limit   a file holds one page
#   export-keeps-the-default-list-cap    a file's list is cut unsaid
#   formula-guard-misses-tab      a cell starting with a tab is not guarded
#   formula-guard-misses-lf       nor one starting with a line feed
#   formula-guard-misses-headers  a label is written raw
#   formula-guard-misses-inside-a-field  a formula after `;` is not guarded
#   json-less-than-unescaped      `<` is written raw
#   export-goes-the-cached-way    a file is kept in the cache
#   export-leaves-the-request-cacheable  or what is made around it is
#   two-json-columns-one-label    one key twice in an object
#   nav-carries-a-fixed-argument  a link holds a principal or fixed argument
#   base-path-left-out-of-the-key one path's page is served under another
#   given-values-left-out-of-the-key     or with another run's links
#   form-forgets-the-language     the form drops what a query language needs
#   delete-by-anybody             a view is deleted without the permission
#   apply-forgets-view-edit       nor does the apply ask for it
#   principal-argument-from-caller  a caller names the principal argument
#   cut-page-served               a page the template's budget stopped is given
#   bad-value-widens              a value that does not read leaves rows
#   bad-value-page-kept           or leaves the request cacheable
#   one-column-blank-line         an empty value alone is a blank line
#   widget-refusal-cacheable      the page around a refused widget is kept
#   widget-ignores-the-fuel       a widget's template has not the layout's budget
#   value-template-written-raw    a column that names a value template is
#                                 written as if it named none
#
# Usage: check-viewrun.sh <make> <build-dir> [make args]

set -u

. "$(dirname "$0")/plant-load.sh"
plant_setup "$@"

# One way to run a view: the removed runner, its header and its stored type do
# not come back. The names are split here so that this file does not match.
old_runner='gdefcore_view_''(run|stage)|core\.view''list|GDEFCORE_View_''Def|GDEFCORE_VIEW_''TYPE|defiant-core/view''\.h'
# CONTROL: the pattern finds what it is for.
if ! printf '%s\n' 'gdefcore_view_''run(' | grep -qE "$old_runner"; then
  printf '%s\n' "$(basename "$0"): the search for the old view runner finds nothing" >&2
  exit 1
fi
if hits=$(grep -rnE "$old_runner" include src tests tools); then
  printf '%s\n' "$hits" >&2
  printf '%s\n' "$(basename "$0"): the old view runner is named again" >&2
  exit 1
fi

plant_control testViewrun '*'

# Each plant runs the whole program: a name below carries the comma that ends it
# in a failure line, which no filter matches.
PLANT_RUN_FILTER='*'
R=src/view/viewrun.c
T=Backends/ViewRun
BUDGET="$T.OverTheRowBudgetIsRefusedAndNeverCut/0,"
ADDED="$T.AnAddedBudgetNeedsNoChangeToAView/0,"

plant budget-not-on-the-query "$R" testViewrun "$BUDGET" \
  '  query->query.row_budget = budget;' \
  ''

plant caller-raises-the-budget "$R" testViewrun "$BUDGET" \
  'options->row_budget != 0 && options->row_budget < budget' \
  'options->row_budget != 0'

plant budget-of-none-passed-on "$R" testViewrun "$BUDGET" \
  'options->row_budget != 0 && options->row_budget < budget' \
  'options->row_budget < budget'

plant over-budget-is-empty "$R" testViewrun "$BUDGET" \
  '      rc = refuse(out, GDEFCORE_VIEWRUN_OVER_BUDGET, kOverBudget);' \
  '      gdefcore_viewdef_query_free(query);
      return GDEFCORE_OK;'

plant added-budget-before-skipped "$R" testViewrun "$ADDED" \
  '  rc = host_budgets(catalog, request, def, 0, 0, out);' \
  ''

plant added-budget-after-skipped "$R" testViewrun "$ADDED" \
  '    rc = host_budgets(catalog, request, def, 1, fetched, out);' \
  '    (void)fetched;'

plant unpublished-read-as-current src/view/viewdef.c testViewrun \
  "$T.AnUnpublishedViewIsNotServed/0," \
  'return get_as(catalog, GDEFCORE_VIEW_PUBLISHED, name, name_len, out_def);' \
  'return get_as(catalog, GDEFCORE_VIEW_CURRENT, name, name_len, out_def);'

plant not-found-says-why "$R" testViewrun \
  "$T.EveryNotFoundIsTheSameAnswer/0," \
  '    return not_found(out);
  }
  if (rc == GDEFCORE_ERR_LIMIT) {
    return refuse(out, GDEFCORE_VIEWRUN_TOO_LARGE, why);' \
  '    return refuse(out, GDEFCORE_VIEWRUN_NOT_FOUND, "no such view here");
  }
  if (rc == GDEFCORE_ERR_LIMIT) {
    return refuse(out, GDEFCORE_VIEWRUN_TOO_LARGE, why);'

plant limit-reason-replaced "$R" testViewrun \
  "$T.AViewLargerThanOneQueryIsSaidToBeTooLarge/0," \
  'gdefcore_viewdef_limit_reason(catalog, def, &q));' \
  'kOverBudget);'

plant definition-cap-beats-callers src/view/viewdef_query.c testViewrun \
  "$T.ACallersCapOverridesTheDefinitions/0," \
  '    if (l->nodes[i].cap != 0) {' \
  '    if (l->nodes[i].cap == 0) {'

plant hit-records-no-subjects src/render/fragment.c testViewrun \
  "$T.AKeptPageRecordsItsSubjectsOnTheRequest/0," \
  'rc = gdefcore_request_record_subject(request, f->subjects[i],
          GDEFCORE_PUBLIC_ID_LEN);' \
  'rc = GDEFCORE_OK;'

plant erasure-check-after-put-gone "$R" testViewrun \
  "$T.APageNamingAnErasedSubjectIsNotKept/0," \
  '    drop_erased(catalog, request, cache);' \
  '    (void)drop_erased;'

plant put-under-the-first-key "$R" testViewrun \
  "$T.APageThatDependsOnWhoAsksIsKeptUnderTheKeyAfterTheDraw/0," \
  '  gdefcore_text_free(catalog, out->key);
  out->key = NULL;
  rc = gdefcore_viewdraw_key(catalog, query, &out->key, &out->key_len);
  if' \
  '  if'

A=src/view/viewdef_access.c
P=Backends/Personal

plant subject-not-recorded "$A" testViewrun \
  "$P.AValueIsOpenedOnlyForWhoMayReadIt/0," \
  'rc = gdefcore_request_record_subject(query->request, subject,
        subject_len);' \
  'rc = GDEFCORE_OK;'

plant ciphertext-with-no-subjects "$A" testViewrun \
  "$P.ACatalogWithoutSubjectsShowsNothingOfThem/0," \
  '        empty_cell(cell);' \
  '        cell->value.subject = NULL;
        cell->value.type = GDEFSTOR_FIELD_TEXT;
        (void)empty_cell;'

plant bad-value-is-not-found "$A" testViewrun \
  "$P.AValueThatDoesNotOpenFailsTheRun/0," \
  'return rc == GDEFCORE_ERR_INVALID ? GDEFCORE_ERR_CORRUPT : rc;' \
  'return rc;'

plant key-forgets-the-subjects src/render/viewdraw.c testViewrun \
  "$P.ACatalogWithoutSubjectsShowsNothingOfThem/0," \
  '  put_number(&h, query->opens != 0);' \
  ''

plant rows-not-wiped "$A" testViewrun \
  "$P.WhatWasDecryptedIsOverwrittenWhenItsRowsAreFreed/0," \
  'wiping = gcu_allocator_wiping_over(catalog->alloc);' \
  'wiping = *catalog->alloc;'

plant erased-during-draw-kept "$R" testViewrun \
  "$P.APersonErasedWhileThePageIsDrawnLeavesNothingKept/0," \
  '    drop_erased(catalog, request, cache);' \
  '    (void)drop_erased;'

# The file a CSV or JSON view writes.
Q=src/view/viewdef_query.c
W=src/view/viewexport.c
E=Backends/ViewExport
plant_control testViewexport '*'
DENIED="$E.WithoutTheGrantItIsAMissingViewWithChecksOnOrOff/0,"
GUARD="$E.EveryMatchIsWrittenOnceAndTheFormulaGuardHolds/0,"

plant export-gate-skipped "$Q" testViewexport "$DENIED" \
  'rc = GDEFCORE_ERR_INVALID; /* no export grant */' \
  ''

plant export-gate-skipped-with-checks-off "$Q" testViewexport "$DENIED" \
  'if (rc == GDEFCORE_OK && q.exporting && access != NULL) {' \
  'if (rc == GDEFCORE_OK && q.exporting && access != NULL && !def->unchecked) {'

plant export-gate-asked-type-blind "$Q" testViewexport \
  "$E.AGrantOnAnotherTypeIsNoGrant/0," \
  'if (rc == GDEFCORE_OK && may.held == gdefcore_plan_constant(plan, 0)) {' \
  'if (rc == GDEFCORE_OK &&
        !gdefcore_access_permits(catalog, q.request, kExport, 6)) {'

plant export-predicate-left-off-the-base "$Q" testViewexport \
  "$E.OnlyExportableRowsLeave/0," \
  'where = both(l, where, may.held);' \
  ''

plant export-keeps-the-page-limit "$Q" testViewexport "$GUARD" \
  'l.out->query.limit = request->exporting ? 0 : resolved->page_size;' \
  'l.out->query.limit = resolved->page_size;'

plant export-keeps-the-default-list-cap "$R" testViewexport \
  "$E.OnlyACapThatIsStatedCutsAList/0," \
  '    q.default_cap = budget;' \
  ''

plant formula-guard-misses-tab "$W" testViewexport "$GUARD" \
  "s[0] == '\t' ||" \
  ''

plant formula-guard-misses-lf "$W" testViewexport "$GUARD" \
  "s[0] == '\n' || s[0] == '\0';" \
  "s[0] == '\0';"

plant formula-guard-misses-headers "$W" testViewexport "$GUARD" \
  'csv_field(&w, name, strlen(name), fields == 1);' \
  'put(&w, &w.out, name);'

plant formula-guard-misses-inside-a-field "$W" testViewexport "$GUARD" \
  'if (breaks(s[i]) && guarded_after_break(s + i + 1, n - i - 1)) {' \
  'if (breaks(s[i]) && guarded_after_break(s, 0)) {'

plant json-less-than-unescaped "$W" testViewexport \
  "$E.AJsonFileEscapesWhatAPageCouldRead/0," \
  "c == '<' || " \
  ''

plant export-goes-the-cached-way "$R" testViewexport "$E.AFileIsNeverCached/0," \
  '    if (query->exporting) {' \
  '    if (query->exporting && options->cache == NULL) {'

plant export-leaves-the-request-cacheable "$R" testViewexport \
  "$E.AFileIsNeverCached/0," \
  '  gdefcore_request_mark_uncacheable(query->request);' \
  ''

plant two-json-columns-one-label src/view/viewdef_resolve.c testViewexport \
  "$E.TheFormatIsStoredAndTwoJsonColumnsNeedTwoLabels/0," \
  '    unique_headings(r);' \
  '    (void)unique_headings;'

# The controls of a page, and deleting a view.
D=src/render/viewdraw.c
# One way to run a view: the removed runner, its header and its stored type do
# not come back. The names are split here so that this file does not match.
old_runner='gdefcore_view_''(run|stage)|core\.view''list|GDEFCORE_View_''Def|GDEFCORE_VIEW_''TYPE|defiant-core/view''\.h'
# CONTROL: the pattern finds what it is for.
if ! printf '%s\n' 'gdefcore_view_''run(' | grep -qE "$old_runner"; then
  printf '%s\n' "$(basename "$0"): the search for the old view runner finds nothing" >&2
  exit 1
fi
if hits=$(grep -rnE "$old_runner" include src tests tools); then
  printf '%s\n' "$hits" >&2
  printf '%s\n' "$(basename "$0"): the old view runner is named again" >&2
  exit 1
fi

plant_control testViewrun '*'

plant nav-carries-a-fixed-argument "$D" testViewrun \
  "$T.ControlsCarryOnlyWhatTheVisitorMayGive/0," \
  'return visitors(q->view, i) && (q->given >> i & 1u) != 0 &&' \
  'return (q->given >> i & 1u) != 0 &&'

plant base-path-left-out-of-the-key "$D" testViewrun \
  "$T.TheBasePathAndWhichValuesWereGivenKeyAKeptPage/0," \
  '  put_text(&h, query->base_path, query->base_path_len);' \
  ''

plant given-values-left-out-of-the-key "$D" testViewrun \
  "$T.TheBasePathAndWhichValuesWereGivenKeyAKeptPage/0," \
  '    put_number(&h, query->given);' \
  ''

plant form-forgets-the-language "$D" testViewrun \
  "$T.ControlsKeepTheVisitorsLanguage/0," \
  'named(b, hidden, query, unescaped(query, name_len), value,
        unescaped(value, value_len));' \
  '(void)name_len;
    (void)value_len;
    (void)value;
    (void)hidden;
    (void)unescaped;'

plant delete-by-anybody src/view/viewdef.c testViewrun \
  "$T.ADeletedViewIsNotServedAndOnlyAnEditorDeletesIt/0," \
  '  /* Who asks is decided before whether there is such a view. */
  if (changeset->request != NULL &&' \
  '  /* Who asks is decided before whether there is such a view. */
  if (changeset->request == NULL &&'

plant apply-forgets-view-edit src/view/viewdef.c testViewrun \
  "$T.ADeletedViewIsNotServedAndOnlyAnEditorDeletesIt/0," \
  '    if (!gdefcore_view_may_edit(gdefcore_changeset_catalog(changeset),
            request)) {' \
  '    if (0) {'

plant principal-argument-from-caller src/view/viewdef_resolve.c testViewrun \
  "$T.ThePrincipalArgumentIsTheRequestsOwnAndAnonymousIsNoRows/0," \
  '    if (a->source == GDEFCORE_VIEW_SOURCE_PRINCIPAL) {
      value = principal;' \
  '    if (a->source == GDEFCORE_VIEW_SOURCE_PRINCIPAL && count == 0) {
      value = principal;'

plant cut-page-served "$R" testViewrun \
  "$T.APageItsTemplateCannotFinishIsRefusedAndNotKept/0," \
  '  if (cut) {' \
  '  if (cut && out == NULL) {'

BADVALUE="$T.AValueThatIsNotTheArgumentsKindIsSaidAndGivesNoRow/0,"

plant bad-value-widens src/view/viewdef_resolve.c testViewrun "$BADVALUE" \
  '    out->no_rows = 1;
    return GDEFCORE_ERR_INVALID;' \
  '    return GDEFCORE_ERR_INVALID;'

plant bad-value-page-kept "$R" testViewrun "$BADVALUE" \
  '      if (query->bad_arg != 0) {
        gdefcore_request_mark_uncacheable(request);' \
  '      if (query->bad_arg == SIZE_MAX) {
        gdefcore_request_mark_uncacheable(request);'

plant one-column-blank-line src/view/viewexport.c testViewexport \
  "Backends/ViewExport.AnEmptyValueAloneOnItsRowIsStillARow/0," \
  'int quote = formula || (alone && n == 0);' \
  'int quote = formula || (alone && n == SIZE_MAX);'

plant value-template-written-raw src/view/viewexport.c testViewexport \
  "Backends/ViewExport.AColumnWithAValueTemplateIsNotWrittenWithoutIt/0," \
  '      return GDEFCORE_ERR_UNSUPPORTED;' \
  '      break;'

# The view as a layout widget.
plant_control testLayout 'Layouts.AViewPlacedInARegion*'
WIDGET="Layouts.AViewPlacedInARegionIsDrawnForWhoMaySeeItsRowsAndForNoOneElse"

plant widget-refusal-cacheable src/render/render.c testLayout "$WIDGET" \
  '    gdefcore_request_mark_uncacheable(request);
    if (refusal == GDEFCORE_VIEWRUN_OVER_BUDGET ||' \
  '    if (refusal == GDEFCORE_VIEWRUN_OVER_BUDGET ||'

plant widget-ignores-the-fuel src/render/render.c testLayout "$WIDGET" \
  '  options.fuel = fuel;' \
  '  (void)fuel;'

plant_finish
