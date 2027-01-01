/**************************************************************************
 * SPDX-FileCopyrightText: 2026 Michael Greene <mikeos2@gmail.com>
 * SPDX-License-Identifier: 0BSD
 *
 * mac32.h - MAC32: the 32-bit interface between a network MAC and the
 *           OS2TCPIP stack
 *
 * Purpose : The structures and calls a 32-bit MAC (a network adapter
 *           driver) and the stack share: struct mac32 (one per card),
 *           struct mac32_ops (the MAC's calls), struct mac32_svc (the
 *           stack's calls and the driver-shell services), the
 *           registration IOCtl and the two functions a MAC exports to
 *           the template header mac32hdr.asm. Compile-time checks fix
 *           every offset.
 * Exports : none (declarations)
 *
 * ========================================================================
 *
 *   This file is part of the os2tcpip project, a rebuild of the OS/2
 *   MPTN components with Open Watcom v2 (>29 Nov2026 snapshot),
 *   JWasm and JWlink. MAC32 is the project's own interface;
 *   this header and mac32hdr.asm are 0BSD so that a MAC under any
 *   licence can use them.
 *
 * ========================================================================
 *
 * Written with AI assistance (Claude Opus 5.5 by Anthropic) under the
 * direction and review of the maintainer. Built with Open Watcom 2.0 on
 * Linux, Windows XP and ArcaOS 5.1. Corrections are welcome.
 *
 * ========================================================================
 *
 * Notes:
 *
 *   Conventions
 *   - Ring 0, 32-bit flat code. Every call through these tables, and the
 *     two functions a MAC exports, is __cdecl (MAC32_CALL): arguments on
 *     the stack, the caller removes them, the result in EAX; EBX, ESI,
 *     EDI, EBP preserved; DS = ES = SS = flat on entry.
 *   - All pointers are flat. Code and data any call can reach must be
 *     resident. Our own drivers rely on the loader for that; it is not
 *     proven for every loader, and a MAC that locks its objects with
 *     KernVMLock in mac32_init does no harm.
 *   - Two stacks: mac32_init, the ops, poll and a defer run on a
 *     thread's kernel stack, 4 KB in all, on which rx_deliver runs the
 *     stack's input path and transmit from inside it; the handler and
 *     the timer run on the interrupt stack (8 KB, shared with all
 *     nested interrupts). Keep large buffers out of both.
 *   - KEE stays available to the MAC (KernBlock, KernSelToFlat,
 *     KernCopyIn, spinlocks, ...). struct mac32_svc offers what KEE has
 *     no 32-bit form of (interrupts, the timer, context hooks), PCI and
 *     the stack's own calls.
 *
 *   The life of a MAC
 *   1. INIT (ring 3): the template header opens \DEV\MAC32$ (our
 *      PROTMAN) and sends MAC32_IOC_REGISTER with the flat address of
 *      the MAC's mac32_card. The MAC has filled size, version, name and
 *      ops statically. PROTMAN checks them, sets svc and stack, and
 *      keeps the module's PROTOCOL.INI section for svc->ini_get. Without
 *      MAC32$, or when it refuses, INIT fails and the MAC is unloaded.
 *      A second card is a second DEVICE= line: PROTMAN writes NAME2$
 *      (NAME3$, ...) into m->name of the later loads, and the MAC's
 *      device gets that name, too. The MAC does nothing for it; it must
 *      only not count on m->name being the name it was built with.
 *      A name has 8 characters at most, with the $; a longer one is
 *      refused.
 *   2. INITCOMPLETE (ring 0): the template calls mac32_init(m, args):
 *      the MAC finds and sets up its card with svc (pci_find, mmio_map,
 *      dma_alloc, irq_attach) and fills perm_addr, cur_addr, max_frame
 *      and media. A result other than 0 makes the template call
 *      svc->unregister(m).
 *   3. Bind: when AFINETK binds the module (PROTOCOL.INI BINDINGS, as for
 *      NDIS 2), the stack calls ops->open, then transmit, set_rx_mode,
 *      ... ; the MAC calls rx_get / rx_put / rx_deliver and link.
 *   4. Every other request packet (OPEN, CLOSE, IOCTL, SHUTDOWN, ...)
 *      goes to mac32_strategy(m, rp) with a flat rp.
 *   5. SHUTDOWN (request 1Ch) comes only there, no op is called: stop the
 *      card, or it goes on writing received frames into memory during a
 *      warm restart.
 *
 *   Late calls
 *   - close, irq_detach, timer( 0 ) and unregister do not wait for a
 *     function that runs on the other CPU at that moment: the handler
 *     and the timer function can still be inside, or come once more,
 *     just after irq_detach or timer( 0 ) returned. So stop the card
 *     first and keep the memory they use. (Defers and the ops exclude
 *     each other by the driver lock: a defer is not inside when close
 *     runs, but an armed one can still come.) The stack takes rx_*,
 *     tx_ready and link after close.
 *   - Today the stack never calls close or reset.
 *
 *   Interrupts
 *   - Keep the handler short: acknowledge the card, stop it from
 *     interrupting (its interrupt mask), arm a defer (svc->defer) that
 *     does the work and lets the card interrupt again, and return.
 *     PROTMAN sends the EOI after the handler; the kernel's EOI runs
 *     with interrupts on, so a card that still interrupts nests one
 *     more interrupt per event on the same ring-0 stack (8 KB:
 *     TRAP 0008 when VTNET did its receive work and tx_ready in
 *     the handler, and also when it did none but kept interrupting).
 *
 *   Two CPUs
 *   - Interrupts off (cli) keeps out only this CPU's interrupt. The
 *     handler and the timer run beside anything; a defer, transmit (any
 *     CPU) and poll are kept apart today by the kernel's 16-bit driver
 *     lock (below), which is no promise to a MAC: guard the card's
 *     rings and the MAC's shared state with a KEE spinlock taken with
 *     interrupts off, and call the stack (rx_*, tx_ready, link) with
 *     the lock released. One defer
 *     function runs on one CPU at a time only if the MAC makes it so.
 *   - Call the stack (rx_*, tx_ready, link, get_filter, get_mclist) at
 *     task time only: from a defer, from poll or inside an op, never
 *     from the interrupt handler or the timer function. The stack's
 *     queues are guarded by interrupts off and the kernel's 16-bit
 *     driver lock (MAC32$ takes it around a defer function), and that
 *     lock does nothing at interrupt time: the other CPU can be in the
 *     same queue. (That lock does not guard
 *     the MAC: its handler and timer run without it.)
 *
 *   Receive
 *   - rx_get gives a buffer of at least max_frame bytes (the stack's
 *     mbuf cluster) and a handle; the MAC copies the frame in and calls
 *     rx_put( m, h, len ), or rx_free( m, h ) if it drops it. rx_deliver
 *     hands the queued frames to the stack: call it after each batch
 *     (16 frames or so) or at the end of a bounded pass (at most 256
 *     frames; the stack queues 512), and always bound a pass: a flood
 *     can keep the ring filled for ever.
 *   - From a defer, rx_deliver runs the stack's whole input path before
 *     it returns (since 2026-12-24; before, it only queued the frames):
 *     it can take long, and ops->transmit is called from inside it
 *     (answers, acknowledgements). Hold no lock, give the card its
 *     buffers back first.
 *   - A frame is Ethernet: 14-byte header, no CRC. Wifi MACs give their
 *     frames in the same form.
 *
 *   Transmit
 *   - ops->transmit( m, frame, len ) gets one whole frame (header, no
 *     CRC). 0: taken (copied or queued; the stack may reuse the buffer
 *     at once). MAC32_BUSY: no room; the MAC calls svc->tx_ready when
 *     there is room again. MAC32_NOLINK: dropped, no link.
 *   - The frame is read-only: it may be the stack's own buffer (it is
 *     for a frame in one piece). It must be unchanged when transmit
 *     returns, above all with MAC32_BUSY: the stack sends the same bytes
 *     again later. A MAC that builds another header (Wi-Fi) does so in
 *     its own memory.
 *   - svc->tx_ready means "there is room now", not "try again": the
 *     stack then calls transmit again soon, not from inside tx_ready,
 *     without checking anything itself. Call it after a MAC32_BUSY when the
 *     card has given room back, not on every pass: with the queue still
 *     full it is refused again, and the two go round in a loop that
 *     costs CPU time. A card may report sent frames in more than one
 *     way (Wi-Fi with aggregation: a block-ack notification, later than
 *     the answer to the send): count each that frees room.
 *   - It can be called on any CPU, also from inside svc->rx_deliver.
 *     It must not block. A MAC that finds its own lock
 *     taken by the same CPU returns MAC32_BUSY.
 *
 *   Counters
 *   - The MAC adds to m->stats; the stack only reads them (NETSTAT,
 *     SYSCTL). They are 64 bits; a read can be torn while the MAC adds,
 *     which a counter can live with. Adding is the MAC's: two CPUs that
 *     add to the same counter lose one, so add under the MAC's lock.
 *
 *   Firmware files (1.2)
 *   - Files can be read only at INIT, at ring 3, and mac32_init runs at
 *     ring 0. So the template reads them (MAC32_FIRMWARE equ 1 in
 *     mac32cfg.inc) and PROTMAN keeps them: the MAC names them in
 *     m->fw_name and takes them with svc->file_get, in mac32_init or
 *     later, also after a reset of the card. What it needs no more it
 *     gives back with svc->file_free.
 *   - fw_name runs inside the driver's INIT, after the registration, at
 *     ring 0. It may use pci_find, pci_next, pci_read, ini_get, log,
 *     file_get, mmio_map and mmio_unmap, no other service. It may read
 *     the card's registers (a chip revision that decides the file),
 *     only such whose read changes nothing: identification and revision.
 *     Not an interrupt cause, not a data port, and no status register
 *     unless the card's manual says that reading does not clear it. It
 *     must not write to the card or start it. Before the card is enabled
 *     its registers may read FFFFFFFFh: take that as "not known". What it
 *     maps with mmio_map it gives back with mmio_unmap before it returns.
 *   - File i is read before name i + 1 is asked for. So a MAC with several
 *     versions of a file names the newest first, looks with file_get
 *     whether it came, and names an older one only if not.
 *   - A name is relative to the folder of the driver's own file in its
 *     DEVICE= line: "IWLWIFI\\x.ucode". A drive, a leading backslash and
 *     ".." are refused.
 *   - A file that is missing, empty, too large or not readable gives a
 *     line in the log and NULL from file_get. INIT goes on.
 *
 *   Versions
 *   - version is MAC32_VERSION (major in the high byte). A newer minor
 *     version only appends: to the tables, to struct mac32 before
 *     reserved runs out, to struct mac32_stats in its reserved part.
 *     Each side checks the other's size and version before it uses a
 *     field.
 *
 * Change log:
 *
 *   2026-12-21  MG  Initial version, after the draft
 *                   specification. Changes against the draft: the
 *                   template registers before the MAC's init (the MAC
 *                   needs svc to find its card); mac32_init beside
 *                   mac32_strategy; cur_addr; unregister; defer through
 *                   defer_add + defer; every svc call takes m first.
 *   2026-12-21  MG  Notes, Interrupts: short handler, the card masked,
 *                   the work in a defer (TRAP 0008 without).
 *   2026-12-21  MG  Notes, Two CPUs.
 *   2026-12-22  MG  The stack's calls are for task time; rx_deliver after
 *                   each batch.
 *   2026-12-24  MG  Notes, Receive: rx_deliver runs the input path itself.
 *   2026-12-26  MG  Notes: when the addresses are read.
 *   2026-12-25  MG  1.1: pci_next, irq_attach_msi, MAC32_HAS. Notes after
 *                   a review: the two stacks, late calls,
 *                   SHUTDOWN, counters, ini_get, dma_alloc, mmio_map.
 *   2026-12-26  MG  1.2: firmware files: fw_name, file_get, file_free.
 *   2026-12-29  MG  Notes: a second card of one driver (NAME2$).
 *   2026-12-30  MG  Notes, Transmit: the frame is read-only; when to call
 *                   tx_ready (from a driver author's report).
 */

#ifndef MAC32_H
#define MAC32_H

#include <stdint.h>
#include <stddef.h>

#if !defined(__386__) && !defined(__i386__)
#error mac32.h is for 32-bit code
#endif

#ifdef __WATCOMC__
#define MAC32_CALL __cdecl
#else
#define MAC32_CALL
#endif

#define MAC32_VERSION 0x0102 /* 1.2 */

/* the registration IOCtl on \DEV\MAC32$ (template header, at INIT):
   parameter = the flat address of struct mac32 (4 bytes), no data;
   a name in use is refused. REGNEXT: data = 8 bytes for the name the card
   gets, NAME2$ when NAME$ is in use; a PROTMAN before 1.0.0.20 does not
   know it, and the template then sends REGISTER */
#define MAC32_DEVICE "\\DEV\\MAC32$"
#define MAC32_IOC_CAT 0x81
#define MAC32_IOC_REGISTER 0x70
#define MAC32_IOC_REGNEXT 0x76

/* transmit's results */
#define MAC32_OK 0
#define MAC32_NOLINK (-1)
#define MAC32_BUSY (-2)

/* media */
#define MAC32_MEDIA_ETHER 1
#define MAC32_MEDIA_WIFI 2

/* get_filter */
#define MAC32_F_DIRECTED 0x01
#define MAC32_F_BROADCAST 0x02
#define MAC32_F_MULTICAST 0x04 /* the list of get_mclist */
#define MAC32_F_ALLMULTI 0x08
#define MAC32_F_PROMISC 0x10

/* how many defer functions a card can have */
#define MAC32_MAXDEFER 4

/* firmware files: a name with its NUL, names a card, bytes a file and
   bytes for all files a card holds at one time */
#define MAC32_FW_NAMELEN 128
#define MAC32_FW_FILES 16
#define MAC32_FW_SIZE 0x400000UL
#define MAC32_FW_ALL 0x800000UL

/* pci_next: *loc before the first call */
#define MAC32_PCI_FIRST 0xFFFFFFFFUL

/* 1 when this PROTMAN has the service (a field of struct mac32_svc): for
   every service newer than 1.0, before its first use, e.g.
     if( MAC32_HAS( m, irq_attach_msi ) && ... ) */
#define MAC32_HAS(m, field) \
    ((m)->svc->size >= offsetof(struct mac32_svc, field) + sizeof((m)->svc->field))

#pragma pack(push, 4)

struct mac32;

/**************************************************************************
 * struct mac32_ops - the MAC's calls (set by the MAC, read by the stack)
 *   open             start the card: rings, receive on, interrupts on;
 *                    0 or -1. Once open, the MAC calls svc->link.
 *   close            stop it
 *   reset            reset after an error (NULL: not offered)
 *   transmit         one frame (see Notes): MAC32_OK, _BUSY, _NOLINK
 *   set_rx_mode      the filter or multicast list changed: read them
 *                    with svc->get_filter, svc->get_mclist (NULL: wifi)
 *   set_station_addr use this address; 0 or -1 (NULL: not offered)
 *   poll             optional (NULL): called about once a second at task
 *                    time, only after open: check the link and counters
 **************************************************************************/
struct mac32_ops
{
    int(MAC32_CALL *open)(struct mac32 *m);
    void(MAC32_CALL *close)(struct mac32 *m);
    void(MAC32_CALL *reset)(struct mac32 *m);
    int(MAC32_CALL *transmit)(struct mac32 *m, const void *frame, unsigned len);
    void(MAC32_CALL *set_rx_mode)(struct mac32 *m);
    int(MAC32_CALL *set_station_addr)(struct mac32 *m, const uint8_t addr[6]);
    void(MAC32_CALL *poll)(struct mac32 *m);
};

/**************************************************************************
 * struct mac32_svc - the stack's calls and the driver-shell services (set
 * by the stack at registration)
 *
 *   The stack
 *   rx_get       a receive buffer (flat, max_frame bytes or more) and its
 *                handle in *h; NULL: none free (drop, count rx_nobuf)
 *   rx_put       a frame of len bytes is in buffer h: queued
 *   rx_free      buffer h is not used after all
 *   rx_deliver   hand the queued frames to the stack
 *   tx_ready     there is room now, after a MAC32_BUSY (see Notes)
 *   link         link up (1) or down (0) and its speed in bit/s; on each
 *                change and once after open. Wifi: up = associated (and
 *                keyed)
 *   get_filter   MAC32_F_* the stack wants
 *   get_mclist   the multicast list into out[max]; returns the count, a
 *                count over max meaning "accept all multicast"
 *   ini_get      a keyword of the module's PROTOCOL.INI section (case
 *                does not matter) into val[len], NUL-ended, cut when it is
 *                longer; its full length, or -1 when absent. PROTMAN has
 *                read the file: a text comes without its quotes, a number
 *                in decimal (0x10 gives "16"), several values with ','
 *                between them, no comment
 *   log          a line in the stack's log; printf subset: %s %c %d %u %x
 *                %X %p, flags 0 and -, a width, l and ll
 *   unregister   the template's, when mac32_init fails; the module is
 *                not offered to the stack. Its IRQ, timer and defers are
 *                given up; dma_free and mmio_unmap are the MAC's own
 *
 *   The driver shell (task time unless noted; 0 = done, -1 = failed)
 *   pci_find     the index-th (from 0) device vendor:device; *loc = bus
 *                << 8 | device << 3 | function
 *   pci_read     config register reg, size 1, 2 or 4, into *val
 *   pci_write    the same, writing val
 *   irq_attach   handler( m ) on interrupt level irq, shared: it returns
 *                1 when the interrupt was its card's. Our code sends the
 *                EOI. One per card. From it: defer, log and KEE spinlocks,
 *                not the stack's calls above (rx_*, tx_ready, link,
 *                get_*): those are for task time (a defer, poll, or
 *                inside an op). At interrupt time nothing keeps the
 *                other CPU out of the stack's queues
 *   irq_detach   undo irq_attach
 *   defer_add    fn( m ) to run at task time on a flat stack (a context
 *                hook); *id for defer. Up to MAC32_MAXDEFER per card.
 *   defer        run defer id soon; any time, interrupt time too. Armed
 *                again before it ran, it runs once.
 *   timer        fn( m ) every ms milliseconds (in steps of the 32 ms
 *                system tick), at interrupt time; ms 0 stops it. One per
 *                card.
 *   dma_alloc    size bytes of resident, physically contiguous memory
 *                under 4 GB (flags 0); its physical address in *phys;
 *                NULL: none, and MAC32$'s log has the size and the
 *                kernel's return code (PROTMAN of 1.0.0.18; before,
 *                nothing). It starts on a page (4 KB). It may cross a
 *                64 KB line: a card that cannot stand that asks for twice
 *                the size
 *   dma_free     give it back
 *   mmio_map     map size bytes of registers at phys (any address: the
 *                offset inside its page is kept); the flat address, or
 *                NULL. Whether the pages are cached is the processor's
 *                (MTRR): registers are not on a PC
 *   mmio_unmap   undo mmio_map
 *
 *   New in 1.1 (ask MAC32_HAS first: a PROTMAN of 1.0 ends before them)
 *   pci_next     walk all PCI functions: *loc = MAC32_PCI_FIRST, then
 *                each call gives the next one's place in *loc and its
 *                vendor | device << 16 in *id; -1: no more
 *   irq_attach_msi  handler( m ) on a message signalled interrupt (MSI)
 *                of the function at loc, from ACPI.PSD, which also sets
 *                the card up for it. The vector is the card's alone.
 *                -1: no MSI (the card, the system or its ACPI.PSD has
 *                none): the card is as before, use irq_attach. For the
 *                handler nothing changes: it still masks the card. It may
 *                be entered with interrupts off. Mask the card before
 *                irq_attach_msi and before irq_detach: in between nobody
 *                takes its interrupts.
 *                irq_detach undoes it. After it, or when the vector was
 *                refused, the card is back on its interrupt line
 *
 *   New in 1.2 (ask MAC32_HAS first)
 *   file_get     the file that fw_name named so: its data (flat, resident,
 *                not contiguous in physical memory, starting on a page)
 *                and its length in *len; NULL: it did not come (the log
 *                says why). Valid until file_free or unregister. Case does
 *                not matter in the name. Task time
 *   file_free    give its memory back; file_get gives NULL from then on
 **************************************************************************/
struct mac32_svc
{
    uint32_t size;    /* sizeof( struct mac32_svc ) */
    uint32_t version; /* MAC32_VERSION */

    void *(MAC32_CALL *rx_get)(struct mac32 *m, void **h);
    void(MAC32_CALL *rx_put)(struct mac32 *m, void *h, unsigned len);
    void(MAC32_CALL *rx_free)(struct mac32 *m, void *h);
    void(MAC32_CALL *rx_deliver)(struct mac32 *m);
    void(MAC32_CALL *tx_ready)(struct mac32 *m);
    void(MAC32_CALL *link)(struct mac32 *m, int up, uint64_t bps);
    unsigned(MAC32_CALL *get_filter)(struct mac32 *m);
    unsigned(MAC32_CALL *get_mclist)(struct mac32 *m, uint8_t (*out)[6], unsigned max);
    int(MAC32_CALL *ini_get)(struct mac32 *m, const char *key, char *val, unsigned len);
    void(MAC32_CALL *log)(struct mac32 *m, const char *fmt, ...);
    void(MAC32_CALL *unregister)(struct mac32 *m);

    int(MAC32_CALL *pci_find)(struct mac32 *m, unsigned vendor, unsigned device,
                              unsigned index, uint32_t *loc);
    int(MAC32_CALL *pci_read)(struct mac32 *m, uint32_t loc, unsigned reg,
                              unsigned size, uint32_t *val);
    int(MAC32_CALL *pci_write)(struct mac32 *m, uint32_t loc, unsigned reg,
                               unsigned size, uint32_t val);
    int(MAC32_CALL *irq_attach)(struct mac32 *m, unsigned irq,
                                int(MAC32_CALL *handler)(struct mac32 *m));
    void(MAC32_CALL *irq_detach)(struct mac32 *m);
    int(MAC32_CALL *defer_add)(struct mac32 *m,
                               void(MAC32_CALL *fn)(struct mac32 *m), unsigned *id);
    void(MAC32_CALL *defer)(struct mac32 *m, unsigned id);
    int(MAC32_CALL *timer)(struct mac32 *m, unsigned ms,
                           void(MAC32_CALL *fn)(struct mac32 *m));
    void *(MAC32_CALL *dma_alloc)(struct mac32 *m, unsigned size, unsigned flags,
                                  uint32_t *phys);
    void(MAC32_CALL *dma_free)(struct mac32 *m, void *p, unsigned size);
    void *(MAC32_CALL *mmio_map)(struct mac32 *m, uint32_t phys, unsigned size);
    void(MAC32_CALL *mmio_unmap)(struct mac32 *m, void *p, unsigned size);

    /* 1.1 */
    int(MAC32_CALL *pci_next)(struct mac32 *m, uint32_t *loc, uint32_t *id);
    int(MAC32_CALL *irq_attach_msi)(struct mac32 *m, uint32_t loc,
                                    int(MAC32_CALL *handler)(struct mac32 *m));

    /* 1.2 */
    const void *(MAC32_CALL *file_get)(struct mac32 *m, const char *name, uint32_t *len);
    void(MAC32_CALL *file_free)(struct mac32 *m, const char *name);
};

/**************************************************************************
 * struct mac32_stats - the counters (the MAC adds, the stack reads)
 **************************************************************************/
struct mac32_stats
{
    uint64_t rx_frames; /* frames given to the stack */
    uint64_t rx_bytes;
    uint64_t rx_mcast;
    uint64_t rx_bcast;
    uint64_t rx_crc_err;
    uint64_t rx_nobuf; /* dropped: rx_get gave NULL */
    uint64_t rx_err;   /* other receive errors */
    uint64_t tx_frames;
    uint64_t tx_bytes;
    uint64_t tx_mcast;
    uint64_t tx_bcast;
    uint64_t tx_err;
    uint64_t reserved[4]; /* 0 */
};

/**************************************************************************
 * struct mac32 - one card
 *   size, version  sizeof( struct mac32 ) and MAC32_VERSION (MAC)
 *   name           the module name, as DRIVERNAME in PROTOCOL.INI (MAC)
 *   ops            its calls (MAC)
 *   perm_addr      the card's own address (MAC, at mac32_init, or as late
 *                  as in ops->open)
 *   cur_addr       the address in use: perm_addr or NETADDRESS (MAC, at
 *                  mac32_init; set_station_addr changes it)
 *   max_frame      the largest frame without CRC: 1514 (MAC)
 *   caps           capabilities, 0 in version 1.0 (MAC)
 *   media          MAC32_MEDIA_* (MAC)
 *   svc            the stack's calls (stack, at registration)
 *   stack          the stack's own; the MAC leaves it alone
 *   priv           the MAC's own
 *   fw_name        1.2: the name of firmware file i (from 0) into name[len];
 *                  0, or -1: no more. NULL: no files (MAC). See Notes
 *   reserved       0
 *   stats          the counters
 **************************************************************************/
struct mac32
{
    uint32_t size;
    uint32_t version;
    char name[16];
    const struct mac32_ops *ops;
    uint8_t perm_addr[6];
    uint8_t cur_addr[6];
    uint32_t max_frame;
    uint32_t caps;
    uint32_t media;
    const struct mac32_svc *svc;
    void *stack;
    void *priv;
    int(MAC32_CALL *fw_name)(struct mac32 *m, unsigned i, char *name, unsigned len);
    uint32_t reserved[7];
    struct mac32_stats stats;
};

#pragma pack(pop)

/* fixed layout: a change fails the compile */
#define MAC32_ASSERT(name, cond) typedef char mac32_assert_##name[(cond) ? 1 : -1]
MAC32_ASSERT(ops_size, sizeof(struct mac32_ops) == 28);
MAC32_ASSERT(svc_size, sizeof(struct mac32_svc) == 116);
MAC32_ASSERT(svc_12, offsetof(struct mac32_svc, file_get) == 108);
MAC32_ASSERT(svc_11, offsetof(struct mac32_svc, pci_next) == 100);
MAC32_ASSERT(svc_pci, offsetof(struct mac32_svc, pci_find) == 52);
MAC32_ASSERT(stats_size, sizeof(struct mac32_stats) == 128);
MAC32_ASSERT(card_ops, offsetof(struct mac32, ops) == 24);
MAC32_ASSERT(card_addr, offsetof(struct mac32, perm_addr) == 28);
MAC32_ASSERT(card_svc, offsetof(struct mac32, svc) == 52);
MAC32_ASSERT(card_fw, offsetof(struct mac32, fw_name) == 64);
MAC32_ASSERT(card_stats, offsetof(struct mac32, stats) == 96);
MAC32_ASSERT(card_size, sizeof(struct mac32) == 224);

/**************************************************************************
 * What a MAC exports (mac32hdr.asm calls them)
 *   mac32_card      its struct mac32, with size, version, name and ops set
 *                   statically
 *   mac32_init      at INITCOMPLETE, ring 0, m->svc set: find and set up
 *                   the card; args = the DEVICE= line after the file name;
 *                   0 = ready, else the module stays loaded but unused
 *   mac32_strategy  every other request packet (rp flat); returns the
 *                   status word for it (0x0100 done, 0x8103 unknown
 *                   command, ...). Only called once mac32_init returned 0:
 *                   before, the template answers 0x810C.
 **************************************************************************/
/* MAC32_CALL on the variable gives it the name _mac32_card (Open Watcom),
   which mac32hdr.asm refers to */
extern struct mac32 MAC32_CALL mac32_card;
int MAC32_CALL mac32_init(struct mac32 *m, const char *args);
unsigned MAC32_CALL mac32_strategy(struct mac32 *m, void *rp);

#endif
