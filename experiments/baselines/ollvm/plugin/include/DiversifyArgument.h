// diversify.h
#ifndef LLVM_TRANSFORMS_DIVERSIFY_H
#define LLVM_TRANSFORMS_DIVERSIFY_H

#include "llvm/IR/PassManager.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"

namespace llvm {

class DiverseFunctionArgumentPass : public PassInfoMixin<DiverseFunctionArgumentPass> {
public:
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &AM);
};

} // namespace llvm

#endif // LLVM_TRANSFORMS_DIVERSIFY_H