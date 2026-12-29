@ BIOS call 0x13 (Huffman decompression), which melonDS's free BIOS leaves out.
@ Regenerate src/bios_huffman.inc after editing: python3 tools/asm.py
@
@ In:  r0 source, r1 destination, r2 caller's value (512-byte buffer for the tree),
@      r3 callbacks { getHeader, close, get8, get16, get32 }
@ Out: r0 unpacked size, or a negative error from a callback
    .arm
    push    {r4-r11}
    mov     r4, r0              @ source
    mov     r5, r1              @ destination
    mov     r6, r2              @ tree buffer
    mov     r7, r3              @ callbacks
    ldr     r12, [r7]
    mov     lr, pc
    bx      r12
    cmp     r0, #0
    ble     done
    and     r9, r0, #15         @ bits per symbol: 4 or 8
    lsr     r8, r0, #8          @ bytes left
    push    {r8}
    add     r4, r4, #4

    @ Copy the tree: a size byte n, then 2n + 1 nodes.
    mov     r0, r4
    ldr     r12, [r7, #8]
    mov     lr, pc
    bx      r12
    strb    r0, [r6]
    and     r0, r0, #255
    lsl     r10, r0, #1
    add     r10, r10, #1
    add     r4, r4, #1
    add     r11, r6, #1
tree:
    mov     r0, r4
    ldr     r12, [r7, #8]
    mov     lr, pc
    bx      r12
    strb    r0, [r11], #1
    add     r4, r4, #1
    subs    r10, r10, #1
    bne     tree

    mov     r1, #0              @ output word being filled
    mov     r2, #0              @ bits in it
    mov     r3, #0              @ unread bits in r11
symbol:
    add     r10, r6, #1         @ root node
bit:
    subs    r3, r3, #1
    bpl     walk
    push    {r1, r2}
    mov     r0, r4
    ldr     r12, [r7, #16]
    mov     lr, pc
    bx      r12
    mov     r11, r0
    add     r4, r4, #4
    pop     {r1, r2}
    mov     r3, #31
walk:
    ldrb    r0, [r10]
    and     r12, r0, #0x3F
    bic     r10, r10, #1
    add     r10, r10, r12, lsl #1
    add     r10, r10, #2
    lsls    r11, r11, #1        @ next bit, highest first, goes to carry
    addcs   r10, r10, #1
    lslcs   r0, r0, #1          @ bit 7: left child is a symbol, bit 6: right
    tst     r0, #0x80
    beq     bit
    ldrb    r0, [r10]
    orr     r1, r1, r0, lsl r2
    add     r2, r2, r9
    cmp     r2, #32
    blt     symbol
    str     r1, [r5], #4
    mov     r1, #0
    mov     r2, #0
    subs    r8, r8, #4
    bgt     symbol

    ldr     r12, [r7, #4]       @ optional close callback can report an error
    cmp     r12, #0
    moveq   r0, #0
    movne   r0, r4
    movne   lr, pc
    bxne    r12
    pop     {r8}
    cmp     r0, #0
    movge   r0, r8
done:
    pop     {r4-r11}
    @ The app appends a branch back to the BIOS's common exit here.
