#include "bt_editor/mainwindow.h"
#include "bt_editor/replay_log.h"
#include "bt_editor/utils.h"
#include "bt_editor/sidepanel_monitor.h"

#include <behaviortree_cpp/loggers/groot2_publisher.h>
#include <QApplication>
#include <QComboBox>
#include <QCheckBox>
#include <QFile>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>

#include <algorithm>
#include <atomic>
#include <future>
#include <optional>

namespace
{
std::pair<std::unique_ptr<BT::Groot2Publisher>, unsigned> startPublisher(const BT::Tree& tree)
{
    for (int attempt = 0; attempt < 20; ++attempt)
    {
        const auto port = static_cast<unsigned>(QRandomGenerator::global()->bounded(20000, 60000));
        try
        {
            return {std::make_unique<BT::Groot2Publisher>(tree, port, "127.0.0.1"), port};
        }
        catch (const zmq::error_t& error)
        {
            if (error.num() != EADDRINUSE)
            {
                throw;
            }
        }
    }
    throw std::runtime_error("No free loopback ports for the test publisher");
}
} // namespace

class MonitorTest : public QObject
{
    Q_OBJECT

private slots:
    void liveWorkflow();
    void largeRuntime();
};

void MonitorTest::liveWorkflow()
{
    BT::BehaviorTreeFactory factory;
    std::atomic_int tail_calls = 0;
    factory.registerSimpleAction("TailAction", [&](BT::TreeNode&) {
        ++tail_calls;
        return NodeStatus::SUCCESS;
    });
    factory.registerBehaviorTreeFromText(R"(
<root BTCPP_format="4">
  <BehaviorTree ID="Main">
    <Sequence>
      <SubTree ID="Worker" name="First"/>
      <SubTree ID="Worker" name="Second"/>
      <TailAction name="tail"/>
    </Sequence>
  </BehaviorTree>
  <BehaviorTree ID="Worker">
    <AlwaysSuccess/>
  </BehaviorTree>
</root>)");
    auto tree = factory.createTree("Main");
    tree.rootBlackboard()->set("testNumber", 123);

    auto [publisher, port] = startPublisher(tree);
    publisher->setMaxHeartbeatDelay(std::chrono::seconds(2));

    SidepanelMonitor monitor(nullptr, "127.0.0.1", {}, QString::number(port));
    monitor.show();
    bool connected = false;
    QStringList subtrees;
    std::set<QString> rendered;
    std::optional<NodeStatus> tail_status;
    connect(&monitor, &SidepanelMonitor::connectionUpdate, [&connected](bool state) {
        connected = state;
    });
    connect(&monitor, &SidepanelMonitor::loadBehaviorTree,
            [&subtrees](const AbsBehaviorTree&, const QString& title) {
        subtrees.push_back(title);
    });
    connect(&monitor, &SidepanelMonitor::changeNodeStyle, [&](const QString& name, const auto& changes) {
        rendered.insert(name);
        if (name == "Main")
        {
            for (const auto& [index, status] : changes)
            {
                if (index == 4)
                {
                    tail_status = status;
                }
            }
        }
    });
    QVERIFY(!monitor.needsDisconnect());
    monitor.on_Connect();
    QTRY_VERIFY(connected);
    QVERIFY(monitor.needsDisconnect());
    QCOMPARE(subtrees, QStringList({"Main", "First", "Second"}));
    QTRY_COMPARE(rendered.size(), 3u);
    QVERIFY(tail_status.has_value());

    auto* board = monitor.findChild<QTreeWidget*>("monitorBlackboardValues");
    QVERIFY(board);
    QTRY_COMPARE(board->topLevelItemCount(), 1);
    auto* main = board->topLevelItem(0);
    QCOMPARE(main->text(0), QString("Main"));
    QCOMPARE(main->childCount(), 1);
    QCOMPARE(main->child(0)->text(0), QString("testNumber"));
    QCOMPARE(main->child(0)->text(1), QString("123"));

    auto* tools = monitor.findChild<QTabWidget*>("monitorTools");
    auto* nodes = monitor.findChild<QComboBox*>("monitorNode");
    auto* hooks = monitor.findChild<QTreeWidget*>("monitorHooks");
    auto* once = monitor.findChild<QCheckBox*>("monitorHookOnce");
    auto* set = monitor.findChild<QPushButton*>("monitorSetHook");
    auto* result = monitor.findChild<QComboBox*>("monitorHookResult");
    auto* resume = monitor.findChild<QPushButton*>("monitorResume");
    auto* mode = monitor.findChild<QComboBox*>("monitorHookMode");
    auto* position = monitor.findChild<QComboBox*>("monitorHookPosition");
    auto* record = monitor.findChild<QPushButton*>("monitorRecord");
    auto* message = monitor.findChild<QLabel*>("monitorActivity");

    tools->setCurrentIndex(1);
    const auto tail = tree.subtrees.front()->nodes.back()->UID();
    nodes->setCurrentIndex(nodes->findData(tail));
    QVERIFY(nodes->currentIndex() >= 0);
    QTest::mouseClick(set, Qt::LeftButton);
    QTRY_COMPARE(hooks->topLevelItemCount(), 1);

    auto tick = std::async(std::launch::async, [&tree] { return tree.tickOnce(); });
    QTRY_VERIFY(hooks->topLevelItem(0)->text(1).contains("Paused"));
    result->setCurrentIndex(result->findData(QString("FAILURE")));
    QTest::mouseClick(resume, Qt::LeftButton);
    QTRY_VERIFY(tick.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready);
    QCOMPARE(tick.get(), NodeStatus::FAILURE);
    QTRY_VERIFY(tail_status == NodeStatus::FAILURE);
    auto* history = monitor.findChild<QTreeWidget*>("monitorStatusHistory");
    QVERIFY(history);
    QTRY_VERIFY(history->topLevelItemCount() > 0);
    QVERIFY(!history->findItems("Main / tail", Qt::MatchStartsWith, 1).empty());

    // A one-shot pre-tick replacement returns its dummy result before the original action.
    auto* remove = monitor.findChild<QPushButton*>("monitorRemoveHook");
    QTest::mouseClick(remove, Qt::LeftButton);
    QTRY_COMPARE(hooks->topLevelItemCount(), 0);
    mode->setCurrentIndex(1);
    result->setCurrentIndex(result->findData(QString("SUCCESS")));
    once->setChecked(true);
    QTest::mouseClick(set, Qt::LeftButton);
    QTRY_COMPARE(hooks->topLevelItemCount(), 1);
    QCOMPARE(tree.tickOnce(), NodeStatus::SUCCESS);
    QCOMPARE(tail_calls.load(), 0);
    QTRY_COMPARE(hooks->topLevelItemCount(), 0);
    QCOMPARE(tree.tickOnce(), NodeStatus::SUCCESS);
    QCOMPARE(tail_calls.load(), 1);

    // A post-tick override changes the reported result after running the original action.
    position->setCurrentIndex(1);
    once->setChecked(false);
    result->setCurrentIndex(result->findData(QString("FAILURE")));
    QTest::mouseClick(set, Qt::LeftButton);
    QTRY_COMPARE(hooks->topLevelItemCount(), 1);

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto log_path = directory.filePath("execution.btlog");
    QTimer dialog_driver;
    connect(&dialog_driver, &QTimer::timeout, &monitor, [&] {
        if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
        {
            auto* filename = dialog->findChild<QLineEdit*>("fileNameEdit");
            if (filename)
            {
                filename->setText(log_path);
                QMetaObject::invokeMethod(dialog, "accept");
                dialog_driver.stop();
            }
        }
    });
    QTimer::singleShot(3000, &dialog_driver, [] {
        if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
        {
            dialog->reject();
        }
    });
    dialog_driver.start(20);
    QTest::mouseClick(record, Qt::LeftButton);
    QTRY_COMPARE(message->text(), QString("Recording transitions…"));

    QCOMPARE(tree.tickOnce(), NodeStatus::FAILURE);
    QCOMPARE(tail_calls.load(), 2);
    QTest::mouseClick(record, Qt::LeftButton);
    QTRY_VERIFY(QFile::exists(log_path));
    QFile file(log_path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto log = Replay::read(file.readAll());
    QVERIFY(log.epochUsec > 0);
    QVERIFY(!log.transitions.empty());
    QCOMPARE(log.subtrees.size(), 3u);
    QVERIFY(std::any_of(log.transitions.begin(), log.transitions.end(), [&](const auto& change) {
        return log.nodes.at(change.node).uid == tail && change.status == NodeStatus::FAILURE;
    }));

    // Disconnect removes this client's hooks. The next tick executes normally.
    monitor.on_Connect();
    QTRY_VERIFY(!connected);
    QVERIFY(!monitor.needsDisconnect());
    QCOMPARE(tree.tickOnce(), NodeStatus::SUCCESS);
    QCOMPARE(tail_calls.load(), 3);

    monitor.on_Connect();
    QTRY_VERIFY(connected);
    publisher.reset();
    QTRY_VERIFY(!connected);
    QVERIFY(!monitor.needsDisconnect());

    auto replacement = factory.createTreeFromText(R"(
        <root BTCPP_format="4">
          <BehaviorTree ID="Replacement"><AlwaysSuccess/></BehaviorTree>
        </root>)");
    auto replacement_publisher = std::make_unique<BT::Groot2Publisher>(replacement, port, "127.0.0.1");
    subtrees.clear();
    rendered.clear();
    monitor.on_Connect();
    QTRY_VERIFY(connected);
    QCOMPARE(subtrees, QStringList({"Replacement"}));
    QTRY_VERIFY(rendered.count("Replacement") != 0);
    QCOMPARE(replacement.tickOnce(), NodeStatus::SUCCESS);
    monitor.clear();
    QTRY_VERIFY(!connected);
}

void MonitorTest::largeRuntime()
{
    constexpr int leaves = 1024;
    std::string source = R"(<root BTCPP_format="4"><BehaviorTree ID="Large"><Sequence>)";
    for (int index = 0; index < leaves; ++index)
    {
        source += "<AlwaysSuccess name=\"Leaf" + std::to_string(index) + "\"/>";
    }
    source += "</Sequence></BehaviorTree></root>";
    BT::BehaviorTreeFactory factory;
    auto tree = factory.createTreeFromText(source);
    auto [publisher, port] = startPublisher(tree);

    MainWindow window(GraphicMode::MONITOR, "127.0.0.1", {}, QString::number(port));
    auto* monitor = window.findChild<SidepanelMonitor*>();
    QVERIFY(monitor);
    monitor->on_Connect();
    QTRY_VERIFY(window.getTabByName("Large"));
    auto* scene = window.getTabByName("Large")->scene();
    QCOMPARE(scene->nodes().size(), size_t(leaves + 2));
    auto rendered = BuildTreeFromScene(scene);
    const auto* last = rendered.findFirstNode("Leaf1023");
    QVERIFY(last && last->graphic_node);
    const auto* model = last->graphic_node->nodeDataModel();
    const auto idle = model->nodeStyle().NormalBoundaryColor;
    QCOMPARE(tree.tickOnce(), NodeStatus::SUCCESS);
    QTRY_VERIFY(model->nodeStyle().NormalBoundaryColor != idle);
    monitor->clear();
    QTRY_VERIFY(!monitor->needsDisconnect());
}

QTEST_MAIN(MonitorTest)
#include "monitor_test.moc"
