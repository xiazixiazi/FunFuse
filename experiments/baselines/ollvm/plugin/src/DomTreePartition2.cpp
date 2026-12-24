#include "llvm/IR/Function.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/CFG.h"
#include "llvm/Analysis/LoopInfo.h"
// #include "llvm/Analysis/Dominators.h"
#include "llvm/IR/Dominators.h"
#include "llvm/Transforms/Utils/UnifyFunctionExitNodes.h"
#include <vector>
#include <set>
#include <map>
#include <random>
#include <algorithm>
#include <memory>
#include <cstdlib>
#include <string>

using namespace llvm;

/// Partition the CFG of function F into two sets of basic blocks.
/// The entry block and the unified exit block are guaranteed to be in \p bbsplone.
/// \param F          The function to partition.
/// \param max_size   Maximum number of original basic blocks allowed in one dominator subtree.
/// \param target_depth  Loop depth to fuse (optional). Use -1 to fuse all loops.
/// \return           A pair of sets {bbsplone, bbspltwo}.
std::pair<std::set<BasicBlock *>, std::set<BasicBlock *>>
partitionFunction(Function &F, unsigned max_size, int target_depth = -1)
{
    // ------------------------------------------------------------------
    // Preliminary step: unify function exits (ensure a single return block)
    // ------------------------------------------------------------------
    std::vector<ReturnInst *> returns;
    for (auto &BB : F)
        if (auto *RI = dyn_cast<ReturnInst>(BB.getTerminator()))
            returns.push_back(RI);

    BasicBlock *exitBB = nullptr;
    if (returns.size() > 1)
    {
        // exitBB = BasicBlock::Create(F.getContext(), "unified_exit", &F);
        // ReturnInst::Create(F.getContext(), exitBB);
        // for (ReturnInst *RI : returns) {
        //     BranchInst::Create(exitBB, RI->getParent());
        //     RI->eraseFromParent();
        // }
    }
    else if (returns.size() == 1)
    {
        exitBB = returns[0]->getParent();
    }
    else
    {
        // Function has no return (e.g., unreachable) – add a dummy exit
        // exitBB = BasicBlock::Create(F.getContext(), "unified_exit", &F);
        // ReturnInst::Create(F.getContext(), exitBB);
    }
    BasicBlock *entryBB = &F.getEntryBlock();

    // Compute dominator tree and loop info on the original CFG
    DominatorTree DT(F);
    LoopInfo LI(DT);

    // ------------------------------------------------------------------
    // Stage 1: Identify fusion groups (loop bodies & landingpad groups)
    // ------------------------------------------------------------------
    int nextGroupId = 1;
    std::map<BasicBlock *, int> blockToGroup;   // group ID for each block
    std::vector<std::set<BasicBlock *>> groups; // all groups (index = gid-1)

    auto createGroup = [&](const std::set<BasicBlock *> &blocks) -> int
    {
        if (blocks.empty())
            return 0;
        int gid = nextGroupId++;
        groups.push_back(blocks);
        for (BasicBlock *bb : blocks)
            blockToGroup[bb] = gid;
        return gid;
    };

    // 1a. Fuse loops at the given target depth
    for (Loop *L : LI)
    {
        unsigned depth = L->getLoopDepth();
        if (target_depth == -1 || (int)depth == target_depth)
        {
            std::set<BasicBlock *> loopBlocks(L->block_begin(), L->block_end());
            createGroup(loopBlocks);
        }
    }

    // 1b. Fuse landingpad groups (blocks not already in a group)
    for (BasicBlock &BB : F)
    {
        if (blockToGroup.count(&BB))
            continue;
        if (isa<LandingPadInst>(BB.getFirstNonPHI()))
        {
            std::set<BasicBlock *> groupBlocks;
            groupBlocks.insert(&BB);
            for (auto *Pred : predecessors(&BB))
            {
                if (blockToGroup.count(Pred))
                    continue; // skip blocks already inside a loop fusion
                if (auto *II = dyn_cast<InvokeInst>(Pred->getTerminator()))
                    if (II->getUnwindDest() == &BB)
                        groupBlocks.insert(Pred);
            }
            if (groupBlocks.size() > 1)
                createGroup(groupBlocks);
        }
    }

    // ------------------------------------------------------------------
    // Build a contracted dominator tree that treats each group as one node
    // ------------------------------------------------------------------
    struct SuperNode
    {
        unsigned id;
        unsigned weight;               // number of original blocks
        std::set<BasicBlock *> blocks; // original blocks represented by this node
        SuperNode *parent = nullptr;
        std::vector<SuperNode *> children;
    };

    std::map<BasicBlock *, SuperNode *> blockToSuper;
    std::vector<std::unique_ptr<SuperNode>> superNodes;

    // Create super-nodes for each group
    for (int gid = 1; gid <= (int)groups.size(); ++gid)
    {
        auto &gset = groups[gid - 1];
        auto sn = std::make_unique<SuperNode>();
        sn->id = superNodes.size();
        sn->weight = gset.size();
        sn->blocks = gset;
        for (BasicBlock *bb : gset)
            blockToSuper[bb] = sn.get();
        superNodes.push_back(std::move(sn));
    }

    // Create super-nodes for singleton blocks not in any group
    for (BasicBlock &BB : F)
    {
        if (blockToSuper.find(&BB) == blockToSuper.end())
        {
            auto sn = std::make_unique<SuperNode>();
            sn->id = superNodes.size();
            sn->weight = 1;
            sn->blocks.insert(&BB);
            blockToSuper[&BB] = sn.get();
            superNodes.push_back(std::move(sn));
        }
    }

    // Determine parent-child relationships in the contracted dominator tree.
    // For each super-node, the parent is the first dominator (in the original DT)
    // that belongs to a different super-node.
    for (auto &SN : superNodes)
    {
        BasicBlock *rep = *SN->blocks.begin();
        BasicBlock *idom = DT.getNode(rep)->getIDom()
                               ? DT.getNode(rep)->getIDom()->getBlock()
                               : nullptr;
        while (idom && blockToSuper[idom] == SN.get())
            idom = DT.getNode(idom)->getIDom()
                       ? DT.getNode(idom)->getIDom()->getBlock()
                       : nullptr;
        if (idom)
        {
            SuperNode *parentSN = blockToSuper[idom];
            SN->parent = parentSN;
            parentSN->children.push_back(SN.get());
        }
    }

    SuperNode *rootSN = blockToSuper[entryBB]; // root of the contracted tree

    // ------------------------------------------------------------------
    // Stage 2: Partition the contracted dominator tree into subtrees of size ≤ max_size
    // ------------------------------------------------------------------
    std::function<std::vector<std::vector<SuperNode *>>(SuperNode *)> partitionNode =
        [&](SuperNode *node) -> std::vector<std::vector<SuperNode *>>
    {
        // Recursively obtain partitions for every child
        std::vector<std::vector<SuperNode *>> childSubtrees;
        for (SuperNode *child : node->children)
        {
            auto parts = partitionNode(child);
            childSubtrees.insert(childSubtrees.end(), parts.begin(), parts.end());
        }

        // Compute total weight of the subtree rooted at 'node'
        unsigned totalWeight = node->weight;
        for (auto &st : childSubtrees)
            for (SuperNode *sn : st)
                totalWeight += sn->weight;

        if (totalWeight <= max_size)
        {
            // Keep the whole subtree as one partition
            std::vector<SuperNode *> whole;
            whole.push_back(node);
            for (auto &st : childSubtrees)
                whole.insert(whole.end(), st.begin(), st.end());
            return {whole};
        }

        // Must split: pack 'node' together with as many heavy child partitions as possible
        std::vector<std::pair<unsigned, std::vector<SuperNode *>>> weightedChildren;
        for (auto &st : childSubtrees)
        {
            unsigned w = 0;
            for (SuperNode *sn : st)
                w += sn->weight;
            weightedChildren.push_back({w, st});
        }
        std::sort(weightedChildren.begin(), weightedChildren.end(),
                  [](auto &a, auto &b)
                  { return a.first > b.first; });

        std::vector<SuperNode *> currentPart;
        currentPart.push_back(node);
        unsigned curWeight = node->weight;
        std::vector<std::vector<SuperNode *>> resultParts;

        for (auto &[w, st] : weightedChildren)
        {
            if (curWeight + w <= max_size)
            {
                curWeight += w;
                currentPart.insert(currentPart.end(), st.begin(), st.end());
            }
            else
            {
                resultParts.push_back(st);
            }
        }
        resultParts.push_back(currentPart);
        return resultParts;
    };

    auto allSubtrees = partitionNode(rootSN);

    // ------------------------------------------------------------------
    // Stage 3: Random assignment to two sets, expand fused blocks
    // ------------------------------------------------------------------
    std::set<BasicBlock *> bbsplone, bbspltwo;
    std::mt19937 gen(42);
    if (const char *seed_env = std::getenv("OBF_SEED"))
        gen.seed(std::stoull(seed_env));
    std::uniform_real_distribution<> dis(0.0, 1.0);

    // Record for each subtree which set it was assigned to
    std::vector<bool> subtreeToSet(allSubtrees.size());
    std::vector<std::set<BasicBlock *> *> setPtrs = {&bbsplone, &bbspltwo};

    for (size_t i = 0; i < allSubtrees.size(); ++i)
    {
        bool toFirst = dis(gen) < 0.5;
        subtreeToSet[i] = toFirst;
        for (SuperNode *sn : allSubtrees[i])
            for (BasicBlock *bb : sn->blocks)
                setPtrs[toFirst]->insert(bb);
    }

    // Force the entry block and the unified exit block to be in bbsplone.
    // If they ended up in different subtrees, merge those subtrees into one set.
    int entryIdx = -1, exitIdx = -1;
    for (size_t i = 0; i < allSubtrees.size(); ++i)
    {
        for (SuperNode *sn : allSubtrees[i])
        {
            if (sn->blocks.count(entryBB))
                entryIdx = i;
            if (sn->blocks.count(exitBB))
                exitIdx = i;
        }
    }

    if (entryIdx != exitIdx)
    {
        // Move the subtree containing the exit block to the same set as the entry block
        bool targetSet = subtreeToSet[entryIdx];
        auto *fromSet = setPtrs[subtreeToSet[exitIdx]];
        auto *toSet = setPtrs[targetSet];
        for (SuperNode *sn : allSubtrees[exitIdx])
        {
            for (BasicBlock *bb : sn->blocks)
            {
                fromSet->erase(bb);
                toSet->insert(bb);
            }
        }
        subtreeToSet[exitIdx] = targetSet;
    }

    // Finally, guarantee that entryBB is in bbsplone (func_a); swap if necessary.
    if (bbsplone.find(entryBB) == bbsplone.end())
        std::swap(bbsplone, bbspltwo);

    errs() << F.size() << "\n";
    errs() << bbsplone.size() << "\n";
    errs() << bbspltwo.size() << "\n";

    return {bbsplone, bbspltwo};
}