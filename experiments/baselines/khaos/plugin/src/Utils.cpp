#include "llvm/Transforms/Khaos/Utils.h"

#include "llvm/IR/Constants.h"
#include "llvm/IR/InstrTypes.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Operator.h"

using namespace llvm;

// Declared in llvm/Transforms/Khaos/Utils.h as llvm::EnableFus etc. — define
// them in the same namespace or the plugin's references stay undefined.
namespace llvm
{
cl::opt<bool> EnableFus("enable-fus", cl::init(false), cl::Hidden,
			cl::desc("Enable Fus"));
cl::opt<bool> SepOnly("sep", cl::init(false), cl::Hidden,
			cl::desc("Only Fusion Fissioned Functions"));
cl::opt<bool> OriOnly("ori", cl::init(false), cl::Hidden,
			cl::desc("Only Fusion Origin Functions"));
cl::opt<bool> EnableFis("enable-fis",
			cl::desc("Enable Fission Pass"),
			cl::init(false), cl::Hidden);
} // namespace llvm

// ---- Fus port helpers (stock LLVM 14; see Utils.h) ----

bool llvm::skipKhaos(const Function *F)
{
  return F->hasFnAttribute("khaos-skip");
}

bool llvm::hasStructArg(const Function *F)
{
  for (const Argument &A : F->args())
    if (A.getType()->isAggregateType())
      return true;
  return false;
}

unsigned llvm::intArgSize(const Function *F)
{
  unsigned N = 0;
  for (const Argument &A : F->args())
    if (!A.getType()->isFloatingPointTy() && !A.getType()->isVectorTy())
      N++;
  return N;
}

Type *llvm::fuseTypes(Type *A, Type *B)
{
  if (A == B)
    return A;
  // both integers -> the wider one
  if (A->isIntegerTy() && B->isIntegerTy())
    return A->getIntegerBitWidth() >= B->getIntegerBitWidth() ? A : B;
  // both floating point -> double if either is double, else float
  if (A->isFloatingPointTy() && B->isFloatingPointTy())
    return (A->isDoubleTy() || B->isDoubleTy())
               ? Type::getDoubleTy(A->getContext())
               : Type::getFloatTy(A->getContext());
  // both pointers -> the first
  if (A->isPointerTy() && B->isPointerTy())
    return A;
  // incompatible (e.g. int vs float): Fus falls back to i64
  return nullptr;
}

namespace
{
// Dig through the constant-expr chain to recover (Function*, offset) from
// substitutePointers' pattern: pointercast(inttoptr(ptrtoint(F) + off)).
Function *digFusedPointer(Value *V, uint64_t &Off)
{
  while (auto *CE = dyn_cast<ConstantExpr>(V))
  {
    switch (CE->getOpcode())
    {
    case Instruction::IntToPtr:
    case Instruction::PtrToInt:
    case Instruction::BitCast:
    case Instruction::AddrSpaceCast:
      V = CE->getOperand(0);
      break;
    case Instruction::Add:
      if (auto *C = dyn_cast<ConstantInt>(CE->getOperand(1)))
      {
        Off = C->getZExtValue();
        V = CE->getOperand(0);
        break;
      }
      return nullptr;
    default:
      return nullptr;
    }
  }
  return dyn_cast<Function>(V);
}
} // namespace

void llvm::patchIndirectCalls(Module &M)
{
  // After substitutePointers, indirect calls through a fused function's
  // address are calls through inttoptr(ptrtoint(Fused)+off) constants (the
  // offset encodes the selector: 8 -> left/0, 0xc -> right/1). Rewrite them
  // into direct calls: selector bit + the original args cast positionally to
  // the merged parameter types. Calls we cannot retype are left untouched.
  std::vector<CallBase *> Calls;
  for (Function &F : M)
    for (BasicBlock &BB : F)
      for (Instruction &I : BB)
        if (auto *CB = dyn_cast<CallBase>(&I))
          if (!CB->getCalledFunction())
            Calls.push_back(CB);

  for (CallBase *CB : Calls)
  {
    uint64_t Off = 0;
    Function *Target = digFusedPointer(CB->getCalledOperand(), Off);
    if (!Target || (Off != 0x8 && Off != 0xc))
      continue;
    // retype the original args to the merged parameter types (skip the
    // selector slot at index 0); give up if shapes don't line up
    SmallVector<Value *, 8> Args;
    Args.push_back(ConstantInt::get(Type::getInt8Ty(M.getContext()), Off == 0x8 ? 0 : 1));
    bool Ok = CB->arg_size() + 1 == Target->arg_size();
    for (unsigned i = 0; Ok && i < CB->arg_size(); i++)
    {
      Value *A = CB->getArgOperand(i);
      Type *PT = Target->getFunctionType()->getParamType(i + 1);
      if (A->getType() != PT)
      {
        Instruction::CastOps Op = CastInst::getCastOpcode(A, false, PT, false);
        if (!CastInst::castIsValid(Op, A->getType(), PT))
        {
          Ok = false;
          break;
        }
        A = CastInst::Create(Op, A, PT, "", CB);
      }
      Args.push_back(A);
    }
    if (!Ok)
    {
      for (unsigned i = 1; i < Args.size(); i++)
        if (Instruction *I = dyn_cast<Instruction>(Args[i]))
          if (I->getParent() == CB->getParent())
            I->eraseFromParent();
      continue;
    }
    CallInst *NC = CallInst::Create(Target, Args, "", CB);
    NC->setCallingConv(Target->getCallingConv());
    if (!CB->getType()->isVoidTy())
    {
      Value *RV = NC;
      if (NC->getType() != CB->getType())
        RV = CastInst::Create(CastInst::getCastOpcode(NC, false, CB->getType(), false),
                              NC, CB->getType(), "", CB);
      CB->replaceAllUsesWith(RV);
    }
    CB->eraseFromParent();
  }
}
