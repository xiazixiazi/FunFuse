#ifndef FUNCTIONSPlIT_H
#define FUNCTIONSPlIT_H

#include "llvm/IR/PassManager.h"
#include "llvm/Pass.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Transforms/Utils/UnifyFunctionExitNodes.h"
#include <vector>
#include <map>
#include <set>

using namespace llvm;

class FunctionSplit : public PassInfoMixin<FunctionSplit> {
public:
    PreservedAnalyses run(Module &F, ModuleAnalysisManager &AM);
};

int domtree_partition(Function &F, std::set<BasicBlock *> *region);

#endif