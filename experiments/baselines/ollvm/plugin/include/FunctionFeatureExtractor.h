#ifndef FUNCTIONFEATUREEXTRACTOR_H
#define FUNCTIONFEATUREEXTRACTOR_H
#include "llvm/IR/PassManager.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/JSON.h"
#include <string>
#include <map>
using namespace llvm;

// struct FunctionFeatures {
//   std::string Name;
//   unsigned BBCount;
//   unsigned InstCount;
//   unsigned CallCount;
//   unsigned MaxLoopDepth;
//   bool IsEntryPoint;
// };

class FunctionFeatures {
  public:
  std::string Name;
  unsigned BBCount;
  unsigned InstCount;
  unsigned CallCount;
  unsigned MaxLoopDepth;
  bool IsEntryPoint;

  // New feature flags
  bool HasInlineAsm;
  bool HasExceptionHandling;
  bool HasIndirectBr;
  bool HasInvoke;          // optional, but available via hasInvokeInst()
  bool HasLocalEscape;
};

// Function pass – computes features for a single function.
class FunctionFeatureCollector : public llvm::PassInfoMixin<FunctionFeatureCollector> {
  FunctionFeatures *Feat; // non-owning pointer
public:
  FunctionFeatureCollector(FunctionFeatures* Feat): Feat(Feat) {}
  PreservedAnalyses run(Function &F, FunctionAnalysisManager &FAM);
  static bool isRequired() { return true; }
};

// Module pass – runs the function pass on each function and writes JSON.
class ModuleFeatureExtractor : public PassInfoMixin<ModuleFeatureExtractor> {
  std::string OutDir;
public:
  ModuleFeatureExtractor(const std::string &OutDir = ".");
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &MAM);
  static bool isRequired() { return true; }
  
static std::string parseOptions(llvm::StringRef Args) ;
};

void func_feature_collect(llvm::Function &F, std::map<std::string, FunctionFeatures> *FeatureMap);
#endif