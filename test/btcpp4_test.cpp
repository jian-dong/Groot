#include <behaviortree_cpp/loggers/bt_file_logger_v2.h>

#include <QDialogButtonBox>
#include <QFile>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest>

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

class BtCpp4Test : public QObject {
  Q_OBJECT

 private slots:
  void editorRoundTrip();
  void subtreeHierarchy();
  void scriptConditions();
  void portDiagnostics();
  void runtimeLog();
};

void BtCpp4Test::editorRoundTrip() {
  MainWindow editor(GraphicMode::EDITOR);
  QString error;
  QVERIFY2(editor.loadFromXML(QString::fromUtf8(TreeXml), &error),
           qPrintable(error));
  const auto exported = editor.saveToXML();
  QVERIFY(exported.contains("BTCPP_format=\"4\""));
  QVERIFY(exported.contains("_autoremap=\"true\""));
  QVERIFY(exported.contains("count=\"{value}\""));
  QVERIFY(exported.contains("scratch=\"1\""));
  QVERIFY(!exported.contains("name=\"scratch\""));
  QVERIFY(exported.indexOf("name=\"First\"") <
          exported.indexOf("name=\"Second\""));

  BT::BehaviorTreeFactory factory;
  auto tree = factory.createTreeFromText(exported.toStdString());
  QVERIFY(tree.tickOnce() == NodeStatus::SUCCESS);
  QCOMPARE(tree.rootBlackboard()->get<int>("value"), 3);
  QVERIFY(!editor.loadFromXML(
      "<root BTCPP_format=\"3\"><BehaviorTree ID=\"Old\"><AlwaysSuccess/>"
      "</BehaviorTree></root>",
      &error));
  QVERIFY(error.contains("BTCPP_format=\"4\""));
  QVERIFY(!editor.loadFromXML(
      "<root><BehaviorTree ID=\"Old\"><AlwaysSuccess/></BehaviorTree></root>",
      &error));
  QVERIFY(error.contains("BTCPP_format=\"4\""));
  QCOMPARE(editor.registeredModels().count("SequenceStar"), size_t(0));
  QVERIFY(!editor.loadFromXML(
      "<root BTCPP_format=\"4\"><BehaviorTree ID=\"Bad\"/></root>", &error));
  QVERIFY(!error.isEmpty());
  QCOMPARE(editor.saveToXML(), exported);
}

void BtCpp4Test::subtreeHierarchy() {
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
  QVERIFY(doc.setContent(xml));
  const auto issues = AnalyzeSubtreeReferences(doc);
  QCOMPARE(issues.keys(), QStringList({"A", "B", "C", "Incomplete", "Self"}));
  QVERIFY(issues.value("A").front().contains("A, B, C"));
  QCOMPARE(issues.value("B"), issues.value("A"));
  QCOMPARE(issues.value("C"), issues.value("A"));
  QVERIFY(issues.value("Self").front().contains("itself"));
  QVERIFY(
      issues.value("Incomplete").front().contains("missing SubTree 'Absent'"));

  MainWindow editor(GraphicMode::EDITOR);
  QString error;
  QVERIFY2(editor.loadFromXML(xml, &error), qPrintable(error));
  QVERIFY(editor.getTabByName("Self"));
  QVERIFY(nodeModel(editor, "Incomplete", "Absent"));
  QVERIFY_EXCEPTION_THROWN(VerifyXml4(doc, editor.registeredModels()),
                           std::runtime_error);
  QDomDocument exported;
  QVERIFY(exported.setContent(editor.saveToXML()));
  QCOMPARE(AnalyzeSubtreeReferences(exported), issues);
}

void BtCpp4Test::scriptConditions() {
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
  QVERIFY2(editor.loadFromXML(xml, &error), qPrintable(error));
  const auto original = editor.saveToXML();
  BT::BehaviorTreeFactory factory;
  auto tree = factory.createTreeFromText(original.toStdString());
  QCOMPARE(tree.tickOnce(), NodeStatus::SUCCESS);
  QCOMPARE(tree.rootBlackboard()->get<int>("counter"), 3);

  auto* work = nodeModel(editor, "Mission", "Work");
  QVERIFY(work);
  QMenu menu(&editor);
  work->addAttributeActions(&menu);
  QCOMPARE(menu.actions().size(), 1);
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
  QVERIFY(validation_shown);
  QCOMPARE(updates.size(), 1);

  const auto updated = editor.saveToXML();
  QDomDocument doc;
  QVERIFY(doc.setContent(updated));
  VerifyXml4(doc, editor.registeredModels());
  auto invalid_script = updated;
  invalid_script.replace("_onStart=\"counter += 2\"", "_onStart=\"=\"");
  QVERIFY(doc.setContent(invalid_script));
  QVERIFY_EXCEPTION_THROWN(
      VerifyXml4(doc, editor.registeredModels(), false, false),
      std::runtime_error);
  auto edited_tree = factory.createTreeFromText(updated.toStdString());
  QCOMPARE(edited_tree.tickOnce(), NodeStatus::SUCCESS);
  QCOMPARE(edited_tree.rootBlackboard()->get<int>("counter"), 4);

  auto invalid = xml;
  invalid.replace(
      QStringLiteral(
          "        <Script name=\"Cleanup\" code=\"counter += 1\"/>\n"),
      QString());
  QVERIFY(!editor.loadFromXML(invalid, &error));
  QVERIFY(error.contains("Finally"));
  QCOMPARE(editor.saveToXML(), updated);
}

void BtCpp4Test::portDiagnostics() {
  const QString xml = QStringLiteral(R"(
<root BTCPP_format="4">
  <BehaviorTree ID="Mission"><Sleep msecs="1"/></BehaviorTree>
</root>)");
  MainWindow editor(GraphicMode::EDITOR);
  QString error;
  QVERIFY2(editor.loadFromXML(xml, &error), qPrintable(error));
  QDomDocument doc;
  QVERIFY(doc.setContent(xml));
  QVERIFY_EXCEPTION_THROWN(VerifyXml4(doc, editor.registeredModels()),
                           std::runtime_error);

  auto* sleep = nodeModel(editor, "Mission", "Sleep");
  QVERIFY(sleep);
  bool warning = false;
  for (const auto* label : sleep->embeddedWidget()->findChildren<QLabel*>()) {
    if (label->text() == "msecs") {
      warning = label->toolTip().contains("no port named 'msecs'") &&
                !label->styleSheet().isEmpty();
    }
  }
  QVERIFY(warning);

  auto* tab = editor.getTabByName("Mission");
  QVERIFY(tab);
  tab->setPortValidationEnabled(false);
  VerifyXml4(doc, editor.registeredModels(), false, false);
  QMenu relaxed(&editor);
  sleep->addAttributeActions(&relaxed);
  QCOMPARE(relaxed.actions().size(), 1);
  QVERIFY(editor.saveToXML().contains("msecs=\"1\""));
  tab->setPortValidationEnabled(true);

  QMenu menu(&editor);
  sleep->addAttributeActions(&menu);
  QCOMPARE(menu.actions().size(), 2);
  auto* fixes = menu.actions().back()->menu();
  QVERIFY(fixes);
  auto* msecs = fixes->actions().front()->menu();
  QVERIFY(msecs);
  QCOMPARE(msecs->actions().front()->text(), QString("Use 'msec'"));
  msecs->actions().front()->trigger();
  const auto exported = editor.saveToXML();
  QVERIFY(exported.contains("msec=\"1\""));
  QVERIFY(!exported.contains("msecs="));
  QVERIFY(doc.setContent(exported));
  VerifyXml4(doc, editor.registeredModels());
  BT::BehaviorTreeFactory factory;
  auto tree = factory.createTreeFromText(exported.toStdString());
  QCOMPARE(tree.tickWhileRunning(), NodeStatus::SUCCESS);

  const QString declared = QStringLiteral(R"(
<root BTCPP_format="4">
  <BehaviorTree ID="Mission"><Action ID="Custom" typo="1"/></BehaviorTree>
  <TreeNodesModel><Action ID="Custom"><input_port name="actual" type="int"/></Action></TreeNodesModel>
</root>)");
  QVERIFY(doc.setContent(declared));
  auto models = ReadTreeNodesModel(doc.documentElement());
  QCOMPARE(models.at("Custom").ports.size(), size_t(1));
  QVERIFY_EXCEPTION_THROWN(VerifyXml4(doc, models), std::runtime_error);

  editor.onAddToModelRegistry(models.at("Custom"));
  auto without_declaration = declared;
  without_declaration.remove(
      "  <TreeNodesModel><Action ID=\"Custom\"><input_port name=\"actual\" "
      "type=\"int\"/></Action></TreeNodesModel>\n");
  QVERIFY2(editor.loadFromXML(without_declaration, &error), qPrintable(error));
  QCOMPARE(editor.registeredModels().at("Custom").ports.size(), size_t(1));
  QVERIFY(editor.registeredModels().at("Custom").ports.count("actual"));
  QVERIFY(doc.setContent(editor.saveToXML()));
  QVERIFY_EXCEPTION_THROWN(VerifyXml4(doc, editor.registeredModels()),
                           std::runtime_error);

  CustomNodeDialog dialog(models, "Custom");
  auto* table = dialog.findChild<QTableWidget*>("tableWidget");
  auto* buttons = dialog.findChild<QDialogButtonBox*>("buttonBox");
  QVERIFY(table && buttons);
  auto* item = table->item(0, 0);
  auto* ok = buttons->button(QDialogButtonBox::Ok);
  QVERIFY(item && ok && ok->isEnabled());
  item->setText("_onlyIf");
  QVERIFY(!ok->isEnabled());
  QVERIFY(item->toolTip().contains("reserved"));
  item->setText("corrected");
  QVERIFY(ok->isEnabled());
  QVERIFY(item->toolTip().isEmpty());
  QCOMPARE(dialog.getTreeNodeModel().ports.at("corrected").type_name,
           QString("int"));
}

void BtCpp4Test::runtimeLog() {
  BT::BehaviorTreeFactory factory;
  auto tree = factory.createTreeFromText(TreeXml);
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const auto path = directory.filePath("runtime.btlog");
  {
    BT::FileLogger2 logger(tree, path.toStdString());
    QVERIFY(tree.tickOnce() == NodeStatus::SUCCESS);
    tree.haltTree();
  }
  QFile log_file(path);
  QVERIFY(log_file.open(QIODevice::ReadOnly));
  const auto bytes = log_file.readAll();
  const auto log = Replay::read(bytes);
  QCOMPARE(log.subtrees.size(), size_t(3));
  QCOMPARE(log.subtrees.front().name, QString("Mission"));
  QVERIFY(log.subtrees.at(1).name != log.subtrees.at(2).name);
  QVERIFY(!log.transitions.empty());
  QVERIFY_EXCEPTION_THROWN(Replay::read(bytes.chopped(1)), std::exception);
}

QTEST_MAIN(BtCpp4Test)
#include "btcpp4_test.moc"
