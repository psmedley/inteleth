# Provenance

| Part | Source | Licence |
|---|---|---|
| `src/mac32/*` | OS2TCPIP MAC32 draft 0.3 (Michael Greene), **unmodified** | 0BSD |
| `src/os2/mac32.c`, `shell.c`, `mac32cfg.inc`, `begin32.asm`, `end32.asm` | new; parts of the PCI power-up and the receive filter from this repository's NDIS driver | GPL-2.0-only |
| `src/os2/os2dd.h`, `kee.h`, `drv.h` | from the NDIS driver, which took them from psmedley/iwlwifi `src/os2`, commit eef1d2e; reduced | GPL-2.0-only |
| `src/os2/time.c`, `rt64.asm`, `dbg.c` | from the NDIS driver (`dbg.c` follows the iwlwifi one) | GPL-2.0-only |
| `src/e1000/*` | FreeBSD main `sys/dev/e1000`, commit eda7715f4ff0 (22 Dec 2026), **unmodified** | BSD-3-Clause |
| `src/em/em_main.c` | ported from FreeBSD main `if_em.c`, `em_txrx.c`; 82547 and 82544 workarounds from releng/11.4 `if_lem.c` | BSD-3-Clause AND GPL-2.0-only |
| `src/em/em_osdep.c`, `e1000_osdep.h`, `em.h` | FreeBSD `e1000_osdep.[ch]`, `if_em.h`, rewritten for OS/2 | see file |
| `src/em/em_ids.c` | generated from FreeBSD main `if_em.c` by `tools/gen_ids.py` | BSD-3-Clause |
| `tests/*` | new | GPL-2.0-only |

FreeBSD main is used rather than 11.4 (the last release branch with a separate `if_lem.c`) because its shared code knows the newer
I219 variants and carries later fixes. To update: replace `src/e1000/*` (not `e1000_osdep.*`), rerun `tools/gen_ids.py`, and
compare `if_em.c` for changes to `em_reset`, `em_initialize_*_unit` and `em_if_update_admin_status`.
