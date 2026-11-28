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

# BLS12-381 (blst), linked statically so the package needs no extra runtime library.
find_package(OpenSSL REQUIRED)
find_path(BLST_INCLUDE_DIR blst.h REQUIRED)
find_library(BLST_LIBRARY NAMES libblst.a blst REQUIRED)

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
