#include "XML_utilities.hpp"
#include "utils.h"

#include "models/SubtreeNodeModel.hpp"
#include <behaviortree_cpp/basic_types.h>
#include <behaviortree_cpp/xml_parsing.h>
#include <QMessageBox>
#include <QtDebug>
#include <QLineEdit>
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

NodeModels ReadTreeNodesModel(const QDomElement &root)
{
    NodeModels models;
    using QtNodes::DataModelRegistry;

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
                models.emplace(model.registration_ID, std::move(model));
            }
        }
    }

    std::function<void(QDomElement)> recursiveStep;
    recursiveStep = [&](QDomElement node)
    {
        auto model = buildTreeNodeModelFromXML(node);
        if (model.type != NodeType::UNDEFINED && !model.registration_ID.isEmpty())
        {
            auto [entry, inserted] = models.try_emplace(model.registration_ID, model);
            if (!inserted && entry->second.type == model.type)
            {
                entry->second.ports.insert(model.ports.begin(), model.ports.end());
            }
        }

        for( QDomElement child = node.firstChildElement();
             !child.isNull();
             child = child.nextSiblingElement() )
        {
            recursiveStep(child);
        }
    };

    for( QDomElement bt_root = root.firstChildElement("BehaviorTree");
         !bt_root.isNull();
         bt_root = bt_root.nextSiblingElement("BehaviorTree") )
    {
        auto first_child = bt_root.firstChildElement();
        if( first_child.tagName() == "Root")
        {
            first_child = first_child.firstChildElement();
        }
        recursiveStep(first_child);
    }
    return models;
}



void RecursivelyCreateXml(const FlowScene &scene, QDomDocument &doc,
                          QDomElement& parent_element, const Node *node, bool format4)
{

    const QtNodes::NodeDataModel* node_model = node->nodeDataModel();

    const auto* bt_node = dynamic_cast<const BehaviorTreeDataModel*>(node_model);

    QString registration_name = bt_node->registrationName();
    QDomElement element;

    if ((format4 && bt_node->nodeType() != NodeType::SUBTREE) ||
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
        element.setAttribute( port_it.first, port_it.second );
    }

    parent_element.appendChild( element );

    if( !is_subtree_expanded )
    {
        auto node_children = getChildren(scene, *node, true );
        for(const QtNodes::Node* child : node_children)
        {
            RecursivelyCreateXml(scene, doc, element, child, format4);
        }
    }
}

void VerifyXml4(const QDomDocument& doc, const NodeModels& models)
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

    std::map<QString, std::vector<QString>> references;
    const auto root = doc.documentElement();
    for (auto element = root.firstChildElement("BehaviorTree"); !element.isNull();
         element = element.nextSiblingElement("BehaviorTree"))
    {
        const auto id = element.attribute("ID", QStringLiteral("BehaviorTree"));
        auto [tree, inserted] = references.try_emplace(id);
        if (!inserted)
        {
            throw std::runtime_error(QString("Duplicate BehaviorTree ID '%1'").arg(id).toStdString());
        }
        const auto subtrees = element.elementsByTagName("SubTree");
        for (int index = 0; index < subtrees.count(); ++index)
        {
            tree->second.push_back(subtrees.item(index).toElement().attribute("ID"));
        }
    }

    std::set<QString> visiting;
    std::set<QString> visited;
    std::function<void(const QString&)> checkReferences = [&](const QString& id) {
        if (visited.count(id) != 0)
        {
            return;
        }
        if (!visiting.insert(id).second)
        {
            throw std::runtime_error(QString("Cyclic SubTree reference to '%1'").arg(id).toStdString());
        }
        if (visiting.size() > 256)
        {
            throw std::runtime_error("SubTree references exceed the supported nesting depth");
        }
        for (const auto& target : references.at(id))
        {
            if (references.count(target) == 0)
            {
                throw std::runtime_error(QString("Tree '%1' references missing SubTree '%2'")
                                             .arg(id, target).toStdString());
            }
            checkReferences(target);
        }
        visiting.erase(id);
        visited.insert(id);
    };
    for (const auto& [id, targets] : references)
    {
        checkReferences(id);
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
