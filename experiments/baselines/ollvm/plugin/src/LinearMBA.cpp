#include "LinearMBA.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instruction.h"
#include "llvm/Passes/PassBuilder.h"
#include "CryptoUtils.h"
#include "MBAMatrix.h"
#include <algorithm>
#include <map>
#include <random>
#include <vector>
#include "ObfuscationFilter.h"
#define DEBUG_TYPE "LinearMBA"

using namespace llvm;

STATISTIC(LinearMBA_static, "linear mba");

#define DEFINE_TERM_FUNC(ID)                                                   \
  Value *buildExpr##ID(IRBuilder<> &, Value *, Value *)
#define DEFINE_TERM_INFO(ID)                                                   \
  {{(TERM_##ID(0, 0)) & 1, (TERM_##ID(0, 1)) & 1, (TERM_##ID(1, 0)) & 1,       \
    (TERM_##ID(1, 1)) & 1},                                                    \
   buildExpr##ID}

#define TERM_0(x, y) x &y
DEFINE_TERM_FUNC(0);

#define TERM_1(x, y) x & ~y
DEFINE_TERM_FUNC(1);

#define TERM_2(x, y) x
DEFINE_TERM_FUNC(2);

#define TERM_3(x, y) ~x ^ y
DEFINE_TERM_FUNC(3);

#define TERM_4(x, y) y
DEFINE_TERM_FUNC(4);

#define TERM_5(x, y) x ^ y
DEFINE_TERM_FUNC(5);

#define TERM_6(x, y) x | y
DEFINE_TERM_FUNC(6);

#define TERM_7(x, y) ~(x | y)
DEFINE_TERM_FUNC(7);

#define TERM_8(x, y) ~(x ^ y)
DEFINE_TERM_FUNC(8);

#define TERM_9(x, y) ~y
DEFINE_TERM_FUNC(9);

#define TERM_10(x, y) x | ~y
DEFINE_TERM_FUNC(10);

#define TERM_11(x, y) ~x
DEFINE_TERM_FUNC(11);

#define TERM_12(x, y) ~x | y
DEFINE_TERM_FUNC(12);

#define TERM_13(x, y) ~(x & y)
DEFINE_TERM_FUNC(13);

#define TERM_TYPE_NUM 14


Value* buildExpr0(IRBuilder<>& IRB, Value* X, Value* Y) {
    return IRB.CreateAnd(X, Y);
}

Value* buildExpr1(IRBuilder<>& IRB, Value* X, Value* Y) {
    return IRB.CreateAnd(X, IRB.CreateNot(Y));
}

Value* buildExpr2(IRBuilder<>& IRB, Value* X, Value* Y) { return X; }

Value* buildExpr3(IRBuilder<>& IRB, Value* X, Value* Y) {
    return IRB.CreateXor(IRB.CreateNot(X), Y);
}

Value* buildExpr4(IRBuilder<>& IRB, Value* X, Value* Y) { return Y; }

Value* buildExpr5(IRBuilder<>& IRB, Value* X, Value* Y) {
    return IRB.CreateXor(X, Y);
}

Value* buildExpr6(IRBuilder<>& IRB, Value* X, Value* Y) {
    return IRB.CreateOr(X, Y);
}

Value* buildExpr7(IRBuilder<>& IRB, Value* X, Value* Y) {
    return IRB.CreateNot(IRB.CreateOr(X, Y));
}

Value* buildExpr8(IRBuilder<>& IRB, Value* X, Value* Y) {
    return IRB.CreateNot(IRB.CreateXor(X, Y));
}

Value* buildExpr9(IRBuilder<>& IRB, Value* X, Value* Y) {
    return IRB.CreateNot(Y);
}

Value* buildExpr10(IRBuilder<>& IRB, Value* X, Value* Y) {
    return IRB.CreateOr(X, IRB.CreateNot(Y));
}

Value* buildExpr11(IRBuilder<>& IRB, Value* X, Value* Y) {
    return IRB.CreateNot(X);
}

Value* buildExpr12(IRBuilder<>& IRB, Value* X, Value* Y) {
    return IRB.CreateOr(IRB.CreateNot(X), Y);
}

Value* buildExpr13(IRBuilder<>& IRB, Value* X, Value* Y) {
    return IRB.CreateNot(IRB.CreateAnd(X, Y));
}

vector<BitwiseTerm> TermType = {
    DEFINE_TERM_INFO(0),  DEFINE_TERM_INFO(1),  DEFINE_TERM_INFO(2),
    DEFINE_TERM_INFO(3),  DEFINE_TERM_INFO(4),  DEFINE_TERM_INFO(5),
    DEFINE_TERM_INFO(6),  DEFINE_TERM_INFO(7),  DEFINE_TERM_INFO(8),
    DEFINE_TERM_INFO(9),  DEFINE_TERM_INFO(10), DEFINE_TERM_INFO(11),
    DEFINE_TERM_INFO(12), DEFINE_TERM_INFO(13) };

// ========== New Pass Manager entry point ==========
PreservedAnalyses LinearMBA::run(Function& F, FunctionAnalysisManager& AM)
{
#ifdef MYDEBUG
    errs() << "[+] LinearMBA pass on file name: " << F.getParent()->getName() << "\n";
    errs() << "[+] LinearMBA pass on function name: " << F.getName() << "\n";
#endif
        if (!shouldObfuscate(F))
            return PreservedAnalyses::all();
        process(F);
    // The pass replaces instructions (Add/Sub) with MBA expressions,
    // so the function is modified.
    return PreservedAnalyses::none();
}

// ========== Remaining methods unchanged ==========

void LinearMBA::randomSelectTerms(std::vector<LinearMBATerm>& SelectedTerms)
{
    std::vector<BitwiseTerm*> Available;
    for (BitwiseTerm& BT : TermType) {
        bool B = false;
        for (auto Iter = SelectedTerms.begin(); Iter != SelectedTerms.end();
            Iter++) {
            if (Iter->TermInfo == &BT) {
                B = true;
                break;
            }
        }
        if (!B) {
            Available.push_back(&BT);
        }
    }
    std::shuffle(Available.begin(), Available.end(),
        std::mt19937{ std::random_device{}() });
    int Num = 5 - (int)SelectedTerms.size();
    for (int i = 0; i < Num; i++) {
        LinearMBATerm NewTerm = { Available[i], 0 };
        SelectedTerms.push_back(NewTerm);
    }
    LinearMBATerm LastTerm = { nullptr, 0 };
    SelectedTerms.push_back(LastTerm);
}

void LinearMBA::calcCoefficients(std::vector<LinearMBATerm>& SelectedTerms) 
{
    int Size = SelectedTerms.size();
    MBAMatrix Mat(4, Size);
    for (int i = 0; i < Size; i++) {
        for (int j = 0; j < 4; j++) {
            if (SelectedTerms[i].TermInfo != nullptr) {
                Mat.setElement(j, i, SelectedTerms[i].TermInfo->TruthTable[j]);
            }
            else {
                Mat.setElement(j, i, 1);
            }
        }
    }
    std::vector<int64_t> Result;
    Mat.solve(Result);
    for (int i = 0; i < Size; i++) {
        SelectedTerms[i].Coefficient = Result[i];
    }
}

Value* LinearMBA::buildLinearMBA(BinaryOperator* OriginalInsn, std::vector<LinearMBATerm>& Terms)
{
    IRBuilder<> IRB(OriginalInsn);
    std::shuffle(Terms.begin(), Terms.end(),
        std::mt19937{ std::random_device{}() });
    bool NSW = OriginalInsn->hasNoSignedWrap();
    bool NUW = OriginalInsn->hasNoUnsignedWrap();
    Value* X = OriginalInsn->getOperand(0), * Y = OriginalInsn->getOperand(1);
    Value* Expr = nullptr;
    for (LinearMBATerm& Term : Terms) {
        if (Term.Coefficient == 0) {
            continue;
        }
        Value* TermVal = nullptr;
        if (Term.TermInfo != nullptr) {
            TermVal = Term.TermInfo->Builder(IRB, X, Y);
        }
        else {
            TermVal = ConstantInt::getSigned(X->getType(), -1);
        }
        Value* Mul = ConstantInt::getSigned(X->getType(), Term.Coefficient);
        TermVal = IRB.CreateMul(Mul, TermVal, "", false, false);
        // TermVal = IRB.CreateMul(Mul, TermVal, "", NUW, NSW);
        if (Expr != nullptr) {
            Expr = IRB.CreateAdd(Expr, TermVal, "", false, false);
            // Expr = IRB.CreateAdd(Expr, TermVal, "", NUW, NSW);
        }
        else {
            Expr = TermVal;
        }
    }
    return Expr;
}

bool LinearMBA::processAt(Instruction& Insn) 
{
    std::vector<LinearMBATerm> TermsSelected;
    Value* Result = nullptr;

    // Seed with a real random value (if available)
    std::random_device rd;
    std::mt19937 gen(rd());

    // Distribution over [0, 1) – the upper bound is exclusive
    std::uniform_real_distribution<double> dis(0.0, 1.0);
    double random_double = dis(gen);
    if(random_double > ratio)
        return false;

    if (isa<BinaryOperator>(Insn)) 
    {
        BinaryOperator& BI = cast<BinaryOperator>(Insn);
        switch (BI.getOpcode()) {
        case BinaryOperator::Add:
            TermsSelected.push_back({ &TermType[2], 0 });
            TermsSelected.push_back({ &TermType[4], 0 });
            randomSelectTerms(TermsSelected);
            calcCoefficients(TermsSelected);
            TermsSelected[0].Coefficient += 1;
            TermsSelected[1].Coefficient += 1;
            Result = buildLinearMBA(&BI, TermsSelected);
            break;
        case BinaryOperator::Sub:
            TermsSelected.push_back({ &TermType[2], 0 });
            TermsSelected.push_back({ &TermType[4], 0 });
            randomSelectTerms(TermsSelected);
            calcCoefficients(TermsSelected);
            TermsSelected[0].Coefficient += 1;
            TermsSelected[1].Coefficient -= 1;
            Result = buildLinearMBA(&BI, TermsSelected);
            break;
        default:
            break;
        }
    }
    if (Result != nullptr) {
        Insn.replaceAllUsesWith(Result);
        return true;
    }
    else {
        return false;
    }
}

void LinearMBA::process(Function& F) 
{
    std::vector<Instruction*> ToRemove;
    for (BasicBlock& BB : F) 
    {
        for (Instruction& I : BB) 
        {
            if (processAt(I)) 
            {
                ToRemove.push_back(&I);
            }
        }
    }
    for (Instruction* I : ToRemove) {
        I->eraseFromParent();
    }
}