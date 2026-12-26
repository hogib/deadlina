// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_DSP_DENORMALS_HPP
#define LINA_DSP_DENORMALS_HPP

namespace lina::dsp {

/// While it lives, floating-point numbers too small to be normal are taken
/// for and written as zero on this thread. Arithmetic with them is many times
/// slower, and a filter or a reverb that fades out makes them by the
/// thousand (docs/design/17, "Rules every device follows", 6).
class FlushDenormals {
public:
  FlushDenormals() noexcept [[clang::nonblocking]];
  ~FlushDenormals() [[clang::nonblocking]];

  FlushDenormals(const FlushDenormals &) = delete;
  FlushDenormals &operator=(const FlushDenormals &) = delete;
  FlushDenormals(FlushDenormals &&) = delete;
  FlushDenormals &operator=(FlushDenormals &&) = delete;

private:
  unsigned int before_;
};

} // namespace lina::dsp

#endif // LINA_DSP_DENORMALS_HPP
