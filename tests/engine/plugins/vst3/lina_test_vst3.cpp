// SPDX-License-Identifier: GPL-3.0-or-later
//
// A VST3 plugin of LINA's own, for tests of plugin hosting only
// (docs/design/14-build-test-and-ci.md, "Test tiers"). Never shipped.
// Written against the VST3 interfaces bundled with JUCE (pluginterfaces),
// without the SDK's helper classes.
//
// "LINA test VST3 gain": a stereo effect, out = in * gain. One component that
// is also its own edit controller, with one parameter, id 1 "Gain": the
// normalised value v gives gain 2 v, default 0.5 (unity). Its state is the
// normalised value as four bytes of a little-endian IEEE float. It has an
// editor view that draws nothing, so that a host sees an editor; tests never
// open it in a window.
//
// It also has a parameter id 2 "Mode" with three steps, which does nothing.
//
// Built with LINA_TEST_VST3_CRASH defined, the module aborts the process when
// the host asks it for its factory, which is the first thing a scan does.
// Built with LINA_TEST_VST3_TWIN defined, it is "LINA test VST3 twin", with
// out = in * 4 v and a class ID that JUCE hashes to the same number as the
// gain's; its module has no ModuleEntry or ModuleExit, and its factory lists
// a controller class and a third class it cannot describe as well; and it
// reads a typed gain, held to its range, where the gain reads none. Built with
// LINA_TEST_VST3_REFUSE defined, the factory makes the effect once, for the
// host to list it, and refuses every time after, so that the host cannot make
// it to run it. Built with LINA_TEST_VST3_LATE defined, it is "LINA test VST3
// late": what comes in is multiplied by 2 v (1 - m), m the normalised "Mode",
// and put out 100 frames later, a delay it reports; it has an event input too,
// and a note-on adds its velocity (0 to 1) to what comes in on its frame. Its
// event output gives every event on at once.
#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/vsttypes.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {

using namespace Steinberg;

constexpr Vst::ParamID gainId = 1;
constexpr Vst::ParamID modeId = 2;
constexpr int32 modeSteps = 2;
constexpr double defaultGain = 0.5;

// Class identifiers.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays)
constexpr TUID controllerId =
    INLINE_UID(0x4c494e41, 0x54455354, 0x43545243, 0x4c4c5552);
#ifdef LINA_TEST_VST3_TWIN
// Another class whose ID JUCE hashes to the same number as the gain's: the
// third word one more, the fourth 31 less.
constexpr TUID effectId =
    INLINE_UID(0x4c494e41, 0x54455354, 0x56535434, 0x4741492f);
constexpr const char *effectName = "LINA test VST3 twin";
constexpr double gainScale = 4.0;
// It lists two more classes: a controller class of its own, which it does
// not make, and a third that it cannot describe.
constexpr int32 classCount = 3;
#elifdef LINA_TEST_VST3_LATE
constexpr TUID effectId =
    INLINE_UID(0x4c494e41, 0x54455354, 0x56535433, 0x4c415445);
constexpr const char *effectName = "LINA test VST3 late";
constexpr double gainScale = 2.0;
constexpr int32 classCount = 1;
#else
constexpr TUID effectId =
    INLINE_UID(0x4c494e41, 0x54455354, 0x56535433, 0x4741494e);
constexpr const char *effectName = "LINA test VST3 gain";
constexpr double gainScale = 2.0;
constexpr int32 classCount = 1;
#endif

#ifdef LINA_TEST_VST3_LATE
constexpr std::size_t delayFrames = 100;
#else
constexpr std::size_t delayFrames = 0;
#endif

/// Copies ASCII text into a VST3 UTF-16 string of `Size` units.
template <std::size_t Size>
void copyText(std::span<Vst::TChar, Size> target, std::string_view text) {
  std::ranges::fill(target, Vst::TChar{0});
  std::ranges::transform(
      text.substr(0, Size - 1), target.begin(),
      [](char unit) { return static_cast<Vst::TChar>(unit); });
}

#ifdef LINA_TEST_VST3_TWIN
/// Reads a gain from 0 to 2 as the normalised value it stands for.
tresult readGain(std::u16string_view text, Vst::ParamValue &value) {
  std::string plain;
  std::ranges::transform(text, std::back_inserter(plain),
                         [](char16_t unit) { return static_cast<char>(unit); });
  double gain = 0.0;
  if (std::from_chars(plain.data(), std::to_address(plain.end()), gain).ec !=
      std::errc{}) {
    return kResultFalse;
  }
  value = std::clamp(gain / 2.0, 0.0, 1.0);
  return kResultOk;
}
#endif

// The VST3 interfaces pass class and interface identifiers as C arrays and
// audio buffers in unions; this is the module's side of that interface.
// NOLINTBEGIN(cppcoreguidelines-pro-bounds-array-to-pointer-decay,cppcoreguidelines-pro-type-union-access)

bool sameId(const TUID left, const TUID right) {
  return FUnknownPrivate::iidEqual(left, right);
}

/// The effect's editor: a view of a fixed size that draws nothing.
class View final : public IPlugView {
public:
  View() = default;
  View(const View &) = delete;
  View &operator=(const View &) = delete;
  View(View &&) = delete;
  View &operator=(View &&) = delete;

  tresult PLUGIN_API queryInterface(const TUID iid, void **object) override {
    if (sameId(iid, FUnknown::iid) || sameId(iid, IPlugView::iid)) {
      *object = static_cast<IPlugView *>(this);
      addRef();
      return kResultOk;
    }
    *object = nullptr;
    return kNoInterface;
  }
  uint32 PLUGIN_API addRef() override { return ++references_; }
  uint32 PLUGIN_API release() override {
    const uint32 left = --references_;
    if (left == 0) {
      delete this; // NOLINT(cppcoreguidelines-owning-memory)
    }
    return left;
  }

  tresult PLUGIN_API isPlatformTypeSupported(FIDString type) override {
    return std::string_view(type) == kPlatformTypeX11EmbedWindowID
               ? kResultTrue
               : kResultFalse;
  }
  tresult PLUGIN_API attached(void * /*parent*/, FIDString /*type*/) override {
    return kResultOk;
  }
  tresult PLUGIN_API removed() override { return kResultOk; }
  tresult PLUGIN_API onWheel(float /*distance*/) override {
    return kResultFalse;
  }
  tresult PLUGIN_API onKeyDown(char16 /*key*/, int16 /*keyCode*/,
                               int16 /*modifiers*/) override {
    return kResultFalse;
  }
  tresult PLUGIN_API onKeyUp(char16 /*key*/, int16 /*keyCode*/,
                             int16 /*modifiers*/) override {
    return kResultFalse;
  }
  tresult PLUGIN_API getSize(ViewRect *size) override {
    *size = ViewRect(0, 0, viewSize, viewSize);
    return kResultOk;
  }
  tresult PLUGIN_API onSize(ViewRect * /*newSize*/) override {
    return kResultOk;
  }
  tresult PLUGIN_API onFocus(TBool /*state*/) override { return kResultOk; }
  tresult PLUGIN_API setFrame(IPlugFrame * /*frame*/) override {
    return kResultOk;
  }
  tresult PLUGIN_API canResize() override { return kResultFalse; }
  tresult PLUGIN_API checkSizeConstraint(ViewRect * /*rect*/) override {
    return kResultOk;
  }

private:
  static constexpr int32 viewSize = 100;
  ~View() = default;

  std::atomic<uint32> references_{1};
};

#ifdef LINA_TEST_VST3_REFUSE
constexpr int effectsMade = 1;
#else
constexpr int effectsMade = std::numeric_limits<int>::max();
#endif

/// The effect: component, audio processor and edit controller in one.
class Effect final : public Vst::IComponent,
                     public Vst::IAudioProcessor,
                     public Vst::IEditController {
public:
  Effect() = default;
  Effect(const Effect &) = delete;
  Effect &operator=(const Effect &) = delete;
  Effect(Effect &&) = delete;
  Effect &operator=(Effect &&) = delete;

  tresult PLUGIN_API queryInterface(const TUID iid, void **object) override {
    if (sameId(iid, FUnknown::iid) || sameId(iid, IPluginBase::iid) ||
        sameId(iid, Vst::IComponent::iid)) {
      *object = static_cast<Vst::IComponent *>(this);
    } else if (sameId(iid, Vst::IAudioProcessor::iid)) {
      *object = static_cast<Vst::IAudioProcessor *>(this);
    } else if (sameId(iid, Vst::IEditController::iid)) {
      *object = static_cast<Vst::IEditController *>(this);
    } else {
      *object = nullptr;
      return kNoInterface;
    }
    addRef();
    return kResultOk;
  }

  uint32 PLUGIN_API addRef() override { return ++references_; }

  uint32 PLUGIN_API release() override {
    const uint32 left = --references_;
    if (left == 0) {
      // The host owns the effect through its references; the last one
      // deletes it, as COM-style interfaces require.
      delete this; // NOLINT(cppcoreguidelines-owning-memory)
    }
    return left;
  }

  // IPluginBase, shared by the component and the controller.
  tresult PLUGIN_API initialize(FUnknown * /*context*/) override {
    return kResultOk;
  }
  tresult PLUGIN_API terminate() override { return kResultOk; }

  // IComponent.
  tresult PLUGIN_API getControllerClassId(TUID /*classId*/) override {
    return kResultFalse;
  }
  tresult PLUGIN_API setIoMode(Vst::IoMode /*mode*/) override {
    return kResultOk;
  }
  int32 PLUGIN_API getBusCount(Vst::MediaType type,
                               Vst::BusDirection direction) override {
    const bool one = type == Vst::kAudio || delayFrames > 0;
    return one && (direction == Vst::kInput || direction == Vst::kOutput) ? 1
                                                                          : 0;
  }
  tresult PLUGIN_API getBusInfo(Vst::MediaType type,
                                Vst::BusDirection direction, int32 index,
                                Vst::BusInfo &bus) override {
    if (index >= getBusCount(type, direction)) {
      return kInvalidArgument;
    }
    bus.mediaType = type;
    bus.direction = direction;
    bus.channelCount = type == Vst::kAudio ? 2 : 16;
    copyText(std::span(bus.name),
             direction == Vst::kInput ? "Input" : "Output");
    bus.busType = Vst::kMain;
    bus.flags = Vst::BusInfo::kDefaultActive;
    return kResultOk;
  }
  tresult PLUGIN_API getRoutingInfo(Vst::RoutingInfo & /*inInfo*/,
                                    Vst::RoutingInfo & /*outInfo*/) override {
    return kNotImplemented;
  }
  tresult PLUGIN_API activateBus(Vst::MediaType /*type*/,
                                 Vst::BusDirection /*direction*/,
                                 int32 /*index*/, TBool /*state*/) override {
    return kResultOk;
  }
  tresult PLUGIN_API setActive(TBool /*state*/) override { return kResultOk; }
  // The component's and the controller's state are the same four bytes:
  // one setState() and one getState() serve both interfaces.
  tresult PLUGIN_API setState(IBStream *state) override {
    return readState(state);
  }
  tresult PLUGIN_API getState(IBStream *state) override {
    if (state == nullptr) {
      return kInvalidArgument;
    }
    const auto bits = std::bit_cast<std::uint32_t>(
        static_cast<float>(gain_.load(std::memory_order_relaxed)));
    std::array<unsigned char, 4> bytes{};
    for (std::size_t index = 0; index < bytes.size(); ++index) {
      bytes.at(index) = static_cast<unsigned char>(bits >> (8U * index));
    }
    int32 written = 0;
    return state->write(bytes.data(), static_cast<int32>(bytes.size()),
                        &written) == kResultOk &&
                   std::cmp_equal(written, bytes.size())
               ? kResultOk
               : kResultFalse;
  }

  // IAudioProcessor.
  tresult PLUGIN_API setBusArrangements(Vst::SpeakerArrangement *inputs,
                                        int32 inputCount,
                                        Vst::SpeakerArrangement *outputs,
                                        int32 outputCount) override {
    const bool stereo = inputCount == 1 && outputCount == 1 &&
                        *inputs == Vst::SpeakerArr::kStereo &&
                        *outputs == Vst::SpeakerArr::kStereo;
    return stereo ? kResultTrue : kResultFalse;
  }
  tresult PLUGIN_API getBusArrangement(Vst::BusDirection /*direction*/,
                                       int32 index,
                                       Vst::SpeakerArrangement &arr) override {
    if (index != 0) {
      return kInvalidArgument;
    }
    arr = Vst::SpeakerArr::kStereo;
    return kResultOk;
  }
  tresult PLUGIN_API canProcessSampleSize(int32 size) override {
    return size == Vst::kSample32 ? kResultTrue : kResultFalse;
  }
  uint32 PLUGIN_API getLatencySamples() override {
    return static_cast<uint32>(delayFrames);
  }
  tresult PLUGIN_API setupProcessing(Vst::ProcessSetup & /*setup*/) override {
    return kResultOk;
  }
  tresult PLUGIN_API setProcessing(TBool /*state*/) override {
    return kResultOk;
  }
  tresult PLUGIN_API process(Vst::ProcessData &data) override {
    takeParameterChanges(data.inputParameterChanges);
    if (data.numInputs < 1 || data.numOutputs < 1 || data.numSamples <= 0) {
      return kResultOk;
    }
    const double open =
        delayFrames == 0 ? 1.0 : 1.0 - mode_.load(std::memory_order_relaxed);
    const auto gain = static_cast<float>(
        gainScale * gain_.load(std::memory_order_relaxed) * open);
    const auto frames = static_cast<std::size_t>(data.numSamples);
    const auto &in = *data.inputs;
    const auto &out = *data.outputs;
    const std::span inChannels(in.channelBuffers32,
                               static_cast<std::size_t>(in.numChannels));
    const std::span outChannels(out.channelBuffers32,
                                static_cast<std::size_t>(out.numChannels));
    if constexpr (delayFrames == 0) {
      for (const auto [source, target] :
           std::views::zip(inChannels, outChannels)) {
        std::ranges::transform(std::span(source, frames), target,
                               [gain](float sample) { return sample * gain; });
      }
    } else {
      std::size_t position = position_;
      for (const auto [source, target, line] :
           std::views::zip(inChannels, outChannels, delayed_)) {
        position = position_;
        int32 frame = 0;
        std::ranges::transform(
            std::span(source, frames), target, [&](float sample) {
              const float out = line.at(position);
              line.at(position) =
                  (sample * gain) + notesOn(data.inputEvents, frame++);
              position = (position + 1) % line.size();
              return out;
            });
      }
      position_ = position;
      giveOn(data.inputEvents, data.outputEvents);
    }
    return kResultOk;
  }
  uint32 PLUGIN_API getTailSamples() override { return 0; }

  // IEditController.
  tresult PLUGIN_API setComponentState(IBStream *state) override {
    return readState(state);
  }
  int32 PLUGIN_API getParameterCount() override { return 2; }
  tresult PLUGIN_API getParameterInfo(int32 index,
                                      Vst::ParameterInfo &info) override {
    if (index == 1) {
      info.id = modeId;
      copyText(std::span(info.title), "Mode");
      copyText(std::span(info.shortTitle), "Mode");
      copyText(std::span(info.units), "");
      info.stepCount = modeSteps;
      info.defaultNormalizedValue = 0.0;
      info.unitId = 0; // the root unit
      info.flags = Vst::ParameterInfo::kCanAutomate;
      return kResultOk;
    }
    if (index != 0) {
      return kInvalidArgument;
    }
    info.id = gainId;
    copyText(std::span(info.title), "Gain");
    copyText(std::span(info.shortTitle), "Gain");
    copyText(std::span(info.units), "");
    info.stepCount = 0;
    info.defaultNormalizedValue = defaultGain;
    info.unitId = 0; // the root unit
    info.flags = Vst::ParameterInfo::kCanAutomate;
    return kResultOk;
  }
  tresult PLUGIN_API getParamStringByValue(Vst::ParamID id,
                                           Vst::ParamValue value,
                                           Vst::String128 text) override {
    if (id == modeId) {
      const std::array<char, 2> step{
          static_cast<char>('0' + std::lround(value * modeSteps)),
          '\0',
      };
      copyText(std::span<Vst::TChar, 128>(text, 128),
               std::string_view(step.data()));
      return kResultOk;
    }
    if (id != gainId) {
      return kInvalidArgument;
    }
    // "x.yy": the gain with two decimals.
    const auto hundredths = static_cast<int>(std::lround(value * 200.0));
    const std::array<char, 5> digits{
        static_cast<char>('0' + (hundredths / 100)),
        '.',
        static_cast<char>('0' + ((hundredths / 10) % 10)),
        static_cast<char>('0' + (hundredths % 10)),
        '\0',
    };
    copyText(std::span<Vst::TChar, 128>(text, 128),
             std::string_view(digits.data()));
    return kResultOk;
  }
  tresult PLUGIN_API getParamValueByString(
      [[maybe_unused]] Vst::ParamID id, [[maybe_unused]] Vst::TChar *text,
      [[maybe_unused]] Vst::ParamValue &value) override {
#ifdef LINA_TEST_VST3_TWIN
    if (id == gainId) {
      return readGain(std::u16string_view(text), value);
    }
#endif
    return kNotImplemented;
  }
  Vst::ParamValue PLUGIN_API
  normalizedParamToPlain(Vst::ParamID /*id*/, Vst::ParamValue value) override {
    return value * 2.0;
  }
  Vst::ParamValue PLUGIN_API
  plainParamToNormalized(Vst::ParamID /*id*/, Vst::ParamValue plain) override {
    return plain / 2.0;
  }
  Vst::ParamValue PLUGIN_API getParamNormalized(Vst::ParamID id) override {
    return (id == gainId ? gain_ : mode_).load(std::memory_order_relaxed);
  }
  tresult PLUGIN_API setParamNormalized(Vst::ParamID id,
                                        Vst::ParamValue value) override {
    (id == gainId ? gain_ : mode_)
        .store(std::clamp(value, 0.0, 1.0), std::memory_order_relaxed);
    return kResultOk;
  }
  tresult PLUGIN_API
  setComponentHandler(Vst::IComponentHandler * /*handler*/) override {
    return kResultOk;
  }
  IPlugView *PLUGIN_API createView(FIDString name) override {
    if (name == nullptr || std::string_view(name) != Vst::ViewType::kEditor) {
      return nullptr;
    }
    // The caller takes the one reference the new view holds.
    return new View; // NOLINT(cppcoreguidelines-owning-memory)
  }

private:
  ~Effect() = default;

  tresult readState(IBStream *state) {
    if (state == nullptr) {
      return kInvalidArgument;
    }
    std::array<unsigned char, 4> bytes{};
    int32 read = 0;
    if (state->read(bytes.data(), static_cast<int32>(bytes.size()), &read) !=
            kResultOk ||
        !std::cmp_equal(read, bytes.size())) {
      return kResultFalse;
    }
    std::uint32_t bits = 0;
    for (std::size_t index = 0; index < bytes.size(); ++index) {
      bits |= static_cast<std::uint32_t>(bytes.at(index)) << (8U * index);
    }
    gain_.store(
        std::clamp(static_cast<double>(std::bit_cast<float>(bits)), 0.0, 1.0),
        std::memory_order_relaxed);
    return kResultOk;
  }

  /// The sum of the velocities of the notes that begin on `frame`.
  static float notesOn(Vst::IEventList *events, int32 frame) {
    float sum = 0.0F;
    const int32 count = events == nullptr ? 0 : events->getEventCount();
    for (int32 index = 0; index < count; ++index) {
      Vst::Event event{};
      if (events->getEvent(index, event) == kResultOk &&
          event.type == Vst::Event::kNoteOnEvent &&
          event.sampleOffset == frame) {
        sum += event.noteOn.velocity;
      }
    }
    return sum;
  }

  static void giveOn(Vst::IEventList *from, Vst::IEventList *to) {
    const int32 count =
        from == nullptr || to == nullptr ? 0 : from->getEventCount();
    for (int32 index = 0; index < count; ++index) {
      Vst::Event event{};
      if (from->getEvent(index, event) == kResultOk) {
        to->addEvent(event);
      }
    }
  }

  void takeParameterChanges(Vst::IParameterChanges *changes) {
    if (changes == nullptr) {
      return;
    }
    for (int32 index = 0; index < changes->getParameterCount(); ++index) {
      Vst::IParamValueQueue *queue = changes->getParameterData(index);
      if (queue == nullptr || queue->getPointCount() <= 0) {
        continue;
      }
      int32 offset = 0;
      Vst::ParamValue value = 0.0;
      if (queue->getPoint(queue->getPointCount() - 1, offset, value) ==
          kResultOk) {
        (queue->getParameterId() == gainId ? gain_ : mode_)
            .store(std::clamp(value, 0.0, 1.0), std::memory_order_relaxed);
      }
    }
  }

  std::atomic<uint32> references_{1};
  std::atomic<double> gain_{defaultGain};
  std::atomic<double> mode_{0.0};
  /// The late variant's delay lines, one per channel, and where they are.
  std::array<std::array<float, std::max<std::size_t>(delayFrames, 1)>, 2>
      delayed_{};
  std::size_t position_ = 0;
};

/// The module's factory, of which there is one for the life of the module.
class Factory final : public IPluginFactory2 {
public:
  tresult PLUGIN_API queryInterface(const TUID iid, void **object) override {
    if (sameId(iid, FUnknown::iid) || sameId(iid, IPluginFactory::iid) ||
        sameId(iid, IPluginFactory2::iid)) {
      *object = static_cast<IPluginFactory2 *>(this);
      return kResultOk;
    }
    *object = nullptr;
    return kNoInterface;
  }
  // The factory is static and never deleted: counting references does
  // nothing.
  uint32 PLUGIN_API addRef() override { return 1; }
  uint32 PLUGIN_API release() override { return 1; }

  tresult PLUGIN_API getFactoryInfo(PFactoryInfo *info) override {
    *info = PFactoryInfo("LINA tests", "", "", PFactoryInfo::kUnicode);
    return kResultOk;
  }
  int32 PLUGIN_API countClasses() override { return classCount; }
  tresult PLUGIN_API getClassInfo(int32 index, PClassInfo *info) override {
    if (index == 1 && classCount > 1) {
      *info = PClassInfo(controllerId, PClassInfo::kManyInstances,
                         kVstComponentControllerClass, "LINA test controller");
      return kResultOk;
    }
    if (index != 0) {
      return kInvalidArgument;
    }
    *info = PClassInfo(effectId, PClassInfo::kManyInstances,
                       kVstAudioEffectClass, effectName);
    return kResultOk;
  }
  tresult PLUGIN_API getClassInfo2(int32 index, PClassInfo2 *info) override {
    if (index != 0) {
      return kInvalidArgument;
    }
    *info = PClassInfo2(effectId, PClassInfo::kManyInstances,
                        kVstAudioEffectClass, effectName, 0, "Fx", "LINA tests",
                        "1.2.3", kVstVersionString);
    return kResultOk;
  }
  tresult PLUGIN_API createInstance(FIDString cid, FIDString iid,
                                    void **object) override {
    if (!sameId(cid, effectId) || made_ >= effectsMade) {
      *object = nullptr;
      return kNoInterface;
    }
    ++made_;
    // The new effect holds one reference, which queryInterface's adds to and
    // release() then gives back, so the caller ends with the only one.
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
    auto *effect = new Effect;
    const tresult result = effect->queryInterface(iid, object);
    effect->release();
    return result;
  }

private:
  int made_ = 0;
};

// NOLINTEND(cppcoreguidelines-pro-bounds-array-to-pointer-decay,cppcoreguidelines-pro-type-union-access)

} // namespace

namespace Steinberg {
DEF_CLASS_IID(IPlugView)
} // namespace Steinberg

extern "C" {

SMTG_EXPORT_SYMBOL IPluginFactory *PLUGIN_API GetPluginFactory() {
#ifdef LINA_TEST_VST3_CRASH
  std::abort();
#else
  static Factory factory;
  return &factory;
#endif
}

// The twin leaves out the module's entry points, which hosts do without.
#ifndef LINA_TEST_VST3_TWIN
SMTG_EXPORT_SYMBOL bool ModuleEntry(void * /*module*/) { return true; }
SMTG_EXPORT_SYMBOL bool ModuleExit() { return true; }
#endif

} // extern "C"
