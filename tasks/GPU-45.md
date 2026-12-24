# GPU-45: The GPU pool's compositor reserve refuses small buffers with 56 to 131 MB still free (dropped widget and icon draws, still wallpaper)

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-45` (worktree `~/wt27/GPU-45`) |
| Priority | tier 2 of 4 |
| Value / complexity | 3/5 (icons, widgets, Spotlight and the live wallpaper draw completely after a render-server restart and when memory is short) / 2/5 |
| Phone use | light: one boot, one render-server restart |
| Owner needed | no |
| Depends on | nothing |
| Related | GPU-16 (set the reserve to 128 MB), GPU-44 (found it) |
| Learnings | `perf` L55 L56 |
| Visual check | yes: widgets, icons and wallpaper after the restart |
| Kernel changes | `xnu/src/iokit/Kernel/arm/SweetAccelerator.cpp`, `v2PoolAllowed` |

## Problem

`SweetAcceleratorUserClient::v2PoolAllowed` keeps the last `kern.sweet_gpu_reserve_mb` (128) MB of the GPU pool for
backboardd and SpringBoard, whatever the size asked for. The saved klogs hold 49 refusals for the reserve. All were for
4 MB or less, with 56 to 131 MB free: iconservicesagent, WidgetRenderer_Default, Spotlight, MercuryPosterExtension, Maps.
The plug-in drops a draw whose buffer is refused, and the poster loads its textures only once, so the damage stays.

## Goal

Small buffers are served down to a lower floor. Large ones keep the whole reserve, and the per-client cap is unchanged.

## Steps

1. Floor by size: under 1 MB a quarter of the reserve (32 MB), up to 4 MB half of it (64 MB), above that all of it.
2. Boot, restart the render server, open Spotlight and Maps; count the refusals in the klog.

## Done when

- No refusal of a buffer of 4 MB or less with more than 64 MB free after a render-server restart: verified (driver).
- Widgets, icons and wallpaper are complete after it: verified (userland). backboardd is refused nothing.

## Stop and report if

- backboardd or SpringBoard runs out of pool memory with the lower floors.

## Result log
- 2026-12-24 14:50 GPU-45/claude [r27-gpu45-2 (5F66393F)]: small-buffer floors work on r27-gpu45-2: pool low 121 MB, 0 refusals after a render-server restart (driver), both home pages complete (userland, scap). Next: merge

- 2026-12-24, r27-gpu45-2 (8ffd687): render server killed and restarted, then Spotlight and Maps. The pool fell to 121 MB
  free, under the old 128 MB reserve; 0 buffers refused, 0 draws dropped (verified, driver). Both home pages complete:
  all icons, widgets and the wallpaper, read with `scap` (verified, userland). No panic, touch and Wi-Fi fine.
- The first boot, r27-gpu45-1, stalled in TrustZone (KRN-15, `stability` L6), not this change.
- 2026-12-24 14:50 GPU-45/claude [r27-gpu45-2 (5F66393F)]: merged: task/GPU-45 (023e88c). Phone runs r27-gpu45-2 (RAM boot; reboot returns to the flashed fallback); undo: sysctl kern.sweet_gpu_reserve_mb or an older image
