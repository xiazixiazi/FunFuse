#ifndef Print_func_name_with_param_H
#define Print_func_name_with_param_H

#include "llvm/IR/PassManager.h"

class PrintFuncNamesPass : public llvm::PassInfoMixin<PrintFuncNamesPass> {
public:
  unsigned MaxCount; // 0 = unlimited
  PrintFuncNamesPass() = default;
  PrintFuncNamesPass(unsigned Max = 0) : MaxCount(Max) {}
public:
    llvm::PreservedAnalyses run(llvm::Function &F, llvm::FunctionAnalysisManager &AM);
private:
  unsigned FuncsPrinted = 0;
};

#endif