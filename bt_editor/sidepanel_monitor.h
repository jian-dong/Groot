#ifndef SIDEPANEL_MONITOR_H
#define SIDEPANEL_MONITOR_H

#include <QElapsedTimer>
#include <QFrame>
#include <QJsonArray>
#include <QJsonObject>
#include <QSaveFile>

#include <deque>
#include <functional>
#include <optional>
#include <set>
#include <zmq.hpp>
#include <behaviortree_cpp/loggers/groot2_protocol.h>

#include "runtime_tree.h"

namespace Ui { class SidepanelMonitor; }

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QTabWidget;
class QTimer;
class QTreeWidget;

class SidepanelMonitor : public QFrame
{
    Q_OBJECT

public:
    static constexpr int _load_tree_autoconnect_timeout_ms = 10000;

    explicit SidepanelMonitor(QWidget* parent = nullptr,
                              const QString& address = {},
                              const QString& publisher_port = {},
                              const QString& server_port = {});
    ~SidepanelMonitor() override;

    void clear();
    bool needsDisconnect() const;
    void set_load_tree_timeout_ms(int timeout_ms);

public slots:
    void on_Connect();

signals:
    void treeReset();
    void loadBehaviorTree(const AbsBehaviorTree& tree, const QString& bt_name);
    void connectionUpdate(bool connected);
    void changeNodeStyle(const QString& bt_name,
                         const std::vector<std::pair<int, NodeStatus>>& node_status);
    void addNewModel(const NodeModel& new_model);
    void focusRuntimeNode(const QString& tree, int index);
    void zoomToBreakpoint(const QString& tree, int index);

private:
    using RequestType = BT::Monitor::RequestType;
    using HookKey = std::pair<int, int>; // Runtime node UID and hook position
    using OnReply = std::function<void(const QByteArray&)>;

    struct Request
    {
        RequestType type;
        QByteArray payload;
        OnReply on_reply;
    };

    enum class State { Disconnected, Connecting, Connected, Disconnecting };
    enum class Recording { Inactive, Starting, Active, Stopping };

    void setupMonitorControls();
    void updateControls();
    void updateHookPhases();
    void tick();
    void receivePublisher();
    void processRequest();
    void enqueue(RequestType type, QByteArray body = {}, OnReply on_reply = {});
    void schedulePoll();
    void disconnectGracefully();
    void closeConnection(const QString& message);

    void loadTree(const QByteArray& payload);
    void loadLegacyTree(const QByteArray& payload);
    void displayTree();
    void receiveStatus(const QByteArray& payload);
    void receiveLegacyStatus(const QByteArray& payload);
    void publishStatuses(const std::vector<std::pair<int, int>>& statuses);

    void refreshBlackboard();
    void displayBlackboard(const QByteArray& payload);
    void refreshHooks();
    void displayHooks(const QByteArray& payload);
    void renderHooks();
    void hitHook(int uid);
    void applyHook();
    void installHooks(const QJsonArray& commands, const QString& message);
    void saveHookConfiguration();
    void loadHookConfiguration();
    void removeSelectedHook();
    void resumeHook(const QString& result);
    void updateResumeControls();
    void focusSelectedNode();
    void selectHook(bool focus = true);
    std::optional<HookKey> selectedNodeHook() const;
    std::optional<HookKey> selectedHook() const;

    void toggleRecording();
    void stopRecording();
    void fetchTransitions(bool final_batch);
    void appendTransitions(const QByteArray& payload);
    void finishRecording(const QString& message = {});

    std::unique_ptr<Ui::SidepanelMonitor> ui;
    QComboBox* _protocol = nullptr;
    QTabWidget* _tools = nullptr;
    QComboBox* _board = nullptr;
    QTreeWidget* _values = nullptr;
    QTreeWidget* _status_history = nullptr;
    QComboBox* _node = nullptr;
    QComboBox* _position = nullptr;
    QComboBox* _mode = nullptr;
    QComboBox* _result = nullptr;
    QCheckBox* _once = nullptr;
    QCheckBox* _autozoom_breakpoint = nullptr;
    QCheckBox* _allow_unversioned_post_hooks = nullptr;
    QTreeWidget* _hooks = nullptr;
    QPushButton* _resume = nullptr;
    QPushButton* _resume_success = nullptr;
    QPushButton* _resume_failure = nullptr;
    QPushButton* _record_button = nullptr;
    QLabel* _info = nullptr;
    QTimer* _timer = nullptr;

    zmq::context_t _context;
    zmq::socket_t _request;
    zmq::socket_t _subscriber;
    State _state = State::Disconnected;
    bool _legacy = false;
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
    uint8_t _protocol_id = BT::Monitor::kProtocolID;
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
    std::map<int, QString> _node_labels;
    std::set<HookKey> _owned_hooks;
    std::set<HookKey> _paused_hooks;
    std::optional<HookKey> _resume_in_flight;
    std::set<int> _early_notifications;

    Recording _recording = Recording::Inactive;
    std::unique_ptr<QSaveFile> _record_file;
    bool _record_buffer_full = false;
    bool _recording_supported = true;
    qint64 _record_count = 0;
};

#endif
