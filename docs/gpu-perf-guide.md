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
| 3a | `pa27 trace NAME SECS [--swipe pages\|cc\|none]` (sweettrace 3; analyses into `logs/traces/NAME-*/` report.txt, summary.json, perfetto.json) | phone + host | CPU timeline: who ran where, waits, IB submit/retire, swap/latch | **works** (r27-76, r27-80): ~260-330k events/s kept even at idle (mostly MACH_IDLE, ~35k interrupts/s, locationd's yield spin), so 8 s ≈ 130 MB → 33 MB LZ4, 1.4 s pull; needs 85d3dd5 (waits for the summary line) |
| 3b | `pa27 perf on --restart` (HM_PERF=0xf temp + `mon gpuperf overview`) / `pa27 perf off`, read with `hm-passes.py` | phone + host | per-encoder GPU time (1), per-pass (2), shader stats (4), counter deltas per pass (8), as kdebug 0x21/0xA6 events in the trace | **bits 1-4 work** (r27-80, HM_PERF=7, trace `gpu09-p3`: HM_ENC/HM_PASS/HM_CB events, `hm-passes.py` per-pass table); bit 8 counters not yet run |
| 3c | `HM_TRACE=2 HM_TRACE_DRAW_TS=1` + `prof/drawcost.py` / `hm-trace.py` / `prof/prof.sh` | phone + host | per-draw GPU µs by draw index; dump with `touch /var/local/hmetal/ca/trace-go` | carried over |
| 3d | `tsample` + `prof/tsample-top.py`, `pstack`, `tprobe -t` | phone + host | CPU stack samples of a busy thread; thread QoS/priority | **tsample works** (r27-80) but frames are `image+offset` only: symbolicate with `ipsw dyld a2s` against the iOS 27 shared cache (not wired into tsample-top yet); pstack/tprobe not run |
| 3e | sweetmon collector `/api/trace/start` kind `prof` (see `tools/agent/sweetmon/e2e-test.sh`) + `sweet-prof.py` | phone + host | kernel PC sampler (`sweet_prof`), all CPUs | **broken up to r27-80**: the command server dropped every poke line (KRN-02 stub); fixed in 81725db, needs a kernel with it |
| 3f | `tools/agent/transition-bench.py` | phone + host | Lock/Home/NC/CC transitions: vsync histogram, GPU busy, CPU placement (`SWEET UI` g/p/l ms), rebal counters | **works** (GPU-07, GPU-09) |
| 4 | `prof/abshots.sh` + `abshots-diff.py` | phone (restarts backboardd) | visual A/B of an `HM_*` switch | carried over; `pa27 shot` needs UBWC scanout off (see below) |
| 5 | `pa27 fpsbench LABEL` + `pa27 benchsum` | phone, ~5 min | end-to-end 90 Hz pacing | **broken**: its pace trace (`kern.sweet_pace_trace 13`) panics the kernel (perf L4); use 3f |

## Rules that cost time on iOS 27

- **Trace volume.** An unfiltered sweettrace records ~730k kdebug events in 30 s (235 MB) and pulling that raw over
  the USB-Ethernet gadget wedged the link. sweettrace 3 drops scheduler noise by default and `pa trace` pulls an LZ4
  copy. Keep traces short (≤30 s) and do not pass `-A` unless you need every sched event (learning `tooling`).
- **The USB-Ethernet link can wedge** under heavy bulk-IN (usb L1). Keep the phone on Wi-Fi so
  `PA_LINK=wifi pa27 sh 'sctl kern.sweet_usb_reattach 1'` can recover it without a reset.
- **Screenshots with UBWC.** `pa27 shot` reads garbage from a UBWC-compressed scanout. Set
  `kern.sweet_ubwc_disp 0` **and** restart backboardd (`sweetctl kill backboardd`), shoot, then restore both
  (display L3).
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
3. `pa27 trace NAME 10 --swipe pages`. It pulls the trace and writes `logs/traces/NAME-*/report.txt`, `summary.json`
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
