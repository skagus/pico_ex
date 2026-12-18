.syntax unified
.cpu cortex-m0plus
.thumb

.global context_switch
.thumb_func
context_switch:
    push {r4-r7, lr}
    mov r4, r8
    mov r5, r9
    mov r6, r10
    mov r7, r11
    push {r4-r7}
    mov r2, sp
    str r2, [r0]
    mov sp, r1
    pop {r4-r7}
    mov r8, r4
    mov r9, r5
    mov r10, r6
    mov r11, r7
    pop {r4-r7, pc}
