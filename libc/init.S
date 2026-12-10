// SPDX-License-Identifier: MIT

/**
 * @file init.S
 * @brief The constructors the vendor startup code has the C library run
 *        before main: the linker script's preinit and init arrays, in order.
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 */

.syntax unified
.arm
.text

.global __libc_init_array
.type __libc_init_array, %function
__libc_init_array:
   push {r4, r5, r6, lr}
   ldr r4, =__preinit_array_start
   ldr r5, =__preinit_array_end
1: cmp r4, r5
   beq 2f
   ldr r3, [r4], #4
   blx r3
   b 1b
2: ldr r4, =__init_array_start
   ldr r5, =__init_array_end
3: cmp r4, r5
   beq 4f
   ldr r3, [r4], #4
   blx r3
   b 3b
4: pop {r4, r5, r6, pc}
.size __libc_init_array, . - __libc_init_array

// No executable stack: the linker otherwise assumes one for this file.
.section .note.GNU-stack,"",%progbits
