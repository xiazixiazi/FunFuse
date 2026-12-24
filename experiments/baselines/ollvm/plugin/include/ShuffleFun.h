//===- ShuffleFun.h - Function Shuffling Obfuscation pass -----------------===//
//
//                     The LLVM Compiler Infrastructure
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE.TXT for details.
//
//===----------------------------------------------------------------------===//

#ifndef _SHUFFLEFUN_H_
#define _SHUFFLEFUN_H_

#include "llvm/IR/PassManager.h"
#include "llvm/Pass.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Function.h"

#include <list>
#include <random>

using namespace llvm;

class SortFunctions : public llvm::PassInfoMixin<SortFunctions>
{
public:
    // New PM entry point
    llvm::PreservedAnalyses run(llvm::Module& M, llvm::ModuleAnalysisManager& AM);

    // Helper methods
    bool shuffleFunctions(Module& M);
    bool moveFunctionBefore(Function* FA, Function* FB);
    bool moveFunctionAfter(Function* FA, Function* FB);
};

#endif