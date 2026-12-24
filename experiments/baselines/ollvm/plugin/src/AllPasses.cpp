#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"

#include <cstdlib>
#include <string>

#include "print_func_name_with_param.h"
#include "SplitBasicBlock.h"
#include "Substitution.h"
#include "BogusControlFlow.h"
#include "Flattening.h"
#include "Flattening_local.h"
#include "AliasAccess.h"
#include "GlobalsEncryption.h"
#include "IndirectBranch.h"
#include "LinearMBA.h"
#include "ShuffleBB.h"
#include "ShuffleFun.h"
#include "FunctionFusion.h"
#include "FunctionSplit.h"
#include "ObfMainPass.h"
#include "FunctionFusion.h"
#include "ObfMainPass_wangyingqi.h"
#include "FunctionFeatureExtractor.h"
#include "CrossFunctionControlFlow.h"
#include "DiversifyArgument.h"
#include "DiversifyArgsPoint.h"

using namespace llvm;

// Parse a pass name of the form: "base<key1=value1,key2=value2>" or "base"
// Returns the base name and a map of arguments.
static std::pair<std::string, StringMap<std::string>>
parsePassName(StringRef FullName)
{
    std::string base;
    StringMap<std::string> args;

    size_t langle = FullName.find('<');
    if (langle == StringRef::npos)
    {
        base = FullName.str();
        return {base, args};
    }
    base = FullName.substr(0, langle).str();
    StringRef rest = FullName.substr(langle + 1);
    if (!rest.consume_back(">"))
    {
        errs() << "Error: missing closing '>' in pass name: " << FullName << "\n";
        return {base, args};
    }
    // Parse key=value pairs separated by commas
    while (!rest.empty())
    {
        StringRef key, value;
        std::tie(key, rest) = rest.split('=');
        if (rest.empty())
            break;
        std::tie(value, rest) = rest.split(',');
        args[key] = value.str();
    }
    return {base, args};
}

static int parseOptions_integer(llvm::StringRef plain_str)
{
    int Temp = 0;
    if (plain_str.empty())
        return Temp;

    auto [Key, Value] = plain_str.split('=');
    if (!Value.empty())
    {
        // Remove optional whitespace from both sides
        Value = Value.trim();
        StringRef(Value.str()).getAsInteger(10, Temp);
    }
    return Temp;
}

static double parseOptions_dobule(llvm::StringRef plain_str)
{
    double Temp = 0.5;
    if (plain_str.empty())
        return Temp;

    auto [Key, Value] = plain_str.split('=');
    if (!Value.empty())
    {
        // Remove optional whitespace from both sides
        Value = Value.trim();
        StringRef(Value.str()).getAsDouble(Temp, false);
    }
    return Temp;
}

static std::string parseOptions_string(llvm::StringRef plain_str)
{
    std::string Temp = " ";
    if (plain_str.empty())
        return Temp;

    auto [Key, Value] = plain_str.split('=');
    if (!Value.empty())
    {
        // Remove optional whitespace from both sides
        Value = Value.trim();
        Temp = Value.str();
    }
    return Temp;
}
// -----------------------------------------------------------------------------
// 插件注册入口
// -----------------------------------------------------------------------------
// ──── pipeline parsing only (used both by plugin load AND ObfMainPass::run) ────
void registerObfPipelineCallbacks(PassBuilder &PB)
{
    // 注册函数级 Pass 的回调 (第二个参数类型为 FunctionPassManager&)
    PB.registerPipelineParsingCallback(
        [](StringRef Name, FunctionPassManager &FPM,
           ArrayRef<PassBuilder::PipelineElement> Args) -> bool
        {
            if (Name == "split-bb")
            {
                unsigned splitNum = 2;

                if (Args.size() > 0 && !Args[0].Name.empty())
                {
                    splitNum = parseOptions_integer(Args[0].Name);
                }
                FPM.addPass(SplitBasicBlock(splitNum));
                return true;
            }
            if (Name == "sub")
            {
                unsigned loop = 1;
                double ratio = 0.5;
                if (Args.size() > 0 && !Args[0].Name.empty())
                {
                    ratio = parseOptions_dobule(Args[0].Name);
                }
                FPM.addPass(Substitution(loop, ratio));
                return true;
            }
            if (Name == "bcf")
            {
                double bb_ratio = 0.3;
                if (Args.size() > 0 && !Args[0].Name.empty())
                {
                    bb_ratio = parseOptions_dobule(Args[0].Name);
                }
                FPM.addPass(BogusControlFlow(bb_ratio));
                return true;
            }
            // if (Name == "bcf")
            // {
            //     double bb_ratio = 0.2;
            //     if (Args.size() > 0 && !Args[0].Name.empty())
            //     {
                    
            //         bb_ratio = parseOptions_dobule(Args[0].Name);
            //     }
            //     FPM.addPass(BogusControlFlow(bb_ratio));
            //     return true;
            // }
            if (Name == "flattening")
            {
                FPM.addPass(Flattening());
                return true;
            }
            if (Name == "flattening-local")
            {
                double radio = 0.5;
                if (Args.size() > 0 && !Args[0].Name.empty())
                {
                    radio = parseOptions_dobule(Args[0].Name);
                }
                FPM.addPass(Flattening_local(radio));
                return true;
            }
            if (Name == "print-func-names")
            {
                unsigned count = 10;
                if (Args.size() > 0 && !Args[0].Name.empty())
                {
                    count = parseOptions_integer(Args[0].Name);
                }
                FPM.addPass(PrintFuncNamesPass(count));
                return true;
            }
            if (Name == "linear-mba")
            {
                FPM.addPass(LinearMBA());
                return true;
            }
            if (Name == "shuffle-bb")
            {
                FPM.addPass(SortBasicBlock());
                return true;
            }

            return false;
        });

    // 注册模块级 Pass 的回调
    PB.registerPipelineParsingCallback(
        [](StringRef Name, ModulePassManager &MPM,
           ArrayRef<PassBuilder::PipelineElement> Args) -> bool
        {
            if (Name == "alias-access")
            {
                // Create the pass with the parsed arguments
                double ratio = 1.0;
                if (Args.size() > 0 && !Args[0].Name.empty())
                {
                    ratio = parseOptions_dobule(Args[0].Name);
                }
                MPM.addPass(AliasAccess(ratio));
                return true;
            }
            if (Name == "globals-encryption")
            {
                // Create the pass with the parsed arguments
                MPM.addPass(GlobalsEncryption());
                return true;
            }
            if (Name == "indirect-branch")
            {
                // Create the pass with the parsed arguments
                MPM.addPass(IndirectBranch());
                return true;
            }
            if (Name == "shuffle-fun")
            {
                // Create the pass with the parsed arguments
                MPM.addPass(SortFunctions());
                return true;
            }
            if (Name == "func-fuse")
            {
                MPM.addPass(FunctionSplit());
                MPM.addPass(FunctionFusion());
                MPM.addPass(CrossFunctionControlFlowObfuscationPass());
                return true;
            }
            if (Name == "cross-function-obfuscate")
            {
                MPM.addPass(CrossFunctionControlFlowObfuscationPass());
                return true;
            }
            if (Name == "func-split")
            {
                MPM.addPass(FunctionSplit());
                return true;
            }
            if (Name == "obf-main")
            {
                bool saveJson = false;
                if (Args.size() > 0 && !Args[0].Name.empty())
                {
                    // Check for "save-json" flag
                    if ("true" == parseOptions_string(Args[0].Name))
                        saveJson = true;
                }
                MPM.addPass(ObfMainPass(saveJson));
                return true;
            }

            if (Name == "module-feature-extract")
            {
                std::string output_dir = ".";

                if (Args.size() > 0 && !Args[0].Name.empty())
                {
                    output_dir = parseOptions_string(Args[0].Name);
                }
                MPM.addPass(ModuleFeatureExtractor(output_dir));
                return true;
            }
            if (Name == "diversify-func-arguments")
            {
                MPM.addPass(DiverseFunctionArgumentPass());
                return true;
            }
            if (Name == "diversify-args-point")
            {
                MPM.addPass(DiversifyArgsPass());
                return true;
            }
            return false;
        });
}

// ──── full plugin registration: pipeline + EP callbacks ────
void registerObfPassCallbacks(PassBuilder &PB)
{
    registerObfPipelineCallbacks(PB);

    // Extension point for clang -fpass-plugin:
    // Automatically runs obf-main at the end of the optimization pipeline.
    // Set OBF_SAVE_JSON=1 to write intermediate JSON files.
    PB.registerOptimizerLastEPCallback(
        [](ModulePassManager &MPM, OptimizationLevel Level)
        {
            MPM.addPass(ObfMainPass_wangyingqi());
        });
}

extern "C" LLVM_ATTRIBUTE_WEAK PassPluginLibraryInfo llvmGetPassPluginInfo()
{
    return {LLVM_PLUGIN_API_VERSION, "ObfuscationPasses", "1.0", registerObfPassCallbacks};
}
