#include "ObfuscationFilter.h"
#include "Utils.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/raw_ostream.h"
#include <cstdlib>
#include <cstring>

using namespace llvm;

static StringSet<> FuncSet;
static bool Initialized = false;

bool shouldObfuscate(Function &F)
{
    const char *envList = std::getenv("OBF_FUNCS");  //env_list="xxxx; yyy; zzzz; xxx; abc"

    if (envList != nullptr && envList != "\0" && envList != "*" && ! isItemInList( F.getName().str() , envList))
    // if (envList != nullptr && envList != "\0" && envList != "*" && F.getName() != envList)
    {
        return false;
    }
    if (!isUserImplementedFunction(&F))
        return false;
    return true;
}