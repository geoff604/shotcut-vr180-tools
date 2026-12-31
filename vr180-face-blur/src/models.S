/* models.S - embeds the converted model weights in the plugin binary */
#if defined(__APPLE__)
  #define SYM(x) _##x
  .const
#elif defined(_WIN32)
  #define SYM(x) x
  .section .rdata,"dr"
#else
  #define SYM(x) x
  .section .rodata
#endif
  .globl SYM(fb_yunet_data)
  .globl SYM(fb_yunet_end)
  .globl SYM(fb_sface_data)
  .globl SYM(fb_sface_end)
  .balign 64
SYM(fb_yunet_data):
  .incbin "models/yunet.fbw"
SYM(fb_yunet_end):
  .balign 64
SYM(fb_sface_data):
  .incbin "models/sface.fbw"
SYM(fb_sface_end):
  .byte 0
#if defined(__linux__) && defined(__ELF__)
  .section .note.GNU-stack,"",%progbits
#endif
