# Review of MAC32 draft 0.4

First written for draft 0.3. Draft 0.4 changes comments only in `mac32.h` and `mac32hdr.asm`: this driver, rebuilt with them, is identical
except for its build time. **What 0.4 settles:** who holds the 16-bit driver lock in a defer (PROTMAN takes it; the kernel does not), and that
arming a defer twice runs it once. The points below are still open; 3 and 8 are reworded with what the new guides say.

From porting an existing NDIS 2 driver (Intel PRO/1000, 151 PCI ids) to it. The port has only run against an imitation of PROTMAN and the stack
written from the draft, so this is about the interface, not about OS2TCPIP's code.

**In short:** the interface is sound and a clear gain. The OS/2 side of the driver (`src/os2`) shrank from about 5200 lines to
1570, including all 2400 lines of its own 16-bit assembler, and about 100 lines of the chip code changed. MSI is the one missing service that matters for newer cards.

## Gaps to close in the specification

Most important first.

1. **`close` against a running defer.** On two CPUs `close` can return while the defer is inside `rx_deliver` or `link` on the other one. May the
   stack still get a call after `close` returns? Either the MAC has to wait for its defer (then say so; it cannot from inside `rx_deliver`), or the
   stack has to ignore late calls. This driver relies on the second. The same question holds for `irq_detach`, `timer(0)` and `unregister`:
   can the function still be running on another CPU when they return?
2. **Are the 32-bit objects resident?** `mac32.h` says a physical device driver's objects are. The objects that `wlink` makes here are not flagged
   resident, and the iwlwifi driver locks its own. This driver calls KernVMLock on code and data at `mac32_init`. If that is
   needed, the template or PROTMAN should do it for everyone. If not, please say how it was established.
3. **Ring-0 stack size.** `mac32.h` and chapter 12 of the MAC guide say 8 KB, the KEE guide says 4 KB. These look like two different stacks:
   8 KB for interrupts (handler, timer) and 4 KB per thread (`mac32_init`, the ops, probably a defer). If so, `mac32.h` should name both, because
   the smaller one is where `rx_deliver` runs with `transmit` called from inside it. How much of it is left there?
4. **`dma_alloc` alignment.** Not specified. Descriptor rings need 16 to 4096 bytes, and many cards cannot cross 64 KB. Page alignment for
   everything of a page or more would settle most of it.
5. **`mmio_map` of an address inside a page.** Is the offset kept? Is the mapping uncached? How much can be mapped?
6. **`ini_get`.** The header says "as written, no quotes". Say whether a trailing `; comment` is removed, whether the key's case matters, and what is
   returned when the value is longer than `len`. This driver strips quotes, blanks and comments itself.
7. **A failed `mac32_init`.** The template then answers 810Ch to everything, so a driver cannot show why it failed through its own device. Passing
   READ and IOCtl to `mac32_strategy` even then would help; until then the log is the only place.
8. **Long work in a defer.** Resetting a PHY can take seconds. From 0.4 on PROTMAN holds the kernel's 16-bit driver lock around a defer, so a reset there
   also keeps every 16-bit driver waiting on the other CPU. Is there a recommended place, such as a kernel thread, or a defer without the lock?
   May a defer call KernBlock, and what happens to the lock then? This driver only sleeps in `mac32_init` and spins in a defer.
9. **`poll` and `timer`.** Does `poll` run before `open` and after `close`?
10. **Counters.** `transmit` runs on two CPUs, so adding to `m->stats` needs the MAC's lock. The notes mention torn reads but not lost additions.
11. **SHUTDOWN** reaches only `mac32_strategy`. A MAC that forgets it leaves its card writing into memory during a warm restart. Worth a line in
    "The life of a MAC", or a call to `close` from the stack.

## Answers to section 6

1. **The cut:** yes, it suits. The driver already had this split.
2. **Transmit:** one contiguous frame is fine for 1.0; the driver copies into its ring anyway. A piece list is only worth it with a "done" call, so
   that the card can send from the stack's buffers.
3. **Receive buffers:** 1514 bytes is enough when copying. All PRO/1000 cards could receive straight into the stack's buffers and save the last copy.
   They would need the physical address from `rx_get`, contiguous, at least 2048 bytes, resident, and a way to hold some 256 of them. A good 1.1 item.
4. **Link:** yes, from the defer, on each change and once after `open`.
5. **INIT and INITCOMPLETE:** suits.
6. **Services:**
   * **MSI through PROTMAN: please.** PCI Express parts work best with it, and some boards route INTx badly. `irq_attach_msi(m, handler)` with
     a fallback to `irq_attach` would do.
   * **Resource Manager registration: yes**, by PROTMAN, from what it already knows (PCI location, IRQ, mapped registers).
   * **`pci_find` by class or by walking all devices.** With 151 ids the driver calls it once per id. `pci_next(m, &loc)` would be enough.
   * `file_load`: not needed here.
7. **Offload:** the shape fits. The 8254x take a pseudo-header sum, header lengths and an MSS, as in `mac32_txoff`. For TSO they want the sum without the length and an
   IP length and checksum of 0, exactly as written. Copying the pieces is acceptable to start with; checksum offload alone gains
   little while the frame is copied, TSO gains more.
8. **More than one card: yes**, wanted: many boards have two. A `mac32_card` array, or registering again from `mac32_init`, would both work. Larger
   frames: these chips can do 9 KB, lower priority.

## Toolchain

* The template assembles with JWasm, and the VTNET32 example links with Open Watcom's `wlink`. **JWlink crashed** (segmentation fault) linking the same
  objects. That was a 64-bit Linux build made here, so the fault may be in that build; it was not tracked down. The same
  with the 0.4 example.
* The template needs JWasm syntax; `wasm` does not take it. Worth stating next to the build instructions.

## Small things

* `LICENSE.txt` still has the placeholder `Copyright (C) YEAR by AUTHOR EMAIL`; the source files do name the author.

## What this driver does with it

Adapter started in `mac32_init`; handler reads, masks, defers; one defer does all the calls into the stack with the lock released; 16 frames per
`rx_deliver`, 256 per pass, then re-armed with the card still masked; BUSY turns on a transmit interrupt until `tx_ready`. The test harness
in `tests/sim` stops when one of these rules is broken, and may be useful for other MACs.
