coredcc_test(test_base_assert SOURCES base/test_assert.cc DEPS coredcc_base)
coredcc_test(test_base_status SOURCES base/test_status.cc DEPS coredcc_base)
coredcc_test(test_base_id SOURCES base/test_id.cc DEPS coredcc_base)
coredcc_test(test_base_handle_pool SOURCES base/test_handle_pool.cc DEPS coredcc_base)
coredcc_test(test_base_signal SOURCES base/test_signal.cc DEPS coredcc_base)
coredcc_test(test_base_runtime SOURCES base/test_runtime.cc DEPS coredcc_base)
coredcc_test(test_base_kit SOURCES base/test_kit.cc DEPS coredcc_base)
coredcc_test(test_base_bytes SOURCES base/test_bytes.cc DEPS coredcc_base)
coredcc_test(test_base_text SOURCES base/test_text.cc DEPS coredcc_base)
coredcc_test(test_base_json_writer SOURCES base/test_json_writer.cc DEPS coredcc_base)
coredcc_test(test_base_iface SOURCES base/test_iface.cc DEPS coredcc_base)
coredcc_test(test_base_iface_rules SOURCES base/test_iface_rules.cc DEPS coredcc_base)
coredcc_test(test_bvh_kernels SOURCES bvh/test_bvh_kernels.cc DEPS coredcc_bvh)
coredcc_test(test_bvh_build SOURCES bvh/test_bvh_build.cc DEPS coredcc_bvh)
coredcc_test(test_bvh_refit SOURCES bvh/test_bvh_refit.cc DEPS coredcc_bvh)
coredcc_test(test_bvh_any_source SOURCES bvh/test_bvh_any_source.cc DEPS coredcc_bind coredcc_bvh)
coredcc_test(test_bvh_queries SOURCES bvh/test_bvh_queries.cc DEPS coredcc_bvh)
coredcc_test(test_scene_models SOURCES scene/test_scene_models.cc DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_solve SOURCES scene/test_scene_solve.cc DEPS coredcc_scene)
coredcc_test(test_scene_scale SOURCES scene/test_scene_scale.cc DEPS coredcc_scene)
coredcc_test(test_scene_aspects SOURCES scene/test_scene_aspects.cc DEPS coredcc_scene coredcc_graph)
coredcc_test(test_scene_mixed SOURCES scene/test_scene_mixed.cc DEPS coredcc_scene)
coredcc_test(test_scene_many SOURCES scene/test_scene_many.cc DEPS coredcc_scene)
coredcc_test(test_scene_growth SERIAL SOURCES scene/test_scene_growth.cc DEPS coredcc_scene)
coredcc_test(test_scene_relations SOURCES scene/test_scene_relations.cc DEPS coredcc_scene)
coredcc_test(test_scene_eval SOURCES scene/test_scene_eval.cc DEPS coredcc_scene)
coredcc_test(test_scene_cache SOURCES scene/test_scene_cache.cc DEPS coredcc_scene)
coredcc_test(test_scene_paths SOURCES scene/test_scene_paths.cc DEPS coredcc_scene)
coredcc_test(test_scene_membership SOURCES scene/test_scene_membership.cc DEPS coredcc_scene)
coredcc_test(test_scene_transforms SOURCES scene/test_scene_transforms.cc DEPS coredcc_scene)
coredcc_test(test_scene_outline SOURCES scene/test_scene_outline.cc DEPS coredcc_scene)
coredcc_test(test_scene_documents SOURCES scene/test_scene_documents.cc DEPS coredcc_scene)
coredcc_test(test_scene_objects SOURCES scene/test_scene_objects.cc DEPS coredcc_scene)
coredcc_test(test_scene_rerun SOURCES scene/test_scene_rerun.cc DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_custom SOURCES scene/test_scene_custom.cc DEPS coredcc_scene)
coredcc_test(test_unit_families SOURCES scene/test_unit_families.cc DEPS coredcc_scene)
coredcc_test(test_scene_custom_edit SOURCES scene/test_scene_custom_edit.cc DEPS coredcc_scene)
coredcc_test(test_scene_custom_undo SOURCES scene/test_scene_custom_undo.cc DEPS coredcc_scene)
coredcc_test(test_scene_attachments SOURCES scene/test_scene_attachments.cc DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_custom_io SOURCES scene/test_scene_custom_io.cc DEPS coredcc_scene)
coredcc_test(test_scene_custom_newer SOURCES scene/test_scene_custom_newer.cc DEPS coredcc_scene)
# STATIC: it replaces operator new, which the shared library's allocations would bypass.
coredcc_test(test_scene_custom_hostile STATIC SOURCES scene/test_scene_custom_hostile.cc DEPS coredcc_scene)
coredcc_test(test_scene_custom_pointer_list SOURCES scene/test_scene_custom_pointer_list.cc DEPS coredcc_scene)
coredcc_test(test_scene_custom_pointer_io SOURCES scene/test_scene_custom_pointer_io.cc DEPS coredcc_scene)
coredcc_test(test_scene_custom_pointer SOURCES scene/test_scene_custom_pointer.cc DEPS coredcc_scene coredcc_layout)
coredcc_test(test_scene_optional SOURCES scene/test_scene_optional.cc DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_pick SOURCES scene/test_scene_pick.cc DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_geometry
  SOURCES scene/test_scene_geometry.cc "${PROJECT_SOURCE_DIR}/source/coredcc/testapp/boxes.cc"
  DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_geometry_changes SOURCES scene/test_scene_geometry_changes.cc DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_geometry_materials SOURCES scene/test_scene_geometry_materials.cc
  DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_active_attributes SOURCES scene/test_scene_active_attributes.cc
  DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_active_attributes_io SOURCES scene/test_scene_active_attributes_io.cc
  DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_active_resolve SOURCES scene/test_scene_active_resolve.cc
  DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_geometry_tangents SOURCES scene/test_scene_geometry_tangents.cc
  DEPS coredcc_bind coredcc_scene coredcc_mikktspace)
coredcc_test(test_scene_instances
  SOURCES scene/test_scene_instances.cc "${PROJECT_SOURCE_DIR}/source/coredcc/testapp/box_row.cc"
    "${PROJECT_SOURCE_DIR}/source/coredcc/testapp/boxes.cc"
  DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_instance_pick
  SOURCES scene/test_scene_instance_pick.cc
    "${PROJECT_SOURCE_DIR}/source/coredcc/testapp/box_row.cc"
    "${PROJECT_SOURCE_DIR}/source/coredcc/testapp/boxes.cc"
  DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_queries SOURCES scene/test_scene_queries.cc DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_rank SOURCES scene/test_scene_rank.cc DEPS coredcc_bind coredcc_scene)
coredcc_test(test_scene_io SOURCES scene/test_scene_io.cc DEPS coredcc_scene)
coredcc_test(test_scene_formats SOURCES scene/test_scene_formats.cc DEPS coredcc_scene)
coredcc_test(test_scene_object_versions SOURCES scene/test_scene_object_versions.cc DEPS coredcc_scene)
coredcc_test(test_scene_object_load_cost SOURCES scene/test_scene_object_load_cost.cc DEPS coredcc_scene)
coredcc_test(test_scene_object_layouts SOURCES scene/test_scene_object_layouts.cc DEPS coredcc_scene)
coredcc_test(test_scene_object_schema SOURCES scene/test_scene_object_schema.cc DEPS coredcc_scene)
coredcc_test(test_scene_overrides SOURCES scene/test_scene_overrides.cc DEPS coredcc_scene)
coredcc_test(test_scene_locks SOURCES scene/test_scene_locks.cc DEPS coredcc_scene)
coredcc_test(test_scene_drag SOURCES scene/test_scene_drag.cc DEPS coredcc_scene)
coredcc_test(test_scene_bulk SOURCES scene/test_scene_bulk.cc DEPS coredcc_scene)
coredcc_test(test_scene_duplicate SOURCES scene/test_scene_duplicate.cc DEPS coredcc_scene)
coredcc_test(test_scene_units SOURCES scene/test_scene_units.cc DEPS coredcc_scene)
coredcc_test(test_scene_bvh SOURCES scene/test_scene_bvh.cc DEPS coredcc_scene)
coredcc_test(test_scene_prepare SOURCES scene/test_scene_prepare.cc DEPS coredcc_scene)
coredcc_test(test_scene_incremental SOURCES scene/test_scene_incremental.cc DEPS coredcc_scene)
coredcc_test(test_scene_places SOURCES scene/test_scene_places.cc DEPS coredcc_scene)
coredcc_test(test_scene_walk SOURCES scene/test_scene_walk.cc DEPS coredcc_scene)
coredcc_test(test_drive_nodes SOURCES drive/test_drive_nodes.cc DEPS coredcc_drive)
coredcc_test(test_drive_basic SOURCES drive/test_drive_basic.cc DEPS coredcc_drive)
coredcc_test(test_drive_provider SOURCES drive/test_drive_provider.cc DEPS coredcc_drive)
coredcc_test(test_drive_review SOURCES drive/test_drive_review.cc DEPS coredcc_drive)
coredcc_test(test_drive_list SOURCES drive/test_drive_list.cc DEPS coredcc_drive)
coredcc_test(test_drive_relations SOURCES drive/test_drive_relations.cc DEPS coredcc_drive)
coredcc_test(test_relations_readers SOURCES drive/test_relations_readers.cc DEPS coredcc_drive)
coredcc_test(test_relations_scene_readers SOURCES drive/test_relations_scene_readers.cc DEPS coredcc_drive)
coredcc_test(test_relations_sticky SOURCES drive/test_relations_sticky.cc DEPS coredcc_drive)
coredcc_test(test_drive_sync SOURCES drive/test_drive_sync.cc DEPS coredcc_drive)
coredcc_test(test_drive_files SOURCES drive/test_drive_files.cc DEPS coredcc_drive)
coredcc_test(test_drive_assign SOURCES drive/test_drive_assign.cc DEPS coredcc_drive)
coredcc_test(test_drive_random SOURCES drive/test_drive_random.cc DEPS coredcc_drive)
coredcc_test(test_drive_color SOURCES drive/test_drive_color.cc DEPS coredcc_drive)
coredcc_test(test_drive_facades SOURCES drive/test_drive_facades.cc DEPS coredcc_bind)
coredcc_test(test_draw_view SOURCES draw/test_view.cc DEPS coredcc_draw)
coredcc_test(test_props_value SOURCES props/test_value.cc DEPS coredcc_props)
coredcc_test(test_props_def SOURCES props/test_def.cc DEPS coredcc_props)
coredcc_test(test_props_value_compound SOURCES props/test_value_compound.cc DEPS coredcc_props)
coredcc_test(test_props_value_compound_files SOURCES props/test_value_compound_files.cc DEPS coredcc_props)
coredcc_test(test_props_units SOURCES props/test_units.cc DEPS coredcc_props)
coredcc_test(test_props_def_data SOURCES props/test_def_data.cc DEPS coredcc_props)
coredcc_test(test_props_unit_settings SOURCES props/test_unit_settings.cc DEPS coredcc_props)
coredcc_test(test_props_value_io SOURCES props/test_value_io.cc DEPS coredcc_props)
coredcc_test(test_props_optional SOURCES props/test_optional.cc DEPS coredcc_props)
coredcc_test(test_parse_path SOURCES parse/test_path.cc DEPS coredcc_parse)
coredcc_test(test_parse_invocation SOURCES parse/test_invocation.cc DEPS coredcc_parse)
coredcc_test(test_parse_fuzz SOURCES parse/test_fuzz.cc DEPS coredcc_parse)
coredcc_test(test_layout_xml SOURCES layout/test_xml.cc DEPS coredcc_layout)
coredcc_test(test_layout_xml_versions SOURCES layout/test_xml_versions.cc DEPS coredcc_layout)
coredcc_test(test_layout_builder SOURCES layout/test_builder.cc DEPS coredcc_layout)
coredcc_test(test_layout_validate SERIAL SOURCES layout/test_validate.cc DEPS coredcc_layout)
# Its 20 s limit failed on CI's native-msvc-debug with the BVH tests beside it, so it runs alone.
set_tests_properties(test_layout_validate PROPERTIES RUN_SERIAL TRUE)
coredcc_test(test_layout_hostile SERIAL SOURCES layout/test_hostile.cc DEPS coredcc_layout)
coredcc_test(test_lib_library SOURCES lib/test_library.cc DEPS coredcc_lib)
coredcc_test(test_lib_lifetime SOURCES lib/test_lifetime.cc DEPS coredcc_lib)
coredcc_test(test_lib_block_io SOURCES lib/test_block_io.cc DEPS coredcc_lib)
coredcc_test(test_lib_block_values SOURCES lib/test_block_values.cc DEPS coredcc_lib)
coredcc_test(test_lib_kept_pointers SOURCES lib/test_kept_pointers.cc DEPS coredcc_lib)
coredcc_test(test_lib_ref_cells SOURCES lib/test_ref_cells.cc DEPS coredcc_lib)
coredcc_test(test_lib_placeholder SOURCES lib/test_placeholder.cc DEPS coredcc_lib)
coredcc_test(test_lib_attachment SOURCES lib/test_attachment.cc DEPS coredcc_lib)
coredcc_test(test_lib_library_save SOURCES lib/test_library_save.cc DEPS coredcc_lib)
coredcc_test(test_lib_library_load SOURCES lib/test_library_load.cc DEPS coredcc_lib)
coredcc_test(test_lib_append SOURCES lib/test_append.cc DEPS coredcc_lib)
coredcc_test(test_lib_duplicate SOURCES lib/test_duplicate.cc DEPS coredcc_lib)
coredcc_test(test_lib_io_review SOURCES lib/test_io_review.cc DEPS coredcc_lib)
coredcc_test(test_lib_type_aliases SOURCES lib/test_type_aliases.cc DEPS coredcc_lib)
coredcc_test(test_lib_io_review_save SOURCES lib/test_io_review_save.cc DEPS coredcc_lib)
coredcc_test(test_lib_adopt SOURCES lib/test_adopt.cc DEPS coredcc_lib)
coredcc_test(test_lib_library_hostile SOURCES lib/test_library_hostile.cc DEPS coredcc_lib)
coredcc_test(test_lib_relations_index SOURCES lib/test_relations_index.cc DEPS coredcc_lib)
coredcc_test(test_lib_change_log SOURCES lib/test_change_log.cc DEPS coredcc_scene)
coredcc_test(test_lib_payload_schema SOURCES lib/test_payload_schema.cc DEPS coredcc_lib)
coredcc_test(test_lib_fields SOURCES lib/test_fields.cc DEPS coredcc_lib)
coredcc_test(test_lib_fields_unread SOURCES lib/test_fields_unread.cc DEPS coredcc_lib)
coredcc_test(test_lib_fields_stored SOURCES lib/test_fields_stored.cc DEPS coredcc_lib)
coredcc_test(test_lib_fields_hostile SOURCES lib/test_fields_hostile.cc DEPS coredcc_lib)
coredcc_test(test_lib_fields_alias SOURCES lib/test_fields_alias.cc DEPS coredcc_lib)
coredcc_test(test_lib_schema_walkthroughs SOURCES lib/test_schema_walkthroughs.cc DEPS coredcc_lib)
coredcc_test(test_lib_fields_migrate SOURCES lib/test_fields_migrate.cc DEPS coredcc_lib)
coredcc_test(test_lib_fields_migrate_keep SOURCES lib/test_fields_migrate_keep.cc DEPS coredcc_lib)
coredcc_test(test_lib_fields_migrate_hostile SOURCES lib/test_fields_migrate_hostile.cc DEPS coredcc_lib)
coredcc_test(test_lib_field_meta SOURCES lib/test_field_meta.cc DEPS coredcc_lib)
coredcc_test(test_lib_read_fields SOURCES lib/test_read_fields.cc DEPS coredcc_lib)
coredcc_test(test_lib_read_fields_checks SOURCES lib/test_read_fields_checks.cc DEPS coredcc_lib)
coredcc_test(test_lib_kits_chunk SOURCES lib/test_kits_chunk.cc DEPS coredcc_lib)
coredcc_test(test_lib_payload_schema_hostile SOURCES lib/test_payload_schema_hostile.cc
  DEPS coredcc_lib)
# The version 1 fixture (tests/fixtures/README.md) is compiled in as bytes: the WASM tests
# can't read the source tree, and a path in a compile definition would differ between the
# checkouts that share the build cache.
set(_v1 "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/library_v1.cdcclib")
file(READ "${_v1}" _hex HEX)
string(LENGTH "${_hex}" _n)
set(_inc "")
set(_at 0)
while(_at LESS _n)
  string(SUBSTRING "${_hex}" ${_at} 64 _line)
  string(REGEX REPLACE "(..)" "0x\\1," _line "${_line}")
  string(APPEND _inc "${_line}\n")
  math(EXPR _at "${_at} + 64")
endwhile()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/fixtures/library_v1.inc" CONTENT "${_inc}"
  @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_v1}")
coredcc_test(test_lib_library_v1 SOURCES lib/test_library_v1.cc DEPS coredcc_scene)
# On the group, not the source: a source's include directory is written with backslashes,
# which em++ reads from its response file as escapes.
target_include_directories(test_lib PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
coredcc_test(test_scene_object_builds SOURCES scene/test_scene_object_builds.cc DEPS coredcc_scene)
coredcc_test(test_scene_object_invariants SOURCES scene/test_scene_object_invariants.cc DEPS coredcc_scene)
coredcc_test(test_scene_object_master SOURCES scene/test_scene_object_master.cc DEPS coredcc_scene)
coredcc_test(test_scene_object_differential SOURCES scene/test_scene_object_differential.cc DEPS coredcc_scene)
coredcc_test(test_scene_snapshot_audit SOURCES scene/test_scene_snapshot_audit.cc DEPS coredcc_scene)
coredcc_test(test_scene_object_differential_roles SOURCES scene/test_scene_object_differential_roles.cc DEPS coredcc_scene)
target_include_directories(test_scene PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
coredcc_test(test_api_ref_text SOURCES api/test_ref_text.cc DEPS coredcc_api)
coredcc_test(test_api_library_io SOURCES api/test_library_io.cc DEPS coredcc_api)
coredcc_test(test_api_resolve SOURCES api/test_resolve.cc DEPS coredcc_api)
coredcc_test(test_api_static_resolve SOURCES api/test_static_resolve.cc DEPS coredcc_api)
coredcc_test(test_api_dynamic_meta SOURCES api/test_dynamic_meta.cc DEPS coredcc_api)
coredcc_test(test_api_change_bus SERIAL SOURCES api/test_change_bus.cc DEPS coredcc_api)
coredcc_test(test_command_history SOURCES command/test_command_history.cc DEPS coredcc_command)
coredcc_test(test_command_finish SOURCES command/test_command_finish.cc DEPS coredcc_command)
coredcc_test(test_command_changed_nothing SOURCES command/test_command_changed_nothing.cc DEPS coredcc_command)
coredcc_test(test_command_values SOURCES command/test_command_values.cc DEPS coredcc_command)
coredcc_test(test_command_aspects SOURCES command/test_command_aspects.cc DEPS coredcc_scene coredcc_graph)
coredcc_test(test_command_fold_gestures SOURCES command/test_command_fold_gestures.cc DEPS coredcc_scene)
coredcc_test(test_command_optional SOURCES command/test_command_optional.cc DEPS coredcc_command)
coredcc_test(test_command_context SOURCES command/test_command_context.cc DEPS coredcc_bind coredcc_scene)
coredcc_test(test_command_required SOURCES command/test_command_required.cc DEPS coredcc_command)
coredcc_test(test_command_rerun SOURCES command/test_command_rerun.cc DEPS coredcc_command)
coredcc_test(test_command_made_blocks SOURCES command/test_command_made_blocks.cc DEPS coredcc_command)
coredcc_test(test_command_rerun_context SOURCES command/test_command_rerun_context.cc DEPS coredcc_command)
coredcc_test(test_command_replace SOURCES command/test_command_replace.cc DEPS coredcc_command)
coredcc_test(test_command_replace_registry SOURCES command/test_command_replace_registry.cc DEPS coredcc_command)
coredcc_test(test_command_replace_values SOURCES command/test_command_replace_values.cc DEPS coredcc_command)
coredcc_test(test_plugin_registry SOURCES plugin/test_plugin_registry.cc DEPS coredcc_plugin)
if(COREDCC_TEST_SHARED)
  add_subdirectory(plugin/compile)
endif()
coredcc_test(test_command_groups SOURCES command/test_command_groups.cc DEPS coredcc_command)
coredcc_test(test_command_preflight SOURCES command/test_command_preflight.cc DEPS coredcc_command)
coredcc_test(test_command_roll_forward SOURCES command/test_command_roll_forward.cc DEPS coredcc_command)
coredcc_test(test_command_blocks SOURCES command/test_command_blocks.cc DEPS coredcc_command)
coredcc_test(test_command_block_edits SOURCES command/test_command_block_edits.cc DEPS coredcc_command)
coredcc_test(test_command_active SOURCES command/test_command_active.cc DEPS coredcc_command)
coredcc_test(test_command_snapshot SOURCES command/test_command_snapshot.cc DEPS coredcc_command)
coredcc_test(test_command_block_snapshot SOURCES command/test_command_block_snapshot.cc DEPS coredcc_command)
coredcc_test(test_command_block_snapshot_steps SOURCES command/test_command_block_snapshot_steps.cc DEPS coredcc_command)
coredcc_test(test_command_snapshot_store SOURCES command/test_command_snapshot_store.cc DEPS coredcc_command)
coredcc_test(test_command_snapshot_audit SOURCES command/test_command_snapshot_audit.cc DEPS coredcc_command)
coredcc_test(test_command_schemas SOURCES command/test_command_schemas.cc DEPS coredcc_command)
coredcc_test(test_command_prefix SOURCES command/test_command_prefix.cc DEPS coredcc_command)
coredcc_test(test_command_can_run SOURCES command/test_command_can_run.cc DEPS coredcc_command)
coredcc_test(test_command_dynamic SOURCES command/test_command_dynamic.cc DEPS coredcc_layout)
coredcc_test(test_command_pointers SOURCES command/test_command_pointers.cc DEPS coredcc_command)
coredcc_test(test_command_library SOURCES command/test_command_library.cc DEPS coredcc_command)
coredcc_test(test_command_many SOURCES command/test_command_many.cc DEPS coredcc_command)
coredcc_test(test_command_documents SOURCES command/test_command_documents.cc DEPS coredcc_command)
coredcc_test(test_command_attachments SOURCES command/test_command_attachments.cc DEPS coredcc_command)
coredcc_test(test_command_review SOURCES command/test_command_review.cc DEPS coredcc_command)
coredcc_test(test_command_stack_frames SOURCES command/test_command_stack_frames.cc DEPS coredcc_command)
coredcc_test(test_command_compound SOURCES command/test_command_compound.cc DEPS coredcc_command)
coredcc_test(test_command_pointer_lists SOURCES command/test_command_pointer_lists.cc DEPS coredcc_command)
coredcc_test(test_command_kept_pointers SOURCES command/test_command_kept_pointers.cc DEPS coredcc_command)
coredcc_test(test_command_evaluating SOURCES command/test_command_evaluating.cc DEPS coredcc_command)
coredcc_test(test_graph_values SOURCES graph/test_graph_values.cc DEPS coredcc_graph)
coredcc_test(test_graph_node_types SOURCES graph/test_graph_node_types.cc DEPS coredcc_graph)
coredcc_test(test_graph_def SOURCES graph/test_graph_def.cc DEPS coredcc_graph)
coredcc_test(test_graph_refs SOURCES graph/test_graph_refs.cc DEPS coredcc_graph)
coredcc_test(test_graph_undo SOURCES graph/test_graph_undo.cc DEPS coredcc_graph)
coredcc_test(test_graph_results SOURCES graph/test_graph_results.cc DEPS coredcc_graph)
coredcc_test(test_graph_eval SOURCES graph/test_graph_eval.cc DEPS coredcc_graph)
coredcc_test(test_graph_foreach SOURCES graph/test_graph_foreach.cc DEPS coredcc_graph)
coredcc_test(test_graph_foreach_errors SOURCES graph/test_graph_foreach_errors.cc DEPS coredcc_graph)
coredcc_test(test_graph_foreach_random SOURCES graph/test_graph_foreach_random.cc DEPS coredcc_graph)
coredcc_test(test_graph_interior SOURCES graph/test_graph_interior.cc DEPS coredcc_graph)
coredcc_test(test_graph_interior_random SOURCES graph/test_graph_interior_random.cc DEPS coredcc_graph)
coredcc_test(test_graph_scene SOURCES graph/test_graph_scene.cc DEPS coredcc_graph)
coredcc_test(test_graph_io SOURCES graph/test_graph_io.cc DEPS coredcc_graph)
coredcc_test(test_graph_io_hostile SOURCES graph/test_graph_io_hostile.cc DEPS coredcc_graph)
coredcc_test(test_graph_limits SOURCES graph/test_graph_limits.cc DEPS coredcc_graph)
coredcc_test(test_graph_blocks SOURCES graph/test_graph_blocks.cc DEPS coredcc_graph)
coredcc_test(test_graph_lifetime SOURCES graph/test_graph_lifetime.cc DEPS coredcc_graph)
coredcc_test(test_graph_api SOURCES graph/test_graph_api.cc DEPS coredcc_graph)
coredcc_test(test_graph_misfit SOURCES graph/test_graph_misfit.cc DEPS coredcc_graph)
coredcc_test(test_graph_relations SOURCES graph/test_graph_relations.cc DEPS coredcc_graph)
coredcc_test(test_graph_commands SOURCES graph/test_graph_commands.cc DEPS coredcc_graph)
coredcc_test(test_graph_links SOURCES graph/test_graph_links.cc DEPS coredcc_graph)
coredcc_test(test_graph_incremental SOURCES graph/test_graph_incremental.cc DEPS coredcc_graph)
coredcc_test(test_graph_reports SOURCES graph/test_graph_reports.cc DEPS coredcc_graph)
coredcc_test(test_graph_index SOURCES graph/test_graph_index.cc DEPS coredcc_graph)
coredcc_test(test_graph_kernels SOURCES graph/test_graph_kernels.cc DEPS coredcc_graph)
coredcc_test(test_graph_growth SERIAL SOURCES graph/test_graph_growth.cc DEPS coredcc_graph)
coredcc_test(test_graph_random SOURCES graph/test_graph_random.cc DEPS coredcc_graph)
coredcc_test(test_graph_kinds SOURCES graph/test_graph_kinds.cc DEPS coredcc_drive)
coredcc_test(test_graph_upgrade SOURCES graph/test_graph_upgrade.cc DEPS coredcc_graph)
coredcc_test(test_graph_upgrade_edits SOURCES graph/test_graph_upgrade_edits.cc DEPS coredcc_graph)
coredcc_test(test_graph_kind_topology SOURCES graph/test_graph_kind_topology.cc DEPS coredcc_graph)
coredcc_test(test_graph_kind_commands SOURCES graph/test_graph_kind_commands.cc DEPS coredcc_graph)
coredcc_test(test_graph_conversions SOURCES graph/test_graph_conversions.cc DEPS coredcc_graph)
coredcc_test(test_graph_color SOURCES graph/test_graph_color.cc DEPS coredcc_graph)
coredcc_test(test_graph_enum_types SOURCES graph/test_graph_enum_types.cc DEPS coredcc_graph)
coredcc_test(test_graph_enum_literals SOURCES graph/test_graph_enum_literals.cc DEPS coredcc_graph)
coredcc_test(test_graph_enum_eval SOURCES graph/test_graph_enum_eval.cc DEPS coredcc_graph)
coredcc_test(test_graph_check SOURCES graph/test_graph_check.cc DEPS coredcc_graph)
coredcc_test(test_graph_flat SOURCES graph/test_graph_flat.cc DEPS coredcc_graph)
coredcc_test(test_graph_flat_errors SOURCES graph/test_graph_flat_errors.cc DEPS coredcc_graph)
coredcc_test(test_graph_flat_random SOURCES graph/test_graph_flat_random.cc DEPS coredcc_graph)
coredcc_test(test_graph_flat_key SOURCES graph/test_graph_flat_key.cc DEPS coredcc_graph)
coredcc_test(test_graph_flat_key_strings SOURCES graph/test_graph_flat_key_strings.cc DEPS coredcc_graph)
coredcc_test(test_graph_flat_key_bytes SOURCES graph/test_graph_flat_key_bytes.cc DEPS coredcc_graph)
coredcc_test(test_graph_flat_current SOURCES graph/test_graph_flat_current.cc DEPS coredcc_graph)
coredcc_test(test_graph_flat_key_random SOURCES graph/test_graph_flat_key_random.cc DEPS coredcc_graph)
coredcc_test(test_bind_meta SOURCES bind/test_bind_meta.cc DEPS coredcc_bind)
coredcc_test(test_bind_facades SOURCES bind/test_bind_facades.cc DEPS coredcc_bind)
coredcc_test(test_bind_kept_pointers SOURCES bind/test_bind_kept_pointers.cc DEPS coredcc_bind)
coredcc_test(test_bind_foreign SOURCES bind/test_bind_foreign.cc DEPS coredcc_bind)
coredcc_test(test_bind_made_blocks SOURCES bind/test_bind_made_blocks.cc DEPS coredcc_bind)
coredcc_test(test_bind_snapshot_command SOURCES bind/test_bind_snapshot_command.cc DEPS coredcc_bind)
coredcc_test(test_bind_replace SOURCES bind/test_bind_replace.cc DEPS coredcc_bind)
coredcc_test(test_bind_review SOURCES bind/test_bind_review.cc DEPS coredcc_bind)
coredcc_test(test_bind_stack_guard SOURCES bind/test_bind_stack_guard.cc DEPS coredcc_bind)
coredcc_test(test_bind_host_gate SOURCES bind/test_bind_host_gate.cc DEPS coredcc_bind)
# Natively only: it reads its golden file, and builds the test app's host in, as its N-API
# addon does.
if(NOT EMSCRIPTEN)
  set(_ta "${PROJECT_SOURCE_DIR}/source/coredcc/testapp")
  coredcc_test(test_optional_inventory
    SOURCES bind/test_optional_inventory.cc "${_ta}/box_row.cc" "${_ta}/boxes.cc" "${_ta}/fields.cc" "${_ta}/host.cc" "${_ta}/items.cc" "${_ta}/notes.cc"
    DEPS coredcc_bind binding_generators)
  # The path goes in the test's environment, not in a compile definition: the build cache
  # is shared between checkouts, and an object file would carry another checkout's path.
  set_property(TEST test_optional_inventory APPEND PROPERTY ENVIRONMENT
    "COREDCC_INVENTORY_GOLDEN=${CMAKE_CURRENT_SOURCE_DIR}/bind/optional_inventory.txt")
  # docs/file-format.md's example, which it reads the same way.
  coredcc_test(test_file_format_doc SOURCES lib/test_file_format_doc.cc DEPS coredcc_lib)
  set_property(TEST test_file_format_doc APPEND PROPERTY ENVIRONMENT
    "COREDCC_FORMAT_DOC=${PROJECT_SOURCE_DIR}/docs/file-format.md")
endif()
coredcc_test(test_bind_layout SOURCES bind/test_bind_layout.cc DEPS coredcc_bind)
coredcc_test(test_bind_run SOURCES bind/test_bind_run.cc DEPS coredcc_bind)
coredcc_test(test_bind_reader SOURCES bind/test_bind_reader.cc DEPS coredcc_bind)
coredcc_test(test_bind_compound SOURCES bind/test_bind_compound.cc DEPS coredcc_bind)
coredcc_test(test_bind_library SOURCES bind/test_bind_library.cc DEPS coredcc_bind)
coredcc_test(test_bind_catalog SOURCES bind/test_bind_catalog.cc DEPS coredcc_bind)
coredcc_test(test_bind_kits SOURCES bind/test_bind_kits.cc DEPS coredcc_bind)
coredcc_test(test_bind_graph SOURCES bind/test_bind_graph.cc DEPS coredcc_bind)
coredcc_test(test_bind_graph_kinds SOURCES bind/test_bind_graph_kinds.cc DEPS coredcc_bind)
coredcc_test(test_bind_graph_results SOURCES bind/test_bind_graph_results.cc DEPS coredcc_bind)
coredcc_test(test_bind_scene SOURCES bind/test_bind_scene.cc DEPS coredcc_bind)
coredcc_test(test_bind_object SOURCES bind/test_bind_object.cc DEPS coredcc_bind)
coredcc_test(test_bind_object_save SOURCES bind/test_bind_object_save.cc DEPS coredcc_bind)
coredcc_test(test_bind_strict_types SOURCES bind/test_bind_strict_types.cc DEPS coredcc_bind)
coredcc_test(test_bind_geometry SOURCES bind/test_bind_geometry.cc DEPS coredcc_bind)
coredcc_test(test_bind_tool SOURCES bind/test_bind_tool.cc DEPS coredcc_bind)
coredcc_test(test_bind_scene_bulk SOURCES bind/test_bind_scene_bulk.cc DEPS coredcc_bind)
coredcc_test(test_bind_spatial SOURCES bind/test_bind_spatial.cc DEPS coredcc_bind)
if(WIN32)
  coredcc_test(test_compile_embed GROUP embed SOURCES compile_embed.cc DEPS
    coredcc_bvh coredcc_draw coredcc_scene coredcc_command coredcc_layout coredcc_graph
    coredcc_plugin)
endif()

# Only coredcc's own tools build the benchmarks. A host has its own (ubertopo has a bench_bvh).
if(PROJECT_IS_TOP_LEVEL)
  add_subdirectory(bench)
endif()

add_test(NAME matrix_ops COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR}
  -P ${CMAKE_CURRENT_SOURCE_DIR}/matrix_ops.cmake)

# Compile-fail tests. Each also builds the same file without the define, which must succeed.
if(COREDCC_WERROR)
  # Catches any change that turns source/ into a system include directory (P0 pressure
  # test: adding litestl SYSTEM from inside source/ silenced coredcc's own warnings).
  coredcc_compile_fail(warning_probe
    SOURCE compile_fail/warning_probe.cc
    REGEX "C4100|unused-parameter|unused parameter"
    DEFINE COREDCC_WARNING_PROBE
    DEPS coredcc_base)
  coredcc_compile_fail(status_nodiscard
    SOURCE compile_fail/status_nodiscard.cc
    REGEX "C4834|unused-result|nodiscard"
    DEPS coredcc_base)
endif()
coredcc_compile_fail(result_of_status
  SOURCE compile_fail/result_of_status.cc
  REGEX "use Status directly"
  DEPS coredcc_base)
coredcc_compile_fail(payload_schema_unchecked
  SOURCE compile_fail/payload_schema_unchecked.cc
  REGEX "error C2[0-9][0-9][0-9]|no matching constructor|no matching function"
  DEPS coredcc_lib)
coredcc_compile_fail(iface_misspelled_slot
  SOURCE compile_fail/iface_misspelled_slot.cc
  REGEX "C2039|no member named"
  DEPS coredcc_base)
coredcc_compile_fail(iface_wrong_args
  SOURCE compile_fail/iface_wrong_args.cc
  REGEX "C2660|C2664|too few arguments|no matching function"
  DEPS coredcc_base)
coredcc_compile_fail(iface_wrong_arg_type
  SOURCE compile_fail/iface_wrong_arg_type.cc
  REGEX "C2664|could not bind|cannot initialize|no matching function|no viable conversion"
  DEPS coredcc_base)

# A host that supplies litestl without SYSTEM (tests/host/), as UberTopo does: coredcc's
# targets build there with warnings as errors. Debug info goes in the objects so that CI's
# build cache can keep them (a shared PDB can't be cached). Its build uses every core, so it
# takes all four of ctest's slots and runs alone. It is a build of its own, the same in any project
# that hosts coredcc, so only coredcc's builds have it.
if(NOT EMSCRIPTEN AND PROJECT_IS_TOP_LEVEL)
  add_test(NAME host_litestl_werror
    COMMAND "${CMAKE_CTEST_COMMAND}" -C $<CONFIG> --build-and-test
      "${CMAKE_CURRENT_SOURCE_DIR}/host" "${CMAKE_CURRENT_BINARY_DIR}/host_litestl_werror"
      --build-generator "${CMAKE_GENERATOR}" --build-target host_probe
      --build-options "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}" "-DCOREDCC_HOST_LITESTL=${COREDCC_LITESTL_DIR}"
        "-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded")
  set_tests_properties(host_litestl_werror PROPERTIES TIMEOUT 600 PROCESSORS 4)
endif()

# The P1f TS spike, against the wasm-st module (tests/wasm/).
if(EMSCRIPTEN)
  add_subdirectory(wasm)
endif()

# P6a: the N-API addons (tests/napi/).
if(COREDCC_NAPI)
  coredcc_test(test_bind_napi_scan STATIC SOURCES bind/test_bind_napi_scan.cc DEPS coredcc_bind_napi)
  add_subdirectory(napi)
endif()

# P4: tools and overlay.
coredcc_test(test_draw_drawlist SOURCES draw/test_drawlist.cc DEPS coredcc_draw)
coredcc_test(test_tool_manager SOURCES tool/test_tool_manager.cc DEPS coredcc_tool)
coredcc_test(test_tool_settings SOURCES tool/test_tool_settings.cc DEPS coredcc_tool)
coredcc_test(test_tool_event_script SOURCES tool/test_tool_event_script.cc DEPS coredcc_tool)
coredcc_test(test_tool_drag_math SOURCES tool/test_tool_drag_math.cc DEPS coredcc_tool)
coredcc_test(test_tool_drag SOURCES tool/test_tool_drag.cc DEPS coredcc_tool)
coredcc_test(test_tool_select SOURCES tool/test_tool_select.cc DEPS coredcc_tool)
coredcc_test(test_tool_elements SOURCES tool/test_tool_elements.cc DEPS coredcc_tool)
coredcc_test(test_tool_stroke SOURCES tool/test_tool_stroke.cc DEPS coredcc_tool)

coredcc_check_test_groups()
