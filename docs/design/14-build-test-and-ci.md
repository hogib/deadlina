# 14 Build, test and CI

Status: **draft**. Stack-dependent. This doc turns the testing and maintainability rules in
`CLAUDE.md` into concrete tooling. Items are *proposed* unless marked adopted.

## Toolchain

| Item | Choice | Note |
|---|---|---|
| Language | C++23 (adopted) | Headers, not modules. Qt's `moc` handles module units only from Qt 6.13 with CMake 4.5, and not yet with GCC. Revisit then. |
| Build system | CMake with Ninja (adopted) | JUCE and Tracktion Engine support nothing else. |
| Presets | `CMakePresets.json` | One preset per configuration below, so that local runs and CI use the same commands. |
| Compilers | GCC and Clang, both required to build cleanly | Verified 2026-11-18 with GCC 16.2 and Clang 23.1: the whole stack builds at C++23 on both, with the two workarounds listed under "Dependencies". Clang uses libstdc++, to stay compatible with the system's Qt. |
| Formatting | `clang-format`, LLVM style (adopted) | Checked in CI. |
| Static analysis | `clang-tidy` with a checked-in `.clang-tidy` | Our targets only. 23.1.7 or newer: 23.1.5 misreads an empty braced list for an aggregate (`{}` or `T{}`) followed by a comma as a trailing comma under `readability-trailing-comma`. |

## Dependencies

| Dependency | How it is obtained | Status |
|---|---|---|
| Tracktion Engine v3.2.0, with JUCE 8.0.6 as its submodule | Git submodule pinned to the release tag | Adopted |
| Qt 6.12 LTS (Core, Gui, Qml, Quick, QuickControls2, QuickTest) | System packages | Adopted as a dependency |
| Catch2 | System package if present, otherwise fetched by CMake at v3.16.1, pinned by commit | Approved in `CLAUDE.md` |
| nlohmann/json | System package, 3.12 or newer; parsing only (doc 16) | Approved |
| SoundTouch | Bundled with Tracktion Engine | Adopted as the time-stretch backend. LINA calls its time-domain stretcher and its tempo detector directly, declared in the namespace the engine compiles them into |
| libsamplerate (2-clause BSD) | Bundled with Tracktion Engine | Approved for direct use: `lina_media` converts the sample rate of imported files with it (doc 07) |
| ALSA library (libasound) | System package; JUCE links it too | Approved for direct use: `lina_engine` reads ALSA's device name hints to find the shared default output (doc 13, "Engine bring-up", item 8) |

- JUCE and Tracktion compile once into a static library with their warnings silenced, and are
  included as system headers so that our warning flags do not fire on them.
- No third-party source is patched (`CLAUDE.md`). Tracktion's vendored `nanorange.hpp` has a
  typo that GCC 14 and later reject; the workaround is the flag `-Wno-template-body` on the
  third-party target only.
- **Clang workaround (adopted).** JUCE 8.0.6 has a never-instantiated constructor template in
  `juce_AudioPluginInstance.h` whose body does not compile. GCC accepts it; Clang 23 rejects it at
  every language level. Under Clang, every translation unit that includes JUCE is therefore compiled
  with `-fdelayed-template-parsing`.
  - Cost: in those files, Clang does not check the bodies of templates that are never
    instantiated, so Clang diagnostics, `clang-tidy` and coverage do not see them. GCC still
    does. `lina_model`, `lina_format` and `lina_dsp` never include JUCE and are unaffected.
  - Risk: Clang deprecates this mode after C++20 and may remove it. The remaining ways out would
    be a JUCE version that fixes the header, or a patch, which the project rules forbid.
- **UBSan workaround (adopted).** In the `asan` preset the third-party library is built with
  UBSan's function-type check off. JUCE's bundled LV2 libraries call a function through a pointer
  of a slightly different type when an engine starts, and that check aborts on it. All other UBSan
  checks and ASan stay on for third-party code, but for the exemption below, and LINA's own code
  keeps every check.
- **UBSan exemption for the FLAC encoder (adopted).** In the `asan` preset the
  pointer-arithmetic check (`pointer-overflow`) is off for one source file,
  `juce_audio_formats.cpp`. JUCE's bundled FLAC encoder, which exports use, works out an address
  from a null pointer that it never uses. ASan still checks every access the file makes.
- Build options set for JUCE: web browser and curl off, JACK off for now, VST3 and LV2 hosting
  on, LADSPA off, its MP3 decoder on (an import format, doc 07; FLAC and Ogg Vorbis are on by
  default), and `JUCE_DISABLE_CAUTIOUS_PARAMETER_ID_CHECKING=1` (approved): JUCE's
  debug-only parameter-ID checks are meant for AAX plugins but fire on hosted LV2 plugins, whose
  parameter names JUCE builds from the plugin URI. JUCE's application and plugin wrappers are not
  built.
- In debug builds JUCE assertions are routed through its logger, so that tests can fail when one
  fires. In release builds assertions are compiled out, and a test's "no assertion fired" check
  proves nothing there.
- **Known third-party issues** (sound device; worked around without patching):
  - Tracktion v3.2.0's hosted MIDI input iterates its list of input instances on the device
    thread under one lock while making a playback context adds to that list under another, a
    use-after-free if the list reallocates. ThreadSanitizer found it. LINA makes the playback
    context before a sound device's thread is attached, and changes nothing that rebuilds
    Tracktion's device lists while one runs. Any later work on MIDI input devices must keep
    to this. Not reported upstream.
  - JUCE 8.0.6's ALSA device never calls its error or stopped callback when a read or write
    fails; its thread just ends. A lost device is noticed only by its blocks standing still.
  - JUCE 8.0.6's ALSA `open()` waits up to about 5 seconds, sleeping in steps of 5 ms, for the
    first callback of a device that does not start.
- **Known third-party issues** (audio clips):
  - SoundTouch's tempo detector (the version bundled with Tracktion v3.2.0) reads past its
    buffer when picking the peak of material without a pulse, such as a drone; AddressSanitizer
    found it. LINA takes the detector's correlation and picks the peak with its own code, which
    keeps every index inside the window.
  - SoundTouch's pitch stage designs a new filter, allocating, whenever the pitch changes, so
    LINA does not use it and moves the pitch with its own resampler. Its stretcher reports 0
    for its sequence and seek lengths in automatic mode; LINA works them out from the latency,
    batch size and overlap it does report, to size the buffers and centre the timing (doc 13,
    "The projection as built", 6).
- **Known third-party issues** (plugin hosting):
  - Under load, ThreadSanitizer finds races inside Tracktion and JUCE: JUCE's `Timer::startTimer`
    writes the timer's period without the timer thread's lock, which the timer thread reads
    under it (`juce_Timer.cpp`, lines 379 and 162); Tracktion's `CrashStackTracer` list is
    written by every thread; earlier runs also named JUCE's Linux message queue
    (`InternalMessageQueue::postMessage`). With the engine's many threads, a report can
    deadlock TSan's own runtime: the reporting thread waits for the others, which wait for it
    while switching trace parts. Suppressions are read only after the report is built, so they
    cannot help, and any test that hosts plugins could hang this way. In the `tsan` preset the
    third-party library is compiled with `-fno-sanitize-thread-memory-access` (adopted): its
    plain loads and stores are not checked, while its atomics and function entries stay
    instrumented, so the synchronisation it does is still seen and LINA's own code is checked
    as before. Every test runs under TSan. Before this, about half of the full parallel TSan
    runs hung (2 of 4, then 2 of 3); with it, six full runs and 20 runs of the two hosted tests
    that hung most, beside the rest of the suite, all passed.
  - JUCE's `MessageManager::Lock` destructor is reported by TSan; suppressed in the engine
    tests' support code and in the scan child test executable.
  - JUCE's LV2 host leaks lilv's class data each time it reads the LV2 folders (about 21.6 KB a
    time). LINA reads them again only when the folders or the catalog's LV2 plugins change.
    `tests/lsan-suppressions.txt`, set through `LSAN_OPTIONS` in the `asan` test preset, covers
    it.
  - JUCE's LV2 host never frees the list of scale points (named values) lilv makes when it reads a
    control port that has some: one leak per such port each time a plugin is made. The same file
    suppresses it.
  - JUCE's LV2 host makes a plugin instance anew when playback is prepared, losing parameter
    values no block has processed; LINA hands them over again (doc 15, "Running plugins").
    JUCE's LV2 state also holds only processed values.
  - JUCE asserts in debug builds when an LV2 URI is used to build a file path while looking up a
    plugin; LINA makes LV2 plugins from the URI alone.
  - JUCE opens a desktop connection when Tracktion's engine is torn down (its asynchronous
    plugin deleter enters a modal state) and falls back to display `:0.0` when `DISPLAY` is
    unset. Engine and bridge tests set `DISPLAY` to an unreachable socket path, so no test
    contacts a display server, and fail if X's "Authorization required" appears in their output.
  - JUCE crashes on a VST3 plugin without a controller; the scan child absorbs the crash and the
    plugin is listed as failed.
  - Tracktion looks for MIDI devices by a timer, first 5 ms after it starts, and stops the
    transport for what it finds. LINA sets the interval to 0, which ends the search (doc 13,
    "Engine bring-up", 2).
- Starting an engine with LV2 hosting on makes JUCE read every LV2 bundle installed on the
  machine. Engine tests point `HOME` at a scratch folder so the user's own plugins stay out; the
  system-wide LV2 folders cannot be redirected, so tests must not depend on what is found there.

### Time-stretch

Doc 07 requires stretching in the first release. At the Tracktion tag in use, all stretch
backends are off by default and the choices are:

| Backend | Bundled with Tracktion | Licence as stated in the checkout | Note |
|---|---|---|---|
| SoundTouch | yes | LGPL 2.1 or later | No new dependency. Its tempo detector is already compiled in. |
| Rubber Band | no | GPL, licensed separately | A new system dependency. Generally regarded as higher quality. |
| Elastique | no | proprietary | Not usable in a GPL project. |

Adopted: SoundTouch for the first release, since it adds no dependency. Rubber Band is
reconsidered if its quality turns out not to be good enough.

## Our compile flags

- `-Wall -Wextra -Wpedantic -Werror` on every LINA target (`CLAUDE.md`: warnings are errors).
- `QT_NO_KEYWORDS`, because Tracktion has identifiers named `slots`.
- Every library of ours is added through one CMake function, `lina_add_library`, so none can
  miss the warnings or the coverage instrumentation.
- The CMake option `LINA_ENABLE_ENGINE` (on by default) can be switched off to build and test
  the model, format and device tiers alone, without compiling the third-party library. CI always
  builds with it on.
- CMake's scanning for C++ modules is switched off, consistent with "headers, not modules".
- Functions that run on the audio thread are marked `[[clang::nonblocking]]`.

## Configurations

| Preset | Compiler | Purpose |
|---|---|---|
| `dev` | GCC, debug | Everyday work |
| `release` | GCC, optimised | What ships; performance benches |
| `asan` | Clang, ASan + UBSan | Whole test suite |
| `tsan` | Clang, TSan | Whole test suite |
| `rtsan` | Clang 20+, RealtimeSanitizer | Tests that drive the audio callback |
| `coverage` | Clang, source-based coverage | Coverage ratchet |

- Every test preset fails a test that runs longer than 600 s (adopted), so a hang fails its
  test instead of using up the CI job's time. The slowest test takes about 85 s under TSan on
  the reference machine.

- **Risk:** RealtimeSanitizer will also see Tracktion's and JUCE's audio-thread code. The fit
  check found at least one place where the engine takes a lock related to the audio callback
  (tempo changes). Expect to need a suppression list for third-party frames, kept in the repo
  and reviewed when the engine is upgraded.
- As built, LINA's own audio-thread functions are marked real-time, and so is what a sound device's
  thread runs of LINA's (the sequence lock, publishing the playhead, copying the output). The glue
  that calls Tracktion's block processing from the device callback is not marked, since
  RealtimeSanitizer would then report Tracktion's and JUCE's own locks; a comment at each such
  function says so.

## Test tiers

| Tier | Covers | Framework | Needs |
|---|---|---|---|
| Model | Commands, inverses, model rules, exact time arithmetic | Catch2 | Nothing; no Qt, no JUCE |
| Format | Round trip, byte-stable save, migrations, golden files per format version, damaged input | Catch2, plus a fuzz target | Nothing |
| Devices | LINA's own devices (doc 17): the rules every device follows, the runner, parameters and their text, what each device does | Catch2 | Nothing; no Qt, no JUCE. Devices in the engine are tested in the engine's tier, with the same test devices |
| Projection | Incremental projection equals a from-scratch build, for generated command sequences (doc 13) | Catch2 | Engine, no audio device |
| Audio | Offline render of small projects compared with checked-in reference audio within a stated tolerance | Catch2 | Engine, no audio device |
| Session timing | Launch boundaries, scene launch, stop, record rounding, at the exact sample | Catch2 | Engine driven block by block |
| Recording | Monitoring, the count-in and the metronome, takes into slots and into the arrangement placed by the record delay, live MIDI, the writer's files and lost frames, takes cut short; taking a recording into the document (`lina_media`) and `clearRange` (`lina_model`) | Catch2 | Engine driven block by block, its manual device fed known input signals and MIDI; the fake sound system's input channels and reported input delay for a system device; the MIDI probe, which also writes down controller and pitch wheel messages |
| Interface | Controllers and models in C++; QML components and custom items with synthesized input; the application started offscreen without audio | Catch2 and Qt Quick Test, offscreen | Qt; `QT_QUICK_BACKEND=rhi` must be set or the offscreen platform silently picks the software renderer, and `QSG_RHI_BACKEND=null` too, because the offscreen platform has no OpenGL without a display server (the null backend still runs the real scene-graph renderer) |
| Plugin hosting | Scanning in child processes, caching, hosting, state, placeholders, editors behind a seam | Catch2 | LINA's own test plugins: one LV2 binary with gain, tone (instrument), crash, hang and refuse bundles, and VST3 gain, crash, refuse, twin and late variants (the twin's class ID has the gain plugin's JUCE hash; the late one delays by 100 frames and reports it), built only from the LV2 headers and VST3 SDK bundled in JUCE |
| Automation | Curves against formulas; every kind of parameter on its exact frames in several block sizes, behind delays, through edits, overrides, holds, count-ins and bypass; lanes and controls | Catch2 and Qt Quick Test | As the tiers for the engine, plugin hosting and the interface |
| Export | Every format read back, dither, the same bytes twice, a disk that fails at every step, targets that are refused, cancelling, closing | Catch2 and Qt Quick Test | Nothing for the file; the fake playback for the dialog; one test runs the application without audio |
| Benches | The targets of doc 11 on the reference machine | Own harness | Not part of the gating suite at first |

- Tests never open a real audio device, read the wall clock, sleep, use the network or use
  unseeded randomness (`CLAUDE.md`). The engine runs on a null device or is driven by hand.
- Exceptions to "no wall clock", forced by the frameworks or by what is tested:
  - Tests of the event-loop bridge wait for real events (timers, calls from other threads).
    Every such wait blocks in the event loop until a condition holds and fails the test on a
    long deadline. No test measures elapsed time.
  - Tracktion waits about 0.2 seconds when its playback context is created under a device
    driven by hand (doc 13). No test result depends on it.
  - Plugin scanning is about time limits: the hanging test plugin is given a 500 ms limit, and a
    child that runs `sleep 60` a 200 ms one. The application's plugin poll timer is run once for
    real (100 ms).
  - The recording writer's thread wakes every 20 ms while a track is armed. Tests empty the
    rings themselves (`Engine::flushRecordings()`), so no result depends on when it wakes.
  - An exported file is made safe on the disk by a real thread. Tests wait for it in the event loop;
    the dialog's test allows 60 s, for a busy disk.
- A fuzz target for the project file reader is built when `LINA_BUILD_FUZZERS` is on (Clang
  only). It is not part of the gating suite; its seed corpus is replayed by an ordinary test.
- Longer runs outside the gating suite: `LINA_PROJECTION_SOAK=<n>` multiplies the projection
  oracle's sequences; `lina_projection_bench` measures edits on a reference-size project and
  `lina_projection_large_bench` on doc 11's large project, automation included, counting the
  playback graphs each edit builds. Timing targets are checked by the benches only, never by the
  gating suite.
- `lina_device_bench` measures what each of LINA's own devices costs: one device on one thread, at
  48 kHz in blocks of 256 frames, at rest, with every parameter changed once a block, with every
  parameter changed every 16 frames, and bypassed. It prints the median, its share of one core
  and the 99th percentile. It is not registered with CTest; build it in the `release` preset and
  run it by hand. The budgets are in doc 17 ("Processing budgets").
- `lina_ui_frame_bench` measures frames of the heavy views on projects of the size of doc 11's
  large and reference projects. It is not registered with CTest; build it in the `release` preset
  and run it by hand. It shows the real `MainView` in an offscreen window of 1920 by 1080 pixels
  with a playback that does nothing. Each frame is one input step, sent as the application
  receives it, and one `grabWindow()`; five frames warm up, then 60 to 300 are timed. Polishing,
  synchronising and the scene-graph renderer all run; the GPU's work and the engine's are missing.
  Automation lanes have scenarios of their own, with 1,000 points on every MIDI track.
  The figures are in doc 11 ("Interface responsiveness", 6) and doc 13 ("The views as built", 9).
- `LINA_UPDATE_AUDIO_REFS=1` rewrites the reference audio and fails the test on purpose.
  `tests/audio-refs/tone.flac` was made with `flac --best` from a 0.25 second 1 kHz tone at
  48 kHz, 16 bit. The export tests write FLAC with JUCE's bundled encoder ("Dependencies", UBSan
  exemption).
  `tone-44k.mp3` and `tone-44k.ogg` are 0.25 seconds of a 1 kHz sine at 44.1 kHz, stereo, made
  with ffmpeg and encoded with LAME and libvorbis; the exact commands are in
  `tests/media/import_test.cpp`. `follow-tempo.wav` and `projection-mix.wav` are written by the
  tests themselves under `LINA_UPDATE_AUDIO_REFS=1`.
- ThreadSanitizer: the third-party library's plain loads and stores are not checked ("Known
  third-party issues", plugin hosting), which also covers the write-only static that JUCE's
  memory-mapped reader touches from two engines in one process; the one JUCE suppression left
  is in the engine tests' support code. The interface tests have their own file,
  `tests/ui/tsan-suppressions.txt`, for races TSan reports inside Qt 6.12: the QML type
  loader's thread, synchronised by Qt's own futex-based mutex that TSan cannot see, and
  finished threads Qt never joins, and the file descriptor through which Qt wakes that loader
  thread's GLib event loop. The entries match what a report names without Qt's debug symbols;
  the test presets set `DEBUGINFOD_URLS` empty, so the symbolizer never fetches symbols over
  the network and reports read the same on every machine.
- The tests where the main thread and an audio thread run at once (the sequencer's, the audio
  player's, the session requests', a built-in device's, and those of a sound device on a thread of
  its own) are left out of the coverage run: which retry paths of their lock-free loops they reach
  depends on timing, so the figures would differ from run to run. They run in every other preset.
- On the offscreen platform Qt uses its basic render loop, which draws on the main thread. The
  threaded loop of a desktop session, where a view's `updatePaintNode` runs on the render thread
  while the main thread is blocked, is not exercised by any test.
- Qt 6.12.1 frees part of a closed window's scene graph through `deleteLater`, and no event loop
  runs at the end of a test, so ASan reports a leak. A test that draws a window declares a
  `DeferredDeletes` (`tests/ui/support/`) after the application and before the windows; it
  delivers those deletions when it goes out of scope.
- Waveform overviews reach the interface through `OverviewSource`, so tests replace the media
  library with `FakeOverviews`, whose answers arrive when the test says so.
- Each Qt Quick Test file runs in a process of its own: TSan's thread registry crashed when a
  second QML engine in one process reused the id of a thread Qt had not joined.
- `catch_discover_tests` cannot take list-valued test properties, so the interface tests set
  their own environment (offscreen platform, renderer, scratch folders).
- Engine and bridge tests set `HOME` and `TMPDIR` to a scratch folder and `DISPLAY` to the
  unreachable path `/nonexistent/lina-no-display:0` themselves, so a test binary run by hand
  behaves as it does under CTest.
- Reference audio comparisons state their tolerance per test. A test that depends on a
  third-party plugin is not allowed in the gating suite; a small test instrument and effect of
  our own are built for the purpose, and a MIDI probe that records every message reaching it,
  which the stuck-note sweeps place after the instrument.
- Golden project files live in `tests/golden/v<N>/` and are never edited after the format
  version that wrote them is released.

### Rule tests for LINA's own devices

Every device in the list of LINA's own devices is put under these tests by joining the list, and so
are four devices made for tests, which use what no real device needs yet: notes, content, a delay, a
tail and noise. The measures and limits are adopted.

| Rule of doc 17 | Measure | Limit |
|---|---|---|
| Identities (1) | Every device, parameter, range, scale, step count, choice and default against the checked-in list `tests/dsp/device-identities.txt` | the same text |
| Clicks (3) | How far the sharpest corner of the waveform stands out from the same performance without the change and with it throughout, relative to the peak. Every parameter jumps between its ends, content is swapped, and the device is bypassed and brought back, while a sound is held | -30 dB |
| Sample rates (4) | The level at 44.1, 88.2, 96 and 192 kHz against 48 kHz, for tones of 110 Hz and 1,760 Hz | 0.1 dB, plus five standard errors of the measured levels (next to nothing for a tone, a fair allowance for noise) |
| Reproducible output (4) | A second device, and the same one after a reset | the same samples |
| Block sizes (4) | Blocks of 1, 32, 333 and 4,096 frames and mixed ones against blocks of 512 | 1e-5 (100 dB below full scale), because the musical position is rounded for each block |
| Valid output (6) | Input that is extreme, invalid or denormal; every parameter at both ends; 50 sets of random settings | no invalid and no denormal sample |
| Silence (6) | Silent input, no notes | exactly 0 |
| Bypass (9) | The input, held back by the device's delay, once the fade is over | the same samples |
| Controllers over a bypass (9) | A note after a bypass during which a wheel, pressure or controller moved, against a device that heard the move | 80 dB below full scale |
| Panic (10) | What still sounds 10 ms after it | 80 dB below full scale |
| Tail (12) | What still sounds once the stated tail and delay have passed | 80 dB below full scale |
| Real-time safety | Calls of the C++ allocation operators while the device plays | none |

- Each rule is a function that says what broke it. It is also run against devices that break it on
  purpose, 14 in all, so a test that notices nothing fails. Bypass has none: the runner sees to
  it, and no device can break it.
- The click measure has a limit: after a change of pitch no frame can be compared with its own, and
  a jump smaller than the sound's own edges goes unseen.
- Allocations are not counted in the `asan`, `tsan` and `rtsan` presets, whose sanitizers bring
  allocation operators of their own. RealtimeSanitizer covers the calls marked real-time.
- Once a device is released, its lines in the list of identities change only by new choices at the
  end of a list that has room for them, and by its version. New parameters add lines.

## Coverage ratchet

1. The `coverage` preset runs the gating suite and produces line and branch coverage with
   `llvm-cov`, for LINA's own sources under `src/` only. A source file under `src/` that no test
   executable links fails the run, since it would otherwise be invisible to the measurement.
   The stored baseline may be `none` only while LINA has no library source.
2. The current figures are stored in a small checked-in file. CI fails if either figure is lower
   than the stored one. It also fails if a figure is higher, until the file is updated in the
   same commit, so the stored figures never lag behind.
3. A run in which any test was skipped is refused: what is skipped depends on the machine
   (installed locales, running as the superuser), and the figures would then differ between a
   developer's machine and CI.
4. Excluded from the figure: generated code (`moc`, QML type registration) and third-party code.
5. The figures must be the same on every machine. Tests never depend on what is installed:
   system plugin folders are exercised through `HOME/.lv2` with LINA's own test plugins, and code
   does not probe the real file system for its choices. Waits on worker threads use a single
   count of unfinished work, so the branches they take do not depend on timing. The coverage
   counters are atomic (`-fprofile-update=atomic`): an increment lost between two audio threads
   would make a branch that never ran look covered.

## Continuous integration

1. Every push and pull request runs: format check, `dev` and `release` builds with GCC, `asan`,
   `tsan`, `rtsan`, `coverage` with the ratchet, `clang-tidy`.
   - The `rtsan` job checks the functions LINA marks real-time (see "Configurations" above).
2. All jobs run in the official Arch Linux container image, pinned by digest, and install their
   packages from the Arch Linux Archive snapshot of one fixed day, which pins the compiler and
   CMake and Qt versions. The pins live in the workflow file. Installing in
   every job is slower than a prebuilt image; a prebuilt image would need a registry to publish
   it to.
3. Builds and tests run as an ordinary user inside the container, as on a developer's machine;
   tests of file permissions mean nothing to the superuser. A locale with a decimal comma is
   installed for the file format's locale test, and a font, because the interface tests draw
   text offscreen and fail on any Qt warning, such as one about a missing font.
4. The third-party static library is cached between runs, keyed by the pinned commit and the
   compiler version.
5. CI runs on GitHub Actions (adopted). Each action the workflow uses is pinned to a commit, with
   its release in a comment, and runs on the runner's current Node.js (checkout v7.0.1, cache
   v6.1.0).

## Tools

The project's tooling carries silly names (`CLAUDE.md`, "Naming"). Adopted.

| Script | CMake target | Name | Does |
|---|---|---|---|
| `tools/grid.sh [--fix]` | `grid` | "GRID Rejects Indentation Deviance" | Checks every C++ file of ours against `.clang-format`; `--fix` reformats in place. |
| `tools/flat.sh [build-dir]` | `flat` (Clang presets only) | "FLAT Lints All Translation-units" | Runs `clang-tidy` with the checked-in config over our translation units. |
| `tools/pawl.sh [--update]` | none | "PAWL Always Wants Lines" | The coverage ratchet below; `--update` rewrites `tools/coverage-baseline.txt`. |

## Repository layout

```
CMakeLists.txt  CMakePresets.json  .clang-format  .clang-tidy
cmake/                               (CMake modules: third-party library, Qt, warnings, sanitizers)
tools/                               (grid, flat, pawl: see "Tools")
.github/workflows/ci.yml
src/dsp/  src/model/  src/format/  src/media/  src/engine/  src/bridge/  src/ui/  src/app/
  <library>/include/lina/<library>/  (public headers)
  engine/internal/                   (headers for code inside the engine tier and its tests)
  media/internal/                    (headers for code inside the media library and its tests)
qml/
tests/dsp/  tests/model/  tests/format/  tests/media/  tests/engine/  tests/bridge/  tests/ui/
tests/golden/  tests/audio-refs/
  dsp/support/                       (playing a device in a test, test devices)
  model/support/                     (command generator and change-set oracle, also for WP4)
  engine/support/                    (test instrument and effect, edit building, scratch folders)
third_party/tracktion_engine/        (submodule)
docs/design/
```

## Open questions

1. `clang-tidy`'s analyzer reports a finding inside a Catch2 header when `REQUIRE_FALSE` is used
   in a loop, despite the header filter. Tests write `REQUIRE(!x)` until that is understood.

(The spike sources are no longer in the tree; they remain in git history at commit
`389c082`.)
