// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sample rate conversion on import: the engine's bundled libsamplerate at its
// best quality, the converter the engine itself used for its best playback
// (docs/design/13-architecture.md, "The projection as built", 8).
#ifndef LINA_MEDIA_INTERNAL_RESAMPLING_HPP
#define LINA_MEDIA_INTERNAL_RESAMPLING_HPP

#include <memory>
#include <span>
#include <vector>

namespace lina::media::internal {

class Resampler {
public:
  // The most channels the converter takes (MAX_CHANNELS in its src_sinc.c).
  static constexpr int mostChannels = 128;

  // `ratio` is output frames per input frame. Throws std::bad_alloc when
  // the converter cannot be made, std::logic_error when it refuses the
  // channels; the import refuses more than `mostChannels` first.
  Resampler(int channels, double ratio);
  ~Resampler();
  Resampler(const Resampler &) = delete;
  Resampler &operator=(const Resampler &) = delete;
  Resampler(Resampler &&) = delete;
  Resampler &operator=(Resampler &&) = delete;

  // Converts interleaved frames; `last` says no more follow, and the
  // converter's tail is drained into `out` as well. `out` is replaced.
  void process(std::span<const float> in, bool last, std::vector<float> &out);

private:
  struct State;
  std::unique_ptr<State> state_;
  int channels_;
  double ratio_;
};

} // namespace lina::media::internal

#endif // LINA_MEDIA_INTERNAL_RESAMPLING_HPP
