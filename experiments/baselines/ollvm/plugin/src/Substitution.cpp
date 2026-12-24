#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/IR/Verifier.h"
#include "llvm/IR/DebugInfo.h"

#include <ctime>
#include <random>
#include <vector>
#include <cstdlib>
#include <ctime>
#include "Substitution.h"
#include "ObfuscationFilter.h"
using namespace llvm;

#define NUMBER_ADD_SUBST 4
#define NUMBER_SUB_SUBST 3
#define NUMBER_AND_SUBST 2
#define NUMBER_OR_SUBST 2
#define NUMBER_XOR_SUBST 2

// Obfuscation loop count (how many times to apply transformations)
// static cl::opt<int> ObfuTime("sub_loop", cl::init(1),
//                              cl::desc("Obfuscate a function <obfu_time> time(s)."));

// Helper to create a random constant integer of the given type
static ConstantInt *getRandConstant(Type *Ty)
{
    APInt Val(Ty->getIntegerBitWidth(), rand());
    return cast<ConstantInt>(ConstantInt::get(Ty, Val));
}

//-----------------------------------------------------------------------------
// Main entry point for the pass
//-----------------------------------------------------------------------------
PreservedAnalyses Substitution::run(Function &F, FunctionAnalysisManager &AM)
{
#ifdef MYDEBUG
    errs() << "[+] Substitution_function_pass file name->" << F.getParent()->getName() << "\n";
    errs() << "[+] Substitution_function_pass function name->" << F.getName() << "\n";
    // Module* M = F.getParent();
    // F.print(outs());
    // llvm::StripDebugInfo(*M);
    // llvm::verifyModule(*M);
    // M->print(errs(), nullptr);

    // std::error_code ec;
    // raw_fd_ostream outStream("E:\\my_project\\obf_pass_main\\test\\output_dir\\uloop_obf.ll", ec);
    // if (ec)
    // {
    //     errs() << "Cannot open output file: " << ec.message() << "\n";
    //     // return 1;
    // }
    // M->print(outStream, nullptr);
    // outStream.close();

    // F.getParent()->print(outs(), nullptr);
    // F.print(outs());
#endif
    if (!shouldObfuscate(F))
        return PreservedAnalyses::all();
    std::mt19937 gen(10); // seed for reproducibility; use std::random_device{} for true randomness
    std::uniform_real_distribution<double> dist(0.0, 1.0);
    for (int loop = 0; loop < ObfuscationLoop; ++loop)
    {
        // Collect all instructions in the function before modifying them
        std::vector<Instruction *> instList;
        for (BasicBlock &BB : F)
        {
            for (Instruction &I : BB)
            {
                // errs()<< I<<"\n";
                if (dist(gen) <= ratio)
                    instList.push_back(&I);
            }
        }
        // Apply substitutions
        {
            int i = 0;
            for (Instruction *I : instList)
                if (auto *BI = dyn_cast<BinaryOperator>(I))
                {
                    // if (F.getName() == "rowcon")
                    //     F.print(outs());
                    // errs()<< *I<<"\n";
                    // errs() << "inst number:" << i << "the instruction is:" << *I << "\n";
                    substitute(BI);
                    ++i;
                }
        }
    }
    // The function was changed
    return PreservedAnalyses::none();
}

//-----------------------------------------------------------------------------
// Substitution dispatcher
//-----------------------------------------------------------------------------
void Substitution::substitute(BinaryOperator *BI)
{
    Type *Ty = BI->getType();
    if (!Ty->isIntegerTy()) // scalar integer only
        return;

    bool flag = true;
    switch (BI->getOpcode())
    {
    case BinaryOperator::Add:
        substituteAdd(BI);
        break;
    case BinaryOperator::Sub:
        substituteSub(BI);
        break;
    case BinaryOperator::And:
        substituteAnd(BI);
        break;
    case BinaryOperator::Or:
        substituteOr(BI);
        break;
    case BinaryOperator::Xor:
        substituteXor(BI);
        break;
    default:
        flag = false;
        break;
    }
    if (flag)
    {
        BI->eraseFromParent();
    }
}

//-----------------------------------------------------------------------------
// ADD substitutions
//-----------------------------------------------------------------------------
void Substitution::substituteAdd(BinaryOperator *BI)
{
    int choice = rand() % NUMBER_ADD_SUBST;
    switch (choice)
    {
    case 0:
        addNeg(BI);
        break;
    case 1:
        addDoubleNeg(BI);
        break;
    case 2:
        addRand(BI);
        break;
    case 3:
        addRand2(BI);
        break;
    default:
        break;
    }
}

void Substitution::addNeg(BinaryOperator *BI)
{
    IRBuilder<> Builder(BI);
    Value *neg = Builder.CreateNeg(BI->getOperand(1));
    Value *sub = Builder.CreateSub(BI->getOperand(0), neg);
    BI->replaceAllUsesWith(sub);
}

void Substitution::addDoubleNeg(BinaryOperator *BI)
{
    IRBuilder<> Builder(BI);
    Value *neg1 = Builder.CreateNeg(BI->getOperand(0));
    Value *neg2 = Builder.CreateNeg(BI->getOperand(1));
    Value *add = Builder.CreateAdd(neg1, neg2);
    Value *result = Builder.CreateNeg(add);
    BI->replaceAllUsesWith(result);
}

void Substitution::addRand(BinaryOperator *BI)
{
    IRBuilder<> Builder(BI);
    Value *r = getRandConstant(BI->getType());
    Value *op1 = Builder.CreateAdd(BI->getOperand(0), r);
    Value *op2 = Builder.CreateAdd(op1, BI->getOperand(1));
    Value *result = Builder.CreateSub(op2, r);
    BI->replaceAllUsesWith(result);
}

void Substitution::addRand2(BinaryOperator *BI)
{
    IRBuilder<> Builder(BI);
    Value *r = getRandConstant(BI->getType());
    Value *op1 = Builder.CreateSub(BI->getOperand(0), r);
    Value *op2 = Builder.CreateAdd(op1, BI->getOperand(1));
    Value *result = Builder.CreateAdd(op2, r);
    BI->replaceAllUsesWith(result);
}

//-----------------------------------------------------------------------------
// SUB substitutions
//-----------------------------------------------------------------------------
void Substitution::substituteSub(BinaryOperator *BI)
{
    int choice = rand() % NUMBER_SUB_SUBST;
    switch (choice)
    {
    case 0:
        subNeg(BI);
        break;
    case 1:
        subRand(BI);
        break;
    case 2:
        subRand2(BI);
        break;
    default:
        break;
    }
}

void Substitution::subNeg(BinaryOperator *BI)
{
    IRBuilder<> Builder(BI);
    Value *neg = Builder.CreateNeg(BI->getOperand(1));
    Value *add = Builder.CreateAdd(BI->getOperand(0), neg);
    BI->replaceAllUsesWith(add);
}

void Substitution::subRand(BinaryOperator *BI)
{
    IRBuilder<> Builder(BI);
    Value *r = getRandConstant(BI->getType());
    Value *op1 = Builder.CreateAdd(BI->getOperand(0), r);
    Value *op2 = Builder.CreateSub(op1, BI->getOperand(1));
    Value *result = Builder.CreateSub(op2, r);
    BI->replaceAllUsesWith(result);
}

void Substitution::subRand2(BinaryOperator *BI)
{
    IRBuilder<> Builder(BI);
    Value *r = getRandConstant(BI->getType());
    Value *op1 = Builder.CreateSub(BI->getOperand(0), r);
    Value *op2 = Builder.CreateSub(op1, BI->getOperand(1));
    Value *result = Builder.CreateAdd(op2, r);
    BI->replaceAllUsesWith(result);
}

//-----------------------------------------------------------------------------
// AND substitutions
//-----------------------------------------------------------------------------
void Substitution::substituteAnd(BinaryOperator *BI)
{
    int choice = rand() % NUMBER_AND_SUBST;
    switch (choice)
    {
    case 0:
        andSubstitute(BI);
        break;
    case 1:
        andSubstituteRand(BI);
        break;
    default:
        break;
    }
}

void Substitution::andSubstitute(BinaryOperator *BI)
{
    IRBuilder<> Builder(BI);
    Value *notOp1 = Builder.CreateNot(BI->getOperand(1));
    Value *xorInst = Builder.CreateXor(BI->getOperand(0), notOp1);
    Value *result = Builder.CreateAnd(xorInst, BI->getOperand(0));
    BI->replaceAllUsesWith(result);
}

void Substitution::andSubstituteRand(BinaryOperator *BI)
{
    IRBuilder<> Builder(BI);
    Value *r = getRandConstant(BI->getType());
    Value *notL = Builder.CreateNot(BI->getOperand(0));
    Value *notR = Builder.CreateNot(BI->getOperand(1));
    Value *orInst = Builder.CreateOr(notL, notR);
    Value *notOr = Builder.CreateNot(orInst);
    Value *notRconst = Builder.CreateNot(r);
    Value *orConst = Builder.CreateOr(r, notRconst);
    Value *result = Builder.CreateAnd(notOr, orConst);
    BI->replaceAllUsesWith(result);
}

//-----------------------------------------------------------------------------
// OR substitutions
//-----------------------------------------------------------------------------
void Substitution::substituteOr(BinaryOperator *BI)
{
    int choice = rand() % NUMBER_OR_SUBST;
    switch (choice)
    {
    case 0:
        orSubstitute(BI);
        break;
    case 1:
        orSubstituteRand(BI);
        break;
    default:
        break;
    }
}

void Substitution::orSubstitute(BinaryOperator *BI)
{
    IRBuilder<> Builder(BI);
    Value *andInst = Builder.CreateAnd(BI->getOperand(0), BI->getOperand(1));
    Value *xorInst = Builder.CreateXor(BI->getOperand(0), BI->getOperand(1));
    Value *result = Builder.CreateOr(andInst, xorInst);
    BI->replaceAllUsesWith(result);
}

void Substitution::orSubstituteRand(BinaryOperator *BI)
{
    IRBuilder<> Builder(BI);
    Value *r = getRandConstant(BI->getType());
    Value *notL = Builder.CreateNot(BI->getOperand(0));
    Value *notR = Builder.CreateNot(BI->getOperand(1));
    Value *andInst = Builder.CreateAnd(notL, notR);
    Value *notAnd = Builder.CreateNot(andInst);
    Value *notRconst = Builder.CreateNot(r);
    Value *orConst = Builder.CreateOr(r, notRconst);
    Value *result = Builder.CreateAnd(notAnd, orConst);
    BI->replaceAllUsesWith(result);
}

//-----------------------------------------------------------------------------
// XOR substitutions
//-----------------------------------------------------------------------------
void Substitution::substituteXor(BinaryOperator *BI)
{
    int choice = rand() % NUMBER_XOR_SUBST;
    switch (choice)
    {
    case 0:
        xorSubstitute(BI);
        break;
    case 1:
        xorSubstituteRand(BI);
        break;
    default:
        break;
    }
}

void Substitution::xorSubstitute(BinaryOperator *BI)
{
    IRBuilder<> Builder(BI);
    Value *notL = Builder.CreateNot(BI->getOperand(0));
    Value *and1 = Builder.CreateAnd(notL, BI->getOperand(1));
    Value *notR = Builder.CreateNot(BI->getOperand(1));
    Value *and2 = Builder.CreateAnd(BI->getOperand(0), notR);
    Value *result = Builder.CreateOr(and1, and2);
    BI->replaceAllUsesWith(result);
}

void Substitution::xorSubstituteRand(BinaryOperator *BI)
{
    IRBuilder<> Builder(BI);
    Value *r = getRandConstant(BI->getType());

    // (b ^ r) <=> ( (~b & r) | (b & ~r) )
    Value *notL = Builder.CreateNot(BI->getOperand(0));
    Value *and1 = Builder.CreateAnd(notL, r);
    Value *notRconst = Builder.CreateNot(r);
    Value *and2 = Builder.CreateAnd(BI->getOperand(0), notRconst);
    Value *xorWithR = Builder.CreateOr(and1, and2);

    // (c ^ r)
    Value *notC = Builder.CreateNot(BI->getOperand(1));
    Value *and3 = Builder.CreateAnd(notC, r);
    Value *and4 = Builder.CreateAnd(BI->getOperand(1), notRconst);
    Value *xorWithR2 = Builder.CreateOr(and3, and4);

    Value *result = Builder.CreateXor(xorWithR, xorWithR2);
    BI->replaceAllUsesWith(result);
}

//-----------------------------------------------------------------------------
// Plugin registration for the new Pass Manager
//-----------------------------------------------------------------------------
// extern "C" LLVM_ATTRIBUTE_WEAK ::llvm::PassPluginLibraryInfo
// llvmGetPassPluginInfo() {
//     return {
//         LLVM_PLUGIN_API_VERSION, "Substitution", "v1.0",
//         [](PassBuilder &PB) {
//             PB.registerPipelineParsingCallback(
//                 [](StringRef Name, FunctionPassManager &FPM,
//                    ArrayRef<PassBuilder::PipelineElement>) {
//                     if (Name == "sub") {
//                         FPM.addPass(Substitution());
//                         return true;
//                     }
//                     return false;
//                 });
//         }
//     };
// }