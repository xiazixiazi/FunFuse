#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Transforms/Utils/Local.h"
#include "llvm/Transforms/Utils/ValueMapper.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/Transforms/Utils.h"
#include "llvm/Transforms/Utils/UnifyFunctionExitNodes.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/DebugInfo.h"
#include <algorithm>
#include <random>
#include <cstdlib>
#include <string>
#include "llvm/Support/raw_ostream.h"
#include "llvm/Support/FileSystem.h"
#include "ObfuscationFilter.h"
#include "FunctionSplit.h"
#include "Utils.h"
#include "DomTreePartition2.h"

#include "llvm/Support/GenericDomTree.h" // for df_iterator

using namespace llvm;

// ========== The original global state (keep as is for now) ==========
static Function *funcO;
static std::vector<BasicBlock *> exit_rb, entry_ra;
static std::set<BasicBlock *> cross_out;
static std::set<BasicBlock *> cross_in;
static std::map<BasicBlock *, int> cross_in_map;
static std::map<BasicBlock *, int> cross_out_map;
int subdomtree_size = 0;

struct BlockRegionInfo_meta
{
    char region_id;
    char is_cross_edge; // 0:not cross edge;1:cross edge tail ;2:cross edge head
};

struct BlockData
{
    std::vector<Value *> in_values;
    std::vector<Value *> out_values;
    std::vector<BasicBlock *> original_successors;
    std::vector<BasicBlock *> original_predecessors;
    BlockRegionInfo_meta region_info;
};

struct RegionAnalysisResult
{
    std::vector<Value *> in_values;
    std::vector<Value *> out_values;
    std::vector<BasicBlock *> entries;
    std::map<BasicBlock *, int> entry_id_map;
    std::vector<BasicBlock *> exits;
    std::map<BasicBlock *, int> exit_map;
    std::map<BasicBlock *, std::vector<BasicBlock *>> entries_orig_pred;
    std::map<BasicBlock *, std::vector<BasicBlock *>> exits_orig_succ;
};

enum Stratery
{
    MEAN,
    DOMTREE,
    LOOP
};
using BasicBlockSet = std::set<BasicBlock *>;
static BasicBlockSet region_global;
static std::map<BasicBlock *, BlockData> bb_info;

// ========== Helper functions (unchanged, only minor adaptations) ==========
static RegionAnalysisResult analyzeRegion(const BasicBlockSet region)
{
    // ... (exactly the same as original) ...
    RegionAnalysisResult result;
    std::set<Value *> defined_in_region;
    std::set<Value *> var_already_in;
    std::vector<BasicBlock *> temp_orig_pred_succ;

    for (BasicBlock *BB : region)
    {
        temp_orig_pred_succ.clear();
        for (auto pred : predecessors(BB))
        {
            if (!region.count(pred))
            {
                temp_orig_pred_succ.push_back(pred);
                if (result.entry_id_map.find(BB) == result.entry_id_map.end())
                {
                    int id = result.entries.size();
                    result.entry_id_map[BB] = id;
                    result.entries.push_back(BB);
                }
            }
        }
        result.entries_orig_pred[BB] = temp_orig_pred_succ;
    }

    for (BasicBlock *BB : region)
    {
        for (Instruction &I : *BB)
        {
            for (Use &U : I.operands())
            {
                Value *V = U.get();
                if (isa<Constant>(V) || isa<BasicBlock>(V) || isa<GlobalValue>(V))
                    continue;
                if (isa<MetadataAsValue>(V))
                    continue;
                if (!defined_in_region.count(V) && !var_already_in.count(V))
                {
                    result.in_values.push_back(V);
                    var_already_in.insert(V);
                }
            }
            if (!I.getType()->isVoidTy())
                defined_in_region.insert(&I);
        }
    }

    for (BasicBlock *BB : region)
    {
        temp_orig_pred_succ.clear();
        Instruction *term = BB->getTerminator();
        for (unsigned i = 0; i < term->getNumSuccessors(); i++)
        {
            BasicBlock *succ = term->getSuccessor(i);
            if (!region.count(succ))
            {
                temp_orig_pred_succ.push_back(succ);
                if (result.exit_map.find(succ) == result.exit_map.end())
                {
                    int exit_id = result.exits.size();
                    result.exit_map[succ] = exit_id;
                    result.exits.push_back(succ);
                }
            }
        }
        result.exits_orig_succ[BB] = temp_orig_pred_succ;
    }
    return result;
}

static int analyzeBlock(BasicBlock *b_t)
{
    BlockData data;
    std::set<Value *> defined;
    for (Instruction &I : *b_t)
    {
        for (Use &U : I.operands())
        {
            Value *V = U.get();
            if (isa<Constant>(V) || isa<Argument>(V))
                continue;
            if (!defined.count(V))
                data.in_values.push_back(V);
        }
        if (!I.getType()->isVoidTy())
            defined.insert(&I);
    }
    if (BranchInst *term = dyn_cast<BranchInst>(b_t->getTerminator()))
    {
        for (unsigned i = 0; i < term->getNumSuccessors(); i++)
            data.original_successors.push_back(term->getSuccessor(i));
    }
    for (pred_iterator PI = pred_begin(b_t), PE = pred_end(b_t); PI != PE; ++PI)
        data.original_predecessors.push_back(*PI);
    bb_info[b_t] = data;
    return 0;
}

static std::vector<BasicBlock *> getOrderedBlocks(Function *func_o, const BasicBlockSet region)
{
    std::vector<BasicBlock *> ordered;
    for (BasicBlock &BB : *func_o)
        if (region.count(&BB))
            ordered.push_back(&BB);
    return ordered;
}

static Function *createFunctionB(Function *func_o, const BasicBlockSet region, StructType *structTy_ptr, int flag_in, RegionAnalysisResult &result)
{
    // ... (identical to original, except using `func_o->getParent()` for module) ...
    if (region.empty())
        return nullptr;
    LLVMContext &Context = func_o->getContext();
    Module *M = func_o->getParent();
    std::string func_b_name = func_o->getName().str() + "_splitFlag";
    FunctionType *funcTy = nullptr;
    if (structTy_ptr)
    {
        if (flag_in)
            funcTy = FunctionType::get(Type::getInt32Ty(Context), {structTy_ptr->getPointerTo(), Type::getInt32Ty(Context)}, false);
        else
            funcTy = FunctionType::get(Type::getInt32Ty(Context), {structTy_ptr->getPointerTo()}, false);
    }
    else
    {
        if (flag_in)
            funcTy = FunctionType::get(Type::getInt32Ty(Context), {Type::getInt32Ty(Context)}, false);
        else
            funcTy = FunctionType::get(Type::getInt32Ty(Context), {}, false);
    }
    //det the function attribute
#ifdef MYDEBUG
    GlobalValue::LinkageTypes linkage = func_o->getLinkage();
    GlobalValue::VisibilityTypes visibility = func_o->getVisibility();

    Function *funcB = Function::Create(funcTy, linkage, func_b_name, M);
    funcB->setVisibility(visibility);
#else
    Function *funcB = Function::Create(funcTy, Function::InternalLinkage, func_b_name, M);
#endif

    BasicBlock *entry = BasicBlock::Create(Context, "", funcB);
    // BasicBlock *entry = BasicBlock::Create(Context, "entry", funcB);
    BasicBlock *exit_block = BasicBlock::Create(Context, "", funcB);
    // BasicBlock *exit_block = BasicBlock::Create(Context, "exit", funcB);
    IRBuilder<> Builder(entry);
    Type *Int32Ty = Type::getInt32Ty(Context);
    Value *flagPtr = Builder.CreateAlloca(Int32Ty, nullptr, "");
    // Value *flagPtr = Builder.CreateAlloca(Int32Ty, nullptr, "flag_out");
    std::map<Value *, Value *> oldToNew;
    if (structTy_ptr)
    {
        Value *structPtr = &*(funcB->arg_begin());
        for (unsigned i = 0; i < result.in_values.size(); i++)
        {
            Value *GEP = Builder.CreateStructGEP(structTy_ptr, structPtr, i);
            Value *loaded = Builder.CreateLoad(result.in_values[i]->getType(), GEP);
            oldToNew[result.in_values[i]] = loaded;
        }
        if (flag_in)
        {
            Value *entry_id = funcB->arg_begin() + 1;
            SwitchInst *entrySwitch = Builder.CreateSwitch(entry_id, result.entries[0], result.entries.size());
            for (size_t i = 0; i < result.entries.size(); i++)
                entrySwitch->addCase(cast<ConstantInt>(ConstantInt::get(Int32Ty, i)), result.entries[i]);
        }
        else
        {
            Builder.CreateBr(result.entries[0]);
        }
    }
    else
    {
        if (flag_in)
        {
            Value *entry_id = funcB->arg_begin();
            SwitchInst *entrySwitch = Builder.CreateSwitch(entry_id, result.entries[0], result.entries.size());
            for (size_t i = 0; i < result.entries.size(); i++)
                entrySwitch->addCase(cast<ConstantInt>(ConstantInt::get(Int32Ty, i)), result.entries[i]);
        }
        else
        {
            Builder.CreateBr(result.entries[0]);
        }
    }
    std::vector<BasicBlock *> ordered_region = getOrderedBlocks(func_o, region);
    for (BasicBlock *BB : ordered_region)
    {
        BB->removeFromParent();
        BB->insertInto(funcB);
        if (!oldToNew.empty())
        {
            for (Instruction &I : *BB)
                for (unsigned i = 0; i < I.getNumOperands(); i++)
                    if (Value *V = I.getOperand(i); oldToNew.count(V))
                        I.setOperand(i, oldToNew[V]);
        }
    }
    for (BasicBlock *BB : ordered_region)
    {
        Instruction *term = BB->getTerminator();
        if (isa<UnreachableInst>(term))
        {
            IRBuilder<> tempBuilder(term);
            tempBuilder.CreateBr(exit_block);
            term->removeFromParent();
        }
        else
        {
            for (unsigned i = 0; i < term->getNumSuccessors(); i++)
            {
                BasicBlock *succ = term->getSuccessor(i);
                if (!region.count(succ))
                {
                    BasicBlock *temp = BasicBlock::Create(Context, "" + BB->getName().str(), funcB);
                    // BasicBlock *temp = BasicBlock::Create(Context, "temp" + BB->getName().str(), funcB);
                    term->setSuccessor(i, temp);
                    IRBuilder<> tempBuilder(temp);
                    tempBuilder.CreateStore(ConstantInt::get(Int32Ty, result.exit_map[succ]), flagPtr);
                    tempBuilder.CreateBr(exit_block);
                }
            }
        }
    }
    Builder.SetInsertPoint(exit_block);
    Value *retVal = Builder.CreateLoad(Int32Ty, flagPtr);
    Builder.CreateRet(retVal);
    verifyFunction(*funcB);
    // if(func_o->getName()== "mySIGSEGVorSIGBUScatcher")
    //     errs()<<*funcB<<"\n";
    return funcB;
}

static void modifyFunctionA(Function *funcA, const BasicBlockSet region, Function *funcB, StructType *structTy, RegionAnalysisResult &result)
{

    if (region.empty())
        return;
    std::vector<BasicBlock *> bb_orig_in_funa_vector;
    for (BasicBlock &bb : *funcA)
    {
        if (region.count(&bb) == 0)
        {
            bb_orig_in_funa_vector.push_back(&bb);
        }
    }

    LLVMContext &Context = funcA->getContext();
    IRBuilder<> Builder(funcA->getEntryBlock().getTerminator());
    Builder.SetInsertPoint(funcA->getEntryBlock().getTerminator());
    Type *Int32Ty = Type::getInt32Ty(Context);
    Value *flagPtr = Builder.CreateAlloca(Int32Ty, nullptr, "");
    // Value *flagPtr = Builder.CreateAlloca(Int32Ty, nullptr, "flag_in");
    BasicBlock *proxy = BasicBlock::Create(Context, "", funcA);
    // BasicBlock *proxy = BasicBlock::Create(Context, "proxy", funcA);
    for (BasicBlock *entryBB : result.entries)
    {
        BasicBlock *proxy_flag = BasicBlock::Create(Context, "", funcA);
        // BasicBlock *proxy_flag = BasicBlock::Create(Context, "proxy_" + entryBB->getName(), funcA);
        for (auto pred : result.entries_orig_pred[entryBB])
        {
            if (!region.count(pred))
            {
                Instruction *term = pred->getTerminator();
                for (unsigned i = 0; i < term->getNumSuccessors(); i++)
                    if (term->getSuccessor(i) == entryBB)
                        term->setSuccessor(i, proxy_flag);
            }
        }
        IRBuilder<> BuilderFlag(proxy_flag);
        BuilderFlag.CreateStore(ConstantInt::get(Int32Ty, result.entry_id_map[entryBB]), flagPtr);
        BuilderFlag.CreateBr(proxy);
    }
    Value *retCode = nullptr;
    if (structTy)
    {
        Builder.SetInsertPoint(&funcA->getEntryBlock(), funcA->getEntryBlock().begin());
        Value *structAlloca = Builder.CreateAlloca(structTy);
        Builder.SetInsertPoint(proxy);
        for (unsigned i = 0; i < result.in_values.size(); i++)
        {
            Value *GEP = Builder.CreateStructGEP(structTy, structAlloca, i);
            Builder.CreateStore(result.in_values[i], GEP);
        }
        if (result.entries.size() > 1)
        {
            Value *flag = Builder.CreateLoad(Int32Ty, flagPtr);
            retCode = Builder.CreateCall(funcB, {structAlloca, flag});
        }
        else
        {
            retCode = Builder.CreateCall(funcB, {structAlloca});
        }
    }
    else
    {
        Builder.SetInsertPoint(proxy);
        if (result.entries.size() > 1)
        {
            Value *flag = Builder.CreateLoad(Int32Ty, flagPtr);
            retCode = Builder.CreateCall(funcB, {flag});
        }
        else
        {
            retCode = Builder.CreateCall(funcB, {});
        }
    }
    Builder.SetInsertPoint(proxy);
    if (!result.exits.empty())
    {
        SwitchInst *switchInst = Builder.CreateSwitch(retCode, result.exits[0], result.exits.size());
        for (unsigned i = 0; i < result.exits.size(); i++)
            switchInst->addCase(cast<ConstantInt>(ConstantInt::get(Int32Ty, i)), result.exits[i]);
    }
    else
    {
        // if (funcA->getName() == "mySIGSEGVorSIGBUScatcher")
        //     errs() << *funcA << "\n";
        for (BasicBlock *bb : bb_orig_in_funa_vector)
        {
            // errs() << *funcA << "\n";
            // errs() << *bb << "\n";
            if (isa<ReturnInst>(bb->getTerminator()))
            {
                Builder.CreateBr(bb);
                break;
            }
        }
    }
}

// static void fixStack(Function &F) {
//     std::vector<PHINode *> origPHI;
//     std::vector<Instruction *> origReg;
//     BasicBlock &entryBB = F.getEntryBlock();
//     for (BasicBlock &BB : F) {
//         for (Instruction &I : BB) {
//             if (PHINode *PN = dyn_cast<PHINode>(&I))
//                 origPHI.push_back(PN);
//             else if (!(isa<AllocaInst>(&I) && I.getParent() == &entryBB) && I.isUsedOutsideOfBlock(&BB))
//                 origReg.push_back(&I);
//         }
//     }
//     for (PHINode *PN : origPHI)
//         DemotePHIToStack(PN, entryBB.getTerminator());
//     for (Instruction *I : origReg)
//         DemoteRegToStack(*I, entryBB.getTerminator());
// }

std::vector<BasicBlock *> getReturnBlocks(Function &F)
{
    std::vector<BasicBlock *> retBlocks;
    for (BasicBlock &BB : F)
    {
        if (isa<ReturnInst>(BB.getTerminator()))
            retBlocks.push_back(&BB);
    }
    return retBlocks;
}

static int create_region(Function *func_ptr, Stratery stratery, BasicBlockSet *region_ptr)
{
    region_ptr->clear();
    std::vector<BasicBlock *> vec_bb_temp;
    switch (stratery)
    {
    case MEAN:
    {
        // Original MEAN strategy: take the second half of blocks (excluding last if it's a return)
        for (BasicBlock &bb : *func_ptr)
            vec_bb_temp.push_back(&bb);
        for (size_t i = vec_bb_temp.size() / 2; i < vec_bb_temp.size() - 1; i++)
        {

            // if (func_ptr->getName() == "mySIGSEGVorSIGBUScatcher"){
            //     errs() << vec_bb_temp.size() << "\n";

            //     errs() << *vec_bb_temp[i] << "\n";

            // }

            if (!isa<ReturnInst>(vec_bb_temp[i]->getTerminator()) && !isa<llvm::UnreachableInst>(vec_bb_temp[i]->getTerminator()))
                // if (!isa<ReturnInst>(vec_bb_temp[i]->getTerminator()))
                region_ptr->insert(vec_bb_temp[i]);
        }
        break;
    }
    case DOMTREE:
    {
        // domtree_partition(*func_ptr, region_ptr);

        std::pair temp_pair = partitionFunction(*func_ptr, 3, 4);
        for (auto item : temp_pair.second)
        {
            region_ptr->insert(item);
        }
        break;
    }
    case LOOP:
    {
        // Build dominator tree first (LoopInfo needs it)
        DominatorTree DT(*func_ptr);
        LoopInfo LI(DT);
        std::vector<Loop *> topLevelLoops = LI.getTopLevelLoops();

        // Collect all loops with depth == 1 (or top‑level)
        std::vector<Loop *> candidateLoops;
        for (Loop *L : topLevelLoops)
        {
            // Depth 1 means it's a top‑level loop (not nested inside another loop)
            if (L->getLoopDepth() == 1)
                candidateLoops.push_back(L);
        }

        // If there is exactly one top‑level loop and it covers almost all blocks,
        // we may want to fall back to random selection inside the loop.
        // Here we implement: if no top‑level loop exists, region empty.
        // If there are one or more, pick one randomly.
        if (!candidateLoops.empty())
        {
            std::random_device rd;
            std::mt19937 gen(rd());
            std::uniform_int_distribution<> dist(0, candidateLoops.size() - 1);
            Loop *selected = candidateLoops[dist(gen)];

            // Add all blocks belonging to this loop (including sub‑loops)
            for (BasicBlock *BB : selected->getBlocks())
                region_ptr->insert(BB);
        }
        // Special case: the whole function is one big loop (no blocks outside).
        // This is already covered because the top‑level loop will contain all blocks.
        break;
    }
    }
    return 0;
}

static int func_split_by_region(Function *func_ptr, BasicBlockSet region)
{
    if (region.empty())
        return 0;
    RegionAnalysisResult result = analyzeRegion(region);
    // ---- instrumentation (experiments: MEAN vs DOMTREE; subtree shape) ----
    // The values crossing the split boundary are passed through a parameter
    // struct (struct_pass_*): in_values are the values the caller must store
    // for funcB (= "arguments passed to the subfunction"), out_values are
    // the results written back. Also dump dominator-subtree shape info:
    // closure size of the region's first block (in function order) and
    // whether the region equals that dominator closure ("whole subtree").
    if (const char *dump_path = std::getenv("OBF_PARAM_DUMP"))
    {
        std::error_code ec;
        llvm::raw_fd_ostream out(dump_path, ec,
                                 llvm::sys::fs::OF_Append | llvm::sys::fs::OF_Text);
        if (!ec)
        {
            const char *s = std::getenv("OBF_STRATEGY");
            const char *strategy = (s && std::string(s) == "domtree") ? "domtree" : "mean";
            // region entry = first region block in function order
            BasicBlock *root = nullptr;
            unsigned n_entries = 0;
            for (BasicBlock &BB : *func_ptr)
            {
                if (!region.count(&BB))
                    continue;
                if (!root)
                    root = &BB;
                for (auto pred : predecessors(&BB))
                    if (!region.count(pred))
                    {
                        n_entries++;
                        break;
                    }
            }
            DominatorTree DT(*func_ptr);
            unsigned closure = 0;
            if (root)
                for (BasicBlock &BB : *func_ptr)
                    if (DT.dominates(root, &BB))
                        closure++;
            unsigned whole = (root && closure == region.size()) ? 1 : 0;
            out << func_ptr->getName() << "\t" << strategy << "\t"
                << func_ptr->size() << "\t"              // total basic blocks
                << region.size() << "\t"                 // BBs moved to funcB
                << result.in_values.size() << "\t"       // values passed INTO funcB
                << result.out_values.size() << "\t"      // values written back
                << closure << "\t"                       // dominator-closure size of root
                << whole << "\t"                         // region == closure ?
                << n_entries << "\n";                    // #region entry blocks
            out.close();
        }
    }
    StructType *structTy = nullptr;
    if (!result.in_values.empty())
    {
        std::vector<Type *> structTypes;
        for (Value *V : result.in_values)
            structTypes.push_back(V->getType());
        for (Value *V : result.out_values)
            structTypes.push_back(V->getType());
        std::string str_struct_pre = "struct_pass_" + func_ptr->getName().str();
        structTy = StructType::create(func_ptr->getContext(), structTypes, str_struct_pre);
    }
    int flag_in = (result.entries.size() > 1) ? (int)result.entries.size() : 0;
    Function *funcB = createFunctionB(func_ptr, region, structTy, flag_in, result);
    modifyFunctionA(func_ptr, region, funcB, structTy, result);
    verifyFunction(*func_ptr);
    verifyFunction(*funcB);
    return 1;
}

bool process(Function &F)
{
#ifdef MYDEBUG
    errs() << "[+] FunctionSplit file_name: " << F.getParent()->getName() << " function_name: " << F.getName() << "\n";
#endif
    // Use legacy pass manager to unify function exit nodes (simplest conversion)
    legacy::FunctionPassManager FPM(F.getParent());

    FPM.add(createUnifyFunctionExitNodesPass());
    FPM.run(F);
    // if (F.getName() == "mySIGSEGVorSIGBUScatcher")
    //     errs() << F << "\n";
    // Prepare the function for splitting
    fixStack(F);
    // if (F.getName() == "mySIGSEGVorSIGBUScatcher")
    //     errs() << F << "\n";
    fixStack(F); // second call as in original
    // if (F.getName() == "mySIGSEGVorSIGBUScatcher")
    //     errs() << F << "\n";
    region_global.clear();
    const char *strategy_env = std::getenv("OBF_STRATEGY");
    if (strategy_env && std::string(strategy_env) == "domtree")
        create_region(&F, DOMTREE, &region_global);
    else
        create_region(&F, MEAN, &region_global);
    // create_region(&F, DOMTREE, &region_global);
    return func_split_by_region(&F, region_global);
}
// static cl::opt<std::string> opt_func_name("func_name", cl::desc("the specific function name"), cl::value_desc("string"), cl::init("default-value"));

// ========== New Pass Manager entry point ==========
PreservedAnalyses FunctionSplit::run(Module &M, ModuleAnalysisManager &AM)
{
#ifdef MYDEBUG
    errs() << "[+] function_split_pass file name->" << M.getName() << "\n";
#endif
    // Remove all debug info from the module before processing
    llvm::StripDebugInfo(M);
    std::vector<Function *> func_list;
    bool changed = false;
    for (Function &F : M)
    {
        // if (!shouldObfuscate(F))
        //     continue;
        func_list.push_back(&F);
    }

    for (Function *F : func_list)
    {
        if (!shouldObfuscate(*F) || F->getName().contains("_splitFlag") || hasInlineAssembly(*F) || hasExceptionHandling(*F) || has_indirectbr(*F)||F->isVarArg())
            continue;

        if (F->size()<6){
            continue;
        }
#ifdef MYDEBUG
        errs() << "[+] function_split_pass function name->" << F->getName() << "\n";

        // if (F->getName() == "mySIGSEGVorSIGBUScatcher")
        // {
        //     // errs() << *F << "\n";
        //     // std::error_code ec;
        //     // raw_fd_ostream outStream("E:\\my_project\\obf_test_data\\T50_bzip_compression\\bzip2\\uloop_func_split_obf.ll", ec);
        //     // if (ec)
        //     // {
        //     //     errs() << "Cannot open output file: " << ec.message() << "\n";
        //     //     // return 1;
        //     // }
        //     // M.print(outStream, nullptr);
        //     // outStream.close();
        // }
#endif
        changed = process(*F);
    }
    // If changed, the function was modified
    return changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}