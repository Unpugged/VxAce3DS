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
#define IREP_ISEQ            8
#define IREP_NREGS           2
#define PROC_BODY            8
#define PROC_UPPER           12
#define PROC_ENV             16
#define CI_PROC              8
#define GC_BLACK_BIT         0x400     /* gc.c's GC_BLACK (4) in gc_color */
#define ENV_STACK            8
#define ENV_MID              16
#define ARY_HEAP_LEN         8
#define ARY_HEAP_PTR         16
#define ARY_EMBEDDED         8
#define MRB_IDX_CLASS        125448   /* Array's slot for [] */
#define SITE_N               16       /* a yield's: the new frame's first word */
#define QUNDEF               20
#define TT_OBJECT            8
#define TT_CDATA             13
#define TT_PROC              16
#define TT_ENV               20
#define FL_ARY_EMBED         0x7000    /* MRB_ARY_EMBED_MASK, in the same place */
#define FL_PROC_ENVSET       0x400000
#define FL_PROC_OTHER        0x2080000 /* MRB_PROC_CFUNC_FL | MRB_PROC_ALIAS */
#define FL_SHAPED            0x20000   /* MRB_FL_OBJ_SHAPED in the object header's second word */
#define EXIT_RESUME          0
#define EXIT_BAIL            1
#define EXIT_RAISE           2
#define EXIT_SWITCH          3
