#include "bt_editor/replay_log.h"
#include "bt_editor/mainwindow.h"
#include <behaviortree_cpp/loggers/bt_file_logger_v2.h>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

namespace
{
constexpr auto TreeXml = R"(
<root BTCPP_format="4" main_tree_to_execute="Mission">
  <BehaviorTree ID="Mission">
    <Sequence>
      <Script code="value := 1"/>
      <SubTree ID="Step" name="First" count="{value}" _autoremap="true"/>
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

}  // namespace

class BtCpp4Test : public QObject
{
    Q_OBJECT

private slots:
    void editorRoundTrip();
    void runtimeLog();
};

void BtCpp4Test::editorRoundTrip()
{
    MainWindow editor(GraphicMode::EDITOR);
    QString error;
    QVERIFY2(editor.loadFromXML(QString::fromUtf8(TreeXml), &error), qPrintable(error));
    const auto exported = editor.saveToXML();
    QVERIFY(exported.contains("BTCPP_format=\"4\""));
    QVERIFY(exported.contains("_autoremap=\"true\""));
    QVERIFY(exported.contains("count=\"{value}\""));
    QVERIFY(exported.indexOf("name=\"First\"") < exported.indexOf("name=\"Second\""));

    BT::BehaviorTreeFactory factory;
    auto tree = factory.createTreeFromText(exported.toStdString());
    QVERIFY(tree.tickOnce() == NodeStatus::SUCCESS);
    QCOMPARE(tree.rootBlackboard()->get<int>("value"), 3);
    QVERIFY(!editor.loadFromXML("<root BTCPP_format=\"4\"><BehaviorTree ID=\"Bad\"/></root>", &error));
    QVERIFY(!error.isEmpty());
    const auto cyclic = QStringLiteral(R"(
<root BTCPP_format="4" main_tree_to_execute="A">
  <BehaviorTree ID="A"><SubTree ID="B"/></BehaviorTree>
  <BehaviorTree ID="B"><SubTree ID="A"/></BehaviorTree>
</root>)");
    QVERIFY(!editor.loadFromXML(cyclic, &error));
    QVERIFY(error.contains("Cyclic SubTree"));
    QCOMPARE(editor.saveToXML(), exported);
}

void BtCpp4Test::runtimeLog()
{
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
