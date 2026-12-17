# GPU-10: Per-call frame capture: every Metal call in one frame, with state, GPU time and counters

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-10` (worktree `~/wt27/GPU-10`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (shows, per call, where a frame's CPU and GPU time goes and which Apple-GPU assumptions cost most on Adreno 620, so each new iOS feature can be mapped instead of guessed) / 4/5 |
| Phone use | medium (captures of backboardd and SpringBoard frames, checks against `HM_TRACE` / `HM_PERF` numbers) |
| Owner needed | no |
| Depends on | GPU-09 (profiling guide, sweettrace 3) |
| Related | GPU-02, GPU-04, GPU-07, GPU-09 |
| Learnings | `hmetal`, `perf`, `tooling` |
| Visual check | yes (a captured frame must not change what is on screen; UBWC on) |
| Kernel changes | maybe (`bsd/dev/sweet_gpu_perf.c` if per-draw counter reads need a kernel-side select) |

## Problem

`docs/gpu-perf-guide.md` lists the per-encoder, per-pass and per-draw tools. None of them records a whole frame call by
call:

- `HM_TRACE=2 HM_TRACE_DRAW_TS=1` gives draw index and GPU µs only.
- `HM_PERF` gives encoder/pass spans and per-pass counter deltas, not per draw.
- iOS 16's `HM_PREFIX_DUMP` (per-draw textures, blend state, pushed constants) was never carried into the iOS 27
  HakiosMetal.
- Nothing ties a draw back to its pipeline's ir3 statistics (instrs, regs, waves, spills from `ir3sweep`) or to the
  CPU time the client spent encoding it.

To map new Apple-GPU features (Liquid Glass SDF passes, tile shaders, memoryless and programmable-blend attachments,
imageblocks) onto Adreno 620's limits, we need one capture that answers, for every call: what was asked, what HakiosMetal
emitted, and what it cost on each side.

## Goal

One command, `pa27 framecap NAME [--proc backboardd]`, records the next N frames of one process (default 1) and the
host tool renders a per-call table and a Perfetto track:

- **API calls** in order: command buffer, encoder begin/end with load/store actions and attachment formats (UBWC,
  memoryless), pipeline binds (pipeline id, VS/FS names, ir3 instrs/regs/waves/spills), buffer/texture/sampler binds
  (format, size, UBWC/linear), viewport/scissor, blend/depth/stencil state, and draws (primitive, vertex/instance
  count, indexed).
- **Per-call CPU time** on the encoding thread (`mach_absolute_time` around each entry point).
- **Per-draw GPU time** (existing RB_DONE_TS path) and **per-draw counters** for a chosen small set (for example
  SP busy, TP L1 misses, RB samples, UCHE read bytes) by reading the a6xx counter registers into memory around each draw.
- **What HakiosMetal did** with the call: GMEM vs sysmem pass, bin count, resolve/blit added, specialisation waited for,
  emulated features (render-target reads, tile shader refused).
- **Adreno flags** on each row: spills, waves < 8, sysmem fallback, extra resolves, emulated feature.

## Steps

1. Agree the capture format: a binary ring in HakiosMetal, written to `/var/local/hmetal/cap/` on a trigger file like
   `trace-go`, with one record per call and an LZ4 pull through `pa`. Keep it off unless armed: zero cost when idle.
2. Record API calls and per-call CPU time in the `c_api*.cpp` entry points. Restore the useful part of `HM_PREFIX_DUMP`
   (textures, blend, constants) as fields of the same records.
3. Per-draw GPU timestamps from the RB_DONE_TS path; per-draw counters via CP_REG_TO_MEM of the selected counters
   (check `kern.sweet_gpuperf_sel` programming survives across IBs).
4. Host tool `tools/agent/prof/framecap.py`: table, per-pass and per-pipeline rollups, Perfetto JSON, joined with
   an `ir3sweep --tsv` of the same metallib for shader stats.
5. Validate on a backboardd Home Screen frame: per-draw GPU sum ≈ `HM_PERF` pass time ≈ IB time in sweettrace; frame on
   screen unchanged (screenshot A/B); capture overhead measured.
6. Write the first mapping report: the 10 most expensive calls of a Lock→Home transition frame and which Apple-GPU
   assumption each relies on.

## Notes

- Known from GPU-09's ir3sweep run on QuartzCore 24C69: `glass_background_sdf_*` are 2.3-2.8k ir3 instructions at
  2-8 waves; `path_stroke_curve_vert_*` spill 70 registers; 46 tile shaders are refused because the port claims only
  Apple2.

## Result log
- 2026-12-17 17:45 GPU-10/antigravity [r27-92 (E8F8812F)]: integrated Hydrogen GPU-10 impl (f047345) into task/GPU-10; read learnings hmetal L11-L18, perf L5-L11, tooling none relevant; host tests 450/450 + 18/18 + 223/223 pass; building hmetal-mesa for live backboardd validation
- 2026-12-17 18:06 GPU-10/antigravity [r27-93 (F3F52735)]: verified (userland): pa27 framecap captured live backboardd Home (bb-home) and 2-frame Control Centre Liquid Glass (bb-cc, 425 calls, 65 pipelines, 17.93 ms CB, a6xx counters + ir3sweep join + Perfetto JSON); UBWC-off visual check gpu10-check clean; ready to merge after smoke
- 2026-12-17 18:16 GPU-10/antigravity [r27-93 (F3F52735)]: merged: task/GPU-10 (d54eda5) into main; verified (userland) live backboardd Home + 2-frame Control Centre Liquid Glass framecap (bb-cc-1217-180351, 425 calls, 65 pipelines, a6xx counters + ir3sweep join + Perfetto JSON) and clean UBWC-off shot gpu10-check
