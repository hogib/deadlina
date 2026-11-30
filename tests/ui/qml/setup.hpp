// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_TESTS_QML_SETUP_HPP
#define LINA_UI_TESTS_QML_SETUP_HPP

#include <QObject>

namespace lina::ui::testing {

/// The setup object of the QML tests. Qt Quick Test calls its hooks by name.
///
/// Made before the Qt application: the environment is set while the process
/// has one thread. Each test file runs in a process of its own, and those run
/// side by side, so the scratch folder is named after the process.
///
/// It lives in a header of the test support library so that moc's output for
/// it is a translation unit of its own: clang-tidy can then check the test
/// main on a tree that is only configured.
class QmlTestSetup : public QObject {
  Q_OBJECT

public:
  QmlTestSetup();

  /// Called after the test file's window is gone and before the application
  /// is. Qt 6.12.1 frees part of a closed window's scene graph with
  /// deleteLater, and no event loop runs after this: without it that would
  /// leak.
  Q_INVOKABLE void cleanupTestCase();
};

} // namespace lina::ui::testing

#endif
