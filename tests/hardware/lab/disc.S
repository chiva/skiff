/* Standalone PS1 R3000 program. Draw a sailboat, then pulse the waterline.
 * Physical GPU addresses for POPS. No BIOS calls, interrupts or memory card access. */
    .set noreorder
    .text
    .macro write port, word
    li $t0, \word
    sw $t0, \port($t1)
    .endm
    .macro fill color, origin, size
    write 0, (0x02000000 | \color)
    write 0, \origin
    write 0, \size
    .endm
    li $t1, 0x1f801810
    write 4, 0
    write 4, 0x08000001   /* NTSC 320 x 240 */
    write 4, 0x05000000
    write 4, 0x06c60260
    write 4, 0x07042018
    write 0, 0xe1000400
    write 0, 0xe3000000
    write 0, 0xe403bd3f
    write 0, 0xe5000000
    fill 0x41220b, 0, 0x00f00140
    fill 0x977417, 0x00a00000, 0x00500140
    /* Two triangular sails and a coral hull. */
    write 0, 0x20fffaf5
    write 0, 0x0025009c
    write 0, 0x00860052
    write 0, 0x0086009c
    write 0, 0x20e5ef55
    write 0, 0x003800a3
    write 0, 0x008600a3
    write 0, 0x008600e4
    write 0, 0x28586cff
    write 0, 0x008c0048
    write 0, 0x008c00f8
    write 0, 0x00a00060
    write 0, 0x00a000e0
    write 4, 0x03000000
    li $t2, 0x02ffffff
    li $t3, 0x00688be8
pulse:
    sw $t2, 0($t1)
    write 0, 0x00b00070
    write 0, 0x00040060
    xor $t2, $t2, $t3
    li $t4, 5000000
delay:
    addiu $t4, $t4, -1
    bnez $t4, delay
    nop
    b pulse
    nop
