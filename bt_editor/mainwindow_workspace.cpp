#include "mainwindow.h"
#include "ui_mainwindow.h"

#include "models/BehaviorTreeNodeModel.hpp"
#include "XML_utilities.hpp"
#include "workbench_theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QTreeWidget>
#include <QWheelEvent>
#include <nodes/ConnectionStyle>
#include <nodes/NodeStyle>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>

namespace
{
constexpr auto TreeMimeType = "application/x-bt-workbench-tree";

class ProjectFilesView : public QTreeWidget
{
public:
    using QTreeWidget::QTreeWidget;

protected:
    QMimeData* mimeData(const QList<QTreeWidgetItem*>& items) const override
    {
        auto* data = new QMimeData;
        if (items.size() == 1 && items.front()->parent())
        {
            data->setData(TreeMimeType, items.front()->data(0, Qt::UserRole).toString().toUtf8());
        }
        return data;
    }
};

class ComparisonView : public QGraphicsView
{
public:
    using QGraphicsView::QGraphicsView;
    std::function<void(const QString&)> openTree;

protected:
    void dragEnterEvent(QDragEnterEvent* event) override
    {
        if (event->mimeData()->hasFormat(TreeMimeType))
        {
            event->acceptProposedAction();
        }
    }

    void dragMoveEvent(QDragMoveEvent* event) override
    {
        if (event->mimeData()->hasFormat(TreeMimeType))
        {
            event->acceptProposedAction();
        }
    }

    void dropEvent(QDropEvent* event) override
    {
        if (openTree && event->mimeData()->hasFormat(TreeMimeType))
        {
            openTree(QString::fromUtf8(event->mimeData()->data(TreeMimeType)));
            event->acceptProposedAction();
        }
    }

    void wheelEvent(QWheelEvent* event) override
    {
        const qreal factor = event->angleDelta().y() > 0 ? 1.15 : 1.0 / 1.15;
        const qreal zoom = transform().m11() * factor;
        if (zoom >= 0.015 && zoom <= 4.0)
        {
            scale(factor, factor);
        }
        event->accept();
    }
};

bool reportError(QWidget* parent, const QString& heading, const QString& message, QString* error)
{
    if (error)
    {
        *error = message;
    }
    else
    {
        QMessageBox::warning(parent, heading, message);
    }
    return false;
}
}  // namespace

void MainWindow::setupWorkspaceTools()
{
    _validate_ports = QSettings().value("Editor/validatePorts", true).toBool();
    auto* view_menu = menuBar()->insertMenu(ui->menuMode->menuAction(), new QMenu(tr("&View"), this));
    auto* menu = view_menu->menu();
    auto makeDock = [&](const QString& name, const QString& title, Qt::DockWidgetArea area) {
        auto* dock = new QDockWidget(title, this);
        dock->setObjectName(name);
        addDockWidget(area, dock);
        dock->hide();
        menu->addAction(dock->toggleViewAction());
        return dock;
    };

    ui->menuLoad->insertAction(ui->actionClear, ui->actionLoad);
    ui->menuLoad->insertAction(ui->actionClear, ui->actionSave);
    _recent_projects = new QMenu(tr("Recent Projects"), ui->menuLoad);
    _recent_projects->setObjectName("recentProjectsMenu");
    ui->menuLoad->insertMenu(ui->actionClear, _recent_projects);
    connect(_recent_projects, &QMenu::aboutToShow, this, &MainWindow::populateRecentProjects);

    auto* appearance = menu->addAction(tr("Theme Preferences…"), this, [this] {
        WorkbenchTheme::edit(this, [this](const auto& colors) { applyAppearance(colors); });
    });
    appearance->setObjectName("themePreferencesAction");
    auto* xmlPreferences = ui->menuMode->addAction(tr("XML Preferences…"), this, &MainWindow::showXmlPreferences);
    xmlPreferences->setObjectName("xmlPreferencesAction");
    auto* shortcuts = ui->menuHelp->addAction(tr("Keyboard Shortcuts…"), this, &MainWindow::showKeyboardShortcuts);
    shortcuts->setObjectName("keyboardShortcutsAction");
    shortcuts->setShortcut(QKeySequence(QStringLiteral("Ctrl+H")));

    _save_as_action = new QAction(tr("Export XML…"), this);
    _save_project_action = new QAction(tr("Save Project"), this);
    _save_project_action->setObjectName("saveProjectAction");
    _save_project_action->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+S")));
    _create_project_action = new QAction(tr("Create Project…"), this);
    ui->menuLoad->insertAction(ui->actionClear, _save_project_action);
    ui->menuLoad->insertAction(ui->actionClear, _save_as_action);
    ui->menuLoad->insertAction(ui->actionClear, _create_project_action);
    connect(_save_as_action, &QAction::triggered, this, [this] { saveTreeAs(false); });
    connect(_save_project_action, &QAction::triggered, this, [this] { saveTreeProject(); });
    connect(_create_project_action, &QAction::triggered, this, [this] { saveTreeAs(true); });

    _xml_dock = makeDock("xmlPreviewDock", tr("XML Preview"), Qt::BottomDockWidgetArea);
    _xml_preview = new QPlainTextEdit(_xml_dock);
    _xml_preview->setObjectName("xmlPreview");
    _xml_preview->setReadOnly(true);
    _xml_preview->setLineWrapMode(QPlainTextEdit::NoWrap);
    _xml_preview->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    _xml_dock->setWidget(_xml_preview);

    _search_dock = makeDock("nodeSearchDock", tr("Find Nodes"), Qt::BottomDockWidgetArea);
    auto* search = new QWidget(_search_dock);
    auto* search_layout = new QVBoxLayout(search);
    _node_query = new QLineEdit(search);
    _node_query->setObjectName("nodeSearchQuery");
    _node_query->setPlaceholderText(tr("Find by instance name, node type, or tree"));
    _node_query->setClearButtonEnabled(true);
    _node_results = new QListWidget(search);
    _node_results->setObjectName("nodeSearchResults");
    _node_results->setUniformItemSizes(true);
    search_layout->addWidget(_node_query);
    search_layout->addWidget(_node_results);
    _search_dock->setWidget(search);
    auto* find = new QAction(tr("Find Nodes"), this);
    find->setShortcut(QKeySequence::Find);
    addAction(find);
    connect(find, &QAction::triggered, this, [this] {
        _search_dock->show();
        _search_dock->raise();
        _node_query->setFocus();
        _node_query->selectAll();
    });
    connect(_node_query, &QLineEdit::textChanged, this, &MainWindow::scheduleWorkspaceUpdate);
    auto revealNode = [this](QListWidgetItem* item) {
        if (!item)
        {
            return;
        }
        const auto tree = item->data(Qt::UserRole).toString();
        auto* tab = getTabByName(tree);
        if (!tab)
        {
            return;
        }
        const auto& nodes = tab->scene()->nodes();
        auto node = nodes.find(item->data(Qt::UserRole + 1).toUuid());
        if (node == nodes.end())
        {
            return;
        }
        onSubtreeSelected(tree);
        auto& graphic = node->second->nodeGraphicsObject();
        tab->scene()->clearSelection();
        graphic.setSelected(true);
        tab->view()->centerOn(&graphic);
        tab->view()->setFocus();
    };
    connect(_node_results, &QListWidget::itemActivated, this, revealNode);
    connect(_node_query, &QLineEdit::returnPressed, this, [this, revealNode] {
        revealNode(_node_results->currentItem() ? _node_results->currentItem() : _node_results->item(0));
    });

    _compare_dock = makeDock("compareTreeDock", tr("Compare Trees"), Qt::RightDockWidgetArea);
    auto* compare = new QWidget(_compare_dock);
    auto* compare_layout = new QVBoxLayout(compare);
    auto* comparison_controls = new QHBoxLayout;
    _comparison_tree = new QComboBox(compare);
    _comparison_tree->setObjectName("comparisonTree");
    auto* fit = new QPushButton(tr("Fit"), compare);
    comparison_controls->addWidget(_comparison_tree, 1);
    comparison_controls->addWidget(fit);
    compare_layout->addLayout(comparison_controls);
    auto* comparison = new ComparisonView(compare);
    comparison->openTree = [this](const QString& name) {
        updateComparison();
        _comparison_tree->setCurrentText(name);
    };
    comparison->setAcceptDrops(true);
    comparison->viewport()->setAcceptDrops(true);
    _comparison_view = comparison;
    _comparison_view->setObjectName("comparisonView");
    _comparison_view->setInteractive(false);
    _comparison_view->setDragMode(QGraphicsView::ScrollHandDrag);
    _comparison_view->setRenderHint(QPainter::Antialiasing);
    _comparison_view->setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    _comparison_view->setMinimumWidth(280);
    compare_layout->addWidget(_comparison_view, 1);
    _compare_dock->setWidget(compare);
    connect(fit, &QPushButton::clicked, this, [this] { updateComparison(true); });
    connect(_comparison_tree, &QComboBox::currentTextChanged, this, [this] { updateComparison(true); });

    _project_dock = makeDock("projectFilesDock", tr("Project Files"), Qt::LeftDockWidgetArea);
    auto* project_pane = new QWidget(_project_dock);
    auto* project_layout = new QVBoxLayout(project_pane);
    project_layout->setContentsMargins(0, 0, 0, 0);
    _project_files = new ProjectFilesView(project_pane);
    _project_files->setDragEnabled(true);
    _project_files->setDragDropMode(QAbstractItemView::DragOnly);
    _project_files->setObjectName("projectFiles");
    _project_files->setHeaderHidden(true);
    _project_files->setMinimumWidth(180);
    _project_includes = new QPushButton(tr("Edit Includes…"), project_pane);
    _project_includes->setObjectName("editProjectIncludes");
    _project_includes->setEnabled(false);
    project_layout->addWidget(_project_files, 1);
    project_layout->addWidget(_project_includes);
    _project_dock->setWidget(project_pane);
    connect(_project_files, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        const auto* group = item && item->parent() ? item->parent() : item;
        _project_includes->setEnabled(_project && group &&
                                      _project->files().contains(group->data(0, Qt::UserRole + 1).toString()));
    });
    connect(_project_includes, &QPushButton::clicked, this, [this] {
        const auto* item = _project_files->currentItem();
        if (item)
        {
            const auto* group = item->parent() ? item->parent() : item;
            editProjectIncludes(group->data(0, Qt::UserRole + 1).toString());
        }
    });
    connect(_project_files, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
        onSubtreeSelected(item->data(0, Qt::UserRole).toString());
    });

    _hierarchy_banner = new QLabel(this);
    _hierarchy_banner->setObjectName("treeHierarchyWarning");
    _hierarchy_banner->setTextFormat(Qt::PlainText);
    _hierarchy_banner->setWordWrap(true);
    _hierarchy_banner->setMargin(8);
    _hierarchy_banner->setStyleSheet(
        "QLabel { color: #432713; background: #ffe4b9; border: 1px solid #d5a467; border-radius: 4px; }");
    _hierarchy_banner->hide();
    ui->centralLayout->insertWidget(0, _hierarchy_banner);

    _workspace_timer = new QTimer(this);
    _workspace_timer->setSingleShot(true);
    _workspace_timer->setInterval(120);
    connect(_workspace_timer, &QTimer::timeout, this, [this] {
        refreshTreeDiagnostics();
        if (_xml_dock->isVisible())
        {
            const auto xml = saveToXML();
            if (_xml_preview->toPlainText() != xml)
            {
                const int position = _xml_preview->textCursor().position();
                _xml_preview->setPlainText(xml);
                auto cursor = _xml_preview->textCursor();
                cursor.setPosition(std::min(position, _xml_preview->document()->characterCount() - 1));
                _xml_preview->setTextCursor(cursor);
            }
        }
        if (_search_dock->isVisible())
        {
            refreshSearchResults();
        }
        if (_project_dock->isVisible())
        {
            refreshProjectFiles();
        }
        updateComparison();
    });
    for (auto* dock : {_xml_dock, _search_dock, _project_dock, _compare_dock})
    {
        connect(dock, &QDockWidget::visibilityChanged, this, &MainWindow::scheduleWorkspaceUpdate);
    }
    applyAppearance(WorkbenchTheme::savedColors());
}

void MainWindow::showKeyboardShortcuts()
{
    QDialog dialog(this);
    dialog.setObjectName("keyboardShortcutsDialog");
    dialog.setWindowTitle(tr("Keyboard Shortcuts"));
    dialog.resize(510, 420);
    auto* layout = new QVBoxLayout(&dialog);
    auto* list = new QTreeWidget(&dialog);
    list->setObjectName("keyboardShortcutsList");
    list->setHeaderLabels({tr("Action"), tr("Shortcut")});
    list->setRootIsDecorated(false);
    list->setAlternatingRowColors(true);
    layout->addWidget(list, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    QMap<QString, QString> entries;
    for (auto* action : findChildren<QAction*>())
    {
        if (!action->shortcut().isEmpty() && !action->text().isEmpty())
        {
            entries.insert(action->text().remove('&'), action->shortcut().toString(QKeySequence::NativeText));
        }
    }
    for (auto* shortcut : findChildren<QShortcut*>())
    {
        const auto description = shortcut->property("shortcutDescription").toString();
        if (!description.isEmpty())
        {
            entries.insert(description, shortcut->key().toString(QKeySequence::NativeText));
        }
    }
    entries.insert(tr("Copy selected node"), QKeySequence(QKeySequence::Copy).toString(QKeySequence::NativeText));
    entries.insert(tr("Paste copied node"), QKeySequence(QKeySequence::Paste).toString(QKeySequence::NativeText));
    for (auto entry = entries.cbegin(); entry != entries.cend(); ++entry)
    {
        new QTreeWidgetItem(list, {entry.key(), entry.value()});
    }
    list->resizeColumnToContents(0);
    dialog.exec();
}

void MainWindow::showXmlPreferences()
{
    QDialog dialog(this);
    dialog.setObjectName("xmlPreferencesDialog");
    dialog.setWindowTitle(tr("XML Preferences"));
    auto* layout = new QVBoxLayout(&dialog);
    QSettings settings;
    auto* legacy = new QCheckBox(tr("Write custom node IDs using explicit tags"), &dialog);
    legacy->setObjectName("legacyXmlTagsPreference");
    legacy->setToolTip(tr("For example, write <Action ID=\"ReadSensor\"/>. "
                          "The document keeps its BehaviorTree.CPP version."));
    legacy->setChecked(settings.value("Editor/explicitXmlTags", false).toBool());
    auto* omitEmpty = new QCheckBox(tr("Omit empty port values"), &dialog);
    omitEmpty->setObjectName("omitEmptyPortsPreference");
    omitEmpty->setToolTip(tr("Omitting an empty attribute allows the executor to use the port's default."));
    omitEmpty->setChecked(settings.value("Editor/omitEmptyPorts", false).toBool());
    auto* validatePorts = new QCheckBox(tr("Validate port names and values"), &dialog);
    validatePorts->setObjectName("validatePortsPreference");
    validatePorts->setChecked(_validate_ports);
    layout->addWidget(legacy);
    layout->addWidget(omitEmpty);
    layout->addWidget(validatePorts);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() == QDialog::Accepted)
    {
        settings.setValue("Editor/explicitXmlTags", legacy->isChecked());
        settings.setValue("Editor/omitEmptyPorts", omitEmpty->isChecked());
        settings.setValue("Editor/validatePorts", validatePorts->isChecked());
        _validate_ports = validatePorts->isChecked();
        for (const auto& [name, tab] : _tab_info)
        {
            tab->setPortValidationEnabled(_validate_ports);
        }
        scheduleWorkspaceUpdate();
    }
}

void MainWindow::applyAppearance(const WorkbenchTheme::Colors& colors)
{
    WorkbenchTheme::applyPalette(colors);
    _canvas_color = colors.canvas;
    _comparison_view->setBackgroundBrush(_canvas_color);
    const auto previousNode = QtNodes::NodeStyle::defaultStyle();
    const auto previousConnection = QtNodes::ConnectionStyle::defaultStyle();
    auto nodeStyle = previousNode;
    nodeStyle.GradientColor0 = colors.node.lighter(115);
    nodeStyle.GradientColor1 = colors.node;
    nodeStyle.GradientColor2 = colors.node;
    nodeStyle.GradientColor3 = colors.node.darker(110);
    nodeStyle.SelectedBoundaryColor = colors.accent;
    auto connectionStyle = previousConnection;
    connectionStyle.NormalColor = colors.connection;
    connectionStyle.SelectedColor = colors.accent;
    QtNodes::NodeStyle::setNodeStyle(nodeStyle);
    QtNodes::ConnectionStyle::setConnectionStyle(connectionStyle);

    const auto themedColors = {&QtNodes::NodeStyle::GradientColor0, &QtNodes::NodeStyle::GradientColor1,
                              &QtNodes::NodeStyle::GradientColor2, &QtNodes::NodeStyle::GradientColor3,
                              &QtNodes::NodeStyle::SelectedBoundaryColor};
    for (const auto& [name, tab] : _tab_info)
    {
        tab->view()->setBackgroundBrush(_canvas_color);
        for (const auto& [id, node] : tab->scene()->nodes())
        {
            auto* model = node->nodeDataModel();
            auto style = model->nodeStyle();
            for (const auto field : themedColors)
            {
                if (style.*field == previousNode.*field)
                {
                    style.*field = nodeStyle.*field;
                }
            }
            model->setNodeStyle(style);
            node->nodeGraphicsObject().update();
        }
        for (const auto& [id, line] : tab->scene()->connections())
        {
            auto style = line->style();
            if (style.NormalColor == previousConnection.NormalColor)
            {
                style.NormalColor = connectionStyle.NormalColor;
            }
            style.SelectedColor = connectionStyle.SelectedColor;
            line->setStyle(style);
            line->connectionGraphicsObject().update();
        }
    }
}

void MainWindow::populateRecentProjects()
{
    _recent_projects->clear();
    const auto paths = QSettings().value("Editor/recentProjects").toStringList();
    if (paths.isEmpty())
    {
        _recent_projects->addAction(tr("No recent projects"))->setEnabled(false);
        return;
    }
    for (const auto& path : paths)
    {
        const QFileInfo file(path);
        const auto label = file.fileName().replace("&", "&&");
        auto* action = _recent_projects->addAction(label, this, [this, path] { loadTreeFileAsync(path); });
        action->setToolTip(path);
        action->setStatusTip(path);
        action->setEnabled(file.isFile());
    }
}

void MainWindow::rememberRecentProject(const QString& path)
{
    QSettings settings;
    auto paths = settings.value("Editor/recentProjects").toStringList();
    paths.removeAll(path);
    paths.prepend(path);
    settings.setValue("Editor/recentProjects", paths.mid(0, 10));
}

void MainWindow::updateWorkspaceTools()
{
    const bool editor = _current_mode == GraphicMode::EDITOR;
    _recent_projects->menuAction()->setVisible(editor);
    for (auto* action : {ui->actionLoad, ui->actionSave, _save_as_action, _create_project_action})
    {
        action->setVisible(editor);
    }
    _save_project_action->setVisible(editor && _project);
    for (auto* dock : {_xml_dock, _project_dock})
    {
        dock->toggleViewAction()->setVisible(editor);
        if (!editor)
        {
            dock->hide();
        }
    }
    scheduleWorkspaceUpdate();
}

void MainWindow::scheduleWorkspaceUpdate()
{
    _workspace_timer->start();
}

void MainWindow::refreshSearchResults()
{
    const auto query = _node_query->text().trimmed();
    const auto* previous = _node_results->currentItem();
    const auto previous_id = previous ? previous->data(Qt::UserRole + 1).toUuid() : QUuid{};
    _node_results->clear();
    if (query.isEmpty())
    {
        return;
    }
    for (const auto& [tree, tab] : _tab_info)
    {
        std::vector<std::pair<QString, QUuid>> matches;
        for (const auto& [id, node] : tab->scene()->nodes())
        {
            auto* model = dynamic_cast<const BehaviorTreeDataModel*>(node->nodeDataModel());
            if (!model || model->registrationName() == "Root")
            {
                continue;
            }
            const auto name = model->instanceName();
            const auto type = model->registrationName();
            if (name.contains(query, Qt::CaseInsensitive) || type.contains(query, Qt::CaseInsensitive) ||
                tree.contains(query, Qt::CaseInsensitive))
            {
                matches.emplace_back(tr("%1  ·  %2  ·  %3").arg(name, type, tree), id);
            }
        }
        std::sort(matches.begin(), matches.end());
        for (const auto& [label, id] : matches)
        {
            auto* item = new QListWidgetItem(label, _node_results);
            item->setData(Qt::UserRole, tree);
            item->setData(Qt::UserRole + 1, id);
            if (previous_id == id)
            {
                _node_results->setCurrentItem(item);
            }
        }
    }
}

void MainWindow::updateComparison(bool fit)
{
    if (!_compare_dock->isVisible())
    {
        _comparison_view->setScene(nullptr);
        return;
    }
    QStringList names;
    for (const auto& [name, tab] : _tab_info)
    {
        names.append(name);
    }
    QStringList listed;
    for (int i = 0; i < _comparison_tree->count(); ++i)
    {
        listed.append(_comparison_tree->itemText(i));
    }
    if (names != listed)
    {
        const QSignalBlocker blocker(_comparison_tree);
        const auto previous = _comparison_tree->currentText();
        _comparison_tree->clear();
        _comparison_tree->addItems(names);
        if (names.contains(previous))
        {
            _comparison_tree->setCurrentText(previous);
        }
        else if (names.size() > 1 && currentTabInfo() == getTabByName(names.front()))
        {
            _comparison_tree->setCurrentIndex(1);
        }
    }
    auto* tab = getTabByName(_comparison_tree->currentText());
    auto* scene = tab ? tab->scene() : nullptr;
    if (_comparison_view->scene() != scene)
    {
        _comparison_view->setScene(scene);
        fit = true;
    }
    if (scene && fit)
    {
        auto rect = scene->itemsBoundingRect().adjusted(-24, -24, 24, 24);
        _comparison_view->setSceneRect(rect);
        _comparison_view->fitInView(rect, Qt::KeepAspectRatio);
    }
}

void MainWindow::refreshProjectFiles()
{
    const auto* previous = _project_files->currentItem();
    const auto selected_tree = previous ? previous->data(0, Qt::UserRole).toString() : QString();
    const auto* group = previous && previous->parent() ? previous->parent() : previous;
    const auto selected_file = group ? group->data(0, Qt::UserRole + 1).toString() : QString();
    _project_files->clear();
    QMap<QString, QTreeWidgetItem*> groups;
    const auto files = _project ? _project->treeFiles() : QMap<QString, QString>{};
    const auto entry = _project ? _project->entryPath() : QString();
    const auto dir = QFileInfo(entry).absoluteDir();
    auto addGroup = [&](const QString& file) {
        auto*& group = groups[file];
        if (!group)
        {
            group = new QTreeWidgetItem(_project_files,
                {file.isEmpty() ? tr("Unsaved trees") : dir.relativeFilePath(file)});
            group->setToolTip(0, file);
            group->setFlags(group->flags() & ~Qt::ItemIsDragEnabled);
            group->setData(0, Qt::UserRole + 1, file);
        }
        return group;
    };
    for (const auto& file : (_project ? _project->files() : QStringList{}))
    {
        addGroup(file);
    }
    for (const auto& [name, tab] : _tab_info)
    {
        const auto path = files.value(name, entry);
        auto* item = new QTreeWidgetItem(addGroup(path), {name});
        item->setData(0, Qt::UserRole, name);
        if (name == selected_tree)
        {
            _project_files->setCurrentItem(item);
        }
        const auto diagnostics = _tree_diagnostics.value(name);
        if (!diagnostics.isEmpty())
        {
            item->setForeground(0, QColor("#c84352"));
            item->setToolTip(0, diagnostics.join('\n'));
        }
    }
    _project_files->expandAll();
    if (!_project_files->currentItem())
    {
        _project_files->setCurrentItem(groups.value(selected_file, groups.value(entry)));
    }
}

void MainWindow::refreshTreeDiagnostics()
{
    if (_current_mode != GraphicMode::EDITOR)
    {
        _tree_diagnostics.clear();
        _hierarchy_banner->hide();
        return;
    }

    _tree_diagnostics = AnalyzeSubtreeReferences(buildEditorDocument());
    const auto activeName = ui->tabWidget->tabText(ui->tabWidget->currentIndex());
    const auto active = _tree_diagnostics.value(activeName);
    _hierarchy_banner->setText(active.join('\n'));
    _hierarchy_banner->setVisible(!active.isEmpty());

    const auto files = _project ? _project->treeFiles() : QMap<QString, QString>{};
    const auto entry = _project ? _project->entryPath() : QString();
    for (int index = 0; index < ui->tabWidget->count(); ++index)
    {
        const auto name = ui->tabWidget->tabText(index);
        auto description = _tree_diagnostics.value(name);
        const auto path = files.value(name, entry);
        if (!path.isEmpty())
        {
            description.prepend(path);
        }
        ui->tabWidget->setTabToolTip(index, description.join('\n'));
        ui->tabWidget->tabBar()->setTabTextColor(index, _tree_diagnostics.contains(name)
                                                   ? QColor("#c84352") : QColor());
    }
}

void MainWindow::clearTabs()
{
    ++_project_open_revision;
    statusBar()->clearMessage();
    const QSignalBlocker blocker(ui->tabWidget);
    _comparison_view->setScene(nullptr);
    _tree_diagnostics.clear();
    _hierarchy_banner->hide();
    _runtime_trees.clear();
    ui->tabWidget->clear();
    for (const auto& [name, tab] : _tab_info)
    {
        tab->clearScene();
        tab->deleteLater();
    }
    _tab_info.clear();
}

void MainWindow::resetRuntimeTabs()
{
    if (_current_mode == GraphicMode::EDITOR)
    {
        return;
    }
    clearTabs();
    clearTreeModels();
    _main_tree.clear();
    scheduleWorkspaceUpdate();
}

void MainWindow::focusRuntimeNode(const QString& tree, int index)
{
    auto it = _runtime_trees.find(tree);
    auto* tab = getTabByName(tree);
    if (!tab || it == _runtime_trees.end() || index < 0 ||
        static_cast<size_t>(index) >= it->second.nodesCount())
    {
        return;
    }
    onSubtreeSelected(tree);
    if (auto* node = it->second.node(index)->graphic_node)
    {
        tab->view()->ensureVisible(&node->nodeGraphicsObject());
    }
}

void MainWindow::zoomToBreakpoint(const QString& tree, int index)
{
    const auto runtime = _runtime_trees.find(tree);
    auto* tab = getTabByName(tree);
    if (!tab || runtime == _runtime_trees.end() || index < 0 ||
        static_cast<size_t>(index) >= runtime->second.nodesCount())
    {
        return;
    }
    if (auto* node = runtime->second.node(index)->graphic_node)
    {
        onSubtreeSelected(tree);
        auto* view = tab->view();
        const auto zoom = view->transform().m11();
        if (zoom > 0 && zoom < 0.8)
        {
            view->scale(0.8 / zoom, 0.8 / zoom);
        }
        view->centerOn(&node->nodeGraphicsObject());
    }
}

void MainWindow::loadTreeFileAsync(const QString& path)
{
    const auto revision = ++_project_open_revision;
    statusBar()->showMessage(tr("Opening %1…").arg(QFileInfo(path).fileName()));
    struct Result
    {
        std::shared_ptr<TreeProject> project;
        QString error;
    };
    auto* watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, path, revision] {
        auto result = watcher->result();
        watcher->deleteLater();
        if (revision != _project_open_revision || _current_mode != GraphicMode::EDITOR)
        {
            return;
        }
        statusBar()->clearMessage();
        if (!result.project)
        {
            reportError(this, tr("Could not load Behavior Tree"), result.error, nullptr);
        }
        else if (applyTreeProject(std::move(result.project), nullptr))
        {
            QSettings().setValue("MainWindow.lastLoadDirectory", QFileInfo(path).absolutePath());
        }
    });
    watcher->setFuture(QtConcurrent::run([path] {
        try
        {
            return Result{std::make_shared<TreeProject>(TreeProject::open(path)), {}};
        }
        catch (const std::exception& exception)
        {
            return Result{nullptr, QString::fromUtf8(exception.what())};
        }
    }));
}

bool MainWindow::loadTreeFile(const QString& path, QString* error)
{
    ++_project_open_revision;
    try
    {
        return applyTreeProject(std::make_shared<TreeProject>(TreeProject::open(path)), error);
    }
    catch (const std::exception& exception)
    {
        return reportError(this, tr("Could not load Behavior Tree"), QString::fromUtf8(exception.what()), error);
    }
}

bool MainWindow::applyTreeProject(std::shared_ptr<TreeProject> project, QString* error)
{
    try
    {
        if (!loadFromXML(project->combinedDocument().toString(), error))
        {
            return false;
        }
        project->captureBaseline(buildEditorDocument());
        _project = std::move(project);
        _current_state.project = _project;
        clearUndoStacks();
        setWindowFilePath(_project->entryPath());
        updateWorkspaceTools();
        if (_project->isMultiFile())
        {
            _project_dock->show();
        }
        rememberRecentProject(_project->entryPath());
        refreshTreeDiagnostics();
        refreshProjectFiles();
        return true;
    }
    catch (const std::exception& exception)
    {
        return reportError(this, tr("Could not load Behavior Tree"), QString::fromUtf8(exception.what()), error);
    }
}

bool MainWindow::loadReplayFile(const QString& path, QString* error)
{
    return _replay_widget->openLogFile(path, error);
}

bool MainWindow::validateForSave(QString* error, const QString& file) const
{
    error->clear();
    if (_tab_info.empty())
    {
        *error = tr("Create a behavior tree before saving.");
        return false;
    }
    const auto sources = _project ? _project->treeFiles() : QMap<QString, QString>{};
    for (const auto& [name, tab] : _tab_info)
    {
        if (!file.isEmpty() && sources.value(name, _project->entryPath()) != file)
        {
            continue;
        }
        if (!tab->containsValidTree())
        {
            *error = tr("Tree '%1' has unconnected nodes or an incomplete branch.").arg(name);
            return false;
        }
    }
    auto document = buildEditorDocument();
    if (!file.isEmpty())
    {
        auto root = document.documentElement();
        const auto entry = _project->entryPath();
        for (auto tree = root.firstChildElement("BehaviorTree"); !tree.isNull();)
        {
            const auto next = tree.nextSiblingElement("BehaviorTree");
            if (sources.value(tree.attribute("ID"), entry) != file)
            {
                root.removeChild(tree);
            }
            tree = next;
        }
    }
    try
    {
        if (_btcpp_format == "4")
        {
            VerifyXml4(document, _treenode_models, false, _validate_ports, file.isEmpty());
        }
        else if (file.isEmpty())
        {
            const auto diagnostics = AnalyzeSubtreeReferences(document);
            if (!diagnostics.isEmpty())
            {
                *error = diagnostics.cbegin().value().join('\n');
                return false;
            }
        }
    }
    catch (const std::exception& exception)
    {
        *error = QString::fromUtf8(exception.what());
        return false;
    }
    return true;
}

bool MainWindow::saveTreeProject(QString* error)
{
    return saveProjectFile({}, error);
}

bool MainWindow::saveProjectFile(const QString& file, QString* error)
{
    QString validation;
    if (!_project || !validateForSave(&validation, file))
    {
        return reportError(this, tr("Could not save Behavior Tree"),
                           _project ? validation : tr("Open or create a project first."), error);
    }
    try
    {
        _project->save(buildEditorDocument(), file);
        if (error)
        {
            error->clear();
        }
        const auto saved = file.isEmpty() ? _project->entryPath() : file;
        statusBar()->showMessage(tr("Saved %1").arg(QFileInfo(saved).fileName()), 3000);
        refreshProjectFiles();
        return true;
    }
    catch (const std::exception& exception)
    {
        return reportError(this, tr("Could not save Behavior Tree"), QString::fromUtf8(exception.what()), error);
    }
}

void MainWindow::saveTreeAs(bool project)
{
    QString validation;
    if (!validateForSave(&validation))
    {
        reportError(this, tr("Could not save Behavior Tree"), validation, nullptr);
        return;
    }
    QSettings settings;
    auto path = QFileDialog::getSaveFileName(this, project ? tr("Create Project") : tr("Save XML"),
                settings.value("MainWindow.lastSaveDirectory", QDir::homePath()).toString(),
                project ? tr("BehaviorTree project (*.btproj)") : tr("BehaviorTree XML (*.xml)"));
    if (path.isEmpty())
    {
        return;
    }
    const auto extension = project ? ".btproj" : ".xml";
    if (!path.endsWith(extension, Qt::CaseInsensitive))
    {
        path += extension;
    }
    const auto bytes = saveToXML().toUtf8();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    {
        reportError(this, tr("Could not save Behavior Tree"), file.errorString(), nullptr);
        return;
    }
    settings.setValue("MainWindow.lastSaveDirectory", QFileInfo(path).absolutePath());
    if (project || !_project)
    {
        try
        {
            auto opened = TreeProject::open(path);
            opened.captureBaseline(buildEditorDocument());
            _project = std::make_shared<TreeProject>(std::move(opened));
            _current_state.project = _project;
            setWindowFilePath(path);
            updateWorkspaceTools();
            if (project)
            {
                _project_dock->show();
            }
            rememberRecentProject(_project->entryPath());
            refreshProjectFiles();
        }
        catch (const std::exception& exception)
        {
            reportError(this, tr("Saved XML, but could not open it"), QString::fromUtf8(exception.what()), nullptr);
        }
    }
}

void MainWindow::editProjectIncludes(const QString& path)
{
    const auto current = _project->includes(path);
    const auto directory = QFileInfo(path).absoluteDir();
    QDialog dialog(this);
    dialog.setObjectName("projectIncludesDialog");
    dialog.setWindowTitle(tr("Includes in %1").arg(QFileInfo(path).fileName()));
    dialog.resize(510, 320);
    auto* layout = new QVBoxLayout(&dialog);
    auto* list = new QListWidget(&dialog);
    list->setObjectName("projectIncludePaths");
    list->addItems(current);
    layout->addWidget(list, 1);
    auto* actions = new QHBoxLayout;
    auto* add = new QPushButton(tr("Add XML…"), &dialog);
    add->setObjectName("addProjectInclude");
    auto* remove = new QPushButton(tr("Remove Selected"), &dialog);
    remove->setObjectName("removeProjectInclude");
    remove->setEnabled(false);
    actions->addWidget(add);
    actions->addWidget(remove);
    actions->addStretch();
    layout->addLayout(actions);
    connect(add, &QPushButton::clicked, &dialog, [&, this] {
        const auto dependency = QFileDialog::getOpenFileName(&dialog, tr("Add Included XML"),
                                                             directory.path(), tr("BehaviorTree XML (*.xml)"));
        if (!dependency.isEmpty())
        {
            const auto relative = directory.relativeFilePath(dependency);
            const auto existing = list->findItems(relative, Qt::MatchExactly);
            if (existing.isEmpty())
            {
                list->addItem(relative);
                list->setCurrentRow(list->count() - 1);
            }
            else
            {
                list->setCurrentItem(existing.front());
            }
        }
    });
    connect(remove, &QPushButton::clicked, list, [list] { delete list->takeItem(list->currentRow()); });
    connect(list, &QListWidget::currentRowChanged, remove, [remove](int row) { remove->setEnabled(row >= 0); });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
    {
        return;
    }

    QStringList paths;
    for (int i = 0; i < list->count(); ++i)
    {
        paths.append(list->item(i)->text());
    }
    if (paths == current)
    {
        return;
    }
    if (_project->hasChanges(buildEditorDocument()) &&
        (QMessageBox::question(this, tr("Save Project"),
          tr("Save the current tree edits before applying the include changes?"),
          QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Save) != QMessageBox::Save ||
         !saveTreeProject()))
    {
        return;
    }

    try
    {
        auto updated = std::make_shared<TreeProject>(_project->saveIncludes(path, paths, _treenode_models));
        applyTreeProject(std::move(updated), nullptr);
    }
    catch (const std::exception& exception)
    {
        reportError(this, tr("Could not save includes"), QString::fromUtf8(exception.what()), nullptr);
    }
}

void MainWindow::chooseTreeFile(const QString& name)
{
    auto paths = _project->files();
    const auto dir = QFileInfo(_project->entryPath()).absoluteDir();
    QStringList choices;
    for (const auto& file : paths)
    {
        choices.append(dir.relativeFilePath(file));
    }
    const auto create = tr("New XML file…");
    choices.append(create);
    bool accepted = false;
    auto path = QInputDialog::getItem(this, tr("Move Tree to File"), tr("Destination"), choices,
                       std::max(0, static_cast<int>(paths.indexOf(_project->treeFiles().value(name)))),
                       false, &accepted);
    if (!accepted)
    {
        return;
    }
    if (path == create)
    {
        path = QFileDialog::getSaveFileName(this, tr("New BehaviorTree XML"), dir.filePath(name + ".xml"),
                                           tr("BehaviorTree XML (*.xml)"));
        if (path.isEmpty())
        {
            return;
        }
        if (!path.endsWith(".xml", Qt::CaseInsensitive))
        {
            path += ".xml";
        }
    }
    try
    {
        _project->moveTree(name, dir.absoluteFilePath(path));
        refreshProjectFiles();
    }
    catch (const std::exception& exception)
    {
        reportError(this, tr("Could not move tree"), QString::fromUtf8(exception.what()), nullptr);
    }
}
