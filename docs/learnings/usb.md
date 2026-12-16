# Learnings: usb

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn usb --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-16 11:19 · SYS-03/claude · r27-70 (376FC232) · observed
iOS 27.3 'phone hung' reports can be the USB-Ethernet gadget wedging, not a hang: bulk-IN TX stalls ('SWEET USB: stuck, re-arming ... tx busy, link state 0') and the 5-10 s watchdog re-arm never recovers it (35+ re-arms), so ssh/pa over 192.168.7.2 and netlog die while iOS, Wi-Fi and running daemons are fine (netlog lines resume later with the old kernel timestamp, looking like a frozen clock). Recover remotely: PA_LINK=wifi pa27 sh 'sctl kern.sweet_usb_reattach 1' (soft disconnect; ping back in <10 s). Seen during heavy USB TX (pa shot surface pull 10:34, sweetmon klog resend + pa trace 11:03); not reproducible on demand. txbatch 16 / poll_us 100 are the kernel's boot defaults, not something the collector turns on.
Evidence: r27-70 logs/mon/klog-1797390936.txt kern 30678-31771 (stuck 1..35), 29760 bus resets = the 10:52 'recovery'; kern.sweet_usb_state after reattach: reatt=1, ping 0.5 ms
