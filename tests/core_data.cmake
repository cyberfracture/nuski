add_executable(test_core_data "${CMAKE_CURRENT_LIST_DIR}/test_core_data.cpp")
target_link_libraries(test_core_data PRIVATE nuski_core nuski_warnings)
add_test(NAME test_core_data COMMAND test_core_data)

add_executable(test_core_crypto_unicode "${CMAKE_CURRENT_LIST_DIR}/test_core_crypto_unicode.cpp")
target_link_libraries(test_core_crypto_unicode PRIVATE nuski_core nuski_warnings)
add_test(NAME test_core_crypto_unicode COMMAND test_core_crypto_unicode)
