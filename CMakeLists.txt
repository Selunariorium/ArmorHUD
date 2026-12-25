cmake_minimum_required(VERSION 3.22)
project(armorhud LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(MOD_ID "armorhud" CACHE STRING "LeviLauncher mod package directory name")
set(MOD_NAME "ArmorHUD" CACHE STRING "LeviLauncher mod display name")
set(MOD_AUTHOR "you" CACHE STRING "LeviLauncher mod author")
set(MOD_VERSION "0.2.1" CACHE STRING "LeviLauncher mod version")
set(MOD_LIBRARY_NAME "armorhud" CACHE STRING "Native library name without lib prefix or .so suffix")
set(MOD_MINECRAFT_VERSIONS "[\"1.26.*\"]" CACHE STRING "Raw JSON array for manifest minecraft_versions")

# Signatures are ARM64 machine code.
if(NOT ANDROID OR NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "Build with the Android NDK for arm64-v8a")
endif()

include(FetchContent)
# The template's 0.2.2 SDK lacks the Mod Menu schema and HUD editor APIs, so a newer commit is pinned.
FetchContent_Declare(preloader_android
    GIT_REPOSITORY https://github.com/LiteLDev/preloader-android.git
    GIT_TAG cc08b40a31471d3e2dedb267f5f17b28da2b0604)
FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3)
FetchContent_Declare(entt
    GIT_REPOSITORY https://github.com/skypjack/entt.git
    GIT_TAG v3.16.0)
FetchContent_MakeAvailable(nlohmann_json entt preloader_android)

add_library(${MOD_LIBRARY_NAME} SHARED
    src/main.cpp
    src/core/GameHooks.cpp
    src/core/ItemAccess.cpp
    src/core/UiRenderPass.cpp
    src/launcher/ModuleMenu.cpp
    src/modules/hud/armorhud.cpp
    src/sdk/memory/Signatures.cpp)

target_include_directories(${MOD_LIBRARY_NAME} PRIVATE src include)
target_compile_definitions(${MOD_LIBRARY_NAME} PRIVATE ENTT_PACKED_PAGE=128 ENTT_SPARSE_PAGE=2048
    ARMORHUD_VERSION="${MOD_VERSION}")
target_compile_options(${MOD_LIBRARY_NAME} PRIVATE -fexceptions -fno-rtti -fvisibility=hidden -fvisibility-inlines-hidden)
target_link_options(${MOD_LIBRARY_NAME} PRIVATE -Wl,-z,max-page-size=16384)

find_library(log-lib log REQUIRED)
find_library(egl-lib EGL REQUIRED)
target_link_libraries(${MOD_LIBRARY_NAME} PRIVATE
    preloader nlohmann_json::nlohmann_json EnTT::EnTT ${log-lib} ${egl-lib})

configure_file(manifest.json.in "${CMAKE_CURRENT_BINARY_DIR}/manifest.json" @ONLY)

set(PACKAGE_ROOT "${CMAKE_CURRENT_BINARY_DIR}/package")
set(PACKAGE_DIR "${PACKAGE_ROOT}/${MOD_ID}")
add_custom_target(levi_package
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${PACKAGE_ROOT}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${PACKAGE_DIR}/config"
    COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:${MOD_LIBRARY_NAME}>" "${PACKAGE_DIR}/lib${MOD_LIBRARY_NAME}.so"
    COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_BINARY_DIR}/manifest.json" "${PACKAGE_DIR}/manifest.json"
    COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE-BedrockTools" "${PACKAGE_DIR}/LICENSE-BedrockTools"
    COMMAND "${CMAKE_COMMAND}" -E chdir "${PACKAGE_ROOT}" "${CMAKE_COMMAND}" -E tar cf
        "${CMAKE_CURRENT_BINARY_DIR}/${MOD_ID}-${MOD_VERSION}-${CMAKE_ANDROID_ARCH_ABI}.levipack" --format=zip "${MOD_ID}"
    DEPENDS ${MOD_LIBRARY_NAME}
    VERBATIM)
