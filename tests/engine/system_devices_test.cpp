// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which of ALSA's PCM devices the engine takes for the default output, as
// JUCE's ALSA type names them, and the seqlock that carries the playhead.
// Plain functions: no engine, no sound system.

#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/block_runner.hpp"
#include "lina/engine/internal/system_devices.hpp"

#include <array>
#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

using lina::engine::internal::alsaDefaultNames;
using lina::engine::internal::PcmHint;
using lina::engine::internal::Seqlock;

TEST_CASE("the default output is ALSA's default device, then the sound "
          "servers' own",
          "[engine][system]") {
  // What this machine's ALSA hints (PipeWire), in part.
  const std::vector<PcmHint> desktop{
      {.id = "null", .description = "Discard all samples"},
      {.id = "sysdefault", .description = "Default Audio Device"},
      {.id = "pipewire", .description = "PipeWire Sound Server"},
      {.id = "pulse", .description = "PulseAudio Sound Server"},
      {
          .id = "default",
          .description =
              "Default ALSA Output (currently PipeWire Media Server)",
      },
      {
          .id = "front:CARD=CODEC,DEV=0",
          .description = "USB Audio CODEC, USB Audio\nFront output / input",
      },
  };
  CHECK(alsaDefaultNames(desktop) ==
        std::vector<std::string>{
            "Default ALSA Output (currently PipeWire Media Server)",
            "PipeWire Sound Server",
            "PulseAudio Sound Server",
        });

  // A hint without a description goes by its id, and line breaks become
  // "; ", as JUCE names them. What JUCE adds itself when ALSA does not hint
  // "default" or "pulse" comes under JUCE's own names.
  CHECK(alsaDefaultNames({
            {.id = "pipewire", .description = ""},
            {.id = "front:CARD=0", .description = "Card\nFront"},
        }) == std::vector<std::string>{
                  "Default ALSA Output",
                  "pipewire",
                  "Pulseaudio output",
              });
  CHECK(alsaDefaultNames({
            {.id = "default", .description = "Plain\nDefault"},
        }) == std::vector<std::string>{
                  "Plain; Default",
                  "Pulseaudio output",
              });
}

TEST_CASE("a seqlock read gives a whole write or, tried once, nothing",
          "[engine][system]") {
  Seqlock seqlock;
  CHECK(seqlock.load() == Seqlock::Words{});
  seqlock.store({1, 2, 3, 4});
  CHECK(seqlock.tryLoad() == Seqlock::Words{1, 2, 3, 4});
  CHECK(seqlock.load() == Seqlock::Words{1, 2, 3, 4});

  // A write under way: one try gives nothing and does not wait.
  seqlock.beginStore();
  CHECK(!seqlock.tryLoad().has_value());
  seqlock.endStore();
  CHECK(seqlock.tryLoad() == Seqlock::Words{1, 2, 3, 4});
  seqlock.store({5, 6, 7, 8});
  CHECK(seqlock.load() == Seqlock::Words{5, 6, 7, 8});
}

namespace {

// A stand-in for ALSA's name hints: three hints, the second without a
// description, and the calls that read them. ALSA's fields come allocated
// with malloc and are freed by the reader, so the fake's are too.
struct FakeHint {
  const char *name;
  const char *description;
};
const std::array<FakeHint, 3> fakeHints{
    FakeHint{.name = "default", .description = "Default ALSA Output"},
    FakeHint{.name = "pulse", .description = nullptr},
    FakeHint{.name = "hw:CARD=0,DEV=0", .description = "Card\nAnalog"},
};

/// What the fake keeps: the array it hands over, null-terminated, whether
/// it refuses, and whether it got the array back. ALSA's calls are plain
/// functions, so this has to live in a static: the interface forces it.
struct FakeAlsa {
  std::array<void *, 4> list{};
  bool refuses = false;
  bool freed = false;
};

FakeAlsa &fakeAlsa() {
  static FakeAlsa state;
  return state;
}

int fakeHint(int /*card*/, const char * /*iface*/, void ***hints) {
  if (fakeAlsa().refuses) {
    return -1;
  }
  for (std::size_t index = 0; index < fakeHints.size(); ++index) {
    // ALSA's interface is untyped; the fake's hints are its own.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    fakeAlsa().list.at(index) = const_cast<FakeHint *>(&fakeHints.at(index));
  }
  *hints = fakeAlsa().list.data();
  return 0;
}

char *fakeGet(const void *hint, const char *field) {
  const auto *fake = static_cast<const FakeHint *>(hint);
  const char *value =
      std::string_view(field) == "NAME" ? fake->name : fake->description;
  return value == nullptr ? nullptr : strdup(value);
}

int fakeFree(void ** /*hints*/) {
  fakeAlsa().freed = true;
  return 0;
}

} // namespace

TEST_CASE("ALSA's name hints are read whole, and nothing when ALSA refuses",
          "[engine][system]") {
  using lina::engine::internal::readAlsaHints;
  const lina::engine::internal::AlsaHintCalls calls{
      .hint = fakeHint,
      .get = fakeGet,
      .free = fakeFree,
  };
  const auto hints = readAlsaHints(calls);
  REQUIRE(hints.size() == 3);
  CHECK(hints.at(0).id == "default");
  CHECK(hints.at(0).description == "Default ALSA Output");
  CHECK(hints.at(1).id == "pulse");
  CHECK(hints.at(1).description.empty());
  CHECK(hints.at(2).description == "Card\nAnalog");
  CHECK(fakeAlsa().freed);
  CHECK(alsaDefaultNames(hints) == std::vector<std::string>{
                                       "Default ALSA Output",
                                       "pulse",
                                   });

  fakeAlsa().refuses = true;
  fakeAlsa().freed = false;
  CHECK(readAlsaHints(calls).empty());
  CHECK(!fakeAlsa().freed);
}
