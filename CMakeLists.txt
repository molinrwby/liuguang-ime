cmake_minimum_required(VERSION 3.20)
project(LiuguangIME VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/utf-8 /W4 /EHsc)
endif()

add_compile_definitions(
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

set(PROJECT_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR})

# Optional librime header detection
set(RIME_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/librime/dist/include")
set(RIME_DLL_PATH    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/librime/dist/lib/rime.dll")

# Core static library: Engine + Config + AppWatcher + SmearCursor physics
add_library(liuguang_core STATIC
    engine/rime_engine.cpp
    server/config_manager.cpp
    server/app_watcher.cpp
    server/ui/smear_cursor.cpp
)
target_include_directories(liuguang_core PUBLIC ${PROJECT_INCLUDE_DIR})
if(EXISTS "${RIME_INCLUDE_DIR}/rime_api.h")
    message(STATUS "Found librime header at: ${RIME_INCLUDE_DIR}")
    target_include_directories(liuguang_core PUBLIC "${RIME_INCLUDE_DIR}")
    target_compile_definitions(liuguang_core PUBLIC LIUGUANG_HAS_RIME_HEADER=1)
endif()
target_link_libraries(liuguang_core PUBLIC
    dwmapi
    gdi32
    shell32
    user32
    ole32
)

# Background control & Direct2D rendering server
add_executable(liuguang_server WIN32
    server/main.cpp
    server/demo_sandbox.cpp
    server/ipc_server.cpp
    server/ui/d2d_renderer.cpp
)
target_include_directories(liuguang_server PRIVATE ${PROJECT_INCLUDE_DIR})
target_link_libraries(liuguang_server PRIVATE
    liuguang_core
    advapi32
    d2d1
    dwrite
    dwmapi
    shell32
    user32
    gdi32
    ole32
)

# Thin Windows TSF Text Input Processor DLL (registered to Win+Space)
add_library(liuguang_tsf SHARED
    tsf/dllmain.cpp
    tsf/ipc_client.cpp
    tsf/text_service.cpp
    tsf/tsf.def
)
target_include_directories(liuguang_tsf PRIVATE ${PROJECT_INCLUDE_DIR})
target_link_libraries(liuguang_tsf PRIVATE
    ole32
    oleaut32
    uuid
    advapi32
    user32
)

# Copy default config and rime.dll next to compiled binaries
add_custom_command(TARGET liuguang_server POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/config
        $<TARGET_FILE_DIR:liuguang_server>/config
    COMMENT "Copying default configuration files"
)
if(EXISTS "${RIME_DLL_PATH}")
    add_custom_command(TARGET liuguang_server POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${RIME_DLL_PATH}"
            "$<TARGET_FILE_DIR:liuguang_server>/rime.dll"
        COMMENT "Copying rime.dll to output directory"
    )
endif()
