//===- KhaosCodeExtractor.h --------------------------------*- C++ -*-===//
//
// Reconstructed header for the Khaos code extractor (FunSp evaluation port).
// Original Khaos ships this header with the patched LLVM tree; the class
// declaration here is rebuilt from the method definitions in
// KhaosCodeExtractor.cpp. See results/patches/khaos_port.patch.
//
//===----------------------------------------------------------------------===//
#ifndef LLVM_TRANSFORMS_KHAOS_KHAOSCODEEXTRACTOR_H
#define LLVM_TRANSFORMS_KHAOS_KHAOSCODEEXTRACTOR_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/AssumptionCache.h"
#include "llvm/Analysis/BlockFrequencyInfo.h"
#include "llvm/Analysis/BranchProbabilityInfo.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"
#include <string>

namespace llvm {

using ValueSet = SetVector<Value *>;

class KhaosExtractor {
public:
  using iterator = SetVector<BasicBlock *>::iterator;

  struct LifetimeMarkerInfo {
    bool SinkLifeStart = false;
    bool HoistLifeEnd = false;
    Instruction *LifeStart = nullptr;
    Instruction *LifeEnd = nullptr;
  };

  /// Extract the region \p BBs (with their dominated closure) into a new
  /// function. All optional analyses default to null; AggregateArgs packs
  /// many extracted args into a struct.
  KhaosExtractor(ArrayRef<BasicBlock *> BBs, DominatorTree *DT = nullptr,
                 bool AggregateArgs = false, BlockFrequencyInfo *BFI = nullptr,
                 BranchProbabilityInfo *BPI = nullptr,
                 AssumptionCache *AC = nullptr, bool AllowVarArgs = false,
                 bool AllowAlloca = false, std::string Suffix = "");

  /// Extract the body of loop \p L.
  KhaosExtractor(DominatorTree &DT, Loop &L, bool AggregateArgs = false,
                 BlockFrequencyInfo *BFI = nullptr,
                 BranchProbabilityInfo *BPI = nullptr,
                 AssumptionCache *AC = nullptr, std::string Suffix = "");

  /// Perform the extraction. Returns the extracted function or nullptr.
  Function *extractCodeRegion(bool ConsiderRecursive = false);

private:
  void severSplitPHINodesOfEntry(BasicBlock *&Header);
  void severSplitPHINodesOfExits(const SmallPtrSetImpl<BasicBlock *> &Exits);
  void splitReturnBlocks();
  Function *constructFunction(ValueSet &inputs, ValueSet &outputs,
                              BasicBlock *header, BasicBlock *newRootNode,
                              BasicBlock *newHeader, Function *oldFunction,
                              Module *M);
  CallInst *emitCallAndSwitchStatement(Function *newFunction,
                                       BasicBlock *codeReplacer,
                                       ValueSet &inputs, ValueSet &outputs);
  void moveCodeToFunction(Function *newFunction);
  void calculateNewCallTerminatorWeights(
      BasicBlock *CodeReplacer,
      DenseMap<BasicBlock *, BlockFrequency> &ExitWeights,
      BranchProbabilityInfo *BPI);
  SmallVector<Type *, 8> getValTypes(const ValueSet &inputs) const;
  bool isLegalToShrinkwrapLifetimeMarkers(Instruction *Addr) const;
  BasicBlock *findOrCreateBlockForHoisting(BasicBlock *CommonExitBlock);
  LifetimeMarkerInfo getLifetimeMarkers(Instruction *Addr,
                                        BasicBlock *ExitBlock) const;
  void findAllocas(ValueSet &SinkCands, ValueSet &HoistCands,
                   BasicBlock *&ExitBlock) const;
  void DFDep(ValueSet &ins, ValueSet &outs, const ValueSet &sinks,
             bool InsO = false) const;
  bool checkArgs(const ValueSet &ins) const;
  AllocaInst *fEscAlloc(CallInst *CI);
  void fLRIAndRFP(SmallVector<CatchPadInst *, 8> &CPIvec,
                  SmallVector<CallInst *, 8> &LRIvec,
                  SmallVector<CallInst *, 8> &RFPvec);
  void fCPI(SmallVector<CatchPadInst *, 8> &vec);

  SetVector<BasicBlock *> Blocks;
  DominatorTree *DT;
  bool AggregateArgs;
  BlockFrequencyInfo *BFI;
  BranchProbabilityInfo *BPI;
  AssumptionCache *AC;
  bool AlVariableArgs;
  std::string Suffix;

  unsigned NumExitBlocks = ~0U;
  Type *RetTy;
};

} // namespace llvm

#endif // LLVM_TRANSFORMS_KHAOS_KHAOSCODEEXTRACTOR_H
