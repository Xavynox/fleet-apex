cmake_minimum_required(VERSION 3.21)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

project(fleet-apex VERSION 0.9.0 LANGUAGES CXX)

# iOS is an arm64 device target; Xcode would otherwise build a universal binary
# that a device cannot load.
if("${CMAKE_SYSTEM_NAME}" STREQUAL "iOS" OR GEODE_TARGET_PLATFORM STREQUAL "iOS")
    set(CMAKE_OSX_ARCHITECTURES "arm64")
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# This is the whole mod. The older engine under src/Engine and src/UI stays in
# the repository, and its host tests still run, but it is not built into the mod.
add_library(fleet-apex SHARED src/lite/main.cpp)

if(NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Unable to find Geode SDK! GEODE_SDK must point to the installed SDK.")
endif()
message(STATUS "Found Geode: $ENV{GEODE_SDK}")
add_subdirectory("$ENV{GEODE_SDK}" "${CMAKE_CURRENT_BINARY_DIR}/geode")

# On iOS the generated bindings source declares FMOD types without including
# their header, so it is force-included for that one target.
if(GEODE_TARGET_PLATFORM STREQUAL "iOS" AND TARGET GeodeBindings)
    target_compile_options(GeodeBindings PRIVATE "-include" "Geode/Bindings.hpp")
endif()

setup_geode_mod(fleet-apex)
