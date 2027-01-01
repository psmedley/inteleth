; mac32cfg.inc - settings for src/mac32/mac32hdr.asm: the device name, the same as the NDIS driver's
MAC32_DEVNAME   equ     <'E1KEM$  '>
; shown at boot once MAC32$ has taken the driver; keep the version as in drv.h
MAC32_BANNER    equ     <'Intel PRO/1000 (em, lem) MAC32 driver 0.4.0'>
; after a mac32_init that failed the status text can still be read and says why
MAC32_FAILCALLS equ     1
