#include "monitor_session.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTimer>
#include <bitset>
#include <map>
#include <stdexcept>
#include <zmq.hpp>

#include "replay_log.h"

namespace {
constexpr int TimerPeriodMs = 20;
constexpr int RequestTimeoutMs = 1000;
constexpr int DisconnectTimeoutMs = 3000;
constexpr int StatusPeriodMs = 80;
constexpr int BlackboardPeriodMs = 600;
constexpr int HooksPeriodMs = 1500;
constexpr int TransitionsPeriodMs = 20;
constexpr int PublisherBatchLimit = 64;
constexpr int TransitionBufferLimit = 1000;
constexpr qint64 MaxFrameBytes = 32 * 1024 * 1024;

using namespace BT::Monitor;

std::optional<std::vector<QByteArray>> readMessage(zmq::socket_t& socket) {
  zmq::message_t frame;
  if (!socket.recv(frame, zmq::recv_flags::dontwait)) {
    return std::nullopt;
  }
  std::vector<QByteArray> frames;
  do {
    if (frames.size() >= 2 || frame.size() > MaxFrameBytes) {
      throw std::runtime_error("Invalid ZeroMQ message size");
    }
    frames.emplace_back(static_cast<const char*>(frame.data()),
                        static_cast<int>(frame.size()));
    if (!frame.more()) {
      return frames;
    }
  } while (socket.recv(frame, zmq::recv_flags::dontwait));

  throw std::runtime_error("Incomplete ZeroMQ message");
}

QByteArray hookPayload(int uid, int position, QJsonObject fields = {}) {
  fields.insert("uid", uid);
  fields.insert("position", position);
  return QJsonDocument(fields).toJson(QJsonDocument::Compact);
}

QByteArray hookTreeIdentity(const RuntimeTree& tree) {
  QJsonArray forest;
  for (const auto& subtree : tree.subtrees) {
    QJsonArray nodes;
    for (const auto& node : subtree.tree.nodes()) {
      QJsonArray children;
      for (const auto index : node.children_index) {
        children.append(index);
      }
      QJsonArray ports;
      for (const auto& [key, value] : node.ports_mapping) {
        ports.append(QJsonArray{key, value});
      }
      nodes.append(QJsonArray{node.model.registration_ID, node.instance_name,
                              static_cast<int>(node.model.type), children,
                              ports});
    }
    forest.append(nodes);
  }
  const QJsonArray document{tree.subtrees.front().name, forest};
  return QCryptographicHash::hash(
             QJsonDocument(document).toJson(QJsonDocument::Compact),
             QCryptographicHash::Sha256)
      .toHex();
}

bool validHookOptions(const QJsonObject& hook, bool supports_dummy_hooks) {
  const int mode = hook.value("mode").toInt(-1);
  const auto status = hook.value("desired_status").toString();
  const bool dummy =
      mode == static_cast<int>(MonitorSession::HookMode::DUMMY) &&
      supports_dummy_hooks && hook.value("position").toInt(-1) == 0;
  return (mode == static_cast<int>(MonitorSession::HookMode::BREAKPOINT) ||
          mode == static_cast<int>(MonitorSession::HookMode::REPLACE) ||
          dummy) &&
         (status == "SUCCESS" || status == "FAILURE" ||
          (status == "SKIPPED" &&
           mode == static_cast<int>(MonitorSession::HookMode::BREAKPOINT))) &&
         hook.value("enabled").isBool() && hook.value("once").isBool();
}

NodeStatus visualStatus(int wire_status) {
  // The publisher marks nodes that went idle with 10 + their last status.
  // Keep that outcome visible between ticks while waiting for a new snapshot.
  return static_cast<NodeStatus>(wire_status >= 10 ? wire_status - 10
                                                   : wire_status);
}

bool validStatus(int status) {
  return status >= static_cast<int>(NodeStatus::IDLE) &&
         status <= static_cast<int>(NodeStatus::SKIPPED);
}

bool needsPayload(RequestType type, const QByteArray& request) {
  return type == FULLTREE || type == STATUS || type == BLACKBOARD ||
         type == HOOKS_DUMP || type == GET_TRANSITIONS ||
         (type == TOGGLE_RECORDING && request == "start");
}

QString endpoint(QString host, unsigned port) {
  if (host.contains(':') && !host.startsWith('[')) {
    host = '[' + host + ']';
  }
  return QStringLiteral("tcp://%1:%2").arg(host).arg(port);
}
}  // namespace

struct MonitorSession::Transport {
  zmq::context_t context{1};
  zmq::socket_t request;
  zmq::socket_t subscriber;
};

MonitorSession::MonitorSession(QObject* parent)
    : QObject(parent),
      _transport(std::make_unique<Transport>()),
      _timer(new QTimer(this)) {
  _timer->setInterval(TimerPeriodMs);
  connect(_timer, &QTimer::timeout, this, &MonitorSession::tick);
}

MonitorSession::~MonitorSession() {
  if (_record_file && _recording != Recording::Starting) {
    // Keep batches already drained if the window closes before Stop completes.
    _record_file->commit();
  }
}

void MonitorSession::connectToPublisher(const QString& host, unsigned port,
                                        int handshake_timeout_ms) {
  if (_state != State::Disconnected) {
    return;
  }
  if (host.isEmpty() || host.contains('/') || host.contains(QChar::Null) ||
      port == 0 || port >= 65535) {
    emit activityChanged(
        tr("Enter a host and a server port between 1 and 65534."));
    return;
  }
  ++_revision;
  _load_tree_timeout_ms = handshake_timeout_ms;
  try {
    auto& request = _transport->request;
    auto& subscriber = _transport->subscriber;
    request = zmq::socket_t(_transport->context, zmq::socket_type::req);
    subscriber = zmq::socket_t(_transport->context, zmq::socket_type::sub);
    for (auto* socket : {&request, &subscriber}) {
      socket->set(zmq::sockopt::linger, 0);
      socket->set(zmq::sockopt::ipv6, 1);
      socket->set(zmq::sockopt::maxmsgsize, int64_t(MaxFrameBytes));
    }
    request.set(zmq::sockopt::immediate, 1);
    subscriber.set(zmq::sockopt::subscribe, "");
    subscriber.connect(endpoint(host, port + 1).toStdString());
    const auto address = endpoint(host, port);
    request.connect(address.toStdString());

    _state = State::Connecting;
    _clock.start();
    _last_status = -StatusPeriodMs;
    _last_hooks = -HooksPeriodMs;
    _last_blackboard = -BlackboardPeriodMs;
    enqueue(FULLTREE, {}, [this](const QByteArray& payload) {
      auto tree = parseRuntimeTree(payload);
      // The publisher reports only the runtime's major and minor version.
      const auto expected =
          QString::fromLatin1(BT::LibraryVersionString()).section('.', 0, 1);
      if (tree.library_version != expected) {
        throw std::runtime_error(
            tr("Expected BehaviorTree.CPP %1 publisher. The executor reports "
               "%2.")
                .arg(expected, tree.library_version.isEmpty()
                                   ? tr("no version")
                                   : tree.library_version)
                .toStdString());
      }
      _tree = std::move(tree);
      _tree_xml = payload;
      _state = State::Connected;
      emit treeAvailable();
      emit stateChanged(_state);
    });
    emit activityChanged({});
    emit stateChanged(_state, address);
    _timer->start();
  } catch (const std::exception& error) {
    closeConnection(
        tr("Connection failed: %1").arg(QString::fromUtf8(error.what())));
  }
}

void MonitorSession::observe(Observation observation,
                             const QString& blackboard) {
  if (_observation == observation && _blackboard_scope == blackboard) {
    return;
  }
  _observation = observation;
  _blackboard_scope = blackboard;
  _last_blackboard = _clock.isValid() ? _clock.elapsed() - BlackboardPeriodMs
                                      : -BlackboardPeriodMs;
  _last_hooks =
      _clock.isValid() ? _clock.elapsed() - HooksPeriodMs : -HooksPeriodMs;
  _blackboard_snapshot.clear();
}

void MonitorSession::disconnectGracefully() {
  if (_state == State::Disconnected || _state == State::Disconnecting) {
    return;
  }
  if (_state == State::Connecting) {
    closeConnection();
    return;
  }
  _state = State::Disconnecting;
  _disconnect_deadline = _clock.elapsed() + DisconnectTimeoutMs;
  // In-flight commands receive their reply before cleanup uses their results.
  emit stateChanged(_state);
}

void MonitorSession::closeConnection(const QString& message) {
  _timer->stop();
  _queue.clear();
  _pending.reset();
  _state = State::Disconnected;
  _transport->request.close();
  _transport->subscriber.close();
  _sent = false;
  _tree_id.clear();
  _tree_xml.clear();
  _tree = {};
  _wire_status.clear();
  _owned_hooks.clear();
  _paused_hooks.clear();
  _resume_in_flight.reset();
  _early_notifications.clear();
  _blackboard_snapshot.clear();
  _hook_snapshot = {};
  _messages = 0;
  if (_recording != Recording::Inactive) {
    finishRecording(message.isEmpty() ? tr("Recording stopped on disconnect.")
                                      : message);
  } else if (!message.isEmpty()) {
    emit activityChanged(message);
  }
  emit stateChanged(_state);
}

void MonitorSession::enqueue(RequestType type, QByteArray body,
                             OnReply on_reply, std::set<int> installing_uids) {
  _queue.push_back(
      {type, std::move(body), std::move(on_reply), std::move(installing_uids)});
}

void MonitorSession::tick() {
  if (_state == State::Disconnecting &&
      _clock.elapsed() >= _disconnect_deadline) {
    closeConnection(tr("The executor did not confirm shutdown cleanup."));
    return;
  }
  try {
    if (!_pending && _queue.empty()) {
      schedulePoll();
    }
    if (_state != State::Disconnected) {
      processRequest();
    }
    if (_state == State::Connected) {
      receivePublisher();
    }
  } catch (const std::exception& error) {
    closeConnection(tr("Monitor connection ended: %1")
                        .arg(QString::fromUtf8(error.what())));
  }
}

void MonitorSession::schedulePoll() {
  const auto now = _clock.elapsed();
  if (_state == State::Disconnecting) {
    if (_recording == Recording::Active) {
      stopRecording();
    } else if (!_owned_hooks.empty()) {
      const auto [uid, position] = *_owned_hooks.begin();
      _owned_hooks.erase(_owned_hooks.begin());
      enqueue(HOOK_REMOVE, hookPayload(uid, position));
    } else {
      closeConnection({});
    }
  } else if (_state == State::Connected) {
    if (_recording == Recording::Active &&
        now - _last_transitions >= TransitionsPeriodMs) {
      _last_transitions = now;
      fetchTransitions(false);
    }
    if (now - _last_status >= StatusPeriodMs) {
      _last_status = now;
      enqueue(STATUS, {}, [this](const QByteArray& payload) {
        if (_state == State::Connected) {
          receiveStatus(payload);
        }
      });
    }
    if (_observation == Observation::Blackboard &&
        now - _last_blackboard >= BlackboardPeriodMs) {
      _last_blackboard = now;
      refreshBlackboard();
    }
    if (_observation == Observation::Hooks &&
        now - _last_hooks >= HooksPeriodMs) {
      _last_hooks = now;
      refreshHooks();
    }
  }
}

void MonitorSession::processRequest() {
  if (!_pending) {
    if (_queue.empty()) {
      return;
    }
    _pending = std::move(_queue.front());
    _queue.pop_front();
    _request_deadline =
        _clock.elapsed() + (_state == State::Connecting ? _load_tree_timeout_ms
                                                        : RequestTimeoutMs);
    _sent = false;
    RequestHeader header;
    header.type = _pending->type;
    header.unique_id = ++_next_request_id;
    _request_header = QByteArray::fromStdString(SerializeHeader(header));
  }
  if (!_sent) {
    const bool has_body = !_pending->payload.isNull();
    const auto first =
        zmq::buffer(_request_header.constData(), _request_header.size());
    auto flags = zmq::send_flags::dontwait;
    if (has_body) {
      flags = flags | zmq::send_flags::sndmore;
    }
    _sent = _transport->request.send(first, flags).has_value();
    if (_sent && has_body &&
        !_transport->request.send(zmq::buffer(_pending->payload.constData(),
                                              _pending->payload.size()),
                                  zmq::send_flags::dontwait)) {
      throw std::runtime_error("Could not send request payload");
    }
  }

  auto frames = _sent ? readMessage(_transport->request) : std::nullopt;
  if (!frames) {
    if (_clock.elapsed() >= _request_deadline) {
      throw std::runtime_error("Executor did not reply before the timeout");
    }
    return;
  }
  auto request = std::move(*_pending);
  _pending.reset();
  auto& header = frames->front();

  if (header == "error" && frames->size() == 2) {
    auto message = QString::fromUtf8(frames->back());
    if (request.type == FULLTREE || request.type == STATUS) {
      throw std::runtime_error(message.toStdString());
    }
    if (request.type == TOGGLE_RECORDING ||
        (request.type == GET_TRANSITIONS &&
         _recording == Recording::Stopping)) {
      finishRecording(message);
    }
    if (request.type == BREAKPOINT_UNLOCK && _resume_in_flight) {
      _early_notifications.erase(_resume_in_flight->first);
      _resume_in_flight.reset();
      emit hooksChanged();
      refreshHooks();
    }
    for (const int uid : request.installing_uids) {
      _early_notifications.erase(uid);
    }
    emit activityChanged(message);
    return;
  }
  if (header.size() != static_cast<int>(ReplyHeader::size()) ||
      header.mid(1, RequestHeader::size() - 1) != _request_header.mid(1) ||
      (needsPayload(request.type, request.payload) && frames->size() != 2)) {
    throw std::runtime_error("Invalid BehaviorTree.CPP 4 reply");
  }

  const auto reply_protocol = static_cast<uint8_t>(header.front());
  if (reply_protocol != kProtocolID) {
    throw std::runtime_error("Unsupported Groot2 publisher protocol version");
  }
  const auto tree_id = header.mid(RequestHeader::size());
  if (!_tree_id.isEmpty() && tree_id != _tree_id) {
    throw std::runtime_error(
        "Executor changed; reconnect to load its new tree");
  }
  _tree_id = tree_id;
  if (request.on_reply) {
    request.on_reply(frames->size() == 2 ? frames->back() : QByteArray{});
  }
}

void MonitorSession::receivePublisher() {
  for (int i = 0; i < PublisherBatchLimit; ++i) {
    auto parts = readMessage(_transport->subscriber);
    if (!parts) {
      return;
    }
    const auto& header = parts->front();
    if (parts->size() != 2 ||
        header.size() != static_cast<int>(RequestHeader::size()) ||
        static_cast<uint8_t>(header[0]) != kProtocolID ||
        header[1] != BREAKPOINT_REACHED) {
      continue;
    }
    bool valid_uid = false;
    const auto uid = parts->back().toUShort(&valid_uid);
    if (valid_uid) {
      hitHook(uid);
    }
  }
}

void MonitorSession::receiveStatus(const QByteArray& payload) {
  if (payload.size() % 3 != 0 ||
      static_cast<size_t>(payload.size() / 3) != _tree.nodes_by_uid.size()) {
    throw std::runtime_error("Invalid BehaviorTree.CPP 4 status snapshot");
  }

  std::vector<std::pair<int, int>> statuses;
  statuses.reserve(payload.size() / 3);
  std::bitset<65536> seen;
  const char* data = payload.constData();
  for (int offset = 0; offset < payload.size(); offset += 3) {
    uint16_t uid = 0;
    // Status snapshots use the same byte order as the protocol header.
    Deserialize(data, offset, uid);
    if (!_tree.nodes_by_uid.count(uid)) {
      throw std::runtime_error("Unknown node UID in status snapshot");
    }
    if (seen.test(uid)) {
      throw std::runtime_error("Duplicate node UID in status snapshot");
    }
    seen.set(uid);
    const auto encoded = static_cast<uint8_t>(data[offset + 2]);
    if (!validStatus(encoded) && (encoded < 10 || !validStatus(encoded - 10))) {
      throw std::runtime_error("Unknown BehaviorTree.CPP 4 node status");
    }
    statuses.emplace_back(uid, encoded);
  }
  std::vector<StatusChange> changes;
  for (const auto& [uid, status] : statuses) {
    auto old = _wire_status.find(uid);
    const bool initial = old == _wire_status.end();
    if (initial || old->second != status) {
      _wire_status.insert_or_assign(uid, status);
      changes.push_back({uid, visualStatus(status), status >= 10, initial});
    }
  }
  emit statusReceived(changes, _clock.elapsed(), ++_messages);
}

void MonitorSession::refreshBlackboard() {
  if (_blackboard_scope.isEmpty()) {
    return;
  }
  const auto scope = _blackboard_scope;
  enqueue(BLACKBOARD, scope.toUtf8(), [this, scope](const QByteArray& payload) {
    if (_observation != Observation::Blackboard || scope != _blackboard_scope ||
        payload == _blackboard_snapshot) {
      return;
    }
    const auto* begin = reinterpret_cast<const uint8_t*>(payload.constData());
    auto values = nlohmann::json::from_msgpack(begin, begin + payload.size());
    if (!values.is_null() && !values.is_object()) {
      throw std::runtime_error("Invalid Blackboard snapshot");
    }
    _blackboard_snapshot = payload;
    emit blackboardReceived(values);
  });
}

std::vector<MonitorSession::Hook> MonitorSession::hooks() const {
  std::vector<Hook> hooks;
  hooks.reserve(_hook_snapshot.size());
  for (const auto value : _hook_snapshot) {
    const auto item = value.toObject();
    const HookKey key{item.value("uid").toInt(-1),
                      item.value("position").toInt(-1)};
    if (validHookKey(key)) {
      hooks.push_back({key, static_cast<HookMode>(item.value("mode").toInt()),
                       item.value("desired_status").toString(),
                       item.value("enabled").toBool(),
                       item.value("once").toBool(),
                       _paused_hooks.count(key) != 0});
    }
  }
  return hooks;
}

bool MonitorSession::validHookKey(HookKey key) const {
  return key.second >= 0 && key.second <= 1 &&
         _tree.nodes_by_uid.count(key.first);
}

bool MonitorSession::canResume(HookKey key) const {
  return _state == State::Connected && !_resume_in_flight &&
         _paused_hooks.count(key);
}

void MonitorSession::refreshHooks() {
  enqueue(HOOKS_DUMP, {},
          [this](const QByteArray& payload) { receiveHooks(payload); });
}

void MonitorSession::receiveHooks(const QByteArray& payload) {
  const auto document = QJsonDocument::fromJson(payload);
  if (!document.isArray()) {
    throw std::runtime_error("Invalid executor hook list");
  }
  if (_hook_snapshot != document.array()) {
    _hook_snapshot = document.array();
    std::set<HookKey> active;
    for (const auto value : _hook_snapshot) {
      const auto hook = value.toObject();
      active.emplace(hook.value("uid").toInt(), hook.value("position").toInt());
    }
    for (auto* hooks : {&_paused_hooks, &_owned_hooks}) {
      for (auto it = hooks->begin(); it != hooks->end();) {
        it = active.count(*it) ? std::next(it) : hooks->erase(it);
      }
    }
    emit hooksChanged();
  }
}

void MonitorSession::hitHook(int uid) {
  if (_pending && _sent && _pending->installing_uids.count(uid)) {
    _early_notifications.insert(uid);
    return;
  }
  std::optional<HookKey> breakpoint;
  for (const auto value : _hook_snapshot) {
    const auto hook = value.toObject();
    const HookKey key{hook.value("uid").toInt(-1),
                      hook.value("position").toInt(-1)};
    if (key.first == uid && validHookKey(key) &&
        hook.value("mode").toInt() == static_cast<int>(HookMode::BREAKPOINT)) {
      if (breakpoint) {
        emit activityChanged(
            tr("Breakpoint at node %1. Select the phase to resume.").arg(uid));
        return;
      }
      breakpoint = key;
    }
  }
  if (!breakpoint) {
    return;
  }
  if (_pending && _pending->type == BREAKPOINT_UNLOCK &&
      _resume_in_flight == breakpoint) {
    _early_notifications.insert(uid);
    return;
  }
  if (_paused_hooks.insert(*breakpoint).second) {
    emit hooksChanged();
    emit breakpointReached(*breakpoint);
  }
}

void MonitorSession::setHook(HookKey key, HookMode kind, NodeStatus result,
                             bool once) {
  if (_state != State::Connected || !validHookKey(key)) {
    return;
  }
  const auto [uid, position] = key;
  if (_paused_hooks.count(key)) {
    emit activityChanged(
        tr("Resume the paused breakpoint before changing its hook."));
    return;
  }
  const int mode = static_cast<int>(kind);
  const bool dummy = mode == static_cast<int>(MonitorSession::HookMode::DUMMY);
  const auto desired = QString::fromStdString(BT::toStr(result));
  if (mode != static_cast<int>(MonitorSession::HookMode::BREAKPOINT) &&
      desired == "SKIPPED") {
    emit activityChanged(tr("Choose Success or Failure for a replacement."));
    return;
  }
  if ((kind != HookMode::BREAKPOINT && kind != HookMode::REPLACE && !dummy) ||
      (dummy && (!_tree.supports_dummy_hooks || position != 0)) ||
      (result != NodeStatus::SUCCESS && result != NodeStatus::FAILURE &&
       !(kind == HookMode::BREAKPOINT && result == NodeStatus::SKIPPED))) {
    emit activityChanged(tr("Invalid hook options for this executor."));
    return;
  }
  for (const auto value : _hook_snapshot) {
    const auto hook = value.toObject();
    if (hook.value("uid").toInt(-1) == uid &&
        hook.value("position").toInt(-1) != position &&
        (mode == static_cast<int>(MonitorSession::HookMode::BREAKPOINT) ||
         hook.value("mode").toInt() ==
             static_cast<int>(MonitorSession::HookMode::BREAKPOINT))) {
      // The notifier identifies only the node, so two hooks at different
      // phases cannot reliably identify which interactive hook suspended it.
      emit activityChanged(
          tr("Remove the hook at the other phase before using a breakpoint."));
      return;
    }
  }
  installHooks(QJsonArray{QJsonObject{{"uid", uid},
                                      {"position", position},
                                      {"mode", mode},
                                      {"enabled", true},
                                      {"once", once},
                                      {"desired_status", desired}}},
               dummy ? tr("Dummy installed.") : tr("Hook installed."));
}

void MonitorSession::installHooks(const QJsonArray& commands,
                                  const QString& message) {
  auto payload = QJsonDocument(commands).toJson(QJsonDocument::Compact);
  if (payload.size() > MaxFrameBytes) {
    emit activityChanged(
        tr("The hook configuration exceeds the publisher message size limit."));
    return;
  }
  std::set<int> installing_uids;
  for (const auto command : commands) {
    installing_uids.insert(command.toObject().value("uid").toInt());
  }
  enqueue(
      HOOK_INSERT, payload,
      [this, commands, message](const QByteArray&) {
        std::set<int> early;
        for (const auto& value : commands) {
          const auto hook = value.toObject();
          const HookKey key{hook.value("uid").toInt(),
                            hook.value("position").toInt()};
          _owned_hooks.insert(key);
          _paused_hooks.erase(key);
          for (int i = 0; i < _hook_snapshot.size(); ++i) {
            const auto previous = _hook_snapshot.at(i).toObject();
            if (previous.value("uid").toInt(-1) == key.first &&
                previous.value("position").toInt(-1) == key.second) {
              _hook_snapshot.removeAt(i);
              break;
            }
          }
          _hook_snapshot.append(hook);
          if (_early_notifications.erase(key.first)) {
            early.insert(key.first);
          }
        }
        emit hooksChanged();
        emit activityChanged(message);
        for (const auto uid : early) {
          hitHook(uid);
        }
      },
      std::move(installing_uids));
}

void MonitorSession::saveHooks(const QString& path) {
  if (_state != State::Connected || path.isEmpty()) {
    return;
  }

  enqueue(HOOKS_DUMP, {}, [this, path](const QByteArray& response) {
    receiveHooks(response);
    std::map<QString, int> subtrees;
    for (size_t i = 0; i < _tree.subtrees.size(); ++i) {
      subtrees.emplace(_tree.subtrees[i].name, static_cast<int>(i));
    }
    QJsonArray saved;
    for (const auto& value : _hook_snapshot) {
      auto hook = value.toObject();
      const auto location = _tree.nodes_by_uid.find(hook.take("uid").toInt(-1));
      const int position = hook.value("position").toInt(-1);
      if (location == _tree.nodes_by_uid.end() || position < 0 ||
          position > 1 || !validHookOptions(hook, _tree.supports_dummy_hooks)) {
        emit activityChanged(
            tr("The executor returned a hook that Workbench cannot save."));
        return;
      }
      hook.insert("tree", location->second.tree);
      hook.insert("subtree", subtrees.at(location->second.tree));
      hook.insert("index", location->second.index);
      saved.append(hook);
    }
    const QJsonObject profile{
        {"format", "bt-workbench-hooks"},
        {"version", 1},
        {"tree_signature", QString::fromLatin1(hookTreeIdentity(_tree))},
        {"hooks", saved}};
    const auto bytes = QJsonDocument(profile).toJson(QJsonDocument::Indented);
    if (bytes.size() > MaxFrameBytes) {
      emit activityChanged(tr(
          "The hook configuration exceeds the publisher message size limit."));
      return;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
        !file.commit()) {
      emit activityChanged(
          tr("Could not save hook configuration: %1").arg(file.errorString()));
      return;
    }
    emit activityChanged(tr("Hook configuration saved."));
  });
}

void MonitorSession::loadHooks(const QString& path) {
  if (_state != State::Connected || path.isEmpty()) {
    return;
  }
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    emit activityChanged(
        tr("Could not open hook configuration: %1").arg(file.errorString()));
    return;
  }
  if (file.size() > MaxFrameBytes) {
    emit activityChanged(
        tr("The hook configuration exceeds the publisher message size limit."));
    return;
  }
  const auto bytes = file.read(MaxFrameBytes + 1);
  if (bytes.size() > MaxFrameBytes) {
    emit activityChanged(
        tr("The hook configuration exceeds the publisher message size limit."));
    return;
  }
  QJsonParseError error;
  const auto profile = QJsonDocument::fromJson(bytes, &error).object();
  const auto hooks = profile.value("hooks");
  if (error.error != QJsonParseError::NoError ||
      profile.value("format").toString() != "bt-workbench-hooks" ||
      profile.value("version").toInt() != 1 || !hooks.isArray()) {
    emit activityChanged(tr("Invalid Workbench hook configuration."));
    return;
  }
  if (profile.value("tree_signature").toString().toLatin1() !=
      hookTreeIdentity(_tree)) {
    emit activityChanged(
        tr("This hook configuration describes a different runtime tree."));
    return;
  }

  std::map<std::pair<QString, int>, int> resolved_nodes;
  for (const auto& [uid, location] : _tree.nodes_by_uid) {
    resolved_nodes.emplace(std::pair{location.tree, location.index}, uid);
  }
  std::map<HookKey, QJsonObject> imported;
  for (const auto& value : hooks.toArray()) {
    auto hook = value.toObject();
    const auto subtree = hook.take("subtree").toInt(-1);
    if (subtree < 0 || static_cast<size_t>(subtree) >= _tree.subtrees.size()) {
      emit activityChanged(
          tr("The configuration contains an invalid subtree."));
      return;
    }
    const auto index = hook.take("index").toInt(-1);
    const auto node =
        resolved_nodes.find({_tree.subtrees[subtree].name, index});
    const auto position = hook.value("position").toInt(-1);
    if (hook.value("mode").toInt(-1) ==
            static_cast<int>(MonitorSession::HookMode::DUMMY) &&
        !_tree.supports_dummy_hooks) {
      emit activityChanged(
          tr("This hook configuration requires a dummy-capable executor."));
      return;
    }
    if (node == resolved_nodes.end() || position < 0 || position > 1 ||
        !validHookOptions(hook, _tree.supports_dummy_hooks)) {
      emit activityChanged(
          tr("The configuration contains an invalid node or hook."));
      return;
    }
    const HookKey key{node->second, position};
    // Only copy supported fields to the publisher, including the resolved UID.
    QJsonObject command{{"uid", key.first},
                        {"position", key.second},
                        {"mode", hook.value("mode")},
                        {"enabled", hook.value("enabled")},
                        {"once", hook.value("once")},
                        {"desired_status", hook.value("desired_status")}};
    if (!imported.emplace(key, std::move(command)).second) {
      emit activityChanged(tr("The configuration contains duplicate hooks."));
      return;
    }
  }

  enqueue(
      HOOKS_DUMP, {},
      [this, imported = std::move(imported)](const QByteArray& response) {
        if (_state != State::Connected) {
          return;
        }
        receiveHooks(response);
        std::map<HookKey, QJsonObject> merged;
        for (const auto& value : _hook_snapshot) {
          const auto hook = value.toObject();
          merged.emplace(HookKey{hook.value("uid").toInt(-1),
                                 hook.value("position").toInt(-1)},
                         hook);
        }
        QJsonArray changes;
        for (const auto& [key, command] : imported) {
          const auto current = merged.find(key);
          if (current != merged.end()) {
            if (current->second == command) {
              continue;
            }
            if (_paused_hooks.count(key) || !_owned_hooks.count(key)) {
              emit activityChanged(
                  tr("The configuration conflicts with a paused or "
                     "externally installed hook."));
              return;
            }
          }
          merged.insert_or_assign(key, command);
          changes.append(command);
        }
        for (const auto& [key, command] : imported) {
          const auto other = merged.find({key.first, 1 - key.second});
          if (other != merged.end() &&
              (command.value("mode").toInt() ==
                   static_cast<int>(MonitorSession::HookMode::BREAKPOINT) ||
               other->second.value("mode").toInt() ==
                   static_cast<int>(MonitorSession::HookMode::BREAKPOINT))) {
            emit activityChanged(
                tr("A saved breakpoint conflicts with a hook at the node's "
                   "other phase."));
            return;
          }
        }
        if (changes.isEmpty()) {
          emit activityChanged(
              tr("The saved hook configuration is already in effect."));
          return;
        }
        installHooks(changes, tr("Hook configuration loaded."));
      });
}

void MonitorSession::removeHook(HookKey key) {
  if (_state != State::Connected || !validHookKey(key)) {
    return;
  }
  enqueue(HOOK_REMOVE, hookPayload(key.first, key.second),
          [this, key](const QByteArray&) {
            _owned_hooks.erase(key);
            _paused_hooks.erase(key);
            refreshHooks();
            emit activityChanged(tr("Hook removed."));
          });
}

void MonitorSession::resumeHook(HookKey key, NodeStatus result, bool once) {
  if (!canResume(key) ||
      (result != NodeStatus::SUCCESS && result != NodeStatus::FAILURE &&
       result != NodeStatus::SKIPPED)) {
    return;
  }
  auto payload = hookPayload(
      key.first, key.second,
      {{"desired_status", QString::fromStdString(BT::toStr(result))},
       {"remove_when_done", once}});
  _resume_in_flight = key;
  emit hooksChanged();
  enqueue(BREAKPOINT_UNLOCK, payload, [this, key](const QByteArray&) {
    _resume_in_flight.reset();
    _paused_hooks.erase(key);
    emit hooksChanged();
    emit activityChanged(tr("Breakpoint resumed."));
    if (_early_notifications.erase(key.first)) {
      hitHook(key.first);
    }
  });
}

void MonitorSession::startRecording(const QString& path) {
  if (_state != State::Connected || _recording != Recording::Inactive ||
      path.isEmpty()) {
    return;
  }
  _record_file = std::make_unique<QSaveFile>(path);
  if (!_record_file->open(QIODevice::WriteOnly)) {
    emit activityChanged(_record_file->errorString());
    _record_file.reset();
    return;
  }

  _recording = Recording::Starting;
  _record_count = 0;
  _record_buffer_full = false;
  emit recordingChanged();
  enqueue(
      TOGGLE_RECORDING, QByteArrayLiteral("start"),
      [this](const QByteArray& payload) {
        bool valid = false;
        const auto epoch = payload.toLongLong(&valid);
        const auto header = Replay::fileHeader(_tree_xml, epoch);
        _recording = Recording::Active;
        if (!valid || header.isEmpty() ||
            _record_file->write(header) != header.size()) {
          _record_file.reset();
          emit activityChanged(tr("Could not write the execution log header."));
          stopRecording();
          return;
        }
        _last_transitions = -TransitionsPeriodMs;
        emit activityChanged(tr("Recording transitions…"));
        emit recordingChanged();
      });
}

void MonitorSession::stopRecording() {
  if (_recording != Recording::Active) {
    return;
  }
  _recording = Recording::Stopping;
  emit recordingChanged();
  enqueue(TOGGLE_RECORDING, QByteArrayLiteral("stop"),
          [this](const QByteArray&) { fetchTransitions(true); });
}

void MonitorSession::fetchTransitions(bool final_batch) {
  enqueue(GET_TRANSITIONS, {}, [this, final_batch](const QByteArray& payload) {
    appendTransitions(payload);
    if (final_batch) {
      finishRecording();
    }
  });
}

void MonitorSession::appendTransitions(const QByteArray& payload) {
  if (!_record_file) {
    return;
  }
  const auto count = payload.size() / Replay::V4TransitionBytes;
  if (payload.size() % Replay::V4TransitionBytes != 0 ||
      count > TransitionBufferLimit) {
    throw std::runtime_error("Invalid execution log transition batch");
  }
  for (int offset = 0; offset < payload.size();
       offset += Replay::V4TransitionBytes) {
    uint16_t uid = 0;
    Deserialize(payload.constData(), offset + 6, uid);
    const auto status = static_cast<uint8_t>(payload[offset + 8]);
    if (!validStatus(status) || _tree.nodes_by_uid.count(uid) != 1) {
      throw std::runtime_error("Invalid transition in the execution log");
    }
  }
  if (_record_file->write(payload) != payload.size()) {
    emit activityChanged(_record_file->errorString());
    _record_file.reset();
    stopRecording();
    return;
  }
  _record_count += count;
  if (count == TransitionBufferLimit) {
    _record_buffer_full = true;
    emit activityChanged(
        tr("The publisher buffer filled. Some transitions may be missing."));
  }
}

void MonitorSession::finishRecording(const QString& message) {
  if (_record_file) {
    if (_recording != Recording::Starting) {
      auto summary = tr("Saved %1 transitions.").arg(_record_count);
      if (_record_buffer_full) {
        summary += tr(" The publisher buffer filled during recording.");
      }
      if (!message.isEmpty()) {
        summary = message + ' ' + summary;
      }
      if (!_record_file->commit()) {
        summary = _record_file->errorString();
      }
      emit activityChanged(summary);
    }
    _record_file.reset();
  }
  _recording = Recording::Inactive;
  emit recordingChanged();
}
