#ifndef _LINEAR_MBA_H_
#define _LINEAR_MBA_H_

#include "llvm/Passes/PassBuilder.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Pass.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/InstrTypes.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Type.h"
#include "llvm/ADT/Statistic.h"
#include "llvm/IR/GlobalValue.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/CodeGen/ISDOpcodes.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Support/Debug.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Transforms/IPO.h"
#include "Utils.h"

using namespace std;
using namespace llvm;

struct BitwiseTerm {
    int TruthTable[4];
    Value* (*Builder)(IRBuilder<>&, Value*, Value*);
};

struct LinearMBATerm {
    BitwiseTerm* TermInfo;
    int64_t Coefficient;
};

class LinearMBA : public llvm::PassInfoMixin<LinearMBA>
{
public:
    double ratio=0.02;
    // Constructor that reads configuration from JSON
    LinearMBA() { }
    LinearMBA(double ratio):ratio(ratio) { }
    // New PM entry point
    PreservedAnalyses run(Function &F, FunctionAnalysisManager &AM);

    // Helper methods
    void process(Function& F);
    void randomSelectTerms(std::vector<LinearMBATerm>& SelectedTerms);
    void calcCoefficients(std::vector<LinearMBATerm>& SelectedTerms);
    Value* buildLinearMBA(BinaryOperator* OriginalInsn, std::vector<LinearMBATerm>& Terms);
    bool processAt(Instruction& Insn);
};

#endif