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
# Runs testViewrun on the real tree, then plants each defect in a COPY of the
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
#
# Usage: check-viewrun.sh <make> <build-dir> [make args]

set -u

. "$(dirname "$0")/plant-load.sh"
plant_setup "$@"

plant_control testViewrun '*'

# Each plant runs the whole program: a name below carries the comma that ends it
# in a failure line, which no filter matches.
PLANT_RUN_FILTER='*'
R=src/view/viewrun.c
T=Backends/ViewRun
BUDGET="$T.OverTheRowBudgetIsRefusedAndNeverCut/0,"
ADDED="$T.AnAddedBudgetNeedsNoChangeToAView/0,"

plant budget-not-on-the-query "$R" testViewrun "$BUDGET" \
  '    query->query.row_budget = budget;' \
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
  '    rc = host_budgets(catalog, request, def, 0, 0, out);' \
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

plant_finish
