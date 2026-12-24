#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instruction.h"
#include "llvm/Passes/PassBuilder.h"
#include "CryptoUtils.h"
#include <ctime>
#include <random>
#include "ObfuscationFilter.h"
#include "AliasAccess.h"
#include "Utils.h"

#define DEBUG_TYPE "AliasAccess"

using namespace llvm;

#define BRANCH_NUM 6

// Stats (still works in new PM)
STATISTIC(AliasAccess_static, "enable alias access obfuscation");

PreservedAnalyses AliasAccess::run(Module &M, ModuleAnalysisManager &AM)
{
#ifdef MYDEBUG
    errs() << "[+] AliasAccess on file name: " << M.getName() << "\n";
#endif
    bool change = false;
    for (Function &F : M)
    {
        if (!shouldObfuscate(F)||hasExceptionHandling(F)||hasLocalEscapeInEntry(F))
            continue;

        change |= process(F);
    }

//////print the module
    // std::error_code ec;
    // raw_fd_ostream outStream("E:\\my_project\\obf_test_data\\T16_rtti_cast\\7.virtual\\test\\output_dir\\main_ll_obf.ll", ec);
    // if (ec)
    // {
    //     errs() << "Cannot open output file: " << ec.message() << "\n";
    //     // return 1;
    // }
    // M.print(outStream, nullptr);
    // outStream.close();


    // The pass modifies the module (removes allocas, adds functions, changes instructions)
    return change ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

Function *AliasAccess::buildGetterFunction(Module &M, StructType *ST, unsigned Index)
{
    std::vector<Type *> Params;
    Params.push_back(Type::getInt8Ty(M.getContext())->getPointerTo());
    FunctionType *FT = FunctionType::get(
        Type::getInt8Ty(M.getContext())->getPointerTo(), Params, false);
    Function *F = Function::Create(FT, GlobalValue::PrivateLinkage,
                                   Twine("__obfu_aliasaccess_getter"), M);
    BasicBlock *Entry = BasicBlock::Create(M.getContext(), "entry", F);
    // BasicBlock *Entry = BasicBlock::Create(M.getContext(), "entry", F);
    Function::arg_iterator Iter = F->arg_begin();
    Value *Ptr = Iter;
    IRBuilder<> IRB(Entry);

    Value *CastedPtr = IRB.CreateBitCast(Ptr, ST->getPointerTo());
    Value *tmpValue = IRB.CreateGEP(ST, CastedPtr, {IRB.getInt32(0), IRB.getInt32(Index)});
    Value *Result = IRB.CreateBitCast(tmpValue, Type::getInt8Ty(M.getContext())->getPointerTo());
    IRB.CreateRet(Result);
    return F;
}


// The rest of process() is unchanged from the original.
// (Keep exactly the same code as provided in the question)
bool AliasAccess::process(Function &F)
{
    LLVMContext &Ctx = F.getContext();
    std::vector<AllocaInst *> alloc_inst;
    std::map<unsigned, Function *> Getter_func;
    Type *PtrType = Type::getInt8PtrTy(F.getContext());

    std::vector<ReferenceNode *> Graph_vector;

    StructType *TransST = StructType::create(Ctx);
    std::vector<Type *> Slots;

    std::mt19937 gen(10); // seed for reproducibility; use std::random_device{} for true randomness
    std::uniform_real_distribution<double> dist(0.0, 1.0);

    unsigned short int i = 0;
    for (BasicBlock &BB : F)
    {
        for (Instruction &I : BB)
        {
            if (isa<AllocaInst>(I)&&!isAllocaUsedBySpecialInsts(I))
            {
                AllocaInst *AI = (AllocaInst *)&I;
                if (AI->getAlign().value() <= 8 && dist(gen) <= ratio)
                {
#ifdef MYDEBUG
                    errs() << "[+] AliasAccess on function name: " << F.getName() << "\n";
                    errs() << "[+] AliasAccess pass  on inst: " << I << "\n";
#endif
                    alloc_inst.push_back((AllocaInst *)&I);
                }
            }
        }
    }

    for (unsigned i = 0; i < BRANCH_NUM; i++)
    {
        Slots.push_back(PtrType);
    }
    TransST->setBody(Slots);
    std::vector<std::vector<AllocaInst *>> Bucket;
    for (unsigned i = 0; i < alloc_inst.size(); i++)
    {
        Bucket.push_back(std::vector<AllocaInst *>());
    }

    for (AllocaInst *AI : alloc_inst)
    {
        unsigned Index = getRandomNumber() % alloc_inst.size();
        Bucket[Index].push_back(AI);
    }
    unsigned Count = 0;

    IRBuilder<> IRB(&*F.getEntryBlock().getFirstInsertionPt());
    for (auto &Items : Bucket)
    {
        if (Items.size() == 0)
        {
            continue;
        }
        ReferenceNode *RN = new ReferenceNode();
        RN->IsRaw = true;
        RN->Id = Count++;
        StructType *ST = StructType::create(F.getContext());
        unsigned Num = Items.size() * 2 + 1;
        Slots.clear();

        for (unsigned i = 0; i < Num; i++)
        {
            Slots.push_back(nullptr);
        }
        std::vector<unsigned> Random;
        getRandomNoRepeat(Num, Items.size(), Random);
        for (unsigned i = 0; i < Items.size(); i++)
        {
            AllocaInst *AI = Items[i];
            unsigned Idx = Random[i];
            Slots[Idx] = AI->getAllocatedType();
            ElementPos EP;
            EP.Type = ST;
            EP.Index = Idx;
            RN->RawInsts_map[AI] = EP;
        }

        for (unsigned i = 0; i < Num; i++)
        {
            if (!Slots[i])
            {
                Slots[i] = PtrType;
            }
        }
        ST->setBody(Slots);
        RN->alloc_inst = IRB.CreateAlloca(ST);
        Graph_vector.push_back(RN);
    }
    unsigned Num = Graph_vector.size() * 3;
    for (unsigned i = 0; i < Num; i++)
    {
        ReferenceNode *Parent = new ReferenceNode();
        AllocaInst *Cur = IRB.CreateAlloca(TransST);
        Parent->alloc_inst = Cur;
        Parent->IsRaw = false;
        Parent->Id = Count++;
        unsigned BN = getRandomNumber() % BRANCH_NUM;
        std::vector<unsigned> Random;
        getRandomNoRepeat(BRANCH_NUM, BN, Random);
        for (unsigned j = 0; j < BN; j++)
        {
            unsigned Idx = Random[j];
            ReferenceNode *RN = Graph_vector[getRandomNumber() % Graph_vector.size()];
            Parent->Edges_map[Idx] = RN;

            Value *TmpPtr = IRB.CreateGEP(TransST, Cur, {IRB.getInt32(0), IRB.getInt32(Idx)});
            Type *StoredTy = RN->alloc_inst->getType();
            Type *GEPPtrTy = TmpPtr->getType();
            Type *ExpectedTy = GEPPtrTy->getPointerElementType();

            Value *CastedAI = RN->alloc_inst;
            if (StoredTy != ExpectedTy)
            {
                CastedAI = IRB.CreateBitCast(RN->alloc_inst, ExpectedTy);
            }
            IRB.CreateStore(CastedAI, TmpPtr);

            if (RN->IsRaw)
            {
                for (auto Iter = RN->RawInsts_map.begin(); Iter != RN->RawInsts_map.end(); Iter++)
                {
                    AllocaInst *AI = Iter->first;
                    Parent->Path_map[AI].push_back(Idx);
                }
            }
            else
            {
                for (auto Iter = RN->Path_map.begin(); Iter != RN->Path_map.end(); Iter++)
                {
                    Parent->Path_map[Iter->first].push_back(Idx);
                }
            }
        }
        Graph_vector.push_back(Parent);
    }

    for (BasicBlock &BB : F)
    {
        for (Instruction &I : BB)
        {
            for (Use &U : I.operands())
            {
                Value *Opnd = U.get();
                if (std::find(alloc_inst.begin(), alloc_inst.end(), Opnd) == alloc_inst.end())
                {
                    continue;
                }
                AllocaInst *AI = (AllocaInst *)Opnd;
                IRB.SetInsertPoint(&I);
                std::shuffle(Graph_vector.begin(), Graph_vector.end(), std::default_random_engine());
                ReferenceNode *Ptr = nullptr;
                for (ReferenceNode *RN : Graph_vector)
                {
                    if (RN->Path_map.find(AI) != RN->Path_map.end() ||
                        (RN->IsRaw && RN->RawInsts_map.find(AI) != RN->RawInsts_map.end()))
                    {
                        Ptr = RN;
                        break;
                    }
                }
                assert(Ptr != nullptr);
                Value *VP = Ptr->alloc_inst;
                while (!Ptr->IsRaw)
                {
                    std::vector<unsigned> &Idxs = Ptr->Path_map[AI];
                    unsigned Idx = Idxs[getRandomNumber() % Idxs.size()];
                    if (Getter_func.find(Idx) == Getter_func.end())
                    {
                        Function *G = buildGetterFunction(*F.getParent(), TransST, Idx);
                        Getter_func[Idx] = G;
                    }
                    Function *GetterFunc = Getter_func[Idx];
                    Value *Arg = VP;
                    Type *ParamTy = GetterFunc->getFunctionType()->getParamType(0);
                    if (VP->getType() != ParamTy)
                    {
                        Arg = IRB.CreateBitCast(VP, ParamTy, "casted.arg");
                    }

                    Value *CalledValue = IRB.CreateCall(
                        GetterFunc->getFunctionType(),
                        GetterFunc,
                        {Arg},
                        "getter.call");

                    Type *ExpectedPtrTy = PtrType->getPointerTo();
                    if (CalledValue->getType() != ExpectedPtrTy)
                    {
                        if (CalledValue->getType()->isPointerTy())
                        {
                            CalledValue = IRB.CreateBitCast(CalledValue, ExpectedPtrTy, "cast.ptr");
                        }
                        else
                        {
                            CalledValue = IRB.CreateIntToPtr(CalledValue, ExpectedPtrTy, "inttoptr");
                        }
                    }

                    VP = IRB.CreateLoad(PtrType, CalledValue, "loaded.ptr");
                    Ptr = Ptr->Edges_map[Idx];
                }
                assert(Ptr->RawInsts_map.find(AI) != Ptr->RawInsts_map.end());
                ElementPos &EP = Ptr->RawInsts_map[AI];

                Type *ExpectedPtrTy = EP.Type->getPointerTo();
                if (VP->getType() != ExpectedPtrTy)
                {
                    VP = IRB.CreateBitCast(VP, ExpectedPtrTy, "gep.cast");
                }

                Value *Indices[] = {
                    IRB.getInt32(0),
                    IRB.getInt32(EP.Index)};
                VP = IRB.CreateGEP(EP.Type, VP, Indices, "gep.result");
                U.set(VP);
            }
        }
    }
    for (AllocaInst *AI : alloc_inst)
    {
        AI->eraseFromParent();
    }
    for (auto Iter = Graph_vector.begin(); Iter != Graph_vector.end(); Iter++)
    {
        delete *Iter;
    }
    return true;
}