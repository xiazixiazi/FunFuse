
#include "llvm/IR/Function.h"
#include "llvm/Pass.h"
// #include "llvm/IR/LegacyPassManager.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Transforms/IPO/PassManagerBuilder.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Transforms/Utils.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Transforms/Utils/Local.h"
#include "llvm/Transforms/Utils.h"                        // 包含 mergereturn Pass
#include "llvm/Transforms/Utils/UnifyFunctionExitNodes.h" // 包含 mergereturn Pass 的头文件
#include "llvm/Transforms/Utils/LowerSwitch.h"
#include "llvm/Analysis/LoopInfo.h"
// #include "llvm/Analysis/LoopAnalysisManager.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
// #include "SplitBasicBlock.h"
#include "ObfuscationFilter.h"
#include "Flattening.h"

#include "Utils.h"
#include <vector>
#include <cstdlib>
#include <ctime>
#include <string>
using namespace llvm;
using std::vector;

#ifdef MYDEBUG
    static int a=0;
#endif

#define INIT_CONTEXT(F) CONTEXT=&F.getContext()
#define TYPE_I32 Type::getInt32Ty(*CONTEXT)
#define CONST_I32(V) ConstantInt::get(TYPE_I32, V, false)
#define CONST(T, V) ConstantInt::get(T, V)

extern llvm::LLVMContext *CONTEXT;

bool flatten(Function &F, FunctionAnalysisManager& AM)
{

#ifdef MYDEBUG
    errs() << "[+] Flattening_pass file name: "<< F.getParent()->getName() <<" function number: " <<a<< "\n";
    errs() << "[+] Flattening_pass function_name: " << F.getName() << "\n";
    a++; 
    // if (a == 40)
    // {
    //     if (saveModuleToFile(*F.getParent(), "E:/my_project/obf_pass_main/test/output_dir/flattening_test.ll"))
    //     {
    //         llvm::errs() << "Module saved successfully.\n";
    //     }
    // }
#endif
    INIT_CONTEXT(F);
    // 基本块数量不超过6则无需平坦化

    FunctionPassManager FPM;
    FPM.addPass(UnifyFunctionExitNodesPass());
    FPM.addPass(LowerSwitchPass());

    PassBuilder PB;
    LoopAnalysisManager LAM;
    FunctionAnalysisManager FAM;
    CGSCCAnalysisManager CGAM;
    ModuleAnalysisManager MAM;
    PB.registerLoopAnalyses(LAM);
    PB.registerFunctionAnalyses(FAM);
    PB.registerCGSCCAnalyses(CGAM);
    PB.registerModuleAnalyses(MAM);
    PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

    // 注册 PassInstrumentationAnalysis
    FAM.registerPass([&] { return PassInstrumentationAnalysis(); });
    FPM.run(F, FAM);

    fixStack(F);
    fixStack(F);
    // Lower switch
    // 调用 Lower switch 会导致崩溃，解决方法未知
    // FunctionPass *pass = createLowerSwitchPass();
    // pass->runOnFunction(F);
    // 将除入口块（第一个基本块）以外的基本块保存到一个 vector 容器中，便于后续处理
    // 首先保存所有基本块
    vector<BasicBlock *> origBB;
    for (BasicBlock &BB : F)
    {
        origBB.push_back(&BB);
    }
    // 从vector中去除第一个基本块
    origBB.erase(origBB.begin());
    BasicBlock &entryBB = F.getEntryBlock();
    // 如果第一个基本块的末尾是条件跳转，单独分离
    if (BranchInst *br = dyn_cast<BranchInst>(entryBB.getTerminator()))
    {
        if (br->isConditional())
        {
            BasicBlock *newBB = entryBB.splitBasicBlock(br, "newBB");
            origBB.insert(origBB.begin(), newBB);
        }
    }

    // 创建分发块和返回块
    BasicBlock *dispatchBB = BasicBlock::Create(*CONTEXT, "dispatchBB", &F, &entryBB);
    BasicBlock *returnBB = BasicBlock::Create(*CONTEXT, "returnBB", &F, &entryBB);
    BranchInst::Create(dispatchBB, returnBB);
    entryBB.moveBefore(dispatchBB);
    // 去除第一个基本块末尾的跳转
    entryBB.getTerminator()->eraseFromParent();
    // 使第一个基本块跳转到dispatchBB
    BranchInst *brDispatchBB = BranchInst::Create(dispatchBB, &entryBB);

    // 在入口块插入alloca和store指令创建并初始化switch变量，初始值为随机值
    int randNumCase = rand();
    AllocaInst *swVarPtr = new AllocaInst(TYPE_I32, 0, "swVar.ptr", brDispatchBB);
    new StoreInst(CONST_I32(randNumCase), swVarPtr, brDispatchBB);
    // 在分发块插入load指令读取switch变量
    LoadInst *swVar = new LoadInst(TYPE_I32, swVarPtr, "swVar", false, dispatchBB);
    // 在分发块插入switch指令实现基本块的调度
    BasicBlock *swDefault = BasicBlock::Create(*CONTEXT, "swDefault", &F, returnBB);
    BranchInst::Create(returnBB, swDefault);
    SwitchInst *swInst = SwitchInst::Create(swVar, swDefault, 0, dispatchBB);
    // 将原基本块插入到返回块之前，并分配case值
    for (BasicBlock *BB : origBB)
    {
        BB->moveBefore(returnBB);
        swInst->addCase(CONST_I32(randNumCase), BB);
        randNumCase = rand();
    }

    // 在每个基本块最后添加修改switch变量的指令和跳转到返回块的指令
    for (BasicBlock *BB : origBB)
    {
        // retn BB
        if (BB->getTerminator()->getNumSuccessors() == 0)
        {
            continue;
        }
        // 非条件跳转
        else if (BB->getTerminator()->getNumSuccessors() == 1)
        {
            BasicBlock *sucBB = BB->getTerminator()->getSuccessor(0);
            BB->getTerminator()->eraseFromParent();
            ConstantInt *numCase = swInst->findCaseDest(sucBB);
            new StoreInst(numCase, swVarPtr, BB);
            BranchInst::Create(returnBB, BB);
        }
        // 条件跳转
        else if (BB->getTerminator()->getNumSuccessors() == 2)
        {
            ConstantInt *numCaseTrue = swInst->findCaseDest(BB->getTerminator()->getSuccessor(0));
            ConstantInt *numCaseFalse = swInst->findCaseDest(BB->getTerminator()->getSuccessor(1));
            BranchInst *br = cast<BranchInst>(BB->getTerminator());
            SelectInst *sel = SelectInst::Create(br->getCondition(), numCaseTrue, numCaseFalse, "", BB->getTerminator());
            BB->getTerminator()->eraseFromParent();
            new StoreInst(sel, swVarPtr, BB);
            BranchInst::Create(returnBB, BB);
        }
    }
    fixStack(F);
    return true;
}

PreservedAnalyses Flattening::run(Function &F, FunctionAnalysisManager &AM)
{
    if (!shouldObfuscate(F))
        return PreservedAnalyses::all();

    if (F.size() <= 6 ||hasInlineAssembly(F)||hasExceptionHandling(F))
    {
        return PreservedAnalyses::all();
    }
    return flatten(F, AM) ? PreservedAnalyses::none() : PreservedAnalyses::all();
}
