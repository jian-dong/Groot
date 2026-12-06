cmake_minimum_required(VERSION 3.20)
project(BehaviorTreeWorkbench VERSION 0.1.0 LANGUAGES CXX)

include(CTest)
include(GNUInstallDirs)
include(FetchContent)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

set(GROOT_QT_MAJOR 5 CACHE STRING "Qt major version to build with (5 or 6)")
set_property(CACHE GROOT_QT_MAJOR PROPERTY STRINGS 5 6)
if(NOT GROOT_QT_MAJOR MATCHES "^[56]$")
    message(FATAL_ERROR "GROOT_QT_MAJOR must be 5 or 6")
endif()
set(GROOT_QT Qt${GROOT_QT_MAJOR})
find_package(${GROOT_QT} REQUIRED COMPONENTS Widgets Xml Svg Concurrent)
find_package(SQLite3 REQUIRED)

option(GROOT_ENABLE_MONITOR "Build the ZeroMQ monitor" ON)
if(GROOT_ENABLE_MONITOR)
    find_package(cppzmq REQUIRED)
endif()

set(GROOT_BTCPP_SOURCE_DIR "" CACHE PATH "Path to a BehaviorTree.CPP 4.x source checkout")
function(add_behavior_tree_dependency)
    set(BUILD_TESTING OFF)
    set(BTCPP_BUILD_TOOLS OFF)
    set(BTCPP_EXAMPLES OFF)
    set(BTCPP_SHARED_LIBS OFF)
    set(BTCPP_GROOT_INTERFACE ${GROOT_ENABLE_MONITOR})
    set(BTCPP_SQLITE_LOGGING ON)
    set(USE_V3_COMPATIBLE_NAMES ON)
    set(USE_VENDORED_CPPZMQ OFF)
    set(CMAKE_AUTOMOC OFF)
    set(CMAKE_AUTOUIC OFF)
    set(CMAKE_AUTORCC OFF)

    if(GROOT_BTCPP_SOURCE_DIR)
        set(source_dir "${GROOT_BTCPP_SOURCE_DIR}")
    else()
        FetchContent_Declare(btcpp
            GIT_REPOSITORY https://github.com/BehaviorTree/BehaviorTree.CPP.git
            GIT_TAG 365b2e499d34ba1220588188a7aa045158909b0f
            SOURCE_SUBDIR _groot_handles_add_subdirectory)
        FetchContent_MakeAvailable(btcpp)
        set(source_dir "${btcpp_SOURCE_DIR}")
    endif()
    add_subdirectory("${source_dir}" "${CMAKE_BINARY_DIR}/btcpp" EXCLUDE_FROM_ALL)
    set(workbench_btcpp_source "${source_dir}" PARENT_SCOPE)
endfunction()
add_behavior_tree_dependency()

# The v3 headers are only used to read the legacy FlatBuffers wire format.
# The executable and its tests link to a single BehaviorTree.CPP library (4.x).
set(legacy_btcpp_include "${CMAKE_CURRENT_SOURCE_DIR}/depend/BehaviorTree.CPP/include")
if(NOT EXISTS "${legacy_btcpp_include}/behaviortree_cpp_v3/flatbuffers/BT_logger_generated.h")
    message(FATAL_ERROR "Initialize the legacy schema submodule with git submodule update --init.")
endif()

add_subdirectory(QtNodeEditor)

add_library(behavior_tree_editor STATIC
    bt_editor/models/BehaviorTreeNodeModel.cpp
    bt_editor/models/SubtreeNodeModel.cpp
    bt_editor/mainwindow.cpp
    bt_editor/mainwindow_workspace.cpp
    bt_editor/tree_project.cpp
    bt_editor/editor_flowscene.cpp
    bt_editor/utils.cpp
    bt_editor/bt_editor_base.cpp
    bt_editor/runtime_tree.cpp
    bt_editor/replay_log.cpp
    bt_editor/graphic_container.cpp
    bt_editor/startup_dialog.cpp
    bt_editor/sidepanel_editor.cpp
    bt_editor/sidepanel_replay.cpp
    bt_editor/custom_node_dialog.cpp
    bt_editor/XML_utilities.cpp
)
target_include_directories(behavior_tree_editor PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(behavior_tree_editor SYSTEM PUBLIC "${legacy_btcpp_include}")
target_link_libraries(behavior_tree_editor PUBLIC QtNodeEditor BT::behaviortree_cpp)
target_link_libraries(behavior_tree_editor PRIVATE SQLite::SQLite3 ${GROOT_QT}::Concurrent)
if(GROOT_ENABLE_MONITOR)
    target_sources(behavior_tree_editor PRIVATE bt_editor/sidepanel_monitor.cpp)
    target_compile_definitions(behavior_tree_editor PUBLIC ZMQ_FOUND)
    target_link_libraries(behavior_tree_editor PUBLIC cppzmq)
endif()

set(GROOT_APP_RESOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/bt_editor/resources/icons.qrc"
    "${CMAKE_CURRENT_SOURCE_DIR}/bt_editor/resources/style.qrc"
)
add_executable(Groot bt_editor/main.cpp ${GROOT_APP_RESOURCES} test_data/test_files.qrc)
set_target_properties(Groot PROPERTIES OUTPUT_NAME bt-workbench)
target_compile_definitions(Groot PRIVATE WORKBENCH_VERSION="${PROJECT_VERSION}")
target_link_libraries(Groot PRIVATE behavior_tree_editor)

if(BUILD_TESTING)
    add_subdirectory(test)
endif()

install(TARGETS Groot RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES bt-workbench.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES bt_editor/resources/svg/workbench.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
    RENAME bt-workbench.svg)
install(FILES QtNodeEditor/LICENSE DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses
    RENAME QtNodeEditor-BSD-3-Clause.txt)
install(FILES "${legacy_btcpp_include}/behaviortree_cpp_v3/flatbuffers/LICENSE.txt"
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME FlatBuffers-Apache-2.0.txt)
install(FILES LICENSE README.md ARCHITECTURE.md ROADMAP.md THIRD_PARTY_NOTICES.md
    DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(DIRECTORY docs/ DESTINATION ${CMAKE_INSTALL_DOCDIR}/docs
    FILES_MATCHING PATTERN "*.md")
install(FILES depend/BehaviorTree.CPP/LICENSE
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME BehaviorTree.CPP-v3-MIT.txt)
install(FILES "${workbench_btcpp_source}/LICENSE"
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME BehaviorTree.CPP-MIT.txt)
install(FILES "${workbench_btcpp_source}/3rdparty/tinyxml2/LICENSE.txt"
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME TinyXML2-zlib.txt OPTIONAL)
install(FILES "${workbench_btcpp_source}/3rdparty/minitrace/LICENSE"
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME minitrace-MIT.txt OPTIONAL)
install(FILES "${workbench_btcpp_source}/3rdparty/minicoro/LICENSE"
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME minicoro-MIT.txt OPTIONAL)
if(GROOT_ENABLE_MONITOR)
    install(FILES "${workbench_btcpp_source}/3rdparty/cppzmq/LICENSE"
        DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME cppzmq-MIT.txt OPTIONAL)
endif()

set(CPACK_GENERATOR TGZ)
set(CPACK_PACKAGE_NAME bt-workbench)
set(CPACK_PACKAGE_FILE_NAME "${CPACK_PACKAGE_NAME}-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_PACKAGE_CHECKSUM SHA256)
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
include(CPack)
