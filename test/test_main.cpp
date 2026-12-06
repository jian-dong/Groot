#include <gtest/gtest.h>

#include <QApplication>
#include <QSettings>
#include <QTemporaryDir>
#include <cstdlib>

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  app.setOrganizationName("BehaviorTreeWorkbench");
  app.setApplicationName("WorkbenchTests");

  QTemporaryDir settings;
  if (!settings.isValid()) {
    qCritical("Could not create the test settings directory: %s",
              qPrintable(settings.errorString()));
    return EXIT_FAILURE;
  }
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                     settings.path());
  return RUN_ALL_TESTS();
}
