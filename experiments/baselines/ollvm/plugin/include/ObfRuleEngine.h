#ifndef OBF_RULE_ENGINE_H
#define OBF_RULE_ENGINE_H
#include "FunctionFeatureExtractor.h"
#include <string>
#include <vector>
#include <map>

/// Feature data for a single function — extracted during the analysis phase.
/// This is a standalone definition (no LLVM dependency) so the rule engine
/// can be swapped out or unit‑tested in isolation.

// Available passes – function can apply level
static const std::vector<std::string> FUNCTION_PASSES_ = {
    "split-bb(splitNum=3)",
    "bcf(ratio=0.3)",
    "sub(ratio = 0.5)",
    "flattening-local(ratio=0.5)",
    "linear-mba",
    "shuffle-bb",
};

// Available passes – module level
static const std::vector<std::string> MODULE_PASSES_APPLY_ON_FUNCTION = {
    "alias-access(ratio=1.0)",
    "indirect-branch",
    // "func-fuse",
    "func-split"};

static const std::vector<std::string> MODULE_PASSES_ONLY_ON_MODULE = {
    "globals-encryption",
    "shuffle-fun",
    "func-fuse"};

////////////////////////////////////////////////////////////////////////////////

// if the function basic block size > 6  than  select from
static const std::vector<std::string> FUNCTION_ABOVE_SIX = {
    "indirect-branch",
    "shuffle-bb",
    // "func-fuse",
    "func-split",
    "flattening-local(ratio=0.5)",
};

static const std::vector<std::string> FUNCTION_BLOW_SIX = {
    "alias-access(ratio=1.0)",
    "split-bb(splitNum=3)",
    "bcf(ratio=0.3)",
    "sub(ratio=0.5)",

    "linear-mba",

};

////////////////////////////////////////////////////////////////////////

static const std::vector<std::string> FUNCTION_PASS_SELECT_SET_NO_ASM_EXC_INDI = {
    "alias-access(ratio=1.0)",
    "split-bb(splitNum=3)",
    // "bcf(ratio=0.3)",
    "sub(ratio=0.5)",
    "linear-mba",
    "indirect-branch",
    "shuffle-bb",
    //// "func-fuse",
    "func-split",
    "flattening-local(ratio=0.5)",

};

static const std::vector<std::string> FUNCTION_PASS_SELECT_SET_WITH_ASM_EXC_INDI = {
    "alias-access(ratio=1.0)",
    "split-bb(splitNum=3)",
    "bcf(ratio=0.3)",
    "sub(ratio=0.5)",
    "linear-mba",
    "shuffle-bb",
};


static const std::vector<std::string> FUNCTION_PASS_SELECT_SET_WITH_LOCALESCAPE = {
    "alias-access(ratio=1.0)",
};
///////////////////////////////////////////////////////////
static const std::vector<std::string> FUNCTION_EXCLUDE_WITH_ASM_EXC_INDIRECT = {
    "func-fuse",
    "func-split",
};

static const std::vector<std::string> FUNCTION_ABOVE_SIX_WITH_ASM_EXC_INDIRECT = {
    "indirect-branch",
    "flattening-local(ratio=0.5)",
};

/// Per-function entry in the obfuscation plan.
struct FuncPlanEntry
{
  std::string func_name;
  std::vector<std::string> Passes; // e.g. {"sub<sub_loop=2>", "flattening"}
};

/// Full obfuscation plan produced by the rule engine.
/*the format is :
{
"function_pass":{
  "func_name":[xxx1, xxx2, ...]
},
"module_pass":[xxx1, xxx2, ...]
}
*/

struct ObfPlanModule_new
{
  std::map<std::string, std::vector<std::string>> func_passes;
  std::map<std::string, std::vector<std::string>> func_apply_module_pass_map;
  std::vector<std::string> module_passes;
};

// struct ObfPlanModule {
//   std::vector<FuncPlanEntry> func_plan;
//   std::vector<std::string> module_plan;
// };

// struct PlanEntryPipeline {
//   std::string FuncName;
//   std::string Pipeline; // e.g. {"sub(sub_loop=2), flattening"}
// };
// struct ObfPlanPipeline {
//   std::vector<PlanEntryPipeline> FunctionPlans;
//   std::vector<std::string> ModulePasses;
// };

/// Decide which obfuscation passes to apply to a single function.
///
/// This is a pure function: no LLVM headers, no file I/O, no globals.
/// Replace this entire translation unit to change the decision logic.
std::vector<std::string> decide_func_obf_pass(FunctionFeatures &Func);

bool decide_func_obf_pass(FunctionFeatures &, std::vector<std::string> &, std::vector<std::string> &);

std::vector<std::string> decide_module_obf_pass();

int getObfLevel();
std::vector<std::string> pickNPasses(const std::vector<std::string> &pool,
                                            unsigned N,
                                            unsigned seed);
#endif // OBF_RULE_ENGINE_H
