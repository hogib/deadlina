// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/dsp/denormals.hpp"

#ifdef __SSE__
#include <xmmintrin.h>
#endif

namespace lina::dsp {

namespace {

#ifdef __SSE__
/// The two bits of the x86 floating-point control register: results that
/// would be denormal become zero, and denormal operands count as zero.
constexpr unsigned int flushBits = 0x8000U | 0x0040U;

unsigned int control() [[clang::nonblocking]] { return _mm_getcsr(); }
void setControl(unsigned int value) [[clang::nonblocking]] {
  _mm_setcsr(value);
}
#else
// Other processors are not built for yet: nothing is switched there.
constexpr unsigned int flushBits = 0;

unsigned int control() [[clang::nonblocking]] { return 0; }
void setControl(unsigned int /*value*/) [[clang::nonblocking]] {}
#endif

} // namespace

FlushDenormals::FlushDenormals() noexcept [[clang::nonblocking]]
    : before_(control()) {
  setControl(before_ | flushBits);
}

FlushDenormals::~FlushDenormals() [[clang::nonblocking]] {
  setControl(before_);
}

} // namespace lina::dsp
