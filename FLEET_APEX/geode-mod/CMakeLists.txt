cmake_minimum_required(VERSION 3.13)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Project definition
project(fleet-apex VERSION 0.7.10 LANGUAGES CXX)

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
    src/Engine/BenchmarkRecorder.cpp
    src/Engine/BenchmarkMetadata.cpp
    src/Engine/BenchmarkJson.cpp
    src/Engine/BenchmarkCampaign.cpp
    src/Engine/BenchmarkComparison.cpp
    src/Engine/MemoryProbe.cpp
    src/Engine/ProcessMemorySource.cpp
    src/Engine/ThermalSource.cpp
    src/Engine/ThermalProbe.cpp
)

# v0.7.8 FLEET Render Core. Geode-free, Cocos2d-free and GL-header-free: the
# backend receives its GLES entry points from the platform layer, so this code
# is host-tested and compiles on every target. Shader sources are embedded in
# GlesComputeBackend.cpp, so the package cannot miss a shader resource file.
set(APEX_RENDERER_SOURCES
    src/Engine/Renderer/RenderTypes.cpp
    src/Engine/Renderer/RenderDescriptorDatabase.cpp
    src/Engine/Renderer/BatchLayout.cpp
    src/Engine/Renderer/DynamicStateBridge.cpp
    src/Engine/Renderer/CpuReferenceRenderer.cpp
    src/Engine/Renderer/RenderParity.cpp
    src/Engine/Renderer/GpuCapabilityProbe.cpp
    src/Engine/Renderer/GlesApi.cpp
    src/Engine/Renderer/GlesComputeBackend.cpp
    src/Engine/Renderer/ComputeScheduler.cpp
    src/Engine/Renderer/RendererCoordinator.cpp
    # v0.7.8 runtime device diagnostic: asks the game's own GL context what it
    # supports, compiles the real programs and runs one bounded compute test.
    src/Engine/Renderer/GlesDiagnostics.cpp
    # v0.7.10 context identification boundary: EGL entry points injected, no GL
    # call in the identity path, host-tested with counters.
    src/Engine/Renderer/EglContextQuery.cpp
    src/Engine/Renderer/PlatformGlesRuntime.cpp
    # v0.7.8 phases 2-6: Cocos atlas adapter, observation, per-batch ownership,
    # offscreen shadow pass, capability-based backend selection and benchmarks.
    src/Engine/Renderer/CocosBatchAdapter.cpp
    src/Engine/Renderer/BatchObservation.cpp
    src/Engine/Renderer/BatchOwnership.cpp
    src/Engine/Renderer/ShadowRenderer.cpp
    src/Engine/Renderer/RendererBackendSelection.cpp
    src/Engine/Renderer/RendererBenchmark.cpp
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
    include/Engine/BenchmarkRecorder.h
    include/Engine/BenchmarkMetadata.h
    include/Engine/BenchmarkJson.h
    include/Engine/BenchmarkCampaign.h
    include/Engine/BenchmarkComparison.h
    include/Engine/MemoryProbe.h
    include/Engine/ProcessMemorySource.h
    include/Engine/ThermalSource.h
    include/Engine/ThermalProbe.h
    include/APEXMod.h
)

set(APEX_RENDERER_HEADERS
    include/Engine/Renderer/RenderTypes.h
    include/Engine/Renderer/SceneObjectRegistry.h
    include/Engine/Renderer/RenderDescriptorDatabase.h
    include/Engine/Renderer/BatchLayout.h
    include/Engine/Renderer/DynamicStateBridge.h
    include/Engine/Renderer/CpuReferenceRenderer.h
    include/Engine/Renderer/RenderParity.h
    include/Engine/Renderer/GpuCapabilityProbe.h
    include/Engine/Renderer/GlesApi.h
    include/Engine/Renderer/GlesComputeBackend.h
    include/Engine/Renderer/ComputeScheduler.h
    include/Engine/Renderer/RendererCoordinator.h
    include/Engine/Renderer/GlesDiagnostics.h
    include/Engine/Renderer/EglContextQuery.h
    include/Engine/Renderer/CocosBatchAdapter.hpp
    include/Engine/Renderer/BatchObservation.hpp
    include/Engine/Renderer/BatchOwnership.hpp
    include/Engine/Renderer/ShadowRenderer.hpp
    include/Engine/Renderer/RendererBackendSelection.hpp
    include/Engine/Renderer/RendererBenchmark.hpp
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
    src/UI/DashboardShell.cpp
)

set(APEX_PRESENTATION_HEADERS
    include/UI/Presentation.h
    include/UI/UIPreferences.h
    include/UI/EngineView.h
    include/UI/UIInteraction.h
    include/UI/DashboardShell.h
    include/UI/FeatureStatus.h
    include/UI/MetricValue.h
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

# Add the engine library
add_library(fleet-apex-core STATIC ${APEX_CORE_SOURCES} ${APEX_CORE_HEADERS}
                                   ${APEX_RENDERER_SOURCES} ${APEX_RENDERER_HEADERS}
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
add_library(fleet-apex SHARED ${MOD_SOURCES})

target_link_libraries(fleet-apex PRIVATE fleet-apex-core fleet-apex-presentation)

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
    # The Geode 5.11.1 SDK's own sources need a newer language standard than the
    # mod (arc uses std::atomic_ref). This mod's targets were already created
    # above with C++17, so raising the standard HERE affects only the SDK
    # subdirectory. The build then works with the stock, unmodified SDK.
    set(CMAKE_CXX_STANDARD 23)
    add_subdirectory("$ENV{GEODE_SDK}" "${CMAKE_CURRENT_BINARY_DIR}/geode")
    set(CMAKE_CXX_STANDARD 17)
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
endif()

# Install target
install(TARGETS fleet-apex
    LIBRARY DESTINATION .
    RUNTIME DESTINATION .
)
