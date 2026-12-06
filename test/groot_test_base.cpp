#include "groot_test_base.h"

#include <QAbstractButton>
#include <QDialog>
#include <QFile>
#include <QKeyEvent>
#include <QTest>
#include <QTimer>

QByteArray GrootTestBase::readFile(const char *name) {
  QString fileName(name);
  QFile file(fileName);
  if (!file.open(QIODevice::ReadOnly)) {
    ADD_FAILURE() << "Could not read " << name;
    return {};
  }
  return file.readAll();
}

void GrootTestBase::sleepAndRefresh(int ms) {
  QApplication::processEvents();
  QTest::qSleep(ms);
  QApplication::processEvents();
}

void GrootTestBase::testMouseEvent(QGraphicsView *view, QEvent::Type type,
                                   QPoint pos, Qt::MouseButton button,
                                   Qt::KeyboardModifier modifier) {
  auto event = new QMouseEvent(type, pos, view->viewport()->mapToGlobal(pos),
                               button, button, modifier);

  QApplication::postEvent(view->viewport(), event);
  QApplication::processEvents();
}

void GrootTestBase::testDragObject(QGraphicsView *view,
                                   const QPoint &screen_pos,
                                   const QPoint &pos_offset) {
  testMouseEvent(view, QEvent::MouseButtonPress, screen_pos, Qt::LeftButton);
  testMouseEvent(view, QEvent::MouseMove, screen_pos + pos_offset,
                 Qt::LeftButton);
  testMouseEvent(view, QEvent::MouseButtonRelease, screen_pos + pos_offset,
                 Qt::LeftButton);
}

AbsBehaviorTree GrootTestBase::getAbstractTree(const QString &name) {
  if (name.isEmpty())
    return BuildTreeFromScene(main_win->currentTabInfo()->scene());
  else
    return BuildTreeFromScene(main_win->getTabByName(name)->scene());
}

void GrootTestBase::testMessageBox(
    int delay_ms, TestLocation location, std::function<void()> callable_action,
    QMessageBox::StandardButton button_to_press) {
  QTimer timer;
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &timer, [&] {
    auto *widget = QApplication::activeModalWidget();
    auto *message_box = qobject_cast<QMessageBox *>(widget);
    if (!message_box) {
      ADD_FAILURE_AT(location.file, location.line) << "Expected a QMessageBox";
      if (auto *dialog = qobject_cast<QDialog *>(widget)) {
        dialog->reject();
      }
      return;
    }
    if (button_to_press == QMessageBox::Default ||
        button_to_press == QMessageBox::NoButton) {
      QTest::keyClick(message_box, Qt::Key_Enter);
    } else if (auto *button = message_box->button(button_to_press)) {
      button->click();
    } else {
      ADD_FAILURE_AT(location.file, location.line)
          << "Expected a dialog button";
      message_box->reject();
    }
  });
  timer.start(delay_ms);
  callable_action();
  if (timer.isActive()) {
    ADD_FAILURE_AT(location.file, location.line) << "Expected a modal dialog";
  }
}
