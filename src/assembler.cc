// ****************************************************************************
//  assembler.cc                                                  DB48X project
// ****************************************************************************
//
//   File Description:
//
//     A small ARM Thumb-2 assembler for the Cortex-M4 (ARMv7E-M + FPv4-SP)
//
//     The assembler accepts GNU-style unified syntax. Comments start with
//     '@' or '//', and ';' separates statements on a line, as in GNU as.
//     It runs passes over the source until all labels are stable, picking
//     16-bit encodings when possible and widening instructions when needed.
//     An instruction that was widened stays wide, which guarantees
//     convergence.
//
//     Generated code is position independent as long as it uses PC-relative
//     addressing (branches, ADR, literal pools). Label values are offsets
//     from the beginning of the code.
//
// ****************************************************************************
//   (C) 2026 Christophe de Dinechin <christophe@dinechin.org>
//   This software is licensed under the terms outlined in LICENSE.txt
// ****************************************************************************
//   This file is part of DB48X.
//
//   DB48X is free software: you can redistribute it and/or modify
//   it under the terms outlined in the LICENSE.txt file
//
//   DB48X is distributed in the hope that it will be useful,
//   but WITHOUT ANY WARRANTY; without even the implied warranty of
//   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
// ****************************************************************************

#include "assembler.h"

#include <stdio.h>
#include <string.h>


// ============================================================================
//
//   Tables
//
// ============================================================================

static const char *const api_names[] =
// ----------------------------------------------------------------------------
//   Names of the native API entries, usable as symbols and with `rpl`
// ----------------------------------------------------------------------------
{
#define NATIVE_API_NAME(name)   #name,
    NATIVE_API(NATIVE_API_NAME)
#undef NATIVE_API_NAME
};


static const char conditions[] = "eqnecsccmiplvsvchilsgeltgtleal";
// ----------------------------------------------------------------------------
//   Condition codes, two letters each, in encoding order
// ----------------------------------------------------------------------------


enum opcode
// ----------------------------------------------------------------------------
//   Instructions recognized by the assembler
// ----------------------------------------------------------------------------
{
    OP_AND, OP_BIC, OP_ORR, OP_ORN, OP_EOR, OP_ADC, OP_SBC, OP_RSB,
    OP_ADD, OP_SUB, OP_ADDW, OP_SUBW,
    OP_MOV, OP_MVN, OP_CMP, OP_CMN, OP_TST, OP_TEQ, OP_NEG,
    OP_LSL, OP_LSR, OP_ASR, OP_ROR, OP_RRX,
    OP_MUL, OP_MLA, OP_MLS, OP_UMULL, OP_SMULL, OP_UMLAL, OP_SMLAL,
    OP_SDIV, OP_UDIV,
    OP_CLZ, OP_RBIT, OP_REV, OP_REV16, OP_REVSH,
    OP_SXTB, OP_SXTH, OP_UXTB, OP_UXTH,
    OP_UBFX, OP_SBFX, OP_BFI, OP_BFC,
    OP_MOVW, OP_MOVT, OP_ADR,
    OP_LDR, OP_LDRB, OP_LDRH, OP_LDRSB, OP_LDRSH,
    OP_STR, OP_STRB, OP_STRH, OP_LDRD, OP_STRD,
    OP_LDM, OP_LDMDB, OP_STM, OP_STMDB, OP_PUSH, OP_POP,
    OP_B, OP_BL, OP_BX, OP_BLX, OP_CBZ, OP_CBNZ,
    OP_NOP, OP_BKPT, OP_SVC, OP_UDF, OP_RPL,
    OP_DSP,                     // DSP extension, see dsp_ops below
    OP_VADD, OP_VSUB, OP_VMUL, OP_VNMUL, OP_VDIV,
    OP_VMLA, OP_VMLS, OP_VFMA, OP_VFMS,
    OP_VABS, OP_VNEG, OP_VSQRT, OP_VMOV, OP_VCMP, OP_VCMPE, OP_VCVT,
    OP_VLDR, OP_VSTR, OP_VPUSH, OP_VPOP, OP_VMRS, OP_VMSR,
};


struct mnemonic
// ----------------------------------------------------------------------------
//   Description of a mnemonic
// ----------------------------------------------------------------------------
{
    const char *name;
    uint8_t     op;
    uint8_t     flags;
    uint8_t     index = 0;      // Entry in dsp_ops for OP_DSP
};

enum dsp_form
// ----------------------------------------------------------------------------
//   Operand shapes of the DSP extension instructions
// ----------------------------------------------------------------------------
{
    DSP_RRR,                    // Rd, Rn, Rm
    DSP_QRR,                    // Rd, Rm, Rn         (QADD, QSUB, QDADD, QDSUB)
    DSP_RRRR,                   // Rd, Rn, Rm, Ra
    DSP_LONG,                   // RdLo, RdHi, Rn, Rm
    DSP_EXT2,                   // Rd, Rm {, ROR #n}
    DSP_EXT3,                   // Rd, Rn, Rm {, ROR #n}
    DSP_PKH,                    // Rd, Rn, Rm {, LSL #n | ASR #n}
    DSP_SAT,                    // Rd, #sat, Rn {, LSL #n | ASR #n}
    DSP_SAT16,                  // Rd, #sat, Rn
};


struct dsp_op
// ----------------------------------------------------------------------------
//   Encoding of a DSP instruction: both halfwords with all registers zero
// ----------------------------------------------------------------------------
{
    uint16_t    h1, h2;
    uint8_t     form;
};


static const dsp_op dsp_ops[] =
// ----------------------------------------------------------------------------
//   The ARMv7E-M DSP extension, in the order of the mnemonics below
// ----------------------------------------------------------------------------
{
    { 0xFA90, 0xF000, DSP_RRR   },   //  0: sadd16
    { 0xFAA0, 0xF000, DSP_RRR   },   //  1: sasx
    { 0xFAE0, 0xF000, DSP_RRR   },   //  2: ssax
    { 0xFAD0, 0xF000, DSP_RRR   },   //  3: ssub16
    { 0xFA80, 0xF000, DSP_RRR   },   //  4: sadd8
    { 0xFAC0, 0xF000, DSP_RRR   },   //  5: ssub8
    { 0xFA90, 0xF010, DSP_RRR   },   //  6: qadd16
    { 0xFAA0, 0xF010, DSP_RRR   },   //  7: qasx
    { 0xFAE0, 0xF010, DSP_RRR   },   //  8: qsax
    { 0xFAD0, 0xF010, DSP_RRR   },   //  9: qsub16
    { 0xFA80, 0xF010, DSP_RRR   },   // 10: qadd8
    { 0xFAC0, 0xF010, DSP_RRR   },   // 11: qsub8
    { 0xFA90, 0xF020, DSP_RRR   },   // 12: shadd16
    { 0xFAA0, 0xF020, DSP_RRR   },   // 13: shasx
    { 0xFAE0, 0xF020, DSP_RRR   },   // 14: shsax
    { 0xFAD0, 0xF020, DSP_RRR   },   // 15: shsub16
    { 0xFA80, 0xF020, DSP_RRR   },   // 16: shadd8
    { 0xFAC0, 0xF020, DSP_RRR   },   // 17: shsub8
    { 0xFA90, 0xF040, DSP_RRR   },   // 18: uadd16
    { 0xFAA0, 0xF040, DSP_RRR   },   // 19: uasx
    { 0xFAE0, 0xF040, DSP_RRR   },   // 20: usax
    { 0xFAD0, 0xF040, DSP_RRR   },   // 21: usub16
    { 0xFA80, 0xF040, DSP_RRR   },   // 22: uadd8
    { 0xFAC0, 0xF040, DSP_RRR   },   // 23: usub8
    { 0xFA90, 0xF050, DSP_RRR   },   // 24: uqadd16
    { 0xFAA0, 0xF050, DSP_RRR   },   // 25: uqasx
    { 0xFAE0, 0xF050, DSP_RRR   },   // 26: uqsax
    { 0xFAD0, 0xF050, DSP_RRR   },   // 27: uqsub16
    { 0xFA80, 0xF050, DSP_RRR   },   // 28: uqadd8
    { 0xFAC0, 0xF050, DSP_RRR   },   // 29: uqsub8
    { 0xFA90, 0xF060, DSP_RRR   },   // 30: uhadd16
    { 0xFAA0, 0xF060, DSP_RRR   },   // 31: uhasx
    { 0xFAE0, 0xF060, DSP_RRR   },   // 32: uhsax
    { 0xFAD0, 0xF060, DSP_RRR   },   // 33: uhsub16
    { 0xFA80, 0xF060, DSP_RRR   },   // 34: uhadd8
    { 0xFAC0, 0xF060, DSP_RRR   },   // 35: uhsub8
    { 0xFA80, 0xF080, DSP_QRR   },   // 36: qadd
    { 0xFA80, 0xF0A0, DSP_QRR   },   // 37: qsub
    { 0xFA80, 0xF090, DSP_QRR   },   // 38: qdadd
    { 0xFA80, 0xF0B0, DSP_QRR   },   // 39: qdsub
    { 0xFAA0, 0xF080, DSP_RRR   },   // 40: sel
    { 0xFB70, 0xF000, DSP_RRR   },   // 41: usad8
    { 0xFB10, 0xF000, DSP_RRR   },   // 42: smulbb
    { 0xFB10, 0xF010, DSP_RRR   },   // 43: smulbt
    { 0xFB10, 0xF020, DSP_RRR   },   // 44: smultb
    { 0xFB10, 0xF030, DSP_RRR   },   // 45: smultt
    { 0xFB30, 0xF000, DSP_RRR   },   // 46: smulwb
    { 0xFB30, 0xF010, DSP_RRR   },   // 47: smulwt
    { 0xFB20, 0xF000, DSP_RRR   },   // 48: smuad
    { 0xFB20, 0xF010, DSP_RRR   },   // 49: smuadx
    { 0xFB40, 0xF000, DSP_RRR   },   // 50: smusd
    { 0xFB40, 0xF010, DSP_RRR   },   // 51: smusdx
    { 0xFB50, 0xF000, DSP_RRR   },   // 52: smmul
    { 0xFB50, 0xF010, DSP_RRR   },   // 53: smmulr
    { 0xFB70, 0x0000, DSP_RRRR  },   // 54: usada8
    { 0xFB10, 0x0000, DSP_RRRR  },   // 55: smlabb
    { 0xFB10, 0x0010, DSP_RRRR  },   // 56: smlabt
    { 0xFB10, 0x0020, DSP_RRRR  },   // 57: smlatb
    { 0xFB10, 0x0030, DSP_RRRR  },   // 58: smlatt
    { 0xFB30, 0x0000, DSP_RRRR  },   // 59: smlawb
    { 0xFB30, 0x0010, DSP_RRRR  },   // 60: smlawt
    { 0xFB20, 0x0000, DSP_RRRR  },   // 61: smlad
    { 0xFB20, 0x0010, DSP_RRRR  },   // 62: smladx
    { 0xFB40, 0x0000, DSP_RRRR  },   // 63: smlsd
    { 0xFB40, 0x0010, DSP_RRRR  },   // 64: smlsdx
    { 0xFB50, 0x0000, DSP_RRRR  },   // 65: smmla
    { 0xFB50, 0x0010, DSP_RRRR  },   // 66: smmlar
    { 0xFB60, 0x0000, DSP_RRRR  },   // 67: smmls
    { 0xFB60, 0x0010, DSP_RRRR  },   // 68: smmlsr
    { 0xFBC0, 0x0080, DSP_LONG  },   // 69: smlalbb
    { 0xFBC0, 0x0090, DSP_LONG  },   // 70: smlalbt
    { 0xFBC0, 0x00A0, DSP_LONG  },   // 71: smlaltb
    { 0xFBC0, 0x00B0, DSP_LONG  },   // 72: smlaltt
    { 0xFBC0, 0x00C0, DSP_LONG  },   // 73: smlald
    { 0xFBC0, 0x00D0, DSP_LONG  },   // 74: smlaldx
    { 0xFBD0, 0x00C0, DSP_LONG  },   // 75: smlsld
    { 0xFBD0, 0x00D0, DSP_LONG  },   // 76: smlsldx
    { 0xFBE0, 0x0060, DSP_LONG  },   // 77: umaal
    { 0xFA2F, 0xF080, DSP_EXT2  },   // 78: sxtb16
    { 0xFA3F, 0xF080, DSP_EXT2  },   // 79: uxtb16
    { 0xFA40, 0xF080, DSP_EXT3  },   // 80: sxtab
    { 0xFA00, 0xF080, DSP_EXT3  },   // 81: sxtah
    { 0xFA20, 0xF080, DSP_EXT3  },   // 82: sxtab16
    { 0xFA50, 0xF080, DSP_EXT3  },   // 83: uxtab
    { 0xFA10, 0xF080, DSP_EXT3  },   // 84: uxtah
    { 0xFA30, 0xF080, DSP_EXT3  },   // 85: uxtab16
    { 0xEAC0, 0x0000, DSP_PKH   },   // 86: pkhbt
    { 0xEAC0, 0x0020, DSP_PKH   },   // 87: pkhtb
    { 0xF300, 0x0000, DSP_SAT   },   // 88: ssat
    { 0xF380, 0x0000, DSP_SAT   },   // 89: usat
    { 0xF320, 0x0000, DSP_SAT16 },   // 90: ssat16
    { 0xF3A0, 0x0000, DSP_SAT16 },   // 91: usat16
};


enum { S_OK = 1, NO_IT = 2 };

static const mnemonic mnemonics[] =
// ----------------------------------------------------------------------------
//   Mnemonics, the longest valid prefix wins
// ----------------------------------------------------------------------------
{
    { "and",   OP_AND,   S_OK },   { "bic",   OP_BIC,   S_OK },
    { "orr",   OP_ORR,   S_OK },   { "orn",   OP_ORN,   S_OK },
    { "eor",   OP_EOR,   S_OK },   { "adc",   OP_ADC,   S_OK },
    { "sbc",   OP_SBC,   S_OK },   { "rsb",   OP_RSB,   S_OK },
    { "add",   OP_ADD,   S_OK },   { "sub",   OP_SUB,   S_OK },
    { "addw",  OP_ADDW,  0 },      { "subw",  OP_SUBW,  0 },
    { "mov",   OP_MOV,   S_OK },   { "mvn",   OP_MVN,   S_OK },
    { "cmp",   OP_CMP,   0 },      { "cmn",   OP_CMN,   0 },
    { "tst",   OP_TST,   0 },      { "teq",   OP_TEQ,   0 },
    { "neg",   OP_NEG,   S_OK },
    { "lsl",   OP_LSL,   S_OK },   { "lsr",   OP_LSR,   S_OK },
    { "asr",   OP_ASR,   S_OK },   { "ror",   OP_ROR,   S_OK },
    { "rrx",   OP_RRX,   S_OK },
    { "mul",   OP_MUL,   S_OK },   { "mla",   OP_MLA,   0 },
    { "mls",   OP_MLS,   0 },      { "umull", OP_UMULL, 0 },
    { "smull", OP_SMULL, 0 },      { "umlal", OP_UMLAL, 0 },
    { "smlal", OP_SMLAL, 0 },      { "sdiv",  OP_SDIV,  0 },
    { "udiv",  OP_UDIV,  0 },
    { "clz",   OP_CLZ,   0 },      { "rbit",  OP_RBIT,  0 },
    { "rev",   OP_REV,   0 },      { "rev16", OP_REV16, 0 },
    { "revsh", OP_REVSH, 0 },
    { "sxtb",  OP_SXTB,  0 },      { "sxth",  OP_SXTH,  0 },
    { "uxtb",  OP_UXTB,  0 },      { "uxth",  OP_UXTH,  0 },
    { "ubfx",  OP_UBFX,  0 },      { "sbfx",  OP_SBFX,  0 },
    { "bfi",   OP_BFI,   0 },      { "bfc",   OP_BFC,   0 },
    { "movw",  OP_MOVW,  0 },      { "movt",  OP_MOVT,  0 },
    { "adr",   OP_ADR,   0 },
    { "ldr",   OP_LDR,   0 },      { "ldrb",  OP_LDRB,  0 },
    { "ldrh",  OP_LDRH,  0 },      { "ldrsb", OP_LDRSB, 0 },
    { "ldrsh", OP_LDRSH, 0 },      { "str",   OP_STR,   0 },
    { "strb",  OP_STRB,  0 },      { "strh",  OP_STRH,  0 },
    { "ldrd",  OP_LDRD,  0 },      { "strd",  OP_STRD,  0 },
    { "ldm",   OP_LDM,   0 },      { "ldmia", OP_LDM,   0 },
    { "ldmfd", OP_LDM,   0 },      { "ldmdb", OP_LDMDB, 0 },
    { "ldmea", OP_LDMDB, 0 },      { "stm",   OP_STM,   0 },
    { "stmia", OP_STM,   0 },      { "stmea", OP_STM,   0 },
    { "stmdb", OP_STMDB, 0 },      { "stmfd", OP_STMDB, 0 },
    { "push",  OP_PUSH,  0 },      { "pop",   OP_POP,   0 },
    { "b",     OP_B,     0 },      { "bl",    OP_BL,    0 },
    { "bx",    OP_BX,    0 },      { "blx",   OP_BLX,   0 },
    { "cbz",   OP_CBZ,   NO_IT },  { "cbnz",  OP_CBNZ,  NO_IT },
    { "nop",   OP_NOP,   0 },      { "bkpt",  OP_BKPT,  0 },
    { "svc",   OP_SVC,   0 },      { "udf",   OP_UDF,   0 },
    { "rpl",   OP_RPL,   NO_IT },
    { "vadd",  OP_VADD,  0 },      { "vsub",  OP_VSUB,  0 },
    { "vmul",  OP_VMUL,  0 },      { "vnmul", OP_VNMUL, 0 },
    { "vdiv",  OP_VDIV,  0 },      { "vmla",  OP_VMLA,  0 },
    { "vmls",  OP_VMLS,  0 },      { "vfma",  OP_VFMA,  0 },
    { "vfms",  OP_VFMS,  0 },      { "vabs",  OP_VABS,  0 },
    { "vneg",  OP_VNEG,  0 },      { "vsqrt", OP_VSQRT, 0 },
    { "vmov",  OP_VMOV,  0 },      { "vcmp",  OP_VCMP,  0 },
    { "vcmpe", OP_VCMPE, 0 },      { "vcvt",  OP_VCVT,  0 },
    { "vldr",  OP_VLDR,  0 },      { "vstr",  OP_VSTR,  0 },
    { "vpush", OP_VPUSH, 0 },      { "vpop",  OP_VPOP,  0 },
    { "vmrs",  OP_VMRS,  0 },      { "vmsr",  OP_VMSR,  0 },
    // DSP extension (index into dsp_ops)
    { "sadd16", OP_DSP, 0, 0 }, { "sasx", OP_DSP, 0, 1 }, { "ssax", OP_DSP, 0, 2 },
    { "ssub16", OP_DSP, 0, 3 }, { "sadd8", OP_DSP, 0, 4 }, { "ssub8", OP_DSP, 0, 5 },
    { "qadd16", OP_DSP, 0, 6 }, { "qasx", OP_DSP, 0, 7 }, { "qsax", OP_DSP, 0, 8 },
    { "qsub16", OP_DSP, 0, 9 }, { "qadd8", OP_DSP, 0, 10 }, { "qsub8", OP_DSP, 0, 11 },
    { "shadd16", OP_DSP, 0, 12 }, { "shasx", OP_DSP, 0, 13 }, { "shsax", OP_DSP, 0, 14 },
    { "shsub16", OP_DSP, 0, 15 }, { "shadd8", OP_DSP, 0, 16 }, { "shsub8", OP_DSP, 0, 17 },
    { "uadd16", OP_DSP, 0, 18 }, { "uasx", OP_DSP, 0, 19 }, { "usax", OP_DSP, 0, 20 },
    { "usub16", OP_DSP, 0, 21 }, { "uadd8", OP_DSP, 0, 22 }, { "usub8", OP_DSP, 0, 23 },
    { "uqadd16", OP_DSP, 0, 24 }, { "uqasx", OP_DSP, 0, 25 }, { "uqsax", OP_DSP, 0, 26 },
    { "uqsub16", OP_DSP, 0, 27 }, { "uqadd8", OP_DSP, 0, 28 }, { "uqsub8", OP_DSP, 0, 29 },
    { "uhadd16", OP_DSP, 0, 30 }, { "uhasx", OP_DSP, 0, 31 }, { "uhsax", OP_DSP, 0, 32 },
    { "uhsub16", OP_DSP, 0, 33 }, { "uhadd8", OP_DSP, 0, 34 }, { "uhsub8", OP_DSP, 0, 35 },
    { "qadd", OP_DSP, 0, 36 }, { "qsub", OP_DSP, 0, 37 }, { "qdadd", OP_DSP, 0, 38 },
    { "qdsub", OP_DSP, 0, 39 }, { "sel", OP_DSP, 0, 40 }, { "usad8", OP_DSP, 0, 41 },
    { "smulbb", OP_DSP, 0, 42 }, { "smulbt", OP_DSP, 0, 43 }, { "smultb", OP_DSP, 0, 44 },
    { "smultt", OP_DSP, 0, 45 }, { "smulwb", OP_DSP, 0, 46 }, { "smulwt", OP_DSP, 0, 47 },
    { "smuad", OP_DSP, 0, 48 }, { "smuadx", OP_DSP, 0, 49 }, { "smusd", OP_DSP, 0, 50 },
    { "smusdx", OP_DSP, 0, 51 }, { "smmul", OP_DSP, 0, 52 }, { "smmulr", OP_DSP, 0, 53 },
    { "usada8", OP_DSP, 0, 54 }, { "smlabb", OP_DSP, 0, 55 }, { "smlabt", OP_DSP, 0, 56 },
    { "smlatb", OP_DSP, 0, 57 }, { "smlatt", OP_DSP, 0, 58 }, { "smlawb", OP_DSP, 0, 59 },
    { "smlawt", OP_DSP, 0, 60 }, { "smlad", OP_DSP, 0, 61 }, { "smladx", OP_DSP, 0, 62 },
    { "smlsd", OP_DSP, 0, 63 }, { "smlsdx", OP_DSP, 0, 64 }, { "smmla", OP_DSP, 0, 65 },
    { "smmlar", OP_DSP, 0, 66 }, { "smmls", OP_DSP, 0, 67 }, { "smmlsr", OP_DSP, 0, 68 },
    { "smlalbb", OP_DSP, 0, 69 }, { "smlalbt", OP_DSP, 0, 70 }, { "smlaltb", OP_DSP, 0, 71 },
    { "smlaltt", OP_DSP, 0, 72 }, { "smlald", OP_DSP, 0, 73 }, { "smlaldx", OP_DSP, 0, 74 },
    { "smlsld", OP_DSP, 0, 75 }, { "smlsldx", OP_DSP, 0, 76 }, { "umaal", OP_DSP, 0, 77 },
    { "sxtb16", OP_DSP, 0, 78 }, { "uxtb16", OP_DSP, 0, 79 }, { "sxtab", OP_DSP, 0, 80 },
    { "sxtah", OP_DSP, 0, 81 }, { "sxtab16", OP_DSP, 0, 82 }, { "uxtab", OP_DSP, 0, 83 },
    { "uxtah", OP_DSP, 0, 84 }, { "uxtab16", OP_DSP, 0, 85 }, { "pkhbt", OP_DSP, 0, 86 },
    { "pkhtb", OP_DSP, 0, 87 }, { "ssat", OP_DSP, 0, 88 }, { "usat", OP_DSP, 0, 89 },
    { "ssat16", OP_DSP, 0, 90 }, { "usat16", OP_DSP, 0, 91 },
};



// ============================================================================
//
//   Construction and work area
//
// ============================================================================

struct source_counts
// ----------------------------------------------------------------------------
//   Upper bounds for the tables, from a quick scan of the source
// ----------------------------------------------------------------------------
{
    size_t statements;  // Statements, split at newlines and ';'
    size_t symbols;     // Labels ':', assignments '=', '.equ' and '.set'
    size_t literals;    // 'ldr Rd, =value' (counted as any '=')
};


static inline char lower_char(char c)
// ----------------------------------------------------------------------------
//   Convert ASCII to lowercase
// ----------------------------------------------------------------------------
{
    return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}


static source_counts count_source(const char *src, size_t length)
// ----------------------------------------------------------------------------
//   Scan the source the way run_pass splits it, ignoring comments and text
// ----------------------------------------------------------------------------
{
    source_counts n     = { 1, 0, 0 };
    char          quote = 0;
    bool          skip  = false;        // In a comment until end of line
    for (size_t i = 0; i < length; i++)
    {
        char c = src[i];
        if (c == '\n' || c == '\r')
        {
            n.statements++;
            quote = 0;
            skip = false;
            continue;
        }
        if (skip)
            continue;
        if (quote)
        {
            if (c == '\\' && i + 1 < length)
                i++;
            else if (c == quote)
                quote = 0;
            continue;
        }
        switch (c)
        {
        case '"':
        case '\'':
            quote = c;
            break;
        case '@':
            skip = true;
            break;
        case '/':
            skip = i + 1 < length && src[i + 1] == '/';
            break;
        case ';':
            n.statements++;
            break;
        case ':':
            n.symbols++;
            break;
        case '=':
            n.symbols++;
            n.literals++;
            break;
        case '.':
            if (i + 3 < length)
            {
                char a = lower_char(src[i+1]);
                char b = lower_char(src[i+2]);
                char d = lower_char(src[i+3]);
                if ((a == 'e' && b == 'q' && d == 'u') ||
                    (a == 's' && b == 'e' && d == 't'))
                    n.symbols++;
            }
            break;
        }
    }
    return n;
}


assembler::assembler(const char *source, size_t length,
                     byte *work, size_t worksize)
// ----------------------------------------------------------------------------
//   Initialize the assembler
// ----------------------------------------------------------------------------
    : src(source), srclen(length), work(work), worksize(worksize),
      symbols(), nsymbols(), maxsymbols(),
      literals(), nliterals(), maxliterals(), prevliterals(),
      wide(), maxstatements(),
      out(), outsize(), maxout(),
      pass(), changed(), unresolved(), statement(), pending(), pool(), pc(), slip(),
      itcount(), itconds(), itindex(),
      xunknown(), xsymbolic(),
      lp(), le(), linestart(), lineno(),
      lateerr(), lateline(), lateoffset(),
      errored(), nospace(), errline(), erroffset(), errbuf()
{}


size_t assembler::tables(const char *source, size_t length)
// ----------------------------------------------------------------------------
//   Memory needed for the symbol and literal tables (without the output)
// ----------------------------------------------------------------------------
{
    source_counts n = count_source(source, length);
    return n.symbols * sizeof(symbol) + n.literals * sizeof(literal)
        + (n.statements + 7) / 8 + 3 * sizeof(void *);
}


size_t assembler::workspace(const char *source, size_t length)
// ----------------------------------------------------------------------------
//   Suggested work area: tables plus a guess for the output
// ----------------------------------------------------------------------------
{
    source_counts n = count_source(source, length);
    return tables(source, length) + length + 8 * n.statements + 256;
}


static inline uintptr_t align_up(uintptr_t p, uintptr_t a)
// ----------------------------------------------------------------------------
//   Align a pointer value
// ----------------------------------------------------------------------------
{
    return (p + a - 1) & ~(a - 1);
}


bool assembler::assemble()
// ----------------------------------------------------------------------------
//   Run assembly passes until things settle
// ----------------------------------------------------------------------------
{
    source_counts n   = count_source(src, srclen);
    uintptr_t     p   = uintptr_t(work);
    uintptr_t     end = p + worksize;

    maxsymbols    = n.symbols;
    maxliterals   = n.literals;
    maxstatements = n.statements;

    p = align_up(p, sizeof(void *));
    symbols = (symbol *) p;
    p += maxsymbols * sizeof(symbol);
    p = align_up(p, 4);
    literals = (literal *) p;
    p += maxliterals * sizeof(literal);
    wide = (byte *) p;
    p += (maxstatements + 7) / 8;
    p = align_up(p, 4);
    if (p > end)
    {
        nospace = true;
        return fail("Not enough memory to assemble");
    }
    out = (byte *) p;
    maxout = end - p;
    memset(wide, 0, (maxstatements + 7) / 8);

    unsigned maxpasses = 2 * n.statements + 8;
    for (pass = 1; pass <= maxpasses; pass++)
    {
        if (!run_pass())
            return false;
        if (pass >= 2 && !changed && !unresolved)
        {
            // Labels are stable: a range error is now a real one
            if (lateerr)
            {
                lineno = lateline;
                lp = src + lateoffset;
                return fail(lateerr);
            }
            return true;
        }
    }
    return fail("Assembly does not converge");
}


bool assembler::late(const char *message)
// ----------------------------------------------------------------------------
//   Note a PC-relative range error, reported only once labels are stable
// ----------------------------------------------------------------------------
//   In early passes, a label after this point can still have the address it
//   had in the previous pass, before earlier instructions grew, so the
//   distance can look out of range when it is not.
{
    if (!lateerr)
    {
        lateerr = message;
        lateline = lineno;
        lateoffset = lp ? size_t(lp - src) : 0;
    }
    return true;
}


bool assembler::fail(const char *message, const char *detail)
// ----------------------------------------------------------------------------
//   Record an error (only the first one is kept)
// ----------------------------------------------------------------------------
{
    if (!errored)
    {
        errored = true;
        errline = lineno;
        erroffset = lp ? size_t(lp - src) : 0;
        if (detail)
            snprintf(errbuf, sizeof(errbuf), "%s %s", message, detail);
        else
            snprintf(errbuf, sizeof(errbuf), "%s", message);
    }
    return false;
}



// ============================================================================
//
//   Pass and line processing
//
// ============================================================================

bool assembler::run_pass()
// ----------------------------------------------------------------------------
//   Run a single pass over the source code
// ----------------------------------------------------------------------------
{
    pc = 0;
    outsize = 0;
    statement = 0;
    prevliterals = nliterals;
    nliterals = 0;
    pending = 0;
    pool = 0;
    itcount = 0;
    changed = false;
    unresolved = false;
    lineno = 0;
    lateerr = nullptr;
    slip = 0;

    const char *s = src;
    const char *e = src + srclen;
    while (s <= e)
    {
        // Find end of line
        const char *eol = s;
        while (eol < e && *eol != '\n' && *eol != '\r')
            eol++;
        lineno++;

        // Split statements at ';', stop at comments ('@' or '//')
        const char *st    = s;
        const char *ce    = s;
        char        quote = 0;
        for (;;)
        {
            bool end = ce >= eol;
            char c   = end ? 0 : *ce;
            if (!end && quote)
            {
                if (c == '\\' && ce + 1 < eol)
                    ce++;
                else if (c == quote)
                    quote = 0;
                ce++;
                continue;
            }
            if (!end && (c == '"' || c == '\''))
            {
                quote = c;
                ce++;
                continue;
            }
            bool comment = !end &&
                (c == '@' || (c == '/' && ce + 1 < eol && ce[1] == '/'));
            if (end || comment || c == ';')
            {
                linestart = lp = st;
                le = ce;
                if (!statement_line())
                    return false;
                if (end || comment)
                    break;
                st = ++ce;
                continue;
            }
            ce++;
        }
        s = eol + 1;
    }
    lp = le = nullptr;

    if (itcount)
        return fail("Unterminated IT block");
    if (!flush_pool())
        return false;
    return true;
}


bool assembler::statement_line()
// ----------------------------------------------------------------------------
//   Process one line of source code
// ----------------------------------------------------------------------------
{
    for (;;)
    {
        skip_spaces();
        if (at_end())
            return true;

        if (!is_symbol_initial(*lp))
            return fail("Unexpected character");

        const char *name = lp;
        while (lp < le && is_symbol_char(*lp))
            lp++;
        size_t len = lp - name;
        skip_spaces();

        if (match(':'))
        {
            // Label definition
            if (!define(name, len, pc, true))
                return false;
            continue;
        }
        if (lp < le && *lp == '=' && (lp + 1 >= le || lp[1] != '='))
        {
            // Symbol assignment, e.g. "count = 10"
            lp++;
            value_t v;
            xunknown = false;
            xsymbolic = false;
            if (!expression(v))
                return false;
            if (!define(name, len, v, xsymbolic))
                return false;
        }
        else if (*name == '.')
        {
            if (!directive(name + 1, len - 1))
                return false;
        }
        else
        {
            if (!instruction(name, len))
                return false;
        }
        break;
    }

    skip_spaces();
    if (!at_end())
        return fail("Unexpected text after statement");
    return true;
}



// ============================================================================
//
//   Lexical helpers
//
// ============================================================================

char assembler::lower(char c)
// ----------------------------------------------------------------------------
//   Convert ASCII to lowercase
// ----------------------------------------------------------------------------
{
    return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}


bool assembler::same(const char *a, size_t alen, const char *b)
// ----------------------------------------------------------------------------
//   Case-insensitive comparison with a nul-terminated string
// ----------------------------------------------------------------------------
{
    for (size_t i = 0; i < alen; i++)
        if (!b[i] || lower(a[i]) != b[i])
            return false;
    return b[alen] == 0;
}


bool assembler::is_symbol_initial(char c)
// ----------------------------------------------------------------------------
//   Check if character can start a symbol
// ----------------------------------------------------------------------------
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
        || c == '_' || c == '.' || c == '$' || (c & 0x80);
}


bool assembler::is_symbol_char(char c)
// ----------------------------------------------------------------------------
//   Check if character can continue a symbol
// ----------------------------------------------------------------------------
{
    return is_symbol_initial(c) || (c >= '0' && c <= '9');
}


void assembler::skip_spaces()
// ----------------------------------------------------------------------------
//   Skip spaces and tabs
// ----------------------------------------------------------------------------
{
    while (lp < le && (*lp == ' ' || *lp == '\t'))
        lp++;
}


bool assembler::at_end()
// ----------------------------------------------------------------------------
//   Check if we reached the end of the statement
// ----------------------------------------------------------------------------
{
    skip_spaces();
    return lp >= le;
}


bool assembler::match(char c)
// ----------------------------------------------------------------------------
//   Match a given character, skipping spaces
// ----------------------------------------------------------------------------
{
    skip_spaces();
    if (lp < le && *lp == c)
    {
        lp++;
        return true;
    }
    return false;
}


bool assembler::match_word(const char *word)
// ----------------------------------------------------------------------------
//   Match a given (lowercase) word, case-insensitive
// ----------------------------------------------------------------------------
{
    skip_spaces();
    const char *s = lp;
    while (s < le && is_symbol_char(*s))
        s++;
    if (same(lp, s - lp, word))
    {
        lp = s;
        return true;
    }
    return false;
}


bool assembler::expect(char c)
// ----------------------------------------------------------------------------
//   Expect a given character
// ----------------------------------------------------------------------------
{
    if (match(c))
        return true;
    char buf[4] = { '\'', c, '\'', 0 };
    return fail("Expected", buf);
}



// ============================================================================
//
//   Symbols
//
// ============================================================================

assembler::symbol *assembler::lookup(const char *name, size_t len)
// ----------------------------------------------------------------------------
//   Find a symbol (symbols are case-sensitive)
// ----------------------------------------------------------------------------
{
    for (size_t i = 0; i < nsymbols; i++)
        if (symbols[i].length == len && memcmp(symbols[i].name, name, len) == 0)
            return symbols + i;
    return nullptr;
}


bool assembler::define(const char *name, size_t len, value_t value,
                       bool address)
// ----------------------------------------------------------------------------
//   Define a symbol for the current pass
// ----------------------------------------------------------------------------
{
    if (reg_name(name, len) >= 0 || sreg_name(name, len) >= 0)
        return fail("Register name used as a symbol");
    if (len >= 0x8000)
        return fail("Symbol name too long");
    symbol *sym = lookup(name, len);
    if (!sym)
    {
        if (nsymbols >= maxsymbols)
        {
            nospace = true;
            return fail("Too many symbols");
        }
        sym = symbols + nsymbols++;
        sym->name = name;
        sym->length = len;
        sym->address = address;
        sym->pass = 0;
        sym->value = int32_t(value);
        changed = true;
    }
    else if (sym->pass == pass)
    {
        lp = name;
        return fail("Symbol defined twice");
    }
    if (address && sym->pass)
        slip = int32_t(value) - sym->value;  // Code before here grew by this
    if (sym->value != int32_t(value) || sym->address != address)
        changed = true;
    sym->value = int32_t(value);
    sym->address = address;
    sym->pass = pass;
    return true;
}



// ============================================================================
//
//   Expressions
//
// ============================================================================

bool assembler::immediate(value_t &v)
// ----------------------------------------------------------------------------
//   Parse an immediate, with optional '#'
// ----------------------------------------------------------------------------
{
    match('#');
    xunknown = false;
    xsymbolic = false;
    return expression(v);
}


static int binary_level(char c, char n, unsigned &width)
// ----------------------------------------------------------------------------
//   Return precedence level of a binary operator
// ----------------------------------------------------------------------------
{
    width = 1;
    switch (c)
    {
    case '|':   return 1;
    case '^':   return 2;
    case '&':   return 3;
    case '<':   if (n == '<') { width = 2; return 4; } return 0;
    case '>':   if (n == '>') { width = 2; return 4; } return 0;
    case '+':
    case '-':   return 5;
    case '*':
    case '/':
    case '%':   return 6;
    }
    return 0;
}


bool assembler::expression(value_t &v, int level)
// ----------------------------------------------------------------------------
//   Parse an expression using precedence climbing
// ----------------------------------------------------------------------------
{
    if (!primary(v))
        return false;
    for (;;)
    {
        skip_spaces();
        if (lp >= le)
            return true;
        unsigned width;
        char     op   = *lp;
        int      prec = binary_level(op, lp + 1 < le ? lp[1] : 0, width);
        if (prec <= level)
            return true;
        lp += width;
        value_t r;
        if (!expression(r, prec))
            return false;
        switch (op)
        {
        case '|': v |= r; break;
        case '^': v ^= r; break;
        case '&': v &= r; break;
        case '<': v = (r >= 0 && r < 64) ? v << r : 0; break;
        case '>': v = (r >= 0 && r < 64) ? v >> r : 0; break;
        case '+': v += r; break;
        case '-': v -= r; break;
        case '*': v *= r; break;
        case '/':
        case '%':
            if (r == 0)
            {
                if (xunknown)
                    v = 0;
                else
                    return fail("Division by zero in expression");
            }
            else
            {
                v = op == '/' ? v / r : v % r;
            }
            break;
        }
    }
}


bool assembler::primary(value_t &v)
// ----------------------------------------------------------------------------
//   Parse a primary expression
// ----------------------------------------------------------------------------
{
    skip_spaces();
    if (lp >= le)
        return fail("Expected expression");

    char c = *lp;
    if (c == '(')
    {
        lp++;
        if (!expression(v))
            return false;
        return expect(')');
    }
    if (c == '-' || c == '+' || c == '~' || c == '!')
    {
        lp++;
        if (!primary(v))
            return false;
        v = c == '-' ? -v : c == '~' ? ~v : c == '!' ? !v : v;
        return true;
    }
    if (c >= '0' && c <= '9')
    {
        unsigned base = 10;
        if (c == '0' && lp + 1 < le)
        {
            char n = lower(lp[1]);
            if (n == 'x')
                base = 16;
            else if (n == 'b')
                base = 2;
            else if (n == 'o')
                base = 8;
            if (base != 10)
                lp += 2;
        }
        const char *start = lp;
        uint64_t r = 0;
        while (lp < le)
        {
            char d = lower(*lp);
            unsigned dv = (d >= '0' && d <= '9') ? d - '0'
                        : (d >= 'a' && d <= 'z') ? d - 'a' + 10
                        : 99;
            if (d == '_')
            {
                lp++;
                continue;
            }
            if (dv == 99)
                break;
            if (dv >= base)
                return fail("Invalid digit in number");
            r = r * base + dv;
            lp++;
        }
        if (lp == start)
            return fail("Invalid number");
        v = value_t(r);
        return true;
    }
    if (c == '\'')
    {
        // Character constant
        if (lp + 2 < le && lp[1] == '\\' && lp + 3 < le && lp[3] == '\'')
        {
            char e = lp[2];
            v = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r'
                : e == '0' ? 0 : e;
            lp += 4;
            return true;
        }
        if (lp + 2 < le && lp[2] == '\'')
        {
            v = byte(lp[1]);
            lp += 3;
            return true;
        }
        return fail("Invalid character constant");
    }
    if (is_symbol_initial(c))
    {
        const char *name = lp;
        while (lp < le && is_symbol_char(*lp))
            lp++;
        size_t len = lp - name;
        if (len == 1 && *name == '.')
        {
            v = pc;
            xsymbolic = true;
            return true;
        }
        if (symbol *sym = lookup(name, len))
        {
            // A label not yet reached in this pass has its address from the
            // previous pass: move it like the labels already reached
            v = sym->value;
            if (sym->address)
            {
                xsymbolic = true;
                if (sym->pass != pass)
                    v += slip;
            }
            return true;
        }
        for (unsigned i = 0; i < NATIVE_API_COUNT; i++)
        {
            if (strlen(api_names[i]) == len &&
                memcmp(api_names[i], name, len) == 0)
            {
                v = 4 * i;
                return true;
            }
        }
        if (reg_name(name, len) >= 0 || sreg_name(name, len) >= 0)
        {
            lp = name;
            return fail("Register used in expression");
        }
        if (pass > 1)
        {
            lp = name;
            char buf[40];
            snprintf(buf, sizeof(buf), "%.*s",
                     int(len < 32 ? len : 32), name);
            return fail("Undefined symbol", buf);
        }
        v = 0;
        xunknown = true;
        xsymbolic = true;
        unresolved = true;
        return true;
    }
    return fail("Invalid expression");
}


bool assembler::float_immediate(double &d)
// ----------------------------------------------------------------------------
//   Parse a floating-point immediate (simple decimal syntax)
// ----------------------------------------------------------------------------
{
    match('#');
    skip_spaces();
    bool neg = false;
    if (lp < le && (*lp == '-' || *lp == '+'))
        neg = *lp++ == '-';

    uint64_t mant = 0;
    int      exp  = 0;
    bool     any  = false;
    while (lp < le && *lp >= '0' && *lp <= '9')
    {
        if (mant < 100000000000000000ULL)
            mant = mant * 10 + (*lp - '0');
        else
            exp++;
        lp++;
        any = true;
    }
    if (lp < le && *lp == '.')
    {
        lp++;
        while (lp < le && *lp >= '0' && *lp <= '9')
        {
            if (mant < 100000000000000000ULL)
            {
                mant = mant * 10 + (*lp - '0');
                exp--;
            }
            lp++;
            any = true;
        }
    }
    if (!any)
        return fail("Expected floating-point number");
    if (lp < le && lower(*lp) == 'e')
    {
        lp++;
        bool eneg = false;
        if (lp < le && (*lp == '-' || *lp == '+'))
            eneg = *lp++ == '-';
        int e = 0;
        while (lp < le && *lp >= '0' && *lp <= '9')
            e = e * 10 + (*lp++ - '0');
        exp += eneg ? -e : e;
    }
    double r = double(mant);
    double scale = 1.0;
    int    ae = exp < 0 ? -exp : exp;
    double p10 = 10.0;
    while (ae)
    {
        if (ae & 1)
            scale *= p10;
        p10 *= p10;
        ae >>= 1;
    }
    r = exp < 0 ? r / scale : r * scale;
    d = neg ? -r : r;
    return true;
}



// ============================================================================
//
//   Registers and operands
//
// ============================================================================

int assembler::reg_name(const char *s, size_t len)
// ----------------------------------------------------------------------------
//   Identify a core register name
// ----------------------------------------------------------------------------
{
    if (len >= 2 && len <= 3 && lower(s[0]) == 'r')
    {
        unsigned n = 0;
        for (size_t i = 1; i < len; i++)
        {
            if (s[i] < '0' || s[i] > '9')
                goto named;
            n = n * 10 + s[i] - '0';
        }
        if (len == 3 && s[1] == '0')
            return -1;
        return n < 16 ? int(n) : -1;
    }
named:
    if (same(s, len, "sp"))     return 13;
    if (same(s, len, "lr"))     return 14;
    if (same(s, len, "pc"))     return 15;
    if (same(s, len, "ip"))     return 12;
    if (same(s, len, "fp"))     return 11;
    if (same(s, len, "sl"))     return 10;
    if (same(s, len, "sb"))     return 9;
    return -1;
}


int assembler::sreg_name(const char *s, size_t len)
// ----------------------------------------------------------------------------
//   Identify a single-precision register name
// ----------------------------------------------------------------------------
{
    if (len < 2 || len > 3 || lower(s[0]) != 's')
        return -1;
    unsigned n = 0;
    for (size_t i = 1; i < len; i++)
    {
        if (s[i] < '0' || s[i] > '9')
            return -1;
        n = n * 10 + s[i] - '0';
    }
    if (len == 3 && s[1] == '0')
        return -1;
    return n < 32 ? int(n) : -1;
}


bool assembler::peek_reg()
// ----------------------------------------------------------------------------
//   Check if next token is a core register
// ----------------------------------------------------------------------------
{
    skip_spaces();
    const char *s = lp;
    while (s < le && is_symbol_char(*s))
        s++;
    return reg_name(lp, s - lp) >= 0;
}


bool assembler::peek_sreg()
// ----------------------------------------------------------------------------
//   Check if next token is a floating-point register
// ----------------------------------------------------------------------------
{
    skip_spaces();
    const char *s = lp;
    while (s < le && is_symbol_char(*s))
        s++;
    return sreg_name(lp, s - lp) >= 0;
}


bool assembler::peek_immediate()
// ----------------------------------------------------------------------------
//   Check if next token looks like an immediate
// ----------------------------------------------------------------------------
{
    skip_spaces();
    return lp < le && *lp == '#';
}


bool assembler::reg(unsigned &r)
// ----------------------------------------------------------------------------
//   Parse a core register
// ----------------------------------------------------------------------------
{
    skip_spaces();
    const char *s = lp;
    while (s < le && is_symbol_char(*s))
        s++;
    int n = reg_name(lp, s - lp);
    if (n < 0)
        return fail("Expected register");
    r = unsigned(n);
    lp = s;
    return true;
}


bool assembler::sreg(unsigned &r)
// ----------------------------------------------------------------------------
//   Parse a floating-point register
// ----------------------------------------------------------------------------
{
    skip_spaces();
    const char *s = lp;
    while (s < le && is_symbol_char(*s))
        s++;
    int n = sreg_name(lp, s - lp);
    if (n < 0)
        return fail("Expected floating-point register");
    r = unsigned(n);
    lp = s;
    return true;
}


bool assembler::reglist(uint32_t &list)
// ----------------------------------------------------------------------------
//   Parse a register list such as {r0-r3, lr}
// ----------------------------------------------------------------------------
{
    list = 0;
    if (!expect('{'))
        return false;
    do
    {
        unsigned first, last;
        if (!reg(first))
            return false;
        last = first;
        if (match('-') && !reg(last))
            return false;
        if (last < first)
            return fail("Invalid register range");
        for (unsigned r = first; r <= last; r++)
            list |= 1u << r;
    } while (match(','));
    return expect('}');
}


bool assembler::sreglist(unsigned &first, unsigned &count)
// ----------------------------------------------------------------------------
//   Parse a consecutive list of S registers such as {s16-s31}
// ----------------------------------------------------------------------------
{
    if (!expect('{'))
        return false;
    unsigned last;
    if (!sreg(first))
        return false;
    last = first;
    if (match('-'))
    {
        if (!sreg(last))
            return false;
    }
    else
    {
        while (match(','))
        {
            unsigned next;
            if (!sreg(next))
                return false;
            if (next != last + 1)
                return fail("Registers must be consecutive");
            last = next;
        }
    }
    if (last < first)
        return fail("Invalid register range");
    count = last - first + 1;
    return expect('}');
}


bool assembler::shift(unsigned &type, unsigned &amount, bool allow_rrx)
// ----------------------------------------------------------------------------
//   Parse a shift specification, e.g. "lsl #3"
// ----------------------------------------------------------------------------
{
    if (allow_rrx && match_word("rrx"))
    {
        type = 3;
        amount = 0;
        return true;
    }
    if (match_word("lsl"))
        type = 0;
    else if (match_word("lsr"))
        type = 1;
    else if (match_word("asr"))
        type = 2;
    else if (match_word("ror"))
        type = 3;
    else
        return fail("Expected shift");
    if (peek_reg())
        return fail("Register-controlled shift not allowed here");
    value_t v;
    if (!immediate(v))
        return false;
    value_t lo = type == 0 ? 0 : 1;
    value_t hi = (type == 1 || type == 2) ? 32 : 31;
    if (v < lo || v > hi)
        return fail("Shift amount out of range");
    amount = unsigned(v) & 31;
    return true;
}



// ============================================================================
//
//   Emission
//
// ============================================================================

bool assembler::emit8(unsigned b)
// ----------------------------------------------------------------------------
//   Emit a byte
// ----------------------------------------------------------------------------
{
    if (outsize >= maxout)
    {
        nospace = true;
        return fail("Code too large");
    }
    out[outsize++] = byte(b);
    pc = outsize;
    return true;
}


bool assembler::emit16(unsigned h)
// ----------------------------------------------------------------------------
//   Emit a halfword (little-endian)
// ----------------------------------------------------------------------------
{
    if (pc & 1)
        return fail("Instruction at odd address (use .align)");
    return emit8(h & 0xFF) && emit8((h >> 8) & 0xFF);
}


bool assembler::emit32(unsigned h1, unsigned h2)
// ----------------------------------------------------------------------------
//   Emit a 32-bit Thumb instruction (two halfwords)
// ----------------------------------------------------------------------------
{
    return emit16(h1) && emit16(h2);
}


bool assembler::align(unsigned n, bool code)
// ----------------------------------------------------------------------------
//   Align the current address, padding with NOP in code
// ----------------------------------------------------------------------------
{
    if (n == 0 || (n & (n - 1)))
        return fail("Alignment must be a power of 2");
    if ((pc & 1) && n > 1 && !emit8(0))
        return false;
    while (pc % n)
        if (!(code ? emit16(0xBF00) : emit16(0)))
            return false;
    return true;
}


bool assembler::flush_pool()
// ----------------------------------------------------------------------------
//   Emit pending literals
// ----------------------------------------------------------------------------
{
    if (pending >= nliterals)
        return true;
    if (!align(4, false))
        return false;
    for (size_t i = pending; i < nliterals; i++)
    {
        literal &l = literals[i];
        int32_t  addr = int32_t(pc);
        bool     dup  = false;
        for (size_t j = pending; j < i; j++)
        {
            if (literals[j].value == l.value)
            {
                addr = literals[j].address;
                dup = true;
                break;
            }
        }
        if (l.address != addr || i >= prevliterals)
            changed = true;
        l.address = addr;
        if (!dup)
        {
            uint32_t v = uint32_t(l.value);
            if (!emit16(v & 0xFFFF) || !emit16(v >> 16))
                return false;
        }
    }
    pending = nliterals;
    pool++;
    return true;
}



// ============================================================================
//
//   Directives
//
// ============================================================================

bool assembler::directive(const char *name, size_t len)
// ----------------------------------------------------------------------------
//   Process an assembler directive
// ----------------------------------------------------------------------------
{
#define IS(s)   same(name, len, s)

    if (IS("word") || IS("long") || IS("4byte") ||
        IS("hword") || IS("short") || IS("2byte") || IS("byte"))
    {
        unsigned size = IS("byte") ? 1
                      : (IS("hword") || IS("short") || IS("2byte")) ? 2
                                                                     : 4;
        if (at_end())
            return true;
        do
        {
            value_t v;
            if (!immediate(v))
                return false;
            for (unsigned i = 0; i < size; i++)
                if (!emit8(unsigned(v >> (8 * i))))
                    return false;
        } while (match(','));
        return true;
    }

    if (IS("float") || IS("single"))
    {
        do
        {
            double d;
            if (!float_immediate(d))
                return false;
            union { float f; uint32_t u; } fu;
            fu.f = float(d);
            for (unsigned i = 0; i < 4; i++)
                if (!emit8(fu.u >> (8 * i)))
                    return false;
        } while (match(','));
        return true;
    }

    if (IS("ascii") || IS("asciz") || IS("string"))
    {
        bool zero = !IS("ascii");
        do
        {
            skip_spaces();
            if (lp >= le || (*lp != '"' && *lp != '\''))
                return fail("Expected string");
            char q = *lp++;
            while (lp < le && *lp != q)
            {
                char c = *lp++;
                if (c == '\\' && lp < le)
                {
                    char e = *lp++;
                    c = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r'
                        : e == '0' ? 0 : e;
                }
                if (!emit8(byte(c)))
                    return false;
            }
            if (!match(q))
                return fail("Unterminated string");
            if (zero && !emit8(0))
                return false;
        } while (match(','));
        return true;
    }

    if (IS("align") || IS("p2align") || IS("balign"))
    {
        value_t v = IS("balign") ? 4 : 2;
        if (!at_end() && !immediate(v))
            return false;
        if (!IS("balign"))
        {
            if (v < 0 || v > 12)
                return fail("Invalid alignment");
            v = 1 << v;
        }
        if (v < 1 || v > 4096)
            return fail("Invalid alignment");
        return align(unsigned(v), true);
    }

    if (IS("space") || IS("skip") || IS("zero"))
    {
        value_t n, fill = 0;
        if (!immediate(n))
            return false;
        if (match(',') && !immediate(fill))
            return false;
        if (n < 0 || n > 65536)
            return fail("Invalid size");
        while (n--)
            if (!emit8(unsigned(fill)))
                return false;
        return true;
    }

    if (IS("equ") || IS("set"))
    {
        skip_spaces();
        const char *sym = lp;
        while (lp < le && is_symbol_char(*lp))
            lp++;
        size_t slen = lp - sym;
        if (!slen)
            return fail("Expected symbol name");
        if (!expect(','))
            return false;
        value_t v;
        if (!immediate(v))
            return false;
        return define(sym, slen, v, xsymbolic);
    }

    if (IS("ltorg") || IS("pool"))
        return flush_pool();

    if (IS("end"))
    {
        lp = le;
        return true;
    }

    // Directives accepted for compatibility with GNU sources, and ignored
    static const char *const ignored[] =
    {
        "thumb", "syntax", "text", "code", "global", "globl", "thumb_func",
        "type", "size", "fpu", "cpu", "arch", "section", "func", "endfunc",
        "fnstart", "fnend", "cantunwind", "eabi_attribute", "file", "ident",
        "weak", "hidden", "local", "arm", "force_thumb"
    };
    for (const char *ign : ignored)
    {
        if (IS(ign))
        {
            lp = le;
            return true;
        }
    }
#undef IS

    lp = name - 1;
    return fail("Unknown directive");
}



// ============================================================================
//
//   Instruction dispatch
//
// ============================================================================

bool assembler::narrow_flags_ok(bool s) const
// ----------------------------------------------------------------------------
//   16-bit data-processing forms set flags outside IT, not inside
// ----------------------------------------------------------------------------
{
    return s ? itcount == 0 : itcount != 0;
}


bool assembler::is_wide() const
// ----------------------------------------------------------------------------
//   Check if current statement was forced wide in a previous pass
// ----------------------------------------------------------------------------
{
    return statement < maxstatements &&
        (wide[statement / 8] & (1 << (statement % 8)));
}


void assembler::set_wide()
// ----------------------------------------------------------------------------
//   Remember that the current statement must be wide
// ----------------------------------------------------------------------------
{
    if (statement < maxstatements && !is_wide())
    {
        wide[statement / 8] |= 1 << (statement % 8);
        changed = true;
    }
}


bool assembler::instruction(const char *name, size_t len)
// ----------------------------------------------------------------------------
//   Decode and assemble an instruction
// ----------------------------------------------------------------------------
{
    // Split the mnemonic and qualifiers such as ".w" or ".f32"
    size_t      hlen  = 0;
    const char *q[2]  = { nullptr, nullptr };
    size_t      ql[2] = { 0, 0 };
    unsigned    nq    = 0;
    while (hlen < len && name[hlen] != '.')
        hlen++;
    for (size_t i = hlen; i < len; )
    {
        size_t j = i + 1;
        while (j < len && name[j] != '.')
            j++;
        if (nq >= 2)
            return fail("Too many qualifiers");
        q[nq] = name + i + 1;
        ql[nq] = j - i - 1;
        nq++;
        i = j;
    }

    int width = 0;
    for (unsigned i = 0; i < nq; i++)
    {
        if (same(q[i], ql[i], "w"))
            width = 2;
        else if (same(q[i], ql[i], "n"))
            width = 1;
    }

    // IT blocks: it, itt, ite, ittt, ...
    if (hlen >= 2 && hlen <= 5 && lower(name[0]) == 'i' && lower(name[1]) == 't')
    {
        bool ok = true;
        for (size_t i = 2; i < hlen; i++)
            if (lower(name[i]) != 't' && lower(name[i]) != 'e')
                ok = false;
        if (ok)
            return op_it(name + 2, hlen - 2);
    }

    // Find the longest valid mnemonic prefix
    const mnemonic *best = nullptr;
    size_t          blen = 0;
    bool            s    = false;
    unsigned        cond = 14;
    for (const mnemonic &m : mnemonics)
    {
        size_t ml = strlen(m.name);
        if (ml > hlen || ml <= blen)
            continue;
        bool pfx = true;
        for (size_t i = 0; i < ml && pfx; i++)
            pfx = lower(name[i]) == m.name[i];
        if (!pfx)
            continue;

        size_t   r  = ml;
        bool     ms = false;
        unsigned mc = 14;
        if ((m.flags & S_OK) && r < hlen && lower(name[r]) == 's' &&
            (hlen - r == 1 || hlen - r == 3))
        {
            ms = true;
            r++;
        }
        if (hlen - r == 2)
        {
            char c0 = lower(name[r]), c1 = lower(name[r + 1]);
            if (c0 == 'h' && c1 == 's')
                mc = 2;
            else if (c0 == 'l' && c1 == 'o')
                mc = 3;
            else
            {
                mc = 99;
                for (unsigned c = 0; c < 15; c++)
                    if (conditions[2*c] == c0 && conditions[2*c+1] == c1)
                        mc = c;
            }
            if (mc == 99)
                continue;
            r += 2;
        }
        if (r != hlen)
            continue;
        best = &m;
        blen = ml;
        s = ms;
        cond = mc;
    }
    if (!best)
    {
        lp = name;
        return fail("Unknown instruction");
    }

    // Check conditions against IT block
    unsigned op = best->op;
    bool     init = itcount > 0;
    if (init)
    {
        if (best->flags & NO_IT)
            return fail("Instruction not allowed in IT block");
        if (cond != itconds[itindex])
            return fail("Condition does not match IT block");
        if (op == OP_B && itcount > 1)
            return fail("Branch must be last in IT block");
    }
    else if (cond != 14 && op != OP_B)
    {
        return fail("Conditional instruction outside IT block");
    }

    // Instructions are halfword-aligned, like in GNU as
    if ((pc & 1) && !emit8(0))
        return false;

    uint32_t start = pc;
    bool     ok    = false;
    switch (op)
    {
    case OP_AND: ok = op_dataproc(0, s, width);         break;
    case OP_BIC: ok = op_dataproc(1, s, width);         break;
    case OP_ORR: ok = op_dataproc(2, s, width);         break;
    case OP_ORN: ok = op_dataproc(3, s, width);         break;
    case OP_EOR: ok = op_dataproc(4, s, width);         break;
    case OP_ADC: ok = op_dataproc(10, s, width);        break;
    case OP_SBC: ok = op_dataproc(11, s, width);        break;
    case OP_RSB: ok = op_dataproc(14, s, width);        break;
    case OP_ADD: ok = op_addsub(false, s, width, false); break;
    case OP_SUB: ok = op_addsub(true, s, width, false); break;
    case OP_ADDW: ok = op_addsub(false, false, 2, true); break;
    case OP_SUBW: ok = op_addsub(true, false, 2, true); break;
    case OP_MOV: ok = op_mov(s, width);                 break;
    case OP_MVN: ok = op_mvn(s, width);                 break;
    case OP_CMP: ok = op_compare(13, width);            break;
    case OP_CMN: ok = op_compare(8, width);             break;
    case OP_TST: ok = op_compare(0, width);             break;
    case OP_TEQ: ok = op_compare(4, width);             break;
    case OP_NEG:
    {
        // NEG Rd, Rm is RSB Rd, Rm, #0
        unsigned rd, rm;
        if (!reg(rd) || !expect(',') || !reg(rm))
            return false;
        bool nw = width == 1 || (width == 0 && !is_wide());
        if (nw && rd < 8 && rm < 8 && narrow_flags_ok(s))
            ok = emit16(0x4240 | rm << 3 | rd);
        else
            ok = emit32(0xF1C0 | s << 4 | rm, rd << 8);
        break;
    }
    case OP_LSL: ok = op_shift(0, s, width);            break;
    case OP_LSR: ok = op_shift(1, s, width);            break;
    case OP_ASR: ok = op_shift(2, s, width);            break;
    case OP_ROR: ok = op_shift(3, s, width);            break;
    case OP_RRX: ok = op_rrx(s);                        break;
    case OP_MUL: ok = op_mul(s, width);                 break;
    case OP_MLA: ok = op_mla(false);                    break;
    case OP_MLS: ok = op_mla(true);                     break;
    case OP_SMULL: ok = op_long_mul(0xFB80);            break;
    case OP_UMULL: ok = op_long_mul(0xFBA0);            break;
    case OP_SMLAL: ok = op_long_mul(0xFBC0);            break;
    case OP_UMLAL: ok = op_long_mul(0xFBE0);            break;
    case OP_SDIV: ok = op_div(false);                   break;
    case OP_UDIV: ok = op_div(true);                    break;
    case OP_CLZ:
    case OP_RBIT:
    case OP_REV:
    case OP_REV16:
    case OP_REVSH: ok = op_misc(op, width);             break;
    case OP_SXTB:
    case OP_SXTH:
    case OP_UXTB:
    case OP_UXTH: ok = op_extend(op, width);            break;
    case OP_UBFX:
    case OP_SBFX:
    case OP_BFI:
    case OP_BFC: ok = op_bitfield(op);                  break;
    case OP_MOVW: ok = op_movwt(false);                 break;
    case OP_MOVT: ok = op_movwt(true);                  break;
    case OP_ADR: ok = op_adr(width);                    break;
    case OP_LDR: ok = op_ldst(4, true, false, width);   break;
    case OP_LDRB: ok = op_ldst(1, true, false, width);  break;
    case OP_LDRH: ok = op_ldst(2, true, false, width);  break;
    case OP_LDRSB: ok = op_ldst(1, true, true, width);  break;
    case OP_LDRSH: ok = op_ldst(2, true, true, width);  break;
    case OP_STR: ok = op_ldst(4, false, false, width);  break;
    case OP_STRB: ok = op_ldst(1, false, false, width); break;
    case OP_STRH: ok = op_ldst(2, false, false, width); break;
    case OP_LDRD: ok = op_ldst_dual(true);              break;
    case OP_STRD: ok = op_ldst_dual(false);             break;
    case OP_LDM: ok = op_ldm(true, false, width);       break;
    case OP_LDMDB: ok = op_ldm(true, true, width);      break;
    case OP_STM: ok = op_ldm(false, false, width);      break;
    case OP_STMDB: ok = op_ldm(false, true, width);     break;
    case OP_PUSH: ok = op_push(false, width);           break;
    case OP_POP: ok = op_push(true, width);             break;
    case OP_B: ok = op_branch(false, init ? 14 : cond, width); break;
    case OP_BL: ok = op_branch(true, 14, width);        break;
    case OP_BX: ok = op_bx(false);                      break;
    case OP_BLX: ok = op_bx(true);                      break;
    case OP_CBZ: ok = op_cbz(false);                    break;
    case OP_CBNZ: ok = op_cbz(true);                    break;
    case OP_NOP:
        ok = (width == 2 || (width == 0 && is_wide()))
            ? emit32(0xF3AF, 0x8000) : emit16(0xBF00);
        break;
    case OP_BKPT: ok = op_imm8(0xBE00, 255);            break;
    case OP_SVC: ok = op_imm8(0xDF00, 255);             break;
    case OP_UDF: ok = op_imm8(0xDE00, 255);             break;
    case OP_RPL: ok = op_rpl();                         break;
    case OP_DSP: ok = op_dsp(best->index);              break;
    case OP_VADD: ok = op_vfp3(0xEE30, 0x0A00, true);   break;
    case OP_VSUB: ok = op_vfp3(0xEE30, 0x0A40, true);   break;
    case OP_VMUL: ok = op_vfp3(0xEE20, 0x0A00, true);   break;
    case OP_VNMUL: ok = op_vfp3(0xEE20, 0x0A40, true);  break;
    case OP_VDIV: ok = op_vfp3(0xEE80, 0x0A00, true);   break;
    case OP_VMLA: ok = op_vfp3(0xEE00, 0x0A00, false);  break;
    case OP_VMLS: ok = op_vfp3(0xEE00, 0x0A40, false);  break;
    case OP_VFMA: ok = op_vfp3(0xEEA0, 0x0A00, false);  break;
    case OP_VFMS: ok = op_vfp3(0xEEA0, 0x0A40, false);  break;
    case OP_VABS: ok = op_vfp2(0xEEB0, 0x0AC0);         break;
    case OP_VNEG: ok = op_vfp2(0xEEB1, 0x0A40);         break;
    case OP_VSQRT: ok = op_vfp2(0xEEB1, 0x0AC0);        break;
    case OP_VMOV: ok = op_vmov();                       break;
    case OP_VCMP: ok = op_vcmp(false);                  break;
    case OP_VCMPE: ok = op_vcmp(true);                  break;
    case OP_VCVT:
        if (nq != 2)
            return fail("VCVT needs two types, e.g. vcvt.s32.f32");
        ok = op_vcvt(q[0], ql[0], q[1], ql[1]);
        break;
    case OP_VLDR: ok = op_vldst(true);                  break;
    case OP_VSTR: ok = op_vldst(false);                 break;
    case OP_VPUSH: ok = op_vpush(false);                break;
    case OP_VPOP: ok = op_vpush(true);                  break;
    case OP_VMRS: ok = op_vmrs(true);                   break;
    case OP_VMSR: ok = op_vmrs(false);                  break;
    }
    if (!ok)
        return false;

    // Check floating-point data types
    if (op >= OP_VADD && op != OP_VCVT)
    {
        for (unsigned i = 0; i < nq; i++)
            if (!same(q[i], ql[i], "f32") && !same(q[i], ql[i], "32") &&
                !same(q[i], ql[i], "w") && !same(q[i], ql[i], "n"))
                return fail("Only single precision (.f32) is supported");
    }

    // Record size for convergence and check for explicit narrow request
    uint32_t size = pc - start;
    if (size > 2)
    {
        if (width == 1)
            return fail("No 16-bit encoding for this instruction");
        set_wide();
    }

    if (init)
    {
        itindex++;
        itcount--;
    }
    statement++;
    return true;
}



// ============================================================================
//
//   Immediate encoding helpers
//
// ============================================================================

int assembler::modimm(uint32_t v)
// ----------------------------------------------------------------------------
//   Return the 12-bit modified immediate for v, or -1
// ----------------------------------------------------------------------------
{
    if (v <= 0xFF)
        return int(v);
    uint32_t b = v & 0xFF;
    if (v == (b | b << 16))
        return int(0x100 | b);
    b = (v >> 8) & 0xFF;
    if (v == (b << 8 | b << 24))
        return int(0x200 | b);
    b = v & 0xFF;
    if (v == b * 0x01010101u)
        return int(0x300 | b);
    for (unsigned rot = 8; rot < 32; rot++)
    {
        uint32_t x = (v << rot) | (v >> (32 - rot));
        if (x <= 0xFF && (x & 0x80))
            return int(rot << 7 | (x & 0x7F));
    }
    return -1;
}


void assembler::put_modimm(unsigned &h1, unsigned &h2, unsigned imm12)
// ----------------------------------------------------------------------------
//   Put a 12-bit immediate in i:imm3:imm8 fields
// ----------------------------------------------------------------------------
{
    h1 |= ((imm12 >> 11) & 1) << 10;
    h2 |= ((imm12 >> 8) & 7) << 12 | (imm12 & 0xFF);
}


void assembler::put_imm16(unsigned &h1, unsigned &h2, unsigned imm16)
// ----------------------------------------------------------------------------
//   Put a 16-bit immediate in imm4:i:imm3:imm8 fields
// ----------------------------------------------------------------------------
{
    h1 |= (imm16 >> 12) & 0xF;
    put_modimm(h1, h2, imm16 & 0xFFF);
}



// ============================================================================
//
//   Data processing
//
// ============================================================================

struct assembler::operand
// ----------------------------------------------------------------------------
//   Flexible second operand
// ----------------------------------------------------------------------------
{
    bool        is_imm;
    value_t     imm;
    unsigned    rm;
    unsigned    type;
    unsigned    amount;
    bool        shifted;
};


#define PARSE_OP2(o)                                                    \
    do                                                                  \
    {                                                                   \
        o.shifted = false;                                              \
        o.type = 0;                                                     \
        o.amount = 0;                                                   \
        if (peek_reg())                                                 \
        {                                                               \
            o.is_imm = false;                                           \
            if (!reg(o.rm))                                             \
                return false;                                           \
            if (match(','))                                             \
            {                                                           \
                if (!shift(o.type, o.amount))                           \
                    return false;                                       \
                o.shifted = o.type != 0 || o.amount != 0;               \
            }                                                           \
        }                                                               \
        else                                                            \
        {                                                               \
            o.is_imm = true;                                            \
            if (!immediate(o.imm))                                      \
                return false;                                           \
        }                                                               \
    } while (0)


#define PARSE_DP(rd, rn, o)                                             \
    do                                                                  \
    {                                                                   \
        if (!reg(rd) || !expect(','))                                   \
            return false;                                               \
        rn = rd;                                                        \
        if (peek_reg())                                                 \
        {                                                               \
            unsigned r2;                                                \
            const char *save = lp;                                      \
            if (!reg(r2))                                               \
                return false;                                           \
            if (match(','))                                             \
            {                                                           \
                skip_spaces();                                          \
                const char *s2 = lp;                                    \
                if (match_word("lsl") || match_word("lsr") ||           \
                    match_word("asr") || match_word("ror") ||           \
                    match_word("rrx"))                                  \
                {                                                       \
                    lp = save;                                          \
                }                                                       \
                else                                                    \
                {                                                       \
                    lp = s2;                                            \
                    rn = r2;                                            \
                }                                                       \
            }                                                           \
            else                                                        \
            {                                                           \
                lp = save;                                              \
            }                                                           \
        }                                                               \
        PARSE_OP2(o);                                                   \
    } while (0)


bool assembler::op_dataproc(unsigned op, bool s, int width)
// ----------------------------------------------------------------------------
//   AND, BIC, ORR, ORN, EOR, ADC, SBC, RSB
// ----------------------------------------------------------------------------
{
    unsigned rd, rn;
    operand  o;
    PARSE_DP(rd, rn, o);
    bool nw = width == 1 || (width == 0 && !is_wide());

    if (!o.is_imm)
    {
        unsigned alu = op == 0 ? 0 : op == 4 ? 1 : op == 10 ? 5
                     : op == 11 ? 6 : op == 2 ? 12 : op == 1 ? 14 : 99;
        bool comm = op == 0 || op == 4 || op == 10 || op == 2;
        if (nw && alu != 99 && !o.shifted && rd < 8 && rn < 8 && o.rm < 8 &&
            narrow_flags_ok(s))
        {
            if (rd == rn)
                return emit16(0x4000 | alu << 6 | o.rm << 3 | rd);
            if (comm && rd == o.rm)
                return emit16(0x4000 | alu << 6 | rn << 3 | rd);
        }
        return emit32(0xEA00 | op << 5 | s << 4 | rn,
                      (o.amount >> 2) << 12 | rd << 8 |
                      (o.amount & 3) << 6 | o.type << 4 | o.rm);
    }

    uint32_t v = uint32_t(o.imm);
    if (op == 14 && v == 0 && nw && rd < 8 && rn < 8 && narrow_flags_ok(s))
        return emit16(0x4240 | rn << 3 | rd);

    int m = modimm(v);
    if (m < 0)
    {
        // Try the complementary operation
        unsigned alt = op == 0 ? 1 : op == 1 ? 0 : op == 2 ? 3 : op == 3 ? 2
                     : op == 10 ? 11 : op == 11 ? 10 : 99;
        if (alt != 99)
        {
            m = modimm(~v);
            if (m >= 0)
                op = alt;
        }
    }
    if (m < 0)
        return fail("Immediate value cannot be encoded");
    unsigned h1 = 0xF000 | op << 5 | s << 4 | rn;
    unsigned h2 = rd << 8;
    put_modimm(h1, h2, unsigned(m));
    return emit32(h1, h2);
}


bool assembler::op_addsub(bool sub, bool s, int width, bool plain12)
// ----------------------------------------------------------------------------
//   ADD, SUB, ADDW, SUBW
// ----------------------------------------------------------------------------
{
    unsigned rd, rn;
    operand  o;
    PARSE_DP(rd, rn, o);
    bool nw = width == 1 || (width == 0 && !is_wide());
    unsigned op = sub ? 13 : 8;

    if (!o.is_imm)
    {
        if (plain12)
            return fail("Expected immediate");
        if (nw && !o.shifted)
        {
            if (rd < 8 && rn < 8 && o.rm < 8 && narrow_flags_ok(s))
                return emit16((sub ? 0x1A00 : 0x1800) |
                              o.rm << 6 | rn << 3 | rd);
            if (!sub && !s && (rd == rn || rd == o.rm))
            {
                unsigned other = rd == rn ? o.rm : rn;
                if (!(rd == 15 && other == 15))
                    return emit16(0x4400 | (rd >> 3) << 7 | other << 3 |
                                  (rd & 7));
            }
        }
        return emit32(0xEA00 | op << 5 | s << 4 | rn,
                      (o.amount >> 2) << 12 | rd << 8 |
                      (o.amount & 3) << 6 | o.type << 4 | o.rm);
    }

    // Immediate forms, try both signs when needed
    uint32_t v  = uint32_t(o.imm);
    uint32_t nv = uint32_t(-int64_t(int32_t(v)));
    if (plain12)
    {
        if (v > 4095 && nv <= 4095)
        {
            sub = !sub;
            v = nv;
        }
        if (v > 4095)
            return fail("Immediate out of range (0-4095)");
        unsigned h1 = (sub ? 0xF2A0 : 0xF200) | rn;
        unsigned h2 = rd << 8;
        put_modimm(h1, h2, v);
        return emit32(h1, h2);
    }

    if (nw)
    {
        for (unsigned attempt = 0; attempt < 2; attempt++)
        {
            bool     sb = attempt ? !sub : sub;
            uint32_t iv = attempt ? nv : v;
            if (attempt && (int32_t(v) >= 0 || v == 0x80000000u))
                break;
            if (!sb && !s && rn == 13 && rd < 8 && iv % 4 == 0 && iv <= 1020)
                return emit16(0xA800 | rd << 8 | iv >> 2);
            if (!s && rn == 13 && rd == 13 && iv % 4 == 0 && iv <= 508)
                return emit16(0xB000 | (sb ? 0x80 : 0) | iv >> 2);
            if (!sb && !s && rn == 15 && rd < 8 && iv % 4 == 0 && iv <= 1020)
                return emit16(0xA000 | rd << 8 | iv >> 2);
            if (rd < 8 && rn < 8 && narrow_flags_ok(s))
            {
                if (rd == rn && iv <= 255)
                    return emit16((sb ? 0x3800 : 0x3000) | rd << 8 | iv);
                if (iv <= 7)
                    return emit16((sb ? 0x1E00 : 0x1C00) |
                                  iv << 6 | rn << 3 | rd);
            }
        }
    }

    bool negfirst = int32_t(v) < 0 && v != 0x80000000u;
    for (unsigned attempt = 0; attempt < 2; attempt++)
    {
        bool     flip = (attempt != 0) != negfirst;
        bool     sb = flip ? !sub : sub;
        uint32_t iv = flip ? nv : v;
        if (flip && v == 0x80000000u)
            continue;
        int      m  = modimm(iv);
        if (m >= 0)
        {
            unsigned h1 = 0xF000 | (sb ? 13 : 8) << 5 | s << 4 | rn;
            unsigned h2 = rd << 8;
            put_modimm(h1, h2, unsigned(m));
            return emit32(h1, h2);
        }
    }
    if (!s)
    {
        for (unsigned attempt = 0; attempt < 2; attempt++)
        {
            bool     flip = (attempt != 0) != negfirst;
            bool     sb = flip ? !sub : sub;
            uint32_t iv = flip ? nv : v;
            if (iv <= 4095)
            {
                unsigned h1 = (sb ? 0xF2A0 : 0xF200) | rn;
                unsigned h2 = rd << 8;
                put_modimm(h1, h2, iv);
                return emit32(h1, h2);
            }
        }
    }
    return fail("Immediate value cannot be encoded");
}


bool assembler::op_mov(bool s, int width)
// ----------------------------------------------------------------------------
//   MOV and MOVS
// ----------------------------------------------------------------------------
{
    unsigned rd;
    if (!reg(rd) || !expect(','))
        return false;
    bool nw = width == 1 || (width == 0 && !is_wide());

    if (peek_reg())
    {
        unsigned rm;
        if (!reg(rm))
            return false;
        unsigned type = 0, amount = 0;
        if (match(','))
        {
            if (peek_reg())
            {
                // mov rd, rn, lsl rm : register-controlled shift
                return fail("Use LSL/LSR/ASR/ROR for register shifts");
            }
            if (!shift(type, amount))
                return false;
        }
        if (type || amount)
        {
            if (nw && type != 3 && amount && rd < 8 && rm < 8 &&
                narrow_flags_ok(s))
                return emit16(type << 11 | amount << 6 | rm << 3 | rd);
            return emit32(0xEA4F | s << 4,
                          (amount >> 2) << 12 | rd << 8 |
                          (amount & 3) << 6 | type << 4 | rm);
        }
        if (!s && nw)
            return emit16(0x4600 | (rd >> 3) << 7 | rm << 3 | (rd & 7));
        if (s && nw && rd < 8 && rm < 8 && narrow_flags_ok(s))
            return emit16(rm << 3 | rd);
        return emit32(0xEA4F | s << 4, rd << 8 | rm);
    }

    value_t iv;
    if (!immediate(iv))
        return false;
    uint32_t v = uint32_t(iv);
    if (nw && rd < 8 && v <= 255 && narrow_flags_ok(s))
        return emit16(0x2000 | rd << 8 | v);
    int m = modimm(v);
    if (m >= 0)
    {
        unsigned h1 = 0xF04F | s << 4, h2 = rd << 8;
        put_modimm(h1, h2, unsigned(m));
        return emit32(h1, h2);
    }
    m = modimm(~v);
    if (m >= 0)
    {
        unsigned h1 = 0xF06F | s << 4, h2 = rd << 8;
        put_modimm(h1, h2, unsigned(m));
        return emit32(h1, h2);
    }
    if (!s && v <= 0xFFFF)
    {
        unsigned h1 = 0xF240, h2 = rd << 8;
        put_imm16(h1, h2, v);
        return emit32(h1, h2);
    }
    return fail("Immediate value cannot be encoded (use LDR Rd, =value)");
}


bool assembler::op_mvn(bool s, int width)
// ----------------------------------------------------------------------------
//   MVN and MVNS
// ----------------------------------------------------------------------------
{
    unsigned rd;
    operand  o;
    if (!reg(rd) || !expect(','))
        return false;
    PARSE_OP2(o);
    bool nw = width == 1 || (width == 0 && !is_wide());
    if (!o.is_imm)
    {
        if (nw && !o.shifted && rd < 8 && o.rm < 8 && narrow_flags_ok(s))
            return emit16(0x43C0 | o.rm << 3 | rd);
        return emit32(0xEA6F | s << 4,
                      (o.amount >> 2) << 12 | rd << 8 |
                      (o.amount & 3) << 6 | o.type << 4 | o.rm);
    }
    uint32_t v = uint32_t(o.imm);
    int m = modimm(v);
    unsigned h1 = 0xF06F | s << 4;
    if (m < 0)
    {
        m = modimm(~v);
        h1 = 0xF04F | s << 4;
    }
    if (m < 0)
        return fail("Immediate value cannot be encoded");
    unsigned h2 = rd << 8;
    put_modimm(h1, h2, unsigned(m));
    return emit32(h1, h2);
}


bool assembler::op_compare(unsigned op, int width)
// ----------------------------------------------------------------------------
//   CMP, CMN, TST, TEQ
// ----------------------------------------------------------------------------
{
    unsigned rn;
    operand  o;
    if (!reg(rn) || !expect(','))
        return false;
    PARSE_OP2(o);
    bool nw = width == 1 || (width == 0 && !is_wide());
    if (!o.is_imm)
    {
        if (nw && !o.shifted)
        {
            if (op == 13 && rn < 8 && o.rm < 8)
                return emit16(0x4280 | o.rm << 3 | rn);
            if (op == 13 && rn != 15 && o.rm != 15)
                return emit16(0x4500 | (rn >> 3) << 7 | o.rm << 3 | (rn & 7));
            if (op == 8 && rn < 8 && o.rm < 8)
                return emit16(0x42C0 | o.rm << 3 | rn);
            if (op == 0 && rn < 8 && o.rm < 8)
                return emit16(0x4200 | o.rm << 3 | rn);
        }
        return emit32(0xEA10 | op << 5 | rn,
                      (o.amount >> 2) << 12 | 0x0F00 |
                      (o.amount & 3) << 6 | o.type << 4 | o.rm);
    }

    uint32_t v  = uint32_t(o.imm);
    uint32_t nv = uint32_t(-int64_t(int32_t(v)));
    if (nw && op == 13 && rn < 8 && v <= 255)
        return emit16(0x2800 | rn << 8 | v);
    if (nw && op == 8 && rn < 8 && int32_t(v) < 0 && nv <= 255)
        return emit16(0x2800 | rn << 8 | nv);
    bool negfirst = (op == 13 || op == 8) && int32_t(v) < 0 &&
                    v != 0x80000000u;
    int m = negfirst ? -1 : modimm(v);
    if (m < 0 && (op == 13 || op == 8) && v && v != 0x80000000u)
    {
        m = modimm(nv);
        if (m >= 0)
            op = op == 13 ? 8 : 13;
        else if (negfirst)
            m = modimm(v);
    }
    if (m < 0)
        return fail("Immediate value cannot be encoded");
    unsigned h1 = 0xF010 | op << 5 | rn, h2 = 0x0F00;
    put_modimm(h1, h2, unsigned(m));
    return emit32(h1, h2);
}


bool assembler::op_shift(unsigned type, bool s, int width)
// ----------------------------------------------------------------------------
//   LSL, LSR, ASR, ROR
// ----------------------------------------------------------------------------
{
    unsigned rd, rm;
    if (!reg(rd) || !expect(','))
        return false;
    bool nw = width == 1 || (width == 0 && !is_wide());

    rm = rd;
    if (peek_reg())
    {
        unsigned r2;
        if (!reg(r2))
            return false;
        if (!match(','))
        {
            // lsl rd, rm : register shift of rd by rm
            if (nw && rd < 8 && r2 < 8 && narrow_flags_ok(s))
            {
                static const unsigned alu[] = { 2, 3, 4, 7 };
                return emit16(0x4000 | alu[type] << 6 | r2 << 3 | rd);
            }
            return emit32(0xFA00 | type << 5 | s << 4 | rd,
                          0xF000 | rd << 8 | r2);
        }
        rm = r2;
        if (peek_reg())
        {
            unsigned rs;
            if (!reg(rs))
                return false;
            if (nw && rd == rm && rd < 8 && rs < 8 && narrow_flags_ok(s))
            {
                static const unsigned alu[] = { 2, 3, 4, 7 };
                return emit16(0x4000 | alu[type] << 6 | rs << 3 | rd);
            }
            return emit32(0xFA00 | type << 5 | s << 4 | rm,
                          0xF000 | rd << 8 | rs);
        }
    }

    value_t v;
    if (!immediate(v))
        return false;
    value_t lo = type == 0 ? 0 : 1;
    value_t hi = (type == 1 || type == 2) ? 32 : 31;
    if (v < lo || v > hi)
        return fail("Shift amount out of range");
    unsigned amount = unsigned(v) & 31;
    if (type == 0 && amount == 0)
    {
        // LSL #0 is a MOV
        if (!s && nw)
            return emit16(0x4600 | (rd >> 3) << 7 | rm << 3 | (rd & 7));
        if (nw && rd < 8 && rm < 8 && narrow_flags_ok(s))
            return emit16(rm << 3 | rd);
        return emit32(0xEA4F | s << 4, rd << 8 | rm);
    }
    if (nw && type != 3 && rd < 8 && rm < 8 && narrow_flags_ok(s))
        return emit16(type << 11 | amount << 6 | rm << 3 | rd);
    return emit32(0xEA4F | s << 4,
                  (amount >> 2) << 12 | rd << 8 |
                  (amount & 3) << 6 | type << 4 | rm);
}


bool assembler::op_rrx(bool s)
// ----------------------------------------------------------------------------
//   RRX
// ----------------------------------------------------------------------------
{
    unsigned rd, rm;
    if (!reg(rd))
        return false;
    rm = rd;
    if (match(',') && !reg(rm))
        return false;
    return emit32(0xEA4F | s << 4, rd << 8 | 0x30 | rm);
}


bool assembler::op_mul(bool s, int width)
// ----------------------------------------------------------------------------
//   MUL, MULS
// ----------------------------------------------------------------------------
{
    unsigned rd, rn, rm;
    if (!reg(rd) || !expect(',') || !reg(rn))
        return false;
    if (match(','))
    {
        if (!reg(rm))
            return false;
    }
    else
    {
        rm = rn;
        rn = rd;
    }
    bool nw = width == 1 || (width == 0 && !is_wide());
    if (nw && rd < 8 && rn < 8 && rm < 8 && narrow_flags_ok(s))
    {
        if (rd == rm)
            return emit16(0x4340 | rn << 3 | rd);
        if (rd == rn)
            return emit16(0x4340 | rm << 3 | rd);
    }
    if (s)
        return fail("MULS requires low registers and Rd equal to Rn or Rm");
    return emit32(0xFB00 | rn, 0xF000 | rd << 8 | rm);
}


bool assembler::op_mla(bool mls)
// ----------------------------------------------------------------------------
//   MLA, MLS
// ----------------------------------------------------------------------------
{
    unsigned rd, rn, rm, ra;
    if (!reg(rd) || !expect(',') || !reg(rn) || !expect(',') ||
        !reg(rm) || !expect(',') || !reg(ra))
        return false;
    return emit32(0xFB00 | rn, ra << 12 | rd << 8 | (mls ? 0x10 : 0) | rm);
}


bool assembler::op_long_mul(unsigned h1)
// ----------------------------------------------------------------------------
//   UMULL, SMULL, UMLAL, SMLAL
// ----------------------------------------------------------------------------
{
    unsigned lo, hi, rn, rm;
    if (!reg(lo) || !expect(',') || !reg(hi) || !expect(',') ||
        !reg(rn) || !expect(',') || !reg(rm))
        return false;
    return emit32(h1 | rn, lo << 12 | hi << 8 | rm);
}


bool assembler::op_div(bool unsign)
// ----------------------------------------------------------------------------
//   SDIV, UDIV
// ----------------------------------------------------------------------------
{
    unsigned rd, rn, rm;
    if (!reg(rd) || !expect(',') || !reg(rn))
        return false;
    if (match(','))
    {
        if (!reg(rm))
            return false;
    }
    else
    {
        rm = rn;
        rn = rd;
    }
    return emit32((unsign ? 0xFBB0 : 0xFB90) | rn, 0xF0F0 | rd << 8 | rm);
}


bool assembler::op_misc(unsigned op, int width)
// ----------------------------------------------------------------------------
//   CLZ, RBIT, REV, REV16, REVSH
// ----------------------------------------------------------------------------
{
    unsigned rd, rm;
    if (!reg(rd) || !expect(',') || !reg(rm))
        return false;
    bool nw = width == 1 || (width == 0 && !is_wide());
    if (nw && rd < 8 && rm < 8)
    {
        if (op == OP_REV)
            return emit16(0xBA00 | rm << 3 | rd);
        if (op == OP_REV16)
            return emit16(0xBA40 | rm << 3 | rd);
        if (op == OP_REVSH)
            return emit16(0xBAC0 | rm << 3 | rd);
    }
    unsigned h1 = op == OP_CLZ ? 0xFAB0 : 0xFA90;
    unsigned h2 = op == OP_CLZ   ? 0xF080
                : op == OP_RBIT  ? 0xF0A0
                : op == OP_REV   ? 0xF080
                : op == OP_REV16 ? 0xF090
                                 : 0xF0B0;
    return emit32(h1 | rm, h2 | rd << 8 | rm);
}


bool assembler::op_extend(unsigned op, int width)
// ----------------------------------------------------------------------------
//   SXTB, SXTH, UXTB, UXTH
// ----------------------------------------------------------------------------
{
    unsigned rd, rm, rot = 0;
    if (!reg(rd) || !expect(',') || !reg(rm))
        return false;
    if (match(','))
    {
        if (!match_word("ror"))
            return fail("Expected ROR");
        value_t v;
        if (!immediate(v))
            return false;
        if (v != 0 && v != 8 && v != 16 && v != 24)
            return fail("Rotation must be 0, 8, 16 or 24");
        rot = unsigned(v) / 8;
    }
    bool nw = width == 1 || (width == 0 && !is_wide());
    static const unsigned narrow[] = { 0xB240, 0xB200, 0xB2C0, 0xB280 };
    static const unsigned wide1[]  = { 0xFA4F, 0xFA0F, 0xFA5F, 0xFA1F };
    unsigned idx = op - OP_SXTB;
    if (nw && rot == 0 && rd < 8 && rm < 8)
        return emit16(narrow[idx] | rm << 3 | rd);
    return emit32(wide1[idx], 0xF080 | rd << 8 | rot << 4 | rm);
}


bool assembler::op_bitfield(unsigned op)
// ----------------------------------------------------------------------------
//   UBFX, SBFX, BFI, BFC
// ----------------------------------------------------------------------------
{
    unsigned rd, rn = 15;
    value_t  lsb, w;
    if (!reg(rd) || !expect(','))
        return false;
    if (op != OP_BFC && (!reg(rn) || !expect(',')))
        return false;
    if (!immediate(lsb) || !expect(',') || !immediate(w))
        return false;
    if (lsb < 0 || lsb > 31 || w < 1 || lsb + w > 32)
        return fail("Invalid bit field");
    unsigned l = unsigned(lsb);
    unsigned h2 = (l >> 2) << 12 | rd << 8 | (l & 3) << 6;
    switch (op)
    {
    case OP_SBFX: return emit32(0xF340 | rn, h2 | unsigned(w - 1));
    case OP_UBFX: return emit32(0xF3C0 | rn, h2 | unsigned(w - 1));
    default:      return emit32(0xF360 | rn, h2 | unsigned(l + w - 1));
    }
}


bool assembler::op_movwt(bool top)
// ----------------------------------------------------------------------------
//   MOVW, MOVT
// ----------------------------------------------------------------------------
{
    unsigned rd;
    value_t  v;
    if (!reg(rd) || !expect(',') || !immediate(v))
        return false;
    if (v < 0 || v > 0xFFFF)
        return fail("Immediate must be 16-bit");
    unsigned h1 = top ? 0xF2C0 : 0xF240, h2 = rd << 8;
    put_imm16(h1, h2, unsigned(v));
    return emit32(h1, h2);
}


bool assembler::op_adr(int width)
// ----------------------------------------------------------------------------
//   ADR Rd, label
// ----------------------------------------------------------------------------
{
    unsigned rd;
    value_t  target;
    if (!reg(rd) || !expect(',') || !immediate(target))
        return false;
    bool    nw  = width == 1 || (width == 0 && !is_wide());
    int64_t off = xunknown ? 0 : target - int64_t(pc_aligned());
    if (nw && rd < 8 && off >= 0 && off <= 1020 && off % 4 == 0)
        return emit16(0xA000 | rd << 8 | unsigned(off >> 2));
    if (off > 4095 || off < -4095)
    {
        late("ADR target out of range");
        off = 0;
    }
    unsigned h1 = off >= 0 ? 0xF20F : 0xF2AF, h2 = rd << 8;
    put_modimm(h1, h2, unsigned(off >= 0 ? off : -off));
    return emit32(h1, h2);
}



// ============================================================================
//
//   Loads and stores
//
// ============================================================================

bool assembler::op_ldst(unsigned size, bool load, bool sign, int width)
// ----------------------------------------------------------------------------
//   LDR, LDRB, LDRH, LDRSB, LDRSH, STR, STRB, STRH
// ----------------------------------------------------------------------------
{
    unsigned rt;
    if (!reg(rt) || !expect(','))
        return false;
    bool nw = width == 1 || (width == 0 && !is_wide());

    // Base opcode for register and imm8 forms
    unsigned base = !load ? (size == 1 ? 0xF800 : size == 2 ? 0xF820 : 0xF840)
                  : sign  ? (size == 1 ? 0xF910 : 0xF930)
                          : (size == 1 ? 0xF810 : size == 2 ? 0xF830 : 0xF850);
    unsigned opc = !load ? (size == 1 ? 2 : size == 2 ? 1 : 0)
                 : sign  ? (size == 1 ? 3 : 7)
                         : (size == 1 ? 6 : size == 2 ? 5 : 4);

    int64_t off;
    if (match('='))
    {
        // Literal pool constant
        if (!load || size != 4 || sign)
            return fail("Literal constants require LDR");
        value_t v;
        xunknown = false;
        xsymbolic = false;
        if (!expression(v))
            return false;
        uint32_t uv = uint32_t(v);
        if (!xsymbolic)
        {
            int m = modimm(uv);
            if (m >= 0)
            {
                unsigned h1 = 0xF04F, h2 = rt << 8;
                put_modimm(h1, h2, unsigned(m));
                return emit32(h1, h2);
            }
            m = modimm(~uv);
            if (m >= 0)
            {
                unsigned h1 = 0xF06F, h2 = rt << 8;
                put_modimm(h1, h2, unsigned(m));
                return emit32(h1, h2);
            }
        }
        if (nliterals >= maxliterals)
        {
            nospace = true;
            return fail("Too many literals");
        }
        size_t idx = nliterals++;
        literal &l = literals[idx];
        bool known = idx < prevliterals;
        if (!known || l.value != int32_t(uv))
            changed = true;
        l.value = int32_t(uv);
        l.pool = pool;
        if (!known)
        {
            unresolved = true;
            l.address = int32_t(pc_aligned());
        }
        off = ((l.address + slip + 3) & ~3) - int64_t(pc_aligned());
        goto literal_load;
    }

    if (!match('['))
    {
        // PC-relative load of a label
        value_t target;
        if (!immediate(target))
            return false;
        if (!load)
            return fail("Cannot store to a PC-relative address");
        off = xunknown ? 0 : target - int64_t(pc_aligned());
    literal_load:
        if (nw && size == 4 && !sign && rt < 8 &&
            off >= 0 && off <= 1020 && off % 4 == 0)
            return emit16(0x4800 | rt << 8 | unsigned(off >> 2));
        if (off > 4095 || off < -4095)
        {
            late("PC-relative load out of range");
            off = 0;
        }
        return emit32(base | (off >= 0 ? 0x80 : 0) | 0xF,
                      rt << 12 | unsigned(off >= 0 ? off : -off));
    }

    unsigned rn;
    if (!reg(rn))
        return false;
    if (match(']'))
    {
        if (match('!'))
            return fail("Writeback requires an offset");
        if (match(','))
        {
            // Post-indexed: [rn], #imm
            value_t v;
            if (!immediate(v))
                return false;
            if (v < -255 || v > 255)
                return fail("Offset out of range (-255 to 255)");
            unsigned u = v >= 0;
            return emit32(base | rn,
                          rt << 12 | 0x900 | u << 9 |
                          unsigned(v >= 0 ? v : -v));
        }
        off = 0;
    }
    else
    {
        if (!expect(','))
            return false;
        if (peek_reg())
        {
            // Register offset
            unsigned rm, sh = 0;
            if (!reg(rm))
                return false;
            if (match(','))
            {
                if (!match_word("lsl"))
                    return fail("Expected LSL");
                value_t v;
                if (!immediate(v))
                    return false;
                if (v < 0 || v > 3)
                    return fail("Shift must be 0 to 3");
                sh = unsigned(v);
            }
            if (!expect(']'))
                return false;
            if (nw && sh == 0 && rt < 8 && rn < 8 && rm < 8)
                return emit16(0x5000 | opc << 9 | rm << 6 | rn << 3 | rt);
            return emit32(base | rn, rt << 12 | sh << 4 | rm);
        }

        value_t v;
        if (!immediate(v) || !expect(']'))
            return false;
        off = v;
        if (match('!'))
        {
            if (v < -255 || v > 255)
                return fail("Offset out of range (-255 to 255)");
            unsigned u = v >= 0;
            return emit32(base | rn,
                          rt << 12 | 0xD00 | u << 9 |
                          unsigned(v >= 0 ? v : -v));
        }
    }

    if (rn == 15)
    {
        // Explicit [pc, #offset]
        if (!load)
            return fail("Cannot store to a PC-relative address");
        goto literal_load;
    }

    // Offset forms without writeback
    if (nw && !sign && rt < 8 && off >= 0 && off % size == 0)
    {
        if (rn < 8 && off / size <= 31)
        {
            unsigned h = size == 4 ? (load ? 0x6800 : 0x6000)
                       : size == 1 ? (load ? 0x7800 : 0x7000)
                                   : (load ? 0x8800 : 0x8000);
            return emit16(h | unsigned(off / size) << 6 | rn << 3 | rt);
        }
        if (rn == 13 && size == 4 && off <= 1020)
            return emit16((load ? 0x9800 : 0x9000) | rt << 8 |
                          unsigned(off >> 2));
    }
    if (off >= 0 && off <= 4095)
        return emit32(base | 0x80 | rn, rt << 12 | unsigned(off));
    if (off < 0 && off >= -255)
        return emit32(base | rn, rt << 12 | 0xC00 | unsigned(-off));
    return fail("Offset out of range");
}


bool assembler::op_ldst_dual(bool load)
// ----------------------------------------------------------------------------
//   LDRD, STRD
// ----------------------------------------------------------------------------
{
    unsigned rt, rt2, rn;
    if (!reg(rt) || !expect(',') || !reg(rt2) || !expect(',') ||
        !expect('[') || !reg(rn))
        return false;
    value_t  v = 0;
    unsigned p = 1, w = 0;
    if (match(']'))
    {
        if (match(','))
        {
            if (!immediate(v))
                return false;
            p = 0;
            w = 1;
        }
    }
    else
    {
        if (!expect(',') || !immediate(v) || !expect(']'))
            return false;
        if (match('!'))
            w = 1;
    }
    if (v % 4 || v < -1020 || v > 1020)
        return fail("Offset must be a multiple of 4 between -1020 and 1020");
    unsigned u = v >= 0;
    unsigned imm = unsigned(v >= 0 ? v : -v) >> 2;
    return emit32(0xE840 | p << 8 | u << 7 | w << 5 | (load ? 0x10 : 0) | rn,
                  rt << 12 | rt2 << 8 | imm);
}


bool assembler::op_ldm(bool load, bool db, int width)
// ----------------------------------------------------------------------------
//   LDM, LDMDB, STM, STMDB
// ----------------------------------------------------------------------------
{
    unsigned rn;
    uint32_t list;
    if (!reg(rn))
        return false;
    bool wb = match('!');
    if (!expect(',') || !reglist(list))
        return false;
    bool nw = width == 1 || (width == 0 && !is_wide());
    bool has_rn = list & (1u << rn);
    if (nw && !db && rn < 8 && list <= 0xFF)
    {
        if (load && wb != has_rn)
            return emit16(0xC800 | rn << 8 | list);
        if (!load && wb)
            return emit16(0xC000 | rn << 8 | list);
    }
    unsigned h1 = db ? (load ? 0xE910 : 0xE900) : (load ? 0xE890 : 0xE880);
    return emit32(h1 | (wb ? 0x20 : 0) | rn, list);
}


bool assembler::op_push(bool pop, int width)
// ----------------------------------------------------------------------------
//   PUSH, POP
// ----------------------------------------------------------------------------
{
    uint32_t list;
    if (!reglist(list))
        return false;
    bool     nw    = width == 1 || (width == 0 && !is_wide());
    uint32_t extra = pop ? 0x8000 : 0x4000;
    if (nw && (list & ~(0xFFu | extra)) == 0)
        return emit16((pop ? 0xBC00 : 0xB400) |
                      ((list & extra) ? 0x100 : 0) | (list & 0xFF));
    if ((list & (list - 1)) == 0)
    {
        unsigned rt = 0;
        while (!(list & (1u << rt)))
            rt++;
        if (pop)
            return emit32(0xF85D, rt << 12 | 0xB04);
        return emit32(0xF84D, rt << 12 | 0xD04);
    }
    return emit32(pop ? 0xE8BD : 0xE92D, list);
}



// ============================================================================
//
//   Branches
//
// ============================================================================

bool assembler::op_branch(bool link, unsigned cond, int width)
// ----------------------------------------------------------------------------
//   B, Bcc, BL
// ----------------------------------------------------------------------------
{
    value_t target;
    if (!immediate(target))
        return false;
    bool    nw  = width == 1 || (width == 0 && !is_wide());
    int64_t off = xunknown ? 0 : target - int64_t(pc + 4);
    if (off & 1)
    {
        late("Branch target is not halfword-aligned");
        off = 0;
        nw = false;
    }

    if (!link && cond == 14)
    {
        if (nw && off >= -2048 && off <= 2046)
            return emit16(0xE000 | (unsigned(off >> 1) & 0x7FF));
    }
    else if (!link)
    {
        if (nw && off >= -256 && off <= 254)
            return emit16(0xD000 | cond << 8 | (unsigned(off >> 1) & 0xFF));
        if (off < -1048576 || off > 1048574)
        {
            late("Conditional branch out of range");
            off = 0;
        }
        uint32_t o = uint32_t(off);
        unsigned s = (o >> 20) & 1, j1 = (o >> 18) & 1, j2 = (o >> 19) & 1;
        return emit32(0xF000 | s << 10 | cond << 6 | ((o >> 12) & 0x3F),
                      0x8000 | j1 << 13 | j2 << 11 | ((o >> 1) & 0x7FF));
    }

    if (off < -16777216 || off > 16777214)
    {
        late("Branch out of range");
        off = 0;
    }
    uint32_t o  = uint32_t(off);
    unsigned s  = (o >> 24) & 1;
    unsigned i1 = (o >> 23) & 1, i2 = (o >> 22) & 1;
    unsigned j1 = (!i1) ^ s, j2 = (!i2) ^ s;
    return emit32(0xF000 | s << 10 | ((o >> 12) & 0x3FF),
                  (link ? 0xD000 : 0x9000) | j1 << 13 | j2 << 11 |
                  ((o >> 1) & 0x7FF));
}


bool assembler::op_bx(bool link)
// ----------------------------------------------------------------------------
//   BX, BLX (register)
// ----------------------------------------------------------------------------
{
    unsigned rm;
    if (!peek_reg())
        return fail(link ? "BLX requires a register (use BL)" : "Expected register");
    if (!reg(rm))
        return false;
    return emit16((link ? 0x4780 : 0x4700) | rm << 3);
}


bool assembler::op_cbz(bool nz)
// ----------------------------------------------------------------------------
//   CBZ, CBNZ
// ----------------------------------------------------------------------------
{
    unsigned rn;
    value_t  target;
    if (!reg(rn) || !expect(',') || !immediate(target))
        return false;
    if (rn > 7)
        return fail("CBZ/CBNZ requires a low register");
    int64_t off = xunknown ? 0 : target - int64_t(pc + 4);
    if (off < 0 || off > 126 || (off & 1))
    {
        late("CBZ/CBNZ target must be 0-126 bytes forward");
        off = 0;
    }
    return emit16((nz ? 0xB900 : 0xB100) | unsigned(off >> 6) << 9 |
                  (unsigned(off >> 1) & 0x1F) << 3 | rn);
}


bool assembler::op_it(const char *pattern, size_t len)
// ----------------------------------------------------------------------------
//   IT blocks
// ----------------------------------------------------------------------------
{
    if (itcount)
        return fail("IT inside IT block");
    if ((pc & 1) && !emit8(0))
        return false;
    skip_spaces();
    const char *s = lp;
    while (lp < le && is_symbol_char(*lp))
        lp++;
    unsigned c = 99;
    if (lp - s == 2)
    {
        char c0 = lower(s[0]), c1 = lower(s[1]);
        if (c0 == 'h' && c1 == 's')
            c = 2;
        else if (c0 == 'l' && c1 == 'o')
            c = 3;
        for (unsigned i = 0; i < 15; i++)
            if (conditions[2*i] == c0 && conditions[2*i+1] == c1)
                c = i;
    }
    if (c == 99)
        return fail("Expected condition");
    unsigned mask = 0;
    itconds[0] = c;
    for (size_t i = 0; i < len; i++)
    {
        bool t = lower(pattern[i]) == 't';
        if (!t && c == 14)
            return fail("AL condition cannot have an else");
        unsigned bit = t ? (c & 1) : !(c & 1);
        mask |= bit << (3 - i);
        itconds[i + 1] = t ? c : c ^ 1;
    }
    mask |= 1 << (3 - len);
    if (!emit16(0xBF00 | c << 4 | mask))
        return false;
    itcount = len + 1;
    itindex = 0;
    statement++;
    return true;
}


bool assembler::op_imm8(unsigned base, unsigned max)
// ----------------------------------------------------------------------------
//   BKPT, SVC, UDF
// ----------------------------------------------------------------------------
{
    value_t v = 0;
    if (!at_end() && !immediate(v))
        return false;
    if (v < 0 || v > value_t(max))
        return fail("Immediate out of range");
    return emit16(base | unsigned(v));
}


bool assembler::op_rpl()
// ----------------------------------------------------------------------------
//   rpl Name : call the RPL API through r9
// ----------------------------------------------------------------------------
{
    skip_spaces();
    const char *s = lp;
    while (lp < le && is_symbol_char(*lp))
        lp++;
    size_t len = lp - s;
    for (unsigned i = 1; i < NATIVE_API_COUNT; i++)
    {
        if (strlen(api_names[i]) == len && memcmp(api_names[i], s, len) == 0)
        {
            // ldr.w ip, [r9, #4*i] ; blx ip
            return emit32(0xF8D9, 0xC000 | 4 * i) && emit16(0x47E0);
        }
    }
    lp = s;
    return fail("Unknown RPL function");
}


// ============================================================================
//
//   DSP extension (ARMv7E-M)
//
// ============================================================================

bool assembler::dsp_reg(unsigned &r)
// ----------------------------------------------------------------------------
//   Parse a register for a DSP instruction: SP and PC are not allowed
// ----------------------------------------------------------------------------
{
    const char *start = lp;
    if (!reg(r))
        return false;
    if (r == 13 || r == 15)
    {
        lp = start;
        return fail("SP and PC are not allowed here");
    }
    return true;
}


bool assembler::dsp_shift(unsigned &type, unsigned &amount,
                          bool lsl_ok, bool asr_ok, unsigned asr_max)
// ----------------------------------------------------------------------------
//   Optional ", LSL #n" or ", ASR #n" after the last register
// ----------------------------------------------------------------------------
{
    type = 0;
    amount = 0;
    if (!match(','))
        return true;
    if (lsl_ok && match_word("lsl"))
        type = 0;
    else if (asr_ok && match_word("asr"))
        type = 1;
    else
        return fail(lsl_ok && asr_ok ? "Expected LSL or ASR"
                    : lsl_ok         ? "Expected LSL"
                                     : "Expected ASR");
    value_t v;
    if (!immediate(v))
        return false;
    value_t lo = type ? 1 : 0;
    value_t hi = type ? value_t(asr_max) : 31;
    if (v < lo || v > hi)
        return fail("Shift amount out of range");
    amount = unsigned(v) & 31;          // ASR #32 is encoded as 0
    return true;
}


bool assembler::op_dsp(unsigned index)
// ----------------------------------------------------------------------------
//   SIMD add/subtract, saturation, 16-bit multiplies, packing, extending
// ----------------------------------------------------------------------------
{
    const dsp_op &d  = dsp_ops[index];
    unsigned      h1 = d.h1;
    unsigned      h2 = d.h2;
    unsigned      rd, rn, rm, ra, type, amount;
    value_t       sat;

    switch (d.form)
    {
    case DSP_RRR:
    case DSP_QRR:
        if (!dsp_reg(rd) || !expect(',') || !dsp_reg(rn) || !expect(',') ||
            !dsp_reg(rm))
            return false;
        if (d.form == DSP_QRR)
        {
            // QADD Rd, Rm, Rn: the second operand is in the Rm field
            unsigned t = rn;
            rn = rm;
            rm = t;
        }
        return emit32(h1 | rn, h2 | rd << 8 | rm);

    case DSP_RRRR:
        if (!dsp_reg(rd) || !expect(',') || !dsp_reg(rn) || !expect(',') ||
            !dsp_reg(rm) || !expect(',') || !dsp_reg(ra))
            return false;
        return emit32(h1 | rn, h2 | ra << 12 | rd << 8 | rm);

    case DSP_LONG:
        if (!dsp_reg(rd) || !expect(',') || !dsp_reg(ra) || !expect(',') ||
            !dsp_reg(rn) || !expect(',') || !dsp_reg(rm))
            return false;
        if (rd == ra)
            return fail("RdLo and RdHi must be different");
        return emit32(h1 | rn, h2 | rd << 12 | ra << 8 | rm);

    case DSP_EXT2:
    case DSP_EXT3:
    {
        if (!dsp_reg(rd) || !expect(','))
            return false;
        rn = 0;
        if (d.form == DSP_EXT3 && (!dsp_reg(rn) || !expect(',')))
            return false;
        if (!dsp_reg(rm))
            return false;
        unsigned rot = 0;
        if (match(','))
        {
            if (!match_word("ror"))
                return fail("Expected ROR");
            value_t v;
            if (!immediate(v))
                return false;
            if (v != 0 && v != 8 && v != 16 && v != 24)
                return fail("Rotation must be 0, 8, 16 or 24");
            rot = unsigned(v) / 8;
        }
        return emit32(h1 | rn, h2 | rd << 8 | rot << 4 | rm);
    }

    case DSP_PKH:
    {
        bool tb = h2 & 0x20;
        if (!dsp_reg(rd) || !expect(',') || !dsp_reg(rn) || !expect(',') ||
            !dsp_reg(rm) || !dsp_shift(type, amount, !tb, tb, 32))
            return false;
        if (tb && !type)
        {
            // PKHTB without a shift is PKHBT with the operands swapped
            unsigned t = rn;
            rn = rm;
            rm = t;
            h2 &= ~0x20u;
        }
        return emit32(h1 | rn, h2 | (amount >> 2) << 12 | rd << 8 |
                      (amount & 3) << 6 | rm);
    }

    case DSP_SAT:
    case DSP_SAT16:
    {
        bool     sign = !(h1 & 0x80);       // SSAT counts from 1, USAT from 0
        unsigned max  = d.form == DSP_SAT16 ? 16 : 32;
        if (!dsp_reg(rd) || !expect(',') || !immediate(sat) ||
            !expect(',') || !dsp_reg(rn))
            return false;
        value_t lo = sign ? 1 : 0;
        value_t hi = sign ? max : max - 1;
        if (sat < lo || sat > hi)
            return fail("Saturation bit position out of range");
        unsigned field = unsigned(sat - lo);
        type = amount = 0;
        if (d.form == DSP_SAT && !dsp_shift(type, amount, true, true, 31))
            return false;
        return emit32(h1 | type << 5 | rn,
                      h2 | (amount >> 2) << 12 | rd << 8 |
                      (amount & 3) << 6 | field);
    }
    }
    return fail("Internal error: unknown DSP form");
}



// ============================================================================
//
//   Floating-point instructions (single precision)
//
// ============================================================================

static inline unsigned vd(unsigned s)
// ----------------------------------------------------------------------------
//   Vd field in second halfword
// ----------------------------------------------------------------------------
{
    return (s >> 1) << 12;
}


static inline unsigned dbit(unsigned s)
// ----------------------------------------------------------------------------
//   D bit in first halfword
// ----------------------------------------------------------------------------
{
    return (s & 1) << 6;
}


static inline unsigned vm(unsigned s)
// ----------------------------------------------------------------------------
//   Vm and M fields in second halfword
// ----------------------------------------------------------------------------
{
    return (s >> 1) | (s & 1) << 5;
}


bool assembler::op_vfp3(unsigned h1, unsigned h2, bool allow2)
// ----------------------------------------------------------------------------
//   Three-operand FP instructions
// ----------------------------------------------------------------------------
{
    unsigned d, n, m;
    if (!sreg(d) || !expect(',') || !sreg(n))
        return false;
    if (match(','))
    {
        if (!sreg(m))
            return false;
    }
    else if (allow2)
    {
        m = n;
        n = d;
    }
    else
    {
        return expect(',');
    }
    return emit32(h1 | dbit(d) | (n >> 1),
                  h2 | vd(d) | (n & 1) << 7 | vm(m));
}


bool assembler::op_vfp2(unsigned h1, unsigned h2)
// ----------------------------------------------------------------------------
//   Two-operand FP instructions
// ----------------------------------------------------------------------------
{
    unsigned d, m;
    if (!sreg(d) || !expect(',') || !sreg(m))
        return false;
    return emit32(h1 | dbit(d), h2 | vd(d) | vm(m));
}


bool assembler::op_vmov()
// ----------------------------------------------------------------------------
//   VMOV in its various forms
// ----------------------------------------------------------------------------
{
    if (peek_reg())
    {
        unsigned rt, sn;
        if (!reg(rt) || !expect(',') || !sreg(sn))
            return false;
        return emit32(0xEE10 | (sn >> 1), rt << 12 | 0x0A10 | (sn & 1) << 7);
    }
    unsigned d;
    if (!sreg(d) || !expect(','))
        return false;
    if (peek_reg())
    {
        unsigned rt;
        if (!reg(rt))
            return false;
        return emit32(0xEE00 | (d >> 1), rt << 12 | 0x0A10 | (d & 1) << 7);
    }
    if (peek_sreg())
    {
        unsigned m;
        if (!sreg(m))
            return false;
        return emit32(0xEEB0 | dbit(d), 0x0A40 | vd(d) | vm(m));
    }
    double v;
    if (!float_immediate(v))
        return false;
    union { float f; uint32_t u; } fu;
    fu.f = float(v);
    for (unsigned imm8 = 0; imm8 < 256; imm8++)
    {
        unsigned b6  = (imm8 >> 6) & 1;
        uint32_t exp = (!b6) << 7 | (b6 ? 0x7C : 0) | ((imm8 >> 4) & 3);
        uint32_t bits = (imm8 >> 7) << 31 | exp << 23 | (imm8 & 0xF) << 19;
        if (bits == fu.u)
            return emit32(0xEEB0 | dbit(d) | imm8 >> 4,
                          0x0A00 | vd(d) | (imm8 & 0xF));
    }
    return fail("Floating-point constant cannot be encoded "
                "(use vldr from a .float)");
}


bool assembler::op_vcmp(bool e)
// ----------------------------------------------------------------------------
//   VCMP, VCMPE
// ----------------------------------------------------------------------------
{
    unsigned d;
    if (!sreg(d) || !expect(','))
        return false;
    unsigned h2 = (e ? 0x0AC0 : 0x0A40) | vd(d);
    if (peek_sreg())
    {
        unsigned m;
        if (!sreg(m))
            return false;
        return emit32(0xEEB4 | dbit(d), h2 | vm(m));
    }
    double z;
    if (!float_immediate(z))
        return false;
    if (z != 0.0)
        return fail("Can only compare with register or #0");
    return emit32(0xEEB5 | dbit(d), h2);
}


bool assembler::op_vcvt(const char *q1, size_t l1, const char *q2, size_t l2)
// ----------------------------------------------------------------------------
//   VCVT between integers and single precision
// ----------------------------------------------------------------------------
{
    unsigned h1, h2;
    if (same(q1, l1, "s32") && same(q2, l2, "f32"))
        h1 = 0xEEBD, h2 = 0x0AC0;
    else if (same(q1, l1, "u32") && same(q2, l2, "f32"))
        h1 = 0xEEBC, h2 = 0x0AC0;
    else if (same(q1, l1, "f32") && same(q2, l2, "s32"))
        h1 = 0xEEB8, h2 = 0x0AC0;
    else if (same(q1, l1, "f32") && same(q2, l2, "u32"))
        h1 = 0xEEB8, h2 = 0x0A40;
    else
        return fail("Unsupported conversion");
    return op_vfp2(h1, h2);
}


bool assembler::op_vldst(bool load)
// ----------------------------------------------------------------------------
//   VLDR, VSTR
// ----------------------------------------------------------------------------
{
    unsigned d, rn = 15;
    if (!sreg(d) || !expect(','))
        return false;
    int64_t off = 0;
    if (match('['))
    {
        if (!reg(rn))
            return false;
        if (match(','))
        {
            value_t v;
            if (!immediate(v))
                return false;
            off = v;
        }
        if (!expect(']'))
            return false;
    }
    else
    {
        value_t target;
        if (!immediate(target))
            return false;
        if (!load)
            return fail("Cannot store to a PC-relative address");
        off = xunknown ? 0 : target - int64_t(pc_aligned());
        if (off % 4 || off < -1020 || off > 1020)
        {
            late("PC-relative load out of range");
            off = 0;
        }
    }
    if (rn == 15 && !load)
        return fail("Cannot store to a PC-relative address");
    if (off % 4 || off < -1020 || off > 1020)
        return fail("Offset must be a multiple of 4 between -1020 and 1020");
    unsigned u = off >= 0;
    return emit32((load ? 0xED10 : 0xED00) | u << 7 | dbit(d) | rn,
                  vd(d) | 0x0A00 | unsigned((off >= 0 ? off : -off) >> 2));
}


bool assembler::op_vpush(bool pop)
// ----------------------------------------------------------------------------
//   VPUSH, VPOP
// ----------------------------------------------------------------------------
{
    unsigned first, count;
    if (!sreglist(first, count))
        return false;
    return emit32((pop ? 0xECBD : 0xED2D) | dbit(first),
                  vd(first) | 0x0A00 | count);
}


bool assembler::op_vmrs(bool to_core)
// ----------------------------------------------------------------------------
//   VMRS, VMSR
// ----------------------------------------------------------------------------
{
    unsigned rt;
    if (to_core)
    {
        if (match_word("apsr_nzcv"))
            rt = 15;
        else if (!reg(rt))
            return false;
        if (!expect(',') || !match_word("fpscr"))
            return fail("Expected FPSCR");
        return emit32(0xEEF1, rt << 12 | 0x0A10);
    }
    if (!match_word("fpscr"))
        return fail("Expected FPSCR");
    if (!expect(',') || !reg(rt))
        return false;
    return emit32(0xEEE1, rt << 12 | 0x0A10);
}
