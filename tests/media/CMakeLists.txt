# SPDX-License-Identifier: GPL-3.0-or-later
#
# Media tier: imports, conversion, overviews and tempo estimates, on project folders in the
# format tier's scratch folder. The tests write and read audio files with the engine's
# framework, so they link it directly.
lina_add_catch_test(lina_media_tests
  SOURCES
    analysis_test.cpp
    audio_export_test.cpp
    beat_lag_test.cpp
    clip_import_test.cpp
    import_test.cpp
    media_service_test.cpp
    recording_test.cpp
  LIBRARIES lina::media lina::format_test_support lina::tracktion
  PROPERTIES
    FAIL_REGULAR_EXPRESSION "JUCE Assertion failure|Leaked objects detected")
target_compile_definitions(lina_media_tests PRIVATE
  LINA_AUDIO_REFS_DIR="${PROJECT_SOURCE_DIR}/tests/audio-refs")
# The peak picking of tempo estimates is tested on its own.
target_include_directories(lina_media_tests PRIVATE "${PROJECT_SOURCE_DIR}/src/media/internal")
