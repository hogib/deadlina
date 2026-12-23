// SPDX-License-Identifier: GPL-3.0-or-later
//
// The media service: imports, waveform overviews and tempo estimates run on
// a worker and their results are delivered on the main thread
// (docs/design/13-architecture.md, "Threads"). It never touches the
// document; what a result changes there is the caller's to apply, by
// command (clip_import.hpp).
//
// Each request is one task on the worker, run in the order requested, and
// one delivery on the main executor. A task captures what it needs by value;
// the file system and both executors must outlive every task posted. The
// worker must run one task at a time (WorkerThread does): imports into one
// project folder share a scratch folder (import.hpp). A standard exception
// a task throws is delivered as an ImportProblem::Internal failure;
// anything else ends the task without a delivery.
#ifndef LINA_MEDIA_MEDIA_SERVICE_HPP
#define LINA_MEDIA_MEDIA_SERVICE_HPP

#include "lina/format/file_system.hpp"
#include "lina/media/analysis.hpp"
#include "lina/media/executor.hpp"
#include "lina/media/import.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace lina::media {

class MediaService {
public:
  using ImportDone =
      std::function<void(std::expected<ImportedAudio, ImportFailure>)>;
  using OverviewDone =
      std::function<void(std::expected<Overview, ImportFailure>)>;
  using TempoDone =
      std::function<void(std::expected<std::optional<double>, ImportFailure>)>;

  // For the project in the folder `projectRoot`.
  MediaService(format::FileSystem &fileSystem,
               std::filesystem::path projectRoot, Executor &worker,
               Executor &main);

  // Imports a file (importAudio).
  void importFile(std::filesystem::path source, std::uint32_t projectSampleRate,
                  ImportDone done);

  // The overview of the media file at `file` whose content hash is `hash`:
  // from the cache when it is there and whole, otherwise computed and
  // cached for next time. A cache that cannot be written does not fail the
  // request.
  void overview(std::filesystem::path file, std::string hash,
                OverviewDone done);

  // The tempo estimate of a media file, cached like the overview.
  void tempo(std::filesystem::path file, std::string hash, TempoDone done);

private:
  format::FileSystem *fileSystem_;
  std::filesystem::path root_;
  Executor *worker_;
  Executor *main_;
};

} // namespace lina::media

#endif // LINA_MEDIA_MEDIA_SERVICE_HPP
