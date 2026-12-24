# Khaos baseline passes (Fis + Fus) — LLVM 14 port.
#
#   cmake -G Ninja -DCMAKE_BUILD_TYPE=Release \
#         -DLLVM_DIR=/path/to/llvm-14-shared/install/lib/cmake/llvm \
#         -S experiments/baselines/khaos/plugin \
#         -B experiments/baselines/khaos/plugin/build_linux
#   ninja -C experiments/baselines/khaos/plugin/build_linux
#
# Produces KhaosBaseline.so:
#   opt -load-pass-plugin=KhaosBaseline.so -passes=khaos-fis   (fission)
#   opt -load-pass-plugin=KhaosBaseline.so -passes=khaos-fus   (fusion)
# Fus mode via env: KH_FUS_SEP=1 (fuse only fissioned pieces),
# KH_FUS_ORI=1 (fuse only originals). Fis mode via env: KH_FIS_INLINE=0
# (keep the extracted pieces).

cmake_minimum_required(VERSION 3.13.4)
project(KhaosBaselinePlugin)

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT DEFINED LLVM_DIR)
  message(FATAL_ERROR "Pass -DLLVM_DIR=/path/to/llvm-14/lib/cmake/llvm")
endif()
find_package(LLVM REQUIRED CONFIG)
message(STATUS "Using LLVM ${LLVM_PACKAGE_VERSION} from ${LLVM_DIR}")

list(APPEND CMAKE_MODULE_PATH ${LLVM_CMAKE_DIR})
include(AddLLVM)

add_llvm_pass_plugin(KhaosBaseline
  src/Utils.cpp
  src/Fus.cpp
  src/FisPosition.cpp
  src/KhaosCodeExtractor.cpp
  src/Fis.cpp
  src/NewPMPass.cpp
)

target_include_directories(KhaosBaseline PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)

# Fis needs BlockFrequencyInfo (Analysis); Fus needs Cloning (TransformUtils).
llvm_map_components_to_libnames(LLVM_LIBS Core Support Passes TransformUtils
                                IPO ScalarOpts Analysis)
target_link_libraries(KhaosBaseline PRIVATE ${LLVM_LIBS})
