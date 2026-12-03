/* softfp_386.S: the double operations that matter for speed, in 386 assembly: add, subtract,
 * multiply, divide, the comparisons, double <-> int.  (softfp.c has everything in C; built with
 * -DSOFTFP_ASM it leaves these to this file.)
 *
 * Results are the correctly rounded IEEE-754 ones (round to nearest even), bit for bit what an
 * x86-64 PC computes with SSE2; tests/nofpu/sfhash.c checks that against the hardware.
 *
 * Each routine does the ordinary case itself (two normal numbers, a result in the normal range)
 * and leaves everything else (subnormal numbers, infinities, NaNs, results that leave the normal
 * range, a few rare cases marked below) to the C version, which it jumps to with the arguments
 * untouched (__sfc_adddf3, __sfc_muldf3, __sfc_divdf3).
 *
 * Calling convention: cdecl, a double is two words on the stack (low word first) and is
 * returned in edx:eax (-mno-fp-ret-in-387).
 *
 * Written for this project; no third-party code. */

#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define SYM(x) CAT(__USER_LABEL_PREFIX__, x)
#define ENTRY(x) .globl SYM(x); .p2align 4; SYM(x):

#define PUSH4 pushl %ebx; pushl %esi; pushl %edi; pushl %ebp
#define POP4  popl %ebp; popl %edi; popl %esi; popl %ebx

        .text

/* ---------------------------------------------------------------------------------- add, sub
 * after PUSH4: a = 24:20(%esp), b = 32:28(%esp)
 * esi:eax = a, edi:ebx = b, ecx = a's exponent field, ebp = b's */
ENTRY(__subdf3)
        xorl    $0x80000000, 16(%esp)           /* a - b = a + (-b) */
        .globl  SYM(__adddf3)
SYM(__adddf3):
        PUSH4
        movl    24(%esp), %esi
        movl    32(%esp), %edi
        movl    20(%esp), %eax
        movl    28(%esp), %ebx
        movl    %esi, %ecx
        shrl    $20, %ecx
        andl    $0x7FF, %ecx
        movl    %edi, %ebp
        shrl    $20, %ebp
        andl    $0x7FF, %ebp
        leal    -1(%ecx), %edx
        cmpl    $0x7FE, %edx
        jae     .Ladd_special                   /* a: zero, subnormal, infinite or NaN */
        leal    -1(%ebp), %edx
        cmpl    $0x7FE, %edx
        jae     .Ladd_special
        movl    %esi, %edx
        xorl    %edi, %edx
        js      .Lsub                           /* signs differ: the magnitudes subtract */

        /* ---- same sign: add the magnitudes */
        andl    $0x000FFFFF, %esi
        orl     $0x00100000, %esi
        andl    $0x000FFFFF, %edi
        orl     $0x00100000, %edi
        subl    %ebp, %ecx                      /* exponent difference */
        jae     1f
        xchgl   %esi, %edi                      /* the larger exponent first */
        xchgl   %eax, %ebx
        negl    %ecx
        subl    %ecx, %ebp
1:      addl    %ecx, %ebp                      /* the larger exponent */
        cmpl    $32, %ecx
        jae     .Ladd_far
        xorl    %edx, %edx                      /* edi:ebx:edx = the smaller one, moved down */
        shrdl   %cl, %ebx, %edx
        shrdl   %cl, %edi, %ebx
        shrl    %cl, %edi
.Ladd_sum:
        addl    %ebx, %eax
        adcl    %edi, %esi
        testl   $0x00200000, %esi
        jz      3f
        shrl    $1, %esi                        /* 54 bits: one down */
        rcrl    $1, %eax
        rcrl    $1, %edx
        jnc     2f
        orl     $1, %edx                        /* a bit fell off the end: remember it */
2:      incl    %ebp
        cmpl    $0x7FF, %ebp
        je      .Ladd_inf
3:      decl    %ebp                            /* the leading 1 of the mantissa adds 1 to the field */
        shll    $20, %ebp
        addl    %ebp, %esi
        cmpl    $0x80000000, %edx               /* round to nearest, ties to even */
        jb      .Ladd_done
        ja      4f
        testb   $1, %al
        jz      .Ladd_done
4:      addl    $1, %eax
        adcl    $0, %esi                        /* a carry out of the mantissa is right: next exponent */
.Ladd_done:
        movl    24(%esp), %edx
        andl    $0x80000000, %edx
        orl     %esi, %edx
        POP4
        ret

.Ladd_far:                                      /* exponents 32 or more apart */
        cmpl    $54, %ecx
        ja      .Ladd_tiny
        movl    %ebx, %edx                      /* 32 down ... */
        movl    %edi, %ebx
        subl    $32, %ecx
        jz      6f
        movl    %edx, %edi                      /* ... and the rest, with what falls off */
        shrdl   %cl, %ebx, %edx
        shrl    %cl, %ebx
        negl    %ecx
        shll    %cl, %edi
        jz      6f
        orl     $1, %edx
6:      xorl    %edi, %edi
        jmp     .Ladd_sum
.Ladd_tiny:                                     /* too small to do more than make the result inexact */
        xorl    %ebx, %ebx
        xorl    %edi, %edi
        movl    $1, %edx
        jmp     .Ladd_sum
.Ladd_inf:
        movl    24(%esp), %edx
        andl    $0x80000000, %edx
        orl     $0x7FF00000, %edx
        xorl    %eax, %eax
        POP4
        ret

.Ladd_special:
        cmpl    $0x7FF, %ecx
        je      .Ladd_c
        cmpl    $0x7FF, %ebp
        je      .Ladd_c
        testl   %ebp, %ebp
        jnz     1f
        movl    %edi, %edx                      /* b is zero or subnormal */
        addl    %edx, %edx
        orl     %ebx, %edx
        jnz     .Ladd_c
        testl   %ecx, %ecx
        jz      .Ladd_c
        movl    %esi, %edx                      /* normal a, b = 0: a */
        POP4
        ret
1:      movl    %esi, %edx                      /* a is zero or subnormal, b normal */
        addl    %edx, %edx
        orl     %eax, %edx
        jnz     .Ladd_c
        movl    %ebx, %eax                      /* a = 0: b */
        movl    %edi, %edx
        POP4
        ret
.Ladd_c:
        POP4
        jmp     SYM(__sfc_adddf3)

        /* ---- signs differ: larger magnitude minus smaller */
.Lsub:
        pushl   %esi                            /* the sign of the result (turned over if they swap) */
        andl    $0x000FFFFF, %esi
        orl     $0x00100000, %esi
        andl    $0x000FFFFF, %edi
        orl     $0x00100000, %edi
        cmpl    %ebp, %ecx
        ja      .Lsub_ab
        jb      .Lsub_ba
        cmpl    %edi, %esi
        ja      .Lsub_ab
        jb      .Lsub_ba
        cmpl    %ebx, %eax
        ja      .Lsub_ab
        jb      .Lsub_ba
        xorl    %eax, %eax                      /* equal: +0 */
        xorl    %edx, %edx
        addl    $4, %esp
        POP4
        ret
.Lsub_ba:
        xchgl   %esi, %edi
        xchgl   %eax, %ebx
        xchgl   %ecx, %ebp
        xorb    $0x80, 3(%esp)
.Lsub_ab:
        subl    %ebp, %ecx
        addl    %ecx, %ebp                      /* the larger exponent */
        cmpl    $32, %ecx
        jae     .Lsub_far
        xorl    %edx, %edx
        shrdl   %cl, %ebx, %edx
        shrdl   %cl, %edi, %ebx
        shrl    %cl, %edi
.Lsub_diff:
        negl    %edx                            /* esi:eax:0 - edi:ebx:edx */
        sbbl    %ebx, %eax
        sbbl    %edi, %esi
        testl   $0x00100000, %esi
        jnz     .Lsub_pack
        cmpl    $1, %ebp                        /* the leading bit is gone: move up */
        je      .Lsub_c                         /* (a subnormal result: C) */
        addl    %edx, %edx
        adcl    %eax, %eax
        adcl    %esi, %esi
        decl    %ebp
        testl   $0x00100000, %esi
        jnz     .Lsub_pack
        testl   %esi, %esi                      /* more than one position: only when the exponents */
        jz      .Lsub_c                         /* were 0 or 1 apart, and then the result is exact */
        bsrl    %esi, %ecx
        negl    %ecx
        addl    $20, %ecx
        subl    %ecx, %ebp
        jle     .Lsub_c
        shldl   %cl, %eax, %esi
        shll    %cl, %eax
.Lsub_pack:
        decl    %ebp
        shll    $20, %ebp
        addl    %ebp, %esi
        cmpl    $0x80000000, %edx
        jb      .Lsub_done
        ja      1f
        testb   $1, %al
        jz      .Lsub_done
1:      addl    $1, %eax
        adcl    $0, %esi
.Lsub_done:
        popl    %edx
        andl    $0x80000000, %edx
        orl     %esi, %edx
        POP4
        ret
.Lsub_far:
        cmpl    $54, %ecx
        ja      .Lsub_tiny
        movl    %ebx, %edx
        movl    %edi, %ebx
        subl    $32, %ecx
        jz      2f
        movl    %edx, %edi
        shrdl   %cl, %ebx, %edx
        shrl    %cl, %ebx
        negl    %ecx
        shll    %cl, %edi
        jz      2f
        orl     $1, %edx
2:      xorl    %edi, %edi
        jmp     .Lsub_diff
.Lsub_tiny:
        xorl    %ebx, %ebx
        xorl    %edi, %edi
        movl    $1, %edx
        jmp     .Lsub_diff
.Lsub_c:
        addl    $4, %esp
        POP4
        jmp     SYM(__sfc_adddf3)

/* ---------------------------------------------------------------------------------- multiply */
ENTRY(__muldf3)
        PUSH4
        movl    24(%esp), %esi
        movl    32(%esp), %edi
        movl    %esi, %ecx
        shrl    $20, %ecx
        andl    $0x7FF, %ecx
        movl    %edi, %ebp
        shrl    $20, %ebp
        andl    $0x7FF, %ebp
        leal    -1(%ecx), %edx
        cmpl    $0x7FE, %edx
        jae     .Lmul_special
        leal    -1(%ebp), %edx
        cmpl    $0x7FE, %edx
        jae     .Lmul_special
        addl    %ecx, %ebp
        leal    -1024(%ebp), %edx               /* the result's exponent field is this + 1 or + 2 */
        cmpl    $2044, %edx
        ja      .Lmul_c                         /* may leave the normal range */
        movl    %esi, %ecx
        xorl    %edi, %ecx
        shrl    $31, %ecx
        shll    $11, %ecx
        leal    1(%edx,%ecx), %ebp              /* sign (bit 11) and the field less 1, for a product of 2 or more */
        andl    $0x000FFFFF, %esi
        orl     $0x00100000, %esi
        andl    $0x000FFFFF, %edi
        orl     $0x00100000, %edi
        movl    20(%esp), %eax
        movl    28(%esp), %ebx
        movl    %eax, %ecx
        orl     %ebx, %ecx
        jz      .Lmul_short
        shldl   $11, %eax, %esi                 /* both mantissas to the top of 64 bits */
        shll    $11, %eax
        shldl   $11, %ebx, %edi
        shll    $11, %ebx
        movl    %ebp, 24(%esp)
        movl    %eax, 20(%esp)
        mull    %ebx                            /* a.lo * b.lo */
        movl    %eax, %ebp                      /* word 0 (only: is it zero) */
        movl    %edx, %ecx                      /* word 1 */
        movl    %esi, %eax
        mull    %ebx                            /* a.hi * b.lo */
        addl    %eax, %ecx
        adcl    $0, %edx
        movl    %edx, %ebx                      /* word 2 */
        movl    20(%esp), %eax
        mull    %edi                            /* a.lo * b.hi */
        addl    %eax, %ecx
        adcl    %edx, %ebx
        movl    %esi, %eax
        sbbl    %esi, %esi                      /* 0 or -1: the carry into word 3 */
        mull    %edi                            /* a.hi * b.hi */
        addl    %ebx, %eax
        adcl    $0, %edx
        subl    %esi, %edx                      /* edx:eax = words 3:2 */
        orl     %ebp, %ecx
        jz      1f
        orl     $1, %eax                        /* something below: sticky */
1:      movl    24(%esp), %ebp
        testl   %edx, %edx
        js      2f
        addl    %eax, %eax                      /* product below 2: one up */
        adcl    %edx, %edx
        decl    %ebp
2:      movl    %eax, %ecx
        andl    $0x7FF, %ecx                    /* the bits below the 53 */
        shrdl   $11, %edx, %eax
        shrl    $11, %edx
        shll    $20, %ebp
        addl    %ebp, %edx
        cmpl    $0x400, %ecx
        jb      .Lmul_done
        ja      3f
        testb   $1, %al
        jz      .Lmul_done
3:      addl    $1, %eax
        adcl    $0, %edx
.Lmul_done:
        POP4
        ret
.Lmul_short:                                    /* both low words 0 (whole numbers, halves, ...): 21 x 21 bits, exact */
        movl    %esi, %eax
        mull    %edi
        shldl   $11, %eax, %edx
        shll    $11, %eax
        testl   $0x00100000, %edx
        jnz     4f
        addl    %eax, %eax
        adcl    %edx, %edx
        decl    %ebp
4:      shll    $20, %ebp
        addl    %ebp, %edx
        POP4
        ret
.Lmul_special:
        cmpl    $0x7FF, %ecx
        je      .Lmul_c
        cmpl    $0x7FF, %ebp
        je      .Lmul_c
        movl    %esi, %edx
        addl    %edx, %edx
        orl     20(%esp), %edx
        jz      5f
        movl    %edi, %edx
        addl    %edx, %edx
        orl     28(%esp), %edx
        jnz     .Lmul_c
5:      movl    %esi, %edx                      /* a zero times a finite number */
        xorl    %edi, %edx
        andl    $0x80000000, %edx
        xorl    %eax, %eax
        POP4
        ret
.Lmul_c:
        POP4
        jmp     SYM(__sfc_muldf3)

/* ---------------------------------------------------------------------------------- divide */
ENTRY(__divdf3)
        PUSH4
        movl    24(%esp), %esi
        movl    32(%esp), %edi
        movl    %esi, %ecx
        shrl    $20, %ecx
        andl    $0x7FF, %ecx
        movl    %edi, %ebp
        shrl    $20, %ebp
        andl    $0x7FF, %ebp
        leal    -1(%ecx), %edx
        cmpl    $0x7FE, %edx
        jae     .Ldiv_special
        leal    -1(%ebp), %edx
        cmpl    $0x7FE, %edx
        jae     .Ldiv_special
        subl    %ebp, %ecx
        leal    1021(%ecx), %edx
        cmpl    $2044, %edx
        ja      .Ldiv_c                         /* may leave the normal range */
        movl    %esi, %edx
        xorl    %edi, %edx
        shrl    $31, %edx
        shll    $11, %edx
        leal    1022(%ecx,%edx), %ebp           /* sign (bit 11) and the field less 1, for a quotient of 1 or more */
        andl    $0x000FFFFF, %esi
        orl     $0x00100000, %esi
        andl    $0x000FFFFF, %edi
        orl     $0x00100000, %edi
        movl    20(%esp), %eax
        movl    28(%esp), %ecx
        cmpl    $0x00100000, %edi
        jne     1f
        testl   %ecx, %ecx
        jz      .Ldiv_pow2
1:      pushl   %ebp
        movl    %edi, %ebx                      /* divisor ebx:ecx, top bit set */
        shldl   $11, %ecx, %ebx
        shll    $11, %ecx
        movl    %esi, %edx                      /* dividend edx:eax, below 2^63 */
        shldl   $10, %eax, %edx
        shll    $10, %eax
        /* two 32-bit quotient words, each: estimate from the top word, correct downwards */
        divl    %ebx
        movl    %eax, %esi
        movl    %edx, %edi
        mull    %ecx
        negl    %eax
        sbbl    %edx, %edi
        movl    %edi, %edx                      /* edx:eax = what is left */
        jnc     3f
2:      decl    %esi
        addl    %ecx, %eax
        adcl    %ebx, %edx
        jnc     2b
3:      movl    %esi, %ebp
        cmpl    %ebx, %edx
        jae     .Ldiv_c2                        /* the estimate would not fit in 32 bits (rare): C */
        divl    %ebx
        movl    %eax, %esi
        movl    %edx, %edi
        mull    %ecx
        negl    %eax
        sbbl    %edx, %edi
        movl    %edi, %edx
        jnc     5f
4:      decl    %esi
        addl    %ecx, %eax
        adcl    %ebx, %edx
        jnc     4b
5:      orl     %edx, %eax
        jz      6f
        orl     $1, %esi                        /* not exact: sticky */
6:      movl    %ebp, %edx
        movl    %esi, %eax
        popl    %ebp
        testl   %edx, %edx
        js      7f
        addl    %eax, %eax                      /* quotient below 1: one up */
        adcl    %edx, %edx
        decl    %ebp
7:      movl    %eax, %ecx
        andl    $0x7FF, %ecx
        shrdl   $11, %edx, %eax
        shrl    $11, %edx
        shll    $20, %ebp
        addl    %ebp, %edx
        cmpl    $0x400, %ecx
        jb      .Ldiv_done
        ja      8f
        testb   $1, %al
        jz      .Ldiv_done
8:      addl    $1, %eax
        adcl    $0, %edx
.Ldiv_done:
        POP4
        ret
.Ldiv_pow2:                                     /* by a power of two: only the exponent changes */
        shll    $20, %ebp
        leal    (%ebp,%esi), %edx
        POP4
        ret
.Ldiv_special:
        cmpl    $0x7FF, %ecx
        je      .Ldiv_c
        cmpl    $0x7FF, %ebp
        je      .Ldiv_c
        testl   %ecx, %ecx
        jnz     .Ldiv_c
        movl    %esi, %edx
        addl    %edx, %edx
        orl     20(%esp), %edx
        jnz     .Ldiv_c
        testl   %ebp, %ebp
        jz      .Ldiv_c
        movl    %esi, %edx                      /* zero by a normal number */
        xorl    %edi, %edx
        andl    $0x80000000, %edx
        xorl    %eax, %eax
        POP4
        ret
.Ldiv_c2:
        addl    $4, %esp
.Ldiv_c:
        POP4
        jmp     SYM(__sfc_divdf3)

/* ---------------------------------------------------------------------------------- compare
 * -1, 0, 1 for a < b, a == b, a > b; with a NaN: 1 from __ledf2 & co., -1 from __gedf2 & co. */
#define COMPARE(tag, unord) \
        movl    8(%esp), %eax;                  /* a.hi */ \
        movl    16(%esp), %edx;                 /* b.hi */ \
        leal    (%eax,%eax), %ecx; \
        cmpl    $0xFFE00000, %ecx; \
        jae     .Lcmp_inf_##tag; \
        leal    (%edx,%edx), %ecx; \
        cmpl    $0xFFE00000, %ecx; \
        jae     .Lcmp_inf_##tag; \
.Lcmp_go_##tag: \
        movl    %eax, %ecx; \
        xorl    %edx, %ecx; \
        js      .Lcmp_signs_##tag; \
        cmpl    %edx, %eax; \
        jne     1f; \
        movl    4(%esp), %ecx; \
        cmpl    12(%esp), %ecx; \
        jne     1f; \
        xorl    %eax, %eax; \
        ret; \
1:      sbbl    %ecx, %ecx;                     /* -1 if the bits of a are below b's */ \
        orl     $1, %ecx; \
        testl   %eax, %eax; \
        jns     2f; \
        negl    %ecx;                           /* negative numbers: the other way round */ \
2:      movl    %ecx, %eax; \
        ret; \
.Lcmp_signs_##tag:                              /* different signs: equal only as +0 and -0 */ \
        movl    %eax, %ecx; \
        orl     %edx, %ecx; \
        addl    %ecx, %ecx; \
        orl     4(%esp), %ecx; \
        orl     12(%esp), %ecx; \
        jz      3f; \
        sarl    $31, %eax; \
        orl     $1, %eax; \
        ret; \
3:      xorl    %eax, %eax; \
        ret; \
.Lcmp_inf_##tag:                                /* an infinity or a NaN among them */ \
        movl    %eax, %ecx; \
        andl    $0x7FFFFFFF, %ecx; \
        cmpl    $0x7FF00000, %ecx; \
        ja      5f; \
        jb      4f; \
        cmpl    $0, 4(%esp); \
        jne     5f; \
4:      movl    %edx, %ecx; \
        andl    $0x7FFFFFFF, %ecx; \
        cmpl    $0x7FF00000, %ecx; \
        ja      5f; \
        jb      .Lcmp_go_##tag; \
        cmpl    $0, 12(%esp); \
        je      .Lcmp_go_##tag; \
5:      movl    unord, %eax; \
        ret

        .globl  SYM(__eqdf2)
        .globl  SYM(__nedf2)
        .globl  SYM(__ltdf2)
ENTRY(__ledf2)
SYM(__eqdf2):
SYM(__nedf2):
SYM(__ltdf2):
        COMPARE(le, $1)

        .globl  SYM(__gtdf2)
ENTRY(__gedf2)
SYM(__gtdf2):
        COMPARE(ge, $-1)

ENTRY(__unorddf2)
        movl    8(%esp), %eax
        andl    $0x7FFFFFFF, %eax
        cmpl    $0x7FF00000, %eax
        ja      2f
        jb      1f
        cmpl    $0, 4(%esp)
        jne     2f
1:      movl    16(%esp), %eax
        andl    $0x7FFFFFFF, %eax
        cmpl    $0x7FF00000, %eax
        ja      2f
        jb      3f
        cmpl    $0, 12(%esp)
        jne     2f
3:      xorl    %eax, %eax
        ret
2:      movl    $1, %eax
        ret

/* ---------------------------------------------------------------------------------- double -> int
 * truncation; 0x80000000 when it does not fit (what cvttsd2si and fistp give) */
ENTRY(__fixdfsi)
        movl    8(%esp), %eax
        movl    %eax, %ecx
        shrl    $20, %ecx
        andl    $0x7FF, %ecx
        subl    $1023, %ecx
        jl      .Lfix_zero
        cmpl    $30, %ecx
        ja      .Lfix_big
        andl    $0x000FFFFF, %eax
        orl     $0x00100000, %eax
        cmpl    $20, %ecx
        ja      1f
        negl    %ecx                            /* below 2^21: all in the high word */
        addl    $20, %ecx
        shrl    %cl, %eax
        cmpl    $0, 8(%esp)
        jge     2f
        negl    %eax
2:      ret
1:      movl    4(%esp), %edx
        subl    $20, %ecx
        shldl   %cl, %edx, %eax
        cmpl    $0, 8(%esp)
        jge     3f
        negl    %eax
3:      ret
.Lfix_zero:
        xorl    %eax, %eax
        ret
.Lfix_big:
        movl    $0x80000000, %eax
        ret

/* ---------------------------------------------------------------------------------- int -> double */
ENTRY(__floatsidf)
        movl    4(%esp), %eax
        movl    %eax, %edx
        sarl    $31, %edx
        xorl    %edx, %eax
        subl    %edx, %eax                      /* the magnitude */
        andl    $0x80000000, %edx               /* the sign */
        jmp     .Lflt
ENTRY(__floatunsidf)
        movl    4(%esp), %eax
        xorl    %edx, %edx
.Lflt:
        /* position of the leading bit: from a table for small numbers (bsr takes long on a 386
         * when it has many zero bits to pass) */
        cmpl    $0xFF, %eax
        ja      1f
        testl   %eax, %eax
        jz      .Lflt_zero
        movzbl  SYM(__sf_log2tab)(%eax), %ecx
        jmp     3f
1:      cmpl    $0xFFFF, %eax
        ja      2f
        movzbl  %ah, %ecx
        movzbl  SYM(__sf_log2tab)(%ecx), %ecx
        addl    $8, %ecx
        jmp     3f
2:      bsrl    %eax, %ecx
        cmpl    $20, %ecx
        ja      .Lflt_big
3:      negl    %ecx                            /* below 2^21: the high word only */
        addl    $20, %ecx
        shll    %cl, %eax
        negl    %ecx
        addl    $1042, %ecx                     /* exponent field less 1: the leading 1 adds it */
        shll    $20, %ecx
        addl    %ecx, %eax
        orl     %eax, %edx
        xorl    %eax, %eax
        ret
.Lflt_big:
        pushl   %ebx
        movl    %eax, %ebx
        subl    $20, %ecx
        shrl    %cl, %eax
        negl    %ecx
        shll    %cl, %ebx
        negl    %ecx
        addl    $1042, %ecx
        shll    $20, %ecx
        addl    %ecx, %eax
        orl     %eax, %edx
        movl    %ebx, %eax
        popl    %ebx
        ret
.Lflt_zero:
        xorl    %edx, %edx
        ret

        .data
SYM(__sf_log2tab):                              /* position of the leading bit of 1..255 */
        .byte   0, 0, 1, 1, 2, 2, 2, 2
        .fill   8, 1, 3
        .fill   16, 1, 4
        .fill   32, 1, 5
        .fill   64, 1, 6
        .fill   128, 1, 7
