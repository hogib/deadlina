# SPDX-License-Identifier: GPL-3.0-or-later
#
# lina_engine: the playback engine behind LINA-only headers
# (docs/design/13-architecture.md). Tracktion and JUCE are linked privately, so their headers
# and compile definitions do not reach targets that link lina::engine.
# ALSA is used directly only to read the PCM name hints that tell which output is the system's
# shared default (system_devices.cpp); JUCE links it as well. Approved 2026-12-06.
find_package(ALSA REQUIRED)

lina_add_library(lina_engine
  SOURCES
    audio_plan.cpp
    audio_player.cpp
    automation.cpp
    block_runner.cpp
    bypass_fade.cpp
    built_in_devices.cpp
    engine.cpp
    engine_plugins.cpp
    hosted_plugins.cpp
    live_control.cpp
    media_file.cpp
    message_thread.cpp
    metronome.cpp
    midi_events.cpp
    midi_outlet.cpp
    mixing.cpp
    note_player.cpp
    plugin_scan.cpp
    plugin_scan_child.cpp
    plugin_scanner.cpp
    prefaulter.cpp
    projection.cpp
    recorder.cpp
    recording_writer.cpp
    sequence.cpp
    sequencer.cpp
    session_control.cpp
    session_cues.cpp
    session_lane.cpp
    session_pattern.cpp
    sinc_kernel.cpp
    slot_notes.cpp
    stretcher.cpp
    system_devices.cpp
    time_map.cpp
    track_input.cpp
  PUBLIC_LIBRARIES
    lina::model
  PRIVATE_LIBRARIES
    lina::dsp
    lina::tracktion
    ALSA::ALSA)
target_include_directories(lina_engine PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/internal")

# For code inside the engine tier and its tests only: what has to reach the Tracktion objects
# behind an Engine, such as tests that build an edit by hand and the test instrument and
# effect. It hands out Tracktion's and JUCE's headers, so nothing above the engine (bridge,
# interface, application) may link it.
add_library(lina_engine_internals INTERFACE)
add_library(lina::engine_internals ALIAS lina_engine_internals)
target_include_directories(lina_engine_internals INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/internal")
target_link_libraries(lina_engine_internals INTERFACE lina::engine lina::dsp lina::tracktion)
