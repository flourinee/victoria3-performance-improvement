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
    call v3_cpu_boundary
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
    movq 112(%rsp),%rdi
    movq 144(%rsp),%r15
    leaq 256(%rsp),%rsp
.if \after
    jmp *v3_cpu_finish+8*\index(%rip)
.else
    jz 1f
    jmp *v3_cpu_resume+8*\index(%rip)
1:  jmp *v3_cpu_original+8*\index(%rip)
.endif
.seh_endproc
.endm


bridge cpu_pop,0,0
bridge cpu_pop_end,0,1
bridge cpu_growth,1,0
bridge cpu_growth_end,1,1
bridge cpu_factor_check,2,0
bridge cpu_factor_end,2,1
bridge cpu_lane,3,0

# The native call site has its original aligned shadow space. Do not
# intercept unrelated callers of the general objective evaluator.
.globl cpu_possible_call
cpu_possible_call:
    call cpu_possible
    jmp *cpu_possible_next(%rip)

# Spread counters across cache lines using bits of the original stack.
.macro count_hit offset
    movq %rsp,%rax
    shrq $10,%rax
    andl $8128,%eax
    leaq cpu_hits(%rip),%r10
    lock incq \offset(%r10,%rax)
.endm

# Only these two direct callers immediately overwrite eax with the
# original stack counter. Preserve every non-empty merge and all locks.
.macro empty_call name, index
.globl \name
\name:
    testq %rdx,%rdx
    jz 1f
    cmpl $0,16(%rdx)
    jne 1f
    movq cpu_mp(%rip),%rax
    cmpb $0,(%rax)
    jne 1f
    count_hit 8*\index
    jmp *cpu_empty_next(%rip)
1:  jmp *cpu_empty_orig+8*\index(%rip)
.endm
empty_call cpu_masked,0
empty_call cpu_plain,1

# Both source reads precede the product. For a representable signed
# product the native split expression truncates to the same quotient.
.globl cpu_factor_fast
cpu_factor_fast:
    movq cpu_mp(%rip),%rax
    cmpb $0,(%rax)
    jne 1f
    movq 368(%rbp),%rdx
    addq 384(%rbp),%rdx
    imulq -128(%rbp),%rdx
    jo 1f
    movabsq $0x29f16b11c6d1e109,%rax
    imulq %rdx
    sarq $14,%rdx
    movq %rdx,%rax
    shrq $63,%rax
    addq %rax,%rdx
    count_hit 16
    jmp *v3_cpu_resume+16(%rip)
1:  jmp *v3_cpu_original+16(%rip)
