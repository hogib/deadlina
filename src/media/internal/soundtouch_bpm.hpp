// SPDX-License-Identifier: GPL-3.0-or-later
//
// The beat detector of the SoundTouch library that comes with the engine.
// The engine compiles SoundTouch into its own namespace
// (tracktion_engine_timestretch.cpp, as its own tracktion_TempoDetect.h
// declares it); the declarations are taken in the same way. The standard
// headers SoundTouch includes are included first, outside that namespace.
#ifndef LINA_MEDIA_INTERNAL_SOUNDTOUCH_BPM_HPP
#define LINA_MEDIA_INTERNAL_SOUNDTOUCH_BPM_HPP

#include <assert.h> // NOLINT(modernize-deprecated-headers)
#include <stddef.h> // NOLINT(modernize-deprecated-headers)
#include <stdexcept>
#include <stdlib.h> // NOLINT(modernize-deprecated-headers)
#include <string>
#include <vector>

#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wshadow"
#endif

// NOLINTBEGIN
namespace tracktion {
inline namespace engine {
#include <tracktion_engine/3rd_party/soundtouch/include/BPMDetect.h>
} // namespace engine
} // namespace tracktion
// NOLINTEND

#ifdef __clang__
#pragma clang diagnostic pop
#elifdef __GNUC__
#pragma GCC diagnostic pop
#endif

#endif // LINA_MEDIA_INTERNAL_SOUNDTOUCH_BPM_HPP
