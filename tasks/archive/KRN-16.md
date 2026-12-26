# KRN-16: Boot shim: fast payload loading, its log readable in iOS, and our own boot screen

| | |
|---|---|
| State | done |
| Owner | KRN-16/claude |
| Branch | `task/KRN-16` (worktree `~/wt27/KRN-16`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (about 37 of the 54 s from `fastboot boot` to SSH pass before XNU starts) / 3/5 |
| Phone use | light: a few RAM boots |
| Owner needed | yes: look at the boot screen; one boot with Volume Up held |
| Depends on | nothing |
| Related | KRN-15 (shares `sweet_ufs.c`, not touched here) |
| Learnings | `tooling`, `ios16/boot` |
| Visual check | no (the boot screen is judged by the owner) |
| Kernel changes | new file `xnu/src/bsd/dev/sweet_shimlog.c` |

## Problem

On r27-gpu45-2 and r27-gpu42-3 the kernel banner came 36.7 s and 37.0 s after `fastboot boot` returned (RTC line of the
klog against the cycle log). `shim/loader.c` runs with the MMU off and searched 30 MB of vendor ramdisk for the payload
byte by byte, then moved the 20.7 MB payload byte by byte onto an 8-byte boundary (the factory vendor ramdisk is
30145115 bytes, 3 mod 8). How the 37 s split between ABL and the shim was not measured: the shim's log goes to the tail
of `userdata`, which iOS 27 (root on the `ios27` partition) does not expose.

## Goal

A shim that loads the kernel in about a second, reports its own timings to iOS, and shows our own boot screen.

## Steps

1. Payload trailer (`tools/mkpayload.py`), copy from the unaligned payload with 16-byte accesses, I-cache on.
2. The shim's log handed to XNU below `topOfKernelData`: `kern.sweet_shimlog`, `kern.sweet_shimlog_times`.
3. Boot screen (`shim/bootscreen.c`): title, a redfin as progress bar, errors on screen, Volume Up = verbose.
4. `MKIMAGE_SHIM` in `tools/agent/mkimage.py`, so an image can get another shim than its base.
5. Later, separately: keep the fish swimming in XNU until iOS draws its first frame.
6. If the copy still takes long: map payload and kernel cacheable (`shim/mmu.c`), clean to PoC before the jump.

## Done when

- `kern.sweet_shimlog_times` read from iOS shows the shim's time, and the klog time of the kernel banner is compared
  with the old shim's (~46.0 s): verified (driver).
- iOS reaches the Lock Screen as before, no panic or new CRASH lines: verified (userland).
- The owner saw the boot screen: human-verified.

## Stop and report if

- A boot with the new shim does not reach XNU twice in a row: go back to the r27-main shim.

## Result log
- 2026-12-24 15:32 KRN-16/claude [r27-krn15-2 (502B0704)]: Host part done, nothing booted yet (ebb3a55). Learnings read: --grep shim, boot, pmem, ios16/boot; none described the shim's loading time. Built: shim + xnu task_KRN-16-ebb3a55ae0, image r27-krn16-1 (MKIMAGE_SHIM). Checked on the PC: copy_wide 1040 cases, the image's payload found by its trailer and copied right from a 3 mod 8 offset, boot screen rendered from shim/bootscreen.c. Next: wait for KRN-15's lease, RAM-boot r27-krn16-1, read kern.sweet_shimlog(_times), compare the banner time with ~46.0 s
- 2026-12-24 15:42 KRN-16/claude [r27-krn16-2 (30D32658)]: Steps 1-4 work on r27-krn16-2 (30D32658, main a846e51 merged in, shim ebb3a55), 2 of 2 boots. verified (driver): shim 816 ms in both, 727 ms of it the copy; kernel banner 21.6 s after reset, was ~46 s. verified (userland), boot 1: Home Screen by pa27 ui, nettest HTTP 200, no new panic/CRASH lines up to 142 s uptime; SSH 31 s after fastboot returned on boot 2, was 54-55 s. Not checked: smoke past 142 s, touch, Volume Up, the error screen, the byte-search fallback. Left on the phone: r27-krn16-2 RAM-booted (undo: boot another image). OWNER ACTION: watch one boot, then one with Volume Up held. Next: owner look, smoke, merge; fish in XNU (step 5)
- 2026-12-24 16:24 KRN-16/claude [r27-krn16-4 (59957CE1)]: r27-krn16-4 (78dcd4ff) RAM-booted: boot fish animated by XNU (4 frames, 1 s), waves removed, text smaller. Driver-verified: 122 frames, stopped at the first present(). Human-verified on r27-krn16-3: still quiet screen ('looks good') and Volume Up verbose boot ('gives the console output as expected'). Read-only raw ssh was used to poll kern.sweet_shimlog after boots. Next: owner looks at the animation, then merge.
- 2026-12-24 16:35 KRN-16/claude [r27-krn16-6 (E5155CE4)]: merged: task/KRN-16 (41e4113). r27-krn16-6 stays RAM-booted (undo: boot r27-main). Shim 777 ms, XNU banner at ~21.4 s, fish stopped at 51.5 s before iOS's first frame. Human-verified: animation on krn16-4 ('he looks great', stop before iOS 'worked great'), verbose boot with Volume Up; the final look (head bob, 'ios27-redfin' only) was asked for by the owner, not yet commented on. Unchecked on the phone: error screen, byte-scan fallback, panic text in a quiet boot; touch was not tested separately. New images need BASE r27-krn16-6 to get the new shim (r27-main is still flashed). No userland changes.
- 2026-12-24 16:41 KRN-16/claude [r27-gpu43-2 (67A0B5B7)]: Correction to the close-out: what is flashed in the boot slot is NOT recorded (pa27 flashed), so 'r27-main is still flashed' was an assumption. The practical advice holds: with no record, the default BASE comes from agent/cycle-base.txt = r27-main (old shim). Owner asked on 2026-12-24 to flash r27-krn16-6; waiting for pa27 approve flash-boot r27-krn16-6 typed by the owner, and for GPU-43's lease to end.
- 2026-12-24 16:56 KRN-16/claude [r27-krn16-6 (E5155CE4)]: r27-krn16-6 flashed to boot_a (owner approved in a terminal, 16:46), booted by itself and verified over Wi-Fi: XNU at 13.4 s after reset, fish stopped at 43.9 s, HTTP 200 over Wi-Fi, no new panic lines. Old slot content (an iOS 27 image with a kernel of 2026-12-15) saved in boot-slot-backup-20261224/boot_a.img (sha256 abc5ba2f). No USB on such a boot: ep0 cmd timeout, see learnings usb. to-fastboot over Wi-Fi then stalled in the shutdown (tooling L52): the owner has to hold Power + Vol-; next pa27 boot r27-gpu43-2, which was running before.
