// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/testing/fake_overviews.hpp"

#include <utility>

namespace lina::ui::testing {

void FakeOverviews::request(const std::filesystem::path &file,
                            const std::string &contentHash,
                            const std::filesystem::path &cacheRoot, Done done) {
  ++requests;
  waiting.push_back({
      .file = file,
      .contentHash = contentHash,
      .cacheRoot = cacheRoot,
      .done = std::move(done),
  });
}

void FakeOverviews::deliver(const std::optional<media::Overview> &overview) {
  std::vector<Request> const answered = std::exchange(waiting, {});
  for (Request const &request : answered) {
    request.done(overview);
  }
}

media::Overview FakeOverviews::square(std::int64_t frames, float level) {
  media::Overview overview;
  overview.frames = frames;
  const auto peaks = static_cast<std::size_t>(
      (frames + media::Overview::defaultFramesPerPeak - 1) /
      media::Overview::defaultFramesPerPeak);
  overview.channels.assign(
      1, std::vector<media::Peak>(peaks, {.low = -level, .high = level}));
  return overview;
}

} // namespace lina::ui::testing
