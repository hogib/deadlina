# SPDX-License-Identifier: GPL-3.0-or-later
#
# lina_ui: the interface's C++ side (docs/design/13-architecture.md): the document controller,
# the transport, the command registry and its list, thin models over the document, the layout
# and the appearance. Qt only: it reaches the engine through lina_bridge's Playback and never
# sees a JUCE or Tracktion type. Waveform overviews come from lina_media, whose public headers
# hold no JUCE type either. Its types form the QML module Lina.Ui; the QML itself is in
# qml/ (module Lina.Shell).
#
# Headers are listed with the sources so that moc and QML type registration see them.
lina_add_library(lina_ui
  SOURCES
    appearance.cpp
    arrangement_controller.cpp
    arrangement_headers.cpp
    arrangement_rows.cpp
    arrangement_tiles.cpp
    arrangement_view.cpp
    automation_controller.cpp
    automation_lanes.cpp
    clip_editor_controller.cpp
    command_palette.cpp
    command_registry.cpp
    control_editor.cpp
    device_browser.cpp
    device_chain_controller.cpp
    device_parameters.cpp
    document_controller.cpp
    export_controller.cpp
    preferences.cpp
    fault_text.cpp
    lane_tiles.cpp
    level_meter.cpp
    mesh.cpp
    mixer_controller.cpp
    mixer_values.cpp
    note_editor_view.cpp
    parameter_control.cpp
    placement.cpp
    prompt.cpp
    scene_text.cpp
    session_controller.cpp
    session_view.cpp
    sg_nodes.cpp
    shell.cpp
    shell_mixer.cpp
    shortcut_dispatcher.cpp
    timeline.cpp
    track_list_model.cpp
    track_selection.cpp
    transport_controller.cpp
    units.cpp
    waveform.cpp
    workspace.cpp
    include/lina/ui/appearance.hpp
    include/lina/ui/arrangement_controller.hpp
    include/lina/ui/arrangement_headers.hpp
    include/lina/ui/arrangement_rows.hpp
    include/lina/ui/arrangement_tiles.hpp
    include/lina/ui/arrangement_view.hpp
    include/lina/ui/automation_controller.hpp
    include/lina/ui/automation_lanes.hpp
    include/lina/ui/clip_editor_controller.hpp
    include/lina/ui/command_palette.hpp
    include/lina/ui/command_registry.hpp
    include/lina/ui/control_editor.hpp
    include/lina/ui/device_browser.hpp
    include/lina/ui/device_chain_controller.hpp
    include/lina/ui/device_parameters.hpp
    include/lina/ui/document_controller.hpp
    include/lina/ui/export_controller.hpp
    include/lina/ui/preferences.hpp
    include/lina/ui/fault_text.hpp
    include/lina/ui/lane_tiles.hpp
    include/lina/ui/level_meter.hpp
    include/lina/ui/mesh.hpp
    include/lina/ui/mixer_controller.hpp
    include/lina/ui/mixer_values.hpp
    include/lina/ui/note_editor_view.hpp
    include/lina/ui/object_ids.hpp
    include/lina/ui/parameter_control.hpp
    include/lina/ui/placement.hpp
    include/lina/ui/prompt.hpp
    include/lina/ui/scene_text.hpp
    include/lina/ui/session_controller.hpp
    include/lina/ui/session_view.hpp
    include/lina/ui/sg_nodes.hpp
    include/lina/ui/shell.hpp
    include/lina/ui/shortcut_dispatcher.hpp
    include/lina/ui/timeline.hpp
    include/lina/ui/track_list_model.hpp
    include/lina/ui/track_selection.hpp
    include/lina/ui/transport_controller.hpp
    include/lina/ui/units.hpp
    include/lina/ui/waveform.hpp
    include/lina/ui/workspace.hpp
  PUBLIC_LIBRARIES
    Qt6::Core
    Qt6::Gui
    Qt6::Qml
    Qt6::Quick
    lina::bridge
    lina::format
    lina::media
    lina::model)
set_target_properties(lina_ui PROPERTIES AUTOMOC ON)
# The generated type registration includes each header by its bare name.
target_include_directories(lina_ui PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include/lina/ui")

qt_add_qml_module(lina_ui
  URI Lina.Ui
  VERSION 1.0
  RESOURCE_PREFIX /qt/qml)
