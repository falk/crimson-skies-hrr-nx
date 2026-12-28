// The AArch64 outline-atomics helpers the compiler calls (libgcc / compiler-rt names), for a link without compiler-rt.
// Load-exclusive / store-exclusive loops, so they run on every ARMv8.0 core. Only w16, w17 and the flags are clobbered.
.text

.macro func name
.global \name
.hidden \name
.type \name, %function
.p2align 2
\name:
.endm

// w0 = expected, w1 = desired, x2 = address; returns the old value in w0
func __aarch64_cas1_acq_rel
    uxtb w16, w0
1:  ldaxrb w0, [x2]
    cmp w0, w16
    b.ne 2f
    stlxrb w17, w1, [x2]
    cbnz w17, 1b
2:  ret

func __aarch64_cas4_acq_rel
    mov w16, w0
1:  ldaxr w0, [x2]
    cmp w0, w16
    b.ne 2f
    stlxr w17, w1, [x2]
    cbnz w17, 1b
2:  ret

// w0 = new value, x1 = address; returns the old value in w0
func __aarch64_swp1_acq_rel
    mov w16, w0
1:  ldaxrb w0, [x1]
    stlxrb w17, w16, [x1]
    cbnz w17, 1b
    ret

func __aarch64_swp4_acq_rel
    mov w16, w0
1:  ldaxr w0, [x1]
    stlxr w17, w16, [x1]
    cbnz w17, 1b
    ret

.section .note.GNU-stack, "", %progbits
