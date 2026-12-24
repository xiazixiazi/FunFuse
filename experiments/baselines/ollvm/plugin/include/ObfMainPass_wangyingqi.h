#ifndef OBF_MAIN_PASS_Hwangyinqi
#define OBF_MAIN_PASS_Hwangyinqi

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
class ObfMainPass_wangyingqi : public llvm::PassInfoMixin<ObfMainPass_wangyingqi> {
private:
  std::string  pipeline_func;
  std::string  pipeline_module;
public:
  ObfMainPass_wangyingqi(){pipeline_func.clear(); pipeline_module.clear();}
  explicit ObfMainPass_wangyingqi(std::string &pipeline_function, std::string &pipeline_module): pipeline_func(pipeline_func),pipeline_module(pipeline_module) {}

  llvm::PreservedAnalyses run(llvm::Module &M,
                              llvm::ModuleAnalysisManager &MAM);

  static bool isRequired() { return true; }

  // Phase 3 helpers
  void applyFunctionPasses(llvm::Module &M,
                           std::string &Entries,
                           llvm::PassBuilder &PB,
                           llvm::FunctionAnalysisManager &FAM);

  // Phase 4 helpers
  void applyModulePasses(llvm::Module &M,
                         std::string &pipeline,
                         llvm::PassBuilder &PB,
                         llvm::ModuleAnalysisManager &MAM);
};

#endif // OBF_MAIN_PASS_H
