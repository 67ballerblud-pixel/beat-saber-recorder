cmake_minimum_required(VERSION 3.22)
include(qpm_defines.cmake)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR})

add_compile_options(-frtti -fexceptions -fvisibility=hidden -O2)
add_compile_definitions(VERSION="${MOD_VERSION}")
add_compile_definitions(MOD_ID="${MOD_ID}")

project(${COMPILE_ID})

file(GLOB_RECURSE cpp_file_list ${SOURCE_DIR}/src/*.cpp)
add_library(${COMPILE_ID} SHARED ${cpp_file_list})

# beatsaber-hook ships its inline hook (A64HookFunction) as source; it must be compiled into the mod.
file(GLOB_RECURSE inline_hook_files
    ${SOURCE_DIR}/extern/includes/beatsaber-hook/shared/inline-hook/*.cpp
    ${SOURCE_DIR}/extern/includes/beatsaber-hook/shared/inline-hook/*.c)
target_sources(${COMPILE_ID} PRIVATE ${inline_hook_files})

target_include_directories(${COMPILE_ID} PRIVATE .)
target_include_directories(${COMPILE_ID} PRIVATE ${SOURCE_DIR}/include)
target_link_libraries(${COMPILE_ID} PRIVATE -llog -lmediandk)

include(extern.cmake)
