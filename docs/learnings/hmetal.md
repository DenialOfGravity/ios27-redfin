# Learnings: hmetal

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn hmetal --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:20 · USR-04/gemini · r27-55 (B371D859) · observed
iOS 27 RenderBox uber shaders (uber_vertex+fa16dhipa4 / fa17fipa4) are 15424-15488 fragment words, below the old 24576 HM_DENY_WORDS default. Lowering HM_DENY_WORDS default to 12288 specialises them to 64-448 words on first draw, but RenderBox clients (SpringBoard, iconservicesagent, WidgetRenderer_Default, SwiftUI apps) still trigger SMMU cb1 fsr=2 faults in RenderBox buffers (tracked in GPU-02), so HM_SHOWN is scoped to HM_POSTERS + SBRendererService (+ backboardd) by default.
Evidence: r27-55 netlog-20261215-172809.txt (far=0 / 0x1100bb8240 / 0x1200778400 / 0x1263522fc0); c1bc163

### L2 · 2026-12-15 18:20 · USR-04/gemini · r27-55 (B371D859) · observed
MercuryPosterExtension (iOS 27.3 3D Celosia wallpaper) needs HM_POSTERS in HM_SHOWN plus texture.cpp mapping kBGR10A2Unorm over 'BGRA' IOSurface to kBGRA8Unorm storage (otherwise poster textures sample black). If iconservicesagent ever caches broken/wireframe icons, clear /var/containers/Shared/SystemGroup/*/Library/Caches/com.apple.IconsCache/* (not just /var/mobile/Library/Caches/).
Evidence: r27-55 cold boot usr04-final-home.png + usr04-walk-home4.png (full 3D Celosia + 18 crisp icons)

### L3 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
Production HakiOS graphics/arcturus and ios27-redfin phone/hmetal both use Mesa 25.0.7 (Mesa 26.2.5 was an abandoned Gallium prototype; do not upgrade to 26.2.5). Keep featureProfile=1 (no Apple4+ tile shading) so Liquid Glass uses render-pass blurs instead of air.imageblock. Note ios27-redfin has no m2shim loading /var/local/hmetal/env, so bench/hm-env.default backboardd knobs (e.g. HM_UBWC_ZERO=12288) are inactive unless compiled in.
Evidence: Audit of ~/ref/hakios-xnu-kernel/graphics/arcturus & phone/hmetal/bench/hm-env.default (2026-12-15)
