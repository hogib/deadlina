// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_ARRANGEMENT_HEADERS_HPP
#define LINA_UI_ARRANGEMENT_HEADERS_HPP

#include "lina/model/change_set.hpp"
#include "lina/ui/automation_controller.hpp"

#include <QAbstractListModel>
#include <QtQmlIntegration/qqmlintegration.h>

#include <cstdint>
#include <vector>

namespace lina::ui {

class ArrangementController;
class DocumentController;

/// The headers beside the arrangement's rows, of the tracks or of the
/// automation lanes: only those in sight, each with its exact place from the
/// top of the first track. Rows differ in height once lanes are shown, and
/// a list view knows the heights of only the rows it has made; so the
/// headers are placed from the same ArrangementRows as the timeline, and
/// cannot drift from it.
class ArrangementHeaders final : public QAbstractListModel {
  Q_OBJECT
  QML_ELEMENT
  QML_UNCREATABLE("Created by the arrangement")
  Q_PROPERTY(int count READ count NOTIFY countChanged FINAL)

public:
  enum class Kind : std::uint8_t { Tracks, Lanes };

  /// The track's place among the tracks.
  static constexpr int TrackRowRole = Qt::UserRole + 1;
  /// The lane's place under its track.
  static constexpr int LaneRole = Qt::UserRole + 2;
  static constexpr int TopRole = Qt::UserRole + 3;
  static constexpr int HeightRole = Qt::UserRole + 4;
  /// The track's name, or that of the lane's parameter.
  static constexpr int NameRole = Qt::UserRole + 5;
  static constexpr int KindTextRole = Qt::UserRole + 6;
  static constexpr int ColourRole = Qt::UserRole + 7;
  /// For a track: whether it has lanes shown.
  static constexpr int LanesShownRole = Qt::UserRole + 8;
  /// For a lane: whether its parameter has automation, and whether that is
  /// overridden by hand.
  static constexpr int AutomatedRole = Qt::UserRole + 9;
  static constexpr int OverriddenRole = Qt::UserRole + 10;
  /// The track's identity as text, as in TrackListModel.
  static constexpr int TrackIdRole = Qt::UserRole + 11;
  /// For a track: why it cannot be heard as it stands (trackProblem()).
  static constexpr int ProblemRole = Qt::UserRole + 12;

  ArrangementHeaders(Kind kind, DocumentController &document,
                     AutomationController &automation,
                     ArrangementController &arrangement);

  [[nodiscard]] int count() const { return static_cast<int>(shown_.size()); }

  [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
  [[nodiscard]] QVariant data(const QModelIndex &index,
                              int role = Qt::DisplayRole) const override;
  [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

Q_SIGNALS:
  void countChanged();

private:
  /// One header. What identifies it stays the same while it is in sight;
  /// the rest is what it shows.
  struct Header {
    model::TrackId track;
    int lane{-1};
    int row{0};
    double top{0.0};
    double height{0.0};
    QString name;
    QString kindText;
    QString problem;
    std::uint32_t colour{0};
    bool lanesShown{false};
    bool automated{false};
    bool overridden{false};

    friend bool operator==(const Header &, const Header &) = default;
    [[nodiscard]] bool isFor(const Header &other) const {
      return track == other.track && lane == other.lane;
    }
  };

  void refresh();
  [[nodiscard]] std::vector<Header> wanted() const;

  Kind kind_;
  DocumentController *document_;
  AutomationController *automation_;
  ArrangementController *arrangement_;
  std::vector<Header> shown_;
};

} // namespace lina::ui

#endif // LINA_UI_ARRANGEMENT_HEADERS_HPP
