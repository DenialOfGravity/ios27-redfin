#!/usr/bin/env python3
"""Validate repository integrity, patch sequences, and script syntax.

  tools/validate-repo.py [--verbose]

Checks:
  1. Patch sequence in xnu/patches/:
     - Sequential numbering starting at 0001 with no duplicates or gaps.
     - Patch files are non-empty and have valid unified diff markers.
  2. Python script syntax:
     - All tools/**/*.py (incl. tools/agent, tools/hooks, tools/mcp) and installer/**/*.py compile cleanly via py_compile.
  3. Shell script syntax:
     - All tools/**/*.sh, tools/agent/pa, shim/*.sh, and xnu/patches/*.sh pass bash -n check.
"""
import argparse, glob, os, py_compile, re, subprocess, sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def green(text): return f"\033[92m{text}\033[0m"
def red(text): return f"\033[91m{text}\033[0m"
def bold(text): return f"\033[1m{text}\033[0m"


def validate_patches(verbose=False):
    patch_dir = os.path.join(REPO_ROOT, 'xnu/patches')
    if not os.path.isdir(patch_dir):
        if os.path.isdir(os.path.join(REPO_ROOT, 'xnu/src')):
            if verbose:
                print(green("[+] Kernel uses direct git tree in xnu/src/ (no xnu/patches/)"))
            return True
        print(red("[-] Error: Neither xnu/src/ nor xnu/patches/ found"))
        return False
    patch_files = sorted(glob.glob(os.path.join(patch_dir, '*.patch')))
    if not patch_files:
        print(red("[-] Error: No patch files found in xnu/patches/"))
        return False

    errors = []
    seen_numbers = {}

    for path in patch_files:
        fname = os.path.basename(path)
        m = re.match(r'^(\d{4})-(.+)\.patch$', fname)
        if not m:
            errors.append(f"Invalid patch filename format: {fname}")
            continue

        num = int(m.group(1))
        if num in seen_numbers:
            errors.append(f"Duplicate patch number {num:04d}: {fname} and {seen_numbers[num]}")
        seen_numbers[num] = fname

        size = os.path.getsize(path)
        if size == 0:
            errors.append(f"Patch is empty: {fname}")
            continue

        with open(path, 'r', errors='ignore') as f:
            head = f.read(2048)
            if not ('--- ' in head or 'diff ' in head or 'Index:' in head):
                errors.append(f"Patch missing standard diff header: {fname}")

    # Check contiguous sequence. flame folded a few numbers into the patch before them:
    # 0090 into 0089, 0092-0093 into 0091, 0101 into 0100 (one commit each in the xnu tree).
    folded = {90, 92, 93, 101}
    if seen_numbers:
        sorted_nums = sorted(seen_numbers.keys())
        expected = 1
        for num in sorted_nums:
            while expected in folded and expected != num:
                expected += 1
            if num != expected:
                errors.append(f"Gap in patch sequence: expected {expected:04d}, found {num:04d} ({seen_numbers[num]})")
                expected = num + 1
            else:
                expected += 1

    if errors:
        print(red(f"[-] Patch validation failed with {len(errors)} error(s):"))
        for err in errors:
            print(f"    - {err}")
        return False

    print(green(f"[✓] Validated {len(patch_files)} patches (0001-{max(seen_numbers):04d} contiguous, format OK)"))
    return True


def _walk_files(root_dir, *, ext=None, extra_names=()):
    found = []
    if not os.path.isdir(root_dir):
        return found
    for dirpath, dirnames, filenames in os.walk(root_dir):
        dirnames[:] = sorted(d for d in dirnames if d not in ('__pycache__', 'vendor', '.pytest_cache'))
        for fn in sorted(filenames):
            if (ext and fn.endswith(ext)) or fn in extra_names:
                found.append(os.path.join(dirpath, fn))
    return found


def validate_python_scripts(verbose=False):
    py_files = sorted(
        _walk_files(os.path.join(REPO_ROOT, 'tools'), ext='.py') +
        _walk_files(os.path.join(REPO_ROOT, 'installer'), ext='.py')
    )
    errors = []

    for path in py_files:
        rel = os.path.relpath(path, REPO_ROOT)
        try:
            py_compile.compile(path, doraise=True)
            if verbose:
                print(f"    [OK] {rel}")
        except py_compile.PyCompileError as e:
            errors.append(f"{rel}: {e}")

    if errors:
        print(red(f"[-] Python syntax validation failed with {len(errors)} error(s):"))
        for err in errors:
            print(f"    - {err}")
        return False

    print(green(f"[✓] Validated {len(py_files)} Python scripts (syntax OK)"))
    return True


def validate_shell_scripts(verbose=False):
    sh_files = sorted(
        _walk_files(os.path.join(REPO_ROOT, 'tools'), ext='.sh') +
        _walk_files(os.path.join(REPO_ROOT, 'installer'), ext='.sh') +
        glob.glob(os.path.join(REPO_ROOT, 'shim/*.sh')) +
        glob.glob(os.path.join(REPO_ROOT, 'xnu/patches/*.sh'))
    )
    pa_path = os.path.join(REPO_ROOT, 'tools/agent/pa')
    if os.path.isfile(pa_path):
        sh_files.append(pa_path)
    sh_files = sorted(set(sh_files))
    errors = []

    for path in sh_files:
        rel = os.path.relpath(path, REPO_ROOT)
        res = subprocess.run(['bash', '-n', path], capture_output=True, text=True)
        if res.returncode != 0:
            errors.append(f"{rel}: {res.stderr.strip()}")
        elif verbose:
            print(f"    [OK] {rel}")

    if errors:
        print(red(f"[-] Shell syntax validation failed with {len(errors)} error(s):"))
        for err in errors:
            print(f"    - {err}")
        return False

    print(green(f"[✓] Validated {len(sh_files)} Shell scripts (syntax OK)"))
    return True


def main():
    ap = argparse.ArgumentParser(description="Validate repository integrity, patches, and scripts.")
    ap.add_argument('-v', '--verbose', action='store_true', help='Show detailed per-file output')
    a = ap.parse_args()

    print(bold("=== Running ios-sweet Repository Validation ==="))
    ok_patches = validate_patches(a.verbose)
    ok_python = validate_python_scripts(a.verbose)
    ok_shell = validate_shell_scripts(a.verbose)

    if ok_patches and ok_python and ok_shell:
        print(bold(green("\nAll repository integrity checks PASSED successfully!")))
        return 0
    else:
        print(bold(red("\nRepository integrity check FAILED.")))
        return 1


if __name__ == '__main__':
    sys.exit(main())
