#ifndef _INDIRECTBRANCH_H_
#define _INDIRECTBRANCH_H_

#include "llvm/Passes/PassBuilder.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Pass.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/InstrTypes.h"
#include "llvm/IR/Constants.h"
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
#include "CryptoUtils.h"
#include "Utils.h"
#include <map>

using namespace llvm;

class IndirectBranch : public llvm::PassInfoMixin<IndirectBranch>
{
public:
    std::map<BasicBlock *, unsigned> bb_addr_idx_map;

    std::vector<BasicBlock *> bb_target_vector;
    CryptoUtils RandomEngine;

    // Constructor that reads configuration from JSON
    IndirectBranch()
    {
    }

    // New PM entry point
    llvm::PreservedAnalyses run(llvm::Module &M, llvm::ModuleAnalysisManager &AM);

    // Helper methods
    bool process(Function &F);
    void get_target_bb(Function &F);
    GlobalVariable *getIndirectTargets(Function &F, ConstantInt *EncKey);
};

#endif