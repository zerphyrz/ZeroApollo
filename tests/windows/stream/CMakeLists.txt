# A tiny tablet: streams with the library Artemis and Moonlight use, see main.cpp
cmake_minimum_required(VERSION 3.20)
project(tablet_stream LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(BUILD_SHARED_LIBS OFF)
set(OPENSSL_USE_STATIC_LIBS ON)
add_subdirectory(../../../third-party/moonlight-common-c moonlight-common-c)

add_executable(tablet-stream main.cpp)
target_link_libraries(tablet-stream PRIVATE moonlight-common-c crypt32 ws2_32 winmm gdi32 xinput -static)
# After OpenSSL on the command line, which needs them
set_property(TARGET moonlight-common-c APPEND PROPERTY INTERFACE_LINK_LIBRARIES crypt32 bcrypt user32 advapi32 ws2_32)
