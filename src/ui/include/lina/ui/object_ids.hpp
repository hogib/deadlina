// SPDX-License-Identifier: GPL-3.0-or-later
//
// Identities as QML holds them: as text, since they go up to 2^62, past what a
// QML number holds exactly.
#ifndef LINA_UI_OBJECT_IDS_HPP
#define LINA_UI_OBJECT_IDS_HPP

#include "lina/model/ids.hpp"

#include <QString>

namespace lina::ui {

/// Empty for an identity that is not assigned.
template <model::ObjectKind Kind>
[[nodiscard]] QString idText(model::Id<Kind> id) {
  return id.assigned() ? QString::number(id.value) : QString();
}

/// Not assigned for text that names nothing.
template <class Id> [[nodiscard]] Id idFrom(const QString &text) {
  return Id{text.toULongLong()};
}

} // namespace lina::ui

#endif // LINA_UI_OBJECT_IDS_HPP
