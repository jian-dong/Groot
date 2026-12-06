#ifndef XMLPARSERS_HPP
#define XMLPARSERS_HPP

#include <QDomDocument>
#include "bt_editor_base.h"

#include <nodes/Node>
#include <nodes/NodeData>
#include <nodes/FlowScene>
#include <nodes/DataModelRegistry>


NodeModels ReadTreeNodesModel(const QDomElement& root);

void RecursivelyCreateXml(const QtNodes::FlowScene &scene,
                          QDomDocument& doc,
                          QDomElement& parent_element,
                          const QtNodes::Node* node, bool format4);

void VerifyXml4(const QDomDocument& doc, const NodeModels& models);

NodeModel buildTreeNodeModelFromXML(const QDomElement &node);

QDomElement writePortModel(const QString &port_name, const PortModel &port, QDomDocument &doc);


#endif // XMLPARSERS_HPP
