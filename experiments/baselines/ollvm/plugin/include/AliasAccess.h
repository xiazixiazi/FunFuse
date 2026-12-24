#ifndef _ALIASACCESS_H_
#define _ALIASACCESS_H_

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
#include "Utils.h"
#include <list>
#include <map>

using namespace std;
using namespace llvm;

class AliasAccess : public llvm::PassInfoMixin<AliasAccess>
{
public:
    double ratio;

    struct ElementPos {
        StructType* Type;
        unsigned Index;
    };
    struct ReferenceNode {
        AllocaInst* alloc_inst;
        bool IsRaw;
        unsigned Id;
        std::map<AllocaInst*, ElementPos> RawInsts_map;
        std::map<unsigned, ReferenceNode*> Edges_map;
        std::map<AllocaInst*, std::vector<unsigned>> Path_map;
    };

    // Constructor remains the same (expects configuration)
    AliasAccess(): ratio(1.0) {}

    explicit AliasAccess(double ratio): ratio(ratio) {}

    // New PM entry point
    llvm::PreservedAnalyses run(llvm::Module& M, llvm::ModuleAnalysisManager& AM);

    // Helper methods (unchanged)
    bool process(Function& F);
    Function* buildGetterFunction(Module& M, StructType* ST, unsigned Index);
};

#endif