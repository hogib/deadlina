// SPDX-License-Identifier: GPL-3.0-or-later
//
// LV2 plugins of LINA's own, for tests of plugin hosting only
// (docs/design/14-build-test-and-ci.md, "Test tiers"). Never shipped. One
// binary holds five plugins; the bundles lina-test.lv2 (gain, tone),
// lina-test-crash.lv2, lina-test-hang.lv2 and lina-test-refuse.lv2 each
// describe some of them:
//
//   urn:lina:test:gain   stereo effect: out = in * gain, gain a control port
//                        from 0 to 2, default 1 (symbol "gain"). Says it
//                        has an editor, which cannot be made.
//   urn:lina:test:tone   instrument: writes `level` (a control port from 0 to
//                        1, default 0.5) to both outputs on every frame and
//                        ignores the notes on its MIDI input.
//   urn:lina:test:crash  aborts the process when it is instantiated.
//   urn:lina:test:hang   never returns from instantiation.
//   urn:lina:test:refuse cannot be instantiated: instantiate() returns null.
//
// Written against the LV2 headers bundled with JUCE.
#include "lv2/core/lv2.h"
#include "lv2/ui/ui.h"

#include <algorithm>
#include <array>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>

#include <unistd.h>

namespace {

constexpr std::size_t gainPortCount = 5;
constexpr std::size_t tonePortCount = 6;

/// The ports of a plugin, connected by the host, and what it computes.
template <std::size_t Count> struct Ports {
  std::array<float *, Count> port{};
};

using GainPorts = Ports<gainPortCount>;
using TonePorts = Ports<tonePortCount>;

template <typename P> P &portsOf(LV2_Handle handle) {
  return *static_cast<P *>(handle);
}

template <typename P>
LV2_Handle instantiate(const LV2_Descriptor * /*descriptor*/, double /*rate*/,
                       const char * /*bundle*/,
                       const LV2_Feature *const * /*features*/) {
  return std::make_unique<P>().release();
}

template <typename P> void cleanup(LV2_Handle handle) {
  const std::unique_ptr<P> owned(static_cast<P *>(handle));
}

template <typename P>
void connect(LV2_Handle handle, std::uint32_t index, void *data) {
  auto &ports = portsOf<P>(handle);
  if (index < ports.port.size()) {
    ports.port.at(index) = static_cast<float *>(data);
  }
}

void activate(LV2_Handle /*handle*/) {}
void deactivate(LV2_Handle /*handle*/) {}
const void *extensionData(const char * /*uri*/) { return nullptr; }

// Gain ports: 0, 1 audio in; 2, 3 audio out; 4 gain.
void runGain(LV2_Handle handle, std::uint32_t frames) {
  auto &ports = portsOf<GainPorts>(handle);
  const float gain = *ports.port.at(4);
  for (std::size_t side = 0; side < 2; ++side) {
    std::ranges::transform(std::span(ports.port.at(side), frames),
                           ports.port.at(side + 2),
                           [gain](float sample) { return sample * gain; });
  }
}

// Tone ports: 0, 1 audio out; 2 MIDI in (atom sequence, ignored); 3 level; 4
// and 5, a choice and a whole number, which do nothing.
void runTone(LV2_Handle handle, std::uint32_t frames) {
  auto &ports = portsOf<TonePorts>(handle);
  const float level = *ports.port.at(3);
  for (std::size_t side = 0; side < 2; ++side) {
    for (float &sample : std::span(ports.port.at(side), frames)) {
      sample = level;
    }
  }
}

LV2_Handle instantiateCrash(const LV2_Descriptor * /*descriptor*/,
                            double /*rate*/, const char * /*bundle*/,
                            const LV2_Feature *const * /*features*/) {
  std::abort();
}

LV2_Handle instantiateHang(const LV2_Descriptor * /*descriptor*/,
                           double /*rate*/, const char * /*bundle*/,
                           const LV2_Feature *const * /*features*/) {
  for (;;) {
    ::pause();
  }
}

LV2_Handle instantiateRefuse(const LV2_Descriptor * /*descriptor*/,
                             double /*rate*/, const char * /*bundle*/,
                             const LV2_Feature *const * /*features*/) {
  return nullptr;
}

void runNothing(LV2_Handle /*handle*/, std::uint32_t /*frames*/) {}

const std::array<LV2_Descriptor, 5> descriptors{
    {
        {
            .URI = "urn:lina:test:gain",
            .instantiate = instantiate<GainPorts>,
            .connect_port = connect<GainPorts>,
            .activate = activate,
            .run = runGain,
            .deactivate = deactivate,
            .cleanup = cleanup<GainPorts>,
            .extension_data = extensionData,
        },
        {
            .URI = "urn:lina:test:tone",
            .instantiate = instantiate<TonePorts>,
            .connect_port = connect<TonePorts>,
            .activate = activate,
            .run = runTone,
            .deactivate = deactivate,
            .cleanup = cleanup<TonePorts>,
            .extension_data = extensionData,
        },
        {
            .URI = "urn:lina:test:crash",
            .instantiate = instantiateCrash,
            .connect_port = connect<GainPorts>,
            .activate = activate,
            .run = runNothing,
            .deactivate = deactivate,
            .cleanup = cleanup<GainPorts>,
            .extension_data = extensionData,
        },
        {
            .URI = "urn:lina:test:hang",
            .instantiate = instantiateHang,
            .connect_port = connect<GainPorts>,
            .activate = activate,
            .run = runNothing,
            .deactivate = deactivate,
            .cleanup = cleanup<GainPorts>,
            .extension_data = extensionData,
        },
        {
            .URI = "urn:lina:test:refuse",
            .instantiate = instantiateRefuse,
            .connect_port = connect<GainPorts>,
            .activate = activate,
            .run = runNothing,
            .deactivate = deactivate,
            .cleanup = cleanup<GainPorts>,
            .extension_data = extensionData,
        },
    },
};

LV2UI_Handle noEditor(const LV2UI_Descriptor * /*descriptor*/,
                      const char * /*plugin*/, const char * /*bundle*/,
                      LV2UI_Write_Function /*write*/,
                      LV2UI_Controller /*controller*/,
                      LV2UI_Widget * /*widget*/,
                      const LV2_Feature *const * /*features*/) {
  return nullptr;
}

void cleanupNothing(LV2UI_Handle /*handle*/) {}

const LV2UI_Descriptor gainEditor{
    .URI = "urn:lina:test:gain-editor",
    .instantiate = noEditor,
    .cleanup = cleanupNothing,
    .port_event = nullptr,
    .extension_data = nullptr,
};

} // namespace

LV2_SYMBOL_EXPORT const LV2_Descriptor *lv2_descriptor(std::uint32_t index) {
  return index < descriptors.size() ? &descriptors.at(index) : nullptr;
}

LV2_SYMBOL_EXPORT const LV2UI_Descriptor *
lv2ui_descriptor(std::uint32_t index) {
  return index == 0 ? &gainEditor : nullptr;
}
