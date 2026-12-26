// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_DEVICE_PARAMETERS_HPP
#define LINA_UI_DEVICE_PARAMETERS_HPP

#include "lina/bridge/playback.hpp"
#include "lina/model/change_set.hpp"
#include "lina/model/ids.hpp"

#include <QObject>

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace lina::ui {

class DocumentController;

/// Where the parameters of a kind of device come from. The devices the engine
/// runs, hosted plugins and LINA's own, are one such kind (PluginParameters).
class ParameterSource {
public:
  ParameterSource() = default;
  ParameterSource(const ParameterSource &) = delete;
  ParameterSource &operator=(const ParameterSource &) = delete;
  ParameterSource(ParameterSource &&) = delete;
  ParameterSource &operator=(ParameterSource &&) = delete;
  virtual ~ParameterSource() = default;

  /// Whether the source answers for `device`.
  [[nodiscard]] virtual bool handles(const model::Device &device) const = 0;
  /// The parameters as they are now, in the order to show them; none while
  /// the device does not run.
  [[nodiscard]] virtual std::vector<engine::DeviceParameter>
  parameters(const model::Device &device) const = 0;
  /// `text` as a value of one parameter, normalised, or nothing.
  [[nodiscard]] virtual std::optional<double>
  valueFrom(const model::Device &device, const std::string &parameter,
            const std::string &text) const = 0;
};

/// The parameters of hosted plugins and LINA's own devices, from the playback
/// engine. Answers for every device.
class PluginParameters final : public ParameterSource {
public:
  explicit PluginParameters(const bridge::Playback &playback)
      : playback_(&playback) {}

  [[nodiscard]] bool handles(const model::Device & /*device*/) const override {
    return true;
  }
  [[nodiscard]] std::vector<engine::DeviceParameter>
  parameters(const model::Device &device) const override;
  [[nodiscard]] std::optional<double>
  valueFrom(const model::Device &device, const std::string &parameter,
            const std::string &text) const override;

private:
  const bridge::Playback *playback_;
};

/// The parameters of the devices the interface shows, read from their source
/// once and again only when they may have changed: after an edit of the
/// device, and when its plugin reports a change of its own or automation
/// moves it (poll()).
class DeviceParameters final : public QObject {
  Q_OBJECT

public:
  DeviceParameters(DocumentController &document,
                   const bridge::Playback &playback, QObject *parent = nullptr);

  /// `source` answers for its devices before the ones added earlier, and
  /// must outlive this.
  void addSource(const ParameterSource &source);

  /// Valid until the next edit or poll. Empty for a device that is not in
  /// the project or does not run.
  [[nodiscard]] const std::vector<engine::DeviceParameter> &
  of(model::DeviceId device);
  /// One parameter, or null.
  [[nodiscard]] const engine::DeviceParameter *
  find(model::DeviceId device, const std::string &parameter);
  [[nodiscard]] std::optional<double> valueFrom(model::DeviceId device,
                                                const std::string &parameter,
                                                const std::string &text) const;

  /// Reads again the devices whose plugin has reported changes since, as
  /// from its own editor window, and those in `driven`, whose automation
  /// has moved them. Called a few times a second.
  void poll(const std::set<model::DeviceId> &driven = {});
  /// Reads every device again: the plugins themselves may be others.
  void refresh();

Q_SIGNALS:
  void changed(lina::model::DeviceId device);

private:
  [[nodiscard]] const ParameterSource &
  sourceOf(const model::Device &device) const;
  void follow(const model::ChangeSet &changes);
  void forget(model::DeviceId device);

  DocumentController *document_;
  const bridge::Playback *playback_;
  PluginParameters plugins_;
  std::vector<const ParameterSource *> sources_;
  std::map<model::DeviceId, std::vector<engine::DeviceParameter>> read_;
  /// The reports of each plugin when it was last looked at.
  std::map<model::DeviceId, std::uint64_t> reports_;
};

} // namespace lina::ui

#endif // LINA_UI_DEVICE_PARAMETERS_HPP
