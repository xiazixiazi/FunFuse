// diversify.cpp
#include "DiversifyArgument.h"

#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Type.h"
#include "llvm/Support/raw_ostream.h"

#include "ObfuscationFilter.h"
#include "Utils.h"

#include <chrono>
#include <random>

using namespace llvm;

// -----------------------------------------------------------------------------
// Pass implementation
// -----------------------------------------------------------------------------
PreservedAnalyses DiverseFunctionArgumentPass::run(Module &M, ModuleAnalysisManager &AM)
{

    DEBUG_PRINT(errs()<<"DiverseFunctionArgumentPass run on function:" << M.getName() << "\n");

    bool changed = false;
    LLVMContext &Ctx = M.getContext();
    IntegerType *Int32Ty = Type::getInt32Ty(Ctx);

    // Seed RNG with current time for diversity
    auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
    std::mt19937 rng(static_cast<unsigned>(seed));

    // Gather candidate functions (internal, not address‑taken, non‑vararg)
    std::vector<Function *> functions;
    for (Function &F : M)
    {
        // if (!F.isDeclaration() && !F.hasAddressTaken() &&(F.hasInternalLinkage() || F.hasPrivateLinkage()) && !F.isVarArg()&& shouldObfuscate(F))
        if (!F.isDeclaration() && !F.hasAddressTaken() && !F.isVarArg()&& shouldObfuscate(F))
        {
            functions.push_back(&F);
        }
    }

    for (Function *F : functions)
    {

        DEBUG_PRINT(errs()<<"DiverseFunctionArgumentPass run on function:" << F->getName() << "\n");

        // Generate random integer for this function
        int randomVal = static_cast<int>(rng());
        ConstantInt *extraArg = ConstantInt::get(Int32Ty, randomVal);

        // 1. Create new function type with extra i32 at the end
        SmallVector<Type *, 8> paramTypes;
        for (Argument &arg : F->args())
            paramTypes.push_back(arg.getType());
        paramTypes.push_back(Int32Ty);
        FunctionType *newFTy =
            FunctionType::get(F->getReturnType(), paramTypes, /*isVarArg=*/false);

        // 2. Rename the old function to free the original name
        std::string oldName = F->getName().str();
        F->setName(oldName + ".old");

        // 3. Create the new function with the original name
        Function *newF = Function::Create(newFTy, F->getLinkage(), oldName, &M);
        newF->copyAttributesFrom(F);

        // 4. Update direct call sites (CallInst and InvokeInst)
        SmallVector<CallInst *, 8> calls;
        SmallVector<InvokeInst *, 8> invokes;
        for (User *U : F->users())
        {
            if (CallInst *CI = dyn_cast<CallInst>(U))
            {
                if (CI->getCalledOperand() == F)
                    calls.push_back(CI);
            }
            else if (InvokeInst *II = dyn_cast<InvokeInst>(U))
            {
                if (II->getCalledOperand() == F)
                    invokes.push_back(II);
            }
            else
            {
                // This should not happen because we skip address-taken functions
                errs() << "Warning: unexpected use of function " << oldName << "\n";
            }
        }

        for (CallInst *CI : calls)
        {
            SmallVector<Value *, 8> args;
            for (unsigned i = 0; i < CI->arg_size(); ++i)
                args.push_back(CI->getArgOperand(i));
            args.push_back(extraArg);

            CallInst *newCI = CallInst::Create(newF, args, "", CI);
            newCI->setCallingConv(CI->getCallingConv());
            newCI->setAttributes(CI->getAttributes());
            CI->replaceAllUsesWith(newCI);
            CI->eraseFromParent();
        }

        for (InvokeInst *II : invokes)
        {
            SmallVector<Value *, 8> args;
            for (unsigned i = 0; i < II->arg_size(); ++i)
                args.push_back(II->getArgOperand(i));
            args.push_back(extraArg);

            InvokeInst *newII = InvokeInst::Create(newF, II->getNormalDest(),
                                                   II->getUnwindDest(), args, "", II);
            newII->setCallingConv(II->getCallingConv());
            newII->setAttributes(II->getAttributes());
            II->replaceAllUsesWith(newII);
            II->eraseFromParent();
        }

        // 5. Replace argument uses inside the function body
        auto oldArgIt = F->arg_begin();
        auto newArgIt = newF->arg_begin();
        for (; oldArgIt != F->arg_end(); ++oldArgIt, ++newArgIt)
        {
            oldArgIt->replaceAllUsesWith(&*newArgIt);
        }

        // 6. Move all basic blocks from the old function to the new one
        while (!F->empty())
        {
            BasicBlock *BB = &F->front();
            BB->removeFromParent();
            BB->insertInto(newF, &*(newF->end()));
        }

        // 7. Delete the old function
        F->eraseFromParent();



        // dumpModuleToFile(M, "E:\\my_project\\obf_test_data\\tankfight_test\\test\\output_dir\\tankfight_O1_obf_test.ll");

        changed = true;
    }

    // Invalidate all analyses if we changed the module
    return changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}
