#ifndef SUBSTITUTION_H
#define SUBSTITUTION_H

#include "llvm/IR/PassManager.h"
using namespace llvm;
class Substitution : public llvm::PassInfoMixin<Substitution>
{
    // Obfuscation loop count (how many times to apply transformations)
    unsigned ObfuscationLoop;
    double ratio;

public:
    Substitution() : ObfuscationLoop(1),ratio(1.0) { srand(time(nullptr)); }
    explicit Substitution(unsigned Loop, double ratio) : ObfuscationLoop(Loop),ratio(ratio) {}

public:
    llvm::PreservedAnalyses run(llvm::Function &F, llvm::FunctionAnalysisManager &AM);

private:
    void substitute(BinaryOperator *BI);
    void substituteAdd(BinaryOperator *BI);
    void addNeg(BinaryOperator *BI);
    void addDoubleNeg(BinaryOperator *BI);
    void addRand(BinaryOperator *BI);
    void addRand2(BinaryOperator *BI);

    void substituteSub(BinaryOperator *BI);
    void subNeg(BinaryOperator *BI);
    void subRand(BinaryOperator *BI);
    void subRand2(BinaryOperator *BI);

    void substituteAnd(BinaryOperator *BI);
    void andSubstitute(BinaryOperator *BI);
    void andSubstituteRand(BinaryOperator *BI);

    void substituteOr(BinaryOperator *BI);
    void orSubstitute(BinaryOperator *BI);
    void orSubstituteRand(BinaryOperator *BI);

    void substituteXor(BinaryOperator *BI);
    void xorSubstitute(BinaryOperator *BI);
    void xorSubstituteRand(BinaryOperator *BI);
};

#endif
