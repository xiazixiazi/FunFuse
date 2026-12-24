//===- Utils.h ------------------------------------------------*- C++ -*-===//
//
// Reconstructed Khaos utilities for the FunSp evaluation port.
//
// Upstream Khaos patches llvm/include/llvm/IR/Function.h to add
// isKhaosFunction()/setKhaosFunction()/setONL()/getONL() methods. To avoid
// patching LLVM, this port reimplements them as free functions backed by
// string function attributes ("khaos", "onl"). Fis.cpp call sites are
// adapted accordingly (see results/patches/khaos_port.patch).
//
//===----------------------------------------------------------------------===//
#ifndef LLVM_TRANSFORMS_KHAOS_UTILS_H
#define LLVM_TRANSFORMS_KHAOS_UTILS_H

#include "llvm/ADT/Statistic.h"
#include "llvm/IR/Attributes.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/CommandLine.h"
#include <string>

namespace llvm {

/// True if the function was created by a Khaos pass (Fis/Fus extraction).
inline bool isKhaosFunction(const Function *F)
{
  return F->hasFnAttribute("khaos");
}

inline void setKhaosFunction(Function *F, bool K = true)
{
  if (K)
    F->addFnAttr("khaos");
  else
    F->removeFnAttr("khaos");
}

/// Record the length of the ORIGINAL function name (the extracted function's
/// name is "<original>_<suffix>"), letting Fus recover the origin.
inline void setONL(Function *F, unsigned ONL)
{
  F->addFnAttr("onl", std::to_string(ONL));
}

inline unsigned getONL(const Function *F)
{
  if (F->hasFnAttribute("onl"))
  {
    unsigned N = 0;
    if (!F->getFnAttribute("onl").getValueAsString().getAsInteger(10, N))
      return N;
  }
  return 0;
}

// ---- Fus port: the upstream Khaos tree adds these as LLVM methods
// (Function::skipKhaos/hasStructArg/arg_at/int_arg_size, Type::fuse,
// Module::patchIndirectCalls, Attribute::isAttributeInSet). This port
// reimplements them as free functions so stock LLVM 14 stays unpatched.

/// True if the function is marked to be skipped by the Khaos passes.
/// (Approximated by a "khaos-skip" string attribute; nothing in this port
/// sets it, so it is false in practice.)
bool skipKhaos(const Function *F);

/// True if the function takes a struct/aggregate argument (Fus cannot
/// classify such args as int/float/vector and skips the function).
bool hasStructArg(const Function *F);

/// Number of non-float, non-vector (i.e. integer/pointer) arguments —
/// upstream Function::int_arg_size(), used for register-pressure pairing.
unsigned intArgSize(const Function *F);

/// Port of Type::fuse(Other): the merged type of two parameter/return types.
/// Returns nullptr when the types are incompatible (Fus falls back to i64).
Type *fuseTypes(Type *A, Type *B);

/// Port of Module::patchIndirectCalls(): after substitutePointers replaced
/// function-pointer uses with inttoptr(ptrtoint(Fused)+off) constants, any
/// indirect CALL through such a constant is rewritten into a direct call to
/// the fused function with the selector bit (off 0x8 -> 0, 0xc -> 1).
void patchIndirectCalls(Module &M);

/// Port of Attribute::isAttributeInSet(): upstream semantics not
/// recoverable; returns true so Fus::ffa strips fn/ret/param attributes
/// from the merged function (fewer ABI-sensitive attributes is the safe
/// direction for a fused body).
inline bool isAttributeInSet(const Attribute &A) { return true; }

// cl::opts shared across the Khaos passes (defined in Utils.cpp). Plugins
// register cl::opts too late for opt's command line, so Fus reads the
// KH_FUS_SEP / KH_FUS_ORI env vars as overrides (see Fus.cpp runOnModule).
extern cl::opt<bool> EnableFus, SepOnly, OriOnly, EnableFis;

} // namespace llvm

#endif // LLVM_TRANSFORMS_KHAOS_UTILS_H
