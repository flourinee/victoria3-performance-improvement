# Win64, mid-function call sites only. The original frame is already aligned.
# All live GPRs and volatile SIMD values survive the C++ call. Each selected
# instruction range overwrites flags before it tests them.
.text
.macro bridge name, index, after
.globl \name
.seh_proc \name
\name:
    subq $256,%rsp
    .seh_stackalloc 256
    .seh_endprologue
    movq %rax,32(%rsp)
    movq %rcx,40(%rsp)
    movq %rdx,48(%rsp)
    movq %r8,56(%rsp)
    movq %r9,64(%rsp)
    movq %r10,72(%rsp)
    movq %r11,80(%rsp)
    movq %rbx,88(%rsp)
    movq %rbp,96(%rsp)
    movq %rsi,104(%rsp)
    movq %rdi,112(%rsp)
    movq %r12,120(%rsp)
    movq %r13,128(%rsp)
    movq %r14,136(%rsp)
    movq %r15,144(%rsp)
    leaq 256(%rsp),%rax
    movq %rax,152(%rsp)
    movaps %xmm0,160(%rsp)
    movaps %xmm1,176(%rsp)
    movaps %xmm2,192(%rsp)
    movaps %xmm3,208(%rsp)
    movaps %xmm4,224(%rsp)
    movaps %xmm5,240(%rsp)
    movl $\index,%ecx
    leaq 32(%rsp),%rdx
    movl $\after,%r8d
    call v3_dual_boundary
    testl %eax,%eax
    movaps 160(%rsp),%xmm0
    movaps 176(%rsp),%xmm1
    movaps 192(%rsp),%xmm2
    movaps 208(%rsp),%xmm3
    movaps 224(%rsp),%xmm4
    movaps 240(%rsp),%xmm5
    movq 32(%rsp),%rax
    movq 40(%rsp),%rcx
    movq 48(%rsp),%rdx
    movq 56(%rsp),%r8
    movq 64(%rsp),%r9
    movq 72(%rsp),%r10
    movq 80(%rsp),%r11
    movq 88(%rsp),%rbx
.if \index >= 15
    movq 96(%rsp),%rbp
    movq 128(%rsp),%r13
.endif
.if \index == 8
    # The standalone weight loop advances RSI to the end of its list.
    movq 104(%rsp),%rsi
.endif
    movq 112(%rsp),%rdi
    movq 144(%rsp),%r15
    leaq 256(%rsp),%rsp
.if \after
    jmp *v3_dual_finish+8*\index(%rip)
.else
    jz 1f
.if \index == 2
    # Preserve the register setup performed by the statistics loops.
    movq %rcx,%rsi
    movq %rdx,%r14
    movq %r13,64(%rsp)
    xorl %r15d,%r15d
.endif
    jmp *v3_dual_resume+8*\index(%rip)
1:  jmp *v3_dual_original+8*\index(%rip)
.endif
.seh_endproc
.endm

bridge dual_0,0,0
bridge dual_end_0,0,1
bridge dual_1,1,0
bridge dual_end_1,1,1
bridge dual_2,2,0
bridge dual_end_2,2,1
bridge dual_3,3,0
bridge dual_end_3,3,1
bridge dual_4,4,0
bridge dual_end_4,4,1
bridge dual_5,5,0
bridge dual_end_5,5,1
bridge dual_6,6,0
bridge dual_end_6,6,1
bridge dual_7,7,0
bridge dual_end_7,7,1
bridge dual_8,8,0
bridge dual_end_8,8,1
bridge dual_9,9,0
bridge dual_end_9,9,1
bridge dual_10,10,0
bridge dual_end_10,10,1
bridge dual_11,11,0
bridge dual_end_11,11,1
bridge dual_12,12,0
bridge dual_end_12,12,1
bridge dual_13,13,0
bridge dual_end_13,13,1
bridge dual_14,14,0
bridge dual_end_14,14,1
bridge dual_15,15,0
bridge dual_end_15,15,1
bridge dual_16,16,0
bridge dual_end_16,16,1
bridge dual_17,17,0
bridge dual_end_17,17,1
