# SPDX-License-Identifier: GPL-3.0-or-later
#
# Plugins of LINA's own in the formats LINA hosts, for the tests of plugin hosting
# (docs/design/14-build-test-and-ci.md, "Test tiers"): tests never depend on plugins installed
# on the machine. Written against the LV2 headers and VST3 interfaces bundled with JUCE. Never
# shipped. Each test copies the bundles it needs into a folder of its own.
#
# Laid out under ${LINA_TEST_PLUGIN_DIR}:
#   lv2/lina-test.lv2/                 gain, tone (lv2/lina_test_lv2.cpp)
#   lv2/lina-test-crash.lv2/           crash (the same binary)
#   lv2/lina-test-hang.lv2/            hang (the same binary)
#   lv2/lina-test-refuse.lv2/          refuse (the same binary)
#   vst3/lina-test-gain.vst3/          the gain effect (vst3/lina_test_vst3.cpp)
#   vst3/lina-test-crash.vst3/         aborts when scanned
#   vst3/lina-test-refuse.vst3/        is listed but cannot be made
#   vst3/lina-test-late.vst3/          a gain that delays by 100 frames and reports it
#   vst3/lina-test-twin.vst3/          another gain whose class ID JUCE hashes as the gain's

set(lina_juce_formats
  "${PROJECT_SOURCE_DIR}/third_party/tracktion_engine/modules/juce/modules/juce_audio_processors/format_types")
set(LINA_TEST_PLUGIN_DIR "${CMAKE_BINARY_DIR}/tests/plugins" PARENT_SCOPE)
set(lina_test_plugin_dir "${CMAKE_BINARY_DIR}/tests/plugins")

# A plugin binary: a module that exports only its entry points.
function(lina_add_test_plugin name output_dir)
  add_library(${name} MODULE ${ARGN})
  set_target_properties(${name} PROPERTIES
    PREFIX ""
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    LIBRARY_OUTPUT_DIRECTORY "${output_dir}")
  target_link_libraries(${name} PRIVATE lina::warnings)
endfunction()

# --- LV2 ---
# One binary holds all four plugins; each bundle describes some of them, so that the faulty
# ones are scanned only where a test asks for them.
foreach(bundle lina-test lina-test-crash lina-test-hang lina-test-refuse)
  string(REPLACE "-" "_" target "${bundle}_lv2")
  set(dir "${lina_test_plugin_dir}/lv2/${bundle}.lv2")
  lina_add_test_plugin(${target} "${dir}" lv2/lina_test_lv2.cpp)
  set_target_properties(${target} PROPERTIES OUTPUT_NAME lina_test_lv2)
  target_include_directories(${target} SYSTEM PRIVATE "${lina_juce_formats}/LV2_SDK/lv2")
  configure_file(lv2/${bundle}/manifest.ttl "${dir}/manifest.ttl" COPYONLY)
  configure_file(lv2/${bundle}/plugins.ttl "${dir}/plugins.ttl" COPYONLY)
endforeach()

# --- VST3 ---
# The interface identifiers the module needs are defined by the SDK's own sources, compiled
# into it without warnings: they are not LINA's code.
set(lina_vst3_sdk "${lina_juce_formats}/VST3_SDK")
add_library(lina_test_vst3_iids OBJECT
  "${lina_vst3_sdk}/pluginterfaces/base/coreiids.cpp"
  "${lina_vst3_sdk}/pluginterfaces/base/funknown.cpp"
  "${lina_vst3_sdk}/public.sdk/source/vst/vstinitiids.cpp")
target_include_directories(lina_test_vst3_iids SYSTEM PRIVATE "${lina_vst3_sdk}")
target_compile_options(lina_test_vst3_iids PRIVATE -w)
set_target_properties(lina_test_vst3_iids PROPERTIES
  CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

foreach(variant gain crash refuse twin late)
  set(bundle "${lina_test_plugin_dir}/vst3/lina-test-${variant}.vst3")
  set(target lina_test_vst3_${variant})
  lina_add_test_plugin(${target} "${bundle}/Contents/${CMAKE_SYSTEM_PROCESSOR}-linux"
    vst3/lina_test_vst3.cpp $<TARGET_OBJECTS:lina_test_vst3_iids>)
  set_target_properties(${target} PROPERTIES OUTPUT_NAME "lina-test-${variant}")
  target_include_directories(${target} SYSTEM PRIVATE "${lina_vst3_sdk}")
endforeach()
target_compile_definitions(lina_test_vst3_crash PRIVATE LINA_TEST_VST3_CRASH)
target_compile_definitions(lina_test_vst3_refuse PRIVATE LINA_TEST_VST3_REFUSE)
target_compile_definitions(lina_test_vst3_twin PRIVATE LINA_TEST_VST3_TWIN)
target_compile_definitions(lina_test_vst3_late PRIVATE LINA_TEST_VST3_LATE)
# The refusing variant counts what it made in a static; the host may unload the module between
# listing and making the plugin, which must not reset the count.
target_link_options(lina_test_vst3_refuse PRIVATE -Wl,-z,nodelete)

add_custom_target(lina_test_plugins DEPENDS
  lina_test_lv2 lina_test_crash_lv2 lina_test_hang_lv2
  lina_test_refuse_lv2 lina_test_vst3_gain lina_test_vst3_crash
  lina_test_vst3_refuse lina_test_vst3_twin lina_test_vst3_late)
