// SPDX-License-Identifier: GPL-3.0-or-later
//
// Waveforms as the views draw them
// (docs/design/07-audio-clips-and-tempo-sync.md, "Importing and displaying
// audio", rule 2; docs/design/13-architecture.md, "The interface", item 4):
// built from the overview the media library works out on its worker and caches
// with the project, never from the audio itself. A clip draws as soon as it
// exists; its waveform appears when the overview arrives.
#ifndef LINA_UI_WAVEFORM_HPP
#define LINA_UI_WAVEFORM_HPP

#include "lina/format/file_system.hpp"
#include "lina/media/analysis.hpp"
#include "lina/media/executor.hpp"
#include "lina/model/clip.hpp"
#include "lina/model/ids.hpp"
#include "lina/model/time.hpp"

#include <QObject>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lina::ui {

class DocumentController;

/// The peaks of one audio file, every channel together, at the overview's
/// resolution and at every halving of it, so that any zoom reads a handful
/// of peaks per pixel column at most.
class Waveform {
public:
  explicit Waveform(const media::Overview &overview);

  [[nodiscard]] std::int64_t frames() const { return frames_; }
  /// How many levels there are; level 0 is the overview's own.
  [[nodiscard]] std::size_t levels() const { return levels_.size(); }

  /// The lowest and highest sample in frames [from, to) of the file; zero
  /// where the range lies outside it or is empty.
  [[nodiscard]] media::Peak range(double from, double to) const;

private:
  std::uint32_t framesPerPeak_{media::Overview::defaultFramesPerPeak};
  std::int64_t frames_{0};
  std::vector<std::vector<media::Peak>> levels_;
};

/// Which frame of its audio file an audio clip plays at a position of its
/// content (ticks from the start of the content), under the project tempo.
/// A clip that follows the tempo maps ticks to frames by its warp map; one
/// that does not plays at the file's own speed, so the tempo decides.
[[nodiscard]] double frameAt(const model::AudioContent &audio,
                             std::uint32_t sampleRate, model::Tempo tempo,
                             double contentTicks);

/// The content position (ticks from the start of the content) at which an
/// audio clip plays a frame of its file: frameAt the other way round.
[[nodiscard]] double contentTicksAt(const model::AudioContent &audio,
                                    std::uint32_t sampleRate,
                                    model::Tempo tempo, double frame);

/// Where overviews come from: the application's media service, or a test's
/// fake. `done` is called later on the main thread, with nothing when the
/// file cannot be read.
class OverviewSource {
public:
  using Done = std::function<void(std::optional<media::Overview>)>;

  OverviewSource() = default;
  OverviewSource(const OverviewSource &) = delete;
  OverviewSource &operator=(const OverviewSource &) = delete;
  OverviewSource(OverviewSource &&) = delete;
  OverviewSource &operator=(OverviewSource &&) = delete;
  virtual ~OverviewSource() = default;

  /// `file` is absolute; `cacheRoot` is the folder of the project, or empty
  /// for one that has none.
  virtual void request(const std::filesystem::path &file,
                       const std::string &contentHash,
                       const std::filesystem::path &cacheRoot, Done done) = 0;
};

/// Overviews from the media library: computed or read from the project's
/// cache on a worker thread of its own, delivered through Qt's event loop.
/// A project without a folder has no cache: its overviews are computed and
/// kept only in memory, never written to disk.
class MediaOverviewSource final : public OverviewSource {
public:
  explicit MediaOverviewSource(format::FileSystem &files);
  ~MediaOverviewSource() override;

  MediaOverviewSource(const MediaOverviewSource &) = delete;
  MediaOverviewSource &operator=(const MediaOverviewSource &) = delete;
  MediaOverviewSource(MediaOverviewSource &&) = delete;
  MediaOverviewSource &operator=(MediaOverviewSource &&) = delete;

  void request(const std::filesystem::path &file,
               const std::string &contentHash,
               const std::filesystem::path &cacheRoot, Done done) override;

private:
  class MainExecutor;

  format::FileSystem *files_;
  std::unique_ptr<MainExecutor> main_;
  /// Declared last: destroyed first, running what is posted before the
  /// executor it delivers to goes.
  std::unique_ptr<media::WorkerThread> worker_;
};

/// The waveforms of the open project's media, asked for once per file and
/// kept while the project is open.
class WaveformStore final : public QObject {
  Q_OBJECT

public:
  /// `document` and `source` must outlive the store.
  WaveformStore(DocumentController &document, OverviewSource &source,
                QObject *parent = nullptr);

  /// The waveform of a media reference of the open project, or null while
  /// it has not arrived (it is asked for then), when the file could not be
  /// read, or for a reference the project does not have. A reference that
  /// an edit changes (relinked to another file) is asked for anew.
  [[nodiscard]] const Waveform *find(model::MediaId media);

Q_SIGNALS:
  /// A waveform arrived; views redraw the clips that use it.
  void arrived(lina::model::MediaId media);

private:
  void forget(std::uint64_t media);

  DocumentController *document_;
  OverviewSource *source_;
  struct Entry {
    /// Which request the entry waits for.
    std::uint64_t ticket{0};
    /// Null while asked for, and for a file that could not be read.
    std::unique_ptr<Waveform> waveform;
  };

  std::uint64_t tickets_{0};
  std::map<std::uint64_t, Entry> entries_;
};

} // namespace lina::ui

#endif // LINA_UI_WAVEFORM_HPP
