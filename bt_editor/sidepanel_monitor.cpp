#include "sidepanel_monitor.h"
#include "ui_sidepanel_monitor.h"

#include "replay_log.h"
#include "utils.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QCryptographicHash>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QIntValidator>
#include <QJsonDocument>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVersionNumber>
#include <QtEndian>

#include <algorithm>
#include <bitset>
#include <stdexcept>

namespace
{
constexpr int TimerPeriodMs = 20;
constexpr uint8_t FirstGroot2Protocol = 1;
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

std::optional<std::vector<QByteArray>> readMessage(zmq::socket_t& socket)
{
    zmq::message_t frame;
    if (!socket.recv(frame, zmq::recv_flags::dontwait))
    {
        return std::nullopt;
    }
    std::vector<QByteArray> frames;
    do
    {
        if (frames.size() >= 2 || frame.size() > MaxFrameBytes)
        {
            throw std::runtime_error("Invalid ZeroMQ message size");
        }
        frames.emplace_back(static_cast<const char*>(frame.data()), static_cast<int>(frame.size()));
        if (!frame.more())
        {
            return frames;
        }
    } while (socket.recv(frame, zmq::recv_flags::dontwait));

    throw std::runtime_error("Incomplete ZeroMQ message");
}

QByteArray hookPayload(int uid, int position, QJsonObject fields = {})
{
    fields.insert("uid", uid);
    fields.insert("position", position);
    return QJsonDocument(fields).toJson(QJsonDocument::Compact);
}

QByteArray hookTreeIdentity(const RuntimeTree& tree)
{
    QJsonArray forest;
    for (const auto& subtree : tree.subtrees)
    {
        QJsonArray nodes;
        for (const auto& node : subtree.tree.nodes())
        {
            QJsonArray children;
            for (const auto index : node.children_index)
            {
                children.append(index);
            }
            QJsonArray ports;
            for (const auto& [key, value] : node.ports_mapping)
            {
                ports.append(QJsonArray{key, value});
            }
            nodes.append(QJsonArray{node.model.registration_ID, node.instance_name,
                                    static_cast<int>(node.model.type), children, ports});
        }
        forest.append(nodes);
    }
    const QJsonArray document{tree.subtrees.front().name, forest};
    return QCryptographicHash::hash(QJsonDocument(document).toJson(QJsonDocument::Compact),
                                    QCryptographicHash::Sha256).toHex();
}

bool validHookOptions(const QJsonObject& hook)
{
    const int mode = hook.value("mode").toInt(-1);
    const auto status = hook.value("desired_status").toString();
    return (mode == static_cast<int>(Hook::Mode::BREAKPOINT) ||
            mode == static_cast<int>(Hook::Mode::REPLACE)) &&
           (status == "SUCCESS" || status == "FAILURE" ||
            (status == "SKIPPED" && mode == static_cast<int>(Hook::Mode::BREAKPOINT))) &&
           hook.value("enabled").isBool() && hook.value("once").isBool();
}

QString blackboardItemPath(const QTreeWidgetItem* parent, QString key)
{
    // Keep an unambiguous path even when a Blackboard key contains slashes.
    key.replace('~', QStringLiteral("~0"));
    key.replace('/', QStringLiteral("~1"));
    return (parent ? parent->data(0, Qt::UserRole).toString() : QString()) + '/' + key;
}

NodeStatus visualStatus(int wire_status)
{
    // The publisher marks nodes that went idle with 10 + their last status.
    // Keep that outcome visible between ticks while waiting for a new snapshot.
    return static_cast<NodeStatus>(wire_status >= 10 ? wire_status - 10 : wire_status);
}

QString phaseText(int position)
{
    return position == 0 ? QObject::tr("Before tick") : QObject::tr("After tick");
}

bool validStatus(int status)
{
    return status >= static_cast<int>(NodeStatus::IDLE) &&
           status <= static_cast<int>(NodeStatus::SKIPPED);
}

bool needsPayload(RequestType type, const QByteArray& request)
{
    return type == FULLTREE || type == STATUS || type == BLACKBOARD || type == HOOKS_DUMP ||
           type == GET_TRANSITIONS || (type == TOGGLE_RECORDING && request == "start");
}

QString endpoint(QString host, unsigned port)
{
    if (host.contains(':') && !host.startsWith('['))
    {
        host = '[' + host + ']';
    }
    return QStringLiteral("tcp://%1:%2").arg(host).arg(port);
}
} // namespace

SidepanelMonitor::SidepanelMonitor(QWidget* parent, const QString& address,
                                   const QString& publisher_port, const QString& server_port)
    : QFrame(parent), ui(std::make_unique<Ui::SidepanelMonitor>()), _context(1)
{
    ui->setupUi(this);
    if (!address.isEmpty())
    {
        ui->lineEdit_address->setText(address);
    }
    if (!publisher_port.isEmpty())
    {
        ui->lineEdit_publisher->setText(publisher_port);
    }
    if (!server_port.isEmpty())
    {
        ui->lineEdit_server->setText(server_port);
    }
    ui->lineEdit_publisher->setValidator(new QIntValidator(1, 65535, this));
    ui->lineEdit_server->setValidator(new QIntValidator(1, 65535, this));
    ui->labelCount->setWordWrap(true);
    ui->labelCount->setTextFormat(Qt::PlainText);
    setupMonitorControls();

    // A user supplying the old separate publisher port is using the legacy CLI.
    _protocol->setCurrentIndex(publisher_port.isEmpty() ? 0 : 1);
    updateControls();

    _timer = new QTimer(this);
    _timer->setInterval(TimerPeriodMs);
    connect(_timer, &QTimer::timeout, this, &SidepanelMonitor::tick);
}

SidepanelMonitor::~SidepanelMonitor()
{
    if (_record_file && _recording != Recording::Starting)
    {
        // Keep batches already drained if the window closes before Stop completes.
        _record_file->commit();
    }
}

void SidepanelMonitor::setupMonitorControls()
{
    _protocol = new QComboBox(this);
    _protocol->setObjectName("monitorProtocol");
    _protocol->addItems({tr("BehaviorTree.CPP 4"), tr("BehaviorTree.CPP 3")});
    ui->formLayout->insertRow(0, tr("Protocol"), _protocol);
    connect(_protocol, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &SidepanelMonitor::updateControls);

    _record_button = new QPushButton(tr("Start recording…"), this);
    _record_button->setObjectName("monitorRecord");
    ui->verticalLayout->insertWidget(2, _record_button);
    connect(_record_button, &QPushButton::clicked, this, &SidepanelMonitor::toggleRecording);

    _tools = new QTabWidget(this);
    _tools->setObjectName("monitorTools");
    ui->verticalLayout->insertWidget(3, _tools, 1);
    ui->verticalSpacer->changeSize(0, 0, QSizePolicy::Minimum, QSizePolicy::Minimum);

    auto* debug = new QWidget(_tools);
    auto* debug_layout = new QVBoxLayout(debug);
    auto* form = new QFormLayout;
    _node = new QComboBox(debug);
    _node->setObjectName("monitorNode");
    _node->setEditable(true);
    _node->setInsertPolicy(QComboBox::NoInsert);
    _node->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    _node->setMinimumContentsLength(12);
    _node->completer()->setCompletionMode(QCompleter::PopupCompletion);
    _node->completer()->setFilterMode(Qt::MatchContains);
    _node->lineEdit()->setPlaceholderText(tr("Find a node…"));
    _position = new QComboBox(debug);
    _position->setObjectName("monitorHookPosition");
    _position->addItems({phaseText(0), phaseText(1)});
    _mode = new QComboBox(debug);
    _mode->setObjectName("monitorHookMode");
    _mode->addItems({tr("Breakpoint"), tr("Replace result")});
    _result = new QComboBox(debug);
    _result->setObjectName("monitorHookResult");
    _result->addItem(tr("Continue normally"), "SKIPPED");
    _result->addItem(tr("Success"), "SUCCESS");
    _result->addItem(tr("Failure"), "FAILURE");
    _once = new QCheckBox(tr("Remove after one hit"), debug);
    _once->setObjectName("monitorHookOnce");
    _autozoom_breakpoint = new QCheckBox(tr("Zoom to breakpoint on hit"), debug);
    _autozoom_breakpoint->setObjectName("monitorBreakpointAutozoom");
    _autozoom_breakpoint->setChecked(QSettings().value("Monitor/autoZoomOnBreakpoint", true).toBool());
    form->addRow(tr("Node"), _node);
    form->addRow(tr("Phase"), _position);
    form->addRow(tr("Mode"), _mode);
    form->addRow(tr("Result"), _result);
    form->addRow(_once);
    form->addRow(_autozoom_breakpoint);
    connect(_autozoom_breakpoint, &QCheckBox::toggled, this, [](bool checked) {
        QSettings().setValue("Monitor/autoZoomOnBreakpoint", checked);
    });
    _allow_unversioned_post_hooks = new QCheckBox(tr("Executor supports after-tick hooks"), debug);
    _allow_unversioned_post_hooks->setToolTip(
        tr("Enable for BehaviorTree.CPP 4.10 or later when the executor omits its version."));
    form->addRow(_allow_unversioned_post_hooks);
    connect(_allow_unversioned_post_hooks, &QCheckBox::toggled,
            this, &SidepanelMonitor::updateHookPhases);
    debug_layout->addLayout(form);

    auto* hook_buttons = new QHBoxLayout;
    auto* apply = new QPushButton(tr("Set hook"), debug);
    apply->setObjectName("monitorSetHook");
    auto* remove = new QPushButton(tr("Remove"), debug);
    remove->setObjectName("monitorRemoveHook");
    hook_buttons->addWidget(apply);
    hook_buttons->addWidget(remove);
    debug_layout->addLayout(hook_buttons);
    auto* profile_buttons = new QHBoxLayout;
    auto* save = new QPushButton(tr("Save hooks…"), debug);
    save->setObjectName("monitorSaveHooks");
    auto* load = new QPushButton(tr("Load hooks…"), debug);
    load->setObjectName("monitorLoadHooks");
    profile_buttons->addWidget(save);
    profile_buttons->addWidget(load);
    debug_layout->addLayout(profile_buttons);
    connect(save, &QPushButton::clicked, this, &SidepanelMonitor::saveHookConfiguration);
    connect(load, &QPushButton::clicked, this, &SidepanelMonitor::loadHookConfiguration);

    _hooks = new QTreeWidget(debug);
    _hooks->setObjectName("monitorHooks");
    _hooks->setHeaderLabels({tr("Node"), tr("Hook")});
    _hooks->setRootIsDecorated(false);
    _hooks->setUniformRowHeights(true);
    debug_layout->addWidget(_hooks, 1);

    auto* resume_buttons = new QHBoxLayout;
    _resume = new QPushButton(tr("Continue"), debug);
    _resume->setObjectName("monitorResume");
    _resume->setToolTip(tr("Continue the paused breakpoint normally."));
    _resume_success = new QPushButton(tr("Success"), debug);
    _resume_success->setObjectName("monitorResumeSuccess");
    _resume_success->setToolTip(tr("Resume the paused breakpoint with SUCCESS."));
    _resume_failure = new QPushButton(tr("Failure"), debug);
    _resume_failure->setObjectName("monitorResumeFailure");
    _resume_failure->setToolTip(tr("Resume the paused breakpoint with FAILURE."));
    for (auto* button : {_resume, _resume_success, _resume_failure})
    {
        button->setEnabled(false);
        resume_buttons->addWidget(button);
    }
    debug_layout->addLayout(resume_buttons);
    _tools->addTab(debug, tr("Debug"));
    connect(apply, &QPushButton::clicked, this, &SidepanelMonitor::applyHook);
    connect(remove, &QPushButton::clicked, this, &SidepanelMonitor::removeSelectedHook);
    connect(_resume, &QPushButton::clicked, this, [this] { resumeHook(QStringLiteral("SKIPPED")); });
    connect(_resume_success, &QPushButton::clicked, this, [this] { resumeHook(QStringLiteral("SUCCESS")); });
    connect(_resume_failure, &QPushButton::clicked, this, [this] { resumeHook(QStringLiteral("FAILURE")); });
    connect(_node, qOverload<int>(&QComboBox::activated), this, &SidepanelMonitor::focusSelectedNode);
    connect(_hooks, &QTreeWidget::itemSelectionChanged, this, [this] { selectHook(); });
    connect(_mode, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int mode) {
        if (mode == static_cast<int>(Hook::Mode::REPLACE) && _result->currentIndex() == 0)
        {
            _result->setCurrentIndex(1);
        }
    });

    auto* blackboard = new QWidget(_tools);
    auto* board_layout = new QVBoxLayout(blackboard);
    _board = new QComboBox(blackboard);
    _board->setObjectName("monitorBlackboardScope");
    _board->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    _board->setMinimumContentsLength(12);
    board_layout->addWidget(_board);
    _values = new QTreeWidget(blackboard);
    _values->setObjectName("monitorBlackboardValues");
    _values->setHeaderLabels({tr("Key"), tr("Value")});
    _values->setUniformRowHeights(true);
    board_layout->addWidget(_values, 1);
    _tools->insertTab(0, blackboard, tr("Blackboard"));
    _status_history = new QTreeWidget(_tools);
    _status_history->setObjectName("monitorStatusHistory");
    _status_history->setHeaderLabels({tr("Elapsed (s)"), tr("Node"), tr("Observed status")});
    _status_history->setRootIsDecorated(false);
    _status_history->setUniformRowHeights(true);
    _status_history->setToolTip(tr("Recent changes observed in status polls. Use recording for the full transition log."));
    _tools->addTab(_status_history, tr("History"));
    connect(_status_history, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
        const auto location = _tree.nodes_by_uid.find(item->data(0, Qt::UserRole).toInt());
        if (location != _tree.nodes_by_uid.end())
        {
            emit focusRuntimeNode(location->second.tree, location->second.index);
        }
    });
    _tools->setCurrentIndex(0);
    connect(_board, qOverload<int>(&QComboBox::activated), this, [this] {
        _blackboard_snapshot.clear();
        _values->clear();
        _last_blackboard = -BlackboardPeriodMs;
    });
    connect(_tools, &QTabWidget::currentChanged, this, [this] {
        _last_blackboard = -BlackboardPeriodMs;
    });

    _info = new QLabel(this);
    _info->setObjectName("monitorActivity");
    _info->setTextFormat(Qt::PlainText);
    _info->setWordWrap(true);
    ui->verticalLayout->insertWidget(4, _info);
}

void SidepanelMonitor::updateControls()
{
    const bool idle = _state == State::Disconnected;
    const bool v4 = _protocol->currentIndex() == 0;
    ui->label_publisher->setVisible(!v4);
    ui->lineEdit_publisher->setVisible(!v4);
    ui->lineEdit_address->setEnabled(idle);
    ui->lineEdit_server->setEnabled(idle);
    ui->lineEdit_publisher->setEnabled(idle);
    _protocol->setEnabled(idle);
    const bool active = _state == State::Connected && !_legacy;
    _tools->setVisible(v4);
    _tools->setEnabled(active);
    _record_button->setVisible(v4);
    _record_button->setToolTip(_recording_supported ? QString{} :
                               tr("This executor does not expose live recording."));
    _record_button->setEnabled(active && _recording_supported &&
      (_recording == Recording::Inactive || _recording == Recording::Active));
    _record_button->setText(_recording == Recording::Inactive ?
                           tr("Start recording…") : tr("Stop recording"));
    updateHookPhases();
}

void SidepanelMonitor::updateHookPhases()
{
    const auto version = QVersionNumber::fromString(_tree.library_version);
    const bool version_unknown = _state == State::Connected &&
                                 _protocol_id == kProtocolID && version.isNull();
    _allow_unversioned_post_hooks->setVisible(version_unknown);
    const bool supported = version >= QVersionNumber(4, 10) ||
                           (version_unknown && _allow_unversioned_post_hooks->isChecked());
    auto* post_tick = qobject_cast<QStandardItemModel*>(_position->model())->item(1);
    post_tick->setEnabled(supported);
    if (!supported && _position->currentIndex() == 1)
    {
        _position->setCurrentIndex(0);
    }
}

void SidepanelMonitor::set_load_tree_timeout_ms(int timeout_ms)
{
    _load_tree_timeout_ms = timeout_ms;
}

void SidepanelMonitor::on_Connect()
{
    if (_state != State::Disconnected)
    {
        disconnectGracefully();
        return;
    }
    auto field = [](QLineEdit* edit) {
        const auto text = edit->text().trimmed();
        return text.isEmpty() ? edit->placeholderText() : text;
    };
    const auto host = field(ui->lineEdit_address);
    bool server_ok = false;
    bool publisher_ok = false;
    const auto server = field(ui->lineEdit_server).toUInt(&server_ok);
    auto publisher = field(ui->lineEdit_publisher).toUInt(&publisher_ok);
    _legacy = _protocol->currentIndex() == 1;
    if (!_legacy)
    {
        publisher_ok = server < 65535;
        publisher = server + 1;
    }
    if (!server_ok || !publisher_ok || server == 0 || server >= 65536 ||
        publisher == 0 || publisher >= 65536 || publisher == server ||
        host.contains('/') || host.contains(QChar::Null))
    {
        _info->setText(tr("Enter a host and valid, distinct server and publisher ports."));
        return;
    }
    try
    {
        _request = zmq::socket_t(_context, zmq::socket_type::req);
        _subscriber = zmq::socket_t(_context, zmq::socket_type::sub);
        for (auto* socket : {&_request, &_subscriber})
        {
            socket->set(zmq::sockopt::linger, 0);
            socket->set(zmq::sockopt::ipv6, 1);
            socket->set(zmq::sockopt::maxmsgsize, int64_t(MaxFrameBytes));
        }
        _request.set(zmq::sockopt::immediate, 1);
        _subscriber.set(zmq::sockopt::subscribe, "");
        _subscriber.connect(endpoint(host, publisher).toStdString());
        _request.connect(endpoint(host, server).toStdString());

        _state = State::Connecting;
        _clock.start();
        // The first protocol is understood by early executors, while later
        // publishers put their supported version in every reply header.
        _protocol_id = FirstGroot2Protocol;
        _recording_supported = true;
        _allow_unversioned_post_hooks->setChecked(false);
        _last_status = -StatusPeriodMs;
        _last_hooks = -HooksPeriodMs;
        _last_blackboard = -BlackboardPeriodMs;
        _info->clear();
        ui->labelCount->setText(tr("Connecting to %1…").arg(endpoint(host, server)));
        enqueue(FULLTREE, {}, [this](const QByteArray& content) {
            if (_legacy)
            {
                loadLegacyTree(content);
            }
            else
            {
                loadTree(content);
            }
            _state = State::Connected;
            ui->labelCount->setText(tr("Connected"));
            updateControls();
            emit connectionUpdate(true);
        });
        updateControls();
        _timer->start();
    }
    catch (const std::exception& error)
    {
        closeConnection(tr("Connection failed: %1").arg(QString::fromUtf8(error.what())));
    }
}

void SidepanelMonitor::clear()
{
    disconnectGracefully();
}

bool SidepanelMonitor::needsDisconnect() const
{
    return _state != State::Disconnected;
}

void SidepanelMonitor::disconnectGracefully()
{
    if (_state == State::Disconnected || _state == State::Disconnecting)
    {
        return;
    }
    if (_state == State::Connecting || _legacy)
    {
        closeConnection({});
        return;
    }
    _state = State::Disconnecting;
    _disconnect_deadline = _clock.elapsed() + DisconnectTimeoutMs;
    ui->labelCount->setText(tr("Disconnecting…"));
    updateControls();
    // In-flight commands get their response before this queue drains, so a
    // newly installed hook is still included in the eventual cleanup.
}

void SidepanelMonitor::closeConnection(const QString& message)
{
    _timer->stop();
    _queue.clear();
    _pending.reset();
    _state = State::Disconnected;
    _request.close();
    _subscriber.close();
    _sent = false;
    _tree_id.clear();
    _tree_xml.clear();
    _tree = {};
    _wire_status.clear();
    _owned_hooks.clear();
    _paused_hooks.clear();
    _resume_in_flight.reset();
    _early_notifications.clear();
    _node_labels.clear();
    _node->clear();
    _board->clear();
    _hooks->clear();
    _values->clear();
    _blackboard_snapshot.clear();
    _hook_snapshot = {};
    _messages = 0;
    _load_tree_timeout_ms = RequestTimeoutMs;
    ui->labelCount->setText(tr("Disconnected"));
    if (_recording != Recording::Inactive)
    {
        finishRecording(message.isEmpty() ? tr("Recording stopped on disconnect.") : message);
    }
    else if (!message.isEmpty())
    {
        _info->setText(message);
    }
    updateControls();
    emit connectionUpdate(false);
}

void SidepanelMonitor::enqueue(RequestType type, QByteArray body, OnReply on_reply)
{
    _queue.push_back({type, std::move(body), std::move(on_reply)});
}

void SidepanelMonitor::tick()
{
    if (_state == State::Disconnecting && _clock.elapsed() >= _disconnect_deadline)
    {
        closeConnection(tr("The executor did not confirm shutdown cleanup."));
        return;
    }
    try
    {
        if (!_pending && _queue.empty())
        {
            schedulePoll();
        }
        if (_state != State::Disconnected)
        {
            processRequest();
        }
        if (_state == State::Connected)
        {
            receivePublisher();
        }
    }
    catch (const std::exception& error)
    {
        closeConnection(tr("Monitor connection ended: %1").arg(QString::fromUtf8(error.what())));
    }
}

void SidepanelMonitor::schedulePoll()
{
    const auto now = _clock.elapsed();
    if (_state == State::Disconnecting)
    {
        if (_recording == Recording::Active)
        {
            stopRecording();
        }
        else if (!_owned_hooks.empty())
        {
            const auto [uid, position] = *_owned_hooks.begin();
            _owned_hooks.erase(_owned_hooks.begin());
            enqueue(HOOK_REMOVE, hookPayload(uid, position));
        }
        else
        {
            closeConnection({});
        }
    }
    else if (_state == State::Connected && !_legacy)
    {
        if (_recording == Recording::Active && now - _last_transitions >= TransitionsPeriodMs)
        {
            _last_transitions = now;
            fetchTransitions(false);
        }
        if (now - _last_status >= StatusPeriodMs)
        {
            _last_status = now;
            enqueue(STATUS, {}, [this](const QByteArray& payload) {
                if (_state == State::Connected)
                {
                    receiveStatus(payload);
                }
            });
        }
        if (_tools->currentIndex() == 0 && now - _last_blackboard >= BlackboardPeriodMs)
        {
            _last_blackboard = now;
            refreshBlackboard();
        }
        if (_tools->currentIndex() == 1 && now - _last_hooks >= HooksPeriodMs)
        {
            _last_hooks = now;
            refreshHooks();
        }
    }
}

void SidepanelMonitor::processRequest()
{
    if (!_pending)
    {
        if (_queue.empty())
        {
            return;
        }
        _pending = std::move(_queue.front());
        _queue.pop_front();
        _request_deadline = _clock.elapsed() +
          (_state == State::Connecting ? _load_tree_timeout_ms : RequestTimeoutMs);
        _sent = false;
        if (!_legacy)
        {
            RequestHeader header;
            header.type = _pending->type;
            header.protocol = _protocol_id;
            header.unique_id = ++_next_request_id;
            _request_header = QByteArray::fromStdString(SerializeHeader(header));
        }
    }
    if (!_sent)
    {
        const bool has_body = !_pending->payload.isNull();
        auto first = _legacy ? zmq::const_buffer(nullptr, 0) :
                              zmq::buffer(_request_header.constData(), _request_header.size());
        auto flags = zmq::send_flags::dontwait;
        if (has_body)
        {
            flags = flags | zmq::send_flags::sndmore;
        }
        _sent = _request.send(first, flags).has_value();
        if (_sent && has_body &&
            !_request.send(zmq::buffer(_pending->payload.constData(), _pending->payload.size()),
                           zmq::send_flags::dontwait))
        {
            throw std::runtime_error("Could not send request payload");
        }
    }

    auto frames = _sent ? readMessage(_request) : std::nullopt;
    if (!frames)
    {
        if (_clock.elapsed() >= _request_deadline)
        {
            throw std::runtime_error("Executor did not reply before the timeout");
        }
        return;
    }
    auto request = std::move(*_pending);
    _pending.reset();
    auto& header = frames->front();

    if (_legacy)
    {
        if (frames->size() != 1)
        {
            throw std::runtime_error("Incorrect reply for BehaviorTree.CPP 3");
        }
        request.on_reply(header);
        return;
    }

    if (header == "error" && frames->size() == 2)
    {
        auto message = QString::fromUtf8(frames->back());
        if (request.type == FULLTREE || request.type == STATUS)
        {
            throw std::runtime_error(message.toStdString());
        }
        if (request.type == TOGGLE_RECORDING && message == QStringLiteral("Request not recognized"))
        {
            _recording_supported = false;
            message = tr("This executor does not expose live recording.");
        }
        if (request.type == TOGGLE_RECORDING ||
            (request.type == GET_TRANSITIONS && _recording == Recording::Stopping))
        {
            finishRecording(message);
        }
        if (request.type == BREAKPOINT_UNLOCK && _resume_in_flight)
        {
            _early_notifications.erase(_resume_in_flight->first);
            _resume_in_flight.reset();
            updateResumeControls();
            refreshHooks();
        }
        _info->setText(message);
        return;
    }
    if (header.size() != static_cast<int>(ReplyHeader::size()) ||
        header.mid(1, RequestHeader::size() - 1) != _request_header.mid(1) ||
        (needsPayload(request.type, request.payload) && frames->size() != 2))
    {
        throw std::runtime_error("Invalid BehaviorTree.CPP 4 reply");
    }

    const auto reply_protocol = static_cast<uint8_t>(header.front());
    if (_state == State::Connecting &&
        (reply_protocol == FirstGroot2Protocol || reply_protocol == kProtocolID))
    {
        _protocol_id = reply_protocol;
        _recording_supported = reply_protocol != FirstGroot2Protocol;
    }
    if (reply_protocol != _protocol_id)
    {
        throw std::runtime_error("Executor changed the monitor protocol version");
    }
    const auto tree_id = header.mid(RequestHeader::size());
    if (!_tree_id.isEmpty() && tree_id != _tree_id)
    {
        throw std::runtime_error("Executor changed; reconnect to load its new tree");
    }
    _tree_id = tree_id;
    if (request.on_reply)
    {
        request.on_reply(frames->size() == 2 ? frames->back() : QByteArray{});
    }
}

void SidepanelMonitor::loadTree(const QByteArray& payload)
{
    _tree = parseRuntimeTree(payload);
    _tree_xml = payload;
    displayTree();
}

void SidepanelMonitor::loadLegacyTree(const QByteArray& payload)
{
    _tree = parseLegacyRuntimeTree(payload.constData(), payload.size());
    displayTree();

    const auto& tree = _tree.subtrees.front().tree;
    std::vector<std::pair<int, int>> initial;
    initial.reserve(_tree.nodes_by_uid.size());
    for (const auto& [uid, location] : _tree.nodes_by_uid)
    {
        initial.emplace_back(uid, static_cast<int>(tree.node(location.index)->status));
    }
    publishStatuses(initial);
}

void SidepanelMonitor::displayTree()
{
    _wire_status.clear();
    _status_history->clear();
    _node_labels.clear();
    _node->clear();
    _board->clear();
    emit treeReset();

    std::map<QString, const AbsBehaviorTree*> by_name;
    std::set<QString> registered;
    std::set<QString> blackboards;
    for (const auto& subtree : _tree.subtrees)
    {
        by_name.emplace(subtree.name, &subtree.tree);
        if (!subtree.blackboard.isEmpty() && !subtree.blackboard.contains(';') &&
            blackboards.insert(subtree.blackboard).second)
        {
            _board->addItem(subtree.name, subtree.blackboard);
        }
        for (const auto& node : subtree.tree.nodes())
        {
            const auto& id = node.model.registration_ID;
            if (BuiltinNodeModels().count(id) == 0 && registered.insert(id).second)
            {
                emit addNewModel(node.model);
            }
        }
        emit loadBehaviorTree(subtree.tree, subtree.name);
    }

    if (!_legacy)
    {
        for (const auto& [uid, location] : _tree.nodes_by_uid)
        {
            const auto* node = by_name.at(location.tree)->node(location.index);
            _node_labels.emplace(uid, tr("%1 / %2 [%3]")
                                       .arg(location.tree, node->instance_name).arg(uid));
        }
        for (const auto& [uid, label] : _node_labels)
        {
            _node->addItem(label, uid);
        }
        _node->setCurrentIndex(-1);
        emit focusRuntimeNode(_tree.subtrees.front().name, 1);
    }
}

void SidepanelMonitor::receivePublisher()
{
    for (int i = 0; i < PublisherBatchLimit; ++i)
    {
        auto parts = readMessage(_subscriber);
        if (!parts)
        {
            return;
        }
        if (_legacy)
        {
            if (parts->size() != 1)
            {
                throw std::runtime_error("Unexpected legacy status message");
            }
            receiveLegacyStatus(parts->front());
        }
        else
        {
            const auto& header = parts->front();
            if (parts->size() != 2 || header.size() != static_cast<int>(RequestHeader::size()) ||
                header[1] != BREAKPOINT_REACHED)
            {
                continue;
            }
            const auto protocol = static_cast<uint8_t>(header[0]);
            if (protocol != FirstGroot2Protocol && protocol != kProtocolID)
            {
                continue;
            }
            bool valid_uid = false;
            const auto uid = parts->back().toUShort(&valid_uid);
            if (valid_uid)
            {
                hitHook(uid);
            }
        }
    }
}

void SidepanelMonitor::receiveStatus(const QByteArray& payload)
{
    if (payload.size() % 3 != 0 ||
        static_cast<size_t>(payload.size() / 3) != _tree.nodes_by_uid.size())
    {
        throw std::runtime_error("Invalid BehaviorTree.CPP 4 status snapshot");
    }

    std::vector<std::pair<int, int>> statuses;
    statuses.reserve(payload.size() / 3);
    std::bitset<65536> seen;
    const char* data = payload.constData();
    for (int offset = 0; offset < payload.size(); offset += 3)
    {
        uint16_t uid = 0;
        // Status snapshots use the same byte order as the protocol header.
        Deserialize(data, offset, uid);
        if (seen.test(uid))
        {
            throw std::runtime_error("Duplicate node UID in status snapshot");
        }
        seen.set(uid);
        const auto encoded = static_cast<uint8_t>(data[offset + 2]);
        if (!validStatus(encoded) && (encoded < 10 || !validStatus(encoded - 10)))
        {
            throw std::runtime_error("Unknown BehaviorTree.CPP 4 node status");
        }
        statuses.emplace_back(uid, encoded);
    }
    publishStatuses(statuses);
}

void SidepanelMonitor::receiveLegacyStatus(const QByteArray& payload)
{
    if (payload.size() < 8)
    {
        throw std::runtime_error("Truncated legacy status message");
    }
    const char* data = payload.constData();
    const auto header_size = qFromLittleEndian<uint32_t>(data);
    if (header_size % 3 != 0 || header_size > static_cast<uint32_t>(payload.size() - 8))
    {
        throw std::runtime_error("Invalid legacy status snapshot");
    }
    const auto count = qFromLittleEndian<uint32_t>(data + header_size + 4);
    if (uint64_t(header_size) + 8 + uint64_t(count) * 12 != static_cast<uint64_t>(payload.size()))
    {
        throw std::runtime_error("Invalid legacy transition count");
    }

    std::vector<std::pair<int, int>> statuses;
    statuses.reserve(header_size / 3 + count);
    for (uint32_t offset = 4; offset < header_size + 4; offset += 3)
    {
        const auto uid = qFromLittleEndian<uint16_t>(data + offset);
        const auto status = convert(static_cast<Serialization::NodeStatus>(data[offset + 2]));
        statuses.emplace_back(uid, static_cast<int>(status));
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto offset = header_size + 8 + i * 12;
        const auto uid = qFromLittleEndian<uint16_t>(data + offset + 8);
        const auto status = convert(static_cast<Serialization::NodeStatus>(data[offset + 11]));
        statuses.emplace_back(uid, static_cast<int>(status));
    }
    if (std::any_of(statuses.begin(), statuses.end(), [this](const auto& status) {
          return _tree.nodes_by_uid.count(status.first) == 0;
        }))
    {
        if (!_pending && _queue.empty())
        {
            enqueue(FULLTREE, {}, [this](const QByteArray& payload) {
                loadLegacyTree(payload);
            });
        }
        return;
    }
    publishStatuses(statuses);
}

void SidepanelMonitor::publishStatuses(const std::vector<std::pair<int, int>>& statuses)
{
    std::map<QString, std::vector<std::pair<int, NodeStatus>>> updates;
    std::vector<std::pair<int, int>> changes;
    for (const auto& [uid, status] : statuses)
    {
        const auto& location = _tree.nodes_by_uid.at(uid);
        const auto old = _wire_status.find(uid);
        if (old == _wire_status.end() || old->second != status)
        {
            if (!_legacy && old != _wire_status.end())
            {
                changes.emplace_back(uid, status);
            }
            _wire_status.insert_or_assign(uid, status);
            updates[location.tree].emplace_back(location.index, visualStatus(status));
        }
    }
    if (!changes.empty())
    {
        constexpr int history_limit = 200;
        const auto time = QString::number(_clock.elapsed() / 1000.0, 'f', 3);
        const auto rows = std::min(changes.size(), static_cast<size_t>(history_limit));
        const auto discard = _status_history->topLevelItemCount() + static_cast<int>(rows) - history_limit;
        for (int i = 0; i < discard; ++i)
        {
            delete _status_history->takeTopLevelItem(0);
        }
        for (auto it = changes.end() - rows; it != changes.end(); ++it)
        {
            const auto [uid, raw] = *it;
            auto status = QString::fromStdString(BT::toStr(visualStatus(raw)));
            if (raw >= 10)
            {
                status = tr("IDLE after %1").arg(status);
            }
            auto* item = new QTreeWidgetItem(_status_history, {time, _node_labels.at(uid), status});
            item->setData(0, Qt::UserRole, uid);
        }
    }
    for (const auto& [name, nodes] : updates)
    {
        emit changeNodeStyle(name, nodes);
    }
    ui->labelCount->setText(tr("Status updates: %1").arg(++_messages));
}

void SidepanelMonitor::refreshBlackboard()
{
    if (_board->count() == 0)
    {
        return;
    }
    const auto board = _board->currentData().toString();
    enqueue(BLACKBOARD, board.toUtf8(), [this, board](const QByteArray& payload) {
        if (board == _board->currentData().toString())
        {
            displayBlackboard(payload);
        }
    });
}

void SidepanelMonitor::displayBlackboard(const QByteArray& payload)
{
    using Json = nlohmann::json;
    if (payload == _blackboard_snapshot)
    {
        return;
    }
    const auto* begin = reinterpret_cast<const uint8_t*>(payload.constData());
    const auto contents = Json::from_msgpack(begin, begin + payload.size());
    if (!contents.is_null() && !contents.is_object())
    {
        throw std::runtime_error("Invalid Blackboard snapshot");
    }
    _blackboard_snapshot = payload;

    QSet<QString> expanded;
    const bool first = _values->topLevelItemCount() == 0;
    for (QTreeWidgetItemIterator it(_values); *it; ++it)
    {
        if ((*it)->isExpanded())
        {
            expanded.insert((*it)->data(0, Qt::UserRole).toString());
        }
    }
    _values->clear();

    struct PendingValue
    {
        QTreeWidgetItem* parent;
        const Json* value;
    };
    std::vector<PendingValue> pending;
    for (const auto& [board, entries] : contents.items())
    {
        const auto name = QString::fromStdString(board);
        auto* group = new QTreeWidgetItem(_values, {name, {}});
        const auto path = blackboardItemPath(nullptr, name);
        group->setData(0, Qt::UserRole, path);
        group->setExpanded(first || expanded.contains(path));
        pending.push_back({group, &entries});
    }
    while (!pending.empty())
    {
        const auto [parent, values] = pending.back();
        pending.pop_back();
        for (const auto& [key, value] : values->items())
        {
            const auto key_text = QString::fromStdString(key);
            const auto label = values->is_array() ? QStringLiteral("[%1]").arg(key_text) : key_text;
            const auto path = blackboardItemPath(parent, key_text);
            if (value.is_array() || value.is_object())
            {
                const auto summary = value.is_array() ? tr("%n item(s)", nullptr, static_cast<int>(value.size())) :
                                                        tr("%n field(s)", nullptr, static_cast<int>(value.size()));
                auto* item = new QTreeWidgetItem(parent, {label, summary});
                item->setData(0, Qt::UserRole, path);
                item->setExpanded(expanded.contains(path));
                pending.push_back({item, &value});
                continue;
            }
            const auto description = QString::fromStdString(value.dump());
            auto* item = new QTreeWidgetItem(parent, {label, description});
            item->setToolTip(1, description.toHtmlEscaped());
        }
    }
}

std::optional<SidepanelMonitor::HookKey> SidepanelMonitor::selectedNodeHook() const
{
    if (_node->currentIndex() < 0 || _node->currentText() != _node->itemText(_node->currentIndex()))
    {
        return std::nullopt;
    }
    return HookKey{_node->currentData().toInt(), _position->currentIndex()};
}

std::optional<SidepanelMonitor::HookKey> SidepanelMonitor::selectedHook() const
{
    const auto* item = _hooks->currentItem();
    if (!item)
    {
        return std::nullopt;
    }
    return HookKey{item->data(0, Qt::UserRole).toInt(), item->data(1, Qt::UserRole).toInt()};
}

void SidepanelMonitor::focusSelectedNode()
{
    if (const auto node = selectedNodeHook())
    {
        const auto& location = _tree.nodes_by_uid.at(node->first);
        emit focusRuntimeNode(location.tree, location.index);
    }
}

void SidepanelMonitor::refreshHooks()
{
    enqueue(HOOKS_DUMP, {}, [this](const QByteArray& payload) { displayHooks(payload); });
}

void SidepanelMonitor::displayHooks(const QByteArray& payload)
{
    const auto document = QJsonDocument::fromJson(payload);
    if (!document.isArray())
    {
        throw std::runtime_error("Invalid executor hook list");
    }
    if (_hook_snapshot != document.array())
    {
        _hook_snapshot = document.array();
        std::set<HookKey> active;
        for (const auto value : _hook_snapshot)
        {
            const auto hook = value.toObject();
            active.emplace(hook.value("uid").toInt(), hook.value("position").toInt());
        }
        for (auto* hooks : {&_paused_hooks, &_owned_hooks})
        {
            for (auto it = hooks->begin(); it != hooks->end();)
            {
                it = active.count(*it) ? std::next(it) : hooks->erase(it);
            }
        }
        renderHooks();
    }
}

void SidepanelMonitor::renderHooks()
{
    const auto selection = selectedHook();
    const QSignalBlocker blocker(_hooks);
    _hooks->clear();
    for (const auto value : _hook_snapshot)
    {
        const auto hook = value.toObject();
        const int uid = hook.value("uid").toInt(-1);
        const int position = hook.value("position").toInt(-1);
        const auto label = _node_labels.find(uid);
        if (label == _node_labels.end() || position < 0 || position > 1)
        {
            continue;
        }
        const HookKey key{uid, position};
        const bool breakpoint = hook.value("mode").toInt() == static_cast<int>(Hook::Mode::BREAKPOINT);
        QString mode = breakpoint ? tr("Breakpoint") :
                       tr("Replace with %1").arg(hook.value("desired_status").toString());
        if (_paused_hooks.count(key))
        {
            mode = tr("Paused");
        }
        if (!hook.value("enabled").toBool())
        {
            mode = tr("Disabled • %1").arg(mode);
        }
        auto* item = new QTreeWidgetItem(_hooks,
          {label->second, tr("%1 • %2").arg(phaseText(position), mode)});
        item->setData(0, Qt::UserRole, uid);
        item->setData(1, Qt::UserRole, position);
        item->setData(0, Qt::UserRole + 1, breakpoint);
        if (selection && *selection == key)
        {
            _hooks->setCurrentItem(item);
        }
    }
    updateResumeControls();
}

void SidepanelMonitor::hitHook(int uid)
{
    std::optional<HookKey> breakpoint;
    for (const auto value : _hook_snapshot)
    {
        const auto hook = value.toObject();
        if (hook.value("uid").toInt(-1) == uid &&
            hook.value("mode").toInt() == static_cast<int>(Hook::Mode::BREAKPOINT))
        {
            if (breakpoint)
            {
                _info->setText(tr("Breakpoint at node %1. Select the phase to resume.").arg(uid));
                return;
            }
            breakpoint = HookKey{uid, hook.value("position").toInt()};
        }
    }
    if (!breakpoint)
    {
        if (_pending && _pending->type == HOOK_INSERT && _node_labels.count(uid))
        {
            _early_notifications.insert(uid);
        }
        return;
    }
    if (_pending && _pending->type == BREAKPOINT_UNLOCK && _resume_in_flight == breakpoint)
    {
        _early_notifications.insert(uid);
        return;
    }
    if (!_paused_hooks.insert(*breakpoint).second)
    {
        return;
    }
    renderHooks();
    _tools->setCurrentIndex(1);
    {
        const QSignalBlocker blocker(_hooks);
        for (int index = 0; index < _hooks->topLevelItemCount(); ++index)
        {
            auto* item = _hooks->topLevelItem(index);
            if (item->data(0, Qt::UserRole).toInt() == uid &&
                item->data(1, Qt::UserRole).toInt() == breakpoint->second)
            {
                _hooks->setCurrentItem(item);
                break;
            }
        }
    }
    selectHook(false);
    if (_autozoom_breakpoint->isChecked())
    {
        const auto& location = _tree.nodes_by_uid.at(uid);
        emit zoomToBreakpoint(location.tree, location.index);
    }
}

void SidepanelMonitor::updateResumeControls()
{
    const auto key = selectedHook();
    const bool paused = _state == State::Connected && !_resume_in_flight && key &&
                        _paused_hooks.count(*key) != 0;
    for (auto* button : {_resume, _resume_success, _resume_failure})
    {
        button->setEnabled(paused);
    }
}

void SidepanelMonitor::selectHook(bool focus)
{
    const auto key = selectedHook();
    updateResumeControls();
    if (key)
    {
        _node->setCurrentIndex(_node->findData(key->first));
        _position->setCurrentIndex(key->second);
        const auto& location = _tree.nodes_by_uid.at(key->first);
        for (const auto value : _hook_snapshot)
        {
            const auto hook = value.toObject();
            if (hook.value("uid").toInt(-1) == key->first &&
                hook.value("position").toInt(-1) == key->second)
            {
                _mode->setCurrentIndex(hook.value("mode").toInt());
                const auto result = _result->findData(hook.value("desired_status").toString());
                _result->setCurrentIndex(std::max(0, result));
                _once->setChecked(hook.value("once").toBool());
                break;
            }
        }
        if (focus)
        {
            emit focusRuntimeNode(location.tree, location.index);
        }
    }
}

void SidepanelMonitor::applyHook()
{
    const auto key = selectedNodeHook();
    if (!key)
    {
        _info->setText(tr("Select a node before setting a hook."));
        return;
    }
    const auto [uid, position] = *key;
    if (_paused_hooks.count(*key))
    {
        _info->setText(tr("Resume the paused breakpoint before changing its hook."));
        return;
    }
    const auto* phase = qobject_cast<QStandardItemModel*>(_position->model())->item(position);
    if (!phase->isEnabled())
    {
        _info->setText(tr("The executor's version does not confirm support for this hook phase."));
        return;
    }
    const int mode = _mode->currentIndex();
    const auto desired = _result->currentData().toString();
    if (mode == static_cast<int>(Hook::Mode::REPLACE) && desired == "SKIPPED")
    {
        _info->setText(tr("Choose Success or Failure for a replacement."));
        return;
    }
    for (const auto value : _hook_snapshot)
    {
        const auto hook = value.toObject();
        if (hook.value("uid").toInt(-1) == uid && hook.value("position").toInt(-1) != position &&
            (mode == static_cast<int>(Hook::Mode::BREAKPOINT) ||
             hook.value("mode").toInt() == static_cast<int>(Hook::Mode::BREAKPOINT)))
        {
            // The notifier identifies only the node, so two hooks at different
            // phases cannot reliably identify which interactive hook suspended it.
            _info->setText(tr("Remove the hook at the other phase before using a breakpoint."));
            return;
        }
    }
    installHooks(QJsonArray{QJsonObject{
        {"uid", uid}, {"position", position}, {"mode", mode}, {"enabled", true},
        {"once", _once->isChecked()}, {"desired_status", desired}
    }}, tr("Hook installed."));
}

void SidepanelMonitor::installHooks(const QJsonArray& commands, const QString& message)
{
    auto payload = QJsonDocument(commands).toJson(QJsonDocument::Compact);
    if (payload.size() > MaxFrameBytes)
    {
        _info->setText(tr("The hook configuration exceeds the publisher message size limit."));
        return;
    }
    enqueue(HOOK_INSERT, payload, [this, commands, message](const QByteArray&) {
        std::set<int> early;
        for (const auto& value : commands)
        {
            const auto hook = value.toObject();
            const HookKey key{hook.value("uid").toInt(), hook.value("position").toInt()};
            _owned_hooks.insert(key);
            _paused_hooks.erase(key);
            for (int i = 0; i < _hook_snapshot.size(); ++i)
            {
                const auto previous = _hook_snapshot.at(i).toObject();
                if (previous.value("uid").toInt(-1) == key.first &&
                    previous.value("position").toInt(-1) == key.second)
                {
                    _hook_snapshot.removeAt(i);
                    break;
                }
            }
            _hook_snapshot.append(hook);
            if (_early_notifications.erase(key.first))
            {
                early.insert(key.first);
            }
        }
        renderHooks();
        _info->setText(message);
        for (const auto uid : early)
        {
            hitHook(uid);
        }
    });
}

void SidepanelMonitor::saveHookConfiguration()
{
    const auto session = _tree_id;
    QFileDialog dialog(this, tr("Save hook configuration"), {}, tr("Workbench hooks (*.bthooks)"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix("bthooks");
    if (dialog.exec() != QDialog::Accepted || _state != State::Connected || _legacy || _tree_id != session)
    {
        return;
    }
    const auto path = dialog.selectedFiles().value(0);
    if (path.isEmpty())
    {
        return;
    }

    enqueue(HOOKS_DUMP, {}, [this, path](const QByteArray& response) {
        displayHooks(response);
        std::map<QString, int> subtrees;
        for (size_t i = 0; i < _tree.subtrees.size(); ++i)
        {
            subtrees.emplace(_tree.subtrees[i].name, static_cast<int>(i));
        }
        QJsonArray saved;
        for (const auto& value : _hook_snapshot)
        {
            auto hook = value.toObject();
            const auto location = _tree.nodes_by_uid.find(hook.take("uid").toInt(-1));
            const int position = hook.value("position").toInt(-1);
            if (location == _tree.nodes_by_uid.end() || position < 0 || position > 1 ||
                !validHookOptions(hook))
            {
                _info->setText(tr("The executor returned a hook that Workbench cannot save."));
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
            {"hooks", saved}
        };
        const auto bytes = QJsonDocument(profile).toJson(QJsonDocument::Indented);
        if (bytes.size() > MaxFrameBytes)
        {
            _info->setText(tr("The hook configuration exceeds the publisher message size limit."));
            return;
        }
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        {
            _info->setText(tr("Could not save hook configuration: %1").arg(file.errorString()));
            return;
        }
        _info->setText(tr("Hook configuration saved."));
    });
}

void SidepanelMonitor::loadHookConfiguration()
{
    const auto session = _tree_id;
    const auto path = QFileDialog::getOpenFileName(this, tr("Load hook configuration"), {},
                                                   tr("Workbench hooks (*.bthooks);;JSON files (*.json)"));
    if (path.isEmpty() || _state != State::Connected || _legacy || _tree_id != session)
    {
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        _info->setText(tr("Could not open hook configuration: %1").arg(file.errorString()));
        return;
    }
    if (file.size() > MaxFrameBytes)
    {
        _info->setText(tr("The hook configuration exceeds the publisher message size limit."));
        return;
    }
    const auto bytes = file.read(MaxFrameBytes + 1);
    if (bytes.size() > MaxFrameBytes)
    {
        _info->setText(tr("The hook configuration exceeds the publisher message size limit."));
        return;
    }
    QJsonParseError error;
    const auto profile = QJsonDocument::fromJson(bytes, &error).object();
    const auto hooks = profile.value("hooks");
    if (error.error != QJsonParseError::NoError || profile.value("format").toString() != "bt-workbench-hooks" ||
        profile.value("version").toInt() != 1 || !hooks.isArray())
    {
        _info->setText(tr("Invalid Workbench hook configuration."));
        return;
    }
    if (profile.value("tree_signature").toString().toLatin1() != hookTreeIdentity(_tree))
    {
        _info->setText(tr("This hook configuration describes a different runtime tree."));
        return;
    }

    std::map<std::pair<QString, int>, int> resolved_nodes;
    for (const auto& [uid, location] : _tree.nodes_by_uid)
    {
        resolved_nodes.emplace(std::pair{location.tree, location.index}, uid);
    }
    std::map<HookKey, QJsonObject> imported;
    for (const auto& value : hooks.toArray())
    {
        auto hook = value.toObject();
        const auto subtree = hook.take("subtree").toInt(-1);
        if (subtree < 0 || static_cast<size_t>(subtree) >= _tree.subtrees.size())
        {
            _info->setText(tr("The configuration contains an invalid subtree."));
            return;
        }
        const auto index = hook.take("index").toInt(-1);
        const auto node = resolved_nodes.find({_tree.subtrees[subtree].name, index});
        const auto position = hook.value("position").toInt(-1);
        if (node == resolved_nodes.end() || position < 0 || position > 1 || !validHookOptions(hook))
        {
            _info->setText(tr("The configuration contains an invalid node or hook."));
            return;
        }
        if (!qobject_cast<QStandardItemModel*>(_position->model())->item(position)->isEnabled())
        {
            _info->setText(tr("The executor's version does not confirm support for a saved hook phase."));
            return;
        }
        const HookKey key{node->second, position};
        // Only copy supported fields to the publisher, including the resolved UID.
        QJsonObject command{
            {"uid", key.first}, {"position", key.second}, {"mode", hook.value("mode")},
            {"enabled", hook.value("enabled")}, {"once", hook.value("once")},
            {"desired_status", hook.value("desired_status")}
        };
        if (!imported.emplace(key, std::move(command)).second)
        {
            _info->setText(tr("The configuration contains duplicate hooks."));
            return;
        }
    }

    enqueue(HOOKS_DUMP, {}, [this, imported = std::move(imported)](const QByteArray& response) {
        if (_state != State::Connected)
        {
            return;
        }
        displayHooks(response);
        std::map<HookKey, QJsonObject> merged;
        for (const auto& value : _hook_snapshot)
        {
            const auto hook = value.toObject();
            merged.emplace(HookKey{hook.value("uid").toInt(-1), hook.value("position").toInt(-1)}, hook);
        }
        QJsonArray changes;
        for (const auto& [key, command] : imported)
        {
            const auto current = merged.find(key);
            if (current != merged.end())
            {
                if (current->second == command)
                {
                    continue;
                }
                if (_paused_hooks.count(key) || !_owned_hooks.count(key))
                {
                    _info->setText(tr("The configuration conflicts with a paused or externally installed hook."));
                    return;
                }
            }
            merged.insert_or_assign(key, command);
            changes.append(command);
        }
        for (const auto& [key, command] : imported)
        {
            const auto other = merged.find({key.first, 1 - key.second});
            if (other != merged.end() && (command.value("mode").toInt() == static_cast<int>(Hook::Mode::BREAKPOINT) ||
                other->second.value("mode").toInt() == static_cast<int>(Hook::Mode::BREAKPOINT)))
            {
                _info->setText(tr("A saved breakpoint conflicts with a hook at the node's other phase."));
                return;
            }
        }
        if (changes.isEmpty())
        {
            _info->setText(tr("The saved hook configuration is already in effect."));
            return;
        }
        installHooks(changes, tr("Hook configuration loaded."));
    });
}

void SidepanelMonitor::removeSelectedHook()
{
    const auto key = selectedNodeHook();
    if (!key)
    {
        _info->setText(tr("Select a node and phase to remove its hook."));
        return;
    }
    enqueue(HOOK_REMOVE, hookPayload(key->first, key->second), [this, key](const QByteArray&) {
        _owned_hooks.erase(*key);
        _paused_hooks.erase(*key);
        refreshHooks();
        _info->setText(tr("Hook removed."));
    });
}

void SidepanelMonitor::resumeHook(const QString& result)
{
    const auto key = selectedHook();
    if (_state != State::Connected || _resume_in_flight || !key || !_paused_hooks.count(*key))
    {
        return;
    }
    auto payload = hookPayload(key->first, key->second, {
        {"desired_status", result}, {"remove_when_done", _once->isChecked()}
    });
    _resume_in_flight = key;
    updateResumeControls();
    enqueue(BREAKPOINT_UNLOCK, payload, [this, key](const QByteArray&) {
        _resume_in_flight.reset();
        _paused_hooks.erase(*key);
        renderHooks();
        _info->setText(tr("Breakpoint resumed."));
        if (_early_notifications.erase(key->first))
        {
            hitHook(key->first);
        }
    });
}

void SidepanelMonitor::toggleRecording()
{
    if (_recording == Recording::Active)
    {
        stopRecording();
        return;
    }
    if (_state != State::Connected || _legacy || _recording != Recording::Inactive)
    {
        return;
    }
    auto file = QFileDialog::getSaveFileName(this, tr("Save execution log"), {},
                                             tr("BehaviorTree.CPP log (*.btlog)"));
    if (file.isEmpty() || _state != State::Connected)
    {
        return;
    }
    if (!file.endsWith(QStringLiteral(".btlog"), Qt::CaseInsensitive))
    {
        file += QStringLiteral(".btlog");
    }
    _record_file = std::make_unique<QSaveFile>(file);
    if (!_record_file->open(QIODevice::WriteOnly))
    {
        _info->setText(_record_file->errorString());
        _record_file.reset();
        return;
    }

    _recording = Recording::Starting;
    _record_count = 0;
    _record_buffer_full = false;
    updateControls();
    enqueue(TOGGLE_RECORDING, QByteArrayLiteral("start"), [this](const QByteArray& payload) {
        bool valid = false;
        const auto epoch = payload.toLongLong(&valid);
        const auto header = Replay::fileHeader(_tree_xml, epoch);
        _recording = Recording::Active;
        if (!valid || header.isEmpty() || _record_file->write(header) != header.size())
        {
            _record_file.reset();
            _info->setText(tr("Could not write the execution log header."));
            stopRecording();
            return;
        }
        _last_transitions = -TransitionsPeriodMs;
        _info->setText(tr("Recording transitions…"));
        updateControls();
    });
}

void SidepanelMonitor::stopRecording()
{
    if (_recording != Recording::Active)
    {
        return;
    }
    _recording = Recording::Stopping;
    updateControls();
    enqueue(TOGGLE_RECORDING, QByteArrayLiteral("stop"), [this](const QByteArray&) {
        fetchTransitions(true);
    });
}

void SidepanelMonitor::fetchTransitions(bool final_batch)
{
    enqueue(GET_TRANSITIONS, {}, [this, final_batch](const QByteArray& payload) {
        appendTransitions(payload);
        if (final_batch)
        {
            finishRecording();
        }
    });
}

void SidepanelMonitor::appendTransitions(const QByteArray& payload)
{
    if (!_record_file)
    {
        return;
    }
    const auto count = payload.size() / Replay::V4TransitionBytes;
    if (payload.size() % Replay::V4TransitionBytes != 0 || count > TransitionBufferLimit)
    {
        throw std::runtime_error("Invalid execution log transition batch");
    }
    for (int offset = 0; offset < payload.size(); offset += Replay::V4TransitionBytes)
    {
        uint16_t uid = 0;
        Deserialize(payload.constData(), offset + 6, uid);
        const auto status = static_cast<uint8_t>(payload[offset + 8]);
        if (!validStatus(status) || _tree.nodes_by_uid.count(uid) != 1)
        {
            throw std::runtime_error("Invalid transition in the execution log");
        }
    }
    if (_record_file->write(payload) != payload.size())
    {
        _info->setText(_record_file->errorString());
        _record_file.reset();
        stopRecording();
        return;
    }
    _record_count += count;
    if (count == TransitionBufferLimit)
    {
        _record_buffer_full = true;
        _info->setText(tr("The publisher buffer filled. Some transitions may be missing."));
    }
}

void SidepanelMonitor::finishRecording(const QString& message)
{
    if (_record_file)
    {
        if (_recording != Recording::Starting)
        {
            auto summary = tr("Saved %1 transitions.").arg(_record_count);
            if (_record_buffer_full)
            {
                summary += tr(" The publisher buffer filled during recording.");
            }
            if (!message.isEmpty())
            {
                summary = message + ' ' + summary;
            }
            if (!_record_file->commit())
            {
                summary = _record_file->errorString();
            }
            _info->setText(summary);
        }
        _record_file.reset();
    }
    _recording = Recording::Inactive;
    updateControls();
}
