#include "runtime_tree.h"

#include <QSet>
#include <limits>
#include <stdexcept>

#include "XML_utilities.hpp"

RuntimeTree parseRuntimeTree(const QByteArray& xml) {
  QDomDocument document;
  QString error;
  int line = 0;
  if (!document.setContent(xml, &error, &line)) {
    throw std::runtime_error(QStringLiteral("Tree XML line %1: %2")
                                 .arg(line)
                                 .arg(error)
                                 .toStdString());
  }

  const auto root = document.documentElement();
  if (root.tagName() != QStringLiteral("root") ||
      root.attribute("BTCPP_format") != "4" ||
      !document.doctype().name().isEmpty()) {
    throw std::runtime_error("Expected BehaviorTree.CPP 4 runtime XML");
  }

  auto models = ReadTreeNodesModel(root);
  models.insert(BuiltinNodeModels().begin(), BuiltinNodeModels().end());
  RuntimeTree result;
  result.library_version = root.attribute("BTCPP_version");
  result.supports_dummy_hooks = root.attribute("BTCPP_dummy_hook") == "1";
  QSet<QString> tab_names;

  for (auto element = root.firstChildElement("BehaviorTree"); !element.isNull();
       element = element.nextSiblingElement("BehaviorTree")) {
    auto body = element.firstChildElement();
    if (body.isNull() || !body.nextSiblingElement().isNull()) {
      throw std::runtime_error(
          "Expected exactly one root node in a runtime tree");
    }
    const auto id = element.attribute("ID", "BehaviorTree");
    const auto path = element.attribute("_fullpath");
    const auto blackboard = path.isEmpty() ? id : path;
    QString name = blackboard;
    for (int suffix = 2; tab_names.contains(name); ++suffix) {
      name = QStringLiteral("%1 (%2)").arg(blackboard).arg(suffix);
    }
    tab_names.insert(name);

    auto& subtree = result.subtrees.emplace_back();
    subtree.name = name;
    subtree.blackboard = blackboard;

    AbstractTreeNode root_node;
    root_node.model = BuiltinNodeModels().at(QStringLiteral("Root"));
    root_node.instance_name = QStringLiteral("Root");
    auto* synthetic_root = subtree.tree.addNode(nullptr, std::move(root_node));

    // Visit in pre-order, just as nodes are indexed in the graph scene.
    std::vector<std::pair<QDomElement, AbstractTreeNode*>> pending;
    pending.emplace_back(body, synthetic_root);
    while (!pending.empty()) {
      auto [node, parent] = pending.back();
      pending.pop_back();

      QString id = node.tagName();
      if (node.hasAttribute("ID") &&
          BT::convertFromString<NodeType>(id.toStdString()) !=
              NodeType::UNDEFINED) {
        id = node.attribute("ID");
      }
      const auto model = models.find(id);
      if (model == models.end() || id == QStringLiteral("Root")) {
        throw std::runtime_error(
            QStringLiteral("Missing runtime node model: %1")
                .arg(id)
                .toStdString());
      }

      AbstractTreeNode entry;
      entry.model = model->second;
      entry.instance_name = node.attribute("name", id);
      const auto attributes = node.attributes();
      for (int i = 0; i < attributes.size(); ++i) {
        const auto attribute = attributes.item(i).toAttr();
        const auto key = attribute.name();
        if (key != "name" && key != "_uid" && key != "_fullpath" &&
            (key != "ID" || id == node.tagName())) {
          entry.ports_mapping.emplace(key, attribute.value());
        }
      }

      auto* added = subtree.tree.addNode(parent, std::move(entry));
      bool valid_uid = false;
      const auto uid = node.attribute("_uid").toUInt(&valid_uid);
      if (!valid_uid || uid > std::numeric_limits<uint16_t>::max() ||
          !result.nodes_by_uid
               .emplace(uid, RuntimeNodeLocation{name, added->index})
               .second) {
        throw std::runtime_error(
            "A runtime node has a missing, invalid or duplicate UID");
      }
      for (auto child = node.lastChildElement(); !child.isNull();
           child = child.previousSiblingElement()) {
        pending.emplace_back(child, added);
      }
    }
  }

  if (result.subtrees.empty()) {
    throw std::runtime_error("Runtime tree XML contains no BehaviorTree");
  }
  return result;
}
