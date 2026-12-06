#include <gtest/gtest.h>

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <string_view>

#include "bt_editor/mainwindow.h"
#include "bt_editor/models/BehaviorTreeNodeModel.hpp"
#include "bt_editor/tree_project.h"

namespace {
void writeFile(const QString& path, const QByteArray& data) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) {
    qFatal("Could not write %s", qPrintable(path));
  }
}

QByteArray readFile(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    qFatal("Could not read %s", qPrintable(path));
  }
  return file.readAll();
}
}  // namespace

TEST(WorkspaceTest, themeAndShortcuts) {
  QSettings settings;
  const auto previousPreset = settings.value("Appearance/preset");
  const auto previousColors = settings.value("Appearance/customColors");
  MainWindow window(GraphicMode::EDITOR);
  window.show();
  auto* theme = window.findChild<QAction*>("themePreferencesAction");
  auto* shortcuts = window.findChild<QAction*>("keyboardShortcutsAction");
  ASSERT_TRUE(theme && shortcuts);
  const auto original =
      window.currentTabInfo()->view()->backgroundBrush().color();
  auto selectPreset = [](const QString& name, bool accept) {
    QTimer::singleShot(0, qApp, [=] {
      auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
      if (dialog) {
        if (auto* combo = dialog->findChild<QComboBox*>("themePreset")) {
          combo->setCurrentText(name);
        }
        dialog->done(accept ? QDialog::Accepted : QDialog::Rejected);
      }
    });
  };
  selectPreset("Darker", false);
  theme->trigger();
  ASSERT_EQ(window.currentTabInfo()->view()->backgroundBrush().color(),
            original);
  selectPreset("Light", true);
  theme->trigger();
  ASSERT_EQ(window.currentTabInfo()->view()->backgroundBrush().color(),
            QColor("#e7edf4"));

  QTimer::singleShot(0, &window, [] {
    if (auto* dialog =
            qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
      if (auto* canvas = dialog->findChild<QLineEdit*>("themeColor4")) {
        canvas->selectAll();
        QTest::keyClicks(canvas, "#172d4a");
      }
      dialog->accept();
    }
  });
  theme->trigger();
  ASSERT_EQ(window.currentTabInfo()->view()->backgroundBrush().color(),
            QColor("#172d4a"));
  ASSERT_EQ(settings.value("Appearance/preset").toInt(), 4);
  MainWindow reopened(GraphicMode::EDITOR);
  ASSERT_EQ(reopened.currentTabInfo()->view()->backgroundBrush().color(),
            QColor("#172d4a"));
  if (previousPreset.isValid())
    settings.setValue("Appearance/preset", previousPreset);
  else
    settings.remove("Appearance/preset");
  if (previousColors.isValid())
    settings.setValue("Appearance/customColors", previousColors);
  else
    settings.remove("Appearance/customColors");

  QStringList shortcutsShown;
  QTimer::singleShot(0, &window, [&] {
    if (auto* dialog =
            qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
      if (auto* list =
              dialog->findChild<QTreeWidget*>("keyboardShortcutsList")) {
        for (int i = 0; i < list->topLevelItemCount(); ++i) {
          shortcutsShown.append(list->topLevelItem(i)->text(0));
        }
      }
      dialog->reject();
    }
  });
  shortcuts->trigger();
  ASSERT_TRUE(shortcutsShown.contains("Find Nodes"));
  ASSERT_TRUE(shortcutsShown.contains("Undo"));
  ASSERT_TRUE(shortcutsShown.contains("Keyboard Shortcuts…"));
}

TEST(WorkspaceTest, xmlPreferences) {
  MainWindow window(GraphicMode::EDITOR);
  QString error;
  ASSERT_TRUE(window.loadFromXML(R"(<root BTCPP_format="4">
        <BehaviorTree ID="Main"><SampleAction label=""/></BehaviorTree>
        <TreeNodesModel><Action ID="SampleAction">
            <input_port name="label" default="fallback"/>
        </Action></TreeNodesModel>
    </root>)",
                                 &error))
      << qPrintable(error);
  ASSERT_TRUE(window.saveToXML().contains("<SampleAction label=\"\""));
  auto* preferences = window.findChild<QAction*>("xmlPreferencesAction");
  ASSERT_TRUE(preferences);
  QTimer::singleShot(0, &window, [] {
    if (auto* dialog =
            qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
      if (auto* explicit_tags =
              dialog->findChild<QCheckBox*>("explicitXmlTagsPreference"))
        explicit_tags->setChecked(true);
      if (auto* omit =
              dialog->findChild<QCheckBox*>("omitEmptyPortsPreference"))
        omit->setChecked(true);
      dialog->accept();
    }
  });
  preferences->trigger();
  const auto exported = window.saveToXML();
  QSettings().remove("Editor/explicitXmlTags");
  QSettings().remove("Editor/omitEmptyPorts");
  ASSERT_TRUE(exported.contains("BTCPP_format=\"4\""));
  ASSERT_TRUE(exported.contains("<Action ID=\"SampleAction\"/>"));
  ASSERT_TRUE(!exported.contains("label=\"\""));
}

TEST(WorkspaceTest, hierarchyBanner) {
  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto path = directory.filePath("Cyclic.btproj");
  writeFile(path, R"(<root BTCPP_format="4" main_tree_to_execute="Alpha">
        <BehaviorTree ID="Alpha"><SubTree ID="Beta"/></BehaviorTree>
        <BehaviorTree ID="Beta"><SubTree ID="Alpha"/></BehaviorTree>
    </root>)");
  MainWindow window(GraphicMode::EDITOR);
  QString error;
  ASSERT_TRUE(window.loadTreeFile(path, &error)) << qPrintable(error);
  window.show();
  auto* banner = window.findChild<QLabel*>("treeHierarchyWarning");
  auto* projectList = window.findChild<QTreeWidget*>("projectFiles");
  ASSERT_TRUE(banner && projectList);
  ASSERT_TRUE(QTest::qWaitFor([&] { return banner->isVisible(); }));
  ASSERT_TRUE(banner->text().contains("Alpha"));
  const auto trees =
      projectList->findItems("Beta", Qt::MatchExactly | Qt::MatchRecursive);
  ASSERT_EQ(trees.size(), 1);
  ASSERT_TRUE(trees.front()->toolTip(0).contains("Alpha"));
  ASSERT_TRUE(!window.saveTreeProject(&error));
  ASSERT_TRUE(error.contains("Alpha"));
}

TEST(WorkspaceTest, multiFileEditor) {
  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  ASSERT_TRUE(QDir(directory.path()).mkdir("library"));
  const auto project = directory.filePath("mission.btproj");
  const auto mission = directory.filePath("Mission.xml");
  const auto step = directory.filePath("library/Step.xml");
  const QByteArray manifest =
      R"(<root BTCPP_format="4" project_name="Mission" main_tree_to_execute="Mission">
       <include path="Mission.xml"/>
       <include path="library/Step.xml"/>
    </root>)";
  writeFile(project, manifest);
  const QByteArray mission_xml =
      R"(<root BTCPP_format="4"><BehaviorTree ID="Mission">
        <SubTree ID="Step" name="CallStep"/>
    </BehaviorTree></root>)";
  writeFile(mission, mission_xml);
  writeFile(step,
            R"(<root BTCPP_format="4"><BehaviorTree ID="Step" editable="true">
        <AlwaysSuccess name="BeforeEdit"/>
    </BehaviorTree></root>)");

  MainWindow window(GraphicMode::EDITOR);
  QString error;
  ASSERT_TRUE(window.loadTreeFile(project, &error)) << qPrintable(error);
  window.resize(1150, 750);
  window.show();
  const auto* main_tab = window.getTabByName("Mission");
  ASSERT_TRUE(main_tab);
  auto* main_view = main_tab->view();
  ASSERT_TRUE(main_tab->scene()->itemsBoundingRect().width() < 10000);
  ASSERT_TRUE(QTest::qWaitFor([&] {
    return main_view->viewport()->rect().contains(main_view->mapFromScene(
        main_tab->scene()->itemsBoundingRect().center()));
  }));
  ASSERT_TRUE(
      QTest::qWaitFor([&] { return main_view->transform().m11() > 0.1; }));

  const auto* step_tab = window.getTabByName("Step");
  ASSERT_TRUE(step_tab);
  auto* lookup = window.findChild<QDockWidget*>("nodeSearchDock");
  auto* preview = window.findChild<QDockWidget*>("xmlPreviewDock");
  auto* compare = window.findChild<QDockWidget*>("compareTreeDock");
  ASSERT_TRUE(lookup && preview && compare);
  lookup->show();
  preview->show();
  compare->show();
  auto* query = window.findChild<QLineEdit*>("nodeSearchQuery");
  auto* matches = window.findChild<QListWidget*>("nodeSearchResults");
  auto* comparison = window.findChild<QGraphicsView*>("comparisonView");
  auto* xml = window.findChild<QPlainTextEdit*>("xmlPreview");
  ASSERT_TRUE(query && matches && comparison && xml);

  query->setText("beforeedit");
  ASSERT_TRUE(QTest::qWaitFor([&] { return matches->count() == 1; }));
  ASSERT_EQ(window.currentTabInfo(), window.getTabByName("Mission"));
  ASSERT_TRUE(QTest::qWaitFor(
      [&] { return comparison->scene() == step_tab->scene(); }));
  QTest::keyClick(query, Qt::Key_Return);
  ASSERT_EQ(window.currentTabInfo(), step_tab);
  const auto selected = step_tab->scene()->selectedItems();
  ASSERT_EQ(selected.size(), 1);
  auto* graphic = dynamic_cast<QtNodes::NodeGraphicsObject*>(selected.front());
  ASSERT_TRUE(graphic);
  auto* model =
      dynamic_cast<BehaviorTreeDataModel*>(graphic->node().nodeDataModel());
  ASSERT_TRUE(model);
  model->setInstanceName("AfterEdit");
  ASSERT_TRUE(QTest::qWaitFor(
      [&] { return xml->toPlainText().contains("AfterEdit"); }));

  for (const auto& [id, node] : main_tab->scene()->nodes()) {
    auto* main_model =
        dynamic_cast<BehaviorTreeDataModel*>(node->nodeDataModel());
    if (main_model && main_model->instanceName() == "CallStep") {
      main_model->setInstanceName("WaterPlants");
    }
  }
  auto* save_current = window.findChild<QAction*>("actionSave");
  ASSERT_EQ(save_current->shortcut(), QKeySequence("Ctrl+S"));
  ASSERT_TRUE(save_current->isEnabled());
  save_current->trigger();
  ASSERT_EQ(readFile(project), manifest);
  ASSERT_EQ(readFile(mission), mission_xml);
  ASSERT_TRUE(readFile(step).contains("AfterEdit"));
  for (const auto& format : {QByteArray("png"), QByteArray("jpg")}) {
    const auto image = directory.filePath(
        QStringLiteral("graph.%1").arg(QString::fromLatin1(format)));
    ASSERT_TRUE(step_tab->saveRasterFile(image, format));
    ASSERT_TRUE(!QImageReader(image).read().isNull());
  }

  window.on_actionReplay_mode_triggered();
  ASSERT_TRUE(!window.getTabByName("Step"));
  window.on_actionEditor_mode_triggered();
  ASSERT_TRUE(window.saveTreeProject(&error)) << qPrintable(error);
  ASSERT_EQ(readFile(project), manifest);
  ASSERT_TRUE(readFile(mission).contains("WaterPlants"));
  ASSERT_TRUE(readFile(step).contains("AfterEdit"));
  ASSERT_TRUE(readFile(step).contains("editable=\"true\""));
  BT::BehaviorTreeFactory factory;
  factory.registerBehaviorTreeFromFile(project.toStdString());
  auto tree = factory.createTree("Mission");
  ASSERT_EQ(tree.tickOnce(), BT::NodeStatus::SUCCESS);
}

TEST(WorkspaceTest, editIncludes) {
  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto project = directory.filePath("mission.btproj");
  const auto mission = directory.filePath("Mission.xml");
  const auto extra = directory.filePath("Extra.xml");
  const QByteArray manifest =
      R"(<root BTCPP_format="4"><include path="Mission.xml"/></root>)";
  writeFile(project, manifest);
  writeFile(
      mission,
      R"(<root BTCPP_format="4"><BehaviorTree ID="Mission"><AlwaysSuccess/></BehaviorTree></root>)");
  writeFile(
      extra,
      R"(<root BTCPP_format="4"><BehaviorTree ID="Extra"><AlwaysFailure/></BehaviorTree></root>)");
  auto project_data = TreeProject::open(project);
  auto models = BuiltinNodeModels();
  ASSERT_THROW(project_data.saveIncludes(
                   project, {"Mission.xml", "mission.btproj"}, models),
               std::runtime_error);
  ASSERT_EQ(readFile(project), manifest);
  project_data =
      project_data.saveIncludes(project, {"Mission.xml", "Extra.xml"}, models);
  ASSERT_EQ(project_data.includes(project),
            (QStringList{"Mission.xml", "Extra.xml"}));
  ASSERT_EQ(project_data.treeFiles().value("Extra"), extra);

  MainWindow window(GraphicMode::EDITOR);
  QString error;
  ASSERT_TRUE(window.loadTreeFile(project, &error)) << qPrintable(error);
  window.show();
  ASSERT_TRUE(window.getTabByName("Extra"));
  auto* edit = window.findChild<QPushButton*>("editProjectIncludes");
  ASSERT_TRUE(edit && edit->isEnabled());
  bool removed = false;
  QTimer::singleShot(0, &window, [&] {
    if (auto* dialog =
            qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
      auto* paths = dialog->findChild<QListWidget*>("projectIncludePaths");
      auto* remove = dialog->findChild<QPushButton*>("removeProjectInclude");
      if (paths && remove && paths->count() == 2 &&
          paths->item(1)->text() == "Extra.xml") {
        paths->setCurrentRow(1);
        remove->click();
        removed = paths->count() == 1;
      }
      dialog->done(removed ? QDialog::Accepted : QDialog::Rejected);
    }
  });
  edit->click();
  ASSERT_TRUE(removed);
  ASSERT_TRUE(!window.getTabByName("Extra"));
  ASSERT_TRUE(QFile::exists(extra));
  ASSERT_TRUE(!readFile(project).contains("Extra.xml"));
}

TEST(WorkspaceTest, openProjectFromDialog) {
  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto path = directory.filePath("background.xml");
  writeFile(
      path,
      R"(<root BTCPP_format="4"><BehaviorTree ID="Background"><AlwaysSuccess/></BehaviorTree></root>)");

  MainWindow window(GraphicMode::EDITOR);
  QTimer driver;
  QObject::connect(&driver, &QTimer::timeout, &driver, [&] {
    if (auto* dialog =
            qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
      if (auto* filename = dialog->findChild<QLineEdit*>("fileNameEdit")) {
        filename->setText(path);
        QMetaObject::invokeMethod(dialog, "accept");
        driver.stop();
      }
    }
  });
  QTimer::singleShot(3000, &driver, [] {
    if (auto* dialog =
            qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
      dialog->reject();
    }
  });
  driver.start(25);
  ASSERT_TRUE(QMetaObject::invokeMethod(&window, "on_actionLoad_triggered"));
  ASSERT_TRUE(!window.getTabByName("Background"));
  ASSERT_TRUE(
      QTest::qWaitFor([&] { return window.getTabByName("Background"); }));
  ASSERT_EQ(window.windowFilePath(), path);
}

TEST(WorkspaceTest, projectProtectsExternalChanges) {
  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto path = directory.filePath("entry.btproj");
  const auto nested = directory.filePath("nested.xml");
  const auto moved = directory.filePath("Moved.xml");
  const QByteArray manifest =
      R"(<root BTCPP_format="4"><include path="nested.xml"/></root>)";
  const QByteArray tree =
      R"(<root BTCPP_format="4"><BehaviorTree ID="Start"><AlwaysSuccess/></BehaviorTree></root>)";
  writeFile(path, manifest);
  auto unsupported = tree;
  unsupported.replace("BTCPP_format=\"4\"", "BTCPP_format=\"3\"");
  writeFile(nested, unsupported);
  ASSERT_THROW(TreeProject::open(path), std::exception);
  writeFile(nested, tree);
  auto project = TreeProject::open(path);
  auto combined = project.combinedDocument();
  project.captureBaseline(combined);
  project.moveTree("Start", moved);
  writeFile(nested, tree + "\n<!-- external edit -->");
  ASSERT_THROW(project.save({combined, {}, BuiltinNodeModels()}),
               std::exception);
  ASSERT_EQ(readFile(path), manifest);
  ASSERT_TRUE(!QFileInfo::exists(moved));
  ASSERT_TRUE(readFile(nested).endsWith("<!-- external edit -->"));
  writeFile(nested, tree);
  project.save({combined, {}, BuiltinNodeModels()});
  ASSERT_EQ(TreeProject::open(path).treeFiles().value("Start"), moved);
  ASSERT_TRUE(readFile(path).contains("Moved.xml"));
  ASSERT_TRUE(readFile(moved).contains("AlwaysSuccess"));

  writeFile(nested,
            R"(<root BTCPP_format="4"><include path="entry.btproj"/></root>)");
  ASSERT_THROW(TreeProject::open(path), std::exception);
}

TEST(WorkspaceTest, saveUsesTheActiveTreesFileAndPreservesOtherEdits) {
  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto entry = directory.filePath("entry.btproj");
  const auto first = directory.filePath("First.xml");
  const auto second = directory.filePath("Second.xml");
  writeFile(entry, R"(<root BTCPP_format="4" main_tree_to_execute="First">
    <include path="First.xml"/><include path="Second.xml"/></root>)");
  writeFile(first, R"(<root BTCPP_format="4"><BehaviorTree ID="First">
    <AlwaysSuccess name="OriginalFirst"/></BehaviorTree></root>)");
  writeFile(second, R"(<root BTCPP_format="4"><BehaviorTree ID="Second">
    <AlwaysSuccess name="OriginalSecond"/></BehaviorTree></root>)");

  auto project = TreeProject::open(entry);
  auto document = project.combinedDocument();
  project.captureBaseline(document.cloneNode(true).toDocument());
  const auto first_tree =
      document.documentElement().firstChildElement("BehaviorTree");
  auto first_node = first_tree.firstChildElement();
  auto second_node =
      first_tree.nextSiblingElement("BehaviorTree").firstChildElement();
  first_node.setAttribute("name", "EditedFirst");
  second_node.setAttribute("name", "EditedSecond");

  const TreeProject::SaveSnapshot incomplete{
      document, {"Second"}, BuiltinNodeModels()};
  EXPECT_EQ(project.save(incomplete, QString("First")), first);
  EXPECT_TRUE(readFile(first).contains("EditedFirst"));
  EXPECT_TRUE(readFile(second).contains("OriginalSecond"));
  EXPECT_TRUE(project.hasChanges(document));
  EXPECT_THROW(project.save(incomplete), std::exception);
  EXPECT_TRUE(readFile(second).contains("OriginalSecond"));

  const TreeProject::SaveSnapshot complete{document, {}, BuiltinNodeModels()};
  EXPECT_EQ(project.save(complete), entry);
  EXPECT_TRUE(readFile(second).contains("EditedSecond"));
  EXPECT_FALSE(project.hasChanges(document));
}

TEST(WorkspaceTest, failedProjectCommitRestoresEarlierWrites) {
  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  ASSERT_TRUE(QDir(directory.path()).mkdir("real"));
  ASSERT_TRUE(
      QFile::link(directory.filePath("real"), directory.filePath("alias")));
  const auto entry = directory.filePath("entry.btproj");
  const auto source = directory.filePath("A-source.xml");
  const QByteArray manifest =
      R"(<root BTCPP_format="4" main_tree_to_execute="First">
    <include path="A-source.xml"/></root>)";
  const QByteArray original = R"(<root BTCPP_format="4">
    <BehaviorTree ID="First"><AlwaysSuccess/></BehaviorTree>
    <BehaviorTree ID="Second"><AlwaysFailure/></BehaviorTree></root>)";
  writeFile(entry, manifest);
  writeFile(source, original);

  auto project = TreeProject::open(entry);
  const auto combined = project.combinedDocument();
  project.captureBaseline(combined);
  const auto real = directory.filePath("real/Move.xml");
  const auto alias = directory.filePath("alias/Move.xml");
  project.moveTree("First", real);
  project.moveTree("Second", alias);
  const TreeProject::SaveSnapshot snapshot{combined, {}, BuiltinNodeModels()};

  // Both destinations are absent during staging. Replacing the first creates
  // the second path through the alias, after the original source was written.
  try {
    project.save(snapshot);
    ADD_FAILURE() << "Expected the aliased destination to interrupt commit";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string_view(error.what()).find("It changed on disk."),
              std::string_view::npos);
  }
  EXPECT_EQ(readFile(source), original);
  EXPECT_EQ(readFile(entry), manifest);
  EXPECT_FALSE(QFileInfo::exists(real));
  EXPECT_TRUE(project.hasChanges(combined));

  const auto retry_destination = directory.filePath("real/Second.xml");
  project.moveTree("Second", retry_destination);
  EXPECT_EQ(project.save(snapshot), entry);
  const auto reopened = TreeProject::open(entry);
  EXPECT_EQ(reopened.treeFiles().value("First"), real);
  EXPECT_EQ(reopened.treeFiles().value("Second"), retry_destination);
  EXPECT_FALSE(project.hasChanges(combined));
}

TEST(WorkspaceTest, largeTree) {
  constexpr int leaves = 1200;
  QString xml =
      "<root BTCPP_format=\"4\"><BehaviorTree ID=\"Large\"><Sequence>";
  for (int i = 0; i < leaves; ++i) {
    if (i % 40 == 0) {
      xml += "<Sequence>";
    }
    xml += QStringLiteral("<AlwaysSuccess name=\"Check_%1\"/>").arg(i);
    if (i % 40 == 39) {
      xml += "</Sequence>";
    }
  }
  xml += "</Sequence></BehaviorTree></root>";
  MainWindow window(GraphicMode::EDITOR);
  QElapsedTimer timer;
  timer.start();
  QString error;
  ASSERT_TRUE(window.loadFromXML(xml, &error)) << qPrintable(error);
  const auto scene_nodes = window.currentTabInfo()->scene()->nodes().size();
  ASSERT_EQ(scene_nodes, size_t(leaves + leaves / 40 + 2));
  const auto saved = window.saveToXML();
  ASSERT_EQ(saved.count("<AlwaysSuccess "), leaves);
  qInfo() << "Load and serialize" << scene_nodes << "scene nodes in"
          << timer.elapsed() << "ms";
}
