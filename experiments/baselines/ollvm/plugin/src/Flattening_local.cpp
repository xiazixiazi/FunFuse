#include "llvm/IR/Function.h"
#include "llvm/Pass.h"
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/Transforms/IPO/PassManagerBuilder.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Transforms/Utils.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/Transforms/Utils.h"                        // 包含 mergereturn Pass
#include "llvm/Transforms/Utils/UnifyFunctionExitNodes.h" // 包含 mergereturn Pass 的头文件
#include "llvm/Transforms/Utils/LowerSwitch.h"
#include <vector>
#include <map>
#include <random>
#include <algorithm>
#include "Utils.h"
#include "Flattening_local.h"
#include "ObfuscationFilter.h"

using namespace llvm;

// static cl::opt<double> PArg("flat_ratio", cl::desc("Flattening ratio (0.0-1.0)"),
//                             cl::value_desc("double"), cl::init(0.5));
// 或使用自定义 clamp（如果编译器不支持 C++17）
template <typename T>
const T &my_clamp(const T &value, const T &low, const T &high)
{
    return (value < low) ? low : (high < value) ? high
                                                : value;
}

void Flattening_local::getAnalysisUsage(AnalysisUsage &AU) const
{
    AU.setPreservesCFG();
}
#ifdef MYDEBUG
static int a = 0;
#endif
bool Flattening_local::processFunction(Function &F)
{
#ifdef MYDEBUG
    errs() << "[+] Flattening local pass file name: " << F.getParent()->getName() << " function number: " << a << "\n";
    errs() << "[+] Flattening local pass" << a << " function_name: " << a << F.getName() << "\n";
    a++;
#endif

    // 1. 创建 Pass Manager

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
    FAM.registerPass([&]
                     { return PassInstrumentationAnalysis(); });
    FPM.run(F, FAM);

    for (auto &BB : F)
    {
        StringRef Name = BB.getName();
        // if (Name.startswith("NodeBlock") || Name.startswith("LeafBlock") || Name.startswith("NewDefault"))

        if (!Name.empty())
        {
            BB.setName(""); // clear the name
        }
    }

    // std::error_code ec1;
    // raw_fd_ostream outStream1("E:\\my_project\\obf_pass_main\\test\\input_dir\\tankfight_one_bc_process_obf_split_bb.ll", ec1);
    // if (ec1)
    // {
    //     errs() << "Cannot open output file: " << ec1.message() << "\n";
    //     // return 1;
    // }
    // F.getParent()->print(outStream1, nullptr);
    // // M.print(outStream, nullptr);
    // outStream1.close();

    // reqair evasion variable and phi node
    fixStack(F);
    // note: repair the phi first and the phi result is used in other block
    fixStack(F);

    // std::error_code ec;
    // raw_fd_ostream outStream("E:\\my_project\\obf_pass_main\\test\\input_dir\\tankfight_one_bc_process_obf_split_bb.ll", ec);
    // if (ec)
    // {
    //     errs() << "Cannot open output file: " << ec.message() << "\n";
    //     // return 1;
    // }
    // F.getParent()->print(outStream, nullptr);
    // // M.print(outStream, nullptr);
    // outStream.close();

    // 步骤1：收集候选基本块（排除入口块）
    std::vector<BasicBlock *> candidates;
    for (auto &BB : F)
    {
        if (&BB != &F.getEntryBlock())
        {
            candidates.push_back(&BB);
        }
    }

    // 步骤2：随机选择基本块
    std::mt19937 rng(std::random_device{}());
    std::shuffle(candidates.begin(), candidates.end(), rng);
    size_t selectNum = candidates.size() * ratio;
    SmallPtrSet<BasicBlock *, 16> selectedBB(candidates.begin(),
                                             candidates.begin() + selectNum);
    if (selectedBB.empty())
        return true;

    // 步骤3：创建分发块和状态变量
    LLVMContext &ctx = F.getContext();
    BasicBlock *dispatchBB = BasicBlock::Create(ctx, "", &F);
    // BasicBlock *dispatchBB = BasicBlock::Create(ctx, "dispatchBB", &F);
    AllocaInst *stateVar = new AllocaInst(Type::getInt32Ty(ctx), 0, "stateVar",
                                          F.getEntryBlock().getTerminator());

    // 步骤4：初始化分发器switch
    IRBuilder<> builder(dispatchBB);
    LoadInst *loadState = builder.CreateLoad(Type::getInt32Ty(ctx), stateVar);
    SwitchInst *swInst = builder.CreateSwitch(loadState, dispatchBB, selectedBB.size());

    // 步骤5：为选中块分配case编号
    std::map<BasicBlock *, int> caseMap;
    int caseNum = 0;
    for (auto *BB : selectedBB)
    {
        caseMap[BB] = ++caseNum;
        swInst->addCase(ConstantInt::get(Type::getInt32Ty(ctx), caseNum), BB);
    }

    // 步骤6：处理每个选中块的前驱
    for (auto *BB : selectedBB)
    {
        processBlock(BB, dispatchBB, stateVar, caseMap[BB]);
    }
    return true;
}

void Flattening_local::processBlock(BasicBlock *targetBB,
                                    BasicBlock *dispatchBB,
                                    Value *stateVar,
                                    int caseNum)
{
    LLVMContext &ctx = targetBB->getContext();

    // 收集需要处理的前驱
    SmallVector<BasicBlock *, 4> preds;
    for (auto *pred : predecessors(targetBB))
    {
        if (pred != dispatchBB)
        {
            preds.push_back(pred);
        }
    }

    for (auto *pred : preds)
    {
        // 创建桥接块
        BasicBlock *bridgeBB = BasicBlock::Create(ctx, "",
                                                  targetBB->getParent(), targetBB);
        // BasicBlock *bridgeBB = BasicBlock::Create(ctx, "bridge",
        //                                           targetBB->getParent(), targetBB);
        // 替换前驱块中所有指向 targetBB 的后继
        Instruction *term = pred->getTerminator();
        for (unsigned i = 0; i < term->getNumSuccessors(); ++i)
        {
            if (term->getSuccessor(i) == targetBB)
            {
                term->setSuccessor(i, bridgeBB);
            }
        }

        // 更新PHI节点（安全操作，即使没有PHI节点）
        targetBB->replacePhiUsesWith(pred, bridgeBB);

        // 配置桥接块
        IRBuilder<> builder(bridgeBB);
        builder.CreateStore(ConstantInt::get(Type::getInt32Ty(ctx), caseNum),
                            stateVar);
        builder.CreateBr(dispatchBB);
    }
}

PreservedAnalyses Flattening_local::run(Function &F, FunctionAnalysisManager &AM)
{
    if (!shouldObfuscate(F))
        return PreservedAnalyses::all();

    if (F.size() <= 6 || hasInlineAssembly(F) || hasExceptionHandling(F) || has_indirectbr(F))
    {
        return PreservedAnalyses::all();
    }

    bool changed = processFunction(F);

    return changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}