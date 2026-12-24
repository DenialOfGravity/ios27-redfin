# GPU and CPU frame profiling on iOS 27.3 (redfin / Adreno 620)

This is the iOS 27 port of `~/ios-redfin/docs/redfin/gpu-perf-guide.md`. Most tools carried over from iOS 16. The
**iOS 27 status** column says how far each one has been checked on this port; anything marked *carried over* has not
been run on iOS 27 yet and may need fixes. Update the column when you run one. Use the tools in order, cheapest first.

## The ladder

| Step | Tool | Runs on | Answers | iOS 27 status |
|---|---|---|---|---|
| 0 | `tools/agent/prof/ir3sweep.sh` (+ `ir3sweep-diff.py`) | host | ir3 instrs, regs, waves, spills per shader of any `.metallib` | **works** (GPU-09, 2026-12-16): builds against `~/redfin27-build/work/hmesa/mesa` |
| 0b | `tools/agent/prof/stagedis.cpp` | host | ir3 disassembly of a cached `.stage` from `/var/local/hmetal/cache` | carried over (path fixed) |
| 1 | `tools/agent/prof/mosaic.sh` | phone, no backboardd restart | pixel-exact FNV checksums of `hmbench` cells across `HM_*` flags | carried over |
| 2 | `prof/perfrun.sh`, `prof/texmatrix.sh`, `hmbench` | phone | a6xx perf counters (`kern.sweet_gpuperf_sel` / `kern.sweet_gpuperf`) per workload | carried over |
| 3a | `pa27 trace NAME SECS [--swipe pages\|cc\|round\|none]` (sweettrace 3; analyses into `logs/traces/NAME-*/` report.txt, summary.json, perfetto.json) | phone + host | CPU timeline: who ran where, waits, IB submit/retire, swap/latch | **works** (r27-76, r27-80): ~260-330k events/s kept even at idle (mostly MACH_IDLE, ~35k interrupts/s, locationd's yield spin), so 8 s ≈ 130 MB → 33 MB LZ4, 1.4 s pull; needs 85d3dd5 (waits for the summary line) |
| 3b | `pa27 perf on --restart` (HM_PERF=0xf temp + `mon gpuperf overview`) / `pa27 perf off`, read with `hm-passes.py` (`--slow N`: the N slowest single encoders with their own counters; `--proc SpringBoard`) | phone + host | per-encoder GPU time (1), per-pass (2), shader stats (4), counter deltas per pass (8), as kdebug 0x21/0xA6 events in the trace | **works** (r27-80 bits 1-4; rtr-0002 HM_PERF=0xf: `hm-passes.py` per-pass MB rd/wr, GB/s, SP busy, ALU %, TP miss %, trace `gpu09-c1`) |
| 3c | `HM_TRACE=2 HM_TRACE_DRAW_TS=1` + `prof/drawcost.py` / `hm-trace.py` / `prof/prof.sh` | phone + host | per-draw GPU µs by draw index, with area and pipeline name | **works** (rtr-0002, `logs/hmt/gpu09-d1.hmt`) with `HM_TRACE_DIR=/var/tmp HM_TRACE_TRIGGER=/var/tmp/hm-trace-go`: iOS 27 has no `/var/local/hmetal/ca`, and backboardd (mobile) cannot create `/var/local/hmetal/trace` (root 755). `prof.sh` sets both |
| 3d | `tsample` + `prof/tsample-top.py`, `pstack`, `tprobe -t` | phone + host | CPU stack samples of a busy thread; thread QoS/priority | **tsample works** (r27-80) but frames are `image+offset` only: symbolicate with `ipsw dyld a2s` against the iOS 27 shared cache (not wired into tsample-top yet); pstack/tprobe not run |
| 3e | sweetmon collector `/api/trace/start` kind `prof` (see `tools/agent/sweetmon/e2e-test.sh`) + `sweet-prof.py` | phone + host | kernel PC sampler (`sweet_prof`), all CPUs | **works** on kernels with 81725db (rtr-0002: 4 s of backboardd at 1000 Hz, 816 samples); up to r27-82 the command server dropped every poke line (KRN-02 stub). Shared-cache frames print as `?cache 0x...` until symbolicated (`sweet-prof.py --sym`) |
| 3f | `tools/agent/transition-bench.py` | phone + host | Lock/Home/NC/CC transitions: vsync histogram, GPU busy, CPU placement (`SWEET UI` g/p/l ms), rebal counters | **works** (GPU-07, GPU-09) |
| 4 | `prof/abshots.sh` + `abshots-diff.py` | phone (restarts backboardd) | visual A/B of an `HM_*` switch | carried over; `pa27 shot --panel` needs UBWC scanout off (see below) |
| 5 | `pa27 fpsbench LABEL` + `pa27 benchsum` | phone, ~5 min | end-to-end 90 Hz pacing | **broken**: its pace trace (`kern.sweet_pace_trace 13`) panics the kernel (perf L4); use 3f |

## Rules that cost time on iOS 27

- **Trace volume.** An unfiltered sweettrace records ~730k kdebug events in 30 s (235 MB) and pulling that raw over
  the USB-Ethernet gadget wedged the link. sweettrace 3 drops scheduler noise by default and `pa trace` pulls an LZ4
  copy. Keep traces short (≤30 s) and do not pass `-A` unless you need every sched event (learning `tooling`).
- **The USB-Ethernet link wedges** about once per 130-470 MB of phone-to-host traffic (usb L1-L3: the host gets one
  URB error and stops polling bulk IN). Kernels with USB-01 (`kern.sweet_usb_autoreattaches` exists) see it after 3 s
  and soft-reattach by themselves. The link is back about 10 s after the wedge, and an in-flight `pa27 get` / trace
  pull usually resumes. On older kernels, keep the phone on Wi-Fi and run
  `PA_LINK=wifi pa27 sh 'sctl kern.sweet_usb_reattach 1'` by hand. `pa27 to-fastboot` with USB down now tries that
  reattach first; it only falls back to the Wi-Fi `sweetctl reboot`, which can stall the phone until the owner holds
  Power + Vol-, when USB stays down.
- **Scripts must call `pa27`.** A bare `pa` in a script is `~/bin/pa`, the iOS 16 tool; `prof.sh`, `abshots.sh` and
  the other scripts here define `pa()` as this checkout's `tools/agent/pa`.
- **Screenshots with UBWC.** With a UBWC-compressed scanout `pa27 shot` has iOS draw the screen again (`NAME-ios-*.png`): it
  does not show what the GPU or the display engine did to the real frame. For that set `kern.sweet_ubwc_disp 0` **and**
  restart backboardd (`sweetctl kill backboardd`), use `pa27 shot --panel`, then restore both (display L3).
- **`HM_*` env changes** are temp overrides of `/var/local/hmetal/env` (`pa27 perf on`, `pa27 state`) and only apply
  after a render-server restart; revert them (`pa27 perf off`, `pa27 state revert`) so `state diff` stays clean.
- **CPU placement** is not a cluster bind on iOS 27: one homogeneous pset, so judge it with the `SWEET UI` g/p/l
  meters, not with `sweet_ui_bigcore` settings (perf L7). CPU clocks sit at max because the governor is off (perf L9),
  but thermal caps can cut gold/prime briefly.

## Step 0: shader sweep on the host

```bash
L=~/redfin27-work/mnt-sys/root/System/Library/Frameworks/QuartzCore.framework/default.metallib
tools/agent/prof/ir3sweep.sh -l "$L"                 # table + summary
tools/agent/prof/ir3sweep.sh --tsv "$L" > base.tsv    # before a compiler change ...
tools/agent/prof/ir3sweep.sh --tsv "$L" > new.tsv     # ... and after
tools/agent/prof/ir3sweep-diff.py base.tsv new.tsv
IR3_SHADER_DEBUG=disasm tools/agent/prof/ir3sweep.sh -l -f glass_background "$L"
```

QuartzCore 24C69 baseline (2026-12-16): 201/249 compile. The 46 failures are tile shaders (imageblock inputs, built
only for `supportsFamily:Apple4`; this port claims Apple2), plus `fixed_frag_lph_cp[hf]` (render-target reads). 7
shaders spill (`path_stroke_curve_vert_*` 70, `fixed_vert_*` 33-36, `compute_apl_fast` 22). The largest are the Liquid
Glass `glass_background_sdf_*` fragment shaders at 2.3-2.8k ir3 instructions and 2-8 waves.

Watch for `spills > 0` / `pvtmem > 0`, `max_waves` dropping across an occupancy step, and `ok -> fail`.

## Step 3: one frame, CPU and GPU together

1. Get the screen animating (swipe to Home, then run the gesture loop in `transition-bench.py` or by hand).
2. Optional GPU spans: `pa27 perf on --restart` (sets HM_PERF=0xf as a temp override and restarts the render server).
3. `pa27 trace NAME 10 --swipe pages` (`--swipe round`: transition-bench's lock, wake, Lock -> Home, pages, NC, CC).
   The trace holds the phone lock: gestures sent from another shell wait until it is over, so drive them with
   `--swipe`. `pa27 perf on` turns HM_PERF on for backboardd only; for SpringBoard add
   `pa27 state set /var/local/hmetal/env:SpringBoard:HM_PERF 0xf --temp` and restart (`sweetctl render`).
   `hm-passes.py TRACE --slow 10` lists single outlier encoders (a 37 ms pass among 0.5 ms ones vanishes in the means):
   `UCHE_WR_REQ` far above pixels / 8 with ALU% near 0 is private-memory traffic (stp/ldp, hmetal L13). It pulls the trace and writes `logs/traces/NAME-*/report.txt`, `summary.json`
   and `perfetto.json`. Open the JSON in ui.perfetto.dev: CPU tracks, backboardd / SpringBoard threads, GPU
   submit/retire, and with HM_PERF, per-encoder and per-pass GPU spans. `frame-causes.py` and `sweet-cpu.py` read the
   same `.swtr`.
4. For a hot CPU thread: `pa27 sh '/var/local/bin/tsample backboardd 200 4000' | tools/agent/prof/tsample-top.py`.
5. For a hot GPU pass: `HM_TRACE=2 HM_TRACE_DRAW_TS=1`, trigger a dump, then `tools/agent/prof/drawcost.py`.
6. `pa27 perf off` and `pa27 state diff` when done.

## Missing (per-call frame capture)

No tool yet records **every Metal call of one frame** with its state and GPU cost. HM_TRACE's draw lines give the
draw index and GPU µs only: no vertex counts, textures, blend/depth state, pipeline (VS/FS ir3 stats) or per-draw
counters, and iOS 16's `HM_PREFIX_DUMP` (per-draw texture/blend dump) does not exist in the iOS 27 HakiosMetal. That
work is tracked as GPU-10.
