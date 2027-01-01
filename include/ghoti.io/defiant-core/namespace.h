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
 * @file namespace.h
 * @brief Maps every public name into this build's version namespace.
 * @stability free
 *
 * `make check-symbols` fails if an exported symbol is missing from this list.
 */

#ifndef GHOTI_IO_GDEFCORE_NAMESPACE_H
#define GHOTI_IO_GDEFCORE_NAMESPACE_H

#include <ghoti.io/defiant-core/libver.h>

/// @cond HIDDEN_SYMBOLS

#define GDEFCORE_Access_List GHOTIIO_DEFCORE(GDEFCORE_Access_List)
#define GDEFCORE_Module_Hop GHOTIIO_DEFCORE(GDEFCORE_Module_Hop)
#define GDEFCORE_Module_Hop_Value GHOTIIO_DEFCORE(GDEFCORE_Module_Hop_Value)
#define GDEFCORE_Module_Path GHOTIIO_DEFCORE(GDEFCORE_Module_Path)
#define GDEFCORE_Module_Filter GHOTIIO_DEFCORE(GDEFCORE_Module_Filter)
#define GDEFCORE_Module_Filter_Param GHOTIIO_DEFCORE(GDEFCORE_Module_Filter_Param)
#define GDEFCORE_Module_Path_Provider GHOTIIO_DEFCORE(GDEFCORE_Module_Path_Provider)
#define GDEFCORE_Module_Path_Emit_Fn GHOTIIO_DEFCORE(GDEFCORE_Module_Path_Emit_Fn)
#define GDEFCORE_ViewDef_Resolved GHOTIIO_DEFCORE(GDEFCORE_ViewDef_Resolved)
#define GDEFCORE_ViewDef GHOTIIO_DEFCORE(GDEFCORE_ViewDef)
#define GDEFCORE_ViewDef_Arg GHOTIIO_DEFCORE(GDEFCORE_ViewDef_Arg)
#define GDEFCORE_ViewDef_Filter GHOTIIO_DEFCORE(GDEFCORE_ViewDef_Filter)
#define GDEFCORE_ViewDef_Binding GHOTIIO_DEFCORE(GDEFCORE_ViewDef_Binding)
#define GDEFCORE_ViewDef_Sort GHOTIIO_DEFCORE(GDEFCORE_ViewDef_Sort)
#define GDEFCORE_ViewDef_List GHOTIIO_DEFCORE(GDEFCORE_ViewDef_List)
#define GDEFCORE_ViewDef_Field GHOTIIO_DEFCORE(GDEFCORE_ViewDef_Field)
#define GDEFCORE_ViewDef_SortKey GHOTIIO_DEFCORE(GDEFCORE_ViewDef_SortKey)
#define GDEFCORE_Allocator GHOTIIO_DEFCORE(GDEFCORE_Allocator)
#define GDEFCORE_Alter GHOTIIO_DEFCORE(GDEFCORE_Alter)
#define GDEFCORE_Catalog GHOTIIO_DEFCORE(GDEFCORE_Catalog)
#define GDEFCORE_Changeset GHOTIIO_DEFCORE(GDEFCORE_Changeset)
#define GDEFCORE_Condition GHOTIIO_DEFCORE(GDEFCORE_Condition)
#define GDEFCORE_Condition_Error GHOTIIO_DEFCORE(GDEFCORE_Condition_Error)
#define GDEFCORE_Condition_Subject GHOTIIO_DEFCORE(GDEFCORE_Condition_Subject)
#define GDEFCORE_Condition_Value GHOTIIO_DEFCORE(GDEFCORE_Condition_Value)
#define GDEFCORE_Field GHOTIIO_DEFCORE(GDEFCORE_Field)
#define GDEFCORE_FieldInfo GHOTIIO_DEFCORE(GDEFCORE_FieldInfo)
#define GDEFCORE_Form GHOTIIO_DEFCORE(GDEFCORE_Form)
#define GDEFCORE_Hook_Fn GHOTIIO_DEFCORE(GDEFCORE_Hook_Fn)
#define GDEFCORE_Hook_Out GHOTIIO_DEFCORE(GDEFCORE_Hook_Out)
#define GDEFCORE_Host GHOTIIO_DEFCORE(GDEFCORE_Host)
#define GDEFCORE_Inst GHOTIIO_DEFCORE(GDEFCORE_Inst)
#define GDEFCORE_Inst_Config GHOTIIO_DEFCORE(GDEFCORE_Inst_Config)
#define GDEFCORE_Keyring GHOTIIO_DEFCORE(GDEFCORE_Keyring)
#define GDEFCORE_Limits GHOTIIO_DEFCORE(GDEFCORE_Limits)
#define GDEFCORE_Menu GHOTIIO_DEFCORE(GDEFCORE_Menu)
#define GDEFCORE_Menu_Item GHOTIIO_DEFCORE(GDEFCORE_Menu_Item)
#define GDEFCORE_Menu_Override GHOTIIO_DEFCORE(GDEFCORE_Menu_Override)
#define GDEFCORE_Module_Entry GHOTIIO_DEFCORE(GDEFCORE_Module_Entry)
#define GDEFCORE_Module_Manifest GHOTIIO_DEFCORE(GDEFCORE_Module_Manifest)
#define GDEFCORE_Module_Perm GHOTIIO_DEFCORE(GDEFCORE_Module_Perm)
#define GDEFCORE_Module_Rel GHOTIIO_DEFCORE(GDEFCORE_Module_Rel)
#define GDEFCORE_Module_Service GHOTIIO_DEFCORE(GDEFCORE_Module_Service)
#define GDEFCORE_Module_Sub GHOTIIO_DEFCORE(GDEFCORE_Module_Sub)
#define GDEFCORE_Offload_Fn GHOTIIO_DEFCORE(GDEFCORE_Offload_Fn)
#define GDEFCORE_Patch GHOTIIO_DEFCORE(GDEFCORE_Patch)
#define GDEFCORE_Permission GHOTIIO_DEFCORE(GDEFCORE_Permission)
#define GDEFCORE_Request GHOTIIO_DEFCORE(GDEFCORE_Request)
#define GDEFCORE_Request_Fn GHOTIIO_DEFCORE(GDEFCORE_Request_Fn)
#define GDEFCORE_Result GHOTIIO_DEFCORE(GDEFCORE_Result)
#define GDEFCORE_Route_Call GHOTIIO_DEFCORE(GDEFCORE_Route_Call)
#define GDEFCORE_Route_Call_Fn GHOTIIO_DEFCORE(GDEFCORE_Route_Call_Fn)
#define GDEFCORE_Route_Check_Fn GHOTIIO_DEFCORE(GDEFCORE_Route_Check_Fn)
#define GDEFCORE_Route_Fn GHOTIIO_DEFCORE(GDEFCORE_Route_Fn)
#define GDEFCORE_Route_Info GHOTIIO_DEFCORE(GDEFCORE_Route_Info)
#define GDEFCORE_Route_Link GHOTIIO_DEFCORE(GDEFCORE_Route_Link)
#define GDEFCORE_Route_Match GHOTIIO_DEFCORE(GDEFCORE_Route_Match)
#define GDEFCORE_Route_Spec GHOTIIO_DEFCORE(GDEFCORE_Route_Spec)
#define GDEFCORE_Routes GHOTIIO_DEFCORE(GDEFCORE_Routes)
#define GDEFCORE_Sched GHOTIIO_DEFCORE(GDEFCORE_Sched)
#define GDEFCORE_Subjects GHOTIIO_DEFCORE(GDEFCORE_Subjects)
#define GDEFCORE_Tree GHOTIIO_DEFCORE(GDEFCORE_Tree)
#define GDEFCORE_TreeItem GHOTIIO_DEFCORE(GDEFCORE_TreeItem)
#define GDEFCORE_Turn GHOTIIO_DEFCORE(GDEFCORE_Turn)
#define GDEFCORE_Value GHOTIIO_DEFCORE(GDEFCORE_Value)
#define GDEFCORE_Field_Values GHOTIIO_DEFCORE(GDEFCORE_Field_Values)
#define GDEFCORE_Write_Hook GHOTIIO_DEFCORE(GDEFCORE_Write_Hook)

#define gdefcore_access_admin_principal                                        \
  GHOTIIO_DEFCORE(gdefcore_access_admin_principal)
#define gdefcore_access_clear_staged                                           \
  GHOTIIO_DEFCORE(gdefcore_access_clear_staged)
#define gdefcore_access_commit_staged                                          \
  GHOTIIO_DEFCORE(gdefcore_access_commit_staged)
#define gdefcore_access_copy_template                                          \
  GHOTIIO_DEFCORE(gdefcore_access_copy_template)
#define gdefcore_access_declare GHOTIIO_DEFCORE(gdefcore_access_declare)
#define gdefcore_access_delete_role GHOTIIO_DEFCORE(gdefcore_access_delete_role)
#define gdefcore_access_free GHOTIIO_DEFCORE(gdefcore_access_free)
#define gdefcore_access_grant GHOTIIO_DEFCORE(gdefcore_access_grant)
#define gdefcore_access_layer_tree GHOTIIO_DEFCORE(gdefcore_access_layer_tree)
#define gdefcore_access_list GHOTIIO_DEFCORE(gdefcore_access_list)
#define gdefcore_access_list_page GHOTIIO_DEFCORE(gdefcore_access_list_page)
#define gdefcore_access_count GHOTIIO_DEFCORE(gdefcore_access_count)
#define gdefcore_access_principal_add_role                                     \
  GHOTIIO_DEFCORE(gdefcore_access_principal_add_role)
#define gdefcore_access_principal_create                                       \
  GHOTIIO_DEFCORE(gdefcore_access_principal_create)
#define gdefcore_access_principal_remove                                       \
  GHOTIIO_DEFCORE(gdefcore_access_principal_remove)
#define gdefcore_access_principal_remove_role                                  \
  GHOTIIO_DEFCORE(gdefcore_access_principal_remove_role)
#define gdefcore_access_principal_roles                                        \
  GHOTIIO_DEFCORE(gdefcore_access_principal_roles)
#define gdefcore_access_read GHOTIIO_DEFCORE(gdefcore_access_read)
#define gdefcore_access_read_saved GHOTIIO_DEFCORE(gdefcore_access_read_saved)
#define gdefcore_access_render_key GHOTIIO_DEFCORE(gdefcore_access_render_key)
#define gdefcore_access_role_create GHOTIIO_DEFCORE(gdefcore_access_role_create)
#define gdefcore_access_role_grants GHOTIIO_DEFCORE(gdefcore_access_role_grants)
#define gdefcore_access_role_id GHOTIIO_DEFCORE(gdefcore_access_role_id)
#define gdefcore_access_roles GHOTIIO_DEFCORE(gdefcore_access_roles)
#define gdefcore_access_permits GHOTIIO_DEFCORE(gdefcore_access_permits)
#define gdefcore_access_shared_cache                                           \
  GHOTIIO_DEFCORE(gdefcore_access_shared_cache)
#define gdefcore_access_grant_when GHOTIIO_DEFCORE(gdefcore_access_grant_when)
#define gdefcore_access_permission_info \
  GHOTIIO_DEFCORE(gdefcore_access_permission_info)
#define gdefcore_access_grant_risk GHOTIIO_DEFCORE(gdefcore_access_grant_risk)
#define gdefcore_access_grant_risk_on \
  GHOTIIO_DEFCORE(gdefcore_access_grant_risk_on)
#define gdefcore_access_grant_changes_own_field \
  GHOTIIO_DEFCORE(gdefcore_access_grant_changes_own_field)
#define gdefcore_access_risk_name GHOTIIO_DEFCORE(gdefcore_access_risk_name)
#define gdefcore_access_hold_for_confirmation \
  GHOTIIO_DEFCORE(gdefcore_access_hold_for_confirmation)
#define gdefcore_access_revision_values \
  GHOTIIO_DEFCORE(gdefcore_access_revision_values)
#define gdefcore_access_can_field GHOTIIO_DEFCORE(gdefcore_access_can_field)
#define gdefcore_access_decide GHOTIIO_DEFCORE(gdefcore_access_decide)
#define gdefcore_access_revoke GHOTIIO_DEFCORE(gdefcore_access_revoke)
#define gdefcore_access_can_create GHOTIIO_DEFCORE(gdefcore_access_can_create)
#define gdefcore_access_matrix GHOTIIO_DEFCORE(gdefcore_access_matrix)
#define gdefcore_access_matrix_free GHOTIIO_DEFCORE(gdefcore_access_matrix_free)
#define gdefcore_access_stage_module_grant \
  GHOTIIO_DEFCORE(gdefcore_access_stage_module_grant)
#define gdefcore_access_stage_module_callback \
  GHOTIIO_DEFCORE(gdefcore_access_stage_module_callback)
#define gdefcore_access_stage_module_suspensions \
  GHOTIIO_DEFCORE(gdefcore_access_stage_module_suspensions)
#define gdefcore_access_field_governed \
  GHOTIIO_DEFCORE(gdefcore_access_field_governed)
#define gdefcore_access_row_action GHOTIIO_DEFCORE(gdefcore_access_row_action)
#define gdefcore_access_can GHOTIIO_DEFCORE(gdefcore_access_can)
#define gdefcore_access_can_new GHOTIIO_DEFCORE(gdefcore_access_can_new)
#define gdefcore_access_sees_saved GHOTIIO_DEFCORE(gdefcore_access_sees_saved)
#define gdefcore_access_can_with GHOTIIO_DEFCORE(gdefcore_access_can_with)
#define gdefcore_access_route_check \
  GHOTIIO_DEFCORE(gdefcore_access_route_check)
#define gdefcore_access_stage_module_permission                                \
  GHOTIIO_DEFCORE(gdefcore_access_stage_module_permission)
#define gdefcore_condition_parse \
  GHOTIIO_DEFCORE(gdefcore_condition_parse)
#define gdefcore_condition_free \
  GHOTIIO_DEFCORE(gdefcore_condition_free)
#define gdefcore_condition_validate \
  GHOTIIO_DEFCORE(gdefcore_condition_validate)
#define gdefcore_condition_validate_in \
  GHOTIIO_DEFCORE(gdefcore_condition_validate_in)
#define gdefcore_condition_relation_at \
  GHOTIIO_DEFCORE(gdefcore_condition_relation_at)
#define gdefcore_condition_canonical \
  GHOTIIO_DEFCORE(gdefcore_condition_canonical)
#define gdefcore_condition_text_free \
  GHOTIIO_DEFCORE(gdefcore_condition_text_free)
#define gdefcore_condition_hash \
  GHOTIIO_DEFCORE(gdefcore_condition_hash)
#define gdefcore_condition_builtin \
  GHOTIIO_DEFCORE(gdefcore_condition_builtin)
#define gdefcore_condition_uses \
  GHOTIIO_DEFCORE(gdefcore_condition_uses)
#define gdefcore_condition_constrains_type                                     \
  GHOTIIO_DEFCORE(gdefcore_condition_constrains_type)
#define gdefcore_condition_tests_field \
  GHOTIIO_DEFCORE(gdefcore_condition_tests_field)
#define gdefcore_condition_explain \
  GHOTIIO_DEFCORE(gdefcore_condition_explain)
#define gdefcore_condition_eval \
  GHOTIIO_DEFCORE(gdefcore_condition_eval)
#define gdefcore_condition_eval_with \
  GHOTIIO_DEFCORE(gdefcore_condition_eval_with)
#define gdefcore_access_tree GHOTIIO_DEFCORE(gdefcore_access_tree)
#define gdefcore_account_bind GHOTIIO_DEFCORE(gdefcore_account_bind)
#define gdefcore_account_check GHOTIIO_DEFCORE(gdefcore_account_check)
#define gdefcore_account_create GHOTIIO_DEFCORE(gdefcore_account_create)
#define gdefcore_account_epoch GHOTIIO_DEFCORE(gdefcore_account_epoch)
#define gdefcore_account_language_get \
  GHOTIIO_DEFCORE(gdefcore_account_language_get)
#define gdefcore_account_language_set \
  GHOTIIO_DEFCORE(gdefcore_account_language_set)
#define gdefcore_language_call_account \
  GHOTIIO_DEFCORE(gdefcore_language_call_account)
#define gdefcore_language_method_listed \
  GHOTIIO_DEFCORE(gdefcore_language_method_listed)
#define gdefcore_language_switcher_bind \
  GHOTIIO_DEFCORE(gdefcore_language_switcher_bind)
#define gdefcore_language_switcher_vary \
  GHOTIIO_DEFCORE(gdefcore_language_switcher_vary)
#define gdefcore_account_login GHOTIIO_DEFCORE(gdefcore_account_login)
#define gdefcore_account_logout_everywhere                                     \
  GHOTIIO_DEFCORE(gdefcore_account_logout_everywhere)
#define gdefcore_account_password GHOTIIO_DEFCORE(gdefcore_account_password)
#define gdefcore_account_remove_identifier                                     \
  GHOTIIO_DEFCORE(gdefcore_account_remove_identifier)
#define gdefcore_account_remove_role                                           \
  GHOTIIO_DEFCORE(gdefcore_account_remove_role)
#define gdefcore_account_revert GHOTIIO_DEFCORE(gdefcore_account_revert)
#define gdefcore_account_session_expiry                                        \
  GHOTIIO_DEFCORE(gdefcore_account_session_expiry)
#define gdefcore_account_session_revoke                                        \
  GHOTIIO_DEFCORE(gdefcore_account_session_revoke)
#define gdefcore_allocator_default GHOTIIO_DEFCORE(gdefcore_allocator_default)
#define gdefcore_alter_create GHOTIIO_DEFCORE(gdefcore_alter_create)
#define gdefcore_alter_destroy GHOTIIO_DEFCORE(gdefcore_alter_destroy)
#define gdefcore_alter_set GHOTIIO_DEFCORE(gdefcore_alter_set)
#define gdefcore_alter_text GHOTIIO_DEFCORE(gdefcore_alter_text)
#define gdefcore_alter_changed_by GHOTIIO_DEFCORE(gdefcore_alter_changed_by)
#define gdefcore_catalog_doc_reads GHOTIIO_DEFCORE(gdefcore_catalog_doc_reads)
#define gdefcore_catalog_bind_host GHOTIIO_DEFCORE(gdefcore_catalog_bind_host)
#define gdefcore_catalog_bind_subjects                                         \
  GHOTIIO_DEFCORE(gdefcore_catalog_bind_subjects)
#define gdefcore_catalog_destroy GHOTIIO_DEFCORE(gdefcore_catalog_destroy)
#define gdefcore_catalog_cache GHOTIIO_DEFCORE(gdefcore_catalog_cache)
#define GDEFCORE_Catalog_Create_Fn GHOTIIO_DEFCORE(GDEFCORE_Catalog_Create_Fn)
#define GDEFCORE_Catalog_Release_Fn GHOTIIO_DEFCORE(GDEFCORE_Catalog_Release_Fn)
#define gdefcore_catalog_open GHOTIIO_DEFCORE(gdefcore_catalog_open)
#define gdefcore_catalog_tenant GHOTIIO_DEFCORE(gdefcore_catalog_tenant)
#define gdefcore_catalog_store GHOTIIO_DEFCORE(gdefcore_catalog_store)
#define gdefcore_changeset_add_confirm_line                                    \
  GHOTIIO_DEFCORE(gdefcore_changeset_add_confirm_line)
#define gdefcore_changeset_note_sealed                                         \
  GHOTIIO_DEFCORE(gdefcore_changeset_note_sealed)
#define gdefcore_changeset_accept_sealed                                       \
  GHOTIIO_DEFCORE(gdefcore_changeset_accept_sealed)
#define gdefcore_changeset_apply GHOTIIO_DEFCORE(gdefcore_changeset_apply)
#define gdefcore_changeset_base_seq GHOTIIO_DEFCORE(gdefcore_changeset_base_seq)
#define gdefcore_changeset_catalog GHOTIIO_DEFCORE(gdefcore_changeset_catalog)
#define gdefcore_changeset_conflict GHOTIIO_DEFCORE(gdefcore_changeset_conflict)
#define gdefcore_changeset_draft_dropped                                       \
  GHOTIIO_DEFCORE(gdefcore_changeset_draft_dropped)
#define gdefcore_changeset_define GHOTIIO_DEFCORE(gdefcore_changeset_define)
#define gdefcore_changeset_destroy GHOTIIO_DEFCORE(gdefcore_changeset_destroy)
#define gdefcore_changeset_module_at                                           \
  GHOTIIO_DEFCORE(gdefcore_changeset_module_at)
#define gdefcore_changeset_module_count                                        \
  GHOTIIO_DEFCORE(gdefcore_changeset_module_count)
#define gdefcore_changeset_diff GHOTIIO_DEFCORE(gdefcore_changeset_diff)
#define gdefcore_changeset_epoch GHOTIIO_DEFCORE(gdefcore_changeset_epoch)
#define gdefcore_changeset_parse GHOTIIO_DEFCORE(gdefcore_changeset_parse)
#define gdefcore_changeset_prepare GHOTIIO_DEFCORE(gdefcore_changeset_prepare)
#define gdefcore_changeset_rate GHOTIIO_DEFCORE(gdefcore_changeset_rate)
#define gdefcore_changeset_rebase GHOTIIO_DEFCORE(gdefcore_changeset_rebase)
#define gdefcore_changeset_revert GHOTIIO_DEFCORE(gdefcore_changeset_revert)
#define gdefcore_changeset_revert_to GHOTIIO_DEFCORE(gdefcore_changeset_revert_to)
#define gdefcore_changeset_serialize                                           \
  GHOTIIO_DEFCORE(gdefcore_changeset_serialize)
#define gdefcore_entity_revision_values \
  GHOTIIO_DEFCORE(gdefcore_entity_revision_values)
#define gdefcore_changeset_set_request                                         \
  GHOTIIO_DEFCORE(gdefcore_changeset_set_request)
#define gdefcore_changeset_stage_module                                        \
  GHOTIIO_DEFCORE(gdefcore_changeset_stage_module)
#define gdefcore_entity_actor GHOTIIO_DEFCORE(gdefcore_entity_actor)
#define gdefcore_entity_creator GHOTIIO_DEFCORE(gdefcore_entity_creator)
#define gdefcore_entity_revision_tree GHOTIIO_DEFCORE(gdefcore_entity_revision_tree)
#define gdefcore_entity_tree GHOTIIO_DEFCORE(gdefcore_entity_tree)
#define gdefcore_entity_version GHOTIIO_DEFCORE(gdefcore_entity_version)
#define gdefcore_entity_current_revision                                        \
  GHOTIIO_DEFCORE(gdefcore_entity_current_revision)
#define gdefcore_entity_state GHOTIIO_DEFCORE(gdefcore_entity_state)
#define gdefcore_entity_create GHOTIIO_DEFCORE(gdefcore_entity_create)
#define gdefcore_entity_ids GHOTIIO_DEFCORE(gdefcore_entity_ids)
#define gdefcore_entity_query_current GHOTIIO_DEFCORE(gdefcore_entity_query_current)
#define gdefcore_catalog_limits GHOTIIO_DEFCORE(gdefcore_catalog_limits)
#define gdefcore_entity_publish GHOTIIO_DEFCORE(gdefcore_entity_publish)
#define gdefcore_entity_unpublish GHOTIIO_DEFCORE(gdefcore_entity_unpublish)
#define gdefcore_render_widget GHOTIIO_DEFCORE(gdefcore_render_widget)
#define gdefcore_render_entity GHOTIIO_DEFCORE(gdefcore_render_entity)
#define gdefcore_tree_add GHOTIIO_DEFCORE(gdefcore_tree_add)
#define gdefcore_tree_child GHOTIIO_DEFCORE(gdefcore_tree_child)
#define gdefcore_tree_child_count GHOTIIO_DEFCORE(gdefcore_tree_child_count)
#define gdefcore_tree_create GHOTIIO_DEFCORE(gdefcore_tree_create)
#define gdefcore_tree_free GHOTIIO_DEFCORE(gdefcore_tree_free)
#define gdefcore_tree_get GHOTIIO_DEFCORE(gdefcore_tree_get)
#define gdefcore_tree_has_list GHOTIIO_DEFCORE(gdefcore_tree_has_list)
#define gdefcore_tree_set_list GHOTIIO_DEFCORE(gdefcore_tree_set_list)
#define gdefcore_tree_set_locked GHOTIIO_DEFCORE(gdefcore_tree_set_locked)
#define gdefcore_tree_locked GHOTIIO_DEFCORE(gdefcore_tree_locked)
#define gdefcore_tree_locked_count GHOTIIO_DEFCORE(gdefcore_tree_locked_count)
#define gdefcore_tree_item GHOTIIO_DEFCORE(gdefcore_tree_item)
#define gdefcore_tree_item_count GHOTIIO_DEFCORE(gdefcore_tree_item_count)
#define gdefcore_tree_save GHOTIIO_DEFCORE(gdefcore_tree_save)
#define gdefcore_tree_save_draft GHOTIIO_DEFCORE(gdefcore_tree_save_draft)
#define gdefcore_tree_set GHOTIIO_DEFCORE(gdefcore_tree_set)
#define gdefcore_tree_value GHOTIIO_DEFCORE(gdefcore_tree_value)
#define gdefcore_type_field_type GHOTIIO_DEFCORE(gdefcore_type_field_type)
#define gdefcore_type_tree_field GHOTIIO_DEFCORE(gdefcore_type_tree_field)
#define gdefcore_type_tree_field_target GHOTIIO_DEFCORE(gdefcore_type_tree_field_target)
#define gdefcore_type_tree_field_count GHOTIIO_DEFCORE(gdefcore_type_tree_field_count)
#define gdefcore_value_parse GHOTIIO_DEFCORE(gdefcore_value_parse)
#define gdefcore_value_compare GHOTIIO_DEFCORE(gdefcore_value_compare)
#define gdefcore_changeset_set_why GHOTIIO_DEFCORE(gdefcore_changeset_set_why)
#define gdefcore_changeset_revision GHOTIIO_DEFCORE(gdefcore_changeset_revision)
#define gdefcore_entity_clear GHOTIIO_DEFCORE(gdefcore_entity_clear)
#define gdefcore_entity_revision GHOTIIO_DEFCORE(gdefcore_entity_revision)
#define gdefcore_entity_revision_at                                            \
  GHOTIIO_DEFCORE(gdefcore_entity_revision_at)
#define gdefcore_entity_revision_count                                         \
  GHOTIIO_DEFCORE(gdefcore_entity_revision_count)
#define gdefcore_entity_save GHOTIIO_DEFCORE(gdefcore_entity_save)
#define gdefcore_entity_schedule_publish                                       \
  GHOTIIO_DEFCORE(gdefcore_entity_schedule_publish)
#define gdefcore_entity_schedule_state                                         \
  GHOTIIO_DEFCORE(gdefcore_entity_schedule_state)
#define gdefcore_entity_unschedule GHOTIIO_DEFCORE(gdefcore_entity_unschedule)
#define gdefcore_entity_save_draft GHOTIIO_DEFCORE(gdefcore_entity_save_draft)
#define gdefcore_entity_type GHOTIIO_DEFCORE(gdefcore_entity_type)
#define gdefcore_entity_languages GHOTIIO_DEFCORE(gdefcore_entity_languages)
#define gdefcore_entity_source_language                                        \
  GHOTIIO_DEFCORE(gdefcore_entity_source_language)
#define gdefcore_entity_values GHOTIIO_DEFCORE(gdefcore_entity_values)
#define gdefcore_entity_values_many GHOTIIO_DEFCORE(gdefcore_entity_values_many)
#define gdefcore_epoch GHOTIIO_DEFCORE(gdefcore_epoch)
#define gdefcore_form_alias GHOTIIO_DEFCORE(gdefcore_form_alias)
#define gdefcore_form_check GHOTIIO_DEFCORE(gdefcore_form_check)
#define gdefcore_form_destroy GHOTIIO_DEFCORE(gdefcore_form_destroy)
#define gdefcore_form_field GHOTIIO_DEFCORE(gdefcore_form_field)
#define gdefcore_form_field_count GHOTIIO_DEFCORE(gdefcore_form_field_count)
#define gdefcore_form_authorize GHOTIIO_DEFCORE(gdefcore_form_authorize)
#define gdefcore_form_submit_authorized \
  GHOTIIO_DEFCORE(gdefcore_form_submit_authorized)
#define gdefcore_form_publish GHOTIIO_DEFCORE(gdefcore_form_publish)
#define gdefcore_form_resign GHOTIIO_DEFCORE(gdefcore_form_resign)
#define gdefcore_form_resolve GHOTIIO_DEFCORE(gdefcore_form_resolve)
#define gdefcore_form_sign GHOTIIO_DEFCORE(gdefcore_form_sign)
#define gdefcore_form_sign_subject GHOTIIO_DEFCORE(gdefcore_form_sign_subject)
#define gdefcore_form_submit GHOTIIO_DEFCORE(gdefcore_form_submit)
#define gdefcore_form_submit_subject                                           \
  GHOTIIO_DEFCORE(gdefcore_form_submit_subject)
#define gdefcore_form_tree GHOTIIO_DEFCORE(gdefcore_form_tree)
#define gdefcore_hook_fire GHOTIIO_DEFCORE(gdefcore_hook_fire)
#define gdefcore_hook_skipped GHOTIIO_DEFCORE(gdefcore_hook_skipped)
#define gdefcore_hook_skipped_names GHOTIIO_DEFCORE(gdefcore_hook_skipped_names)
#define gdefcore_host_destroy GHOTIIO_DEFCORE(gdefcore_host_destroy)
#define gdefcore_host_open GHOTIIO_DEFCORE(gdefcore_host_open)
#define gdefcore_id_canonical GHOTIIO_DEFCORE(gdefcore_id_canonical)
#define gdefcore_id_encode GHOTIIO_DEFCORE(gdefcore_id_encode)
#define gdefcore_id_generate GHOTIIO_DEFCORE(gdefcore_id_generate)
#define gdefcore_ids_free GHOTIIO_DEFCORE(gdefcore_ids_free)
#define gdefcore_inst_catalog_open GHOTIIO_DEFCORE(gdefcore_inst_catalog_open)
#define gdefcore_inst_config_destroy GHOTIIO_DEFCORE(gdefcore_inst_config_destroy)
#define gdefcore_inst_config_format GHOTIIO_DEFCORE(gdefcore_inst_config_format)
#define gdefcore_inst_config_free GHOTIIO_DEFCORE(gdefcore_inst_config_free)
#define gdefcore_inst_config_load GHOTIIO_DEFCORE(gdefcore_inst_config_load)
#define gdefcore_inst_config_root GHOTIIO_DEFCORE(gdefcore_inst_config_root)
#define gdefcore_inst_config_setting GHOTIIO_DEFCORE(gdefcore_inst_config_setting)
#define gdefcore_inst_default GHOTIIO_DEFCORE(gdefcore_inst_default)
#define gdefcore_inst_destroy GHOTIIO_DEFCORE(gdefcore_inst_destroy)
#define gdefcore_inst_keyring GHOTIIO_DEFCORE(gdefcore_inst_keyring)
#define gdefcore_inst_limit_set GHOTIIO_DEFCORE(gdefcore_inst_limit_set)
#define gdefcore_inst_open GHOTIIO_DEFCORE(gdefcore_inst_open)
#define gdefcore_inst_open_keys GHOTIIO_DEFCORE(gdefcore_inst_open_keys)
#define gdefcore_inst_resolve GHOTIIO_DEFCORE(gdefcore_inst_resolve)
#define gdefcore_inst_storage_key GHOTIIO_DEFCORE(gdefcore_inst_storage_key)
#define gdefcore_inst_tenant_create GHOTIIO_DEFCORE(gdefcore_inst_tenant_create)
#define gdefcore_inst_tenant_keyring GHOTIIO_DEFCORE(gdefcore_inst_tenant_keyring)
#define gdefcore_inst_text_free GHOTIIO_DEFCORE(gdefcore_inst_text_free)
#define gdefcore_keyring_adopt GHOTIIO_DEFCORE(gdefcore_keyring_adopt)
#define gdefcore_keyring_create GHOTIIO_DEFCORE(gdefcore_keyring_create)
#define gdefcore_keyring_derive GHOTIIO_DEFCORE(gdefcore_keyring_derive)
#define gdefcore_keyring_destroy GHOTIIO_DEFCORE(gdefcore_keyring_destroy)
#define gdefcore_keyring_export GHOTIIO_DEFCORE(gdefcore_keyring_export)
#define gdefcore_limits_default GHOTIIO_DEFCORE(gdefcore_limits_default)
#define gdefcore_menu_authorize GHOTIIO_DEFCORE(gdefcore_menu_authorize)
#define gdefcore_menu_breadcrumbs GHOTIIO_DEFCORE(gdefcore_menu_breadcrumbs)
#define gdefcore_menu_count GHOTIIO_DEFCORE(gdefcore_menu_count)
#define gdefcore_request_attach GHOTIIO_DEFCORE(gdefcore_request_attach)
#define gdefcore_request_attached GHOTIIO_DEFCORE(gdefcore_request_attached)
#define gdefcore_message_bind GHOTIIO_DEFCORE(gdefcore_message_bind)
#define gdefcore_message_post GHOTIIO_DEFCORE(gdefcore_message_post)
#define gdefcore_message_take GHOTIIO_DEFCORE(gdefcore_message_take)
#define gdefcore_messages_count GHOTIIO_DEFCORE(gdefcore_messages_count)
#define gdefcore_messages_item GHOTIIO_DEFCORE(gdefcore_messages_item)
#define gdefcore_messages_free GHOTIIO_DEFCORE(gdefcore_messages_free)
#define gdefcore_menu_declare GHOTIIO_DEFCORE(gdefcore_menu_declare)
#define gdefcore_menu_entries GHOTIIO_DEFCORE(gdefcore_menu_entries)
#define gdefcore_menu_free GHOTIIO_DEFCORE(gdefcore_menu_free)
#define gdefcore_menu_item GHOTIIO_DEFCORE(gdefcore_menu_item)
#define gdefcore_menu_may_edit GHOTIIO_DEFCORE(gdefcore_menu_may_edit)
#define gdefcore_menu_stage_edit GHOTIIO_DEFCORE(gdefcore_menu_stage_edit)
#define gdefcore_menu_stage_entry GHOTIIO_DEFCORE(gdefcore_menu_stage_entry)
#define gdefcore_menu_stage_forget GHOTIIO_DEFCORE(gdefcore_menu_stage_forget)
#define gdefcore_menu_stage_override \
  GHOTIIO_DEFCORE(gdefcore_menu_stage_override)
#define gdefcore_menu_stage_record GHOTIIO_DEFCORE(gdefcore_menu_stage_record)
#define gdefcore_menu_stage_undo GHOTIIO_DEFCORE(gdefcore_menu_stage_undo)
#define gdefcore_menu_tabs GHOTIIO_DEFCORE(gdefcore_menu_tabs)
#define gdefcore_menu_tree GHOTIIO_DEFCORE(gdefcore_menu_tree)
#define gdefcore_menu_version GHOTIIO_DEFCORE(gdefcore_menu_version)
#define gdefcore_module_after_apply GHOTIIO_DEFCORE(gdefcore_module_after_apply)
#define gdefcore_module_clear_pending                                          \
  GHOTIIO_DEFCORE(gdefcore_module_clear_pending)
#define gdefcore_module_disable GHOTIIO_DEFCORE(gdefcore_module_disable)
#define gdefcore_module_enable GHOTIIO_DEFCORE(gdefcore_module_enable)
#define gdefcore_module_enabled GHOTIIO_DEFCORE(gdefcore_module_enabled)
#define gdefcore_module_error GHOTIIO_DEFCORE(gdefcore_module_error)
#define gdefcore_module_fire_write GHOTIIO_DEFCORE(gdefcore_module_fire_write)
#define gdefcore_module_install_guest                                          \
  GHOTIIO_DEFCORE(gdefcore_module_install_guest)
#define gdefcore_module_install_native                                         \
  GHOTIIO_DEFCORE(gdefcore_module_install_native)
#define gdefcore_module_mark_entered                                           \
  GHOTIIO_DEFCORE(gdefcore_module_mark_entered)
#define gdefcore_module_notice GHOTIIO_DEFCORE(gdefcore_module_notice)
#define gdefcore_module_add_routes GHOTIIO_DEFCORE(gdefcore_module_add_routes)
#define gdefcore_module_declared_free \
  GHOTIIO_DEFCORE(gdefcore_module_declared_free)
#define gdefcore_module_links GHOTIIO_DEFCORE(gdefcore_module_links)
#define gdefcore_module_routes GHOTIIO_DEFCORE(gdefcore_module_routes)
#define gdefcore_module_settings GHOTIIO_DEFCORE(gdefcore_module_settings)
#define gdefcore_module_grants GHOTIIO_DEFCORE(gdefcore_module_grants)
#define gdefcore_module_relations GHOTIIO_DEFCORE(gdefcore_module_relations)
#define gdefcore_module_callbacks GHOTIIO_DEFCORE(gdefcore_module_callbacks)
#define gdefcore_module_field_governed \
  GHOTIIO_DEFCORE(gdefcore_module_field_governed)
#define gdefcore_callback_spend GHOTIIO_DEFCORE(gdefcore_callback_spend)
#define gdefcore_callback_expired GHOTIIO_DEFCORE(gdefcore_callback_expired)
#define gdefcore_module_variables GHOTIIO_DEFCORE(gdefcore_module_variables)
#define gdefcore_module_schema GHOTIIO_DEFCORE(gdefcore_module_schema)
#define gdefcore_module_step GHOTIIO_DEFCORE(gdefcore_module_step)
#define gdefcore_module_upcaster GHOTIIO_DEFCORE(gdefcore_module_upcaster)
#define gdefcore_module_upcaster_count GHOTIIO_DEFCORE(gdefcore_module_upcaster_count)
#define gdefcore_schema_status GHOTIIO_DEFCORE(gdefcore_schema_status)
#define gdefcore_schema_migrate GHOTIIO_DEFCORE(gdefcore_schema_migrate)
#define gdefcore_schema_text_free GHOTIIO_DEFCORE(gdefcore_schema_text_free)
#define gdefcore_migration_catalog GHOTIIO_DEFCORE(gdefcore_migration_catalog)
#define gdefcore_migration_step_of GHOTIIO_DEFCORE(gdefcore_migration_step_of)
#define gdefcore_migration_time GHOTIIO_DEFCORE(gdefcore_migration_time)
#define gdefcore_migration_apply GHOTIIO_DEFCORE(gdefcore_migration_apply)
#define GDEFCORE_Migration GHOTIIO_DEFCORE(GDEFCORE_Migration)
#define GDEFCORE_Module_Step GHOTIIO_DEFCORE(GDEFCORE_Module_Step)
#define GDEFCORE_Module_Upcaster GHOTIIO_DEFCORE(GDEFCORE_Module_Upcaster)
#define GDEFCORE_Step_Fn GHOTIIO_DEFCORE(GDEFCORE_Step_Fn)
#define GDEFCORE_Upcast_Fn GHOTIIO_DEFCORE(GDEFCORE_Upcast_Fn)
#define gdefcore_module_service GHOTIIO_DEFCORE(gdefcore_module_service)
#define gdefcore_module_text_free GHOTIIO_DEFCORE(gdefcore_module_text_free)
#define gdefcore_module_vet GHOTIIO_DEFCORE(gdefcore_module_vet)
#define gdefcore_module_write_enables                                          \
  GHOTIIO_DEFCORE(gdefcore_module_write_enables)
#define gdefcore_patch_free GHOTIIO_DEFCORE(gdefcore_patch_free)
#define gdefcore_render_install GHOTIIO_DEFCORE(gdefcore_render_install)
#define gdefcore_render_kit GHOTIIO_DEFCORE(gdefcore_render_kit)
#define gdefcore_render_names_free GHOTIIO_DEFCORE(gdefcore_render_names_free)
#define gdefcore_render_page GHOTIIO_DEFCORE(gdefcore_render_page)
#define gdefcore_render_pane_at GHOTIIO_DEFCORE(gdefcore_render_pane_at)
#define gdefcore_render_regions GHOTIIO_DEFCORE(gdefcore_render_regions)
#define gdefcore_render_sample GHOTIIO_DEFCORE(gdefcore_render_sample)
#define gdefcore_render_compile_count \
  GHOTIIO_DEFCORE(gdefcore_render_compile_count)
#define gdefcore_render_run_count GHOTIIO_DEFCORE(gdefcore_render_run_count)
#define gdefcore_render_shareable_count \
  GHOTIIO_DEFCORE(gdefcore_render_shareable_count)
#define gdefcore_render_scope GHOTIIO_DEFCORE(gdefcore_render_scope)
#define gdefcore_render_view_define GHOTIIO_DEFCORE(gdefcore_render_view_define)
#define gdefcore_request_acting_principal                                      \
  GHOTIIO_DEFCORE(gdefcore_request_acting_principal)
#define gdefcore_request_attach_fiber                                          \
  GHOTIIO_DEFCORE(gdefcore_request_attach_fiber)
#define gdefcore_request_create GHOTIIO_DEFCORE(gdefcore_request_create)
#define gdefcore_request_deadline_ms                                            \
  GHOTIIO_DEFCORE(gdefcore_request_deadline_ms)
#define gdefcore_request_destroy GHOTIIO_DEFCORE(gdefcore_request_destroy)
#define gdefcore_request_fiber GHOTIIO_DEFCORE(gdefcore_request_fiber)
#define gdefcore_request_id GHOTIIO_DEFCORE(gdefcore_request_id)
#define gdefcore_request_note GHOTIIO_DEFCORE(gdefcore_request_note)
#define gdefcore_request_principal GHOTIIO_DEFCORE(gdefcore_request_principal)
#define gdefcore_request_memo_get GHOTIIO_DEFCORE(gdefcore_request_memo_get)
#define gdefcore_request_memo_put GHOTIIO_DEFCORE(gdefcore_request_memo_put)
#define gdefcore_request_memo_stats GHOTIIO_DEFCORE(gdefcore_request_memo_stats)
#define gdefcore_request_record_dependency \
  GHOTIIO_DEFCORE(gdefcore_request_record_dependency)
#define gdefcore_request_dependency_count \
  GHOTIIO_DEFCORE(gdefcore_request_dependency_count)
#define gdefcore_request_dependency_at \
  GHOTIIO_DEFCORE(gdefcore_request_dependency_at)
#define gdefcore_request_dependencies_overflowed \
  GHOTIIO_DEFCORE(gdefcore_request_dependencies_overflowed)
#define gdefcore_request_set_fuel GHOTIIO_DEFCORE(gdefcore_request_set_fuel)
#define gdefcore_request_spend_fuel GHOTIIO_DEFCORE(gdefcore_request_spend_fuel)
#define gdefcore_request_fuel_left GHOTIIO_DEFCORE(gdefcore_request_fuel_left)
#define gdefcore_request_record_validity \
  GHOTIIO_DEFCORE(gdefcore_request_record_validity)
#define gdefcore_request_validity_count \
  GHOTIIO_DEFCORE(gdefcore_request_validity_count)
#define gdefcore_request_validity_at \
  GHOTIIO_DEFCORE(gdefcore_request_validity_at)
#define gdefcore_request_mark_uncacheable \
  GHOTIIO_DEFCORE(gdefcore_request_mark_uncacheable)
#define gdefcore_request_cacheable GHOTIIO_DEFCORE(gdefcore_request_cacheable)
#define gdefcore_request_set_batch GHOTIIO_DEFCORE(gdefcore_request_set_batch)
#define gdefcore_request_batch GHOTIIO_DEFCORE(gdefcore_request_batch)
#define gdefcore_request_batch_at GHOTIIO_DEFCORE(gdefcore_request_batch_at)
#define gdefcore_request_set_time GHOTIIO_DEFCORE(gdefcore_request_set_time)
#define gdefcore_request_time GHOTIIO_DEFCORE(gdefcore_request_time)
#define gdefcore_request_mark_principal_dependent                              \
  GHOTIIO_DEFCORE(gdefcore_request_mark_principal_dependent)
#define gdefcore_request_principal_dependent                                   \
  GHOTIIO_DEFCORE(gdefcore_request_principal_dependent)
#define gdefcore_request_resolution GHOTIIO_DEFCORE(gdefcore_request_resolution)
#define gdefcore_request_set_acting_principal                                  \
  GHOTIIO_DEFCORE(gdefcore_request_set_acting_principal)
#define gdefcore_request_set_note GHOTIIO_DEFCORE(gdefcore_request_set_note)
#define gdefcore_request_set_principal                                         \
  GHOTIIO_DEFCORE(gdefcore_request_set_principal)
#define gdefcore_request_set_resolution                                        \
  GHOTIIO_DEFCORE(gdefcore_request_set_resolution)
#define gdefcore_request_set_status GHOTIIO_DEFCORE(gdefcore_request_set_status)
#define gdefcore_request_set_write GHOTIIO_DEFCORE(gdefcore_request_set_write)
#define gdefcore_request_status GHOTIIO_DEFCORE(gdefcore_request_status)
#define gdefcore_request_tenant GHOTIIO_DEFCORE(gdefcore_request_tenant)
#define gdefcore_request_write GHOTIIO_DEFCORE(gdefcore_request_write)
#define gdefcore_request_yield_bound_ms                                         \
  GHOTIIO_DEFCORE(gdefcore_request_yield_bound_ms)
#define gdefcore_result_string GHOTIIO_DEFCORE(gdefcore_result_string)
#define gdefcore_route_add GHOTIIO_DEFCORE(gdefcore_route_add)
#define gdefcore_route_add_spec GHOTIIO_DEFCORE(gdefcore_route_add_spec)
#define gdefcore_route_call_capture GHOTIIO_DEFCORE(gdefcore_route_call_capture)
#define gdefcore_route_match_capture \
  GHOTIIO_DEFCORE(gdefcore_route_match_capture)
#define gdefcore_route_match_capture_count \
  GHOTIIO_DEFCORE(gdefcore_route_match_capture_count)
#define gdefcore_route_match_free GHOTIIO_DEFCORE(gdefcore_route_match_free)
#define gdefcore_route_match_route GHOTIIO_DEFCORE(gdefcore_route_match_route)
#define gdefcore_route_match_route_count \
  GHOTIIO_DEFCORE(gdefcore_route_match_route_count)
#define gdefcore_routes_add_link GHOTIIO_DEFCORE(gdefcore_routes_add_link)
#define gdefcore_routes_href GHOTIIO_DEFCORE(gdefcore_routes_href)
#define gdefcore_routes_info GHOTIIO_DEFCORE(gdefcore_routes_info)
#define gdefcore_routes_link_at GHOTIIO_DEFCORE(gdefcore_routes_link_at)
#define gdefcore_routes_link_count GHOTIIO_DEFCORE(gdefcore_routes_link_count)
#define gdefcore_routes_list GHOTIIO_DEFCORE(gdefcore_routes_list)
#define gdefcore_routes_match GHOTIIO_DEFCORE(gdefcore_routes_match)
#define gdefcore_routes_permits GHOTIIO_DEFCORE(gdefcore_routes_permits)
#define gdefcore_routes_create GHOTIIO_DEFCORE(gdefcore_routes_create)
#define gdefcore_routes_destroy GHOTIIO_DEFCORE(gdefcore_routes_destroy)
#define gdefcore_routes_free GHOTIIO_DEFCORE(gdefcore_routes_free)
#define gdefcore_routes_set_check GHOTIIO_DEFCORE(gdefcore_routes_set_check)
#define gdefcore_routes_tabs_visible \
  GHOTIIO_DEFCORE(gdefcore_routes_tabs_visible)
#define gdefcore_routes_tabs GHOTIIO_DEFCORE(gdefcore_routes_tabs)
#define gdefcore_sched_create GHOTIIO_DEFCORE(gdefcore_sched_create)
#define gdefcore_sched_destroy GHOTIIO_DEFCORE(gdefcore_sched_destroy)
#define gdefcore_sched_offload GHOTIIO_DEFCORE(gdefcore_sched_offload)
#define gdefcore_schedule_apply GHOTIIO_DEFCORE(gdefcore_schedule_apply)
#define gdefcore_schedule_due GHOTIIO_DEFCORE(gdefcore_schedule_due)
#define gdefcore_schedule_run GHOTIIO_DEFCORE(gdefcore_schedule_run)
#define gdefcore_sched_run GHOTIIO_DEFCORE(gdefcore_sched_run)
#define gdefcore_sched_spawn GHOTIIO_DEFCORE(gdefcore_sched_spawn)
#define gdefcore_sched_watchdog_count                                           \
  GHOTIIO_DEFCORE(gdefcore_sched_watchdog_count)
#define gdefcore_sched_watchdog_id_at                                           \
  GHOTIIO_DEFCORE(gdefcore_sched_watchdog_id_at)
#define gdefcore_sched_yield GHOTIIO_DEFCORE(gdefcore_sched_yield)
#define gdefcore_subject_bind_keyring                                          \
  GHOTIIO_DEFCORE(gdefcore_subject_bind_keyring)
#define gdefcore_subject_cipher GHOTIIO_DEFCORE(gdefcore_subject_cipher)
#define gdefcore_subject_create GHOTIIO_DEFCORE(gdefcore_subject_create)
#define gdefcore_subject_destroy GHOTIIO_DEFCORE(gdefcore_subject_destroy)
#define gdefcore_subject_erase GHOTIIO_DEFCORE(gdefcore_subject_erase)
#define gdefcore_subject_erased GHOTIIO_DEFCORE(gdefcore_subject_erased)
#define gdefcore_subject_export GHOTIIO_DEFCORE(gdefcore_subject_export)
#define gdefcore_subject_find GHOTIIO_DEFCORE(gdefcore_subject_find)
#define gdefcore_subject_find_saved GHOTIIO_DEFCORE(gdefcore_subject_find_saved)
#define gdefcore_subject_free GHOTIIO_DEFCORE(gdefcore_subject_free)
#define gdefcore_subject_key GHOTIIO_DEFCORE(gdefcore_subject_key)
#define gdefcore_catalog_subjects GHOTIIO_DEFCORE(gdefcore_catalog_subjects)
#define gdefcore_entity_subject GHOTIIO_DEFCORE(gdefcore_entity_subject)
#define gdefcore_form_tree_for GHOTIIO_DEFCORE(gdefcore_form_tree_for)
#define gdefcore_fragment_cache_create GHOTIIO_DEFCORE(gdefcore_fragment_cache_create)
#define gdefcore_fragment_cache_destroy GHOTIIO_DEFCORE(gdefcore_fragment_cache_destroy)
#define gdefcore_fragment_count GHOTIIO_DEFCORE(gdefcore_fragment_count)
#define gdefcore_fragment_free GHOTIIO_DEFCORE(gdefcore_fragment_free)
#define gdefcore_fragment_get GHOTIIO_DEFCORE(gdefcore_fragment_get)
#define gdefcore_fragment_get_recording \
  GHOTIIO_DEFCORE(gdefcore_fragment_get_recording)
#define gdefcore_fragment_purge_subject GHOTIIO_DEFCORE(gdefcore_fragment_purge_subject)
#define gdefcore_fragment_put GHOTIIO_DEFCORE(gdefcore_fragment_put)
#define gdefcore_request_record_subject GHOTIIO_DEFCORE(gdefcore_request_record_subject)
#define gdefcore_request_subject_at GHOTIIO_DEFCORE(gdefcore_request_subject_at)
#define gdefcore_request_subject_count GHOTIIO_DEFCORE(gdefcore_request_subject_count)
#define gdefcore_request_subjects_overflowed GHOTIIO_DEFCORE(gdefcore_request_subjects_overflowed)
#define gdefcore_subject_bind_cache GHOTIIO_DEFCORE(gdefcore_subject_bind_cache)
#define gdefcore_subject_open_count GHOTIIO_DEFCORE(gdefcore_subject_open_count)
#define gdefcore_subject_open_value GHOTIIO_DEFCORE(gdefcore_subject_open_value)
#define gdefcore_tree_value_subject GHOTIIO_DEFCORE(gdefcore_tree_value_subject)
#define gdefcore_type_subjects GHOTIIO_DEFCORE(gdefcore_type_subjects)
#define gdefcore_type_names GHOTIIO_DEFCORE(gdefcore_type_names)
#define gdefcore_subject_keyset GHOTIIO_DEFCORE(gdefcore_subject_keyset)
#define gdefcore_subject_mac GHOTIIO_DEFCORE(gdefcore_subject_mac)
#define gdefcore_subject_mac_sealed GHOTIIO_DEFCORE(gdefcore_subject_mac_sealed)
#define gdefcore_subject_open GHOTIIO_DEFCORE(gdefcore_subject_open)
#define gdefcore_subject_read GHOTIIO_DEFCORE(gdefcore_subject_read)
#define gdefcore_subject_reindex GHOTIIO_DEFCORE(gdefcore_subject_reindex)
#define gdefcore_subject_restore GHOTIIO_DEFCORE(gdefcore_subject_restore)
#define gdefcore_restore_reason GHOTIIO_DEFCORE(gdefcore_restore_reason)
#define gdefcore_restore_edition GHOTIIO_DEFCORE(gdefcore_restore_edition)
#define gdefcore_restore_held_count GHOTIIO_DEFCORE(gdefcore_restore_held_count)
#define gdefcore_restore_held GHOTIIO_DEFCORE(gdefcore_restore_held)
#define gdefcore_restore_held_view_count \
  GHOTIIO_DEFCORE(gdefcore_restore_held_view_count)
#define gdefcore_restore_held_view \
  GHOTIIO_DEFCORE(gdefcore_restore_held_view)
#define gdefcore_restore_migrated_count \
  GHOTIIO_DEFCORE(gdefcore_restore_migrated_count)
#define gdefcore_restore_free GHOTIIO_DEFCORE(gdefcore_restore_free)
#define gdefcore_subject_revision_marker \
  GHOTIIO_DEFCORE(gdefcore_subject_revision_marker)
#define gdefcore_subject_save GHOTIIO_DEFCORE(gdefcore_subject_save)
#define gdefcore_subject_seal GHOTIIO_DEFCORE(gdefcore_subject_seal)
#define gdefcore_subject_snapshot GHOTIIO_DEFCORE(gdefcore_subject_snapshot)
#define gdefcore_text_dup GHOTIIO_DEFCORE(gdefcore_text_dup)
#define gdefcore_text_free GHOTIIO_DEFCORE(gdefcore_text_free)
#define gdefcore_type_define GHOTIIO_DEFCORE(gdefcore_type_define)
#define gdefcore_type_field GHOTIIO_DEFCORE(gdefcore_type_field)
#define gdefcore_type_field_constraints                                        \
  GHOTIIO_DEFCORE(gdefcore_type_field_constraints)
#define gdefcore_type_field_count GHOTIIO_DEFCORE(gdefcore_type_field_count)
#define gdefcore_type_field_personal                                           \
  GHOTIIO_DEFCORE(gdefcore_type_field_personal)
#define gdefcore_type_kind GHOTIIO_DEFCORE(gdefcore_type_kind)
#define gdefcore_values_free GHOTIIO_DEFCORE(gdefcore_values_free)

#define gdefcore_catalog_host GHOTIIO_DEFCORE(gdefcore_catalog_host)
#define gdefcore_changeset_touched_count \
  GHOTIIO_DEFCORE(gdefcore_changeset_touched_count)
#define gdefcore_changeset_touched_at \
  GHOTIIO_DEFCORE(gdefcore_changeset_touched_at)
#define gdefcore_changeset_refusal GHOTIIO_DEFCORE(gdefcore_changeset_refusal)
#define gdefcore_changeset_set_refusal \
  GHOTIIO_DEFCORE(gdefcore_changeset_set_refusal)

#define gdefcore_module_contribute GHOTIIO_DEFCORE(gdefcore_module_contribute)
#define gdefcore_module_contributions \
  GHOTIIO_DEFCORE(gdefcore_module_contributions)
#define gdefcore_module_contributions_free \
  GHOTIIO_DEFCORE(gdefcore_module_contributions_free)

#define gdefcore_template_contract_open \
  GHOTIIO_DEFCORE(gdefcore_template_contract_open)
#define gdefcore_template_contract_close \
  GHOTIIO_DEFCORE(gdefcore_template_contract_close)
#define gdefcore_template_contract_version \
  GHOTIIO_DEFCORE(gdefcore_template_contract_version)
#define gdefcore_template_contract_var_count \
  GHOTIIO_DEFCORE(gdefcore_template_contract_var_count)
#define gdefcore_template_contract_var_at \
  GHOTIIO_DEFCORE(gdefcore_template_contract_var_at)
#define gdefcore_template_contract_var \
  GHOTIIO_DEFCORE(gdefcore_template_contract_var)
#define gdefcore_template_contract_fn_count \
  GHOTIIO_DEFCORE(gdefcore_template_contract_fn_count)
#define gdefcore_template_contract_fn_at \
  GHOTIIO_DEFCORE(gdefcore_template_contract_fn_at)
#define gdefcore_template_validate GHOTIIO_DEFCORE(gdefcore_template_validate)
#define gdefcore_template_preview GHOTIIO_DEFCORE(gdefcore_template_preview)
#define gdefcore_template_vet GHOTIIO_DEFCORE(gdefcore_template_vet)
#define gdefcore_template_authorize GHOTIIO_DEFCORE(gdefcore_template_authorize)
#define gdefcore_template_can_edit GHOTIIO_DEFCORE(gdefcore_template_can_edit)
#define gdefcore_template_edit_declare \
  GHOTIIO_DEFCORE(gdefcore_template_edit_declare)
#define gdefcore_template_may_edit GHOTIIO_DEFCORE(gdefcore_template_may_edit)
#define gdefcore_template_report_count \
  GHOTIIO_DEFCORE(gdefcore_template_report_count)
#define gdefcore_template_report_at GHOTIIO_DEFCORE(gdefcore_template_report_at)
#define gdefcore_template_report_text \
  GHOTIIO_DEFCORE(gdefcore_template_report_text)
#define gdefcore_template_report_free \
  GHOTIIO_DEFCORE(gdefcore_template_report_free)

#define gdefcore_plan_create \
  GHOTIIO_DEFCORE(gdefcore_plan_create)
#define gdefcore_plan_free \
  GHOTIIO_DEFCORE(gdefcore_plan_free)
#define gdefcore_plan_unsupported \
  GHOTIIO_DEFCORE(gdefcore_plan_unsupported)
#define gdefcore_plan_oom \
  GHOTIIO_DEFCORE(gdefcore_plan_oom)
#define gdefcore_plan_failed \
  GHOTIIO_DEFCORE(gdefcore_plan_failed)
#define gdefcore_plan_constant \
  GHOTIIO_DEFCORE(gdefcore_plan_constant)
#define gdefcore_plan_published \
  GHOTIIO_DEFCORE(gdefcore_plan_published)
#define gdefcore_plan_creator_is_principal \
  GHOTIIO_DEFCORE(gdefcore_plan_creator_is_principal)
#define gdefcore_plan_condition \
  GHOTIIO_DEFCORE(gdefcore_plan_condition)
#define gdefcore_plan_and \
  GHOTIIO_DEFCORE(gdefcore_plan_and)
#define gdefcore_plan_or \
  GHOTIIO_DEFCORE(gdefcore_plan_or)
#define gdefcore_plan_field_is \
  GHOTIIO_DEFCORE(gdefcore_plan_field_is)
#define gdefcore_plan_sort_field \
  GHOTIIO_DEFCORE(gdefcore_plan_sort_field)
#define GDEFCORE_Plan GHOTIIO_DEFCORE(GDEFCORE_Plan)

#define gdefcore_relation_column_field GHOTIIO_DEFCORE(gdefcore_relation_column_field)
#define gdefcore_relation_number_field GHOTIIO_DEFCORE(gdefcore_relation_number_field)
#define gdefcore_relation_add GHOTIIO_DEFCORE(gdefcore_relation_add)
#define gdefcore_relation_remove GHOTIIO_DEFCORE(gdefcore_relation_remove)
#define gdefcore_relation_version GHOTIIO_DEFCORE(gdefcore_relation_version)
#define gdefcore_relation_note_dependency GHOTIIO_DEFCORE(gdefcore_relation_note_dependency)

#define gdefcore_plan_relation_count GHOTIIO_DEFCORE(gdefcore_plan_relation_count)
#define gdefcore_plan_relation_at GHOTIIO_DEFCORE(gdefcore_plan_relation_at)

/// @endcond

#define gdefcore_routes_add_contributor GHOTIIO_DEFCORE(gdefcore_routes_add_contributor)
#define gdefcore_routes_contributor_count GHOTIIO_DEFCORE(gdefcore_routes_contributor_count)
#define gdefcore_contributor_offer GHOTIIO_DEFCORE(gdefcore_contributor_offer)
#define gdefcore_routes_offers GHOTIIO_DEFCORE(gdefcore_routes_offers)
#define gdefcore_offers_count GHOTIIO_DEFCORE(gdefcore_offers_count)
#define gdefcore_offers_at GHOTIIO_DEFCORE(gdefcore_offers_at)
#define gdefcore_offers_detail_at GHOTIIO_DEFCORE(gdefcore_offers_detail_at)
#define gdefcore_route_pattern_rank GHOTIIO_DEFCORE(gdefcore_route_pattern_rank)
#define gdefcore_offers_free GHOTIIO_DEFCORE(gdefcore_offers_free)
#define gdefcore_route_pattern_ok GHOTIIO_DEFCORE(gdefcore_route_pattern_ok)
#define gdefcore_widget_bind_text GHOTIIO_DEFCORE(gdefcore_widget_bind_text)
#define gdefcore_module_contributors GHOTIIO_DEFCORE(gdefcore_module_contributors)
#define gdefcore_module_widgets GHOTIIO_DEFCORE(gdefcore_module_widgets)
#define gdefcore_module_regions GHOTIIO_DEFCORE(gdefcore_module_regions)
#define gdefcore_module_assets GHOTIIO_DEFCORE(gdefcore_module_assets)
#define gdefcore_module_types GHOTIIO_DEFCORE(gdefcore_module_types)
#define gdefcore_module_type_registries GHOTIIO_DEFCORE(gdefcore_module_type_registries)
#define gdefcore_module_type_registries_free GHOTIIO_DEFCORE(gdefcore_module_type_registries_free)
#define gdefcore_asset_find GHOTIIO_DEFCORE(gdefcore_asset_find)
#define gdefcore_asset_url GHOTIIO_DEFCORE(gdefcore_asset_url)
#define gdefcore_asset_release GHOTIIO_DEFCORE(gdefcore_asset_release)
#define gdefcore_region_name_ok GHOTIIO_DEFCORE(gdefcore_region_name_ok)
#define gdefcore_region_declare GHOTIIO_DEFCORE(gdefcore_region_declare)
#define gdefcore_region_describe GHOTIIO_DEFCORE(gdefcore_region_describe)
#define gdefcore_region_info_free GHOTIIO_DEFCORE(gdefcore_region_info_free)
#define gdefcore_region_stage_shared GHOTIIO_DEFCORE(gdefcore_region_stage_shared)
#define gdefcore_region_stage_shared_forget GHOTIIO_DEFCORE(gdefcore_region_stage_shared_forget)
#define gdefcore_region_stage_template GHOTIIO_DEFCORE(gdefcore_region_stage_template)
#define gdefcore_region_vet GHOTIIO_DEFCORE(gdefcore_region_vet)
#define gdefcore_region_authorize GHOTIIO_DEFCORE(gdefcore_region_authorize)
#define gdefcore_region_may_edit GHOTIIO_DEFCORE(gdefcore_region_may_edit)
#define gdefcore_layout_why GHOTIIO_DEFCORE(gdefcore_layout_why)
#define gdefcore_layout_why_free GHOTIIO_DEFCORE(gdefcore_layout_why_free)
#define GDEFCORE_Layout_Why GHOTIIO_DEFCORE(GDEFCORE_Layout_Why)
#define GDEFCORE_Layout_Why_Offer GHOTIIO_DEFCORE(GDEFCORE_Layout_Why_Offer)
#define gdefcore_placement_parse GHOTIIO_DEFCORE(gdefcore_placement_parse)
#define gdefcore_placement_format GHOTIIO_DEFCORE(gdefcore_placement_format)
#define gdefcore_layout_view GHOTIIO_DEFCORE(gdefcore_layout_view)
#define gdefcore_layout_view_free GHOTIIO_DEFCORE(gdefcore_layout_view_free)
#define gdefcore_layout_stage_edit GHOTIIO_DEFCORE(gdefcore_layout_stage_edit)
#define GDEFCORE_Placement GHOTIIO_DEFCORE(GDEFCORE_Placement)
#define GDEFCORE_Layout_View GHOTIIO_DEFCORE(GDEFCORE_Layout_View)
#define GDEFCORE_Layout_Edit GHOTIIO_DEFCORE(GDEFCORE_Layout_Edit)
#define gdefcore_structure_name_ok GHOTIIO_DEFCORE(gdefcore_structure_name_ok)
#define gdefcore_structure_check GHOTIIO_DEFCORE(gdefcore_structure_check)
#define gdefcore_structure_generate GHOTIIO_DEFCORE(gdefcore_structure_generate)
#define gdefcore_structure_read GHOTIIO_DEFCORE(gdefcore_structure_read)
#define gdefcore_structure_stage GHOTIIO_DEFCORE(gdefcore_structure_stage)
#define gdefcore_structure_stage_custom GHOTIIO_DEFCORE(gdefcore_structure_stage_custom)
#define gdefcore_structure_vet GHOTIIO_DEFCORE(gdefcore_structure_vet)
#define gdefcore_structure_view GHOTIIO_DEFCORE(gdefcore_structure_view)
#define gdefcore_layout_preview GHOTIIO_DEFCORE(gdefcore_layout_preview)
#define gdefcore_layout_stage_template_carry GHOTIIO_DEFCORE(gdefcore_layout_stage_template_carry)
#define gdefcore_layout_preview_free GHOTIIO_DEFCORE(gdefcore_layout_preview_free)
#define GDEFCORE_Preview_Viewer GHOTIIO_DEFCORE(GDEFCORE_Preview_Viewer)
#define GDEFCORE_Layout_Preview GHOTIIO_DEFCORE(GDEFCORE_Layout_Preview)
#define gdefcore_structure_view_free GHOTIIO_DEFCORE(gdefcore_structure_view_free)
#define gdefcore_structure_stage_edit GHOTIIO_DEFCORE(gdefcore_structure_stage_edit)
#define gdefcore_structure_stage_record GHOTIIO_DEFCORE(gdefcore_structure_stage_record)
#define gdefcore_structure_stage_undo GHOTIIO_DEFCORE(gdefcore_structure_stage_undo)
#define gdefcore_structure_can_undo GHOTIIO_DEFCORE(gdefcore_structure_can_undo)
#define gdefcore_structure_declare GHOTIIO_DEFCORE(gdefcore_structure_declare)
#define gdefcore_structure_starting_point GHOTIIO_DEFCORE(gdefcore_structure_starting_point)
#define GDEFCORE_Structure_Cell GHOTIIO_DEFCORE(GDEFCORE_Structure_Cell)
#define GDEFCORE_Structure_Row GHOTIIO_DEFCORE(GDEFCORE_Structure_Row)
#define GDEFCORE_Structure_View GHOTIIO_DEFCORE(GDEFCORE_Structure_View)
#define GDEFCORE_Structure_Edit GHOTIIO_DEFCORE(GDEFCORE_Structure_Edit)
#define gdefcore_siteasset_name_ok GHOTIIO_DEFCORE(gdefcore_siteasset_name_ok)
#define gdefcore_siteasset_generator GHOTIIO_DEFCORE(gdefcore_siteasset_generator)
#define gdefcore_siteasset_declare GHOTIIO_DEFCORE(gdefcore_siteasset_declare)
#define gdefcore_siteasset_stage GHOTIIO_DEFCORE(gdefcore_siteasset_stage)
#define gdefcore_siteasset_stage_forget GHOTIIO_DEFCORE(gdefcore_siteasset_stage_forget)
#define gdefcore_siteasset_vet GHOTIIO_DEFCORE(gdefcore_siteasset_vet)
#define gdefcore_siteasset_authorize GHOTIIO_DEFCORE(gdefcore_siteasset_authorize)
#define gdefcore_siteasset_may_edit GHOTIIO_DEFCORE(gdefcore_siteasset_may_edit)
#define GDEFCORE_Asset GHOTIIO_DEFCORE(GDEFCORE_Asset)
#define GDEFCORE_Region_Info GHOTIIO_DEFCORE(GDEFCORE_Region_Info)
#define gdefcore_layout_widget_count GHOTIIO_DEFCORE(gdefcore_layout_widget_count)
#define gdefcore_layout_widget_at GHOTIIO_DEFCORE(gdefcore_layout_widget_at)
#define gdefcore_layout_widget_find GHOTIIO_DEFCORE(gdefcore_layout_widget_find)
#define gdefcore_layout_declare GHOTIIO_DEFCORE(gdefcore_layout_declare)
#define gdefcore_layout_check GHOTIIO_DEFCORE(gdefcore_layout_check)
#define gdefcore_layout_stage_rule GHOTIIO_DEFCORE(gdefcore_layout_stage_rule)
#define gdefcore_layout_stage_forget GHOTIIO_DEFCORE(gdefcore_layout_stage_forget)
#define gdefcore_layout_vet GHOTIIO_DEFCORE(gdefcore_layout_vet)
#define gdefcore_layout_authorize GHOTIIO_DEFCORE(gdefcore_layout_authorize)
#define gdefcore_layout_site_contributor GHOTIIO_DEFCORE(gdefcore_layout_site_contributor)
#define gdefcore_layout_select GHOTIIO_DEFCORE(gdefcore_layout_select)
#define gdefcore_layout_may_edit GHOTIIO_DEFCORE(gdefcore_layout_may_edit)
#define gdefcore_settings_declare GHOTIIO_DEFCORE(gdefcore_settings_declare)
#define gdefcore_admin_declare GHOTIIO_DEFCORE(gdefcore_admin_declare)
#define gdefcore_admin_seed GHOTIIO_DEFCORE(gdefcore_admin_seed)
#define gdefcore_settings_check GHOTIIO_DEFCORE(gdefcore_settings_check)
#define gdefcore_settings_decimal_cmp GHOTIIO_DEFCORE(gdefcore_settings_decimal_cmp)
#define gdefcore_settings_count GHOTIIO_DEFCORE(gdefcore_settings_count)
#define gdefcore_settings_at GHOTIIO_DEFCORE(gdefcore_settings_at)
#define gdefcore_settings_find GHOTIIO_DEFCORE(gdefcore_settings_find)
#define gdefcore_settings_group_count GHOTIIO_DEFCORE(gdefcore_settings_group_count)
#define gdefcore_settings_group_at GHOTIIO_DEFCORE(gdefcore_settings_group_at)
#define gdefcore_settings_get GHOTIIO_DEFCORE(gdefcore_settings_get)
#define gdefcore_settings_is_set GHOTIIO_DEFCORE(gdefcore_settings_is_set)
#define gdefcore_settings_stage GHOTIIO_DEFCORE(gdefcore_settings_stage)
#define gdefcore_settings_group_version GHOTIIO_DEFCORE(gdefcore_settings_group_version)
#define gdefcore_settings_save GHOTIIO_DEFCORE(gdefcore_settings_save)
#define gdefcore_settings_may_edit GHOTIIO_DEFCORE(gdefcore_settings_may_edit)
#define gdefcore_settings_form_html GHOTIIO_DEFCORE(gdefcore_settings_form_html)
#define gdefcore_settings_vet GHOTIIO_DEFCORE(gdefcore_settings_vet)
#define gdefcore_settings_left GHOTIIO_DEFCORE(gdefcore_settings_left)
#define gdefcore_settings_authorize GHOTIIO_DEFCORE(gdefcore_settings_authorize)
#define gdefcore_settings_export GHOTIIO_DEFCORE(gdefcore_settings_export)
#define gdefcore_settings_import GHOTIIO_DEFCORE(gdefcore_settings_import)
#define GDEFCORE_Contributor_Call GHOTIIO_DEFCORE(GDEFCORE_Contributor_Call)
#define GDEFCORE_Contributor_Fn GHOTIIO_DEFCORE(GDEFCORE_Contributor_Fn)
#define GDEFCORE_Contributor_Spec GHOTIIO_DEFCORE(GDEFCORE_Contributor_Spec)
#define GDEFCORE_Offer GHOTIIO_DEFCORE(GDEFCORE_Offer)
#define GDEFCORE_Offers GHOTIIO_DEFCORE(GDEFCORE_Offers)
#define GDEFCORE_Module_Contributor_Handler GHOTIIO_DEFCORE(GDEFCORE_Module_Contributor_Handler)
#define GDEFCORE_Widget_Sink GHOTIIO_DEFCORE(GDEFCORE_Widget_Sink)
#define GDEFCORE_Widget_Fn GHOTIIO_DEFCORE(GDEFCORE_Widget_Fn)
#define GDEFCORE_Module_Widget_Provider GHOTIIO_DEFCORE(GDEFCORE_Module_Widget_Provider)
#define GDEFCORE_Module_Contributor GHOTIIO_DEFCORE(GDEFCORE_Module_Contributor)
#define GDEFCORE_Module_Widget GHOTIIO_DEFCORE(GDEFCORE_Module_Widget)
#define GDEFCORE_Module_Declared_Contributor GHOTIIO_DEFCORE(GDEFCORE_Module_Declared_Contributor)
#define GDEFCORE_Module_Declared_Widget GHOTIIO_DEFCORE(GDEFCORE_Module_Declared_Widget)
#define GDEFCORE_Module_Asset GHOTIIO_DEFCORE(GDEFCORE_Module_Asset)
#define GDEFCORE_Module_Declared_Asset GHOTIIO_DEFCORE(GDEFCORE_Module_Declared_Asset)
#define GDEFCORE_Layout_Widget GHOTIIO_DEFCORE(GDEFCORE_Layout_Widget)
#define GDEFCORE_Layout_Rule GHOTIIO_DEFCORE(GDEFCORE_Layout_Rule)
#define GDEFCORE_Layout_Hook GHOTIIO_DEFCORE(GDEFCORE_Layout_Hook)

#define GDEFCORE_Blob_Store GHOTIIO_DEFCORE(GDEFCORE_Blob_Store)
#define GDEFCORE_Upload_Policy GHOTIIO_DEFCORE(GDEFCORE_Upload_Policy)
#define GDEFCORE_Upload_File GHOTIIO_DEFCORE(GDEFCORE_Upload_File)
#define gdefcore_upload_declare GHOTIIO_DEFCORE(gdefcore_upload_declare)
#define gdefcore_upload_name_ok GHOTIIO_DEFCORE(gdefcore_upload_name_ok)
#define gdefcore_upload_media_ok GHOTIIO_DEFCORE(gdefcore_upload_media_ok)
#define gdefcore_upload_stage GHOTIIO_DEFCORE(gdefcore_upload_stage)
#define gdefcore_upload_references GHOTIIO_DEFCORE(gdefcore_upload_references)
#define gdefcore_upload_field_ok GHOTIIO_DEFCORE(gdefcore_upload_field_ok)
#define gdefcore_upload_sweep GHOTIIO_DEFCORE(gdefcore_upload_sweep)
#define gdefcore_upload_read GHOTIIO_DEFCORE(gdefcore_upload_read)
#define gdefcore_upload_file_name GHOTIIO_DEFCORE(gdefcore_upload_file_name)
#define gdefcore_upload_file_media GHOTIIO_DEFCORE(gdefcore_upload_file_media)
#define gdefcore_upload_file_bytes GHOTIIO_DEFCORE(gdefcore_upload_file_bytes)
#define gdefcore_upload_file_size GHOTIIO_DEFCORE(gdefcore_upload_file_size)
#define gdefcore_upload_file_free GHOTIIO_DEFCORE(gdefcore_upload_file_free)

#define gdefcore_view_declare GHOTIIO_DEFCORE(gdefcore_view_declare)
#define gdefcore_view_declare_edit GHOTIIO_DEFCORE(gdefcore_view_declare_edit)
#define gdefcore_view_authorize GHOTIIO_DEFCORE(gdefcore_view_authorize)
#define gdefcore_view_may_edit GHOTIIO_DEFCORE(gdefcore_view_may_edit)
#define gdefcore_view_validate GHOTIIO_DEFCORE(gdefcore_view_validate)
#define gdefcore_view_stage GHOTIIO_DEFCORE(gdefcore_view_stage)
#define gdefcore_view_names GHOTIIO_DEFCORE(gdefcore_view_names)
#define gdefcore_view_names_free GHOTIIO_DEFCORE(gdefcore_view_names_free)
#define gdefcore_view_get GHOTIIO_DEFCORE(gdefcore_view_get)
#define gdefcore_view_def_free GHOTIIO_DEFCORE(gdefcore_view_def_free)
#define gdefcore_view_run GHOTIIO_DEFCORE(gdefcore_view_run)
#define gdefcore_view_result_format GHOTIIO_DEFCORE(gdefcore_view_result_format)
#define gdefcore_view_result_rows GHOTIIO_DEFCORE(gdefcore_view_result_rows)
#define gdefcore_view_result_total GHOTIIO_DEFCORE(gdefcore_view_result_total)
#define gdefcore_view_result_columns GHOTIIO_DEFCORE(gdefcore_view_result_columns)
#define gdefcore_view_result_label GHOTIIO_DEFCORE(gdefcore_view_result_label)
#define gdefcore_view_result_id GHOTIIO_DEFCORE(gdefcore_view_result_id)
#define gdefcore_view_result_cell GHOTIIO_DEFCORE(gdefcore_view_result_cell)
#define gdefcore_view_result_text GHOTIIO_DEFCORE(gdefcore_view_result_text)
#define gdefcore_view_result_free GHOTIIO_DEFCORE(gdefcore_view_result_free)
#define gdefcore_view_operators GHOTIIO_DEFCORE(gdefcore_view_operators)
#define gdefcore_viewdef_delete GHOTIIO_DEFCORE(gdefcore_viewdef_delete)
#define gdefcore_view_formatters GHOTIIO_DEFCORE(gdefcore_view_formatters)
#define GDEFCORE_View_Source GHOTIIO_DEFCORE(GDEFCORE_View_Source)
#define GDEFCORE_View_Format GHOTIIO_DEFCORE(GDEFCORE_View_Format)
#define GDEFCORE_View_Column GHOTIIO_DEFCORE(GDEFCORE_View_Column)
#define GDEFCORE_View_Arg GHOTIIO_DEFCORE(GDEFCORE_View_Arg)
#define GDEFCORE_View_Def GHOTIIO_DEFCORE(GDEFCORE_View_Def)
#define GDEFCORE_View_Param GHOTIIO_DEFCORE(GDEFCORE_View_Param)
#define GDEFCORE_View_Result GHOTIIO_DEFCORE(GDEFCORE_View_Result)
#define gdefcore_language_tag GHOTIIO_DEFCORE(gdefcore_language_tag)
#define gdefcore_language_default GHOTIIO_DEFCORE(gdefcore_language_default)
#define gdefcore_language_declared GHOTIIO_DEFCORE(gdefcore_language_declared)
#define gdefcore_language_method_builtin \
  GHOTIIO_DEFCORE(gdefcore_language_method_builtin)
#define gdefcore_language_call_host GHOTIIO_DEFCORE(gdefcore_language_call_host)
#define gdefcore_language_call_path GHOTIIO_DEFCORE(gdefcore_language_call_path)
#define gdefcore_language_call_query \
  GHOTIIO_DEFCORE(gdefcore_language_call_query)
#define gdefcore_language_call_parameter \
  GHOTIIO_DEFCORE(gdefcore_language_call_parameter)
#define gdefcore_language_call_cookie \
  GHOTIIO_DEFCORE(gdefcore_language_call_cookie)
#define gdefcore_language_call_header \
  GHOTIIO_DEFCORE(gdefcore_language_call_header)
#define gdefcore_language_call_principal \
  GHOTIIO_DEFCORE(gdefcore_language_call_principal)
#define gdefcore_language_call_match \
  GHOTIIO_DEFCORE(gdefcore_language_call_match)
#define gdefcore_language_report_tag \
  GHOTIIO_DEFCORE(gdefcore_language_report_tag)
#define gdefcore_language_report_prefix \
  GHOTIIO_DEFCORE(gdefcore_language_report_prefix)
#define gdefcore_language_report_vary \
  GHOTIIO_DEFCORE(gdefcore_language_report_vary)
#define gdefcore_language_report_uncacheable \
  GHOTIIO_DEFCORE(gdefcore_language_report_uncacheable)
#define gdefcore_language_choose GHOTIIO_DEFCORE(gdefcore_language_choose)
#define gdefcore_language_negotiate GHOTIIO_DEFCORE(gdefcore_language_negotiate)
#define gdefcore_language_path_relative \
  GHOTIIO_DEFCORE(gdefcore_language_path_relative)
#define gdefcore_language_excluded_count \
  GHOTIIO_DEFCORE(gdefcore_language_excluded_count)
#define gdefcore_language_excluded_at \
  GHOTIIO_DEFCORE(gdefcore_language_excluded_at)
#define gdefcore_language_path_excluded \
  GHOTIIO_DEFCORE(gdefcore_language_path_excluded)
#define gdefcore_language_segment_reserved \
  GHOTIIO_DEFCORE(gdefcore_language_segment_reserved)
#define gdefcore_lang_declared GHOTIIO_DEFCORE(gdefcore_lang_declared)
#define gdefcore_lang_chain_in GHOTIIO_DEFCORE(gdefcore_lang_chain_in)
#define gdefcore_lang_method_list GHOTIIO_DEFCORE(gdefcore_lang_method_list)
#define gdefcore_lang_prefix_list GHOTIIO_DEFCORE(gdefcore_lang_prefix_list)
#define gdefcore_lang_accept_parse GHOTIIO_DEFCORE(gdefcore_lang_accept_parse)
#define gdefcore_lang_switch GHOTIIO_DEFCORE(gdefcore_lang_switch)
#define gdefcore_module_language_visit \
  GHOTIIO_DEFCORE(gdefcore_module_language_visit)
#define gdefcore_viewrun GHOTIIO_DEFCORE(gdefcore_viewrun)
#define gdefcore_viewrun_def GHOTIIO_DEFCORE(gdefcore_viewrun_def)
#define gdefcore_viewrun_result_free \
  GHOTIIO_DEFCORE(gdefcore_viewrun_result_free)
#define gdefcore_viewrun_add_budget \
  GHOTIIO_DEFCORE(gdefcore_viewrun_add_budget)
#define gdefcore_module_view_budget \
  GHOTIIO_DEFCORE(gdefcore_module_view_budget)
#define gdefcore_viewdef_published \
  GHOTIIO_DEFCORE(gdefcore_viewdef_published)
#define gdefcore_host_add_language_method \
  GHOTIIO_DEFCORE(gdefcore_host_add_language_method)
#define gdefcore_language_methods GHOTIIO_DEFCORE(gdefcore_language_methods)
#define gdefcore_lang_host_list GHOTIIO_DEFCORE(gdefcore_lang_host_list)
#define gdefcore_lang_hosts_rule GHOTIIO_DEFCORE(gdefcore_lang_hosts_rule)
#define gdefcore_language_reference_set_host \
  GHOTIIO_DEFCORE(gdefcore_language_reference_set_host)
#define gdefcore_lang_switch_free GHOTIIO_DEFCORE(gdefcore_lang_switch_free)
#define gdefcore_lang_prefix_collision \
  GHOTIIO_DEFCORE(gdefcore_lang_prefix_collision)
#define gdefcore_lang_module_collision \
  GHOTIIO_DEFCORE(gdefcore_lang_module_collision)
#define gdefcore_lang_alias_collision \
  GHOTIIO_DEFCORE(gdefcore_lang_alias_collision)
#define gdefcore_form_alias_check GHOTIIO_DEFCORE(gdefcore_form_alias_check)
#define GDEFCORE_Language_Header_Fn GHOTIIO_DEFCORE(GDEFCORE_Language_Header_Fn)
#define GDEFCORE_Language_Input GHOTIIO_DEFCORE(GDEFCORE_Language_Input)
#define GDEFCORE_Language_Choice GHOTIIO_DEFCORE(GDEFCORE_Language_Choice)
#define GDEFCORE_Language_Call GHOTIIO_DEFCORE(GDEFCORE_Language_Call)
#define GDEFCORE_Language_Method GHOTIIO_DEFCORE(GDEFCORE_Language_Method)
#define gdefcore_language_call_scheme \
  GHOTIIO_DEFCORE(gdefcore_language_call_scheme)
#define gdefcore_language_call_port GHOTIIO_DEFCORE(gdefcore_language_call_port)
#define gdefcore_language_reference_path \
  GHOTIIO_DEFCORE(gdefcore_language_reference_path)
#define gdefcore_language_reference_add_prefix \
  GHOTIIO_DEFCORE(gdefcore_language_reference_add_prefix)
#define gdefcore_language_reference_remove_prefix \
  GHOTIIO_DEFCORE(gdefcore_language_reference_remove_prefix)
#define gdefcore_language_reference_set_parameter \
  GHOTIIO_DEFCORE(gdefcore_language_reference_set_parameter)
#define gdefcore_language_link GHOTIIO_DEFCORE(gdefcore_language_link)
#define gdefcore_request_language_path \
  GHOTIIO_DEFCORE(gdefcore_request_language_path)
#define gdefcore_request_language_query \
  GHOTIIO_DEFCORE(gdefcore_request_language_query)
#define gdefcore_lang_links_key GHOTIIO_DEFCORE(gdefcore_lang_links_key)
#define gdefcore_request_keep_links GHOTIIO_DEFCORE(gdefcore_request_keep_links)
#define gdefcore_request_links GHOTIIO_DEFCORE(gdefcore_request_links)
#define GDEFCORE_Language_Reference GHOTIIO_DEFCORE(GDEFCORE_Language_Reference)
#define GDEFCORE_Accept_Range GHOTIIO_DEFCORE(GDEFCORE_Accept_Range)
#define gdefcore_lang_canon GHOTIIO_DEFCORE(gdefcore_lang_canon)
#define gdefcore_lang_list GHOTIIO_DEFCORE(gdefcore_lang_list)
#define gdefcore_lang_method_name_shape GHOTIIO_DEFCORE(gdefcore_lang_method_name_shape)
#define gdefcore_lang_chain GHOTIIO_DEFCORE(gdefcore_lang_chain)
#define gdefcore_language_copies_apply GHOTIIO_DEFCORE(gdefcore_language_copies_apply)
#define gdefcore_language_copies_run GHOTIIO_DEFCORE(gdefcore_language_copies_run)
#define gdefcore_language_copies_state GHOTIIO_DEFCORE(gdefcore_language_copies_state)
#define GDEFCORE_Language_Copy GHOTIIO_DEFCORE(Language_Copy)
#define gdefcore_lang_read_chain GHOTIIO_DEFCORE(gdefcore_lang_read_chain)
#define gdefcore_request_declared GHOTIIO_DEFCORE(gdefcore_request_declared)
#define gdefcore_request_keep_declared \
  GHOTIIO_DEFCORE(gdefcore_request_keep_declared)
#define gdefcore_request_set_language \
  GHOTIIO_DEFCORE(gdefcore_request_set_language)
#define gdefcore_request_language GHOTIIO_DEFCORE(gdefcore_request_language)
#define gdefcore_tree_value_language \
  GHOTIIO_DEFCORE(gdefcore_tree_value_language)
#define gdefcore_tree_list_language GHOTIIO_DEFCORE(gdefcore_tree_list_language)
#define gdefcore_ent_tree_set_value_lang \
  GHOTIIO_DEFCORE(gdefcore_ent_tree_set_value_lang)
#define gdefcore_ent_tree_set_list_lang \
  GHOTIIO_DEFCORE(gdefcore_ent_tree_set_list_lang)
#define gdefcore_ent_resolved_tree GHOTIIO_DEFCORE(gdefcore_ent_resolved_tree)
#define gdefcore_ent_tree_values GHOTIIO_DEFCORE(gdefcore_ent_tree_values)
#define gdefcore_ent_values_resolved                                           \
  GHOTIIO_DEFCORE(gdefcore_ent_values_resolved)
#define gdefcore_ent_compose_chain GHOTIIO_DEFCORE(gdefcore_ent_compose_chain)
#define gdefcore_plan_read_source GHOTIIO_DEFCORE(gdefcore_plan_read_source)
#define gdefcore_condition_validate_view \
  GHOTIIO_DEFCORE(gdefcore_condition_validate_view)
#define gdefcore_condition_canonical_mapped \
  GHOTIIO_DEFCORE(gdefcore_condition_canonical_mapped)
#define gdefcore_condition_view_principal \
  GHOTIIO_DEFCORE(gdefcore_condition_view_principal)
#define gdefcore_condition_view_word \
  GHOTIIO_DEFCORE(gdefcore_condition_view_word)
#define gdefcore_access_action_declared \
  GHOTIIO_DEFCORE(gdefcore_access_action_declared)
#define gdefcore_access_versions_drop \
  GHOTIIO_DEFCORE(gdefcore_access_versions_drop)
#define gdefcore_decl_path_check GHOTIIO_DEFCORE(gdefcore_decl_path_check)
#define gdefcore_decl_paths GHOTIIO_DEFCORE(gdefcore_decl_paths)
#define gdefcore_decl_filters GHOTIIO_DEFCORE(gdefcore_decl_filters)
#define gdefcore_module_paths GHOTIIO_DEFCORE(gdefcore_module_paths)
#define gdefcore_module_paths_each \
  GHOTIIO_DEFCORE(gdefcore_module_paths_each)
#define gdefcore_module_filters GHOTIIO_DEFCORE(gdefcore_module_filters)
#define gdefcore_module_path_provider \
  GHOTIIO_DEFCORE(gdefcore_module_path_provider)
#define gdefcore_viewdef_check_path \
  GHOTIIO_DEFCORE(gdefcore_viewdef_check_path)
#define gdefcore_viewdef_check_filter \
  GHOTIIO_DEFCORE(gdefcore_viewdef_check_filter)
#define gdefcore_viewdef_init \
  GHOTIIO_DEFCORE(gdefcore_viewdef_init)
#define gdefcore_viewdef_validate \
  GHOTIIO_DEFCORE(gdefcore_viewdef_validate)
#define gdefcore_viewdef_explain \
  GHOTIIO_DEFCORE(gdefcore_viewdef_explain)
#define gdefcore_viewdef_declare \
  GHOTIIO_DEFCORE(gdefcore_viewdef_declare)
#define gdefcore_viewdef_stage \
  GHOTIIO_DEFCORE(gdefcore_viewdef_stage)
#define gdefcore_viewdef_get \
  GHOTIIO_DEFCORE(gdefcore_viewdef_get)
#define gdefcore_viewdef_def_free \
  GHOTIIO_DEFCORE(gdefcore_viewdef_def_free)
#define gdefcore_viewdef_names \
  GHOTIIO_DEFCORE(gdefcore_viewdef_names)
#define gdefcore_viewdef_names_free \
  GHOTIIO_DEFCORE(gdefcore_viewdef_names_free)
#define gdefcore_viewdef_resolve \
  GHOTIIO_DEFCORE(gdefcore_viewdef_resolve)
#define gdefcore_viewdef_vet \
  GHOTIIO_DEFCORE(gdefcore_viewdef_vet)
#define gdefcore_viewdef_templates_lost \
  GHOTIIO_DEFCORE(gdefcore_viewdef_templates_lost)
#define gdefcore_viewdef_may_run \
  GHOTIIO_DEFCORE(gdefcore_viewdef_may_run)
#define gdefcore_viewdef_path_parse \
  GHOTIIO_DEFCORE(gdefcore_viewdef_path_parse)
#define gdefcore_viewdef_resolve_from \
  GHOTIIO_DEFCORE(gdefcore_viewdef_resolve_from)
#define gdefcore_viewdef_resolved_destroy \
  GHOTIIO_DEFCORE(gdefcore_viewdef_resolved_destroy)
#define gdefcore_viewdef_explain_of \
  GHOTIIO_DEFCORE(gdefcore_viewdef_explain_of)
#define gdefcore_viewdef_bind \
  GHOTIIO_DEFCORE(gdefcore_viewdef_bind)
#define gdefcore_viewdef_lower \
  GHOTIIO_DEFCORE(gdefcore_viewdef_lower)
#define gdefcore_viewdef_query_free \
  GHOTIIO_DEFCORE(gdefcore_viewdef_query_free)
#define gdefcore_viewdef_prepare \
  GHOTIIO_DEFCORE(gdefcore_viewdef_prepare)
#define gdefcore_viewdef_limit_reason \
  GHOTIIO_DEFCORE(gdefcore_viewdef_limit_reason)
#define gdefcore_viewdef_fetched \
  GHOTIIO_DEFCORE(gdefcore_viewdef_fetched)
#define gdefcore_viewdef_rows_free \
  GHOTIIO_DEFCORE(gdefcore_viewdef_rows_free)
#define gdefcore_plan_view_condition \
  GHOTIIO_DEFCORE(gdefcore_plan_view_condition)
#define gdefcore_plan_memory GHOTIIO_DEFCORE(gdefcore_plan_memory)
#define gdefcore_condition_narrowing_uses \
  GHOTIIO_DEFCORE(gdefcore_condition_narrowing_uses)
#define GDEFCORE_Chain GHOTIIO_DEFCORE(GDEFCORE_Chain)
#define gdefcore_ent_tree_value_lang                                           \
  GHOTIIO_DEFCORE(gdefcore_ent_tree_value_lang)
#define GDEFCORE_TreeLang GHOTIIO_DEFCORE(GDEFCORE_TreeLang)

#endif /* GHOTI_IO_GDEFCORE_NAMESPACE_H */
