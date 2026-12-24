// Windows.h must come BEFORE LLVM headers to avoid type conflicts on MSVC.
// NOMINMAX prevents windows.h from defining min/max macros that break
// std::min / std::max in LLVM headers.
#ifdef _WIN32

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#else
#include <unistd.h>
#endif

#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/Path.h"

#include "llvm/IR/Verifier.h"

#include "ObfuscationFilter.h"
#include <cstdlib>

#include "ObfMainPass.h"
#include "pass_name.h"
#include "Utils.h"
#include "ObfRuleEngine.h"

#define MAX_FUNC_COUNT 1000

using namespace llvm;

// Forward declaration — defined in AllPasses.cpp.
// Registers only the pipeline‑parsing callbacks (no EP callbacks) so that
// sub‑passes (sub, flattening, etc.) can be resolved by parsePassPipeline().
extern void registerObfPipelineCallbacks(PassBuilder &PB);

// ---------------------------------------------------------------------------
// Environment helpers (same pattern as main_pass/obfuscator.cpp)
// ---------------------------------------------------------------------------
static void setEnv(const std::string &name, const std::string &value)
{
#ifdef _WIN32
    _putenv_s(name.c_str(), value.c_str());
#else
    setenv(name.c_str(), value.c_str(), 1);
#endif
}

static void unsetEnv(const std::string &name)
{
#ifdef _WIN32
    _putenv_s(name.c_str(), "");
#else
    unsetenv(name.c_str());
#endif
}

// ===========================================================================
// Phase 1 — Feature collection
// ===========================================================================
FunctionFeatures ObfMainPass::collectFeatures(Function &F,
                                              FunctionAnalysisManager &FAM)
{
    FunctionFeatures Feat;
    Feat.Name = F.getName().str();

    if (F.isDeclaration())
        return Feat;

    // Basic‑block count
    Feat.BBCount = 0;
    for (const BasicBlock &BB : F)
        Feat.BBCount++;

    // Instruction count
    Feat.InstCount = 0;
    for (const BasicBlock &BB : F)
        Feat.InstCount += BB.size();

    // Call instruction count
    Feat.CallCount = 0;
    for (inst_iterator I = inst_begin(F), E = inst_end(F); I != E; ++I)
        if (isa<CallInst>(*I) || isa<InvokeInst>(*I))
            Feat.CallCount++;

    // Maximum loop depth (requires LoopAnalysis)
    LoopInfo &LI = FAM.getResult<LoopAnalysis>(F);
    Feat.MaxLoopDepth = 0;
    for (Loop *L : LI)
    {
        unsigned Depth = L->getLoopDepth();
        if (Depth > Feat.MaxLoopDepth)
            Feat.MaxLoopDepth = Depth;
    }

    // Entry‑point detection
    bool IsMain = F.getName() == "main";
    bool IsWinMain = F.getName() == "WinMain";
    bool IsExported = F.hasDLLExportStorageClass();
    Feat.IsEntryPoint = (IsMain || IsWinMain || IsExported);

    return Feat;
}

FunctionFeatures ObfMainPass::collectFeatures_new(Function &F,
                                                  FunctionAnalysisManager &FAM)
{
    FunctionFeatures Feat;
    Feat.Name = F.getName().str();

    if (F.isDeclaration())
    {
        // Set default values for all fields
        Feat.BBCount = Feat.InstCount = Feat.CallCount = Feat.MaxLoopDepth = 0;
        Feat.IsEntryPoint = false;
        Feat.HasInlineAsm = Feat.HasExceptionHandling = Feat.HasIndirectBr = Feat.HasInvoke = false;
        return Feat;
    }

    // Basic-block count
    Feat.BBCount = 0;
    for (const BasicBlock &BB : F)
        Feat.BBCount++;

    // Instruction count
    Feat.InstCount = 0;
    for (const BasicBlock &BB : F)
        Feat.InstCount += BB.size();

    // Call instruction count
    Feat.CallCount = 0;
    for (inst_iterator I = inst_begin(F), E = inst_end(F); I != E; ++I)
        if (isa<CallInst>(*I) || isa<InvokeInst>(*I))
            Feat.CallCount++;

    // Maximum loop depth (requires LoopAnalysis)
    LoopInfo &LI = FAM.getResult<LoopAnalysis>(F);
    Feat.MaxLoopDepth = 0;
    for (Loop *L : LI)
    {
        unsigned Depth = L->getLoopDepth();
        if (Depth > Feat.MaxLoopDepth)
            Feat.MaxLoopDepth = Depth;
    }

    // Entry-point detection
    bool IsMain = F.getName() == "main";
    bool IsWinMain = F.getName() == "WinMain";
    bool IsExported = F.hasDLLExportStorageClass();
    Feat.IsEntryPoint = (IsMain || IsWinMain || IsExported);

    // Fill the newly added flags using existing utility functions
    Feat.HasInlineAsm = hasInlineAssembly(F);
    Feat.HasExceptionHandling = hasExceptionHandling(F);
    Feat.HasIndirectBr = has_indirectbr(F);
    Feat.HasInvoke = hasInvokeInst(F);
    Feat.HasLocalEscape = hasLocalEscapeInEntry(F);

    return Feat;
}

std::string getFeatureJsonPath(const llvm::Module &M)
{
    // 1. Get the .ll file path (may be absolute or relative)
    std::string llFilePath = M.getModuleIdentifier();
    if (llFilePath.empty())
    {
        // Fallback: use the module's source file name or a default
        llFilePath = M.getSourceFileName();
        if (llFilePath.empty())
            llFilePath = "unknown.ll";
    }

    // 2. Make it absolute if possible (optional, but ensures reliable parent path)
    llvm::SmallString<256> absPath(llFilePath);
    if (std::error_code ec = llvm::sys::fs::make_absolute(absPath))
    {
        // If making absolute fails, fall back to the original path
        absPath = llFilePath;
    }

    // 3. Extract directory and base name without extension
    llvm::SmallString<256> jsonPath = absPath;  // start with the .ll path
    llvm::sys::path::remove_filename(jsonPath); // keep only the directory part
    llvm::sys::path::append(jsonPath,
                            llvm::sys::path::stem(absPath) + "_function_feather.json");

    return jsonPath.str().str();
}

std::string getPlanJsonPath(const llvm::Module &M)
{
    // 1. Get the .ll file path (may be absolute or relative)
    std::string llFilePath = M.getModuleIdentifier();
    if (llFilePath.empty())
    {
        // Fallback: use the module's source file name or a default
        llFilePath = M.getSourceFileName();
        if (llFilePath.empty())
            llFilePath = "unknown.ll";
    }

    // 2. Make it absolute if possible (optional, but ensures reliable parent path)
    llvm::SmallString<256> absPath(llFilePath);
    if (std::error_code ec = llvm::sys::fs::make_absolute(absPath))
    {
        // If making absolute fails, fall back to the original path
        absPath = llFilePath;
    }

    // 3. Extract directory and base name without extension
    llvm::SmallString<256> jsonPath = absPath;  // start with the .ll path
    llvm::sys::path::remove_filename(jsonPath); // keep only the directory part
    llvm::sys::path::append(jsonPath,
                            llvm::sys::path::stem(absPath) + "_obf_plan.json");

    return jsonPath.str().str();
}

void ObfMainPass::saveFeaturesJson(
    const std::vector<FunctionFeatures> &Features)
{
    json::Array arr;
    for (const auto &F : Features)
    {
        json::Object obj;
        obj["name"] = F.Name;
        obj["basic_block_count"] = F.BBCount;
        obj["total_instruction_count"] = F.InstCount;
        obj["call_instruction_count"] = F.CallCount;
        obj["max_loop_depth"] = F.MaxLoopDepth;
        obj["is_entry_point"] = F.IsEntryPoint;
        arr.push_back(json::Value(std::move(obj)));
    }

    std::error_code EC;
    raw_fd_ostream OS("function_features.json", EC, sys::fs::OF_Text);
    if (EC)
    {
        errs() << "ObfMainPass: cannot write function_features.json: "
               << EC.message() << "\n";
        return;
    }
    json::OStream J(OS, 2);
    J.value(std::move(arr));
    OS << "\n";
    outs() << "ObfMainPass: wrote function_features.json\n";
}

void ObfMainPass::saveFeaturesJson_new(
    const std::vector<FunctionFeatures> &Features, std::string json_path)
{
    json::Array arr;
    for (const auto &F : Features)
    {
        json::Object obj;
        obj["name"] = F.Name;
        obj["basic_block_count"] = F.BBCount;
        obj["total_instruction_count"] = F.InstCount;
        obj["call_instruction_count"] = F.CallCount;
        obj["max_loop_depth"] = F.MaxLoopDepth;
        obj["is_entry_point"] = F.IsEntryPoint;

        // New feature flags
        obj["has_inline_asm"] = F.HasInlineAsm;
        obj["has_exception_handling"] = F.HasExceptionHandling;
        obj["has_indirect_br"] = F.HasIndirectBr;
        obj["has_invoke"] = F.HasInvoke; // if you collected this
        obj["has_localescape"] = F.HasLocalEscape;

        arr.push_back(json::Value(std::move(obj)));

        // for (const auto &val : arr)
        // {
        //   if (auto *obj = val.getAsObject())
        //   {
        //     // Helper to print a field with a label
        //     auto printField = [&](llvm::StringRef label, llvm::StringRef key)
        //     {
        //       if (auto value = obj->getString(key))
        //       {
        //         errs() << label << ": " << *value << "\n";
        //       }
        //       else if (auto value = obj->getInteger(key))
        //       {
        //         errs() << label << ": " << *value << "\n";
        //       }
        //       else if (auto value = obj->getBoolean(key))
        //       {
        //         errs() << label << ": " << (*value ? "true" : "false") << "\n";
        //       }
        //       else
        //       {
        //         errs() << label << ": (missing or wrong type)\n";
        //       }
        //     };

        //     printField("Name", "name");
        //     printField("BBCount", "basic_block_count");
        //     printField("InstCount", "total_instruction_count");
        //     printField("CallCount", "call_instruction_count");
        //     printField("MaxLoopDepth", "max_loop_depth");
        //     printField("IsEntryPoint", "is_entry_point");
        //     printField("HasInlineAsm", "has_inline_asm");
        //     printField("HasExceptionHandling", "has_exception_handling");
        //     printField("HasIndirectBr", "has_indirect_br");
        //     printField("HasInvoke", "has_invoke");
        //     errs() << "---\n";
        //   }
        // }
    }

    std::error_code EC;
    raw_fd_ostream OS(json_path, EC, sys::fs::OF_Text);
    if (EC)
    {
        errs() << "ObfMainPass: cannot write function_features.json: "
               << EC.message() << "\n";
        return;
    }
    json::OStream J(OS, 2);
    J.value(std::move(arr));
    OS << "\n";

#ifdef MYDEBUG
    llvm::outs() << "ObfMainPass: write: " << json_path << "\n";
#endif
}

// ===========================================================================
// Phase 2 — Rule engine
// ===========================================================================
ObfPlanModule_new ObfMainPass::build_whole_module_plan(std::vector<FunctionFeatures> &Features)
{
    ObfPlanModule_new plan_whole_module{};
    // step1: caculate function level pass plan
    int level = getObfLevel();

    if (level == 0)
    {
        return std::move(plan_whole_module);
    }

    for (auto &feat : Features)
    {
        std::vector<std::string> func_level_pass;
        std::vector<std::string> func_apply_module_level_pass;

        decide_func_obf_pass(feat, func_level_pass, func_apply_module_level_pass);

        // std::vector<std::string> func_pass = decide_func_obf_pass(feat);

        plan_whole_module.func_passes[feat.Name] = func_level_pass;
        plan_whole_module.func_apply_module_pass_map[feat.Name] = func_apply_module_level_pass;
    }

    // step2: caculate Module‑level passes can be added here later (e.g. shuffle-fun)

    unsigned seed = 42; 
    if (!Features.empty())
        seed = std::hash<std::string>{}(Features[0].Name) ^ (level * 1001);

    if (level == 5)
    {
        plan_whole_module.module_passes = pickNPasses(MODULE_PASSES_ONLY_ON_MODULE, 1, seed);
    }

    return std::move(plan_whole_module);
}

void ObfMainPass::savePlanJson(const ObfPlanModule_new &module_plan, std::string json_path)
{
    json::Object root;
    json::Object func_name_passes_obj;
    for (auto pair : module_plan.func_passes)
    {
        func_name_passes_obj[pair.first] = json::Array(pair.second);
    }
    json::Object func_name_passes_apply_module_pass_obj;
    for (auto pair : module_plan.func_apply_module_pass_map)
    {
        func_name_passes_apply_module_pass_obj[pair.first] = json::Array(pair.second);
    }
    root["function_pass"] = std::move(func_name_passes_obj);
    root["module_pass"] = json::Array(module_plan.module_passes);

    root["func_apply_module_pass"] = std::move(func_name_passes_apply_module_pass_obj);

    std::error_code EC;
    raw_fd_ostream OS(json_path, EC, sys::fs::OF_Text);
    if (EC)
    {
        errs() << "ObfMainPass: cannot write custom.json: " << EC.message()
               << "\n";
        return;
    }
    json::OStream J(OS, 2);
    J.value(json::Value(std::move(root)));
    OS << "\n";

#ifdef MYDEBUG
    outs() << "ObfMainPass: wrote" << json_path << "\n";
#endif
}

// ===========================================================================
// Phase 3 — Apply function‑level passes per function
// ===========================================================================
void ObfMainPass::applyFunctionPasses(Module &M,
                                      const std::map<std::string, std::vector<std::string>> &func_passes,
                                      PassBuilder &PB,
                                      FunctionAnalysisManager &FAM)
{
    if (func_passes.empty())
        return;
    for (const auto &pair : func_passes)
    {
        Function *F = M.getFunction(pair.first);
        if (!F || F->isDeclaration())
            continue;

        if (pair.second.empty())
            continue;

        // Build a clean pipeline string from the pass names:
        std::string pipeline;
        std::string pipeline_indirect_branch;
        for (size_t i = 0; i < pair.second.size(); ++i)
        {
            if (pair.second[i] == PASS_INDIRECT_BRANCH)
            {
                pipeline_indirect_branch += ",";
                pipeline_indirect_branch += PASS_INDIRECT_BRANCH;
            }
            else
            {
                pipeline += ",";
                pipeline += pair.second[i];
            }
        }
        pipeline += pipeline_indirect_branch;
        stripCommas(pipeline);

        // pipeline = "function(flattening-local(ratio=0.3))";
        // Isolate the pass to this one function via the existing env‑var gate
        setEnv("OBF_FUNCS", pair.first);

        FunctionPassManager FPM;
        if (auto Err = PB.parsePassPipeline(FPM, pipeline))
        {
            errs() << "ObfMainPass: pipeline parse error for '" << pair.first
                   << "': " << toString(std::move(Err)) << "\n";
            unsetEnv("OBF_FUNCS");
            continue;
        }

        FPM.run(*F, FAM);

        // std::error_code ec;
        // raw_fd_ostream outStream("E:\\my_project\\obf_pass_main\\test\\input_dir\\tankfight_one_bc_process_obf_split_bb.ll", ec);
        // if (ec)
        // {
        //   errs() << "Cannot open output file: " << ec.message() << "\n";
        //   // return 1;
        // }
        // // F.getParent()->print(outStream, nullptr);
        // M.print(outStream, nullptr);
        // outStream.close();

        unsetEnv("OBF_FUNCS");
    }
}

// ===========================================================================
// Phase 4 — Apply module‑level passes
// ===========================================================================
void ObfMainPass::applyModulePasses(Module &M,
                                    const std::vector<std::string> &Passes,
                                    PassBuilder &PB,
                                    ModuleAnalysisManager &MAM)
{
    if (Passes.empty())
        return;

    std::string pipeline;
    for (size_t i = 0; i < Passes.size(); ++i)
    {
        if (i > 0)
            pipeline += ",";
        pipeline += Passes[i];
    }
    stripCommas(pipeline);

    ModulePassManager MPM;
    if (auto Err = PB.parsePassPipeline(MPM, pipeline))
    {
        errs() << "ObfMainPass: module pipeline parse error: "
               << toString(std::move(Err)) << "\n";
        return;
    }

    MPM.run(M, MAM);
}

// ===========================================================================
// Phase 5 — Apply module‑level passes on function
// ===========================================================================
void ObfMainPass::applyModulePasses_on_func(Module &M,
                                            const std::map<std::string, std::vector<std::string>> &func_apply_module_pass_map,
                                            PassBuilder &PB,
                                            ModuleAnalysisManager &MAM)
{
    if (func_apply_module_pass_map.empty())
        return;

    for (auto pair : func_apply_module_pass_map)
    {
        std::string pipeline;
        std::string pipeline_indirect_branch;
        if (pair.second.empty())
            continue;
        for (size_t i = 0; i < pair.second.size(); ++i)
        {
            if (pair.second[i] == PASS_INDIRECT_BRANCH)
            {
                pipeline_indirect_branch += ",";
                pipeline_indirect_branch += PASS_INDIRECT_BRANCH;
            }
            else
            {
                pipeline += ",";
                pipeline += pair.second[i];
            }
        }
        pipeline += pipeline_indirect_branch;
        stripCommas(pipeline);

        setEnv("OBF_FUNCS", pair.first);

        ModulePassManager MPM;
        if (auto Err = PB.parsePassPipeline(MPM, pipeline))
        {
            errs() << "ObfMainPass: module pipeline apply on function parse error: "
                   << toString(std::move(Err)) << "\n";
            return;
        }

        MPM.run(M, MAM);

        unsetEnv("OBF_FUNCS");

        // std::error_code ec1;
        // raw_fd_ostream outStream1("E:\\my_project\\obf_pass_main\\test\\input_dir\\tankfight_one_bc_process_obf_split_bb.ll", ec1);
        // if (ec1)
        // {
        //   errs() << "Cannot open output file: " << ec1.message() << "\n";
        //   // return 1;
        // }
        // // F.getParent()->print(outStream, nullptr);
        // M.print(outStream1, nullptr);
        // outStream1.close();
    }
}

// ===========================================================================
// Main entry point — orchestrates all four phases
// ===========================================================================
PreservedAnalyses ObfMainPass::run(Module &M, ModuleAnalysisManager &MAM)
{
    // -------- Create PassBuilder and register all obfuscation passes --------
    PassBuilder PB;
    // Only register pipeline‑parsing callbacks (not EP callbacks).
    // EP callbacks were already set up when the plugin was loaded.
    registerObfPipelineCallbacks(PB);

    // -------- Set up analysis managers --------
    LoopAnalysisManager LAM;
    FunctionAnalysisManager FAM;
    CGSCCAnalysisManager CGAM;

    PB.registerLoopAnalyses(LAM);
    PB.registerFunctionAnalyses(FAM);
    PB.registerCGSCCAnalyses(CGAM);
    PB.registerModuleAnalyses(MAM);
    PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

    std::vector<Function *> funcs;
    for (Function &F : M)
    {
        // if (!F.isDeclaration() && F.getName().str()!="sc_self_relocate")
        if (!F.isDeclaration())
            funcs.push_back(&F);
    }
    // 按函数体大小（指令数）降序排序
    std::sort(funcs.begin(), funcs.end(),
              [](const Function *A, const Function *B)
              {
                  return A->getInstructionCount() > B->getInstructionCount();
              });

    unsigned count = 0;
    std::vector<FunctionFeatures> allFeatures;
    for (Function *F : funcs)
    {
        if (count >= MAX_FUNC_COUNT)
            break;
        FunctionFeatures func_feather = collectFeatures_new(*F, FAM);
        allFeatures.push_back(func_feather);
        ++count;
    }

    // ======== Phase 1: Analysis ========
    // std::vector<FunctionFeatures> allFeatures;
    // int i = 0;
    // for (Function &F : M)
    // {
    //   if (F.isDeclaration())
    //     continue;
    //   FunctionFeatures func_feather{};

    //   func_feather = collectFeatures_new(F, FAM);

    //   // func_feather.Name = "func_" + std::to_string(i);
    //   // func_feather.BBCount = i + 1; // Just an example
    //   // func_feather.InstCount = i;
    //   // func_feather.CallCount = i;
    //   // func_feather.MaxLoopDepth = i;
    //   // func_feather.IsEntryPoint = true;
    //   // func_feather.HasInlineAsm = true;
    //   // func_feather.HasExceptionHandling = false;
    //   // func_feather.HasIndirectBr = false;
    //   // func_feather.HasInvoke = false;

    //   allFeatures.push_back(func_feather);
    // }

    if (SaveJson)
    {
        std::string json_path = getFeatureJsonPath(M);
        saveFeaturesJson_new(allFeatures, json_path);
    }

    // ======== Phase 2: Planning ========
    ObfPlanModule_new module_plan = build_whole_module_plan(allFeatures);

    if (SaveJson)

        savePlanJson(module_plan, getPlanJsonPath(M));

#ifdef MYDEBUG
    if (!module_plan.func_passes.empty())
        outs() << "ObfMainPass: plan has " << module_plan.func_passes.size()
               << " function(s) to obfuscate";
    if (!module_plan.module_passes.empty())
        outs() << " + " << module_plan.module_passes.size() << " module pass(es)";
    outs() << "\n";
#endif

    // ======== Phase 3: Apply function‑level passes ========
    applyFunctionPasses(M, module_plan.func_passes, PB, FAM);

    // verifyModule(M);

    // ======== Phase 5: Apply module‑level passes ========
    applyModulePasses_on_func(M, module_plan.func_apply_module_pass_map, PB, MAM);

    // verifyModule(M);

    // ======== Phase 4: Apply module‑level passes ========
    applyModulePasses(M, module_plan.module_passes, PB, MAM);

    // verifyModule(M);
    // std::error_code ec1;
    // raw_fd_ostream outStream1("E:\\my_project\\obf_pass_main\\test\\input_dir\\tankfight_one_bc_process_obf_split_bb.ll", ec);
    // if (ec1)
    // {
    //   errs() << "Cannot open output file: " << ec1.message() << "\n";
    //   // return 1;
    // }
    // // F.getParent()->print(outStream, nullptr);
    // M.print(outStream1, nullptr);
    // outStream1.close();

    // The module has been modified
    return PreservedAnalyses::none();
}
