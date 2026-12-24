#include "llvm/IR/Instructions.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "FunctionFeatureExtractor.h"

using namespace llvm;

// extract the feature of the function
void func_feature_collect(llvm::Function &F, FunctionFeatures &Feat)
{
  if (F.isDeclaration())
    return;
  Feat.Name = F.getName().str();

  // Basic block count
  Feat.BBCount = F.getBasicBlockList().size();

  // Total instruction count
  Feat.InstCount = 0;
  for (const BasicBlock &BB : F)
    Feat.InstCount += BB.size();

  // Call instruction count
  Feat.CallCount = 0;
  for (inst_iterator I = inst_begin(F), E = inst_end(F); I != E; ++I)
    if (isa<CallInst>(*I) || isa<InvokeInst>(*I))
      Feat.CallCount++;

  FunctionAnalysisManager FAM;
  LoopAnalysisManager LAM;
  CGSCCAnalysisManager CAM;
  ModuleAnalysisManager MAM;
  PassBuilder PB;

  PB.registerFunctionAnalyses(FAM);
  PB.registerLoopAnalyses(LAM);
  PB.registerCGSCCAnalyses(CAM);
  PB.registerModuleAnalyses(MAM);
  PB.crossRegisterProxies(LAM, FAM, CAM, MAM);

  // Max loop depth – using LoopAnalysis (now properly available)
  LoopInfo &LI = FAM.getResult<LoopAnalysis>(F);
  Feat.MaxLoopDepth = 0;
  for (Loop *L : LI)
  {
    unsigned Depth = L->getLoopDepth();
    if (Depth > Feat.MaxLoopDepth)
      Feat.MaxLoopDepth = Depth;
  }

  // Entry point?
  bool IsMain = F.getName() == "main";
  bool IsExported = F.hasDLLExportStorageClass();
  Feat.IsEntryPoint = (IsMain || IsExported);

  return;
}
// -----------------------------------------------------------------------------
// FunctionFeatureCollector (function pass)
// -----------------------------------------------------------------------------
PreservedAnalyses FunctionFeatureCollector::run(Function &F,
                                                FunctionAnalysisManager &FAM)
{
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  func_feature_collect(F, *Feat);
  return PreservedAnalyses::all();
}

// -----------------------------------------------------------------------------
// ModuleFeatureExtractor (module pass)
// -----------------------------------------------------------------------------
ModuleFeatureExtractor::ModuleFeatureExtractor(const std::string &OutDir)
    : OutDir(OutDir) {}

PreservedAnalyses ModuleFeatureExtractor::run(Module &M,
                                              ModuleAnalysisManager &MAM)
{
  // Map to hold features for all functions
  std::vector<FunctionFeatures> FeatureVector;
  FunctionFeatures function_feature;
  // Build a FunctionPassManager that runs our collector
  FunctionPassManager FPM;
  FPM.addPass(FunctionFeatureCollector(&function_feature));

  // Create a FunctionAnalysisManager and register required analyses
  FunctionAnalysisManager FAM;
  PassBuilder PB;
  PB.registerFunctionAnalyses(FAM); // registers LoopAnalysis, DominatorTreeAnalysis, etc.

  // Run the function pass manager on each function
  for (Function &F : M)
  {
    if (F.isDeclaration())
      continue;
    FPM.run(F, FAM);
    FeatureVector.push_back(function_feature);
  }

  // Convert features to JSON
  json::Array FuncArray;
  for (const auto &Feat : FeatureVector)
  {
    json::Object Obj;
    Obj["name"] = Feat.Name;
    Obj["basic_block_count"] = Feat.BBCount;
    Obj["total_instruction_count"] = Feat.InstCount;
    Obj["call_instruction_count"] = Feat.CallCount;
    Obj["max_loop_depth"] = Feat.MaxLoopDepth;
    Obj["is_entry_point"] = Feat.IsEntryPoint;
    FuncArray.push_back(std::move(Obj));
  }

  // Write to file
  std::string Path = OutDir + "/function_features.json";
  std::error_code EC;
  raw_fd_ostream OS(Path, EC, sys::fs::OF_Text);
  if (EC)
  {
    errs() << "Error writing JSON: " << EC.message() << "\n";
    return PreservedAnalyses::all();
  }
  json::OStream J(OS, 2); // 缩进 2 个空格，可改为 4 等
  J.value(std::move(FuncArray));
  OS << "\n";

  return PreservedAnalyses::all();
}
