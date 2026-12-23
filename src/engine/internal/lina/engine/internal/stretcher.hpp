// SPDX-License-Identifier: GPL-3.0-or-later
//
// Changing speed without changing pitch: the time-domain stretcher of the
// SoundTouch library that comes with the engine (CLAUDE.md, "Language"),
// called directly, without the rest of SoundTouch. Its pitch stage is not
// used: it designs a new filter, allocating, whenever the pitch changes. The
// audio player moves the pitch with its own resampler instead.
//
// Real time. Everything that allocates is done on the main thread: the
// stretcher is made, set up for stereo at the device's rate, and its buffers
// are made as large as they will ever need to be (Sizing). On the audio
// thread it is only fed and read, in pieces of at most `chunk` frames, and
// given new speeds inside its range; none of that allocates, which the
// real-time sanitizer checks in the tests, jumps from one end of the range
// to the other included. Clearing it keeps its buffers.
//
// Alignment. The stretcher plays each sequence of its input (40 to 90 ms,
// longer when slower) at the input's own speed, and starts the next one
// where it joins best within a seek window (15 to 20 ms) of its nominal
// place. The material therefore swings around its nominal place: from the
// window's start to its end, plus what a sequence gains or loses against
// the nominal speed. In output time that is about 25 ms in all from 0.9 to
// 1.6 times the speed, 45 ms at 0.75 and over 100 ms at 0.5; it is the
// nature of the method, not a delay. Its first sequence comes out
// unchanged, starting with the first frame fed. restart() works out a
// pre-roll D from the stretcher's own figures: the player feeds from D
// frames before the first frame wanted and drops the first D frames out,
// so that the first frame heard is still the first frame wanted, on the
// clip's boundary, and everything after is moved by D times one less the
// speed, to the middle of the swing. D is at most the first sequence, which
// leaves the swing up to 8 ms off centre just below the file's own speed;
// just above it, up to about 1.25, dropping would move it the wrong way, so
// it stays where it is (7 ms early at 1.04). Measured on noise
// (projection_player_test.cpp): -25 to +16 ms at 0.75 (was -47 to -1),
// -19 to +3 at 0.9 (was -28 to 0), -10 to +13 at 1.6 (was -5 to +16). A
// clip whose region ends before the clip does runs out of material within
// that window of its nominal end.
//
// Sizing. The stretcher processes whole rounds as soon as it holds what a
// round waits for, so what it holds depends on how it is fed. The player
// feeds a piece only when no output is left to read, so at a change of
// speed the stretcher holds at most what one round leaves behind and a
// piece; the next piece then sets off as many rounds at the new speed as
// that input allows. Both buffers are made, on the main thread, as large as
// the worst of that across the whole range of speeds, worked out from the
// stretcher's own figures (what a round waits for, how far it moves on, how
// much it gives) at 65 speeds from the slowest to the fastest: at 48 kHz
// 13,904 frames of input and 20,352 of output, 0.27 MB per stretcher, about
// twice that at 96 kHz. Nothing is processed to get there, so a stretcher is
// made in microseconds.
//
// The engine compiles SoundTouch into its own namespace
// (tracktion_engine_timestretch.cpp); the declarations are taken in the
// same way, after the standard headers they include.
#ifndef LINA_ENGINE_INTERNAL_STRETCHER_HPP
#define LINA_ENGINE_INTERNAL_STRETCHER_HPP

#include <cstdint>
#include <memory>
#include <span>

namespace lina::engine::internal {

class Stretcher {
public:
  static constexpr int channels = 2;
  /// The most frames fed or read in one call.
  static constexpr int chunk = 256;

  /// Main thread. Ready for speeds from 1/maxTempo to maxTempo.
  Stretcher(double sampleRate, double maxTempo);
  ~Stretcher();
  Stretcher(const Stretcher &) = delete;
  Stretcher &operator=(const Stretcher &) = delete;
  Stretcher(Stretcher &&) = delete;
  Stretcher &operator=(Stretcher &&) = delete;

  /// Forgets everything fed and starts anew at `tempo` input frames per
  /// output frame. Returns the pre-roll (Alignment): the input frames to
  /// feed before the first one wanted, and the output frames to drop.
  std::int64_t restart(double tempo) noexcept [[clang::nonblocking]];
  /// From now on.
  void setTempo(double tempo) noexcept [[clang::nonblocking]];
  /// Feeds interleaved stereo frames, at most `chunk`.
  void put(std::span<const float> frames) noexcept [[clang::nonblocking]];
  /// Frames ready to be read.
  [[nodiscard]] std::int64_t ready() const noexcept [[clang::nonblocking]];
  /// Reads up to `frames.size() / 2` ready frames, interleaved; returns how
  /// many.
  std::int64_t take(std::span<float> frames) noexcept [[clang::nonblocking]];

  /// Frames each buffer was made to hold (Sizing).
  struct Capacity {
    std::int64_t input{0};
    std::int64_t output{0};
  };
  [[nodiscard]] Capacity capacity() const noexcept { return capacity_; }

private:
  struct Engine;
  std::unique_ptr<Engine> engine_;
  double minTempo_;
  double maxTempo_;
  Capacity capacity_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_STRETCHER_HPP
