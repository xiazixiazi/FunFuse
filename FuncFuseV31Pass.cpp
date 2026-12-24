//===--- FuncFuseV31Pass.cpp - Automatic function-fusion obfuscation --*- C++ -*-===//
//
// FuncFuse v3.1 — an out-of-tree LLVM 14 pass plugin that obfuscates programs
// by fusing pairs of functions into a single function.
//
// Overview of the transformation (per fused pair A <-> B):
//
//   1. Signature unification. Parameter sharing (and local-variable
//      sharing) is computed as a minimum-cost maximum-cardinality bipartite
//      matching (Kuhn-Munkres, O(n^3); paper Algorithms 1-2): identical
//      types cost 0, integer width / floating-point precision / pointer
//      bitcast / pointer-integer adaptation cost 2/4/5/8, and dummy
//      assignments cost MATCH_PENALTY so maximum cardinality dominates
//      minimum cost. The remaining parameters are appended; a 32-bit
//      `ctrl_state` parameter is added at the end. Pointer-integer
//      sharing uses inttoptr/ptrtoint (the target is 64-bit in the
//      evaluation).
//
//   2. Matrix-encoded dispatcher. The entry block computes
//      syndrome = H · ctrl_state over GF(2), where H is a 2×32 binary matrix
//      (n = 32 state bits, r = 2 syndrome bits). A parity check on the
//      syndrome selects branch A or B, so the branch condition is a linear
//      form of the unknown control state rather than an explicit boolean.
//      Each call site / trampoline supplies a random codeword from the
//      target syndrome's affine space.
//
//   3. Return-type unification. Differing return types are unified (same
//      type; one side void; integer width differences; pointer differences;
//      floating-point precision differences; otherwise a struct wrapper with
//      extraction at call sites).
//
//   4. Cross-function interleaving. Opaque fake edges connect ordinary
//      blocks of the two cloned regions, destroying the sparse-cut structure
//      that CFG-partitioning attacks (min-cut / spectral clustering) exploit.
//
//   5. Trampolines. The original symbols of external / address-taken
//      functions are kept as trampolines that dispatch through the fused
//      function, preserving the ABI. Variadic functions are fused when they
//      have local linkage and all uses are direct calls.
//
// The fused function is marked `optnone` so later optimization passes do not
// re-fold the dispatcher into an explicit branch (set FUSION_NO_OPTNONE=1 to
// evaluate re-optimization attacks).
//
// Usage:
//   clang -O2 -emit-llvm -c src.c -o src.bc
//   opt -load-pass-plugin=FuncFuseV31.so -passes=func-fuse-v3.1 \
//       src.bc -o fused.bc
//   clang -O0 -c fused.bc -o src.o
//
// All knobs are environment variables (FUSION_*): LLVM 14 loads pass plugins
// only after `opt` has parsed its command line, so the plugin's cl::opts
// never receive command-line values. See README.md for the full list.
//
// License: see the project LICENSE file (if provided).
//
//===----------------------------------------------------------------------===//

#include "llvm/ADT/Statistic.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/DebugInfo.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Type.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/Pass.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/ValueMapper.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/IR/Verifier.h"
#include "llvm/IR/ValueHandle.h"
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Config/llvm-config.h"
#include "llvm/Transforms/IPO/PassManagerBuilder.h"
#include "llvm/Transforms/Utils/Local.h"
#include <algorithm>
#include <cstdint>
#include <cassert>
#include <cstdlib>
#include <map>
#include <random>
#include <set>
#include <vector>
#include <cmath>
#include <string>

#include "FuncFuseV31Pass.h"

using namespace llvm;

namespace
{

// ---------------------------------------------------------------------------
// v3.1: Min-cost maximum-cardinality bipartite matching (Kuhn-Munkres,
// O(n^3)), used for parameter sharing (paper Algorithm 1) and
// local-variable sharing (paper Algorithm 2).
//
// The lexicographic objective "maximum cardinality first, minimum cost
// second" is scalarized: every real edge costs at most 3, while a dummy
// assignment (row left unmatched) costs MATCH_PENALTY = 10,000. Any
// matching that adds one more real edge therefore saves at least
// 10,000 - 3, so the minimum-cost perfect matching always takes the maximum
// number of real edges and, among those, the cheapest ones.
// ---------------------------------------------------------------------------

static constexpr long long MATCH_INF = 1000000000LL; // internal +inf sentinel for the Hungarian
static constexpr long long MATCH_PENALTY = 10000LL;   // dummy assignment
// An incompatible pair costs 10x the dummy penalty instead of MATCH_INF:
// cells with +inf values break the Kuhn-Munkres potential arithmetic
// (verified against brute force), while any finite value > MATCH_PENALTY
// still preserves the lexicographic objective - every real edge (cost <= 3)
// saves at least 10*MATCH_PENALTY - 3 over an incompatible assignment, so the
// optimal solution takes the maximum number of real edges and, among those,
// the cheapest ones.
static constexpr long long MATCH_INCOMPAT = 10 * MATCH_PENALTY;

// Cost classes for a parameter pair (paper Table/Alg. 1 scale): exact 0,
// integer width 2, floating-point precision 4, pointer bitcast 5,
// pointer-integer 8. The values only rank the conversions; the matching
// first maximizes cardinality and then minimizes the sum of these costs.
static long long paramMatchCost(Type *T1, Type *T2)
{
  if (T1 == T2)
    return 0;
  if (T1->isIntegerTy() && T2->isIntegerTy())
    return 2;
  if ((T1->isFloatTy() || T1->isDoubleTy()) &&
      (T2->isFloatTy() || T2->isDoubleTy()))
    return 4;
  if (T1->isPointerTy() && T2->isPointerTy())
    return 5;
  if ((T1->isPointerTy() && T2->isIntegerTy()) ||
      (T1->isIntegerTy() && T2->isPointerTy()))
    return 8;
  return MATCH_INCOMPAT;
}

// Kuhn-Munkres minimum-cost assignment on a square n x n matrix.
// Returns ans[i] = matched column for row i (rows/columns are 1-based in the
// returned vector, ans[0] is unused).
static std::vector<int> hungarian(const std::vector<std::vector<long long>> &A)
{
  int n = static_cast<int>(A.size());
  if (n == 0)
    return {};
  std::vector<long long> u(n + 1, 0), v(n + 1, 0);
  std::vector<int> p(n + 1, 0), way(n + 1, 0);
  for (int i = 1; i <= n; ++i)
  {
    p[0] = i;
    int j0 = 0;
    std::vector<long long> minv(n + 1, MATCH_INF);
    std::vector<bool> used(n + 1, false);
    do
    {
      used[j0] = true;
      int i0 = p[j0];
      long long delta = MATCH_INF;
      int j1 = 0;
      for (int j = 1; j <= n; ++j)
        if (!used[j])
        {
          long long cur = A[i0 - 1][j - 1] - u[i0] - v[j];
          if (cur < minv[j])
          {
            minv[j] = cur;
            way[j] = j0;
          }
          if (minv[j] < delta)
          {
            delta = minv[j];
            j1 = j;
          }
        }
      for (int j = 0; j <= n; ++j)
      {
        if (used[j])
        {
          u[p[j]] += delta;
          v[j] -= delta;
        }
        else
        {
          minv[j] -= delta;
        }
      }
      j0 = j1;
    } while (p[j0] != 0);
    do
    {
      int j1 = way[j0];
      p[j0] = p[j1];
      j0 = j1;
    } while (j0);
  }
  std::vector<int> ans(n + 1, 0);
  for (int j = 1; j <= n; ++j)
    if (p[j] != 0)
      ans[p[j]] = j;
  return ans;
}

} // end anonymous namespace

cl::opt<bool> ShareCompatibleLocals("share-compatible-locals", cl::desc("<share compatible static local allocas between fused branches>"), cl::init(true));
// Attack-experiment knobs (paper Sections 5.5/5.6):
//   fusion-disable-cross-edges=1  -> no cross-function fake edges (p = 0 baseline)
//   share-compatible-params=0     -> no parameter sharing (data-sharing U/L variants)
cl::opt<bool> FusionDisableCrossEdges("fusion-disable-cross-edges", cl::desc("disable cross-function fake edge injection (p = 0 baseline)"), cl::init(false));
cl::opt<bool> ShareCompatibleParams("share-compatible-params", cl::desc("share compatible parameters between fused branches"), cl::init(true));
cl::opt<uint64_t> FusionRandomSeed("fusion-seed", cl::desc("random seed for automatic disjoint function pairing"), cl::init(12345));
cl::opt<unsigned> FusionMaxPairs("fusion-max-pairs", cl::desc("max automatic function pairs per module; 0 means all"), cl::init(0));
cl::opt<unsigned> FusionCrossFakeEdges("fusion-cross-fake-edges", cl::desc("fake cross-region edges per direction; 0 means auto"), cl::init(2));
cl::opt<unsigned> FusionCrossFakeEdgePercent("fusion-cross-fake-edge-percent", cl::desc("auto fake-edge density as percent of eligible split sites"), cl::init(25));
cl::opt<unsigned> FusionCrossFakeEdgeMax("fusion-cross-fake-edge-max", cl::desc("auto fake-edge cap per direction; 0 means no cap"), cl::init(12));
cl::opt<unsigned> FusionMaxFuncInstructions("fusion-max-func-instructions", cl::desc("skip auto-pairing functions with more than this many instructions"), cl::init(1500));
cl::opt<bool> FusionRefuseFused("fusion-refuse-fused", cl::desc("allow re-fusing func-fusion-generated functions (cascade N-way evaluation)"), cl::init(false));
cl::opt<bool> FusionNoOptnone("fusion-no-optnone", cl::desc("do not mark fused functions optnone (re-optimization attack evaluation)"), cl::init(false));
cl::opt<bool> FusionCoverageStats("fusion-coverage-stats", cl::desc("print per-module coverage statistics (exclusion reasons, escaped functions, indirect calls)"), cl::init(false));
cl::opt<std::string> FusionExcludeNames("fusion-exclude", cl::desc("semicolon-separated function names to exclude from auto-pairing"), cl::init(""));
cl::opt<std::string> FusionExcludeTUs("fusion-exclude-tus", cl::desc("semicolon-separated module basenames to exclude entirely from auto-pairing"), cl::init(""));
// Variadic functions may be fused when they have local linkage and all their uses are direct calls.
// Address-taken / non-local variadic functions must keep a trampoline, which cannot
// forward "..."; C/IR has no generic varargs forwarding, so they stay excluded.
cl::opt<bool> FusionAllowVarArg("fusion-allow-vararg", cl::desc("fuse variadic functions (local linkage + direct calls only)"), cl::init(true));
// Per-function coverage status and per-pair fusion metrics (parameter/local-variable reduction) are printed to stderr.
cl::opt<bool> FusionCoverageDetail("fusion-coverage-detail", cl::desc("print per-function coverage status and per-pair reduction metrics"), cl::init(false));

namespace
{

  void removeZeroExtAttributes(Function *func)
  {
    AttributeList attrs = func->getAttributes();
    LLVMContext &context = func->getContext();
    bool changed = false;

    // Remove the zeroext return attribute.
    // (LLVM 12's AttributeList::hasAttribute/removeAttribute(AttrKind) were
    //  renamed in LLVM 14 to hasAttributeAtIndex / removeAttributeAtIndex.)
    if (attrs.hasAttributeAtIndex(AttributeList::ReturnIndex, Attribute::ZExt))
    {
      attrs = attrs.removeAttributeAtIndex(context, AttributeList::ReturnIndex, Attribute::ZExt);
      changed = true;
    }

    // Remove the zeroext function attribute.
    if (attrs.hasAttributeAtIndex(AttributeList::FunctionIndex, Attribute::ZExt))
    {
      attrs = attrs.removeAttributeAtIndex(context, AttributeList::FunctionIndex, Attribute::ZExt);
      changed = true;
    }

    if (changed)
    {
      func->setAttributes(attrs);
      errs() << "Removed zeroext attributes from function: " << func->getName() << "\n";
    }
  }

  BasicBlock *getClonedEntryBlock(Function *F, ValueToValueMapTy &VMap)
  {
    BasicBlock *OldEntry = &F->getEntryBlock();
    auto It = VMap.find(OldEntry);
    if (It != VMap.end() && It->second)
      return cast<BasicBlock>(It->second);
    return nullptr;
  }

  // Print the contents of a ValueToValueMapTy.
  void printValueMap(const ValueToValueMapTy &VMap)
  {
    errs() << "=== ValueToValueMapTy contents ===\n";
    if (VMap.empty())
    {
      errs() << "(empty)\n";
      return;
    }

    int idx = 0;
    for (const auto &Pair : VMap)
    {
      const Value *Old = Pair.first;
      Value *New = Pair.second;

      errs() << "  [" << idx++ << "] ";
      if (Old && New)
      {
        // Print the original and new values (first 30 characters, to keep lines short).
        std::string OldStr, NewStr;
        raw_string_ostream OS1(OldStr), OS2(NewStr);
        Old->printAsOperand(OS1);
        New->printAsOperand(OS2);

        // Limit the length.
        if (OldStr.size() > 50)
          OldStr = OldStr.substr(0, 47) + "...";
        if (NewStr.size() > 50)
          NewStr = NewStr.substr(0, 47) + "...";

        errs() << "Old: " << OldStr << "  -->  New: " << NewStr << "\n";
      }
      else
      {
        errs() << "Null entry detected!\n";
      }
    }
    errs() << "=== End of ValueMap ===\n\n";
  }
}

namespace
{
  using FusionU32 = uint32_t;
  using FusionU8 = uint8_t;

  static constexpr int FusionControlRows = 2;
  static constexpr int FusionControlCols = 32;
  static constexpr unsigned FusionSyndromeMask =
      (1u << FusionControlRows) - 1u;

  // Matrix-based control encoding adapted from MatrixObfuscation.cpp.
  // H maps a 32-bit encoded control state to a 2-bit syndrome over GF(2).
  // FusionU8 is only the host-side storage type; only its low 2 bits are used.
  struct FusionControlMatrix
  {
    int rows;
    int cols;
    std::vector<FusionU32> data;

    FusionControlMatrix() : rows(0), cols(0) {}
    FusionControlMatrix(int r, int c) : rows(r), cols(c), data(r, 0)
    {
      if (c > 32)
        report_fatal_error("fusion control matrix has more than 32 columns");
    }

    std::vector<FusionU32> nullspace() const
    {
      if (rows >= cols)
        report_fatal_error("fusion control matrix requires n-r > 0");

      std::vector<FusionU32> mat = data;
      std::vector<int> pivotCols;
      int row = 0;

      for (int col = 0; col < cols && row < rows; ++col)
      {
        int selected = -1;
        for (int i = row; i < rows; ++i)
        {
          if ((mat[i] >> col) & 1U)
          {
            selected = i;
            break;
          }
        }

        if (selected == -1)
          continue;

        std::swap(mat[row], mat[selected]);
        for (int i = row + 1; i < rows; ++i)
          if ((mat[i] >> col) & 1U)
            mat[i] ^= mat[row];

        pivotCols.push_back(col);
        ++row;
      }

      int rank = row;
      for (int i = rank - 1; i >= 0; --i)
      {
        int pivotCol = pivotCols[i];
        for (int j = i - 1; j >= 0; --j)
          if ((mat[j] >> pivotCol) & 1U)
            mat[j] ^= mat[i];
      }

      std::vector<int> freeCols;
      for (int col = 0; col < cols; ++col)
      {
        if (std::find(pivotCols.begin(), pivotCols.end(), col) == pivotCols.end())
          freeCols.push_back(col);
      }

      std::vector<FusionU32> basis(cols - rank, 0);
      for (int fi = 0; fi < static_cast<int>(freeCols.size()); ++fi)
      {
        int freeCol = freeCols[fi];
        FusionU32 vec = (1U << freeCol);
        for (int pi = 0; pi < rank; ++pi)
        {
          int pivotCol = pivotCols[pi];
          if ((mat[pi] >> freeCol) & 1U)
            vec |= (1U << pivotCol);
        }
        basis[fi] = vec;
      }

      return basis;
    }

    FusionU32 particularSolution(FusionU8 syndrome) const
    {
      std::vector<FusionU32> mat = data;
      std::vector<int> rhs(rows);
      std::vector<int> pivotCols;
      int row = 0;

      for (int i = 0; i < rows; ++i)
        rhs[i] = (syndrome >> i) & 1;

      for (int col = 0; col < cols && row < rows; ++col)
      {
        int selected = -1;
        for (int i = row; i < rows; ++i)
        {
          if ((mat[i] >> col) & 1U)
          {
            selected = i;
            break;
          }
        }

        if (selected == -1)
          continue;

        std::swap(mat[row], mat[selected]);
        std::swap(rhs[row], rhs[selected]);

        for (int i = row + 1; i < rows; ++i)
        {
          if ((mat[i] >> col) & 1U)
          {
            mat[i] ^= mat[row];
            rhs[i] ^= rhs[row];
          }
        }

        pivotCols.push_back(col);
        ++row;
      }

      for (int i = row - 1; i >= 0; --i)
      {
        int pivotCol = pivotCols[i];
        for (int j = i - 1; j >= 0; --j)
        {
          if ((mat[j] >> pivotCol) & 1U)
          {
            mat[j] ^= mat[i];
            rhs[j] ^= rhs[i];
          }
        }
      }

      FusionU32 solution = 0;
      for (int i = 0; i < row; ++i)
      {
        int pivotCol = pivotCols[i];
        if (rhs[i])
          solution |= (1U << pivotCol);
      }
      return solution;
    }
  };

  struct MatrixControlConfig
  {
    FusionControlMatrix H;
    std::vector<FusionU32> nullspaceBasis;
    FusionU8 cFunc1 = 0;
    FusionU8 cFunc2 = 0;
    FusionU32 yFunc1 = 0;
    FusionU32 yFunc2 = 0;
    FusionU8 selector = 0;
  };

  static MatrixControlConfig generateMatrixControlConfig()
  {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<FusionU32> dist32(0, ~FusionU32(0));
    std::uniform_int_distribution<unsigned> distSyndrome(0, FusionSyndromeMask);
    std::uniform_int_distribution<unsigned> distSelector(1, FusionSyndromeMask);

    FusionControlMatrix H(FusionControlRows, FusionControlCols);
    bool fullRank = false;
    while (!fullRank)
    {
      for (int i = 0; i < FusionControlRows; ++i)
        H.data[i] = dist32(gen);

      std::vector<FusionU32> mat = H.data;
      int rank = 0;
      for (int col = 0; col < FusionControlCols && rank < FusionControlRows; ++col)
      {
        int selected = -1;
        for (int i = rank; i < FusionControlRows; ++i)
        {
          if ((mat[i] >> col) & 1U)
          {
            selected = i;
            break;
          }
        }

        if (selected == -1)
          continue;

        std::swap(mat[rank], mat[selected]);
        for (int i = rank + 1; i < FusionControlRows; ++i)
          if ((mat[i] >> col) & 1U)
            mat[i] ^= mat[rank];
        ++rank;
      }
      fullRank = (rank == FusionControlRows);
    }

    MatrixControlConfig cfg;
    cfg.H = H;
    cfg.nullspaceBasis = H.nullspace();
    cfg.cFunc1 = static_cast<FusionU8>(distSyndrome(gen));
    do
    {
      cfg.cFunc2 = static_cast<FusionU8>(distSyndrome(gen));
    } while (cfg.cFunc2 == cfg.cFunc1);

    cfg.yFunc1 = H.particularSolution(cfg.cFunc1);
    cfg.yFunc2 = H.particularSolution(cfg.cFunc2);

    // Pick a non-zero 2-bit projection whose parity distinguishes cFunc1/cFunc2.
    do
    {
      cfg.selector = static_cast<FusionU8>(distSelector(gen));
    } while (((__builtin_popcount(static_cast<unsigned>(cfg.selector & cfg.cFunc1)) & 1) ==
              (__builtin_popcount(static_cast<unsigned>(cfg.selector & cfg.cFunc2)) & 1)));

    return cfg;
  }

  static FusionU32 encodeMatrixControlState(const MatrixControlConfig &cfg, bool isFunc2)
  {
    FusionU32 state = isFunc2 ? cfg.yFunc2 : cfg.yFunc1;

    std::random_device rd;
    std::mt19937 gen(rd());
    FusionU32 randomCoefficients = static_cast<FusionU32>(gen());

    for (size_t i = 0; i < cfg.nullspaceBasis.size(); ++i)
    {
      if ((randomCoefficients >> i) & 1U)
        state ^= cfg.nullspaceBasis[i];
    }

    return state;
  }

  struct FunctionFusionPass : public ModulePass
  {
    static char ID;
    FunctionFusionPass() : ModulePass(ID) {}

    // Number of trampolines created in this TU to preserve external symbols
    // and address-taken references (printed when FUSION_COVERAGE_STATS=1).
    unsigned TrampolinesKept = 0;

    // Per-pair stats for FUSION_COVERAGE_DETAIL=1: shared stack-slot pairs and per-side trampoline flags.
    unsigned SharedAllocaPairs = 0;
    unsigned PairTrampA = 0;
    unsigned PairTrampB = 0;

    // Parameter matching information.
    struct ParamMatchInfo
    {
      Value *mergedParam;          // the fused parameter
      Instruction::CastOps castOp; // required cast operation
      Type *originalType;          // original type

      // Default constructor.
      ParamMatchInfo() : mergedParam(nullptr), castOp(Instruction::BitCast), originalType(nullptr) {}

      ParamMatchInfo(Value *param, Instruction::CastOps op, Type *type)
          : mergedParam(param), castOp(op), originalType(type) {}
    };

    // Return-type unification information.
    struct ReturnUnificationInfo
    {
      Type *unifiedType;
      bool needsExtraction;
      int extractionIndex; // for struct types, which field to extract
    };

    // Function fusion information.
    struct FusionInfo
    {
      Function *fusedFunc;
      std::map<Argument *, ParamMatchInfo> func1ParamMap;
      std::map<Argument *, ParamMatchInfo> func2ParamMap;
      Argument *ctrlParam;
      MatrixControlConfig matrixControl;
      ReturnUnificationInfo retUnificationInfo;
    };

    static uint64_t stableHash(StringRef S)
    {
      uint64_t H = 1469598103934665603ULL;
      for (char C : S)
      {
        H ^= static_cast<unsigned char>(C);
        H *= 1099511628211ULL;
      }
      return H;
    }

    static bool isEligibleForAutoPairing(Function &F)
    {
      if (F.isDeclaration() || F.isIntrinsic())
        return false;

      // Variadic functions participate when isVarArgFusable holds;
      // otherwise they are conservatively excluded.
      if (!isVarArgFusable(F))
        return false;

      if (isExcludedByName(F))
        return false;

      if (isExcludedTU(*F.getParent()))
        return false;

      // Never recursively fuse a fused implementation if the pass is
      // accidentally scheduled more than once.
      // FUSION_REFUSE=1 (cascade N-way evaluation): allow re-fusing fused
      // functions so a second pass run fuses 2 bodies into 4, then 8, ...
      if (F.hasFnAttribute("func-fusion-generated") && !FusionRefuseFused)
        return false;

      // Oversized interpreter-style loops (e.g. luaV_execute,
      // sqlite3VdbeExec) are not robust to body cloning; keep them intact.
      if (F.getInstructionCount() > FusionMaxFuncInstructions)
        return false;

      return true;
    }

    static std::vector<std::pair<Function *, Function *>>
    createRandomPairs(Module &M, uint64_t Seed, std::vector<Function *> &Unused)
    {
      std::vector<Function *> Functions;
      for (Function &F : M)
        if (isEligibleForAutoPairing(F))
          Functions.push_back(&F);

      std::mt19937_64 RNG(Seed);
      std::shuffle(Functions.begin(), Functions.end(), RNG);

      size_t PairCount = Functions.size() / 2;
      if (FusionMaxPairs != 0)
        PairCount = std::min(PairCount, static_cast<size_t>(FusionMaxPairs));

      std::vector<std::pair<Function *, Function *>> Pairs;
      size_t Used = PairCount * 2;
      for (size_t I = 0; I < Used; I += 2)
        Pairs.emplace_back(Functions[I], Functions[I + 1]);

      for (size_t I = Used; I < Functions.size(); ++I)
        Unused.push_back(Functions[I]);

      return Pairs;
    }

    // Return-unification category, matching unifyReturnTypes() order.
    static const char *retCategory(Function *A, Function *B)
    {
      Type *TA = A->getReturnType();
      Type *TB = B->getReturnType();
      if (TA == TB)
        return "same";
      if (TA->isVoidTy() || TB->isVoidTy())
        return "void_one";
      if (TA->isIntegerTy() && TB->isIntegerTy())
        return "int";
      if (TA->isPointerTy() && TB->isPointerTy())
        return "ptr";
      if (TA->isFloatingPointTy() && TB->isFloatingPointTy())
        return "fp";
      return "struct";
    }

    bool fuseOnePair(Module &M, Function *func1, Function *func2)
    {
      if (!func1 || !func2 || func1 == func2)
        return false;
      if (func1->getParent() != &M || func2->getParent() != &M)
        return false;

      // Defensive check: variadic functions must be local and directly called only;
      // otherwise a trampoline that cannot forward "..." would eventually be needed.
      if (!isVarArgFusable(*func1) || !isVarArgFusable(*func2))
      {
        errs() << "[func-fusion] skip non-fusable vararg function in pair: "
               << func1->getName() << " <-> " << func2->getName() << "\n";
        return false;
      }

      errs() << "[func-fusion] pair: " << func1->getName()
             << " <-> " << func2->getName() << "\n";

      // FUSION_COVERAGE_DETAIL=1: snapshot parameters/locals/indirect refs of both
      // functions before fusion and report the pair's reductions after.
      std::string NameA = func1->getName().str();
      std::string NameB = func2->getName().str();
      unsigned AArgs = func1->arg_size(), BArgs = func2->arg_size();
      unsigned ALocals = countStaticLocals(*func1);
      unsigned BLocals = countStaticLocals(*func2);
      unsigned AIndirect = countIndirectUsers(*func1);
      unsigned BIndirect = countIndirectUsers(*func2);
      unsigned AVararg = func1->isVarArg() ? 1 : 0;
      unsigned BVararg = func2->isVarArg() ? 1 : 0;
      // Return-type unification category (same as unifyReturnTypes order)
      const char *RetCat = retCategory(func1, func2);
      SharedAllocaPairs = 0;
      PairTrampA = 0;
      PairTrampB = 0;
      auto EmitPair = [&](bool Ok, unsigned FusedArgs, unsigned FusedLocals)
      {
        if (!FusionCoverageDetail)
          return;
        errs() << "[func-fusion-pair] module=" << M.getModuleIdentifier()
               << " ok=" << (Ok ? 1 : 0)
               << " a=" << NameA << " a_args=" << AArgs
               << " a_locals=" << ALocals << " a_indirect=" << AIndirect
               << " a_vararg=" << AVararg << " a_tramp=" << PairTrampA
               << " b=" << NameB << " b_args=" << BArgs
               << " b_locals=" << BLocals << " b_indirect=" << BIndirect
               << " b_vararg=" << BVararg << " b_tramp=" << PairTrampB
               << " fused_args=" << FusedArgs
               << " fused_locals=" << FusedLocals
               << " shared=" << SharedAllocaPairs
               << " ret=" << RetCat
               << " ctrl=1\n";
      };

      FusionInfo fusionInfo = fuseParameters(M, func1, func2);
      if (!fusionInfo.fusedFunc)
      {
        errs() << "[func-fusion] parameter fusion failed\n";
        EmitPair(false, 0, 0);
        return false;
      }

      if (!createFusedFunctionBody(M, fusionInfo, func1, func2))
      {
        errs() << "[func-fusion] body creation failed\n";
        fusionInfo.fusedFunc->eraseFromParent();
        EmitPair(false, 0, 0);
        return false;
      }

      updateCallSites(M, fusionInfo, func1, func2);
      finalizeOriginalFunctions(fusionInfo, func1, func2);

      unsigned FusedArgs = fusionInfo.fusedFunc->arg_size() - 1; // exclude ctrl_state
      unsigned FusedLocals = countStaticLocals(*fusionInfo.fusedFunc);
      EmitPair(true, FusedArgs, FusedLocals);
      return true;
    }

    // LLVM 14 loads pass plugins only after opt has parsed its command line, so the
    // plugin's cl::opts never see command-line values; following the Khaos port
    // (KH_FIS_INLINE / KH_FUS_SEP), experiment knobs are read from environment variables.
    static void applyEnvOverrides()
    {
      if (const char *E = std::getenv("FUSION_SEED"))
        FusionRandomSeed = strtoull(E, nullptr, 0);
      if (const char *E = std::getenv("FUSION_MAX_PAIRS"))
        FusionMaxPairs = static_cast<unsigned>(strtoul(E, nullptr, 0));
      if (const char *E = std::getenv("FUSION_CROSS_FAKE_EDGES"))
        FusionCrossFakeEdges = static_cast<unsigned>(strtoul(E, nullptr, 0));
      if (const char *E = std::getenv("FUSION_CROSS_FAKE_EDGE_PERCENT"))
        FusionCrossFakeEdgePercent = static_cast<unsigned>(strtoul(E, nullptr, 0));
      if (const char *E = std::getenv("FUSION_CROSS_FAKE_EDGE_MAX"))
        FusionCrossFakeEdgeMax = static_cast<unsigned>(strtoul(E, nullptr, 0));
      if (const char *E = std::getenv("FUSION_MAX_FUNC_INSTRUCTIONS"))
        FusionMaxFuncInstructions = static_cast<unsigned>(strtoul(E, nullptr, 0));
      if (const char *E = std::getenv("FUSION_SHARE_LOCALS"))
        ShareCompatibleLocals = (std::string(E) == "1" || std::string(E) == "true");
      if (const char *E = std::getenv("FUSION_DISABLE_CROSS_EDGES"))
        FusionDisableCrossEdges = (std::string(E) == "1" || std::string(E) == "true");
      if (const char *E = std::getenv("FUSION_SHARE_PARAMS"))
        ShareCompatibleParams = (std::string(E) == "1" || std::string(E) == "true");
      if (const char *E = std::getenv("FUSION_REFUSE"))
        FusionRefuseFused = (std::string(E) == "1" || std::string(E) == "true");
      if (const char *E = std::getenv("FUSION_NO_OPTNONE"))
        FusionNoOptnone = (std::string(E) == "1" || std::string(E) == "true");
      if (const char *E = std::getenv("FUSION_COVERAGE_STATS"))
        FusionCoverageStats = (std::string(E) == "1" || std::string(E) == "true");
      if (const char *E = std::getenv("FUSION_EXCLUDE"))
        FusionExcludeNames = std::string(E);
      if (const char *E = std::getenv("FUSION_EXCLUDE_TUS"))
        FusionExcludeTUs = std::string(E);
      if (const char *E = std::getenv("FUSION_ALLOW_VARARG"))
        FusionAllowVarArg = (std::string(E) == "1" || std::string(E) == "true");
      if (const char *E = std::getenv("FUSION_COVERAGE_DETAIL"))
        FusionCoverageDetail = (std::string(E) == "1" || std::string(E) == "true");
    }

    // Variadic-fusion criteria; a variadic function participates only if:
    //   1. FUSION_ALLOW_VARARG=1 (default);
    //   2. local linkage (a non-local function must keep an externally callable
    //      symbol, and a trampoline cannot forward "...");
    //   3. every use is a direct call (CallInst/InvokeInst whose callee is F itself)
    //      -- address escapes / function-pointer calls would also need a trampoline.
    enum VarArgStatus
    {
      VA_NotVarArg,
      VA_OK,
      VA_Disabled,
      VA_NonLocal,
      VA_Escaped
    };

    static VarArgStatus varArgStatus(Function &F)
    {
      if (!F.isVarArg())
        return VA_NotVarArg;
      if (!FusionAllowVarArg)
        return VA_Disabled;
      if (!F.hasLocalLinkage())
        return VA_NonLocal;
      for (User *U : F.users())
      {
        CallBase *CB = dyn_cast<CallBase>(U);
        if (!CB || CB->getCalledFunction() != &F)
          return VA_Escaped;
        if (!isa<CallInst>(CB) && !isa<InvokeInst>(CB))
          return VA_Escaped;
      }
      return VA_OK;
    }

    static bool isVarArgFusable(Function &F)
    {
      VarArgStatus S = varArgStatus(F);
      return S == VA_NotVarArg || S == VA_OK;
    }

    // Number of non-direct-call users (function pointers / address escapes / indirect refs).
    static unsigned countIndirectUsers(Function &F)
    {
      unsigned N = 0;
      for (User *U : F.users())
      {
        CallBase *CB = dyn_cast<CallBase>(U);
        if (!CB || CB->getCalledFunction() != &F)
          ++N;
      }
      return N;
    }

    // Count of static local variables (allocas), excluding reg2mem spill slots and shared stack slots.
    //
    // Note: AllocaInst::isStaticAlloca() must not be used here: it only accepts
    // allocas in the current function's entry block, while the cloned locals sit
    // in the cloned entry block (not the fused function's entry) and would be
    // missed. Instead use "constant array size + sized type", i.e. statically sized locals; VLA/dynamic allocas are not counted.
    static unsigned countStaticLocals(Function &F)
    {
      unsigned N = 0;
      for (BasicBlock &BB : F)
        for (Instruction &I : BB)
          if (AllocaInst *AI = dyn_cast<AllocaInst>(&I))
          {
            if (!AI->getAllocatedType()->isSized())
              continue;
            if (!isa<ConstantInt>(AI->getArraySize()))
              continue; // VLA / dynamic alloca
            StringRef Name = AI->getName();
            if (Name.startswith("fusion.shared") || Name.contains(".reg2mem"))
              continue;
            ++N;
          }
      return N;
    }

    // FUSION_EXCLUDE_TUS="a.c;b.c": exclude whole TUs by module (source file).
    // Conservative exclusion: pointer-chasing/recursive code in some subsystems
    // (e.g. lua's GC lgc.c) breaks heap structures when fused; experiments exclude such TUs and quantify the coverage loss.
    static bool isExcludedTU(const Module &M)
    {
      if (FusionExcludeTUs.empty())
        return false;
      std::string ID = M.getModuleIdentifier();
      std::string Base = ID.substr(ID.find_last_of("/\\") + 1);
      size_t pos = 0;
      while (pos < FusionExcludeTUs.size())
      {
        size_t semi = FusionExcludeTUs.find(';', pos);
        if (semi == std::string::npos)
          semi = FusionExcludeTUs.size();
        if (FusionExcludeTUs.substr(pos, semi - pos) == Base)
          return true;
        pos = semi + 1;
      }
      return false;
    }

    // FUSION_EXCLUDE="a;b;c": exclude functions by name (conservative exclusion;
    // one of the coverage-loss mechanisms quantified for the reviewers).
    static bool isExcludedByName(const Function &F)
    {
      if (FusionExcludeNames.empty())
        return false;
      std::string N = F.getName().str();
      size_t pos = 0;
      while (pos < FusionExcludeNames.size())
      {
        size_t semi = FusionExcludeNames.find(';', pos);
        if (semi == std::string::npos)
          semi = FusionExcludeNames.size();
        if (FusionExcludeNames.substr(pos, semi - pos) == N)
          return true;
        pos = semi + 1;
      }
      return false;
    }

    bool runOnModule(Module &M) override
    {
      applyEnvOverrides();
      TrampolinesKept = 0;

      // ---- FUSION_COVERAGE_STATS=1: count exclusion reasons / escaped pointers / indirect calls before fusion ----
      unsigned StatTotal = 0, StatExclDecl = 0, StatExclVararg = 0,
               StatVarArgAllowed = 0,
               StatExclSize = 0, StatExclRefused = 0, StatEscaped = 0,
               StatIndirectCalls = 0;
      uint64_t StatInstrTotal = 0, StatInstrExcluded = 0;
      std::string StatExclSizeNames, StatEscapedNames;
      if (FusionCoverageStats)
      {
        for (Function &F : M)
        {
          ++StatTotal;
          StatInstrTotal += F.getInstructionCount();

          if (F.isDeclaration() || F.isIntrinsic())
          {
            ++StatExclDecl;
            continue;
          }

          bool Excluded = false;
          if (F.isVarArg())
          {
            // Only non-fusable variadic functions count as excl_vararg.
            if (isVarArgFusable(F))
              ++StatVarArgAllowed;
            else
            {
              ++StatExclVararg;
              Excluded = true;
            }
          }
          if (F.hasFnAttribute("func-fusion-generated") && !FusionRefuseFused)
          {
            ++StatExclRefused;
            Excluded = true;
          }
          if (F.getInstructionCount() > FusionMaxFuncInstructions)
          {
            ++StatExclSize;
            if (!StatExclSizeNames.empty())
              StatExclSizeNames += ";";
            StatExclSizeNames += F.getName().str() + ":" +
                                 std::to_string(F.getInstructionCount());
            Excluded = true;
          }
          if (Excluded)
          {
            StatInstrExcluded += F.getInstructionCount();
            continue;
          }

          // address-taken / escaped: referenced by users other than direct calls
          // (function-pointer tables like luaL_Reg, GlobalAlias, ConstantExpr bitcasts, etc.).
          for (User *U : F.users())
          {
            if (CallBase *CB = dyn_cast<CallBase>(U))
              if (CB->getCalledFunction() == &F)
                continue;
            ++StatEscaped;
            if (!StatEscapedNames.empty())
              StatEscapedNames += ";";
            StatEscapedNames += F.getName().str();
            break;
          }
        }
        for (Function &F : M)
          for (BasicBlock &BB : F)
            for (Instruction &I : BB)
              if (CallBase *CB = dyn_cast<CallBase>(&I))
                if (CB->getCalledFunction() == nullptr)
                  ++StatIndirectCalls;
      }

      // ---- FUSION_COVERAGE_DETAIL=1: per-function coverage status (the part decidable before fusion) ----
      if (FusionCoverageDetail)
      {
        for (Function &F : M)
        {
          std::string Status, Reason;
          if (F.isDeclaration() || F.isIntrinsic())
          {
            Status = "decl";
            Reason = "declaration_or_intrinsic";
          }
          else
          {
            VarArgStatus VS = varArgStatus(F);
            if (VS == VA_Disabled)
            {
              Status = "vararg_excl";
              Reason = "vararg_disabled";
            }
            else if (VS == VA_NonLocal)
            {
              Status = "vararg_excl";
              Reason = "vararg_nonlocal";
            }
            else if (VS == VA_Escaped)
            {
              Status = "vararg_excl";
              Reason = "vararg_escaped";
            }
            else if (isExcludedByName(F))
            {
              Status = "excluded_name";
              Reason = "excluded_name";
            }
            else if (isExcludedTU(*F.getParent()))
            {
              Status = "excluded_tu";
              Reason = "excluded_tu";
            }
            else if (F.hasFnAttribute("func-fusion-generated") &&
                     !FusionRefuseFused)
            {
              Status = "already_fused";
              Reason = "func_fusion_generated";
            }
            else if (F.getInstructionCount() > FusionMaxFuncInstructions)
            {
              Status = "oversized";
              Reason = "instruction_count";
            }
            else
              continue; // eligible: final status comes from pair/unused lines
          }
          errs() << "[func-fusion-cov] module=" << M.getModuleIdentifier()
                 << " fn=" << F.getName()
                 << " instr=" << F.getInstructionCount()
                 << " status=" << Status
                 << " reason=" << Reason
                 << " indirect_users=" << countIndirectUsers(F)
                 << "\n";
        }
      }

      std::vector<Function *> Unused;

      // batch_arg_share_stats.cpp uses: global seed XOR stable file hash.
      // Under clang, ModuleIdentifier is the stable per-translation-unit key.
      uint64_t ModuleSeed = FusionRandomSeed ^ stableHash(M.getModuleIdentifier());
      auto Pairs = createRandomPairs(M, ModuleSeed, Unused);

      // Functions that passed the filter but were left over by random pairing (odd count): not fused.
      if (FusionCoverageDetail)
        for (Function *F : Unused)
          errs() << "[func-fusion-cov] module=" << M.getModuleIdentifier()
                 << " fn=" << F->getName()
                 << " instr=" << F->getInstructionCount()
                 << " status=unused reason=odd_pairing"
                 << " indirect_users=" << countIndirectUsers(*F) << "\n";

      uint64_t FusedInstr = 0;
      for (const auto &P : Pairs)
      {
        FusedInstr += P.first->getInstructionCount();
        FusedInstr += P.second->getInstructionCount();
      }

      errs() << "[func-fusion] automatic pairing: eligible="
             << (Pairs.size() * 2 + Unused.size())
             << ", pairs=" << Pairs.size()
             << ", unused=" << Unused.size()
             << ", seed=" << ModuleSeed << "\n";

      bool Changed = false;
      for (const auto &P : Pairs)
        Changed |= fuseOnePair(M, P.first, P.second);

      if (FusionCoverageStats)
      {
        errs() << "[func-fusion-stats] module=" << M.getModuleIdentifier()
               << " total=" << StatTotal
               << " excl_decl=" << StatExclDecl
               << " excl_vararg=" << StatExclVararg
               << " vararg_allowed=" << StatVarArgAllowed
               << " excl_size=" << StatExclSize
               << " excl_refused=" << StatExclRefused
               << " escaped=" << StatEscaped
               << " indirect_calls=" << StatIndirectCalls
               << " eligible=" << (Pairs.size() * 2 + Unused.size())
               << " pairs=" << Pairs.size()
               << " trampolines=" << TrampolinesKept
               << " instr_total=" << StatInstrTotal
               << " instr_excluded=" << StatInstrExcluded
               << " instr_fused=" << FusedInstr
               << " excl_size_names=[" << StatExclSizeNames << "]"
               << " escaped_names=[" << StatEscapedNames << "]"
               << "\n";
      }

      return Changed;
    }

    void cleanupFunctionAttributes(Function *F)
    {
      // Remove potentially incompatible attributes.
      // LLVM 12's GlobalValue::removeAttributes(Index, AttrBuilder) was removed
      // in LLVM 14; use AttributeMask + removeAttributesAtIndex instead.
      AttributeMask retAttrs;
      retAttrs.addAttribute(Attribute::ZExt);
      retAttrs.addAttribute(Attribute::SExt);
      F->setAttributes(F->getAttributes().removeAttributesAtIndex(
          F->getContext(), AttributeList::ReturnIndex, retAttrs));

      AttributeMask fnAttrs;
      fnAttrs.addAttribute(Attribute::NoUnwind);
      fnAttrs.addAttribute(Attribute::ReadNone);
      fnAttrs.addAttribute(Attribute::ReadOnly);
      F->setAttributes(F->getAttributes().removeAttributesAtIndex(
          F->getContext(), AttributeList::FunctionIndex, fnAttrs));

      // For complex return types, make sure no return attributes remain.
      if (F->getReturnType()->isStructTy())
      {
        F->setAttributes(F->getAttributes().removeAttributesAtIndex(
            F->getContext(), AttributeList::ReturnIndex,
            AttributeFuncs::typeIncompatible(F->getReturnType())));
      }
    }

    // Determine the unified return type.
    ReturnUnificationInfo unifyReturnTypes(Type *retType1, Type *retType2, LLVMContext &context)
    {
      ReturnUnificationInfo info;

      // 1. Same type.
      if (retType1 == retType2)
      {
        info.unifiedType = retType1;
        info.needsExtraction = false;
        return info;
      }

      // 2. One side void, the other non-void.
      if (retType1->isVoidTy())
      {
        info.unifiedType = retType2;
        info.needsExtraction = false;
        return info;
      }
      if (retType2->isVoidTy())
      {
        info.unifiedType = retType1;
        info.needsExtraction = false;
        return info;
      }

      // 3. Integer types.
      if (retType1->isIntegerTy() && retType2->isIntegerTy())
      {
        IntegerType *int1 = cast<IntegerType>(retType1);
        IntegerType *int2 = cast<IntegerType>(retType2);

        // Pick the wider integer type.
        if (int1->getBitWidth() >= int2->getBitWidth())
        {
          info.unifiedType = retType1;
        }
        else
        {
          info.unifiedType = retType2;
        }
        info.needsExtraction = false;
        return info;
      }

      // 4. Pointer types - use the first function's type.
      if (retType1->isPointerTy() && retType2->isPointerTy())
      {
        info.unifiedType = retType1;
        info.needsExtraction = false;
        return info;
      }

      // 5. Floating-point types.
      if (retType1->isFloatingPointTy() && retType2->isFloatingPointTy())
      {
        // Pick the higher-precision type.
        if (retType1->isDoubleTy() || retType2->isDoubleTy())
        {
          info.unifiedType = Type::getDoubleTy(context);
        }
        else
        {
          info.unifiedType = Type::getFloatTy(context);
        }
        info.needsExtraction = false;
        return info;
      }

      // 6. Otherwise - wrap in a struct.
      info.unifiedType = StructType::get(context, {retType1, retType2});
      info.needsExtraction = true;

      // 3. For complex types (e.g. {i8*, i1}), use the struct type directly;
      // do not attempt to convert to another type.
      // std::vector<Type*> elementTypes;
      // if (!retType1->isVoidTy()) elementTypes.push_back(retType1);
      // if (!retType2->isVoidTy()) elementTypes.push_back(retType2);

      // if (elementTypes.size() == 1) {
      //     info.unifiedType = elementTypes[0];
      //     info.needsExtraction = false;
      //     info.extractionIndex = 0;
      // } else {
      //     info.unifiedType = StructType::get(context, elementTypes);
      //     info.needsExtraction = true;
      //     info.extractionIndex = 0; // adjust per the actual layout
      // }

      return info;
    }

    FusionInfo fuseParameters(Module &M, Function *func1, Function *func2)
    {
      FusionInfo info;
      info.fusedFunc = nullptr;
      info.ctrlParam = nullptr;
      info.matrixControl = generateMatrixControlConfig();

      // Twine fusedName = Twine(func1->getName()) + Twine("_") + Twine(func2->getName())+Twine("_fused");

      StringRef func1_name = func1->getName();
      StringRef func2_name = func2->getName();
      std::string fusion_func_name = func1_name.str() + "_vs_" + func2_name.str() + "_fusion";

      // Determine the return-type unification plan.
      info.retUnificationInfo = unifyReturnTypes(
          func1->getReturnType(), func2->getReturnType(), M.getContext());

      // Build the fused function type.
      std::vector<Type *> paramTypes;
      std::map<Argument *, ParamMatchInfo> func1Map;
      std::map<Argument *, ParamMatchInfo> func2Map;
      std::map<Argument *, char> func1Map_index;
      std::map<Argument *, char> func2Map_index;
      unsigned char common_index = 0;
      unsigned char func1_uncommon_index = 0;
      unsigned char func2_uncommon_index = 0;

      // Fix: initialize the parameter lists correctly.
      std::vector<Argument *> func1Params;
      for (auto &arg : func1->args())
      {
        func1Params.push_back(&arg);
      }

      std::vector<Argument *> func2Params;
      for (auto &arg : func2->args())
      {
        func2Params.push_back(&arg);
      }

      // v3.1: parameter sharing as a min-cost maximum-cardinality bipartite
      // matching (paper Algorithm 1). Rows = func1 parameters, columns =
      // func2 parameters; cost classes exact 0 < integer width 2 <
      // floating-point precision 4 < pointer bitcast 5 < pointer-integer 8.
      // Incompatible pairs cost MATCH_INCOMPAT and dummy assignments cost
      // MATCH_PENALTY, so the optimal assignment takes the maximum number of
      // shareable pairs and, among those, the cheapest ones.
      if (ShareCompatibleParams)
      {
        size_t M1 = func1Params.size();
        size_t M2 = func2Params.size();
        size_t N = std::max(M1, M2);
        std::vector<std::vector<long long>> Cost(
            N, std::vector<long long>(N, MATCH_PENALTY));
        for (size_t i = 0; i < M1; ++i)
          for (size_t j = 0; j < M2; ++j)
            Cost[i][j] = paramMatchCost(func1Params[i]->getType(),
                                        func2Params[j]->getType());
        std::vector<int> Assign = hungarian(Cost);

        std::set<Argument *> Matched1, Matched2;
        for (size_t i = 0; i < M1; ++i)
        {
          int j = Assign[i + 1] - 1; // columns are 1-based; j < 0 = dummy
          if (j < 0 || static_cast<size_t>(j) >= M2)
            continue;
          if (Cost[i][j] >= MATCH_PENALTY)
            continue; // dummy / incompatible assignment

          Type *T1 = func1Params[i]->getType();
          Type *T2 = func2Params[j]->getType();
          Type *SharedType = T1;
          Instruction::CastOps CastOp1 = Instruction::BitCast;
          Instruction::CastOps CastOp2 = Instruction::BitCast;
          if (T1 == T2)
          {
            SharedType = T1; // cost 0: no conversion
          }
          else if (T1->isIntegerTy() && T2->isIntegerTy())
          {
            // Wider integer is the shared type; the narrower side is
            // extended at the call site and truncated back in the body.
            SharedType = T1->getIntegerBitWidth() > T2->getIntegerBitWidth()
                             ? T1
                             : T2;
            CastOp1 = (T1 == SharedType) ? Instruction::BitCast
                                         : Instruction::ZExt;
            CastOp2 = (T2 == SharedType) ? Instruction::BitCast
                                         : Instruction::ZExt;
          }
          else if ((T1->isFloatTy() || T1->isDoubleTy()) &&
                   (T2->isFloatTy() || T2->isDoubleTy()))
          {
            SharedType = (T1->isDoubleTy() || T2->isDoubleTy())
                             ? Type::getDoubleTy(T1->getContext())
                             : Type::getFloatTy(T1->getContext());
            CastOp1 = (T1 == SharedType) ? Instruction::BitCast
                                         : Instruction::FPExt;
            CastOp2 = (T2 == SharedType) ? Instruction::BitCast
                                         : Instruction::FPExt;
          }
          else if (T1->isPointerTy() && T2->isIntegerTy())
          {
            // Pointer-integer pair: the pointer type is the shared
            // representation. The integer side is converted with inttoptr
            // at the call site and ptrtoint back inside the body.
            SharedType = T1;
            CastOp1 = Instruction::BitCast;
            CastOp2 = Instruction::IntToPtr;
          }
          else if (T1->isIntegerTy() && T2->isPointerTy())
          {
            SharedType = T2;
            CastOp1 = Instruction::IntToPtr;
            CastOp2 = Instruction::BitCast;
          }
          else
          {
            // Pointer pair: use func2's pointer type as the shared type.
            SharedType = T2;
          }

          paramTypes.push_back(SharedType);
          func1Map.emplace(func1Params[i], ParamMatchInfo(nullptr, CastOp1, T1));
          func2Map.emplace(func2Params[j], ParamMatchInfo(nullptr, CastOp2, T2));
          func1Map_index.emplace(func1Params[i],
                                 static_cast<char>(paramTypes.size() - 1));
          func2Map_index.emplace(func2Params[j],
                                 static_cast<char>(paramTypes.size() - 1));
          Matched1.insert(func1Params[i]);
          Matched2.insert(func2Params[j]);
        }

        // Remaining (unmatched) parameters keep their own slots.
        std::vector<Argument *> Remaining1, Remaining2;
        for (Argument *A : func1Params)
          if (!Matched1.count(A))
            Remaining1.push_back(A);
        for (Argument *A : func2Params)
          if (!Matched2.count(A))
            Remaining2.push_back(A);
        addRemainingParams(Remaining1, Remaining2, paramTypes, func1Map,
                           func2Map, func1Map_index, func2Map_index);
      }
      else
      {
        // Parameter sharing disabled (data-sharing experiments, U/L variants):
        // every parameter keeps its own slot in the fused signature.
        addRemainingParams(func1Params, func2Params, paramTypes, func1Map,
                           func2Map, func1Map_index, func2Map_index);
      }

      // Add the matrix-encoded control parameter: no easily recognizable i1 true/false.
      paramTypes.push_back(Type::getInt32Ty(M.getContext()));

      // Create the fused function.
      // If either original is variadic, the fused function must be variadic too
      // -- the cloned bodies' llvm.va_start / va_arg need the varargs frame.
      bool fusedIsVarArg = func1->isVarArg() || func2->isVarArg();
      FunctionType *fusedFuncType = FunctionType::get(
          info.retUnificationInfo.unifiedType, paramTypes, fusedIsVarArg);

      // The fused function is an implementation detail; it must not expose a new
      // library ABI symbol. Original func1/func2 (if non-local) are kept as wrappers.
      info.fusedFunc = Function::Create(
          fusedFuncType, GlobalValue::InternalLinkage, fusion_func_name, &M);

      // Prevent later ordinary optimization from re-folding the matrix dispatch into explicit boolean control flow.
      info.fusedFunc->addFnAttr(Attribute::NoInline);
      // FUSION_NO_OPTNONE=1: keep the body optimizable, to evaluate whether
      // opt -O2/-O3 can break the dispatcher (re-optimization attack experiment); the default keeps optnone.
      if (!FusionNoOptnone)
        info.fusedFunc->addFnAttr(Attribute::OptimizeNone);
      info.fusedFunc->addFnAttr("func-fusion-generated");

      // Name the parameters.
      unsigned idx = 0;
      for (auto &arg : info.fusedFunc->args())
      {
        if (idx < paramTypes.size() - 1)
        {
          arg.setName("param_" + std::to_string(idx));
        }
        else
        {
          arg.setName("ctrl_state");
          info.ctrlParam = &arg;
        }
        idx++;
      }

      // Refresh the parameter pointers in the mapping info.
      updateParamMappings(info.fusedFunc, func1Map, func2Map, func1Map_index, func2Map_index);

      info.func1ParamMap = func1Map;
      info.func2ParamMap = func2Map;

      return info;
    }

    void addRemainingParams(
        std::vector<Argument *> &func1Params,
        std::vector<Argument *> &func2Params,
        std::vector<Type *> &paramTypes,
        std::map<Argument *, ParamMatchInfo> &func1Map,
        std::map<Argument *, ParamMatchInfo> &func2Map,
        std::map<Argument *, char> &func1Map_index,
        std::map<Argument *, char> &func2Map_index)
    {
      // Add func1's remaining parameters.
      for (auto arg : func1Params)
      {
        paramTypes.push_back(arg->getType());
        func1Map.emplace(arg, ParamMatchInfo(nullptr, Instruction::BitCast, arg->getType()));
        func1Map_index.emplace(arg, paramTypes.size() - 1);
      }

      // Add func2's remaining parameters.
      for (auto arg : func2Params)
      {
        paramTypes.push_back(arg->getType());
        func2Map.emplace(arg, ParamMatchInfo(nullptr, Instruction::BitCast, arg->getType()));
        func2Map_index.emplace(arg, paramTypes.size() - 1);
      }
    }

    void updateParamMappings(
        Function *fusedFunc,
        std::map<Argument *, ParamMatchInfo> &func1Map,
        std::map<Argument *, ParamMatchInfo> &func2Map,
        std::map<Argument *, char> &func1Map_index,
        std::map<Argument *, char> &func2Map_index)
    {

      // Build a temporary list of the fused function's parameters in order (excluding the control parameter).
      std::vector<Argument *> fusedParams;
      unsigned idx = 0;
      for (auto &arg : fusedFunc->args())
      {
        if (idx >= fusedFunc->arg_size() - 1)
          break; // skip the control parameter
        fusedParams.push_back(&arg);
        idx++;
      }

      // Assign fused parameters to the entries of func1Map.
      unsigned fusedIdx = 0;
      for (auto &pair : func1Map)
      {
        if (pair.second.mergedParam == nullptr && fusedIdx < fusedParams.size())
        {

          pair.second.mergedParam = fusedParams[func1Map_index[pair.first]];
          fusedIdx++;
        }
      }

      // Assign fused parameters to the entries of func2Map.
      fusedIdx = 0;
      for (auto &pair : func2Map)
      {
        if (pair.second.mergedParam == nullptr && fusedIdx < fusedParams.size())
        {
          pair.second.mergedParam = fusedParams[func2Map_index[pair.first]];
          fusedIdx++;
        }
        // else if (pair.second.mergedParam == nullptr && fusedIdx < common_index + func2_uncommon_index)
        // {
        //   pair.second.mergedParam = fusedParams[func2Map_index[pair.first]];
        //   fusedIdx++;
        // }
      }

      // Check that every parameter was assigned.
      for (auto &pair : func1Map)
      {
        if (pair.second.mergedParam == nullptr)
        {
          errs() << "warning: func1 parameter not correctly mapped to a fused parameter\n";
        }
        // errs() << *pair.first << "\n";
        // errs() << *pair.second.mergedParam << "\n";
      }

      for (auto &pair : func2Map)
      {
        if (pair.second.mergedParam == nullptr)
        {
          errs() << "warning: func2 parameter not correctly mapped to a fused parameter\n";
        }

        // errs() << *pair.first << "\n";
        // errs() << *pair.second.mergedParam << "\n";
      }
    }

    void updateParamMappings_old(
        Function *fusedFunc,
        std::map<Argument *, ParamMatchInfo> &func1Map,
        std::map<Argument *, ParamMatchInfo> &func2Map)
    {

      // Refresh the parameter pointers in the mappings.
      unsigned idx = 0;
      for (auto &arg : fusedFunc->args())
      {
        if (idx >= fusedFunc->arg_size() - 1)
          break; // skip the control parameter

        // Refresh func1Map.
        for (auto &pair : func1Map)
        {
          if (pair.second.mergedParam == nullptr)
          {
            pair.second.mergedParam = &arg;
            break;
          }
        }

        // Refresh func2Map.
        for (auto &pair : func2Map)
        {
          if (pair.second.mergedParam == nullptr)
          {
            pair.second.mergedParam = &arg;
            break;
          }
        }

        idx++;
      }
    }

    // Stack slots may be reused between func1/func2 only because the two fused
    // branches execute mutually exclusively. Only static allocas in entry blocks
    //   * dynamic/VLA allocas have more complex execution counts and stack-restore semantics -- not shared;
    //   * inalloca/swifterror have special ABI semantics -- not shared;
    //   * both allocas must live in the same alloca address space;
    //   * type compatibility follows the parameter-fusion rules: identical, integer, float/double, pointer.
    bool areCompatibleLocalTypes(Type *type1, Type *type2)
    {
      if (type1 == type2)
        return true;

      if (type1->isIntegerTy() && type2->isIntegerTy())
        return true;

      bool float1 = type1->isFloatTy() || type1->isDoubleTy();
      bool float2 = type2->isFloatTy() || type2->isDoubleTy();
      if (float1 && float2)
        return true;

      if (type1->isPointerTy() && type2->isPointerTy())
        return true;

      return false;
    }

    bool canShareLocalAllocas(
        AllocaInst *alloca1,
        AllocaInst *alloca2,
        const DataLayout &DL)
    {
      if (!alloca1 || !alloca2)
        return false;

      if (!alloca1->isStaticAlloca() || !alloca2->isStaticAlloca())
        return false;

      if (alloca1->isUsedWithInAlloca() || alloca2->isUsedWithInAlloca() ||
          alloca1->isSwiftError() || alloca2->isSwiftError())
        return false;

      if (alloca1->getType()->getAddressSpace() !=
          alloca2->getType()->getAddressSpace())
        return false;

      if (!areCompatibleLocalTypes(
              alloca1->getAllocatedType(), alloca2->getAllocatedType()))
        return false;

      auto size1 = alloca1->getAllocationSizeInBits(DL);
      auto size2 = alloca2->getAllocationSizeInBits(DL);

      if (!size1 || !size2 || size1->isScalable() || size2->isScalable())
        return false;

      return true;
    }

    // Create one common byte storage in the fused function's real entry block.
    // The cloned func1 alloca cannot be used directly as the common slot,
    // because it does not dominate the func2 branch.
    bool shareOneLocalAllocaPair(
        BasicBlock *fusedEntry,
        AllocaInst *originalAlloca1,
        AllocaInst *originalAlloca2,
        AllocaInst *clonedAlloca1,
        AllocaInst *clonedAlloca2,
        const DataLayout &DL,
        unsigned sharedIndex)
    {
      if (!canShareLocalAllocas(originalAlloca1, originalAlloca2, DL))
        return false;

      if (!clonedAlloca1 || !clonedAlloca2)
        return false;

      auto size1 = originalAlloca1->getAllocationSizeInBits(DL);
      auto size2 = originalAlloca2->getAllocationSizeInBits(DL);
      if (!size1 || !size2 || size1->isScalable() || size2->isScalable())
        return false;

      uint64_t bits1 = size1->getFixedSize();
      uint64_t bits2 = size2->getFixedSize();
      uint64_t maxBits = bits1 > bits2 ? bits1 : bits2;
      uint64_t maxBytes = (maxBits + 7) / 8;
      if (maxBytes == 0)
        maxBytes = 1;

      Instruction *entryTerminator = fusedEntry->getTerminator();
      if (!entryTerminator)
        return false;

      IRBuilder<> entryBuilder(entryTerminator);
      Type *byteTy = Type::getInt8Ty(fusedEntry->getContext());
      ArrayType *storageTy = ArrayType::get(byteTy, maxBytes);

      unsigned allocaAddrSpace =
          originalAlloca1->getType()->getAddressSpace();

      AllocaInst *sharedAlloca = entryBuilder.CreateAlloca(
          storageTy,
          allocaAddrSpace,
          nullptr,
          "fusion.shared.local." + std::to_string(sharedIndex));

      Align sharedAlign = originalAlloca1->getAlign();
      if (originalAlloca2->getAlign() > sharedAlign)
        sharedAlign = originalAlloca2->getAlign();
      sharedAlloca->setAlignment(sharedAlign);

      Value *ptrForFunc1 = sharedAlloca;
      if (ptrForFunc1->getType() != clonedAlloca1->getType())
      {
        ptrForFunc1 = entryBuilder.CreateBitCast(
            ptrForFunc1,
            clonedAlloca1->getType(),
            "fusion.shared.local.func1.ptr");
      }

      Value *ptrForFunc2 = sharedAlloca;
      if (ptrForFunc2->getType() != clonedAlloca2->getType())
      {
        ptrForFunc2 = entryBuilder.CreateBitCast(
            ptrForFunc2,
            clonedAlloca2->getType(),
            "fusion.shared.local.func2.ptr");
      }

      clonedAlloca1->replaceAllUsesWith(ptrForFunc1);
      clonedAlloca2->replaceAllUsesWith(ptrForFunc2);

      clonedAlloca1->eraseFromParent();
      clonedAlloca2->eraseFromParent();

      errs() << "shared local alloca: "
             << originalAlloca1->getName() << " <-> "
             << originalAlloca2->getName() << ", storage="
             << maxBytes << " bytes\n";

      ++SharedAllocaPairs;
      return true;
    }

    void shareCompatibleLocalAllocas(
        Module &M,
        Function *func1,
        Function *func2,
        BasicBlock *fusedEntry,
        ValueToValueMapTy &vmap1,
        ValueToValueMapTy &vmap2)
    {
      if (!ShareCompatibleLocals)
        return;

      std::vector<AllocaInst *> allocas1;
      std::vector<AllocaInst *> allocas2;

      for (Instruction &I : func1->getEntryBlock())
      {
        if (AllocaInst *AI = dyn_cast<AllocaInst>(&I))
        {
          if (AI->isStaticAlloca())
            allocas1.push_back(AI);
        }
      }

      for (Instruction &I : func2->getEntryBlock())
      {
        if (AllocaInst *AI = dyn_cast<AllocaInst>(&I))
        {
          if (AI->isStaticAlloca())
            allocas2.push_back(AI);
        }
      }

      const DataLayout &DL = M.getDataLayout();
      std::set<AllocaInst *> used1;
      std::set<AllocaInst *> used2;
      unsigned sharedIndex = 0;

      // v3.1: local-variable sharing as a min-cost maximum-cardinality
      // bipartite matching (paper Algorithm 2). Cost classes mirror the
      // parameter matcher: identical allocated type (0) < integer-compatible
      // (1) < float-compatible (2) < pointer-compatible (3); incompatible
      // pairs cost MATCH_INF and dummy assignments MATCH_PENALTY. The plan is
      // then executed through shareOneLocalAllocaPair(), which re-checks the
      // remaining safety constraints (address space, inalloca/swifterror,
      // sized allocas, cloned bodies).
      {
        size_t N1 = allocas1.size();
        size_t N2 = allocas2.size();
        size_t N = std::max(N1, N2);
        std::vector<std::vector<long long>> Cost(
            N, std::vector<long long>(N, MATCH_PENALTY));
        for (size_t i = 0; i < N1; ++i)
          for (size_t j = 0; j < N2; ++j)
          {
            // Safety constraints from canShareLocalAllocas (static allocas,
            // no inalloca/swifterror, same address space, sized types) gate
            // plan membership; type compatibility sets the cost class.
            if (!canShareLocalAllocas(allocas1[i], allocas2[j], DL))
            {
              Cost[i][j] = MATCH_INCOMPAT;
              continue;
            }
            Type *T1 = allocas1[i]->getAllocatedType();
            Type *T2 = allocas2[j]->getAllocatedType();
            long long C;
            if (T1 == T2)
              C = 0;
            else if (T1->isIntegerTy() && T2->isIntegerTy())
              C = 1;
            else if ((T1->isFloatTy() || T1->isDoubleTy()) &&
                     (T2->isFloatTy() || T2->isDoubleTy()))
              C = 2;
            else
              C = 3; // pointer pair (reachable only if both are pointers)
            Cost[i][j] = C;
          }
        std::vector<int> Assign = hungarian(Cost);

        std::vector<std::pair<AllocaInst *, AllocaInst *>> SharePlan;
        for (size_t i = 0; i < N1; ++i)
        {
          int j = Assign[i + 1] - 1; // columns are 1-based; j < 0 = dummy
          if (j < 0 || static_cast<size_t>(j) >= N2)
            continue;
          if (Cost[i][j] >= MATCH_PENALTY)
            continue;
          SharePlan.emplace_back(allocas1[i], allocas2[j]);
        }

        for (auto &Pair : SharePlan)
        {
          AllocaInst *A1 = Pair.first;
          AllocaInst *A2 = Pair.second;
          if (used1.count(A1) || used2.count(A2))
            continue;
          AllocaInst *C1 =
              dyn_cast_or_null<AllocaInst>(vmap1.lookup(A1));
          AllocaInst *C2 =
              dyn_cast_or_null<AllocaInst>(vmap2.lookup(A2));
          if (shareOneLocalAllocaPair(
                  fusedEntry, A1, A2, C1, C2, DL, sharedIndex))
          {
            used1.insert(A1);
            used2.insert(A2);
            ++sharedIndex;
            continue;
          }
          // Execution-time failure (e.g. a missing cloned alloca): fall back
          // to any remaining shareable partner.
          for (AllocaInst *A2b : allocas2)
          {
            if (used2.count(A2b) || used1.count(A1))
              break;
            AllocaInst *C1b =
                dyn_cast_or_null<AllocaInst>(vmap1.lookup(A1));
            AllocaInst *C2b =
                dyn_cast_or_null<AllocaInst>(vmap2.lookup(A2b));
            if (shareOneLocalAllocaPair(
                    fusedEntry, A1, A2b, C1b, C2b, DL, sharedIndex))
            {
              used1.insert(A1);
              used2.insert(A2b);
              ++sharedIndex;
              break;
            }
          }
        }
      }
    }

    struct CrossSplitSite
    {
      WeakTrackingVH anchor; // predicate is inserted after this instruction
      BasicBlock *originalBlock = nullptr;
      unsigned orderInBlock = 0;
      int score = 0;
    };

    static int scoreCrossInstruction(const Instruction &I)
    {
      if (isa<CallInst>(&I))
        return 100;
      if (isa<StoreInst>(&I) || isa<AtomicRMWInst>(&I) || isa<AtomicCmpXchgInst>(&I))
        return 85;
      if (isa<LoadInst>(&I))
        return 70;
      if (isa<ICmpInst>(&I) || isa<FCmpInst>(&I))
        return 60;
      if (isa<SelectInst>(&I))
        return 55;
      if (isa<GetElementPtrInst>(&I))
        return 45;
      if (isa<BinaryOperator>(&I) || isa<CastInst>(&I))
        return 35;
      return 20;
    }

    static bool blockCanParticipateInCrossEdge(BasicBlock *BB)
    {
      if (!BB || BB->isEHPad() || BB->hasAddressTaken())
        return false;
      if (isa<UnreachableInst>(BB->getTerminator()))
        return false;
      return true;
    }

    static std::vector<BasicBlock *> collectClonedRegionBlocks(
        Function *Original, ValueToValueMapTy &VMap)
    {
      std::vector<BasicBlock *> Blocks;
      for (BasicBlock &OldBB : *Original)
      {
        auto It = VMap.find(&OldBB);
        if (It == VMap.end() || !It->second)
          continue;
        if (BasicBlock *NewBB = dyn_cast<BasicBlock>(It->second))
          Blocks.push_back(NewBB);
      }
      return Blocks;
    }

    static std::vector<CrossSplitSite> collectCrossSplitSites(
        const std::vector<BasicBlock *> &Blocks)
    {
      std::vector<CrossSplitSite> Sites;
      for (BasicBlock *BB : Blocks)
      {
        if (!blockCanParticipateInCrossEdge(BB))
          continue;

        unsigned Order = 0;
        for (Instruction &I : *BB)
        {
          if (I.isTerminator() || isa<PHINode>(&I) || isa<AllocaInst>(&I))
          {
            ++Order;
            continue;
          }

          if (CallInst *CI = dyn_cast<CallInst>(&I))
            if (CI->isMustTailCall())
            {
              ++Order;
              continue;
            }

          // splitBasicBlock will split at anchor->getNextNode(), therefore the
          // meaningful anchor remains in A and the real continuation becomes B.
          if (I.getNextNode())
          {
            CrossSplitSite Site;
            Site.anchor = &I;
            Site.originalBlock = BB;
            Site.orderInBlock = Order;
            Site.score = scoreCrossInstruction(I);
            Sites.push_back(Site);
          }
          ++Order;
        }
      }

      std::stable_sort(Sites.begin(), Sites.end(),
                       [](const CrossSplitSite &A, const CrossSplitSite &B) {
                         if (A.score != B.score)
                           return A.score > B.score;
                         if (A.originalBlock != B.originalBlock)
                           return A.originalBlock->getName() < B.originalBlock->getName();
                         return A.orderInBlock < B.orderInBlock;
                       });
      return Sites;
    }

    static std::vector<BasicBlock *> collectCrossTargets(
        const std::vector<BasicBlock *> &Blocks)
    {
      std::vector<BasicBlock *> Targets;
      for (BasicBlock *BB : Blocks)
        if (blockCanParticipateInCrossEdge(BB))
          Targets.push_back(BB);
      return Targets;
    }

    static unsigned chooseCrossEdgeCount(size_t SiteCount)
    {
      if (SiteCount == 0)
        return 0;

      if (FusionCrossFakeEdges != 0)
        return std::min<unsigned>(FusionCrossFakeEdges,
                                  static_cast<unsigned>(SiteCount));

      unsigned Percent = std::min<unsigned>(FusionCrossFakeEdgePercent, 100);
      unsigned Count = static_cast<unsigned>(
          std::ceil(static_cast<double>(SiteCount) * Percent / 100.0));
      Count = std::max(1u, Count);
      if (FusionCrossFakeEdgeMax != 0)
        Count = std::min(Count, static_cast<unsigned>(FusionCrossFakeEdgeMax));
      return std::min<unsigned>(Count, static_cast<unsigned>(SiteCount));
    }

    // Demotion strategy notes:
    //
    // Stock DemotePHIToStack places the single reload load in the PHI header
    // block, which is semantically correct (each use reads this iteration's
    // header value), but conflicts with cross-region fake edges: when a fake
    // edge bypasses the header into a dominated use block, the header load no longer dominates the use, and the verifier reports "Instruction does not dominate all uses".
    //
    // Two alternatives were tried and are both wrong:
    //   * per-use load (one load before each use): a use after the latch
    //     (e.g. a loop exit block) would read the "next iteration" value already
    //     stored by the latch -- lua's newkey/GC pointer-chasing loops were broken by this (debugged 2026-11-03);
    //   * per-block-entry load: the exit block's entry comes after the latch store -- same bug.
    //
    // Correct approach: keep stock semantics (single header load) and instead
    // restrict the fake edges' target blocks -- a target must not be dominated
    // by any demoted-PHI header block (see the DemotedPHIBlocks filtering in insertMultipleCrossFunctionFakeEdges).
    static void demotePHIToStackPerUse(PHINode *P, Instruction *AllocaPoint)
    {
      DemotePHIToStack(P, AllocaPoint);
    }

    // The set of demoted-PHI header blocks: fake-edge targets must not be
    // dominated by any of them (see the demotePHIToStackPerUse comment).
    std::set<BasicBlock *> DemotedPHIBlocks;

    static void fixStackForCrossEdges(Function &F, std::set<BasicBlock *> &DemotedBlocks)
    {
      std::vector<PHINode *> OrigPHI;
      std::vector<Instruction *> OrigReg;
      BasicBlock &EntryBB = F.getEntryBlock();

      for (BasicBlock &BB : F)
      {
        for (Instruction &I : BB)
        {
          if (PHINode *PN = dyn_cast<PHINode>(&I))
          {
            OrigPHI.push_back(PN);
          }
          else if (!(isa<AllocaInst>(&I) && I.getParent() == &EntryBB) &&
                   I.isUsedOutsideOfBlock(&BB))
          {
            OrigReg.push_back(&I);
          }
        }
      }

      auto FirstIP = EntryBB.getFirstInsertionPt();
      if (FirstIP == EntryBB.end())
        return;
      Instruction *AllocaPoint = &*FirstIP;

      for (PHINode *PN : OrigPHI)
      {
        DemotedBlocks.insert(PN->getParent());
        demotePHIToStackPerUse(PN, AllocaPoint);
      }

      for (Instruction *I : OrigReg)
        if (I && I->getParent())
          DemoteRegToStack(*I, false, AllocaPoint);

      errs() << "[fusion-cross-edge] fixStack: demoted "
             << OrigPHI.size() << " PHIs and " << OrigReg.size()
             << " cross-block registers\n";
    }

    struct PlannedCrossEdge
    {
      CrossSplitSite site;
      BasicBlock *target = nullptr;
      FusionU8 expectedSyndrome = 0;
      FusionU8 predicateVector = 1;
      std::string direction;
      unsigned index = 0;
    };

    static std::vector<PlannedCrossEdge> planCrossEdges(
        const std::vector<CrossSplitSite> &Sites,
        const std::vector<BasicBlock *> &Targets,
        unsigned Count,
        FusionU8 Expected,
        StringRef Direction,
        uint64_t Seed)
    {
      std::vector<PlannedCrossEdge> Plan;
      if (Count == 0 || Sites.empty() || Targets.empty())
        return Plan;

      std::mt19937_64 RNG(Seed);
      std::uniform_int_distribution<unsigned> PredDist(1, FusionSyndromeMask);
      std::vector<BasicBlock *> TargetOrder = Targets;
      std::shuffle(TargetOrder.begin(), TargetOrder.end(), RNG);

      for (unsigned I = 0; I < Count; ++I)
      {
        PlannedCrossEdge E;
        E.site = Sites[I];
        E.target = TargetOrder[I % TargetOrder.size()];
        E.expectedSyndrome = Expected;
        E.predicateVector = static_cast<FusionU8>(PredDist(RNG));
        E.direction = Direction.str();
        E.index = I;
        Plan.push_back(E);
      }
      return Plan;
    }

    static void materializeCrossEdge(
        Module &M, Value *Syndrome, const PlannedCrossEdge &E)
    {
      Value *AnchorValue = E.site.anchor;
      Instruction *Anchor = dyn_cast_or_null<Instruction>(AnchorValue);
      if (!Anchor || !Anchor->getParent() || !E.target)
        return;

      BasicBlock *A = Anchor->getParent();
      Instruction *SplitBefore = Anchor->getNextNode();
      if (!SplitBefore)
        return;

      std::string Base = A->getName().str() + ".cross" + std::to_string(E.index);
      BasicBlock *B = A->splitBasicBlock(SplitBefore, Base + ".B");
      A->setName(Base + ".A");

      BranchInst *OldBr = dyn_cast<BranchInst>(A->getTerminator());
      if (!OldBr || !OldBr->isUnconditional())
        return;
      OldBr->eraseFromParent();

      IRBuilder<> Builder(A);
      IntegerType *Int2Ty = IntegerType::get(M.getContext(), FusionControlRows);
      Function *Ctpop2 = Intrinsic::getDeclaration(&M, Intrinsic::ctpop, Int2Ty);
      Value *Vec = ConstantInt::get(Int2Ty, E.predicateVector);
      Value *Masked = Builder.CreateAnd(Vec, Syndrome, "fusion.cross.mask");
      Value *Pop = Builder.CreateCall(Ctpop2, {Masked}, "fusion.cross.pop");
      Value *Parity = Builder.CreateAnd(Pop, ConstantInt::get(Int2Ty, 1),
                                        "fusion.cross.parity");
      int ExpectedParity =
          __builtin_popcount(static_cast<unsigned>(E.predicateVector &
                                                    E.expectedSyndrome)) & 1;
      Value *TakeFake = Builder.CreateICmpNE(
          Parity, ConstantInt::get(Int2Ty, ExpectedParity),
          "fusion.cross.take_fake");

      Builder.CreateCondBr(TakeFake, E.target, B);

      errs() << "[fusion-cross-edge] " << E.direction << " #" << E.index
             << ": fake " << A->getName() << " -> " << E.target->getName()
             << ", real -> " << B->getName()
             << ", srcScore=" << E.site.score << "\n";
    }

    static void materializeCrossPlan(
        Module &M, Value *Syndrome, std::vector<PlannedCrossEdge> Plan)
    {
      // Later sites in the same original block must be split first.  This keeps
      // all saved anchor Instruction* pointers valid when one block contributes
      // several fake edges.
      std::stable_sort(Plan.begin(), Plan.end(),
                       [](const PlannedCrossEdge &A, const PlannedCrossEdge &B) {
                         if (A.site.originalBlock != B.site.originalBlock)
                           return A.site.originalBlock < B.site.originalBlock;
                         return A.site.orderInBlock > B.site.orderInBlock;
                       });

      for (const PlannedCrossEdge &E : Plan)
        materializeCrossEdge(M, Syndrome, E);
    }

    void insertMultipleCrossFunctionFakeEdges(
        Module &M,
        FusionInfo &Info,
        Function *Func1,
        Function *Func2,
        ValueToValueMapTy &VMap1,
        ValueToValueMapTy &VMap2,
        Value *Syndrome)
    {
      // Attack experiments: p = 0 baseline. Keep the same log format as the
      // normal path (with zero counts) so the experiment parsers work.
      if (FusionDisableCrossEdges)
      {
        errs() << "[fusion-cross-edge] func1 split sites=0"
               << ", func2 split sites=0\n";
        errs() << "[fusion-cross-edge] func1->func2 selected=0"
               << ", func2->func1 selected=0\n";
        errs() << "[fusion-cross-edge] created 0 func1->func2 fake edges"
               << " and 0 func2->func1 fake edges\n";
        return;
      }

      std::vector<BasicBlock *> Region1 = collectClonedRegionBlocks(Func1, VMap1);
      std::vector<BasicBlock *> Region2 = collectClonedRegionBlocks(Func2, VMap2);

      // Important split sites are captured before reg2mem so automatically
      // inserted spill loads/stores do not dominate the importance ranking.
      std::vector<CrossSplitSite> Sites1 = collectCrossSplitSites(Region1);
      std::vector<CrossSplitSite> Sites2 = collectCrossSplitSites(Region2);

      DemotedPHIBlocks.clear();
      fixStackForCrossEdges(*Info.fusedFunc, DemotedPHIBlocks);

      std::vector<BasicBlock *> Targets1 = collectCrossTargets(Region1);
      std::vector<BasicBlock *> Targets2 = collectCrossTargets(Region2);

      // Fake-edge targets must not be dominated by any demoted-PHI header block:
      // the header reload load dominates exactly those blocks, and a fake edge that bypasses the header makes the verifier report
      // "Instruction does not dominate all uses"。
      DominatorTree DT(*Info.fusedFunc);
      auto filterTargets = [&](std::vector<BasicBlock *> &Targets)
      {
        Targets.erase(
            std::remove_if(Targets.begin(), Targets.end(),
                           [&](BasicBlock *BB)
                           {
                             for (BasicBlock *H : DemotedPHIBlocks)
                               if (DT.dominates(H, BB))
                                 return true;
                             return false;
                           }),
            Targets.end());
      };
      filterTargets(Targets1);
      filterTargets(Targets2);

      unsigned N12 = Targets2.empty() ? 0 : chooseCrossEdgeCount(Sites1.size());
      unsigned N21 = Targets1.empty() ? 0 : chooseCrossEdgeCount(Sites2.size());

      errs() << "[fusion-cross-edge] func1 split sites=" << Sites1.size()
             << ", func2 split sites=" << Sites2.size() << "\n";
      errs() << "[fusion-cross-edge] func1->func2 selected=" << N12
             << ", func2->func1 selected=" << N21 << "\n";

      uint64_t PairSeed = FusionRandomSeed ^
                          stableHash(Func1->getName()) ^
                          (stableHash(Func2->getName()) << 1);

      // Build both plans before splitting either region.  A target block may
      // later become an A segment, but its BasicBlock* remains valid.
      auto Plan12 = planCrossEdges(Sites1, Targets2, N12, Info.matrixControl.cFunc1,
                                   "func1_to_func2", PairSeed ^ 0x12ULL);
      auto Plan21 = planCrossEdges(Sites2, Targets1, N21, Info.matrixControl.cFunc2,
                                   "func2_to_func1", PairSeed ^ 0x21ULL);

      materializeCrossPlan(M, Syndrome, Plan12);
      materializeCrossPlan(M, Syndrome, Plan21);

      errs() << "[fusion-cross-edge] created " << Plan12.size()
             << " func1->func2 fake edges and " << Plan21.size()
             << " func2->func1 fake edges\n";
    }

    bool createFusedFunctionBody(
        Module &M, FusionInfo &info, Function *func1, Function *func2)
    {

      // Create the basic blocks.
      BasicBlock *entryBB = BasicBlock::Create(M.getContext(), "entry", info.fusedFunc);
      BasicBlock *func1BB = BasicBlock::Create(M.getContext(), "func1_body", info.fusedFunc);
      BasicBlock *func2BB = BasicBlock::Create(M.getContext(), "func2_body", info.fusedFunc);
      BasicBlock *exitBB = BasicBlock::Create(M.getContext(), "exit", info.fusedFunc);

      IRBuilder<> builder(entryBB);

      // MatrixObfuscation-style GF(2) dispatcher: n=32, r=2.
      // ctrl_state is an i32 codeword; syndrome = H * ctrl_state is i2.
      Type *Int32Ty = Type::getInt32Ty(M.getContext());
      IntegerType *Int2Ty = IntegerType::get(M.getContext(), FusionControlRows);
      Value *ctrlState = info.ctrlParam;
      Value *syndrome = ConstantInt::get(Int2Ty, 0);

      Function *ctpop32 = Intrinsic::getDeclaration(&M, Intrinsic::ctpop, Int32Ty);
      for (int i = 0; i < info.matrixControl.H.rows; ++i)
      {
        Value *rowConst = ConstantInt::get(Int32Ty, info.matrixControl.H.data[i]);
        Value *masked = builder.CreateAnd(rowConst, ctrlState, "fusion.ctrl.mask");
        Value *pop = builder.CreateCall(ctpop32, {masked}, "fusion.ctrl.pop32");
        Value *bit = builder.CreateAnd(pop, ConstantInt::get(Int32Ty, 1));
        Value *bit2 = builder.CreateTrunc(bit, Int2Ty);
        Value *shifted = builder.CreateShl(bit2, ConstantInt::get(Int2Ty, i));
        syndrome = builder.CreateOr(syndrome, shifted, "fusion.ctrl.syn");
      }

      Function *ctpop2 = Intrinsic::getDeclaration(&M, Intrinsic::ctpop, Int2Ty);
      Value *selectorConst = ConstantInt::get(Int2Ty, info.matrixControl.selector);
      Value *selectedBits = builder.CreateAnd(selectorConst, syndrome, "fusion.ctrl.sel");
      Value *selectorPop = builder.CreateCall(ctpop2, {selectedBits}, "fusion.ctrl.pop2");
      Value *parity = builder.CreateAnd(selectorPop, ConstantInt::get(Int2Ty, 1));

      int func1Parity =
          __builtin_popcount(static_cast<unsigned>(info.matrixControl.selector &
                                                   info.matrixControl.cFunc1)) &
          1;
      Value *isFunc1 = builder.CreateICmpEQ(
          parity, ConstantInt::get(Int2Ty, func1Parity), "fusion.ctrl.is_func1");
      builder.CreateCondBr(isFunc1, func1BB, func2BB);

      // Build the func1 branch.
      builder.SetInsertPoint(func1BB);
      ValueToValueMapTy vmap1;

      // Create the parameter mapping.
      for (auto &arg : func1->args())
      {
        auto it = info.func1ParamMap.find(&arg);
        if (it != info.func1ParamMap.end())
        {
          Value *param = it->second.mergedParam;
          // Apply the type conversion.
          if (it->second.castOp != Instruction::BitCast ||
              param->getType() != it->second.originalType)
          {
            // A conversion is needed -- note that the operation here is the inverse:
            // e.g. if the body truncates i32 to i8,
            // the call site must extend i8 to i32.
            Instruction::CastOps reverseCastOp = Instruction::BitCast;

            switch (it->second.castOp)
            {
            case Instruction::Trunc:
              // Body truncates; call site extends.
              reverseCastOp = Instruction::ZExt;
              break;
            case Instruction::ZExt:
              // Body extends; call site truncates.
              reverseCastOp = Instruction::Trunc;
              break;
            case Instruction::SExt:
              // Body sign-extends; call site truncates.
              reverseCastOp = Instruction::Trunc;
              break;
            case Instruction::FPExt:
              // Body float-extends; call site truncates.
              reverseCastOp = Instruction::FPTrunc;
              break;
            case Instruction::FPTrunc:
              // Body float-truncates; call site extends.
              reverseCastOp = Instruction::FPExt;
              break;
            case Instruction::IntToPtr:
              // The shared parameter is a pointer standing in for an
              // original integer value: recover it with ptrtoint.
              reverseCastOp = Instruction::PtrToInt;
              break;
            case Instruction::PtrToInt:
              // Symmetric case: the shared parameter is an integer standing
              // in for an original pointer value.
              reverseCastOp = Instruction::IntToPtr;
              break;
            default:
              // Otherwise use a bitcast.
              reverseCastOp = Instruction::BitCast;
              break;
            }
            param = builder.CreateCast(reverseCastOp, param, it->second.originalType);
          }
          vmap1[&arg] = param;
        }
      }

      // Clone func1's body.
      SmallVector<ReturnInst *, 8> returns1;
      // LLVM 14: CloneFunctionChangeType became an enum class; a raw bool no longer compiles.
      CloneFunctionInto(info.fusedFunc, func1, vmap1,
                        CloneFunctionChangeType::LocalChangesOnly, returns1,
                        "_func1");

      // Handle the return instructions.
      for (ReturnInst *ret : returns1)
      {
        IRBuilder<> retBuilder(ret);
        Value *retValue = ret->getReturnValue();

        // Handle return-value unification.
        if (info.retUnificationInfo.needsExtraction)
        {
          // For struct return types, build the struct and insert the return value.
          Value *structValue = UndefValue::get(info.retUnificationInfo.unifiedType);
          structValue = retBuilder.CreateInsertValue(structValue, retValue, 0);
          // Set the other field to its default value.
          Type *otherType = cast<StructType>(info.retUnificationInfo.unifiedType)->getElementType(1);
          Value *defaultVal = Constant::getNullValue(otherType);
          structValue = retBuilder.CreateInsertValue(structValue, defaultVal, 1);
          retBuilder.CreateRet(structValue);
        }
        else if (retValue)
        {
          // A type conversion is needed.
          if (retValue->getType() != info.retUnificationInfo.unifiedType)
          {
            // Perform the type conversion.
            Instruction::CastOps castOp = Instruction::BitCast;
            if (retValue->getType()->isIntegerTy() &&
                info.retUnificationInfo.unifiedType->isIntegerTy())
            {
              IntegerType *srcType = cast<IntegerType>(retValue->getType());
              IntegerType *dstType = cast<IntegerType>(info.retUnificationInfo.unifiedType);
              castOp = srcType->getBitWidth() < dstType->getBitWidth() ? Instruction::ZExt : Instruction::Trunc;
            }
            else if (retValue->getType()->isFloatingPointTy() &&
                     info.retUnificationInfo.unifiedType->isFloatingPointTy())
            {
              castOp = retValue->getType()->isFloatTy() ? Instruction::FPExt : Instruction::FPTrunc;
            }
            Value *convertedRet = retBuilder.CreateCast(castOp, retValue, info.retUnificationInfo.unifiedType);
            retBuilder.CreateRet(convertedRet);
          }
          else
          {
            retBuilder.CreateRet(retValue);
          }
        }
        else
        {
          // void return value but unified type is non-void: create a default return value.
          // Value *defaultRet = Constant::getNullValue(info.retUnificationInfo.unifiedType);
          // ReturnInst * aa=retBuilder.CreateRet(defaultRet);

          Type *unifiedType = info.retUnificationInfo.unifiedType;

          if (unifiedType->isVoidTy())
          {
            // Function unified to void -- cannot return a value.
            retBuilder.CreateRetVoid();
          }
          else
          {
            // Returning a non-void type -- return the zero value.
            Value *defaultRet = Constant::getNullValue(unifiedType);
            retBuilder.CreateRet(defaultRet);
          }
        }
        ret->eraseFromParent();
      }

      // Use:
      BasicBlock *ClonedEntry1 = getClonedEntryBlock(func1, vmap1);
      if (ClonedEntry1)
      {
        errs() << "found cloned entry block: " << ClonedEntry1->getName() << "\n";
      }

      builder.SetInsertPoint(func1BB);
      // 2. Create an unconditional branch to ClonedEntry1.
      builder.CreateBr(ClonedEntry1);

      // Build the func2 branch.
      builder.SetInsertPoint(func2BB);
      ValueToValueMapTy vmap2;

      // Create the parameter mapping.
      for (auto &arg : func2->args())
      {
        auto it = info.func2ParamMap.find(&arg);
        if (it != info.func2ParamMap.end())
        {
          Value *param = it->second.mergedParam;
          // outs() << *param << "\n";
          // Apply the type conversion.
          if (it->second.castOp != Instruction::BitCast ||
              param->getType() != it->second.originalType)
          {
            // A conversion is needed -- note that the operation here is the inverse:
            // e.g. if the body truncates i32 to i8,
            // the call site must extend i8 to i32.
            Instruction::CastOps reverseCastOp = Instruction::BitCast;

            switch (it->second.castOp)
            {
            case Instruction::Trunc:
              // Body truncates; call site extends.
              reverseCastOp = Instruction::ZExt;
              break;
            case Instruction::ZExt:
              // Body extends; call site truncates.
              reverseCastOp = Instruction::Trunc;
              break;
            case Instruction::SExt:
              // Body sign-extends; call site truncates.
              reverseCastOp = Instruction::Trunc;
              break;
            case Instruction::FPExt:
              // Body float-extends; call site truncates.
              reverseCastOp = Instruction::FPTrunc;
              break;
            case Instruction::FPTrunc:
              // Body float-truncates; call site extends.
              reverseCastOp = Instruction::FPExt;
              break;
            case Instruction::IntToPtr:
              // The shared parameter is a pointer standing in for an
              // original integer value: recover it with ptrtoint.
              reverseCastOp = Instruction::PtrToInt;
              break;
            case Instruction::PtrToInt:
              // Symmetric case: the shared parameter is an integer standing
              // in for an original pointer value.
              reverseCastOp = Instruction::IntToPtr;
              break;
            default:
              // Otherwise use a bitcast.
              reverseCastOp = Instruction::BitCast;
              break;
            }
            param = builder.CreateCast(reverseCastOp, param, it->second.originalType);
            // param = builder.CreateCast(it->second.castOp, param, it->second.originalType);
          }
          vmap2[&arg] = param;
        }
      }

      // Clone func2's body.
      SmallVector<ReturnInst *, 8> returns2;
      CloneFunctionInto(info.fusedFunc, func2, vmap2,
                        CloneFunctionChangeType::LocalChangesOnly, returns2,
                        "_func2");

      // CloneFunctionInto copies func2's calling convention onto the fused
      // function via copyAttributesFrom; fastcc/cold etc. do not support varargs
      // and the verifier reports "Calling convention does not support varargs".
      // A variadic fused function must use the variadic source's CC (clang emits the C CC for varargs).
      if (info.fusedFunc->isVarArg())
        info.fusedFunc->setCallingConv(
            (func1->isVarArg() ? func1 : func2)->getCallingConv());

      // CloneFunctionInto copies the source visibility (e.g. hidden from
      // -fvisibility=hidden builds); internal linkage only allows default.
      info.fusedFunc->setVisibility(GlobalValue::DefaultVisibility);

      // CloneFunctionInto also copies func1's attribute list, including byval/align
      // parameter attributes and func1's own function attributes. Neither holds for the fused implementation:
      //   * parameter attributes describe the original signature (byval/align ABI); the fused signature is completely different;
      //   * func1's function attributes (readnone/writeonly/willreturn/mustprogress etc.)
      //     describe func1 only and would be lies for a "dispatcher + two bodies" fused function.
      // A readnone+willreturn callee whose result is unused makes LLVM 14's -O0
      // instruction selection silently drop the whole call (same family as the
      // LLVM 12 FastISel optnone empty-body bug noted in the trampoline comment), producing wrong binaries.
      // Therefore the fused function keeps only safe, true attributes:
      // NoInline + OptimizeNone + marker attributes (no memory effects / willreturn / mustprogress).
      info.fusedFunc->setAttributes(AttributeList());
      info.fusedFunc->addFnAttr(Attribute::NoInline);
      if (!FusionNoOptnone)
        info.fusedFunc->addFnAttr(Attribute::OptimizeNone);
      info.fusedFunc->addFnAttr("func-fusion-generated");

      // Both bodies carry a DISubprogram; CloneFunctionInto would attach two
      // !dbg attachments to the fused function, and the verifier requires at most one
      // ("function must have a single !dbg attachment" -- seen in binutils -g builds).
      // The fused function is an internal synthetic function, so strip its debug
      // info entirely (cloned dbg.value/dbg.declare and instruction locations); semantics are unaffected.
      stripDebugInfo(*info.fusedFunc);

      // Handle the return instructions.
      for (ReturnInst *ret : returns2)
      {
        IRBuilder<> retBuilder(ret);
        Value *retValue = ret->getReturnValue();

        // Handle return-value unification.
        if (info.retUnificationInfo.needsExtraction)
        {
          // For struct return types, build the struct and insert the return value.
          Value *structValue = UndefValue::get(info.retUnificationInfo.unifiedType);
          // Set the first field to its default value.
          Type *otherType = cast<StructType>(info.retUnificationInfo.unifiedType)->getElementType(0);
          Value *defaultVal = Constant::getNullValue(otherType);
          structValue = retBuilder.CreateInsertValue(structValue, defaultVal, 0);
          // Insert the second field's actual return value.
          structValue = retBuilder.CreateInsertValue(structValue, retValue, 1);
          retBuilder.CreateRet(structValue);
        }
        else if (retValue)
        {
          // A type conversion is needed.
          if (retValue->getType() != info.retUnificationInfo.unifiedType)
          {
            // Perform the type conversion.
            Instruction::CastOps castOp = Instruction::BitCast;
            if (retValue->getType()->isIntegerTy() &&
                info.retUnificationInfo.unifiedType->isIntegerTy())
            {
              IntegerType *srcType = cast<IntegerType>(retValue->getType());
              IntegerType *dstType = cast<IntegerType>(info.retUnificationInfo.unifiedType);
              castOp = srcType->getBitWidth() < dstType->getBitWidth() ? Instruction::ZExt : Instruction::Trunc;
            }
            else if (retValue->getType()->isFloatingPointTy() &&
                     info.retUnificationInfo.unifiedType->isFloatingPointTy())
            {
              castOp = retValue->getType()->isFloatTy() ? Instruction::FPExt : Instruction::FPTrunc;
            }
            Value *convertedRet = retBuilder.CreateCast(castOp, retValue, info.retUnificationInfo.unifiedType);
            retBuilder.CreateRet(convertedRet);
          }
          else
          {
            retBuilder.CreateRet(retValue);
          }
        }
        else
        {
          // void return value but unified type is non-void: create a default return value.
          // Value *defaultRet = Constant::getNullValue(info.retUnificationInfo.unifiedType);
          // retBuilder.CreateRet(defaultRet);

          Type *unifiedType = info.retUnificationInfo.unifiedType;

          if (unifiedType->isVoidTy())
          {
            // Function unified to void -- cannot return a value.
            retBuilder.CreateRetVoid();
          }
          else
          {
            // Returning a non-void type -- return the zero value.
            Value *defaultRet = Constant::getNullValue(unifiedType);
            retBuilder.CreateRet(defaultRet);
          }
        }

        ret->eraseFromParent();
      }

      // Use:
      BasicBlock *ClonedEntry2 = getClonedEntryBlock(func2, vmap2);
      if (ClonedEntry2)
      {
        errs() << "found cloned entry block: " << ClonedEntry2->getName() << "\n";
      }

      builder.SetInsertPoint(func2BB);
      // 2. Create an unconditional branch to ClonedEntry2.
      builder.CreateBr(ClonedEntry2);

      // Share local allocas only after both cloned bodies exist.
      // The shared alloca lives in the fused entry, so it dominates both mutually exclusive branches.
      shareCompatibleLocalAllocas(
          M, func1, func2, entryBB, vmap1, vmap2);

      // Create the exit block.
      builder.SetInsertPoint(exitBB);

      // If neither branch returns a value but the unified type is non-void, create a default return value.
      if (!info.retUnificationInfo.unifiedType->isVoidTy())
      {
        Value *defaultRet = Constant::getNullValue(info.retUnificationInfo.unifiedType);
        builder.CreateRet(defaultRet);
      }
      else
      {
        builder.CreateRetVoid();
      }

      // After both optimized clones are complete, demote cross-block SSA values
      // and add several opaque fake edges between ordinary blocks of the two
      // cloned regions.  There is intentionally no verifier immediately after
      // fixStack; only this final verifier remains.
      insertMultipleCrossFunctionFakeEdges(
          M, info, func1, func2, vmap1, vmap2, syndrome);

      if (verifyFunction(*info.fusedFunc, &errs()))
      {
        errs() << "[func-fusion] final verifier failed for "
               << info.fusedFunc->getName() << "\n";
        if (const char *E = std::getenv("FUSION_DUMP_FAIL"))
          if (std::string(E) == "1")
            info.fusedFunc->print(errs(), nullptr, false, true);
        return false;
      }

      return true;
    }

    // LLVM 12's Function::deleteBody() changes the linkage to ExternalLinkage,
    // so save and restore the original linkage here. deleteBody() also clears
    // personality and prefix/prologue data, so preserve those too, so the wrapper does not alter the original symbol's ABI metadata.
    void clearFunctionBodyPreserveABI(Function *F)
    {
      GlobalValue::LinkageTypes oldLinkage = F->getLinkage();

      Constant *personality = F->hasPersonalityFn() ? F->getPersonalityFn() : nullptr;
      Constant *prefixData = F->hasPrefixData() ? F->getPrefixData() : nullptr;
      Constant *prologueData = F->hasPrologueData() ? F->getPrologueData() : nullptr;

      F->deleteBody();
      F->setLinkage(oldLinkage);

      if (personality)
        F->setPersonalityFn(personality);
      if (prefixData)
        F->setPrefixData(prefixData);
      if (prologueData)
        F->setPrologueData(prologueData);
    }

    // Convert the fused function's return value back to an original function's /
    // call site's return type. fusedValue may be the result of a CallInst or an InvokeInst.
    Value *adaptFusedReturnValue(
        IRBuilder<> &builder,
        Value *fusedValue,
        Type *originalRetTy,
        FusionInfo &info,
        bool isFunc2)
    {
      if (originalRetTy->isVoidTy())
        return nullptr;

      Value *retValue = fusedValue;

      if (info.retUnificationInfo.needsExtraction)
      {
        unsigned fieldIndex = isFunc2 ? 1 : 0;
        retValue = builder.CreateExtractValue(
            fusedValue, fieldIndex, "fusion.ret.extract");
      }

      if (retValue->getType() == originalRetTy)
        return retValue;

      Instruction::CastOps castOp = Instruction::BitCast;

      if (retValue->getType()->isIntegerTy() && originalRetTy->isIntegerTy())
      {
        IntegerType *srcType = cast<IntegerType>(retValue->getType());
        IntegerType *dstType = cast<IntegerType>(originalRetTy);
        castOp = srcType->getBitWidth() < dstType->getBitWidth()
                     ? Instruction::ZExt
                     : Instruction::Trunc;
      }
      else if (retValue->getType()->isFloatingPointTy() &&
               originalRetTy->isFloatingPointTy())
      {
        castOp = retValue->getType()->isFloatTy()
                     ? Instruction::FPExt
                     : Instruction::FPTrunc;
      }

      return builder.CreateCast(
          castOp, retValue, originalRetTy, "fusion.ret.cast");
    }

    Value *adaptFusedReturnForOriginal(
        IRBuilder<> &builder,
        CallInst *fusedCall,
        Function *originalFunc,
        FusionInfo &info,
        bool isFunc2)
    {
      return adaptFusedReturnValue(
          builder,
          fusedCall,
          originalFunc->getReturnType(),
          info,
          isFunc2);
    }

    // Create wrappers for the original func1/func2 symbols:
    //
    //   original(args...) {
    //     return fused(mapped args..., matrix_encoded_ctrl_state);
    //   }
    //
    // The original function's name, type, linkage, visibility, calling
    // convention and parameter/return attributes are all preserved -- only the body is replaced.
    void createTrampolineBody(
        Function *originalFunc,
        FusionInfo &info,
        bool isFunc2)
    {
      // A trampoline cannot forward "..." to the fused function (musttail
      // requires identical signatures, and a va_list cannot be passed across
      // functions and consumed twice). isVarArgFusable already guarantees that
      // variadic functions are only used via direct calls and become use-empty after updateCallSites, so this path is unreachable for them.
      assert(!originalFunc->isVarArg() &&
             "variadic function cannot be kept as a fusion trampoline");

      // LLVM 12's llc (FastISel) silently emits an EMPTY body for optnone
      // trampolines whose call result is unused; drop optnone on the wrapper.
      originalFunc->removeFnAttr(Attribute::OptimizeNone);

      BasicBlock *entryBB =
          BasicBlock::Create(originalFunc->getContext(), "fusion.trampoline", originalFunc);
      IRBuilder<> builder(entryBB);

      std::vector<Value *> args;
      const std::map<Argument *, ParamMatchInfo> &paramMap =
          isFunc2 ? info.func2ParamMap : info.func1ParamMap;

      unsigned paramIdx = 0;
      for (auto &fusedArg : info.fusedFunc->args())
      {
        if (paramIdx >= info.fusedFunc->arg_size() - 1)
          break; // the last parameter is the matrix-encoded ctrl_state

        Value *paramValue = nullptr;
        Instruction::CastOps requiredCastOp = Instruction::BitCast;
        bool found = false;

        // mergedParam points to the corresponding formal parameter of the fused function.
        // The map key is still the original func1/func2 Argument, which survives deleteBody().
        for (auto &pair : paramMap)
        {
          if (pair.second.mergedParam != &fusedArg)
            continue;

          unsigned originalArgNo = pair.first->getArgNo();
          if (originalArgNo < originalFunc->arg_size())
          {
            paramValue = originalFunc->getArg(originalArgNo);
            requiredCastOp = pair.second.castOp;
            found = true;
          }
          break;
        }

        // When this fused parameter belongs only to the other function, fill 0/null as updateCallSite() does.
        if (!found)
        {
          paramValue = Constant::getNullValue(fusedArg.getType());
        }
        else if (paramValue->getType() != fusedArg.getType())
        {
          // This is original -> fused, so reuse the castOp recorded during parameter matching.
          paramValue = builder.CreateCast(
              requiredCastOp, paramValue, fusedArg.getType(), "fusion.arg.cast");
        }

        args.push_back(paramValue);
        ++paramIdx;
      }

      // Each wrapper uses a random codeword from the target syndrome's affine space.
      FusionU32 ctrlState = encodeMatrixControlState(info.matrixControl, isFunc2);
      args.push_back(ConstantInt::get(
          Type::getInt32Ty(originalFunc->getContext()), ctrlState));

      CallInst *fusedCall = builder.CreateCall(
          info.fusedFunc, args,
          info.fusedFunc->getReturnType()->isVoidTy() ? "" : "fusion.forward");
      fusedCall->setCallingConv(info.fusedFunc->getCallingConv());

      if (originalFunc->getReturnType()->isVoidTy())
      {
        builder.CreateRetVoid();
        return;
      }

      Value *retValue = adaptFusedReturnForOriginal(
          builder, fusedCall, originalFunc, info, isFunc2);
      builder.CreateRet(retValue);
    }

    void finalizeOriginalFunctions(
        FusionInfo &info, Function *func1, Function *func2)
    {
      // The local linkage must be recorded before deleteBody(), because LLVM 12's
      // deleteBody() temporarily changes the linkage to external.
      bool func1IsLocal = func1->hasLocalLinkage();
      bool func2IsLocal = func2->hasLocalLinkage();

      // Clear both old bodies at the same time. If a local function is referenced
      // (e.g. via a function pointer) only from the other old body, that reference disappears first, increasing the chance of a direct deletion.
      clearFunctionBodyPreserveABI(func1);
      clearFunctionBodyPreserveABI(func2);

      if (!func1IsLocal)
      {
        createTrampolineBody(func1, info, false);
        ++TrampolinesKept;
        PairTrampA = 1;
        errs() << "preserving external symbol and creating trampoline: " << func1->getName() << "\n";
      }

      if (!func2IsLocal)
      {
        createTrampolineBody(func2, info, true);
        ++TrampolinesKept;
        PairTrampB = 1;
        errs() << "preserving external symbol and creating trampoline: " << func2->getName() << "\n";
      }

      if (func1IsLocal)
      {
        if (func1->use_empty())
        {
          func1->eraseFromParent();
        }
        else
        {
          // e.g. address-taken / GlobalAlias / non-CallInst users.
          // A forced erase would leave dangling references, so degrade safely to a local wrapper.
          errs() << "warning: local function " << func1->getName()
                 << " still has non-direct-call references; keeping as a local trampoline\n";
          createTrampolineBody(func1, info, false);
          ++TrampolinesKept;
          PairTrampA = 1;
        }
      }

      if (func2IsLocal)
      {
        if (func2->use_empty())
        {
          func2->eraseFromParent();
        }
        else
        {
          errs() << "warning: local function " << func2->getName()
                 << " still has non-direct-call references; keeping as a local trampoline\n";
          createTrampolineBody(func2, info, true);
          ++TrampolinesKept;
          PairTrampB = 1;
        }
      }
    }

    // Build the fused-function arguments for a CallInst / InvokeInst.
    // The conversion rules match the original updateCallSite().
    std::vector<Value *> buildFusedCallArgs(
        CallBase *call,
        FusionInfo &info,
        bool isFunc2,
        IRBuilder<> &builder)
    {
      std::vector<Value *> args;

      const std::map<Argument *, ParamMatchInfo> &paramMap =
          isFunc2 ? info.func2ParamMap : info.func1ParamMap;

      unsigned paramIdx = 0;
      for (auto &fusedArg : info.fusedFunc->args())
      {
        if (paramIdx >= info.fusedFunc->arg_size() - 1)
          break; // skip the matrix-encoded ctrl_state

        bool found = false;
        Value *paramValue = nullptr;
        Instruction::CastOps requiredCastOp = Instruction::BitCast;

        for (auto &pair : paramMap)
        {
          if (pair.second.mergedParam != &fusedArg)
            continue;

          unsigned originalArgNo = pair.first->getArgNo();
          if (originalArgNo < call->arg_size())
          {
            paramValue = call->getArgOperand(originalArgNo);
            requiredCastOp = pair.second.castOp;
            found = true;
          }
          break;
        }

        if (!found)
        {
          // This fused parameter belongs to the other function.
          paramValue = Constant::getNullValue(fusedArg.getType());
        }
        else if (paramValue->getType() != fusedArg.getType())
        {
          // ParamMatchInfo::castOp's direction is original argument -> fused argument.
          paramValue = builder.CreateCast(
              requiredCastOp,
              paramValue,
              fusedArg.getType(),
              "fusion.call.arg.cast");
        }

        args.push_back(paramValue);
        ++paramIdx;
      }

      // Generate a different valid control codeword for every direct call/invoke, avoiding fixed 0/1 patterns.
      FusionU32 ctrlState = encodeMatrixControlState(info.matrixControl, isFunc2);
      args.push_back(ConstantInt::get(
          Type::getInt32Ty(call->getContext()), ctrlState));

      // If the callee is variadic, append the original call's variadic
      // arguments (everything after the formal parameters) after ctrl_state.
      // va_arg reads past the last fixed formal (ctrl_state), landing exactly on them.
      if (Function *Callee = call->getCalledFunction())
        if (Callee->isVarArg())
          for (unsigned i = Callee->arg_size(), e = call->arg_size(); i < e; ++i)
            args.push_back(call->getArgOperand(i));

      return args;
    }

    // An InvokeInst's return value is usable only on the normal edge.
    // When the fused return needs extract/cast, create:
    //
    //   invoke fused ... to label %fusion.invoke.cont unwind label %old.unwind
    //
    // fusion.invoke.cont:
    //   %ret = extract/cast ...
    //   br label %old.normal
    //
    // Then change the PHI incoming blocks in old.normal from invokeBB to contBB.
    void updateInvokeCallSite(
        InvokeInst *invoke,
        FusionInfo &info,
        bool isFunc2)
    {
      BasicBlock *invokeBB = invoke->getParent();
      BasicBlock *oldNormalDest = invoke->getNormalDest();
      BasicBlock *oldUnwindDest = invoke->getUnwindDest();

      IRBuilder<> builder(invoke);
      std::vector<Value *> args =
          buildFusedCallArgs(invoke, info, isFunc2, builder);

      SmallVector<OperandBundleDef, 2> operandBundles;
      invoke->getOperandBundlesAsDefs(operandBundles);

      bool needsReturnAdapter =
          !invoke->getType()->isVoidTy() &&
          !invoke->use_empty() &&
          (info.retUnificationInfo.needsExtraction ||
           info.fusedFunc->getReturnType() != invoke->getType());

      BasicBlock *newNormalDest = oldNormalDest;
      BasicBlock *continuationBB = nullptr;

      if (needsReturnAdapter)
      {
        continuationBB = BasicBlock::Create(
            invoke->getContext(),
            "fusion.invoke.cont",
            invokeBB->getParent(),
            oldNormalDest);
        newNormalDest = continuationBB;
      }

      InvokeInst *newInvoke = builder.CreateInvoke(
          info.fusedFunc,
          newNormalDest,
          oldUnwindDest,
          args,
          operandBundles,
          "fusion.invoke");

      newInvoke->setCallingConv(info.fusedFunc->getCallingConv());
      newInvoke->setDebugLoc(invoke->getDebugLoc());

      if (needsReturnAdapter)
      {
        IRBuilder<> continuationBuilder(continuationBB);

        Value *retValue = adaptFusedReturnValue(
            continuationBuilder,
            newInvoke,
            invoke->getType(),
            info,
            isFunc2);

        continuationBuilder.CreateBr(oldNormalDest);

        // oldNormalDest's predecessor changes from invokeBB to continuationBB.
        // PHI incoming blocks must be updated accordingly.
        for (Instruction &I : *oldNormalDest)
        {
          PHINode *phi = dyn_cast<PHINode>(&I);
          if (!phi)
            break;

          for (unsigned i = 0; i < phi->getNumIncomingValues(); ++i)
          {
            if (phi->getIncomingBlock(i) == invokeBB)
              phi->setIncomingBlock(i, continuationBB);
          }
        }

        invoke->replaceAllUsesWith(retValue);
      }
      else if (!invoke->getType()->isVoidTy() && !invoke->use_empty())
      {
        // When the return types are exactly identical, the InvokeInst result can be replaced directly.
        invoke->replaceAllUsesWith(newInvoke);
      }

      invoke->eraseFromParent();
    }

    void updateDirectCallSite(
        CallInst *call,
        FusionInfo &info,
        bool isFunc2)
    {
      IRBuilder<> builder(call);
      std::vector<Value *> args =
          buildFusedCallArgs(call, info, isFunc2, builder);

      SmallVector<OperandBundleDef, 2> operandBundles;
      call->getOperandBundlesAsDefs(operandBundles);

      CallInst *newCall = builder.CreateCall(
          info.fusedFunc,
          args,
          operandBundles,
          info.fusedFunc->getReturnType()->isVoidTy() ? "" : "fusion.call");

      newCall->setCallingConv(info.fusedFunc->getCallingConv());
      newCall->setDebugLoc(call->getDebugLoc());

      if (!call->getType()->isVoidTy() && !call->use_empty())
      {
        Value *retValue = adaptFusedReturnValue(
            builder,
            newCall,
            call->getType(),
            info,
            isFunc2);

        call->replaceAllUsesWith(retValue);
      }

      call->eraseFromParent();
    }

    void updateCallSite(
        CallBase *call,
        FusionInfo &info,
        bool isFunc2)
    {
      if (CallInst *CI = dyn_cast<CallInst>(call))
      {
        updateDirectCallSite(CI, info, isFunc2);
        return;
      }

      if (InvokeInst *II = dyn_cast<InvokeInst>(call))
      {
        updateInvokeCallSite(II, info, isFunc2);
        return;
      }

      errs() << "warning: unsupported CallBase type; keeping the original call: "
             << *call << "\n";
    }

    void collectDirectCallSites(
        Function *target,
        std::vector<CallBase *> &toReplace)
    {
      for (Use &use : target->uses())
      {
        CallBase *call = dyn_cast<CallBase>(use.getUser());
        if (!call)
          continue;

        // Only direct calls are handled here; bitcast/function-pointer calls still rely on the original symbol/trampoline.
        if (call->getCalledFunction() != target)
          continue;

        if (isa<CallInst>(call) || isa<InvokeInst>(call))
          toReplace.push_back(call);
      }
    }

    void updateCallSites(
        Module &M, FusionInfo &info, Function *func1, Function *func2)
    {
      (void)M;

      std::vector<CallBase *> toReplace;

      collectDirectCallSites(func1, toReplace);
      for (CallBase *call : toReplace)
        updateCallSite(call, info, false);

      toReplace.clear();

      collectDirectCallSites(func2, toReplace);
      for (CallBase *call : toReplace)
        updateCallSite(call, info, true);
    }

    void updateCallSite_old(CallInst *call, FusionInfo &info, bool isFunc2, Function *func1, Function *func2)
    {
      IRBuilder<> builder(call);

      // Build the argument list for the call to the fused function.
      std::vector<Value *> args;

      // Get the original function -- fix the empty-mapping issue.
      Function *originalFunc = isFunc2 ? func2 : func1;

      // Add the fused parameters.
      unsigned paramIdx = 0;
      for (auto &arg : info.fusedFunc->args())
      {
        if (paramIdx >= info.fusedFunc->arg_size() - 1)
          break; // skip the control parameter

        // Find the corresponding original parameter.
        bool found = false;
        if (isFunc2)
        {
          for (auto &pair : info.func2ParamMap)
          {
            if (pair.second.mergedParam == &arg)
            {
              // Found the original parameter; use the call-site value.
              if (auto origArg = dyn_cast<Argument>(pair.first))
              {
                unsigned idx = origArg->getArgNo();
                if (idx < call->arg_size())
                {
                  args.push_back(call->getArgOperand(idx));
                  found = true;
                }
              }
              break;
            }
          }
        }
        else
        {
          for (auto &pair : info.func1ParamMap)
          {
            if (pair.second.mergedParam == &arg)
            {
              // Found the original parameter; use the call-site value.
              if (auto origArg = dyn_cast<Argument>(pair.first))
              {
                unsigned idx = origArg->getArgNo();
                if (idx < call->arg_size())
                {
                  args.push_back(call->getArgOperand(idx));
                  found = true;
                }
              }
              break;
            }
          }
        }

        // If no corresponding parameter was found, use the default value.
        if (!found)
        {
          args.push_back(Constant::getNullValue(arg.getType()));
        }

        paramIdx++;
      }

      // Add the matrix-encoded control parameter.
      FusionU32 ctrlState = encodeMatrixControlState(info.matrixControl, isFunc2);
      args.push_back(ConstantInt::get(Type::getInt32Ty(call->getContext()), ctrlState));

      // Create the new call instruction.
      CallInst *newCall = builder.CreateCall(info.fusedFunc, args);

      // Handle the return value.
      if (!call->getType()->isVoidTy())
      {
        Value *retValue = newCall;

        // If the return value must be extracted:
        if (info.retUnificationInfo.needsExtraction)
        {
          // Extract the corresponding field from the struct.
          int fieldIndex = isFunc2 ? 1 : 0;
          retValue = builder.CreateExtractValue(newCall, fieldIndex);

          // If a type conversion is needed:
          if (retValue->getType() != call->getType())
          {
            Instruction::CastOps castOp = Instruction::BitCast;
            if (retValue->getType()->isIntegerTy() && call->getType()->isIntegerTy())
            {
              IntegerType *srcType = cast<IntegerType>(retValue->getType());
              IntegerType *dstType = cast<IntegerType>(call->getType());
              castOp = srcType->getBitWidth() < dstType->getBitWidth() ? Instruction::ZExt : Instruction::Trunc;
            }
            else if (retValue->getType()->isFloatingPointTy() &&
                     call->getType()->isFloatingPointTy())
            {
              castOp = retValue->getType()->isFloatTy() ? Instruction::FPExt : Instruction::FPTrunc;
            }
            retValue = builder.CreateCast(castOp, retValue, call->getType());
          }
        }
        else if (newCall->getType() != call->getType())
        {
          // A type conversion is needed.
          Instruction::CastOps castOp = Instruction::BitCast;
          if (newCall->getType()->isIntegerTy() && call->getType()->isIntegerTy())
          {
            IntegerType *srcType = cast<IntegerType>(newCall->getType());
            IntegerType *dstType = cast<IntegerType>(call->getType());
            castOp = srcType->getBitWidth() < dstType->getBitWidth() ? Instruction::ZExt : Instruction::Trunc;
          }
          else if (newCall->getType()->isFloatingPointTy() &&
                   call->getType()->isFloatingPointTy())
          {
            castOp = newCall->getType()->isFloatTy() ? Instruction::FPExt : Instruction::FPTrunc;
          }
          retValue = builder.CreateCast(castOp, newCall, call->getType());
        }

        call->replaceAllUsesWith(retValue);
      }

      call->eraseFromParent();
    }
  };
}

char FunctionFusionPass::ID = 0;

// Legacy opt / legacy clang registration.
static RegisterPass<FunctionFusionPass>
    X("func-fuse-v3.1", "Automatic Function Fusion Pass v3.1");


  PreservedAnalyses FunctionFusionAutoNewPM::run(Module &M, ModuleAnalysisManager &)
  {
    FunctionFusionPass LegacyImplementation;
    bool Changed = LegacyImplementation.runOnModule(M);
    return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
  }

// ---- LLVM 14 plugin registration ----
//   opt  -load-pass-plugin=FuncFuseV31.so -passes=func-fuse-v3.1
//   clang -fpass-plugin=FuncFuseV31.so (new-PM pipeline)
llvm::PassPluginLibraryInfo getFuncFuseV31PluginInfo()
{
  return {LLVM_PLUGIN_API_VERSION, "func-fuse-v3.1", LLVM_VERSION_STRING,
          [](PassBuilder &PB)
          {
            PB.registerPipelineParsingCallback(
                [](StringRef Name, ModulePassManager &MPM,
                   ArrayRef<PassBuilder::PipelineElement>)
                {
                  if (Name == "func-fuse-v3.1")
                  {
                    MPM.addPass(FunctionFusionAutoNewPM());
                    return true;
                  }
                  return false;
                });
          }};
}

extern "C" LLVM_ATTRIBUTE_WEAK ::llvm::PassPluginLibraryInfo
llvmGetPassPluginInfo()
{
  return getFuncFuseV31PluginInfo();
}

