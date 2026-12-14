/* Numbers that jit_stubs.s needs from C structures. jit.c checks every one of them when it's compiled. */
#pragma once

#define CTX_STEND            8
#define CTX_CI               12
#define CTX_CIBASE           16
#define CTX_CIEND            20
#define CTX_SVARS            24
#define CI_BLK               12
#define CI_STACK             16
#define CI_PC                20
#define CI_U                 24
#define CI_NATIVE_RET        28
#define CI_SIZE              32
#define MRB_INTEGER_CLASS    60
#define MRB_TRUE_CLASS       64
#define MRB_FALSE_CLASS      68
#define MRB_NIL_CLASS        72
#define MRB_SYMBOL_CLASS     76
#define SITE_EPOCH           4
#define SITE_HANDLER         8
#define SITE_RETPC           12   /* then w0, mid, proc, iseq, tc */
#define SITE_IREP            36
#define SITE_ARGOFF          40
#define SITE_NILOFF          44
#define SITE_ROOM            48
#define SITE_OPPC            52
#define SITE_NEXT            56
#define SITE_SHAPE           16   /* attr_reader sites reuse two fields */
#define SITE_IVOFF           20
#define IREP_JIT_ENTRY       44
#define QUNDEF               20
#define TT_OBJECT            8
#define TT_CDATA             13
#define TT_ENV               20
#define FL_SHAPED            0x20000   /* MRB_FL_OBJ_SHAPED in the object header's second word */
#define EXIT_RESUME          0
#define EXIT_BAIL            1
#define EXIT_RAISE           2
#define EXIT_SWITCH          3
