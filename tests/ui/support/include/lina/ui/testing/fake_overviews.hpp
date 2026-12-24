// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_TESTING_FAKE_OVERVIEWS_HPP
#define LINA_UI_TESTING_FAKE_OVERVIEWS_HPP

#include "lina/ui/waveform.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace lina::ui::testing {

/// Overviews that arrive when the test says so: each request waits until
/// deliver() answers it.
class FakeOverviews final : public OverviewSource {
public:
  struct Request {
    std::filesystem::path file;
    std::string contentHash;
    std::filesystem::path cacheRoot;
    Done done;
  };

  void request(const std::filesystem::path &file,
               const std::string &contentHash,
               const std::filesystem::path &cacheRoot, Done done) override;

  /// Answers every waiting request with `overview`, or with nothing.
  void deliver(const std::optional<media::Overview> &overview);

  /// A square wave of `frames` frames going from -level to +level, one
  /// channel, 256 frames a peak.
  [[nodiscard]] static media::Overview square(std::int64_t frames, float level);

  std::vector<Request> waiting;
  int requests{0};
};

} // namespace lina::ui::testing

#endif // LINA_UI_TESTING_FAKE_OVERVIEWS_HPP
