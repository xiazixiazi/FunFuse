// PrintFuncNamesPass.h / .cpp
#include "llvm/IR/Function.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Support/raw_ostream.h"
#include "print_func_name_with_param.h"
#include "ObfuscationFilter.h"
using namespace llvm;

llvm::PreservedAnalyses PrintFuncNamesPass::run(llvm::Function &F, llvm::FunctionAnalysisManager &AM)
{
    // if (MaxCount == 0 || FuncsPrinted < MaxCount) {
    //   outs() << "Function: " << F.getName() << "\n";
    //   ++FuncsPrinted;
    // }
#if  defined(MYDEBUG)
    outs() << "[+] PrintFuncNamesPass function name->" << F.getName() << "\n";
    // F.getParent()->print(outs(), nullptr);
#endif

    return PreservedAnalyses::all();
}

// struct PrintFuncNamesPass : public PassInfoMixin<PrintFuncNamesPass> {
//   unsigned MaxCount; // 0 = unlimited
//   PrintFuncNamesPass(unsigned Max = 0) : MaxCount(Max) {}

//   PreservedAnalyses run(Function &F, FunctionAnalysisManager &AM) {
//     // We need a per-pipeline counter. Since the pass object is reused across functions,
//     // we use a static counter or a mutable member? The pass is called for each function,
//     // but the counter should be reset when the pass is added to the pipeline.
//     // The pass object is created once per pipeline, so a member variable is fine.
//     // However, run() is called for each function, so we need an instance counter that persists.
//     // We can use a mutable member and increment it.
//     if (MaxCount == 0 || FuncsPrinted < MaxCount) {
//       outs() << "Function: " << F.getName() << "\n";
//       ++FuncsPrinted;
//     }
//     return PreservedAnalyses::all();
//   }

// private:
//   unsigned FuncsPrinted = 0;
// };

// extern "C" LLVM_ATTRIBUTE_WEAK ::llvm::PassPluginLibraryInfo
// llvmGetPassPluginInfo() {
//   return {LLVM_PLUGIN_API_VERSION, "PrintPass", "v0.1",
//           [](PassBuilder &PB) {
//             PB.registerPipelineParsingCallback(
//                 [](StringRef Name, FunctionPassManager &FPM,
//                    ArrayRef<PassBuilder::PipelineElement>) {
//                   // Accept "print-func-names" or "print-func-names<N>"
//                   if (Name.startswith("print-func-names")) {
//                     unsigned Count = 0;
//                     StringRef Rest = Name.drop_front(strlen("print-func-names"));
//                     if (!Rest.empty()) {
//                       if (Rest.startswith("<") && Rest.endswith(">")) {
//                         StringRef NumStr = Rest.drop_front().drop_back();
//                         if (NumStr.getAsInteger(10, Count)) {
//                           errs() << "Error: invalid count in print-func-names\n";
//                           return false;
//                         }
//                       } else {
//                         errs() << "Error: unexpected syntax after print-func-names\n";
//                         return false;
//                       }
//                     }
//                     FPM.addPass(PrintFuncNamesPass(Count));
//                     return true;
//                   }
//                   return false;
//                 });
//           }};
// }