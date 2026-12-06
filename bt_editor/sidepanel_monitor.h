#ifndef SIDEPANEL_MONITOR_H
#define SIDEPANEL_MONITOR_H

#include <QFrame>

#include "monitor_session.h"

namespace Ui {
class SidepanelMonitor;
}

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QTabWidget;
class QTreeWidget;

class SidepanelMonitor : public QFrame {
  Q_OBJECT

 public:
  static constexpr int _load_tree_autoconnect_timeout_ms = 10000;

  explicit SidepanelMonitor(QWidget* parent = nullptr,
                            const QString& address = {},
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
  void changeNodeStyle(
      const QString& bt_name,
      const std::vector<std::pair<int, NodeStatus>>& node_status);
  void addNewModel(const NodeModel& new_model);
  void focusRuntimeNode(const QString& tree, int index);
  void zoomToBreakpoint(const QString& tree, int index);

 private:
  using State = MonitorSession::State;
  using Recording = MonitorSession::Recording;
  using HookMode = MonitorSession::HookMode;
  using HookKey = MonitorSession::HookKey;

  void setupMonitorControls();
  void updateControls();
  void updateObservation();
  void showConnectionState(State state, const QString& endpoint);
  void displayTree();
  void displayStatuses(
      const std::vector<MonitorSession::StatusChange>& statuses,
      qint64 elapsed_ms, int snapshots);
  void displayBlackboard(const nlohmann::json& contents);
  void renderHooks();
  void showBreakpoint(HookKey key);
  void applyHook();
  void saveHookConfiguration();
  void loadHookConfiguration();
  void removeSelectedHook();
  void resumeHook(NodeStatus result);
  void updateResumeControls();
  void focusSelectedNode();
  void selectHook(bool focus = true);
  std::optional<HookKey> selectedNodeHook() const;
  std::optional<HookKey> selectedHook() const;
  void toggleRecording();

  std::unique_ptr<Ui::SidepanelMonitor> ui;
  MonitorSession _session;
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
  QTreeWidget* _hooks = nullptr;
  QPushButton* _resume = nullptr;
  QPushButton* _resume_success = nullptr;
  QPushButton* _resume_failure = nullptr;
  QPushButton* _record_button = nullptr;
  QLabel* _info = nullptr;
  int _load_tree_timeout_ms = 1000;
  std::map<int, QString> _node_labels;
};

#endif
