/* ===========================================================================
 * rerate_dot.S -- the frames rerate.c makes, one after another.
 *
 * A frame out is 16 frames in, each times its weight, added up; each
 * frame holds both sides (rerate.c), so 16 multiplications a frame,
 * 44,192 frames a second.  The Pentium's FPU starts one operation a
 * cycle, but a product takes three cycles to be ready, and the compiler
 * adds each one straight after making it, so it waits on it.  Here each
 * product is added a turn later, while the next is being made.  The
 * weights (rerate.c) are 16-bit whole numbers but for the middle two,
 * floats: a place's in 36 bytes, not 64, so half the reads from memory,
 * each 66 cycles.  A 16-bit one loads in a cycle and is ready three
 * later, and the swap after it is not free, so a frame in takes four
 * cycles (load, swap, add the last product, multiply), nothing waiting;
 * a float one three.
 *
 * Then the two sides apart: the left's sum is the whole sum over 2^34,
 * rounded (adding 1.5 x 2^63 and taking it away again rounds, with the
 * FPU at 64 bits, as rerate_run sets it); the whole sum less the left's
 * times 2^34 is the right's.  Each over K (rerate.c) is its level,
 * rounded to the nearest whole and kept in 16 bits.
 *
 * In stereo the taking apart of one frame's sum is a chain of nine
 * operations, each waiting on the last, and the two FISTs take six cycles
 * each with nothing beside them; so rr_loop2 takes a frame's sum apart
 * while it makes the next one's, the chain's steps put into the sum's
 * spare turns, and rounds to whole numbers by adding 1.5 x 2^63 (the
 * whole number is then the low 32 bits of the 80-bit result, stored in 3
 * cycles): the same rounding as FIST's, the same numbers to the bit.
 *
 * rr_loop2 (stereo) and rr_loop1 (mono) take the state rerate.c keeps:
 * the frames in, the frame and place it is at, where to stop, where the
 * frames out go; they make frames until the frame reached is the stop,
 * leave the frame and place reached in the state, and say how many.
 * Places past 240 read the weights of 481 - place, frames backwards.
 * (481 and 241 are rr_places and rr_half, rerate.c's: 230 and 116 for
 * a card at 24,000.)
 * ===========================================================================
 */
        .code32
        .text

/* the sum, frames from %eax (v0 the first's place in bytes, vs the step to
 * the next), weights from %edx (taps 0-6 at 0, 7 and 8 at 28, 9-15 at 14):
 * left on the FPU's stack */
        .macro SUM v0, vs
        filds   0(%edx)
        fmull   (\v0+0*\vs)(%eax)
        filds   2(%edx)
        fmull   (\v0+1*\vs)(%eax)
        filds   4(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+2*\vs)(%eax)
        filds   6(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+3*\vs)(%eax)
        filds   8(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+4*\vs)(%eax)
        filds   10(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+5*\vs)(%eax)
        filds   12(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+6*\vs)(%eax)
        flds    28(%edx)
        fmull   (\v0+7*\vs)(%eax)
        fxch    %st(1)
        faddp   %st, %st(2)
        flds    32(%edx)
        fmull   (\v0+8*\vs)(%eax)
        fxch    %st(1)
        faddp   %st, %st(2)
        filds   14(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+9*\vs)(%eax)
        filds   16(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+10*\vs)(%eax)
        filds   18(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+11*\vs)(%eax)
        filds   20(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+12*\vs)(%eax)
        filds   22(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+13*\vs)(%eax)
        filds   24(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+14*\vs)(%eax)
        filds   26(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+15*\vs)(%eax)
        faddp   %st, %st(1)
        .endm

/* a level in (%esp)+off: rounded already, kept in 16 bits, in r */
        .macro KEEP off, r
        movl    \off(%esp), \r
        cmpl    $32767, \r
        jle     5f
        movl    $32767, \r
5:      cmpl    $-32768, \r
        jge     6f
        movl    $-32768, \r
6:
        .endm

/* the loop around: name, the frame's bytes out, how one frame's sum is
 * taken apart */
        .macro LOOP name, step, apart
        .globl  \name
\name:
        pushl   %ebp
        pushl   %ebx
        pushl   %esi
        pushl   %edi
        subl    $8, %esp                        /* two levels, as whole numbers */
        movl    28(%esp), %eax                  /* the state                */
        movl    0(%eax), %esi                   /* the frames in            */
        movl    4(%eax), %ebx                   /* the frame reached        */
        movl    8(%eax), %ecx                   /* how far past it          */
        movl    12(%eax), %ebp                  /* where to stop            */
        movl    16(%eax), %edi                  /* where the frames out go  */
        cmpl    %ebp, %ebx
        jge     9f
1:      leal    -56(%esi,%ebx,8), %eax          /* 7 frames back            */
        cmpl    rr_half, %ecx
        jae     2f
        leal    (%ecx,%ecx,8), %edx
        leal    rr_tab(,%edx,4), %edx           /* 36 bytes a place         */
        SUM     0, 8
        jmp     3f
2:      movl    rr_places, %edx
        subl    %ecx, %edx
        leal    (%edx,%edx,8), %edx
        leal    rr_tab(,%edx,4), %edx
        SUM     120, -8
3:      \apart
        addl    $\step, %edi
        testl   %ecx, %ecx
        jz      4f
        decl    %ecx                            /* the next frame in, one place less */
        incl    %ebx
        cmpl    %ebp, %ebx
        jl      1b
        jmp     9f
4:      movl    rr_places, %ecx                 /* once in 481: the same frame */
        decl    %ecx
        cmpl    %ebp, %ebx
        jl      1b
9:      movl    28(%esp), %eax
        movl    %ebx, 4(%eax)
        movl    %ecx, 8(%eax)
        movl    %edi, %edx
        subl    16(%eax), %edx
        movl    %edx, %eax
        shrl    $\step/2, %eax                  /* bytes to frames          */
        addl    $8, %esp
        popl    %edi
        popl    %esi
        popl    %ebx
        popl    %ebp
        ret
        .endm

        .macro APART2
        fld     %st(0)
        fmull   rr_k_down                       /* over 2^34                */
        faddl   rr_k_round
        fsubl   rr_k_round                      /* rounded: the left's      */
        fld     %st(0)
        fmull   rr_k_up                         /* times -2^34              */
        faddp   %st, %st(2)                     /* off the whole: the right's */
        fmull   rr_k_one                        /* over K                   */
        fistpl  0(%esp)
        fmull   rr_k_one
        fistpl  4(%esp)
        KEEP    0, %edx
        KEEP    4, %eax                         /* (%eax is made again at the loop's top) */
        shll    $16, %eax
        movw    %dx, %ax
        movl    %eax, 0(%edi)                   /* both in one write: the cache takes no line */
        .endm                                   /* for a write that misses, so each goes out alone */

        .macro APART1                           /* the right is nothing: the sum is the left's times 2^34 */
        fmull   rr_k_mono
        fistpl  0(%esp)
        KEEP    0, %edx
        movw    %dx, 0(%edi)
        .endm

/* rr_loop2's: a frame's sum (SUM's order) while the last frame's sum P,
 * below it on the FPU's stack, is taken apart (APART2's operations, one
 * step after each frame in's multiply, eleven frames in): its two levels,
 * plus 1.5 x 2^63, stored as 80 bits at 0(%esp) and 16(%esp); the new sum
 * left on the stack. */
        .macro SUMAP v0, vs
        filds   0(%edx)
        fld     %st(1)
        fmull   rr_k_down
        fxch    %st(1)
        fmull   (\v0+0*\vs)(%eax)
        filds   2(%edx)
        fxch    %st(2)
        faddl   rr_k_round
        fxch    %st(2)
        fmull   (\v0+1*\vs)(%eax)
        filds   4(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+2*\vs)(%eax)
        fxch    %st(2)
        fsubl   rr_k_round
        filds   6(%edx)
        fxch    %st(3)
        faddp   %st, %st(2)
        fxch    %st(2)
        fmull   (\v0+3*\vs)(%eax)
        fld     %st(2)
        fmull   rr_k_up
        filds   8(%edx)
        fxch    %st(2)
        faddp   %st, %st(3)
        fxch    %st(1)
        fmull   (\v0+4*\vs)(%eax)
        fxch    %st(1)
        faddp   %st, %st(4)
        filds   10(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+5*\vs)(%eax)
        fxch    %st(2)
        fmull   rr_k_one
        filds   12(%edx)
        fxch    %st(3)
        faddp   %st, %st(2)
        fxch    %st(2)
        fmull   (\v0+6*\vs)(%eax)
        fxch    %st(3)
        fmull   rr_k_one
        flds    28(%edx)
        fmull   (\v0+7*\vs)(%eax)
        fxch    %st(4)
        faddp   %st, %st(2)
        fxch    %st(2)
        faddl   rr_k_round
        flds    32(%edx)
        fmull   (\v0+8*\vs)(%eax)
        fxch    %st(4)
        faddp   %st, %st(2)
        fxch    %st(2)
        faddl   rr_k_round
        filds   14(%edx)
        fxch    %st(4)
        faddp   %st, %st(2)
        fxch    %st(3)
        fmull   (\v0+9*\vs)(%eax)
        fxch    %st(2)
        fstpt   0(%esp)
        filds   16(%edx)
        fxch    %st(2)
        faddp   %st, %st(1)
        fxch    %st(1)
        fmull   (\v0+10*\vs)(%eax)
        fxch    %st(2)
        fstpt   16(%esp)
        filds   18(%edx)
        fxch    %st(2)
        faddp   %st, %st(1)
        fxch    %st(1)
        fmull   (\v0+11*\vs)(%eax)
        filds   20(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+12*\vs)(%eax)
        filds   22(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+13*\vs)(%eax)
        filds   24(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+14*\vs)(%eax)
        filds   26(%edx)
        fxch    %st(1)
        faddp   %st, %st(2)
        fmull   (\v0+15*\vs)(%eax)
        faddp   %st, %st(1)
        .endm

/* a level, the low 32 bits at (%esp)+off: kept in 16 bits, in r */
        .macro KEEP2 off, r
        movl    \off(%esp), \r
        cmpl    $32767, \r
        jle     5f
        movl    $32767, \r
5:      cmpl    $-32768, \r
        jge     6f
        movl    $-32768, \r
6:
        .endm

/* the frame reached (%ebx, place %ecx): %eax its frames, %edx its weights,
 * and S (SUM or SUMAP) for it, forwards or backwards */
        .macro POINT S
        leal    -56(%esi,%ebx,8), %eax          /* 7 frames back            */
        cmpl    rr_half, %ecx
        jae     2f
        leal    (%ecx,%ecx,8), %edx
        leal    rr_tab(,%edx,4), %edx           /* 36 bytes a place         */
        \S      0, 8
        jmp     3f
2:      movl    rr_places, %edx
        subl    %ecx, %edx
        leal    (%edx,%edx,8), %edx
        leal    rr_tab(,%edx,4), %edx
        \S      120, -8
3:
        .endm

/* on to the next frame out: the next frame in, one place less; once in
 * 481 the same frame */
        .macro NEXT
        testl   %ecx, %ecx
        jz      4f
        decl    %ecx
        incl    %ebx
        jmp     7f
4:      movl    rr_places, %ecx
        decl    %ecx
7:
        .endm

        .globl  rr_loop2
rr_loop2:
        pushl   %ebp
        pushl   %ebx
        pushl   %esi
        pushl   %edi
        subl    $32, %esp                       /* two levels, 80 bits each */
        movl    52(%esp), %eax                  /* the state                */
        movl    0(%eax), %esi                   /* the frames in            */
        movl    4(%eax), %ebx                   /* the frame reached        */
        movl    8(%eax), %ecx                   /* how far past it          */
        movl    12(%eax), %ebp                  /* where to stop            */
        movl    16(%eax), %edi                  /* where the frames out go  */
        cmpl    %ebp, %ebx
        jge     9f
        POINT   SUM                             /* the first frame's sum    */
        NEXT
1:      cmpl    %ebp, %ebx
        jge     8f
        POINT   SUMAP                           /* the next one's, the last one's apart */
        KEEP2   0, %edx
        KEEP2   16, %eax
        shll    $16, %eax
        movw    %dx, %ax
        movl    %eax, 0(%edi)                   /* both in one write        */
        addl    $4, %edi
        NEXT
        jmp     1b
8:      APART2                                  /* the last frame's         */
        addl    $4, %edi
9:      movl    52(%esp), %eax
        movl    %ebx, 4(%eax)
        movl    %ecx, 8(%eax)
        movl    %edi, %edx
        subl    16(%eax), %edx
        movl    %edx, %eax
        shrl    $2, %eax                        /* bytes to frames          */
        addl    $32, %esp
        popl    %edi
        popl    %esi
        popl    %ebx
        popl    %ebp
        ret
        LOOP    rr_loop1, 2, APART1

        .section .rodata
        .align  8
rr_k_down:  .double 5.820766091346741e-11        /* 2^-34                    */
rr_k_up:    .double -17179869184.0                /* -2^34                    */
rr_k_round: .double 13835058055282163712.0        /* 1.5 x 2^63               */
rr_k_one:   .double 8e-06                         /* 1 / 125000 (rerate.c's K) */
rr_k_mono:  .double 4.656612873077392e-16         /* 2^-34 / 125000           */
        .text
