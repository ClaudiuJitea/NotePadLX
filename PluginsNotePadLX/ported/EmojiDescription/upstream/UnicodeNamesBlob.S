/* NPLX: links UnicodeNames.bin (upstream's RCDATA resource, made by tools/unicode_names/gen_names.py) into the .so */
	.section .rodata
	.balign 4
	.globl nplx_unicode_names
	.hidden nplx_unicode_names
nplx_unicode_names:
	.incbin UNICODE_NAMES_BIN
	.globl nplx_unicode_names_end
	.hidden nplx_unicode_names_end
nplx_unicode_names_end:
	.byte 0
	.section .note.GNU-stack,"",@progbits
