//===- ShuffleBB.cpp - Basic Block Shuffling Obfuscation pass -------------===//
//
//                     The LLVM Compiler Infrastructure
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE.TXT for details.
//
//===----------------------------------------------------------------------===//

#include "ShuffleBB.h"

#include "CryptoUtils.h"
#include "ObfuscationFilter.h"

using namespace llvm;

PreservedAnalyses SortBasicBlock::run(Function &F, FunctionAnalysisManager &AM)
{
#ifdef MYDEBUG
    errs() << "[+] Shuffle BB pass file name->" << F.getParent()->getName() << "\n";
    errs() << "[+] Shuffle BB pass function name->" << F.getName() << "\n";
#endif
    if (!shouldObfuscate(F))
        return PreservedAnalyses::all();
    bool Changed = shuffleFunction(F);
    return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

bool SortBasicBlock::shuffleFunction(Function &F)
{
    std::vector<BasicBlock *> origBB;
    BasicBlock *firstBB = &F.getEntryBlock(); // first basic block of the function

    // Save all original BBs
    for (BasicBlock &BB : F)
    {
        origBB.push_back(&BB);
    }

    // Nothing to shuffle if <= 1 block
    if (origBB.size() <= 1)
    {
        return false;
    }

    // Remove first BB (it must remain at the top)
    origBB.erase(origBB.begin());

    // Random permutation of the remaining blocks
    for (unsigned int i = origBB.size() - 1; i > 0; i--)
    {
        std::swap(origBB[i], origBB[cryptoutils->get_uint32_t() % (i + 1)]);
    }

    // Reorder blocks in the function (visually, no effect on execution)
    for (BasicBlock *bb : origBB)
    {
        bb->moveAfter(firstBB);
    }

    return true;
}