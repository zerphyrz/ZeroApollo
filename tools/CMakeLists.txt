cmake_minimum_required(VERSION 3.20)

project(sunshine_tools)

include_directories(${CMAKE_SOURCE_DIR})

add_executable(dxgi-info dxgi.cpp)
set_target_properties(dxgi-info PROPERTIES CXX_STANDARD 23)
target_link_libraries(dxgi-info
        ${CMAKE_THREAD_LIBS_INIT}
        dxgi
        ${PLATFORM_LIBRARIES})
target_compile_options(dxgi-info PRIVATE ${SUNSHINE_COMPILE_OPTIONS})

add_executable(audio-info audio.cpp utils.cpp)
set_target_properties(audio-info PROPERTIES CXX_STANDARD 23)
target_link_libraries(audio-info
        ${Boost_LIBRARIES}
        ${CMAKE_THREAD_LIBS_INIT}
        ksuser
        ${PLATFORM_LIBRARIES})
target_compile_options(audio-info PRIVATE ${SUNSHINE_COMPILE_OPTIONS})

add_executable(sunshinesvc sunshinesvc.cpp)
set_target_properties(sunshinesvc PROPERTIES CXX_STANDARD 23)
target_link_libraries(sunshinesvc
        ${CMAKE_THREAD_LIBS_INIT}
        wtsapi32
        ${PLATFORM_LIBRARIES})
target_compile_options(sunshinesvc PRIVATE ${SUNSHINE_COMPILE_OPTIONS})
set_target_properties(sunshinesvc PROPERTIES OUTPUT_NAME "zeroapollo-service")

# The desktop window
add_executable(zeroapollo WIN32 zeroapollo.cpp $<TARGET_OBJECTS:sunshine_rc_object>)
set_target_properties(zeroapollo PROPERTIES CXX_STANDARD 23 OUTPUT_NAME "ZeroApollo")
target_include_directories(zeroapollo SYSTEM PRIVATE "${WEBVIEW2_INCLUDE_DIR}")
target_link_libraries(zeroapollo
        ${CMAKE_THREAD_LIBS_INIT}
        dwmapi
        ole32
        shell32
        uuid
        ws2_32)
target_compile_options(zeroapollo PRIVATE ${SUNSHINE_COMPILE_OPTIONS})
