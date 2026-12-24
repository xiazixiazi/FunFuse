//===- Fus.cpp ------------------------------------- ---------------===//
//
//                     The LLVM Compiler Infrastructure
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE.TXT for details.
//
//===----------------------------------------------------------------------===//
//
//
//
//
//===----------------------------------------------------------------------===//

// ---- FunSp-evaluation port (LLVM 14): upstream Khaos patches LLVM with
// Function::isKhaosFunction/getONL/skipKhaos/hasStructArg/arg_at/int_arg_size,
// Type::fuse, Module::patchIndirectCalls and Attribute::isAttributeInSet;
// LLVM 14 also removed CallSite. This port maps them to free functions in
// Utils.h/Utils.cpp and to CallBase, keeping stock LLVM 14 unpatched.
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SetVector.h" // SmallSetVector lives here in LLVM 14
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalAlias.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Operator.h"
#include "llvm/IR/Type.h"
#include "llvm/Pass.h" // LLVM 14: includes PassSupport.h (INITIALIZE_PASS)
#include "llvm/Support/Alignment.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Transforms/Khaos/Utils.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/ValueMapper.h"
#include "llvm/IR/Verifier.h"

#include <cstdlib>

using namespace llvm;
using std::make_pair;
using std::min;
using std::pair;
using std::tie;

// LLVM 14's INITIALIZE_PASS_END emits the llvm-qualified definition, so the
// symbols must be declared inside namespace llvm first (same pattern as
// Fis.cpp).
namespace llvm
{
void initializeFusPass(PassRegistry &);
ModulePass *createFusPass();
} // namespace llvm

#define DEBUG_TYPE "Fus"

namespace
{
    struct Fus : public ModulePass
    {
        static char ID; // Pass identification, replacement for typeid
        LLVMContext *GlobalC;
        Module *GlobalM;
        Type *GlobalVoid, *GlobalI8, *GlobalI8Ptr, *GlobalI64;
        Function *Merged, *First, *Second;
        SmallVector<Type *, 8> MergedParamTypes, IntTypes, FloatTypes, FirstVectorTypes, SecondVectorTypes;
        DenseMap<Function *, SetVector<Function *> *> CallerCalleeMap;
        Fus() : ModulePass(ID)
        {
            initializeFusPass(*PassRegistry::getPassRegistry());
        }
        bool runOnModule(Module &M) override;
        BasicBlock *travelBody(Function *start, Function *end, ValueToValueMapTy &V2V);
        void substituteAlias(Function *Dead);
        void substituteCallers(Function *Dead, Function *Live, bool Left);
        void substitutePointers(Function *Dead, Function *Live, bool Left);
        pair<Function *, Function *> pick(SetVector<Function *> &FuseableFunctions);
        void recordParams(Function *F, SmallVector<Type *, 8> &IntTypes, SmallVector<Type *, 8> &FloatTypes,
                          SmallVector<Type *, 8> &VectorTypes, ValueToValueMapTy &V2V);
        void reductParams(SmallVector<Type *, 8> &MergedTypes, SmallVector<Type *, 8> &FirstT, SmallVector<Type *, 8> &SecondT);
        void ffa(int index, Function *F);
        void recordCaller(Function *Dead, std::vector<CallBase *> &Callers);
        void recordPointers(CallBase *CBInst, SetVector<Function *> &FunctionUsers);
        Value *digValue(Value *value);
        void arrangeArgs(Function *Dead, BasicBlock *Trampoline, CallBase *CS, SmallVector<Value *, 4> &ArgList, bool Left);
        void patchTrampoline(Function *Dead, Function *Live, bool Left, ValueToValueMapTy &V2V);
        bool isRecursiveCall(Function *left, Function *right);
    };
}

char Fus::ID = 0;

bool Fus::runOnModule(Module &M)
{
    // Plugin cl::opts register too late for opt's command line; env overrides
    // mirror the Fis port (KH_FIS_INLINE): KH_FUS_SEP=1 / KH_FUS_ORI=1
    if (const char *E = std::getenv("KH_FUS_SEP"))
        SepOnly = std::string(E) == "1";
    if (const char *E = std::getenv("KH_FUS_ORI"))
        OriOnly = std::string(E) == "1";
    GlobalM = &M;
    GlobalC = &M.getContext();
    GlobalI8 = Type::getInt8Ty(*GlobalC);
    GlobalI8Ptr = Type::getInt8PtrTy(*GlobalC);
    GlobalI64 = Type::getInt64Ty(*GlobalC);
    GlobalC->setDiscardValueNames(false);
    SetVector<Function *> IntCandidates;
    SetVector<Function *> FloatCandidates;
    SetVector<Function *> FuncsMayCrossModule;
    SetVector<Function *> SepFuncs;
    for (auto &F : M)
    {
        if (isKhaosFunction(&F))
        {
            Function *OriginFunction = M.getFunction(F.getName().substr(0, getONL(&F)));
            if (OriginFunction && !SepFuncs.count(OriginFunction))
                SepFuncs.insert(OriginFunction);
        }
        for (auto &BB : F)
        {
            for (auto &I : BB)
            {
                if (CallBase *CBInst = dyn_cast<CallBase>(&I))
                {
                    Function *CalleeFunc = CBInst->getCalledFunction();
                    if (CalleeFunc && CalleeFunc->isDeclaration())
                        recordPointers(CBInst, FuncsMayCrossModule);
                    Value *CalleeValue = digValue(CBInst->getCalledOperand());
                    if (Function *CalleeFunc = dyn_cast<Function>(CalleeValue))
                    {
                        if (CallerCalleeMap.find(&F) != CallerCalleeMap.end())
                        {
                            SetVector<Function *> *CalleeSet = CallerCalleeMap[&F];
                            CalleeSet->insert(CalleeFunc);
                        }
                        else
                        {
                            SetVector<Function *> *CalleeSet = new SetVector<Function *>();
                            CalleeSet->insert(CalleeFunc);
                            CallerCalleeMap.insert(make_pair(&F, CalleeSet));
                        }
                    }
                }
            }
        }
    }
    for (auto &F : M)
    {
        if (F.isIntrinsic() || F.isDeclaration() || F.isVarArg() || skipKhaos(&F) || hasStructArg(&F))
            continue;
        if (SepOnly && !isKhaosFunction(&F))
            continue;
        if (OriOnly && (isKhaosFunction(&F) || SepFuncs.count(&F)))
            continue;
        if (FuncsMayCrossModule.count(&F))
            continue;
        if (!F.getReturnType()->isVectorTy() && !F.getReturnType()->isStructTy())
        {
            if (F.getReturnType()->isFloatingPointTy())
                FloatCandidates.insert(&F);
            else
                IntCandidates.insert(&F);
        }
    }

    while (FloatCandidates.size() >= 2 || IntCandidates.size() >= 2)
    {
        tie(First, Second) = pick(IntCandidates);
        if (First == nullptr || Second == nullptr)
        {
            tie(First, Second) = pick(FloatCandidates);
            if (First == nullptr || Second == nullptr)
                continue;
        }
        ValueToValueMapTy V2V;
        MergedParamTypes.clear();
        IntTypes.clear();
        FloatTypes.clear();
        FirstVectorTypes.clear();
        SecondVectorTypes.clear();
        MergedParamTypes.push_back(GlobalI8);
        SmallVector<Type *, 8> FirstIntTypes, LeftFloatTypes, SecondIntTypes, RightFloatTypes;
        recordParams(First, FirstIntTypes, LeftFloatTypes, FirstVectorTypes, V2V);
        recordParams(Second, SecondIntTypes, RightFloatTypes, SecondVectorTypes, V2V);
        reductParams(IntTypes, FirstIntTypes, SecondIntTypes);
        reductParams(FloatTypes, LeftFloatTypes, RightFloatTypes);

        for (uint i = 0; i < IntTypes.size(); i++)
            MergedParamTypes.push_back(IntTypes[i]);
        for (uint i = 0; i < FloatTypes.size(); i++)
            MergedParamTypes.push_back(FloatTypes[i]);
        for (uint i = 0; i < FirstVectorTypes.size(); i++)
            MergedParamTypes.push_back(FirstVectorTypes[i]);
        for (uint i = 0; i < SecondVectorTypes.size(); i++)
            MergedParamTypes.push_back(SecondVectorTypes[i]);
        Type *MergedReturnType;
        if (First->getReturnType()->isVoidTy())
            MergedReturnType = Second->getReturnType();
        else if (Second->getReturnType()->isVoidTy())
            MergedReturnType = First->getReturnType();
        else
        {
            MergedReturnType = fuseTypes(First->getReturnType(), Second->getReturnType());
            if (!MergedReturnType)
                MergedReturnType = GlobalI64;
        }
        Merged = Function::Create(FunctionType::get(MergedReturnType, MergedParamTypes, false), GlobalValue::InternalLinkage, First->getAddressSpace(),
                                  First->getName() + Second->getName() + "Fusion", GlobalM);
        Merged->setDSOLocal(true);
        BasicBlock *CtrlBB = BasicBlock::Create(*GlobalC, "CtrlBB", Merged);
        ICmpInst *icmp = new ICmpInst(*CtrlBB, ICmpInst::ICMP_EQ, Merged->getArg(0), ConstantInt::get(GlobalI8, 0));

        Argument *Arg;
        Arg = Merged->getArg(0);
        V2V[Arg] = Arg;
        Value *Casti;

        for (uint i = 0, indexInt = 1, indexFloat = IntTypes.size() + 1, indexVector = IntTypes.size() + FloatTypes.size() + 1; i < First->arg_size(); i++)
        {
            Arg = First->getArg(i);
            if (Arg->getType()->isFloatingPointTy())
            {
                if (MergedParamTypes[indexFloat] != Arg->getType())
                    Casti = CastInst::Create(CastInst::getCastOpcode(Merged->getArg(indexFloat), false, Arg->getType(), false), Merged->getArg(indexFloat),
                                             Arg->getType(), "", CtrlBB);
                else
                    Casti = Merged->getArg(indexFloat);
                indexFloat++;
            }
            else if (Arg->getType()->isVectorTy())
            {
                Casti = Merged->getArg(indexVector);
                indexVector++;
            }
            else
            {
                if (MergedParamTypes[indexInt] != Arg->getType())
                    Casti = CastInst::Create(CastInst::getCastOpcode(Merged->getArg(indexInt), false, Arg->getType(), false), Merged->getArg(indexInt),
                                             Arg->getType(), "", CtrlBB);
                else
                    Casti = Merged->getArg(indexInt);
                indexInt++;
            }
            V2V[Arg] = Casti;
        }
        for (uint i = 0, indexInt = 1, indexFloat = IntTypes.size() + 1, indexVector = IntTypes.size() + FloatTypes.size() + FirstVectorTypes.size() + 1; i < Second->arg_size(); i++)
        {
            Arg = Second->getArg(i);
            if (Arg->getType()->isFloatingPointTy())
            {
                if (MergedParamTypes[indexFloat] != Arg->getType())
                    Casti = CastInst::Create(CastInst::getCastOpcode(Merged->getArg(indexFloat), false, Arg->getType(), false), Merged->getArg(indexFloat),
                                             Arg->getType(), "", CtrlBB);
                else
                    Casti = Merged->getArg(indexFloat);
                indexFloat++;
            }
            else if (Arg->getType()->isVectorTy())
            {
                Casti = Merged->getArg(indexVector);
                indexVector++;
            }
            else
            {
                if (MergedParamTypes[indexInt] != Arg->getType())
                    Casti = CastInst::Create(CastInst::getCastOpcode(Merged->getArg(indexInt), false, Arg->getType(), false), Merged->getArg(indexInt),
                                             Arg->getType(), "", CtrlBB);
                else
                    Casti = Merged->getArg(indexInt);
                indexInt++;
            }
            V2V[Arg] = Casti;
        }
        BasicBlock *FirstHeader = travelBody(First, Merged, V2V);
        BasicBlock *SecondHeader = travelBody(Second, Merged, V2V);
        BranchInst::Create(FirstHeader, SecondHeader, (Value *)icmp, CtrlBB);
        // ffa(Merged);
        ffa(0xfa10, Merged);
        ffa(0x6901, Merged);
        ffa(0xd073, Merged);
        if (Merged->getAlignment() < 16)
            Merged->setAlignment(MaybeAlign(16));
        Merged->setCallingConv(min(First->getCallingConv(), Second->getCallingConv()));
        setKhaosFunction(Merged, true);
        Merged->setDSOLocal(true);

        if (!SepOnly)
        {
            substituteAlias(First);
            substituteAlias(Second);
        }
        substituteCallers(First, Merged, true);
        substituteCallers(Second, Merged, false);
        if (!SepOnly)
        {
            substitutePointers(First, Merged, true);
            substitutePointers(Second, Merged, false);
        }
        First->dropAllReferences();
        Second->dropAllReferences();

        if (!SepOnly)
        {
            patchTrampoline(First, Merged, true, V2V);
            patchTrampoline(Second, Merged, false, V2V);
        }
        else
        {
            First->eraseFromParent();
            Second->eraseFromParent();
        }
    }
    if (!SepOnly)
        patchIndirectCalls(M);
    return true;
}

Value *Fus::digValue(Value *value)
{
    if (BitCastOperator *BO = dyn_cast<BitCastOperator>(value))
        return digValue(BO->getOperand(0));
    if (GlobalAlias *GA = dyn_cast<GlobalAlias>(value))
        return digValue(GA->getAliasee());
    return value;
}

void Fus::arrangeArgs(Function *Dead, BasicBlock *Trampoline, CallBase *CS, SmallVector<Value *, 4> &ArgList, bool Left)
{
    SmallVector<Value *, 4> IntArgs, FloatArgs, FirstVectorArgs, SecondVectorArgs, VectorArgs;
    unsigned argIndex = 0, floatI = 0, intI = 0, vectorI1 = 0, vectorI2 = 0;
    Value *Arg;
    Type *ArgT;
    Value *Casti;
    Instruction *I;
    unsigned argSize = 0;
    if (Dead)
        argSize = Dead->arg_size();
    else
    {
        argSize = CS->arg_size();
        I = CS;
    }

    for (argIndex = 0; argIndex < argSize; argIndex++)
    {
        if (Dead)
            Arg = Dead->getArg(argIndex);
        else
            Arg = CS->getArgOperand(argIndex);
        ArgT = Arg->getType();
        if (ArgT->isFloatingPointTy())
        {
            if (ArgT != FloatTypes[floatI])
            {
                Instruction::CastOps CastOp = CastInst::getCastOpcode(Arg, false, FloatTypes[floatI], false);
                if (Dead)
                    Casti = CastInst::Create(CastOp, Arg, FloatTypes[floatI], "", Trampoline);
                else
                    Casti = CastInst::Create(CastOp, Arg, FloatTypes[floatI], "", I);
                FloatArgs.push_back(Casti);
            }
            else
                FloatArgs.push_back(Arg);
            floatI++;
        }
        else if (ArgT->isVectorTy())
        {
            if (Left)
            {
                FirstVectorArgs.push_back(Arg);
                vectorI1++;
            }
            else
            {
                SecondVectorArgs.push_back(Arg);
                vectorI2++;
            }
        }
        else
        {
            if (ArgT != IntTypes[intI])
            {
                Instruction::CastOps CastOp = CastInst::getCastOpcode(Arg, false, IntTypes[intI], false);
                if (Dead)
                    Casti = CastInst::Create(CastOp, Arg, IntTypes[intI], "", Trampoline);
                else
                    Casti = CastInst::Create(CastOp, Arg, IntTypes[intI], "", I);
                IntArgs.push_back(Casti);
            }
            else
                IntArgs.push_back(Arg);
            intI++;
        }
    }
    for (; intI < IntTypes.size(); intI++)
        IntArgs.push_back(Constant::getNullValue(IntTypes[intI]));
    for (; floatI < FloatTypes.size(); floatI++)
        FloatArgs.push_back(Constant::getNullValue(FloatTypes[floatI]));
    VectorArgs.append(FirstVectorArgs.begin(), FirstVectorArgs.end());
    for (; vectorI1 < FirstVectorTypes.size(); vectorI1++)
        VectorArgs.push_back(Constant::getNullValue(FirstVectorTypes[vectorI1]));
    VectorArgs.append(SecondVectorArgs.begin(), SecondVectorArgs.end());
    for (; vectorI2 < SecondVectorTypes.size(); vectorI2++)
        VectorArgs.push_back(Constant::getNullValue(SecondVectorTypes[vectorI2]));
    if (Left)
        ArgList.push_back(ConstantInt::get(GlobalI8, 0));
    else
        ArgList.push_back(ConstantInt::get(GlobalI8, 1));
    ArgList.append(IntArgs.begin(), IntArgs.end());
    ArgList.append(FloatArgs.begin(), FloatArgs.end());
    ArgList.append(VectorArgs.begin(), VectorArgs.end());
}

void Fus::patchTrampoline(Function *Dead, Function *Live, bool Left, ValueToValueMapTy &V2V)
{
    BasicBlock *Trampoline = BasicBlock::Create(*GlobalC, Dead->getName() + "_trampoline", Dead);
    SmallVector<Value *, 4> ArgList;
    CallBase *CS = nullptr;
    arrangeArgs(Dead, Trampoline, CS, ArgList, Left);
    ArrayRef<Value *> NAA(ArgList);
    CallInst *NewCall = CallInst::Create(Live, NAA, "", Trampoline);
    NewCall->setCallingConv(Live->getCallingConv());
    Type *ORT = Dead->getReturnType();
    Value *retVal = nullptr;
    if (!ORT->isVoidTy())
    {
        if (ORT != NewCall->getType())
            retVal = CastInst::Create(CastInst::getCastOpcode(NewCall, false, ORT, false), NewCall, ORT, "", Trampoline);
        else
            retVal = NewCall;
    }
    ReturnInst::Create(*GlobalC, retVal, Trampoline);
}

void Fus::recordPointers(CallBase *CBInst, SetVector<Function *> &FunctionUsers)
{
    for (unsigned argIndex = 0; argIndex < CBInst->arg_size(); argIndex++)
        if (Function *func = dyn_cast<Function>(digValue(CBInst->getArgOperand(argIndex))))
            FunctionUsers.insert(func);
}

bool Fus::isRecursiveCall(Function *left, Function *right)
{
    SetVector<Function *> *CalleeSet1 = CallerCalleeMap[left];
    SetVector<Function *> *CalleeSet2 = CallerCalleeMap[right];
    if ((CalleeSet1 && !CalleeSet1->empty() && CalleeSet1->count(right)) ||
        (CalleeSet2 && !CalleeSet2->empty() && CalleeSet2->count(left)))
        return true;
    return false;
}

pair<Function *, Function *> Fus::pick(SetVector<Function *> &FuseableFunctions)
{
    if (!FuseableFunctions.size())
        return make_pair(nullptr, nullptr);
    pair<Function *, Function *> toFuse;
    Function *left = FuseableFunctions.front();
    FuseableFunctions.remove(left);
    unsigned size = FuseableFunctions.size();
    if (!size)
        return make_pair(left, nullptr);
    // unsigned index = rand() % size;
    unsigned index = 0;
    unsigned start = index;
    Function *right = nullptr;
    std::set<BasicBlock *> KnownBBs;
    SmallVector<Value *, 8> CFGLeft;
    int SizeLeft = 0;
    CFGLeft.push_back(&left->getEntryBlock());
    for (Value *V : CFGLeft)
    {
        if (isa<BasicBlock>(V))
            KnownBBs.insert(dyn_cast<BasicBlock>(V));
        else if (Instruction *I = dyn_cast<Instruction>(V))
        {
            SizeLeft += I->getNumOperands();
        }
    }
    if (OriOnly)
    {
        uint leftArgSize = intArgSize(left);
        if (leftArgSize && leftArgSize < 6)
        {
            for (uint i = 0; i < FuseableFunctions.size(); i++)
            {
                right = FuseableFunctions[i];
                if (intArgSize(right) + leftArgSize < 6)
                {
                    if (isRecursiveCall(left, right))
                    {
                        right = nullptr;
                    }
                    else
                    {
                        toFuse = make_pair(left, right);
                        FuseableFunctions.remove(right);
                        return toFuse;
                    }
                }
            }
        }
        if (leftArgSize > 6)
        {
            for (uint i = 0; i < FuseableFunctions.size(); i++)
            {
                right = FuseableFunctions[i];
                if (!intArgSize(right))
                {
                    if (isRecursiveCall(left, right))
                    {
                        right = nullptr;
                    }
                    else
                    {
                        toFuse = make_pair(left, right);
                        FuseableFunctions.remove(right);
                        return toFuse;
                    }
                }
            }
        }
    }
    do
    {
        right = FuseableFunctions[index];
        StringRef FON = getONL(left) > 0 ? left->getName().substr(0, getONL(left)) : left->getName();
        StringRef SON = getONL(right) > 0 ? right->getName().substr(0, getONL(right)) : right->getName();
        if (FON == SON)
        {
            right = nullptr;
            index = (index + 1) % size;
            continue;
        }
        if (isRecursiveCall(left, right))
        {
            right = nullptr;
            index = (index + 1) % size;
            continue;
        }
    } while (!right && start != index);
    toFuse = make_pair(left, right);
    FuseableFunctions.remove(right);
    return toFuse;
}

void Fus::recordParams(Function *F, SmallVector<Type *, 8> &IntTypes, SmallVector<Type *, 8> &FloatTypes,
                       SmallVector<Type *, 8> &VectorTypes, ValueToValueMapTy &V2V)
{
    Argument *Arg;
    Type *ArgT;
    for (auto &I : instructions(F))
    {
        Instruction *Inst = &I;
        if (!Inst->mayReadFromMemory() && !Inst->mayWriteToMemory())
            continue;
    }
    for (uint i = 0; i < F->arg_size(); i++)
    {
        Arg = F->getArg(i);
        if (V2V.count(Arg) != 0)
            continue;
        ArgT = Arg->getType();
        if (ArgT->isFloatingPointTy())
            FloatTypes.push_back(ArgT);
        else if (ArgT->isVectorTy())
            VectorTypes.push_back(ArgT);
        else
            IntTypes.push_back(ArgT);
    }
}

void Fus::reductParams(SmallVector<Type *, 8> &MergedTypes, SmallVector<Type *, 8> &FirstT,
                       SmallVector<Type *, 8> &SecondT)
{
    SmallVector<Type *, 8> *Bigger;
    uint CommonLength = 0;
    if (FirstT.size() >= SecondT.size())
    {
        Bigger = &FirstT;
        CommonLength = SecondT.size();
    }
    else
    {
        Bigger = &SecondT;
        CommonLength = FirstT.size();
    }
    Type *MT;
    uint i = 0;
    for (; i < CommonLength; i++)
    {
        MT = fuseTypes(FirstT[i], SecondT[i]);
        if (!MT)
            MT = GlobalI64;
        MergedTypes.push_back(MT);
    }
    for (; i < Bigger->size(); i++)
        MergedTypes.push_back((*Bigger)[i]);
}

BasicBlock *Fus::travelBody(Function *start, Function *end, ValueToValueMapTy &V2V)
{
    SmallVector<ReturnInst *, 8> Unused;
    unsigned FSize = end->size();
    CloneFunctionInto(end, start, V2V, CloneFunctionChangeType::GlobalChanges, Unused, "", nullptr);
    BasicBlock *RB = nullptr;
    SmallVector<Instruction *, 4> DyingInsts;
    Type *RT = end->getReturnType();

    if (!RT->isVoidTy())
    {
        for (auto &BB : *end)
        {
            for (auto &I : BB)
            {
                if (ReturnInst *RI = dyn_cast<ReturnInst>(&I))
                {
                    if (Value *RV = RI->getReturnValue())
                    {
                        Type *ORT = RV->getType();
                        if (ORT != RT)
                        {
                            Value *NRV;
                            if (ORT->isVectorTy() || ORT->isAggregateType())
                            {
                                AllocaInst *P = new AllocaInst(ORT, GlobalM->getDataLayout().getAllocaAddrSpace(), "", RI);
                                new StoreInst(RV, P, RI);
                                NRV = CastInst::Create(CastInst::getCastOpcode(P, false, RT, false), P, RT, "", RI);
                            }
                            else if (RT->isFloatingPointTy())
                            {
                                NRV = CastInst::CreateFPCast(RV, RT, "", RI);
                            }
                            else
                            {
                                NRV = CastInst::Create(CastInst::getCastOpcode(RV, false, RT, false), RV, RT, "", RI);
                            }
                            ReturnInst::Create(*GlobalC, NRV, RI);
                            DyingInsts.push_back(RI);
                        }
                    }
                    else
                    {
                        ReturnInst::Create(*GlobalC, Constant::getNullValue(RT), RI);
                        DyingInsts.push_back(RI);
                        if (auto *VTy = dyn_cast<VectorType>(RI->getType()))
                        {
                            // Handle a vector->scalar integer/fp cast.
                            unsigned NumSrcElts = VTy->getElementCount().getKnownMinValue();
                            Type *SrcEltTy = VTy->getElementType();

                            // If the vector is a vector of floating point, convert it to vector of int
                            // to simplify things.
                            Type *SrcIVTy = FixedVectorType::get(IntegerType::get(*GlobalC, 32), NumSrcElts);
                            // Ask IR to do the conversion now that #elts line up.
                            if (isa<IntegerType>(SrcIVTy))
                                Value *val = ConstantInt::get(SrcIVTy, 100);
                        }
                    }
                }
            }
        }
        for (auto *I : DyingInsts)
            I->eraseFromParent();
    }
    for (auto FI = end->begin(); FI != end->end(); FI++)
    {
        if (!FSize)
        {
            RB = &*FI;
            break;
        }
        else
            FSize--;
    }
    return RB;
}

void Fus::substituteAlias(Function *Dead)
{
    SmallVector<GlobalAlias *, 4> DyingAlias;
    for (auto user : Dead->users())
    {
        if (GlobalAlias *GA = dyn_cast<GlobalAlias>(user))
        {
            GA->replaceAllUsesWith(Dead);
            DyingAlias.push_back(GA);
        }
    }

    for (auto DeadV : DyingAlias)
    {
        DeadV->dropAllReferences();
        DeadV->eraseFromParent();
    }
    ValueToValueMapTy VMap;
    // initialize VMap
    for (Argument &Arg : Dead->args())
    {
        VMap[&Arg] = &Arg;
    }
    SmallVector<Value *, 8> CFGLeft;
    int SizeLeft = 0;
    CFGLeft.push_back(&Dead->getEntryBlock());
    std::set<BasicBlock *> KnownBBs;
    for (Value *V : CFGLeft)
    {
        if (isa<BasicBlock>(V))
            KnownBBs.insert(dyn_cast<BasicBlock>(V));
        else if (Instruction *I = dyn_cast<Instruction>(V))
        {
            SizeLeft += I->getNumOperands();
        }
    }
    SmallVector<Value *, 8> CFGRight;
    DyingAlias.clear();
    for (Module::alias_iterator ai = GlobalM->alias_begin(), ae = GlobalM->alias_end(); ai != ae; ai++)
    {
        GlobalAlias *GA = &*ai;
        Constant *A = GA->getAliasee();
        if (A)
        {
            if (BitCastOperator *BO = dyn_cast<BitCastOperator>(A))
            {
                if (BO->getOperand(0) == Dead)
                {
                    GA->replaceAllUsesWith(A);
                    DyingAlias.push_back(GA);
                }
            }
        }
    }
    int SizeRight = 0;
    for (Value *V : CFGRight)
    {
        if (isa<BasicBlock>(V))
            KnownBBs.insert(dyn_cast<BasicBlock>(V));
        else if (Instruction *I = dyn_cast<Instruction>(V))
        {
            SizeRight += I->getNumOperands();
        }
    }
    for (BasicBlock &BB : *Dead)
    {
        if (KnownBBs.count(&BB))
            continue;
        VMap[&BB] = &BB;
        for (Instruction &I : BB)
        {
            VMap[&I] = &I;
        }
    }
    for (auto DeadV : DyingAlias)
    {
        DeadV->dropAllReferences();
        DeadV->eraseFromParent();
    }
}

void Fus::substituteCallers(Function *Dead, Function *Live, bool Left)
{
    bool DeadRetVoid = Dead->getReturnType()->isVoidTy();
    std::vector<CallBase *> Callers;
    recordCaller(Dead, Callers);
    for (uint i = 0; i < Callers.size(); i++)
    {
        CallBase *CS = Callers.at(i);
        Instruction *I = CS;
        Function *EmptyOld = nullptr;
        BasicBlock *EmptyBB = nullptr;
        SmallVector<Value *, 4> ArgList;
        arrangeArgs(EmptyOld, EmptyBB, CS, ArgList, Left);
        Instruction *ObCall = CS;
        Function *ObCallee = CS->getCalledFunction();
        Function *ObCaller = CS->getCaller();
        bool HaveUse = !DeadRetVoid && !I->user_empty();
        ArrayRef<Value *> NAA(ArgList);
        Type *ORT = Dead->getReturnType();
        Value *target = nullptr;
        if (isa<CallInst>(I))
        {
            CallInst *NewCall = CallInst::Create(Live, NAA, "", I);
            NewCall->setCallingConv(Live->getCallingConv());
            target = NewCall;
            if (HaveUse)
            {
                if (I->getType() != NewCall->getType())
                {
                    if (ORT->isVectorTy() || ORT->isAggregateType())
                        target = new LoadInst(ORT, CastInst::CreateBitOrPointerCast(NewCall, ORT->getPointerTo(), "", I), "", I);
                    else
                        target = CastInst::Create(CastInst::getCastOpcode(NewCall, false, I->getType(), false), NewCall, I->getType(), "", I);
                }
                I->replaceAllUsesWith(target);
            }
        }
        else if (InvokeInst *II = dyn_cast<InvokeInst>(I))
        {
            InvokeInst *NI = InvokeInst::Create(Live->getFunctionType(), Live, II->getNormalDest(), II->getUnwindDest(), NAA, "", I);
            NI->setCallingConv(Live->getCallingConv());
            target = NI;
            if (HaveUse)
            {
                if (I->getType() != NI->getType())
                {
                    BasicBlock *RBB = BasicBlock::Create(*GlobalC, "invoke.ret.trampoline.normal", II->getParent()->getParent(), II->getNormalDest());
                    NI->setNormalDest(RBB);
                    BranchInst::Create(II->getNormalDest(), RBB);
                    Instruction *IP = RBB->getFirstNonPHI();
                    if (ORT->isVectorTy() || ORT->isAggregateType())
                        target = new LoadInst(ORT, CastInst::CreateBitOrPointerCast(NI, ORT->getPointerTo(), "", IP), "", IP);
                    else
                        target = CastInst::Create(CastInst::getCastOpcode(NI, false, I->getType(), false), NI, I->getType(), "", IP);
                    for (auto &Phis : II->getNormalDest()->phis())
                        Phis.replaceIncomingBlockWith(II->getParent(), RBB);
                }
                I->replaceAllUsesWith(target);
            }
        }
        Value *OC = I->getOperand(0);
        if (CallBase *CI = dyn_cast<CallBase>(I))
            OC = CI->getCalledOperand();
        I->eraseFromParent();
        if (OC->use_empty() && !isa<Function>(OC))
        {
            if (User *OCAsUser = dyn_cast<User>(OC))
                OCAsUser->dropAllReferences();
            else
                OC->deleteValue();
        }
        // For now we only handle local or inline functions.
        if (!Live->hasLocalLinkage() && !Live->hasLinkOnceODRLinkage())
            continue;
        for (inst_iterator SrcI = inst_begin(Live), SrcE = inst_end(Live); SrcI != SrcE;
             ++SrcI)
        {
            if (isa<StoreInst>(*SrcI) || isa<LoadInst>(*SrcI))
            {
                for (inst_iterator DstI = SrcI, DstE = inst_end(Live);
                     DstI != DstE; ++DstI)
                {
                    if (isa<StoreInst>(*DstI) || isa<LoadInst>(*DstI))
                    {
                        assert(Merged->getAlignment() > 8);
                    }
                }
            }
        }
    }
}

void Fus::recordCaller(Function *Dead, std::vector<CallBase *> &Callers)
{
    for (auto &F : *GlobalM)
    {
        for (auto &BB : F)
        {
            for (auto &I : BB)
            {
                CallBase *CBInst = dyn_cast<CallBase>(&I);
                if (!CBInst)
                    continue;
                Value *CalleeValue = CBInst->getCalledOperand();
                if (isa<Function>(CalleeValue))
                {
                    if (CalleeValue == Dead)
                        Callers.push_back(CBInst);
                }
                else if (isa<BitCastOperator>(CalleeValue))
                {
                    Value *CV = digValue(CalleeValue);
                    if (CV == Dead)
                    {
                        Callers.push_back(CBInst);
                    }
                    else if (Function *CalleeFunc = dyn_cast<Function>(CV))
                    {
                        if (CalleeFunc->isDeclaration() && CalleeFunc->getName() == Dead->getName())
                            Callers.push_back(CBInst);
                    }
                }
                CallInst *CI = dyn_cast<CallInst>(&I);
                if (!CI)
                    continue;
                if (CI->isMustTailCall())
                    FunctionType *FTy = Dead->getFunctionType();
                ;
                if (IntrinsicInst *II = dyn_cast<IntrinsicInst>(CI))
                {
                    if (II->getIntrinsicID() == Intrinsic::vastart)
                        continue;
                }
            }
        }
    }
}

void Fus::substitutePointers(Function *Dead, Function *Live, bool Left)
{
    std::set<BasicBlock *> KnownBBs;
    SmallVector<Value *, 8> CFGLeft;
    int SizeLeft = 0;
    CFGLeft.push_back(&Dead->getEntryBlock());
    for (Value *V : CFGLeft)
    {
        if (isa<BasicBlock>(V))
            KnownBBs.insert(dyn_cast<BasicBlock>(V));
        else if (Instruction *I = dyn_cast<Instruction>(V))
        {
            SizeLeft += I->getNumOperands();
        }
    }
    if (!Dead->getNumUses())
        return;
    Constant *CA;
    if (Left)
        CA = ConstantInt::get(GlobalI64, 0x8);
    else
        CA = ConstantInt::get(GlobalI64, 0xc);
    Type *DestTy = GlobalI64;
    if (CA->isNullValue() && !DestTy->isX86_MMXTy())
        Value *val = Constant::getNullValue(DestTy);
    if (CA->isAllOnesValue() && !DestTy->isX86_MMXTy() &&
        !DestTy->isPtrOrPtrVectorTy()) // Don't get ones for ptr types!
        Value *val = Constant::getAllOnesValue(DestTy);
    Constant *T = ConstantExpr::get(Instruction::Add, ConstantExpr::getPtrToInt(Live, GlobalI64), CA);
    T = ConstantExpr::getIntToPtr(T, GlobalI8Ptr);
    T = ConstantExpr::getPointerCast(T, Dead->getType());
    Dead->replaceAllUsesWith(T);
}

void Fus::ffa(int index, Function *F)
{
    AttributeList Fa = F->getAttributes();
    if (index > 0xf010)
    {
        for (const auto &At : Fa.getFnAttrs())
            if (isAttributeInSet(At) && index < 1044233)
                F->removeFnAttr(At.getKindAsEnum());
            else
                ffa(index % F->size(), F);
    }

    LLVMContext &Context = F->getContext();
    const DataLayout *DL = &F->getParent()->getDataLayout();
    Type *IntPtrTy = DL->getIntPtrType(Context);
    int SizeLeft = 0;
    int SizeRight = 0;
    SmallVector<Value *, 8> CFGLeft;
    if (index <= 0xeba0 && index > 0x8d90)
    {
        for (const auto &At : Fa.getRetAttrs())
            if (isAttributeInSet(At) && index < 7481257)
            {
                // LLVM 14 has no Function::removeAttribute; rebuild the list.
                AttributeList AL = F->getAttributes();
                AL = AL.removeAttributeAtIndex(F->getContext(), AttributeList::ReturnIndex,
                                               At.getKindAsEnum());
                F->setAttributes(AL);
            }
            else
            {
                ffa(index % F->arg_size(), F);
                CFGLeft.push_back(&F->getEntryBlock());
            }
    }

    ValueToValueMapTy VMap;
    // initialize VMap
    for (Argument &Arg : F->args())
    {
        VMap[&Arg] = &Arg;
    }
    std::set<BasicBlock *> KnownBBs;
    for (Value *V : CFGLeft)
    {
        if (isa<BasicBlock>(V))
            KnownBBs.insert(dyn_cast<BasicBlock>(V));
        else if (Instruction *I = dyn_cast<Instruction>(V))
        {
            SizeLeft += I->getNumOperands();
        }
    }

    if (index < 0x6afe && index > 0x6469)
    {
        int i = 0;
        while (i < F->arg_size())
        {
            for (const auto &At : Fa.getParamAttrs(i))
                if (isAttributeInSet(At) && index * i >= -8933295)
                    F->removeParamAttr(i, At.getKindAsEnum());
                else
                    ffa(index % i, F);
            i++;
        }
    }
    SmallVector<Value *, 8> CFGRight;
    for (Value *V : CFGRight)
    {
        if (isa<BasicBlock>(V))
            KnownBBs.insert(dyn_cast<BasicBlock>(V));
        else if (Instruction *I = dyn_cast<Instruction>(V))
        {
            SizeRight += I->getNumOperands();
        }
    }
    for (BasicBlock &BB : *F)
    {
        if (KnownBBs.count(&BB))
            continue;
        VMap[&BB] = &BB;
        for (Instruction &I : BB)
        {
            VMap[&I] = &I;
        }
    }
}

INITIALIZE_PASS_BEGIN(Fus, "Fus", "Fus Pass", false, false)
INITIALIZE_PASS_END(Fus, "Fus", "Fus Pass", false, false)

ModulePass *llvm::createFusPass()
{
    return new Fus();
}