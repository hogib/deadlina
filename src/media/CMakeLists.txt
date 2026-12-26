# SPDX-License-Identifier: GPL-3.0-or-later
#
# lina_media: importing audio files into a project, and what is worked out from them once and
# cached (docs/design/07, 10, 13): decoding, sample rate conversion, waveform overviews and
# tempo estimates, on a worker. Decoding needs the engine's framework, which is linked
# privately: the public headers expose LINA types only, so the interface may use them.
lina_add_library(lina_media
  SOURCES
    analysis.cpp
    audio_export.cpp
    audio_reading.cpp
    beat_lag.cpp
    clip_import.cpp
    executor.cpp
    import.cpp
    media_service.cpp
    recording.cpp
    resampling.cpp
  PUBLIC_LIBRARIES
    lina::model
    lina::format
  PRIVATE_LIBRARIES
    lina::tracktion)
target_include_directories(lina_media PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/internal")
