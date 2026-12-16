# Learnings: tooling

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn tooling --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-16 14:51 · AGT-02/claude · r27-73 (002308F4) · observed
~/.bashrc and ~/.profile source ~/.config/ios-redfin/env, so every WSL shell exports iOS 16's PF/P (/mnt/d/ClaudeProjects/iOS_Pixel5). Any ios27 tool that reads PF/P straight from os.environ writes into the iOS 16 workspace: resolve it with tools/agent/pf_env.py get_pf()/env_pf() or source tools/agent/pf-env.sh, both of which drop iOS_Pixel5 values.
Evidence: grep ios-redfin ~/.bashrc ~/.profile; before 3747999 palock.pf_dir()/touch-replay P() returned iOS_Pixel5 with P/PF set from the shell, after: ~/ios27-redfin-data

### L2 · 2026-12-16 14:51 · AGT-02/claude · r27-73 (002308F4) · observed
track.py (pa27 checkpoint/learn/newtask) always commits to REPO_MAIN (default ~/ios27-redfin on main), even when run from a ~/wt27 worktree: its own edits only take effect after merge, and testing changes to it needs REPO_MAIN=<scratch clone> or it writes real checkpoints and learnings to main.
Evidence: tools/agent/track.py REPO/commit_to_main; AGT-02 tests ran with REPO_MAIN=scratch clone

### L3 · 2026-12-16 14:51 · AGT-02/claude · r27-73 (002308F4) · inferred
phone-agent.sh's inbox action 'files put|get|read' calls tools/flame-files.py, which does not exist in ios27-redfin (only tools/flame-cmd.py does), so inbox file requests from old iOS 16 bench scripts cannot work; use pa27 put/get and pa27 shot (pmem-dump over SSH) instead.
Evidence: tools/agent/phone-agent.sh files) case; ls tools/ (no flame-files.py) at a980f21
