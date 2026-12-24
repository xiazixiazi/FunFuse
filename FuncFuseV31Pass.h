//===--- FuncFuseV31Pass.h - Automatic function-fusion obfuscation --*- C++ -*-===//
//
// Part of the FuncFuse v3.1 project.
//
// This header declares the new-pass-manager wrapper for the FuncFuse v3.1
// automatic function-fusion pass. The out-of-line definition lives at the
// bottom of FuncFuseV31Pass.cpp; the pass is reachable from `opt` via
// `-load-pass-plugin=FuncFuseV31.so -passes=func-fuse-v3.1`.
//
// See FuncFuseV31Pass.cpp and README.md for the transformation overview,
// the FUSION_* environment-variable knobs, and usage.
//
//===----------------------------------------------------------------------===//

#ifndef FUNCFUSE_V31_PASS_H
#define FUNCFUSE_V31_PASS_H

#include "llvm/IR/PassManager.h"

namespace llvm
{

class Module;

struct FunctionFusionAutoNewPM : public PassInfoMixin<FunctionFusionAutoNewPM>
{
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &);
};

} // namespace llvm

#endif // FUNCFUSE_V31_PASS_H
