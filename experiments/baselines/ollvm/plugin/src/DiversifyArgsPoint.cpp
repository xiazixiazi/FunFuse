// diversify-args.cpp

#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Type.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/Support/raw_ostream.h"

#include "DiversifyArgsPoint.h"
#include "Utils.h"
#include "ObfuscationFilter.h"

using namespace llvm;

static bool shouldConvertType(Type *Ty) {
  if (!Ty) return false;
  if (Ty->isPointerTy() || Ty->isVoidTy() || Ty->isMetadataTy())
    return false;
  return Ty->isSingleValueType(); // integers, floats, vectors
}

PreservedAnalyses DiversifyArgsPass::run(Module &M, ModuleAnalysisManager &AM) {

       DEBUG_PRINT(errs() << "DiverseFunctionArgumentPass run on function:" << M.getName() << "\n");

  bool changed = false;
  LLVMContext &Ctx = M.getContext();

  std::vector<Function *> functions;
  for (Function &F : M) {
    if (F.isDeclaration() || F.isVarArg() || F.hasAddressTaken()||!shouldObfuscate(F))
      continue;
    functions.push_back(&F);
  }

  for (Function *F : functions) {

    	
    SmallVector<Type *, 8> newParamTypes;
    SmallVector<bool, 8> convertArg(F->arg_size(), false);
    bool anyConvert = false;

    for (unsigned i = 0; i < F->arg_size(); ++i) {
      Type *Ty = F->getArg(i)->getType();
      if (shouldConvertType(Ty)) {
	                DEBUG_PRINT(errs() << "DiverseFunctionArgumentPass run on function:" << F->getName() << "\n");
        convertArg[i] = true;
        anyConvert = true;
        newParamTypes.push_back(PointerType::get(Ty, 0));
      } else {
        newParamTypes.push_back(Ty);
      }
    }

    if (!anyConvert)
      continue;

    // 1. Create new function
    FunctionType *oldFTy = F->getFunctionType();
    FunctionType *newFTy = FunctionType::get(oldFTy->getReturnType(),
                                             newParamTypes, false);
    std::string oldName = F->getName().str();
    F->setName(oldName + ".old");
    Function *newF = Function::Create(newFTy, F->getLinkage(), oldName, &M);
    newF->copyAttributesFrom(F);

    // 2. Update direct calls
    SmallVector<CallInst *, 8> calls;
    SmallVector<InvokeInst *, 8> invokes;
    for (User *U : F->users()) {
      if (CallInst *CI = dyn_cast<CallInst>(U)) {
        if (CI->getCalledOperand() == F)
          calls.push_back(CI);
      } else if (InvokeInst *II = dyn_cast<InvokeInst>(U)) {
        if (II->getCalledOperand() == F)
          invokes.push_back(II);
      } else {
        errs() << "Warning: unexpected use of " << oldName << "\n";
      }
    }

    auto adjustCall = [&](CallBase *oldCall, auto createNewCall) {
      SmallVector<Value *, 8> newArgs;
      for (unsigned i = 0; i < oldCall->arg_size(); ++i) {
        Value *arg = oldCall->getArgOperand(i);
        if (convertArg[i]) {
          IRBuilder<> builder(oldCall);
          AllocaInst *alloca = builder.CreateAlloca(arg->getType(),
                                                    nullptr, "arg.addr");
          builder.CreateStore(arg, alloca);
          newArgs.push_back(alloca);
        } else {
          newArgs.push_back(arg);
        }
      }
      CallBase *newCall = createNewCall(newArgs);
      newCall->setCallingConv(oldCall->getCallingConv());
      newCall->setAttributes(oldCall->getAttributes());
      oldCall->replaceAllUsesWith(newCall);
      oldCall->eraseFromParent();
    };

    for (CallInst *CI : calls) {
      adjustCall(CI, [&](ArrayRef<Value *> args) -> CallInst * {
        return CallInst::Create(newF, args, "", CI);
      });
    }
    for (InvokeInst *II : invokes) {
      adjustCall(II, [&](ArrayRef<Value *> args) -> InvokeInst * {
        return InvokeInst::Create(newF, II->getNormalDest(),
                                  II->getUnwindDest(), args, "", II);
      });
    }

    // 3. Move all blocks from old function to new function
    while (!F->empty()) {
      BasicBlock *BB = &F->front();
      BB->removeFromParent();
      BB->insertInto(newF,&*newF->end());
    }

    // 4. Map old arguments to new arguments (or loads for converted ones)
    BasicBlock *entryBB = &newF->front();
    IRBuilder<> builder(entryBB, entryBB->getFirstInsertionPt());

    auto oldArgIt = F->arg_begin();
    auto newArgIt = newF->arg_begin();
    for (unsigned i = 0; i < F->arg_size(); ++i, ++oldArgIt, ++newArgIt) {
      if (convertArg[i]) {
        Value *loaded = builder.CreateLoad(oldArgIt->getType(), &*newArgIt,
                                           "arg.load");
        oldArgIt->replaceAllUsesWith(loaded);
      } else {
        // Directly replace with the new argument
        oldArgIt->replaceAllUsesWith(&*newArgIt);
      }
    }

    // 5. Delete the old function
    F->eraseFromParent();

    changed = true;
  }

  return changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

