// FunctionFusion.h
#ifndef FUNCTION_FUSION_H
#define FUNCTION_FUSION_H

#include "llvm/IR/Function.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/CommandLine.h"
#include <map>
#include <vector>


// The function fusion pass
struct FunctionFusion : public llvm::PassInfoMixin<FunctionFusion> {

  // Parameter matching information
  struct ParamMatchInfo {
    llvm::Value *mergedParam;
    llvm::Instruction::CastOps castOp;
    llvm::Type *originalType;

    ParamMatchInfo();
    ParamMatchInfo(llvm::Value *param, llvm::Instruction::CastOps op, llvm::Type *type);
  };

  // Return value unification information
  struct ReturnUnificationInfo {
    llvm::Type *unifiedType;
    bool needsExtraction;
    int extractionIndex;
  };

  // Function fusion information
  struct FusionInfo {
    llvm::Function *fusedFunc;
    std::map<llvm::Argument *, ParamMatchInfo> func1ParamMap;
    std::map<llvm::Argument *, ParamMatchInfo> func2ParamMap;
    llvm::Argument *ctrlParam;
    ReturnUnificationInfo retUnificationInfo;
  };

  llvm::PreservedAnalyses run(llvm::Module &M, llvm::ModuleAnalysisManager &AM);

private:
  // Helper functions used during fusion
  ReturnUnificationInfo unifyReturnTypes(llvm::Type *retType1, llvm::Type *retType2,
                                         llvm::LLVMContext &context);
  FusionInfo fuseParameters(llvm::Module &M, llvm::Function *func1, llvm::Function *func2);
  bool createFusedFunctionBody(llvm::Module &M, FusionInfo &info,
                               llvm::Function *func1, llvm::Function *func2);
  void updateCallSites(llvm::Module &M, FusionInfo &info,
                       llvm::Function *func1, llvm::Function *func2);
  void updateCallSite(llvm::CallInst *call, FusionInfo &info, bool isFunc2,
                      llvm::Function *func1, llvm::Function *func2);

  // Parameter matching helpers
  void matchExactTypeParams(std::vector<llvm::Argument *> &func1Params,
                            std::vector<llvm::Argument *> &func2Params,
                            std::vector<llvm::Type *> &paramTypes,
                            std::map<llvm::Argument *, ParamMatchInfo> &func1Map,
                            std::map<llvm::Argument *, ParamMatchInfo> &func2Map,
                            std::map<llvm::Argument *, char> &func1Map_index,
                            std::map<llvm::Argument *, char> &func2Map_index);
  void matchIntegerTypeParams(std::vector<llvm::Argument *> &func1Params,
                              std::vector<llvm::Argument *> &func2Params,
                              std::vector<llvm::Type *> &paramTypes,
                              std::map<llvm::Argument *, ParamMatchInfo> &func1Map,
                              std::map<llvm::Argument *, ParamMatchInfo> &func2Map,
                              std::map<llvm::Argument *, char> &func1Map_index,
                              std::map<llvm::Argument *, char> &func2Map_index);
  void matchFloatTypeParams(std::vector<llvm::Argument *> &func1Params,
                            std::vector<llvm::Argument *> &func2Params,
                            std::vector<llvm::Type *> &paramTypes,
                            std::map<llvm::Argument *, ParamMatchInfo> &func1Map,
                            std::map<llvm::Argument *, ParamMatchInfo> &func2Map,
                            std::map<llvm::Argument *, char> &func1Map_index,
                            std::map<llvm::Argument *, char> &func2Map_index);
  void matchPointerTypeParams(std::vector<llvm::Argument *> &func1Params,
                              std::vector<llvm::Argument *> &func2Params,
                              std::vector<llvm::Type *> &paramTypes,
                              std::map<llvm::Argument *, ParamMatchInfo> &func1Map,
                              std::map<llvm::Argument *, ParamMatchInfo> &func2Map,
                              std::map<llvm::Argument *, char> &func1Map_index,
                              std::map<llvm::Argument *, char> &func2Map_index);
  void addRemainingParams(std::vector<llvm::Argument *> &func1Params,
                          std::vector<llvm::Argument *> &func2Params,
                          std::vector<llvm::Type *> &paramTypes,
                          std::map<llvm::Argument *, ParamMatchInfo> &func1Map,
                          std::map<llvm::Argument *, ParamMatchInfo> &func2Map,
                          std::map<llvm::Argument *, char> &func1Map_index,
                          std::map<llvm::Argument *, char> &func2Map_index);
  void updateParamMappings(llvm::Function *fusedFunc,
                           std::map<llvm::Argument *, ParamMatchInfo> &func1Map,
                           std::map<llvm::Argument *, ParamMatchInfo> &func2Map,
                           std::map<llvm::Argument *, char> &func1Map_index,
                           std::map<llvm::Argument *, char> &func2Map_index);
};



#endif // FUNCTION_FUSION_H