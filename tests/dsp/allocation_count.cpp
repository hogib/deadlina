// SPDX-License-Identifier: GPL-3.0-or-later
//
// Replaces the global allocation operators of the test executable with ones
// that count. The other forms of the operators, for arrays and those that do
// not throw, call these.
#include "allocation_count.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <new>

#ifdef __has_feature
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) ||     \
    __has_feature(realtime_sanitizer)
#define LINA_SANITIZER_ALLOCATES
#endif
#endif

namespace {

std::uint64_t &count() {
  static thread_local std::uint64_t made = 0;
  return made;
}

} // namespace

std::uint64_t lina::dsp::testing::allocationCount() { return count(); }

#ifdef LINA_SANITIZER_ALLOCATES
bool lina::dsp::testing::countsAllocations() { return false; }
#else
bool lina::dsp::testing::countsAllocations() { return true; }

// NOLINTBEGIN(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory,misc-new-delete-overloads)
void *operator new(std::size_t size) {
  ++count();
  if (void *memory = std::malloc(size == 0 ? 1 : size)) {
    return memory;
  }
  throw std::bad_alloc();
}

void *operator new(std::size_t size, std::align_val_t alignment) {
  ++count();
  const auto step = static_cast<std::size_t>(alignment);
  // A multiple of the alignment, and not nothing.
  const std::size_t whole = (std::max(size, step) + step - 1) / step * step;
  if (void *memory = std::aligned_alloc(step, whole)) {
    return memory;
  }
  throw std::bad_alloc();
}

void operator delete(void *memory) noexcept {
  ++count();
  std::free(memory);
}

void operator delete(void *memory, std::size_t /*size*/) noexcept {
  ++count();
  std::free(memory);
}

void operator delete(void *memory, std::align_val_t /*alignment*/) noexcept {
  ++count();
  std::free(memory);
}

void operator delete(void *memory, std::size_t /*size*/,
                     std::align_val_t /*alignment*/) noexcept {
  ++count();
  std::free(memory);
}
// NOLINTEND(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory,misc-new-delete-overloads)
#endif
