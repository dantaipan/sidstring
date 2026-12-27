cmake_minimum_required(VERSION 3.22)

# Must be set before project() to take effect on macOS
set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Minimum macOS version")

project(SIDstring VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(SIDSTRING_BUILD_TESTS "Build SIDstring's tests (Catch2)" ON)
option(SIDSTRING_COPY_PLUGINS "Copy built plugins to ~/Library/Audio/Plug-Ins" ON)

if(MSVC)
    add_compile_options(/utf-8 /bigobj)
    add_compile_definitions(_USE_MATH_DEFINES)   # M_PI
endif()

# Windows: the standalone app talks to audio interfaces through ASIO as well as Windows Audio.
# The ASIO SDK is Steinberg's, used under its GPLv3 option (compatible with SIDstring's AGPLv3).
# It is downloaded at configure time and checked against its hash, never kept in this repo.
if(WIN32)
    option(SIDSTRING_ASIO "Build the standalone app with ASIO (downloads Steinberg's ASIO SDK)" ON)
endif()
if(SIDSTRING_ASIO)
    include(FetchContent)
    FetchContent_Declare(asiosdk
        URL      https://download.steinberg.net/sdk_downloads/ASIO-SDK_2.3.5_2026-12-10.zip
        URL_HASH SHA256=ef5c3d2d6ce0ee83adfd90dad9fc1c77a7e0e82e46218312ff610919503d8da6
        SOURCE_SUBDIR no-cmake)   # only its headers are needed: don't build its own CMake project
    FetchContent_MakeAvailable(asiosdk)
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
