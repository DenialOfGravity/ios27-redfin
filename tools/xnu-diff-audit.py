#!/usr/bin/env python3
"""Audit XNU kernel diff hygiene and rebaseability against stock Apple XNU.

Usage:
  tools/xnu-diff-audit.py [options]

Examples:
  python3 tools/xnu-diff-audit.py
  python3 tools/xnu-diff-audit.py --check
  python3 tools/xnu-diff-audit.py --export-patches /tmp/xnu-patches
  python3 tools/xnu-diff-audit.py --target HEAD --json

Classifies every modified stock Apple file in xnu/src/ against the base tag
(default: xnu-12377.121.6-base) into clean topic buckets, reports added vs
modified vs deleted counts and line deltas, checks SWEET/arch preprocessor
guard presence, flags oversized stock-file edits, and optionally exports
per-topic patch series with a dry-run `git apply --check` rebaseability check.
"""

import argparse
import fnmatch
import io
import json
import os
import re
import subprocess
import sys
import tarfile
import tempfile
from collections import defaultdict
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Tuple

DEFAULT_BASE = "xnu-12377.121.6-base"
DEFAULT_SUBPATH = "xnu/src"
DEFAULT_MAX_FILE_LINES = 100
DEFAULT_MAX_FILES = 85
DEFAULT_MAX_TOTAL_LINES = 3000
DEFAULT_TOP_N = 15

# Ordered topic definitions: (topic_name, description, patch_number)
TOPICS: List[Tuple[str, str, int]] = [
    ("build", "Build system, file lists, config, host/toolchain portability", 1),
    ("arm64-platform", "ARM64/SM7250 bring-up, pexpert, pmap, traps, serial/fbcon", 2),
    ("iokit-hooks", "IOKit core matching, init, platform driver hooks, and the libkern C++ (OSKext) runtime", 3),
    ("crypto", "In-kernel BearSSL/PRNG fallback for corecrypto and prng_random", 4),
    ("mach", "Mach IPC, kernel debug, and printf hooks", 5),
    ("vm-shared-region", "Shared cache, dyld pager, and non-PAC arm64e VM fixups", 6),
    ("bsd-process", "BSD init/shutdown, syscalls, posix_spawn, pthread, sysctl", 7),
    ("vfs-amfi-sandbox", "VFS, code signing, trustcache, lockdown mode, AMFI hooks", 8),
    ("other", "Uncategorized stock Apple files (must be empty for --check)", 99),
]

TOPIC_ORDER = {name: idx for idx, (name, _, _) in enumerate(TOPICS)}
TOPIC_PATCH_NUM = {name: num for name, _, num in TOPICS}
TOPIC_DESC = {name: desc for name, desc, _ in TOPICS}

# First-match classification rules on paths relative to xnu/src/
TOPIC_RULES: List[Tuple[str, List[str]]] = [
    ("build", [
        "Makefile",
        "*/Makefile",
        "*/Makefile.template",
        "makedefs/*",
        "config/*",
        "SETUP/*",
        "*/conf/files",
        "*/conf/files.*",
        "bsd/kern/makesyscalls.sh",
        "libkern/os/base.h",
        "osfmk/arm64/corecrypto/arm64_isa_compatibility.h",
    ]),
    ("crypto", [
        "libkern/crypto/*",
        "osfmk/prng/*",
    ]),
    ("vm-shared-region", [
        "osfmk/vm/*",
        "osfmk/mach/shared_region.h",
        "bsd/vm/*",
    ]),
    ("arm64-platform", [
        "pexpert/*",
        "osfmk/arm/*",
        "osfmk/arm64/*",
        "osfmk/console/*",
        "bsd/dev/arm/*",
    ]),
    ("iokit-hooks", [
        "iokit/*",
        "libkern/c++/*",   # OSKext / OSObject: the kext and IOKit C++ runtime (DSP-05)
        "libkern/libkern/c++/*",  # core libkern C++ headers (USR-13: OSMetaClass.h vtable padding)
    ]),
    ("mach", [
        "osfmk/ipc/*",
        "osfmk/kern/*",
        "osfmk/mach/*",
        "osfmk/device/*",
    ]),
    ("vfs-amfi-sandbox", [
        "bsd/vfs/*",
        "bsd/hfs/*",
        "bsd/miscfs/*",
        "bsd/security/*",
        "security/*",
        "bsd/kern/kern_cs.c",
        "bsd/kern/kern_trustcache.c",
        "bsd/kern/lockdown_mode.c",
    ]),
    ("bsd-process", [
        "bsd/kern/*",
        "bsd/sys/*",
        "bsd/pthread/*",
    ]),
]

# Grandfathered KRN-01/KRN-02 baseline caps (ins + del) for the 6 stock Apple
# files that currently exceed DEFAULT_MAX_FILE_LINES (100). Each is pinned to
# its exact baseline delta so future tasks cannot grow them silently; they are
# candidates for extraction into sweet_*.c helpers once USR-01 is stable.
DEFAULT_ALLOWLIST: Dict[str, int] = {
    "xnu/src/osfmk/arm64/sleh.c": 387,
    "xnu/src/osfmk/prng/prng_random.c": 148,
    "xnu/src/pexpert/arm/pe_serial.c": 146,
    "xnu/src/pexpert/arm/pe_fiq.c": 144,
    "xnu/src/osfmk/arm64/cpu.c": 102,
    "xnu/src/osfmk/arm64/start.s": 101,
}

# Patterns indicating non-C build/table files where #ifdef guards do not apply
BUILD_OR_TABLE_PATTERNS = [
    "Makefile",
    "*/Makefile",
    "*/Makefile.template",
    "makedefs/*",
    "config/*",
    "*/conf/files",
    "*/conf/files.*",
    "bsd/kern/makesyscalls.sh",
    "bsd/kern/syscalls.master",
]

SWEET_GUARD_RE = re.compile(
    r"^\s*#\s*(?:if|ifdef|ifndef|elif)\b.*\b(CONFIG_NAMI|ARM64_BOARD_CONFIG_NAMI|BOARD_CONFIG_NAMI|NAMI|CONFIG_SWEET|ARM64_BOARD_CONFIG_SWEET|BOARD_CONFIG_SWEET|SWEET_APFS|SWEET)\b"
)
ARCH_GUARD_RE = re.compile(
    r"^\s*#\s*(?:if|ifdef|ifndef|elif|else)\b.*("
    r"!\s*defined\s*\(\s*APPLE_ARM64_ARCH_FAMILY\s*\)"
    r"|!\s*defined\s*\(\s*HAS_APPLE_PAC\s*\)"
    r"|!\s*__has_feature\s*\(\s*ptrauth_calls\s*\)"
    r"|__has_feature\s*\(\s*ptrauth_calls\s*\)"
    r"|DYLD_PAGER_ARM64E_FIXUPS"
    r"|defined\s*\(\s*__arm64__\s*\)"
    r")"
)


@dataclass
class FileDelta:
    path: str
    rel_path: str
    status: str  # 'A', 'M', 'D', etc.
    insertions: int
    deletions: int
    binary: bool = False
    topic: str = "other"
    guard_status: str = "n/a"  # sweet-guarded, arch-guarded, build/table, unguarded
    guards_found: List[str] = field(default_factory=list)

    @property
    def total_lines(self) -> int:
        return self.insertions + self.deletions


class Color:
    def __init__(self, enabled: bool):
        self.enabled = enabled

    def _wrap(self, code: str, text: str) -> str:
        return f"\033[{code}m{text}\033[0m" if self.enabled else text

    def bold(self, text: str) -> str:
        return self._wrap("1", text)

    def green(self, text: str) -> str:
        return self._wrap("92", text)

    def yellow(self, text: str) -> str:
        return self._wrap("93", text)

    def red(self, text: str) -> str:
        return self._wrap("91", text)

    def cyan(self, text: str) -> str:
        return self._wrap("96", text)

    def dim(self, text: str) -> str:
        return self._wrap("2", text)


def run_git(args: List[str], cwd: str, text: bool = True, check: bool = True) -> subprocess.CompletedProcess:
    return subprocess.run(
        ["git", *args],
        cwd=cwd,
        capture_output=True,
        text=text,
        check=check,
    )


def find_repo_root() -> str:
    res = run_git(["rev-parse", "--show-toplevel"], cwd=os.getcwd())
    return res.stdout.strip()


def classify_topic(rel_path: str) -> str:
    for topic, patterns in TOPIC_RULES:
        for pat in patterns:
            if fnmatch.fnmatch(rel_path, pat):
                return topic
    return "other"


def is_build_or_table(rel_path: str) -> bool:
    return any(fnmatch.fnmatch(rel_path, pat) for pat in BUILD_OR_TABLE_PATTERNS)


def diff_ref_args(base: str, target: Optional[str]) -> List[str]:
    if target:
        return [base, target]
    return [base]


def collect_deltas(repo_root: str, base: str, target: Optional[str], subpath: str) -> List[FileDelta]:
    refs = diff_ref_args(base, target)
    subpath_clean = subpath.rstrip("/")
    prefix = subpath_clean + "/"

    ns_res = run_git(
        ["diff", "--no-renames", "--name-status", *refs, "--", subpath_clean],
        cwd=repo_root,
    )
    status_by_path: Dict[str, str] = {}
    for line in ns_res.stdout.splitlines():
        if not line.strip():
            continue
        parts = line.split("\t", 1)
        if len(parts) == 2:
            status_by_path[parts[1]] = parts[0][0]

    num_res = run_git(
        ["diff", "--no-renames", "--numstat", *refs, "--", subpath_clean],
        cwd=repo_root,
    )
    deltas: List[FileDelta] = []
    for line in num_res.stdout.splitlines():
        if not line.strip():
            continue
        parts = line.split("\t")
        if len(parts) != 3:
            continue
        ins_s, del_s, path = parts
        is_bin = (ins_s == "-" or del_s == "-")
        ins = 0 if is_bin else int(ins_s)
        dels = 0 if is_bin else int(del_s)
        rel_path = path[len(prefix):] if path.startswith(prefix) else path
        status = status_by_path.get(path, "M")
        topic = classify_topic(rel_path) if status == "M" else "n/a"
        deltas.append(
            FileDelta(
                path=path,
                rel_path=rel_path,
                status=status,
                insertions=ins,
                deletions=dels,
                binary=is_bin,
                topic=topic,
            )
        )
    deltas.sort(key=lambda d: d.path)
    return deltas


def inspect_guards(repo_root: str, base: str, target: Optional[str], modified: List[FileDelta]) -> None:
    if not modified:
        return
    refs = diff_ref_args(base, target)
    paths = [d.path for d in modified]
    res = run_git(
        ["diff", "--no-renames", "-U0", *refs, "--", *paths],
        cwd=repo_root,
    )

    added_by_file: Dict[str, List[str]] = defaultdict(list)
    cur_file: Optional[str] = None
    for line in res.stdout.splitlines():
        if line.startswith("diff --git "):
            cur_file = None
        elif line.startswith("+++ b/"):
            cur_file = line[6:]
        elif line.startswith("+") and not line.startswith("+++") and cur_file:
            added_by_file[cur_file].append(line[1:])

    for d in modified:
        if is_build_or_table(d.rel_path):
            d.guard_status = "build/table"
            d.guards_found = []
            continue
        added_lines = added_by_file.get(d.path, [])
        sweet_hits = sorted({m.group(1) for l in added_lines for m in SWEET_GUARD_RE.finditer(l)})
        arch_hits = sorted({m.group(1) for l in added_lines for m in ARCH_GUARD_RE.finditer(l)})
        if sweet_hits:
            d.guard_status = "sweet-guarded"
            d.guards_found = sweet_hits
        elif arch_hits:
            d.guard_status = "arch-guarded"
            d.guards_found = arch_hits
        else:
            d.guard_status = "unguarded"
            d.guards_found = []


def generate_topic_patches(
    repo_root: str,
    base: str,
    target: Optional[str],
    by_topic: Dict[str, List[FileDelta]],
) -> List[Tuple[str, str, bytes, List[str]]]:
    """Return list of (topic, filename, patch_bytes, file_paths) in deterministic order."""
    refs = diff_ref_args(base, target)
    patches: List[Tuple[str, str, bytes, List[str]]] = []
    for topic, _, patch_num in TOPICS:
        files = by_topic.get(topic, [])
        if not files:
            continue
        file_paths = [f.path for f in files]
        res = run_git(
            ["diff", "--no-renames", "--binary", *refs, "--", *file_paths],
            cwd=repo_root,
            text=False,
        )
        fname = f"{patch_num:02d}-{topic}.patch"
        patches.append((topic, fname, res.stdout, file_paths))
    return patches


def _safe_extract_tar(tar_bytes: bytes, dest_dir: str) -> None:
    with tarfile.open(fileobj=io.BytesIO(tar_bytes), mode="r:") as tf:
        if hasattr(tarfile, "data_filter"):
            tf.extractall(path=dest_dir, filter="data")
        else:
            tf.extractall(path=dest_dir)


def verify_patches_against_base(
    repo_root: str,
    base: str,
    patches: List[Tuple[str, str, bytes, List[str]]],
) -> Tuple[bool, List[Dict[str, object]]]:
    """Verify every topic patch applies cleanly against `base` individually and sequentially."""
    all_files = sorted({p for _, _, _, fpaths in patches for p in fpaths})
    results: List[Dict[str, object]] = []
    if not all_files:
        return True, results

    arch = run_git(["archive", base, "--", *all_files], cwd=repo_root, text=False)

    # 1. Verify each topic patch independently against clean base
    all_ok = True
    with tempfile.TemporaryDirectory(prefix="xnu-audit-iso-") as tmpdir:
        _safe_extract_tar(arch.stdout, tmpdir)
        for topic, fname, pbytes, fpaths in patches:
            r = subprocess.run(
                ["git", "apply", "--check", "--whitespace=nowarn", "-"],
                input=pbytes,
                cwd=tmpdir,
                capture_output=True,
            )
            ok = (r.returncode == 0)
            if not ok:
                all_ok = False
            results.append({
                "topic": topic,
                "patch": fname,
                "files": len(fpaths),
                "bytes": len(pbytes),
                "isolated_ok": ok,
                "isolated_error": r.stderr.decode("utf-8", errors="replace").strip() if not ok else "",
            })

    # 2. Verify full series applies sequentially without cross-topic conflicts
    with tempfile.TemporaryDirectory(prefix="xnu-audit-seq-") as tmpdir:
        _safe_extract_tar(arch.stdout, tmpdir)
        for idx, (topic, fname, pbytes, _) in enumerate(patches):
            r = subprocess.run(
                ["git", "apply", "--whitespace=nowarn", "-"],
                input=pbytes,
                cwd=tmpdir,
                capture_output=True,
            )
            ok = (r.returncode == 0)
            if not ok:
                all_ok = False
            results[idx]["series_ok"] = ok
            results[idx]["series_error"] = r.stderr.decode("utf-8", errors="replace").strip() if not ok else ""

    return all_ok, results


def export_patches_to_dir(
    out_dir: str,
    patches: List[Tuple[str, str, bytes, List[str]]],
    verify_results: Optional[List[Dict[str, object]]] = None,
) -> None:
    os.makedirs(out_dir, exist_ok=True)
    series_lines = []
    for _, fname, pbytes, _ in patches:
        out_path = os.path.join(out_dir, fname)
        with open(out_path, "wb") as f:
            f.write(pbytes)
        series_lines.append(fname)
    with open(os.path.join(out_dir, "series"), "w", encoding="utf-8") as f:
        for line in series_lines:
            f.write(line + "\n")
    if verify_results is not None:
        manifest = {
            "patches": verify_results,
            "series": series_lines,
        }
        with open(os.path.join(out_dir, "manifest.json"), "w", encoding="utf-8") as f:
            json.dump(manifest, f, indent=2)
            f.write("\n")


def load_allowlist(args: argparse.Namespace) -> Dict[str, int]:
    allowlist: Dict[str, int] = {} if args.no_default_allowlist else dict(DEFAULT_ALLOWLIST)
    if args.allowlist:
        with open(args.allowlist, "r", encoding="utf-8") as f:
            extra = json.load(f)
        if not isinstance(extra, dict):
            raise ValueError("--allowlist JSON must be an object mapping file paths to max changed lines")
        for k, v in extra.items():
            allowlist[str(k)] = int(v)
    return allowlist


def evaluate_checks(
    modified: List[FileDelta],
    deleted: List[FileDelta],
    by_topic: Dict[str, List[FileDelta]],
    max_file_lines: int,
    max_files: int,
    max_total_lines: int,
    allowlist: Dict[str, int],
    allow_other: bool,
    allow_deletes: bool,
    rebase_ok: Optional[bool],
    strict_budgets: bool = False,
) -> Tuple[bool, List[str], List[str], List[Tuple[FileDelta, int]]]:
    failures: List[str] = []
    advisories: List[str] = []
    allowlisted_oversize: List[Tuple[FileDelta, int]] = []
    budget_dest = failures if strict_budgets else advisories

    if len(modified) > max_files:
        budget_dest.append(
            f"Modified Apple file count {len(modified)} exceeds target --max-files={max_files}."
        )

    total_mod_lines = sum(d.total_lines for d in modified)
    if total_mod_lines > max_total_lines:
        budget_dest.append(
            f"Modified Apple total churn {total_mod_lines} lines exceeds target --max-total-lines={max_total_lines}."
        )

    if deleted and not allow_deletes:
        failures.append(
            f"Deleted {len(deleted)} stock Apple file(s): {', '.join(d.path for d in deleted[:5])}"
        )

    other_files = by_topic.get("other", [])
    if other_files and not allow_other:
        failures.append(
            f"{len(other_files)} modified Apple file(s) fell into uncategorized 'other' bucket: "
            + ", ".join(d.rel_path for d in other_files)
        )

    for d in modified:
        cap = allowlist.get(d.path)
        if cap is not None:
            if d.total_lines > cap:
                budget_dest.append(
                    f"Allowlisted file {d.path} grew to {d.total_lines} lines (+{d.insertions}/-{d.deletions}), "
                    f"above baseline {cap}."
                )
            elif d.total_lines > max_file_lines:
                allowlisted_oversize.append((d, cap))
        elif d.total_lines > max_file_lines:
            budget_dest.append(
                f"Modified Apple file {d.path} has {d.total_lines} changed lines (+{d.insertions}/-{d.deletions}), "
                f"above target --max-file-lines={max_file_lines} (consider extracting into Sweet*/sweet_*)."
            )

    if rebase_ok is False:
        failures.append("Dry-run rebase check (`git apply --check`) failed for one or more topic patches.")

    return (len(failures) == 0), failures, advisories, allowlisted_oversize


def build_json_report(
    base: str,
    target: Optional[str],
    subpath: str,
    added: List[FileDelta],
    modified: List[FileDelta],
    deleted: List[FileDelta],
    by_topic: Dict[str, List[FileDelta]],
    max_file_lines: int,
    max_files: int,
    max_total_lines: int,
    allowlist: Dict[str, int],
    rebase_ok: Optional[bool],
    rebase_results: Optional[List[Dict[str, object]]],
    check_passed: Optional[bool],
    check_failures: List[str],
    check_advisories: List[str],
    export_dir: Optional[str],
) -> Dict[str, object]:
    guard_counts: Dict[str, int] = defaultdict(int)
    for d in modified:
        guard_counts[d.guard_status] += 1

    topics_out = {}
    for topic, desc, patch_num in TOPICS:
        files = by_topic.get(topic, [])
        if not files and topic == "other":
            continue
        topics_out[topic] = {
            "patch_num": patch_num,
            "description": desc,
            "file_count": len(files),
            "insertions": sum(f.insertions for f in files),
            "deletions": sum(f.deletions for f in files),
            "total_lines": sum(f.total_lines for f in files),
            "files": [
                {
                    "path": f.path,
                    "rel_path": f.rel_path,
                    "insertions": f.insertions,
                    "deletions": f.deletions,
                    "total_lines": f.total_lines,
                    "guard_status": f.guard_status,
                    "guards": f.guards_found,
                    "allowlist_cap": allowlist.get(f.path),
                }
                for f in files
            ],
        }

    oversized = [
        {
            "path": d.path,
            "topic": d.topic,
            "insertions": d.insertions,
            "deletions": d.deletions,
            "total_lines": d.total_lines,
            "allowlist_cap": allowlist.get(d.path),
            "within_allowlist": (allowlist.get(d.path) is not None and d.total_lines <= allowlist[d.path]),
        }
        for d in sorted(modified, key=lambda x: (-x.total_lines, x.path))
        if d.total_lines > max_file_lines
    ]

    return {
        "base": base,
        "target": target or "WORKTREE",
        "subpath": subpath,
        "summary": {
            "added": {
                "files": len(added),
                "insertions": sum(d.insertions for d in added),
                "deletions": sum(d.deletions for d in added),
            },
            "modified": {
                "files": len(modified),
                "insertions": sum(d.insertions for d in modified),
                "deletions": sum(d.deletions for d in modified),
                "total_lines": sum(d.total_lines for d in modified),
            },
            "deleted": {
                "files": len(deleted),
                "insertions": sum(d.insertions for d in deleted),
                "deletions": sum(d.deletions for d in deleted),
            },
            "total": {
                "files": len(added) + len(modified) + len(deleted),
                "insertions": sum(d.insertions for d in added + modified + deleted),
                "deletions": sum(d.deletions for d in added + modified + deleted),
            },
        },
        "guards": dict(sorted(guard_counts.items())),
        "budgets": {
            "max_file_lines": max_file_lines,
            "max_files": max_files,
            "max_total_lines": max_total_lines,
        },
        "oversized_files": oversized,
        "topics": topics_out,
        "export_dir": export_dir,
        "rebase_verify": {
            "ok": rebase_ok,
            "patches": rebase_results,
        } if rebase_results is not None else None,
        "check": {
            "passed": check_passed,
            "failures": check_failures,
            "advisories": check_advisories,
        } if check_passed is not None else None,
    }


def print_text_report(
    c: Color,
    base: str,
    target: Optional[str],
    subpath: str,
    added: List[FileDelta],
    modified: List[FileDelta],
    deleted: List[FileDelta],
    by_topic: Dict[str, List[FileDelta]],
    top_n: int,
    max_file_lines: int,
    max_files: int,
    max_total_lines: int,
    allowlist: Dict[str, int],
    show_files: bool,
    rebase_ok: Optional[bool],
    rebase_results: Optional[List[Dict[str, object]]],
    export_dir: Optional[str],
    run_check: bool,
    check_passed: bool,
    check_failures: List[str],
    check_advisories: List[str],
    allowlisted_oversize: List[Tuple[FileDelta, int]],
    strict_budgets: bool = False,
) -> None:
    tgt = target or "working tree"
    print(c.bold(f"=== XNU Diff Hygiene Audit ({base} .. {tgt}, path: {subpath}/) ==="))

    add_ins = sum(d.insertions for d in added)
    mod_ins = sum(d.insertions for d in modified)
    mod_del = sum(d.deletions for d in modified)
    del_del = sum(d.deletions for d in deleted)
    tot_files = len(added) + len(modified) + len(deleted)
    tot_ins = add_ins + mod_ins
    tot_del = mod_del + del_del

    print()
    print(c.bold("Overall Delta:"))
    print(f"  Added    (A): {len(added):4d} files   +{add_ins:<7d} / -0")
    print(f"  Modified (M): {len(modified):4d} files   +{mod_ins:<7d} / -{mod_del:<5d} (total churn: {mod_ins + mod_del})")
    print(f"  Deleted  (D): {len(deleted):4d} files   +0       / -{del_del:<5d}")
    print(f"  Total       : {tot_files:4d} files   +{tot_ins:<7d} / -{tot_del:<5d}")

    # Topic summary table
    print()
    print(c.bold("Modified Stock Apple Files by Topic:"))
    print(f"  {'Topic':<18s} {'Files':>5s}  {'+Ins':>6s}  {'-Del':>5s}  {'Total':>6s}  Description")
    print(f"  {'-' * 18} {'-' * 5}  {'-' * 6}  {'-' * 5}  {'-' * 6}  {'-' * 40}")
    for topic, desc, _ in TOPICS:
        files = by_topic.get(topic, [])
        if not files and topic == "other":
            continue
        t_ins = sum(f.insertions for f in files)
        t_del = sum(f.deletions for f in files)
        t_tot = t_ins + t_del
        label = c.red(f"{topic:<18s}") if (topic == "other" and files) else f"{topic:<18s}"
        print(f"  {label} {len(files):5d}  +{t_ins:5d}  -{t_del:4d}  {t_tot:6d}  {desc}")

    # Per-topic per-file listing
    if show_files:
        print()
        print(c.bold("Per-Topic Modified Apple Files:"))
        for topic, _, _ in TOPICS:
            files = by_topic.get(topic, [])
            if not files:
                continue
            t_ins = sum(f.insertions for f in files)
            t_del = sum(f.deletions for f in files)
            print(f"  {c.cyan(topic)} ({len(files)} files, +{t_ins}/-{t_del}):")
            for f in files:
                tag = f.guard_status
                if tag == "sweet-guarded":
                    tag_s = c.green(f"[{tag}]")
                elif tag == "arch-guarded":
                    tag_s = c.cyan(f"[{tag}]")
                elif tag == "build/table":
                    tag_s = c.dim(f"[{tag}]")
                else:
                    tag_s = c.yellow(f"[{tag}]")
                cap = allowlist.get(f.path)
                warn = ""
                if f.total_lines > max_file_lines:
                    if cap is not None and f.total_lines <= cap:
                        warn = c.dim(f" (allowlisted <={cap})")
                    else:
                        warn = c.red(f" (OVER >{max_file_lines})")
                print(f"    +{f.insertions:4d} -{f.deletions:3d}  {f.rel_path:<54s} {tag_s}{warn}")

    # Guard summary
    guard_counts: Dict[str, int] = defaultdict(int)
    unguarded_files: List[FileDelta] = []
    for d in modified:
        guard_counts[d.guard_status] += 1
        if d.guard_status == "unguarded":
            unguarded_files.append(d)

    print()
    print(c.bold("Guard Hygiene (Modified Stock Apple Files):"))
    print(
        f"  sweet-guarded: {guard_counts['sweet-guarded']}  |  "
        f"arch-guarded: {guard_counts['arch-guarded']}  |  "
        f"build/table: {guard_counts['build/table']}  |  "
        f"unguarded: {guard_counts['unguarded']}"
    )
    if unguarded_files:
        print(c.dim("  Unguarded C/header/asm edits (iOS 27 ABI / generic compat or guard candidates):"))
        for f in sorted(unguarded_files, key=lambda x: (-x.total_lines, x.rel_path)):
            print(f"    +{f.insertions:4d} -{f.deletions:3d}  {f.rel_path} ({f.topic})")

    # Top largest stock-file edits
    print()
    print(c.bold(f"Top {min(top_n, len(modified))} Largest Stock-File Edits (threshold: >{max_file_lines} changed lines):"))
    for f in sorted(modified, key=lambda x: (-x.total_lines, x.rel_path))[:top_n]:
        cap = allowlist.get(f.path)
        if f.total_lines > max_file_lines:
            if cap is not None and f.total_lines <= cap:
                status = c.yellow(f"ALLOWLISTED (<={cap})")
            else:
                status = c.red(f"EXCEEDS >{max_file_lines}")
        else:
            status = c.green("OK")
        print(
            f"  {f.total_lines:4d} (+{f.insertions:3d}/-{f.deletions:2d})  "
            f"{f.rel_path:<46s}  [{f.topic:<16s}]  {status}"
        )

    # Export / rebase verification
    if rebase_results is not None:
        print()
        hdr = f"Per-Topic Patch Export & Rebase Check ({export_dir}):" if export_dir else "Dry-Run Rebase Check (git apply --check vs base):"
        print(c.bold(hdr))
        for r in rebase_results:
            iso = c.green("iso:OK") if r["isolated_ok"] else c.red("iso:FAIL")
            seq = c.green("seq:OK") if r["series_ok"] else c.red("seq:FAIL")
            print(f"  {r['patch']:<26s}  {r['files']:2d} files  {r['bytes']:7d} B  [{iso} | {seq}]")
            if r["isolated_error"]:
                print(c.red(f"    isolated error: {r['isolated_error']}"))
            if r["series_error"]:
                print(c.red(f"    series error:   {r['series_error']}"))

    # Check verdict
    if run_check:
        print()
        print(c.bold("Hygiene Check Verdict:"))
        mode_s = "enforced (--strict-budgets)" if strict_budgets else "advisory metrics"
        print(
            f"  Headroom ({mode_s}): files {len(modified)}/{max_files}, "
            f"churn {mod_ins + mod_del}/{max_total_lines} lines, "
            f"per-file target {max_file_lines} lines "
            f"({len(allowlisted_oversize)} allowlisted grandfathered)"
        )
        if check_advisories:
            print(c.yellow(f"  [ADVISORY] {len(check_advisories)} headroom metric note(s):"))
            for note in check_advisories:
                print(c.yellow(f"    - {note}"))
        if check_passed:
            print(c.bold(c.green("[PASS] XNU structural hygiene and rebaseability checks passed.")))
        else:
            print(c.bold(c.red(f"[FAIL] {len(check_failures)} hygiene check failure(s):")))
            for err in check_failures:
                print(c.red(f"  - {err}"))


def parse_args(argv: Optional[List[str]] = None) -> argparse.Namespace:
    ap = argparse.ArgumentParser(
        description="Audit XNU Apple-file diff hygiene and topic-patch rebaseability."
    )
    ap.add_argument("--base", default=DEFAULT_BASE, help=f"Stock Apple base ref (default: {DEFAULT_BASE})")
    ap.add_argument("--target", default=None, help="Target git ref to compare against base (default: working tree)")
    ap.add_argument("--path", default=DEFAULT_SUBPATH, help=f"Kernel source subpath (default: {DEFAULT_SUBPATH})")
    ap.add_argument("--top", type=int, default=DEFAULT_TOP_N, help=f"Number of largest edits to list (default: {DEFAULT_TOP_N})")
    ap.add_argument(
        "--max-file-lines",
        type=int,
        default=DEFAULT_MAX_FILE_LINES,
        help=f"Per-file changed line threshold (ins+del) for modified Apple files (default: {DEFAULT_MAX_FILE_LINES})",
    )
    ap.add_argument(
        "--max-files",
        type=int,
        default=DEFAULT_MAX_FILES,
        help=f"Maximum modified stock Apple files allowed by --check (default: {DEFAULT_MAX_FILES})",
    )
    ap.add_argument(
        "--max-total-lines",
        type=int,
        default=DEFAULT_MAX_TOTAL_LINES,
        help=f"Maximum total modified Apple file churn (ins+del) allowed by --check (default: {DEFAULT_MAX_TOTAL_LINES})",
    )
    ap.add_argument(
        "--allowlist",
        default=None,
        help="Optional JSON file mapping xnu/src/... paths to per-file line caps (merged with default baseline)",
    )
    ap.add_argument(
        "--no-default-allowlist",
        action="store_true",
        help="Disable the built-in KRN-01/KRN-02 6-file baseline allowlist",
    )
    ap.add_argument(
        "--allow-other",
        action="store_true",
        help="Allow uncategorized ('other') modified Apple files during --check",
    )
    ap.add_argument(
        "--allow-deletes",
        action="store_true",
        help="Allow deleted stock Apple files during --check",
    )
    ap.add_argument(
        "--summary",
        action="store_true",
        help="Omit per-topic per-file listing for compact output",
    )
    ap.add_argument(
        "--export-patches",
        metavar="DIR",
        default=None,
        help="Export per-topic patches for modified Apple files into DIR and verify applicability against --base",
    )
    ap.add_argument(
        "--verify-rebase",
        action="store_true",
        help="Run dry-run `git apply --check` verification of per-topic patches against --base",
    )
    ap.add_argument(
        "--no-verify",
        action="store_true",
        help="Skip dry-run `git apply --check` when using --export-patches",
    )
    ap.add_argument(
        "--check",
        action="store_true",
        help="Enforce structural hygiene (no deletes, no 'other' bucket, clean rebase) and report headroom metrics",
    )
    ap.add_argument(
        "--strict-budgets",
        action="store_true",
        help="Also fail --check if modified file count, total churn, or per-file line targets are exceeded",
    )
    ap.add_argument("--json", action="store_true", help="Output structured JSON report to stdout")
    ap.add_argument("--no-color", action="store_true", help="Disable ANSI color output")
    return ap.parse_args(argv)


def main(argv: Optional[List[str]] = None) -> int:
    args = parse_args(argv)
    try:
        repo_root = find_repo_root()
        # Verify base ref exists
        run_git(["rev-parse", "--verify", args.base], cwd=repo_root)
        if args.target:
            run_git(["rev-parse", "--verify", args.target], cwd=repo_root)
        allowlist = load_allowlist(args)
    except (subprocess.CalledProcessError, ValueError, OSError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    deltas = collect_deltas(repo_root, args.base, args.target, args.path)
    added = [d for d in deltas if d.status == "A"]
    modified = [d for d in deltas if d.status == "M"]
    deleted = [d for d in deltas if d.status == "D"]

    inspect_guards(repo_root, args.base, args.target, modified)

    by_topic: Dict[str, List[FileDelta]] = defaultdict(list)
    for d in modified:
        by_topic[d.topic].append(d)

    do_verify = args.verify_rebase or args.check or (args.export_patches is not None and not args.no_verify)
    rebase_ok: Optional[bool] = None
    rebase_results: Optional[List[Dict[str, object]]] = None

    patches: Optional[List[Tuple[str, str, bytes, List[str]]]] = None
    if args.export_patches is not None or do_verify:
        patches = generate_topic_patches(repo_root, args.base, args.target, by_topic)
        if do_verify:
            rebase_ok, rebase_results = verify_patches_against_base(repo_root, args.base, patches)
        if args.export_patches is not None:
            export_patches_to_dir(args.export_patches, patches, rebase_results)

    check_passed, check_failures, check_advisories, allowlisted_oversize = evaluate_checks(
        modified=modified,
        deleted=deleted,
        by_topic=by_topic,
        max_file_lines=args.max_file_lines,
        max_files=args.max_files,
        max_total_lines=args.max_total_lines,
        allowlist=allowlist,
        allow_other=args.allow_other,
        allow_deletes=args.allow_deletes,
        rebase_ok=rebase_ok,
        strict_budgets=args.strict_budgets,
    )

    if args.json:
        report = build_json_report(
            base=args.base,
            target=args.target,
            subpath=args.path,
            added=added,
            modified=modified,
            deleted=deleted,
            by_topic=by_topic,
            max_file_lines=args.max_file_lines,
            max_files=args.max_files,
            max_total_lines=args.max_total_lines,
            allowlist=allowlist,
            rebase_ok=rebase_ok,
            rebase_results=rebase_results,
            check_passed=check_passed if args.check else None,
            check_failures=check_failures if args.check else [],
            check_advisories=check_advisories if args.check else [],
            export_dir=args.export_patches,
        )
        print(json.dumps(report, indent=2))
    else:
        use_color = (not args.no_color) and sys.stdout.isatty()
        print_text_report(
            c=Color(use_color),
            base=args.base,
            target=args.target,
            subpath=args.path,
            added=added,
            modified=modified,
            deleted=deleted,
            by_topic=by_topic,
            top_n=args.top,
            max_file_lines=args.max_file_lines,
            max_files=args.max_files,
            max_total_lines=args.max_total_lines,
            allowlist=allowlist,
            show_files=not args.summary,
            rebase_ok=rebase_ok,
            rebase_results=rebase_results,
            export_dir=args.export_patches,
            run_check=args.check,
            check_passed=check_passed,
            check_failures=check_failures,
            check_advisories=check_advisories,
            allowlisted_oversize=allowlisted_oversize,
            strict_budgets=args.strict_budgets,
        )

    if args.check and not check_passed:
        return 1
    if do_verify and rebase_ok is False:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
