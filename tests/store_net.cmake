add_executable(test_store_net tests/test_store_net.cpp)
target_link_libraries(test_store_net PRIVATE nuski_store nuski_net nuski_warnings)
add_test(NAME test_store_net COMMAND test_store_net)

add_executable(test_os_edge_cases_core tests/test_os_edge_cases_core.cpp)
target_link_libraries(test_os_edge_cases_core PRIVATE Nuski::store Nuski::net Nuski::core nuski_warnings)
add_test(NAME test_os_edge_cases_core COMMAND test_os_edge_cases_core)
