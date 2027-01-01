/* SPDX-License-Identifier: GPL-3.0-only */
/* Atkinson Hyperlegible, see assets/Atkinson-OFL.txt. */
    .section .rodata
    .balign 16
    .globl font_regular
font_regular:
    .incbin "AtkinsonHyperlegible-Regular.ttf"
    .balign 16
    .globl font_bold
font_bold:
    .incbin "AtkinsonHyperlegible-Bold.ttf"
    .section .note.GNU-stack,"",@progbits
