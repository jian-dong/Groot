#include "bt_editor/mainwindow.h"
#include "bt_editor/models/BehaviorTreeNodeModel.hpp"
#include "bt_editor/tree_project.h"

#include <QAction>
#include <QComboBox>
#include <QDockWidget>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QImageReader>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

namespace
{
void writeFile(const QString& path, const QByteArray& data)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size())
    {
        qFatal("Could not write %s", qPrintable(path));
    }
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        qFatal("Could not read %s", qPrintable(path));
    }
    return file.readAll();
}
}  // namespace

class WorkspaceTest : public QObject
{
    Q_OBJECT

private slots:
    void multiFileEditor();
    void openProjectFromDialog();
    void projectProtectsExternalChanges();
    void themeAndShortcuts();
    void largeTree();
};

void WorkspaceTest::themeAndShortcuts()
{
    QSettings settings;
    const auto previousPreset = settings.value("Appearance/preset");
    const auto previousColors = settings.value("Appearance/customColors");
    MainWindow window(GraphicMode::EDITOR);
    window.show();
    auto* theme = window.findChild<QAction*>("themePreferencesAction");
    auto* shortcuts = window.findChild<QAction*>("keyboardShortcutsAction");
    QVERIFY(theme && shortcuts);
    const auto original = window.currentTabInfo()->view()->backgroundBrush().color();
    auto selectPreset = [](const QString& name, bool accept) {
        QTimer::singleShot(0, qApp, [=] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (dialog)
            {
                if (auto* combo = dialog->findChild<QComboBox*>("themePreset"))
                {
                    combo->setCurrentText(name);
                }
                dialog->done(accept ? QDialog::Accepted : QDialog::Rejected);
            }
        });
    };
    selectPreset("Darker", false);
    theme->trigger();
    QCOMPARE(window.currentTabInfo()->view()->backgroundBrush().color(), original);
    selectPreset("Light", true);
    theme->trigger();
    QCOMPARE(window.currentTabInfo()->view()->backgroundBrush().color(), QColor("#e7edf4"));

    QTimer::singleShot(0, &window, [] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
        {
            if (auto* canvas = dialog->findChild<QLineEdit*>("themeColor4"))
            {
                canvas->selectAll();
                QTest::keyClicks(canvas, "#172d4a");
            }
            dialog->accept();
        }
    });
    theme->trigger();
    QCOMPARE(window.currentTabInfo()->view()->backgroundBrush().color(), QColor("#172d4a"));
    QCOMPARE(settings.value("Appearance/preset").toInt(), 4);
    MainWindow reopened(GraphicMode::EDITOR);
    QCOMPARE(reopened.currentTabInfo()->view()->backgroundBrush().color(), QColor("#172d4a"));
    if (previousPreset.isValid()) settings.setValue("Appearance/preset", previousPreset);
    else settings.remove("Appearance/preset");
    if (previousColors.isValid()) settings.setValue("Appearance/customColors", previousColors);
    else settings.remove("Appearance/customColors");

    QStringList shortcutsShown;
    QTimer::singleShot(0, &window, [&] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
        {
            if (auto* list = dialog->findChild<QTreeWidget*>("keyboardShortcutsList"))
            {
                for (int i = 0; i < list->topLevelItemCount(); ++i)
                {
                    shortcutsShown.append(list->topLevelItem(i)->text(0));
                }
            }
            dialog->reject();
        }
    });
    shortcuts->trigger();
    QVERIFY(shortcutsShown.contains("Find Nodes"));
    QVERIFY(shortcutsShown.contains("Undo"));
    QVERIFY(shortcutsShown.contains("Keyboard Shortcuts…"));
}

void WorkspaceTest::multiFileEditor()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(QDir(directory.path()).mkdir("library"));
    const auto project = directory.filePath("mission.btproj");
    const auto mission = directory.filePath("Mission.xml");
    const auto step = directory.filePath("library/Step.xml");
    const QByteArray manifest = R"(<root BTCPP_format="4" project_name="Mission" main_tree_to_execute="Mission">
       <include path="Mission.xml"/>
       <include path="library/Step.xml"/>
    </root>)";
    writeFile(project, manifest);
    const QByteArray mission_xml = R"(<root BTCPP_format="4"><BehaviorTree ID="Mission">
        <SubTree ID="Step" name="CallStep"/>
    </BehaviorTree></root>)";
    writeFile(mission, mission_xml);
    writeFile(step, R"(<root BTCPP_format="4"><BehaviorTree ID="Step" editable="true">
        <AlwaysSuccess name="BeforeEdit"/>
    </BehaviorTree></root>)");

    MainWindow window(GraphicMode::EDITOR);
    QString error;
    QVERIFY2(window.loadTreeFile(project, &error), qPrintable(error));
    window.resize(1150, 750);
    window.show();
    const auto* main_tab = window.getTabByName("Mission");
    QVERIFY(main_tab);
    auto* main_view = main_tab->view();
    QVERIFY(main_tab->scene()->itemsBoundingRect().width() < 10000);
    QTRY_VERIFY(main_view->viewport()->rect().contains(
        main_view->mapFromScene(main_tab->scene()->itemsBoundingRect().center())));
    QTRY_VERIFY(main_view->transform().m11() > 0.1);

    const auto* step_tab = window.getTabByName("Step");
    QVERIFY(step_tab);
    auto* lookup = window.findChild<QDockWidget*>("nodeSearchDock");
    auto* preview = window.findChild<QDockWidget*>("xmlPreviewDock");
    auto* compare = window.findChild<QDockWidget*>("compareTreeDock");
    QVERIFY(lookup && preview && compare);
    lookup->show();
    preview->show();
    compare->show();
    auto* query = window.findChild<QLineEdit*>("nodeSearchQuery");
    auto* matches = window.findChild<QListWidget*>("nodeSearchResults");
    auto* comparison = window.findChild<QGraphicsView*>("comparisonView");
    auto* xml = window.findChild<QPlainTextEdit*>("xmlPreview");
    QVERIFY(query && matches && comparison && xml);

    query->setText("beforeedit");
    QTRY_COMPARE(matches->count(), 1);
    QCOMPARE(window.currentTabInfo(), window.getTabByName("Mission"));
    QTRY_COMPARE(comparison->scene(), step_tab->scene());
    QTest::keyClick(query, Qt::Key_Return);
    QCOMPARE(window.currentTabInfo(), step_tab);
    const auto selected = step_tab->scene()->selectedItems();
    QCOMPARE(selected.size(), 1);
    auto* graphic = dynamic_cast<QtNodes::NodeGraphicsObject*>(selected.front());
    QVERIFY(graphic);
    auto* model = dynamic_cast<BehaviorTreeDataModel*>(graphic->node().nodeDataModel());
    QVERIFY(model);
    model->setInstanceName("AfterEdit");
    QTRY_VERIFY(xml->toPlainText().contains("AfterEdit"));

    for (const auto& format : {QByteArray("png"), QByteArray("jpg")})
    {
        const auto image = directory.filePath(QStringLiteral("graph.%1").arg(QString::fromLatin1(format)));
        QVERIFY(step_tab->saveRasterFile(image, format));
        QVERIFY(!QImageReader(image).read().isNull());
    }

    window.on_actionReplay_mode_triggered();
    QVERIFY(!window.getTabByName("Step"));
    window.on_actionEditor_mode_triggered();
    QVERIFY2(window.saveTreeProject(&error), qPrintable(error));
    QCOMPARE(readFile(project), manifest);
    QCOMPARE(readFile(mission), mission_xml);
    QVERIFY(readFile(step).contains("AfterEdit"));
    QVERIFY(readFile(step).contains("editable=\"true\""));
    BT::BehaviorTreeFactory factory;
    factory.registerBehaviorTreeFromFile(project.toStdString());
    auto tree = factory.createTree("Mission");
    QCOMPARE(tree.tickOnce(), BT::NodeStatus::SUCCESS);
}

void WorkspaceTest::openProjectFromDialog()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("background.xml");
    writeFile(path, R"(<root BTCPP_format="4"><BehaviorTree ID="Background"><AlwaysSuccess/></BehaviorTree></root>)");

    MainWindow window(GraphicMode::EDITOR);
    QTimer driver;
    connect(&driver, &QTimer::timeout, &driver, [&] {
        if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
        {
            if (auto* filename = dialog->findChild<QLineEdit*>("fileNameEdit"))
            {
                filename->setText(path);
                QMetaObject::invokeMethod(dialog, "accept");
                driver.stop();
            }
        }
    });
    QTimer::singleShot(3000, &driver, [] {
        if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
        {
            dialog->reject();
        }
    });
    driver.start(25);
    QVERIFY(QMetaObject::invokeMethod(&window, "on_actionLoad_triggered"));
    QVERIFY(!window.getTabByName("Background"));
    QTRY_VERIFY(window.getTabByName("Background"));
    QCOMPARE(window.windowFilePath(), path);
}

void WorkspaceTest::projectProtectsExternalChanges()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("entry.btproj");
    const auto nested = directory.filePath("nested.xml");
    const auto moved = directory.filePath("Moved.xml");
    const QByteArray manifest = R"(<root BTCPP_format="4"><include path="nested.xml"/></root>)";
    const QByteArray tree = R"(<root BTCPP_format="4"><BehaviorTree ID="Start"><AlwaysSuccess/></BehaviorTree></root>)";
    writeFile(path, manifest);
    writeFile(nested, tree);
    auto project = TreeProject::open(path);
    auto combined = project.combinedDocument();
    project.captureBaseline(combined);
    project.moveTree("Start", moved);
    writeFile(nested, tree + "\n<!-- external edit -->");
    QVERIFY_EXCEPTION_THROWN(project.save(combined), std::exception);
    QCOMPARE(readFile(path), manifest);
    QVERIFY(!QFileInfo::exists(moved));
    QVERIFY(readFile(nested).endsWith("<!-- external edit -->"));
    writeFile(nested, tree);
    project.save(combined);
    QCOMPARE(TreeProject::open(path).treeFiles().value("Start"), moved);
    QVERIFY(readFile(path).contains("Moved.xml"));
    QVERIFY(readFile(moved).contains("AlwaysSuccess"));

    writeFile(nested, R"(<root BTCPP_format="4"><include path="entry.btproj"/></root>)");
    QVERIFY_EXCEPTION_THROWN(TreeProject::open(path), std::exception);
}

void WorkspaceTest::largeTree()
{
    constexpr int leaves = 1200;
    QString xml = "<root BTCPP_format=\"4\"><BehaviorTree ID=\"Large\"><Sequence>";
    for (int i = 0; i < leaves; ++i)
    {
        if (i % 40 == 0)
        {
            xml += "<Sequence>";
        }
        xml += QStringLiteral("<AlwaysSuccess name=\"Check_%1\"/>").arg(i);
        if (i % 40 == 39)
        {
            xml += "</Sequence>";
        }
    }
    xml += "</Sequence></BehaviorTree></root>";
    MainWindow window(GraphicMode::EDITOR);
    QElapsedTimer timer;
    timer.start();
    QString error;
    QVERIFY2(window.loadFromXML(xml, &error), qPrintable(error));
    const auto scene_nodes = window.currentTabInfo()->scene()->nodes().size();
    QCOMPARE(scene_nodes, size_t(leaves + leaves / 40 + 2));
    const auto saved = window.saveToXML();
    QCOMPARE(saved.count("<AlwaysSuccess "), leaves);
    qInfo() << "Load and serialize" << scene_nodes << "scene nodes in" << timer.elapsed() << "ms";
}

QTEST_MAIN(WorkspaceTest)
#include "workspace_test.moc"
