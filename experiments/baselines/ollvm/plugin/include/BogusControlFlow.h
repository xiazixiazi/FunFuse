#ifndef BOGUSCONTROLFLOW_H
#define BOGUSCONTROLFLOW_H

#include "llvm/IR/PassManager.h"
using namespace llvm;
class BogusControlFlow : public PassInfoMixin<BogusControlFlow>
{
public:
    double ratio;
    BogusControlFlow() : ratio(1.0) { srand(time(nullptr)); }
    explicit BogusControlFlow(double ratio) : ratio(ratio) { srand(time(nullptr)); }

    PreservedAnalyses run(Function &F, FunctionAnalysisManager &AM);

private:
    Value *createBogusCmp(BasicBlock *insertAfter);
    void bogus(BasicBlock *entryBB);
};

#endif
