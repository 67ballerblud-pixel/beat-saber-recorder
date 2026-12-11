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
# beatsaber-hook ships its inline hook engine as source; the mod must compile it itself
file(GLOB inline_hook_cpp ${SOURCE_DIR}/extern/includes/beatsaber-hook/shared/inline-hook/*.cpp)
add_library(${COMPILE_ID} SHARED ${cpp_file_list} ${inline_hook_cpp})

target_include_directories(${COMPILE_ID} PRIVATE .)
target_include_directories(${COMPILE_ID} PRIVATE ${SOURCE_DIR}/include)
target_link_libraries(${COMPILE_ID} PRIVATE -llog)

include(extern.cmake)
