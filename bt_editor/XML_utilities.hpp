#ifndef XMLPARSERS_HPP
#define XMLPARSERS_HPP

#include <QDomDocument>
#include <QMap>
#include <QStringList>
#include "bt_editor_base.h"

#include <nodes/Node>
#include <nodes/NodeData>
#include <nodes/FlowScene>
#include <nodes/DataModelRegistry>


NodeModels ReadTreeNodesModel(const QDomElement& root, const NodeModels& knownModels = {});

void RecursivelyCreateXml(const QtNodes::FlowScene &scene,
                          QDomDocument& doc,
                          QDomElement& parent_element,
                          const QtNodes::Node* node, bool format4,
                          bool explicitTags = false, bool omitEmptyPorts = false);

QMap<QString, QStringList> AnalyzeSubtreeReferences(const QDomDocument& doc);

QString NodeAttributeWarning(const NodeModel& model, const QString& name, const QString& value);
bool IsScriptAttribute(const QString& name);
void VerifyXml4(const QDomDocument& doc, const NodeModels& models, bool allowEditableErrors = false,
                bool validatePorts = true, bool validateHierarchy = true);

NodeModel buildTreeNodeModelFromXML(const QDomElement &node);

QDomElement writePortModel(const QString &port_name, const PortModel &port, QDomDocument &doc);


#endif // XMLPARSERS_HPP
