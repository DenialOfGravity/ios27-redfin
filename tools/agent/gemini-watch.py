#!/usr/bin/env python3
"""Block until the owner's Gemini browser tab needs attention, then print why (one JSON line) and exit 0.

Wakes on:
  turn_ready   gemini-ready.json seq went above --seq (Gemini finished a turn and waits for input)
  limit        a usage-limit / quota notice: the extension's `limitNotice`, a `limit_notice` event,
               or limit wording in the latest Gemini turn / status line
  model_auto   the model picker label (`modelLabel`) reads "Auto" (state or `model_changed` event)

Conditions already present at start fire at once, so a re-armed watcher does not miss them; after reporting one,
re-arm with --ack-limit / --ack-auto to ignore that same condition until it changes.

See .claude/skills/gemini-tab/SKILL.md. Reads files only; never sends anything to Gemini.
"""
import argparse
import glob
import json
import os
import re
import sys
import time

LIMIT_RE = re.compile(
    r"\b(reached|hit|exceeded|used up)\s+(your|the|its)?\s*(daily\s+|usage\s+|message\s+|rate\s+|prompt\s+)?"
    r"(limit|quota)\b"
    r"|\blimit\s+(resets|will\s+reset|refreshes)\b"
    r"|\b(out\s+of|no\s+more)\s+(quota|requests|messages|prompts)\b"
    r"|\bquota\b.*\b(exceeded|reached|exhausted)\b",
    re.I,
)
AUTO_RE = re.compile(r"^\s*auto\b", re.I)


def find_dir():
    cands = sorted(glob.glob("/mnt/c/Users/*/.t3/scratch/*gemini*"), key=os.path.getmtime, reverse=True)
    return cands[0] if cands else None


def load(path):
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def last_model_turn(state):
    for t in reversed(state.get("turns") or []):
        if t.get("role") == "model":
            return t.get("text") or ""
    return ""


def limit_of(state):
    ln = state.get("limitNotice")
    if ln:
        return ln.get("text") if isinstance(ln, dict) else str(ln)
    status = state.get("currentStatus") or ""
    if LIMIT_RE.search(status):
        return status
    turn = last_model_turn(state)
    # Long turns are task reports that may discuss limits in passing; real notices are short.
    if turn and len(turn) < 1500 and LIMIT_RE.search(turn[-600:]):
        return turn[-400:]
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dir", help="mirror folder (default: newest /mnt/c/Users/*/.t3/scratch/*gemini*)")
    ap.add_argument("--seq", type=int, help="wake when ready seq exceeds this (default: current seq)")
    ap.add_argument("--ack-limit", action="store_true", help="ignore the limit notice present at start")
    ap.add_argument("--ack-auto", action="store_true", help="ignore an Auto model label present at start")
    ap.add_argument("--interval", type=float, default=2.0)
    a = ap.parse_args()

    d = a.dir or find_dir()
    if not d or not os.path.isdir(d):
        sys.exit("gemini-watch: no Gemini mirror folder found")
    ready_f, state_f, events_f = (os.path.join(d, n) for n in ("gemini-ready.json", "gemini-state.json", "gemini-events.jsonl"))

    seq0 = a.seq if a.seq is not None else ((load(ready_f) or {}).get("seq") or 0)
    st0 = load(state_f) or {}
    base_limit = limit_of(st0) if a.ack_limit else None
    base_auto = bool(AUTO_RE.search(st0.get("modelLabel") or "")) if a.ack_auto else False
    ev_off = os.path.getsize(events_f) if os.path.exists(events_f) else 0
    print(f"[gemini-watch] {d} seq>{seq0} model={st0.get('modelLabel')!r}", file=sys.stderr, flush=True)

    def out(reason, **kw):
        st = load(state_f) or {}
        print(json.dumps({"reason": reason, "title": st.get("title"), "url": st.get("url"),
                          "modelLabel": st.get("modelLabel"), "isGenerating": st.get("isGenerating"), **kw}))
        sys.exit(0)

    while True:
        # events appended since start (catches short-lived banners and model flips)
        try:
            if os.path.getsize(events_f) > ev_off:
                with open(events_f, "rb") as f:
                    f.seek(ev_off)
                    chunk = f.read()
                ev_off += len(chunk)
                for line in chunk.decode("utf-8", "replace").splitlines():
                    if '"limit_notice"' in line or '"model_changed"' in line:
                        try:
                            ev = json.loads(line)
                        except ValueError:
                            continue
                        if ev.get("eventType") == "limit_notice" and ev.get("text") != base_limit:
                            out("limit", text=ev.get("text"), source=ev.get("source", "event"))
                        if ev.get("eventType") == "model_changed" and AUTO_RE.search(ev.get("to") or ""):
                            out("model_auto", changedFrom=ev.get("from"))
        except OSError:
            pass

        st = load(state_f)
        if st:
            lim = limit_of(st)
            if lim and lim != base_limit:
                out("limit", text=lim, source="state")
            if AUTO_RE.search(st.get("modelLabel") or "") and not base_auto:
                out("model_auto")
            if base_auto and not AUTO_RE.search(st.get("modelLabel") or ""):
                base_auto = False  # left Auto; a later flip back fires again

        r = load(ready_f)
        if r and (r.get("seq") or 0) > seq0:
            out("turn_ready", seq=r.get("seq"), suggestedResponses=[s.get("text") for s in r.get("suggestedResponses") or []],
                hasUnapprovedPopup=r.get("hasUnapprovedPopup"))
        time.sleep(a.interval)


if __name__ == "__main__":
    main()
