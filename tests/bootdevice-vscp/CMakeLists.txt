cmake_minimum_required(VERSION 3.10)

# CBootDevice_VSCP (VSCP bootloader uploader) against a simulated Level I
# node. No hardware is needed.
project(test_bootdevice_vscp LANGUAGES CXX C)

set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)

find_package(GTest REQUIRED)

set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

# The boot device classes are not part of a library target: VSCP Works
# compiles them in, so the test does the same.
set(_vscp_common_dir ${CMAKE_CURRENT_SOURCE_DIR}/../../src/vscp/common)
add_executable(unittest_bootdevice_vscp
    unittest.cpp
    ${_vscp_common_dir}/vscp-bootdevice.cpp
    ${_vscp_common_dir}/vscp-bootdevice-vscp.cpp
)

target_link_libraries(unittest_bootdevice_vscp PRIVATE
    vscp_common
    Threads::Threads
    GTest::GTest
    GTest::Main
)
