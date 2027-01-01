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
/* assets/icon0.png at 256 by 256, packed red, green, blue. */
    .globl tile_image
tile_image:
    .incbin "tile.rgb"
    .section .note.GNU-stack,"",@progbits
