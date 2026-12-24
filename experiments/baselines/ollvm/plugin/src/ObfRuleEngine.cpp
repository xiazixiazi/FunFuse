// #include "ObfRuleEngine.h"
// #include <algorithm>
// #include <unordered_set>

// std::vector<std::string>  decide_func_obf_pass(const FunctionFeatures &Func)
// {
//   // test
//   std::vector<std::string> passes;

//   passes.push_back("function(sub(loop=1))");
//   // passes.push_back("function(print-func-names)");

//   return passes;
// }

//////

// unsigned bb_count = Func.BBCount;
// unsigned inst_count = Func.InstCount;
// unsigned max_loop_depth = Func.MaxLoopDepth;
// unsigned call_count = Func.CallCount;
// bool is_entry = Func.IsEntryPoint;

// // Skip trivial / thunk functions
// if (bb_count < 5 || inst_count < 50)
//   return std::move(passes);

// // Very large functions — light substitution only (avoid code‑size explosion)
// if (bb_count > 200 || inst_count > 2000)
//   return {"sub"};

// // Base substitution
// if (is_entry)
// {
//   passes.push_back("sub");
//   passes.push_back("flattening");
// }
// else
// {
//   passes.push_back("sub");
// }

// // Extra substitution for functions with non‑trivial loop nests
// if (max_loop_depth >= 2)
// {
//   passes.push_back("sub");
// }

// // Debug / tracing for call‑heavy functions
// if (call_count >= 3)
// {
//   passes.push_back("print-func-names");
// }

// // Light debugging for larger non‑entry functions
// if (!is_entry && bb_count > 10)
// {
//   passes.push_back("print-func-names");
// }

// return std::move(passes);

#include "ObfRuleEngine.h"
#include <cstdlib>
#include <random>
#include <algorithm>
#include <unordered_set>
#include <functional>

// Global obfuscation level (can be set by main or via environment)

int getObfLevel()

{
    char *env = std::getenv("OBF_LEVEL");
    if (!env || (*env) == '\0')
    {
        return 0; // default
    }
    else
    {
        return std::atoi(env);
    }
}

// Available passes – function level
static const std::vector<std::string> FUNCTION_PASSES = {
    "split-bb(splitNum=3)",
    "bcf(ratio=0.3)",
    "sub(loop = 1)",
    "flattening-local(ratio=0.5)",
    "linear-mba",
    "shuffle-bb",

};

// Available passes – module level
static const std::vector<std::string> MODULE_PASSES = {
    "alias-access(ratio=1.0)",
    "globals-encryption",
    "indirect-branch",
    "shuffle-fun",
    "func-fuse",
    "func-split"

};

// Decide which function-level passes to apply for a given function.
std::vector<std::string> decide_func_obf_pass(FunctionFeatures &Func)
{
    int level = getObfLevel();
    std::vector<std::string> passes;

    // Seed for deterministic per‑function decisions
    unsigned seed = std::hash<std::string>{}(Func.Name) ^ (level * 1001);

    switch (level)
    {
    case 0:
        passes.push_back("print-func-names");
    case 1:
    case 2:
        // One function pass: choose based on function traits.
        // if (Func.IsEntryPoint || Func.MaxLoopDepth >= 2) {
        //     passes.push_back("flattening");
        // } else {
        //     passes.push_back("sub(loop=1)");
        // }
        passes = pickNPasses(FUNCTION_PASSES, 1, seed);
        break;

    case 3:
    case 4:
        // Two function passes: pick deterministically from the pool.
        passes = pickNPasses(FUNCTION_PASSES, 2, seed);
        break;

    case 5:
        // Every function gets a different number (1 to N) of passes.
        {
            std::mt19937 rng(seed);
            unsigned count = rng() % FUNCTION_PASSES.size() + 1; // 1 .. N
            passes = pickNPasses(FUNCTION_PASSES, count, seed ^ 0xDEADBEEF);
        }
        break;

    default:
        // Fallback (should not happen)
        passes.push_back("sub(ratio=0.5)");
        break;
    }
    return passes;
}

// Decide which function-level passes to apply for a given function.
bool decide_func_obf_pass(FunctionFeatures &func_feature, std::vector<std::string> &func_level_pass, std::vector<std::string> &func_apply_module_level_pass)
{

    std::vector<std::string> func_pass_vector_ptr;
    if (func_feature.HasExceptionHandling || func_feature.HasIndirectBr || func_feature.HasInlineAsm)
    {

        func_pass_vector_ptr = FUNCTION_PASS_SELECT_SET_WITH_ASM_EXC_INDI;         

        if (func_feature.HasLocalEscape)
        {
            std::string target = FUNCTION_PASS_SELECT_SET_WITH_LOCALESCAPE[0];
            auto it = std::find(func_pass_vector_ptr.begin(), func_pass_vector_ptr.end(), target);
            if (it != func_pass_vector_ptr.end())
            {
                func_pass_vector_ptr.erase(it); // 只删除第一个匹配项
            }
        }
    }
    else
    {

        func_pass_vector_ptr = FUNCTION_PASS_SELECT_SET_NO_ASM_EXC_INDI;

        if (func_feature.HasLocalEscape)
        {
            std::string target = FUNCTION_PASS_SELECT_SET_WITH_LOCALESCAPE[0];
            auto it = std::find(func_pass_vector_ptr.begin(), func_pass_vector_ptr.end(), target);
            if (it != func_pass_vector_ptr.end())
            {
                func_pass_vector_ptr.erase(it); // 只删除第一个匹配项
            }
        }
    }

    // step1: use the function feature to determine the set of pass
    // if (func_feature.BBCount < 6)
    // {
    //   func_pass_vector_ptr = &FUNCTION_BLOW_SIX;
    // }
    // else
    // {

    //   if (func_feature.HasExceptionHandling || func_feature.HasIndirectBr || func_feature.HasInlineAsm)
    //   {

    //     func_pass_vector_ptr = &FUNCTION_ABOVE_SIX_WITH_ASM_EXC_INDIRECT;
    //   }
    //   else
    //   {

    //     func_pass_vector_ptr = &FUNCTION_ABOVE_SIX;
    //   }
    // }

    // step2: random select level number pass from the set
    int level = getObfLevel();
    std::vector<std::string> pass_select;

    unsigned seed = std::hash<std::string>{}(func_feature.Name) ^ (level * 1001);
    pass_select = pickNPasses(func_pass_vector_ptr, level, seed);

    // if (func_pass_vector_ptr.size() >= level)
    // {
    //     // select from the  func_pass_vector_ptr
    //     // todo
    //     pass_select = pickNPasses(func_pass_vector_ptr, level, seed);
    // }
    // else
    // {
    //     // select from the FUNCTION_BLOW_SIX   level - size of func_pass_vector_ptr
    //     std::vector<std::string> pass_select_temp;

    //     pass_select = pickNPasses(FUNCTION_BLOW_SIX, (level - func_pass_vector_ptr.size()), seed);

    //     pass_select.insert(pass_select.end(), func_pass_vector_ptr.begin(), func_pass_vector_ptr.end());
    // }

    // step3: distribution the selected passes to  function level passes and function apply module level passes
    for (auto item : pass_select)
    {
        // judge item is in
        if (std::find(FUNCTION_PASSES_.begin(), FUNCTION_PASSES_.end(), item) != FUNCTION_PASSES_.end())
        {
            func_level_pass.push_back(item);
        }

        if (std::find(MODULE_PASSES_APPLY_ON_FUNCTION.begin(), MODULE_PASSES_APPLY_ON_FUNCTION.end(), item) != MODULE_PASSES_APPLY_ON_FUNCTION.end())
        {
            func_apply_module_level_pass.push_back(item);
        }
    }
       
    return true;
}

// Decide which module‑level passes to apply (global for the whole module).
std::vector<std::string> decide_module_obf_pass()
{
    int level = getObfLevel();
    std::vector<std::string> passes;
    unsigned seed = level * 12345; // deterministic across runs

    switch (level)
    {
    case 1:
        // No module passes
        break;

    case 2:
    case 3:
        // One module pass
        passes = pickNPasses(MODULE_PASSES, 1, seed);
        break;

    case 4:
        // Two module passes
        passes = pickNPasses(MODULE_PASSES, 2, seed);
        break;

    case 5:
        // Apply all module passes (full suite)
        passes = MODULE_PASSES;
        break;

    default:
        break;
    }
    return passes;
}
