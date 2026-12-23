// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/media/media_service.hpp"

#include "lina/format/project_folder.hpp"

#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace lina::media {

namespace {

// Hands a result to the main executor. The result goes through a shared
// pointer because a task must be copyable.
template <class Result, class Done>
void deliver(Executor &main, Result result, Done done) {
  const auto held = std::make_shared<Result>(std::move(result));
  main.post([held, done = std::move(done)] { done(std::move(*held)); });
}

ImportFailure unexpected(std::string_view what) {
  return ImportFailure{
      .problem = ImportProblem::Internal,
      .message = "unexpected failure: " + std::string(what),
  };
}

// Runs a task's work on the worker and delivers its result. A standard
// exception it throws is delivered as a failure. Anything else, and a
// delivery that fails in its turn (memory has run out), ends the task
// without delivering; the worker goes on (WorkerThread).
template <class Result, class Work, class Done>
void runAndDeliver(Executor &main, Work work, Done done) {
  std::optional<Result> result;
  try {
    result.emplace(work());
  } catch (const std::exception &error) {
    result.emplace(std::unexpected(unexpected(error.what())));
  }
  deliver(main, std::move(*result), std::move(done));
}

constexpr const char *overviewKind = "overview";
constexpr const char *tempoKind = "tempo";

} // namespace

MediaService::MediaService(format::FileSystem &fileSystem,
                           std::filesystem::path projectRoot, Executor &worker,
                           Executor &main)
    : fileSystem_(&fileSystem), root_(std::move(projectRoot)), worker_(&worker),
      main_(&main) {}

void MediaService::importFile(std::filesystem::path source,
                              std::uint32_t projectSampleRate,
                              ImportDone done) {
  worker_->post([fileSystem = fileSystem_, root = root_, main = main_,
                 source = std::move(source), projectSampleRate,
                 done = std::move(done)] {
    runAndDeliver<std::expected<ImportedAudio, ImportFailure>>(
        *main,
        [&] {
          format::ProjectFolder folder(*fileSystem, root);
          return importAudio(folder, source, projectSampleRate);
        },
        done);
  });
}

void MediaService::overview(std::filesystem::path file, std::string hash,
                            OverviewDone done) {
  worker_->post([fileSystem = fileSystem_, root = root_, main = main_,
                 file = std::move(file), hash = std::move(hash),
                 done = std::move(done)] {
    using Result = std::expected<Overview, ImportFailure>;
    runAndDeliver<Result>(
        *main,
        [&] {
          const format::ProjectFolder folder(*fileSystem, root);
          const AnalysisCache cache(*fileSystem, folder.cacheFolder());
          if (const auto bytes = cache.load(hash, overviewKind);
              bytes.has_value()) {
            if (auto cached = decodeOverview(*bytes); cached.has_value()) {
              return Result(std::move(*cached));
            }
          }
          auto computed = computeOverview(file);
          if (computed.has_value()) {
            std::ignore =
                cache.store(hash, overviewKind, encodeOverview(*computed));
          }
          return computed;
        },
        done);
  });
}

void MediaService::tempo(std::filesystem::path file, std::string hash,
                         TempoDone done) {
  worker_->post([fileSystem = fileSystem_, root = root_, main = main_,
                 file = std::move(file), hash = std::move(hash),
                 done = std::move(done)] {
    using Result = std::expected<std::optional<double>, ImportFailure>;
    runAndDeliver<Result>(
        *main,
        [&] {
          const format::ProjectFolder folder(*fileSystem, root);
          const AnalysisCache cache(*fileSystem, folder.cacheFolder());
          if (const auto bytes = cache.load(hash, tempoKind);
              bytes.has_value()) {
            if (const auto cached = decodeTempo(*bytes); cached.has_value()) {
              return Result(*cached);
            }
          }
          Result estimated = estimateTempo(file);
          if (estimated.has_value()) {
            std::ignore = cache.store(hash, tempoKind, encodeTempo(*estimated));
          }
          return estimated;
        },
        done);
  });
}

} // namespace lina::media
