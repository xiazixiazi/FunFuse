#ifndef SPLITBASICBLOCK_H
#define SPLITBASICBLOCK_H

#include "llvm/IR/PassManager.h"
#include "llvm/IR/BasicBlock.h"

class SplitBasicBlock : public llvm::PassInfoMixin<SplitBasicBlock>
{
    unsigned SplitNum; // number of pieces to split into

public:
    SplitBasicBlock() : SplitNum(2) {}
    explicit SplitBasicBlock(unsigned N) : SplitNum(N) {}

    llvm::PreservedAnalyses run(llvm::Function &F,
                                llvm::FunctionAnalysisManager &AM);

private:
    bool containsPHI(llvm::BasicBlock &BB);
    void split(llvm::BasicBlock *BB);
};

#endif