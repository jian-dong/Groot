#include "sidepanel_monitor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QFileDialog>
#include <QFormLayout>
#include <QIntValidator>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <algorithm>
#include <utility>

#include "ui_sidepanel_monitor.h"
#include "utils.h"

namespace {
QString blackboardItemPath(const QTreeWidgetItem* parent, QString key) {
  // Keep an unambiguous path even when a Blackboard key contains slashes.
  key.replace('~', QStringLiteral("~0"));
  key.replace('/', QStringLiteral("~1"));
  return (parent ? parent->data(0, Qt::UserRole).toString() : QString()) + '/' +
         key;
}

QString phaseText(int position) {
  return position == 0 ? QObject::tr("Before tick") : QObject::tr("After tick");
}

}  // namespace

SidepanelMonitor::SidepanelMonitor(QWidget* parent, const QString& address,
                                   const QString& server_port)
    : QFrame(parent), ui(std::make_unique<Ui::SidepanelMonitor>()) {
  ui->setupUi(this);
  if (!address.isEmpty()) {
    ui->lineEdit_address->setText(address);
  }
  if (!server_port.isEmpty()) {
    ui->lineEdit_server->setText(server_port);
  }
  ui->lineEdit_server->setValidator(new QIntValidator(1, 65535, this));
  ui->labelCount->setWordWrap(true);
  ui->labelCount->setTextFormat(Qt::PlainText);
  setupMonitorControls();
  updateControls();

  connect(&_session, &MonitorSession::stateChanged, this,
          &SidepanelMonitor::showConnectionState);
  connect(&_session, &MonitorSession::activityChanged, _info, &QLabel::setText);
  connect(&_session, &MonitorSession::treeAvailable, this,
          &SidepanelMonitor::displayTree);
  connect(&_session, &MonitorSession::statusReceived, this,
          &SidepanelMonitor::displayStatuses);
  connect(&_session, &MonitorSession::blackboardReceived, this,
          &SidepanelMonitor::displayBlackboard);
  connect(&_session, &MonitorSession::hooksChanged, this,
          &SidepanelMonitor::renderHooks);
  connect(&_session, &MonitorSession::breakpointReached, this,
          &SidepanelMonitor::showBreakpoint);
  connect(&_session, &MonitorSession::recordingChanged, this,
          &SidepanelMonitor::updateControls);
}

SidepanelMonitor::~SidepanelMonitor() = default;

void SidepanelMonitor::setupMonitorControls() {
  _record_button = new QPushButton(tr("Start recording…"), this);
  _record_button->setObjectName("monitorRecord");
  ui->verticalLayout->insertWidget(2, _record_button);
  connect(_record_button, &QPushButton::clicked, this,
          &SidepanelMonitor::toggleRecording);

  _tools = new QTabWidget(this);
  _tools->setObjectName("monitorTools");
  ui->verticalLayout->insertWidget(3, _tools, 1);
  ui->verticalSpacer->changeSize(0, 0, QSizePolicy::Minimum,
                                 QSizePolicy::Minimum);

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
  _autozoom_breakpoint->setChecked(
      QSettings().value("Monitor/autoZoomOnBreakpoint", true).toBool());
  form->addRow(tr("Node"), _node);
  form->addRow(tr("Phase"), _position);
  form->addRow(tr("Mode"), _mode);
  form->addRow(tr("Result"), _result);
  form->addRow(_once);
  form->addRow(_autozoom_breakpoint);
  connect(_autozoom_breakpoint, &QCheckBox::toggled, this, [](bool checked) {
    QSettings().setValue("Monitor/autoZoomOnBreakpoint", checked);
  });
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
  connect(save, &QPushButton::clicked, this,
          &SidepanelMonitor::saveHookConfiguration);
  connect(load, &QPushButton::clicked, this,
          &SidepanelMonitor::loadHookConfiguration);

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
  for (auto* button : {_resume, _resume_success, _resume_failure}) {
    button->setEnabled(false);
    resume_buttons->addWidget(button);
  }
  debug_layout->addLayout(resume_buttons);
  _tools->addTab(debug, tr("Debug"));
  connect(apply, &QPushButton::clicked, this, &SidepanelMonitor::applyHook);
  connect(remove, &QPushButton::clicked, this,
          &SidepanelMonitor::removeSelectedHook);
  connect(_resume, &QPushButton::clicked, this,
          [this] { resumeHook(NodeStatus::SKIPPED); });
  connect(_resume_success, &QPushButton::clicked, this,
          [this] { resumeHook(NodeStatus::SUCCESS); });
  connect(_resume_failure, &QPushButton::clicked, this,
          [this] { resumeHook(NodeStatus::FAILURE); });
  connect(_node, qOverload<int>(&QComboBox::activated), this,
          &SidepanelMonitor::focusSelectedNode);
  connect(_hooks, &QTreeWidget::itemSelectionChanged, this,
          [this] { selectHook(); });
  connect(_mode, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [this](int mode) {
            const bool dummy = mode == static_cast<int>(HookMode::DUMMY);
            if (dummy) {
              _position->setCurrentIndex(0);
            }
            _position->setEnabled(!dummy);
            if (mode != static_cast<int>(HookMode::BREAKPOINT) &&
                _result->currentIndex() == 0) {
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
  _status_history->setHeaderLabels(
      {tr("Elapsed (s)"), tr("Node"), tr("Observed status")});
  _status_history->setRootIsDecorated(false);
  _status_history->setUniformRowHeights(true);
  _status_history->setToolTip(
      tr("Recent changes observed in status polls. Use recording for the full "
         "transition log."));
  _tools->addTab(_status_history, tr("History"));
  connect(_status_history, &QTreeWidget::itemActivated, this,
          [this](QTreeWidgetItem* item) {
            const auto location = _session.tree().nodes_by_uid.find(
                item->data(0, Qt::UserRole).toInt());
            if (location != _session.tree().nodes_by_uid.end()) {
              emit focusRuntimeNode(location->second.tree,
                                    location->second.index);
            }
          });
  _tools->setCurrentIndex(0);
  connect(_board, &QComboBox::currentIndexChanged, this, [this] {
    _values->clear();
    updateObservation();
  });
  connect(_tools, &QTabWidget::currentChanged, this,
          &SidepanelMonitor::updateObservation);

  _info = new QLabel(this);
  _info->setObjectName("monitorActivity");
  _info->setTextFormat(Qt::PlainText);
  _info->setWordWrap(true);
  ui->verticalLayout->insertWidget(4, _info);
}

void SidepanelMonitor::updateControls() {
  const bool idle = _session.state() == State::Disconnected;
  ui->lineEdit_address->setEnabled(idle);
  ui->lineEdit_server->setEnabled(idle);
  const bool active = _session.state() == State::Connected;
  _tools->setEnabled(active);
  const int dummy_index = static_cast<int>(HookMode::DUMMY);
  if (active && _session.tree().supports_dummy_hooks) {
    if (_mode->count() == dummy_index) {
      _mode->addItem(tr("Run as dummy"));
    }
    _mode->setToolTip(
        tr("Skip the node's execution and return the selected result."));
  } else {
    _mode->removeItem(dummy_index);
    _mode->setToolTip(tr("Run as dummy requires the Workbench runtime patch."));
  }
  _record_button->setEnabled(active &&
                             (_session.recording() == Recording::Inactive ||
                              _session.recording() == Recording::Active));
  _record_button->setText(_session.recording() == Recording::Inactive
                              ? tr("Start recording…")
                              : tr("Stop recording"));
}

void SidepanelMonitor::set_load_tree_timeout_ms(int timeout_ms) {
  _load_tree_timeout_ms = timeout_ms;
}

void SidepanelMonitor::on_Connect() {
  if (needsDisconnect()) {
    clear();
    return;
  }
  auto field = [](QLineEdit* edit) {
    const auto text = edit->text().trimmed();
    return text.isEmpty() ? edit->placeholderText() : text;
  };
  bool valid_port = false;
  const auto port = field(ui->lineEdit_server).toUInt(&valid_port);
  _session.connectToPublisher(field(ui->lineEdit_address),
                              valid_port ? port : 0,
                              std::exchange(_load_tree_timeout_ms, 1000));
}

void SidepanelMonitor::clear() { _session.disconnectGracefully(); }

bool SidepanelMonitor::needsDisconnect() const {
  return _session.state() != State::Disconnected;
}

void SidepanelMonitor::showConnectionState(State state,
                                           const QString& endpoint) {
  switch (state) {
    case State::Connecting:
      ui->labelCount->setText(tr("Connecting to %1…").arg(endpoint));
      break;
    case State::Connected:
      ui->labelCount->setText(tr("Connected"));
      break;
    case State::Disconnecting:
      ui->labelCount->setText(tr("Disconnecting…"));
      break;
    case State::Disconnected:
      _node_labels.clear();
      _node->clear();
      _board->clear();
      _hooks->clear();
      _values->clear();
      ui->labelCount->setText(tr("Disconnected"));
      break;
  }
  updateControls();
  if (state == State::Connected || state == State::Disconnected) {
    emit connectionUpdate(state == State::Connected);
  }
}

void SidepanelMonitor::updateObservation() {
  using Observation = MonitorSession::Observation;
  switch (_tools->currentIndex()) {
    case 0:
      _session.observe(Observation::Blackboard,
                       _board->currentData().toString());
      break;
    case 1:
      _session.observe(Observation::Hooks);
      break;
    default:
      _session.observe(Observation::Status);
      break;
  }
}

void SidepanelMonitor::displayTree() {
  const auto& tree = _session.tree();
  _status_history->clear();
  _node_labels.clear();
  _node->clear();
  _board->clear();
  emit treeReset();

  std::map<QString, const AbsBehaviorTree*> by_name;
  std::set<QString> registered;
  std::set<QString> blackboards;
  for (const auto& subtree : tree.subtrees) {
    by_name.emplace(subtree.name, &subtree.tree);
    if (!subtree.blackboard.isEmpty() && !subtree.blackboard.contains(';') &&
        blackboards.insert(subtree.blackboard).second) {
      _board->addItem(subtree.name, subtree.blackboard);
    }
    for (const auto& node : subtree.tree.nodes()) {
      const auto& id = node.model.registration_ID;
      if (BuiltinNodeModels().count(id) == 0 && registered.insert(id).second) {
        emit addNewModel(node.model);
      }
    }
    emit loadBehaviorTree(subtree.tree, subtree.name);
  }

  for (const auto& [uid, location] : tree.nodes_by_uid) {
    const auto* node = by_name.at(location.tree)->node(location.index);
    _node_labels.emplace(
        uid,
        tr("%1 / %2 [%3]").arg(location.tree, node->instance_name).arg(uid));
  }
  for (const auto& [uid, label] : _node_labels) {
    _node->addItem(label, uid);
  }
  _node->setCurrentIndex(-1);
  updateObservation();
  emit focusRuntimeNode(tree.subtrees.front().name, 1);
}

void SidepanelMonitor::displayStatuses(
    const std::vector<MonitorSession::StatusChange>& statuses,
    qint64 elapsed_ms, int snapshots) {
  std::map<QString, std::vector<std::pair<int, NodeStatus>>> updates;
  std::vector<MonitorSession::StatusChange> changes;
  for (const auto& status : statuses) {
    const auto& location = _session.tree().nodes_by_uid.at(status.uid);
    updates[location.tree].emplace_back(location.index, status.display_status);
    if (!status.initial) {
      changes.push_back(status);
    }
  }
  if (!changes.empty()) {
    constexpr int history_limit = 200;
    const auto time = QString::number(elapsed_ms / 1000.0, 'f', 3);
    const auto rows =
        std::min(changes.size(), static_cast<size_t>(history_limit));
    const auto discard = _status_history->topLevelItemCount() +
                         static_cast<int>(rows) - history_limit;
    for (int i = 0; i < discard; ++i) {
      delete _status_history->takeTopLevelItem(0);
    }
    for (auto it = changes.end() - rows; it != changes.end(); ++it) {
      auto status = QString::fromStdString(BT::toStr(it->display_status));
      if (it->idle_after) {
        status = tr("IDLE after %1").arg(status);
      }
      auto* item = new QTreeWidgetItem(
          _status_history, {time, _node_labels.at(it->uid), status});
      item->setData(0, Qt::UserRole, it->uid);
    }
  }
  for (const auto& [name, nodes] : updates) {
    emit changeNodeStyle(name, nodes);
  }
  ui->labelCount->setText(tr("Status updates: %1").arg(snapshots));
}

void SidepanelMonitor::displayBlackboard(const nlohmann::json& contents) {
  using Json = nlohmann::json;

  QSet<QString> expanded;
  const bool first = _values->topLevelItemCount() == 0;
  for (QTreeWidgetItemIterator it(_values); *it; ++it) {
    if ((*it)->isExpanded()) {
      expanded.insert((*it)->data(0, Qt::UserRole).toString());
    }
  }
  _values->clear();

  struct PendingValue {
    QTreeWidgetItem* parent;
    const Json* value;
  };
  std::vector<PendingValue> pending;
  for (const auto& [board, entries] : contents.items()) {
    const auto name = QString::fromStdString(board);
    auto* group = new QTreeWidgetItem(_values, {name, {}});
    const auto path = blackboardItemPath(nullptr, name);
    group->setData(0, Qt::UserRole, path);
    group->setExpanded(first || expanded.contains(path));
    pending.push_back({group, &entries});
  }
  while (!pending.empty()) {
    const auto [parent, values] = pending.back();
    pending.pop_back();
    for (const auto& [key, value] : values->items()) {
      const auto key_text = QString::fromStdString(key);
      const auto label =
          values->is_array() ? QStringLiteral("[%1]").arg(key_text) : key_text;
      const auto path = blackboardItemPath(parent, key_text);
      if (value.is_array() || value.is_object()) {
        const auto summary =
            value.is_array()
                ? tr("%n item(s)", nullptr, static_cast<int>(value.size()))
                : tr("%n field(s)", nullptr, static_cast<int>(value.size()));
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

std::optional<SidepanelMonitor::HookKey> SidepanelMonitor::selectedNodeHook()
    const {
  if (_node->currentIndex() < 0 ||
      _node->currentText() != _node->itemText(_node->currentIndex())) {
    return std::nullopt;
  }
  return HookKey{_node->currentData().toInt(), _position->currentIndex()};
}

std::optional<SidepanelMonitor::HookKey> SidepanelMonitor::selectedHook()
    const {
  const auto* item = _hooks->currentItem();
  if (!item) {
    return std::nullopt;
  }
  return HookKey{item->data(0, Qt::UserRole).toInt(),
                 item->data(1, Qt::UserRole).toInt()};
}

void SidepanelMonitor::focusSelectedNode() {
  if (const auto node = selectedNodeHook()) {
    const auto& location = _session.tree().nodes_by_uid.at(node->first);
    emit focusRuntimeNode(location.tree, location.index);
  }
}

void SidepanelMonitor::renderHooks() {
  const auto selection = selectedHook();
  const QSignalBlocker blocker(_hooks);
  _hooks->clear();
  for (const auto& hook : _session.hooks()) {
    const auto [uid, position] = hook.key;
    const auto label = _node_labels.find(uid);
    if (label == _node_labels.end()) {
      continue;
    }
    const bool breakpoint = hook.mode == HookMode::BREAKPOINT;
    QString mode = tr("Breakpoint");
    if (hook.mode == HookMode::DUMMY) {
      mode = tr("Dummy returns %1").arg(hook.result);
    } else if (hook.mode == HookMode::REPLACE) {
      mode = tr("Replace with %1").arg(hook.result);
    }
    if (hook.paused) {
      mode = tr("Paused");
    }
    if (!hook.enabled) {
      mode = tr("Disabled • %1").arg(mode);
    }
    auto* item = new QTreeWidgetItem(
        _hooks, {label->second, tr("%1 • %2").arg(phaseText(position), mode)});
    item->setData(0, Qt::UserRole, uid);
    item->setData(1, Qt::UserRole, position);
    item->setData(0, Qt::UserRole + 1, breakpoint);
    if (selection && *selection == hook.key) {
      _hooks->setCurrentItem(item);
    }
  }
  updateResumeControls();
}

void SidepanelMonitor::showBreakpoint(HookKey key) {
  const auto [uid, position] = key;
  _tools->setCurrentIndex(1);
  {
    const QSignalBlocker blocker(_hooks);
    for (int index = 0; index < _hooks->topLevelItemCount(); ++index) {
      auto* item = _hooks->topLevelItem(index);
      if (item->data(0, Qt::UserRole).toInt() == uid &&
          item->data(1, Qt::UserRole).toInt() == position) {
        _hooks->setCurrentItem(item);
        break;
      }
    }
  }
  selectHook(false);
  if (_autozoom_breakpoint->isChecked()) {
    const auto& location = _session.tree().nodes_by_uid.at(uid);
    emit zoomToBreakpoint(location.tree, location.index);
  }
}

void SidepanelMonitor::updateResumeControls() {
  const auto key = selectedHook();
  const bool paused = key && _session.canResume(*key);
  for (auto* button : {_resume, _resume_success, _resume_failure}) {
    button->setEnabled(paused);
  }
}

void SidepanelMonitor::selectHook(bool focus) {
  const auto key = selectedHook();
  updateResumeControls();
  if (key) {
    _node->setCurrentIndex(_node->findData(key->first));
    _position->setCurrentIndex(key->second);
    const auto& location = _session.tree().nodes_by_uid.at(key->first);
    for (const auto& hook : _session.hooks()) {
      if (hook.key == *key) {
        _mode->setCurrentIndex(static_cast<int>(hook.mode));
        _result->setCurrentIndex(std::max(0, _result->findData(hook.result)));
        _once->setChecked(hook.once);
        break;
      }
    }
    if (focus) {
      emit focusRuntimeNode(location.tree, location.index);
    }
  }
}

void SidepanelMonitor::applyHook() {
  const auto key = selectedNodeHook();
  if (!key) {
    _info->setText(tr("Select a node before setting a hook."));
    return;
  }
  _session.setHook(*key, static_cast<HookMode>(_mode->currentIndex()),
                   BT::convertFromString<NodeStatus>(
                       _result->currentData().toString().toStdString()),
                   _once->isChecked());
}

void SidepanelMonitor::saveHookConfiguration() {
  const auto revision = _session.revision();
  QFileDialog dialog(this, tr("Save hook configuration"), {},
                     tr("Workbench hooks (*.bthooks)"));
  dialog.setAcceptMode(QFileDialog::AcceptSave);
  dialog.setDefaultSuffix("bthooks");
  if (dialog.exec() == QDialog::Accepted && revision == _session.revision()) {
    _session.saveHooks(dialog.selectedFiles().value(0));
  }
}

void SidepanelMonitor::loadHookConfiguration() {
  const auto revision = _session.revision();
  const auto path = QFileDialog::getOpenFileName(
      this, tr("Load hook configuration"), {},
      tr("Workbench hooks (*.bthooks);;JSON files (*.json)"));
  if (revision == _session.revision()) {
    _session.loadHooks(path);
  }
}

void SidepanelMonitor::removeSelectedHook() {
  const auto key = selectedNodeHook();
  if (!key) {
    _info->setText(tr("Select a node and phase to remove its hook."));
    return;
  }
  _session.removeHook(*key);
}

void SidepanelMonitor::resumeHook(NodeStatus result) {
  if (const auto key = selectedHook()) {
    _session.resumeHook(*key, result, _once->isChecked());
  }
}

void SidepanelMonitor::toggleRecording() {
  if (_session.recording() == Recording::Active) {
    _session.stopRecording();
    return;
  }
  if (_session.state() != State::Connected ||
      _session.recording() != Recording::Inactive) {
    return;
  }
  const auto revision = _session.revision();
  auto path = QFileDialog::getSaveFileName(
      this, tr("Save execution log"), {}, tr("BehaviorTree.CPP log (*.btlog)"));
  if (path.isEmpty() || revision != _session.revision()) {
    return;
  }
  if (!path.endsWith(QStringLiteral(".btlog"), Qt::CaseInsensitive)) {
    path += QStringLiteral(".btlog");
  }
  _session.startRecording(path);
}
