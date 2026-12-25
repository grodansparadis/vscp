cmake_minimum_required(VERSION 3.16)

# Combined test project for VSCP common library unit tests.
#
# Primary build entry point (used by CI):
#   cd tests && cmake -B build && cmake --build build
#
# The vscp_common and vscp_util library targets are required. When this
# CMakeLists is processed without a parent that already defines them,
# the parent VSCP root CMakeLists is added as a subdirectory automatically.
project(vscp_common_tests LANGUAGES CXX C)

set(CMAKE_INCLUDE_CURRENT_DIR ON)

# specify the C++ standard
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)

message(STATUS "Building VSCP common unit tests")
find_package(Python3 COMPONENTS Interpreter REQUIRED)

# Bootstrap: build the VSCP library targets when not provided by a parent
if(NOT TARGET vscp_common)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/.. ${CMAKE_CURRENT_BINARY_DIR}/vscp)
endif()

# Add subdirectories for individual tests
add_subdirectory(guid)
add_subdirectory(can4vscp-serial)
add_subdirectory(vscpdatetime)
add_subdirectory(vscphelper)
add_subdirectory(vscpunits)
add_subdirectory(logging)
add_subdirectory(mdfparser)
add_subdirectory(tcpiptls)
add_subdirectory(tables-remote-class)
add_subdirectory(register-level2)
add_subdirectory(bootdevice-vscp)
add_subdirectory(vscp-client-base)
add_subdirectory(vscp-client-canal)
add_subdirectory(vscp-client-level2)
add_subdirectory(vscp-client-mqtt)
add_subdirectory(vscp-client-multicast)
add_subdirectory(vscp-client-tcp)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_subdirectory(vscp-client-socketcan)
endif()
add_subdirectory(vscp-client-udp)
add_subdirectory(vscp-client-ws1)
add_subdirectory(vscp-client-ws2)

include(FetchContent)
set(_vscp_fetch_test_args "-DVSCP_SOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..")
foreach(_vscp_dependency nlohmann_json spdlog mustache maddy)
    FetchContent_GetProperties(vscp_${_vscp_dependency} SOURCE_DIR _vscp_source_dir)
    string(TOUPPER "${_vscp_dependency}" _vscp_dependency_upper)
    list(APPEND _vscp_fetch_test_args
        "-DVSCP_TEST_${_vscp_dependency_upper}_SOURCE_DIR=${_vscp_source_dir}")
endforeach()
add_custom_target(test_fetchcontent
    COMMAND ${CMAKE_COMMAND}
        -S ${CMAKE_CURRENT_SOURCE_DIR}/fetchcontent
        -B ${CMAKE_CURRENT_BINARY_DIR}/fetchcontent-validation
        ${_vscp_fetch_test_args}
    COMMENT "Checking FetchContent integration"
    VERBATIM)

# Custom target to run all tests
# Note: mdfparser must run from its source directory for relative file paths

# Build the list of test commands and dependencies
set(TEST_COMMANDS
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/guid/unittest_guid
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/can4vscp-serial/unittest_can4vscp_serial
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vscpdatetime/unittest_datetime
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vscphelper/unittest_vscphelper
    COMMAND $<TARGET_FILE:unittest_core_logging>
    COMMAND $<TARGET_FILE:logging_core_c_host>
    COMMAND $<TARGET_FILE:unittest_util_logging>
    COMMAND $<TARGET_FILE:logging_header_standalone>
    COMMAND ${CMAKE_COMMAND} -E chdir ${CMAKE_CURRENT_SOURCE_DIR}/mdfparser ${CMAKE_CURRENT_BINARY_DIR}/mdfparser/unittest_mdfparser
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/tcpiptls/unittest_tcpiptls
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tcpiptls/run_transport_tests.py
            $<TARGET_FILE:unittest_tcp_transport>
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/register-level2/unittest_register_level2
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/bootdevice-vscp/unittest_bootdevice_vscp
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vscp-client-base/unittest_vscp_client_base
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vscp-client-canal/unittest_vscp_client_canal
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vscp-client-level2/unittest_vscp_client_level2
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vscp-client-mqtt/unittest_vscp_client_mqtt
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vscp-client-multicast/unittest_vscp_client_multicast
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vscp-client-tcp/unittest_vscp_client_tcp
)
set(TEST_DEPENDS
    test_fetchcontent check_tables_remote_class unittest_guid unittest_can4vscp_serial unittest_datetime unittest_vscphelper unittest_mdfparser
    unittest_core_logging logging_core_c_host unittest_util_logging logging_header_standalone
    unittest_tcpiptls unittest_tcp_transport unittest_register_level2 unittest_bootdevice_vscp unittest_vscp_client_base unittest_vscp_client_canal
    unittest_vscp_client_level2
    unittest_vscp_client_mqtt unittest_vscp_client_multicast
    unittest_vscp_client_tcp
)

if(TARGET unittest_tcp_dns)
    list(APPEND TEST_COMMANDS
        COMMAND $<TARGET_FILE:unittest_tcp_dns> --gtest_filter=TcpResolver.TimeoutAndShutdown
        COMMAND $<TARGET_FILE:unittest_tcp_dns> --gtest_filter=TcpResolver.*-TcpResolver.TimeoutAndShutdown)
    list(APPEND TEST_DEPENDS unittest_tcp_dns)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND TEST_COMMANDS COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vscp-client-socketcan/unittest_vscp_client_socketcan)
    list(APPEND TEST_DEPENDS unittest_vscp_client_socketcan)
endif()

list(APPEND TEST_COMMANDS
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vscp-client-udp/unittest_vscp_client_udp
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vscp-client-ws1/unittest_vscp_client_ws1
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vscp-client-ws2/unittest_vscp_client_ws2
)
list(APPEND TEST_DEPENDS unittest_vscp_client_udp unittest_vscp_client_ws1 unittest_vscp_client_ws2)

add_custom_target(test
    ${TEST_COMMANDS}
    DEPENDS ${TEST_DEPENDS}
    COMMENT "Running all unit tests"
    VERBATIM
)
