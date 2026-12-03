# Agent Bridge Policy Tests
add_executable(test_agent_bridge_policy)
init_target(test_agent_bridge_policy "(tests)")
target_include_directories(test_agent_bridge_policy PRIVATE ${src_loc})
nice_target_sources(test_agent_bridge_policy ${src_loc}
PRIVATE
    agent_bridge/agent_policy.h
    agent_bridge/agent_policy.cpp
    agent_bridge/agent_settings.h
    agent_bridge/agent_settings.cpp
    tests/agent_bridge/policy_tests.cpp
)
target_link_libraries(test_agent_bridge_policy
PRIVATE
    desktop-app::external_qt
    desktop-app::external_ranges
    desktop-app::lib_base
    desktop-app::lib_crl
    desktop-app::lib_rpl
)
set_target_properties(test_agent_bridge_policy PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Agent Bridge HTTP Tests
add_executable(test_agent_bridge_http)
init_target(test_agent_bridge_http "(tests)")
target_include_directories(test_agent_bridge_http PRIVATE ${src_loc})
nice_target_sources(test_agent_bridge_http ${src_loc}
PRIVATE
    agent_bridge/agent_policy.h
    agent_bridge/agent_policy.cpp
    agent_bridge/agent_server.h
    agent_bridge/agent_server.cpp
    agent_bridge/agent_settings.h
    agent_bridge/agent_settings.cpp
    tests/agent_bridge/http_server_tests.cpp
)
target_link_libraries(test_agent_bridge_http
PRIVATE
    desktop-app::external_qt
    desktop-app::external_ranges
    desktop-app::lib_base
    desktop-app::lib_crl
    desktop-app::lib_rpl
)
set_target_properties(test_agent_bridge_http PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Agent Bridge Operation Tests
add_executable(test_agent_bridge_operations)
init_target(test_agent_bridge_operations "(tests)")
target_include_directories(test_agent_bridge_operations PRIVATE ${src_loc})
nice_target_sources(test_agent_bridge_operations ${src_loc}
PRIVATE
    agent_bridge/agent_operations.h
    agent_bridge/agent_operations.cpp
    agent_bridge/agent_policy.h
    agent_bridge/agent_policy.cpp
    agent_bridge/agent_server.h
    agent_bridge/agent_server.cpp
    agent_bridge/agent_settings.h
    agent_bridge/agent_settings.cpp
    tests/agent_bridge/operation_tests.cpp
)
target_link_libraries(test_agent_bridge_operations
PRIVATE
    desktop-app::external_qt
    desktop-app::external_ranges
    desktop-app::lib_base
    desktop-app::lib_crl
    desktop-app::lib_rpl
)
set_target_properties(test_agent_bridge_operations PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Agent Bridge History Tests
add_executable(test_agent_bridge_history)
init_target(test_agent_bridge_history "(tests)")
target_include_directories(test_agent_bridge_history PRIVATE ${src_loc})
nice_target_sources(test_agent_bridge_history ${src_loc}
PRIVATE
    agent_bridge/agent_operations.h
    agent_bridge/agent_operations.cpp
    agent_bridge/agent_policy.h
    agent_bridge/agent_policy.cpp
    agent_bridge/agent_serialization.h
    agent_bridge/agent_serialization.cpp
    agent_bridge/agent_settings.h
    agent_bridge/agent_settings.cpp
    tests/agent_bridge/history_tests.cpp
)
target_link_libraries(test_agent_bridge_history
PRIVATE
    desktop-app::external_qt
    desktop-app::external_ranges
    desktop-app::lib_base
    desktop-app::lib_crl
    desktop-app::lib_rpl
)
set_target_properties(test_agent_bridge_history PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Agent Bridge File Policy Tests
add_executable(test_agent_bridge_file_policy)
init_target(test_agent_bridge_file_policy "(tests)")
target_include_directories(test_agent_bridge_file_policy PRIVATE ${src_loc})
nice_target_sources(test_agent_bridge_file_policy ${src_loc}
PRIVATE
    agent_bridge/agent_policy.h
    agent_bridge/agent_policy.cpp
    agent_bridge/agent_settings.h
    agent_bridge/agent_settings.cpp
    storage/storage_agent_files.h
    storage/storage_agent_files.cpp
    tests/agent_bridge/file_policy_tests.cpp
)
target_link_libraries(test_agent_bridge_file_policy
PRIVATE
    desktop-app::external_qt
    desktop-app::external_ranges
    desktop-app::lib_base
    desktop-app::lib_crl
    desktop-app::lib_rpl
)
set_target_properties(test_agent_bridge_file_policy PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Agent Bridge Download Tests
add_executable(test_agent_bridge_downloads)
init_target(test_agent_bridge_downloads "(tests)")
target_include_directories(test_agent_bridge_downloads PRIVATE ${src_loc})
nice_target_sources(test_agent_bridge_downloads ${src_loc}
PRIVATE
    agent_bridge/agent_files.h
    agent_bridge/agent_files.cpp
    agent_bridge/agent_operations.h
    agent_bridge/agent_operations.cpp
    agent_bridge/agent_policy.h
    agent_bridge/agent_policy.cpp
    agent_bridge/agent_settings.h
    agent_bridge/agent_settings.cpp
    storage/storage_agent_files.h
    storage/storage_agent_files.cpp
    tests/agent_bridge/download_tests.cpp
)
target_link_libraries(test_agent_bridge_downloads
PRIVATE
    desktop-app::external_qt
    desktop-app::external_ranges
    desktop-app::lib_base
    desktop-app::lib_crl
    desktop-app::lib_rpl
)
set_target_properties(test_agent_bridge_downloads PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Agent Bridge Journal Tests
add_executable(test_agent_bridge_journal)
init_target(test_agent_bridge_journal "(tests)")
target_include_directories(test_agent_bridge_journal PRIVATE ${src_loc})
nice_target_sources(test_agent_bridge_journal ${src_loc}
PRIVATE
    agent_bridge/agent_operation_journal.h
    agent_bridge/agent_operation_journal.cpp
    agent_bridge/agent_operations.h
    agent_bridge/agent_operations.cpp
    agent_bridge/agent_policy.h
    agent_bridge/agent_policy.cpp
    agent_bridge/agent_settings.h
    agent_bridge/agent_settings.cpp
    tests/agent_bridge/journal_tests.cpp
)
target_link_libraries(test_agent_bridge_journal
PRIVATE
    desktop-app::external_qt
    desktop-app::external_ranges
    desktop-app::lib_base
    desktop-app::lib_crl
    desktop-app::lib_rpl
)
set_target_properties(test_agent_bridge_journal PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Agent Bridge Send File Tests
add_executable(test_agent_bridge_send_file)
init_target(test_agent_bridge_send_file "(tests)")
target_include_directories(test_agent_bridge_send_file PRIVATE ${src_loc})
nice_target_sources(test_agent_bridge_send_file ${src_loc}
PRIVATE
    agent_bridge/agent_files.h
    agent_bridge/agent_files.cpp
    agent_bridge/agent_operation_journal.h
    agent_bridge/agent_operation_journal.cpp
    agent_bridge/agent_operations.h
    agent_bridge/agent_operations.cpp
    agent_bridge/agent_policy.h
    agent_bridge/agent_policy.cpp
    agent_bridge/agent_settings.h
    agent_bridge/agent_settings.cpp
    storage/storage_agent_files.h
    storage/storage_agent_files.cpp
    tests/agent_bridge/send_file_tests.cpp
)
target_link_libraries(test_agent_bridge_send_file
PRIVATE
    desktop-app::external_qt
    desktop-app::external_ranges
    desktop-app::lib_base
    desktop-app::lib_crl
    desktop-app::lib_rpl
)
set_target_properties(test_agent_bridge_send_file PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Combined target for convenience
add_custom_target(agent_bridge_tests)
add_dependencies(agent_bridge_tests
    test_agent_bridge_policy
    test_agent_bridge_http
    test_agent_bridge_operations
    test_agent_bridge_history
    test_agent_bridge_file_policy
    test_agent_bridge_downloads
    test_agent_bridge_journal
    test_agent_bridge_send_file
)
