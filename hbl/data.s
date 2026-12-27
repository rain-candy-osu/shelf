// The loader that goes into every forwarder.
.section .rodata
.balign 8
.global hbl_nso, hbl_nso_end, hbl_npdm, hbl_npdm_end
hbl_nso:      .incbin "hbl/hbl.nso"
hbl_nso_end:
hbl_npdm:     .incbin "hbl/hbl.npdm"
hbl_npdm_end:
.section .note.GNU-stack,"",%progbits
