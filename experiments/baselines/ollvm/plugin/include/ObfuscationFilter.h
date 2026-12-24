#ifndef OBFUSCATIONFILTER_H
#define OBFUSCATIONFILTER_H
#include <iostream>
//define a micro MYDEBUG if allow the pass to output message

// #define MYDEBUG


#ifdef MYDEBUG
#define DEBUG_PRINT(...)  __VA_ARGS__
#else
#define DEBUG_PRINT(...) ((void)0)
#endif

#include "llvm/IR/Function.h"

/// Returns true if the function should be obfuscated.
/// Decision is based on the environment variable OBF_FUNCS:
///   - unset or "*"           -> obfuscate all user functions
///   - comma‑separated list   -> obfuscate only functions whose names match
/// Additionally, functions with certain linkage (e.g., declarations, intrinsics)
/// are always excluded (via isUserImplementedFunction).
bool shouldObfuscate(llvm::Function &F);

#endif