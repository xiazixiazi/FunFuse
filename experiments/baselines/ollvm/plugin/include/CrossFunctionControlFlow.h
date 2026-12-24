#ifndef CROSSFUNCTIONCONTROLFLOW_H
#define CROSSFUNCTIONCONTROLFLOW_H

#include "llvm/IR/PassManager.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
using namespace llvm;
namespace llvm
{
  // Forward declaration of fixStack if needed
  void fixStack(Function &F);
}

class CrossFunctionControlFlowObfuscationPass
    : public llvm::PassInfoMixin<CrossFunctionControlFlowObfuscationPass>
{
public:
  llvm::PreservedAnalyses run(llvm::Module &M, llvm::ModuleAnalysisManager &AM);

private:
  void collectReachableBlocks(BasicBlock *start, std::vector<BasicBlock *> &blocks);
  bool obfuscateCrossFunctionControlFlow(Function &F);
  bool splitAndCrossObfuscate(BasicBlock *originalBB, BasicBlock *crossTarget,
                              Argument *ctrlByte, int controlBit, bool isFunc2Source);
};

#endif