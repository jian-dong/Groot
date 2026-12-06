find_package(Qt6 REQUIRED COMPONENTS Test)

set(googletest_source "${PROJECT_SOURCE_DIR}/depend/googletest")
if(NOT EXISTS "${googletest_source}/CMakeLists.txt")
    message(FATAL_ERROR "Initialize GoogleTest with git submodule update --init depend/googletest.")
endif()
set(BUILD_GMOCK OFF)
set(INSTALL_GTEST OFF)
add_subdirectory("${googletest_source}" googletest EXCLUDE_FROM_ALL)

add_executable(workbench_tests
    test_main.cpp groot_test_base.cpp
    editor_test.cpp replay_test.cpp replay_timeline_test.cpp
    btcpp4_test.cpp btlog_codec_test.cpp workspace_test.cpp
    ${GROOT_APP_RESOURCES} ../test_data/test_files.qrc)
target_link_libraries(workbench_tests PRIVATE GTest::gtest Qt6::Test behavior_tree_editor)
if(GROOT_ENABLE_MONITOR)
    target_sources(workbench_tests PRIVATE monitor_session_test.cpp monitor_test.cpp)
endif()
