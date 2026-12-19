# Native code

Like the HP48 and HP49 before it, DB48X lets you write programs in the
machine language of the calculator. The SwissMicros calculators use an ARM
Cortex-M processor, so the built-in assembler accepts ARM Thumb-2 assembly
language, including single-precision floating-point instructions.

Machine code is stored in `Code` objects. Running a `Code` object, with `EVAL`
or by calling the variable that holds it, executes it at full processor speed. This is powerful, but there is no safety net: a bug in
machine code can freeze or reset the calculator, and an infinite loop can only
be interrupted if the code checks for it. Save your work before experimenting.

Native code is meant to run on the calculator itself. In most simulators,
`Code` objects can be assembled, stored and edited, but evaluating them reports
an error. On Linux, a simulator built with the Unicorn CPU emulator installed
runs them in an emulated DM42n, which is useful for testing. Its screen and
keyboard are emulated separately from the simulator's window, so a program's
drawing isn't shown there.

## Assemble

Assemble the source text in level 1 into a `Code` object. The source uses the
same unified syntax as the GNU assembler. Instructions can be on separate
lines, or separated with `;`. Comments begin with `@` or `//`.

`"Source"` ▶ `Code`

For example, the following function returns immediately with a success code:

```rpl
"movs r0, #0 ; bx lr" ASM →Text
@ Expecting "Code 00207047"
```

The `Code` object is shown on the stack with its size. When edited or converted
to text, it is written as `Code` followed by the bytes in hexadecimal, which can
be typed back in.

Like a program, a `Code` object typed on the command line, or found inside a
program or a state file, is placed on the stack rather than run. This is how a
state file can define a native program by storing it in a variable:

```rpl
Code 2A207047 'Answer' STO
'Answer' RCL
@ Expecting Code (4 bytes)
```

Labels make loops and branches easy to write. This countdown loop is three
instructions on separate lines:

```rpl
"loop: subs r0, #1
bne loop
bx lr" ASM →Text
@ Expecting "Code 0138FDD17047"
```

Errors are reported with the line number in the source, for example
`Line 2: Undefined symbol loop`.

### Supported instructions

The assembler supports the Cortex-M4 instruction set used by most programs,
including the DSP extension:

* Data processing: `MOV`, `MVN`, `ADD`, `ADC`, `SUB`, `SBC`, `RSB`, `NEG`,
  `AND`, `ORR`, `ORN`, `EOR`, `BIC`, `CMP`, `CMN`, `TST`, `TEQ`, `MOVW`, `MOVT`,
  `ADDW`, `SUBW`, `ADR`, with shifted register operands.
* Shifts and bit manipulation: `LSL`, `LSR`, `ASR`, `ROR`, `RRX`, `CLZ`, `RBIT`,
  `REV`, `REV16`, `REVSH`, `SXTB`, `SXTH`, `UXTB`, `UXTH`, `UBFX`, `SBFX`,
  `BFI`, `BFC`.
* Multiplication and division: `MUL`, `MLA`, `MLS`, `UMULL`, `SMULL`, `UMLAL`,
  `SMLAL`, `UDIV`, `SDIV`.
* Memory: `LDR`, `LDRB`, `LDRH`, `LDRSB`, `LDRSH`, `STR`, `STRB`, `STRH`,
  `LDRD`, `STRD`, `LDM`, `STM`, `LDMDB`, `STMDB`, `PUSH`, `POP`, with offset,
  pre-indexed, post-indexed and register-offset addressing.
* Branches: `B`, `BL`, `BX`, `BLX`, `CBZ`, `CBNZ`, conditional branches, and
  `IT` blocks for other conditional instructions.
* Floating-point: `VADD`, `VSUB`, `VMUL`, `VNMUL`, `VDIV`, `VMLA`, `VMLS`,
  `VFMA`, `VFMS`, `VABS`, `VNEG`, `VSQRT`, `VMOV`, `VCMP`, `VCMPE`, `VCVT`,
  `VLDR`, `VSTR`, `VPUSH`, `VPOP`, `VMRS`, `VMSR`, all in single precision.
* DSP extension:
  * SIMD add and subtract on four bytes or two halfwords: `ADD16`, `SUB16`,
    `ASX`, `SAX`, `ADD8`, `SUB8`, each with the prefix `S` (signed), `Q`
    (signed saturating), `SH` (signed halving), `U` (unsigned), `UQ` (unsigned
    saturating) or `UH` (unsigned halving), for example `SADD16` or `UQSUB8`.
  * Saturation: `QADD`, `QSUB`, `QDADD`, `QDSUB`, `SSAT`, `USAT`, `SSAT16`,
    `USAT16`.
  * Halfword multiplies: `SMULBB`, `SMULBT`, `SMULTB`, `SMULTT`, `SMULWB`,
    `SMULWT`, `SMLABB`, `SMLABT`, `SMLATB`, `SMLATT`, `SMLAWB`, `SMLAWT`,
    `SMLALBB`, `SMLALBT`, `SMLALTB`, `SMLALTT`.
  * Dual multiplies, two products in one instruction: `SMUAD`, `SMUSD`,
    `SMLAD`, `SMLSD`, `SMLALD`, `SMLSLD`, each also with an `X` suffix that
    swaps the halfwords of the second operand.
  * Most significant word multiplies: `SMMUL`, `SMMLA`, `SMMLS`, also with an
    `R` suffix for rounding. `UMAAL`.
  * Bytes: `USAD8`, `USADA8`, `SEL`, `SXTB16`, `UXTB16`, and extend-and-add
    `SXTAB`, `SXTAH`, `SXTAB16`, `UXTAB`, `UXTAH`, `UXTAB16` (with an optional
    `ROR`).
  * Packing: `PKHBT` (with an optional `LSL`), `PKHTB` (with an optional
    `ASR`).
* Miscellaneous: `NOP`, `BKPT`, `SVC`, `UDF`.

The assembler picks the shortest encoding for each instruction. A `.W` or `.N`
suffix forces a 32-bit or 16-bit encoding. As in the GNU assembler, 16-bit
arithmetic instructions update the flags only outside of `IT` blocks, so `ADDS`
can be shorter than `ADD`.

### Directives and expressions

* `label:` defines a label. Labels are offsets from the start of the code.
* `name = value`, `.equ name, value` and `.set name, value` define symbols.
* `.word`, `.hword`, `.byte` emit integer data, `.float` emits single-precision
  numbers, `.ascii` and `.asciz` emit text.
* `.align n` aligns to 2ⁿ bytes, `.balign n` to n bytes. `.space n` reserves
  n bytes.
* `LDR Rd, =value` loads any 32-bit constant, using a literal pool placed at
  the end of the code, or at the next `.ltorg`.

Expressions can use numbers in decimal, hexadecimal (`0x`), binary (`0b`) or
octal (`0o`), characters such as `'A'`, symbols, `.` for the current address,
and the C operators `+ - * / % << >> & | ^ ~`.

Other common GNU directives, such as `.syntax`, `.thumb` or `.global`, are
accepted and ignored, so that existing source code can be pasted as is.

Code must be position-independent, since it does not run at a fixed address:
use `ADR`, branches and PC-relative loads rather than absolute addresses. To
get the address of a function for `BLX`, use `ADR Rd, function+1` to set the
Thumb bit.


### Where code runs

When a `Code` object is evaluated, it is copied into a new temporary object
in RPL memory and runs from there. This leaves the small C heap free for the
stack of the native code, so programs can be as large as RPL memory allows.

That copy moves if RPL memory is reorganized, which would crash the program.
Creating objects does not move it: `PushInteger`, `PushText` or `Evaluate`
with source code such as `'X' RCL` are fine. Storing or purging a variable,
for example with `Evaluate` of `'X' STO`, does move it. Do this only as the
very last action of the program, by jumping to `Evaluate` with the original
return address in `lr` instead of calling it, so that it returns directly to
DB48X. A garbage collection while the code runs can also move it, but this
only happens if RPL memory runs out.


### Calling convention

Code follows the standard ARM procedure call standard (AAPCS). It is called
with a pointer to the RPL interface table in `r0`, and the same pointer in
`r9`. It returns `0` in `r0` to indicate success, or a non-zero value to
indicate an error. Registers `r4` to `r11` and `s16` to `s31` must be
preserved, typically with `PUSH` and `POP`.

The interface table gives access to the RPL stack. Each function takes integer
or pointer arguments in `r0` and `r1`, and returns `0` in `r0` on success, or
`1` with the RPL error already set. Like any function call, it may modify
`r0` to `r3`, `r12`, `lr` and `s0` to `s15`.

* `Depth()` returns the stack depth.
* `PushInteger(value)` and `PushUnsigned(value)` push an integer.
* `PopInteger(int32_t *ptr)` pops a number and stores it as an integer.
* `PushReal(const double *ptr)` and `PopReal(double *ptr)` exchange
  double-precision values.
* `PushFloat(const float *ptr)` and `PopFloat(float *ptr)` exchange
  single-precision values.
* `PushText(const char *text, size_t length)` pushes a text.
* `PopText(char *buffer, size_t *length)` pops a text into a buffer of the given
  length, and stores the full length of the text in `*length`.
* `Evaluate(const char *source, size_t length)` evaluates RPL source code, for
  example `"DUP *"`.
* `Error(const char *message)` sets an error message.
* `Interrupted()` returns `1` and sets an error if the user pressed `EXIT`.
  Long loops should call it regularly.

The pseudo-instruction `rpl Name` calls `Name` through `r9`. The names are also
predefined symbols holding the offset of each entry in the table, so
`ldr r3, [r0, #PushInteger]` followed by `blx r3` is equivalent.

For example, the following code computes the factorial of the integer in
level 1:

```
        push    {r4, lr}
        sub     sp, #8
        mov     r0, sp
        rpl     PopInteger      @ Read argument
        cbnz    r0, done        @ Return the error if there was one
        ldr     r1, [sp]
        movs    r0, #1
loop:   cmp     r1, #1
        ble     result
        muls    r0, r1, r0
        subs    r1, #1
        b       loop
result: rpl     PushInteger     @ Push result, returns status
done:   add     sp, #8
        pop     {r4, pc}
```

This example computes the square root of level 1 with the floating-point unit:

```
        push    {r4, lr}
        sub     sp, #8
        mov     r0, sp
        rpl     PopFloat
        cbnz    r0, out
        vldr    s0, [sp]
        vsqrt.f32 s0, s0
        vstr    s0, [sp]
        mov     r0, sp
        rpl     PushFloat
out:    add     sp, #8
        pop     {r4, pc}
```
