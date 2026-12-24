#include "llvm/IR/Instructions.h"
#include "llvm/IR/Function.h"
#include "llvm/Transforms/Utils/Local.h"
#include "llvm/Transforms/Utils/ValueMapper.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Intrinsics.h"

#include <numeric>
#include "stdarg.h"
#include "random"
#include <vector>
#include "Utils.h"
using std::vector;
using namespace llvm;

LLVMContext *CONTEXT = nullptr;

void llvm::fixStack(Function &F)
{
    vector<PHINode *> origPHI;
    vector<Instruction *> origReg;
    BasicBlock &entryBB = F.getEntryBlock();
    for (BasicBlock &BB : F)
    {
        for (Instruction &I : BB)
        {
            if (PHINode *PN = dyn_cast<PHINode>(&I))
            {
                origPHI.push_back(PN);
            }
            else if (!(isa<AllocaInst>(&I) && I.getParent() == &entryBB) && I.isUsedOutsideOfBlock(&BB))
            {
                origReg.push_back(&I);
            }
        }
    }
    for (PHINode *PN : origPHI)
    {
        DemotePHIToStack(PN, entryBB.getTerminator());
    }
    for (Instruction *I : origReg)
    {
        DemoteRegToStack(*I, entryBB.getTerminator());
    }
}

BasicBlock *llvm::createCloneBasicBlock(BasicBlock *BB)
{
    // Fix all escaping variables before cloning
    vector<Instruction *> origReg;
    BasicBlock &entryBB = BB->getParent()->getEntryBlock();
    for (Instruction &I : *BB)
    {     
        // errs()<<I<<"\n";
        // if (I.getParent() == &entryBB){


        // }

        if (!(isa<AllocaInst>(&I) && I.getParent() == &entryBB) && I.isUsedOutsideOfBlock(BB))
        {
            origReg.push_back(&I);
        }
    }
    for (Instruction *I : origReg)
    {   
        // errs()<<*I<<"\n";
        // errs()<<*I->getModule()<<"\n";

        DemoteRegToStack(*I, entryBB.getTerminator());

        // errs()<<*I->getModule()<<"\n";

    }
    ValueToValueMapTy VMap;
    BasicBlock *cloneBB = CloneBasicBlock(BB, VMap, "", BB->getParent());
    // BasicBlock *cloneBB = CloneBasicBlock(BB, VMap, "cloneBB", BB->getParent());
    // Fix references inside the cloned basic block
    for (Instruction &I : *cloneBB)
    {
        for (int i = 0; i < I.getNumOperands(); i++)
        {
            Value *V = MapValue(I.getOperand(i), VMap);
            if (V)
            {
                I.setOperand(i, V);
            }
        }
    }
    return cloneBB;
}

bool isUserImplementedFunction(Function *F)
{

    if (F->isDeclaration())
        return false;

    if (F->getName().startswith("llvm."))
        return false;

    if (F->hasAvailableExternallyLinkage())
        return false;

    // define linkonce_odr dso_local i32 @_vfprintf_l(...)
    if (F->getLinkage() == GlobalValue::LinkOnceODRLinkage)
        return false;

    return true;
}

std::string FormatString(const char *format, ...)
{
    va_list args;
    va_start(args, format); //

    //
    int length = vsnprintf(nullptr, 0, format, args);
    va_end(args);

    if (length <= 0)
        return "";

    //
    std::vector<char> buf(length + 1);

    va_start(args, format);
    vsnprintf(buf.data(), buf.size(), format, args);
    va_end(args);

    return std::string(buf.data());
}

uint64_t getRandomNumber()
{
    return (((uint64_t)rand()) << 32) | ((uint64_t)rand());
}

void getRandomNoRepeat(unsigned upper_bound, unsigned size,
                       std::vector<unsigned> &result)
{
    assert(upper_bound >= size);
    std::vector<unsigned> list;
    for (unsigned i = 0; i < upper_bound; i++)
    {
        list.push_back(i);
    }

    std::shuffle(list.begin(), list.end(), std::default_random_engine());
    for (unsigned i = 0; i < size; i++)
    {
        result.push_back(list[i]);
    }
}

void LowerConstantExpr(llvm::Function &F)
{
    SmallPtrSet<Instruction *, 8> WorkList;

    for (inst_iterator It = inst_begin(F), E = inst_end(F); It != E; ++It)
    {
        Instruction *I = &*It;

        if (isa<LandingPadInst>(I) || isa<CatchPadInst>(I) ||
            isa<CatchSwitchInst>(I) || isa<CatchReturnInst>(I))
            continue;
        if (auto *II = dyn_cast<IntrinsicInst>(I))
        {
            if (II->getIntrinsicID() == Intrinsic::eh_typeid_for)
            {
                continue;
            }
        }

        for (unsigned int i = 0; i < I->getNumOperands(); ++i)
        {
            if (isa<ConstantExpr>(I->getOperand(i)))
                WorkList.insert(I);
        }
    }

    while (!WorkList.empty())
    {
        auto It = WorkList.begin();
        Instruction *I = *It;
        WorkList.erase(*It);

        if (PHINode *PHI = dyn_cast<PHINode>(I))
        {
            for (unsigned int i = 0; i < PHI->getNumIncomingValues(); ++i)
            {
                Instruction *TI = PHI->getIncomingBlock(i)->getTerminator();
                if (ConstantExpr *CE =
                        dyn_cast<ConstantExpr>(PHI->getIncomingValue(i)))
                {
                    Instruction *NewInst = CE->getAsInstruction();
                    NewInst->insertBefore(TI);
                    PHI->setIncomingValue(i, NewInst);
                    WorkList.insert(NewInst);
                }
            }
        }
        else
        {
            for (unsigned int i = 0; i < I->getNumOperands(); ++i)
            {
                if (ConstantExpr *CE = dyn_cast<ConstantExpr>(I->getOperand(i)))
                {
                    Instruction *NewInst = CE->getAsInstruction();
                    NewInst->insertBefore(I);
                    I->replaceUsesOfWith(CE, NewInst);
                    WorkList.insert(NewInst);
                }
            }
        }
    }
}

bool saveModuleToFile(llvm::Module &M, const std::string &Filename)
{
    std::error_code EC;
    llvm::raw_fd_ostream OS(Filename, EC, llvm::sys::fs::OF_Text);
    if (EC)
    {
        llvm::errs() << "Error opening file " << Filename << ": " << EC.message() << "\n";
        return false;
    }
    M.print(OS, nullptr); // nullptr = no assembly annotation writer
    OS.flush();
    return true;
}

bool hasInlineAssembly(Function &F)
{
    for (auto &BB : F)
        for (auto &I : BB)
            if (auto *CI = dyn_cast<CallInst>(&I))
                if (isa<InlineAsm>(CI->getCalledOperand()))
                    return true;
    return false;
}

/// Returns true if the given function contains at least one invoke instruction.
bool hasInvokeInst(const Function &F)
{
    for (const BasicBlock &BB : F)
    {
        for (const Instruction &I : BB)
        {
            if (isa<InvokeInst>(&I))
            {
                return true;
            }
        }
    }
    return false;
}

bool hasExceptionHandling(Function &F)
{
    // Fast path: no personality function → no EH constructs possible
    if (!F.hasPersonalityFn())
        return false;

    for (auto &BB : F)
    {
        if (BB.isEHPad())
            return true;
        Instruction *term = BB.getTerminator();
        if (isa<InvokeInst>(term) || isa<CatchSwitchInst>(term) ||
            isa<CatchReturnInst>(term) || isa<CleanupReturnInst>(term))
            return true;
        for (auto &I : BB)
        {
            if (isa<LandingPadInst>(&I) || isa<CatchPadInst>(&I) ||
                isa<CleanupPadInst>(&I) || isa<ResumeInst>(&I))
                return true;
        }
    }
    return false;
}

bool has_indirectbr(Function &F)
{
    bool has = false;
    for (auto &BB : F)
        for (auto &I : BB)
            if (isa<IndirectBrInst>(&I))
            {
                has = true;
                break;
            }
    // if (has)
    //     errs() << "Function " << F.getName() << " has indirectbr\n";
    return has;
}

// Returns true if the value produced by 'AI' is directly used as an operand
// of a PHINode, CatchPadInst, or LandingPadInst.
bool isAllocaUsedBySpecialInsts(Instruction &I)
{
    for (User *U : I.users())
    {
        // if (isa<PHINode>(U) || isa<CatchPadInst>(U) || isa<LandingPadInst>(U))
        if (isa<PHINode>(U) || isa<Instruction>(U) && cast<Instruction>(U)->isEHPad())
        {
            return true;
        }
    }

    return false;
}

bool isAllocaUsedBySpecialInsts(AllocaInst *AI)
{
    for (User *U : AI->users())
    {
        if (isa<PHINode>(U) ||
            isa<CatchPadInst>(U) ||
            isa<LandingPadInst>(U) ||
            isa<CleanupPadInst>(U) ||
            isa<CatchSwitchInst>(U))
        {
            return true;
        }
    }
    return false;
}


bool hasLocalEscapeInEntry(const llvm::Function &F) {
    // 如果函数为空（没有基本块），直接返回 false
    if (F.empty()) {
        return false;
    }

    // 获取入口基本块（第一个基本块）
    const llvm::BasicBlock &entryBB = F.front();

    // 遍历入口基本块中的所有指令
    for (const llvm::Instruction &I : entryBB) {
        // 检查当前指令是否为 IntrinsicInst（内联函数调用）
        if (const auto *II = llvm::dyn_cast<llvm::IntrinsicInst>(&I)) {
            // 判断该内联函数的 ID 是否为 Intrinsic::localescape
            if (II->getIntrinsicID() == llvm::Intrinsic::localescape) {
                return true;
            }
        }
    }
    return false;
}

void stripCommas(std::string &s)
{
  // Find first character that is not a comma
  size_t start = s.find_first_not_of(',');
  // If none found, the string consists only of commas (or is empty)
  if (start == std::string::npos)
  {
    s.clear(); // string is all commas or empty
    return;
  }
  // Find last character that is not a comma
  size_t end = s.find_last_not_of(',');
  // Extract the substring from start to end (inclusive)
  s = s.substr(start, end - start + 1);
  return;
}

// 将模块内容输出到指定文件
void dumpModuleToFile(llvm::Module &M, const std::string &filename) {
    std::error_code ec;
    llvm::raw_fd_ostream outStream(filename, ec);
    if (ec) {
        llvm::errs() << "Cannot open output file: " << ec.message() << "\n";
        return;   // 可以根据需要改为抛出异常或返回错误码
    }
    M.print(outStream, nullptr);   // 输出LLVM IR
    outStream.close();             // 关闭文件（析构时也会关闭，但显式调用更安全）
}


// #include <string>
#include <sstream>
// #include <cctype>

// 去除字符串首尾空格（原地修改）
static inline void trim(std::string& s) {
    // 去除左侧空格
    s.erase(s.begin(), std::find_if(s.begin(), s.end(),
        [](unsigned char ch) { return !std::isspace(ch); }));
    // 去除右侧空格
    s.erase(std::find_if(s.rbegin(), s.rend(),
        [](unsigned char ch) { return !std::isspace(ch); }).base(), s.end());
}

// 判断 item 是否在分号分隔的列表 list 中（忽略每项前后的空格）
bool isItemInList(const std::string& item, const std::string& list) {
    if (list.empty()) return false;

    std::istringstream stream(list);
    std::string token;

    while (std::getline(stream, token, ';')) {
        trim(token);                       // 去掉首尾空格
        if (token == item) return true;    // 精确匹配
    }
    return false;
}

// Deterministic selection of N unique elements from a pool, using a seed.
std::vector<std::string> pickNPasses(const std::vector<std::string> &pool,
                                     unsigned N,
                                     unsigned seed)
{
    if (N == 0)
        return {};
    if (N >= pool.size())
        return pool; // return all if N is too large

    std::vector<size_t> indices(pool.size());
    std::iota(indices.begin(), indices.end(), 0);
    std::mt19937 rng(seed);
    std::shuffle(indices.begin(), indices.end(), rng);

    std::vector<std::string> result;
    result.reserve(N);
    for (unsigned i = 0; i < N; ++i)
    {
        result.push_back(pool[indices[i]]);
    }
    return std::move(result);
}