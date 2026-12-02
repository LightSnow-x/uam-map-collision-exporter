cmake_minimum_required(VERSION 3.24)
project(UamCollisionExport VERSION 1.0.0 LANGUAGES CXX)

find_package(nlohmann_json 3.12.0 EXACT CONFIG QUIET)
if(NOT nlohmann_json_FOUND)
    include(FetchContent)
    FetchContent_Declare(nlohmann_json
        URL https://codeload.github.com/nlohmann/json/tar.gz/refs/tags/v3.12.0
        URL_HASH SHA256=4b92eb0c06d10683f7447ce9406cb97cd4b453be18d7279320f7b2f025c10187
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(nlohmann_json)
endif()

add_library(uam_collision_export STATIC
    src/collision_file.cpp
    src/collision_geometry.cpp
    src/cooked_directory.cpp
    src/exporter.cpp
    src/game_package.cpp
    src/offsets.cpp
    src/scene_builder.cpp
    src/utf16.cpp
)
add_library(uam::collision_export ALIAS uam_collision_export)
target_include_directories(uam_collision_export PUBLIC include)
target_link_libraries(uam_collision_export PRIVATE nlohmann_json::nlohmann_json)
target_compile_features(uam_collision_export PUBLIC cxx_std_20)

add_executable(UamCollisionExport src/main.cpp)
target_link_libraries(UamCollisionExport PRIVATE uam::collision_export)

set_target_properties(uam_collision_export UamCollisionExport PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

if(MSVC)
    target_compile_options(uam_collision_export PRIVATE /W4 /utf-8)
    target_compile_options(UamCollisionExport PRIVATE /W4 /utf-8)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(uam_collision_export PRIVATE -Wall -Wextra -Wpedantic -Wframe-larger-than=65536)
    target_compile_options(UamCollisionExport PRIVATE -Wall -Wextra -Wpedantic -Wframe-larger-than=65536)
endif()

if(MINGW)
    target_link_options(UamCollisionExport PRIVATE -municode)
endif()

if(CMAKE_SYSTEM_NAME MATCHES "^(Android|Linux)$")
    include(CheckPIESupported)
    check_pie_supported(LANGUAGES CXX)
    set_target_properties(uam_collision_export UamCollisionExport PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_options(UamCollisionExport PRIVATE LINKER:-z,relro LINKER:-z,now LINKER:-z,noexecstack)
endif()
