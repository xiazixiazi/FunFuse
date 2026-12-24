cmake_minimum_required(VERSION 3.13.4)
project(ObfuscationPasses)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT DEFINED LLVM_DIR)
  set(LLVM_DIR "/usr/local/lib/cmake/llvm" CACHE PATH "LLVM 14 install dir")
endif()
find_package(LLVM REQUIRED CONFIG)
message(STATUS "Using LLVM ${LLVM_PACKAGE_VERSION} from ${LLVM_DIR}")

list(APPEND CMAKE_MODULE_PATH ${LLVM_CMAKE_DIR})
include(AddLLVM)

# .bak files do not match *.cpp
file(GLOB PASS_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
add_llvm_pass_plugin(Obfuscation ${PASS_SRCS})
target_include_directories(Obfuscation PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)

# NOTE: keep this minimal — CodeGen/Target must NOT be linked into a static
# plugin or its cl::opt options collide with opt's own (duplicate
# 'enable-fs-discriminator' registration). Pass sources only use
# IR/Transforms/Support/ADT/Passes/Analysis headers.
llvm_map_components_to_libnames(LLVM_LIBS Core Support Passes TransformUtils
                                IPO ScalarOpts Analysis)
target_link_libraries(Obfuscation PRIVATE ${LLVM_LIBS})
