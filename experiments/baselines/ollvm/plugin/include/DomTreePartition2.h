#ifndef _DOMTREEPARTITION2_H_
#define _DOMTREEPARTITION2_H_

#include "llvm/IR/Function.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Instructions.h"


#include <set>
using namespace llvm;


std::pair<std::set<BasicBlock*>, std::set<BasicBlock*>>
partitionFunction(Function &F, unsigned max_size, int target_depth = -1);

#endif