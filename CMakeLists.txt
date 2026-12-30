cmake_minimum_required(VERSION 3.28)
project(RONModBase VERSION 0.5.0 LANGUAGES C CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "RONModBase requires MSVC targeting Win32; Linux runs the resulting PE32 package through Proton.")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_link_options(/INCREMENTAL:NO /PDBALTPATH:%_PDB%)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
set(CMAKE_PDB_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
include(FetchContent)
# Full revisions also pin the instruction decoder; Zydis pins its Zycore submodule.
FetchContent_Declare(Zydis GIT_REPOSITORY https://github.com/zyantific/zydis.git
  GIT_TAG 569320ad3c4856da13b9dbf1f0d9e20bda63870e EXCLUDE_FROM_ALL)
FetchContent_Declare(safetyhook GIT_REPOSITORY https://github.com/cursey/safetyhook.git
  GIT_TAG 302d409419bf6c64b142093f44a32bc274865609 EXCLUDE_FROM_ALL)
set(SAFETYHOOK_BUILD_TEST OFF CACHE BOOL "" FORCE)
set(SAFETYHOOK_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SAFETYHOOK_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_DOXYGEN OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(safetyhook)
FetchContent_GetProperties(Zydis SOURCE_DIR ronmodbase_zydis_source)

# The project uses headers, not named C++ modules. MSBuild's scanner writes
# competing dependency files for source files with the same base name.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

add_library(ronmodbase_sdk STATIC src/core/config.cpp src/core/platform.cpp src/core/plugins.cpp src/core/automatic_scripts.cpp
  src/core/dialog_ui.cpp src/mods/game_language.cpp src/mods/tooltip_game.cpp src/mods/tooltip_values.cpp
  src/mods/tooltip_bindings.cpp src/mods/tooltip_rule_values.cpp
  src/mods/tooltip_city_help.cpp src/mods/tooltip_nation.cpp
  src/game/ee2024/build.cpp src/hooks/manager.cpp src/hooks/context_dispatch.cpp src/hooks/renderer_module.cpp
  src/hooks/xml_path.cpp src/hooks/city_capture.cpp src/hooks/buildings.cpp src/hooks/economy.cpp src/hooks/simulation.cpp
  src/hooks/command_packages.cpp
  src/game/ee2024/placement_checks.cpp src/game/ee2024/mountain_site.cpp
  src/hooks/simulation_state.cpp
  src/hooks/river_search.cpp
  src/game/ee2024/minimap_mountains.cpp src/game/ee2024/minimap_drag.cpp
  src/game/ee2024/audio_backend.cpp src/game/ee2024/nuke_screen_effects.cpp src/game/ee2024/local_colored_pings.cpp src/game/ee2024/unit_slot_room.cpp
  src/game/ee2024/object_capacity.cpp
  src/game/ee2024/minimap_projection.cpp
  src/game/ee2024/minimap_zoom.cpp src/game/ee2024/minimap_zoom_uv.cpp
  src/game/ee2024/minimap_blip_filter.cpp src/game/ee2024/map_target_input.cpp
  src/game/ee2024/minimap_lifecycle.cpp src/game/ee2024/minimap_selection.cpp
  src/game/ee2024/minimap_selection_candidates.cpp
  src/game/ee2024/selection_render.cpp
  src/game/ee2024/selection_overflow.cpp
  src/game/ee2024/selection_order_capture.cpp src/game/ee2024/selection_orders.cpp
  src/game/ee2024/selection_build_capture.cpp
  src/game/ee2024/selection_orders_service.cpp src/game/ee2024/selection_spell.cpp
  src/game/ee2024/host_commands.cpp src/game/ee2024/command_feedback.cpp src/game/ee2024/group_append.cpp
  src/game/ee2024/command_framing.cpp src/game/ee2024/random_ranges.cpp
  src/game/ee2024/replay_recording.cpp src/game/ee2024/replay_header.cpp
  src/game/ee2024/replay_selection.cpp
  src/game/ee2024/replay_playback.cpp
  src/game/ee2024/automatic_script_hooks.cpp src/game/ee2024/automatic_script_compiler.cpp
  src/game/ee2024/automatic_script_checkpoint.cpp
  src/game/ee2024/automatic_script_session.cpp
  src/game/ee2024/automatic_script_runtime.cpp
  src/game/ee2024/bhs_lobby_transport.cpp
  src/game/ee2024/selection_spell_command.cpp
  src/game/ee2024/selection_group_spell.cpp
  src/game/ee2024/selection_spell_receive.cpp
  src/game/ee2024/selection_named_spells.cpp
  src/game/ee2024/object_lifetimes.cpp
  src/game/ee2024/mountain_placement.cpp src/game/ee2024/terrain_transition_budget.cpp
  src/game/ee2024/terrain_surface.cpp src/game/ee2024/terrain_picking.cpp src/game/ee2024/smoke_underlay.cpp
  src/game/ee2024/terrain_blends.cpp src/game/ee2024/world_layout.cpp src/game/ee2024/world_generation.cpp src/game/ee2024/world_ground.cpp
  src/game/ee2024/world_coordinates.cpp src/game/ee2024/map_size_profiles.cpp src/game/ee2024/scenario_import.cpp src/game/ee2024/path_search_budget.cpp src/game/ee2024/unit_path_slices.cpp src/game/ee2024/army_mustering.cpp src/game/ee2024/caravan_search_budget.cpp src/game/ee2024/caravan_search_resume.cpp src/game/ee2024/boat_collision.cpp
  src/game/ee2024/tree_data.cpp src/game/ee2024/tree_visuals.cpp
  src/game/ee2024/path_tree_cache.cpp
  src/game/ee2024/border_morph.cpp src/game/ee2024/border_morph_producers.cpp
  src/game/ee2024/border_cache.cpp
  src/game/ee2024/border_cleanup.cpp
  src/game/ee2024/border_geometry.cpp
  src/game/ee2024/territory_border.cpp
  src/game/ee2024/mountain_point_indices.cpp
  src/fixes/additive_mods/rules.cpp
  src/fixes/additive_mods/xml_combination.cpp
  src/fixes/additive_mods/generic_xml_patch.cpp
  src/mods/tooltip_xml.cpp
  src/mods/package_set.cpp src/mods/installed_packages.cpp src/mods/session_snapshot.cpp
  src/mods/gameplay_inventory.cpp
  src/mods/lobby_fingerprint.cpp src/mods/lobby_start_agreement.cpp src/mods/artifact_sidecar.cpp
  src/fixes/multiplayer_fingerprint/native_lobby.cpp
  src/mods/replay_archive.cpp
  src/mods/bhs_lobby_transfer.cpp
  src/mods/lobby_mod_diagnostics.cpp
  src/mods/mod_settings.cpp src/mods/mod_settings_widget.cpp
  src/mods/mod_settings_render.cpp src/mods/mod_settings_deploy.cpp src/mods/virtual_rules.cpp src/mods/virtual_render.cpp src/mods/virtual_lobby.cpp)
target_include_directories(ronmodbase_sdk PUBLIC src include)
target_link_libraries(ronmodbase_sdk PUBLIC safetyhook::safetyhook bcrypt ole32 oleaut32 comctl32 dwmapi)
target_compile_definitions(ronmodbase_sdk PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(ronmodbase_sdk PUBLIC /W4 /permissive- /utf-8 /EHsc)

add_library(RONModBase::SDK ALIAS ronmodbase_sdk)
target_compile_features(ronmodbase_sdk PUBLIC cxx_std_23)
set_target_properties(ronmodbase_sdk PROPERTIES
  RONMODBASE_SAFETYHOOK_SOURCE "${safetyhook_SOURCE_DIR}"
  RONMODBASE_ZYDIS_SOURCE "${ronmodbase_zydis_source}")
function(ronmodbase_install_dependency_licenses)
  get_target_property(safetyhook_source ronmodbase_sdk RONMODBASE_SAFETYHOOK_SOURCE)
  get_target_property(zydis_source ronmodbase_sdk RONMODBASE_ZYDIS_SOURCE)
  install(FILES "${safetyhook_source}/LICENSE" DESTINATION licenses RENAME SafetyHook-LICENSE)
  install(FILES "${zydis_source}/LICENSE" DESTINATION licenses RENAME Zydis-LICENSE)
  install(FILES "${zydis_source}/dependencies/zycore/LICENSE" DESTINATION licenses RENAME Zycore-LICENSE)
endfunction()

if(NOT PROJECT_IS_TOP_LEVEL)
  return()
endif()

add_library(ronmodbase_settings_editor STATIC
  src/mods/mod_settings_dialog.cpp src/mods/native_settings_ui.cpp)
target_link_libraries(ronmodbase_settings_editor PUBLIC RONModBase::SDK)

add_library(ronmodbase_components STATIC
  src/fixes/additive_mods/module.cpp src/fixes/additive_mods/dialog.cpp
  src/fixes/local_mod_scripts/module.cpp src/fixes/local_mod_startup/module.cpp
  src/fixes/game_restart/module.cpp
  src/fixes/multiplayer_mod_acquisition/module.cpp
  src/fixes/mod_observation/module.cpp src/fixes/mod_observation/context.cpp
  src/fixes/mod_observation/artifact.cpp src/mods/runtime_observation.cpp)
target_link_libraries(ronmodbase_components PUBLIC ronmodbase_settings_editor)

add_library(RONModBase SHARED src/core/runtime.cpp src/core/exports.def)
target_link_libraries(RONModBase PRIVATE RONModBase::SDK)
# The launcher checks the host DLL CodeView identity even in optimized builds.
set(ronmodbase_codeview_options
  "$<$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>:/DEBUG:FULL;/OPT:REF;/OPT:ICF;/INCREMENTAL:NO>")
target_link_options(RONModBase PRIVATE "${ronmodbase_codeview_options}")

function(ronmodbase_plugin id source)
  set(target "ronmodbase_plugin_${id}")
  add_library("${target}" SHARED "${source}")
  target_link_libraries("${target}" PRIVATE ronmodbase_components)
  set_target_properties("${target}" PROPERTIES
    OUTPUT_NAME "${id}" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/plugins")
  set_property(GLOBAL APPEND PROPERTY RONMODBASE_PLUGIN_TARGETS "${target}")
endfunction()

function(ronmodbase_standalone_fix id implementation hooks network_mode)
  ronmodbase_plugin("${id}" src/fixes/standalone_plugin.cpp)
  target_compile_definitions("ronmodbase_plugin_${id}" PRIVATE
    RF_FIX_PLUGIN_ID="${id}" RF_FIX_NAMESPACE=${implementation} RF_FIX_HOOK_NAME=${hooks}
    RF_FIX_NETWORK_MODE=${network_mode})
endfunction()

ronmodbase_standalone_fix(local_mod_startup local_mod_startup hooks RF_NETWORK_REQUIRED)
ronmodbase_standalone_fix(local_mod_scripts local_mod_scripts hooks RF_NETWORK_LOCAL)
ronmodbase_standalone_fix(multiplayer_mod_acquisition multiplayer_mod_acquisition hooks RF_NETWORK_REQUIRED)
ronmodbase_plugin(game_restart src/fixes/game_restart/plugin.cpp)
ronmodbase_plugin(mod_content src/fixes/mod_content/plugin.cpp)
ronmodbase_plugin(multiplayer_fingerprint src/fixes/multiplayer_fingerprint/plugin.cpp)
target_sources(ronmodbase_plugin_multiplayer_fingerprint PRIVATE
  src/fixes/multiplayer_fingerprint/module.cpp)

get_property(ronmodbase_plugin_targets GLOBAL PROPERTY RONMODBASE_PLUGIN_TARGETS)
add_dependencies(RONModBase ${ronmodbase_plugin_targets})
add_library(ronmodbase_workshop STATIC
  src/mods/workshop_discovery.cpp src/mods/workshop_packages.cpp)
target_link_libraries(ronmodbase_workshop PUBLIC RONModBase::SDK)
add_executable(RONModBaseLauncher
  src/launcher/laa_executable.cpp
  src/launcher/main.cpp src/launcher/workshop.cpp src/launcher/manager.cpp
  src/launcher/manager_ui.cpp src/launcher/manager.rc src/launcher/updates.cpp)
target_compile_definitions(RONModBaseLauncher PRIVATE RONMODBASE_RELEASE_VERSION="${PROJECT_VERSION}")
target_link_libraries(RONModBaseLauncher PRIVATE ronmodbase_workshop ronmodbase_settings_editor shell32 winhttp comdlg32)
add_executable(RONModBaseMods src/mods/main.cpp)
target_link_libraries(RONModBaseMods PRIVATE RONModBase::SDK)
add_custom_command(TARGET RONModBase POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
  "${CMAKE_CURRENT_SOURCE_DIR}/config/RONModBase.ini" "$<TARGET_FILE_DIR:RONModBase>")

include(CTest)
set(RONMODBASE_GAME_DIR "" CACHE PATH "Optional matching EE installation for game-binary tests")
set(RONMODBASE_PYTHON "" CACHE FILEPATH "Optional Python interpreter for launcher integration tests")
option(RONMODBASE_INSTALL_SYMBOLS "Install debugging PDBs" OFF)

if(BUILD_TESTING)
  add_executable(LaaExecutableTests tests/laa_executable_tests.cpp src/launcher/laa_executable.cpp)
  target_link_libraries(LaaExecutableTests PRIVATE RONModBase::SDK)
  add_test(NAME launcher_laa_executable COMMAND LaaExecutableTests)
  add_executable(TooltipValuesTests tests/tooltip_values_tests.cpp)
  target_link_libraries(TooltipValuesTests PRIVATE RONModBase::SDK)
  add_test(NAME tooltip_values COMMAND TooltipValuesTests)
  add_library(SettingsResourceFixture SHARED tests/settings_resource_fixture.cpp tests/settings_resource_fixture.rc)
  add_executable(ModSettingsTests tests/mod_settings_tests.cpp)
  add_dependencies(ModSettingsTests SettingsResourceFixture)
  target_link_libraries(ModSettingsTests PRIVATE RONModBase::SDK)
  add_test(NAME mod_settings_model COMMAND ModSettingsTests)
  add_executable(VirtualCacheTests tests/virtual_cache_tests.cpp)
  target_link_libraries(VirtualCacheTests PRIVATE RONModBase::SDK)
  add_test(NAME virtual_cache COMMAND VirtualCacheTests)
  add_executable(VirtualRenderTests tests/virtual_render_tests.cpp)
  target_link_libraries(VirtualRenderTests PRIVATE RONModBase::SDK)
  add_test(NAME virtual_render COMMAND VirtualRenderTests)
  add_executable(VirtualRulesTests tests/virtual_rules_tests.cpp)
  target_link_libraries(VirtualRulesTests PRIVATE RONModBase::SDK)
  add_test(NAME virtual_rules COMMAND VirtualRulesTests)
  add_executable(ModSettingsRenderTests tests/mod_settings_render_tests.cpp)
  target_link_libraries(ModSettingsRenderTests PRIVATE RONModBase::SDK)
  add_test(NAME mod_settings_render COMMAND ModSettingsRenderTests)
  add_executable(WorkshopDiscoveryTests tests/workshop_discovery_tests.cpp)
  target_link_libraries(WorkshopDiscoveryTests PRIVATE ronmodbase_workshop)
  add_test(NAME workshop_discovery COMMAND WorkshopDiscoveryTests)
  add_executable(WorkshopPackageTests tests/workshop_packages_tests.cpp)
  target_link_libraries(WorkshopPackageTests PRIVATE ronmodbase_workshop)
  add_test(NAME workshop_packages COMMAND WorkshopPackageTests)
  add_executable(LauncherUpdateTests tests/launcher_update_tests.cpp src/launcher/updates.cpp)
  target_link_libraries(LauncherUpdateTests PRIVATE RONModBase::SDK winhttp)
  add_test(NAME launcher_updates COMMAND LauncherUpdateTests)
  add_executable(LauncherLayoutTests tests/launcher_layout_tests.cpp src/launcher/manager.rc)
  target_link_libraries(LauncherLayoutTests PRIVATE RONModBase::SDK comctl32)
  add_test(NAME launcher_layout COMMAND LauncherLayoutTests)
  add_executable(LauncherManagerTests
    tests/launcher_manager_tests.cpp src/launcher/manager.cpp src/launcher/workshop.cpp)
  target_compile_definitions(LauncherManagerTests PRIVATE RONMODBASE_RELEASE_VERSION="${PROJECT_VERSION}")
  target_link_libraries(LauncherManagerTests PRIVATE ronmodbase_workshop ronmodbase_settings_editor shell32)
  add_test(NAME launcher_manager COMMAND LauncherManagerTests)
  add_executable(BhsLobbyTransferTests tests/bhs_lobby_transfer_tests.cpp)
  target_link_libraries(BhsLobbyTransferTests PRIVATE RONModBase::SDK)
  add_test(NAME bhs_lobby_transfer COMMAND BhsLobbyTransferTests)
  add_executable(AutomaticScriptCheckpointTests tests/automatic_script_checkpoint_tests.cpp)
  target_link_libraries(AutomaticScriptCheckpointTests PRIVATE RONModBase::SDK)
  add_test(NAME automatic_script_checkpoint COMMAND AutomaticScriptCheckpointTests)
  add_test(NAME launcher_lobby_panel COMMAND LauncherManagerTests --lobby-panel)
  set_tests_properties(launcher_lobby_panel PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
  add_executable(LauncherSettingsEditorTests tests/launcher_settings_editor_tests.cpp)
  target_link_libraries(LauncherSettingsEditorTests PRIVATE ronmodbase_settings_editor ronmodbase_workshop)
  add_test(NAME launcher_settings_editor COMMAND LauncherSettingsEditorTests)
  set_tests_properties(launcher_settings_editor PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
  add_executable(RoNFixesAdditiveModsTests tests/additive_mods_tests.cpp)
  target_link_libraries(RoNFixesAdditiveModsTests PRIVATE RONModBase::SDK)
  add_test(NAME additive_mods COMMAND RoNFixesAdditiveModsTests)
  add_executable(XmlCombinationTests tests/xml_combination_tests.cpp)
  target_link_libraries(XmlCombinationTests PRIVATE RONModBase::SDK)
  add_test(NAME xml_combination COMMAND XmlCombinationTests)
  add_executable(RoNFixesModPackagesTests tests/mod_packages_tests.cpp)
  target_link_libraries(RoNFixesModPackagesTests PRIVATE RONModBase::SDK)
  add_test(NAME mod_packages COMMAND RoNFixesModPackagesTests)
  add_executable(RoNFixesLobbyFingerprintTests tests/lobby_fingerprint_tests.cpp)
  target_link_libraries(RoNFixesLobbyFingerprintTests PRIVATE RONModBase::SDK)
  add_test(NAME multiplayer_lobby_fingerprint COMMAND RoNFixesLobbyFingerprintTests)
  add_executable(RoNFixesLobbyDiagnosticsTests tests/lobby_mod_diagnostics_tests.cpp)
  target_link_libraries(RoNFixesLobbyDiagnosticsTests PRIVATE RONModBase::SDK)
  add_test(NAME multiplayer_lobby_diagnostics COMMAND RoNFixesLobbyDiagnosticsTests)
  add_executable(RoNFixesLobbyAgreementTests tests/lobby_start_agreement_tests.cpp)
  target_link_libraries(RoNFixesLobbyAgreementTests PRIVATE RONModBase::SDK)
  add_test(NAME multiplayer_lobby_agreement COMMAND RoNFixesLobbyAgreementTests)
  add_executable(RoNFixesPackageInventoryTests tests/installed_packages_tests.cpp)
  target_link_libraries(RoNFixesPackageInventoryTests PRIVATE RONModBase::SDK)
  add_test(NAME multiplayer_package_inventory COMMAND RoNFixesPackageInventoryTests)
  add_executable(RoNFixesModObservationTests tests/mod_observation_tests.cpp)
  target_link_libraries(RoNFixesModObservationTests PRIVATE ronmodbase_components)
  add_test(NAME mod_observation COMMAND RoNFixesModObservationTests)
  add_executable(RoNFixesModArtifactObservationTests
    tests/mod_artifact_observation_tests.cpp src/fixes/mod_observation/artifact.cpp)
  target_link_libraries(RoNFixesModArtifactObservationTests PRIVATE RONModBase::SDK)
  add_test(NAME mod_artifact_observation COMMAND RoNFixesModArtifactObservationTests)
  add_executable(RoNFixesModArtifactSidecarTests tests/mod_artifact_sidecar_tests.cpp)
  target_link_libraries(RoNFixesModArtifactSidecarTests PRIVATE RONModBase::SDK)
  add_test(NAME mod_artifact_sidecar COMMAND RoNFixesModArtifactSidecarTests)

  add_executable(MinimapSelectionCandidatesTests tests/minimap_selection_candidates_tests.cpp)
  target_link_libraries(MinimapSelectionCandidatesTests PRIVATE RONModBase::SDK)
  add_test(NAME minimap_selection_candidates COMMAND MinimapSelectionCandidatesTests)

  if(RONMODBASE_GAME_DIR)
    file(SHA256 "${RONMODBASE_GAME_DIR}/riseofnations.exe" game_hash)
    if(NOT game_hash STREQUAL "30478a44b577cb11ebcbbbf53d3e93ba02fd2aacf3bdefa6552c9b6449625079")
      message(FATAL_ERROR "RONMODBASE_GAME_DIR must contain EE Steam build 14787288")
    endif()
    add_executable(RoNFixesModAcquisitionTests tests/mod_acquisition_tests.cpp)
    target_link_libraries(RoNFixesModAcquisitionTests PRIVATE ronmodbase_components)
    add_test(NAME virtual_render_stock COMMAND VirtualRenderTests "${RONMODBASE_GAME_DIR}/Data")
    set_tests_properties(virtual_render_stock PROPERTIES LABELS game)
    add_test(NAME tooltip_stock_languages COMMAND TooltipValuesTests "${RONMODBASE_GAME_DIR}/Data")
    set_tests_properties(tooltip_stock_languages PROPERTIES LABELS game)
    add_test(NAME multiplayer_mod_acquisition COMMAND RoNFixesModAcquisitionTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(multiplayer_mod_acquisition PROPERTIES LABELS "game")
    add_executable(CameraZoomTests tests/camera_zoom_tests.cpp)
    target_link_libraries(CameraZoomTests PRIVATE RONModBase::SDK)
    add_test(NAME shared_camera_zoom_native COMMAND CameraZoomTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(shared_camera_zoom_native PROPERTIES LABELS "game")
    add_executable(SharedGameplayFixTests tests/shared_gameplay_fix_tests.cpp)
    target_link_libraries(SharedGameplayFixTests PRIVATE ronmodbase_components)
    add_test(NAME shared_gameplay_fixes_native COMMAND SharedGameplayFixTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(shared_gameplay_fixes_native PROPERTIES LABELS "game")
    add_executable(TerrainPickingTests tests/terrain_picking_tests.cpp)
    target_link_libraries(TerrainPickingTests PRIVATE RONModBase::SDK)
    add_test(NAME terrain_picking_native COMMAND TerrainPickingTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(terrain_picking_native PROPERTIES LABELS "game")
    add_executable(NukeScreenEffectsTests tests/nuke_screen_effects_tests.cpp)
    target_link_libraries(NukeScreenEffectsTests PRIVATE RONModBase::SDK)
    add_test(NAME nuke_screen_effects_native COMMAND NukeScreenEffectsTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(nuke_screen_effects_native PROPERTIES LABELS "game")
    add_executable(LocalColoredPingsTests tests/local_colored_pings_tests.cpp)
    target_link_libraries(LocalColoredPingsTests PRIVATE RONModBase::SDK)
    add_test(NAME local_colored_pings_native COMMAND LocalColoredPingsTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(local_colored_pings_native PROPERTIES LABELS "game")
    add_executable(MinimapDragTests tests/minimap_drag_tests.cpp)
    target_link_libraries(MinimapDragTests PRIVATE RONModBase::SDK)
    add_test(NAME minimap_drag_native COMMAND MinimapDragTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(minimap_drag_native PROPERTIES LABELS "game")
    add_executable(MinimapProjectionTests tests/minimap_projection_tests.cpp)
    target_link_libraries(MinimapProjectionTests PRIVATE RONModBase::SDK)
    add_test(NAME minimap_zoom_projection_native COMMAND MinimapProjectionTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(minimap_zoom_projection_native PROPERTIES LABELS "game")
    add_executable(MinimapZoomTests tests/minimap_zoom_tests.cpp)
    target_link_libraries(MinimapZoomTests PRIVATE RONModBase::SDK)
    add_test(NAME minimap_zoom_native COMMAND MinimapZoomTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(minimap_zoom_native PROPERTIES LABELS "game")
    add_executable(MinimapSelectionTests tests/minimap_selection_tests.cpp)
    target_link_libraries(MinimapSelectionTests PRIVATE RONModBase::SDK)
    add_test(NAME minimap_selection_native COMMAND MinimapSelectionTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(minimap_selection_native PROPERTIES LABELS "game")
    add_executable(SelectionRenderTests tests/selection_render_tests.cpp)
    target_link_libraries(SelectionRenderTests PRIVATE RONModBase::SDK)
    add_test(NAME selection_render_native COMMAND SelectionRenderTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(selection_render_native PROPERTIES LABELS "game")
    add_executable(SelectionOverflowTests tests/selection_overflow_tests.cpp)
    target_link_libraries(SelectionOverflowTests PRIVATE RONModBase::SDK)
    add_test(NAME selection_overflow_native COMMAND SelectionOverflowTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(selection_overflow_native PROPERTIES LABELS "game")
    add_executable(SelectionOrderCaptureTests tests/selection_order_capture_tests.cpp)
    target_link_libraries(SelectionOrderCaptureTests PRIVATE RONModBase::SDK)
    add_test(NAME selection_order_capture_native COMMAND SelectionOrderCaptureTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(selection_order_capture_native PROPERTIES LABELS "game")
    add_executable(SelectionBuildCaptureTests tests/selection_build_capture_tests.cpp)
    target_link_libraries(SelectionBuildCaptureTests PRIVATE RONModBase::SDK)
    add_test(NAME selection_build_capture_native COMMAND SelectionBuildCaptureTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(selection_build_capture_native PROPERTIES LABELS "game")
    add_executable(HostCommandsTests tests/host_commands_tests.cpp)
    target_link_libraries(HostCommandsTests PRIVATE ronmodbase_components)
    add_test(NAME host_commands_native COMMAND HostCommandsTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(host_commands_native PROPERTIES LABELS "game")
    add_executable(SelectionOrdersTests tests/selection_orders_tests.cpp)
    target_link_libraries(SelectionOrdersTests PRIVATE RONModBase::SDK)
    add_test(NAME selection_orders_queue COMMAND SelectionOrdersTests)
    add_executable(PathSearchBudgetTests tests/path_search_budget_tests.cpp)
    target_link_libraries(PathSearchBudgetTests PRIVATE RONModBase::SDK)
    add_test(NAME path_search_budget_native COMMAND PathSearchBudgetTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(path_search_budget_native PROPERTIES LABELS "game")
    add_executable(PathTreeCacheTests tests/path_tree_cache_tests.cpp)
    target_link_libraries(PathTreeCacheTests PRIVATE RONModBase::SDK)
    add_test(NAME path_tree_cache_native COMMAND PathTreeCacheTests "${RONMODBASE_GAME_DIR}/riseofnations.exe")
    set_tests_properties(path_tree_cache_native PROPERTIES LABELS "game")
  endif()
  add_executable(RoNFixesTests tests/core_tests.cpp src/hooks/manager.cpp)
  target_compile_definitions(RoNFixesTests PRIVATE RONFIXES_TESTING=1)
  target_link_libraries(RoNFixesTests PRIVATE RONModBase::SDK shell32)
  add_executable(ContextDispatchTests tests/context_dispatch_tests.cpp)
  target_link_libraries(ContextDispatchTests PRIVATE RONModBase::SDK)
  add_test(NAME context_dispatch COMMAND ContextDispatchTests)
  add_executable(RendererModuleDispatchTests tests/renderer_module_dispatch_tests.cpp)
  target_link_libraries(RendererModuleDispatchTests PRIVATE RONModBase::SDK)
  add_test(NAME renderer_module_dispatch COMMAND RendererModuleDispatchTests)
  add_executable(CityCaptureTests tests/city_capture_tests.cpp)
  target_link_libraries(CityCaptureTests PRIVATE RONModBase::SDK)
  add_test(NAME city_capture_dispatch COMMAND CityCaptureTests)
  add_executable(BuildingDispatchTests tests/building_dispatch_tests.cpp)
  target_link_libraries(BuildingDispatchTests PRIVATE RONModBase::SDK)
  add_test(NAME building_dispatch COMMAND BuildingDispatchTests)
  add_library(ContextCallbacksExample SHARED examples/context_callbacks.cpp)
  target_include_directories(ContextCallbacksExample PRIVATE include)
  set_target_properties(ContextCallbacksExample PROPERTIES OUTPUT_NAME context_example)
  add_executable(RoNFixesFeatureStatusTests tests/feature_status_tests.cpp)
  target_link_libraries(RoNFixesFeatureStatusTests PRIVATE RONModBase::SDK)
  add_test(NAME feature_status_profiles COMMAND RoNFixesFeatureStatusTests "${CMAKE_CURRENT_SOURCE_DIR}/config")
  add_executable(RoNFixesFixture tests/fixture.cpp tests/fixture.def examples/query_feature.c)
  target_link_options(RoNFixesFixture PRIVATE "/DEF:${CMAKE_CURRENT_SOURCE_DIR}/tests/fixture.def")
  target_include_directories(RoNFixesFixture PRIVATE include)
  add_library(RoNFixesFixturePlugin SHARED tests/fixture_plugin.c)
  target_include_directories(RoNFixesFixturePlugin PRIVATE include)
  set_target_properties(RoNFixesFixturePlugin PROPERTIES OUTPUT_NAME fixture_plugin)
  add_executable(WorkshopPlanTests tests/workshop_plan_tests.cpp)
  target_link_libraries(WorkshopPlanTests PRIVATE RONModBase::SDK)
  add_library(RoNFixesFixtureGrowthSettings SHARED tests/fixture_growth_settings.c)
  target_include_directories(RoNFixesFixtureGrowthSettings PRIVATE include)
  set_target_properties(RoNFixesFixtureGrowthSettings PROPERTIES OUTPUT_NAME fixture_growth_settings)
  add_dependencies(WorkshopPlanTests RoNFixesFixturePlugin RoNFixesFixtureGrowthSettings)
  add_test(NAME workshop_bootstrap_plan COMMAND WorkshopPlanTests "$<TARGET_FILE:RoNFixesFixturePlugin>"
    "$<TARGET_FILE:ModSettingsExample>" "$<TARGET_FILE:RoNFixesFixtureGrowthSettings>")
  foreach(owner IN ITEMS 1 2)
    if(owner EQUAL 1)
      set(owner_id fixture_group_a)
    else()
      set(owner_id fixture_group_b)
    endif()
    add_library(${owner_id} SHARED tests/hook_group_fixture.c)
    target_include_directories(${owner_id} PRIVATE include)
    target_compile_definitions(${owner_id} PRIVATE RON_HOOK_GROUP_FIXTURE_OWNER=${owner})
  endforeach()
  add_executable(HookGroupTests tests/hook_group_tests.cpp)
  target_link_libraries(HookGroupTests PRIVATE RONModBase::SDK)
  add_dependencies(HookGroupTests fixture_group_a fixture_group_b)
  if(RONMODBASE_GAME_DIR)
    add_test(NAME plugin_hook_groups COMMAND HookGroupTests "$<TARGET_FILE_DIR:fixture_group_a>"
      "${RONMODBASE_GAME_DIR}/riseofnations.exe")
  else()
    add_test(NAME plugin_hook_groups COMMAND HookGroupTests "$<TARGET_FILE_DIR:fixture_group_a>")
  endif()
  set_tests_properties(plugin_hook_groups PROPERTIES TIMEOUT 40)
  add_library(RoNFixesFixtureHookPlugin SHARED tests/fixture_plugin.c)
  target_include_directories(RoNFixesFixtureHookPlugin PRIVATE include)
  target_compile_definitions(RoNFixesFixtureHookPlugin PRIVATE RF_FIXTURE_HOOK_PLUGIN=1)
  set_target_properties(RoNFixesFixtureHookPlugin PROPERTIES OUTPUT_NAME fixture_hook)
  foreach(owner IN ITEMS 1 2)
    if(owner EQUAL 1)
      set(owner_id fixture_context_a)
    else()
      set(owner_id fixture_context_b)
    endif()
    add_library(${owner_id} SHARED tests/context_fixture_plugin.c)
    target_include_directories(${owner_id} PRIVATE include)
    target_compile_definitions(${owner_id} PRIVATE RON_CONTEXT_FIXTURE_OWNER=${owner})
  endforeach()
  add_library(RoNFixesProbe SHARED src/core/runtime.cpp src/core/exports.def)
  target_compile_definitions(RoNFixesProbe PRIVATE RONFIXES_TEST_HOST=1)
  target_link_libraries(RoNFixesProbe PRIVATE RONModBase::SDK)
  # These fixtures inspect themselves or pass through the same launcher identity check.
  foreach(target IN ITEMS RoNFixesFixture RoNFixesProbe RoNFixesTests LaaExecutableTests)
    target_link_options("${target}" PRIVATE "${ronmodbase_codeview_options}")
  endforeach()
  add_test(NAME core COMMAND RoNFixesTests)
  add_test(NAME launcher_bootstrap COMMAND RONModBaseLauncher
    --game "$<TARGET_FILE:RoNFixesFixture>" --dll "$<TARGET_FILE:RoNFixesProbe>"
    --config "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixture.ini" --log "${CMAKE_BINARY_DIR}/launcher-test.log"
    -- "space argument" "quote\"argument" "trailing\\")
  add_test(NAME feature_status_before_bootstrap
    COMMAND RoNFixesFixture --api-before-bootstrap "$<TARGET_FILE:RoNFixesProbe>")
  add_test(NAME launcher_all_features_off COMMAND RONModBaseLauncher
    --game "$<TARGET_FILE:RoNFixesFixture>" --dll "$<TARGET_FILE:RoNFixesProbe>"
    --config "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixture_off.ini" --log "${CMAKE_BINARY_DIR}/launcher-all-off.log"
    -- "space argument" "quote\"argument" "trailing\\" "--all-off")
  add_test(NAME feature_status_via_bundle COMMAND RONModBaseLauncher
    --game "$<TARGET_FILE:RoNFixesFixture>" --dll "$<TARGET_FILE:RoNFixesProbe>"
    --config "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixture_bundle.ini" --log "${CMAKE_BINARY_DIR}/launcher-bundle.log"
    -- "space argument" "quote\"argument" "trailing\\" "--search-bundle")
  set_tests_properties(core launcher_bootstrap feature_status_profiles feature_status_before_bootstrap
    launcher_all_features_off feature_status_via_bundle PROPERTIES TIMEOUT 40)
  add_library(ModSettingsExample SHARED examples/mod-settings/native/settings_example.c)
  target_include_directories(ModSettingsExample PRIVATE include)
  target_compile_options(ModSettingsExample PRIVATE /utf-8)
  set_target_properties(ModSettingsExample PROPERTIES OUTPUT_NAME settings_example)
  add_dependencies(WorkshopPlanTests ModSettingsExample)
  if(RONMODBASE_PYTHON)
    add_test(NAME mod_settings_plugin_startup COMMAND "${RONMODBASE_PYTHON}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/mod_settings_bootstrap_test.py"
      --launcher "$<TARGET_FILE:RONModBaseLauncher>" --probe "$<TARGET_FILE:RoNFixesProbe>"
      --game "$<TARGET_FILE:RoNFixesFixture>" --plugin "$<TARGET_FILE:ModSettingsExample>"
      --profile "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixture_off.ini"
      --manifest "${CMAKE_CURRENT_SOURCE_DIR}/examples/mod-settings/native/ronmodbase-settings.xml")
    set_tests_properties(mod_settings_plugin_startup PROPERTIES TIMEOUT 65)
    add_test(NAME bootstrap_contracts COMMAND "${RONMODBASE_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_test.py"
      --bin "$<TARGET_FILE_DIR:RoNFixesFixture>" --plugin "$<TARGET_FILE:RoNFixesFixturePlugin>"
      --hook-plugin "$<TARGET_FILE:RoNFixesFixtureHookPlugin>"
      --context-plugin "$<TARGET_FILE:fixture_context_a>" "$<TARGET_FILE:fixture_context_b>")
    set_tests_properties(bootstrap_contracts PROPERTIES TIMEOUT 180)
  endif()
endif()

install(TARGETS RONModBase RONModBaseLauncher RONModBaseMods RUNTIME DESTINATION .)
install(TARGETS ${ronmodbase_plugin_targets} RUNTIME DESTINATION plugins)
install(FILES config/RONModBase.ini config/AllesAus.ini README.md LICENSE DESTINATION .)
install(DIRECTORY include/ DESTINATION include)
install(DIRECTORY examples/ DESTINATION examples)
install(DIRECTORY docs/ DESTINATION docs)
install(FILES third_party/Versions.md DESTINATION third_party)
install(FILES scripts/windows/Start-RONModBase.cmd scripts/windows/Start-RONModBase.ps1 DESTINATION .)
if(BUILD_TESTING AND RONMODBASE_LOAD_PROBE_DIR)
  include("${RONMODBASE_LOAD_PROBE_DIR}/probe.cmake")
endif()

ronmodbase_install_dependency_licenses()
if(RONMODBASE_INSTALL_SYMBOLS)
  foreach(target RONModBase RONModBaseLauncher IN LISTS ronmodbase_plugin_targets)
    install(FILES "$<TARGET_PDB_FILE:${target}>" DESTINATION symbols)
  endforeach()
endif()
