//===- ShuffleFun.cpp - Function Shuffling Obfuscation pass ---------------===//
//
//                     The LLVM Compiler Infrastructure
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE.TXT for details.
//
//===----------------------------------------------------------------------===//

#include "ShuffleFun.h"
#include "ObfuscationFilter.h"
// #include "llvm/Transforms/Scalar.h"
// #include "CryptoUtils.h"
#include <algorithm>
#include <random>


#define DEBUG_TYPE "shufflefun"

using namespace llvm;

PreservedAnalyses SortFunctions::run(Module &M, ModuleAnalysisManager &AM)
{
#ifdef MYDEBUG
    errs() << "[+] ShuffleFun pass file name->" <<M.getName() << "\n";
#endif
    bool Changed = shuffleFunctions(M);
    // The pass modifies the module (function order), so preserve nothing.
    return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

bool SortFunctions::shuffleFunctions(Module &M)
{
    std::vector<Function *> funclist;

    // Collect all functions (skip declarations? Original includes all)
    for (Function &F : M)
    {
        // Optionally skip declarations if you want only those with bodies
        // if (F.isDeclaration()) continue;
        funclist.push_back(&F);
    }

    if (funclist.size() <= 1)
        return false;

    // Use modern random shuffle (C++11)
    std::shuffle(funclist.begin(), funclist.end(),
                 std::mt19937{std::random_device{}()});

    // Reorder functions: move each after the first one (or before)
    Function *Base = funclist[0];
    for (size_t i = 1; i < funclist.size(); ++i)
    {
        moveFunctionBefore(funclist[i], Base);
        // After moving, the relative order inside the list changes.
        // A simpler approach: move after previous one:
        // moveFunctionAfter(funclist[i], funclist[i-1]);
        // But original logic: move all after Base.
    }

    return true;
}

bool SortFunctions::moveFunctionBefore(Function *FA, Function *FB)
{
    // Move FA right before FB in the module's function list
    FB->getParent()->getFunctionList().splice(
        FB->getIterator(),
        FB->getParent()->getFunctionList(),
        FA->getIterator());
    return true;
}

bool SortFunctions::moveFunctionAfter(Function *FA, Function *FB)
{
    // Move FA right after FB
    FB->getParent()->getFunctionList().splice(
        ++FB->getIterator(),
        FB->getParent()->getFunctionList(),
        FA->getIterator());
    return true;
}