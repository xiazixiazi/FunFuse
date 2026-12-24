#ifndef OBFUSCATIONFILTER_H
#define OBFUSCATIONFILTER_H
// Port of the obf_pass header for the FunctionFusion (fuse pass) reproduction.
// FunctionFusion.cpp only uses the DEBUG_PRINT macro from this header.
// (shouldObfuscate is declared for source compatibility with the original
// project; the fuse plugin does not reference it, so no definition is linked.)

// define a micro MYDEBUG if allow the pass to output message
// #define MYDEBUG

#ifdef MYDEBUG
#define DEBUG_PRINT(...) __VA_ARGS__
#else
#define DEBUG_PRINT(...) ((void)0)
#endif

#include "llvm/IR/Function.h"

/// Returns true if the function should be obfuscated.
/// Decision is based on the environment variable OBF_FUNCS:
///   - unset or "*"           -> obfuscate all user functions
///   - comma-separated list   -> obfuscate only functions whose names match
/// Additionally, functions with certain linkage (e.g., declarations, intrinsics)
/// are always excluded (via isUserImplementedFunction).
bool shouldObfuscate(llvm::Function &F);

#endif
