// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/waveform.hpp"

#include "lina/media/media_service.hpp"
#include "lina/model/project.hpp"
#include "lina/ui/document_controller.hpp"

#include <QMetaObject>
#include <QPointer>

#include <algorithm>
#include <cmath>
#include <utility>

namespace lina::ui {

namespace {

media::Peak merged(const media::Peak &a, const media::Peak &b) {
  return {.low = std::min(a.low, b.low), .high = std::max(a.high, b.high)};
}

} // namespace

Waveform::Waveform(const media::Overview &overview)
    : framesPerPeak_(std::max<std::uint32_t>(overview.framesPerPeak, 1)),
      frames_(overview.frames) {
  std::vector<media::Peak> base;
  for (const auto &channel : overview.channels) {
    if (base.size() < channel.size()) {
      base.resize(channel.size(), media::Peak{.low = 1.0F, .high = -1.0F});
    }
    for (std::size_t index = 0; index < channel.size(); ++index) {
      base.at(index) = merged(base.at(index), channel.at(index));
    }
  }
  levels_.push_back(std::move(base));
  while (levels_.back().size() > 1) {
    const auto &below = levels_.back();
    std::vector<media::Peak> level((below.size() + 1) / 2);
    for (std::size_t index = 0; index < level.size(); ++index) {
      const std::size_t first = index * 2;
      level.at(index) = first + 1 < below.size()
                            ? merged(below.at(first), below.at(first + 1))
                            : below.at(first);
    }
    levels_.push_back(std::move(level));
  }
}

media::Peak Waveform::range(double from, double to) const {
  from = std::max(from, 0.0);
  to = std::min(to, static_cast<double>(frames_));
  if (to <= from) {
    return {};
  }
  // The coarsest level whose peaks are no wider than the range, so that at
  // most a few peaks are read.
  std::size_t level = 0;
  double width = framesPerPeak_;
  while (level + 1 < levels_.size() && width * 2.0 <= to - from) {
    ++level;
    width *= 2.0;
  }
  const auto &peaks = levels_.at(level);
  const auto first = static_cast<std::size_t>(std::floor(from / width));
  const auto last =
      std::min(static_cast<std::size_t>(std::ceil(to / width)), peaks.size());
  media::Peak result{.low = 1.0F, .high = -1.0F};
  for (std::size_t index = first; index < last; ++index) {
    result = merged(result, peaks.at(index));
  }
  if (result.low > result.high) {
    return {};
  }
  return result;
}

double frameAt(const model::AudioContent &audio, std::uint32_t sampleRate,
               model::Tempo tempo, double contentTicks) {
  const auto &markers = audio.warp.markers;
  if (markers.size() < 2) {
    return static_cast<double>(audio.region.start);
  }
  const model::WarpMarker &first = markers.front();
  if (!audio.followTempo) {
    const double seconds =
        (contentTicks - static_cast<double>(first.tick.ticks)) /
        static_cast<double>(model::ticksPerQuarter) * 60.0 /
        tempo.beatsPerMinute();
    return static_cast<double>(first.sample) +
           (seconds * static_cast<double>(sampleRate));
  }
  // The segment that holds the position, or the nearest one outside them.
  auto after = std::ranges::upper_bound(
      markers, contentTicks, {}, [](const model::WarpMarker &marker) {
        return static_cast<double>(marker.tick.ticks);
      });
  after = std::clamp(after, markers.begin() + 1, markers.end() - 1);
  const model::WarpMarker &from = *(after - 1);
  const model::WarpMarker &to = *after;
  const auto span = static_cast<double>(to.tick.ticks - from.tick.ticks);
  return static_cast<double>(from.sample) +
         ((contentTicks - static_cast<double>(from.tick.ticks)) *
          static_cast<double>(to.sample - from.sample) / span);
}

double contentTicksAt(const model::AudioContent &audio,
                      std::uint32_t sampleRate, model::Tempo tempo,
                      double frame) {
  // frameAt is a straight line through two of its points, as long as the
  // warp map has one segment, which a first-release clip always has
  // (docs/design/07-audio-clips-and-tempo-sync.md, "Forward compatibility
  // with warp markers"); it is read back through those two points.
  const double atZero = frameAt(audio, sampleRate, tempo, 0.0);
  const double perTick = frameAt(audio, sampleRate, tempo,
                                 static_cast<double>(model::ticksPerQuarter)) -
                         atZero;
  return (frame - atZero) * static_cast<double>(model::ticksPerQuarter) /
         perTick;
}

// --- MediaOverviewSource ---

/// Runs the media service's deliveries on the main thread, through Qt's
/// event loop.
class MediaOverviewSource::MainExecutor final : public QObject,
                                                public media::Executor {
public:
  void post(media::Task task) override {
    QMetaObject::invokeMethod(this, std::move(task), Qt::QueuedConnection);
  }
};

MediaOverviewSource::MediaOverviewSource(format::FileSystem &files)
    : files_(&files), main_(std::make_unique<MainExecutor>()),
      worker_(std::make_unique<media::WorkerThread>()) {}

MediaOverviewSource::~MediaOverviewSource() = default;

void MediaOverviewSource::request(const std::filesystem::path &file,
                                  const std::string &contentHash,
                                  const std::filesystem::path &cacheRoot,
                                  Done done) {
  if (cacheRoot.empty()) {
    // A project without a folder has no cache: worked out on the worker
    // and kept only in memory, never written to a path of the process's.
    worker_->post([file, main = main_.get(), done = std::move(done)] {
      auto overview = media::computeOverview(file);
      main->post([overview = std::move(overview), done] {
        done(overview ? std::optional{*overview} : std::nullopt);
      });
    });
    return;
  }
  media::MediaService service(*files_, cacheRoot, *worker_, *main_);
  service.overview(
      file, contentHash,
      [done = std::move(done)](
          std::expected<media::Overview, media::ImportFailure> overview) {
        done(overview ? std::optional{std::move(*overview)} : std::nullopt);
      });
}

// --- WaveformStore ---

WaveformStore::WaveformStore(DocumentController &document,
                             OverviewSource &source, QObject *parent)
    : QObject(parent), document_(&document), source_(&source) {
  connect(document_, &DocumentController::projectReset, this,
          [this] { entries_.clear(); });
  // A media reference relinked to another file, or taken away, is asked for
  // again when next drawn.
  connect(document_, &DocumentController::projectChanged, this,
          [this](const model::ChangeSet &changes) {
            for (const model::Change &change : changes.changes()) {
              if (change.object.kind == model::ObjectKind::Media) {
                forget(change.object.id);
              }
            }
          });
}

void WaveformStore::forget(std::uint64_t media) { entries_.erase(media); }

const Waveform *WaveformStore::find(model::MediaId media) {
  const auto known = entries_.find(media.value);
  if (known != entries_.end()) {
    return known->second.waveform.get();
  }
  const model::MediaReference *reference =
      model::findMedia(document_->project(), media);
  if (reference == nullptr) {
    return nullptr;
  }
  // An answer for a request that was forgotten since (a new project, a
  // relink) finds another ticket and is dropped.
  const std::uint64_t ticket = ++tickets_;
  entries_.emplace(media.value, Entry{.ticket = ticket, .waveform = nullptr});
  const std::filesystem::path path(reference->path);
  const std::filesystem::path file =
      path.is_absolute() ? path : document_->mediaFolder() / path;
  source_->request(
      file, reference->contentHash, document_->folder().value_or(""),
      [self = QPointer(this), media,
       ticket](std::optional<media::Overview> overview) {
        if (self == nullptr) {
          return;
        }
        const auto entry = self->entries_.find(media.value);
        if (entry == self->entries_.end() || entry->second.ticket != ticket) {
          return;
        }
        if (overview) {
          entry->second.waveform = std::make_unique<Waveform>(*overview);
          Q_EMIT self->arrived(media);
        }
      });
  return nullptr;
}

} // namespace lina::ui
