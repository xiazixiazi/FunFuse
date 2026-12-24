#include "llvm/ADT/Statistic.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Type.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/Local.h"
#include "llvm/Support/CommandLine.h"
#include "CrossFunctionControlFlow.h"
#include "ObfuscationFilter.h"

#include <map>
#include <set>
#include <vector>
#include <random>
#include <queue>

using namespace llvm;
using std::vector;

namespace llvm
{
  void fixStack(Function &F); // forward declaration if needed
}

// Random generator (kept as global for simplicity)
std::mt19937 rng;

PreservedAnalyses CrossFunctionControlFlowObfuscationPass::run(Module &M, ModuleAnalysisManager &AM)
{

  // Initialize random seed once
  static bool seeded = false;
  if (!seeded)
  {
    rng.seed(std::random_device()());
    seeded = true;
  }

  bool modified = false;
  for (Function &F : M)
  {
    if (F.getName().endswith("_fusion") && !F.isDeclaration() && F.arg_size() > 0)
    {
      Argument *lastArg = &*(F.arg_end() - 1);
      if (lastArg && lastArg->getType()->isIntegerTy(1))
      {
        // i1 control byte
#if defined(MYDEBUG)
        errs() << "[function fuse process CFG]: " << F.getName() << "\n";
#endif
        modified |= obfuscateCrossFunctionControlFlow(F);
      }
    }
  }

  return modified ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

void CrossFunctionControlFlowObfuscationPass::collectReachableBlocks(BasicBlock *start, std::vector<BasicBlock *> &blocks)
{
  std::set<BasicBlock *> visited;
  std::queue<BasicBlock *> q;
  q.push(start);
  visited.insert(start);

  while (!q.empty())
  {
    BasicBlock *bb = q.front();
    q.pop();
    blocks.push_back(bb);

    Instruction *term = bb->getTerminator();
    for (unsigned i = 0; i < term->getNumSuccessors(); i++)
    {
      BasicBlock *succ = term->getSuccessor(i);
      if (visited.find(succ) == visited.end())
      {
        visited.insert(succ);
        q.push(succ);
      }
    }
  }
}

bool CrossFunctionControlFlowObfuscationPass::obfuscateCrossFunctionControlFlow(Function &F)
{
  fixStack(F);
  fixStack(F);

  // 获取控制字节参数 (i1)
  Argument *ctrlByte = &*(F.arg_end() - 1);

  BasicBlock &entryBB = F.getEntryBlock();
  BranchInst *entryBranch = dyn_cast<BranchInst>(entryBB.getTerminator());
  if (!entryBranch || !entryBranch->isConditional())
  {
    errs() << "入口基本块没有条件分支，跳过混淆\n";
    return false;
  }

  if (entryBranch->getNumSuccessors() != 2)
  {
    errs() << "入口分支不是两个后继，跳过混淆\n";
    return false;
  }

  BasicBlock *func1Entry = entryBranch->getSuccessor(0);
  BasicBlock *func2Entry = entryBranch->getSuccessor(1);

  std::vector<BasicBlock *> func1Blocks;
  collectReachableBlocks(func1Entry, func1Blocks);

  std::vector<BasicBlock *> func2Blocks;
  collectReachableBlocks(func2Entry, func2Blocks);

  if (func1Blocks.size() < 2 || func2Blocks.size() < 2)
  {
    errs() << "基本块数量不足，跳过混淆\n";
    return false;
  }

#ifdef MYDEBUG
   errs()<< "find " << func1Blocks.size() << " func1 basic block and " << func2Blocks.size() << " func2 basic block.\n";
#endif

  std::uniform_int_distribution<int> blockDist(0, 3);
  std::uniform_int_distribution<int> bitDist(1, 7);

  bool modified = false;

  // 处理 func1 基本块
  for (BasicBlock *BB : func1Blocks)
  {
    if (blockDist(rng) == 0)
    {
      BasicBlock *crossTarget = func2Blocks[std::uniform_int_distribution<int>(0, func2Blocks.size() - 1)(rng)];
      if (splitAndCrossObfuscate(BB, crossTarget, ctrlByte, bitDist(rng), false))
        modified = true;
    }
  }

  // 处理 func2 基本块
  for (BasicBlock *BB : func2Blocks)
  {
    if (blockDist(rng) == 0)
    {
      BasicBlock *crossTarget = func1Blocks[std::uniform_int_distribution<int>(0, func1Blocks.size() - 1)(rng)];
      if (splitAndCrossObfuscate(BB, crossTarget, ctrlByte, bitDist(rng), true))
        modified = true;
    }
  }

  return modified;
}

bool CrossFunctionControlFlowObfuscationPass::splitAndCrossObfuscate(BasicBlock *originalBB, BasicBlock *crossTarget,
                                                                     Argument *ctrlByte, int controlBit, bool isFunc2Source)
{
  if (originalBB->size() <= 1)
    return false;

  auto splitPoint = originalBB->begin();
  std::advance(splitPoint, originalBB->size() / 2);
  while (splitPoint != originalBB->begin() && splitPoint->isTerminator())
    --splitPoint;

  BasicBlock *secondPart = llvm::SplitBlock(originalBB, &*splitPoint, (DomTreeUpdater *)nullptr, nullptr, nullptr, "abcdef", false);
  secondPart->setName("");
  if (!secondPart)
    return false;

  // std::error_code ec1;
  // raw_fd_ostream outStream1("E:\\my_project\\obf_pass_main\\test\\input_dir\\tankfight_one_bc_process_obf_split_bb.ll", ec1);
  // if (ec1)
  // {
  //   errs() << "Cannot open output file: " << ec1.message() << "\n";
  //   // return 1;
  // }
  // // F.getParent()->print(outStream1, nullptr);
  // originalBB->getModule()->print(outStream1, nullptr);
  // // M.print(outStream1, nullptr);
  // outStream1.close();

  std::string bb_name(originalBB->getName().str());
  // originalBB->setName(bb_name + "_part1");
  // secondPart->setName(bb_name + "_part2");

  IRBuilder<> builder(originalBB);
  Instruction *termInst = originalBB->getTerminator();

  if (termInst)
  {
    // Extract bit from control byte (i1 → i8 extension then shift)
    Value *ctrlByteI8 = builder.CreateZExt(ctrlByte, Type::getInt8Ty(originalBB->getContext()), "ctrl_byte_i8");
    Value *shifted = builder.CreateLShr(
        ctrlByteI8,
        ConstantInt::get(Type::getInt8Ty(originalBB->getContext()), controlBit));
    Value *bitValue = builder.CreateAnd(
        shifted,
        ConstantInt::get(Type::getInt8Ty(originalBB->getContext()), 1));
    Value *condition = builder.CreateICmpNE(
        bitValue,
        ConstantInt::get(Type::getInt8Ty(originalBB->getContext()), 0));

    BasicBlock *originalTarget = termInst->getSuccessor(0);
    BranchInst *newBranch = builder.CreateCondBr(condition, crossTarget, originalTarget);
    termInst->eraseFromParent();
    return true;
  }

  return false;
}
