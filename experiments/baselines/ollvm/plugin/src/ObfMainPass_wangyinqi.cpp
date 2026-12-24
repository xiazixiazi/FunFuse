// Windows.h must come BEFORE LLVM headers to avoid type conflicts on MSVC.
// NOMINMAX prevents windows.h from defining min/max macros that break
// std::min / std::max in LLVM headers.
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "ObfMainPass_wangyingqi.h"

#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/JSON.h"

#include <iostream>
#include <string>
#include <unordered_set>
#include <sstream>
#include <cstdlib>
#include <cctype>
#include <vector>

#include "Utils.h"
#include "Substitution.h"

using namespace llvm;

// Forward declaration — defined in AllPasses.cpp.
// Registers only the pipeline‑parsing callbacks (no EP callbacks) so that
// sub‑passes (sub, flattening, etc.) can be resolved by parsePassPipeline().
extern void registerObfPipelineCallbacks(PassBuilder &PB);

// ---------------------------------------------------------------------------
// Environment helpers (same pattern as main_pass/obfuscator.cpp)
// ---------------------------------------------------------------------------
static void setEnv(const std::string &name, const std::string &value)
{
#ifdef _WIN32
  _putenv_s(name.c_str(), value.c_str());
#else
  setenv(name.c_str(), value.c_str(), 1);
#endif
}

static void unsetEnv(const std::string &name)
{
#ifdef _WIN32
  _putenv_s(name.c_str(), "");
#else
  unsetenv(name.c_str());
#endif
}

// Helper: trim whitespace
static std::string trim(const std::string &s)
{
  size_t start = s.find_first_not_of(" \t\n\r");
  if (start == std::string::npos)
    return "";
  size_t end = s.find_last_not_of(" \t\n\r");
  return s.substr(start, end - start + 1);
}

// Helper: parse parameters from inside parentheses and return the full token formatted
// Input: token like "split-bb(splitNum=3)" -> returns "split-bb(splitNum=3)"
// If no parentheses, just returns token.
static std::string format_token(const std::string &token)
{
  return token; // already in correct format
}

/**
 * Parse the OBFUSCATION_PASSES environment variable into two pipeline strings.
 *
 * @param env_value          The string from the environment variable (e.g., "split-bb(splitNum=3);bcf(times=1);alias-access")
 * @param func_set           Set of known function pass names
 * @param mod_set            Set of known module pass names
 * @param pipeline_function  Output string containing function passes joined by ','
 * @param pipeline_module    Output string containing module passes joined by ','
 * @return                   true on success, false on parse error (unknown pass)
 */
bool parse_obfuscation_passes(const std::string &env_value,
                              const std::unordered_set<std::string> &func_set,
                              const std::unordered_set<std::string> &mod_set,
                              std::string &pipeline_function,
                              std::string &pipeline_module)
{
  pipeline_function.clear();
  pipeline_module.clear();

  if (env_value.empty())
    return true;

  std::stringstream ss(env_value);
  std::string token;
  std::vector<std::string> func_tokens, mod_tokens;

  while (std::getline(ss, token, ';'))
  {
    token = trim(token);
    if (token.empty())
      continue;

    // Extract pass name (everything before '(' or full token if no '(')
    size_t paren = token.find('(');
    std::string pass_name = (paren == std::string::npos) ? token : trim(token.substr(0, paren));

    // Determine type
    if (func_set.find(pass_name) != func_set.end())
    {
      func_tokens.push_back(token); // keep original formatting
    }
    else if (mod_set.find(pass_name) != mod_set.end())
    {
      mod_tokens.push_back(token);
    }
    else
    {
      std::cerr << "Error: unknown pass '" << pass_name << "'" << std::endl;
      return false;
    }
  }

  // Build pipeline strings
  for (size_t i = 0; i < func_tokens.size(); ++i)
  {
    if (i != 0)
      pipeline_function += ",";
    pipeline_function += func_tokens[i];
  }

  bool indirect_branch_flag = false;
  size_t i = 0;
  for (i = 0; i < mod_tokens.size(); ++i)
  {
    if (mod_tokens[i] == "indirect-branch")
    {
      indirect_branch_flag = true;
      continue;
    }

    if (i != 0)
      pipeline_module += ",";
    pipeline_module += mod_tokens[i];
  }

  if (indirect_branch_flag)
  {
    // if (i == 1)
    //   pipeline_module = "indirect-branch";
    // else
      pipeline_module += ",indirect-branch";
  }

  stripCommas(pipeline_module);

  return true;
}

bool isEmptyCString(const char *str)
{
  // 利用 C++ 的短路求值特性：
  // 如果 str == nullptr 为真，就不会再执行 *str == '\0'，从而避免崩溃
  return (str == nullptr || *str == '\0');
}
// Example usage
int pipeline_parse_from_env(std::string &pipeline_function, std::string &pipeline_module)
{
  // Read environment variable or use test string
  const char *env_val = std::getenv("OBFUSCATION_PASSES");
  if (isEmptyCString(env_val))
  {
    return 1;
  }
  if (!env_val)
  {
    std::cerr << "OBFUSCATION_PASSES not set. Using test string." << std::endl;
    env_val = "print-func-names";
  }
  std::string env_string(env_val);

  // Function and module pass sets (from the problem)
  std::unordered_set<std::string> function_pass_names = {
      "split-bb", "bcf", "sub", "flattening", "flattening-local",
      "linear-mba", "shuffle-bb", "print-func-names"};
  std::unordered_set<std::string> module_pass_names = {
      "alias-access", "globals-encryption", "indirect-branch",
      "shuffle-fun", "func-fuse", "func-split"};

  // std::string pipeline_function, pipeline_module;
  if (!parse_obfuscation_passes(env_string, function_pass_names, module_pass_names,
                                pipeline_function, pipeline_module))
  {
    return 1;
  }

  // std::cout << "pipeline_function = \"" << pipeline_function << "\"\n";
  // std::cout << "pipeline_module   = \"" << pipeline_module << "\"\n";
  return 0;
}

// ===========================================================================
// Phase 3 — Apply function‑level passes per function
// ===========================================================================
void ObfMainPass_wangyingqi::applyFunctionPasses(Module &M,
                                                 std::string &pipeline,
                                                 PassBuilder &PB,
                                                 FunctionAnalysisManager &FAM)
{
  for (Function &F : M)
  {

    if (F.isDeclaration())
      continue;

    // // pipeline="function(print-func-names(count=5),sub(loop=1))";
    // // pipeline="function(print-func-names(count=5))";
    // pipeline = "function(flattening-local(ratio=0.3))";
    // Isolate the pass to this one function via the existing env‑var gate
    setEnv("OBF_FUNCS", F.getName().str());

    FunctionPassManager FPM;
    if (auto Err = PB.parsePassPipeline(FPM, pipeline))
    {
      errs() << "ObfMainPass_wangyingqi: pipeline parse error for '" << F.getName().str()
             << "': " << toString(std::move(Err)) << "\n";
      unsetEnv("OBF_FUNCS");
      continue;
    }

    FPM.run(F, FAM);
    unsetEnv("OBF_FUNCS");
  }
}

// ===========================================================================
// Phase 4 — Apply module‑level passes
// ===========================================================================
void ObfMainPass_wangyingqi::applyModulePasses(Module &M,
                                               std::string &pipeline,
                                               PassBuilder &PB,
                                               ModuleAnalysisManager &MAM)
{
  if (pipeline.empty())
    return;

  ModulePassManager MPM;
  if (auto Err = PB.parsePassPipeline(MPM, pipeline))
  {
    errs() << "ObfMainPass_wangyingqi: module pipeline parse error: "
           << toString(std::move(Err)) << "\n";
    return;
  }

  MPM.run(M, MAM);
}

// ===========================================================================
// Main entry point — orchestrates all four phases
// ===========================================================================
PreservedAnalyses ObfMainPass_wangyingqi::run(Module &M, ModuleAnalysisManager &MAM)
{
  // -------- Create PassBuilder and register all obfuscation passes --------
  PassBuilder PB;
  // Only register pipeline‑parsing callbacks (not EP callbacks).
  // EP callbacks were already set up when the plugin was loaded.
  registerObfPipelineCallbacks(PB);

  // -------- Set up analysis managers --------
  LoopAnalysisManager LAM;
  FunctionAnalysisManager FAM;
  CGSCCAnalysisManager CGAM;

  PB.registerLoopAnalyses(LAM);
  PB.registerFunctionAnalyses(FAM);
  PB.registerCGSCCAnalyses(CGAM);
  PB.registerModuleAnalyses(MAM);
  PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

  // Substitution temp = Substitution();
  // for (Function &F : M)
  // {
  //   temp.run(F, FAM);
  // }

  // pipeline_func = getenv("PIPELINE_FUNCTION");
  // pipeline_module = getenv("PIPELINE_MODULE");
  if (pipeline_parse_from_env(pipeline_func, pipeline_module))
    return PreservedAnalyses::all();

  if (!pipeline_func.empty())
  {
    applyFunctionPasses(M, pipeline_func, PB, FAM);
  }
  if (!pipeline_module.empty())
  {
    applyModulePasses(M, pipeline_module, PB, MAM);
  }

  // The module has been modified
  return PreservedAnalyses::none();
  // return PreservedAnalyses::all();
}
