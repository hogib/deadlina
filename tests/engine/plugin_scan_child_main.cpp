// SPDX-License-Identifier: GPL-3.0-or-later
//
// The scanner child that the tests of plugin scanning start: what the LINA
// executable does when it is given the scanner's command line.
#include "lina/engine/plugin_scanner.hpp"

#include <cstddef>
#include <span>

#ifdef __has_feature
#if __has_feature(thread_sanitizer)
// The one ThreadSanitizer report in third-party code that the child meets:
// JUCE's VST3 host takes a MessageManagerLock on the message thread, which
// leaves its entry mutex locked when destroyed (see the engine tests'
// test_environment.cpp).
//
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" const char *__tsan_default_suppressions() {
  return "mutex:juce::MessageManager::Lock::~Lock\n";
}
#endif
#endif

int main(int argc, char **argv) {
  return lina::engine::runPluginScanChild(
      std::span<const char *const>(argv, static_cast<std::size_t>(argc)));
}
