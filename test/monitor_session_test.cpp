#include "bt_editor/monitor_session.h"

#include <gtest/gtest.h>

#include <QFile>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>
#include <array>
#include <zmq_addon.hpp>

#include "bt_editor/btlog_codec.h"
#include "bt_editor/replay_log.h"

namespace {
using namespace BT::Monitor;
using State = MonitorSession::State;
using Recording = MonitorSession::Recording;

constexpr auto TreeXml = R"(<root BTCPP_format="4" BTCPP_version="4.11">
  <BehaviorTree ID="Main"><AlwaysSuccess _uid="1"/></BehaviorTree>
</root>)";
constexpr uint16_t NodeUid = 1;

QByteArray snapshot(uint16_t uid = NodeUid) {
  QByteArray status(3, 0);
  Serialize(status.data(), 0, uid);
  return status;
}

class LoopbackPublisher {
 public:
  struct Request {
    RequestHeader header;
    QByteArray payload;
  };

  LoopbackPublisher() {
    for (int attempt = 0; attempt < 20; ++attempt) {
      port = static_cast<unsigned>(
          QRandomGenerator::global()->bounded(20000, 60000));
      try {
        _reply = zmq::socket_t(_context, zmq::socket_type::rep);
        _notify = zmq::socket_t(_context, zmq::socket_type::xpub);
        _reply.set(zmq::sockopt::linger, 0);
        _notify.set(zmq::sockopt::linger, 0);
        _reply.bind("tcp://127.0.0.1:" + std::to_string(port));
        _notify.bind("tcp://127.0.0.1:" + std::to_string(port + 1));
        return;
      } catch (const zmq::error_t& error) {
        if (error.num() != EADDRINUSE) {
          throw;
        }
        _reply.close();
        _notify.close();
      }
    }
    throw std::runtime_error("No free ports for the loopback publisher");
  }

  std::optional<Request> receive() {
    zmq::multipart_t frames;
    if (!QTest::qWaitFor([&] { return frames.recv(_reply, ZMQ_DONTWAIT); },
                         700)) {
      return std::nullopt;
    }
    if (frames.empty() || frames.size() > 2 ||
        frames[0].size() != RequestHeader::size()) {
      throw std::runtime_error("Invalid monitor request");
    }
    const auto header = DeserializeRequestHeader(frames[0].to_string());
    const auto payload =
        frames.size() == 2 ? frames[1].to_string() : std::string{};
    return Request{header, QByteArray::fromStdString(payload)};
  }

  bool reply(const RequestHeader& request, QByteArray payload = {},
             TreeUniqueUUID tree = {}) {
    zmq::multipart_t frames;
    frames.addstr(SerializeHeader(ReplyHeader{request, tree}));
    if (!payload.isNull()) {
      frames.addmem(payload.constData(), payload.size());
    }
    return frames.send(_reply, ZMQ_DONTWAIT);
  }

  bool replyWithExtraFrame(const RequestHeader& request) {
    zmq::multipart_t frames;
    frames.addstr(SerializeHeader(ReplyHeader{request, {}}));
    frames.addstr(snapshot().toStdString());
    frames.addstr("unexpected frame");
    return frames.send(_reply, ZMQ_DONTWAIT);
  }

  bool waitForSubscriber() {
    zmq::message_t subscription;
    return QTest::qWaitFor([&] {
      return _notify.recv(subscription, zmq::recv_flags::dontwait).has_value();
    });
  }

  bool notifyBreakpoint() {
    RequestHeader header;
    header.type = BREAKPOINT_REACHED;
    zmq::multipart_t frames;
    frames.addstr(SerializeHeader(header));
    frames.addstr(std::to_string(NodeUid));
    return frames.send(_notify, ZMQ_DONTWAIT);
  }

  unsigned port = 0;

 private:
  zmq::context_t _context{1};
  zmq::socket_t _reply;
  zmq::socket_t _notify;
};

class MonitorSessionTest : public ::testing::Test {
 protected:
  void SetUp() override {
    QObject::connect(&session, &MonitorSession::activityChanged, &session,
                     [this](const QString& text) { activity = text; });
    session.connectToPublisher("127.0.0.1", publisher.port);
    const auto request = publisher.receive();
    ASSERT_TRUE(request);
    ASSERT_EQ(request->header.type, FULLTREE);
    ASSERT_TRUE(publisher.reply(request->header, TreeXml));
    ASSERT_TRUE(
        QTest::qWaitFor([&] { return session.state() == State::Connected; }));
    ASSERT_EQ(session.tree().nodes_by_uid.count(NodeUid), 1u);
  }

  // Respond to routine observations while waiting for the explicit request.
  std::optional<LoopbackPublisher::Request> waitFor(RequestType type) {
    for (int i = 0; i < 10; ++i) {
      const auto request = publisher.receive();
      if (!request || request->header.type == type) {
        return request;
      }
      QByteArray payload;
      switch (request->header.type) {
        case STATUS:
          payload = snapshot();
          break;
        case HOOKS_DUMP:
          payload = "[]";
          break;
        case GET_TRANSITIONS:
          payload = QByteArrayLiteral("");
          break;
        default:
          ADD_FAILURE() << "Unexpected request "
                        << ToString(request->header.type);
          return std::nullopt;
      }
      if (!publisher.reply(request->header, payload)) {
        ADD_FAILURE() << "Could not reply to "
                      << ToString(request->header.type);
        return std::nullopt;
      }
    }
    return std::nullopt;
  }

  LoopbackPublisher publisher;
  MonitorSession session;
  QString activity;
};

TEST_F(MonitorSessionTest, observesWithoutChangingExecution) {
  int status_count = 0;
  QObject::connect(
      &session, &MonitorSession::statusReceived, &session,
      [&](const auto&, qint64, int snapshots) { status_count = snapshots; });
  session.observe(MonitorSession::Observation::Hooks);
  for (const auto type : {STATUS, HOOKS_DUMP}) {
    const auto request = publisher.receive();
    ASSERT_TRUE(request);
    ASSERT_EQ(request->header.type, type);
    const auto payload = type == STATUS ? snapshot() : QByteArrayLiteral("[]");
    ASSERT_TRUE(publisher.reply(request->header, payload));
  }
  ASSERT_EQ(status_count, 1);
  ASSERT_TRUE(session.hooks().empty());
  session.disconnectGracefully();
  ASSERT_TRUE(
      QTest::qWaitFor([&] { return session.state() == State::Disconnected; }));
  ASSERT_TRUE(session.tree().subtrees.empty());
}

struct InvalidReplyCase {
  const char* name;
  const char* message;
};

class InvalidMonitorReply
    : public MonitorSessionTest,
      public ::testing::WithParamInterface<InvalidReplyCase> {};

TEST_P(InvalidMonitorReply, invalidatesTheConnectedTree) {
  const auto request = publisher.receive();
  ASSERT_TRUE(request);
  ASSERT_EQ(request->header.type, STATUS);
  auto header = request->header;
  auto payload = snapshot();
  TreeUniqueUUID tree{};
  const auto name = std::string_view(GetParam().name);
  if (name == "WrongRequestId") {
    ++header.unique_id;
  } else if (name == "WrongRequestType") {
    header.type = FULLTREE;
  } else if (name == "MissingPayload") {
    payload = QByteArray{};
  } else if (name == "DifferentTree") {
    tree.front() = 'x';
  } else if (name == "ForeignUid") {
    payload = snapshot(NodeUid + 1);
  }
  ASSERT_TRUE(name == "ExtraFrame" ? publisher.replyWithExtraFrame(header)
                                   : publisher.reply(header, payload, tree));
  ASSERT_TRUE(
      QTest::qWaitFor([&] { return session.state() == State::Disconnected; }));
  ASSERT_TRUE(session.tree().nodes_by_uid.empty());
  EXPECT_TRUE(activity.contains(GetParam().message)) << qPrintable(activity);
}

INSTANTIATE_TEST_SUITE_P(
    MonitorSession, InvalidMonitorReply,
    ::testing::Values(
        InvalidReplyCase{"WrongRequestId", "Invalid BehaviorTree.CPP 4 reply"},
        InvalidReplyCase{"WrongRequestType",
                         "Invalid BehaviorTree.CPP 4 reply"},
        InvalidReplyCase{"MissingPayload", "Invalid BehaviorTree.CPP 4 reply"},
        InvalidReplyCase{"ExtraFrame", "Invalid ZeroMQ message size"},
        InvalidReplyCase{"DifferentTree", "Executor changed"},
        InvalidReplyCase{"ForeignUid", "Unknown node UID"}),
    [](const auto& info) { return info.param.name; });

TEST_F(MonitorSessionTest, drainsRecordingAndRemovesAnInFlightHook) {
  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto log_path = directory.filePath("execution.btlog");
  session.startRecording(log_path);
  auto request = waitFor(TOGGLE_RECORDING);
  ASSERT_TRUE(request);
  ASSERT_EQ(request->payload, QByteArray("start"));
  ASSERT_TRUE(publisher.reply(request->header, "1000"));
  ASSERT_TRUE(QTest::qWaitFor(
      [&] { return session.recording() == Recording::Active; }));

  const MonitorSession::HookKey key{NodeUid, 0};
  session.setHook(key, MonitorSession::HookMode::REPLACE, NodeStatus::SUCCESS,
                  false);
  request = waitFor(HOOK_INSERT);
  ASSERT_TRUE(request);
  session.disconnectGracefully();
  ASSERT_EQ(session.state(), State::Disconnecting);
  ASSERT_TRUE(publisher.reply(request->header));

  request = publisher.receive();
  ASSERT_TRUE(request);
  ASSERT_EQ(request->header.type, TOGGLE_RECORDING);
  ASSERT_EQ(request->payload, QByteArray("stop"));
  ASSERT_TRUE(publisher.reply(request->header));

  request = publisher.receive();
  ASSERT_TRUE(request);
  ASSERT_EQ(request->header.type, GET_TRANSITIONS);
  QByteArray transition(9, 0);
  qToLittleEndian(NodeUid, transition.data() + 6);
  transition[8] = static_cast<char>(NodeStatus::SUCCESS);
  ASSERT_TRUE(publisher.reply(request->header, transition));

  request = publisher.receive();
  ASSERT_TRUE(request);
  ASSERT_EQ(request->header.type, HOOK_REMOVE);
  ASSERT_EQ(request->payload, QByteArray("{\"position\":0,\"uid\":1}"));
  ASSERT_TRUE(publisher.reply(request->header));
  ASSERT_TRUE(
      QTest::qWaitFor([&] { return session.state() == State::Disconnected; }));
  QFile saved(log_path);
  ASSERT_TRUE(saved.open(QIODevice::ReadOnly));
  const auto log = Replay::read(saved.readAll());
  ASSERT_EQ(log.transitions.size(), 1u);
  EXPECT_EQ(log.transitions.front().status, NodeStatus::SUCCESS);
}

TEST_F(MonitorSessionTest, defersBreakpointNotificationsUntilAcknowledged) {
  ASSERT_TRUE(publisher.waitForSubscriber());
  int hits = 0;
  QObject::connect(&session, &MonitorSession::breakpointReached, &session,
                   [&](MonitorSession::HookKey) { ++hits; });
  const MonitorSession::HookKey key{NodeUid, 0};
  session.setHook(key, MonitorSession::HookMode::BREAKPOINT,
                  NodeStatus::SKIPPED, false);
  auto request = waitFor(HOOK_INSERT);
  ASSERT_TRUE(request);
  ASSERT_TRUE(publisher.notifyBreakpoint());
  QTest::qWait(80);
  ASSERT_EQ(hits, 0);
  ASSERT_TRUE(publisher.reply(request->header));
  ASSERT_TRUE(QTest::qWaitFor([&] { return hits == 1; }));
  ASSERT_TRUE(session.canResume(key));

  session.resumeHook(key, NodeStatus::SKIPPED, false);
  request = waitFor(BREAKPOINT_UNLOCK);
  ASSERT_TRUE(request);
  ASSERT_TRUE(publisher.notifyBreakpoint());
  QTest::qWait(80);
  ASSERT_EQ(hits, 1);
  ASSERT_FALSE(session.canResume(key));
  ASSERT_TRUE(publisher.reply(request->header));
  ASSERT_TRUE(QTest::qWaitFor([&] { return hits == 2; }));
  EXPECT_TRUE(session.canResume(key));
}

struct InvalidLogRecord {
  const char* name;
  const char* hex;
  const char* error;
};

class InvalidMonitorLog
    : public MonitorSessionTest,
      public ::testing::WithParamInterface<InvalidLogRecord> {};

TEST_P(InvalidMonitorLog, rejectsTheSameRecordAsReplayAndKeepsTheValidPrefix) {
  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto path = directory.filePath("execution.btlog");
  const auto valid = QByteArray::fromHex("010203040506010002");
  const auto invalid = QByteArray::fromHex(GetParam().hex);
  const auto complete = BtLog::writeHeader(TreeXml, 1000) + valid + invalid;
  try {
    Replay::read(complete);
    ADD_FAILURE() << "Replay accepted an invalid record";
  } catch (const std::runtime_error& error) {
    EXPECT_STREQ(error.what(), GetParam().error);
  }

  session.startRecording(path);
  auto request = waitFor(TOGGLE_RECORDING);
  ASSERT_TRUE(request);
  ASSERT_TRUE(publisher.reply(request->header, "1000"));
  request = waitFor(GET_TRANSITIONS);
  ASSERT_TRUE(request);
  ASSERT_TRUE(publisher.reply(request->header, valid));
  request = waitFor(GET_TRANSITIONS);
  ASSERT_TRUE(request);
  ASSERT_TRUE(publisher.reply(request->header, invalid));
  ASSERT_TRUE(
      QTest::qWaitFor([&] { return session.state() == State::Disconnected; }));
  EXPECT_TRUE(activity.contains(GetParam().error)) << qPrintable(activity);

  QFile saved(path);
  ASSERT_TRUE(saved.open(QIODevice::ReadOnly));
  const auto log = Replay::read(saved.readAll());
  ASSERT_EQ(log.transitions.size(), 1u);
  EXPECT_EQ(log.transitions.front().timeUsec, 0x060504030201);
  EXPECT_EQ(log.transitions.front().status, NodeStatus::SUCCESS);
}

INSTANTIATE_TEST_SUITE_P(
    MonitorSession, InvalidMonitorLog,
    ::testing::Values(
        InvalidLogRecord{"Truncated", "0102030405060100",
                         "The log ends with an incomplete transition"},
        InvalidLogRecord{"UnknownUid", "010203040506020002",
                         "A transition refers to an unknown node ID"},
        InvalidLogRecord{"UnknownStatus", "0102030405060100ff",
                         "The log contains an unknown node status"}),
    [](const auto& info) { return info.param.name; });
}  // namespace
