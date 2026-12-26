// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_TESTS_DSP_ALLOCATION_COUNT_HPP
#define LINA_TESTS_DSP_ALLOCATION_COUNT_HPP

#include <cstdint>

namespace lina::dsp::testing {

/// How often this thread has asked for memory, or given some back, through
/// the C++ operators so far. (What goes to malloc() by itself is seen by
/// RealtimeSanitizer in its own preset.)
std::uint64_t allocationCount();
/// False in the sanitizers' builds: they bring operators of their own, which
/// find more than a count does.
bool countsAllocations();

} // namespace lina::dsp::testing

#endif // LINA_TESTS_DSP_ALLOCATION_COUNT_HPP
