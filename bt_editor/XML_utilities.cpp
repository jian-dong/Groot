#include "XML_utilities.hpp"
#include "utils.h"

#include "models/SubtreeNodeModel.hpp"
#include <behaviortree_cpp/basic_types.h>
#include <behaviortree_cpp/scripting/script_parser.hpp>
#include <behaviortree_cpp/xml_parsing.h>
#include <QMessageBox>
#include <QtDebug>
#include <QLineEdit>
#include <QSet>
#include <algorithm>
#include <unordered_map>

using namespace QtNodes;

NodeModel buildTreeNodeModelFromXML(const QDomElement& node)
{
    PortModels ports_list;

    QString tag_name = node.tagName();
    QString ID = tag_name;
    if(  node.hasAttribute("ID") )
    {
        ID = QString(node.attribute("ID"));
    }

    const auto node_type = BT::convertFromString<BT::NodeType>(tag_name.toStdString());

    if( node_type == BT::NodeType::UNDEFINED )
    {
        return {};
    }

    // this make sense for ports inside the <BehaviorTree> tag
    QDomNamedNodeMap attributes = node.attributes ();
    for (int i=0; i< attributes.size(); i++ )
    {
        QDomAttr attr = attributes.item(i).toAttr();

        QString attr_name( attr.name() );
        if (node.parentNode().nodeName() != "TreeNodesModel" && BT::IsAllowedPortName(attr_name.toStdString()))
        {
            PortModel port_model;
            port_model.direction = PortDirection::INOUT;
            ports_list.insert( { attr_name, std::move(port_model)} );
        }
    }
    // this is used for ports inside the <TreeNodesModel> tag
    const std::vector<std::pair<QString, PortDirection>> portsTypes = {
        {"input_port", PortDirection::INPUT},
        {"output_port", PortDirection::OUTPUT},
        {"inout_port", PortDirection::INOUT}};

    for(const auto& it: portsTypes)
    {
        for( QDomElement port_element = node.firstChildElement( it.first );
             !port_element.isNull();
             port_element = port_element.nextSiblingElement( it.first ) )
        {
            PortModel port_model;
            port_model.direction = it.second;
            port_model.description = port_element.text();

            if( port_element.hasAttribute("type") )
            {
                port_model.type_name = port_element.attribute("type");
            }
            if( port_element.hasAttribute("default") )
            {
                port_model.default_value = port_element.attribute("default");
            }

            if( port_element.hasAttribute("name") )
            {
                auto attr_name = port_element.attribute("name");
                ports_list.insert( { attr_name, std::move(port_model)} );
            }
        }
    }

    return { node_type, ID, ports_list };
}

//------------------------------------------------------------------

NodeModels ReadTreeNodesModel(const QDomElement& root, const NodeModels& knownModels)
{
    NodeModels models;
    std::set<QString> declared_models;
    const bool format4 = root.attribute("BTCPP_format") == "4";

    auto model_root = root.firstChildElement("TreeNodesModel");

    if( !model_root.isNull() )
    {
        for( QDomElement node = model_root.firstChildElement();
             !node.isNull();
             node = node.nextSiblingElement() )
        {
            auto model = buildTreeNodeModelFromXML(node);
            if (model.type != NodeType::UNDEFINED && !model.registration_ID.isEmpty())
            {
                declared_models.insert(model.registration_ID);
                models.emplace(model.registration_ID, std::move(model));
            }
        }
    }

    std::vector<QDomElement> pending;
    for (auto tree = root.lastChildElement("BehaviorTree"); !tree.isNull();
         tree = tree.previousSiblingElement("BehaviorTree"))
    {
        auto node = tree.firstChildElement();
        if (node.tagName() == "Root")
        {
            node = node.firstChildElement();
        }
        if (!node.isNull())
        {
            pending.push_back(node);
        }
    }
    while (!pending.empty())
    {
        const auto node = pending.back();
        pending.pop_back();
        for (auto child = node.lastChildElement(); !child.isNull(); child = child.previousSiblingElement())
        {
            pending.push_back(child);
        }
        auto model = buildTreeNodeModelFromXML(node);
        if (model.type == NodeType::UNDEFINED)
        {
            if (const auto known = knownModels.find(node.tagName()); known != knownModels.end())
            {
                models.try_emplace(known->first, known->second);
            }
            continue;
        }
        if (model.registration_ID.isEmpty())
        {
            continue;
        }
        const bool subtree4 = format4 && model.type == NodeType::SUBTREE;
        const auto known = knownModels.find(model.registration_ID);
        if (format4 && !subtree4 && known != knownModels.end())
        {
            models.try_emplace(known->first, known->second);
            continue;
        }
        if (subtree4)
        {
            for (auto& [name, port] : model.ports)
            {
                port.inferred_subtree_remapping = true;
            }
            if (declared_models.count(model.registration_ID) == 0 && known != knownModels.end() &&
                known->second.type == NodeType::SUBTREE)
            {
                for (const auto& [name, port] : known->second.ports)
                {
                    if (!port.inferred_subtree_remapping)
                    {
                        model.ports.insert_or_assign(name, port);
                    }
                }
            }
        }
        auto [entry, inserted] = models.try_emplace(model.registration_ID, model);
        if (!inserted && entry->second.type == model.type &&
            (!format4 || subtree4 || declared_models.count(model.registration_ID) == 0))
        {
            entry->second.ports.insert(model.ports.begin(), model.ports.end());
        }
    }
    return models;
}



void RecursivelyCreateXml(const FlowScene &scene, QDomDocument &doc,
                          QDomElement& parent_element, const Node *node, bool format4,
                          bool explicitTags, bool omitEmptyPorts)
{

    const QtNodes::NodeDataModel* node_model = node->nodeDataModel();

    const auto* bt_node = dynamic_cast<const BehaviorTreeDataModel*>(node_model);

    QString registration_name = bt_node->registrationName();
    QDomElement element;

    if ((format4 && !explicitTags && bt_node->nodeType() != NodeType::SUBTREE) ||
        BuiltinNodeModels().count(registration_name) != 0)
    {
        element = doc.createElement( registration_name.toStdString().c_str() );
    }
    else{
        element = doc.createElement( QString::fromStdString(toStr(bt_node->nodeType())) );
        element.setAttribute("ID", registration_name.toStdString().c_str() );
    }


    bool is_subtree_expanded = false;
    if( auto subtree = dynamic_cast<const SubtreeNodeModel*>(node_model)  )
    {
        is_subtree_expanded = subtree->expanded();
    }

    if( bt_node->instanceName() != registration_name )
    {
        element.setAttribute("name", bt_node->instanceName().toStdString().c_str() );
    }

    auto port_mapping = bt_node->getCurrentPortMapping(format4);
    for(const auto& port_it: port_mapping)
    {
        if (!omitEmptyPorts || !port_it.second.isEmpty() || port_it.first.startsWith('_'))
        {
            element.setAttribute(port_it.first, port_it.second);
        }
    }

    parent_element.appendChild( element );

    if( !is_subtree_expanded )
    {
        auto node_children = getChildren(scene, *node, true );
        for(const QtNodes::Node* child : node_children)
        {
            RecursivelyCreateXml(scene, doc, element, child, format4, explicitTags, omitEmptyPorts);
        }
    }
}

QMap<QString, QStringList> AnalyzeSubtreeReferences(const QDomDocument& doc)
{
    QMap<QString, QStringList> references;
    QMap<QString, QStringList> issues;
    const auto root = doc.documentElement();
    for (auto element = root.firstChildElement("BehaviorTree"); !element.isNull();
         element = element.nextSiblingElement("BehaviorTree"))
    {
        const auto id = element.attribute("ID", QStringLiteral("BehaviorTree"));
        if (references.contains(id))
        {
            issues[id].append(QObject::tr("Duplicate BehaviorTree ID '%1'.").arg(id));
        }
        auto& children = references[id];
        QSet<QString> seen(children.cbegin(), children.cend());
        const auto subtrees = element.elementsByTagName("SubTree");
        for (int index = 0; index < subtrees.count(); ++index)
        {
            const auto target = subtrees.item(index).toElement().attribute("ID");
            if (!seen.contains(target))
            {
                seen.insert(target);
                children.append(target);
            }
        }
    }

    QMap<QString, QStringList> parents;
    for (auto tree = references.cbegin(); tree != references.cend(); ++tree)
    {
        for (const auto& target : tree.value())
        {
            if (target == tree.key())
            {
                issues[tree.key()].append(QObject::tr("Tree '%1' references itself.").arg(target));
            }
            else if (!references.contains(target))
            {
                issues[tree.key()].append(QObject::tr("Tree '%1' references missing SubTree '%2'.")
                                              .arg(tree.key(), target));
            }
            else
            {
                parents[target].append(tree.key());
            }
        }
    }

    // Collect postorder first, then traverse the reverse graph. Each component
    // with more than one member is a cycle, even with multiple branches.
    struct Visit
    {
        QString id;
        qsizetype next = 0;
    };
    QSet<QString> visited;
    QStringList finished;
    for (auto tree = references.cbegin(); tree != references.cend(); ++tree)
    {
        if (visited.contains(tree.key()))
        {
            continue;
        }
        std::vector<Visit> stack{{tree.key()}};
        visited.insert(tree.key());
        while (!stack.empty())
        {
            auto& current = stack.back();
            const auto& targets = references.constFind(current.id).value();
            if (current.next == targets.size())
            {
                finished.append(current.id);
                stack.pop_back();
                continue;
            }
            const auto& target = targets[current.next++];
            if (references.contains(target) && !visited.contains(target))
            {
                visited.insert(target);
                stack.push_back({target});
            }
        }
    }

    visited.clear();
    for (auto tree = finished.crbegin(); tree != finished.crend(); ++tree)
    {
        if (visited.contains(*tree))
        {
            continue;
        }
        QStringList component;
        QStringList pending{*tree};
        visited.insert(*tree);
        while (!pending.empty())
        {
            const auto id = pending.takeLast();
            component.append(id);
            const auto incoming = parents.constFind(id);
            if (incoming == parents.cend())
            {
                continue;
            }
            for (const auto& parent : incoming.value())
            {
                if (!visited.contains(parent))
                {
                    visited.insert(parent);
                    pending.append(parent);
                }
            }
        }
        if (component.size() > 1)
        {
            component.sort();
            const auto message = QObject::tr("Cyclic SubTree dependencies involve %1.")
                                     .arg(component.join(QStringLiteral(", ")));
            for (const auto& id : component)
            {
                issues[id].append(message);
            }
        }
    }
    if (issues.empty())
    {
        QMap<QString, int> depths;
        for (const auto& tree : finished)
        {
            int depth = 1;
            for (const auto& target : references.constFind(tree).value())
            {
                depth = std::max(depth, 1 + depths.value(target));
            }
            depths.insert(tree, depth);
            if (depth > 256)
            {
                issues[tree].append(QObject::tr("SubTree nesting from '%1' exceeds 256 levels.").arg(tree));
            }
        }
    }
    return issues;
}

bool IsScriptAttribute(const QString& name)
{
    const auto key = name.toStdString();
    return std::find(BT::PreCondNames.begin(), BT::PreCondNames.end(), key) != BT::PreCondNames.end() ||
           std::find(BT::PostCondNames.begin(), BT::PostCondNames.end(), key) != BT::PostCondNames.end();
}

QString NodeAttributeWarning(const NodeModel& model, const QString& name, const QString& value)
{
    const auto key = name.toStdString();
    if (IsScriptAttribute(name))
    {
        const auto result = BT::ValidateScript(value.toStdString());
        if (!result)
        {
            return QObject::tr("Invalid %1 script. %2").arg(name, QString::fromStdString(result.error()));
        }
    }
    else if (!BT::IsReservedAttribute(key))
    {
        const auto declared = model.ports.count(name) != 0;
        const bool valid_name = BT::IsAllowedPortName(key);
        if (declared && !valid_name && name != "__shared_blackboard")
        {
            return QObject::tr("Port '%1' must start with a letter and use a valid port name.").arg(name);
        }
        if (valid_name && !declared && model.type != NodeType::SUBTREE)
        {
            return QObject::tr("Node type '%1' has no port named '%2'.").arg(model.registration_ID, name);
        }
    }
    return {};
}

void VerifyXml4(const QDomDocument& doc, const NodeModels& models, bool allowEditableErrors,
                bool validatePorts, bool validateHierarchy)
{
    std::unordered_map<std::string, BT::NodeType> registered_nodes;
    for (const auto& [name, model] : models)
    {
        // A subtree ID names a tree, not a registered node type.
        if (model.type != NodeType::SUBTREE && LegacyBuiltinNodeModels().count(name) == 0)
        {
            registered_nodes.emplace(name.toStdString(), model.type);
        }
    }
    BT::VerifyXML(doc.toString().toStdString(), registered_nodes);
    if (allowEditableErrors)
    {
        return;
    }
    if (validateHierarchy)
    {
        const auto issues = AnalyzeSubtreeReferences(doc);
        if (!issues.empty())
        {
            throw std::runtime_error(issues.first().front().toStdString());
        }
    }
    const auto root = doc.documentElement();
    for (auto tree = root.firstChildElement("BehaviorTree"); !tree.isNull();
         tree = tree.nextSiblingElement("BehaviorTree"))
    {
        std::vector<QDomElement> pending{tree.firstChildElement()};
        while (!pending.empty())
        {
            const auto node = pending.back();
            pending.pop_back();
            const auto tag = node.tagName();
            const auto id = BT::convertFromString<NodeType>(tag.toStdString()) == NodeType::UNDEFINED
                                ? tag : node.attribute("ID", tag);
            if (auto model = models.find(id); model != models.end())
            {
                const auto attributes = node.attributes();
                for (int i = 0; i < attributes.size(); ++i)
                {
                    const auto attribute = attributes.item(i).toAttr();
                    if (!validatePorts && !IsScriptAttribute(attribute.name()))
                    {
                        continue;
                    }
                    const auto warning = NodeAttributeWarning(model->second, attribute.name(), attribute.value());
                    if (!warning.isEmpty())
                    {
                        throw std::runtime_error(QObject::tr("Tree '%1'. %2")
                                                     .arg(tree.attribute("ID"), warning).toStdString());
                    }
                }
            }
            for (auto child = node.lastChildElement(); !child.isNull(); child = child.previousSiblingElement())
            {
                pending.push_back(child);
            }
        }
    }
}

QDomElement writePortModel(const QString& port_name, const PortModel& port, QDomDocument& doc)
{
  QDomElement port_element;
  switch (port.direction)
  {
    case PortDirection::INPUT:
      port_element = doc.createElement("input_port");
      break;
    case PortDirection::OUTPUT:
      port_element = doc.createElement("output_port");
      break;
    case PortDirection::INOUT:
      port_element = doc.createElement("inout_port");
      break;
  }

  port_element.setAttribute("name", port_name);
  if (port.type_name.isEmpty() == false)
  {
    port_element.setAttribute("type", port.type_name);
  }
  if (port.default_value.isEmpty() == false)
  {
    port_element.setAttribute("default", port.default_value);
  }

  if (!port.description.isEmpty())
  {
    QDomText description = doc.createTextNode(port.description);
    port_element.appendChild(description);
  }
  return port_element;
}
