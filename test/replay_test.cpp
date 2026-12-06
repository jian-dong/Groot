#include "groot_test_base.h"
#include "bt_editor/sidepanel_replay.h"

#include <behaviortree_cpp/loggers/bt_file_logger_v2.h>
#include <behaviortree_cpp/loggers/bt_sqlite_logger.h>
#include <QBuffer>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QtEndian>

namespace
{

const char* RuntimeXml = R"(
<root BTCPP_format="4">
  <BehaviorTree ID="Main">
    <Sequence _uid="1">
      <AlwaysSuccess name="Alpha" _uid="2"/>
      <AlwaysFailure name="Beta" _uid="3"/>
    </Sequence>
  </BehaviorTree>
</root>)";

void appendTransition(QByteArray& content, quint64 usec, quint16 uid, NodeStatus status)
{
    char record[Replay::V4TransitionBytes]{};
    qToLittleEndian<quint32>(usec, record);
    qToLittleEndian<quint16>(usec >> 32, record + 4);
    qToLittleEndian(uid, record + 6);
    record[8] = static_cast<char>(status);
    content.append(record, sizeof(record));
}

QByteArray testLog()
{
    auto content = Replay::fileHeader(RuntimeXml, 10000000);
    appendTransition(content, 0, 2, NodeStatus::RUNNING);
    appendTransition(content, 100000, 3, NodeStatus::SKIPPED);
    appendTransition(content, 500000, 2, NodeStatus::SUCCESS);
    appendTransition(content, 800000, 3, NodeStatus::FAILURE);
    appendTransition(content, 1000000, 2, NodeStatus::IDLE);
    return content;
}

} // namespace

class ReplayTest : public GrootTestBase
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void basicLoad();
    void loadFromFileDialog();
    void playbackAndProfile();
    void filteredExportAndTimelineWindow();
    void actualFileLogger();
    void actualSqliteLogger();
    void incompleteTransitionPreservesLog();
    void largeReplay();
};


void ReplayTest::initTestCase()
{
    main_win = new MainWindow(GraphicMode::REPLAY, nullptr);
    main_win->resize(1200, 800);
    main_win->show();
}

void ReplayTest::cleanupTestCase()
{
    QApplication::processEvents();
    sleepAndRefresh( 1000 );
    main_win->on_actionClear_triggered();
    main_win->close();
    delete main_win;
}

void ReplayTest::basicLoad()
{
    auto sidepanel_replay = main_win->findChild<SidepanelReplay*>("SidepanelReplay");
    QVERIFY2( sidepanel_replay, "Can't get pointer to SidepanelReplay" );

    QByteArray log = readFile("://crossdoor_trace.fbl");
    QString error;
    QVERIFY2(sidepanel_replay->loadLog(log, &error), qPrintable(error));

    QCOMPARE( sidepanel_replay->transitionsCount(), size_t(27) );
}

void ReplayTest::loadFromFileDialog()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("async.btlog");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const auto bytes = testLog();
    QCOMPARE(file.write(bytes), static_cast<qint64>(bytes.size()));
    file.close();

    auto* panel = main_win->findChild<SidepanelReplay*>();
    QVERIFY(panel);
    QSignalSpy opened(panel, &SidepanelReplay::logAboutToLoad);
    QTimer driver;
    connect(&driver, &QTimer::timeout, &driver, [&] {
        if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
        {
            auto* filename = dialog->findChild<QLineEdit*>("fileNameEdit");
            if (filename)
            {
                filename->setText(path);
                QMetaObject::invokeMethod(dialog, "accept");
                driver.stop();
            }
        }
    });
    QTimer::singleShot(3000, &driver, [] {
        if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
        {
            dialog->reject();
        }
    });
    driver.start(25);
    panel->on_LoadLog();
    QCOMPARE(opened.count(), 0);
    QTRY_COMPARE(opened.count(), 1);
    QCOMPARE(panel->transitionsCount(), size_t(5));
}

void ReplayTest::playbackAndProfile()
{
    auto* panel = main_win->findChild<SidepanelReplay*>();
    QVERIFY(panel);
    QString error;
    QVERIFY2(panel->loadLog(testLog(), &error), qPrintable(error));
    QCOMPARE(panel->transitionsCount(), size_t(5));

    const auto log = Replay::read(testLog());
    QCOMPARE(log.transitions[1].status, NodeStatus::SKIPPED);
    QCOMPARE(log.transitions[2].previous, NodeStatus::RUNNING);
    QCOMPARE(log.nodes[log.transitions[0].node].instanceName, QString("Alpha"));

    auto* filter = panel->findChild<QLineEdit*>("lineEditFilter");
    auto* from = panel->findChild<QDoubleSpinBox*>("timeFrom");
    auto* through = panel->findChild<QDoubleSpinBox*>("timeThrough");
    auto* table = panel->findChild<QTableView*>("tableView");
    auto* profile = panel->findChild<QPushButton*>("profileButton");
    auto* speed = panel->findChild<QComboBox*>("playSpeed");
    auto* play = panel->findChild<QPushButton*>("pushButtonPlay");
    auto* timeline = panel->findChild<QSlider*>("timeSlider");
    QVERIFY(filter && from && through && table && profile && speed && play && timeline);
    QCOMPARE(table->model()->rowCount(), 5);
    QCOMPARE(table->model()->index(1, 3).data().toString(), QString("SKIPPED"));

    auto tree = getAbstractTree("Main");
    const auto* beta = tree.findFirstNode("Beta");
    QVERIFY(beta && beta->graphic_node);
    auto* betaModel = beta->graphic_node->nodeDataModel();
    const auto idleColor = betaModel->nodeStyle().NormalBoundaryColor;
    timeline->setValue(3);
    QVERIFY(betaModel->nodeStyle().NormalBoundaryColor != idleColor);
    timeline->setValue(0);
    QCOMPARE(betaModel->nodeStyle().NormalBoundaryColor, idleColor);

    filter->setText("alPHA");
    QCOMPARE(table->model()->rowCount(), 3);
    from->setValue(0.25);
    through->setValue(0.75);
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(table->model()->index(0, 3).data().toString(), QString("SUCCESS"));

    int rows = -1;
    double runningTime = -1;
    int successes = -1;
    QTimer::singleShot(0, [&] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
        {
            if (const auto* details = dialog->findChild<QTableView*>())
            {
                rows = details->model()->rowCount();
                runningTime = details->model()->index(0, 3).data().toDouble();
                successes = details->model()->index(0, 7).data().toInt();
            }
            dialog->accept();
        }
    });
    QTest::mouseClick(profile, Qt::LeftButton);
    QCOMPARE(rows, 1);
    QCOMPARE(runningTime, 250.0);
    QCOMPARE(successes, 1);

    speed->setCurrentIndex(speed->findData(8.0));
    QTest::mouseClick(play, Qt::LeftButton);
    QVERIFY(play->isChecked());
    QTRY_VERIFY_WITH_TIMEOUT(!play->isChecked(), 800);
    QCOMPARE(timeline->value(), 4);
    filter->clear();

    const auto stats = Replay::profile(log, 0, 1000000);
    const auto& alpha = stats[log.transitions[0].node];
    QCOMPARE(alpha.runningUsec, qint64(500000));
    QCOMPARE(alpha.statusCounts[static_cast<size_t>(NodeStatus::IDLE)], 1);
    QCOMPARE(alpha.statusCounts[static_cast<size_t>(NodeStatus::RUNNING)], 1);
    QCOMPARE(alpha.statusCounts[static_cast<size_t>(NodeStatus::SUCCESS)], 1);
}

void ReplayTest::filteredExportAndTimelineWindow()
{
    auto* panel = main_win->findChild<SidepanelReplay*>();
    QVERIFY(panel);
    QString error;
    QVERIFY2(panel->loadLog(testLog(), &error), qPrintable(error));
    auto* include = panel->findChild<QLineEdit*>("lineEditFilter");
    auto* exclude = panel->findChild<QLineEdit*>("lineEditExclude");
    auto* from = panel->findChild<QDoubleSpinBox*>("timeFrom");
    auto* through = panel->findChild<QDoubleSpinBox*>("timeThrough");
    auto* table = panel->findChild<QTableView*>("tableView");
    auto* range = panel->findChild<QPushButton*>("timelineRangeButton");
    auto* full = panel->findChild<QPushButton*>("timelineResetButton");
    auto* zoomIn = panel->findChild<QToolButton*>("timelineZoomIn");
    auto* zoomOut = panel->findChild<QToolButton*>("timelineZoomOut");
    auto* timeline = panel->findChild<QSlider*>("timeSlider");
    auto* spin = panel->findChild<QSpinBox*>("spinBox");
    auto* speed = panel->findChild<QComboBox*>("playSpeed");
    auto* play = panel->findChild<QPushButton*>("pushButtonPlay");
    auto* exportButton = panel->findChild<QPushButton*>("exportButton");
    QVERIFY(include && exclude && from && through && table && range && full && zoomIn && zoomOut &&
            timeline && spin && speed && play && exportButton);

    exclude->setText("bETA");
    QCOMPARE(table->model()->rowCount(), 3);
    include->setText("Always");
    from->setValue(0.25);
    through->setValue(0.75);
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(table->model()->index(0, 1).data().toString(), QString("Alpha"));

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("filtered.json");
    QTimer driver;
    connect(&driver, &QTimer::timeout, &driver, [&] {
        if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
        {
            if (auto* filename = dialog->findChild<QLineEdit*>("fileNameEdit"))
            {
                filename->setText(path);
                QMetaObject::invokeMethod(dialog, "accept");
                driver.stop();
            }
        }
    });
    QTimer::singleShot(3000, &driver, [] {
        if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
        {
            dialog->reject();
        }
    });
    driver.start(25);
    QTest::mouseClick(exportButton, Qt::LeftButton);
    driver.stop();

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto query = QJsonDocument::fromJson(file.readAll()).object();
    QCOMPARE(query.value("schema").toString(), QString("bt-workbench.transition-query/1"));
    QCOMPARE(query.value("recording_epoch_usec").toInteger(), qint64(10000000));
    QCOMPARE(query.value("transition_count").toInt(), 1);
    const auto transitions = query.value("transitions").toArray();
    QCOMPARE(transitions.size(), 1);
    const auto transition = transitions.at(0).toObject();
    QCOMPARE(transition.value("node_name").toString(), QString("Alpha"));
    QCOMPARE(transition.value("tree_instance").toString(), QString("Main"));
    QCOMPARE(transition.value("uid").toInt(), 2);
    QCOMPARE(transition.value("time_usec").toInteger(), qint64(500000));
    QCOMPARE(transition.value("previous").toString(), QString("RUNNING"));
    QCOMPARE(transition.value("status").toString(), QString("SUCCESS"));

    auto log = Replay::read(testLog());
    log.annotations.emplace(2, QStringLiteral("Line 1\nLine 2"));
    QBuffer annotated;
    QVERIFY(annotated.open(QIODevice::WriteOnly));
    QVERIFY(Replay::writeQueryJson(annotated, log, {2}));
    const auto annotatedRows = QJsonDocument::fromJson(annotated.data()).object().value("transitions").toArray();
    QCOMPARE(annotatedRows.size(), 1);
    QCOMPARE(annotatedRows.at(0).toObject().value("annotation").toString(), QString("Line 1\nLine 2"));

    QTimer::singleShot(0, [&] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
        {
            auto* start = dialog->findChild<QDoubleSpinBox*>("timelineFrom");
            auto* end = dialog->findChild<QDoubleSpinBox*>("timelineThrough");
            auto* controls = dialog->findChild<QDialogButtonBox*>();
            if (start && end && controls)
            {
                start->setValue(0.05);
                end->setValue(0.85);
                controls->button(QDialogButtonBox::Ok)->click();
            }
            else
            {
                dialog->reject();
            }
        }
    });
    QTest::mouseClick(range, Qt::LeftButton);
    QCOMPARE(timeline->minimum(), 1);
    QCOMPARE(timeline->maximum(), 3);
    QCOMPARE(timeline->value(), 1);
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(from->value(), 0.25);
    QCOMPARE(through->value(), 0.75);

    speed->setCurrentIndex(speed->findData(8.0));
    QTest::mouseClick(play, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(!play->isChecked(), 800);
    QCOMPARE(timeline->value(), 3);
    QTest::mouseClick(play, Qt::LeftButton);
    QCOMPARE(timeline->value(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(!play->isChecked(), 800);
    QCOMPARE(timeline->value(), 3);

    spin->setValue(4);
    QCOMPARE(timeline->maximum(), 4);
    QCOMPARE(timeline->value(), 4);
    QTest::mouseClick(full, Qt::LeftButton);
    QCOMPARE(timeline->minimum(), 0);
    QCOMPARE(timeline->maximum(), 4);
    QCOMPARE(table->model()->rowCount(), 1);

    spin->setValue(2);
    QTest::mouseClick(zoomIn, Qt::LeftButton);
    QCOMPARE(timeline->minimum(), 2);
    QCOMPARE(timeline->maximum(), 2);
    QTest::mouseClick(zoomOut, Qt::LeftButton);
    QCOMPARE(timeline->minimum(), 0);
    QCOMPARE(timeline->maximum(), 4);
    exclude->clear();
    include->clear();
}

void ReplayTest::actualFileLogger()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("execution.btlog");
    BT::BehaviorTreeFactory factory;
    auto tree = factory.createTreeFromText(R"(
      <root BTCPP_format="4" main_tree_to_execute="Main">
        <BehaviorTree ID="Main">
          <Sequence>
            <SubTree ID="Branch" name="First"/>
            <SubTree ID="Branch" name="Second"/>
          </Sequence>
        </BehaviorTree>
        <BehaviorTree ID="Branch">
          <AlwaysSuccess name="Complete"/>
        </BehaviorTree>
      </root>)");
    {
        BT::FileLogger2 logger(tree, std::filesystem::u8path(path.toUtf8().constData()));
        QCOMPARE(tree.tickExactlyOnce(), NodeStatus::SUCCESS);
    }

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto content = file.readAll();
    const auto log = Replay::read(content);
    QCOMPARE(log.subtrees.size(), size_t(3));
    QVERIFY(log.subtrees[1].name != log.subtrees[2].name);
    QCOMPARE(log.nodes.size(), size_t(5));
    bool hasFirstSuccess = false;
    bool hasSecondSuccess = false;
    for (const auto& event : log.transitions)
    {
        const auto& node = log.nodes[event.node];
        if (node.instanceName == "Complete" && event.status == NodeStatus::SUCCESS)
        {
            hasFirstSuccess |= node.subtree == 1;
            hasSecondSuccess |= node.subtree == 2;
        }
    }
    QVERIFY(hasFirstSuccess);
    QVERIFY(hasSecondSuccess);

    auto* panel = main_win->findChild<SidepanelReplay*>();
    QVERIFY(panel);
    QString error;
    QVERIFY2(panel->openLogFile(path, &error), qPrintable(error));
    QCOMPARE(panel->transitionsCount(), log.transitions.size());
    auto* tabs = main_win->findChild<QTabWidget*>("tabWidget");
    QVERIFY(tabs);
    QCOMPARE(tabs->count(), 3);
    QCOMPARE(tabs->tabText(1), log.subtrees[1].name);
    auto* table = panel->findChild<QTableView*>("tableView");
    QVERIFY(table);
    for (int row = 0; row < table->model()->rowCount(); ++row)
    {
        const auto index = table->model()->index(row, 1);
        if (index.data(Qt::ToolTipRole).toString().contains(log.subtrees[2].name + " / Complete"))
        {
            table->setCurrentIndex(index);
            break;
        }
    }
    QCOMPARE(tabs->tabText(tabs->currentIndex()), log.subtrees[2].name);
}

void ReplayTest::actualSqliteLogger()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("execution.btdb");
    BT::BehaviorTreeFactory factory;
    for (bool append : {false, true})
    {
        auto tree = factory.createTreeFromText(R"(
          <root BTCPP_format="4">
            <BehaviorTree ID="Main">
              <AlwaysSuccess name="Complete"/>
            </BehaviorTree>
          </root>)");
        BT::SqliteLogger logger(tree, std::filesystem::u8path(path.toUtf8().constData()), append);
        logger.execSqlStatement("PRAGMA busy_timeout=1000");
        logger.setAdditionalCallback([append](BT::Duration, const BT::TreeNode&, NodeStatus, NodeStatus) {
            return append ? "Second recording" : "First recording";
        });
        QCOMPARE(tree.tickExactlyOnce(), NodeStatus::SUCCESS);
        const auto id = Replay::databaseSessions(path).front().id;
        QTRY_VERIFY_WITH_TIMEOUT(!Replay::readDatabase(path, id).transitions.empty(), 1000);
    }

    const auto sessions = Replay::databaseSessions(path);
    QCOMPARE(sessions.size(), size_t(2));
    const auto recent = Replay::readDatabase(path, sessions.front().id);
    const auto older = Replay::readDatabase(path, sessions.back().id);
    QCOMPARE(recent.annotations.at(0), QString("Second recording"));
    QCOMPARE(older.annotations.at(0), QString("First recording"));
    QCOMPARE(recent.nodes.front().instanceName, QString("Complete"));
    QCOMPARE(recent.transitions.front().timeUsec, qint64(0));
    QCOMPARE(recent.transitions.front().status, NodeStatus::SUCCESS);

    auto* panel = main_win->findChild<SidepanelReplay*>();
    auto* table = panel ? panel->findChild<QTableView*>("tableView") : nullptr;
    QVERIFY(table);
    QSignalSpy opened(panel, &SidepanelReplay::logAboutToLoad);
    QTimer driver;
    QElapsedTimer dialogClock;
    bool cancel = false;
    dialogClock.start();
    connect(&driver, &QTimer::timeout, &driver, [&] {
        auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!modal)
        {
            return;
        }
        if (dialogClock.elapsed() > 2000)
        {
            modal->reject();
        }
        else if (auto* picker = qobject_cast<QInputDialog*>(modal))
        {
            if (cancel)
            {
                picker->reject();
                return;
            }
            auto* options = picker->findChild<QComboBox*>();
            if (options && options->count() == 2)
            {
                options->setCurrentIndex(1);
                picker->accept();
            }
        }
    });
    driver.start(25);
    QString error;
    const auto success = panel->openLogFile(path, &error);
    driver.stop();
    QVERIFY2(success, qPrintable(error));
    QCOMPARE(opened.count(), 1);
    QCOMPARE(panel->transitionsCount(), older.transitions.size());
    QVERIFY(table->model()->index(0, 1).data(Qt::ToolTipRole).toString().contains("First recording"));

    cancel = true;
    dialogClock.restart();
    driver.start(25);
    const auto cancelled = !panel->openLogFile(path, &error);
    driver.stop();
    QVERIFY(cancelled);
    QVERIFY(error.isEmpty());
    QCOMPARE(opened.count(), 1);
}

void ReplayTest::incompleteTransitionPreservesLog()
{
    auto* panel = main_win->findChild<SidepanelReplay*>();
    QVERIFY(panel);
    QString error;
    QVERIFY2(panel->loadLog(testLog(), &error), qPrintable(error));
    QCOMPARE(panel->transitionsCount(), size_t(5));
    auto legacy = readFile("://crossdoor_trace.fbl");
    legacy.chop(1);
    QVERIFY(!panel->loadLog(legacy, &error));
    QVERIFY(!error.isEmpty());
    auto modern = testLog();
    modern.chop(1);
    QVERIFY(!panel->loadLog(modern, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(panel->transitionsCount(), size_t(5));
    panel->clear();
    QCOMPARE(panel->transitionsCount(), size_t(0));
}

void ReplayTest::largeReplay()
{
    constexpr int NodeCount = 1024;
    constexpr int RepeatCount = 256;
    constexpr int EventCount = NodeCount * RepeatCount;
    QByteArray xml("<root BTCPP_format=\"4\"><BehaviorTree ID=\"Large\"><Sequence _uid=\"1\">");
    for (int i = 0; i < NodeCount; ++i)
    {
        xml += "<AlwaysSuccess name=\"node_" + QByteArray::number(i) + "\" _uid=\""
            + QByteArray::number(i + 2) + "\"/>";
    }
    xml += "</Sequence></BehaviorTree></root>";
    auto content = Replay::fileHeader(xml, 10000000);
    content.reserve(content.size() + EventCount * Replay::V4TransitionBytes);
    for (int i = 0; i < EventCount; ++i)
    {
        const int run = i / NodeCount;
        // Wrap past 32-bit microseconds to exercise all six timestamp bytes.
        appendTransition(content, quint64(i) * 20000, i % NodeCount + 2,
                         run % 2 == 0 ? NodeStatus::RUNNING : NodeStatus::SUCCESS);
    }

    auto* panel = main_win->findChild<SidepanelReplay*>();
    QVERIFY(panel);
    auto* filter = panel->findChild<QLineEdit*>("lineEditFilter");
    auto* table = panel->findChild<QTableView*>("tableView");
    auto* timeline = panel->findChild<QSlider*>("timeSlider");
    QVERIFY(filter && table && timeline);
    QElapsedTimer timer;
    timer.start();
    QString error;
    QVERIFY2(panel->loadLog(content, &error), qPrintable(error));
    QCOMPARE(panel->transitionsCount(), size_t(EventCount));
    QCOMPARE(table->model()->rowCount(), EventCount);
    const auto loadMs = timer.restart();

    timeline->setValue(EventCount - 1);
    QCOMPARE(table->currentIndex().row(), EventCount - 1);
    QCOMPARE(table->model()->index(EventCount - 1, 0).data().toString(), QString("5242.860000"));
    timeline->setValue(EventCount / 3);
    QCOMPARE(table->currentIndex().row(), EventCount / 3);
    const auto seekMs = timer.restart();

    filter->setText("node_1023");
    QCOMPARE(table->model()->rowCount(), RepeatCount);
    const auto filterMs = timer.elapsed();
    qInfo().nospace() << "Replay " << NodeCount << " nodes / " << EventCount << " events: "
        << loadMs << " ms load, " << seekMs << " ms two seeks, " << filterMs << " ms name filter";
}

QTEST_MAIN(ReplayTest)

#include "replay_test.moc"
