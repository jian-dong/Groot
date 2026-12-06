#ifndef MONITOR_SESSION_H
#define MONITOR_SESSION_H

#include <behaviortree_cpp/loggers/groot2_protocol.h>

#include <QElapsedTimer>
#include <QJsonArray>
#include <QObject>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <set>

#include "runtime_tree.h"

class QSaveFile;
class QTimer;

class MonitorSession : public QObject {
  Q_OBJECT

 public:
  enum class State { Disconnected, Connecting, Connected, Disconnecting };
  enum class Recording { Inactive, Starting, Active, Stopping };
  enum class Observation { Status, Blackboard, Hooks };
  using HookMode = BT::Monitor::Hook::Mode;
  using HookKey = std::pair<int, int>;  // Runtime node UID and hook position

  struct Hook {
    HookKey key;
    HookMode mode;
    QString result;
    bool enabled;
    bool once;
    bool paused;
  };

  struct StatusChange {
    int uid;
    NodeStatus display_status;
    bool idle_after;
    bool initial;
  };

  explicit MonitorSession(QObject* parent = nullptr);
  ~MonitorSession() override;

  void connectToPublisher(const QString& host, unsigned port,
                          int handshake_timeout_ms = 1000);
  void disconnectGracefully();
  void observe(Observation observation, const QString& blackboard = {});
  State state() const { return _state; }
  Recording recording() const { return _recording; }
  quint64 revision() const { return _revision; }
  const RuntimeTree& tree() const { return _tree; }
  std::vector<Hook> hooks() const;
  bool canResume(HookKey key) const;

  void setHook(HookKey key, HookMode mode, NodeStatus result, bool once);
  void removeHook(HookKey key);
  void resumeHook(HookKey key, NodeStatus result, bool once);
  void saveHooks(const QString& path);
  void loadHooks(const QString& path);
  void startRecording(const QString& path);
  void stopRecording();

 signals:
  void stateChanged(MonitorSession::State state, const QString& endpoint = {});
  void treeAvailable();
  void activityChanged(const QString& message);
  void statusReceived(const std::vector<MonitorSession::StatusChange>& changes,
                      qint64 elapsed_ms, int snapshots);
  void blackboardReceived(const nlohmann::json& values);
  void hooksChanged();
  void breakpointReached(MonitorSession::HookKey key);
  void recordingChanged();

 private:
  using RequestType = BT::Monitor::RequestType;
  using OnReply = std::function<void(const QByteArray&)>;

  struct Request {
    RequestType type;
    QByteArray payload;
    OnReply on_reply;
    std::set<int> installing_uids;
  };
  struct Transport;

  void tick();
  void closeConnection(const QString& message = {});
  void enqueue(RequestType type, QByteArray body = {}, OnReply on_reply = {},
               std::set<int> installing_uids = {});
  void schedulePoll();
  void processRequest();
  void receivePublisher();
  void receiveStatus(const QByteArray& payload);
  void refreshBlackboard();
  void refreshHooks();
  void receiveHooks(const QByteArray& payload);
  void hitHook(int uid);
  bool validHookKey(HookKey key) const;
  void installHooks(const QJsonArray& commands, const QString& message);
  void fetchTransitions(bool final_batch);
  void appendTransitions(const QByteArray& payload);
  void finishRecording(const QString& message = {});

  std::unique_ptr<Transport> _transport;
  QTimer* _timer;
  State _state = State::Disconnected;
  Observation _observation = Observation::Status;
  QString _blackboard_scope;
  quint64 _revision = 0;
  int _load_tree_timeout_ms = 1000;
  int _messages = 0;
  QElapsedTimer _clock;
  qint64 _last_status = 0;
  qint64 _last_blackboard = 0;
  qint64 _last_hooks = 0;
  qint64 _last_transitions = 0;
  qint64 _request_deadline = 0;
  qint64 _disconnect_deadline = 0;
  uint32_t _next_request_id = 0;
  QByteArray _request_header;
  QByteArray _tree_id;
  QByteArray _tree_xml;
  std::optional<Request> _pending;
  std::deque<Request> _queue;
  bool _sent = false;

  RuntimeTree _tree;
  std::unordered_map<int, int> _wire_status;
  QByteArray _blackboard_snapshot;
  QJsonArray _hook_snapshot;
  std::set<HookKey> _owned_hooks;
  std::set<HookKey> _paused_hooks;
  std::optional<HookKey> _resume_in_flight;
  std::set<int> _early_notifications;

  Recording _recording = Recording::Inactive;
  std::unique_ptr<QSaveFile> _record_file;
  bool _record_buffer_full = false;
  qint64 _record_count = 0;
};

#endif  // MONITOR_SESSION_H
