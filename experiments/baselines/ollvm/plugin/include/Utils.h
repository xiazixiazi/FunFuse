#ifndef __UTILS_H__
#define __UTILS_H__

#include "llvm/IR/Function.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Instructions.h"
using namespace llvm;

// #define INIT_CONTEXT(F) CONTEXT=&F.getContext()
// #define TYPE_I32 Type::getInt32Ty(*CONTEXT)
// #define CONST_I32(V) ConstantInt::get(TYPE_I32, V, false)
// #define CONST(T, V) ConstantInt::get(T, V)

// extern llvm::LLVMContext *CONTEXT;

namespace llvm{
    void fixStack(Function &F);
    BasicBlock* createCloneBasicBlock(BasicBlock *BB);
}

bool isUserImplementedFunction(llvm::Function* F);
std::string FormatString(const char* format, ...);

#define APPEND_LOG(log_flag, strLog, strTmp) \
    do { \
        if (log_flag) { \
            strLog += strTmp; \
        } \
    } while (0)

uint64_t getRandomNumber();
void getRandomNoRepeat(unsigned upper_bound, unsigned size, std::vector<unsigned>& result);

void LowerConstantExpr(llvm::Function& F);
bool saveModuleToFile(llvm::Module &M, const std::string &Filename);

bool hasExceptionHandling(llvm::Function &F) ;
bool hasInvokeInst(const llvm::Function &F);
bool hasInlineAssembly(llvm::Function &F) ;
bool has_indirectbr(llvm::Function&);

// LLVM_DEPRECATED("use isAllocaUsedBySpecialInsts(Instruction&) instead",
//                 "isAllocaUsedBySpecialInsts")
[[deprecated("use isAllocaUsedBySpecialInsts(Instruction&) instead")]]
bool isAllocaUsedBySpecialInsts(AllocaInst *AI);
bool isAllocaUsedBySpecialInsts(Instruction &);
bool hasLocalEscapeInEntry(const llvm::Function &F);


void stripCommas(std::string &s);

void dumpModuleToFile(llvm::Module &M, const std::string &filename) ;
bool isItemInList(const std::string& item, const std::string& list);
std::vector<std::string> pickNPasses(const std::vector<std::string> &pool, unsigned N, unsigned seed);
#endif