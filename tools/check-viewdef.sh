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
#
# `field.x` and `(path "x")` reach a field by one road, so the closed field is
# one plant and the test asks both ways.
#
# Usage: check-viewdef.sh <make> <build-dir> [make args]

set -u

. "$(dirname "$0")/plant-load.sh"
plant_setup "$@"

plant_control testViewdef 'ViewDefs.*'
plant_control testViewdef 'StoredViews.*'
plant_control testCondition 'Cond.PathsAndArgumentsAreOnlyAViews'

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

plant_finish
