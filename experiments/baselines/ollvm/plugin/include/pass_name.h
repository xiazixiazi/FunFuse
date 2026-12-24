// pass_names.h
#ifndef PASS_NAMES_H
#define PASS_NAMES_H

// ============================================================================
// Function Passes
// ============================================================================

// split-bb(splitNum=3)
#define PASS_SPLIT_BB          "split-bb"
#define PASS_SPLIT_BB_FULL     "split-bb(splitNum=3)"

// bcf(ratio=0.3)
#define PASS_BCF               "bcf"
#define PASS_BCF_FULL          "bcf(ratio=0.3)"

// sub(loop=1)
#define PASS_SUB               "sub"
#define PASS_SUB_FULL          "sub(loop=1)"

// flattening
#define PASS_FLATTENING        "flattening"
#define PASS_FLATTENING_FULL   "flattening"   // no parameters

// flattening-local(ratio=0.5)
#define PASS_FLATTENING_LOCAL  "flattening-local"
#define PASS_FLATTENING_LOCAL_FULL "flattening-local(ratio=0.5)"

// linear-mba
#define PASS_LINEAR_MBA        "linear-mba"
#define PASS_LINEAR_MBA_FULL   "linear-mba"

// shuffle-bb
#define PASS_SHUFFLE_BB        "shuffle-bb"
#define PASS_SHUFFLE_BB_FULL   "shuffle-bb"

// print-func-names
#define PASS_PRINT_FUNC_NAMES  "print-func-names"
#define PASS_PRINT_FUNC_NAMES_FULL "print-func-names"

// ============================================================================
// Module Passes
// ============================================================================

// alias-access(ratio=1.0)
#define PASS_ALIAS_ACCESS      "alias-access"
#define PASS_ALIAS_ACCESS_FULL "alias-access(ratio=1.0)"

// globals-encryption
#define PASS_GLOBALS_ENCRYPTION      "globals-encryption"
#define PASS_GLOBALS_ENCRYPTION_FULL "globals-encryption"

// indirect-branch
#define PASS_INDIRECT_BRANCH      "indirect-branch"
#define PASS_INDIRECT_BRANCH_FULL "indirect-branch"

// shuffle-fun
#define PASS_SHUFFLE_FUN      "shuffle-fun"
#define PASS_SHUFFLE_FUN_FULL "shuffle-fun"

// func-fuse
#define PASS_FUNC_FUSE      "func-fuse"
#define PASS_FUNC_FUSE_FULL "func-fuse"

// func-split
#define PASS_FUNC_SPLIT      "func-split"
#define PASS_FUNC_SPLIT_FULL "func-split"

#endif // PASS_NAMES_H