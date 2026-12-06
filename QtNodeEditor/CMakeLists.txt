set(CPP_SOURCE_FILES
  src/Connection.cpp
  src/ConnectionBlurEffect.cpp
  src/ConnectionGeometry.cpp
  src/ConnectionGraphicsObject.cpp
  src/ConnectionPainter.cpp
  src/ConnectionState.cpp
  src/ConnectionStyle.cpp
  src/DataModelRegistry.cpp
  src/FlowScene.cpp
  src/FlowView.cpp
  src/FlowViewStyle.cpp
  src/Node.cpp
  src/NodeConnectionInteraction.cpp
  src/NodeDataModel.cpp
  src/NodeGeometry.cpp
  src/NodeGraphicsObject.cpp
  src/NodePainter.cpp
  src/NodeState.cpp
  src/NodeStyle.cpp
  src/Properties.cpp
  src/StyleCollection.cpp
)

add_library(QtNodeEditor STATIC
  ${CPP_SOURCE_FILES}
  resources/resources.qrc
  include/nodes/internal/Connection.hpp
  include/nodes/internal/ConnectionGraphicsObject.hpp
  include/nodes/internal/FlowScene.hpp
  include/nodes/internal/FlowView.hpp
  include/nodes/internal/Node.hpp
  include/nodes/internal/NodeDataModel.hpp
  include/nodes/internal/NodeGraphicsObject.hpp
)

target_include_directories(QtNodeEditor
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include/nodes/internal"
)
target_link_libraries(QtNodeEditor PUBLIC
  ${GROOT_QT}::Widgets
  ${GROOT_QT}::Svg
  ${GROOT_QT}::Xml
)
target_compile_definitions(QtNodeEditor PUBLIC NODE_EDITOR_STATIC)
