# Step 2: tests to remove from the shared-library build

- Evidence: line coverage of the library (source/ and litestl, not tests/) by each test alone, clang-cl
  RelWithDebInfo, static build instrumented with `-fprofile-instr-generate -fcoverage-mapping`, one run per test
  (254 of 255 tests; `test_bind_napi_scan` needs the N-API headers and is protected anyway).
- A test is removable when every library line it reaches is reached by at least one other kept test.
- Size column: exe + pdb, Debug plus RelWithDebInfo, of the shared-library build (after step 1).
- Weakness: line coverage does not see what a test asserts or which values reach a line.
- Result: 22 tests removed (2nd run, after protecting differential/master/v1/walkthrough tests), 289 MB of 3645 MB (7.9%).
  Short of the 20% goal (729 MB).
- Cost of the full 20% with no more evidence: see the section at the end.

| test | exe+pdb Debug+RelWithDebInfo (MB) | evidence (line coverage of the library) | verdict |
|---|---|---|---|
| test_command_review | 21.7 | 36 of 7066 lines only here | kept |
| test_optional_inventory | 20.2 | 302 of 10631 lines only here | kept |
| test_bind_run | 19.5 | 144 of 6943 lines only here | kept |
| test_command_rerun_context | 19.4 | 42 of 6007 lines only here | kept |
| test_command_snapshot | 19.3 | 82 of 5133 lines only here | kept |
| test_tool_manager | 19.3 | 118 of 7204 lines only here | kept |
| test_command_block_snapshot | 19.2 | 99 of 6453 lines only here | kept |
| test_command_compound | 18.8 | 183 of 7297 lines only here | kept |
| test_bind_layout | 18.8 | 69 of 7174 lines only here | kept |
| test_bind_reader | 18.7 | 196 of 6620 lines only here | kept |
| test_command_schemas | 18.6 | 2 of 5772 lines only here | kept |
| test_command_required | 18.6 | 32 of 6031 lines only here | kept |
| test_layout_validate | 18.5 | 141 of 6642 lines only here | kept |
| test_bind_made_blocks | 18.5 | 3 of 6085 lines only here | kept |
| test_command_attachments | 18.4 | 103 of 6503 lines only here | kept |
| test_command_pointer_lists | 18.4 | 3 of 5714 lines only here | kept |
| test_command_made_blocks | 18.2 | all 5392 lines covered by the rest | REMOVE |
| test_command_optional | 18.2 | 57 of 5917 lines only here | kept |
| test_bind_meta | 18.1 | 156 of 6409 lines only here | kept |
| test_command_active | 18.1 | 12 of 5756 lines only here | kept |
| test_command_kept_pointers | 18.1 | 20 of 6594 lines only here | kept |
| test_command_blocks | 18.0 | 29 of 5902 lines only here | kept |
| test_tool_settings | 18.0 | 38 of 5484 lines only here | kept |
| test_command_dynamic | 17.9 | 24 of 5695 lines only here | kept |
| test_bind_catalog | 17.9 | 14 of 4277 lines only here | kept |
| test_bind_kept_pointers | 17.9 | 6 of 5629 lines only here | kept |
| test_command_pointers | 17.8 | 18 of 5457 lines only here | kept |
| test_command_can_run | 17.8 | 13 of 5345 lines only here | kept |
| test_command_block_edits | 17.7 | 6 of 7369 lines only here | kept |
| test_bind_facades | 17.7 | 58 of 7625 lines only here | kept |
| test_command_evaluating | 17.6 | all 5281 lines covered by the rest | REMOVE |
| test_relations_readers | 17.1 | 24 of 8201 lines only here | kept |
| test_relations_scene_readers | 16.9 | 22 of 9458 lines only here | kept |
| test_scene_locks | 16.8 | 104 of 15222 lines only here | kept |
| test_bind_scene | 16.3 | 150 of 14554 lines only here | kept |
| test_scene_io | 16.2 | 10 of 14884 lines only here | kept |
| test_scene_custom_newer | 16.1 | 33 of 14771 lines only here | kept |
| test_scene_overrides | 16.1 | 2 of 10724 lines only here | kept |
| test_lib_change_log | 16.1 | 6 of 7641 lines only here | kept |
| test_api_resolve | 16.1 | 67 of 4372 lines only here | kept |
| test_api_dynamic_meta | 15.9 | 5 of 3926 lines only here | kept |
| test_scene_object_invariants | 15.9 | 10 of 12598 lines only here | kept |
| test_bind_spatial | 15.9 | all 7496 lines covered by the rest | REMOVE |
| test_scene_queries | 15.9 | 219 of 7436 lines only here | kept |
| test_bind_object | 15.8 | 143 of 10870 lines only here | kept |
| test_scene_many | 15.8 | 16 of 8788 lines only here | kept |
| test_api_static_resolve | 15.8 | 54 of 3877 lines only here | kept |
| test_scene_mixed | 15.7 | 42 of 11321 lines only here | kept |
| test_scene_object_schema | 15.7 | 15 of 13282 lines only here | kept |
| test_api_change_bus | 15.7 | 8 of 4041 lines only here | kept |
| test_scene_places | 15.6 | 2 of 11585 lines only here | kept |
| test_scene_transforms | 15.6 | 26 of 11168 lines only here | kept |
| test_scene_object_builds | 15.6 | 4 of 13659 lines only here | kept |
| test_scene_incremental | 15.6 | 14 of 12256 lines only here | kept |
| test_scene_scale | 15.6 | all 7801 lines covered by the rest | REMOVE |
| test_bind_tool | 15.6 | 324 of 14028 lines only here | kept |
| test_tool_elements | 15.6 | 113 of 11917 lines only here | kept |
| test_command_aspects | 15.6 | 4 of 11159 lines only here | kept |
| test_scene_object_versions | 15.6 | 4 of 12878 lines only here | kept |
| test_scene_drag | 15.5 | 41 of 8903 lines only here | kept |
| test_scene_custom_pointer_io | 15.5 | 17 of 15474 lines only here | kept |
| test_command_context | 15.5 | 307 of 9454 lines only here | kept |
| test_scene_active_attributes | 15.4 | 95 of 8794 lines only here | kept |
| test_lib_fields_migrate | 15.4 | 65 of 9065 lines only here | kept |
| test_graph_growth | 15.4 | all 8707 lines covered by the rest | REMOVE |
| test_graph_kinds | 15.3 | 71 of 17023 lines only here | kept |
| test_scene_rank | 15.3 | 20 of 7520 lines only here | kept |
| test_scene_walk | 15.3 | 2 of 11003 lines only here | kept |
| test_command_many | 15.3 | 40 of 8409 lines only here | kept |
| test_drive_review | 15.2 | 36 of 12376 lines only here | kept |
| test_api_ref_text | 15.2 | 65 of 3776 lines only here | kept |
| test_graph_foreach_errors | 15.2 | 5 of 11348 lines only here | kept |
| test_lib_io_review | 15.1 | 15 of 6019 lines only here | kept |
| test_lib_io_review_save | 15.1 | 33 of 6421 lines only here | kept |
| test_scene_custom_undo | 15.1 | 17 of 10256 lines only here | kept |
| test_scene_custom_io | 15.1 | 12 of 14519 lines only here | kept |
| test_scene_geometry_changes | 15.1 | 71 of 5022 lines only here | kept |
| test_scene_geometry_tangents | 15.1 | 297 of 5196 lines only here | kept |
| test_tool_stroke | 15.1 | 153 of 12619 lines only here | kept |
| test_scene_bvh | 15.0 | 3 of 8476 lines only here | kept |
| test_graph_commands | 15.0 | 36 of 11353 lines only here | kept |
| test_scene_object_layouts | 15.0 | all 6749 lines covered by the rest | REMOVE |
| test_scene_custom | 15.0 | 112 of 10589 lines only here | kept |
| test_bind_graph | 15.0 | 106 of 12769 lines only here | kept |
| test_graph_interior | 15.0 | 11 of 8962 lines only here | kept |
| test_lib_kits_chunk | 15.0 | 94 of 8034 lines only here | kept |
| test_scene_geometry | 14.9 | 122 of 5418 lines only here | kept |
| test_lib_append | 14.9 | 4 of 5867 lines only here | kept |
| test_bind_scene_bulk | 14.9 | 231 of 14659 lines only here | kept |
| test_lib_fields_migrate_keep | 14.9 | 5 of 9413 lines only here | kept |
| test_lib_fields | 14.9 | 62 of 9003 lines only here | kept |
| test_relations_sticky | 14.8 | all 6759 lines covered by the rest | REMOVE |
| test_scene_formats | 14.8 | 10 of 15294 lines only here | kept |
| test_bind_graph_results | 14.8 | 586 of 11417 lines only here | kept |
| test_lib_library_save | 14.7 | 5 of 5816 lines only here | kept |
| test_lib_read_fields_checks | 14.7 | 17 of 8404 lines only here | kept |
| test_scene_units | 14.7 | 201 of 7706 lines only here | kept |
| test_scene_cache | 14.6 | 4 of 7264 lines only here | kept |
| test_graph_flat_key | 14.6 | 10 of 7317 lines only here | kept |
| test_scene_custom_pointer_list | 14.6 | 5 of 12171 lines only here | kept |
| test_lib_fields_alias | 14.6 | 25 of 7573 lines only here | kept |
| test_bind_geometry | 14.6 | 90 of 6548 lines only here | kept |
| test_lib_adopt | 14.6 | 63 of 6090 lines only here | kept |
| test_lib_read_fields | 14.6 | 13 of 8535 lines only here | kept |
| test_bind_library | 14.6 | 172 of 7512 lines only here | kept |
| test_graph_kernels | 14.6 | 148 of 7274 lines only here | kept |
| test_graph_io | 14.5 | 14 of 12337 lines only here | kept |
| test_lib_library_load | 14.5 | 27 of 5320 lines only here | kept |
| test_scene_object_load_cost | 14.5 | 15 of 10754 lines only here | kept |
| test_scene_optional | 14.5 | all 8989 lines covered by the rest | REMOVE |
| test_scene_objects | 14.5 | 13 of 11393 lines only here | kept |
| test_scene_custom_pointer | 14.5 | 7 of 13659 lines only here | kept |
| test_lib_fields_unread | 14.4 | 6 of 8412 lines only here | kept |
| test_scene_duplicate | 14.3 | 144 of 9468 lines only here | kept |
| test_graph_foreach | 14.3 | 17 of 7836 lines only here | kept |
| test_graph_incremental | 14.3 | 16 of 7873 lines only here | kept |
| test_drive_list | 14.3 | 49 of 15292 lines only here | kept |
| test_scene_documents | 14.3 | 22 of 9528 lines only here | kept |
| test_lib_field_meta | 14.3 | 21 of 6001 lines only here | kept |
| test_tool_drag | 14.2 | 189 of 12511 lines only here | kept |
| test_scene_active_resolve | 14.2 | 45 of 4812 lines only here | kept |
| test_scene_membership | 14.1 | 10 of 11383 lines only here | kept |
| test_graph_reports | 14.1 | 100 of 8037 lines only here | kept |
| test_drive_basic | 14.1 | 2 of 13849 lines only here | kept |
| test_lib_kept_pointers | 14.1 | 30 of 5638 lines only here | kept |
| test_lib_fields_stored | 14.1 | 5 of 5837 lines only here | kept |
| test_drive_assign | 14.0 | 37 of 15571 lines only here | kept |
| test_scene_paths | 13.9 | 61 of 8365 lines only here | kept |
| test_scene_relations | 13.9 | all 8773 lines covered by the rest | REMOVE |
| test_lib_relations_index | 13.9 | 26 of 5914 lines only here | kept |
| test_graph_undo | 13.9 | 37 of 10857 lines only here | kept |
| test_drive_provider | 13.9 | 6 of 13344 lines only here | kept |
| test_drive_sync | 13.9 | 20 of 14147 lines only here | kept |
| test_scene_models | 13.8 | 29 of 3424 lines only here | kept |
| test_command_library | 13.8 | 7 of 6913 lines only here | kept |
| test_drive_nodes | 13.8 | 25 of 10899 lines only here | kept |
| test_drive_files | 13.8 | 2 of 16086 lines only here | kept |
| test_lib_duplicate | 13.8 | 13 of 5522 lines only here | kept |
| test_scene_active_attributes_io | 13.8 | 23 of 10030 lines only here | kept |
| test_drive_relations | 13.8 | all 9162 lines covered by the rest | REMOVE |
| test_graph_api | 13.7 | 61 of 9834 lines only here | kept |
| test_tool_select | 13.7 | 88 of 11314 lines only here | kept |
| test_drive_facades | 13.7 | 78 of 10847 lines only here | kept |
| test_scene_aspects | 13.7 | all 6627 lines covered by the rest | REMOVE |
| test_lib_payload_schema | 13.6 | 30 of 4969 lines only here | kept |
| test_drive_color | 13.6 | all 10794 lines covered by the rest | REMOVE |
| test_graph_flat_current | 13.6 | all 6193 lines covered by the rest | REMOVE |
| test_api_library_io | 13.5 | 4 of 4523 lines only here | kept |
| test_graph_color | 13.5 | 9 of 11221 lines only here | kept |
| test_bind_kits | 13.4 | 126 of 10860 lines only here | kept |
| test_scene_prepare | 13.4 | all 7002 lines covered by the rest | REMOVE |
| test_lib_type_aliases | 13.4 | 28 of 4719 lines only here | kept |
| test_graph_flat | 13.4 | 16 of 5893 lines only here | kept |
| test_graph_scene | 13.3 | all 7113 lines covered by the rest | REMOVE |
| test_bind_graph_kinds | 13.2 | 39 of 7124 lines only here | kept |
| test_lib_ref_cells | 13.2 | all 2733 lines covered by the rest | REMOVE |
| test_graph_eval | 13.2 | 6 of 7197 lines only here | kept |
| test_lib_block_io | 13.1 | 46 of 4428 lines only here | kept |
| test_graph_relations | 13.0 | 12 of 7545 lines only here | kept |
| test_graph_index | 12.9 | 46 of 6743 lines only here | kept |
| test_graph_lifetime | 12.8 | 66 of 6983 lines only here | kept |
| test_graph_links | 12.8 | 13 of 5246 lines only here | kept |
| test_graph_flat_errors | 12.8 | 21 of 6582 lines only here | kept |
| test_graph_kind_commands | 12.7 | all 7169 lines covered by the rest | REMOVE |
| test_lib_block_values | 12.6 | 16 of 4285 lines only here | kept |
| test_base_iface_rules | 12.6 | 49 of 960 lines only here | kept |
| test_bvh_any_source | 12.6 | 181 of 2193 lines only here | kept |
| test_graph_limits | 12.6 | 2 of 6534 lines only here | kept |
| test_graph_def | 12.5 | 23 of 5362 lines only here | kept |
| test_graph_blocks | 12.5 | all 5885 lines covered by the rest | REMOVE |
| test_graph_refs | 12.5 | 14 of 5582 lines only here | kept |
| test_lib_attachment | 12.3 | 30 of 2373 lines only here | kept |
| test_graph_flat_key_bytes | 12.3 | all 3923 lines covered by the rest | REMOVE |
| test_graph_flat_key_strings | 12.3 | all 5321 lines covered by the rest | REMOVE |
| test_graph_results | 12.2 | 13 of 6768 lines only here | kept |
| test_graph_conversions | 11.7 | 3 of 5980 lines only here | kept |
| test_lib_library | 11.5 | 42 of 2684 lines only here | kept |
| test_base_iface | 11.5 | 28 of 910 lines only here | kept |
| test_lib_placeholder | 11.3 | 21 of 2625 lines only here | kept |
| test_graph_node_types | 11.3 | 56 of 3193 lines only here | kept |
| test_lib_lifetime | 11.3 | 27 of 2455 lines only here | kept |
| test_bvh_refit | 11.1 | 26 of 1552 lines only here | kept |
| test_props_value_compound | 8.9 | 89 of 1960 lines only here | kept |
| test_bvh_queries | 8.3 | 20 of 1325 lines only here | kept |
| test_bind_compound | 8.3 | 4 of 1245 lines only here | kept |
| test_base_bytes | 8.2 | 61 of 443 lines only here | kept |
| test_draw_drawlist | 8.2 | 175 of 810 lines only here | kept |
| test_tool_event_script | 7.8 | 202 of 419 lines only here | kept |
| test_draw_view | 3.7 | 88 of 1048 lines only here | kept |
| test_bvh_build | 3.5 | 6 of 717 lines only here | kept |
| test_bvh_kernels | 3.0 | 15 of 1001 lines only here | kept |
| test_props_def_data | 2.8 | 128 of 2747 lines only here | kept |
| test_scene_solve | 2.8 | 26 of 2848 lines only here | kept |
| test_props_value_io | 2.7 | 35 of 1968 lines only here | kept |
| test_props_optional | 2.7 | 17 of 1990 lines only here | kept |
| test_layout_xml | 2.6 | 72 of 2023 lines only here | kept |
| test_props_value_compound_files | 2.4 | all 2004 lines covered by the rest | REMOVE |
| test_tool_drag_math | 2.2 | 16 of 783 lines only here | kept |
| test_layout_builder | 2.1 | 104 of 1539 lines only here | kept |
| test_props_def | 2.1 | 31 of 1541 lines only here | kept |
| test_base_kit | 2.1 | 83 of 738 lines only here | kept |
| test_parse_invocation | 1.9 | 18 of 708 lines only here | kept |
| test_graph_values | 1.9 | 26 of 1711 lines only here | kept |
| test_layout_xml_versions | 1.9 | 14 of 1162 lines only here | kept |
| test_base_signal | 1.8 | 18 of 116 lines only here | kept |
| test_parse_path | 1.8 | 53 of 817 lines only here | kept |
| test_scene_outline | 1.7 | 12 of 563 lines only here | kept |
| test_base_runtime | 1.7 | 14 of 410 lines only here | kept |
| test_props_unit_settings | 1.6 | 10 of 581 lines only here | kept |
| test_props_value | 1.5 | 19 of 671 lines only here | kept |
| test_base_json_writer | 1.5 | 6 of 184 lines only here | kept |
| test_props_units | 1.3 | 14 of 457 lines only here | kept |
| test_base_text | 1.2 | 10 of 226 lines only here | kept |
| test_base_handle_pool | 1.2 | 13 of 209 lines only here | kept |
| test_base_status | 1.1 | 12 of 229 lines only here | kept |
| test_base_id | 1.1 | all 43 lines covered by the rest | REMOVE |
| test_base_assert | 1.1 | 19 of 34 lines only here | kept |
| test_bind_foreign | 20.0 | n/a | never removed: named by forgedcc or UberTopo |
| test_bind_napi_scan | 133.6 | n/a | never removed: named by forgedcc or UberTopo; stays on the static libraries |
| test_bind_review | 19.0 | n/a | never removed: named by forgedcc or UberTopo |
| test_command_documents | 19.4 | n/a | never removed: named by forgedcc or UberTopo |
| test_command_finish | 17.8 | n/a | never removed: named by forgedcc or UberTopo |
| test_command_groups | 18.5 | n/a | never removed: named by forgedcc or UberTopo |
| test_command_history | 17.4 | n/a | never removed: named by forgedcc or UberTopo |
| test_command_prefix | 18.8 | n/a | never removed: named by forgedcc or UberTopo |
| test_command_preflight | 18.5 | n/a | never removed: named by forgedcc or UberTopo |
| test_command_rerun | 18.6 | n/a | never removed: named by forgedcc or UberTopo |
| test_command_roll_forward | 18.7 | n/a | never removed: named by forgedcc or UberTopo |
| test_command_values | 19.8 | n/a | never removed: named by forgedcc or UberTopo |
| test_compile_embed | 11.7 | n/a | never removed: named by forgedcc or UberTopo |
| test_drive_random | 14.3 | n/a | never removed: fuzz/randomized |
| test_file_format_doc | 13.7 | n/a | never removed: named by forgedcc or UberTopo |
| test_graph_flat_key_random | 22.2 | n/a | never removed: fuzz/randomized |
| test_graph_flat_random | 21.3 | n/a | never removed: fuzz/randomized |
| test_graph_foreach_random | 13.9 | n/a | never removed: fuzz/randomized |
| test_graph_interior_random | 12.6 | n/a | never removed: fuzz/randomized |
| test_graph_io_hostile | 14.1 | n/a | never removed: hostile input |
| test_graph_random | 26.0 | n/a | never removed: fuzz/randomized |
| test_layout_hostile | 2.2 | n/a | never removed: named by forgedcc or UberTopo; hostile input |
| test_lib_fields_hostile | 15.0 | n/a | never removed: hostile input |
| test_lib_fields_migrate_hostile | 14.4 | n/a | never removed: hostile input |
| test_lib_library_hostile | 15.5 | n/a | never removed: named by forgedcc or UberTopo; hostile input |
| test_lib_library_v1 | 13.9 | n/a | never removed: pins literal results of another build or version (line coverage cannot see them) |
| test_lib_payload_schema_hostile | 13.3 | n/a | never removed: hostile input |
| test_lib_schema_walkthroughs | 14.3 | n/a | never removed: pins literal results of another build or version (line coverage cannot see them) |
| test_parse_fuzz | 8.0 | n/a | never removed: fuzz/randomized |
| test_scene_bulk | 16.0 | n/a | never removed: model test (oracle) |
| test_scene_custom_hostile | 80.1 | n/a | never removed: hostile input; stays on the static libraries |
| test_scene_eval | 15.2 | n/a | never removed: model test (oracle) |
| test_scene_growth | 14.7 | n/a | never removed: named by forgedcc or UberTopo |
| test_scene_object_differential | 16.3 | n/a | never removed: pins literal results of another build or version (line coverage cannot see them) |
| test_scene_object_differential_roles | 15.6 | n/a | never removed: pins literal results of another build or version (line coverage cannot see them) |
| test_scene_object_master | 15.3 | n/a | never removed: pins literal results of another build or version (line coverage cannot see them) |
| test_scene_pick | 15.7 | n/a | never removed: named by forgedcc or UberTopo |
| test_scene_rerun | 19.4 | n/a | never removed: named by forgedcc or UberTopo |


## What the full 20% would cost

- 30 more tests (cheapest in unique lines per MB first), reaching 20.3%.
- Library lines then reached by no remaining test: 132 of 66602 (0.20%).
- Not done: the rule is never to remove an uncovered test for the number.

| test | unique lines lost | MB |
|---|---|---|
| test_command_schemas | 2 | 18.6 |
| test_scene_overrides | 2 | 16.1 |
| test_scene_places | 2 | 15.6 |
| test_drive_basic | 2 | 14.1 |
| test_graph_limits | 2 | 12.6 |
| test_bind_made_blocks | 3 | 18.5 |
| test_command_pointer_lists | 3 | 18.4 |
| test_scene_bvh | 3 | 15.0 |
| test_graph_conversions | 3 | 11.7 |
| test_command_aspects | 4 | 15.6 |
| test_scene_object_versions | 4 | 15.6 |
| test_lib_append | 4 | 14.9 |
| test_scene_cache | 4 | 14.6 |
| test_api_library_io | 4 | 13.5 |
| test_api_dynamic_meta | 5 | 15.9 |
| test_graph_foreach_errors | 5 | 15.2 |
| test_bind_kept_pointers | 6 | 17.9 |
| test_lib_fields_migrate_keep | 5 | 14.9 |
| test_command_block_edits | 6 | 17.7 |
| test_lib_library_save | 5 | 14.7 |
| test_scene_custom_pointer_list | 5 | 14.6 |
| test_lib_fields_stored | 5 | 14.1 |
| test_drive_files | 5 | 13.8 |
| test_lib_change_log | 6 | 16.1 |
| test_scene_walk | 6 | 15.3 |
| test_lib_fields_unread | 6 | 14.4 |
| test_scene_object_builds | 7 | 15.6 |
| test_graph_eval | 6 | 13.2 |
| test_bind_compound | 4 | 8.3 |
| test_api_change_bus | 8 | 15.7 |
