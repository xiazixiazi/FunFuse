#ifndef FUNFUSE_UTILS_H
#define FUNFUSE_UTILS_H
// Port of the three helpers FunctionFusion.cpp needs from the obf_pass
// project's Utils.h/Utils.cpp, self-contained so the fuse plugin builds
// against stock LLVM 14 without the rest of obf_pass.
// Implementations: FusionUtils.cpp

#include "llvm/IR/Function.h"
#include <cstdint>

/// True for functions the fuse pass may process: not a declaration,
/// not an LLVM intrinsic, not linkonce_odr / available_externally.
bool isUserImplementedFunction(llvm::Function *F);

/// True if the function contains an indirectbr (unsupported by fusion).
bool has_indirectbr(llvm::Function &F);

/// 64-bit pseudo-random number used to shuffle candidate pairs.
uint64_t getRandomNumber();

#endif
