cmake_minimum_required(VERSION 3.20)
project(translate-server CXX)
set(CMAKE_CXX_STANDARD 20)

# MSVC treats u8"" literals as char8_t* in C++20, breaking llama.cpp
if(MSVC)
    add_compile_options(/Zc:char8_t-)
endif()

include(FetchContent)

# Keep the dependency build narrow so local debug builds stay fast.
set(LLAMA_BUILD_WEBUI OFF CACHE BOOL "Disable llama.cpp web UI assets" FORCE)

# llama.cpp
FetchContent_Declare(llama
    GIT_REPOSITORY https://github.com/ggml-org/llama.cpp
    GIT_TAG        master
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(llama)

# cpp-httplib
FetchContent_Declare(httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib
    GIT_TAG        master
)
FetchContent_MakeAvailable(httplib)

# nlohmann/json
FetchContent_Declare(json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
)
FetchContent_MakeAvailable(json)

# cpp-llamalib
FetchContent_Declare(cpp_llamalib
    GIT_REPOSITORY https://github.com/yhirose/cpp-llamalib
    GIT_TAG        main
)
FetchContent_MakeAvailable(cpp_llamalib)

# webview/webview
FetchContent_Declare(webview
    GIT_REPOSITORY https://github.com/webview/webview
    GIT_TAG        master
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(webview)

# cpp-embedlib
FetchContent_Declare(cpp-embedlib
    GIT_REPOSITORY https://github.com/yhirose/cpp-embedlib
    GIT_TAG        main
)
FetchContent_MakeAvailable(cpp-embedlib)

# Embed public/ directory into the binary
cpp_embedlib_add(WebAssets
    FOLDER    ${CMAKE_CURRENT_SOURCE_DIR}/public
    NAMESPACE Web
)

add_executable(chat-app src/main.cpp)

target_link_libraries(chat-app PRIVATE
    httplib::httplib
    nlohmann_json::nlohmann_json
    cpp-llamalib
    webview::core
    WebAssets
    cpp-embedlib-httplib
)

if(APPLE)
    target_link_libraries(chat-app PRIVATE
        "-framework CoreFoundation"
        "-framework Security"
    )
endif()

# On Windows, copy all DLLs from bin/<config> next to the exe after build
if(WIN32)
    add_custom_command(TARGET chat-app POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            $<TARGET_FILE_DIR:chat-app>/../bin/$<CONFIG>
            $<TARGET_FILE_DIR:chat-app>
        COMMAND ${CMAKE_COMMAND} -E make_directory
            $<TARGET_FILE_DIR:chat-app>/models
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/models
            $<TARGET_FILE_DIR:chat-app>/models
        COMMAND ${CMAKE_COMMAND} -E make_directory
            $<TARGET_FILE_DIR:chat-app>/icons
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_CURRENT_SOURCE_DIR}/icons/app_icon_small.ico
            $<TARGET_FILE_DIR:chat-app>/icons/app_icon_small.ico
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_CURRENT_SOURCE_DIR}/icons/app_icon.ico
            $<TARGET_FILE_DIR:chat-app>/icons/app_icon.ico
        COMMENT "Copying DLLs to exe directory"
    )
endif()
