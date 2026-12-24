#include "llvm/IR/Function.h"
#include "llvm/Pass.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
using namespace llvm;

class Flattening_local : public PassInfoMixin<Flattening_local>
{
public:
    double ratio;
    Flattening_local(double bb_radio): ratio(bb_radio) {}

    void getAnalysisUsage(AnalysisUsage &AU) const;

    PreservedAnalyses run(Function &F, FunctionAnalysisManager &AM);

private:
    bool processFunction(Function &F);
    void processBlock(BasicBlock *BB, BasicBlock *dispatchBB, Value *stateVar, int caseNum);
};