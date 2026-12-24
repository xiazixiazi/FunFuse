
// DomTreePartition.cpp

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Support/raw_ostream.h"
#include <cstdint>
#include <random>
#include <vector>

using namespace llvm;

static constexpr unsigned PieceSize = 3;

using DTNode = DomTreeNodeBase<BasicBlock>;

// Use a fixed seed for reproducible results.
// Replace with std::random_device{}() if you want different results per run.
static constexpr uint64_t Seed = 0xC0FFEEULL;

enum class GroupKind
{
    A,
    B
};

static std::vector<DTNode *>
collectPieces(DTNode *N,
              std::vector<std::vector<DTNode *>> &Pieces)
{
    std::vector<DTNode *> Carry;
    Carry.push_back(N);

    for (DTNode *Child : N->children())
    {
        std::vector<DTNode *> ChildCarry = collectPieces(Child, Pieces);

        if (ChildCarry.empty())
            continue;

        // If N was already emitted into a completed piece, then this child
        // leftover cannot be connected to the parent piece anymore.
        if (Carry.empty())
        {
            Pieces.push_back(std::move(ChildCarry));
            continue;
        }

        if (Carry.size() + ChildCarry.size() <= PieceSize)
        {
            Carry.insert(Carry.end(), ChildCarry.begin(), ChildCarry.end());

            if (Carry.size() == PieceSize)
            {
                Pieces.push_back(std::move(Carry));
                Carry.clear();
            }
        }
        else
        {
            Pieces.push_back(std::move(ChildCarry));
        }
    }

    return Carry;
}

static bool pieceContainsBlock(const std::vector<DTNode *> &Piece,
                               const BasicBlock *Target)
{
    for (DTNode *N : Piece)
    {
        if (N->getBlock() == Target)
            return true;
    }
    return false;
}

static void printBlockList(StringRef Name,
                           ArrayRef<BasicBlock *> Blocks)
{
    outs() << "  Group " << Name << ":\n";
    for (BasicBlock *BB : Blocks)
    {
        outs() << "    " << BB->getName() << "\n";
    }
}

//split the CFG of the function to  two part 
int domtree_partition(Function &F, std::set<BasicBlock *> *region)
{
    FunctionAnalysisManager FAM;
    BasicBlock *EntryBB = &F.getEntryBlock();

    // Find the single exit block with a return instruction.
    SmallVector<BasicBlock *, 2> ReturnBlocks;
    for (BasicBlock &BB : F)
    {
        if (isa<ReturnInst>(BB.getTerminator()))
            ReturnBlocks.push_back(&BB);
    }

    if (ReturnBlocks.size() != 1)
    {
        errs() << "[domtree-partition] skip function @" << F.getName()
               << ": expected exactly one return block, found "
               << ReturnBlocks.size() << "\n";
    }

    BasicBlock *ExitBB = ReturnBlocks[0];

    DominatorTree &DT = FAM.getResult<DominatorTreeAnalysis>(F);
    DTNode *Root = DT.getRootNode();

    if (!Root)
    {
        errs() << "[domtree-partition] skip function @" << F.getName()
               << ": dominator tree has no root\n";
        return 1;
    }

    std::vector<std::vector<DTNode *>> Pieces;

    std::vector<DTNode *> Leftover = collectPieces(Root, Pieces);
    if (!Leftover.empty())
        Pieces.push_back(std::move(Leftover));

    std::mt19937_64 RNG(Seed);
    std::bernoulli_distribution Coin(0.5);

    DenseMap<BasicBlock *, GroupKind> BlockGroup;
    DenseMap<BasicBlock *, unsigned> BlockPieceId;

    for (unsigned I = 0; I < Pieces.size(); ++I)
    {
        const std::vector<DTNode *> &Piece = Pieces[I];

        // The piece containing entry or exit must be in group A.
        bool ForceA =
            pieceContainsBlock(Piece, EntryBB) ||
            pieceContainsBlock(Piece, ExitBB);

        GroupKind G = ForceA || Coin(RNG) ? GroupKind::A : GroupKind::B;

        for (DTNode *N : Piece)
        {
            BasicBlock *BB = N->getBlock();
            if (!BB)
                continue;

            BlockGroup[BB] = G;
            BlockPieceId[BB] = I;
        }
    }

    // Safety: force entry and exit into A even if something unusual happens.
    BlockGroup[EntryBB] = GroupKind::A;
    BlockGroup[ExitBB] = GroupKind::A;

    SmallVector<BasicBlock *, 16> GroupA;
    SmallVector<BasicBlock *, 16> GroupB;
    SmallVector<BasicBlock *, 4> NotInDomTree;

    for (BasicBlock &BB : F)
    {
        auto It = BlockGroup.find(&BB);

        // Unreachable blocks may not appear in the dominator tree.
        // Put them in A by default.
        if (It == BlockGroup.end())
        {
            GroupA.push_back(&BB);
            NotInDomTree.push_back(&BB);
            continue;
        }

        if (It->second == GroupKind::A)
            GroupA.push_back(&BB);
        else
            GroupB.push_back(&BB);
    }

    outs() << "[domtree-partition] function @" << F.getName() << "\n";
    outs() << "  entry = " << EntryBB->getName() << "\n";
    outs() << "  exit  = " << ExitBB->getName() << "\n";
    outs() << "  pieces = " << Pieces.size()
           << ", piece-size = " << PieceSize
           << ", seed = " << Seed << "\n";

    for (unsigned I = 0; I < Pieces.size(); ++I)
    {
        GroupKind G = GroupKind::A;

        for (DTNode *N : Pieces[I])
        {
            BasicBlock *BB = N->getBlock();
            if (!BB)
                continue;

            auto It = BlockGroup.find(BB);
            if (It != BlockGroup.end())
            {
                G = It->second;
                break;
            }
        }

        outs() << "  piece " << I << " -> group "
               << (G == GroupKind::A ? "A" : "B") << " :";

        for (DTNode *N : Pieces[I])
        {
            BasicBlock *BB = N->getBlock();
            if (BB)
                outs() << " " << BB->getName();
        }

        outs() << "\n";
    }

    printBlockList("A", GroupA);
    printBlockList("B", GroupB);

    if (!NotInDomTree.empty())
    {
        outs() << "  Blocks not present in dominator tree; assigned to A:\n";
        for (BasicBlock *BB : NotInDomTree)
            outs() << "    " << BB->getName() << "\n";
    }
    for (auto I : GroupB)
        region->insert(I);

    // This pass only analyzes and prints. It does not change IR.
    return 0;
}