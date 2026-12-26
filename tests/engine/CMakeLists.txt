# SPDX-License-Identifier: GPL-3.0-or-later

add_subdirectory(support)
add_subdirectory(plugins)
get_target_property(lina_engine_test_scratch lina_engine_testing LINA_TEST_SCRATCH_DIR)

# lina_add_engine_test(<name> <source>...)
#
# A Catch2 test of the engine tier. It runs headless: no display, temporary files inside the
# build directory, and it fails when JUCE reports a failed assertion or a leaked object.
function(lina_add_engine_test name)
  lina_add_catch_test(${name}
    SOURCES ${ARGN}
    LIBRARIES lina::engine_testing
    PROPERTIES
      # JUCE's leak detector reports at static destruction, after the test body has returned.
      # The X library's complaint would mean that a test reached an X server.
      FAIL_REGULAR_EXPRESSION "JUCE Assertion failure|Leaked objects detected|Authorization required"
      ENVIRONMENT "TMPDIR=${lina_engine_test_scratch}/tmp"
      # No X server: JUCE must come up without a display, as it does in CI. A display
      # named by a socket that does not exist, so that JUCE's fallback to ":0.0" never
      # reaches the user's own and nothing is connected to (test_environment.hpp).
      ENVIRONMENT_MODIFICATION "DISPLAY=set:/nonexistent/lina-no-display:0")
endfunction()

lina_add_engine_test(lina_engine_smoke_test engine_smoke_test.cpp)
target_compile_definitions(lina_engine_smoke_test PRIVATE
  LINA_TEST_SCRATCH_DIR="${lina_engine_test_scratch}")

lina_add_engine_test(lina_engine_playback_test engine_playback_test.cpp)
lina_add_engine_test(lina_engine_render_test engine_render_test.cpp)

# What the projection computes before it touches the engine, and the engine's other plain
# functions (choosing the default sound device, the playhead's seqlock): plain functions of the document,
# tested without an engine.
lina_add_catch_test(lina_engine_unit_tests
  SOURCES
    audio_plan_test.cpp
    automation_test.cpp
    bypass_fade_test.cpp
    lane_recording_test.cpp
    live_input_test.cpp
    metronome_test.cpp
    sinc_kernel_test.cpp
    midi_events_test.cpp
    midi_outlet_test.cpp
    mixing_test.cpp
    note_player_test.cpp
    sequence_test.cpp
    session_lane_test.cpp
    session_pattern_test.cpp
    system_devices_test.cpp
    time_map_test.cpp
  LIBRARIES lina::engine_internals lina::model_test_support)

# Projection and audio tiers (docs/design/14-build-test-and-ci.md): documents built through
# commands and played through the projection.
function(lina_add_projection_test name)
  lina_add_engine_test(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE lina::model_test_support)
endfunction()

lina_add_projection_test(lina_projection_test projection_test.cpp)
lina_add_projection_test(lina_projection_midi_test projection_midi_test.cpp)
lina_add_projection_test(lina_projection_audio_test projection_audio_test.cpp)
lina_add_projection_test(lina_projection_player_test projection_player_test.cpp)
lina_add_projection_test(lina_projection_mixer_test projection_mixer_test.cpp)
lina_add_projection_test(lina_projection_automation_test projection_automation_test.cpp)
lina_add_projection_test(lina_projection_live_test projection_live_test.cpp)
# What the interface shows of the mixer: levels, the compensated delay, and the clicks that
# follow it.
lina_add_projection_test(lina_mixer_figures_test mixer_figures_test.cpp)
lina_add_projection_test(lina_projection_sequencer_test projection_sequencer_test.cpp)
lina_add_projection_test(lina_projection_session_test projection_session_test.cpp)
lina_add_projection_test(lina_projection_session_audio_test projection_session_audio_test.cpp)
# Recording, monitoring and the metronome, fed through the manual device's inputs.
lina_add_projection_test(lina_recording_test recording_test.cpp)
lina_add_projection_test(lina_recording_review_test recording_review_test.cpp)

# The engine on a system device of a fake sound system, and the playhead.
lina_add_projection_test(lina_engine_system_device_test engine_system_device_test.cpp)

# The oracle: an edit kept in step with generated commands against one built from scratch.
# LINA_PROJECTION_SOAK=<n> in the environment runs n times as many sequences.
lina_add_projection_test(lina_projection_oracle_test projection_oracle_test.cpp)

# Compares a render with the reference file checked in under tests/audio-refs. The test's own
# header says how the file is written anew.
lina_add_projection_test(lina_projection_reference_test projection_reference_test.cpp)
target_compile_definitions(lina_projection_reference_test PRIVATE
  LINA_AUDIO_REFS_DIR="${PROJECT_SOURCE_DIR}/tests/audio-refs")
# A FLAC file for the test of formats that are not played.
target_compile_definitions(lina_projection_audio_test PRIVATE
  LINA_AUDIO_REFS_DIR="${PROJECT_SOURCE_DIR}/tests/audio-refs")

# A bench, not a test: it reads the clock and is not registered with CTest
# (docs/design/14-build-test-and-ci.md, "Benches"). Its header says how to run it.
add_executable(lina_projection_bench projection_bench.cpp)
lina_target_defaults(lina_projection_bench)
target_link_libraries(lina_projection_bench PRIVATE
  Catch2::Catch2WithMain lina::engine_testing lina::model_test_support)

# From a project file to sound: the one test that links the file format as well.
lina_add_projection_test(lina_project_file_render_test project_file_render_test.cpp)
target_link_libraries(lina_project_file_render_test PRIVATE lina::format)

# Doc 11's large project: what edits cost while it plays, and how many playback graphs they
# build. A bench like the one above; its header says how to run it.
add_executable(lina_projection_large_bench projection_large_bench.cpp)
lina_target_defaults(lina_projection_large_bench)
target_link_libraries(lina_projection_large_bench PRIVATE
  Catch2::Catch2WithMain lina::engine_testing lina::model_test_support)

# --- LINA's own devices (docs/design/17-built-in-devices.md) ---
lina_add_projection_test(lina_built_in_devices_test built_in_devices_test.cpp)
target_link_libraries(lina_built_in_devices_test PRIVATE lina::dsp_testing lina::format)

# --- Plugin hosting (docs/design/15-plugin-hosting.md) ---

# The scanner child that the scanner tests start, as the application starts itself.
add_executable(lina_plugin_scan_child plugin_scan_child_main.cpp)
lina_target_defaults(lina_plugin_scan_child)
target_link_libraries(lina_plugin_scan_child PRIVATE lina::engine)
set_property(GLOBAL APPEND PROPERTY LINA_COVERAGE_BINARIES
  "$<TARGET_FILE:lina_plugin_scan_child>")

# Scanning without plugins: the cache, reports, finding bundles, children with a time limit.
lina_add_engine_test(lina_plugin_scan_test plugin_scan_test.cpp)

# Tests with LINA's own test plugins (plugins/), which they copy into their scratch folders.
function(lina_add_plugin_test name)
  lina_add_projection_test(${name} ${ARGN})
  add_dependencies(${name} lina_test_plugins lina_plugin_scan_child)
  target_compile_definitions(${name} PRIVATE
    LINA_TEST_PLUGIN_DIR="${LINA_TEST_PLUGIN_DIR}"
    LINA_PLUGIN_SCAN_CHILD="$<TARGET_FILE:lina_plugin_scan_child>")
endfunction()

lina_add_plugin_test(lina_plugin_scanner_test plugin_scanner_test.cpp)
lina_add_plugin_test(lina_hosted_plugins_test hosted_plugins_test.cpp)
lina_add_plugin_test(lina_hosted_automation_test hosted_automation_test.cpp)
