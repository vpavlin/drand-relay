cmake_minimum_required(VERSION 3.14)
project(DrandCoreModule LANGUAGES CXX)

if(DEFINED ENV{LOGOS_MODULE_BUILDER_ROOT})
    include($ENV{LOGOS_MODULE_BUILDER_ROOT}/cmake/LogosModule.cmake)
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/LogosModule.cmake")
    include(cmake/LogosModule.cmake)
else()
    message(FATAL_ERROR "LogosModule.cmake not found. Set LOGOS_MODULE_BUILDER_ROOT or ensure logos-module-builder is in your flake inputs.")
endif()

# HTTP to the drand API. Qt Network ships with Basecamp/logosctl.
find_package(Qt6 REQUIRED COMPONENTS Network)

find_package(OpenSSL REQUIRED)

# BLS12-381 (blst), compiled here from source (BLST_SRC, set by flake.nix) and linked statically.
# __BLST_PORTABLE__: choose the ADX/BMI2 code at run time, so the module also runs on x86_64
# CPUs without them (a library built with -D__ADX__ dies with SIGILL there).
if(NOT DEFINED BLST_SRC)
    set(BLST_SRC "$ENV{BLST_SRC}")
endif()
if(NOT EXISTS "${BLST_SRC}/src/server.c")
    message(FATAL_ERROR "blst source not found: set BLST_SRC (flake.nix does)")
endif()
enable_language(C ASM)
add_library(blst_portable STATIC "${BLST_SRC}/src/server.c" "${BLST_SRC}/build/assembly.S")
target_compile_definitions(blst_portable PRIVATE __BLST_PORTABLE__)
target_compile_options(blst_portable PRIVATE -O2 -fno-builtin)
set_target_properties(blst_portable PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC OFF)
set(BLST_INCLUDE_DIR "${BLST_SRC}/bindings")
set(BLST_LIBRARY blst_portable)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/metadata.json" METADATA_JSON)
string(JSON MODULE_NAME GET ${METADATA_JSON} name)

logos_module(
    NAME ${MODULE_NAME}
    SOURCES
        src/drand_core_impl.h
        src/drand_core_impl.cpp
        src/drand_verify.hpp
        src/tlock.hpp
        src/delivery_transport.hpp
        src/segment_compat.hpp
    INCLUDE_DIRS src ${BLST_INCLUDE_DIR}
    LINK_LIBRARIES Qt6::Network OpenSSL::Crypto ${BLST_LIBRARY}
)
