#ifndef OBF_MAIN_PASS_H
#define OBF_MAIN_PASS_H

#include "llvm/IR/PassManager.h"
#include "llvm/Pass.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Function.h"
#include "llvm/Passes/PassBuilder.h"

#include "ObfRuleEngine.h"
#include <vector>
#include <string>
#include <map>

/// Unified obfuscation module pass.
///
/// Phases:
///   1. Analysis  — collect function features (BB count, inst count, etc.)
///   2. Planning  — run the isolated rule engine to decide per-function passes
///   3. Apply     — run function‑level passes for each function
///   4. Module    — run module‑level passes (if any were planned)
///
/// Pass parameter:  obf-main<save-json>  writes function_features.json
/// and custom.json to the working directory.
class ObfMainPass : public llvm::PassInfoMixin<ObfMainPass>
{
public:
  ObfMainPass() : SaveJson(false) {}
  explicit ObfMainPass(bool SaveJson) : SaveJson(SaveJson) {}

  llvm::PreservedAnalyses run(llvm::Module &M,
                              llvm::ModuleAnalysisManager &MAM);

  static bool isRequired() { return true; }

private:
  bool SaveJson;

  // Phase 1 collect the feature of function
  FunctionFeatures collectFeatures(llvm::Function &F,
                                   llvm::FunctionAnalysisManager &FAM);

  void saveFeaturesJson(const std::vector<FunctionFeatures> &Features);

  // Phase 2 build the obfuscation plan of the whole module
  ObfPlanModule_new build_whole_module_plan(std::vector<FunctionFeatures> &Features);

  void savePlanJson(const ObfPlanModule_new &Plan, std::string json_path);

  void savePlanJson_new(const ObfPlanModule_new &module_plan);

  // Phase 3 run the plan
  void applyFunctionPasses(llvm::Module &M,
                           const std::map<std::string, std::vector<std::string>> &,
                           llvm::PassBuilder &PB,
                           llvm::FunctionAnalysisManager &FAM);

  // Phase 4 helpers
  void applyModulePasses(llvm::Module &M,
                         const std::vector<std::string> &Passes,
                         llvm::PassBuilder &PB,
                         llvm::ModuleAnalysisManager &MAM);

  void applyModulePasses_on_func(Module &M,
                                              const std::map<std::string, std::vector<std::string>> &Passes,
                                              PassBuilder &PB,
                                              ModuleAnalysisManager &MAM);

  FunctionFeatures collectFeatures_new(Function &F,
                                                    FunctionAnalysisManager &FAM);

  void saveFeaturesJson_new(
      const std::vector<FunctionFeatures> &Features, std::string json_path);
};

#endif // OBF_MAIN_PASS_H
