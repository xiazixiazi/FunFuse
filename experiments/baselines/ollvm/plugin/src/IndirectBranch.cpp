#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instruction.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/ModuleUtils.h"
#include "llvm/IR/DebugInfo.h"

#include "IndirectBranch.h"
#include "ObfuscationFilter.h"
#include <random>
#include <iostream> // Make sure to include this

using namespace llvm;

PreservedAnalyses IndirectBranch::run(Module &M, ModuleAnalysisManager &AM)
{
    // Remove all debug info from the module before processing
    llvm::StripDebugInfo(M);

#ifdef MYDEBUG
    errs() << "[+] IndirectBranch_pass file name->" << M.getName() << "\n";
#endif
    bool changed = false;
    for (Function &F : M)
    {
        if (!shouldObfuscate(F))
            continue;
        changed |= process(F);
    }

    // std::error_code ec;
    // raw_fd_ostream outStream(std::string("E:\\my_project\\obf_test_data\\test_data_fromwangyingqi\\T58_problem\\058_browser_stealer_debug\\x64\\Release\\")+M.getName().str()+"_indirect.ll", ec);
    // if (ec)
    // {
    //     errs() << "Cannot open output file: " << ec.message() << "\n";
    //     // return 1;
    // }
    // M.print(outStream, nullptr);
    // outStream.close();

    // The pass modifies the module (adds global variables, changes terminators)
    return changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

void IndirectBranch::get_target_bb(Function &F)
{
    unsigned array_idx = 0;
    for (auto &BB : F)
    {
        if (auto *bb_terminal_inst = dyn_cast<BranchInst>(BB.getTerminator()))
        {
            if (bb_terminal_inst->isConditional() && array_idx < 100)
            {
                bb_target_vector.push_back(&BB);

                unsigned num_success = bb_terminal_inst->getNumSuccessors();
                for (unsigned I = 0; I < num_success; I++)
                {
                    BasicBlock *Succ = bb_terminal_inst->getSuccessor(I);

                    // Only add if not already present
                    if (bb_addr_idx_map.find(Succ) == bb_addr_idx_map.end())
                    {
                        bb_addr_idx_map[Succ] = array_idx++;
                    }
                }
            }
        }
    }

    // std::cout << "Map size: " << bb_addr_idx_map.size() << std::endl;
    // for (const auto &pair : bb_addr_idx_map)
    // {
    //     std::cout << "Block: " << pair.first->getName().str()
    //               << " -> Index: " << pair.second << std::endl;
    // }
}

// parameter: Function F
//  return: a global void * array[]
GlobalVariable *IndirectBranch::getIndirectTargets(Function &F, ConstantInt *EncKey)
{
    std::string GVName(F.getName().str() + "_IndirectBrTargets");
    GlobalVariable *GV_constant_array = F.getParent()->getNamedGlobal(GVName);

    LLVMContext &ctx = F.getContext();
    Module &M = *F.getParent();

    if (GV_constant_array)
        return GV_constant_array;

    // encrypt branch targets
    std::vector<Constant *> bb_addr_vector_jiami(bb_addr_idx_map.size());


    for (const auto pair : bb_addr_idx_map)
    {
        Constant *basic_block_addr = ConstantExpr::getBitCast(BlockAddress::get(pair.first), Type::getInt8PtrTy(ctx));
#ifndef MYDEBUG
        basic_block_addr = ConstantExpr::getGetElementPtr(Type::getInt8Ty(ctx), basic_block_addr, EncKey);
#endif
        // bb_addr_vector_jiami[pair.second] = basic_block_addr;
        bb_addr_vector_jiami[pair.second] = basic_block_addr;
    }

    ArrayType *array_type = ArrayType::get(Type::getInt8PtrTy(ctx), bb_addr_vector_jiami.size());

    ArrayRef<Constant *> array_ref(bb_addr_vector_jiami);

    Constant *constant_array = ConstantArray::get(array_type, array_ref);
    GV_constant_array = new GlobalVariable(M, array_type, false, GlobalValue::LinkageTypes::PrivateLinkage, constant_array, GVName);

    appendToCompilerUsed(M, {GV_constant_array});

    return GV_constant_array;
}

bool IndirectBranch::process(Function &F)
{
#ifdef MYDEBUG
    errs() << "[+] IndirectBranch_pass function name->" << F.getName() << "\n";
#endif

    LLVMContext &Ctx = F.getContext();

    // Init member fields
    bb_addr_idx_map.clear();
    bb_target_vector.clear();
    // llvm cannot split critical edge from IndirectBrInst
    // SplitAllCriticalEdges(F, CriticalEdgeSplittingOptions(nullptr, nullptr));
    get_target_bb(F);

    if (bb_target_vector.empty())
    {
        return false;
    }

    uint8_t V = RandomEngine.get_uint8_t();
    
    IntegerType *intType = Type::getInt32Ty(Ctx);
    const DataLayout &DL = F.getParent()->getDataLayout();
    unsigned pointerSize = DL.getPointerSize();

    if (pointerSize == 8)
    {
        intType = Type::getInt64Ty(Ctx);
    }

    ConstantInt *EncKey = ConstantInt::get(intType, V, true);
    ConstantInt *EncKey1 = ConstantInt::get(intType, -V, true);

    ConstantInt *Zero = ConstantInt::get(intType, 0, false);
    GlobalVariable *BB_address_array_global = getIndirectTargets(F, EncKey1);

    for (auto BB : bb_target_vector)
    {

#ifdef MYDEBUG
    errs() << "[+] indirect branch on basic block: " << BB->getName() << "\n";
#endif
        auto *bb_terminal_inst = dyn_cast<BranchInst>(BB->getTerminator());

        {
            IRBuilder<> builder(bb_terminal_inst);

            Value *Cond = bb_terminal_inst->getCondition();
            Value *Idx;
            Value *TIdx, *FIdx;

            TIdx = ConstantInt::get(intType, bb_addr_idx_map[bb_terminal_inst->getSuccessor(0)]);
            FIdx = ConstantInt::get(intType, bb_addr_idx_map[bb_terminal_inst->getSuccessor(1)]);
            Idx = builder.CreateSelect(Cond, TIdx, FIdx);

            Value *GEP = builder.CreateGEP(BB_address_array_global->getValueType(), BB_address_array_global, {Zero, Idx});
            PointerType *PtrType = dyn_cast<PointerType>(GEP->getType());

            if (!PtrType)
            {
                errs() << "Error: GEP type is not a pointer type.\n";
                continue;
            }

            Value *EncDestAddr = builder.CreateLoad(PtrType->getElementType(), GEP, "EncDestAddr");
            // IndirectBrInst *indirect_branch_inst = IndirectBrInst::Create(EncDestAddr, 2);
#ifndef MYDEBUG
            EncDestAddr = builder.CreateGEP(Type::getInt8Ty(Ctx), EncDestAddr, EncKey);
#endif
            IndirectBrInst *indirect_branch_inst = IndirectBrInst::Create(EncDestAddr, 2);

            indirect_branch_inst->addDestination(bb_terminal_inst->getSuccessor(0));
            indirect_branch_inst->addDestination(bb_terminal_inst->getSuccessor(1));

            ReplaceInstWithInst(bb_terminal_inst, indirect_branch_inst);
        }
    }

    return true;
}