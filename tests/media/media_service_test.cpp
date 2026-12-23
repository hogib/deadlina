// SPDX-License-Identifier: GPL-3.0-or-later
//
// Work on a worker, results on the main thread: the executors and the media
// service. Nothing here sleeps; the test waits for the worker to run dry and
// then delivers by hand.

#include <catch2/catch_test_macros.hpp>

#include "lina/format/sha256.hpp"
#include "lina/media/media_service.hpp"
#include "media_support.hpp"
#include "support/folder_fixture.hpp"
#include "support/scratch.hpp"

#include <atomic>
#include <filesystem>
#include <latch>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace lina::media;
using namespace lina::media::testing;
using lina::format::testing::FaultMode;
using lina::format::testing::FolderFixture;
using lina::format::testing::readText;
using lina::format::testing::writeText;

TEST_CASE("a manual executor runs what was posted, in order, when told",
          "[media][executor]") {
  ManualExecutor main;
  std::vector<int> ran;
  main.post([&] { ran.push_back(1); });
  main.post([&] {
    ran.push_back(2);
    // Posted while running: runs in the same round, after the others.
    main.post([&] { ran.push_back(4); });
  });
  main.post([&] { ran.push_back(3); });
  CHECK(ran.empty());
  CHECK(main.pendingCount() == 3);
  CHECK(main.runPending() == 4);
  CHECK(ran == std::vector<int>{1, 2, 3, 4});
  CHECK(main.pendingCount() == 0);
  CHECK(main.runPending() == 0);
}

TEST_CASE("a worker thread runs tasks in order on a thread of its own",
          "[media][executor]") {
  std::vector<int> ran;
  std::thread::id where;
  {
    WorkerThread worker;
    for (int index = 0; index < 100; ++index) {
      worker.post([&ran, &where, index] {
        ran.push_back(index);
        where = std::this_thread::get_id();
      });
    }
    worker.waitUntilIdle();
    CHECK(ran.size() == 100);
    CHECK(std::ranges::is_sorted(ran));
    CHECK(where != std::this_thread::get_id());
    // Idle already: returns at once.
    worker.waitUntilIdle();
  }
  // Destroyed while a task runs: that task and those queued behind it
  // finish first.
  std::latch started(1);
  std::latch release(1);
  std::atomic<int> after{0};
  {
    WorkerThread worker;
    worker.post([&] {
      started.count_down();
      release.wait();
    });
    worker.post([&] { after.fetch_add(1); });
    started.wait();
    const std::jthread letGo([&] { release.count_down(); });
  }
  CHECK(after.load() == 1);
  // A task that throws ends there; the next one runs.
  bool next = false;
  {
    WorkerThread worker;
    // Not a standard exception, on purpose: the worker takes anything.
    // NOLINTNEXTLINE(bugprone-std-exception-baseclass)
    worker.post([] { throw 7; });
    worker.post([&next] { next = true; });
    worker.waitUntilIdle();
  }
  CHECK(next);
}

TEST_CASE("an import runs on the worker and is delivered on the main thread",
          "[media][service]") {
  FolderFixture fixture("media-service-import");
  const auto sources = fixture.root.parent_path() / "sources";
  std::filesystem::create_directories(sources);
  writeWav(sources / "loop.wav", noise(44'100.0, 22'050, 8), 16);

  WorkerThread worker;
  ManualExecutor main;
  MediaService service(fixture.files, fixture.root, worker, main);
  std::optional<std::expected<ImportedAudio, ImportFailure>> imported;
  std::optional<std::expected<ImportedAudio, ImportFailure>> refused;
  std::thread::id deliveredOn;
  service.importFile(sources / "loop.wav", 48'000, [&](auto result) {
    deliveredOn = std::this_thread::get_id();
    imported = std::move(result);
  });
  service.importFile(sources / "missing.wav", 48'000,
                     [&](auto result) { refused = std::move(result); });
  worker.waitUntilIdle();
  // Done on the worker, but nothing is handed over until the main thread
  // asks.
  CHECK(!imported.has_value());
  CHECK(main.runPending() == 2);
  CHECK(deliveredOn == std::this_thread::get_id());
  REQUIRE(imported.has_value());
  const auto delivered = imported.value_or(std::unexpected(
      ImportFailure{.problem = ImportProblem::Disk, .message = "none"}));
  REQUIRE(delivered.has_value());
  const ImportedAudio audio = delivered.value_or(ImportedAudio{});
  CHECK(audio.converted);
  CHECK(audio.frames == 24'000);
  CHECK(std::filesystem::exists(fixture.root / audio.media.path));
  REQUIRE(refused.has_value());
  const auto failed = refused.value_or(ImportedAudio{});
  REQUIRE(!failed.has_value());
  CHECK(failed.error().problem == ImportProblem::NotFound);
}

TEST_CASE("an overview is computed once and found in the cache next time",
          "[media][service]") {
  FolderFixture fixture("media-service-overview");
  const auto file = fixture.root / "media" / "tone.wav";
  std::filesystem::create_directories(file.parent_path());
  writeWav(file, sine(48'000.0, 2'000, 440.0, 0.5F), 24);
  const std::string hash = lina::format::sha256Hex(readText(file));

  WorkerThread worker;
  ManualExecutor main;
  MediaService service(fixture.files, fixture.root, worker, main);
  const auto request = [&] {
    std::optional<std::expected<Overview, ImportFailure>> result;
    service.overview(file, hash, [&result](auto delivered) {
      result = std::move(delivered);
    });
    worker.waitUntilIdle();
    main.runPending();
    REQUIRE(result.has_value());
    return *result;
  };

  const auto first = request();
  REQUIRE(first.has_value());
  CHECK(first->frames == 2'000);
  const auto cached = fixture.root / "cache" / (hash + ".overview");
  REQUIRE(std::filesystem::exists(cached));
  CHECK(decodeOverview(readText(cached)) == first.value());

  // With the file gone, the cache still answers.
  std::filesystem::rename(file, fixture.root / "media" / "elsewhere.wav");
  const auto second = request();
  REQUIRE(second.has_value());
  CHECK(second.value() == first.value());

  // A damaged cache is computed anew and repaired.
  std::filesystem::rename(fixture.root / "media" / "elsewhere.wav", file);
  writeText(cached, "LINA-OVERVIEW-1\ngarbage");
  const auto third = request();
  REQUIRE(third.has_value());
  CHECK(third.value() == first.value());
  CHECK(decodeOverview(readText(cached)) == first.value());

  // A file that is gone, and not cached, is reported.
  std::filesystem::remove(cached);
  std::filesystem::remove(file);
  const auto gone = request();
  REQUIRE(!gone.has_value());
  CHECK(gone.error().problem == ImportProblem::NotFound);
}

TEST_CASE("a tempo estimate is cached like an overview", "[media][service]") {
  FolderFixture fixture("media-service-tempo");
  const auto file = fixture.root / "media" / "quiet.wav";
  std::filesystem::create_directories(file.parent_path());
  Audio quiet{.sampleRate = 48'000.0, .channels = {}};
  quiet.channels.assign(1, std::vector<float>(48'000, 0.0F));
  writeWav(file, quiet, 16);
  const std::string hash(64, 'd');

  WorkerThread worker;
  ManualExecutor main;
  MediaService service(fixture.files, fixture.root, worker, main);
  const auto request = [&] {
    std::optional<std::expected<std::optional<double>, ImportFailure>> result;
    service.tempo(file, hash,
                  [&result](auto delivered) { result = std::move(delivered); });
    worker.waitUntilIdle();
    main.runPending();
    REQUIRE(result.has_value());
    return *result;
  };
  const auto first = request();
  REQUIRE(first.has_value());
  CHECK(!first->has_value());
  const auto cached = fixture.root / "cache" / (hash + ".tempo");
  CHECK(readText(cached) == encodeTempo(std::nullopt));

  // What is cached is what is answered, whatever the file holds.
  writeText(cached, encodeTempo(123.5));
  const auto second = request();
  REQUIRE(second.has_value());
  CHECK(*second == std::optional<double>(123.5));

  // Damaged: estimated again.
  writeText(cached, "rubbish");
  const auto third = request();
  REQUIRE(third.has_value());
  CHECK(!third->has_value());
  CHECK(readText(cached) == encodeTempo(std::nullopt));

  std::filesystem::remove(cached);
  std::filesystem::remove(file);
  const auto gone = request();
  REQUIRE(!gone.has_value());
  CHECK(gone.error().problem == ImportProblem::NotFound);
}

TEST_CASE("a task that throws on the worker is delivered as a failure",
          "[media][service]") {
  FolderFixture fixture("media-service-throw");
  const auto sources = fixture.root.parent_path() / "sources";
  std::filesystem::create_directories(sources);
  writeWav(sources / "loop.wav", noise(44'100.0, 22'050, 8), 16);
  const std::string hash = "0123456789abcdef";

  WorkerThread worker;
  ManualExecutor main;
  MediaService service(fixture.files, fixture.root, worker, main);
  // The first file operation of each task throws std::bad_alloc.
  std::optional<ImportFailure> importFailed;
  fixture.files.failAt(0, FaultMode::Throw);
  service.importFile(sources / "loop.wav", 48'000, [&](auto result) {
    if (!result.has_value()) {
      importFailed = result.error();
    }
  });
  worker.waitUntilIdle();
  CHECK(fixture.files.faultHit());
  std::optional<ImportFailure> overviewFailed;
  fixture.files.failAt(0, FaultMode::Throw);
  service.overview(sources / "loop.wav", hash, [&](auto result) {
    if (!result.has_value()) {
      overviewFailed = result.error();
    }
  });
  worker.waitUntilIdle();
  CHECK(fixture.files.faultHit());
  std::optional<ImportFailure> tempoFailed;
  fixture.files.failAt(0, FaultMode::Throw);
  service.tempo(sources / "loop.wav", hash, [&](auto result) {
    if (!result.has_value()) {
      tempoFailed = result.error();
    }
  });
  worker.waitUntilIdle();
  CHECK(fixture.files.faultHit());
  fixture.files.heal();
  CHECK(main.runPending() == 3);
  for (const auto &failed : {importFailed, overviewFailed, tempoFailed}) {
    REQUIRE(failed.has_value());
    CHECK(failed.value_or(ImportFailure{}).problem == ImportProblem::Internal);
    CHECK(!failed.value_or(ImportFailure{}).message.empty());
  }
  // The worker goes on.
  bool imported = false;
  service.importFile(sources / "loop.wav", 48'000,
                     [&](auto result) { imported = result.has_value(); });
  worker.waitUntilIdle();
  CHECK(main.runPending() == 1);
  CHECK(imported);
}
