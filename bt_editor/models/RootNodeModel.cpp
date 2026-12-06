#include "RootNodeModel.hpp"

#include <QDebug>
#include <QLineEdit>

RootNodeModel::RootNodeModel() : BehaviorTreeDataModel(NodeModel()) {
  _line_edit_name->setHidden(true);
}

unsigned int RootNodeModel::nPorts(QtNodes::PortType portType) const {
  return (portType == PortType::In) ? 0 : 1;
}

NodeDataModel::ConnectionPolicy RootNodeModel::portOutConnectionPolicy(
    QtNodes::PortIndex) const {
  return ConnectionPolicy::One;
}
