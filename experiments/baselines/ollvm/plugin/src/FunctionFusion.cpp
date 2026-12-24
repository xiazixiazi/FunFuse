#include "llvm/ADT/Statistic.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Type.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/ValueMapper.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/IR/Verifier.h"
#include "llvm/IR/DebugInfo.h"
#include "llvm/Support/FileSystem.h"

#include <map>
#include <set>
#include <vector>
#include "Utils.h"
#include "ObfuscationFilter.h"
// #include "FunctionFusion_new.h"

using namespace llvm;

// cl::opt<std::string> Func1Name("func1", cl::desc("<first function to fuse>"), cl::init("fused_function"));
// cl::opt<std::string> Func2Name("func2", cl::desc("<second function to fuse>"), cl::init("fused_function"));

static bool hasInternalLinkage(const Function &F)
{
    return F.getLinkage() == GlobalValue::InternalLinkage;
}

static std::vector<std::pair<Function *, Function *>> generateFunctionPairs(Module &M)
{

    // Step 1: Collect candidate functions
    std::vector<Function *> candidates;
    for (Function &F : M)
    {
        // Must have a body
        if (F.isDeclaration())
            continue;
        // Only internal linkage — external symbols must stay intact
        // so other modules can still find them at link time
        if (!hasInternalLinkage(F))
            continue;
        // Exclude LLVM intrinsics, linkonce_odr, etc.
        if (!isUserImplementedFunction(&F))
            continue;
        if (has_indirectbr(F))
            continue;
        // Don't re-fuse already fused functions
        if (F.getName().startswith("fused_"))
            continue;
        // Skip dead code — no call sites to update means fusion is pointless
        if (F.use_empty())
            continue;
        if (!F.getName().endswith("_splitFlag"))
            continue;

        candidates.push_back(&F);
    }

    if (candidates.size() < 2)
        return {};

    // Step 2: Shuffle for unpredictability (Fisher-Yates via CSPRNG)
    for (size_t i = candidates.size() - 1; i > 0; i--)
    {
        size_t j = getRandomNumber() % (i + 1);
        std::swap(candidates[i], candidates[j]);
    }

    // Step 3: Pair adjacent elements
    std::vector<std::pair<Function *, Function *>> pairs;
    for (size_t i = 0; i + 1 < candidates.size(); i += 2)
        pairs.push_back({candidates[i], candidates[i + 1]});
    // If odd number, the last candidate is left unpaired

    return pairs;
}

void removeZeroExtAttributes(Function *func)
{
    AttributeList attrs = func->getAttributes();
    LLVMContext &context = func->getContext();
    bool changed = false;

    // Remove return attribute 'zeroext'
    if (attrs.hasRetAttr(Attribute::ZExt))
    {
        attrs = attrs.removeRetAttribute(context, Attribute::ZExt);
        changed = true;
    }

    // Remove function attribute 'zeroext'
    if (attrs.hasFnAttr(Attribute::ZExt))
    {
        attrs = attrs.removeFnAttribute(context, Attribute::ZExt);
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

// 打印 ValueToValueMapTy 的内容
void printValueMap(const ValueToValueMapTy &VMap)
{
    errs() << "=== ValueToValueMapTy context ===\n";
    if (VMap.empty())
    {
        errs() << "(null)\n";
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
            // 打印原值和新值（最多打印前30字符，避免太长）
            std::string OldStr, NewStr;
            raw_string_ostream OS1(OldStr), OS2(NewStr);
            Old->printAsOperand(OS1);
            New->printAsOperand(OS2);

            // 限制长度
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

struct FunctionFusion : public PassInfoMixin<FunctionFusion>
{

    // 参数匹配信息结构
    struct ParamMatchInfo
    {
        Value *mergedParam;          // 融合后的参数
        Instruction::CastOps castOp; // 需要的转换操作
        Type *originalType;          // 原始类型

        // 添加默认构造函数
        ParamMatchInfo() : mergedParam(nullptr), castOp(Instruction::BitCast), originalType(nullptr) {}

        ParamMatchInfo(Value *param, Instruction::CastOps op, Type *type)
            : mergedParam(param), castOp(op), originalType(type) {}
    };

    // 返回值统一信息
    struct ReturnUnificationInfo
    {
        Type *unifiedType;
        bool needsExtraction;
        int extractionIndex; // 对于结构体类型，指定提取哪个字段
    };

    // 函数融合信息
    struct FusionInfo
    {
        Function *fusedFunc;
        std::map<Argument *, ParamMatchInfo> func1ParamMap;
        std::map<Argument *, ParamMatchInfo> func2ParamMap;
        Argument *ctrlParam;
        ReturnUnificationInfo retUnificationInfo;
    };

    PreservedAnalyses run(Module &M, ModuleAnalysisManager &AM);
    //     {
    // #ifdef MYDEBUG
    //         errs() << "[FunctionFusion] file_name: " << M.getName() << "\n";
    // #endif
    //         auto pairs = generateFunctionPairs(M);

    //         if (pairs.empty())
    //         {
    // #ifdef MYDEBUG
    //             errs() << "[FunctionFusion] No suitable function pairs found in module\n";
    // #endif
    //             return PreservedAnalyses::all();
    //         }

    //         bool changed = false;
    //         for (auto &pair : pairs)
    //         {
    //             Function *func1 = pair.first;
    //             Function *func2 = pair.second;

    // #ifdef MYDEBUG
    //             errs() << "[FunctionFusion] Fusing: " << func1->getName()
    //                    << " + " << func2->getName() << "\n";
    // #endif

    //             // 这里假设我们要融合的函数是 func1 和 func2
    //             // Function *func1 = M.getFunction(Func1Name);
    //             // Function *func2 = M.getFunction(Func2Name);

    //             if (!func1 || !func2)
    //             {
    //                 errs() << "找不到要融合的函数\n";
    //                 return PreservedAnalyses::all();
    //             }

    //             // 步骤1: 融合参数
    //             FusionInfo fusionInfo = fuseParameters(M, func1, func2);

    //             if (!fusionInfo.fusedFunc)
    //             {
    //                 errs() << "参数融合失败\n";
    //                 return PreservedAnalyses::all();
    //             }

    //             // 步骤2: 创建融合函数体
    //             if (!createFusedFunctionBody(M, fusionInfo, func1, func2))
    //             {
    //                 errs() << "函数体创建失败\n";
    //                 fusionInfo.fusedFunc->eraseFromParent();
    //                 return PreservedAnalyses::all();
    //             }

    //             // 步骤3: 更新调用点
    //             updateCallSites(M, fusionInfo, func1, func2);

    //             func1->eraseFromParent();
    //             func2->eraseFromParent();
    //             assert(!verifyModule(M, &errs()) && "Module is broken after transformation");
    //             changed =true;
    //         }
    //         // std::error_code EC;
    //         // raw_fd_ostream OS("/home/test/my_lib/func_funsion/lunwen/func_fusion_process_pass_test/input_dir/basename_temp.ll", EC, sys::fs::OF_Text);
    //         // M.print(OS, nullptr); // 打印模块到文件
    //         // OS.flush();
    //         // outs() << M << "\n";
    //         return changed?PreservedAnalyses::none():PreservedAnalyses::all();
    //     }

    // void cleanupFunctionAttributes(Function *F)
    // {

    //     llvm::AttrBuilder builder(F->getContext());
    //     builder.addAttribute(llvm::Attribute::ZExt);
    //     builder.addAttribute(llvm::Attribute::SExt);

    //     llvm::AttrBuilder builder1(F->getContext());
    //     builder.addAttribute(llvm::Attribute::NoUnwind);
    //     builder.addAttribute(llvm::Attribute::ReadNone);
    //     builder.addAttribute(llvm::Attribute::ReadOnly);
    //     // 移除可能不兼容的属性
    //     F->removeAttributes(AttributeList::ReturnIndex,
    //                         builder);

    //     F->removeAttributes(AttributeList::FunctionIndex,
    //                         builder1);

    //     // 对于复杂返回类型，确保没有返回属性
    //     if (F->getReturnType()->isStructTy())
    //     {
    //         F->removeAttributes(AttributeList::ReturnIndex, AttributeFuncs::typeIncompatible(F->getReturnType()));
    //     }
    // }

    // 确定统一的返回类型
    ReturnUnificationInfo unifyReturnTypes(Type *retType1, Type *retType2, LLVMContext &context)
    {
        ReturnUnificationInfo info;

        // 1. 相同类型
        if (retType1 == retType2)
        {
            info.unifiedType = retType1;
            info.needsExtraction = false;
            return info;
        }

        // 2. 一个void，另一个非void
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

        // 3. 整数类型
        if (retType1->isIntegerTy() && retType2->isIntegerTy())
        {
            IntegerType *int1 = cast<IntegerType>(retType1);
            IntegerType *int2 = cast<IntegerType>(retType2);

            // 选择较宽的整数类型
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

        // 4. 指针类型 - 使用第一个函数的类型
        if (retType1->isPointerTy() && retType2->isPointerTy())
        {
            info.unifiedType = retType1;
            info.needsExtraction = false;
            return info;
        }

        // 5. 浮点类型
        if (retType1->isFloatingPointTy() && retType2->isFloatingPointTy())
        {
            // 选择精度较高的类型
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

        // 6. 其他情况 - 使用结构体包装
        info.unifiedType = StructType::get(context, {retType1, retType2});
        info.needsExtraction = true;

        // 3. 对于复杂类型（如 {i8*, i1}），直接使用结构体类型
        // 不要尝试转换为其他类型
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
        //     info.extractionIndex = 0; // 根据实际情况调整
        // }

        return info;
    }

    FusionInfo fuseParameters(Module &M, Function *func1, Function *func2)
    {
        FusionInfo info;
        info.fusedFunc = nullptr;
        info.ctrlParam = nullptr;

        // Twine fusedName = Twine(func1->getName()) + Twine("_") + Twine(func2->getName())+Twine("_fused");

        StringRef func1_name = func1->getName();
        StringRef func2_name = func2->getName();
        std::string fusion_func_name = func1_name.str() + "_vs_" + func2_name.str() + "_fusion";

        // 确定返回类型统一方案
        info.retUnificationInfo = unifyReturnTypes(
            func1->getReturnType(), func2->getReturnType(), M.getContext());

        // 创建融合后的函数类型
        std::vector<Type *> paramTypes;
        std::map<Argument *, ParamMatchInfo> func1Map;
        std::map<Argument *, ParamMatchInfo> func2Map;
        std::map<Argument *, char> func1Map_index;
        std::map<Argument *, char> func2Map_index;
        unsigned char common_index = 0;
        unsigned char func1_uncommon_index = 0;
        unsigned char func2_uncommon_index = 0;

        // 修复: 正确初始化参数列表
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

        // 步骤1: 匹配完全相同类型的参数
        matchExactTypeParams(func1Params, func2Params, paramTypes, func1Map, func2Map, func1Map_index, func2Map_index);

        // 步骤2: 匹配整数类型参数
        matchIntegerTypeParams(func1Params, func2Params, paramTypes, func1Map, func2Map, func1Map_index, func2Map_index);

        // 步骤3: 匹配浮点类型参数
        matchFloatTypeParams(func1Params, func2Params, paramTypes, func1Map, func2Map, func1Map_index, func2Map_index);

        // 步骤4: 匹配指针类型参数
        matchPointerTypeParams(func1Params, func2Params, paramTypes, func1Map, func2Map, func1Map_index, func2Map_index);

        // common_index = paramTypes.size();

        // 步骤5: 添加剩余参数
        addRemainingParams(func1Params, func2Params, paramTypes, func1Map, func2Map, func1Map_index, func2Map_index);

        // func1_uncommon_index = func1Params.size();
        // func2_uncommon_index = func2Params.size();

        // 添加控制位参数
        paramTypes.push_back(Type::getInt1Ty(M.getContext()));

        // 创建融合函数
        FunctionType *fusedFuncType = FunctionType::get(
            info.retUnificationInfo.unifiedType, paramTypes, false);

        info.fusedFunc = Function::Create(
            fusedFuncType, func1->getLinkage(), fusion_func_name, &M);

        // 设置参数名称
        unsigned idx = 0;
        for (auto &arg : info.fusedFunc->args())
        {
            if (idx < paramTypes.size() - 1)
            {
                arg.setName("param_" + std::to_string(idx));
            }
            else
            {
                arg.setName("ctrl_flag");
                info.ctrlParam = &arg;
            }
            idx++;
        }

        // 更新映射信息中的参数指针
        updateParamMappings(info.fusedFunc, func1Map, func2Map, func1Map_index, func2Map_index);

        info.func1ParamMap = func1Map;
        info.func2ParamMap = func2Map;

        return info;
    }

    void matchExactTypeParams(
        std::vector<Argument *> &func1Params,
        std::vector<Argument *> &func2Params,
        std::vector<Type *> &paramTypes,
        std::map<Argument *, ParamMatchInfo> &func1Map,
        std::map<Argument *, ParamMatchInfo> &func2Map,
        std::map<Argument *, char> &func1Map_index,
        std::map<Argument *, char> &func2Map_index)
    {

        auto it1 = func1Params.begin();
        while (it1 != func1Params.end())
        {
            auto it2 = func2Params.begin();
            bool found = false;

            while (it2 != func2Params.end())
            {
                if ((*it1)->getType() == (*it2)->getType())
                {
                    // 创建新参数
                    paramTypes.push_back((*it1)->getType());

                    // 记录匹配信息 - 使用 emplace 而不是 operator[]
                    func1Map.emplace(*it1, ParamMatchInfo(nullptr, Instruction::BitCast, (*it1)->getType()));
                    func2Map.emplace(*it2, ParamMatchInfo(nullptr, Instruction::BitCast, (*it2)->getType()));

                    func1Map_index.emplace(*it1, paramTypes.size() - 1);
                    func2Map_index.emplace(*it2, paramTypes.size() - 1);

                    // 从列表中移除
                    it1 = func1Params.erase(it1);
                    it2 = func2Params.erase(it2);
                    found = true;
                    break;
                }
                else
                {
                    ++it2;
                }
            }

            if (!found)
            {
                ++it1;
            }
        }
    }

    void matchIntegerTypeParams(
        std::vector<Argument *> &func1Params,
        std::vector<Argument *> &func2Params,
        std::vector<Type *> &paramTypes,
        std::map<Argument *, ParamMatchInfo> &func1Map,
        std::map<Argument *, ParamMatchInfo> &func2Map,
        std::map<Argument *, char> &func1Map_index,
        std::map<Argument *, char> &func2Map_index)
    {

        // 收集整数类型参数
        std::vector<Argument *> func1IntParams;
        std::vector<Argument *> func2IntParams;

        for (auto it = func1Params.begin(); it != func1Params.end();)
        {
            if ((*it)->getType()->isIntegerTy())
            {
                func1IntParams.push_back(*it);
                it = func1Params.erase(it);
            }
            else
            {
                ++it;
            }
        }

        for (auto it = func2Params.begin(); it != func2Params.end();)
        {
            if ((*it)->getType()->isIntegerTy())
            {
                func2IntParams.push_back(*it);
                it = func2Params.erase(it);
            }
            else
            {
                ++it;
            }
        }

        // 匹配整数参数
        auto it1 = func1IntParams.begin();
        while (it1 != func1IntParams.end())
        {
            auto it2 = func2IntParams.begin();
            bool found = false;

            while (it2 != func2IntParams.end())
            {
                IntegerType *type1 = cast<IntegerType>((*it1)->getType());
                IntegerType *type2 = cast<IntegerType>((*it2)->getType());

                // 选择较大的类型作为融合参数类型
                Type *fusedType = type1->getBitWidth() > type2->getBitWidth() ? type1 : type2;

                paramTypes.push_back(fusedType);

                // 确定转换操作
                Instruction::CastOps castOp1 = type1 == fusedType ? Instruction::BitCast : Instruction::ZExt;
                Instruction::CastOps castOp2 = type2 == fusedType ? Instruction::BitCast : Instruction::ZExt;

                func1Map.emplace(*it1, ParamMatchInfo(nullptr, castOp1, (*it1)->getType()));
                func2Map.emplace(*it2, ParamMatchInfo(nullptr, castOp2, (*it2)->getType()));

                func1Map_index.emplace(*it1, paramTypes.size() - 1);
                func2Map_index.emplace(*it2, paramTypes.size() - 1);

                it1 = func1IntParams.erase(it1);
                it2 = func2IntParams.erase(it2);
                found = true;
                break;
            }

            if (!found)
            {
                ++it1;
            }
        }

        // 将未匹配的整数参数添加回原列表
        func1Params.insert(func1Params.end(), func1IntParams.begin(), func1IntParams.end());
        func2Params.insert(func2Params.end(), func2IntParams.begin(), func2IntParams.end());
    }

    void matchFloatTypeParams(
        std::vector<Argument *> &func1Params,
        std::vector<Argument *> &func2Params,
        std::vector<Type *> &paramTypes,
        std::map<Argument *, ParamMatchInfo> &func1Map,
        std::map<Argument *, ParamMatchInfo> &func2Map,
        std::map<Argument *, char> &func1Map_index,
        std::map<Argument *, char> &func2Map_index)
    {

        // 收集浮点类型参数
        std::vector<Argument *> func1FloatParams;
        std::vector<Argument *> func2FloatParams;

        for (auto it = func1Params.begin(); it != func1Params.end();)
        {
            Type *argType = (*it)->getType();
            if (argType->isFloatTy() || argType->isDoubleTy())
            {
                func1FloatParams.push_back(*it);
                it = func1Params.erase(it);
            }
            else
            {
                ++it;
            }
        }

        for (auto it = func2Params.begin(); it != func2Params.end();)
        {
            Type *argType = (*it)->getType();
            if (argType->isFloatTy() || argType->isDoubleTy())
            {
                func2FloatParams.push_back(*it);
                it = func2Params.erase(it);
            }
            else
            {
                ++it;
            }
        }

        // 匹配浮点参数
        auto it1 = func1FloatParams.begin();
        while (it1 != func1FloatParams.end())
        {
            auto it2 = func2FloatParams.begin();
            bool found = false;

            while (it2 != func2FloatParams.end())
            {
                Type *type1 = (*it1)->getType();
                Type *type2 = (*it2)->getType();

                // 选择精度较高的类型作为融合参数类型
                Type *fusedType = type1->isDoubleTy() || type2->isDoubleTy() ? Type::getDoubleTy(type1->getContext()) : Type::getFloatTy(type1->getContext());

                paramTypes.push_back(fusedType);

                // 确定转换操作
                Instruction::CastOps castOp1 = type1 == fusedType ? Instruction::BitCast : Instruction::FPExt;
                Instruction::CastOps castOp2 = type2 == fusedType ? Instruction::BitCast : Instruction::FPExt;

                func1Map.emplace(*it1, ParamMatchInfo(nullptr, castOp1, type1));
                func2Map.emplace(*it2, ParamMatchInfo(nullptr, castOp2, type2));
                func1Map_index.emplace(*it1, paramTypes.size() - 1);
                func2Map_index.emplace(*it2, paramTypes.size() - 1);

                it1 = func1FloatParams.erase(it1);
                it2 = func2FloatParams.erase(it2);
                found = true;
                break;
            }

            if (!found)
            {
                ++it1;
            }
        }

        // 将未匹配的浮点参数添加回原列表
        func1Params.insert(func1Params.end(), func1FloatParams.begin(), func1FloatParams.end());
        func2Params.insert(func2Params.end(), func2FloatParams.begin(), func2FloatParams.end());
    }

    void matchPointerTypeParams(
        std::vector<Argument *> &func1Params,
        std::vector<Argument *> &func2Params,
        std::vector<Type *> &paramTypes,
        std::map<Argument *, ParamMatchInfo> &func1Map,
        std::map<Argument *, ParamMatchInfo> &func2Map,
        std::map<Argument *, char> &func1Map_index,
        std::map<Argument *, char> &func2Map_index)
    {

        // 收集指针类型参数
        std::vector<Argument *> func1PtrParams;
        std::vector<Argument *> func2PtrParams;

        for (auto it = func1Params.begin(); it != func1Params.end();)
        {
            if ((*it)->getType()->isPointerTy())
            {
                func1PtrParams.push_back(*it);
                it = func1Params.erase(it);
            }
            else
            {
                ++it;
            }
        }

        for (auto it = func2Params.begin(); it != func2Params.end();)
        {
            if ((*it)->getType()->isPointerTy())
            {
                func2PtrParams.push_back(*it);
                it = func2Params.erase(it);
            }
            else
            {
                ++it;
            }
        }

        // 匹配指针参数
        auto it1 = func1PtrParams.begin();
        while (it1 != func1PtrParams.end())
        {
            auto it2 = func2PtrParams.begin();
            bool found = false;

            while (it2 != func2PtrParams.end())
            {
                Type *type1 = (*it1)->getType();
                Type *type2 = (*it2)->getType();

                // 使用第二个函数的指针类型作为融合参数类型
                paramTypes.push_back(type2);

                // 记录匹配信息
                func1Map.emplace(*it1, ParamMatchInfo(nullptr, Instruction::BitCast, type1));
                func2Map.emplace(*it2, ParamMatchInfo(nullptr, Instruction::BitCast, type2));
                func1Map_index.emplace(*it1, paramTypes.size() - 1);
                func2Map_index.emplace(*it2, paramTypes.size() - 1);

                it1 = func1PtrParams.erase(it1);
                it2 = func2PtrParams.erase(it2);
                found = true;
                break;
            }

            if (!found)
            {
                ++it1;
            }
        }

        // 将未匹配的指针参数添加回原列表
        func1Params.insert(func1Params.end(), func1PtrParams.begin(), func1PtrParams.end());
        func2Params.insert(func2Params.end(), func2PtrParams.begin(), func2PtrParams.end());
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
        // 添加 func1 的剩余参数
        for (auto arg : func1Params)
        {
            paramTypes.push_back(arg->getType());
            func1Map.emplace(arg, ParamMatchInfo(nullptr, Instruction::BitCast, arg->getType()));
            func1Map_index.emplace(arg, paramTypes.size() - 1);
        }

        // 添加 func2 的剩余参数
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

        // 创建一个临时列表，按顺序存储融合函数的参数（不包括控制参数）
        std::vector<Argument *> fusedParams;
        unsigned idx = 0;
        for (auto &arg : fusedFunc->args())
        {
            if (idx >= fusedFunc->arg_size() - 1)
                break; // 跳过控制参数
            fusedParams.push_back(&arg);
            idx++;
        }

        // 为 func1Map 中的参数分配融合参数
        unsigned fusedIdx = 0;
        for (auto &pair : func1Map)
        {
            if (pair.second.mergedParam == nullptr && fusedIdx < fusedParams.size())
            {

                pair.second.mergedParam = fusedParams[func1Map_index[pair.first]];
                fusedIdx++;
            }
        }

        // 为 func2Map 中的参数分配融合参数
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

        // 检查是否所有参数都已正确分配
        for (auto &pair : func1Map)
        {
            if (pair.second.mergedParam == nullptr)
            {
                errs() << "警告: func1 参数未正确映射到融合参数\n";
            }
            // errs() << *pair.first << "\n";
            // errs() << *pair.second.mergedParam << "\n";
        }

        for (auto &pair : func2Map)
        {
            if (pair.second.mergedParam == nullptr)
            {
                errs() << "警告: func2 参数未正确映射到融合参数\n";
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

        // 更新映射中的参数指针
        unsigned idx = 0;
        for (auto &arg : fusedFunc->args())
        {
            if (idx >= fusedFunc->arg_size() - 1)
                break; // 跳过控制参数

            // 更新 func1Map
            for (auto &pair : func1Map)
            {
                if (pair.second.mergedParam == nullptr)
                {
                    pair.second.mergedParam = &arg;
                    break;
                }
            }

            // 更新 func2Map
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

    bool createFusedFunctionBody(
        Module &M, FusionInfo &info, Function *func1, Function *func2)
    {

        // 创建基本块
        BasicBlock *entryBB = BasicBlock::Create(M.getContext(), "", info.fusedFunc);
        BasicBlock *func1BB = BasicBlock::Create(M.getContext(), "", info.fusedFunc);
        BasicBlock *func2BB = BasicBlock::Create(M.getContext(), "", info.fusedFunc);
        BasicBlock *exitBB = BasicBlock::Create(M.getContext(), "", info.fusedFunc);
        // BasicBlock *entryBB = BasicBlock::Create(M.getContext(), "entry", info.fusedFunc);
        // BasicBlock *func1BB = BasicBlock::Create(M.getContext(), "func1_body", info.fusedFunc);
        // BasicBlock *func2BB = BasicBlock::Create(M.getContext(), "func2_body", info.fusedFunc);
        // BasicBlock *exitBB = BasicBlock::Create(M.getContext(), "exit", info.fusedFunc);

        IRBuilder<> builder(entryBB);

        // 根据控制位选择分支
        Value *ctrlFlag = info.ctrlParam;
        builder.CreateCondBr(ctrlFlag, func2BB, func1BB);

        // 处理 func1 分支
        builder.SetInsertPoint(func1BB);
        ValueToValueMapTy vmap;

        // 创建参数映射
        for (auto &arg : func1->args())
        {
            auto it = info.func1ParamMap.find(&arg);
            if (it != info.func1ParamMap.end())
            {
                Value *param = it->second.mergedParam;
                // 应用类型转换
                if (it->second.castOp != Instruction::BitCast ||
                    param->getType() != it->second.originalType)
                {
                    // 需要类型转换 - 注意：这里的转换操作是反向的
                    // 例如，在函数内部我们需要将 i32 截断为 i8
                    // 那么在调用处我们需要将 i8 扩展为 i32
                    Instruction::CastOps reverseCastOp = Instruction::BitCast;

                    switch (it->second.castOp)
                    {
                    case Instruction::Trunc:
                        // 内部需要截断，调用处需要扩展
                        reverseCastOp = Instruction::ZExt;
                        break;
                    case Instruction::ZExt:
                        // 内部需要扩展，调用处需要截断
                        reverseCastOp = Instruction::Trunc;
                        break;
                    case Instruction::SExt:
                        // 内部需要符号扩展，调用处需要截断
                        reverseCastOp = Instruction::Trunc;
                        break;
                    case Instruction::FPExt:
                        // 内部需要浮点扩展，调用处需要截断
                        reverseCastOp = Instruction::FPTrunc;
                        break;
                    case Instruction::FPTrunc:
                        // 内部需要浮点截断，调用处需要扩展
                        reverseCastOp = Instruction::FPExt;
                        break;
                    default:
                        // 其他情况使用位转换
                        reverseCastOp = Instruction::BitCast;
                        break;
                    }
                    param = builder.CreateCast(reverseCastOp, param, it->second.originalType);
                }
                vmap[&arg] = param;
            }
        }

        // 克隆 func1 的函数体
        SmallVector<ReturnInst *, 8> returns1;
        CloneFunctionInto(info.fusedFunc, func1, vmap, CloneFunctionChangeType::LocalChangesOnly, returns1, "_func1");

        // 处理返回指令
        for (ReturnInst *ret : returns1)
        {
            IRBuilder<> retBuilder(ret);
            Value *retValue = ret->getReturnValue();

            // 处理返回值统一
            if (info.retUnificationInfo.needsExtraction)
            {
                // 对于结构体返回类型，创建结构体并插入返回值
                Value *structValue = UndefValue::get(info.retUnificationInfo.unifiedType);
                structValue = retBuilder.CreateInsertValue(structValue, retValue, 0);
                // 为另一个字段设置默认值
                Type *otherType = cast<StructType>(info.retUnificationInfo.unifiedType)->getElementType(1);
                Value *defaultVal = Constant::getNullValue(otherType);
                structValue = retBuilder.CreateInsertValue(structValue, defaultVal, 1);
                retBuilder.CreateRet(structValue);
            }
            else if (retValue)
            {
                // 需要类型转换
                if (retValue->getType() != info.retUnificationInfo.unifiedType)
                {
                    // 处理类型转换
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
                // void 返回值，但统一类型非void，创建默认返回值
                // Value *defaultRet = Constant::getNullValue(info.retUnificationInfo.unifiedType);
                // ReturnInst * aa=retBuilder.CreateRet(defaultRet);

                Type *unifiedType = info.retUnificationInfo.unifiedType;

                if (unifiedType->isVoidTy())
                {
                    // 函数统一返回 void → 不能返回值
                    retBuilder.CreateRetVoid();
                }
                else
                {
                    // 返回非 void 类型 → 返回零值
                    Value *defaultRet = Constant::getNullValue(unifiedType);
                    retBuilder.CreateRet(defaultRet);
                }
            }
            ret->eraseFromParent();
        }

        // 使用：
        BasicBlock *ClonedEntry1 = getClonedEntryBlock(func1, vmap);

        if (!ClonedEntry1)
        {
            errs() << "find the clone entry block1 failed " << ClonedEntry1->getName() << "\n";
        }

        builder.SetInsertPoint(func1BB);
        // 2. 创建无条件跳转到 ClonedEntry1
        builder.CreateBr(ClonedEntry1);

        // 处理 func2 分支
        builder.SetInsertPoint(func2BB);
        vmap.clear();

        // 创建参数映射
        for (auto &arg : func2->args())
        {
            auto it = info.func2ParamMap.find(&arg);
            if (it != info.func2ParamMap.end())
            {
                Value *param = it->second.mergedParam;
                // outs() << *param << "\n";
                // 应用类型转换
                if (it->second.castOp != Instruction::BitCast ||
                    param->getType() != it->second.originalType)
                {
                    // 需要类型转换 - 注意：这里的转换操作是反向的
                    // 例如，在函数内部我们需要将 i32 截断为 i8
                    // 那么在调用处我们需要将 i8 扩展为 i32
                    Instruction::CastOps reverseCastOp = Instruction::BitCast;

                    switch (it->second.castOp)
                    {
                    case Instruction::Trunc:
                        // 内部需要截断，调用处需要扩展
                        reverseCastOp = Instruction::ZExt;
                        break;
                    case Instruction::ZExt:
                        // 内部需要扩展，调用处需要截断
                        reverseCastOp = Instruction::Trunc;
                        break;
                    case Instruction::SExt:
                        // 内部需要符号扩展，调用处需要截断
                        reverseCastOp = Instruction::Trunc;
                        break;
                    case Instruction::FPExt:
                        // 内部需要浮点扩展，调用处需要截断
                        reverseCastOp = Instruction::FPTrunc;
                        break;
                    case Instruction::FPTrunc:
                        // 内部需要浮点截断，调用处需要扩展
                        reverseCastOp = Instruction::FPExt;
                        break;
                    default:
                        // 其他情况使用位转换
                        reverseCastOp = Instruction::BitCast;
                        break;
                    }
                    param = builder.CreateCast(reverseCastOp, param, it->second.originalType);
                    // param = builder.CreateCast(it->second.castOp, param, it->second.originalType);
                }
                vmap[&arg] = param;
            }
        }

        // 克隆 func2 的函数体
        SmallVector<ReturnInst *, 8> returns2;
        CloneFunctionInto(info.fusedFunc, func2, vmap, CloneFunctionChangeType::LocalChangesOnly, returns2, "_func2");

        removeZeroExtAttributes(info.fusedFunc);
        // info.fusedFunc->setAttributes(AttributeList());

        // 处理返回指令
        for (ReturnInst *ret : returns2)
        {
            IRBuilder<> retBuilder(ret);
            Value *retValue = ret->getReturnValue();

            // 处理返回值统一
            if (info.retUnificationInfo.needsExtraction)
            {
                // 对于结构体返回类型，创建结构体并插入返回值
                Value *structValue = UndefValue::get(info.retUnificationInfo.unifiedType);
                // 为第一个字段设置默认值
                Type *otherType = cast<StructType>(info.retUnificationInfo.unifiedType)->getElementType(0);
                Value *defaultVal = Constant::getNullValue(otherType);
                structValue = retBuilder.CreateInsertValue(structValue, defaultVal, 0);
                // 插入第二个字段的实际返回值
                structValue = retBuilder.CreateInsertValue(structValue, retValue, 1);
                retBuilder.CreateRet(structValue);
            }
            else if (retValue)
            {
                // 需要类型转换
                if (retValue->getType() != info.retUnificationInfo.unifiedType)
                {
                    // 处理类型转换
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
                // void 返回值，但统一类型非void，创建默认返回值
                // Value *defaultRet = Constant::getNullValue(info.retUnificationInfo.unifiedType);
                // retBuilder.CreateRet(defaultRet);

                Type *unifiedType = info.retUnificationInfo.unifiedType;

                if (unifiedType->isVoidTy())
                {
                    // 函数统一返回 void → 不能返回值
                    retBuilder.CreateRetVoid();
                }
                else
                {
                    // 返回非 void 类型 → 返回零值
                    Value *defaultRet = Constant::getNullValue(unifiedType);
                    retBuilder.CreateRet(defaultRet);
                }
            }

            ret->eraseFromParent();
        }

        // 使用：
        BasicBlock *ClonedEntry2 = getClonedEntryBlock(func2, vmap);
        if (!ClonedEntry2)
        {
            errs() << "find the clone entry block2 failed " << ClonedEntry2->getName() << "\n";
        }

        builder.SetInsertPoint(func2BB);
        // 2. 创建无条件跳转到 ClonedEntry1
        builder.CreateBr(ClonedEntry2);

        // 创建退出块
        builder.SetInsertPoint(exitBB);

        // 如果两个分支都没有返回值，但统一类型非void，创建默认返回值
        if (!info.retUnificationInfo.unifiedType->isVoidTy())
        {
            Value *defaultRet = Constant::getNullValue(info.retUnificationInfo.unifiedType);
            builder.CreateRet(defaultRet);
        }
        else
        {
            builder.CreateRetVoid();
        }
        // Strip debug info from the fused function.  CloneFunctionInto carries
        // over debug metadata from both source functions, which produces
        // conflicting !dbg attachments — a function must have a single
        // !dbg / DISubprogram.  Obfuscation doesn't need debug info anyway.
        // stripDebugInfo(*info.fusedFunc);
        return true;
    }

    void updateCallSites(
        Module &M, FusionInfo &info, Function *func1, Function *func2)
    {

        // 更新 func1 的调用点
        std::vector<CallInst *> toReplace;
        for (auto &use : func1->uses())
        {
            if (CallInst *call = dyn_cast<CallInst>(use.getUser()))
            {
                if (call->getCalledFunction() == func1)
                {
                    toReplace.push_back(call);
                }
            }
        }

        for (CallInst *call : toReplace)
        {
            updateCallSite(call, info, false, func1, func2);
        }

        // 更新 func2 的调用点
        toReplace.clear();
        for (auto &use : func2->uses())
        {
            if (CallInst *call = dyn_cast<CallInst>(use.getUser()))
            {
                if (call->getCalledFunction() == func2)
                {
                    toReplace.push_back(call);
                }
            }
        }

        for (CallInst *call : toReplace)
        {
            updateCallSite(call, info, true, func1, func2);
        }
    }

    void updateCallSite(CallInst *call, FusionInfo &info, bool isFunc2, Function *func1, Function *func2)
    {
        IRBuilder<> builder(call);

        // 构建调用融合函数的参数列表
        std::vector<Value *> args;

        // 获取原始函数 - 修复空映射问题
        Function *originalFunc = isFunc2 ? func2 : func1;

        // 添加融合参数
        unsigned paramIdx = 0;
        for (auto &arg : info.fusedFunc->args())
        {
            if (paramIdx >= info.fusedFunc->arg_size() - 1)
                break; // 跳过控制参数

            // 查找对应的原始参数
            bool found = false;
            Value *paramValue = nullptr;
            Instruction::CastOps requiredCastOp = Instruction::BitCast;

            if (isFunc2)
            {
                for (auto &pair : info.func2ParamMap)
                {
                    if (pair.second.mergedParam == &arg)
                    {
                        // 找到对应的原始参数，使用调用时的值
                        if (auto origArg = dyn_cast<Argument>(pair.first))
                        {
                            unsigned idx = origArg->getArgNo();
                            if (idx < call->arg_size())
                            {
                                paramValue = call->getArgOperand(idx);
                                // 确定需要的转换操作
                                requiredCastOp = pair.second.castOp;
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
                        // 找到对应的原始参数，使用调用时的值
                        if (auto origArg = dyn_cast<Argument>(pair.first))
                        {
                            unsigned idx = origArg->getArgNo();
                            if (idx < call->arg_size())
                            {
                                paramValue = call->getArgOperand(idx);
                                // 确定需要的转换操作
                                requiredCastOp = pair.second.castOp;
                                found = true;
                            }
                        }
                        break;
                    }
                }
            }

            // 如果没有找到对应的参数，使用默认值
            if (!found)
            {
                paramValue = Constant::getNullValue(arg.getType());
            }
            else if (paramValue->getType() != arg.getType())
            {
                // 需要类型转换 - 注意：这里的转换操作是反向的
                // 例如，在函数内部我们需要将 i32 截断为 i8
                // 那么在调用处我们需要将 i8 扩展为 i32
                Instruction::CastOps reverseCastOp = Instruction::BitCast;

                switch (requiredCastOp)
                {
                case Instruction::Trunc:
                    // 内部需要截断，调用处需要扩展
                    reverseCastOp = Instruction::ZExt;
                    break;
                case Instruction::ZExt:
                    // 内部需要扩展，调用处需要截断
                    reverseCastOp = Instruction::Trunc;
                    break;
                case Instruction::SExt:
                    // 内部需要符号扩展，调用处需要截断
                    reverseCastOp = Instruction::Trunc;
                    break;
                case Instruction::FPExt:
                    // 内部需要浮点扩展，调用处需要截断
                    reverseCastOp = Instruction::FPTrunc;
                    break;
                case Instruction::FPTrunc:
                    // 内部需要浮点截断，调用处需要扩展
                    reverseCastOp = Instruction::FPExt;
                    break;
                default:
                    // 其他情况使用位转换
                    reverseCastOp = Instruction::BitCast;
                    break;
                }

                // 应用反向转换
                paramValue = builder.CreateCast(requiredCastOp, paramValue, arg.getType());
            }

            args.push_back(paramValue);
            paramIdx++;
        }

        // 添加控制位参数
        args.push_back(ConstantInt::get(Type::getInt1Ty(call->getContext()), isFunc2 ? 1 : 0));

        // 创建新的调用指令
        CallInst *newCall = builder.CreateCall(info.fusedFunc, args);

        // 处理返回值
        if (!call->getType()->isVoidTy())
        {
            Value *retValue = newCall;

            // 如果需要提取返回值
            if (info.retUnificationInfo.needsExtraction)
            {
                // 从结构体中提取相应的字段
                int fieldIndex = isFunc2 ? 1 : 0;
                retValue = builder.CreateExtractValue(newCall, fieldIndex);

                // 如果需要类型转换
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
                // 需要类型转换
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

    void updateCallSite_old(CallInst *call, FusionInfo &info, bool isFunc2, Function *func1, Function *func2)
    {
        IRBuilder<> builder(call);

        // 构建调用融合函数的参数列表
        std::vector<Value *> args;

        // 获取原始函数 - 修复空映射问题
        Function *originalFunc = isFunc2 ? func2 : func1;

        // 添加融合参数
        unsigned paramIdx = 0;
        for (auto &arg : info.fusedFunc->args())
        {
            if (paramIdx >= info.fusedFunc->arg_size() - 1)
                break; // 跳过控制参数

            // 查找对应的原始参数
            bool found = false;
            if (isFunc2)
            {
                for (auto &pair : info.func2ParamMap)
                {
                    if (pair.second.mergedParam == &arg)
                    {
                        // 找到对应的原始参数，使用调用时的值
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
                        // 找到对应的原始参数，使用调用时的值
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

            // 如果没有找到对应的参数，使用默认值
            if (!found)
            {
                args.push_back(Constant::getNullValue(arg.getType()));
            }

            paramIdx++;
        }

        // 添加控制位参数
        args.push_back(ConstantInt::get(Type::getInt1Ty(call->getContext()), isFunc2 ? 1 : 0));

        // 创建新的调用指令
        CallInst *newCall = builder.CreateCall(info.fusedFunc, args);

        // 处理返回值
        if (!call->getType()->isVoidTy())
        {
            Value *retValue = newCall;

            // 如果需要提取返回值
            if (info.retUnificationInfo.needsExtraction)
            {
                // 从结构体中提取相应的字段
                int fieldIndex = isFunc2 ? 1 : 0;
                retValue = builder.CreateExtractValue(newCall, fieldIndex);

                // 如果需要类型转换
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
                // 需要类型转换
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

// // New Pass Manager 插件注册
// llvm::PassPluginLibraryInfo getFunctionFusionPluginInfo()
// {
//     return {LLVM_PLUGIN_API_VERSION, "FunctionFusion", LLVM_VERSION_STRING,
//             [](PassBuilder &PB)
//             {
//                 PB.registerPipelineParsingCallback(
//                     [](StringRef Name, ModulePassManager &MPM,
//                        ArrayRef<PassBuilder::PipelineElement>)
//                     {
//                         if (Name == "func-fuse")
//                         {
//                             MPM.addPass(FunctionFusion_new());
//                             return true;
//                         }
//                         return false;
//                     });
//             }};
// }

// // opt / clang 通过该入口加载插件
// extern "C" LLVM_ATTRIBUTE_WEAK ::llvm::PassPluginLibraryInfo
// llvmGetPassPluginInfo()
// {
//     return getFunctionFusionPluginInfo();
// }

PreservedAnalyses FunctionFusion::run(Module &M, ModuleAnalysisManager &AM)
{
    // Remove all debug info from the module before processing
    llvm::StripDebugInfo(M);
#ifdef MYDEBUG
    errs() << "[FunctionFusion] file_name: " << M.getName() << "\n";
#endif
    auto pairs = generateFunctionPairs(M);

    if (pairs.empty())
    {
#ifdef MYDEBUG
        errs() << "[FunctionFusion] No suitable function pairs found in module\n";
#endif
        return PreservedAnalyses::all();
    }

    bool changed = false;
    for (auto &pair : pairs)
    {
        Function *func1 = pair.first;
        Function *func2 = pair.second;

#ifdef MYDEBUG
        errs() << "[FunctionFusion] Fusing: " << func1->getName()
               << " + " << func2->getName() << "\n";
#endif

        // 这里假设我们要融合的函数是 func1 和 func2
        // Function *func1 = M.getFunction(Func1Name);
        // Function *func2 = M.getFunction(Func2Name);

        if (!func1 || !func2)
        {
            errs() << "can not find the fused function\n";
            return PreservedAnalyses::all();
        }

        // 步骤1: 融合参数
        FusionInfo fusionInfo = fuseParameters(M, func1, func2);

        if (!fusionInfo.fusedFunc)
        {
            errs() << "parameters fused failed\n";
            return PreservedAnalyses::all();
        }

        // 步骤2: 创建融合函数体
        if (!createFusedFunctionBody(M, fusionInfo, func1, func2))
        {
            errs() << "the body of the new fused function create failed\n";
            fusionInfo.fusedFunc->eraseFromParent();
            return PreservedAnalyses::all();
        }

        // 步骤3: 更新调用点
        updateCallSites(M, fusionInfo, func1, func2);

        func1->eraseFromParent();
        func2->eraseFromParent();

        assert(!verifyModule(M, &errs()) && "Module is broken after transformation");
        changed = true;
    }
    // std::error_code EC;
    // raw_fd_ostream OS("/home/test/my_lib/func_funsion/lunwen/func_fusion_process_pass_test/input_dir/basename_temp.ll", EC, sys::fs::OF_Text);
    // M.print(OS, nullptr); // 打印模块到文件
    // OS.flush();
    // outs() << M << "\n";
    return changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}
