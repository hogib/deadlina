// SPDX-License-Identifier: GPL-3.0-or-later
#include "setup.hpp"

#include "lina/ui/testing/headless.hpp"

#include <QCoreApplication>
#include <QEvent>

#include <unistd.h>

#include <string>

namespace lina::ui::testing {

QmlTestSetup::QmlTestSetup() {
  enterHeadless("qml-tests-" + std::to_string(::getpid()));
}

// A member: Qt Quick Test finds the hook by name in the object's meta-object.
// NOLINTNEXTLINE(readability-convert-member-functions-to-static)
void QmlTestSetup::cleanupTestCase() {
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

} // namespace lina::ui::testing
