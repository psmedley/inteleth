/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * sim.c - runs the real E1KEM32.OS2 binary without OS/2 and without the OS2TCPIP stack.
 *
 * A multiboot kernel for QEMU: loads the LX module and applies its fixups, provides the KEE, DevHlp and 16-bit DOSCALLS
 * services it imports, plays CONFIG.SYS (INIT, INITCOMPLETE), PROTMAN (\\DEV\\MAC32$, struct mac32_svc) and the stack, and
 * exchanges frames with tests/sim/peer.py. Runs at CPL 0 throughout, on one CPU, without paging.
 *
 * It stops the test when the driver breaks a rule of the MAC32 draft 0.9: a call into the stack at interrupt time or with a
 * spinlock held, a spinlock taken twice or with interrupts on, an interrupt handler that leaves the card unmasked, more than
 * 256 frames without rx_deliver, irq_attach_msi or irq_detach with the card unmasked, a service of 1.1 used on a PROTMAN of
 * 1.0, any service but log and ini_get after a failed mac32_init. MSIs are real: from the emulated card to the local APIC.
 */
#include "../../src/mac32/mac32.h"
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
extern u8 simstack[65536], sim16_start[], sim16_data[], dos_entries[], isr_table[], end[];
extern u32 off_devhlp;
void load_gdt(void); void kee_to16(void); void kee_to32(void);
struct r16 { u16 bx, es, ds; };
u32 call16(u32 fp16, const u16 *args, int n, struct r16 *r);

static inline void outb(u16 p, u8 v) { asm volatile("outb %0,%1"::"a"(v),"Nd"(p)); }
static inline u8 inb(u16 p) { u8 v; asm volatile("inb %1,%0":"=a"(v):"Nd"(p)); return v; }
#define cli() asm volatile("cli")
#define sti() asm volatile("sti")

/* ---- output: port E9 (debugcon) ---- */
static void pc(char c) { outb(0xE9, c); }
static void pr(const char *f, ...)
{
   __builtin_va_list a; __builtin_va_start(a, f);
   for (; *f; f++) {
      if (*f != '%') { pc(*f); continue; }
      f++;
      if (*f == 's') { const char *s = __builtin_va_arg(a, char *); while (*s) pc(*s++); }
      else if (*f == 'x') { u32 v = __builtin_va_arg(a, u32); for (int i = 28; i >= 0; i -= 4) pc("0123456789abcdef"[(v >> i) & 15]); }
      else if (*f == 'd') { u32 v = __builtin_va_arg(a, u32); char b[12]; int i = 11; b[11] = 0; do b[--i] = '0' + v % 10; while (v /= 10); for (; b[i]; i++) pc(b[i]); }
   }
}
static void quit(int ok) { pr(ok ? "SIM: ALL PASSED\n" : "SIM: FAILED\n"); outb(0xF4, ok ? 0 : 1); for (;;) asm("cli;hlt"); }
#define die(...) do { pr("SIM PANIC: " __VA_ARGS__); pr("\n"); quit(0); } while (0)

void *memset(void *d, int c, u32 n) { u8 *p = d; while (n--) *p++ = c; return d; }
void *memcpy(void *d, const void *s, u32 n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }
static int memcmp_(const void *a, const void *b, u32 n) { const u8 *p = a, *q = b; for (; n--; p++, q++) if (*p != *q) return 1; return 0; }
static int streq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }

/* ---- descriptors ---- */
static u8 gdt[8 * 64] __attribute__((aligned(8)));
struct { u16 lim; u32 base; } __attribute__((packed)) gdtr = { sizeof(gdt) - 1, (u32)gdt };
static struct { u16 lim; u32 base; } __attribute__((packed)) idtr;
static u32 idt[96];
static u32 sel_base[64], sel_lim[64];
static void setsel(int sel, u32 base, u32 size, u8 acc, u8 fl)
{
   u8 *g = gdt + sel; u32 lim = size - 1;
   sel_base[sel >> 3] = base; sel_lim[sel >> 3] = lim;
   if (fl & 8) lim >>= 12;
   g[0] = lim; g[1] = lim >> 8; g[2] = base; g[3] = base >> 8; g[4] = base >> 16; g[5] = acc; g[6] = ((lim >> 16) & 15) | (fl << 4); g[7] = base >> 24;
}
#define STKSEL 0x18
#define SIMCS  0x20
#define SIMDS  0x28
static u32 lin(u32 fp) { u32 s = fp >> 16; if ((fp & 0xffff) > sel_lim[s >> 3]) die("selector limit: %x", fp); return sel_base[s >> 3] + (fp & 0xffff); }

/* ---- time, interrupts ---- */
static u8 sis[256] __attribute__((aligned(4)));
#define MS (*(volatile u32 *)(sis + 4))
static volatile u32 ticks;                       /* true ms; the kernel's counter moves every 32 ms like OS/2's */
static u16 drv_ds, drv_cs;
static struct mac32 *card; static u32 bar0; static int inst = 1, old_pm;   /* inst 2: this is the second DEVICE= line */
static int (*irq_fn[16])(struct mac32 *); static void (*tmr_fn)(struct mac32 *); static u32 tmr_ms;
static void (*defer_fn)(struct mac32 *); static volatile u32 defer_armed; static u32 defer_runs;
static u32 msi_loc, msis; static int msi_mode, msi_on, gone, is_open;   /* msi_mode: 0 none, 1 works, 2 never arrives */
#define LAPIC(o) (*(volatile u32 *)(0xFEE00000u + (o)))
#define MSI_NO 15                                /* vector 47 */
static u32 irqs_ours, irqs_not; static volatile int in_int, spin; static u32 last_poll;
struct regs { u32 gs, fs, es, ds, edi, esi, ebp, esp, ebx, edx, ecx, eax, no, eip, cs, efl; };

void isr_c(struct regs *r)
{
   u32 no = r->no & 0xff;
   if (no < 32) {
      if (r->no & 0x100) die("exception %d err %x at %x:%x eax %x", no, r->eip, r->efl, r->cs, r->eax);
      die("exception %d at %x:%x eax %x ebx %x ecx %x", no, r->cs, r->eip, r->eax, r->ebx, r->ecx);
   }
   no -= 32;
   in_int++;
   if (no == 0) {
      ticks++;
      outb(0x20, 0x20);
      if ((ticks & 31) == 0) { MS = ticks; if (tmr_fn) tmr_fn(card); }
   } else {
      if (irq_fn[no]) {
         if (msi_on) { if (no != MSI_NO) die("interrupt %d with MSI on", no); msis++; }
         else sti();                             /* a shared handler is called with interrupts on, an MSI's need not be */
         int ours = irq_fn[no](card);
         cli();
         if (ours) { irqs_ours++; if (*(volatile u32 *)(bar0 + 0xD0)) die("handler left the card unmasked: IMS %x", *(volatile u32 *)(bar0 + 0xD0)); }
         else irqs_not++;
      }
      if (msi_on && no == MSI_NO) LAPIC(0xB0) = 0;
      else { if (no >= 8) outb(0xA0, 0x20); outb(0x20, 0x20); }
   }
   in_int--;
}

static void hooks(void)
{
   while (defer_armed) { defer_armed = 0; defer_runs++; defer_fn(card); }
   if (card && is_open && card->ops->poll && ticks - last_poll >= 1000) { last_poll = ticks; card->ops->poll(card); }
}
static void delay_ms(u32 n) { u32 t = ticks; sti(); while (ticks - t < n) { hooks(); asm("hlt"); } }

static void intr_init(void)
{
   for (int i = 0; i < 48; i++) {
      u32 a = (u32)isr_table; (void)a;
      extern u32 isr_ptrs[]; u32 h = isr_ptrs[i];
      idt[i * 2] = (0x08 << 16) | (h & 0xffff); idt[i * 2 + 1] = (h & 0xffff0000) | 0x8E00;
   }
   idtr.lim = sizeof(idt) - 1; idtr.base = (u32)idt; asm volatile("lidt %0"::"m"(idtr));
   outb(0x20, 0x11); outb(0xA0, 0x11); outb(0x21, 32); outb(0xA1, 40); outb(0x21, 4); outb(0xA1, 2); outb(0x21, 1); outb(0xA1, 1);
   outb(0x21, 0xFA); outb(0xA1, 0xFF);
   outb(0x43, 0x34); outb(0x40, 1193 & 255); outb(0x40, 1193 >> 8);
}
static void irq_enable(int n, int on)
{
   u16 p = n < 8 ? 0x21 : 0xA1; u8 b = 1 << (n & 7);
   outb(p, on ? inb(p) & ~b : inb(p) | b);
}

/* ---- memory ---- */
static u32 heap = 0x1000000; static u32 nalloc;
static void *alloc(u32 n) { void *p = (void *)heap; heap += (n + 4095) & ~4095u; memset(p, 0xCC, n); nalloc++; return p; }

/* ---- KEE ---- */
static u32 eflags(void) { u32 e; asm volatile("pushfl; popl %0" : "=r"(e)); return e; }
static int kee_block(u32 id, u32 ms, u32 fl, void *p, u32 *rd)
{
   u32 t = ticks; (void)id; (void)fl; (void)p; (void)rd;
   if (!(eflags() & 0x200) || in_int || spin) die("KernBlock at the wrong time");
   while (ticks - t < ms) asm("hlt");
   return 640;
}
static int kee_wakeup(void) { return 0; }
static void kee_spinalloc(u32 *l) { *l = 0xFF; }
static void kee_spinacq(u32 *l) { if (*l != 0xFF) die("spinlock not free or not allocated: %x", *l); if (eflags() & 0x200) die("spinlock taken with interrupts on"); *l = 0xFF0000FF; spin++; }
static void kee_spinrel(u32 *l) { if (*l != 0xFF0000FF) die("spinlock released twice"); *l = 0xFF; spin--; }
static u32 kmaps;
static int kee_vmalloc(u32 n, u32 fl, u32 *va, u32 *ph, void *sel) { (void)sel; if (in_int || spin) die("KernVMAlloc at the wrong time"); if (fl != 0x10 || (n & 4095) || (*ph & 4095)) die("KernVMAlloc"); *va = *ph; kmaps++; return 0; }
static int kee_vmfree(u32 va) { if (va & 4095) die("KernVMFree"); kmaps--; return 0; }
static int kee_lock(u32 fl, void *l, u32 sz, void *lk, void *pl, u32 *n) { (void)fl; (void)lk; (void)pl; (void)n; pr("SIM: lock %x+%x\n", l, sz); return 0; }

/* ---- DevHlp: the template uses VirtToLin only ---- */
struct dregs { u32 es, ds, edi, esi, ebp, esp, ebx, edx, ecx, eax, efl; };
void devhlp_c(struct dregs *r)
{
   if ((r->ds & 0xffff) != drv_ds || (r->edx & 0xff) != 0x5B) die("DevHlp %x: ds %x", r->edx & 0xff, r->ds);
   r->eax = lin((r->eax << 16) | (r->esi & 0xffff));
   r->efl &= ~1u; r->ecx = 0xC0C0C0C0;
}

/* ---- requests to the driver's device ---- */
#define RP ((u8 *)sim16_data)                    /* request packet */
static u16 strat(u8 cmd)
{
   struct r16 r = { 0, SIMDS, 0 };
   u16 off = *(u16 *)(sel_base[drv_ds >> 3] + 6);
   r.ds = drv_ds; RP[0] = 40; RP[2] = cmd; RP[3] = RP[4] = 0;
   call16((drv_cs << 16) | off, NULL, 0, &r); sti();
   return *(u16 *)(RP + 3);
}

/* ===== PROTMAN: struct mac32_svc ===== */
static const char *ini; static u32 inilen; static u32 unregistered;
static void stk(const char *f) { if (in_int) die("%s at interrupt time", f); if (spin) die("%s with a spinlock held", f); if (!(eflags() & 0x200)) die("%s with interrupts off", f); }
static void task(const char *f) { if (gone) die("%s after a failed mac32_init", f); if (in_int || spin) die("%s at the wrong time", f); }

/* the stack's buffers: 1514 bytes and a guard */
#define NBUF 300
static struct buf { u8 d[1514]; u8 guard[22]; u32 st, len; } bufs[NBUF];
static u32 starve, queued, qh[NBUF], maxbatch;
static void rx_frame(u8 *d, u32 n);
static void *s_rx_get(struct mac32 *m, void **h)
{
   (void)m; stk("rx_get"); if (starve) return NULL;
   for (int i = 0; i < NBUF; i++) if (!bufs[i].st) { bufs[i].st = 1; memset(bufs[i].d, 0xAA, 1536); *h = &bufs[i]; return bufs[i].d; }
   return NULL;
}
static void s_rx_put(struct mac32 *m, void *h, unsigned len)
{
   struct buf *b = h; (void)m; stk("rx_put");
   if (b < bufs || b >= bufs + NBUF || b->st != 1 || len < 14 || len > 1514) die("rx_put");
   for (int i = 0; i < 22; i++) if (b->guard[i] != 0xAA) die("a receive buffer was overrun");
   b->st = 2; b->len = len; qh[queued++] = b - bufs; if (queued > maxbatch) maxbatch = queued; if (queued > 256) die("more than 256 frames without rx_deliver");
}
static void s_rx_free(struct mac32 *m, void *h) { (void)m; stk("rx_free"); ((struct buf *)h)->st = 0; }
static void s_rx_deliver(struct mac32 *m)
{
   u32 n = queued; (void)m; stk("rx_deliver"); queued = 0;
   for (u32 i = 0; i < n; i++) { struct buf *b = &bufs[qh[i]]; rx_frame(b->d, b->len); b->st = 0; }
}
static u32 busied, readies, ready_send, links, link_up, filter, nmc; static uint64_t link_bps; static u8 mcl[40][6];
static u32 ctl(u8 type, u32 seq, u32 len);
static void s_tx_ready(struct mac32 *m) { (void)m; stk("tx_ready"); if (!busied) die("tx_ready without a MAC32_BUSY before it"); busied = 0; readies++; if (ready_send) { ready_send = 0; ctl('A', 1, 64); } }
static void s_link(struct mac32 *m, int up, uint64_t bps) { (void)m; stk("link"); links++; link_up = up; link_bps = bps; pr("SIM: link %d, %d Mbit/s\n", up, (u32)bps / 1000000); }
static unsigned s_get_filter(struct mac32 *m) { (void)m; stk("get_filter"); return filter; }
static unsigned s_get_mclist(struct mac32 *m, uint8_t (*out)[6], unsigned max) { (void)m; stk("get_mclist"); for (u32 i = 0; i < nmc && i < max; i++) memcpy(out[i], mcl[i], 6); return nmc; }

static int ci(char a, char b) { if (a >= 'a' && a <= 'z') a -= 32; if (b >= 'a' && b <= 'z') b -= 32; return a == b; }
static int s_ini_get(struct mac32 *m, const char *key, char *val, unsigned len)
{
   const char *p = ini, *e = ini + inilen; int in = 0, nth = 0; (void)m;
   while (p < e) {
      const char *l = p, *k = key; while (p < e && *p != '\n') p++; const char *q = p++; while (l < q && (*l == ' ' || *l == '\t')) l++;
      if (*l == '[') { if (l[1] == 'E') nth++; in = l[1] == 'E' && nth == inst; continue; }
      if (!in || *l == ';') continue;
      while (l < q && *k && ci(*l, *k)) l++, k++;
      if (*k) continue;
      while (l < q && (*l == ' ' || *l == '\t')) l++; if (*l != '=') continue; l++;
      while (l < q && (*l == ' ' || *l == '\t' || *l == '"')) l++;
      while (q > l && (q[-1] == ' ' || q[-1] == '\r' || q[-1] == '\t' || q[-1] == '"')) q--;
      u32 n = q - l, i; for (i = 0; i < n && i < len - 1; i++) val[i] = l[i]; val[i] = 0; return n;
   }
   return -1;
}
static char logbuf[4096]; static u32 logn;
static void lc(char c) { pc(c); if (logn < 4095) logbuf[logn++] = c; }
static void s_log(struct mac32 *m, const char *f, ...)
{
   __builtin_va_list a; __builtin_va_start(a, f); (void)m; lc('L'); lc(' ');
   for (; *f; f++) {
      int w = 0, z = 0; if (*f != '%') { lc(*f); continue; }
      f++; if (*f == '0') z = 1, f++; while (*f >= '0' && *f <= '9') w = w * 10 + *f++ - '0';
      if (*f == 's') { const char *s = __builtin_va_arg(a, char *); while (*s) lc(*s++); }
      else if (*f == 'u' || *f == 'x' || *f == 'd') { u32 v = __builtin_va_arg(a, u32), b = *f == 'x' ? 16 : 10; char t[12]; int i = 11; t[11] = 0; do { t[--i] = "0123456789abcdef"[v % b]; v /= b; w--; } while (v); while (w-- > 0) t[--i] = z ? '0' : ' '; while (t[i]) lc(t[i++]); }
      else die("log format %x", *f);
   }
   lc('\n');
}
static void s_unregister(struct mac32 *m) { (void)m; unregistered++; gone = 1; for (int i = 0; i < 16; i++) irq_fn[i] = NULL; tmr_fn = NULL; defer_fn = NULL; }

static void outl(u16 p, u32 v) { asm volatile("outl %0,%1"::"a"(v),"Nd"(p)); }
static u32 inl(u16 p) { u32 v; asm volatile("inl %1,%0":"=a"(v):"Nd"(p)); return v; }
static u32 cfg(u32 loc, u32 reg) { outl(0xCF8, 0x80000000u | loc << 8 | (reg & 0xFC)); return inl(0xCFC); }
static u32 devs[64][2], ndevs;
static int s_pci_next(struct mac32 *m, uint32_t *loc, uint32_t *id)
{
   (void)m; task("pci_next");
   for (u32 l = *loc + 1; l < 0x400; l++) { u32 v = cfg(l, 0); if ((v & 0xffff) != 0xffff) { if (ndevs < 64) { devs[ndevs][0] = v; devs[ndevs++][1] = l; } *loc = l; *id = v; return 0; } }
   return -1;
}
static int s_pci_find(struct mac32 *m, unsigned v, unsigned d, unsigned ix, uint32_t *loc)
{
   (void)m; task("pci_find");
   if (!ndevs) for (u32 l = 0; l < 0x400; l++) { u32 id = cfg(l, 0); if ((id & 0xffff) != 0xffff && ndevs < 64) { devs[ndevs][0] = id; devs[ndevs++][1] = l; } }
   for (u32 i = 0; i < ndevs; i++) if (devs[i][0] == (d << 16 | v) && ix-- == 0) { *loc = devs[i][1]; return 0; }
   return -1;
}
static int s_pci_read(struct mac32 *m, uint32_t loc, unsigned reg, unsigned size, uint32_t *val)
{
   (void)m; task("pci_read"); if ((size != 1 && size != 2 && size != 4) || (reg & (size - 1)) || reg > 255) die("pci_read %x size %d", reg, size);
   u32 v = cfg(loc, reg) >> (8 * (reg & 3)); *val = size == 4 ? v : v & ((1u << (8 * size)) - 1); return 0;
}
static int s_pci_write(struct mac32 *m, uint32_t loc, unsigned reg, unsigned size, uint32_t val)
{
   (void)m; task("pci_write"); outl(0xCF8, 0x80000000u | loc << 8 | (reg & 0xFC));
   if (size == 4) outl(0xCFC, val); else if (size == 2) asm volatile("outw %w0,%1"::"a"(val),"Nd"((u16)(0xCFC + (reg & 2)))); else die("pci_write size %d", size);
   return 0;
}
static void cfgw(u32 loc, u32 reg, u32 v) { outl(0xCF8, 0x80000000u | loc << 8 | (reg & 0xFC)); outl(0xCFC, v); }
static void masked(u32 loc, const char *f) { u32 b = cfg(loc, 0x10) & ~15u; if (*(volatile u32 *)(b + 0xD0)) die("%s with the card unmasked: IMS %x", f, *(volatile u32 *)(b + 0xD0)); }
static u32 msicap(u32 loc) { u32 c = cfg(loc, 0x34) & 0xFC; while (c && (cfg(loc, c) & 0xFF) != 5) c = (cfg(loc, c) >> 8) & 0xFC; return c; }
static int s_irq_attach_msi(struct mac32 *m, uint32_t loc, int (*fn)(struct mac32 *))
{
   (void)m; task("irq_attach_msi"); masked(loc, "irq_attach_msi"); u32 c = msicap(loc);
   if (!msi_mode || !c) { pr("SIM: no MSI\n"); return -1; }
   msi_loc = loc; irq_fn[MSI_NO] = fn; msi_on = 1; cfgw(loc, 4, cfg(loc, 4) | 0x400);
   if (msi_mode == 1) {
      u32 v = cfg(loc, c); LAPIC(0xF0) |= 0x100; cfgw(loc, c + 4, 0xFEE00000u);
      if (v & 0x800000) { cfgw(loc, c + 8, 0); cfgw(loc, c + 12, 32 + MSI_NO); } else cfgw(loc, c + 8, 32 + MSI_NO);
      cfgw(loc, c, v | 0x10000);
   }
   pr("SIM: irq_attach_msi, mode %d\n", msi_mode); return 0;
}
static int s_irq_attach(struct mac32 *m, unsigned irq, int (*fn)(struct mac32 *)) { (void)m; task("irq_attach"); if (irq > 15) return -1; irq_fn[irq] = fn; irq_enable(irq, 1); if (irq > 7) irq_enable(2, 1); pr("SIM: irq_attach %d\n", irq); return 0; }
static void s_irq_detach(struct mac32 *m) { (void)m; task("irq_detach"); if (bar0 && *(volatile u32 *)(bar0 + 0xD0)) die("irq_detach with the card unmasked");
   if (msi_on) { u32 c = msicap(msi_loc); cfgw(msi_loc, c, cfg(msi_loc, c) & ~0x10000u); cfgw(msi_loc, 4, cfg(msi_loc, 4) & ~0x400u); irq_fn[MSI_NO] = NULL; msi_on = 0; pr("SIM: MSI off\n"); return; }
   for (int i = 1; i < 16; i++) if (irq_fn[i]) { irq_enable(i, 0); irq_fn[i] = NULL; } }
static int s_defer_add(struct mac32 *m, void (*fn)(struct mac32 *), unsigned *id) { (void)m; task("defer_add"); defer_fn = fn; *id = 3; return 0; }
static void s_defer(struct mac32 *m, unsigned id) { (void)m; if (id != 3) die("defer id"); defer_armed = 1; }
static int s_timer(struct mac32 *m, unsigned ms, void (*fn)(struct mac32 *)) { (void)m; tmr_ms = ms; tmr_fn = ms ? fn : NULL; return 0; }
static u32 dmalive;
static void *s_dma_alloc(struct mac32 *m, unsigned size, unsigned fl, uint32_t *ph) { (void)m; task("dma_alloc"); if (fl) return NULL; void *p = alloc(size); *ph = (u32)p; dmalive++; return p; }
static void s_dma_free(struct mac32 *m, void *p, unsigned size) { (void)m; (void)p; (void)size; task("dma_free"); dmalive--; }
static u32 maps;
static void *s_mmio_map(struct mac32 *m, uint32_t ph, unsigned size) { (void)m; (void)size; task("mmio_map"); maps++; return (void *)ph; }
static void s_mmio_unmap(struct mac32 *m, void *p, unsigned size) { (void)m; (void)p; (void)size; task("mmio_unmap"); maps--; }
static struct mac32_svc svc = { sizeof(svc), MAC32_VERSION, s_rx_get, s_rx_put, s_rx_free, s_rx_deliver, s_tx_ready, s_link, s_get_filter,
   s_get_mclist, s_ini_get, s_log, s_unregister, s_pci_find, s_pci_read, s_pci_write, s_irq_attach, s_irq_detach, s_defer_add, s_defer, s_timer,
   s_dma_alloc, s_dma_free, s_mmio_map, s_mmio_unmap, s_pci_next, s_irq_attach_msi };
static int s_not10() { die("a service of 1.1 on a PROTMAN of 1.0"); return 0; }

/* ---- the 16-bit API the template calls at INIT ---- */
static u32 A32(u8 *a, int o) { return *(u32 *)(a + o); }
static u32 A16(u8 *a, int o) { return *(u16 *)(a + o); }
u32 dos_c(u8 *st)
{
   u32 idx = A16(st, 0); u8 *a = st + 6;         /* pascal: the last argument is at the lowest address */
   switch (idx) {
   case 0: {
      char *name = (char *)lin(A32(a, 22)); u16 *ph = (u16 *)lin(A32(a, 18)), *act = (u16 *)lin(A32(a, 14));
      *act = 1;
      if (streq(name, "\\DEV\\MAC32$")) { *ph = 6; return 0; }
      pr("SIM: DosOpen %s\n", name); return 110; }
   case 1: return 0;
   case 3: { u32 n = A16(a, 4); char *t = (char *)lin(A32(a, 6)); for (u32 i = 0; i < n; i++) pc(t[i]); *(u16 *)lin(A32(a, 0)) = n; return 0; }
   case 4: {
      u32 fn = A16(a, 4); char *nm = A32(a, 10) ? (char *)lin(A32(a, 10)) : 0;
      if (A16(a, 0) != 6 || A16(a, 2) != MAC32_IOC_CAT) die("MAC32$ IOCtl");
      if (fn == MAC32_IOC_REGNEXT && old_pm) return 0xFF03;
      if (fn != (old_pm ? MAC32_IOC_REGISTER : MAC32_IOC_REGNEXT) || (nm == 0) != old_pm) die("MAC32$ IOCtl %x", fn);
      card = *(struct mac32 **)lin(A32(a, 6));
      if (card->size != sizeof *card || card->version != MAC32_VERSION || !card->ops || !streq(card->name, "E1KEM$")) die("struct mac32");
      if (inst == 2) memcpy(card->name, "E1KEM2$", 8);
      if (nm) { memset(nm, ' ', 8); for (int i = 0; i < 8 && card->name[i]; i++) nm[i] = card->name[i]; }
      card->svc = &svc; return 0; }
   }
   die("16-bit API %d", idx); return 0;
}

/* ---- LX loader ---- */
static u32 obj_base[8], obj_sel[8], kmod_dos, kmod_kee;
static u32 kee_addr(u32 o)
{
   switch (o) {
   case 10: return (u32)kee_spinalloc; case 12: return (u32)kee_spinacq; case 13: return (u32)kee_spinrel;
   case 30: return (u32)kee_block; case 31: return (u32)kee_wakeup; case 40: return (u32)kee_to16; case 41: return (u32)kee_to32;
   case 60: return (u32)kee_vmalloc; case 61: return (u32)kee_vmfree; case 62: return (u32)kee_lock; case 90: return (u32)sis;
   }
   die("KEE.%d", o); return 0;
}
static u32 dos_fp(u32 o)
{
   int i = o == 70 ? 0 : o == 59 ? 1 : o == 137 ? 2 : o == 138 ? 3 : o == 53 ? 4 : -1;
   if (i < 0) die("DOSCALLS.%d", o);
   return (SIMCS << 16) | (u32)(dos_entries + 32 * i - sim16_start);
}
static void load(u8 *f)
{
   u8 *h = f + *(u32 *)(f + 0x3c); u32 *H = (u32 *)h;
#define HX(o) (H[(o) / 4])
   u32 npages = HX(0x14), shift = HX(0x2c), nobj = HX(0x44); u8 *imp = h + HX(0x70);
   if (h[0] != 'L' || h[1] != 'X') die("not an LX module");
   for (u32 i = 1; i <= HX(0x74); i++) { if (imp[1] == 'D') kmod_dos = i; else kmod_kee = i; imp += 1 + imp[0]; }
   for (u32 i = 0; i < nobj; i++) {
      u32 *o = (u32 *)(h + HX(0x40) + 24 * i); u8 *m = alloc(o[0]); memset(m, 0, o[0]); obj_base[i + 1] = (u32)m;
      for (u32 p = 0; p < o[4]; p++) {
         u8 *pe = h + HX(0x48) + 8 * (o[3] - 1 + p); u32 off = *(u32 *)pe, sz = *(u16 *)(pe + 4), fl = *(u16 *)(pe + 6);
         if (fl != 0 && fl != 3) die("page type %d", fl);
         if (fl == 0) { if (p * 4096 + sz > o[0]) sz = o[0] - p * 4096; memcpy(m + p * 4096, f + HX(0x80) + (off << shift), sz); }
      }
      if (i < 2) { obj_sel[i + 1] = i ? 0x38 : 0x30; setsel(obj_sel[i + 1], (u32)m, o[0], i ? 0x9A : 0x92, 0); } else obj_sel[i + 1] = 0x08;
      pr("SIM: object %d at %x size %x\n", i + 1, (u32)m, o[0]);
   }
   drv_ds = 0x30; drv_cs = 0x38;
   for (u32 i = 0; i < nobj; i++) {
      u32 *o = (u32 *)(h + HX(0x40) + 24 * i);
      for (u32 p = 0; p < o[4]; p++) {
         u32 *fp = (u32 *)(h + HX(0x68)) + o[3] - 1 + p; u8 *r = h + HX(0x6c) + fp[0], *e = h + HX(0x6c) + fp[1]; (void)npages;
         while (r < e) {
            u8 s = r[0], fl = r[1]; int n = 1; short so = 0; u32 ob, off = 0, sel, linr; r += 2;
            if (s & 0x20) n = *r++; else { so = *(short *)r; r += 2; }
            ob = *r++; if (fl & 0x40) die("fixup flags");
            if ((fl & 3) == 0) {
               if ((s & 15) != 2) { if (fl & 0x10) { off = *(u32 *)r; r += 4; } else { off = *(u16 *)r; r += 2; } }
               linr = obj_base[ob] + off; sel = obj_sel[ob]; if (ob > 2) off = linr;
            } else {
               u32 ord; if (fl & 0x80) ord = *r++; else { ord = *(u16 *)r; r += 2; }
               if (ob == kmod_kee) { linr = off = kee_addr(ord); sel = 0x08; }
               else if (ord == 370) { linr = off = 0x10; sel = 0; }
               else { u32 x = dos_fp(ord); sel = x >> 16; off = x & 0xffff; linr = 0; }
            }
            if (fl & 4) { u32 add; if (fl & 0x20) { add = *(u32 *)r; r += 4; } else { add = *(u16 *)r; r += 2; } off += add; linr += add; }
            for (int k = 0; k < n; k++) {
               short a = (s & 0x20) ? ((short *)r)[k] : so; u8 *t = (u8 *)obj_base[i + 1] + p * 4096 + a;
               switch (s & 15) {
               case 2: *(u16 *)t = sel; break;
               case 3: *(u16 *)t = off; *(u16 *)(t + 2) = sel; break;
               case 5: *(u16 *)t = off; break;
               case 6: *(u32 *)t = off; *(u16 *)(t + 4) = sel; break;
               case 7: *(u32 *)t = linr; break;
               case 8: *(u32 *)t = linr - ((u32)t + 4); break;
               default: die("fixup source %d", s & 15);
               }
            }
            if (s & 0x20) r += 2 * n;
         }
      }
   }
}

/* ===== the tests ===== */
static u8 mymac[6];
static u32 rx_n, rx_bad, rx_expect, rx_gaps, rx_bcast, rx_mcast, rx_other, last_type, last_len, ctl_a, ctl_b, ctl_c, tx_in_ind, frames;
static u8 last[1600]; static u32 fails;
static void check(int ok, const char *what) { pr(ok ? "  ok    %s\n" : "  FAIL  %s\n", what); if (!ok) fails++; }

static int transmit_(const u8 *f, u32 n);
static int transmit(const u8 *f, u32 n) { int r = transmit_(f, n); if (r == MAC32_BUSY) busied = 1; return r; }
static int transmit_(const u8 *f, u32 n)
{
   static u8 b[1600]; int r; memcpy(b, f, n); r = card->ops->transmit(card, b, n); if (memcmp_(b, f, n)) die("transmit changed the frame"); memset(b, 0xEE, n); return r;
}
/* test frame: ethertype 88B5, type, seq (4), length (2), pattern */
static u32 mk(u8 *f, const u8 *dst, u8 type, u32 seq, u32 len)
{
   memcpy(f, dst, 6); memcpy(f + 6, mymac, 6); f[12] = 0x88; f[13] = 0xB5; f[14] = type; *(u32 *)(f + 15) = seq; *(u16 *)(f + 19) = len;
   for (u32 i = 21; i < len; i++) f[i] = (u8)(seq * 7 + i);
   return len;
}
static const u8 peer[6] = { 0x02, 0, 0, 0, 0, 1 }, bc[6] = { 255, 255, 255, 255, 255, 255 };

static void rx_frame(u8 *d, u32 n)
{
   frames++;
   if (d[0] & 1) { if (!memcmp_(d, bc, 6)) rx_bcast++; else rx_mcast++; } else if (memcmp_(d, mymac, 6)) rx_other++;
   if (d[12] == 0x88 && d[13] == 0xB5) {
      u32 seq = *(u32 *)(d + 15), l = *(u16 *)(d + 19), i;
      last_type = d[14]; last_len = l; memcpy(last, d, n);
      if (n != (l < 60 ? 60 : l)) rx_bad++;
      else for (i = 21; i < l; i++) if (d[i] != (u8)(seq * 7 + i)) { rx_bad++; break; }
      if (d[14] == 'D') { rx_n++; if (seq != rx_expect) rx_gaps += seq - rx_expect; rx_expect = seq + 1; if (tx_in_ind) ctl('A', seq, 64); }
      if (d[14] == 'S') { ctl_a = *(u32 *)(d + 21); ctl_b = *(u32 *)(d + 25); ctl_c = *(u32 *)(d + 29); rx_bad = 0; }
   }
}
static int waitfor(volatile u32 *v, u32 want, u32 ms) { u32 t = ticks; sti(); while (*v != want) { hooks(); if (ticks - t > ms) return 0; asm("hlt"); } return 1; }
static u32 ctl(u8 type, u32 seq, u32 len) { static u8 f[1600]; mk(f, peer, type, seq, len); return transmit(f, len); }

static char text[8192];
static void status(void)
{
   u32 n = 0, k; static u8 buf[512];
   do { *(u32 *)(RP + 14) = (u32)buf; *(u16 *)(RP + 18) = 500; *(u16 *)(RP + 24) = 3; if (strat(4) != 0x100) die("READ"); k = *(u16 *)(RP + 18); memcpy(text + n, buf, k); n += k; } while (k);
   text[n] = 0; *(u16 *)(RP + 13) = 3; strat(0x0E); pr("---- status\n%s----\n", text);
}
static const char *find(const char *k) { for (char *p = text; *p; p++) { const char *q = k; char *r = p; while (*q && *r == *q) q++, r++; if (!*q) return r; } return ""; }
static int is(const char *k, const char *v) { const char *p = find(k); while (*v && *p == *v) p++, v++; return !*v; }
static const char *arg(const char *c, const char *k) { for (; *c; c++) { const char *p = c, *q = k; while (*q && *p == *q) p++, q++; if (!*q) return p; } return 0; }
#define REG(o) (*(volatile u32 *)(bar0 + (o)))

static void tests(int linktest)
{
   static u8 f[1600]; u32 i, ok, n, r, t;
   static const u8 mcg[6] = { 1, 0, 0x5e, 1, 2, 3 };

   pr("SIM: echo, every length\n");
   for (n = 21, ok = 1; n <= 1514 && ok; n += (n < 80 || n > 1500) ? 1 : 31) {
      mk(f, peer, 'E', n * 3, n); last_type = 0; rx_bad = 0;
      if (transmit(f, n) || !waitfor(&last_type, 'e', 2000) || rx_bad || memcmp_(last + 15, f + 15, n - 15)) { pr("  length %d type %x bad %d\n", n, last_type, rx_bad); ok = 0; }
   }
   check(ok, "echoed frames come back intact");
   n = card->stats.tx_err; check(transmit(f, 13) == MAC32_OK && transmit(f, 1515) == MAC32_OK && card->stats.tx_err == n + 2, "bad lengths are dropped and counted");

   pr("SIM: receive burst\n");
   rx_n = rx_bad = rx_expect = rx_gaps = 0; ctl('B', 5000, 64); waitfor(&rx_n, 5000, 20000);
   check(rx_n == 5000 && !rx_bad && !rx_gaps, "5000 frames in order, none lost, none damaged");
   pr("  frames %d bad %d gaps %d irqs %d defers %d largest batch %d\n", rx_n, rx_bad, rx_gaps, irqs_ours, defer_runs, maxbatch);
   rx_n = rx_bad = rx_expect = rx_gaps = 0; tx_in_ind = 1; ctl('B', 1000, 64); waitfor(&rx_n, 1000, 20000); tx_in_ind = 0;
   check(rx_n == 1000 && !rx_bad, "transmit from inside rx_deliver");
   ctl_a = 0; ctl('a', 0, 64); waitfor(&ctl_a, 1000, 3000); check(ctl_a == 1000, "all 1000 answers arrived");

   pr("SIM: the stack has no buffers\n");
   n = card->stats.rx_nobuf; rx_n = 0; starve = 1; ctl('B', 300, 64); delay_ms(1000); starve = 0; check(rx_n == 0 && card->stats.rx_nobuf >= n + 300, "dropped and counted");
   rx_n = rx_bad = rx_expect = rx_gaps = 0; ctl('B', 500, 64); waitfor(&rx_n, 500, 5000); check(rx_n == 500 && !rx_bad, "receives again");

   pr("SIM: filters\n");
   #define MODE(x, cnt) do { filter = x; nmc = cnt; card->ops->set_rx_mode(card); delay_ms(1200); rx_mcast = rx_bcast = rx_other = 0; } while (0)   /* QEMU's e1000 stops receiving for a second after a change of RCTL */
   #define MCS() do { mk(f, peer, 'M', 1, 64); memcpy(f + 21, mcg, 6); transmit(f, 64); delay_ms(150); } while (0)
   MODE(3, 0); MCS(); check(rx_mcast == 0, "multicast not asked for is dropped");
   memcpy(mcl[1], mcg, 6); mcl[0][0] = 1; MODE(7, 2); MCS(); check(rx_mcast == 1, "multicast list");
   mcl[1][5]++; MODE(7, 2); MCS(); check(rx_mcast == 0, "another group");
   MODE(7, 40); MCS(); check(rx_mcast == 1, "a list too long means all multicast");
   MODE(3 | MAC32_F_ALLMULTI, 0); MCS(); check(rx_mcast == 1, "all multicast");
   MODE(3, 0); ctl('U', 1, 64); delay_ms(100); check(rx_other == 0, "unicast for another station is dropped");
   MODE(3 | MAC32_F_PROMISC, 0); ctl('U', 1, 64); delay_ms(100); check(rx_other == 1, "promiscuous mode");
   MODE(1, 0); ctl('U', 1, 64); ctl('b', 1, 64); delay_ms(150); check(rx_bcast == 0 && rx_other == 0, "filter without broadcast");
   MODE(3, 0); ctl('b', 1, 64); delay_ms(100); check(rx_bcast == 1, "broadcast");

   pr("SIM: set_station_addr\n");
   { static u8 na[6] = { 2, 0x11, 0x22, 0x33, 0x44, 0x55 }, old[6]; memcpy(old, mymac, 6);
     check(card->ops->set_station_addr(card, bc) == -1, "a group address is refused");
     r = card->ops->set_station_addr(card, na); memcpy(mymac, na, 6); delay_ms(50); last_type = 0; ctl('E', 5, 100);
     check(r == 0 && waitfor(&last_type, 'e', 1000) && !memcmp_(last, na, 6) && !memcmp_(card->cur_addr, na, 6) && memcmp_(card->perm_addr, na, 6), "unicast to the new address arrives");
     card->ops->set_station_addr(card, old); memcpy(mymac, old, 6); delay_ms(50); }

   pr("SIM: transmit flood\n");
   ctl_a = ctl_b = ctl_c = 0; ctl('Z', 0, 64); delay_ms(50); u32 full = 0; t = ticks;
   for (i = 0; i < 5000; ) { u32 l = 64 + (i * 37) % 1450; mk(f, peer, 'F', i, l); r = transmit(f, l); if (r == (u32)MAC32_BUSY) { full++; hooks(); asm("hlt"); continue; } if (r) break; i++; }
   t = ticks - t; delay_ms(300); ctl('S', 0, 64); waitfor(&ctl_a, 5000, 5000);
   check(i == 5000 && ctl_a == 5000 && !ctl_b && !ctl_c, "5000 frames of mixed length arrive intact and in order");
   pr("  sent %d, received %d, damaged %d, out of order %d, busy %d, %d ms\n", i, ctl_a, ctl_b, ctl_c, full, t);

   pr("SIM: no room, then room (transmitter stopped behind the driver's back)\n");
   readies = 0; REG(0x400) &= ~2u;
   for (i = 0; i < 1000 && !(r = ctl('x', i, 64)); i++) ;
   check(i == 255 && r == (u32)MAC32_BUSY, "a full ring answers MAC32_BUSY"); n = irqs_ours; delay_ms(1000);
   check(readies == 0 && irqs_ours - n < 20, "no tx_ready and no interrupt storm while nothing moves"); pr("  interrupts %d\n", irqs_ours - n);
   ready_send = 1; ctl('a', 0, 64); /* BUSY again */ REG(0x400) |= 2; REG(0x3818) = REG(0x3818); delay_ms(100);
   check(readies == 1, "tx_ready once there is room"); ctl_a = 0; ctl('a', 0, 64); waitfor(&ctl_a, 1, 2000); check(ctl_a == 1, "the frame sent from inside tx_ready arrived");
   check((REG(0xD0) & 1) == 0, "the transmit interrupt is off again");
   readies = 0; REG(0x400) &= ~2u; for (i = 0; i < 1000 && !ctl('x', i, 64); i++) ;
   delay_ms(9000); status(); check(is("watchdog=", "1") && readies == 1, "the watchdog resets the adapter and calls tx_ready");
   last_type = 0; ctl('E', 9, 700); check(waitfor(&last_type, 'e', 3000), "traffic after the watchdog");

   pr("SIM: reset under traffic\n");
   ctl('B', 300, 64); card->ops->reset(card); delay_ms(4000);
   last_type = 0; ctl('E', 6, 1000); check(waitfor(&last_type, 'e', 3000), "traffic after the reset"); status(); check(is("resets=", "2 "), "one reset");

   pr("SIM: close, open\n");
   card->ops->close(card); n = frames; ctl('b', 1, 64); delay_ms(100); check(ctl('E', 1, 64) == (u32)MAC32_NOLINK && frames == n, "closed: nothing in, nothing out");
   n = links; check(card->ops->open(card) == 0, "open again"); delay_ms(1300); check(links == n + 1 && link_up, "the link is told once after open");
   last_type = 0; ctl('E', 7, 1000); check(waitfor(&last_type, 'e', 3000), "traffic");

   if (linktest) {
      pr("SIM: cable\n"); n = links;
      ctl('L', 0, 64); delay_ms(1200); status(); check(links == n + 1 && !link_up && link_bps == 0, "the stack hears of the link loss"); check(is("resets=", "2 "), "an idle cable pull needs no reset");
      check(ctl('E', 7, 100) == (u32)MAC32_NOLINK, "transmit answers MAC32_NOLINK");
      delay_ms(6000); check(links == n + 2 && link_up && link_bps == 1000000000, "and of its return"); last_type = 0; ctl('E', 8, 100); check(waitfor(&last_type, 'e', 3000), "traffic after the cable is back");
   }
}

int main(u32 *mb)
{
   u32 *mod = (u32 *)mb[6], i; const char *cmd = (const char *)mb[4];
   setsel(0x08, 0, 0, 0x9A, 0xC); setsel(0x10, 0, 0, 0x92, 0xC); setsel(STKSEL, (u32)simstack, 65536, 0x92, 0);
   setsel(SIMCS, (u32)sim16_start, 0x400, 0x9A, 0); setsel(SIMDS, (u32)sim16_data, 24576, 0x92, 0);
   sel_lim[1] = sel_lim[2] = 0xffffffff; load_gdt(); intr_init();
   if (mb[5] < 2) die("need two modules: driver, PROTOCOL.INI");
   ini = (const char *)mod[4]; inilen = mod[5] - mod[4];
   load((u8 *)mod[0]);
   if (arg(cmd, "svc10")) { svc.size = 100; svc.version = 0x100; old_pm = 1; svc.pci_next = (void *)s_not10; svc.irq_attach_msi = (void *)s_not10; }
   if (arg(cmd, "inst2")) inst = 2;
   msi_mode = arg(cmd, "msidead") ? 2 : arg(cmd, "nomsi") ? 0 : 1;
   sti();

   memcpy(sim16_data + 0x80, "E1KEM32.OS2\0", 14); *(u32 *)(RP + 18) = (SIMDS << 16) | 0x80; *(u32 *)(RP + 14) = (SIMCS << 16) | off_devhlp;
   i = strat(0); check(i == 0x100 && card && card->svc == &svc, "INIT registers with MAC32$"); if (fails) quit(0);
   check(!memcmp_((u8 *)sel_base[drv_ds >> 3] + 10, inst == 2 ? "E1KEM2$ " : "E1KEM$  ", 8), "the device has the name of the card");
   u32 tk = 0, cmd0 = 0; if (arg(cmd, "taken")) {          /* the adapter looks as if the first copy runs it */
      for (u32 l = 0; l < 0x400; l++) if (cfg(l, 0) == 0x10D38086) tk = l;
      if (!tk) die("no 82574L"); u32 b = cfg(tk, 0x10) & ~15u; cfgw(tk, 4, cfg(tk, 4) | 6);
      *(volatile u32 *)(b + 0x2808) = 4096; *(volatile u32 *)(b + 0x3808) = 4096; *(volatile u32 *)(b + 0x400) = 2; *(volatile u32 *)(b + 0x100) = 2; *(volatile u32 *)(b + 0xD0) = 4; cmd0 = cfg(tk, 4); }
   #define FILL() { u32 sp; asm volatile("movl %%esp,%0" : "=r"(sp)); cli(); memset(simstack, 0x5A, sp - (u32)simstack - 128); sti(); }
   #define USED(w) { for (i = 0; i < 65536 && simstack[i] == 0x5A; i++) ; pr("SIM: stack used " w ": %d bytes\n", 65536 - 16 - i); }
   FILL(); i = strat(0x1F); check(i == 0x100, "INITCOMPLETE"); USED("by bring-up");
   if (arg(cmd, "noadapter")) { check(unregistered == 1 && !dmalive && !maps, "without an adapter: unregistered, nothing left behind"); status();
      check(is("LASTERR=", tk ? "another copy" : inst == 2 ? "no adapter for this" : "no supported"), "the status text can be read and says why");
      if (tk) { u32 b = cfg(tk, 0x10) & ~15u; check(cfg(tk, 4) == cmd0 && *(volatile u32 *)(b + 0x100) == 2 && *(volatile u32 *)(b + 0xD0) == 4 && *(volatile u32 *)(b + 0x2808) == 4096, "the first copy's adapter was not touched"); } check(!kmaps, "its buffers are unmapped");
      memcpy(sim16_data + 0x100, "reset\r\nr 00008\r\n", 16); *(u32 *)(RP + 14) = (u32)sim16_data + 0x100; *(u16 *)(RP + 18) = 16; *(u16 *)(RP + 24) = 4; check(strat(8) == 0x100, "a command does no harm");
      check(strat(0x1C) == 0x100, "SHUTDOWN"); quit(!fails); }
   { const char *w = inst == 2 ? "L E1KEM2$: E1KEM32 " : "L E1KEM$: E1KEM32 "; u32 q = 0; for (u32 k = 0; k < logn && !q; k++) { u32 j = 0; while (w[j] && logbuf[k + j] == w[j]) j++; q = !w[j]; } check(q, "the log has the start-up line under the card's name"); }
   check(!unregistered && card->max_frame == 1514 && card->media == MAC32_MEDIA_ETHER, "mac32_init");
   bar0 = cfg(devs[0][1], 0); for (i = 0; i < ndevs; i++) if ((devs[i][0] & 0xffff) == 0x8086) { u32 id = devs[i][0] >> 16; if (id == 0x100E || id == 0x100C || id == 0x100F || id == 0x10D3) bar0 = cfg(devs[i][1], 0x10) & ~15u; }
   memcpy(mymac, card->cur_addr, 6);
   status(); check(is("STATE=", "10 READY"), "adapter ready"); if (fails) quit(0);
   delay_ms(300); check(!links && !frames, "nothing reaches the stack before open");
   filter = 3; check(card->ops->open(card) == 0, "open"); is_open = 1; card->ops->set_rx_mode(card);
   { u32 t = ticks; while (!link_up && ticks - t < 15000) delay_ms(100); pr("SIM: link after %d ms\n", ticks - t); }
   check(link_up && link_bps == 1000000000, "link told: up, 1 Gbit/s"); delay_ms(1200);
   FILL();
   if (arg(cmd, "basic")) {
      static u8 f[1600]; u32 k, ok = 1;
      for (k = 0; k < 40 && ok; k++) { mk(f, peer, 'E', k, 60 + 36 * k); last_type = 0; rx_bad = 0; ok = !transmit(f, 60 + 36 * k) && waitfor(&last_type, 'e', 2000) && !rx_bad; }
      check(ok, "echo"); status();
   } else
      tests(arg(cmd, "linktest") != 0);
   { const char *want = arg(cmd, "expect="); status(); if (msi_mode == 2 && !arg(cmd, "svc10")) check(!msi_on && irqs_ours > 0, "interrupts on the line after the dead MSI");
      if (want) { u32 q = 0; for (char *p = text; *p && !q; p++) { const char *a = want; char *b = p; while (*a && *a != ',' && *a == *b) a++, b++; if (!*a || *a == ',') q = 1; } check(q, want); } }
   USED("while running, harness included"); status();
   pr("SIM: irqs %d (MSI %d) not-ours %d defers %d frames %d, largest batch %d\n", irqs_ours, msis, irqs_not, defer_runs, frames, maxbatch);
   check(strat(0x10) == 0x8103, "an IOCtl is refused");
   check(strat(0x1C) == 0x100, "SHUTDOWN"); i = irqs_ours; delay_ms(200); check(i == irqs_ours && !tmr_fn, "silent after it");
   quit(!fails); return 0;
}
