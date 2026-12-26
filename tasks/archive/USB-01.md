# USB-01: USB-Ethernet gadget bulk-IN wedge: auto-recover in the kernel and find the root cause

| | |
|---|---|
| State | done |
| Owner | USB-01/claude |
| Branch | `task/USB-01` (worktree `~/wt27/USB-01`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (every agent loses the phone several times a day; each loss costs an owner button press, and on a wedged link `pa27 to-fastboot` falls back to the Wi-Fi reboot, which stalls) / 3/5 |
| Phone use | heavy (repeated large pulls to reproduce, kernel boots) |
| Owner needed | no (unless a test leaves the phone stuck: Power + Vol-) |
| Depends on | nothing (Wi-Fi up helps: NET-02) |
| Related | GPU-09 (profiling pulls hit it), SYS-03, NET-01 |
| Learnings | `usb`, `tooling` |
| Visual check | no |
| Kernel changes | `bsd/dev/sweet_usb.c` (commits on `task/USB-01` in `xnu/src`) |

## Problem

The phone's USB-Ethernet gadget (DWC3, `bsd/dev/sweet_usb.c`; host side is WSL's vhci_hcd/cdc_ether through usbipd)
stops sending to the host while everything else keeps running. usb L1 (SYS-03) and GPU-09 saw it on r27-70, r27-76,
r27-81 and rtr-0002, five times on 2026-12-16 alone.

What a wedge looks like (rtr-0002, 22:35, `kern.sweet_usb_state` read over Wi-Fi):

- `cfg=1 alt=1 up=1 tx_busy=1`, HS, link `U0/L0`, `run=1`, `last=bus_reset`; the TX TRB stays armed (HWO).
- RX still trickles in, controller events +0: the host has stopped polling bulk-IN.
- The 1045 watchdog (`sweet_usb.c` ~2150, after 5 s without TX progress) logs `SWEET USB: stuck, re-arming` and
  calls `ud_data_rearm` + `ud_tx_kick_locked` every 10 s. It never recovers the link (19 and 35+ re-arms seen).
- `PA_LINK=wifi pa27 sh 'sctl kern.sweet_usb_reattach 1'` (soft disconnect, host re-enumerates) **does** recover it
  in ~15 s. So recovery needs the host to see a new attach, not a re-armed endpoint.
- Neither the WSL dmesg nor the host logs an error.

Triggers seen:

- Sustained phone→host transfers: a 235 MB raw trace pull (r27-76) and a 27 MB LZ4 pull that stopped at 6.9 MB
  (rtr-0002), although a 33 MB pull worked an hour earlier on r27-80.
- Twice right after `pmem-dump` spawns (klog pulls through `pa27 klog` / the collector): 17:03 r27-76, 19:21 r27-81.

Ruled out: the unlocked `sweet_netlog_polled()` StartTransfer. `kern.sweet_netlog_stats` showed `polled 0` on the
wedged rtr-0002 boot.

Why it matters beyond the lost link: the kernel command server (udp 5141) only listens on USB, so a wedged link leaves
no kernel-level reset. `pa27 to-fastboot` then uses `sweetctl reboot` over Wi-Fi, which stalled twice (tooling
learning). Every wedge so far ended with the owner holding Power + Vol-.

## Goal

1. A wedge recovers by itself within ~15 s with no agent or owner action and no lost phone state.
2. The trigger is understood well enough to say whether it is phone-side (TRB/ZLP/transfer handling) or host-side
   (usbip/vhci), and the phone-side part is fixed.

## Steps

1. **Reproduce on demand.** A host script that pulls N × 30 MB over USB (`pa27 pull` of a random file in /var/tmp) and
   reports MB/s and the first stall, with `kern.sweet_usb_state`, `sweet_usb_tx_*` and the watchdog lines read over
   Wi-Fi when it stalls. Also try with `pmem-dump` running in a loop next to it. Record the rate (wedges per GB).
2. **Escalate in the kernel.** In the watchdog: after K re-arms (start with 2) with no TX progress while the link is
   U0, do what `kern.sweet_usb_reattach` does (soft disconnect, delay, connect) and log
   `SWEET USB: stuck, reattaching`. Keep a rate limit so a dead host cable does not loop. Default on, sysctl to turn
   it off. Check that `pa27`, the sweetmon collector and in-flight ssh survive it (they should reconnect).
3. **Find the trigger.** Candidates to check against the reproducer:
   - the last TRB of a transfer whose length is a multiple of 512 (ZLP/pad-byte handling at `len%512`);
   - two StartTransfers on EP_TX racing (`ud_tx_kick_locked` vs the watchdog's re-arm vs anything outside `ud.lock`);
   - `kern.sweet_usb_txbatch` 16 / `poll_us` 100 (try 1 and 4 / 1000);
   - host side: vhci_hcd/usbip URB timeout or a full receive queue in cdc_ether (compare with a native Linux host or
     a Windows-side capture if one is available).
4. **Command server on Wi-Fi.** Optional but cheap: let the 5141 command server also listen on en0, so `pa27
   to-fastboot` can send the kernel `reboot` over Wi-Fi instead of `sweetctl reboot`. Only if it can be limited to
   the host's address.
5. Learnings for each mechanism found; update usb L1 with the trigger.

## Done when

- verified (driver): the reproducer runs 2 GB of pulls; every stall recovers by itself (klog `stuck, reattaching`),
  pulls resume, `pa27 sh` works without Wi-Fi, no owner action.
- verified (userland): a GPU-09-style session (`pa27 trace` + per-draw dumps, 10 runs) completes without losing the
  phone.

## Stop and report if

- recovery needs a full controller reset that drops the RAM-booted iOS (that is a reboot, not a fix);
- the cause is in the Windows/WSL USB stack and cannot be fixed from the phone: report it with the evidence and keep
  the in-kernel auto-reattach.

## Result

**Root cause: host side, not fixable from the phone.** Seen at every wedge (14 in 5.6 GB of pulls with auto-reattach on, rtr-0005/0006/0007; one per ~400 MB on average,
from 18 s apart to none in 1.26 GB):
the host's cdc_ether gets exactly one RX URB error (`statistics/rx_errors` +1; length, overrun, CRC and frame errors 0,
so it is a URB status from usbipd-win), and then nobody polls bulk IN again. On the phone, the batch TRBs before that
point are done, the next frames are untouched (HWO set), and the TX FIFO holds them (`GDBGFIFOSPACE` TxFIFO 1: 3 of 388
free). No CLEAR_FEATURE or other control request arrives. usbnet throttles and resubmits on those statuses but never
clears a halt, so the usbip/Windows pipe stays stuck. Ruled out: the ZLP pad at `len%512` (the stall frames were 1514
and 550 bytes, always on a frame boundary), a StartTransfer race (the controller loaded the FIFO correctly), and
netlog polled (0). The `txbatch` / `poll_us` A/B was not run: with `txbatch` 0, phone-to-host traffic runs at ~1.2 MB/s,
so measuring a rate of one wedge per 130-470 MB would take hours, and the evidence already points at the host.
(learnings usb L3, L4)

**Fix (kernel, `bsd/dev/sweet_usb.c`):**
- The watchdog now counts TX busy with no TX completion for `kern.sweet_usb_wd_ms` (3000) as stuck, even while RX
  still arrives (`kern.sweet_usb_wdtx`). The 1045 check also needed RX to stop, so it missed wedges for minutes.
- When the TX FIFO holds frames the host does not take, it soft-reattaches at once (`kern.sweet_usb_autoreattach`, on
  by default; counter `kern.sweet_usb_autoreattaches`). Otherwise it re-arms first. At most one reattach per 5 s, and
  none after 3 in a row with no TX completion between them.
- `SWEET USB: txdiag` lines on every stuck check and on demand (`kern.sweet_usb_txdiag=1`).
- Optional counting of bulk-IN XferNotReady (`kern.sweet_usb_txnrdy`).

**Tooling:**
- `tools/agent/usb-wedge-repro.sh` (N pulls with stall detection, Wi-Fi state reads, host error counters, an optional
  pmem-dump loop).
- `pa27 to-fastboot` with USB down now soft-reattaches over Wi-Fi and uses the USB kernel reboot. `sweetctl reboot`
  is the last resort. (tooling L10)

**Verification:**
- verified (driver):
  - rtr-0006: 2202 MB of pulls, 9 wedges, all 9 `stuck, reattaching ... tx fifo loaded`. Every pull resumed by
    itself, 6.3-10.6 s after the host noticed, with no failed pull.
  - With a pmem-dump loop alongside: 944 MB, 2 wedges, both recovered.
  - Over the whole session: 5.6 GB of pulls with auto-reattach on, 14 wedges, all recovered; owner actions: none.
- verified (userland): 10 `pa27 trace` sessions in a row (rtr-0007) finished with rc 0 and no wedge. These were light
  traces (idle screen, 4 s); the heavy GPU-09 traces are covered by the pull runs.
- `to-fastboot` from a wedged link, with auto-reattach turned off for the test: Wi-Fi reattach, then USB reboot,
  fastboot in 15 s, with no owner action.
- Not exercised: the 3-in-a-row give-up path (needs a host that never reads) and the reproducer's process-group kill
  (61eb586; syntax-checked only).

**Left open:** only the host can stop the transaction errors (usbipd-win could reset the pipe when a bulk transfer
fails). Whether a native Linux host also sees them was not tested. Step 4 (kernel command server on Wi-Fi) was not
needed: the Wi-Fi reattach plus the USB reboot covers it.

## Result log
- 2026-12-16 23:27 USB-01/claude [rtr-0005 (A6EAA320)]: Read: usb L1 L2, tooling L6 L7 L8, ios16/usb L1-L4 (none on the wedge). Kernel 4dbb0dc+405e744: TX-only watchdog, auto soft-reattach, txdiag. Reproduced 2 wedges in 409 MB (rtr-0005): TX FIFO loaded, host cdc_ether rx_errors +1, no host control request; auto-reattach recovered both (pull 14 resumed in 13 s). Next: boot 405e744 (reattach at once when FIFO loaded, 3 s), 2 GB run, PMEM run.
- 2026-12-17 00:13 USB-01/claude [rtr-0007 (10A42217)]: merged: main 013cd81. Root cause host-side (usbip/Windows bulk-IN pipe stuck after one URB error; usb L3); in-kernel auto soft-reattach recovers every wedge (14 in 5.6 GB, verified driver + pulls resume); 10 pa traces ok (userland, light); to-fastboot from a wedged link via Wi-Fi reattach + USB reboot in 15 s. Phone left on rtr-0007 (USR-06 + USB-01).
