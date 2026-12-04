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
//     - LEB128 length in bytes
//     - Raw Thumb machine code, with the entry point at offset 0
//
//   Calling convention (AAPCS):
//     - r0 and r9 point to the native API table (see assembler.h)
//     - Return 0 in r0 for success, non-zero for an error
//     - r4-r11 and s16-s31 must be preserved, as usual for AAPCS

#include "command.h"
#include "object.h"
#include "runtime.h"


GCP(code);

struct code : object
// ----------------------------------------------------------------------------
//   A native code object
// ----------------------------------------------------------------------------
{
    code(id type, gcbytes bytes, size_t len): object(type)
    {
        byte_p s = bytes;
        byte  *p = (byte *) payload();
        p = leb128(p, len);
        while (len--)
            *p++ = *s++;
    }

    code(id type, size_t len): object(type)
    {
        byte *p = (byte *) payload();
        p = leb128(p, len);
        while (len--)
            *p++ = 0;
    }

    static size_t required_memory(id i, gcbytes UNUSED bytes, size_t len)
    {
        return leb128size(i) + leb128size(len) + len;
    }

    static size_t required_memory(id i, size_t len)
    {
        return leb128size(i) + leb128size(len) + len;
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
            *len = l;
        return p;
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


COMMAND_DECLARE(Assemble, 1);

#endif // CODE_H
