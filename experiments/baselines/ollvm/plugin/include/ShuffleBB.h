//===- ShuffleBB.h - Basic Block Shuffling Obfuscation pass ---------------===//
//
//                     The LLVM Compiler Infrastructure
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE.TXT for details.
//
//===----------------------------------------------------------------------===//

#ifndef _SHUFFLEBB_H_
#define _SHUFFLEBB_H_

#include "llvm/IR/PassManager.h"
#include "llvm/Pass.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Instructions.h"

#include "Utils.h"

using namespace llvm;

class SortBasicBlock : public llvm::PassInfoMixin<SortBasicBlock> {
public:
    PreservedAnalyses run(Function &F, FunctionAnalysisManager &AM);
    bool shuffleFunction(Function &F);
};

#endif