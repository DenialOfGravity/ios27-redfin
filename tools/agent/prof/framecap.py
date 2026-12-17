#!/usr/bin/env python3
"""framecap.py (GPU-10) -- Parse and analyze HakiosMetal binary per-call frame captures (.hmcap).

Usage:
  framecap.py CAPTURE.hmcap [--ir3 IR3SWEEP.tsv] [--perfetto OUT.json] [--json OUT.json]
                            [--top N] [--max-calls N] [--no-calls] [--consts]
                            [--filter TEXT] [--pass N]
"""

import argparse
import collections
import dataclasses
import json
import os
import statistics
import struct
import sys
from typing import Any, Dict, List, Optional, Tuple


MAGIC = b"HMC1"
GPU_HZ_DEFAULT = 19_200_000

CALL_NAMES = {
    1: "cbNew",
    2: "cbCommit",
    3: "cbPresent",
    10: "renderBegin",
    11: "renderEnd",
    12: "computeBegin",
    13: "computeEnd",
    14: "blitBegin",
    15: "blitEnd",
    20: "setRenderPSO",
    21: "setComputePSO",
    22: "setViewport",
    23: "setScissor",
    24: "setBlendColor",
    25: "setDepthStencil",
    26: "setRasterState",
    27: "bindBuffer",
    28: "bindTexture",
    29: "bindSampler",
    30: "draw",
    31: "drawIndexed",
    32: "drawIndirect",
    33: "clear",
    40: "dispatch",
    41: "dispatchIndirect",
    50: "blitCopy",
    51: "blitFill",
    52: "blitResolve",
    53: "blitGenMips",
    60: "specWait",
}

LOWER_BITS = [
    (1 << 0, "GMEM"),
    (1 << 1, "binned"),
    (1 << 2, "dual"),
    (1 << 3, "direct"),
    (1 << 4, "XR"),
    (1 << 5, "YCbCr"),
    (1 << 6, "resolve"),
    (1 << 7, "emulated"),
    (1 << 8, "indexed"),
    (1 << 9, "indirect"),
    (1 << 10, "specWait"),
    (1 << 11, "fbRead"),
    (1 << 12, "UBWC"),
    (1 << 13, "memless"),
    (1 << 14, "refused"),
    (1 << 15, "sysmemFallback"),
]

LOWER_GMEM = 1 << 0
LOWER_BINNED = 1 << 1
LOWER_XR = 1 << 4
LOWER_YCBCR = 1 << 5
LOWER_RESOLVE = 1 << 6
LOWER_EMULATED = 1 << 7
LOWER_SPEC_WAIT = 1 << 10
LOWER_FB_READ = 1 << 11
LOWER_UBWC = 1 << 12
LOWER_MEMLESS = 1 << 13
LOWER_SYSMEM_FALLBACK = 1 << 15

EMU_BITS = [
    (1 << 0, "tile_disabled"),
    (1 << 1, "tess_fallback"),
    (1 << 2, "xr_companion"),
    (1 << 3, "ycbcr_copy"),
    (1 << 4, "sw_rotation"),
]

STAGES = {0: "-", 1: "VS", 2: "FS", 3: "CS"}
PRIMS = {0: "pt", 1: "line", 2: "line_strip", 3: "tri", 4: "tri_strip"}
LOADS = {0: "dontcare", 1: "load", 2: "clear"}
STORES = {0: "dontcare", 1: "store"}


class Reader:
    def __init__(self, data: bytes):
        self.data = data
        self.pos = 0

    def rem(self) -> int:
        return len(self.data) - self.pos

    def read(self, n: int) -> bytes:
        if self.pos + n > len(self.data):
            raise EOFError(f"truncated capture at {self.pos} (need {n}, have {self.rem()})")
        out = self.data[self.pos : self.pos + n]
        self.pos += n
        return out

    def unpack(self, fmt: str) -> Tuple[Any, ...]:
        sz = struct.calcsize(fmt)
        return struct.unpack(fmt, self.read(sz))

    def str16(self) -> str:
        (n,) = self.unpack("<H")
        return self.read(n).decode("utf-8", errors="replace")

    def bytes16(self) -> bytes:
        (n,) = self.unpack("<H")
        return self.read(n)


@dataclasses.dataclass
class CounterDesc:
    reg_lo: int
    name: str


@dataclasses.dataclass
class PipelineInfo:
    pipeline_id: int
    flags: int
    label: str
    vs_name: str
    fs_name: str
    vs_hash: int
    fs_hash: int
    vs_words: int
    vs_max_reg: int
    vs_max_half_reg: int
    vs_pvt_bytes: int
    vs_wave_doubled: int
    vs_constlen: int
    fs_words: int
    fs_max_reg: int
    fs_max_half_reg: int
    fs_pvt_bytes: int
    fs_wave_doubled: int
    fs_constlen: int
    emulated_flags: int


@dataclasses.dataclass
class CallRecord:
    cb_id: int
    frame_idx: int
    seq: int
    pass_idx: int
    kind: int
    stage: int
    lower_flags: int
    cpu_start_ns: int
    cpu_dur_ns: int
    gpu_ticks: int
    pipeline_id: int
    args: Tuple[int, ...]
    name: str
    detail: str
    const_bytes: bytes
    counter_deltas: List[int]


@dataclasses.dataclass
class CbInfo:
    cb_id: int
    frame_idx: int
    cpu_create_ns: int
    flags: int
    label: str
    status: int = 0
    cpu_submit_ns: int = 0
    cpu_complete_ns: int = 0
    gpu_start_ticks: int = 0
    gpu_end_ticks: int = 0
    pre_gpu_ticks: int = 0
    draw_count: int = 0
    dispatch_count: int = 0
    pass_count: int = 0
    refused_count: int = 0


@dataclasses.dataclass
class Capture:
    version: int
    pid: int
    timebase_numer: int
    timebase_denom: int
    gpu_hz: int
    frames_captured: int
    dropped_calls: int
    start_unix_ns: int
    proc_name: str
    counters: List[CounterDesc]
    pipelines: Dict[int, PipelineInfo]
    cbs: Dict[int, CbInfo]
    calls: List[CallRecord]
    frames: List[Tuple[int, int, int, int]]  # (idx, begin_ns, end_ns, cb_count)


def parse_hmcap(path: str) -> Capture:
    with open(path, "rb") as f:
        raw = f.read()
    r = Reader(raw)
    magic = r.read(4)
    if magic != MAGIC:
        raise ValueError(f"{path}: bad magic {magic!r}, expected {MAGIC!r}")
    (
        version,
        _flags,
        pid,
        tb_num,
        tb_den,
        gpu_hz,
        frames_captured,
        dropped_calls,
        counter_count,
        _reserved,
        start_unix_ns,
        proc_len,
        _reserved2,
    ) = r.unpack("<IIIIIQIIIIQHH")
    if version != 1:
        raise ValueError(f"{path}: unsupported version {version}")
    proc_name = r.read(proc_len).decode("utf-8", errors="replace")
    counters: List[CounterDesc] = []
    for _ in range(counter_count):
        (reg_lo,) = r.unpack("<I")
        cname = r.str16()
        counters.append(CounterDesc(reg_lo, cname))

    pipelines: Dict[int, PipelineInfo] = {}
    cbs: Dict[int, CbInfo] = {}
    calls: List[CallRecord] = []
    frame_begins: Dict[int, int] = {}
    frame_ends: Dict[int, Tuple[int, int]] = {}

    while r.rem() >= 8:
        rec_type, _rflags, _ext, payload_size = r.unpack("<BBHI")
        payload = r.read(payload_size)
        pr = Reader(payload)
        if rec_type == 1:  # kRecFrameBegin
            idx, ts = pr.unpack("<IQ")
            frame_begins[idx] = ts
        elif rec_type == 2:  # kRecFrameEnd
            idx, ts, cb_cnt = pr.unpack("<IQI")
            frame_ends[idx] = (ts, cb_cnt)
        elif rec_type == 3:  # kRecCbBegin
            cb_id, f_idx, create_ns, cflags = pr.unpack("<IIQI")
            lbl = pr.str16()
            cbs[cb_id] = CbInfo(cb_id=cb_id, frame_idx=f_idx, cpu_create_ns=create_ns, flags=cflags, label=lbl)
        elif rec_type == 4:  # kRecCbEnd
            cb_id, status, sub_ns, cmp_ns, gs, ge, pre_g, dc, dpc, pc, rc = pr.unpack("<IIQQQQQIIII")
            cb = cbs.get(cb_id)
            if cb is None:
                cb = CbInfo(cb_id=cb_id, frame_idx=0, cpu_create_ns=0, flags=0, label="")
                cbs[cb_id] = cb
            cb.status = status
            cb.cpu_submit_ns = sub_ns
            cb.cpu_complete_ns = cmp_ns
            cb.gpu_start_ticks = gs
            cb.gpu_end_ticks = ge
            cb.pre_gpu_ticks = pre_g
            cb.draw_count = dc
            cb.dispatch_count = dpc
            cb.pass_count = pc
            cb.refused_count = rc
        elif rec_type == 5:  # kRecPipelineDef
            (pid_val, pflags) = pr.unpack("<QI")
            lbl = pr.str16()
            vs_name = pr.str16()
            fs_name = pr.str16()
            (
                vs_hash,
                fs_hash,
                vs_w,
                vs_mr,
                vs_mhr,
                vs_pvt,
                vs_wd,
                vs_cl,
                fs_w,
                fs_mr,
                fs_mhr,
                fs_pvt,
                fs_wd,
                fs_cl,
                emu,
            ) = pr.unpack("<QQIIIIIIIIIIIIB")
            pipelines[pid_val] = PipelineInfo(
                pipeline_id=pid_val,
                flags=pflags,
                label=lbl,
                vs_name=vs_name,
                fs_name=fs_name,
                vs_hash=vs_hash,
                fs_hash=fs_hash,
                vs_words=vs_w,
                vs_max_reg=vs_mr,
                vs_max_half_reg=vs_mhr,
                vs_pvt_bytes=vs_pvt,
                vs_wave_doubled=vs_wd,
                vs_constlen=vs_cl,
                fs_words=fs_w,
                fs_max_reg=fs_mr,
                fs_max_half_reg=fs_mhr,
                fs_pvt_bytes=fs_pvt,
                fs_wave_doubled=fs_wd,
                fs_constlen=fs_cl,
                emulated_flags=emu,
            )
        elif rec_type == 6:  # kRecCall
            cb_id, f_idx, seq, pass_idx, kind, stage, lflags, cpu_s, cpu_d, gpu_t, pid_val = pr.unpack(
                "<IIIIBBHQQQQ"
            )
            args = pr.unpack("<6I")
            name = pr.str16()
            detail = pr.str16()
            cbytes = pr.bytes16()
            (nc,) = pr.unpack("<I")
            deltas = list(pr.unpack(f"<{nc}Q")) if nc else []
            calls.append(
                CallRecord(
                    cb_id=cb_id,
                    frame_idx=f_idx,
                    seq=seq,
                    pass_idx=pass_idx,
                    kind=kind,
                    stage=stage,
                    lower_flags=lflags,
                    cpu_start_ns=cpu_s,
                    cpu_dur_ns=cpu_d,
                    gpu_ticks=gpu_t,
                    pipeline_id=pid_val,
                    args=args,
                    name=name,
                    detail=detail,
                    const_bytes=cbytes,
                    counter_deltas=deltas,
                )
            )

    frames = []
    for idx in sorted(set(frame_begins) | set(frame_ends)):
        b = frame_begins.get(idx, 0)
        e, cnt = frame_ends.get(idx, (0, len(cbs)))
        frames.append((idx, b, e, cnt))

    calls.sort(key=lambda c: c.seq)
    return Capture(
        version=version,
        pid=pid,
        timebase_numer=tb_num,
        timebase_denom=tb_den,
        gpu_hz=gpu_hz or GPU_HZ_DEFAULT,
        frames_captured=frames_captured,
        dropped_calls=dropped_calls,
        start_unix_ns=start_unix_ns,
        proc_name=proc_name,
        counters=counters,
        pipelines=pipelines,
        cbs=cbs,
        calls=calls,
        frames=frames,
    )


def load_ir3_tsv(path: str) -> Dict[str, Dict[str, Any]]:
    """Load ir3sweep --tsv output keyed by shader function name."""
    out: Dict[str, Dict[str, Any]] = {}
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        header = None
        for line in f:
            line = line.rstrip("\r\n")
            if not line or line.startswith("#"):
                continue
            cols = line.split("\t")
            if header is None and cols[0] == "stage":
                header = cols
                continue
            if header is None:
                continue
            row = dict(zip(header, cols))
            name = row.get("name", "")
            if not name:
                continue
            parsed: Dict[str, Any] = {"stage": row.get("stage", ""), "status": row.get("status", "")}
            for k in ("instrs", "alu", "full_regs", "half_regs", "constlen", "max_waves", "spills", "fills", "pvtmem", "words"):
                try:
                    parsed[k] = int(row.get(k, "0") or 0)
                except ValueError:
                    parsed[k] = 0
            out[name] = parsed
    return out


def match_ir3(name: str, ir3: Dict[str, Dict[str, Any]]) -> Optional[Dict[str, Any]]:
    if not name or not ir3:
        return None
    if name in ir3:
        return ir3[name]
    # Specialization/program names can look like "vs+fs" or "base_name+variant"
    base = name.split("+")[0].split("(")[0].strip()
    if base in ir3:
        return ir3[base]
    for k, v in ir3.items():
        if name.startswith(k) or k.startswith(base):
            return v
    return None


def decode_lower(flags: int) -> List[str]:
    return [label for bit, label in LOWER_BITS if flags & bit]


def decode_emu(flags: int) -> List[str]:
    return [label for bit, label in EMU_BITS if flags & bit]


def hazards_for(
    call: Optional[CallRecord],
    pipe: Optional[PipelineInfo],
    ir3_vs: Optional[Dict[str, Any]],
    ir3_fs: Optional[Dict[str, Any]],
    pass_draws: int = 1,
) -> List[str]:
    hz: List[str] = []
    if ir3_fs and ir3_fs.get("spills", 0) > 0:
        hz.append(f"FS_SPILL({ir3_fs['spills']})")
    elif pipe and pipe.fs_pvt_bytes > 0:
        hz.append(f"FS_PVT({pipe.fs_pvt_bytes}B)")
    if ir3_vs and ir3_vs.get("spills", 0) > 0:
        hz.append(f"VS_SPILL({ir3_vs['spills']})")
    elif pipe and pipe.vs_pvt_bytes > 0:
        hz.append(f"VS_PVT({pipe.vs_pvt_bytes}B)")

    if ir3_fs and 0 < ir3_fs.get("max_waves", 99) < 8:
        hz.append(f"LOW_WAVES({ir3_fs['max_waves']})")
    if ir3_vs and 0 < ir3_vs.get("max_waves", 99) < 8:
        hz.append(f"VS_LOW_WAVES({ir3_vs['max_waves']})")

    if call is not None:
        lf = call.lower_flags
        if call.kind in (30, 31, 32) and not (lf & LOWER_GMEM):
            if (lf & LOWER_SYSMEM_FALLBACK) or (lf & LOWER_FB_READ) or pass_draws >= 4:
                hz.append("SYSMEM")
        if (lf & LOWER_RESOLVE) or (call.kind == 52):
            hz.append("EXTRA_RESOLVE")
        if lf & (LOWER_EMULATED | LOWER_XR | LOWER_YCBCR):
            emu = decode_emu(pipe.emulated_flags) if pipe else []
            if lf & LOWER_XR and "xr_companion" not in emu:
                emu.append("xr")
            if lf & LOWER_YCBCR and "ycbcr_copy" not in emu:
                emu.append("ycbcr")
            hz.append("EMULATED(" + ",".join(emu or ["yes"]) + ")")
        if (lf & LOWER_SPEC_WAIT) or call.kind == 60:
            hz.append("SPEC_WAIT")
    elif pipe is not None and pipe.emulated_flags:
        hz.append("EMULATED(" + ",".join(decode_emu(pipe.emulated_flags)) + ")")

    # Deduplicate preserving order
    seen = set()
    return [h for h in hz if not (h in seen or seen.add(h))]


def format_call_params(c: CallRecord) -> str:
    k = c.kind
    a = c.args
    if k in (30, 31, 32):  # draw / indexed / indirect
        prim = PRIMS.get(a[0], str(a[0]))
        idx_s = f" idx({a[4]}) base={a[3]}" if k == 31 else (f" indirect" if k == 32 else f" first={a[3]}")
        tiles_s = f" tiles={a[5]}" if a[5] else ""
        return f"{prim} v={a[1]} i={a[2]}{idx_s}{tiles_s}"
    if k == 10:  # renderBegin
        la = LOADS.get(a[4] & 3, "?")
        sa = STORES.get((a[4] >> 2) & 1, "?")
        dla = LOADS.get((a[4] >> 4) & 3, "?")
        dsa = STORES.get((a[4] >> 6) & 1, "?")
        t_s = f" bins={a[5]}" if a[5] else ""
        return f"{a[0]}x{a[1]} fmt={a[2]} msaa={a[3]} C:{la}/{sa} D:{dla}/{dsa}{t_s}"
    if k == 11 and a[0]:
        return f"{a[0]}x{a[1]} fmt={a[2]} msaa={a[3]} bins={a[5]}"
    if k == 33:  # clear
        return f"{a[0]}x{a[1]} fmt={a[2]} msaa={a[3]}"
    if k == 40:  # dispatch
        return f"groups={a[0]}x{a[1]}x{a[2]} local={a[3]}x{a[4]}x{a[5]}"
    if k == 41:  # dispatchIndirect
        off = a[0] | (a[1] << 32)
        return f"indirect@{off:#x} local={a[3]}x{a[4]}x{a[5]}"
    if k in (50, 51):
        sz = a[0] | (a[1] << 32)
        return f"bytes={sz}"
    if k == 52:
        return f"{a[0]}x{a[1]} fmt={a[2]}->{a[3]} lin={a[4]} ubwc={a[5]}"
    if k == 22:
        return f"({a[0]},{a[1]}) {a[2]}x{a[3]}"
    if k == 23:
        return f"({a[0]},{a[1]}) {a[2]}x{a[3]}"
    if k == 27:
        off = a[1] | (a[2] << 32)
        tag = "inline" if a[4] else "buf"
        return f"{STAGES.get(c.stage, '?')}[{a[0]}] {tag} off={off} len={a[3]}"
    if k == 28:
        return f"{STAGES.get(c.stage, '?')}[{a[0]}] {a[1]}x{a[2]} fmt={a[3]} msaa={a[5]}"
    if k == 29:
        return f"{STAGES.get(c.stage, '?')}[{a[0]}] w0={a[1]:#x} w1={a[2]:#x}"
    if k == 60:
        return f"{c.name} wait={a[4]}us"
    return ""


def gpu_us(ticks: int, gpu_hz: int) -> float:
    return (ticks * 1_000_000.0) / float(gpu_hz) if ticks else 0.0


def build_report(cap: Capture, ir3: Dict[str, Dict[str, Any]], args: argparse.Namespace) -> Dict[str, Any]:
    pass_draw_counts = collections.Counter((c.cb_id, c.pass_idx) for c in cap.calls if c.kind in (30, 31, 32) and c.pass_idx != 0xFFFFFFFF)
    ir3_cache: Dict[int, Tuple[Optional[Dict[str, Any]], Optional[Dict[str, Any]]]] = {}
    for pid, p in cap.pipelines.items():
        ir3_cache[pid] = (match_ir3(p.vs_name, ir3), match_ir3(p.fs_name, ir3))

    pass_rollup: Dict[Tuple[int, int], Dict[str, Any]] = {}
    pipe_rollup: Dict[int, Dict[str, Any]] = {}
    all_hazards: collections.Counter = collections.Counter()

    for c in cap.calls:
        pipe = cap.pipelines.get(c.pipeline_id)
        ivs, ifs = ir3_cache.get(c.pipeline_id, (None, None))
        p_draws = pass_draw_counts.get((c.cb_id, c.pass_idx), 1)
        hz = hazards_for(c, pipe, ivs, ifs, p_draws)
        for h in hz:
            all_hazards[h] += 1

        if c.pass_idx != 0xFFFFFFFF and c.kind in (10, 11, 30, 31, 32):
            pk = (c.cb_id, c.pass_idx)
            pr = pass_rollup.get(pk)
            if pr is None:
                pr = {
                    "cb_id": c.cb_id,
                    "pass_idx": c.pass_idx,
                    "frame_idx": c.frame_idx,
                    "width": 0,
                    "height": 0,
                    "fmt": 0,
                    "samples": 1,
                    "gmem": False,
                    "binned": False,
                    "bins": 0,
                    "draws": 0,
                    "cpu_ns": 0,
                    "draw_gpu_ticks": 0,
                    "pass_gpu_ticks": 0,
                    "why": "",
                    "hazards": set(),
                    "counters": [0] * len(cap.counters),
                }
                pass_rollup[pk] = pr
            if c.kind == 10:
                pr["width"], pr["height"], pr["fmt"], pr["samples"] = c.args[0], c.args[1], c.args[2], max(1, c.args[3])
                if c.args[5]:
                    pr["bins"] = c.args[5]
                if c.detail and not pr["why"]:
                    pr["why"] = c.detail
            if c.kind == 11:
                if c.args[5]:
                    pr["bins"] = c.args[5]
                if c.gpu_ticks:
                    pr["pass_gpu_ticks"] = c.gpu_ticks
                    for i, d in enumerate(c.counter_deltas[: len(pr["counters"])]):
                        pr["counters"][i] += d
            if c.kind in (30, 31, 32):
                pr["draws"] += 1
                pr["cpu_ns"] += c.cpu_dur_ns
                pr["draw_gpu_ticks"] += c.gpu_ticks
                if c.args[5]:
                    pr["bins"] = c.args[5]
                if c.detail and not pr["why"]:
                    pr["why"] = c.detail
                if not pr["gmem"]:
                    for i, d in enumerate(c.counter_deltas[: len(pr["counters"])]):
                        pr["counters"][i] += d
            if c.lower_flags & LOWER_GMEM:
                pr["gmem"] = True
            if c.lower_flags & LOWER_BINNED:
                pr["binned"] = True
            pr["hazards"].update(hz)

        if c.pipeline_id and c.kind in (30, 31, 32, 40, 41):
            po = pipe_rollup.get(c.pipeline_id)
            if po is None:
                po = {
                    "pipeline_id": c.pipeline_id,
                    "pipe": pipe,
                    "ir3_vs": ivs,
                    "ir3_fs": ifs,
                    "calls": 0,
                    "cpu_ns": 0,
                    "gpu_ticks_list": [],
                    "hazards": set(),
                    "counters": [0] * len(cap.counters),
                }
                pipe_rollup[c.pipeline_id] = po
            po["calls"] += 1
            po["cpu_ns"] += c.cpu_dur_ns
            po["gpu_ticks_list"].append(c.gpu_ticks)
            po["hazards"].update(hz)
            for i, d in enumerate(c.counter_deltas[: len(po["counters"])]):
                po["counters"][i] += d

    return {
        "pass_rollup": pass_rollup,
        "pipe_rollup": pipe_rollup,
        "hazards": all_hazards,
        "ir3_cache": ir3_cache,
        "pass_draw_counts": pass_draw_counts,
    }


def export_perfetto(cap: Capture, ir3_cache: Dict[int, Any], pass_draw_counts: collections.Counter, out_path: str) -> None:
    events: List[Dict[str, Any]] = []
    # Process / Thread metadata: pid=1 CPU API timeline, pid=2 GPU execution timeline
    events.append({"ph": "M", "pid": 1, "tid": 1, "name": "process_name", "args": {"name": f"{cap.proc_name} (CPU API)"}})
    events.append({"ph": "M", "pid": 1, "tid": 1, "name": "thread_name", "args": {"name": "Metal API Thread"}})
    events.append({"ph": "M", "pid": 2, "tid": 1, "name": "process_name", "args": {"name": f"{cap.proc_name} (Adreno GPU)"}})
    events.append({"ph": "M", "pid": 2, "tid": 1, "name": "thread_name", "args": {"name": "GPU Draws/Dispatches"}})
    events.append({"ph": "M", "pid": 2, "tid": 2, "name": "thread_name", "args": {"name": "GPU CommandBuffers"}})

    t0_ns = min((c.cpu_start_ns for c in cap.calls if c.cpu_start_ns), default=0)

    # Frame markers on CPU timeline
    for fidx, bns, ens, cnt in cap.frames:
        if bns and ens >= bns:
            events.append(
                {
                    "ph": "X",
                    "pid": 1,
                    "tid": 2,
                    "cat": "frame",
                    "name": f"Frame {fidx}",
                    "ts": (bns - t0_ns) / 1000.0,
                    "dur": max(1.0, (ens - bns) / 1000.0),
                    "args": {"cbs": cnt},
                }
            )
    events.append({"ph": "M", "pid": 1, "tid": 2, "name": "thread_name", "args": {"name": "Frames"}})

    # CPU calls
    for c in cap.calls:
        cname = CALL_NAMES.get(c.kind, f"op_{c.kind}")
        pipe = cap.pipelines.get(c.pipeline_id)
        label = f"{cname}: {c.name}" if c.name else cname
        ts_us = max(0.0, (c.cpu_start_ns - t0_ns) / 1000.0) if c.cpu_start_ns else 0.0
        dur_us = max(0.1, c.cpu_dur_ns / 1000.0)
        args_d: Dict[str, Any] = {
            "seq": c.seq,
            "cb": c.cb_id,
            "pass": None if c.pass_idx == 0xFFFFFFFF else c.pass_idx,
            "params": format_call_params(c),
            "lower": decode_lower(c.lower_flags),
        }
        if c.detail:
            args_d["detail"] = c.detail
        if c.const_bytes:
            args_d["const_hex"] = c.const_bytes[:64].hex()
        if pipe:
            args_d["vs"] = pipe.vs_name
            args_d["fs"] = pipe.fs_name
        ivs, ifs = ir3_cache.get(c.pipeline_id, (None, None))
        hz = hazards_for(c, pipe, ivs, ifs, pass_draw_counts.get((c.cb_id, c.pass_idx), 1))
        if hz:
            args_d["hazards"] = hz
        events.append({"ph": "X", "pid": 1, "tid": 1, "cat": "api", "name": label, "ts": ts_us, "dur": dur_us, "args": args_d})

    # Reconstruct GPU execution timeline from CB timestamps / per-draw ticks
    gpu_cursor_us = 0.0
    by_cb = collections.defaultdict(list)
    for c in cap.calls:
        by_cb[c.cb_id].append(c)

    for cb_id in sorted(cap.cbs.keys() | by_cb.keys()):
        cb = cap.cbs.get(cb_id)
        cb_calls = [c for c in by_cb.get(cb_id, []) if c.gpu_ticks > 0]
        sum_draw_us = sum(gpu_us(c.gpu_ticks, cap.gpu_hz) for c in cb_calls)
        cb_gpu_us = (
            gpu_us(cb.gpu_end_ticks - cb.gpu_start_ticks, cap.gpu_hz)
            if cb and cb.gpu_end_ticks > cb.gpu_start_ticks
            else sum_draw_us
        )
        cb_start_us = max(gpu_cursor_us, ((cb.cpu_submit_ns - t0_ns) / 1000.0) if (cb and cb.cpu_submit_ns >= t0_ns) else gpu_cursor_us)
        if cb_gpu_us > 0:
            events.append(
                {
                    "ph": "X",
                    "pid": 2,
                    "tid": 2,
                    "cat": "gpu_cb",
                    "name": f"CB {cb_id}" + (f" ({cb.label})" if cb and cb.label else ""),
                    "ts": cb_start_us,
                    "dur": max(0.5, cb_gpu_us),
                    "args": {
                        "passes": cb.pass_count if cb else 0,
                        "draws": cb.draw_count if cb else 0,
                        "dispatches": cb.dispatch_count if cb else 0,
                    },
                }
            )
        cur = cb_start_us
        for c in cb_calls:
            d_us = gpu_us(c.gpu_ticks, cap.gpu_hz)
            cname = CALL_NAMES.get(c.kind, f"op_{c.kind}")
            pipe = cap.pipelines.get(c.pipeline_id)
            label = f"{cname}: {(pipe.fs_name if pipe else '') or c.name}" if (pipe or c.name) else cname
            g_args: Dict[str, Any] = {
                "seq": c.seq,
                "cb": c.cb_id,
                "pass": None if c.pass_idx == 0xFFFFFFFF else c.pass_idx,
                "gpu_us": round(d_us, 3),
                "cpu_us": round(c.cpu_dur_ns / 1000.0, 3),
                "lower": decode_lower(c.lower_flags),
            }
            for idx_c, desc in enumerate(cap.counters):
                if idx_c < len(c.counter_deltas):
                    g_args[desc.name] = c.counter_deltas[idx_c]
            ivs, ifs = ir3_cache.get(c.pipeline_id, (None, None))
            if ifs:
                g_args["ir3_fs"] = ifs
            hz = hazards_for(c, pipe, ivs, ifs, pass_draw_counts.get((c.cb_id, c.pass_idx), 1))
            if hz:
                g_args["hazards"] = hz
            events.append({"ph": "X", "pid": 2, "tid": 1, "cat": "gpu", "name": label, "ts": cur, "dur": max(0.2, d_us), "args": g_args})
            for idx_c, desc in enumerate(cap.counters):
                if idx_c < len(c.counter_deltas):
                    events.append(
                        {"ph": "C", "pid": 2, "tid": 1, "name": desc.name, "ts": cur + d_us, "args": {"delta": c.counter_deltas[idx_c]}}
                    )
            cur += d_us
        gpu_cursor_us = max(gpu_cursor_us, cb_start_us + max(cb_gpu_us, sum_draw_us))

    with open(out_path, "w", encoding="utf-8") as f:
        json.dump({"traceEvents": events, "displayTimeUnit": "ms"}, f, indent=2)


def print_report(cap: Capture, analysis: Dict[str, Any], ir3_loaded: bool, args: argparse.Namespace) -> None:
    print(
        f"== {cap.proc_name} (pid {cap.pid}): {cap.frames_captured} frame(s), "
        f"{len(cap.cbs)} CBs, {len(cap.calls)} calls, {len(cap.pipelines)} pipelines"
        + (f", DROPPED={cap.dropped_calls}" if cap.dropped_calls else "")
    )
    if cap.counters:
        print("   counters: " + ", ".join(f"{c.name}(0x{c.reg_lo:04x})" for c in cap.counters))
    else:
        print("   counters: none (timestamps + API/lowering only; run kern.sweet_gpuperf_sel to attach a6xx counters)")

    # Per-call ordered trace
    if not args.no_calls:
        print("\n-- Per-call trace --")
        ctr_hdr = " ".join(f"{c.name.split(':')[-1].split('@')[0][:10]:>10s}" for c in cap.counters[:4])
        print(f"{'SEQ':>4s} {'F':>2s} {'CB':>2s} {'P':>3s} {'CALL':<14s} {'CPU_us':>8s} {'GPU_us':>8s}"
              + (f" {ctr_hdr}" if ctr_hdr else "")
              + "  PIPELINE / PARAMS / LOWER / HAZARDS")
        shown = 0
        for c in cap.calls:
            if args.pass_idx is not None and c.pass_idx != args.pass_idx:
                continue
            cname = CALL_NAMES.get(c.kind, f"op_{c.kind}")
            pipe = cap.pipelines.get(c.pipeline_id)
            pname = pipe.label or (f"{pipe.vs_name}+{pipe.fs_name}".strip("+")) if pipe else c.name
            if args.filter and args.filter.lower() not in (cname + " " + pname + " " + c.detail).lower():
                continue
            if shown >= args.max_calls:
                print(f"   ... ({len(cap.calls) - shown} more calls truncated; use --max-calls to raise)")
                break
            shown += 1
            p_str = "-" if c.pass_idx == 0xFFFFFFFF else str(c.pass_idx)
            g_us = gpu_us(c.gpu_ticks, cap.gpu_hz)
            c_us = c.cpu_dur_ns / 1000.0
            ctr_vals = " ".join(
                f"{(c.counter_deltas[i] if i < len(c.counter_deltas) else 0):10d}" for i in range(min(4, len(cap.counters)))
            )
            ivs, ifs = analysis["ir3_cache"].get(c.pipeline_id, (None, None))
            hz = hazards_for(c, pipe, ivs, ifs, analysis["pass_draw_counts"].get((c.cb_id, c.pass_idx), 1))
            ir3_note = ""
            if ifs:
                ir3_note = f" [ir3:{ifs['instrs']}i {ifs['full_regs']}r {ifs['max_waves']}w sp={ifs['spills']}]"
            elif pipe and (pipe.fs_words or pipe.vs_words):
                ir3_note = f" [w:{pipe.vs_words}/{pipe.fs_words} r:{pipe.vs_max_reg}/{pipe.fs_max_reg}]"
            params = format_call_params(c)
            ltags = ",".join(decode_lower(c.lower_flags))
            const_s = f" const={c.const_bytes[:32].hex()}" if (args.consts and c.const_bytes) else (
                f" const={len(c.const_bytes)}B" if c.const_bytes else ""
            )
            parts = [x for x in (pname + ir3_note if pname else ir3_note.strip(), params, ltags, c.detail, const_s.strip(),
                                 ("HAZARD:" + "|".join(hz)) if hz else "") if x]
            print(
                f"{c.seq:4d} {c.frame_idx:2d} {c.cb_id:2d} {p_str:>3s} {cname:<14s} {c_us:8.1f} {g_us:8.1f}"
                + (f" {ctr_vals}" if ctr_vals else "")
                + ("  " + " ; ".join(parts) if parts else "")
            )

    # Per-pass rollup
    passes = sorted(analysis["pass_rollup"].values(), key=lambda x: -(x["pass_gpu_ticks"] or x["draw_gpu_ticks"]))
    if passes:
        print("\n-- Per-pass rollup --")
        ctr_hdr = " ".join(f"{c.name.split(':')[-1].split('@')[0][:10]:>10s}" for c in cap.counters[:4])
        print(f"{'CB':>2s} {'P':>3s} {'SIZE':>11s} {'MODE':<13s} {'DRW':>4s} {'CPU_us':>8s} {'GPU_us':>8s}"
              + (f" {ctr_hdr}" if ctr_hdr else "")
              + "  WHY / HAZARDS")
        for pr in passes[: args.top]:
            mode = f"GMEM({pr['bins']}t)" if pr["gmem"] else "sysmem"
            if pr["binned"]:
                mode += "+bin"
            g_ticks = pr["pass_gpu_ticks"] or pr["draw_gpu_ticks"]
            ctr_vals = " ".join(f"{pr['counters'][i]:10d}" for i in range(min(4, len(cap.counters))))
            hz = ",".join(sorted(pr["hazards"]))
            note = " ; ".join(x for x in (pr["why"], f"HAZARD:{hz}" if hz else "") if x)
            print(
                f"{pr['cb_id']:2d} {pr['pass_idx']:3d} {pr['width']:4d}x{pr['height']:<6d} {mode:<13s} {pr['draws']:4d} "
                f"{pr['cpu_ns']/1000.0:8.1f} {gpu_us(g_ticks, cap.gpu_hz):8.1f}"
                + (f" {ctr_vals}" if ctr_vals else "")
                + (f"  {note}" if note else "")
            )

    # Per-pipeline rollup
    pipes = sorted(analysis["pipe_rollup"].values(), key=lambda x: -sum(x["gpu_ticks_list"]))
    if pipes:
        print("\n-- Per-pipeline rollup --")
        print(f"{'CALLS':>5s} {'TOT_GPU_us':>10s} {'MED_GPU_us':>10s} {'CPU_us':>8s} {'IR3/SHADER':<28s} {'PIPELINE':<32s} HAZARDS")
        for po in pipes[: args.top]:
            p: Optional[PipelineInfo] = po["pipe"]
            g_list = [gpu_us(t, cap.gpu_hz) for t in po["gpu_ticks_list"]]
            tot_g = sum(g_list)
            med_g = statistics.median(g_list) if g_list else 0.0
            ifs = po["ir3_fs"]
            if ifs:
                sh_info = f"{ifs['instrs']}i {ifs['full_regs']}r {ifs['max_waves']}w sp={ifs['spills']}"
            elif p:
                sh_info = f"w={p.vs_words}/{p.fs_words} r={p.vs_max_reg}/{p.fs_max_reg}"
            else:
                sh_info = "-"
            pname = (p.label or f"{p.vs_name}+{p.fs_name}".strip("+")) if p else hex(po["pipeline_id"])
            hz = ",".join(sorted(po["hazards"]))
            print(
                f"{po['calls']:5d} {tot_g:10.1f} {med_g:10.1f} {po['cpu_ns']/1000.0:8.1f} {sh_info:<28s} {pname:<32s} {hz}"
            )

    if analysis["hazards"]:
        print("\n-- Hazard summary --")
        for h, cnt in analysis["hazards"].most_common():
            print(f"  {cnt:4d}x  {h}")
    elif ir3_loaded:
        print("\n-- Hazard summary --\n  none flagged")


def main() -> int:
    ap = argparse.ArgumentParser(description="Analyze HakiosMetal per-call binary capture (.hmcap)")
    ap.add_argument("capture", help="Input .hmcap file")
    ap.add_argument("--ir3", help="Optional ir3sweep --tsv file to join shader stats")
    ap.add_argument("--perfetto", help="Write Perfetto/Chrome Trace Event JSON to this path")
    ap.add_argument("--json", help="Write structured JSON summary to this path")
    ap.add_argument("--top", type=int, default=20, help="Top N passes/pipelines in rollup (default 20)")
    ap.add_argument("--max-calls", type=int, default=200, help="Max calls printed in per-call table (default 200)")
    ap.add_argument("--no-calls", action="store_true", help="Skip per-call table and print rollups only")
    ap.add_argument("--consts", action="store_true", help="Print pushed constant hex previews in per-call table")
    ap.add_argument("--filter", help="Filter per-call table by substring")
    ap.add_argument("--pass", dest="pass_idx", type=int, help="Show only calls belonging to pass N")
    args = ap.parse_args()

    cap = parse_hmcap(args.capture)
    ir3 = load_ir3_tsv(args.ir3) if args.ir3 else {}
    analysis = build_report(cap, ir3, args)
    print_report(cap, analysis, bool(ir3), args)

    if args.perfetto:
        export_perfetto(cap, analysis["ir3_cache"], analysis["pass_draw_counts"], args.perfetto)
        print(f"\n[perfetto] wrote {args.perfetto}")

    if args.json:
        summary = {
            "proc": cap.proc_name,
            "pid": cap.pid,
            "frames": cap.frames_captured,
            "dropped_calls": cap.dropped_calls,
            "counters": [dataclasses.asdict(c) for c in cap.counters],
            "hazards": dict(analysis["hazards"]),
            "calls": [
                {
                    "seq": c.seq,
                    "frame": c.frame_idx,
                    "cb": c.cb_id,
                    "pass": None if c.pass_idx == 0xFFFFFFFF else c.pass_idx,
                    "kind": CALL_NAMES.get(c.kind, f"op_{c.kind}"),
                    "cpu_us": c.cpu_dur_ns / 1000.0,
                    "gpu_us": gpu_us(c.gpu_ticks, cap.gpu_hz),
                    "lower": decode_lower(c.lower_flags),
                    "counters": c.counter_deltas,
                    "const_hex": c.const_bytes.hex() if c.const_bytes else "",
                    "name": c.name,
                }
                for c in cap.calls
            ],
        }
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(summary, f, indent=2)
        print(f"[json] wrote {args.json}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
