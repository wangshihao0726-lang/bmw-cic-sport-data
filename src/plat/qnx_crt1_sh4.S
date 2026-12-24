/*
 * QNX 6.3.2 SH-4 动态链接可执行文件最小启动入口 (_start)。
 *
 * 与本车 /dev/fs0 原厂 bin/cat (0x080405c0) 反汇编结果逐指令对齐：
 *   - ldqnx.so.2 在 r0 传入 dl_fini / exit_fn
 *   - _init_libc(argc, argv, envp, auxv, exit_fn)
 *   - main(argc, argv, envp)
 *   - exit(ret)
 */
    .text
    .align 2
    .global _start
    .type _start, @function
_start:
    /* ldqnx.so.2 在 r0 中传入 dl_fini/exit_fn，压栈作为 _init_libc 第 5 个参数 */
    mov.l   r0, @-r15
    /* 初始化 FPSCR = 0x000c0000（与实车 bin/cat 0x80405c2 一致） */
    mov.l   .L_fpscr, r4
    lds     r4, fpscr
    /* r4 = argc = @(4, r15); r5 = argv = r15 + 8 */
    mov.l   @(4, r15), r4
    mov     r15, r5
    add     #8, r5
    /* r6 = envp = argv + (argc + 1) * 4 */
    mov     r4, r1
    shll2   r1
    mov     #4, r6
    add     r1, r6
    add     r5, r6
    /* r7 = auxv: 跳过 envp 直到 NULL 之后的第一个指针 */
    mov     r6, r7
.L_scan_env:
    mov.l   @r7, r1
    tst     r1, r1
    bf.s    .L_scan_env
    add     #4, r7
    /* 保存 argc/argv/envp 到 callee-saved 寄存器 r10/r11/r12 */
    mov     r4, r10
    mov     r5, r11
    mov     r6, r12
    /* 调用 _init_libc(argc, argv, envp, auxv, exit_fn[@(0,r15)]) */
    mov.l   .L_init_libc, r0
    jsr     @r0
    nop
    /* 调用 main(argc, argv, envp) */
    mov     r10, r4
    mov     r11, r5
    mov     r12, r6
    mov.l   .L_main, r1
    jsr     @r1
    nop
    /* 调用 exit(ret) */
    mov.l   .L_exit, r1
    jmp     @r1
    mov     r0, r4

    .align 2
.L_fpscr:
    .long   0x000c0000
.L_init_libc:
    .long   _init_libc
.L_main:
    .long   main
.L_exit:
    .long   exit
