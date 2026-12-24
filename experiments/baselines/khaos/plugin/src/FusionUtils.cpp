//===- FusionUtils.cpp - helpers for FunctionFusion (LLVM 14 port) --------===//
//
// Port of the three helpers FunctionFusion.cpp needs from the obf_pass
// project's Utils.cpp, made self-contained so the fuse plugin builds
// against stock LLVM 14 without the rest of obf_pass.
//
//===----------------------------------------------------------------------===//

#include "Utils.h"

#include "llvm/IR/GlobalValue.h"
#include "llvm/IR/Instructions.h"

#include <cstdlib>

using namespace llvm;

bool isUserImplementedFunction(Function *F)
{
    if (F->isDeclaration())
        return false;

    if (F->getName().startswith("llvm."))
        return false;

    if (F->hasAvailableExternallyLinkage())
        return false;

    // define linkonce_odr dso_local i32 @_vfprintf_l(...)
    if (F->getLinkage() == GlobalValue::LinkOnceODRLinkage)
        return false;

    return true;
}

bool has_indirectbr(Function &F)
{
    for (auto &BB : F)
        for (auto &I : BB)
            if (isa<IndirectBrInst>(&I))
                return true;
    return false;
}

uint64_t getRandomNumber()
{
    return (((uint64_t)rand()) << 32) | ((uint64_t)rand());
}
