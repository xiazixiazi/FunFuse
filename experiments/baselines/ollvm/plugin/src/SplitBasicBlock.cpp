#include "llvm/IR/PassManager.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Support/raw_ostream.h"
#include <vector>
#include "SplitBasicBlock.h"
#include "ObfuscationFilter.h"
using namespace llvm;

// Command-line option for number of blocks to split into (default 2)
// static cl::opt<int> splitNum("split_num", cl::init(2),
//                              cl::desc("Split <split_num> time(s) each BB"));

bool SplitBasicBlock::containsPHI(BasicBlock &BB)
{
  for (Instruction &I : BB)
  {
    if (isa<PHINode>(&I))
      return true;
  }
  return false;
}

void SplitBasicBlock::split(BasicBlock *BB)
{
  // Compute size of each piece (ceil(original_size / splitNum))
  int splitSize = BB->size() / SplitNum;

  for (int i = 1; i < SplitNum; ++i)
  {
    BasicBlock *curBB = BB;
    int cnt = 0;
    for (Instruction &I : *curBB)
    {
      if (cnt++ == splitSize)
      {
        // Split after the current instruction
        curBB = curBB->splitBasicBlock(&I);
        break;
      }
    }
  }
  // errs()<<"[+] SplitBasicblock pass <-function->:"<< BB->getParent()->getName()<< " <-basicblock->: "<<BB->getName()<< "->"<<SplitNum<<" parts\n";
}

PreservedAnalyses SplitBasicBlock::run(Function &F, FunctionAnalysisManager &AM)
{
   DEBUG_PRINT(errs() << "[+] SplitBasicBlock_function_pass file name->" << F.getParent()->getName() << "\n");
  DEBUG_PRINT(errs() << "[+] SplitBasicBlock_function_pass function name->" << F.getName() << "\n");
  if (!shouldObfuscate(F))
    return PreservedAnalyses::all();
  // 1. Collect all original basic blocks
  std::vector<BasicBlock *> origBB;
  for (BasicBlock &BB : F)
  {
    if (&BB==&F.getEntryBlock())
      continue;

    int i = 0;
    bool phi_node_flag = false;
    // if (!containsPHI(BB));
    for (Instruction &I : BB)
    {
      if (isa<PHINode>(I))
      {
        phi_node_flag = true;
        continue;
      }
      i++;
    }
    if (i > 30 && !phi_node_flag)
      origBB.push_back(&BB);
  }

  // 2. Split each block that does not contain PHI nodes
  for (BasicBlock *BB : origBB)
  {
      split(BB);
  }
  

  // The function was modified (CFG changed)
  return PreservedAnalyses::none();
}
