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
    call v3_up_boundary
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
    leaq 256(%rsp),%rsp
.if \after
    jmp *v3_up_finish+8*\index(%rip)
.else
    jz 1f
.if \index == 2
    # Preserve the register setup performed by the statistics loops.
    movq %rcx,%rsi
    movq %rdx,%r14
    movq %r13,64(%rsp)
    xorl %r15d,%r15d
.endif
    jmp *v3_up_resume+8*\index(%rip)
1:  jmp *v3_up_original+8*\index(%rip)
.endif
.seh_endproc
.endm

bridge up_market,0,0
bridge up_navy,1,0
bridge up_stats,2,0
bridge up_world,3,0
bridge up_growth,4,0
bridge up_factor,5,0
bridge up_market_end,0,1
bridge up_navy_end,1,1
bridge up_stats_end,2,1
bridge up_world_end,3,1
bridge up_growth_end,4,1
bridge up_factor_end,5,1

# 0x167cffb: the original code loads the range from RSI, then sets flags
# at 0x167d00d. No volatile operands are live into the membership loop.
.globl v3_stance_range
.seh_proc v3_stance_range
v3_stance_range:
    subq $48,%rsp
    .seh_stackalloc 48
    .seh_endprologue
    movq %rsi,%rcx
    movq %rdi,%rdx
    leaq 32(%rsp),%r8
    call v3_stance_pick
    testl %eax,%eax
    jz 2f
    movq 32(%rsp),%r14
    movq 40(%rsp),%r13
    addq $48,%rsp
    jmp *v3_stance_resume(%rip)
2:
    addq $48,%rsp
    jmp *v3_stance_original(%rip)
.seh_endproc
