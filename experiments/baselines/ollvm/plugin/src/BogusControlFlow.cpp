#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/IR/DebugInfo.h"

#include "Utils.h" // Provides TYPE_I32, CONST_I32, createCloneBasicBlock, etc.
#include <vector>
#include <cstdlib>
#include <ctime>
#include <random>
#include "BogusControlFlow.h"
#include "ObfuscationFilter.h"
using namespace llvm;

//------------------------------------------------------------------------------
// Create a comparison that is always true:
//   (y < 10) || ((x * (x+1)) % 2 == 0)
// where x and y are global variables initialized to 0.
//------------------------------------------------------------------------------
Value *BogusControlFlow::createBogusCmp(BasicBlock *target_basic_block)
{
    Module *M = target_basic_block->getModule();
    LLVMContext &Ctx = M->getContext();
    IntegerType *int32_type = Type::getInt32Ty(Ctx);

    // Create or reuse global variables "x" and "y"
    GlobalVariable *xptr = M->getGlobalVariable("x"); // ① 查找名为 "x" 的全局变量
    if (!xptr)
    {                                                          // ② 如果没找到
        xptr = new GlobalVariable(                             // ③ 新建一个全局变量
            *M,                                                // 所属模块
            int32_type,                                        // 类型：i32
            false,                                             // 不是常量
            GlobalValue::CommonLinkage,                        // 链接类型：Common（允许弱定义合并）
            ConstantInt::get(Type::getInt32Ty(Ctx), 0, false), // 初始值：0
            "x"                                                // 变量名
        );
    }
    GlobalVariable *yptr = M->getGlobalVariable("y");
    if (!yptr)
    {
        yptr = new GlobalVariable(*M, int32_type, false, GlobalValue::CommonLinkage,
                                  ConstantInt::get(Type::getInt32Ty(Ctx), 0, false), "y");
    }

    IRBuilder<> Builder(target_basic_block);
    LoadInst *x = Builder.CreateLoad(int32_type, xptr);
    LoadInst *y = Builder.CreateLoad(int32_type, yptr);

    // cond1 = y < 10
    Value *cond1 = Builder.CreateICmpSLT(y, ConstantInt::get(Type::getInt32Ty(Ctx), 10, false));
    // compute x * (x+1) % 2 == 0
    Value *x_plus_1 = Builder.CreateAdd(x, ConstantInt::get(Type::getInt32Ty(Ctx), 1, false));
    Value *prod = Builder.CreateMul(x, x_plus_1);
    Value *rem = Builder.CreateURem(prod, ConstantInt::get(Type::getInt32Ty(Ctx), 2, false));
    Value *cond2 = Builder.CreateICmpEQ(rem, ConstantInt::get(Type::getInt32Ty(Ctx), 0, false));

    return Builder.CreateOr(cond1, cond2);
}

//------------------------------------------------------------------------------
// Apply bogus control flow to a single basic block.
//------------------------------------------------------------------------------
void BogusControlFlow::bogus(BasicBlock *entryBB)
{

    // 1. Split the block into three parts: entryBB, bodyBB, endBB.
    //    All PHI nodes stay in entryBB (splitBasicBlock moves them automatically).

    // errs()<<*entryBB->getModule()<<"\n";

    BasicBlock *bodyBB = entryBB->splitBasicBlock(entryBB->getFirstNonPHI(), "");

    BasicBlock *endBB = bodyBB->splitBasicBlock(bodyBB->getTerminator(), "");


    // 2. Clone bodyBB -> cloneBB
    BasicBlock *cloneBB = createCloneBasicBlock(bodyBB);

    // errs()<<*entryBB->getModule()<<"\n";

    // 3. Remove original terminators
    entryBB->getTerminator()->eraseFromParent();
    bodyBB->getTerminator()->eraseFromParent();
    cloneBB->getTerminator()->eraseFromParent();

    // errs()<<*entryBB->getModule()<<"\n";
    // 4. Create always‑true conditions
    Value *cond1 = createBogusCmp(entryBB);
    Value *cond2 = createBogusCmp(bodyBB);

    // 5. Insert conditional branches
    BranchInst::Create(bodyBB, cloneBB, cond1, entryBB);
    BranchInst::Create(endBB, cloneBB, cond2, bodyBB);
    BranchInst::Create(bodyBB, cloneBB); // cloneBB → bodyBB (unconditional)

    // errs()<<*entryBB->getModule()<<"\n";
    // errs()<< *entryBB->getParent()<<"\n";
}

//------------------------------------------------------------------------------
// Main entry point for the pass.
//------------------------------------------------------------------------------
PreservedAnalyses BogusControlFlow::run(Function &F, FunctionAnalysisManager &AM)
{
    // return PreservedAnalyses::all();


    // Remove all debug info from the module before processing
    llvm::StripDebugInfo(*F.getParent());

    if (!shouldObfuscate(F))
        return PreservedAnalyses::all();
    // errs()<<F<<"\n";
// goto label1;
    if (F.size() <= 6 || hasInlineAssembly(F) || hasExceptionHandling(F)||has_indirectbr(F)||hasLocalEscapeInEntry(F))
    {
        return PreservedAnalyses::all();
    }

#ifdef MYDEBUG
    errs() << "[+] BogusControlFlow on file name: " << F.getParent()->getName() << "\n";
    errs() << "[+] BogusControlFlow on function name: " << F.getName() << "\n";
#endif
// label1:
    fixStack(F);
    fixStack(F);

    // Collect all current basic blocks (the list changes after each iteration)
    // Set up a random number generator (do this once, outside the loop)
    std::mt19937 gen(10); // seed for reproducibility; use std::random_device{} for true randomness
    std::uniform_real_distribution<double> dist(0.0, 1.0);
    std::vector<BasicBlock *> origBBs;

    for (BasicBlock &BB : F)
    {

        // v3: enable the original selection condition so that `ratio`
        // (0.3 by default) actually controls the per-basic-block probability.
        if (dist(gen) <= ratio && BB.size() > 10 && &BB != &F.getEntryBlock())

            origBBs.push_back(&BB);
    }

    for (BasicBlock *BB : origBBs)
    {
#ifdef MYDEBUG
        errs() << "[+] BogusControlFlow on basic block: " << BB->getName() << "\n";
#endif
        bogus(BB);
    }

    // std::error_code ec;
    // raw_fd_ostream outStream("E:\\my_project\\obf_pass_main\\test\\input_dir\\tankfight_one_bc_process_obf_split_bb.ll", ec);
    // if (ec)
    // {
    //   errs() << "Cannot open output file: " << ec.message() << "\n";
    //   // return 1;
    // }
    // F.getParent()->print(outStream, nullptr);
    // // M.print(outStream, nullptr);
    // outStream.close();

    // The function was modified (CFG and instructions changed)
    return PreservedAnalyses::none();
}
