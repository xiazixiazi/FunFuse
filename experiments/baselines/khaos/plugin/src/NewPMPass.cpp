//===- NewPMPass.cpp ------------------------------------------*- C++ -*-===//
//
// FunSp-evaluation port: expose Khaos's legacy Fis pass through the new
// pass manager so it can be loaded with `-load-pass-plugin` (LLVM 14's opt
// removed the legacy `-load` option).
//
// The wrapper runs the legacy Fis via a legacy::PassManager inside a
// ModulePass wrapper; LoopSimplify + BlockFrequencyInfoWrapperPass are
// scheduled automatically by the legacy PM's analysis resolution.
//
//===----------------------------------------------------------------------===//
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"

using namespace llvm;

namespace llvm
{
ModulePass *createFisPass();
ModulePass *createFusPass();
// Fis requires the legacy BlockFrequencyInfoWrapperPass; in the new-PM path
// (opt -passes) the legacy initializeXXXPass calls never run, so register
// it explicitly. (LoopSimplify's legacy pass was removed in LLVM 14; Fis
// builds its own DT/LoopInfo, so the requirement was dropped.)
void initializeBlockFrequencyInfoWrapperPassPass(PassRegistry &);
void initializeFusPass(PassRegistry &);
} // namespace llvm

namespace
{
struct KhaosFisNewPM : PassInfoMixin<KhaosFisNewPM>
{
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &)
  {
    PassRegistry &PR = *PassRegistry::getPassRegistry();
    initializeBlockFrequencyInfoWrapperPassPass(PR);
    legacy::PassManager PM;
    PM.add(createFisPass());
    PM.run(M);
    // conservative: the pass mutated the module and invalidates analyses
    return PreservedAnalyses::none();
  }
};

// Same wrapper pattern for the legacy Fus pass. Mode flags come from the
// KH_FUS_SEP / KH_FUS_ORI env vars (see Fus::runOnModule).
struct KhaosFusNewPM : PassInfoMixin<KhaosFusNewPM>
{
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &)
  {
    PassRegistry &PR = *PassRegistry::getPassRegistry();
    initializeFusPass(PR);
    legacy::PassManager PM;
    PM.add(createFusPass());
    PM.run(M);
    return PreservedAnalyses::none();
  }
};
} // namespace

extern "C" LLVM_ATTRIBUTE_WEAK ::llvm::PassPluginLibraryInfo
llvmGetPassPluginInfo()
{
  return {LLVM_PLUGIN_API_VERSION, "KhaosFisFus", LLVM_VERSION_STRING,
          [](PassBuilder &PB)
          {
            PB.registerPipelineParsingCallback(
                [](StringRef Name, ModulePassManager &MPM,
                   ArrayRef<PassBuilder::PipelineElement>) -> bool
                {
                  if (Name == "khaos-fis")
                  {
                    MPM.addPass(KhaosFisNewPM());
                    return true;
                  }
                  if (Name == "khaos-fus")
                  {
                    MPM.addPass(KhaosFusNewPM());
                    return true;
                  }
                  return false;
                });
          }};
}
