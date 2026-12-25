/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * sim.c - runs the real E1000EM.OS2 binary without OS/2.
 *
 * A multiboot kernel for QEMU: loads the LX module and applies its fixups, provides the DevHlp, KEE and 16-bit DOSCALLS
 * services it imports, plays CONFIG.SYS (INIT, PROTMAN$ registration, PROTOCOL.INI, INITCOMPLETE), then binds as a 16-bit
 * NDIS 2.0.1 protocol and exchanges frames with tests/sim/peer.py. Runs at CPL 0 throughout, on one CPU, without paging.
 */
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
#define NULL ((void *)0)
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
static u16 irq_off[16], timer_off; static u8 irq_shared[16];
static u32 hook_off, hook_armed; static u32 hook_runs, hook_refused;
static u32 irqs_ours, irqs_not, eois;
struct regs { u32 gs, fs, es, ds, edi, esi, ebp, esp, ebx, edx, ecx, eax, no, eip, cs, efl; };
static u32 drv16(u16 off) { struct r16 r = { 0x5555, drv_ds, drv_ds }; return call16((drv_cs << 16) | off, NULL, 0, &r); }

static u32 iflag(void) { u32 e; asm volatile("pushfl; popl %0" : "=r"(e)); return e & 0x200; }
void isr_c(struct regs *r)
{
   u32 no = r->no & 0xff;
   if (no < 32) {
      if (r->no & 0x100) die("exception %d err %x at %x:%x eax %x", no, r->eip, r->efl, r->cs, r->eax);
      die("exception %d at %x:%x eax %x ebx %x ecx %x", no, r->cs, r->eip, r->eax, r->ebx, r->ecx);
   }
   no -= 32;
   if (no == 0) {
      ticks++;
      outb(0x20, 0x20);
      if ((ticks & 31) == 0) { MS = ticks; if (timer_off) drv16(timer_off); }
      return;
   }
   if (irq_off[no]) {
      u32 e = eois;
      if (irq_shared[no]) sti();                /* the kernel calls a shared handler with interrupts on */
      u32 cf = drv16(irq_off[no]) & 0x10000, i = iflag(); cli();
      if (!cf && i) die("handler returned with interrupts on after its EOI");
      if (cf) { irqs_not++; if (no >= 8) outb(0xA0, 0x20); outb(0x20, 0x20); }
      else { irqs_ours++; if (eois != e + 1) die("interrupt claimed with %d EOIs", eois - e); }
      return;
   }
   if (no >= 8) outb(0xA0, 0x20);
   outb(0x20, 0x20);
}

static void hooks(void)
{
   while (hook_armed) { hook_armed = 0; hook_runs++; drv16(hook_off); sti(); }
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
static int kee_block(u32 id, u32 ms, u32 fl, void *p, u32 *rd)
{
   u32 t = ticks; (void)id; (void)fl; (void)p; (void)rd;
   u32 e; asm volatile("pushfl; popl %0" : "=r"(e)); if (!(e & 0x200)) die("KernBlock with interrupts off");
   while (ticks - t < ms) asm("hlt");
   return 640;
}
static int kee_wakeup(void) { return 0; }
static void kee_nop(void) {}
static int kee_vmalloc(u32 size, u32 flags, void **la, void **pa, u16 *sel)
{
   (void)sel;
   if (flags & 0x800) return 87;                 /* no high memory support: exercises the fallback */
   if (flags & 0x10) { *la = *(void **)pa; return 0; }
   *la = alloc(size); return 0;
}
static int kee_vmfree(void *p) { (void)p; return 0; }
static int kee_lock(u32 fl, void *l, u32 sz, void *lk, void *pl, u32 *n) { (void)fl; (void)lk; (void)pl; (void)n; pr("SIM: lock %x+%x\n", l, sz); return 0; }
static int kee_l2p(void *l, u32 sz, u32 *pl, u32 *n) { pl[0] = (u32)l; pl[1] = sz; *n = 1; return 0; }
static u32 kee_sel2flat(u32 fp) { (void)fp; return 0; }  /* no SAS: the driver finds no RESMGR$ / ACPICA$ */

/* ---- DevHlp ---- */
struct dregs { u32 es, ds, edi, esi, ebp, esp, ebx, edx, ecx, eax, efl; };
static int next_sel = 0x40;
static u32 psel_base, psel_n;
void devhlp_c(struct dregs *r)
{
   int cf = 0; u32 s, i;
   if ((r->ds & 0xffff) != drv_ds || (r->es & 0xffff) != drv_ds) die("DevHlp %x: ds %x es %x", r->edx, r->ds, r->es);
   switch (r->edx & 0xff) {
   case 0x1B: i = r->ebx & 0xffff; irq_off[i] = r->eax; irq_shared[i] = r->edx >> 8; irq_enable(i, 1); if (i > 7) irq_enable(2, 1); pr("SIM: SetIRQ %d\n", i); break;
   case 0x1C: i = r->ebx & 0xffff; irq_enable(i, 0); irq_off[i] = 0; break;
   case 0x1D: timer_off = r->eax; break;
   case 0x1E: timer_off = 0; break;
   case 0x2D: for (i = 0; i < (r->ecx & 0xffff); i++) { if (i >= 16) die("too many selectors"); ((u16 *)lin((r->es << 16) | (u16)(r->edi + 2 * i)))[0] = next_sel; next_sel += 8; } break;
   case 0x2E: s = r->esi & 0xffff; psel_base = (r->eax << 16) | (r->ebx & 0xffff); psel_n++;
              if (!(r->ecx & 0xffff)) die("PhysToGDT length 0");
              setsel(s, psel_base, r->ecx & 0xffff, 0x92, 0); break;
   case 0x31: i = r->eax & 0xff; eois++; if (iflag()) die("EOI with interrupts on"); if (i >= 8) outb(0xA0, 0x20); outb(0x20, 0x20); break;
   case 0x5B: r->eax = lin((r->eax << 16) | (r->esi & 0xffff)); break;
   case 0x5C: setsel(r->eax & 0xffff, r->ebx, r->ecx, 0x92, 0); break;
   case 0x63: hook_off = r->eax & 0xffff; r->eax = 0x1234; break;
   case 0x65: if (r->ebx != 0x1234 || r->ecx != 0xffffffff) die("ArmCtxHook handle"); if (hook_armed) { cf = 1; hook_refused++; } hook_armed = 1; break;
   default: die("DevHlp %x", r->edx & 0xff);
   }
   r->efl = (r->efl & ~1u) | cf;
   r->edx = 0xD00D0000 | (r->edx & 0xff); if ((u8)r->edx != 0x5B) r->ecx = 0xC0C0C0C0;   /* not preserved */
}

/* ---- requests to the driver's two devices ---- */
#define RP ((u8 *)sim16_data)                    /* request packet */
static u32 hdr2;                                 /* offset of the second header */
static u16 strat(u32 hdr, u8 cmd)
{
   struct r16 r = { 0, SIMDS, 0x5550 & 0 };
   u16 off = *(u16 *)(sel_base[drv_ds >> 3] + hdr + 6);
   r.ds = drv_ds; RP[0] = 40; RP[2] = cmd; RP[3] = RP[4] = 0;
   call16((drv_cs << 16) | off, NULL, 0, &r); sti();
   return *(u16 *)(RP + 3);
}

/* ---- files and Protocol Manager ---- */
static const char *ini; static u32 inipos, inilen;
static u32 cct_fp; static char banner[2048]; static u32 nbanner;
extern u32 rx_chain(u8 *a); extern void rx_complete(void);
static u32 A32(u8 *a, int o) { return *(u32 *)(a + o); }
static u32 A16(u8 *a, int o) { return *(u16 *)(a + o); }
u32 dos_c(u8 *st)
{
   u32 idx = A16(st, 0); u8 *a = st + 6;         /* pascal: the last argument is at the lowest address */
   switch (idx) {
   case 0: {
      char *name = (char *)lin(A32(a, 22)); u16 *ph = (u16 *)lin(A32(a, 18)), *act = (u16 *)lin(A32(a, 14));
      *act = 1;
      if (streq(name, "E1KHLP$")) { u8 save[64]; memcpy(save, RP, 64); strat(0, 0x0D); memcpy(RP, save, 64); *ph = 5; return 0; }
      if (streq(name, "\\DEV\\PROTMAN$")) { *ph = 6; return 0; }
      if (streq(name, "\\IBMCOM\\PROTOCOL.INI")) { *ph = 7; inipos = 0; return 0; }
      pr("SIM: DosOpen %s\n", name); return 110; }
   case 1: if (A16(a, 0) == 5) { u8 save[64]; memcpy(save, RP, 64); strat(0, 0x0E); memcpy(RP, save, 64); } return 0;
   case 2: { u32 n = A16(a, 4); u8 *b = (u8 *)lin(A32(a, 6)); u16 *got = (u16 *)lin(A32(a, 0));
      if (A16(a, 10) != 7) die("DosRead handle"); if (n > inilen - inipos) n = inilen - inipos; memcpy(b, ini + inipos, n); inipos += n; *got = n; return 0; }
   case 3: { u32 n = A16(a, 4); memcpy(banner, (void *)lin(A32(a, 6)), n); banner[n] = 0; nbanner = n; *(u16 *)lin(A32(a, 0)) = n; return 0; }
   case 4: { u32 h = A16(a, 0), cat = A16(a, 2), fn = A16(a, 4);
      if (h == 6) { u8 *q = (u8 *)lin(A32(a, 6)); if (cat != 0x81 || fn != 0x58 || A16(q, 0) != 2) die("PROTMAN$ request"); cct_fp = A32(q, 4); *(u16 *)(lin(cct_fp) + 32) = 0x77; *(u16 *)(q + 2) = 0; return 0; }
      if (h == 5) { u8 save[64]; memcpy(save, RP, 64); RP[13] = cat; RP[14] = fn; strat(0, 0x10); memcpy(RP, save, 64); return 0; }
      die("DosDevIOCtl handle %d", h); }
   case 5: return rx_chain(a);
   case 6: rx_complete(); return 0;
   }
   die("16-bit API %d", idx); return 0;
}

/* ---- LX loader ---- */
static u32 obj_base[8], obj_sel[8], kmod_dos, kmod_kee;
static u32 kee_addr(u32 o)
{
   switch (o) {
   case 30: return (u32)kee_block; case 31: return (u32)kee_wakeup; case 40: return (u32)kee_to16; case 41: return (u32)kee_to32;
   case 42: case 43: return (u32)kee_nop; case 60: return (u32)kee_vmalloc; case 61: return (u32)kee_vmfree; case 62: return (u32)kee_lock;
   case 64: return (u32)kee_l2p; case 66: return (u32)kee_sel2flat; case 90: return (u32)sis;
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

/* ===== the protocol and the tests ===== */
#define PROT  (sim16_data + 0x100)               /* protocol tables in SIMDS */
#define TCB   (sim16_data + 0x400)
#define TXB   (sim16_data + 0x800)               /* data blocks */
#define MISC  (sim16_data + 0x300)
#define S16OFF(p) ((u16)((u8 *)(p) - sim16_data))
static u32 mac_ds, upp[7], sysreq; static u8 mymac[6], *sct, *sst;
static u32 held[512], nheld, hold_every, ind_calls, completes;
static u32 rx_n, rx_bad, rx_expect, rx_gaps, rx_bcast, rx_mcast, rx_other, last_type, last_len, ctl_a, ctl_b, ctl_c, in_ind, tx_in_ind;
static u8 last[1600]; static u32 fails;
static void check(int ok, const char *what) { pr(ok ? "  ok    %s\n" : "  FAIL  %s\n", what); if (!ok) fails++; }

static u32 mac(u32 fp, u16 *a, int n) { struct r16 r = { 0, SIMDS, SIMDS }; u32 v = call16(fp, a, n, &r) & 0xffff; return v; }
static u32 genreq(u16 op, u16 p1, u32 p2) { u16 a[7] = { 1, 0, p1, p2 >> 16, p2, op, mac_ds }; u32 r = mac(upp[1], a, 7); sti(); return r; }
static u32 release(u16 h) { u16 a[2] = { h, mac_ds }; return mac(upp[4], a, 2); }
static u32 ind_off(void) { u16 a[1] = { mac_ds }; return mac(upp[6], a, 1); }
static u32 ind_on(void) { u16 a[1] = { mac_ds }; return mac(upp[5], a, 1); }

/* frag: 0 immediate + physical blocks, 1 physical only, 2 GDT pointers */
static u32 transmit(const u8 *f, u32 n, int frag)
{
   static u32 rot; u8 *t = TCB, *b = TXB + (rot++ % 4) * 1600; u32 pos = 0, k, cnt = 0;
   u16 a[5] = { 1, 7, SIMDS, 0, mac_ds };
   memcpy(b, f, n);
   *(u16 *)t = 0; *(u32 *)(t + 2) = 0;
   if (frag == 0) { k = n < 40 ? n : 40; memcpy(MISC, f, k); *(u16 *)t = k; *(u32 *)(t + 2) = (SIMDS << 16) | S16OFF(MISC); pos = k; }
   while (pos < n) {
      u8 *d = t + 8 + 8 * cnt; k = cnt == 7 ? n - pos : (n - pos + 2) / 3; if (!k || k > n - pos) k = n - pos;
      d[0] = frag == 2 ? 2 : 0; d[1] = 0; *(u16 *)(d + 2) = k; *(u32 *)(d + 4) = frag == 2 ? ((SIMDS << 16) | S16OFF(b + pos)) : (u32)(b + pos); pos += k; cnt++;
   }
   *(u16 *)(t + 6) = cnt; a[3] = S16OFF(t);
   k = mac(upp[2], a, 5); if (!in_ind) sti();
   memset(b, 0xEE, n);                           /* the driver must be finished with it */
   return k;
}
/* test frame: ethertype 88B5, type, seq (4), length (2), pattern */
static u32 mk(u8 *f, const u8 *dst, u8 type, u32 seq, u32 len)
{
   memcpy(f, dst, 6); memcpy(f + 6, mymac, 6); f[12] = 0x88; f[13] = 0xB5; f[14] = type; *(u32 *)(f + 15) = seq; *(u16 *)(f + 19) = len;
   for (u32 i = 21; i < len; i++) f[i] = (u8)(seq * 7 + i);
   return len;
}
static const u8 peer[6] = { 0x02, 0, 0, 0, 0, 1 }, bc[6] = { 255, 255, 255, 255, 255, 255 };

u32 rx_chain(u8 *a)
{
   u32 rcb = lin(A32(a, 6)), h = A16(a, 10), n = A16(a, 12), id = A16(a, 14); u8 *ind = (u8 *)lin(A32(a, 2)); u8 *d;
   (void)ind; ind_calls++;
   if (id != 0x77 || A16(a, 0) != SIMDS) die("ReceiveChain arguments"); if (in_ind) die("nested indication");
   in_ind = 1;
   if (*(u16 *)rcb != 1 || *(u16 *)(rcb + 2) != n) die("RCB");
   lin(A32((u8 *)rcb, 4) + n - 1); d = (u8 *)lin(A32((u8 *)rcb, 4));
   if (d[0] & 1) { if (!memcmp_(d, bc, 6)) rx_bcast++; else rx_mcast++; } else if (memcmp_(d, mymac, 6)) rx_other++;
   if (d[12] == 0x88 && d[13] == 0xB5) {
      u32 seq = *(u32 *)(d + 15), l = *(u16 *)(d + 19), i;
      last_type = d[14]; last_len = l; memcpy(last, d, n);
      if (n != (l < 60 ? 60 : l)) rx_bad++;
      else for (i = 21; i < l; i++) if (d[i] != (u8)(seq * 7 + i)) { rx_bad++; break; }
      if (d[14] == 'D') { rx_n++; if (seq != rx_expect) rx_gaps += seq - rx_expect; rx_expect = seq + 1;
         if (tx_in_ind) { static u8 f[64]; mk(f, peer, 'A', seq, 64); transmit(f, 64, 0); } }
      if (d[14] == 'S') { ctl_a = *(u32 *)(d + 21); ctl_b = *(u32 *)(d + 25); ctl_c = *(u32 *)(d + 29); rx_bad = 0; }
      if (d[14] == 'D' && hold_every && seq % hold_every == 0) { held[nheld++] = h; in_ind = 0; return 1; }
   }
   in_ind = 0; return 0;
}
void rx_complete(void) { completes++; }

static int waitfor(volatile u32 *v, u32 want, u32 ms) { u32 t = ticks; sti(); while (*v != want) { hooks(); if (ticks - t > ms) return 0; asm("hlt"); } return 1; }
static int ctl(u8 type, u32 seq, u32 len) { static u8 f[1600]; mk(f, peer, type, seq, len); return transmit(f, len, 0); }

static char text[8192];
static void status(void)
{
   u32 n = 0, k; static u8 buf[512];
   do { *(u32 *)(RP + 14) = (u32)buf; *(u16 *)(RP + 18) = 500; *(u16 *)(RP + 24) = 3; strat(hdr2, 4); k = *(u16 *)(RP + 18); memcpy(text + n, buf, k); n += k; } while (k);
   text[n] = 0; *(u16 *)(RP + 13) = 3; strat(hdr2, 0x0E); pr("---- status\n%s----\n", text);
}
static const char *find(const char *k) { for (char *p = text; *p; p++) { const char *q = k; char *r = p; while (*q && *r == *q) q++, r++; if (!*q) return r; } return ""; }
static int is(const char *k, const char *v) { const char *p = find(k); while (*v && *p == *v) p++, v++; return !*v; }

static const char *arg(const char *c, const char *k) { for (; *c; c++) { const char *p = c, *q = k; while (*q && *p == *q) p++, q++; if (!*q) return p; } return 0; }

static void tests(int linktest)
{
   static u8 f[1600]; u32 i, ok, n, r, t;
   static const u8 mcg[6] = { 1, 0, 0x5e, 1, 2, 3 }, mc2[6] = { 1, 0, 0x5e, 1, 2, 4 };

   pr("SIM: echo, every length, all three block kinds\n");
   for (n = 21, ok = 1; n <= 1514 && ok; n += (n < 80 || n > 1500) ? 1 : 97) for (int k = 0; k < 3 && ok; k++) {
      mk(f, peer, 'E', n * 3 + k, n); last_type = 0; rx_bad = 0;
      r = transmit(f, n, k); if (r) { pr("transmit %d\n", r); ok = 0; }
      if (!waitfor(&last_type, 'e', 2000) || rx_bad || memcmp_(last + 15, f + 15, n - 15)) { pr("  length %d kind %d type %x bad %d\n", n, k, last_type, rx_bad); ok = 0; }
   }
   check(ok, "echoed frames come back intact");
   check(transmit(f, 13, 1) == 7 && transmit(f, 1515, 1) == 7, "frames shorter than 14 or longer than 1514 are refused");

   pr("SIM: receive burst\n");
   rx_n = rx_bad = rx_expect = rx_gaps = 0; hold_every = 0; ctl('B', 5000, 64); waitfor(&rx_n, 5000, 20000);
   check(rx_n == 5000 && !rx_bad && !rx_gaps, "5000 frames in order, none lost, none damaged");
   pr("  frames %d bad %d gaps %d irqs %d hooks %d\n", rx_n, rx_bad, rx_gaps, irqs_ours, hook_runs);
   rx_n = rx_bad = rx_expect = rx_gaps = 0; tx_in_ind = 1; ctl('B', 1000, 64); waitfor(&rx_n, 1000, 20000); tx_in_ind = 0;
   check(rx_n == 1000 && !rx_bad, "transmit from inside ReceiveChain");
   ctl_a = 0; ctl('a', 0, 64); waitfor(&ctl_a, 1000, 3000); check(ctl_a == 1000, "all 1000 answers arrived");

   pr("SIM: buffers lent to the protocol (WAIT_FOR_RELEASE)\n");
   rx_n = rx_bad = rx_expect = rx_gaps = 0; hold_every = 40; nheld = 0; ctl('B', 2000, 64); waitfor(&rx_n, 2000, 20000); hold_every = 0;
   check(rx_n == 2000 && !rx_bad && nheld == 50, "2000 frames with 50 buffers held");
   for (i = 0; i < nheld; i++) if (release(held[i])) fails++;
   check(release(0) == 7 && release(9999) == 7, "a bad request handle is refused");
   rx_n = rx_bad = rx_expect = rx_gaps = 0; hold_every = 1; nheld = 0; ctl('B', 400, 64); delay_ms(1500); n = rx_n;
   check(n == 372 - 256, "protocol holds everything: pool exhausted, frames dropped, no crash"); hold_every = 0; pr("  got %d held %d\n", n, nheld);
   for (i = 0; i < nheld; i++) release(held[i]);
   rx_n = rx_bad = rx_expect = rx_gaps = 0; ctl('B', 500, 64); waitfor(&rx_n, 500, 5000); check(rx_n == 500 && !rx_bad, "receives again after the release");

   pr("SIM: IndicationOff / IndicationOn\n");
   rx_n = rx_expect = rx_gaps = 0; ind_off(); asm volatile("pushfl; popl %0" : "=r"(r)); check(!(r & 0x200), "IndicationOff returns with interrupts off"); sti();
   ctl('B', 100, 64); delay_ms(500); check(rx_n == 0, "nothing indicated while off");
   ind_on(); sti(); waitfor(&rx_n, 100, 2000); check(rx_n == 100 && !rx_gaps, "queued frames delivered after IndicationOn");

   pr("SIM: filters\n"); /* QEMU's e1000 stops receiving for a second after a change of RCTL */
   rx_mcast = rx_bcast = rx_other = 0;
   memcpy(MISC + 64, mcg, 6); memcpy(MISC + 80, mc2, 6);
   #define MCS() do { mk(f, peer, 'M', 1, 64); memcpy(f + 21, mcg, 6); transmit(f, 64, 0); delay_ms(100); } while (0)
   MCS(); check(rx_mcast == 0, "multicast not asked for is dropped");
   r = genreq(8, 0, (SIMDS << 16) | S16OFF(MISC + 64)); delay_ms(50); MCS(); check(r == 0 && rx_mcast == 1, "AddMulticastAddress");
   check(genreq(8, 0, (SIMDS << 16) | S16OFF(MISC + 64)) == 7, "adding it twice is refused");
   r = genreq(8, 0, (SIMDS << 16) | S16OFF(MISC + 80)); r |= genreq(9, 0, (SIMDS << 16) | S16OFF(MISC + 64)); delay_ms(50); MCS(); check(r == 0 && rx_mcast == 1, "DeleteMulticastAddress");
   ctl('U', 1, 64); delay_ms(100); check(rx_other == 0, "unicast for another station is dropped");
   genreq(7, 7, 0); delay_ms(1200); ctl('U', 1, 64); delay_ms(100); check(rx_other == 1, "promiscuous mode"); 
   genreq(7, 1, 0); delay_ms(1200); rx_bcast = rx_other = 0; ctl('U', 1, 64); ctl('b', 1, 64); delay_ms(150); check(rx_bcast == 0 && rx_other == 0, "filter without broadcast");
   genreq(7, 3, 0); delay_ms(1200); ctl('b', 1, 64); delay_ms(100); check(rx_bcast == 1, "broadcast");

   pr("SIM: SetStationAddress\n");
   memcpy(MISC + 96, "\x02\x11\x22\x33\x44\x55", 6); memcpy(f + 100, mymac, 6);
   r = genreq(3, 0, (SIMDS << 16) | S16OFF(MISC + 96)); memcpy(mymac, MISC + 96, 6); delay_ms(50);
   last_type = 0; ctl('E', 5, 100); check(r == 0 && waitfor(&last_type, 'e', 1000) && !memcmp_(last, mymac, 6), "unicast to the new address arrives");
   memcpy(MISC + 96, f + 100, 6); memcpy(mymac, f + 100, 6); genreq(3, 0, (SIMDS << 16) | S16OFF(MISC + 96)); delay_ms(50);

   pr("SIM: transmit flood\n");
   ctl_a = ctl_b = ctl_c = 0; ctl('Z', 0, 64); delay_ms(50); u32 full = 0; t = ticks;
   for (i = 0; i < 5000; ) { u32 l = 64 + (i * 37) % 1450; mk(f, peer, 'F', i, l); r = transmit(f, l, i % 3); if (r == 6) { full++; hooks(); asm("hlt"); continue; } if (r) break; i++; }
   t = ticks - t; delay_ms(300); ctl('S', 0, 64); waitfor(&ctl_a, 5000, 5000);
   check(i == 5000 && ctl_a == 5000 && !ctl_b && !ctl_c, "5000 frames of mixed length arrive intact and in order");
   pr("  sent %d, received %d, damaged %d, out of order %d, ring-full answers %d, %d ms\n", i, ctl_a, ctl_b, ctl_c, full, t);

   pr("SIM: ResetMAC under traffic\n");
   rx_n = rx_bad = 0; ctl('B', 300, 64); check(genreq(6, 0, 0) == 0, "ResetMAC accepted"); delay_ms(4000);
   last_type = 0; ctl('E', 6, 1000); check(waitfor(&last_type, 'e', 3000), "traffic after the reset"); MCS(); status(); check(is("resets=", "1 "), "one reset");

   pr("SIM: transmitter stopped behind the driver's back\n");
   { volatile u32 *tctl; u32 b = 0; const char *p = find("BAR0="); for (i = 0; i < 8; i++) b = b * 16 + (p[i] <= '9' ? p[i] - '0' : p[i] - 'A' + 10);
     tctl = (volatile u32 *)(b + 0x400); *tctl &= ~2u; }
   for (i = 0; i < 1000 && !(r = ctl('x', i, 64)); i++) ;
   check(i == 255 && r == 6, "a full ring answers OUT_OF_RESOURCE"); delay_ms(9000); status(); check(is("watchdog=", "1"), "the watchdog resets the adapter");
   last_type = 0; ctl('E', 9, 700); check(waitfor(&last_type, 'e', 3000), "traffic after the watchdog");

   if (linktest) {
      pr("SIM: cable\n");
      ctl('L', 0, 64); delay_ms(1200); status(); check(is("LINK=", "down"), "link loss seen"); check(is("resets=", "2 "), "an idle cable pull needs no reset"); r = ctl('E', 7, 100); check(r == 0, "transmit without link is swallowed");
      delay_ms(6000); last_type = 0; ctl('E', 8, 100); check(waitfor(&last_type, 'e', 3000), "traffic after the cable is back");
   }
   check(completes > 0, "IndicationComplete called");
}

int main(u32 *mb)
{
   u32 *mod = (u32 *)mb[6], i; const char *cmd = (const char *)mb[4];
   setsel(0x08, 0, 0, 0x9A, 0xC); setsel(0x10, 0, 0, 0x92, 0xC); setsel(STKSEL, (u32)simstack, 65536, 0x92, 0);
   setsel(SIMCS, (u32)sim16_start, 0x400, 0x9A, 0); setsel(SIMDS, (u32)sim16_data, 24576, 0x92, 0);
   sel_lim[1] = sel_lim[2] = 0xffffffff; load_gdt(); intr_init();
   if (mb[5] < 2) die("need two modules: driver, PROTOCOL.INI");
   ini = (const char *)mod[4]; inilen = mod[5] - mod[4];
   load((u8 *)mod[0]); hdr2 = *(u16 *)sel_base[drv_ds >> 3];
   sti();

   /* CONFIG.SYS */
   *(u32 *)(RP + 14) = (SIMCS << 16) | off_devhlp; i = strat(0, 0); if (i != 0x100) die("helper INIT status %x", i);
   memcpy(sim16_data + 0x80, "E1000EM.OS2 /V\0", 16); *(u32 *)(RP + 18) = (SIMDS << 16) | 0x80; *(u32 *)(RP + 14) = (SIMCS << 16) | off_devhlp;
   i = strat(hdr2, 0); pr("%s", banner); pr("SIM: INIT status %x\n", i);
   if (arg(cmd, "noadapter")) { check(i & 0x8000 && !cct_fp, "without an adapter the driver refuses to load, unregistered"); quit(!fails); }
   check(i == 0x100, "INIT"); check(cct_fp != 0, "registered with PROTMAN$");
   { u32 sp; asm volatile("movl %%esp,%0" : "=r"(sp)); cli(); memset(simstack, 0x5A, sp - (u32)simstack - 128); sti(); }
   i = strat(hdr2, 0x1F); check(i == 0x100, "INITCOMPLETE");
   for (i = 0; i < 65536 && simstack[i] == 0x5A; i++) ; pr("SIM: stack used by bring-up: %d bytes\n", 65536 - 16 - i);
   status(); check(is("STATE=", "10 READY"), "adapter ready"); if (fails) quit(0);

   /* NETBIND */
   { u8 *c = (u8 *)lin(cct_fp); u8 *pc_ = PROT, *pl = PROT + 64; u32 *u; u16 a[7];
     sysreq = A32(c, 36); sct = (u8 *)lin(A32(c, 40)); sst = (u8 *)lin(A32(c, 44)); u = (u32 *)lin(A32(c, 48)); mac_ds = A16(c, 34);
     if (mac_ds != drv_ds) die("moduleDS"); for (i = 0; i < 7; i++) upp[i] = u[i]; memcpy(mymac, sct + 36, 6);
     memset(PROT, 0, 128); *(u16 *)pc_ = 64; *(u16 *)(pc_ + 34) = SIMDS; *(u32 *)(pc_ + 52) = (SIMDS << 16) | S16OFF(pl);
     u32 bad = (SIMCS << 16) | (u32)(dos_entries + 32 * 7 - sim16_start);
     for (i = 2; i < 8; i++) *(u32 *)(pl + 4 * i) = bad;
     *(u32 *)(pl + 20) = (SIMCS << 16) | (u32)(dos_entries + 32 * 6 - sim16_start); *(u32 *)(pl + 24) = (SIMCS << 16) | (u32)(dos_entries + 32 * 5 - sim16_start);
     a[0] = SIMDS; a[1] = S16OFF(pc_); a[2] = SIMDS; a[3] = S16OFF(MISC + 128); a[4] = 0; a[5] = 2; a[6] = mac_ds;
     i = mac(sysreq, a, 7); sti(); check(i == 0 && *(u32 *)(MISC + 128) == cct_fp, "BIND"); check(mac(sysreq, a, 7) == 0x20, "a second BIND is refused"); sti(); }
   check(genreq(7, 3, 0) == 0, "SetPacketFilter directed + broadcast");
   { u32 t = ticks; while (!is("LINK=", "1") && ticks - t < 15000) { delay_ms(500); u32 n; static u8 b[4096]; *(u32 *)(RP + 14) = (u32)b; *(u16 *)(RP + 18) = 4000; *(u16 *)(RP + 24) = 9; strat(hdr2, 4); n = *(u16 *)(RP + 18); memcpy(text, b, n); text[n] = 0; *(u16 *)(RP + 13) = 9; strat(hdr2, 0x0E); } pr("SIM: link after %d ms\n", ticks - t); }
   check(is("LINK=", "1000 full"), "gigabit full duplex link"); check(*(u32 *)(sct + 60) == 1000000000, "linkSpeed");
   { u32 sp; asm volatile("movl %%esp,%0" : "=r"(sp)); cli(); memset(simstack, 0x5A, sp - (u32)simstack - 128); sti(); }
   if (arg(cmd, "basic")) {
      static u8 f[1600]; u32 k, ok = 1; const char *want = arg(cmd, "expect=");
      for (k = 0; k < 40 && ok; k++) { mk(f, peer, 'E', k, 60 + 36 * k); last_type = 0; rx_bad = 0; ok = !transmit(f, 60 + 36 * k, 0) && waitfor(&last_type, 'e', 2000) && !rx_bad; }
      check(ok, "echo"); status();
      if (want) { u32 q = 0; for (char *p = text; *p && !q; p++) { const char *a = want; char *b = p; while (*a && *a != ',' && *a == *b) a++, b++; if (!*a || *a == ',') q = 1; } check(q, want); }
   } else
   tests(arg(cmd, "linktest") != 0);
   for (i = 0; i < 65536 && simstack[i] == 0x5A; i++) ; pr("SIM: stack used while running (harness included): %d bytes\n", 65536 - 16 - i);
   status();
   pr("SIM: irqs %d not-ours %d hooks %d arm-refused %d indications %d completes %d\n", irqs_ours, irqs_not, hook_runs, hook_refused, ind_calls, completes);
   strat(hdr2, 0x1C); i = irqs_ours; ctl('b', 1, 64); delay_ms(200); check(i == irqs_ours, "silent after shutdown");
   quit(!fails); return 0;
}
