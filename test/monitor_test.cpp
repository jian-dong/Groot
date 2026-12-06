#include <behaviortree_cpp/json_export.h>
#include <behaviortree_cpp/loggers/groot2_publisher.h>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSignalBlocker>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>
#include <algorithm>
#include <atomic>
#include <future>
#include <optional>
#include <thread>
#include <utility>

#include "bt_editor/mainwindow.h"
#include "bt_editor/replay_log.h"
#include "bt_editor/sidepanel_monitor.h"
#include "bt_editor/utils.h"

struct MonitorTestPoint {
  int x;
  int y;
};

BT_JSON_CONVERTER(MonitorTestPoint, point) {
  add_field("x", &point.x);
  add_field("y", &point.y);
}

namespace {
class ReplacementStatefulAction : public BT::StatefulActionNode {
 public:
  ReplacementStatefulAction(const std::string& name,
                            const BT::NodeConfig& config, int* calls)
      : StatefulActionNode(name, config), _calls(calls) {}

  static BT::PortsList providedPorts() { return {}; }
  NodeStatus onStart() override {
    ++*_calls;
    return NodeStatus::SUCCESS;
  }
  NodeStatus onRunning() override { return NodeStatus::SUCCESS; }
  void onHalted() override {}

 private:
  int* _calls;
};

struct ThreadedProbe {
  std::atomic_int calls = 0;
  std::atomic_int cancellations = 0;
  std::atomic_bool hold = false;
};

class ReplacementThreadedAction : public BT::ThreadedAction {
 public:
  ReplacementThreadedAction(const std::string& name,
                            const BT::NodeConfig& config, ThreadedProbe* probe)
      : ThreadedAction(name, config), _probe(probe) {}

  static BT::PortsList providedPorts() { return {BT::OutputPort<int>("calls")}; }
  NodeStatus tick() override {
    const auto calls = ++_probe->calls;
    while (_probe->hold && !isHaltRequested()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (isHaltRequested()) {
      ++_probe->cancellations;
    } else {
      setOutput("calls", calls);
    }
    return NodeStatus::SUCCESS;
  }

 private:
  ThreadedProbe* _probe;
};

class ReplacementCoroutine : public BT::CoroActionNode {
 public:
  ReplacementCoroutine(const std::string& name, const BT::NodeConfig& config,
                       int* calls)
      : CoroActionNode(name, config), _calls(calls) {}

  static BT::PortsList providedPorts() { return {}; }

  NodeStatus tick() override {
    ++*_calls;
    setStatusRunningAndYield();
    return NodeStatus::SUCCESS;
  }

 private:
  int* _calls;
};

std::pair<std::unique_ptr<BT::Groot2Publisher>, unsigned> startPublisher(
    const BT::Tree& tree) {
  for (int attempt = 0; attempt < 20; ++attempt) {
    const auto port = static_cast<unsigned>(
        QRandomGenerator::global()->bounded(20000, 60000));
    try {
      return {std::make_unique<BT::Groot2Publisher>(tree, port, "127.0.0.1"),
              port};
    } catch (const zmq::error_t& error) {
      if (error.num() != EADDRINUSE) {
        throw;
      }
    }
  }
  throw std::runtime_error("No free loopback ports for the test publisher");
}

void chooseFile(QPushButton* button, const QString& path) {
  QTimer driver;
  QObject::connect(&driver, &QTimer::timeout, &driver, [&] {
    if (auto* dialog =
            qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
      if (auto* filename = dialog->findChild<QLineEdit*>("fileNameEdit")) {
        filename->setText(path);
        QMetaObject::invokeMethod(dialog, "accept");
        driver.stop();
      }
    }
  });
  QTimer::singleShot(3000, &driver, [] {
    if (auto* dialog =
            qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
      dialog->reject();
    }
  });
  driver.start(20);
  QTest::mouseClick(button, Qt::LeftButton);
}
}  // namespace

class MonitorTest : public QObject {
  Q_OBJECT

 private slots:
  void liveWorkflow();
  void rejectsUnsupportedPublisher_data();
  void rejectsUnsupportedPublisher();
  void hookConfigurationRoundTrip();
  void structuredBlackboard();
  void nodeReplacement_data();
  void nodeReplacement();
  void dummyStopsRunningBranch_data();
  void dummyStopsRunningBranch();
  void largeRuntime();
};

void MonitorTest::rejectsUnsupportedPublisher_data() {
  QTest::addColumn<int>("protocol");
  QTest::addColumn<QString>("version_attribute");
  QTest::addColumn<QString>("message");
  QTest::newRow("old protocol")
      << 1 << QStringLiteral(" BTCPP_version=\"4.11\"")
      << QStringLiteral("Unsupported Groot2 publisher protocol version");
  QTest::newRow("old version") << int(BT::Monitor::kProtocolID)
                               << QStringLiteral(" BTCPP_version=\"4.7\"")
                               << QStringLiteral("executor reports 4.7");
  QTest::newRow("missing version")
      << int(BT::Monitor::kProtocolID) << QString()
      << QStringLiteral("executor reports no version");
}

void MonitorTest::rejectsUnsupportedPublisher() {
  QFETCH(int, protocol);
  QFETCH(QString, version_attribute);
  QFETCH(QString, message);

  zmq::context_t context(1);
  zmq::socket_t server(context, zmq::socket_type::rep);
  server.set(zmq::sockopt::linger, 0);
  server.bind("tcp://127.0.0.1:*");
  const auto endpoint =
      QString::fromStdString(server.get(zmq::sockopt::last_endpoint));
  SidepanelMonitor monitor(nullptr, "127.0.0.1", endpoint.section(':', -1));
  monitor.set_load_tree_timeout_ms(3000);
  QSignalSpy opened(&monitor, &SidepanelMonitor::loadBehaviorTree);
  monitor.on_Connect();

  zmq::message_t request;
  QTRY_VERIFY(!request.empty() ||
              server.recv(request, zmq::recv_flags::dontwait).has_value());
  QCOMPARE(request.size(), BT::Monitor::RequestHeader::size());
  BT::Monitor::ReplyHeader reply;
  reply.request = BT::Monitor::DeserializeRequestHeader(request.to_string());
  QCOMPARE(reply.request.protocol, BT::Monitor::kProtocolID);
  reply.request.protocol = protocol;
  const auto header = BT::Monitor::SerializeHeader(reply);
  const auto xml = QStringLiteral(
                       "<root BTCPP_format=\"4\"%1><BehaviorTree ID=\"Main\">"
                       "<AlwaysSuccess _uid=\"1\"/></BehaviorTree></root>")
                       .arg(version_attribute)
                       .toStdString();
  QVERIFY(server.send(zmq::buffer(header), zmq::send_flags::sndmore));
  QVERIFY(server.send(zmq::buffer(xml), zmq::send_flags::none));

  QTRY_VERIFY(!monitor.needsDisconnect());
  QCOMPARE(opened.count(), 0);
  auto* activity = monitor.findChild<QLabel*>("monitorActivity");
  QVERIFY(activity);
  QVERIFY2(activity->text().contains(message), qPrintable(activity->text()));
}

void MonitorTest::liveWorkflow() {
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

  SidepanelMonitor monitor(nullptr, "127.0.0.1", QString::number(port));
  monitor.show();
  bool connected = false;
  QStringList subtrees;
  std::set<QString> rendered;
  std::optional<NodeStatus> tail_status;
  connect(&monitor, &SidepanelMonitor::connectionUpdate,
          [&connected](bool state) { connected = state; });
  connect(&monitor, &SidepanelMonitor::loadBehaviorTree,
          [&subtrees](const AbsBehaviorTree&, const QString& title) {
            subtrees.push_back(title);
          });
  connect(&monitor, &SidepanelMonitor::changeNodeStyle,
          [&](const QString& name, const auto& changes) {
            rendered.insert(name);
            if (name == "Main") {
              for (const auto& [index, status] : changes) {
                if (index == 4) {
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
  auto* resume_success =
      monitor.findChild<QPushButton*>("monitorResumeSuccess");
  auto* resume_failure =
      monitor.findChild<QPushButton*>("monitorResumeFailure");
  auto* autozoom = monitor.findChild<QCheckBox*>("monitorBreakpointAutozoom");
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
  QVERIFY(!resume->isEnabled());
  QSignalSpy zoom(&monitor, &SidepanelMonitor::zoomToBreakpoint);
  QSignalSpy focus(&monitor, &SidepanelMonitor::focusRuntimeNode);
  const QSignalBlocker do_not_save_preference(autozoom);
  autozoom->setChecked(true);

  auto tick =
      std::async(std::launch::async, [&tree] { return tree.tickOnce(); });
  QTRY_VERIFY(hooks->topLevelItem(0)->text(1).contains("Paused"));
  QCOMPARE(zoom.count(), 1);
  QCOMPARE(focus.count(), 0);
  QTest::mouseClick(resume_failure, Qt::LeftButton);
  QTRY_VERIFY(tick.wait_for(std::chrono::milliseconds(0)) ==
              std::future_status::ready);
  QCOMPARE(tick.get(), NodeStatus::FAILURE);
  QTRY_VERIFY(!resume->isEnabled());
  QTRY_VERIFY(tail_status == NodeStatus::FAILURE);
  auto* history = monitor.findChild<QTreeWidget*>("monitorStatusHistory");
  QVERIFY(history);
  QTRY_VERIFY(history->topLevelItemCount() > 0);
  QVERIFY(!history->findItems("Main / tail", Qt::MatchStartsWith, 1).empty());

  autozoom->setChecked(false);
  tick = std::async(std::launch::async, [&tree] { return tree.tickOnce(); });
  QTRY_VERIFY(resume->isEnabled());
  QCOMPARE(zoom.count(), 1);
  QCOMPARE(focus.count(), 0);
  QTest::mouseClick(resume_success, Qt::LeftButton);
  QTRY_VERIFY(tick.wait_for(std::chrono::milliseconds(0)) ==
              std::future_status::ready);
  QCOMPARE(tick.get(), NodeStatus::SUCCESS);
  QTRY_VERIFY(!resume->isEnabled());
  QCOMPARE(tail_calls.load(), 0);

  tick = std::async(std::launch::async, [&tree] { return tree.tickOnce(); });
  QTRY_VERIFY(resume->isEnabled());
  QTest::mouseClick(resume, Qt::LeftButton);
  QTRY_VERIFY(tick.wait_for(std::chrono::milliseconds(0)) ==
              std::future_status::ready);
  QCOMPARE(tick.get(), NodeStatus::SUCCESS);
  QTRY_VERIFY(!resume->isEnabled());
  QCOMPARE(tail_calls.exchange(0), 1);

  // A one-shot pre-tick replacement returns its dummy result before the
  // original action.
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

  // A post-tick override changes the reported result after running the original
  // action.
  position->setCurrentIndex(1);
  once->setChecked(false);
  result->setCurrentIndex(result->findData(QString("FAILURE")));
  QTest::mouseClick(set, Qt::LeftButton);
  QTRY_COMPARE(hooks->topLevelItemCount(), 1);

  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const auto log_path = directory.filePath("execution.btlog");
  chooseFile(record, log_path);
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
  QVERIFY(std::any_of(log.transitions.begin(), log.transitions.end(),
                      [&](const auto& change) {
                        return log.nodes.at(change.node).uid == tail &&
                               change.status == NodeStatus::FAILURE;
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
  auto replacement_publisher =
      std::make_unique<BT::Groot2Publisher>(replacement, port, "127.0.0.1");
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

void MonitorTest::hookConfigurationRoundTrip() {
  constexpr auto xml = R"(
<root BTCPP_format="4">
  <BehaviorTree ID="Main"><Sequence><SubTree ID="Worker"/><AlwaysSuccess/></Sequence></BehaviorTree>
  <BehaviorTree ID="Worker"><AlwaysSuccess/></BehaviorTree>
</root>)";
  BT::BehaviorTreeFactory factory;
  factory.registerBehaviorTreeFromText(xml);
  auto tree = factory.createTree("Main");
  auto [publisher, port] = startPublisher(tree);
  SidepanelMonitor monitor(nullptr, "127.0.0.1", QString::number(port));
  monitor.show();
  bool connected = false;
  connect(&monitor, &SidepanelMonitor::connectionUpdate,
          [&connected](bool state) { connected = state; });
  monitor.on_Connect();
  QTRY_VERIFY(connected);

  monitor.findChild<QTabWidget*>("monitorTools")->setCurrentIndex(1);
  auto* nodes = monitor.findChild<QComboBox*>("monitorNode");
  auto* hooks = monitor.findChild<QTreeWidget*>("monitorHooks");
  auto* result = monitor.findChild<QComboBox*>("monitorHookResult");
  auto* save = monitor.findChild<QPushButton*>("monitorSaveHooks");
  auto* load = monitor.findChild<QPushButton*>("monitorLoadHooks");
  auto* message = monitor.findChild<QLabel*>("monitorActivity");
  const int original_uid = tree.subtrees.at(1)->nodes.front()->UID();
  nodes->setCurrentIndex(nodes->findData(original_uid));
  monitor.findChild<QComboBox*>("monitorHookMode")->setCurrentIndex(1);
  result->setCurrentIndex(result->findData(QString("FAILURE")));
  QTest::mouseClick(monitor.findChild<QPushButton*>("monitorSetHook"),
                    Qt::LeftButton);
  QTRY_COMPARE(hooks->topLevelItemCount(), 1);
  QCOMPARE(tree.tickOnce(), NodeStatus::FAILURE);

  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const auto path = directory.filePath("worker.bthooks");
  chooseFile(save, path);
  QTRY_COMPARE(message->text(), QString("Hook configuration saved."));
  QFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  const auto saved = QJsonDocument::fromJson(file.readAll()).object();
  QCOMPARE(saved.value("version").toInt(), 1);
  const auto saved_hooks = saved.value("hooks").toArray();
  QCOMPARE(saved_hooks.size(), 1);
  QCOMPARE(saved_hooks.first().toObject().value("subtree").toInt(), 1);
  QVERIFY(!saved_hooks.first().toObject().contains("uid"));
  file.close();

  // A fresh publisher uses different UIDs. The unnamed subtree also acquires a
  // different runtime path suffix. The configuration still identifies the node.
  monitor.clear();
  QTRY_VERIFY(!connected);
  publisher.reset();
  auto replacement = factory.createTree("Main");
  for (const auto& subtree : replacement.subtrees) {
    for (const auto& node : subtree->nodes) {
      // Shift the test runtime's mutable NodeConfig before publishing it.
      auto& config = const_cast<BT::NodeConfig&>(std::as_const(*node).config());
      config.uid += 200;
    }
  }
  replacement.subtrees.at(1)->instance_name = "Worker::200";
  const int replacement_uid = replacement.subtrees.at(1)->nodes.front()->UID();
  QVERIFY(replacement_uid != original_uid);
  publisher =
      std::make_unique<BT::Groot2Publisher>(replacement, port, "127.0.0.1");
  monitor.on_Connect();
  QTRY_VERIFY(connected);
  QCOMPARE(hooks->topLevelItemCount(), 0);

  auto invalid = saved;
  invalid.insert("hooks", QJsonArray{saved_hooks.first(), saved_hooks.first()});
  QFile invalid_file(directory.filePath("invalid.bthooks"));
  QVERIFY(invalid_file.open(QIODevice::WriteOnly));
  const auto invalid_bytes = QJsonDocument(invalid).toJson();
  QCOMPARE(invalid_file.write(invalid_bytes), invalid_bytes.size());
  invalid_file.close();
  chooseFile(load, invalid_file.fileName());
  QTRY_VERIFY(message->text().contains("duplicate hooks"));
  QCOMPARE(hooks->topLevelItemCount(), 0);
  QCOMPARE(replacement.tickOnce(), NodeStatus::SUCCESS);

  chooseFile(load, path);
  QTRY_COMPARE(message->text(), QString("Hook configuration loaded."));
  QCOMPARE(hooks->topLevelItemCount(), 1);
  QCOMPARE(hooks->topLevelItem(0)->data(0, Qt::UserRole).toInt(),
           replacement_uid);
  QCOMPARE(replacement.tickOnce(), NodeStatus::FAILURE);
  monitor.clear();
  QTRY_VERIFY(!connected);
  QCOMPARE(replacement.tickOnce(), NodeStatus::SUCCESS);
  publisher.reset();

  auto incompatible = factory.createTreeFromText(
      R"(<root BTCPP_format="4"><BehaviorTree ID="Other"><AlwaysSuccess/></BehaviorTree></root>)");
  publisher =
      std::make_unique<BT::Groot2Publisher>(incompatible, port, "127.0.0.1");
  monitor.on_Connect();
  QTRY_VERIFY(connected);
  chooseFile(load, path);
  QTRY_VERIFY(message->text().contains("different runtime tree"));
  QCOMPARE(hooks->topLevelItemCount(), 0);
  monitor.clear();
  QTRY_VERIFY(!connected);
}

void MonitorTest::structuredBlackboard() {
  BT::RegisterJsonDefinition<MonitorTestPoint>();
  auto external_root = BT::Blackboard::create();
  external_root->set("shared", 42);
  auto blackboard = BT::Blackboard::create(external_root);
  blackboard->set("points", std::vector<MonitorTestPoint>{{1, 2}, {3, 4}});
  BT::BehaviorTreeFactory factory;
  auto tree = factory.createTreeFromText(
      R"(<root BTCPP_format="4"><BehaviorTree ID="Main"><AlwaysSuccess/></BehaviorTree></root>)",
      blackboard);
  auto [publisher, port] = startPublisher(tree);
  SidepanelMonitor monitor(nullptr, "127.0.0.1", QString::number(port));
  monitor.on_Connect();
  auto* board = monitor.findChild<QTreeWidget*>("monitorBlackboardValues");
  QTRY_COMPARE(board->topLevelItemCount(), 2);
  const auto main = board->findItems("Main", Qt::MatchExactly).value(0);
  const auto global = board->findItems("ROOT", Qt::MatchExactly).value(0);
  QVERIFY(main);
  QVERIFY(global);
  QCOMPARE(global->child(0)->text(0), QString("shared"));
  QCOMPARE(global->child(0)->text(1), QString("42"));
  auto* points = main->child(0);
  QCOMPARE(points->text(0), QString("points"));
  QCOMPARE(points->childCount(), 2);
  QCOMPARE(points->child(1)->text(0), QString("[1]"));
  auto coordinate = [](const QTreeWidgetItem* point) {
    for (int i = 0; i < point->childCount(); ++i) {
      if (point->child(i)->text(0) == "x") {
        return point->child(i)->text(1);
      }
    }
    return QString{};
  };
  QCOMPARE(coordinate(points->child(1)), QString("3"));
  points->setExpanded(true);
  points->child(1)->setExpanded(true);
  blackboard->set("points", std::vector<MonitorTestPoint>{{1, 2}, {33, 4}});
  auto current_points = [&] {
    return board->findItems("Main", Qt::MatchExactly).value(0)->child(0);
  };
  QTRY_COMPARE(coordinate(current_points()->child(1)), QString("33"));
  QVERIFY(current_points()->isExpanded());
  QVERIFY(current_points()->child(1)->isExpanded());
  monitor.clear();
  QTRY_VERIFY(!monitor.needsDisconnect());
}

void MonitorTest::nodeReplacement_data() {
  QTest::addColumn<QString>("xml_node");
  QTest::addColumn<bool>("pre_tick_callback");
  QTest::newRow("sync action") << QString("<Probe/>") << true;
  QTest::newRow("stateful action") << QString("<Stateful/>") << true;
  QTest::newRow("condition") << QString("<ConditionProbe/>") << true;
  QTest::newRow("control") << QString("<Sequence><Probe/></Sequence>") << true;
  QTest::newRow("decorator")
      << QString("<ForceSuccess><Probe/></ForceSuccess>") << true;
  QTest::newRow("subtree") << QString("<SubTree ID='Worker'/>") << true;
  QTest::newRow("coroutine") << QString("<Coroutine/>") << true;
  QTest::newRow("threaded executor")
      << QString("<Threaded calls='{count}'/>") << false;
}

void MonitorTest::nodeReplacement() {
  QFETCH(QString, xml_node);
  QFETCH(bool, pre_tick_callback);
  int calls = 0;
  ThreadedProbe threaded;
  BT::BehaviorTreeFactory factory;
  auto probe = [&calls](BT::TreeNode&) {
    ++calls;
    return NodeStatus::SUCCESS;
  };
  factory.registerSimpleAction("Probe", probe);
  factory.registerSimpleCondition("ConditionProbe", probe);
  factory.registerNodeType<ReplacementStatefulAction>("Stateful", &calls);
  factory.registerNodeType<ReplacementThreadedAction>("Threaded", &threaded);
  factory.registerNodeType<ReplacementCoroutine>("Coroutine", &calls);
  factory.registerBehaviorTreeFromText(
      QStringLiteral(
          "<root BTCPP_format='4'><BehaviorTree ID='Main'>%1</BehaviorTree>"
          "<BehaviorTree ID='Worker'><Probe/></BehaviorTree></root>")
          .arg(xml_node)
          .toStdString());
  auto tree = factory.createTree("Main");
  auto [publisher, port] = startPublisher(tree);
  SidepanelMonitor monitor(nullptr, "127.0.0.1", QString::number(port));
  monitor.show();
  auto* nodes = monitor.findChild<QComboBox*>("monitorNode");
  const int uid = tree.rootNode()->UID();
  monitor.on_Connect();
  QTRY_VERIFY(nodes->findData(uid) >= 0);
  monitor.findChild<QTabWidget*>("monitorTools")->setCurrentIndex(1);
  nodes->setCurrentIndex(nodes->findData(uid));
  auto* mode = monitor.findChild<QComboBox*>("monitorHookMode");
  mode->setCurrentIndex(static_cast<int>(BT::Monitor::Hook::Mode::REPLACE));
  auto* result = monitor.findChild<QComboBox*>("monitorHookResult");
  result->setCurrentIndex(result->findData(QString("FAILURE")));
  QTest::mouseClick(monitor.findChild<QPushButton*>("monitorSetHook"),
                    Qt::LeftButton);
  auto* hooks = monitor.findChild<QTreeWidget*>("monitorHooks");
  QTRY_COMPARE(hooks->topLevelItemCount(), 1);
  QCOMPARE(tree.tickWhileRunning(),
           pre_tick_callback ? NodeStatus::FAILURE : NodeStatus::SUCCESS);
  QCOMPARE(calls, 0);
  QCOMPARE(threaded.calls.load(), pre_tick_callback ? 0 : 1);

  mode->setCurrentIndex(static_cast<int>(BT::Monitor::Hook::Mode::DUMMY));
  QTest::mouseClick(monitor.findChild<QPushButton*>("monitorSetHook"),
                    Qt::LeftButton);
  QTRY_VERIFY(hooks->topLevelItem(0)->text(1).contains("Dummy"));
  QCOMPARE(tree.tickExactlyOnce(), NodeStatus::FAILURE);
  QCOMPARE(calls, 0);
  QCOMPARE(threaded.calls.load(), pre_tick_callback ? 0 : 1);
  monitor.clear();
  QTRY_VERIFY(!monitor.needsDisconnect());
  QCOMPARE(tree.tickWhileRunning(), NodeStatus::SUCCESS);
}

void MonitorTest::dummyStopsRunningBranch_data() {
  QTest::addColumn<bool>("replace_parent");
  QTest::newRow("running leaf") << false;
  QTest::newRow("running parent") << true;
}

void MonitorTest::dummyStopsRunningBranch() {
  QFETCH(bool, replace_parent);
  ThreadedProbe probe;
  probe.hold = true;
  BT::BehaviorTreeFactory factory;
  factory.registerNodeType<ReplacementThreadedAction>("Threaded", &probe);
  auto tree = factory.createTreeFromText(R"(
<root BTCPP_format="4">
  <BehaviorTree ID="Main">
    <Sequence><Threaded calls="{count}"/></Sequence>
  </BehaviorTree>
</root>)");
  tree.rootBlackboard()->set("count", 0);
  const auto* control = static_cast<BT::ControlNode*>(tree.rootNode());
  const auto* leaf = control->children().front();
  const int uid = (replace_parent ? tree.rootNode() : leaf)->UID();
  auto [publisher, port] = startPublisher(tree);
  SidepanelMonitor monitor(nullptr, "127.0.0.1", QString::number(port));
  monitor.show();
  monitor.on_Connect();
  auto* nodes = monitor.findChild<QComboBox*>("monitorNode");
  QTRY_VERIFY(nodes->findData(uid) >= 0);
  monitor.findChild<QTabWidget*>("monitorTools")->setCurrentIndex(1);

  QCOMPARE(tree.tickExactlyOnce(), NodeStatus::RUNNING);
  QTRY_COMPARE(probe.calls.load(), 1);
  nodes->setCurrentIndex(nodes->findData(uid));
  auto* phase = monitor.findChild<QComboBox*>("monitorHookPosition");
  phase->setCurrentIndex(1);
  auto* mode = monitor.findChild<QComboBox*>("monitorHookMode");
  mode->setCurrentIndex(static_cast<int>(BT::Monitor::Hook::Mode::DUMMY));
  QCOMPARE(phase->currentIndex(), 0);
  QVERIFY(!phase->isEnabled());
  auto* result = monitor.findChild<QComboBox*>("monitorHookResult");
  result->setCurrentIndex(result->findData(QString("FAILURE")));
  auto* set = monitor.findChild<QPushButton*>("monitorSetHook");
  QTest::mouseClick(set, Qt::LeftButton);
  auto* hooks = monitor.findChild<QTreeWidget*>("monitorHooks");
  QTRY_COMPARE(hooks->topLevelItemCount(), 1);

  QCOMPARE(tree.tickExactlyOnce(), NodeStatus::FAILURE);
  QCOMPARE(leaf->status(), NodeStatus::IDLE);
  QCOMPARE(probe.calls.load(), 1);
  QCOMPARE(probe.cancellations.load(), 1);
  QCOMPARE(tree.rootBlackboard()->get<int>("count"), 0);
  QCOMPARE(tree.tickExactlyOnce(), NodeStatus::FAILURE);
  QCOMPARE(probe.calls.load(), 1);

  QTest::mouseClick(monitor.findChild<QPushButton*>("monitorRemoveHook"),
                    Qt::LeftButton);
  QTRY_COMPARE(hooks->topLevelItemCount(), 0);
  probe.hold = false;
  QCOMPARE(tree.tickWhileRunning(), NodeStatus::SUCCESS);
  QCOMPARE(tree.rootBlackboard()->get<int>("count"), 2);

  monitor.findChild<QCheckBox*>("monitorHookOnce")->setChecked(true);
  QTest::mouseClick(set, Qt::LeftButton);
  QTRY_COMPARE(hooks->topLevelItemCount(), 1);
  QCOMPARE(tree.tickExactlyOnce(), NodeStatus::FAILURE);
  QCOMPARE(probe.calls.load(), 2);
  QCOMPARE(tree.tickWhileRunning(), NodeStatus::SUCCESS);
  QCOMPARE(tree.rootBlackboard()->get<int>("count"), 3);
  QTRY_COMPARE(hooks->topLevelItemCount(), 0);

  monitor.clear();
  QTRY_VERIFY(!monitor.needsDisconnect());
}

void MonitorTest::largeRuntime() {
  constexpr int leaves = 1024;
  std::string source =
      R"(<root BTCPP_format="4"><BehaviorTree ID="Large"><Sequence>)";
  for (int index = 0; index < leaves; ++index) {
    source += "<AlwaysSuccess name=\"Leaf" + std::to_string(index) + "\"/>";
  }
  source += "</Sequence></BehaviorTree></root>";
  BT::BehaviorTreeFactory factory;
  auto tree = factory.createTreeFromText(source);
  auto [publisher, port] = startPublisher(tree);

  MainWindow window(GraphicMode::MONITOR, "127.0.0.1", QString::number(port));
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
