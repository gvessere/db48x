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
#include "file.h"
#include "files.h"
#include "hwfp.h"
#include "integer.h"
#include "library.h"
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


byte *code::align() const
// ----------------------------------------------------------------------------
//   Slide the machine code to the next 8-byte boundary inside the object
// ----------------------------------------------------------------------------
//   The code's literal pools and data assume an 8-byte aligned start.
//   Objects are byte-aligned and move, so the alignment is fixed here, in
//   the spare bytes of the object itself, without moving anything else.
{
    byte_p p   = payload();
    size_t len = leb128<size_t>(p) - CODE_PADDING;
    byte  *pad = (byte *) p;
    byte  *base = pad + 1;
    size_t want = (8 - (uintptr_t(base) & 7)) & 7;
    if (*pad != want)
    {
        memmove(base + want, base + *pad, len);
        *pad = byte(want);
    }
    return base + want;
}


void code::rest() const
// ----------------------------------------------------------------------------
//   Slide the machine code back right after the pad byte, zero the rest
// ----------------------------------------------------------------------------
//   This keeps equal code bitwise equal, for comparisons and checksums.
{
    byte_p p   = payload();
    size_t len = leb128<size_t>(p) - CODE_PADDING;
    byte  *pad = (byte *) p;
    byte  *base = pad + 1;
    if (*pad)
    {
        memmove(base, base + *pad, len);
        *pad = 0;
    }
    memset(base + len, 0, CODE_PADDING - 1);
}



// ============================================================================
//
//   Data object
//
// ============================================================================

SIZE_BODY(data)
// ----------------------------------------------------------------------------
//   Compute the size of a data object
// ----------------------------------------------------------------------------
{
    size_t len = 0;
    byte_p p   = o->bytes(&len);
    return ptrdiff(p + len, o);
}


PARSE_BODY(data)
// ----------------------------------------------------------------------------
//   Parse a data object, written as Data "owner" followed by hex bytes
// ----------------------------------------------------------------------------
{
    gcutf8  src = p.source;
    cstring s   = cstring(utf8(src));
    size_t  max = p.length;
    if (max < 6 || strncasecmp(s, "data", 4) != 0 ||
        (s[4] != ' ' && s[4] != '\t' && s[4] != '\n'))
        return SKIP;

    size_t i = 5;
    while (i < max && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n'))
        i++;
    if (i >= max || s[i] != '"')
        return SKIP;
    size_t ostart = ++i;
    while (i < max && s[i] != '"')
        i++;
    if (i >= max)
    {
        rt.unterminated_error().source(utf8(s + ostart - 1), i - ostart + 1);
        return ERROR;
    }
    size_t olen = i++ - ostart;

    while (i < max && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n'))
        i++;
    // The bytes are the next word if it is all hexadecimal digits. Anything
    // else (e.g. DUP) means no bytes, and is parsed as what follows
    size_t after = i;
    size_t first = i;
    while (i < max && hexval(s[i]) >= 0)
        i++;
    size_t digits = i - first;
    if (i < max && (s[i] == '_' || (s[i] >= 'G' && s[i] <= 'Z') ||
                    (s[i] >= 'g' && s[i] <= 'z')))
    {
        i = after;
        digits = 0;
    }
    if (digits % 2)
    {
        rt.syntax_error().source(utf8(s + first), digits);
        return ERROR;
    }

    gcutf8  owner = utf8(src) + ostart;
    gcbytes none  = nullptr;
    data_g  obj   = data::make(owner, olen, none, digits / 2);
    if (!obj)
        return ERROR;

    // Allocation may have moved the source
    s = cstring(utf8(src));
    byte *d = (byte *) obj->bytes();
    for (size_t b = 0; b < digits / 2; b++)
        d[b] = hexval(s[first + 2 * b]) << 4 | hexval(s[first + 2 * b + 1]);

    p.length = i;
    p.out    = +obj;
    return OK;
}


RENDER_BODY(data)
// ----------------------------------------------------------------------------
//   Render a data object
// ----------------------------------------------------------------------------
{
    size_t olen  = 0;
    utf8   owner = o->owner(&olen);
    size_t len   = 0;
    byte_p bytes = o->bytes(&len);
    r.put(Settings.CommandDisplayMode(), utf8("Data"));
    if (r.stack())
    {
        if (olen)
        {
            r.put(' ');
            r.put(owner, olen);
        }
        r.printf(" (%u bytes)", unsigned(len));
    }
    else
    {
        r.put(" \"");
        r.put(owner, olen);
        r.put('"');
        if (len)
        {
            r.put(' ');
            for (size_t i = 0; i < len; i++)
                r.printf("%02X", bytes[i]);
        }
    }
    return r.size();
}



// ============================================================================
//
//   Native code running
//
// ============================================================================

struct native_run
// ----------------------------------------------------------------------------
//   A native code object running in place, kept alive
// ----------------------------------------------------------------------------
//   Records live on the C stack and form a list, innermost first. Unlinking
//   happens in the destructor, so no exit from execute() can leave one.
{
    native_run(code_p obj, byte_p entry, size_t length);
    ~native_run();

    byte_p entry() const { return byte_p(+obj) + offset; }
    bool   moved() const { return entry() != start; }
    bool   inside(byte_p addr) const
    {
        return addr >= start && addr < start + length;
    }

    code_g      obj;            // The object running (follows its moves)
    size_t      offset;         // Where the machine code is in it
    byte_p      start;          // Where the machine code was when called
    size_t      length;         // Its size
    native_run *next;           // The code that called this one, if any
};

static native_run *native_runs = nullptr;


native_run::native_run(code_p obj, byte_p entry, size_t length)
// ----------------------------------------------------------------------------
//   Link the record of code that starts running
// ----------------------------------------------------------------------------
    : obj(obj),
      offset(entry - byte_p(obj)),
      start(entry),
      length(length),
      next(native_runs)
{
    native_runs = this;
}


native_run::~native_run()
// ----------------------------------------------------------------------------
//   Unlink it when it returns
// ----------------------------------------------------------------------------
{
    native_runs = next;
}


object_p native_floor()
// ----------------------------------------------------------------------------
//   End of the highest native code running, for the garbage collector
// ----------------------------------------------------------------------------
{
    object_p floor = nullptr;
    for (native_run *run = native_runs; run; run = run->next)
    {
        object_p end = run->obj->skip();
        if (end > floor)
            floor = end;
    }
    return floor;
}


bool native_clone_global(object_p global, size_t size, object_p &cloned)
// ----------------------------------------------------------------------------
//   Native code running from a global that is replaced or purged
// ----------------------------------------------------------------------------
//   That happens when the code stores into its own variable as a tail call.
//   Like the stack, the record then refers to a clone of the old value, so
//   that execute() does not touch whatever moves into its old place.
{
    for (native_run *run = native_runs; run; run = run->next)
    {
        object_p obj = +run->obj;
        if (obj >= global && obj < global + size)
        {
            if (!cloned)
            {
                cloned = rt.clone(global);
                if (!cloned)
                    return false;
            }
            run->obj = code_p(cloned + (obj - global));
        }
    }
    return true;
}


static bool native_running(code_p obj, native_run *from)
// ----------------------------------------------------------------------------
//   Check if an object is running in one of the given records
// ----------------------------------------------------------------------------
{
    for (native_run *run = from; run; run = run->next)
        if (+run->obj == obj)
            return true;
    return false;
}


static uint native_library_index(object_p obj)
// ----------------------------------------------------------------------------
//   Index of the library entry an object is the value of, or inside of
// ----------------------------------------------------------------------------
{
    for (size_t i = 0; i < rt.xlibs(); i++)
    {
        object_p lib = rt.xlib(i);
        if (lib && obj >= lib && obj < lib->skip())
            return uint(i);
    }
    return ~0U;
}


static bool native_in_library(object_p obj)
// ----------------------------------------------------------------------------
//   Check if an object is the value of a library entry, or inside one
// ----------------------------------------------------------------------------
{
    return native_library_index(obj) != ~0U;
}


// The return address of the API call in progress, to tell a tail call (the
// native code jumped to the API as its last act, the API returns for it)
static byte_p native_from = nullptr;


static bool native_tail(byte_p from)
// ----------------------------------------------------------------------------
//   Check if an API call is a tail call of the innermost native code
// ----------------------------------------------------------------------------
{
    return !native_runs || !native_runs->inside(from);
}


static const char native_moved_message[] =
    "Native code moved while running";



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
    return evaluate_for_native(source, len, native_tail(native_from));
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


static byte *native_bytes_at(uint level, size_t offset, size_t len)
// ----------------------------------------------------------------------------
//   Address of bytes in the text or data at a stack level, checked
// ----------------------------------------------------------------------------
//   Native code designates its buffers this way, not by address: objects
//   move when memory is allocated, so the address is only valid until the
//   next allocation. Callers take it after their own allocations.
{
    if (level < 1 || level > rt.depth())
    {
        rt.missing_argument_error();
        return nullptr;
    }
    object_p obj = rt.stack(level - 1);
    object::id ty = obj ? obj->type() : object::ID_object;
    if (ty != object::ID_text && ty != object::ID_data)
    {
        rt.type_error();
        return nullptr;
    }
    size_t size = 0;
    byte_p bytes = ty == object::ID_data
        ? data_p(obj)->bytes(&size)
        : byte_p(text_p(obj)->value(&size));
    if (offset > size || len > size - offset)
    {
        rt.value_error();
        return nullptr;
    }
    return (byte *) bytes + offset;
}


static data_p native_data_at(uint level)
// ----------------------------------------------------------------------------
//   The data object at a stack level, checked
// ----------------------------------------------------------------------------
{
    if (level < 1 || level > rt.depth())
    {
        rt.missing_argument_error();
        return nullptr;
    }
    object_p obj = rt.stack(level - 1);
    if (!obj || obj->type() != object::ID_data)
    {
        rt.type_error();
        return nullptr;
    }
    return data_p(obj);
}


static int api_new_data(size_t len)
// ----------------------------------------------------------------------------
//   Push a data object of the given size, all zero, owned by the caller
// ----------------------------------------------------------------------------
//   The owner is the library entry the innermost native code was loaded
//   from, if it was loaded from one.
{
    gcutf8 owner = nullptr;
    size_t olen  = 0;
    xlib_g lib;
    if (native_runs)
    {
        uint idx = native_library_index(+native_runs->obj);
        if (idx != ~0U)
        {
            lib = xlib::make(idx);
            if (!lib)
                return 1;
            owner = lib->name(&olen);
        }
    }
    gcbytes none = nullptr;
    data_p  d    = data::make(owner, olen, none, len);
    return d && rt.push(d) ? 0 : 1;
}


static int api_data_bytes(uint32_t level, byte **ptr, size_t *len)
// ----------------------------------------------------------------------------
//   Address and size of the bytes of the data object at a stack level
// ----------------------------------------------------------------------------
//   The address is valid until the next call that can allocate memory.
{
    data_p d = native_data_at(level);
    if (!d)
        return 1;
    size_t size  = 0;
    byte_p bytes = d->bytes(&size);
    *ptr = (byte *) bytes;
    *len = size;
    return 0;
}


static int api_resize_data(uint32_t level, size_t len)
// ----------------------------------------------------------------------------
//   Replace the data object at a stack level with one of another size
// ----------------------------------------------------------------------------
//   Bytes are kept up to the new size, and new bytes are zero.
{
    data_g d = native_data_at(level);
    if (!d)
        return 1;
    size_t  olen  = 0;
    gcutf8  owner = d->owner(&olen);
    size_t  size  = 0;
    gcbytes none  = nullptr;
    data_g  r     = data::make(owner, olen, none, len);
    if (!r)
        return 1;
    byte_p from = d->bytes(&size);
    byte  *to   = (byte *) r->bytes();
    memcpy(to, from, size < len ? size : len);
    rt.stack(level - 1, +r);
    return 0;
}


static bool assemble_at(uint level, size_t offset, size_t len, code_g *out,
                        char *error, size_t errsize)
// ----------------------------------------------------------------------------
//   Assemble source in a text on the stack, into *out if given
// ----------------------------------------------------------------------------
//   Assembly does not allocate objects, so it can use all free memory. The
//   tables are sized from the source and the output gets the rest. With an
//   error buffer, the error goes there instead of being raised.
//   Machine code is much smaller than its source, so if free memory holds
//   the tables and as much as the source, there is no need to collect
//   garbage first; if assembly runs out of space anyway, collect and retry.
{
    byte_p src = native_bytes_at(level, offset, len);
    if (!src)
        return false;
    size_t need = assembler::tables(cstring(src), len) + 64;
    bool collected = false;
    if (rt.available() < need + len)
    {
        rt.gc();
        collected = true;
    }

retry:
    size_t ws = rt.available();
    if (ws < need)
    {
        rt.out_of_memory_error();
        return false;
    }
    byte *work = rt.allocate(ws);
    if (!work)
        return false;

    src = native_bytes_at(level, offset, len);  // A collection moved it
    assembler a(cstring(src), len, work, ws);
    if (!a.assemble())
    {
        rt.free(ws);
        if (a.out_of_space())
        {
            if (!collected)
            {
                record(code, "Assembly out of space, collecting and retrying");
                rt.gc();
                collected = true;
                goto retry;
            }
            rt.out_of_memory_error();
            return false;
        }
        snprintf(native_error_message, sizeof(native_error_message),
                 "Line %u: %s", a.line(), a.error());
        if (error && errsize)
        {
            strncpy(error, native_error_message, errsize - 1);
            error[errsize - 1] = 0;
        }
        else
        {
            rt.error(native_error_message);
        }
        return false;
    }

    // Keep only the code at the start of the work area, then make the object
    size_t size = a.size();
    record(code, "Assembled %u bytes using %u for tables",
           size, unsigned(a.code() - work));
    if (!out)
    {
        rt.free(ws);
        return true;
    }
    memmove(work, a.code(), size);
    rt.free(ws - size);
    gcbytes bytes = work;
    *out = rt.make<code>(bytes, size);
    rt.free(size);
    return *out;
}


static int read_file(const char *name, uint32_t level, uint32_t offset,
                     size_t *len, size_t from)
// ----------------------------------------------------------------------------
//   Read a file of the DATA folder from byte from into a text on the stack
// ----------------------------------------------------------------------------
//   *len is the room on entry (0 to only get the size), the size of the
//   file on return. At most the room is read, less near the file's end.
{
    files_g disk = files::make("data");
    text_g  base = text::make(name, strlen(name));
    if (!disk || !base)
        return 1;
    text_g path = disk->filename(base);
    if (!path)
        return 1;
    file f(+path, file::READING_BINARY);
    if (!f.valid())
    {
        rt.error(f.error());
        return 1;
    }
    size_t room = *len;
    size_t size = f.size();
    *len = size;
    size_t left = from < size ? size - from : 0;
    size_t count = left < room ? left : room;
    if (!count)
        return 0;
    byte *buf = native_bytes_at(level, offset, count);
    if (!buf)
        return 1;
    if (from)
        f.seek(from);
    if (!f.read((char *) buf, count))
    {
        rt.error(f.error());
        return 1;
    }
    return 0;
}


static int api_read_file(const char *name, uint32_t level, uint32_t offset,
                         size_t *len)
// ----------------------------------------------------------------------------
//   Read a file of the DATA folder from its start into a text on the stack
// ----------------------------------------------------------------------------
{
    return read_file(name, level, offset, len, 0);
}


static int api_read_file_at(const char *name, uint32_t level,
                            uint32_t offset, uint32_t *args)
// ----------------------------------------------------------------------------
//   Read part of a file of the DATA folder into a text on the stack
// ----------------------------------------------------------------------------
//   args[0] is the byte of the file to start from, args[1] the room on
//   entry and the size of the file on return, as for ReadFile.
{
    size_t len = args[1];
    int    res = read_file(name, level, offset, &len, args[0]);
    args[1] = uint32_t(len);
    return res;
}


static int api_write_file(const char *name, uint32_t level, uint32_t offset,
                          size_t len)
// ----------------------------------------------------------------------------
//   Write bytes of a text on the stack to a file of the DATA folder
// ----------------------------------------------------------------------------
{
    files_g disk = files::make("data");
    text_g  base = text::make(name, strlen(name));
    if (!disk || !base)
        return 1;
    text_g path = disk->filename(base, true);
    if (!path)
        return 1;
    file f(+path, file::WRITING);
    if (!f.valid())
    {
        rt.error(f.error());
        return 1;
    }
    byte *buf = native_bytes_at(level, offset, len);
    if (!buf)
        return 1;
    if (len && !f.write((const char *) buf, len))
    {
        rt.error(f.error());
        return 1;
    }
    return 0;
}


static int api_assemble(uint32_t level, uint32_t offset, size_t len,
                        char *error)
// ----------------------------------------------------------------------------
//   Assemble source in a text on the stack: check it, or push the code
// ----------------------------------------------------------------------------
//   With an error buffer (64 bytes), only check: the error goes there.
//   Without, push the code object, or raise the error as ASM does.
{
    code_g obj;
    if (!assemble_at(level, offset, len, error ? nullptr : &obj, error, 64))
        return 1;
    if (!error && !rt.push(+obj))
        return 1;
    return 0;
}


static int select_file_chosen(cstring path, cstring name, void *data)
// ----------------------------------------------------------------------------
//   File chosen in the selection screen: keep its name, leave the screen
// ----------------------------------------------------------------------------
{
    char *out = (char *) data;
    strncpy(out, path, 63);
    out[63] = 0;
    record(code, "SelectFile chose %s (%s)", path, name);
    return MRET_EXIT;
}


static int select_file(const char *title, const char *dir,
                       const char *ext, char *name, bool new_file)
// ----------------------------------------------------------------------------
//   Let the user choose a file with the system's file selection screen
// ----------------------------------------------------------------------------
//   The name (64 bytes) is the file's name if it is in dir, else its path.
//   Returns 1 if nothing was chosen. With new_file, the screen also offers
//   to name a new file; without an extension, it gets ext.
{
    char path[64];
    path[0] = 0;
    file_selection_screen(title, dir, ext, select_file_chosen,
                          new_file, 0, path);
    if (!path[0])
        return 1;
    if (new_file && ext && *ext)
    {
        cstring dot = strrchr(path, '.');
        cstring sep = strrchr(path, '/');
        if (!dot || (sep && dot < sep))
        {
            size_t plen = strlen(path);
            snprintf(path + plen, sizeof(path) - plen, "%s", ext);
        }
    }

    // In dir itself: the name alone (dir without its leading separator)
    cstring d = dir;
    while (*d == '/' || *d == '\\')
        d++;
    size_t plen = strlen(path);
    size_t dlen = strlen(d);
    cstring base = path + plen;
    while (base > path && base[-1] != '/' && base[-1] != '\\')
        base--;
    cstring folder = base > path ? base - 1 : path;
    bool in_dir = dlen && size_t(folder - path) >= dlen &&
                  !strncasecmp(folder - dlen, d, dlen) &&
                  (folder - dlen == path || folder[-dlen - 1] == '/' ||
                   folder[-dlen - 1] == '\\' || folder[-dlen - 1] == ':');
    strncpy(name, in_dir ? base : path, 63);
    name[63] = 0;
    return 0;
}


static int api_select_file(const char *title, const char *dir,
                           const char *ext, char *name)
// ----------------------------------------------------------------------------
//   Choose an existing file
// ----------------------------------------------------------------------------
{
    return select_file(title, dir, ext, name, false);
}


static int api_select_new_file(const char *title, const char *dir,
                               const char *ext, char *name)
// ----------------------------------------------------------------------------
//   Choose a file, or name a new one
// ----------------------------------------------------------------------------
{
    return select_file(title, dir, ext, name, true);
}


#if defined(FIRMWARE) && defined(__arm__)

// Stack pointer saved while native code runs, to recover from imbalance
extern "C" { uint32_t db48x_native_sp; }


extern "C" __attribute__((naked, noreturn, noinline))
void db48x_native_abort(int status)
// ----------------------------------------------------------------------------
//   Return status from db48x_native_call, without going back to the code
// ----------------------------------------------------------------------------
//   Only called from native_guard, once the API function has returned: the
//   frames skipped are the guard's and the native code's, which hold no C++
//   objects to destroy.
{
    asm volatile(
        "movw    ip, #:lower16:db48x_native_sp\n"
        "movt    ip, #:upper16:db48x_native_sp\n"
        "ldr     sp, [ip]\n"
        "pop     {r2, r3}\n"
        "str     r3, [ip]\n"
        "vmsr    fpscr, r2\n"
        "vpop    {s16-s31}\n"
        "pop     {r4-r11, ip, pc}\n");
}


static void native_returning(byte_p from)
// ----------------------------------------------------------------------------
//   Never return into native code that moved during an API call
// ----------------------------------------------------------------------------
//   Storing a variable moves everything above it, so native code may only
//   do that as a tail call. If it did otherwise, the code it would return
//   to is no longer there: stop it with an error instead of crashing.
{
    if (native_tail(from) || !native_runs->moved())
        return;
    record(code, "Native code moved from %p to %p",
           native_runs->start, native_runs->entry());
    rt.error(native_moved_message);
    db48x_native_abort(1);
}


template <typename F, F f> struct native_guard;
template <typename ...A, int (*f)(A...)>
struct native_guard<int (*)(A...), f>
// ----------------------------------------------------------------------------
//   Call an API function for native code, checking that it did not move
// ----------------------------------------------------------------------------
{
    static __attribute__((noinline)) int call(A... args)
    {
        byte_p from   = (byte_p) __builtin_return_address(0);
        byte_p saved  = native_from;
        native_from   = from;
        int    result = f(args...);
        native_from   = saved;
        native_returning(from);
        return result;
    }
};
#define NATIVE_GUARD(f) uintptr_t(native_guard<decltype(&f), &f>::call)

static const uintptr_t native_api_table[NATIVE_API_COUNT] =
// ----------------------------------------------------------------------------
//   The table passed to native code in r0 and r9
// ----------------------------------------------------------------------------
{
    // Must be in the same order as NATIVE_API in assembler.h
    NATIVE_API_VERSION,
    NATIVE_GUARD(api_depth),
    NATIVE_GUARD(api_push_integer),
    NATIVE_GUARD(api_pop_integer),
    NATIVE_GUARD(api_push_unsigned),
    NATIVE_GUARD(api_push_real),
    NATIVE_GUARD(api_pop_real),
    NATIVE_GUARD(api_push_float),
    NATIVE_GUARD(api_pop_float),
    NATIVE_GUARD(api_push_text),
    NATIVE_GUARD(api_pop_text),
    NATIVE_GUARD(api_evaluate),
    NATIVE_GUARD(api_error),
    NATIVE_GUARD(api_interrupted),
    NATIVE_GUARD(api_read_file),
    NATIVE_GUARD(api_write_file),
    NATIVE_GUARD(api_assemble),
    NATIVE_GUARD(api_select_file),
    NATIVE_GUARD(api_select_new_file),
    NATIVE_GUARD(api_read_file_at),
    NATIVE_GUARD(api_new_data),
    NATIVE_GUARD(api_data_bytes),
    NATIVE_GUARD(api_resize_data),
};
static_assert(NATIVE_API_ResizeData == 22 && NATIVE_API_COUNT == 23,
              "Native API table out of sync with assembler.h");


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
//   Run the machine code in place
// ----------------------------------------------------------------------------
//   Global objects are never moved by garbage collection, and collections
//   keep native code running among the temporaries in place (see
//   native_floor). Storing or purging a variable moves both, so native
//   code must only do that as its very last action (tail call).
{
    size_t len = 0;
    data(&len);
    record(code, "Executing %u bytes of native code", len);
    if (!len)
        return OK;

#if (defined(FIRMWARE) && defined(__arm__)) ||                          \
    (defined(SIMULATOR) && defined(NATIVE_UNICORN))
    code_g self = this;

    // Code that is not in RPL memory (read-only) runs from a copy
    if (!rt.in_globals(this) && !rt.in_temporaries(this))
    {
        gcbytes bytes = data();
        self = code::make(bytes, len);
        if (!self)
            return ERROR;
    }

    // Library code can run for long: collect first, so that little garbage
    // stays below it while it runs
    if (rt.in_temporaries(+self) && native_in_library(+self))
        rt.gc();

    byte *entry = self->align();
#if defined(FIRMWARE)
    asm volatile("dsb\n\tisb" ::: "memory");
#endif // FIRMWARE

    int status = 0;
    {
        native_run run(+self, entry, len);
#if defined(FIRMWARE) && defined(__arm__)
        status = db48x_native_call(native_api_table, entry);
#else // SIMULATOR
        status = native_sim_call(entry, len);
#endif // FIRMWARE
        // The record follows the object, even into a clone if the code
        // replaced its own variable as a tail call
        if (!native_running(+run.obj, run.next))
            run.obj->rest();
        self = run.obj;
    }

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
        (void *) api_interrupted, (void *) api_read_file,
        (void *) api_write_file, (void *) api_assemble,
        (void *) api_select_file, (void *) api_select_new_file,
        (void *) api_read_file_at, (void *) api_new_data,
        (void *) api_data_bytes, (void *) api_resize_data,
    };
    (void) native_running;
    (void) native_in_library;
    (void) native_moved_message;
    rt.native_code_error();
    return ERROR;
#endif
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
    size_t len = 0;
    text_p(top)->value(&len);
    code_g obj;
    if (!assemble_at(1, 0, len, &obj, nullptr, 0) || !rt.top(+obj))
        return ERROR;
    return OK;
}
