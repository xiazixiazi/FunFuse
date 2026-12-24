# FuncFuse v3.1 — LLVM 14 function-fusion obfuscation pass plugin.
#
# Builds a new-pass-manager plugin that is loaded with
#   opt -load-pass-plugin=<build>/FuncFuseV31.so -passes=func-fuse-v3.1
#
# Usage:
#   cmake -G Ninja -DCMAKE_BUILD_TYPE=Release \
#         -DLLVM_DIR=<llvm-14-install>/lib/cmake/llvm \
#         -S . -B build
#   ninja -C build
#
# IMPORTANT: the plugin must be loaded by an opt/clang from the same LLVM 14
# build it was linked against. Mixing two LLVM 14 installations (e.g., a
# shared-libLLVM plugin loaded into a statically linked opt) fails at startup
# with "Option ... registered more than once".

cmake_minimum_required(VERSION 3.13.4)
project(FuncFuseV31Plugin)

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT DEFINED LLVM_DIR)
  message(FATAL_ERROR
    "LLVM_DIR is not set. Pass -DLLVM_DIR=<llvm-14-install>/lib/cmake/llvm")
endif()

find_package(LLVM REQUIRED CONFIG)
message(STATUS "Using LLVM ${LLVM_PACKAGE_VERSION} from ${LLVM_DIR}")

list(APPEND CMAKE_MODULE_PATH ${LLVM_CMAKE_DIR})
include(AddLLVM)

add_llvm_pass_plugin(FuncFuseV31
  FuncFuseV31Pass.cpp
)

llvm_map_components_to_libnames(LLVM_LIBS Core Support Passes TransformUtils)
target_link_libraries(FuncFuseV31 PRIVATE ${LLVM_LIBS})
