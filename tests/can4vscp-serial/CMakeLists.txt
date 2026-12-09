cmake_minimum_required(VERSION 3.10)

# Unit tests for the CAN4VSCP serial protocol (vscp-can4vscp-serial.cpp).
#
# The code under test has no dependencies besides crc8.c, so the test is
# built from the sources directly and can also be built on its own:
#
#   cmake -S tests/can4vscp-serial -B build-can4vscp && cmake --build build-can4vscp
#   ./build-can4vscp/unittest_can4vscp_serial

project(test_can4vscp_serial LANGUAGES CXX C)

set(CMAKE_INCLUDE_CURRENT_DIR ON)

# specify the C++ standard
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)

find_package(GTest REQUIRED)

set(VSCP_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

add_executable(unittest_can4vscp_serial
    unittest.cpp
    ${VSCP_ROOT}/src/vscp/common/vscp-can4vscp-serial.cpp
    ${VSCP_ROOT}/src/common/crc8.c
)

target_include_directories(unittest_can4vscp_serial PRIVATE
    ${VSCP_ROOT}/src/vscp/common
    ${VSCP_ROOT}/src/common
)

target_link_libraries(unittest_can4vscp_serial PRIVATE
    GTest::GTest
    GTest::Main
)
