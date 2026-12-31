    .section .rodata
    .balign 16
    .globl ultraos_ui_blob_start
ultraos_ui_blob_start:
    .incbin "ultraos_ui_assets.bin"
    .globl ultraos_ui_blob_end
ultraos_ui_blob_end:
    .section .note.GNU-stack,"",@progbits
