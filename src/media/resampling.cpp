// SPDX-License-Identifier: GPL-3.0-or-later
#include "resampling.hpp"

#include <cmath>
#include <new>
#include <stdexcept>

// The engine compiles libsamplerate into its own namespace
// (tracktion_engine_playback.cpp); its declarations are taken in the same
// way.
namespace tracktion::src {
#include <3rd_party/libsamplerate/samplerate.h>
} // namespace tracktion::src

namespace lina::media::internal {

namespace src = tracktion::src;

struct Resampler::State {
  src::SRC_STATE *handle{nullptr};
};

Resampler::Resampler(int channels, double ratio)
    : state_(std::make_unique<State>()), channels_(channels), ratio_(ratio) {
  if (channels < 1 || channels > mostChannels) {
    throw std::logic_error("the sample rate converter takes 1 to 128 channels");
  }
  int error = 0;
  state_->handle = src::src_new(src::SRC_SINC_BEST_QUALITY, channels, &error);
  if (state_->handle == nullptr) {
    throw std::bad_alloc();
  }
}

Resampler::~Resampler() { src::src_delete(state_->handle); }

void Resampler::process(std::span<const float> in, bool last,
                        std::vector<float> &out) {
  out.clear();
  const long inFrames = static_cast<long>(in.size()) / channels_;
  long used = 0;
  std::vector<float> piece(
      static_cast<std::size_t>((static_cast<double>(inFrames) * ratio_) +
                               1'024.0) *
      static_cast<std::size_t>(channels_));
  for (;;) {
    src::SRC_DATA data{};
    data.data_in =
        in.subspan(static_cast<std::size_t>(used * channels_)).data();
    data.input_frames = inFrames - used;
    data.data_out = piece.data();
    data.output_frames = static_cast<long>(piece.size()) / channels_;
    data.end_of_input = last ? 1 : 0;
    data.src_ratio = ratio_;
    // It fails only on arguments that are not as here.
    if (src::src_process(state_->handle, &data) != 0) {
      throw std::logic_error("the sample rate converter refused its input");
    }
    used += data.input_frames_used;
    out.insert(out.end(), piece.begin(),
               piece.begin() + (data.output_frames_gen * channels_));
    // Done when all input is taken and, at the end, nothing more comes out.
    if (used >= inFrames && (!last || data.output_frames_gen == 0)) {
      return;
    }
  }
}

} // namespace lina::media::internal
