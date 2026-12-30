# Win64 1.15.3 DX11 enumeration, adapter at original rsp+0x528, index in edi.
# Reproduce the flags of test eax,eax for the native signed comparison.
.text
.globl test_dxgi_pick
.seh_proc test_dxgi_pick
test_dxgi_pick:
    subq $176,%rsp
    .seh_stackalloc 176
    .seh_endprologue
    movq %rcx,32(%rsp)
    movq %rdx,40(%rsp)
    movq %r8,48(%rsp)
    movq %r9,56(%rsp)
    movq %r10,64(%rsp)
    movq %r11,72(%rsp)
    movaps %xmm0,80(%rsp)
    movaps %xmm1,96(%rsp)
    movaps %xmm2,112(%rsp)
    movaps %xmm3,128(%rsp)
    movaps %xmm4,144(%rsp)
    movaps %xmm5,160(%rsp)
    movq 1496(%rsp),%rcx
    movl %edi,%edx
    call test_dxgi_index
    movaps 80(%rsp),%xmm0
    movaps 96(%rsp),%xmm1
    movaps 112(%rsp),%xmm2
    movaps 128(%rsp),%xmm3
    movaps 144(%rsp),%xmm4
    movaps 160(%rsp),%xmm5
    movq 32(%rsp),%rcx
    movq 40(%rsp),%rdx
    movq 48(%rsp),%r8
    movq 56(%rsp),%r9
    movq 64(%rsp),%r10
    movq 72(%rsp),%r11
    addq $176,%rsp
    testl %eax,%eax
    jmp *test_dxgi_next(%rip)
.seh_endproc
