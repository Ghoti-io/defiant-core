#!/bin/sh
#
# SPDX-License-Identifier: LGPL-3.0-only
# Copyright (C) 2026 Corey Pennycuff
# This file is part of Ghoti.io Defiant Core.
#
# The view run gate: a run serves the published view, refuses and never cuts,
# gives one answer for everything a reader may not have, keeps no page it
# should not, and gives a personal value to nobody it should not; and a value
# template writes plain text, reads only what the reader may, and stops the run
# whole when it cannot.
#
# It first fails if a name of the removed view runner is back in the tree. Then it
# runs testViewrun, testViewexport and testViewvalue on the real tree, then plants each defect in a COPY of the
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
#   value-past-csv-field          a template's text goes into a CSV file
#                                 unguarded and unquoted
#   value-past-json-string        and into a JSON file unescaped
#   value-missing-written-raw     a column whose template is gone is written
#                                 as if it named none
#   value-refusal-with-a-body     a refused file still has a body
#   value-html-encoded            a value template's text is encoded for HTML
#   value-percent-raw             a percent segment is written raw
#   value-data-trimmed            white space is taken off data
#   value-newline-kept            a template's own last line break is a value's
#   value-list-first-item         a list's template is given its first item
#   value-each-joined             `value_each` is one call for the whole list
#   value-row-of-previous         `row` is the call before's
#   value-locked-given            a locked cell's value is in cell.values
#   value-error-ignored           an error is a blank or partial cell
#   value-dropped-ignored         so is one the error list had no room for
#   value-scope-limit-empty       a call its budget stopped writes nothing
#   value-total-unbounded         the run's fuel grows past what it was given
#   value-result-unbounded        a result has no size
#   value-file-unbounded          nor has a file's templated text
#   value-goes-on-after-failure   cells are still called after a failure
#   value-disabled-module-blank   a name no longer contributed prints nothing
#   value-provider-blank          so does a contribution that fails
#   value-total-of-shown          `total` counts what the cap left
#   value-missing-left-out        a template that is gone leaves its column
#   value-items-refused-not-locked  a list of refused values says nothing is
#   value-encoder-copy-kept       a copy of a value is freed as it is
#   value-case-copy-kept          so is the one upper() and lower() make
#   value-answered-as-a-string    the engine keeps an unwiped copy of an answer
#   value-run-buffers-kept        or the run's own buffers
#   value-ceiling-ignored         the run's fuel has no ceiling
#   value-memory-unbounded        a column's context has no memory budget
#   value-kind-takes-a-value-variable  a file's provider is asked per cell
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

TF="$E.ATemplateChangesOneColumnAndItsResultStaysInert/0,"
TW="$E.AFailingTemplateWritesNothing/0,"

plant value-template-written-raw "$W" testViewexport "$TF" \
  'return shown->value_template != NULL && shown->value_template[0] != '"'"'\0'"'"';' \
  'return shown == NULL;'

plant value-past-csv-field "$W" testViewexport "$TF" \
  '      csv_field(w, p, n, alone);' \
  '      add(w, &w->out, p, n);
      (void)alone;'

plant value-past-json-string "$W" testViewexport "$TF" \
  '      json_string(w, p, n);
    } else {
      csv_field(w, p, n, alone);' \
  '      add(w, &w->out, p, n);
    } else {
      csv_field(w, p, n, alone);'

plant value-missing-written-raw "$W" testViewexport "$TW" \
  '  if (rc != GDEFCORE_OK) {
    return rc;
  }
  memset(&w, 0, sizeof w);' \
  '  if (rc != GDEFCORE_OK && failure->why != VD_VALUE_MISSING) {
    return rc;
  }
  failure->why = VD_VALUE_OK;
  memset(&w, 0, sizeof w);'

plant value-refusal-with-a-body "$R" testViewexport "$TW" \
  '    return template_failed(query, failure.field, out);' \
  '    (void)template_failed(query, failure.field, out);
    return gdefcore_text_dup(catalog, "title\r\n", 7, &out->body);'

# The value templates of a file view.
V=src/render/viewvalue.c
plant_control testViewvalue '*'
VT=Backends/ViewValue

plant value-html-encoded "$V" testViewvalue "$VT.TheResultIsPlainText/0," \
  '  if (type != GLTANG_UNICODE_STRING_TYPE_PERCENT &&
      type != GLTANG_UNICODE_STRING_TYPE_JAVASCRIPT) {' \
  '  if (type == GLTANG_UNICODE_STRING_TYPE_TRUSTED) {'

plant value-percent-raw "$V" testViewvalue \
  "$VT.APercentSegmentIsEncodedAsTheEngineEncodesIt/0," \
  '  if (type != GLTANG_UNICODE_STRING_TYPE_PERCENT &&
      type != GLTANG_UNICODE_STRING_TYPE_JAVASCRIPT) {' \
  '  if (type != GLTANG_UNICODE_STRING_TYPE_PERCENT ||
      type != GLTANG_UNICODE_STRING_TYPE_JAVASCRIPT) {'

plant value-data-trimmed "$V" testViewvalue \
  "$VT.OnlyTheTemplatesOwnWhiteSpaceIsDropped/0," \
  '  while (first < last &&
         r->segments[first].type == GLTANG_UNICODE_STRING_TYPE_TRUSTED) {' \
  '  while (first < last) {'

plant value-newline-kept "$V" testViewvalue \
  "$VT.OnlyTheTemplatesOwnWhiteSpaceIsDropped/0," \
  'r->segments[last - 1].type == GLTANG_UNICODE_STRING_TYPE_TRUSTED) {' \
  'r->segments[last - 1].type == GLTANG_UNICODE_STRING_TYPE_PERCENT) {'

plant value-list-first-item "$V" testViewvalue \
  "$VT.AWholeListIsOneCall/0," \
  '      ask.nitems = c->nitems - start;' \
  '      ask.nitems = c->nitems > start ? 1 : 0;'

plant value-each-joined "$V" testViewvalue \
  "$VT.EachItemIsACallAndAnEmptyListIsNone/0," \
  'const int each = list != 0 && shown->value_each;' \
  'const int each = list != 0 && shown->value_each && c->ncalls > 0;'

plant value-row-of-previous "$V" testViewvalue \
  "$VT.RowIsTheRowTheValueIsIn/0," \
  'gdefcore_viewdraw_row_build(r->build, r->ask->row, out);' \
  'gdefcore_viewdraw_row_build(r->build,
      r->next > 1 ? r->column->calls[r->next - 2].row : r->ask->row, out);'

plant value-locked-given src/render/viewdraw.c testViewvalue \
  "$VT.ALockedCellsValueIsNotGiven/0," \
  '  if (cell->locked) {
    set(b, map, "value", null_of(b));' \
  '  if (cell->locked && b->q == NULL) {
    set(b, map, "value", null_of(b));'

plant value-error-ignored "$V" testViewvalue \
  "$VT.AnErrorFailsTheRunAndNothingMoreIsCalled/0," \
  'for (i = 0; i < gltang_execution_error_count(r->execution); i++) {' \
  'for (i = SIZE_MAX / 2; i < gltang_execution_error_count(r->execution); i++) {'

plant value-dropped-ignored "$V" testViewvalue \
  "$VT.AnErrorPastTheListsCapFailsToo/0," \
  'if (gltang_execution_errors_dropped(r->execution) > 0) {' \
  'if (gltang_execution_errors_dropped(r->execution) > UINT32_MAX) {'

plant value-scope-limit-empty "$V" testViewvalue \
  "$VT.ALoopPassesACallsBudget/0," \
  '    if (entry.how == GLTANG_ERROR_HOW_SCOPE_LIMIT ||' \
  '    if (entry.how == GLTANG_ERROR_HOW_SCOPE_LIMIT) {
      continue;
    }
    if (entry.how == GLTANG_ERROR_HOW_SCOPE_LIMIT ||'

plant value-total-unbounded "$V" testViewvalue \
  "$VT.TheRunHasABudgetOverAllItsCalls/0," \
  'r->fuel = run_fuel > ceiling ? ceiling : run_fuel;' \
  'r->fuel = run_fuel > 0 ? ceiling : run_fuel;'

plant value-result-unbounded src/render/viewvalue.h testViewvalue \
  "$VT.AResultHasASizeAndSoHasAFile/0," \
  '#define VD_VALUE_RESULT_MAX ((size_t)1 << 20)' \
  '#define VD_VALUE_RESULT_MAX ((size_t)1 << 30)'

plant value-file-unbounded src/render/viewvalue.h testViewvalue \
  "$VT.AFilesTemplatedTextHasASize/0," \
  '#define VD_VALUE_FILE_MAX ((size_t)64 << 20)' \
  '#define VD_VALUE_FILE_MAX ((size_t)1 << 30)'

plant value-goes-on-after-failure "$V" testViewvalue \
  "$VT.AnErrorFailsTheRunAndNothingMoreIsCalled/0," \
  'if (failed(r) || r->next >= r->column->ncalls) {' \
  'if (r->next >= r->column->ncalls) {'

plant value-disabled-module-blank "$V" testViewvalue \
  "$VT.AContributionIsAskedOnceAndAFailingOneFailsTheRun/0," \
  'if (rc == GDEFCORE_OK && !ok) {
    failure->why' \
  'if (rc == GDEFCORE_OK && !ok && c->body_len == 0) {
    failure->why'

plant value-provider-blank src/render/render.c testViewvalue \
  "$VT.AContributionIsAskedOnceAndAFailingOneFailsTheRun/0," \
  '  if (!answered) {
    *a->failed = 1;
  }' \
  ''

plant value-total-of-shown "$V" testViewvalue \
  "$VT.TheTotalIsBeforeTheCap/0," \
  '      ask.nitems = c->nitems - start;' \
  '      ask.nitems = c->nitems - start;
      ask.total = ask.nitems;'

plant value-missing-left-out "$V" testViewvalue \
  "$VT.ATemplateThatIsNotThereIsMissingWithOrWithoutRows/0," \
  '      rc = load(catalog, shown->value_template, c, failure);' \
  '      rc = load(catalog, shown->value_template, c, failure);
      if (failure->why == VD_VALUE_MISSING) {
        failure->why = VD_VALUE_OK;
        values->count -= 1;
        rc = GDEFCORE_OK;
      }'

plant value-items-refused-not-locked "$V" testViewvalue \
  "$VT.AWholeListOfRefusedValuesIsLocked/0," \
  'ask.locked || items_locked(r, c->field, ask.items, ask.nitems);' \
  'ask.locked;'

plant value-encoder-copy-kept "$V" testViewvalue \
  "$VT.NoCopyOfAValueIsFreedUnwiped/0," \
  '    gsec_wipe((char *)tagged->buffer, tagged->byte_length);' \
  ''

plant value-case-copy-kept src/render/render.c testViewvalue \
  "$VT.NoCopyOfAValueIsFreedUnwiped/0," \
  '  gsec_wipe(out, room);' \
  ''

plant value-answered-as-a-string src/render/render.c testViewvalue \
  "$VT.NoCopyOfAValueIsFreedUnwiped/0," \
  '    answer_text(call, out, need);' \
  '    gltang_call_return_string(call, out, need,
        GLTANG_UNICODE_STRING_TYPE_HTML_ATTRIBUTE);'

plant value-run-buffers-kept "$V" testViewvalue \
  "$VT.NoCopyOfAValueIsFreedUnwiped/0," \
  'v->wiping = gcu_allocator_wiping_over(alloc);' \
  'v->wiping = *alloc;'

plant value-ceiling-ignored "$V" testViewvalue \
  "$VT.TheRunsFuelHasACeiling/0," \
  'r->fuel = run_fuel > ceiling ? ceiling : run_fuel;' \
  'r->fuel = run_fuel > 0 ? run_fuel : ceiling;'

plant value-memory-unbounded "$V" testViewvalue \
  "$VT.AColumnsMemoryHasABudget/0," \
  'g_memory != 0 ? g_memory : VD_VALUE_MEMORY, &r->ctx);' \
  '0, &r->ctx);'

plant value-kind-takes-a-value-variable src/module/module.c testViewvalue \
  "$VT.AValueVariableIsNotContributedToTheKind/0," \
  '  if (is_value && c->kind_len == 14 &&' \
  '  if (0 && c->kind_len == 14 &&'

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
