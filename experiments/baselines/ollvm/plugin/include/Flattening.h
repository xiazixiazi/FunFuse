#ifndef FLATTENING_H
#define FLATTENING_H

#include "llvm/IR/PassManager.h"

using namespace llvm;

class Flattening: public PassInfoMixin<Flattening>
{
public:
   PreservedAnalyses run(Function &F, FunctionAnalysisManager &AM);
};

#endif