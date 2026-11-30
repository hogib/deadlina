// SPDX-License-Identifier: GPL-3.0-or-later
//
// The interface test tier (docs/design/14-build-test-and-ci.md): the real
// QML of the main window, driven by synthesized keys and mouse in an
// offscreen window, over shells with a fake engine.
#include "setup.hpp"

#include <QtQml/qqmlextensionplugin.h>
#include <QtQuickTest/quicktest.h>

Q_IMPORT_QML_PLUGIN(Lina_UiPlugin)
Q_IMPORT_QML_PLUGIN(Lina_ShellPlugin)
Q_IMPORT_QML_PLUGIN(LinaTestPlugin)

QUICK_TEST_MAIN_WITH_SETUP(lina_qml_tests, lina::ui::testing::QmlTestSetup)
