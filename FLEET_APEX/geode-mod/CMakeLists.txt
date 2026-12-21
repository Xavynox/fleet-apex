cmake_minimum_required(VERSION 3.21)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Project definition
project(fleet-apex VERSION 0.8.0 LANGUAGES CXX)

# iOS is an arm64 device target. Xcode's default for an Apple build is a
# universal arm64;x86_64 binary, which cannot be loaded on a device, so the
# device architecture is pinned before any target is created. This is the
# documented CMake change existing mods need for iOS.
if("${CMAKE_SYSTEM_NAME}" STREQUAL "iOS" OR GEODE_TARGET_PLATFORM STREQUAL "iOS")
    set(CMAKE_OSX_ARCHITECTURES "arm64")
endif()

# Single authoritative version source: the project() version above. The engine
# string is compiled from it (FleetCore.h uses FLEET_APEX_VERSION), so the
# internal version cannot drift from the package metadata.
add_compile_definitions(FLEET_APEX_VERSION="${PROJECT_VERSION}")

# Default build type if not specified
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    message(STATUS "No build type specified, defaulting to Release")
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Options for the mod
option(FLEET_APEX_DEBUG_LOGS "Enable debug logging" OFF)
option(FLEET_APEX_ENABLE_PROFILING "Enable performance profiling" ON)

# Compiler flags
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# Release optimizations
if(CMAKE_BUILD_TYPE STREQUAL "Release")
    add_compile_options(-O2)
endif()

# Debug flags
if(CMAKE_BUILD_TYPE STREQUAL "Debug" OR FLEET_APEX_DEBUG_LOGS)
    add_compile_definitions(ENABLE_DEBUG_LOGS)
endif()

# Core engine sources (must match actual files)
set(APEX_CORE_SOURCES
    src/Engine/Profiler.cpp
    src/Engine/LevelAnalyzer.cpp
    src/Engine/AdaptiveEngine.cpp
    src/Engine/BottleneckClassifier.cpp
    src/Engine/CPULiberationEngine.cpp
    src/Engine/GPUAssistEngine.cpp
    src/Engine/FleetCore.cpp
    src/Engine/OptimizationLayer.cpp
    src/Engine/RenderFilter.cpp
    src/Engine/GpuTimer.cpp
    src/Engine/ParticleBudget.cpp
    src/Engine/Benchmark.cpp
    src/Engine/MemoryProbe.cpp
    src/Engine/ProcessMemorySource.cpp
    src/Engine/ThermalSource.cpp
    src/Engine/ThermalProbe.cpp
)

# Header files
set(APEX_CORE_HEADERS
    include/Engine/Profiler.h
    include/Engine/LevelAnalyzer.h
    include/Engine/AdaptiveEngine.h
    include/Engine/BottleneckClassifier.h
    include/Engine/CPULiberationEngine.h
    include/Engine/GPUAssistEngine.h
    include/Engine/FleetCore.h
    include/Engine/OptimizationLayer.h
    include/Engine/RenderFilter.h
    include/Engine/GpuTimer.h
    include/Engine/ParticleBudget.h
    include/Engine/Benchmark.h
    include/Engine/MemoryProbe.h
    include/Engine/ProcessMemorySource.h
    include/Engine/ThermalSource.h
    include/Engine/ThermalProbe.h
    include/APEXMod.h
)

# The iOS thermal bridge is Objective-C++ (NSProcessInfo), so the language and
# the two files exist only when the target platform is iOS: every other platform
# configures without Objective-C++ and without a Foundation dependency.
set(APEX_IOS_SOURCES)
set(APEX_IOS_HEADERS)
if(GEODE_TARGET_PLATFORM STREQUAL "iOS")
    enable_language(OBJCXX)
    list(APPEND APEX_IOS_SOURCES src/Engine/IOSThermalBridge.mm)
    list(APPEND APEX_IOS_HEADERS include/Engine/IOSThermalBridge.h)
endif()

# Presentation layer - Geode-independent, so it is unit-tested on the desktop.
# It only reads the engine through public accessors.
set(APEX_PRESENTATION_SOURCES
    src/UI/Presentation.cpp
    src/UI/UIPreferences.cpp
    src/UI/EngineView.cpp
    src/UI/UIInteraction.cpp
)

set(APEX_PRESENTATION_HEADERS
    include/UI/Presentation.h
    include/UI/UIPreferences.h
    include/UI/EngineView.h
    include/UI/UIInteraction.h
)

# Mod sources - includes Geode-dependent files
set(MOD_SOURCES
    src/main.cpp
    src/Engine/PerformanceHUD.cpp
    src/UI/PerformanceDashboard.cpp
    src/UI/GeodePreferences.cpp
)

# Header files for mod
set(MOD_HEADERS
    include/Engine/PerformanceHUD.h
    include/UI/PerformanceDashboard.h
    include/UI/GeodePreferences.h
    include/UI/UITheme.h
)

# Bismuth rendering engine sources
set(BISMUTH_SOURCES
    src/Bismuth/common.cpp
    src/Bismuth/gl.cpp
    src/Bismuth/cl.cpp
    src/Bismuth/HotKey.cpp
    src/Bismuth/ObjectUtils.cpp
    src/Bismuth/profiler.cpp
    src/Bismuth/renderer/Buffer.cpp
    src/Bismuth/renderer/Shader.cpp
    src/Bismuth/renderer/DifferenceMode.cpp
    src/Bismuth/renderer/ObjectBatch.cpp
    src/Bismuth/renderer/ObjectBatchNode.cpp
    src/Bismuth/renderer/ObjectSorter.cpp
    src/Bismuth/renderer/OverdrawView.cpp
    src/Bismuth/renderer/GroupManager.cpp
    src/Bismuth/renderer/SpriteMeshDictionary.cpp
    src/Bismuth/renderer/WorkGroupScheduler.cpp
    src/Bismuth/renderer/Renderer.cpp
    src/Bismuth/renderer/hooks.cpp
    src/Bismuth/decomp/GJBaseGameLayer.cpp
    src/Bismuth/decomp/PlayLayer.cpp
    src/Bismuth/decomp/GJEffectManager.cpp
    src/Bismuth/math/ConvexList.cpp
    src/Bismuth/math/ConvexPolygon.cpp
    src/Bismuth/math/Line.cpp
)

set(BISMUTH_HEADERS
    src/Bismuth/common.hpp
    src/Bismuth/gl.hpp
    src/Bismuth/cl.hpp
    src/Bismuth/HotKey.hpp
    src/Bismuth/ObjectUtils.hpp
    src/Bismuth/profiler.hpp
    src/Bismuth/renderer/Buffer.hpp
    src/Bismuth/renderer/Shader.hpp
    src/Bismuth/renderer/DifferenceMode.hpp
    src/Bismuth/renderer/ObjectBatch.hpp
    src/Bismuth/renderer/ObjectBatchNode.hpp
    src/Bismuth/renderer/ObjectSorter.hpp
    src/Bismuth/renderer/OverdrawView.hpp
    src/Bismuth/renderer/GroupManager.hpp
    src/Bismuth/renderer/SpriteMeshDictionary.hpp
    src/Bismuth/renderer/WorkGroupScheduler.hpp
    src/Bismuth/renderer/Renderer.hpp
    src/Bismuth/renderer/SAOBuffer.hpp
    src/Bismuth/renderer/DebugText.hpp
    src/Bismuth/decomp/GJBaseGameLayer.hpp
    src/Bismuth/decomp/PlayLayer.hpp
    src/Bismuth/decomp/GJEffectManager.hpp
    src/Bismuth/math/ConvexList.hpp
    src/Bismuth/math/ConvexPolygon.hpp
    src/Bismuth/math/Line.hpp
    src/Bismuth/utils/GPUTimer.hpp
)

# Add FetchContent dependencies for Bismuth
include(FetchContent)

set(ENABLE_OPT 0)
set(ENABLE_GLSLANG_BINARIES OFF)

FetchContent_Declare(
    glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG 0af55ccecd98d4e5a8d1fad7de25ba429d60e863
)
FetchContent_Declare(glslang GIT_REPOSITORY https://github.com/KhronosGroup/glslang.git GIT_TAG vulkan-sdk-1.4.335)
FetchContent_Declare(
    OpenCL-Headers
    GIT_REPOSITORY https://github.com/KhronosGroup/OpenCL-Headers.git
    GIT_TAG v2026.05.29
)

FetchContent_MakeAvailable(glm glslang OpenCL-Headers)

# Add the engine library
add_library(fleet-apex-core STATIC ${APEX_CORE_SOURCES} ${APEX_CORE_HEADERS}
    ${APEX_IOS_SOURCES} ${APEX_IOS_HEADERS})

target_include_directories(fleet-apex-core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/include/Engine
)

# Add the presentation library
add_library(fleet-apex-presentation STATIC ${APEX_PRESENTATION_SOURCES} ${APEX_PRESENTATION_HEADERS})

target_link_libraries(fleet-apex-presentation PUBLIC fleet-apex-core)

target_include_directories(fleet-apex-presentation PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/include/Engine
)

# Mod library - Geode mods are shared libraries
add_library(fleet-apex SHARED ${MOD_SOURCES} ${BISMUTH_SOURCES} ${BISMUTH_HEADERS})

target_link_libraries(fleet-apex PRIVATE fleet-apex-core fleet-apex-presentation glm::glm glslang::glslang OpenCL::Headers)

# The Android thermal source resolves documented NDK entry points at runtime,
# so the platform's dynamic-loading library is linked where the platform has
# one (empty on Windows and macOS).
target_link_libraries(fleet-apex PRIVATE ${CMAKE_DL_LIBS})

# The iOS thermal bridge calls the public NSProcessInfo API, so Foundation is
# linked explicitly. The compile definition reaches the mod target through the
# core library's PUBLIC scope, and it is never defined on another platform.
if(GEODE_TARGET_PLATFORM STREQUAL "iOS")
    target_compile_definitions(fleet-apex-core PUBLIC FLEET_APEX_IOS=1)
    target_link_libraries(fleet-apex PRIVATE "-framework Foundation")
endif()

# Include the core headers for the main file
target_include_directories(fleet-apex PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/include/Engine
)

# Geode SDK integration - following official pattern
if(NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Unable to find Geode SDK! GEODE_SDK must point to the installed SDK.")
else()
    message(STATUS "Found Geode: $ENV{GEODE_SDK}")
    add_subdirectory("$ENV{GEODE_SDK}" "${CMAKE_CURRENT_BINARY_DIR}/geode")
endif()

# iOS bindings gap, worked around at configure time: for Geometry Dash 2.2081
# the bindings describe the standalone FMOD entry points on iOS only (FMOD.bro
# gives them "ios" addresses), so the generated Geode/GeneratedSource.cpp
# declares FMOD_RESULT, FMOD_DEBUG_MODE and FMOD_DEBUG_CALLBACK without
# including <fmod.hpp>. The SDK registers Geode/Bindings.hpp - which includes
# the FMOD headers - as an INTERFACE precompiled header, and an INTERFACE
# header reaches consumers only, not the bindings library's own sources, so
# that file cannot compile on iOS. Force-including the same header for the
# bindings target fixes it, and it is a no-op on every other platform, whose
# generated source contains no FMOD declarations at all.
if(GEODE_TARGET_PLATFORM STREQUAL "iOS" AND TARGET GeodeBindings)
    target_compile_options(GeodeBindings PRIVATE "-include" "Geode/Bindings.hpp")
endif()

# Configure the mod target using Geode's setup function
# Use LINK_TYPE PRIVATE to match the existing keyword-signature target_link_libraries call
setup_geode_mod(fleet-apex LINK_TYPE PRIVATE)

# Platform-specific settings for Android
if(ANDROID)
    target_compile_definitions(fleet-apex PRIVATE ANDROID=1)
    if(CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
        add_compile_definitions(ANDROID_ARM64=1)
    endif()
    target_link_libraries(fleet-apex PRIVATE EGL)
endif()

# Include directories for Bismuth
target_include_directories(fleet-apex PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Bismuth
    ${CMAKE_CURRENT_SOURCE_DIR}/resources/shaders/headers
)

# Install target
install(TARGETS fleet-apex
    LIBRARY DESTINATION .
    RUNTIME DESTINATION .
)
