// ****************************************************************************
//  code.cc                                                       DB48X project
// ****************************************************************************
//
//   File Description:
//
//     Native machine code objects, and the built-in assembler
//
//
//
//
//
//
//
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

#include "code.h"

#include "algebraic.h"
#include "assembler.h"
#include "decimal.h"
#include "hwfp.h"
#include "integer.h"
#include "parser.h"
#include "program.h"
#include "renderer.h"
#include "settings.h"
#include "text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

RECORDER(code, 16, "Native code objects");


// ============================================================================
//
//   Code object
//
// ============================================================================

SIZE_BODY(code)
// ----------------------------------------------------------------------------
//   Compute the size of a code object
// ----------------------------------------------------------------------------
{
    byte_p p  = o->payload();
    size_t sz = leb128<size_t>(p);
    p += sz;
    return ptrdiff(p, o);
}


static inline int hexval(char c)
// ----------------------------------------------------------------------------
//   Convert a hexadecimal digit
// ----------------------------------------------------------------------------
{
    return c >= '0' && c <= '9' ? c - '0'
         : c >= 'A' && c <= 'F' ? c - 'A' + 10
         : c >= 'a' && c <= 'f' ? c - 'a' + 10
                                : -1;
}


PARSE_BODY(code)
// ----------------------------------------------------------------------------
//   Parse a code object, written as "Code" followed by hex bytes
// ----------------------------------------------------------------------------
{
    gcutf8  src = p.source;
    cstring s   = cstring(utf8(src));
    size_t  max = p.length;
    if (max < 5 || strncasecmp(s, "code", 4) != 0 ||
        (s[4] != ' ' && s[4] != '\t' && s[4] != '\n'))
        return SKIP;

    size_t i = 5;
    while (i < max && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n'))
        i++;
    size_t first = i;
    while (i < max && hexval(s[i]) >= 0)
        i++;
    size_t digits = i - first;
    if (!digits)
        return SKIP;
    if (i < max && (s[i] == '_' || hexval(s[i]) >= 0 ||
                    (s[i] >= 'G' && s[i] <= 'Z') ||
                    (s[i] >= 'g' && s[i] <= 'z')))
        return SKIP;
    if (digits % 2)
    {
        rt.syntax_error().source(utf8(s + first), digits);
        return ERROR;
    }

    code_g obj = rt.make<code>(digits / 2);
    if (!obj)
        return ERROR;

    // Allocation may have moved the source
    s = cstring(utf8(src));
    byte *d = (byte *) obj->data();
    for (size_t b = 0; b < digits / 2; b++)
        d[b] = hexval(s[first + 2 * b]) << 4 | hexval(s[first + 2 * b + 1]);

    p.length = i;
    p.out    = +obj;
    return OK;
}


RENDER_BODY(code)
// ----------------------------------------------------------------------------
//   Render a code object
// ----------------------------------------------------------------------------
{
    size_t len  = 0;
    byte_p data = o->data(&len);
    r.put(Settings.CommandDisplayMode(), utf8("Code"));
    if (r.stack())
    {
        r.printf(" (%u bytes)", unsigned(len));
    }
    else
    {
        r.put(' ');
        for (size_t i = 0; i < len; i++)
            r.printf("%02X", data[i]);
    }
    return r.size();
}


EVAL_BODY(code)
// ----------------------------------------------------------------------------
//   Like a program, a code object is data while a program is running
// ----------------------------------------------------------------------------
//   This keeps code objects on the stack when typed on the command line or
//   loaded from a state file. `EVAL` or a variable runs them through
//   `program::run`, which calls `execute()` directly.
{
    if (program::running)
        return rt.push(o) ? OK : ERROR;
    return o->execute();
}



// ============================================================================
//
//   Native API exposed to machine code
//
// ============================================================================
//   These functions use only integer and pointer arguments, so that the
//   machine code does not depend on the floating-point calling convention.
//   They return 0 for success and 1 for failure, with the error set.

static char native_error_message[128];


static int api_depth()
// ----------------------------------------------------------------------------
//   Return stack depth
// ----------------------------------------------------------------------------
{
    return int(rt.depth());
}


static int api_push_integer(int32_t value)
// ----------------------------------------------------------------------------
//   Push a signed integer
// ----------------------------------------------------------------------------
{
    integer_p i = integer::make(int64_t(value));
    return i && rt.push(i) ? 0 : 1;
}


static int api_push_unsigned(uint32_t value)
// ----------------------------------------------------------------------------
//   Push an unsigned integer
// ----------------------------------------------------------------------------
{
    integer_p i = integer::make(uint64_t(value));
    return i && rt.push(i) ? 0 : 1;
}


static int api_pop_integer(int32_t *value)
// ----------------------------------------------------------------------------
//   Pop a value and convert it to a signed 32-bit integer
// ----------------------------------------------------------------------------
{
    object_p top = rt.top();
    if (!top)
        return 1;
    int32_t v = top->as_int32(0, true);
    if (rt.error())
        return 1;
    rt.drop();
    *value = v;
    return 0;
}


static int push_double(double value)
// ----------------------------------------------------------------------------
//   Push a real number as a decimal
// ----------------------------------------------------------------------------
{
    decimal_p d = decimal::from(value);
    return d && rt.push(d) ? 0 : 1;
}


static int pop_double(double *value)
// ----------------------------------------------------------------------------
//   Pop a real number as a double
// ----------------------------------------------------------------------------
{
    object_p top = rt.top();
    if (!top)
        return 1;
    object::id ty = top->type();
    if (ty == object::ID_hwdouble)
    {
        *value = hwdouble_p(top)->value();
    }
    else if (ty == object::ID_hwfloat)
    {
        *value = hwfloat_p(top)->value();
    }
    else
    {
        if (!top->is_real())
        {
            rt.type_error();
            return 1;
        }
        algebraic_g x = algebraic_p(top);
        if (!algebraic::to_decimal(x) || !x->is_decimal())
        {
            if (!rt.error())
                rt.type_error();
            return 1;
        }
        *value = decimal_p(+x)->to_double();
    }
    rt.drop();
    return 0;
}


static int api_push_real(const double *value)
// ----------------------------------------------------------------------------
//   Push a double-precision value
// ----------------------------------------------------------------------------
{
    return push_double(*value);
}


static int api_pop_real(double *value)
// ----------------------------------------------------------------------------
//   Pop a double-precision value
// ----------------------------------------------------------------------------
{
    return pop_double(value);
}


static int api_push_float(const float *value)
// ----------------------------------------------------------------------------
//   Push a single-precision value
// ----------------------------------------------------------------------------
{
    return push_double(double(*value));
}


static int api_pop_float(float *value)
// ----------------------------------------------------------------------------
//   Pop a single-precision value
// ----------------------------------------------------------------------------
{
    double d;
    if (pop_double(&d))
        return 1;
    *value = float(d);
    return 0;
}


static int api_push_text(const char *s, size_t len)
// ----------------------------------------------------------------------------
//   Push a text object
// ----------------------------------------------------------------------------
{
    text_p t = text::make(s, len);
    return t && rt.push(t) ? 0 : 1;
}


static int api_pop_text(char *buffer, size_t *len)
// ----------------------------------------------------------------------------
//   Pop a text, copying at most *len bytes, return full length in *len
// ----------------------------------------------------------------------------
{
    object_p top = rt.top();
    if (!top)
        return 1;
    if (top->type() != object::ID_text)
    {
        rt.type_error();
        return 1;
    }
    size_t tlen = 0;
    utf8   txt  = text_p(top)->value(&tlen);
    size_t copy = tlen < *len ? tlen : *len;
    memcpy(buffer, txt, copy);
    *len = tlen;
    rt.drop();
    return 0;
}


// The copy of the innermost native code running, to tell its calls to
// Evaluate (the code goes on after it) from a tail call (it jumped to
// Evaluate as its last act, Evaluate returns for it)
static byte_p native_running_lo = nullptr;
static byte_p native_running_hi = nullptr;


static int evaluate_for_native(const char *source, size_t len, bool tail)
// ----------------------------------------------------------------------------
//   Parse and evaluate RPL source code for native code
// ----------------------------------------------------------------------------
//   EXIT while it runs halts it: the rest of it stays on the return stack,
//   as for a program halted at the top level, and nothing continues it but
//   the caller's own run loop. For a tail call that is right: the rest runs
//   next, as if the native code had ended with it. Otherwise the native
//   code goes on as if all of it had run, and the rest runs later, after
//   the native code is done: drop the rest, and say it was interrupted.
{
    program_g cmds = program::parse(utf8(source), len);
    if (!cmds)
    {
        if (!rt.error())
            rt.syntax_error();
        return 1;
    }
    size_t depth = rt.call_depth();
    save<bool> no_halt(program::halted, false);
    object::result result = cmds->run(true);
    if (program::halted && !tail)
    {
        while (rt.run_next(depth))
            ;
        program::stepping = 0;
        rt.interrupted_error();
        return 1;
    }
    return result == object::OK ? 0 : 1;
}


static int api_evaluate(const char *source, size_t len)
// ----------------------------------------------------------------------------
//   Parse and evaluate RPL source code, e.g. "DUP *"
// ----------------------------------------------------------------------------
{
    byte_p from = (byte_p) __builtin_return_address(0);
    bool   tail = from < native_running_lo || from >= native_running_hi;
    return evaluate_for_native(source, len, tail);
}


static int api_error(const char *message)
// ----------------------------------------------------------------------------
//   Set an error message (copied, since the code buffer is temporary)
// ----------------------------------------------------------------------------
{
    strncpy(native_error_message, message, sizeof(native_error_message) - 1);
    native_error_message[sizeof(native_error_message) - 1] = 0;
    rt.error(native_error_message);
    return 1;
}


static int api_interrupted()
// ----------------------------------------------------------------------------
//   Check if the user pressed EXIT, setting the error if so
// ----------------------------------------------------------------------------
{
    if (program::interrupted())
    {
        rt.interrupted_error();
        return 1;
    }
    return 0;
}


#if defined(FIRMWARE) && defined(__arm__)

static const uintptr_t native_api_table[NATIVE_API_COUNT] =
// ----------------------------------------------------------------------------
//   The table passed to native code in r0 and r9
// ----------------------------------------------------------------------------
{
    // Must be in the same order as NATIVE_API in assembler.h
    NATIVE_API_VERSION,
    uintptr_t(api_depth),
    uintptr_t(api_push_integer),
    uintptr_t(api_pop_integer),
    uintptr_t(api_push_unsigned),
    uintptr_t(api_push_real),
    uintptr_t(api_pop_real),
    uintptr_t(api_push_float),
    uintptr_t(api_pop_float),
    uintptr_t(api_push_text),
    uintptr_t(api_pop_text),
    uintptr_t(api_evaluate),
    uintptr_t(api_error),
    uintptr_t(api_interrupted),
};
static_assert(NATIVE_API_Interrupted == 13 && NATIVE_API_COUNT == 14,
              "Native API table out of sync with assembler.h");


// Stack pointer saved while native code runs, to recover from imbalance
extern "C" { uint32_t db48x_native_sp; }


extern "C" __attribute__((naked, noinline))
int db48x_native_call(const uintptr_t *api, const void *entry)
// ----------------------------------------------------------------------------
//   Call native code defensively
// ----------------------------------------------------------------------------
//   We save all callee-saved registers, FPSCR and the stack pointer, so that
//   code that violates the AAPCS still returns cleanly. The saved stack
//   pointer is itself kept on the stack to allow nested native calls.
{
    asm volatile(
        "push    {r4-r11, ip, lr}\n"
        "vpush   {s16-s31}\n"
        "movw    ip, #:lower16:db48x_native_sp\n"
        "movt    ip, #:upper16:db48x_native_sp\n"
        "vmrs    r2, fpscr\n"
        "ldr     r3, [ip]\n"
        "push    {r2, r3}\n"
        "str     sp, [ip]\n"
        "mov     r9, r0\n"
        "orr     r1, r1, #1\n"
        "blx     r1\n"
        "movw    ip, #:lower16:db48x_native_sp\n"
        "movt    ip, #:upper16:db48x_native_sp\n"
        "ldr     sp, [ip]\n"
        "pop     {r2, r3}\n"
        "str     r3, [ip]\n"
        "vmsr    fpscr, r2\n"
        "vpop    {s16-s31}\n"
        "pop     {r4-r11, ip, pc}\n");
}

#endif // FIRMWARE && __arm__


#if defined(SIMULATOR) && defined(NATIVE_UNICORN)
#include "native-sim.h"
#endif

object::result code::execute() const
// ----------------------------------------------------------------------------
//   Run the machine code
// ----------------------------------------------------------------------------
{
    size_t len  = 0;
    byte_p data = this->data(&len);
    record(code, "Executing %u bytes of native code", len);
    if (!len)
        return OK;

#if defined(FIRMWARE) && defined(__arm__)
    // Run from a copy in RPL memory, so that the C heap stays free for the
    // stack of the native code. Collect garbage first, then make the copy
    // the last temporary: new objects (Push*, Evaluate, RCL) go after it
    // and do not move it. Storing or purging a variable moves it, so native
    // code must only do that as its very last action (tail call), and so
    // can a garbage collection if RPL memory runs out while it runs.
    code_g self = this;
    rt.gc();
    code_g copy = rt.make<code>(ID_code, len + 8);
    if (!copy)
        return ERROR;
    byte  *buffer = (byte *) copy->data();
    data = self->data(&len);
    byte *entry = (byte *) ((uintptr_t(buffer) + 7) & ~uintptr_t(7));
    memcpy(entry, data, len);
    asm volatile("dsb\n\tisb" ::: "memory");

    save<byte_p> lo(native_running_lo, entry);
    save<byte_p> hi(native_running_hi, entry + len);
    int status = db48x_native_call(native_api_table, entry);

    record(code, "Native code returned %d", status);
    if (status)
    {
        if (!rt.error())
        {
            snprintf(native_error_message, sizeof(native_error_message),
                     "Native code error %d", status);
            rt.error(native_error_message);
        }
        return ERROR;
    }
    return rt.error() ? ERROR : OK;
#elif defined(SIMULATOR) && defined(NATIVE_UNICORN)
    return native_sim_execute(this, data, len);
#else
    // Keep the API functions referenced on platforms that cannot run them
    static const void *const api[] UNUSED =
    {
        (void *) api_depth, (void *) api_push_integer,
        (void *) api_pop_integer, (void *) api_push_unsigned,
        (void *) api_push_real, (void *) api_pop_real,
        (void *) api_push_float, (void *) api_pop_float,
        (void *) api_push_text, (void *) api_pop_text,
        (void *) api_evaluate, (void *) api_error,
        (void *) api_interrupted,
    };
    (void) data;
    rt.native_code_error();
    return ERROR;
#endif // FIRMWARE && __arm__
}



// ============================================================================
//
//   The ASM command
//
// ============================================================================

COMMAND_BODY(Assemble)
// ----------------------------------------------------------------------------
//   Assemble the source text in level 1 into a code object
// ----------------------------------------------------------------------------
{
    object_p top = rt.top();
    if (!top)
        return ERROR;
    if (top->type() != ID_text)
    {
        rt.type_error();
        return ERROR;
    }

    // Assembly does not allocate objects, so it can use all free memory.
    // The tables are sized from the source and the output gets the rest.
    text_g src = text_p(top);
    size_t len = 0;
    utf8   s   = src->value(&len);
    size_t need = assembler::tables(cstring(s), len) + 64;
    rt.gc();
    size_t ws = rt.available();
    if (ws < need)
    {
        rt.out_of_memory_error();
        return ERROR;
    }
    byte *work = rt.allocate(ws);
    if (!work)
        return ERROR;

    s = src->value(&len);   // The garbage collection may have moved it
    assembler a(cstring(s), len, work, ws);
    if (!a.assemble())
    {
        rt.free(ws);
        if (a.out_of_space())
        {
            rt.out_of_memory_error();
            return ERROR;
        }
        snprintf(native_error_message, sizeof(native_error_message),
                 "Line %u: %s", a.line(), a.error());
        rt.error(native_error_message);
        return ERROR;
    }

    // Keep only the code at the start of the work area, then make the object
    size_t size = a.size();
    record(code, "Assembled %u bytes using %u for tables",
           size, unsigned(a.code() - work));
    memmove(work, a.code(), size);
    rt.free(ws - size);
    gcbytes bytes = work;
    code_g  obj   = rt.make<code>(bytes, size);
    rt.free(size);
    if (!obj || !rt.top(obj))
        return ERROR;
    return OK;
}
