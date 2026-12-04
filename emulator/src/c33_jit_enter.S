#if defined(__APPLE__) && defined(__aarch64__)
.text
.p2align 2
.globl _c33_arm64_enter
_c33_arm64_enter:
    stp x19, x20, [sp, #-96]!
    stp x21, x22, [sp, #16]
    stp x23, x24, [sp, #32]
    stp x25, x26, [sp, #48]
    stp x27, x28, [sp, #64]
    str x30, [sp, #80]

    mov x15, x5
    mov w16, w6
    mov x17, x7
    ldp w19, w20, [x0, #0]
    ldp w21, w22, [x0, #8]
    ldp w23, w24, [x0, #16]
    ldp w25, w26, [x0, #24]
    ldp w27, w28, [x0, #32]
    ldp w5, w6, [x0, #40]
    ldp w7, w8, [x0, #48]
    ldp w9, w10, [x0, #56]

    // Keep C33 NZVC in the host NZCV bit positions across chained blocks.
    ldr w11, [x0, #64]
    ubfx w12, w11, #2, #1
    ubfx w13, w11, #3, #1
    rbit w11, w11
    bfi w11, w12, #28, #1
    bfi w11, w13, #29, #1
    and w11, w11, #0xf0000000
    adr x30, Ljit_finish
    br x15

Ljit_finish:
    stp w19, w20, [x0, #0]
    stp w21, w22, [x0, #8]
    stp w23, w24, [x0, #16]
    stp w25, w26, [x0, #24]
    stp w27, w28, [x0, #32]
    stp w5, w6, [x0, #40]
    stp w7, w8, [x0, #48]
    stp w9, w10, [x0, #56]
    str w15, [x0, #128]
    ubfx w12, w11, #28, #1
    ubfx w13, w11, #29, #1
    rbit w11, w11
    bfi w11, w12, #2, #1
    bfi w11, w13, #3, #1
    ldr w14, [x0, #64]
    bfi w14, w11, #0, #4
    str w14, [x0, #64]

    orr x0, x3, x16, lsl #32
    ldr x30, [sp, #80]
    ldp x27, x28, [sp, #64]
    ldp x25, x26, [sp, #48]
    ldp x23, x24, [sp, #32]
    ldp x21, x22, [sp, #16]
    ldp x19, x20, [sp], #96
    ret
#elif defined(__ELF__)
.section .note.GNU-stack,"",%progbits
#endif
