#include <behaviortree_cpp/json_export.h>
#include <behaviortree_cpp/loggers/groot2_publisher.h>
#include <gtest/gtest.h>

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
#include <zmq.hpp>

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

  static BT::PortsList providedPorts() {
    return {BT::OutputPort<int>("calls")};
  }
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

struct PublisherVersionCase {
  const char* name;
  uint8_t protocol;
  QString version_attribute;
  QString message;
};

using PublisherVersionTest = ::testing::TestWithParam<PublisherVersionCase>;

TEST_P(PublisherVersionTest, rejectsUnsupportedPublisher) {
  const auto& [name, protocol, version_attribute, message] = GetParam();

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
  ASSERT_TRUE(QTest::qWaitFor([&] {
    return !request.empty() ||
           server.recv(request, zmq::recv_flags::dontwait).has_value();
  }));
  ASSERT_EQ(request.size(), BT::Monitor::RequestHeader::size());
  BT::Monitor::ReplyHeader reply;
  reply.request = BT::Monitor::DeserializeRequestHeader(request.to_string());
  ASSERT_EQ(reply.request.protocol, BT::Monitor::kProtocolID);
  reply.request.protocol = protocol;
  const auto header = BT::Monitor::SerializeHeader(reply);
  const auto xml = QStringLiteral(
                       "<root BTCPP_format=\"4\"%1><BehaviorTree ID=\"Main\">"
                       "<AlwaysSuccess _uid=\"1\"/></BehaviorTree></root>")
                       .arg(version_attribute)
                       .toStdString();
  ASSERT_TRUE(server.send(zmq::buffer(header), zmq::send_flags::sndmore));
  ASSERT_TRUE(server.send(zmq::buffer(xml), zmq::send_flags::none));

  ASSERT_TRUE(QTest::qWaitFor([&] { return !monitor.needsDisconnect(); }));
  ASSERT_EQ(opened.count(), 0);
  auto* activity = monitor.findChild<QLabel*>("monitorActivity");
  ASSERT_TRUE(activity);
  ASSERT_TRUE(activity->text().contains(message))
      << qPrintable(activity->text());
}

INSTANTIATE_TEST_SUITE_P(
    Monitor, PublisherVersionTest,
    ::testing::Values(
        PublisherVersionCase{"OldProtocol", 1, " BTCPP_version=\"4.11\"",
                             "Unsupported Groot2 publisher protocol version"},
        PublisherVersionCase{"OldVersion", BT::Monitor::kProtocolID,
                             " BTCPP_version=\"4.7\"", "executor reports 4.7"},
        PublisherVersionCase{"MissingVersion",
                             BT::Monitor::kProtocolID,
                             {},
                             "executor reports no version"}),
    [](const auto& info) { return info.param.name; });

TEST(MonitorTest, liveWorkflow) {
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
  QObject::connect(&monitor, &SidepanelMonitor::connectionUpdate,
                   [&connected](bool state) { connected = state; });
  QObject::connect(&monitor, &SidepanelMonitor::loadBehaviorTree,
                   [&subtrees](const AbsBehaviorTree&, const QString& title) {
                     subtrees.push_back(title);
                   });
  QObject::connect(&monitor, &SidepanelMonitor::changeNodeStyle,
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
  ASSERT_TRUE(!monitor.needsDisconnect());
  monitor.on_Connect();
  ASSERT_TRUE(QTest::qWaitFor([&] { return connected; }));
  ASSERT_TRUE(monitor.needsDisconnect());
  ASSERT_EQ(subtrees, QStringList({"Main", "First", "Second"}));
  ASSERT_TRUE(QTest::qWaitFor([&] { return rendered.size() == 3u; }));
  ASSERT_TRUE(tail_status.has_value());

  auto* board = monitor.findChild<QTreeWidget*>("monitorBlackboardValues");
  ASSERT_TRUE(board);
  ASSERT_TRUE(QTest::qWaitFor([&] { return board->topLevelItemCount() == 1; }));
  auto* main = board->topLevelItem(0);
  ASSERT_EQ(main->text(0), QString("Main"));
  ASSERT_EQ(main->childCount(), 1);
  ASSERT_EQ(main->child(0)->text(0), QString("testNumber"));
  ASSERT_EQ(main->child(0)->text(1), QString("123"));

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
  ASSERT_TRUE(nodes->currentIndex() >= 0);
  QTest::mouseClick(set, Qt::LeftButton);
  ASSERT_TRUE(QTest::qWaitFor([&] { return hooks->topLevelItemCount() == 1; }));
  ASSERT_TRUE(!resume->isEnabled());
  QSignalSpy zoom(&monitor, &SidepanelMonitor::zoomToBreakpoint);
  QSignalSpy focus(&monitor, &SidepanelMonitor::focusRuntimeNode);
  const QSignalBlocker do_not_save_preference(autozoom);
  autozoom->setChecked(true);

  auto tick =
      std::async(std::launch::async, [&tree] { return tree.tickOnce(); });
  ASSERT_TRUE(QTest::qWaitFor(
      [&] { return hooks->topLevelItem(0)->text(1).contains("Paused"); }));
  ASSERT_EQ(zoom.count(), 1);
  ASSERT_EQ(focus.count(), 0);
  QTest::mouseClick(resume_failure, Qt::LeftButton);
  ASSERT_TRUE(QTest::qWaitFor([&] {
    return tick.wait_for(std::chrono::milliseconds(0)) ==
           std::future_status::ready;
  }));
  ASSERT_EQ(tick.get(), NodeStatus::FAILURE);
  ASSERT_TRUE(QTest::qWaitFor([&] { return !resume->isEnabled(); }));
  ASSERT_TRUE(
      QTest::qWaitFor([&] { return tail_status == NodeStatus::FAILURE; }));
  auto* history = monitor.findChild<QTreeWidget*>("monitorStatusHistory");
  ASSERT_TRUE(history);
  ASSERT_TRUE(
      QTest::qWaitFor([&] { return history->topLevelItemCount() > 0; }));
  ASSERT_TRUE(
      !history->findItems("Main / tail", Qt::MatchStartsWith, 1).empty());

  autozoom->setChecked(false);
  tick = std::async(std::launch::async, [&tree] { return tree.tickOnce(); });
  ASSERT_TRUE(QTest::qWaitFor([&] { return resume->isEnabled(); }));
  ASSERT_EQ(zoom.count(), 1);
  ASSERT_EQ(focus.count(), 0);
  QTest::mouseClick(resume_success, Qt::LeftButton);
  ASSERT_TRUE(QTest::qWaitFor([&] {
    return tick.wait_for(std::chrono::milliseconds(0)) ==
           std::future_status::ready;
  }));
  ASSERT_EQ(tick.get(), NodeStatus::SUCCESS);
  ASSERT_TRUE(QTest::qWaitFor([&] { return !resume->isEnabled(); }));
  ASSERT_EQ(tail_calls.load(), 0);

  tick = std::async(std::launch::async, [&tree] { return tree.tickOnce(); });
  ASSERT_TRUE(QTest::qWaitFor([&] { return resume->isEnabled(); }));
  QTest::mouseClick(resume, Qt::LeftButton);
  ASSERT_TRUE(QTest::qWaitFor([&] {
    return tick.wait_for(std::chrono::milliseconds(0)) ==
           std::future_status::ready;
  }));
  ASSERT_EQ(tick.get(), NodeStatus::SUCCESS);
  ASSERT_TRUE(QTest::qWaitFor([&] { return !resume->isEnabled(); }));
  ASSERT_EQ(tail_calls.exchange(0), 1);

  // A one-shot pre-tick replacement returns its dummy result before the
  // original action.
  auto* remove = monitor.findChild<QPushButton*>("monitorRemoveHook");
  QTest::mouseClick(remove, Qt::LeftButton);
  ASSERT_TRUE(QTest::qWaitFor([&] { return hooks->topLevelItemCount() == 0; }));
  mode->setCurrentIndex(1);
  result->setCurrentIndex(result->findData(QString("SUCCESS")));
  once->setChecked(true);
  QTest::mouseClick(set, Qt::LeftButton);
  ASSERT_TRUE(QTest::qWaitFor([&] { return hooks->topLevelItemCount() == 1; }));
  ASSERT_EQ(tree.tickOnce(), NodeStatus::SUCCESS);
  ASSERT_EQ(tail_calls.load(), 0);
  ASSERT_TRUE(QTest::qWaitFor([&] { return hooks->topLevelItemCount() == 0; }));
  ASSERT_EQ(tree.tickOnce(), NodeStatus::SUCCESS);
  ASSERT_EQ(tail_calls.load(), 1);

  // A post-tick override changes the reported result after running the original
  // action.
  position->setCurrentIndex(1);
  once->setChecked(false);
  result->setCurrentIndex(result->findData(QString("FAILURE")));
  QTest::mouseClick(set, Qt::LeftButton);
  ASSERT_TRUE(QTest::qWaitFor([&] { return hooks->topLevelItemCount() == 1; }));

  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto log_path = directory.filePath("execution.btlog");
  chooseFile(record, log_path);
  ASSERT_TRUE(QTest::qWaitFor(
      [&] { return message->text() == QString("Recording transitions…"); }));

  ASSERT_EQ(tree.tickOnce(), NodeStatus::FAILURE);
  ASSERT_EQ(tail_calls.load(), 2);
  QTest::mouseClick(record, Qt::LeftButton);
  ASSERT_TRUE(QTest::qWaitFor([&] { return QFile::exists(log_path); }));
  QFile file(log_path);
  ASSERT_TRUE(file.open(QIODevice::ReadOnly));
  const auto log = Replay::read(file.readAll());
  ASSERT_TRUE(log.epochUsec > 0);
  ASSERT_TRUE(!log.transitions.empty());
  ASSERT_EQ(log.subtrees.size(), 3u);
  ASSERT_TRUE(std::any_of(log.transitions.begin(), log.transitions.end(),
                          [&](const auto& change) {
                            return log.nodes.at(change.node).uid == tail &&
                                   change.status == NodeStatus::FAILURE;
                          }));

  // Disconnect removes this client's hooks. The next tick executes normally.
  monitor.on_Connect();
  ASSERT_TRUE(QTest::qWaitFor([&] { return !connected; }));
  ASSERT_TRUE(!monitor.needsDisconnect());
  ASSERT_EQ(tree.tickOnce(), NodeStatus::SUCCESS);
  ASSERT_EQ(tail_calls.load(), 3);

  monitor.on_Connect();
  ASSERT_TRUE(QTest::qWaitFor([&] { return connected; }));
  publisher.reset();
  ASSERT_TRUE(QTest::qWaitFor([&] { return !connected; }));
  ASSERT_TRUE(!monitor.needsDisconnect());

  auto replacement = factory.createTreeFromText(R"(
        <root BTCPP_format="4">
          <BehaviorTree ID="Replacement"><AlwaysSuccess/></BehaviorTree>
        </root>)");
  auto replacement_publisher =
      std::make_unique<BT::Groot2Publisher>(replacement, port, "127.0.0.1");
  subtrees.clear();
  rendered.clear();
  monitor.on_Connect();
  ASSERT_TRUE(QTest::qWaitFor([&] { return connected; }));
  ASSERT_EQ(subtrees, QStringList({"Replacement"}));
  ASSERT_TRUE(
      QTest::qWaitFor([&] { return rendered.count("Replacement") != 0; }));
  ASSERT_EQ(replacement.tickOnce(), NodeStatus::SUCCESS);
  monitor.clear();
  ASSERT_TRUE(QTest::qWaitFor([&] { return !connected; }));
}

TEST(MonitorTest, hookConfigurationRoundTrip) {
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
  QObject::connect(&monitor, &SidepanelMonitor::connectionUpdate,
                   [&connected](bool state) { connected = state; });
  monitor.on_Connect();
  ASSERT_TRUE(QTest::qWaitFor([&] { return connected; }));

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
  ASSERT_TRUE(QTest::qWaitFor([&] { return hooks->topLevelItemCount() == 1; }));
  ASSERT_EQ(tree.tickOnce(), NodeStatus::FAILURE);

  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto path = directory.filePath("worker.bthooks");
  chooseFile(save, path);
  ASSERT_TRUE(QTest::qWaitFor(
      [&] { return message->text() == QString("Hook configuration saved."); }));
  QFile file(path);
  ASSERT_TRUE(file.open(QIODevice::ReadOnly));
  const auto saved = QJsonDocument::fromJson(file.readAll()).object();
  ASSERT_EQ(saved.value("version").toInt(), 1);
  const auto saved_hooks = saved.value("hooks").toArray();
  ASSERT_EQ(saved_hooks.size(), 1);
  ASSERT_EQ(saved_hooks.first().toObject().value("subtree").toInt(), 1);
  ASSERT_TRUE(!saved_hooks.first().toObject().contains("uid"));
  file.close();

  // A fresh publisher uses different UIDs. The unnamed subtree also acquires a
  // different runtime path suffix. The configuration still identifies the node.
  monitor.clear();
  ASSERT_TRUE(QTest::qWaitFor([&] { return !connected; }));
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
  ASSERT_TRUE(replacement_uid != original_uid);
  publisher =
      std::make_unique<BT::Groot2Publisher>(replacement, port, "127.0.0.1");
  monitor.on_Connect();
  ASSERT_TRUE(QTest::qWaitFor([&] { return connected; }));
  ASSERT_EQ(hooks->topLevelItemCount(), 0);

  auto invalid = saved;
  invalid.insert("hooks", QJsonArray{saved_hooks.first(), saved_hooks.first()});
  QFile invalid_file(directory.filePath("invalid.bthooks"));
  ASSERT_TRUE(invalid_file.open(QIODevice::WriteOnly));
  const auto invalid_bytes = QJsonDocument(invalid).toJson();
  ASSERT_EQ(invalid_file.write(invalid_bytes), invalid_bytes.size());
  invalid_file.close();
  chooseFile(load, invalid_file.fileName());
  ASSERT_TRUE(QTest::qWaitFor(
      [&] { return message->text().contains("duplicate hooks"); }));
  ASSERT_EQ(hooks->topLevelItemCount(), 0);
  ASSERT_EQ(replacement.tickOnce(), NodeStatus::SUCCESS);

  chooseFile(load, path);
  ASSERT_TRUE(QTest::qWaitFor([&] {
    return message->text() == QString("Hook configuration loaded.");
  }));
  ASSERT_EQ(hooks->topLevelItemCount(), 1);
  ASSERT_EQ(hooks->topLevelItem(0)->data(0, Qt::UserRole).toInt(),
            replacement_uid);
  ASSERT_EQ(replacement.tickOnce(), NodeStatus::FAILURE);
  monitor.clear();
  ASSERT_TRUE(QTest::qWaitFor([&] { return !connected; }));
  ASSERT_EQ(replacement.tickOnce(), NodeStatus::SUCCESS);
  publisher.reset();

  auto incompatible = factory.createTreeFromText(
      R"(<root BTCPP_format="4"><BehaviorTree ID="Other"><AlwaysSuccess/></BehaviorTree></root>)");
  publisher =
      std::make_unique<BT::Groot2Publisher>(incompatible, port, "127.0.0.1");
  monitor.on_Connect();
  ASSERT_TRUE(QTest::qWaitFor([&] { return connected; }));
  chooseFile(load, path);
  ASSERT_TRUE(QTest::qWaitFor(
      [&] { return message->text().contains("different runtime tree"); }));
  ASSERT_EQ(hooks->topLevelItemCount(), 0);
  monitor.clear();
  ASSERT_TRUE(QTest::qWaitFor([&] { return !connected; }));
}

TEST(MonitorTest, structuredBlackboard) {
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
  ASSERT_TRUE(QTest::qWaitFor([&] { return board->topLevelItemCount() == 2; }));
  const auto main = board->findItems("Main", Qt::MatchExactly).value(0);
  const auto global = board->findItems("ROOT", Qt::MatchExactly).value(0);
  ASSERT_TRUE(main);
  ASSERT_TRUE(global);
  ASSERT_EQ(global->child(0)->text(0), QString("shared"));
  ASSERT_EQ(global->child(0)->text(1), QString("42"));
  auto* points = main->child(0);
  ASSERT_EQ(points->text(0), QString("points"));
  ASSERT_EQ(points->childCount(), 2);
  ASSERT_EQ(points->child(1)->text(0), QString("[1]"));
  auto coordinate = [](const QTreeWidgetItem* point) {
    for (int i = 0; i < point->childCount(); ++i) {
      if (point->child(i)->text(0) == "x") {
        return point->child(i)->text(1);
      }
    }
    return QString{};
  };
  ASSERT_EQ(coordinate(points->child(1)), QString("3"));
  points->setExpanded(true);
  points->child(1)->setExpanded(true);
  blackboard->set("points", std::vector<MonitorTestPoint>{{1, 2}, {33, 4}});
  auto current_points = [&] {
    return board->findItems("Main", Qt::MatchExactly).value(0)->child(0);
  };
  ASSERT_TRUE(QTest::qWaitFor(
      [&] { return coordinate(current_points()->child(1)) == QString("33"); }));
  ASSERT_TRUE(current_points()->isExpanded());
  ASSERT_TRUE(current_points()->child(1)->isExpanded());
  monitor.clear();
  ASSERT_TRUE(QTest::qWaitFor([&] { return !monitor.needsDisconnect(); }));
}

struct NodeReplacementCase {
  const char* name;
  QString xml_node;
  bool pre_tick_callback;
};

using NodeReplacementTest = ::testing::TestWithParam<NodeReplacementCase>;

TEST_P(NodeReplacementTest, nodeReplacement) {
  const auto& [name, xml_node, pre_tick_callback] = GetParam();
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
  ASSERT_TRUE(QTest::qWaitFor([&] { return nodes->findData(uid) >= 0; }));
  monitor.findChild<QTabWidget*>("monitorTools")->setCurrentIndex(1);
  nodes->setCurrentIndex(nodes->findData(uid));
  auto* mode = monitor.findChild<QComboBox*>("monitorHookMode");
  mode->setCurrentIndex(static_cast<int>(BT::Monitor::Hook::Mode::REPLACE));
  auto* result = monitor.findChild<QComboBox*>("monitorHookResult");
  result->setCurrentIndex(result->findData(QString("FAILURE")));
  QTest::mouseClick(monitor.findChild<QPushButton*>("monitorSetHook"),
                    Qt::LeftButton);
  auto* hooks = monitor.findChild<QTreeWidget*>("monitorHooks");
  ASSERT_TRUE(QTest::qWaitFor([&] { return hooks->topLevelItemCount() == 1; }));
  ASSERT_EQ(tree.tickWhileRunning(),
            pre_tick_callback ? NodeStatus::FAILURE : NodeStatus::SUCCESS);
  ASSERT_EQ(calls, 0);
  ASSERT_EQ(threaded.calls.load(), pre_tick_callback ? 0 : 1);

  mode->setCurrentIndex(static_cast<int>(BT::Monitor::Hook::Mode::DUMMY));
  QTest::mouseClick(monitor.findChild<QPushButton*>("monitorSetHook"),
                    Qt::LeftButton);
  ASSERT_TRUE(QTest::qWaitFor(
      [&] { return hooks->topLevelItem(0)->text(1).contains("Dummy"); }));
  ASSERT_EQ(tree.tickExactlyOnce(), NodeStatus::FAILURE);
  ASSERT_EQ(calls, 0);
  ASSERT_EQ(threaded.calls.load(), pre_tick_callback ? 0 : 1);
  monitor.clear();
  ASSERT_TRUE(QTest::qWaitFor([&] { return !monitor.needsDisconnect(); }));
  ASSERT_EQ(tree.tickWhileRunning(), NodeStatus::SUCCESS);
}

INSTANTIATE_TEST_SUITE_P(
    Monitor, NodeReplacementTest,
    ::testing::Values(
        NodeReplacementCase{"SyncAction", "<Probe/>", true},
        NodeReplacementCase{"StatefulAction", "<Stateful/>", true},
        NodeReplacementCase{"Condition", "<ConditionProbe/>", true},
        NodeReplacementCase{"Control", "<Sequence><Probe/></Sequence>", true},
        NodeReplacementCase{"Decorator",
                            "<ForceSuccess><Probe/></ForceSuccess>", true},
        NodeReplacementCase{"Subtree", "<SubTree ID='Worker'/>", true},
        NodeReplacementCase{"Coroutine", "<Coroutine/>", true},
        NodeReplacementCase{"ThreadedAction", "<Threaded calls='{count}'/>",
                            false}),
    [](const auto& info) { return info.param.name; });

using RunningBranchTest = ::testing::TestWithParam<bool>;

TEST_P(RunningBranchTest, dummyStopsRunningBranch) {
  const bool replace_parent = GetParam();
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
  ASSERT_TRUE(QTest::qWaitFor([&] { return nodes->findData(uid) >= 0; }));
  monitor.findChild<QTabWidget*>("monitorTools")->setCurrentIndex(1);

  ASSERT_EQ(tree.tickExactlyOnce(), NodeStatus::RUNNING);
  ASSERT_TRUE(QTest::qWaitFor([&] { return probe.calls.load() == 1; }));
  nodes->setCurrentIndex(nodes->findData(uid));
  auto* phase = monitor.findChild<QComboBox*>("monitorHookPosition");
  phase->setCurrentIndex(1);
  auto* mode = monitor.findChild<QComboBox*>("monitorHookMode");
  mode->setCurrentIndex(static_cast<int>(BT::Monitor::Hook::Mode::DUMMY));
  ASSERT_EQ(phase->currentIndex(), 0);
  ASSERT_TRUE(!phase->isEnabled());
  auto* result = monitor.findChild<QComboBox*>("monitorHookResult");
  result->setCurrentIndex(result->findData(QString("FAILURE")));
  auto* set = monitor.findChild<QPushButton*>("monitorSetHook");
  QTest::mouseClick(set, Qt::LeftButton);
  auto* hooks = monitor.findChild<QTreeWidget*>("monitorHooks");
  ASSERT_TRUE(QTest::qWaitFor([&] { return hooks->topLevelItemCount() == 1; }));

  ASSERT_EQ(tree.tickExactlyOnce(), NodeStatus::FAILURE);
  ASSERT_EQ(leaf->status(), NodeStatus::IDLE);
  ASSERT_EQ(probe.calls.load(), 1);
  ASSERT_EQ(probe.cancellations.load(), 1);
  ASSERT_EQ(tree.rootBlackboard()->get<int>("count"), 0);
  ASSERT_EQ(tree.tickExactlyOnce(), NodeStatus::FAILURE);
  ASSERT_EQ(probe.calls.load(), 1);

  QTest::mouseClick(monitor.findChild<QPushButton*>("monitorRemoveHook"),
                    Qt::LeftButton);
  ASSERT_TRUE(QTest::qWaitFor([&] { return hooks->topLevelItemCount() == 0; }));
  probe.hold = false;
  ASSERT_EQ(tree.tickWhileRunning(), NodeStatus::SUCCESS);
  ASSERT_EQ(tree.rootBlackboard()->get<int>("count"), 2);

  monitor.findChild<QCheckBox*>("monitorHookOnce")->setChecked(true);
  QTest::mouseClick(set, Qt::LeftButton);
  ASSERT_TRUE(QTest::qWaitFor([&] { return hooks->topLevelItemCount() == 1; }));
  ASSERT_EQ(tree.tickExactlyOnce(), NodeStatus::FAILURE);
  ASSERT_EQ(probe.calls.load(), 2);
  ASSERT_EQ(tree.tickWhileRunning(), NodeStatus::SUCCESS);
  ASSERT_EQ(tree.rootBlackboard()->get<int>("count"), 3);
  ASSERT_TRUE(QTest::qWaitFor([&] { return hooks->topLevelItemCount() == 0; }));

  monitor.clear();
  ASSERT_TRUE(QTest::qWaitFor([&] { return !monitor.needsDisconnect(); }));
}

INSTANTIATE_TEST_SUITE_P(Monitor, RunningBranchTest, ::testing::Bool(),
                         [](const auto& info) {
                           return info.param ? "RunningParent" : "RunningLeaf";
                         });

TEST(MonitorTest, largeRuntime) {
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
  ASSERT_TRUE(monitor);
  monitor->on_Connect();
  ASSERT_TRUE(QTest::qWaitFor([&] { return window.getTabByName("Large"); }));
  auto* scene = window.getTabByName("Large")->scene();
  ASSERT_EQ(scene->nodes().size(), size_t(leaves + 2));
  auto rendered = BuildTreeFromScene(scene);
  const auto* last = rendered.findFirstNode("Leaf1023");
  ASSERT_TRUE(last && last->graphic_node);
  const auto* model = last->graphic_node->nodeDataModel();
  const auto idle = model->nodeStyle().NormalBoundaryColor;
  ASSERT_EQ(tree.tickOnce(), NodeStatus::SUCCESS);
  ASSERT_TRUE(QTest::qWaitFor(
      [&] { return model->nodeStyle().NormalBoundaryColor != idle; }));
  monitor->clear();
  ASSERT_TRUE(QTest::qWaitFor([&] { return !monitor->needsDisconnect(); }));
}
