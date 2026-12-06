find_package(${GROOT_QT} REQUIRED COMPONENTS Test)

foreach(test_name IN ITEMS editor_test replay_test btcpp4_test workspace_test)
    add_executable(${test_name}
        ${test_name}.cpp groot_test_base.cpp
        ${GROOT_APP_RESOURCES} ../test_data/test_files.qrc)
    target_link_libraries(${test_name} PRIVATE ${GROOT_QT}::Test behavior_tree_editor)
    add_test(NAME ${test_name} COMMAND ${test_name})
    set_tests_properties(${test_name} PROPERTIES TIMEOUT 60)
endforeach()

if(GROOT_ENABLE_MONITOR)
    add_executable(monitor_test monitor_test.cpp ${GROOT_APP_RESOURCES})
    target_link_libraries(monitor_test PRIVATE ${GROOT_QT}::Test behavior_tree_editor)
    add_test(NAME monitor_test COMMAND monitor_test)
    set_tests_properties(monitor_test PROPERTIES TIMEOUT 60)
endif()
