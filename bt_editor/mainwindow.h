#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QColor>
#include <QDebug>
#include <nodes/Node>
#include <QTreeWidgetItem>
#include <QShortcut>
#include <QShowEvent>
#include <QTimer>
#include <deque>
#include <thread>
#include <mutex>
#include <optional>
#include <nodes/DataModelRegistry>

#include "graphic_container.h"
#include "XML_utilities.hpp"
#include "sidepanel_editor.h"
#include "sidepanel_replay.h"
#include "models/SubtreeNodeModel.hpp"
#include "tree_project.h"

class QDockWidget;
class QComboBox;
class QGraphicsView;
class QLineEdit;
class QLabel;
class QMenu;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QTreeWidget;

namespace WorkbenchTheme { struct Colors; }

#ifdef ZMQ_FOUND
#include "sidepanel_monitor.h"
#endif

namespace Ui {
class MainWindow;
}

namespace QtNodes{
class FlowView;
class FlowScene;
class Node;
}


class MainWindow : public QMainWindow
{
    Q_OBJECT

    enum SubtreeExpandOption{ SUBTREE_EXPAND,
                              SUBTREE_COLLAPSE,
                              SUBTREE_CHANGE,
                              SUBTREE_REFRESH};

public:
    explicit MainWindow(GraphicMode initial_mode,
                        const QString& monitor_address = "",
                        const QString& monitor_pub_port = "",
                        const QString& monitor_srv_port = "",
                        const bool monitor_autoconnect = false,
                        QWidget *parent = nullptr);
    ~MainWindow() override;

    bool loadFromXML(const QString &xml_text, QString* error = nullptr);
    bool loadTreeFile(const QString& path, QString* error = nullptr);
    bool loadReplayFile(const QString& path, QString* error = nullptr);
    bool saveTreeProject(QString* error = nullptr);

    QString saveToXML() const ;

    GraphicContainer* currentTabInfo();

    GraphicContainer *getTabByName(const QString& name);

    void clearTreeModels();

    const NodeModels &registeredModels() const;

    void resetTreeStyle(AbsBehaviorTree &tree);

    GraphicMode getGraphicMode(void) const;

public slots:

    void onAutoArrange();

    void onSaveSvg();

    void onSceneChanged();

    void onPushUndo();

    void onUndoInvoked();

    void onRedoInvoked();

    void onConnectionUpdate(bool connected);

    void onRequestSubTreeExpand(GraphicContainer& container,
                                QtNodes::Node& node);

    void onAddToModelRegistry(const NodeModel& model);

    void onDestroySubTree(const QString &ID);

    void onModelRemoveRequested(QString ID);

    virtual void closeEvent(QCloseEvent *event) override;

    void on_actionLoad_triggered();

    void on_actionSave_triggered();

    void onSubtreeSelected(const QString& subtreeName);

    void on_splitter_splitterMoved(int pos = 0, int index = 0);

    void on_toolButtonReorder_pressed();

    void on_toolButtonSaveSvg_pressed();

    void on_toolButtonCenterView_pressed();

    void onCreateAbsBehaviorTree(const AbsBehaviorTree &tree,
                                 const QString &bt_name,
                                 bool secondary_tabs = true);

    void onChangeNodesStatus(const QString& bt_name, const std::vector<std::pair<int, NodeStatus>>& node_status);

    void on_toolButtonLayout_clicked();

    void on_actionEditor_mode_triggered();

    void on_actionMonitor_mode_triggered();

    void on_actionReplay_mode_triggered();

    void on_tabWidget_currentChanged(int index);

    void onActionClearTriggered(bool create_new);

    void on_actionClear_triggered();

    void onTreeNodeEdited(QString prev_ID, QString new_ID);

    void onTabCustomContextMenuRequested(const QPoint &pos);

    void onTabRenameRequested(int tab_index, QString new_name = QString());

    void onTabSetMainTree(int tab_index);

signals:
    void updateGraphic();

private slots:
    void on_actionAbout_triggered();

    void on_actionReportIssue_triggered();

public:

    void lockEditing(const bool locked);

private:

    void updateCurrentMode();
    void switchMode(GraphicMode mode);
    void clearTabs();
    void resetRuntimeTabs();
    void focusRuntimeNode(const QString& tree, int index);
    void zoomToBreakpoint(const QString& tree, int index);
    void onReplayNodeStates(const QString& tree, const std::vector<Replay::NodeState>& states);
    void updateNodeStyle(QtNodes::Node& node, NodeStatus current, NodeStatus previous);
    void loadTreeFileAsync(const QString& path);
    bool applyTreeProject(std::shared_ptr<TreeProject> project, QString* error);
    void setupWorkspaceTools();
    void showKeyboardShortcuts();
    void showXmlPreferences();
    void applyAppearance(const WorkbenchTheme::Colors& colors);
    void populateRecentProjects();
    void rememberRecentProject(const QString& path);
    void updateWorkspaceTools();
    void scheduleWorkspaceUpdate();
    void refreshSearchResults();
    void updateComparison(bool fit = false);
    void refreshProjectFiles();
    void refreshTreeDiagnostics();
    void saveTreeAs(bool project);
    void editProjectIncludes(const QString& path);
    void chooseTreeFile(const QString& name);
    bool saveProjectFile(const QString& file, QString* error = nullptr);
    bool validateForSave(QString* error, const QString& file = {}) const;
    QDomDocument buildEditorDocument() const;

    bool eventFilter(QObject *obj, QEvent *event) override;

    void resizeEvent(QResizeEvent *) override;

    GraphicContainer* createTab(const QString &name);

    void refreshNodesLayout(QtNodes::PortLayout new_layout);

    void refreshExpandedSubtrees();

    void streamElementAttributes(QXmlStreamWriter &stream, const QDomElement &element) const;

    QString xmlDocumentToString(const QDomDocument &document) const;

    void recursivelySaveNodeCanonically(QXmlStreamWriter &stream, const QDomNode &parent_node) const;

    struct SavedState
    {
        QString main_tree;
        QString btcpp_format;
        NodeModels models;
        QString current_tab_name;
        QStringList tab_order;
        std::shared_ptr<TreeProject> project;
        QTransform view_transform;
        QRectF view_area;
        std::map<QString, QByteArray> json_states;
        bool operator ==( const SavedState& other) const;
        bool operator !=( const SavedState& other) const { return !( *this == other); }
    };

    struct EditorWorkspace
    {
        SavedState state;
        std::deque<SavedState> undo;
        std::deque<SavedState> redo;
    };

    void loadSavedStateFromJson(SavedState state);

    QtNodes::Node *subTreeExpand(GraphicContainer& container,
                       QtNodes::Node &node,
                       SubtreeExpandOption option);

    Ui::MainWindow *ui;

    GraphicMode _current_mode;

    std::shared_ptr<QtNodes::DataModelRegistry> _model_registry;

    std::map<QString, GraphicContainer*> _tab_info;
    std::map<QString, AbsBehaviorTree> _runtime_trees;

    std::mutex _mutex;

    std::deque<SavedState> _undo_stack;
    std::deque<SavedState> _redo_stack;
    SavedState _current_state;
    QtNodes::PortLayout _current_layout;

    NodeModels _treenode_models;

    QString _main_tree;
    QString _btcpp_format = QStringLiteral("4");
    std::shared_ptr<TreeProject> _project;
    quint64 _project_open_revision = 0;
    std::optional<EditorWorkspace> _editor_workspace;
    QDockWidget* _xml_dock = nullptr;
    QDockWidget* _search_dock = nullptr;
    QDockWidget* _compare_dock = nullptr;
    QDockWidget* _project_dock = nullptr;
    QPlainTextEdit* _xml_preview = nullptr;
    QLineEdit* _node_query = nullptr;
    QListWidget* _node_results = nullptr;
    QComboBox* _comparison_tree = nullptr;
    QGraphicsView* _comparison_view = nullptr;
    QTreeWidget* _project_files = nullptr;
    QPushButton* _project_includes = nullptr;
    QLabel* _hierarchy_banner = nullptr;
    QMap<QString, QStringList> _tree_diagnostics;
    QMenu* _recent_projects = nullptr;
    QColor _canvas_color;
    QAction* _save_as_action = nullptr;
    QAction* _save_project_action = nullptr;
    QAction* _create_project_action = nullptr;
    QTimer* _workspace_timer = nullptr;
    bool _validate_ports = true;

    SidepanelEditor* _editor_widget;
    SidepanelReplay* _replay_widget;
#ifdef ZMQ_FOUND
    SidepanelMonitor* _monitor_widget;
    bool _close_after_monitor_disconnect = false;
#endif

    QString _monitor_address;
    QString _monitor_publisher_port;
    QString _monitor_server_port;
    bool _monitor_autoconnect;

    MainWindow::SavedState saveCurrentState();
    void clearUndoStacks();
};






#endif // MAINWINDOW_H
