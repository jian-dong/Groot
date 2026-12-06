#include <behaviortree_cpp/loggers/bt_file_logger_v2.h>
#include <gtest/gtest.h>

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>

#include "bt_editor/XML_utilities.hpp"
#include "bt_editor/custom_node_dialog.h"
#include "bt_editor/mainwindow.h"
#include "bt_editor/replay_log.h"

namespace {
constexpr auto TreeXml = R"(
<root BTCPP_format="4" main_tree_to_execute="Mission">
  <BehaviorTree ID="Mission">
    <Sequence>
      <Script code="value := 1"/>
      <SubTree ID="Step" name="First" count="{value}" _autoremap="true" scratch="1"/>
      <SubTree ID="Step" name="Second" count="{value}"/>
      <ScriptCondition code="value == 3"/>
    </Sequence>
  </BehaviorTree>
  <BehaviorTree ID="Step">
    <Script code="count = count + 1"/>
  </BehaviorTree>
  <TreeNodesModel>
    <SubTree ID="Step"><inout_port name="count" type="int"/></SubTree>
  </TreeNodesModel>
</root>)";

BehaviorTreeDataModel* nodeModel(MainWindow& editor, const QString& tree,
                                 const QString& instance) {
  auto* tab = editor.getTabByName(tree);
  if (tab) {
    for (const auto& [id, node] : tab->scene()->nodes()) {
      auto* model = dynamic_cast<BehaviorTreeDataModel*>(node->nodeDataModel());
      if (model && model->instanceName() == instance) {
        return model;
      }
    }
  }
  return nullptr;
}

}  // namespace

TEST(BtCpp4Test, editorRoundTrip) {
  MainWindow editor(GraphicMode::EDITOR);
  QString error;
  ASSERT_TRUE(editor.loadFromXML(QString::fromUtf8(TreeXml), &error))
      << qPrintable(error);
  const auto exported = editor.saveToXML();
  ASSERT_TRUE(exported.contains("BTCPP_format=\"4\""));
  ASSERT_TRUE(exported.contains("_autoremap=\"true\""));
  ASSERT_TRUE(exported.contains("count=\"{value}\""));
  ASSERT_TRUE(exported.contains("scratch=\"1\""));
  ASSERT_TRUE(!exported.contains("name=\"scratch\""));
  ASSERT_TRUE(exported.indexOf("name=\"First\"") <
              exported.indexOf("name=\"Second\""));

  BT::BehaviorTreeFactory factory;
  auto tree = factory.createTreeFromText(exported.toStdString());
  ASSERT_TRUE(tree.tickOnce() == NodeStatus::SUCCESS);
  ASSERT_EQ(tree.rootBlackboard()->get<int>("value"), 3);
  ASSERT_TRUE(!editor.loadFromXML(
      "<root BTCPP_format=\"3\"><BehaviorTree ID=\"Old\"><AlwaysSuccess/>"
      "</BehaviorTree></root>",
      &error));
  ASSERT_TRUE(error.contains("BTCPP_format=\"4\""));
  ASSERT_TRUE(!editor.loadFromXML(
      "<root><BehaviorTree ID=\"Old\"><AlwaysSuccess/></BehaviorTree></root>",
      &error));
  ASSERT_TRUE(error.contains("BTCPP_format=\"4\""));
  ASSERT_EQ(editor.registeredModels().count("SequenceStar"), size_t(0));
  ASSERT_TRUE(!editor.loadFromXML(
      "<root BTCPP_format=\"4\"><BehaviorTree ID=\"Bad\"/></root>", &error));
  ASSERT_TRUE(!error.isEmpty());
  ASSERT_EQ(editor.saveToXML(), exported);
}

TEST(BtCpp4Test, subtreeHierarchy) {
  const auto xml = QStringLiteral(R"(
<root BTCPP_format="4" main_tree_to_execute="A">
  <BehaviorTree ID="A"><Sequence><SubTree ID="B"/><SubTree ID="C"/></Sequence></BehaviorTree>
  <BehaviorTree ID="B"><SubTree ID="A"/></BehaviorTree>
  <BehaviorTree ID="C"><SubTree ID="B"/></BehaviorTree>
  <BehaviorTree ID="Self"><SubTree ID="Self"/></BehaviorTree>
  <BehaviorTree ID="Incomplete"><SubTree ID="Absent"/></BehaviorTree>
  <BehaviorTree ID="Independent"><AlwaysSuccess/></BehaviorTree>
</root>)");
  QDomDocument doc;
  ASSERT_TRUE(doc.setContent(xml));
  const auto issues = AnalyzeSubtreeReferences(doc);
  ASSERT_EQ(issues.keys(), QStringList({"A", "B", "C", "Incomplete", "Self"}));
  ASSERT_TRUE(issues.value("A").front().contains("A, B, C"));
  ASSERT_EQ(issues.value("B"), issues.value("A"));
  ASSERT_EQ(issues.value("C"), issues.value("A"));
  ASSERT_TRUE(issues.value("Self").front().contains("itself"));
  ASSERT_TRUE(
      issues.value("Incomplete").front().contains("missing SubTree 'Absent'"));

  MainWindow editor(GraphicMode::EDITOR);
  QString error;
  ASSERT_TRUE(editor.loadFromXML(xml, &error)) << qPrintable(error);
  ASSERT_TRUE(editor.getTabByName("Self"));
  ASSERT_TRUE(nodeModel(editor, "Incomplete", "Absent"));
  ASSERT_THROW(VerifyXml4(doc, editor.registeredModels()), std::runtime_error);
  QDomDocument exported;
  ASSERT_TRUE(exported.setContent(editor.saveToXML()));
  ASSERT_EQ(AnalyzeSubtreeReferences(exported), issues);
}

TEST(BtCpp4Test, scriptConditions) {
  const QString xml = QStringLiteral(R"(
<root BTCPP_format="4">
  <BehaviorTree ID="Mission">
    <Sequence>
      <Script code="counter := 0"/>
      <Finally>
        <AlwaysSuccess name="Work" _onlyIf="counter == 0" _onStart="counter += 1" _onSuccess="counter += 1"/>
        <Script name="Cleanup" code="counter += 1"/>
      </Finally>
      <AlwaysSuccess name="Skipped" _onlyIf="false" _onStart="counter += 100"/>
      <ScriptCondition code="counter >= 3"/>
    </Sequence>
  </BehaviorTree>
</root>)");
  MainWindow editor(GraphicMode::EDITOR);
  QString error;
  ASSERT_TRUE(editor.loadFromXML(xml, &error)) << qPrintable(error);
  const auto original = editor.saveToXML();
  BT::BehaviorTreeFactory factory;
  auto tree = factory.createTreeFromText(original.toStdString());
  ASSERT_EQ(tree.tickOnce(), NodeStatus::SUCCESS);
  ASSERT_EQ(tree.rootBlackboard()->get<int>("counter"), 3);

  auto* work = nodeModel(editor, "Mission", "Work");
  ASSERT_TRUE(work);
  QMenu menu(&editor);
  work->addAttributeActions(&menu);
  ASSERT_EQ(menu.actions().size(), 1);
  bool validation_shown = false;
  QSignalSpy updates(work, &BehaviorTreeDataModel::parameterUpdated);
  QTimer::singleShot(0, &menu, [&] {
    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    if (!dialog) {
      return;
    }
    auto* start = dialog->findChild<QPlainTextEdit*>("nodeScript_onStart");
    auto* success = dialog->findChild<QPlainTextEdit*>("nodeScript_onSuccess");
    auto* message = dialog->findChild<QLabel*>("nodeScriptError");
    auto* buttons = dialog->findChild<QDialogButtonBox*>();
    if (!start || !success || !message || !buttons ||
        success->toPlainText() != "counter += 1") {
      dialog->reject();
      return;
    }
    auto* ok = buttons->button(QDialogButtonBox::Ok);
    start->setPlainText("=");
    ok->click();
    validation_shown =
        message->isVisible() && message->text().contains("_onStart");
    start->setPlainText("counter += 2");
    ok->click();
    if (dialog->isVisible()) {
      dialog->reject();
    }
  });
  menu.actions().front()->trigger();
  ASSERT_TRUE(validation_shown);
  ASSERT_EQ(updates.size(), 1);

  const auto updated = editor.saveToXML();
  QDomDocument doc;
  ASSERT_TRUE(doc.setContent(updated));
  VerifyXml4(doc, editor.registeredModels());
  auto invalid_script = updated;
  invalid_script.replace("_onStart=\"counter += 2\"", "_onStart=\"=\"");
  ASSERT_TRUE(doc.setContent(invalid_script));
  ASSERT_THROW(VerifyXml4(doc, editor.registeredModels(), false, false),
               std::runtime_error);
  auto edited_tree = factory.createTreeFromText(updated.toStdString());
  ASSERT_EQ(edited_tree.tickOnce(), NodeStatus::SUCCESS);
  ASSERT_EQ(edited_tree.rootBlackboard()->get<int>("counter"), 4);

  auto invalid = xml;
  invalid.replace(
      QStringLiteral(
          "        <Script name=\"Cleanup\" code=\"counter += 1\"/>\n"),
      QString());
  ASSERT_TRUE(!editor.loadFromXML(invalid, &error));
  ASSERT_TRUE(error.contains("Finally"));
  ASSERT_EQ(editor.saveToXML(), updated);
}

TEST(BtCpp4Test, portDiagnostics) {
  const QString xml = QStringLiteral(R"(
<root BTCPP_format="4">
  <BehaviorTree ID="Mission"><Sleep msecs="1"/></BehaviorTree>
</root>)");
  MainWindow editor(GraphicMode::EDITOR);
  QString error;
  ASSERT_TRUE(editor.loadFromXML(xml, &error)) << qPrintable(error);
  QDomDocument doc;
  ASSERT_TRUE(doc.setContent(xml));
  ASSERT_THROW(VerifyXml4(doc, editor.registeredModels()), std::runtime_error);

  auto* sleep = nodeModel(editor, "Mission", "Sleep");
  ASSERT_TRUE(sleep);
  bool warning = false;
  for (const auto* label : sleep->embeddedWidget()->findChildren<QLabel*>()) {
    if (label->text() == "msecs") {
      warning = label->toolTip().contains("no port named 'msecs'") &&
                !label->styleSheet().isEmpty();
    }
  }
  ASSERT_TRUE(warning);

  auto* tab = editor.getTabByName("Mission");
  ASSERT_TRUE(tab);
  tab->setPortValidationEnabled(false);
  VerifyXml4(doc, editor.registeredModels(), false, false);
  QMenu relaxed(&editor);
  sleep->addAttributeActions(&relaxed);
  ASSERT_EQ(relaxed.actions().size(), 1);
  ASSERT_TRUE(editor.saveToXML().contains("msecs=\"1\""));
  tab->setPortValidationEnabled(true);

  QMenu menu(&editor);
  sleep->addAttributeActions(&menu);
  ASSERT_EQ(menu.actions().size(), 2);
  auto* fixes = menu.actions().back()->menu();
  ASSERT_TRUE(fixes);
  auto* msecs = fixes->actions().front()->menu();
  ASSERT_TRUE(msecs);
  ASSERT_EQ(msecs->actions().front()->text(), QString("Use 'msec'"));
  msecs->actions().front()->trigger();
  const auto exported = editor.saveToXML();
  ASSERT_TRUE(exported.contains("msec=\"1\""));
  ASSERT_TRUE(!exported.contains("msecs="));
  ASSERT_TRUE(doc.setContent(exported));
  VerifyXml4(doc, editor.registeredModels());
  BT::BehaviorTreeFactory factory;
  auto tree = factory.createTreeFromText(exported.toStdString());
  ASSERT_EQ(tree.tickWhileRunning(), NodeStatus::SUCCESS);

  const QString declared = QStringLiteral(R"(
<root BTCPP_format="4">
  <BehaviorTree ID="Mission"><Action ID="Custom" typo="1"/></BehaviorTree>
  <TreeNodesModel><Action ID="Custom"><input_port name="actual" type="int"/></Action></TreeNodesModel>
</root>)");
  ASSERT_TRUE(doc.setContent(declared));
  auto models = ReadTreeNodesModel(doc.documentElement());
  ASSERT_EQ(models.at("Custom").ports.size(), size_t(1));
  ASSERT_THROW(VerifyXml4(doc, models), std::runtime_error);

  editor.onAddToModelRegistry(models.at("Custom"));
  auto without_declaration = declared;
  without_declaration.remove(
      "  <TreeNodesModel><Action ID=\"Custom\"><input_port name=\"actual\" "
      "type=\"int\"/></Action></TreeNodesModel>\n");
  ASSERT_TRUE(editor.loadFromXML(without_declaration, &error))
      << qPrintable(error);
  ASSERT_EQ(editor.registeredModels().at("Custom").ports.size(), size_t(1));
  ASSERT_TRUE(editor.registeredModels().at("Custom").ports.count("actual"));
  ASSERT_TRUE(doc.setContent(editor.saveToXML()));
  ASSERT_THROW(VerifyXml4(doc, editor.registeredModels()), std::runtime_error);

  CustomNodeDialog dialog(models, "Custom");
  auto* table = dialog.findChild<QTableWidget*>("tableWidget");
  auto* buttons = dialog.findChild<QDialogButtonBox*>("buttonBox");
  ASSERT_TRUE(table && buttons);
  auto* item = table->item(0, 0);
  auto* ok = buttons->button(QDialogButtonBox::Ok);
  ASSERT_TRUE(item && ok && ok->isEnabled());
  item->setText("_onlyIf");
  ASSERT_TRUE(!ok->isEnabled());
  ASSERT_TRUE(item->toolTip().contains("reserved"));
  item->setText("corrected");
  ASSERT_TRUE(ok->isEnabled());
  ASSERT_TRUE(item->toolTip().isEmpty());
  ASSERT_EQ(dialog.getTreeNodeModel().ports.at("corrected").type_name,
            QString("int"));
}

TEST(BtCpp4Test, runtimeLog) {
  BT::BehaviorTreeFactory factory;
  auto tree = factory.createTreeFromText(TreeXml);
  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto path = directory.filePath("runtime.btlog");
  {
    BT::FileLogger2 logger(tree, path.toStdString());
    ASSERT_TRUE(tree.tickOnce() == NodeStatus::SUCCESS);
    tree.haltTree();
  }
  QFile log_file(path);
  ASSERT_TRUE(log_file.open(QIODevice::ReadOnly));
  const auto bytes = log_file.readAll();
  const auto log = Replay::read(bytes);
  ASSERT_EQ(log.subtrees.size(), size_t(3));
  ASSERT_EQ(log.subtrees.front().name, QString("Mission"));
  ASSERT_TRUE(log.subtrees.at(1).name != log.subtrees.at(2).name);
  ASSERT_TRUE(!log.transitions.empty());
  ASSERT_THROW(Replay::read(bytes.chopped(1)), std::exception);
}
