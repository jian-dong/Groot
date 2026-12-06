#include "runtime_tree.h"

#include "XML_utilities.hpp"
#include "utils.h"

#include <QSet>
#include <limits>
#include <stdexcept>

RuntimeTree parseRuntimeTree(const QByteArray& xml)
{
    QDomDocument document;
    QString error;
    int line = 0;
    if (!document.setContent(xml, &error, &line))
    {
        throw std::runtime_error(
            QStringLiteral("Tree XML line %1: %2").arg(line).arg(error).toStdString());
    }

    const auto root = document.documentElement();
    if (root.tagName() != QStringLiteral("root") || root.attribute("BTCPP_format") != "4" ||
        !document.doctype().name().isEmpty())
    {
        throw std::runtime_error("Expected BehaviorTree.CPP 4 runtime XML");
    }

    auto models = ReadTreeNodesModel(root);
    models.insert(BuiltinNodeModels().begin(), BuiltinNodeModels().end());
    RuntimeTree result;
    result.library_version = root.attribute("BTCPP_version");
    QSet<QString> tab_names;

    for (auto element = root.firstChildElement("BehaviorTree"); !element.isNull();
         element = element.nextSiblingElement("BehaviorTree"))
    {
        auto body = element.firstChildElement();
        if (body.isNull() || !body.nextSiblingElement().isNull())
        {
            throw std::runtime_error("Expected exactly one root node in a runtime tree");
        }
        const auto id = element.attribute("ID", "BehaviorTree");
        const auto path = element.attribute("_fullpath");
        const auto blackboard = path.isEmpty() ? id : path;
        QString name = blackboard;
        for (int suffix = 2; tab_names.contains(name); ++suffix)
        {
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
        while (!pending.empty())
        {
            auto [node, parent] = pending.back();
            pending.pop_back();

            QString id = node.tagName();
            if (node.hasAttribute("ID") &&
                BT::convertFromString<NodeType>(id.toStdString()) != NodeType::UNDEFINED)
            {
                id = node.attribute("ID");
            }
            const auto model = models.find(id);
            if (model == models.end() || id == QStringLiteral("Root"))
            {
                throw std::runtime_error(
                    QStringLiteral("Missing runtime node model: %1").arg(id).toStdString());
            }

            AbstractTreeNode entry;
            entry.model = model->second;
            entry.instance_name = node.attribute("name", id);
            const auto attributes = node.attributes();
            for (int i = 0; i < attributes.size(); ++i)
            {
                const auto attribute = attributes.item(i).toAttr();
                const auto key = attribute.name();
                if (key != "name" && key != "_uid" && key != "_fullpath" &&
                    (key != "ID" || id == node.tagName()))
                {
                    entry.ports_mapping.emplace(key, attribute.value());
                }
            }

            auto* added = subtree.tree.addNode(parent, std::move(entry));
            bool valid_uid = false;
            const auto uid = node.attribute("_uid").toUInt(&valid_uid);
            if (!valid_uid || uid > std::numeric_limits<uint16_t>::max() ||
                !result.nodes_by_uid.emplace(uid, RuntimeNodeLocation{name, added->index}).second)
            {
                throw std::runtime_error("A runtime node has a missing, invalid or duplicate UID");
            }
            for (auto child = node.lastChildElement(); !child.isNull();
                 child = child.previousSiblingElement())
            {
                pending.emplace_back(child, added);
            }
        }
    }

    if (result.subtrees.empty())
    {
        throw std::runtime_error("Runtime tree XML contains no BehaviorTree");
    }
    return result;
}

RuntimeTree parseLegacyRuntimeTree(const char* data, size_t size)
{
    if (size >= FLATBUFFERS_MAX_BUFFER_SIZE)
    {
        throw std::runtime_error("Legacy tree exceeds the FlatBuffers size limit");
    }
    flatbuffers::Verifier verifier(reinterpret_cast<const uint8_t*>(data), size);
    if (!Serialization::VerifyBehaviorTreeBuffer(verifier))
    {
        throw std::runtime_error("The legacy tree header failed FlatBuffers verification");
    }

    const auto* serialized = Serialization::GetBehaviorTree(data);
    const auto* nodes = serialized->nodes();
    const auto* models = serialized->node_models();
    if (!nodes || nodes->size() == 0 || !models)
    {
        throw std::runtime_error("The legacy log does not contain a complete tree");
    }

    for (const auto* model : *models)
    {
        if (convert(model->type()) == NodeType::UNDEFINED || !model->ports())
        {
            throw std::runtime_error("The legacy log contains an incomplete node model");
        }
        for (const auto* port : *model->ports())
        {
            if (!port->port_name() || !port->type_info() || !port->description())
            {
                throw std::runtime_error("The legacy log contains an incomplete port model");
            }
        }
    }

    for (const auto* node : *nodes)
    {
        if (!node->children_uid() || !node->port_remaps())
        {
            throw std::runtime_error("The legacy log contains an incomplete node");
        }
        if (static_cast<quint8>(node->status()) > static_cast<quint8>(NodeStatus::FAILURE))
        {
            throw std::runtime_error("The legacy tree contains an unknown node status");
        }
        for (const auto* port : *node->port_remaps())
        {
            if (!port->port_name() || !port->remap())
            {
                throw std::runtime_error("The legacy log contains an incomplete port remapping");
            }
        }
    }

    auto [source, locations] = BuildTreeFromFlatbuffers(serialized);
    if (locations.size() != nodes->size() || locations.find(serialized->root_uid()) == locations.end())
    {
        throw std::runtime_error("The legacy tree has duplicate node IDs or a missing root");
    }

    RuntimeTree result;
    auto& subtree = result.subtrees.emplace_back();
    subtree.name = QStringLiteral("BehaviorTree");
    AbstractTreeNode root;
    root.model = BuiltinNodeModels().at(QStringLiteral("Root"));
    root.instance_name = QStringLiteral("Root");
    auto* synthetic = subtree.tree.addNode(nullptr, std::move(root));

    struct PendingNode
    {
        int uid;
        AbstractTreeNode* parent;
        int depth;
    };
    std::vector<PendingNode> pending{{serialized->root_uid(), synthetic, 1}};
    while (!pending.empty())
    {
        const auto [uid, parent, depth] = pending.back();
        pending.pop_back();
        const auto location = locations.find(uid);
        if (depth > 1024 || location == locations.end() || location->second == 0 ||
            result.nodes_by_uid.find(uid) != result.nodes_by_uid.end())
        {
            throw std::runtime_error("The legacy node hierarchy is invalid");
        }

        auto entry = std::move(*source.node(location->second));
        entry.children_index.clear();
        if (entry.model.registration_ID == QStringLiteral("Root"))
        {
            throw std::runtime_error("The legacy tree uses the editor's reserved Root node");
        }
        const auto* children = nodes->Get(location->second - 1)->children_uid();
        const auto type = entry.model.type;
        const bool leaf = type == NodeType::ACTION || type == NodeType::CONDITION;
        if ((leaf && children->size() != 0) || (type != NodeType::CONTROL && children->size() > 1))
        {
            throw std::runtime_error("A legacy node has too many children for its node type");
        }
        auto* added = subtree.tree.addNode(parent, std::move(entry));
        result.nodes_by_uid.emplace(uid, RuntimeNodeLocation{subtree.name, added->index});
        for (auto it = children->rbegin(); it != children->rend(); ++it)
        {
            pending.push_back({*it, added, depth + 1});
        }
    }
    if (result.nodes_by_uid.size() != nodes->size())
    {
        throw std::runtime_error("The legacy tree contains disconnected nodes");
    }
    return result;
}
