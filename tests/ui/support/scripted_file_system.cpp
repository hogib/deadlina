// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/testing/scripted_file_system.hpp"

#include <atomic>
#include <cstddef>
#include <memory>
#include <string_view>
#include <utility>

namespace lina::ui::testing {

namespace {

/// A file whose writing fails, and whose syncing waits, while the test says
/// so.
class ScriptedFile final : public format::OutputFile {
public:
  ScriptedFile(std::unique_ptr<format::OutputFile> file,
               std::shared_ptr<const bool> fails,
               std::shared_ptr<const std::atomic<bool>> syncingHeld)
      : file_(std::move(file)), fails_(std::move(fails)),
        syncingHeld_(std::move(syncingHeld)) {}

  std::expected<void, format::Error> write(std::string_view bytes) override {
    if (*fails_) {
      return std::unexpected(format::Error{
          .code = format::ErrorCode::Io,
          .where = {},
          .message = "no space left on device",
      });
    }
    return file_->write(bytes);
  }
  std::expected<void, format::Error>
  overwrite(std::uint64_t offset, std::string_view bytes) override {
    return file_->overwrite(offset, bytes);
  }
  std::expected<void, format::Error> sync() override {
    syncingHeld_->wait(true);
    return file_->sync();
  }

private:
  std::unique_ptr<format::OutputFile> file_;
  std::shared_ptr<const bool> fails_;
  std::shared_ptr<const std::atomic<bool>> syncingHeld_;
};

} // namespace

std::shared_ptr<void> ScriptedFileSystem::holdSyncing() {
  *syncingHeld_ = true;
  return {nullptr, [held = syncingHeld_](std::nullptr_t) {
            *held = false;
            held->notify_all();
          }};
}

std::expected<std::unique_ptr<format::InputFile>, format::Error>
ScriptedFileSystem::openForReading(const std::filesystem::path &file,
                                   format::Links links) {
  return real_.openForReading(file, links);
}

std::expected<std::unique_ptr<format::OutputFile>, format::Error>
ScriptedFileSystem::createFile(const std::filesystem::path &file,
                               std::optional<std::uint32_t> permissions) {
  if (failCreating_ && file.string().contains(*failCreating_)) {
    return std::unexpected(format::Error{
        .code = format::ErrorCode::Io,
        .where = file.string(),
        .message = "no space left on device",
    });
  }
  auto created = real_.createFile(file, permissions);
  if (!created) {
    return created;
  }
  return std::make_unique<ScriptedFile>(std::move(*created), failWriting_,
                                        syncingHeld_);
}

std::expected<void, format::Error>
ScriptedFileSystem::rename(const std::filesystem::path &from,
                           const std::filesystem::path &to) {
  if (failRenaming_ && to.string().contains(*failRenaming_)) {
    return std::unexpected(format::Error{
        .code = format::ErrorCode::Io,
        .where = to.string(),
        .message = "the file system refused the rename",
    });
  }
  return real_.rename(from, to);
}

std::expected<void, format::Error>
ScriptedFileSystem::removeFile(const std::filesystem::path &file) {
  return real_.removeFile(file);
}

std::expected<void, format::Error>
ScriptedFileSystem::removeDirectory(const std::filesystem::path &folder) {
  return real_.removeDirectory(folder);
}

std::expected<void, format::Error>
ScriptedFileSystem::createDirectory(const std::filesystem::path &folder) {
  return real_.createDirectory(folder);
}

std::expected<void, format::Error>
ScriptedFileSystem::syncDirectory(const std::filesystem::path &folder) {
  return real_.syncDirectory(folder);
}

std::expected<format::FileInfo, format::Error>
ScriptedFileSystem::info(const std::filesystem::path &file) {
  return real_.info(file);
}

std::expected<std::vector<std::string>, format::Error>
ScriptedFileSystem::list(const std::filesystem::path &folder) {
  return real_.list(folder);
}

std::expected<format::LockAttempt, format::Error>
ScriptedFileSystem::lock(const std::filesystem::path &file,
                         std::string_view note) {
  switch (lockAnswer_) {
  case Lock::Unsupported:
    return format::LockAttempt{
        .state = format::LockState::Unsupported,
        .lock = nullptr,
        .note = {},
    };
  case Lock::ReadOnly:
    return std::unexpected(format::Error{
        .code = format::ErrorCode::ReadOnly,
        .where = file.string(),
        .message = "read-only file system",
    });
  case Lock::HeldElsewhere:
    return format::LockAttempt{
        .state = format::LockState::HeldElsewhere,
        .lock = nullptr,
        .note = "\x01 not a note",
    };
  case Lock::Real:
    break;
  }
  return real_.lock(file, note);
}

} // namespace lina::ui::testing
