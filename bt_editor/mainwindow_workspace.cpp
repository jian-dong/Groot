#include "mainwindow.h"
#include "ui_mainwindow.h"

#include "models/BehaviorTreeNodeModel.hpp"
#include "XML_utilities.hpp"
#include "workbench_theme.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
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
class ComparisonView : public QGraphicsView
{
public:
    using QGraphicsView::QGraphicsView;

protected:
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
    auto* appearance = menu->addAction(tr("Theme Preferences…"), this, [this] {
        WorkbenchTheme::edit(this, [this](const auto& colors) { applyAppearance(colors); });
    });
    appearance->setObjectName("themePreferencesAction");
    auto* shortcuts = ui->menuHelp->addAction(tr("Keyboard Shortcuts…"), this, &MainWindow::showKeyboardShortcuts);
    shortcuts->setObjectName("keyboardShortcutsAction");
    shortcuts->setShortcut(QKeySequence(QStringLiteral("Ctrl+H")));

    _save_as_action = new QAction(tr("Export XML…"), this);
    _create_project_action = new QAction(tr("Create Project…"), this);
    ui->menuLoad->insertAction(ui->actionClear, _save_as_action);
    ui->menuLoad->insertAction(ui->actionClear, _create_project_action);
    connect(_save_as_action, &QAction::triggered, this, [this] { saveTreeAs(false); });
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
    _comparison_view = new ComparisonView(compare);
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
    _project_files = new QTreeWidget(_project_dock);
    _project_files->setObjectName("projectFiles");
    _project_files->setHeaderHidden(true);
    _project_files->setMinimumWidth(180);
    _project_dock->setWidget(_project_files);
    connect(_project_files, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
        onSubtreeSelected(item->data(0, Qt::UserRole).toString());
    });

    _workspace_timer = new QTimer(this);
    _workspace_timer->setSingleShot(true);
    _workspace_timer->setInterval(120);
    connect(_workspace_timer, &QTimer::timeout, this, [this] {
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

void MainWindow::updateWorkspaceTools()
{
    const bool editor = _current_mode == GraphicMode::EDITOR;
    for (auto* action : {ui->actionLoad, ui->actionSave, _save_as_action, _create_project_action})
    {
        action->setVisible(editor);
    }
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
    _project_files->clear();
    if (!_project)
    {
        return;
    }
    QMap<QString, QTreeWidgetItem*> groups;
    const auto files = _project->treeFiles();
    const auto entry = _project->entryPath();
    const auto dir = QFileInfo(entry).absoluteDir();
    auto addGroup = [&](const QString& file) {
        auto*& group = groups[file];
        if (!group)
        {
            group = new QTreeWidgetItem(_project_files, {dir.relativeFilePath(file)});
            group->setToolTip(0, file);
        }
        return group;
    };
    for (const auto& file : _project->files())
    {
        addGroup(file);
    }
    for (const auto& [name, tab] : _tab_info)
    {
        const auto path = files.value(name, entry);
        auto* item = new QTreeWidgetItem(addGroup(path), {name});
        item->setData(0, Qt::UserRole, name);
        ui->tabWidget->setTabToolTip(ui->tabWidget->indexOf(tab->view()), path);
    }
    _project_files->expandAll();
}

void MainWindow::clearTabs()
{
    ++_project_open_revision;
    statusBar()->clearMessage();
    const QSignalBlocker blocker(ui->tabWidget);
    _comparison_view->setScene(nullptr);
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
        if (_project->isMultiFile())
        {
            _project_dock->show();
        }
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

bool MainWindow::validateForSave(QString* error) const
{
    error->clear();
    if (_tab_info.empty())
    {
        *error = tr("Create a behavior tree before saving.");
        return false;
    }
    for (const auto& [name, tab] : _tab_info)
    {
        if (!tab->containsValidTree())
        {
            *error = tr("Tree '%1' has unconnected nodes or an incomplete branch.").arg(name);
            return false;
        }
    }
    if (_btcpp_format == "4")
    {
        try
        {
            VerifyXml4(buildEditorDocument(), _treenode_models);
        }
        catch (const std::exception& exception)
        {
            *error = QString::fromUtf8(exception.what());
            return false;
        }
    }
    return true;
}

bool MainWindow::saveTreeProject(QString* error)
{
    QString validation;
    if (!_project || !validateForSave(&validation))
    {
        return reportError(this, tr("Could not save Behavior Tree"),
                           _project ? validation : tr("Open or create a project first."), error);
    }
    try
    {
        _project->save(buildEditorDocument());
        if (error)
        {
            error->clear();
        }
        statusBar()->showMessage(tr("Saved %1").arg(QFileInfo(_project->entryPath()).fileName()), 3000);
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
            if (project)
            {
                _project_dock->show();
            }
            refreshProjectFiles();
        }
        catch (const std::exception& exception)
        {
            reportError(this, tr("Saved XML, but could not open it"), QString::fromUtf8(exception.what()), nullptr);
        }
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
