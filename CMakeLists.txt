cmake_minimum_required(VERSION 3.22)

# Must be set before project() to take effect on macOS
set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Minimum macOS version")

project(SIDstring VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(SIDSTRING_BUILD_TESTS "Build SIDstring's tests (Catch2)" ON)
option(SIDSTRING_COPY_PLUGINS "Copy built plugins to ~/Library/Audio/Plug-Ins" ON)

if(MSVC)
    add_compile_options(/utf-8 /bigobj)
endif()

# SIDwire's JUCE-free core (SID model, flusher, transports, engine), used read-only from the
# external/sidwire submodule. Its own tests stay off: they belong to SIDwire.
set(MSID_BUILD_TESTS OFF)
add_subdirectory(external/sidwire/cpp/core sidwire-core)

if(SIDSTRING_BUILD_TESTS)
    enable_testing()
    include(FetchContent)
    FetchContent_Declare(Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG        v3.7.1
        GIT_SHALLOW    TRUE
        SYSTEM)
    FetchContent_MakeAvailable(Catch2)
    list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
    include(Catch)
endif()

add_subdirectory(dsp)
add_subdirectory(external/JUCE)
add_subdirectory(plugin)
