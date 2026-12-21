#ifndef CODE_H
#define CODE_H
// ****************************************************************************
//  code.h                                                        DB48X project
// ****************************************************************************
//
//   File Description:
//
//     Native machine code objects, and the built-in assembler
//
//     A `code` object holds position-independent ARM Thumb-2 machine code.
//     Evaluating it runs the code natively on the calculator, like an HP48
//     Code object. Code objects are created from source text with `ASM`.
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
//
//   Payload format:
//     - LEB128 length in bytes: the machine code, plus CODE_PADDING
//     - One byte: where the machine code starts in the padding (0 to 7)
//     - The machine code, with 7 spare bytes around it
//
//   A new object has the code right after that byte. To run it in place,
//   execute() slides it to the next 8-byte boundary inside the object, and
//   leaves it there. Two code objects are equal if their machine code is,
//   wherever it sits in them (see compare).
//
//   Calling convention (AAPCS):
//     - r0 and r9 point to the native API table (see assembler.h)
//     - Return 0 in r0 for success, non-zero for an error
//     - r4-r11 and s16-s31 must be preserved, as usual for AAPCS

#include "command.h"
#include "object.h"
#include "runtime.h"


GCP(code);

// Bytes in a code object besides the machine code: where it starts, and room
// to slide it to an 8-byte boundary
static const size_t CODE_PADDING = 8;


struct code : object
// ----------------------------------------------------------------------------
//   A native code object
// ----------------------------------------------------------------------------
{
    code(id type, gcbytes bytes, size_t len): object(type)
    {
        byte_p s = bytes;
        byte  *p = (byte *) payload();
        p = leb128(p, len + CODE_PADDING);
        *p++ = 0;
        while (len--)
            *p++ = *s++;
        for (size_t i = 1; i < CODE_PADDING; i++)
            *p++ = 0;
    }

    code(id type, size_t len): object(type)
    {
        byte *p = (byte *) payload();
        p = leb128(p, len + CODE_PADDING);
        for (size_t i = 0; i < len + CODE_PADDING; i++)
            *p++ = 0;
    }

    static size_t required_memory(id i, gcbytes UNUSED bytes, size_t len)
    {
        return required_memory(i, len);
    }

    static size_t required_memory(id i, size_t len)
    {
        return leb128size(i) + leb128size(len + CODE_PADDING)
            + len + CODE_PADDING;
    }

    static code_p make(gcbytes bytes, size_t len)
    {
        return rt.make<code>(bytes, len);
    }

    byte_p data(size_t *len = nullptr) const
    // ------------------------------------------------------------------------
    //   Return the machine code and its length
    // ------------------------------------------------------------------------
    {
        byte_p p = payload();
        size_t l = leb128<size_t>(p);
        if (len)
            *len = l - CODE_PADDING;
        return p + 1 + *p;
    }

    byte *align() const;
    // ------------------------------------------------------------------------
    //   Slide the machine code to an 8-byte boundary, return where it is
    // ------------------------------------------------------------------------

    int compare(const code *other) const
    // ------------------------------------------------------------------------
    //   Compare the machine code of two code objects, ignoring padding
    // ------------------------------------------------------------------------
    {
        size_t len  = 0;
        size_t olen = 0;
        byte_p d    = data(&len);
        byte_p od   = other->data(&olen);
        size_t n    = len < olen ? len : olen;
        if (int diff = memcmp(d, od, n))
            return diff;
        return len < olen ? -1 : len > olen ? 1 : 0;
    }

    result execute() const;
    // ------------------------------------------------------------------------
    //   Run the machine code
    // ------------------------------------------------------------------------

public:
    OBJECT_DECL(code);
    PARSE_DECL(code);
    SIZE_DECL(code);
    RENDER_DECL(code);
    EVAL_DECL(code);
};


GCP(data);

struct data : object
// ----------------------------------------------------------------------------
//   Bytes kept for native code, with the library entry that created them
// ----------------------------------------------------------------------------
//   Payload format:
//     - LEB128 length of the owner, then the owner's name (may be empty)
//     - LEB128 length of the bytes, then the bytes
//   Data objects are made by native code. They are written as `Data`, the
//   owner as a text and the bytes in hexadecimal, so that they can be saved
//   in state files and edited like code objects.
{
    data(id type, gcutf8 owner, size_t olen, gcbytes bytes, size_t len)
        : object(type)
    {
        utf8   o = owner;
        byte_p s = bytes;
        byte  *p = (byte *) payload();
        p = leb128(p, olen);
        for (size_t i = 0; i < olen; i++)
            *p++ = o[i];
        p = leb128(p, len);
        for (size_t i = 0; i < len; i++)
            *p++ = s ? s[i] : 0;
    }

    static size_t required_memory(id i, gcutf8 UNUSED owner, size_t olen,
                                  gcbytes UNUSED bytes, size_t len)
    {
        return leb128size(i) + leb128size(olen) + olen
            + leb128size(len) + len;
    }

    static data_p make(gcutf8 owner, size_t olen, gcbytes bytes, size_t len)
    {
        return rt.make<data>(owner, olen, bytes, len);
    }

    utf8 owner(size_t *len = nullptr) const
    // ------------------------------------------------------------------------
    //   Return the name of the library entry that created the data
    // ------------------------------------------------------------------------
    {
        byte_p p = payload();
        size_t l = leb128<size_t>(p);
        if (len)
            *len = l;
        return p;
    }

    byte_p bytes(size_t *len = nullptr) const
    // ------------------------------------------------------------------------
    //   Return the bytes and their number
    // ------------------------------------------------------------------------
    {
        byte_p p = payload();
        size_t o = leb128<size_t>(p);
        p += o;
        size_t l = leb128<size_t>(p);
        if (len)
            *len = l;
        return p;
    }

public:
    OBJECT_DECL(data);
    PARSE_DECL(data);
    SIZE_DECL(data);
    RENDER_DECL(data);
};


COMMAND_DECLARE(Assemble, 1);

#endif // CODE_H
