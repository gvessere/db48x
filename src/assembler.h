#ifndef ASSEMBLER_H
#define ASSEMBLER_H
// ****************************************************************************
//  assembler.h                                                   DB48X project
// ****************************************************************************
//
//   File Description:
//
//     A small ARM Thumb-2 assembler for the Cortex-M4 (ARMv7E-M + FPv4-SP)
//
//     This is the DB48X equivalent of the HP48 / HP49 built-in assembler
//     (MASD). It turns source text into position-independent Thumb code
//     that can be stored in a `code` object and run natively.
//
//     The assembler does not allocate memory: the caller provides a work
//     area, which is used for the symbol table, literal pools and output.
//     It does not use the C++ standard library so that it can be built
//     into the firmware.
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

#include <stddef.h>
#include <stdint.h>


// ============================================================================
//
//   Interface between native code and the RPL runtime
//
// ============================================================================
//   On entry, native code receives a pointer to the API table in r0 and r9.
//   Each entry is a 32-bit word. Entry 0 is the API version, the others
//   are AAPCS functions. The `rpl Name` pseudo-instruction calls entry
//   `Name` through r9, so code that uses it must keep r9 intact.

#define NATIVE_API_VERSION      5

#define NATIVE_API(ENTRY)                                               \
    ENTRY(Version)          /* Word: API version                     */ \
    ENTRY(Depth)            /* int  Depth()                          */ \
    ENTRY(PushInteger)      /* int  PushInteger(int32_t value)       */ \
    ENTRY(PopInteger)       /* int  PopInteger(int32_t *value)       */ \
    ENTRY(PushUnsigned)     /* int  PushUnsigned(uint32_t value)     */ \
    ENTRY(PushReal)         /* int  PushReal(const double *value)    */ \
    ENTRY(PopReal)          /* int  PopReal(double *value)           */ \
    ENTRY(PushFloat)        /* int  PushFloat(const float *value)    */ \
    ENTRY(PopFloat)         /* int  PopFloat(float *value)           */ \
    ENTRY(PushText)         /* int  PushText(const char *s, size_t)  */ \
    ENTRY(PopText)          /* int  PopText(char *buf, size_t *len)  */ \
    ENTRY(Evaluate)         /* int  Evaluate(const char *s, size_t)  */ \
    ENTRY(Error)            /* int  Error(const char *message)       */ \
    ENTRY(Interrupted)      /* int  Interrupted()                    */ \
    ENTRY(ReadFile)         /* int  ReadFile(name, level, off, &len) */ \
    ENTRY(WriteFile)        /* int  WriteFile(name, level, off, len) */ \
    ENTRY(Assemble)         /* int  Assemble(level, off, len, err)   */ \
    ENTRY(SelectFile)       /* int  SelectFile(title, dir, ext, nm)  */ \
    ENTRY(SelectNewFile)    /* int  SelectNewFile(title, dir, ext, nm) */ \
    ENTRY(ReadFileAt)       /* int  ReadFileAt(name, level, off, args) */ \
    ENTRY(NewData)          /* int  NewData(size_t len)              */ \
    ENTRY(DataBytes)        /* int  DataBytes(level, &ptr, &len)     */ \
    ENTRY(ResizeData)       /* int  ResizeData(level, size_t len)    */

enum native_api_index
// ----------------------------------------------------------------------------
//   Index of the entries in the API table
// ----------------------------------------------------------------------------
{
#define NATIVE_API_INDEX(name)  NATIVE_API_##name,
    NATIVE_API(NATIVE_API_INDEX)
#undef NATIVE_API_INDEX
    NATIVE_API_COUNT
};



// ============================================================================
//
//    The assembler itself
//
// ============================================================================

struct assembler
// ----------------------------------------------------------------------------
//   Assemble Thumb-2 source code into a work area
// ----------------------------------------------------------------------------
{
    typedef uint8_t     byte;
    typedef int64_t     value_t;

    assembler(const char *source, size_t length, byte *work, size_t worksize);

    bool         assemble();
    // ------------------------------------------------------------------------
    //   Assemble the source, return true if successful
    // ------------------------------------------------------------------------

    const byte  *code() const   { return out; }
    size_t       size() const   { return outsize; }
    const char  *error() const  { return errored ? errbuf : nullptr; }
    unsigned     line() const   { return errline; }
    size_t       error_offset() const { return erroffset; }
    bool         out_of_space() const { return nospace; }

    static size_t tables(const char *source, size_t length);
    // ------------------------------------------------------------------------
    //   Memory for the tables: the rest of the work area holds the output
    // ------------------------------------------------------------------------

    static size_t workspace(const char *source, size_t length);
    // ------------------------------------------------------------------------
    //   Suggested work area size for the given source
    // ------------------------------------------------------------------------

private:
    struct symbol
    {
        const char *name;
        uint16_t    length  : 15;
        uint16_t    address : 1; // Label or derived from one, not a constant
        uint16_t    pass;       // Pass where symbol was last defined
        int32_t     value;
    };

    struct literal
    {
        int32_t     value;
        int32_t     address;    // Address computed in previous pass
        uint16_t    pool;       // Pool number in current pass
    };

    struct operand;

    // Source and work area
    const char *src;
    size_t      srclen;
    byte       *work;
    size_t      worksize;

    // Tables carved out of the work area
    symbol     *symbols;
    size_t      nsymbols, maxsymbols;
    literal    *literals;
    size_t      nliterals, maxliterals, prevliterals;
    byte       *wide;               // Bit set of instructions forced wide
    size_t      maxstatements;
    byte       *out;
    size_t      outsize, maxout;

    // Pass state
    unsigned    pass;
    bool        changed;            // Some label or literal moved
    bool        unresolved;         // Some symbol not yet defined
    size_t      statement;          // Statement index in current pass
    size_t      pending;            // First literal not yet in a pool
    unsigned    pool;               // Current pool number
    uint32_t    pc;                 // Current address
    int32_t     slip;               // How far labels moved since last pass

    // IT block state
    unsigned    itcount;            // Instructions left in IT block
    unsigned    itconds[4];
    unsigned    itindex;

    // Expression state
    bool        xunknown;           // Expression uses undefined symbols
    bool        xsymbolic;          // Expression uses symbols

    // Line state
    const char *lp, *le;            // Current position, end of line
    const char *linestart;
    unsigned    lineno;

    // Range errors that may go away once labels settle
    const char *lateerr;
    unsigned    lateline;
    size_t      lateoffset;

    // Errors
    bool        errored;
    bool        nospace;
    unsigned    errline;
    size_t      erroffset;
    char        errbuf[96];

private:
    // Errors
    bool        fail(const char *message, const char *detail = nullptr);
    bool        failed() const  { return errored; }
    bool        late(const char *message);

    // Passes and lines
    bool        run_pass();
    bool        statement_line();
    bool        directive(const char *name, size_t len);
    bool        instruction(const char *name, size_t len);

    // Lexical helpers
    void        skip_spaces();
    bool        at_end();
    bool        match(char c);
    bool        match_word(const char *word);
    bool        expect(char c);
    static bool is_symbol_initial(char c);
    static bool is_symbol_char(char c);
    static char lower(char c);
    static bool same(const char *a, size_t alen, const char *b);

    // Symbols
    symbol     *lookup(const char *name, size_t len);
    bool        define(const char *name, size_t len, value_t value,
                       bool address);

    // Expressions
    bool        expression(value_t &v, int level = 0);
    bool        primary(value_t &v);
    bool        immediate(value_t &v);
    bool        float_immediate(double &d);

    // Operands
    int         reg_name(const char *s, size_t len);
    int         sreg_name(const char *s, size_t len);
    bool        reg(unsigned &r);
    bool        sreg(unsigned &s);
    bool        peek_reg();
    bool        peek_sreg();
    bool        peek_immediate();
    bool        reglist(uint32_t &list);
    bool        sreglist(unsigned &first, unsigned &count);
    bool        shift(unsigned &type, unsigned &amount, bool allow_rrx = true);

    // Emission
    bool        emit8(unsigned b);
    bool        emit16(unsigned h);
    bool        emit32(unsigned h1, unsigned h2);
    bool        align(unsigned n, bool code);
    bool        flush_pool();

    // Instruction helpers
    static int  modimm(uint32_t v);
    static void put_modimm(unsigned &h1, unsigned &h2, unsigned imm12);
    static void put_imm16(unsigned &h1, unsigned &h2, unsigned imm16);
    bool        narrow_flags_ok(bool s) const;
    bool        is_wide() const;
    void        set_wide();

    // Instruction groups
    bool        op_dataproc(unsigned op, bool s, int width);
    bool        op_addsub(bool sub, bool s, int width, bool plain12);
    bool        op_mov(bool s, int width);
    bool        op_mvn(bool s, int width);
    bool        op_compare(unsigned op, int width);
    bool        op_shift(unsigned type, bool s, int width);
    bool        op_rrx(bool s);
    bool        op_mul(bool s, int width);
    bool        op_mla(bool mls);
    bool        op_long_mul(unsigned op);
    bool        op_div(bool unsign);
    bool        op_misc(unsigned op, int width);
    bool        op_extend(unsigned op, int width);
    bool        op_bitfield(unsigned op);
    bool        op_movwt(bool top);
    bool        op_adr(int width);
    bool        op_ldst(unsigned size, bool load, bool sign, int width);
    bool        op_ldst_dual(bool load);
    bool        op_ldm(bool load, bool db, int width);
    bool        op_push(bool pop, int width);
    bool        op_branch(bool link, unsigned cond, int width);
    bool        op_bx(bool link);
    bool        op_cbz(bool nz);
    bool        op_it(const char *pattern, size_t len);
    bool        op_imm8(unsigned base, unsigned max);
    bool        op_rpl();
    bool        op_dsp(unsigned index);
    bool        dsp_reg(unsigned &r);
    bool        dsp_shift(unsigned &type, unsigned &amount,
                          bool lsl_ok, bool asr_ok, unsigned asr_max);
    bool        op_vfp3(unsigned h1, unsigned h2, bool allow2);
    bool        op_vfp2(unsigned h1, unsigned h2);
    bool        op_vmov();
    bool        op_vcmp(bool e);
    bool        op_vcvt(const char *q1, size_t l1, const char *q2, size_t l2);
    bool        op_vldst(bool load);
    bool        op_vpush(bool pop);
    bool        op_vmrs(bool to_core);
    uint32_t    pc_aligned() const { return (pc + 4) & ~3u; }
};

#endif // ASSEMBLER_H
