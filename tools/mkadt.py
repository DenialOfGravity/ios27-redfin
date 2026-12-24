#!/usr/bin/env python3
"""Build the minimal Apple Device Tree that SWEET xnu-12377 needs to boot iOS 27.3 on redfin (Pixel 5).

Target identity is iPhone 11 Pro (iPhone12,3 / D421AP, A13 t8030), matching the 24C69 IPSW userland
(1125x2436 @3x OLED, 60 Hz, no Dynamic Island, exclaves disabled). Pixel 5 SM7250 MMIO addresses and
xiaomi,sweet / google,flame compat strings are kept for SweetPlatformExpert matching.
Usage:  mkadt.py OUT.adt [--adt D421AP.adt] [--dump] [--qemu] [--highmem] [--camera] [--flash] [--backlight] [--gamut] [--mesa] [--pixel5-buttons]
"""
import hashlib, os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import adt  # noqa: E402

# Kernel-managed RAM: above every Qualcomm XPU carve-out (see docs/history/NOTES.md)
PHYS_BASE = 0xb0000000
MEM_SIZE = 0x4d000000
# --highmem (phone only): above 4G. The flame live FDT memory node is
# <0x80000000 0x3cc00000>, <0xc0000000 0x140000000>; every fixed
# reserved-memory carve-out ends below 0xac800000 and the dynamic pools are
# limited below 4G. ABL puts the ramdisk (our payload) at 0x84700000 or, if
# big, 0xc0000000, so XNU takes 0x1_00000000 up (same size as on the Redmi).
HIGH_PHYS_BASE = 0x100000000
# redfin (live DT /memory): DDR 0x80000000+0x3bb00000, 0xc0000000+3G, 0x180000000+4G = 8 GB, contiguous from
# 0xc0000000 to 0x280000000 with no reserved-memory node above 4G (the CMA pools are below 4G). XNU takes all of
# 0x100000000-0x27ec00000 (6 GiB - 20 MiB); the log stashes sit above it (LOGSTASH_*, shim/ramlog.c, sweet_ufs.c 1033)
# and 0x27fc00000-0x280000000 is never touched (Linux's top-of-RAM reserved pages; ABL may use it).
# Was 0xf8c00000 (sunfish's 6 GB phone: RAM ends 0x1fcc00000): 2 GiB of the Pixel 5 sat unused.
HIGH_MEM_SIZE = 0x17ec00000
PANIC_LOG_PA_REDFIN = 0x27f000000   # pram, 512 KiB
MIRROR_PA_REDFIN = 0x27f200000      # sweet_ufs.c SWEET_MIRROR_PA: 4 KiB header + 4 MiB ring
MAILBOX_PA_REDFIN = 0x27f800000     # shim/ramlog.c MAILBOX_PA
# /arm-io children are relative to this; it must not be 0 (serial_init bails)
SOC_BASE = 0x01000000

GICD, GICD_SIZE = 0x17a00000, 0x10000
GICR, GICR_SIZE = 0x17a60000, 0x100000
# cont_splash_region; ABL scans it out (autorefreshed command-mode panel)
FB, FB_SIZE = 0xa0000000, 0x2300000  # redfin (live DT); sunfish 0x9c000000/0x1700000
SWEET_ECID = 0x5357454554000001  # 'SWEET' + 1, synthetic
FB_W, FB_H, FB_STRIDE = 1080, 2340, 1080 * 4
# Internal UFS host (ufshc@1d84000 "ufs_mem"); QEMU virt has none
UFS, UFS_SIZE = 0x01d84000, 0x3000
TIMEBASE = 19200000
VTIMER_INTID = 19
# QEMU virt (-M virt,gic-version=3 -cpu cortex-a76): GICD/GICR and the generic timer's CNTFRQ
QEMU_GICD, QEMU_GICR, QEMU_TIMEBASE = 0x08000000, 0x080a0000, 62500000
QEMU_VTIMER_INTID = 27

BOOT_MANIFEST_HASH = hashlib.sha384(b'sweet boot manifest').digest()

# The iOS 27.3 (24C69) userland is iPhone 11 Pro (iPhone12,3 / D421AP). MobileGestalt
# derives product type, device class, home-button-less UI, artwork etc. from the root
# identity and /product of the real D421AP device tree (kept out of git).
def _default_d421ap_adt():
    env_p = os.environ.get('D421AP_ADT', '').strip()
    if env_p:
        return os.path.expanduser(env_p)
    here = os.path.dirname(os.path.abspath(__file__))
    for cand in (
        os.path.expanduser('~/redfin27-work/d421ap.adt'),
        os.path.expanduser('~/redfin-work/ipsw-27.3/d421ap.adt'),
        os.path.join(here, '../research/ipsw-27.3/d421ap.adt'),
    ):
        if os.path.exists(cand):
            return cand
    return os.path.expanduser('~/redfin-work/ipsw-27.3/d421ap.adt')


D421AP_ADT = _default_d421ap_adt()


def d421ap_product(path=None):
    """/product properties of the real D421AP tree, without the syscfg
    placeholders iBoot would fill in (flag bit set) and the node bookkeeping."""
    path = path or D421AP_ADT
    if not os.path.exists(path):
        print(f'warning: {path} missing, no /product node', file=sys.stderr)
        return None
    root, _ = adt.parse(open(path, 'rb').read())
    for c in root.children:
        if dict((k, v) for k, f, v in c.props).get('name') == b'product\0':
            return [(k, v) for k, f, v in c.props if not f and k not in ('name', 'AAPL,phandle')]
    raise SystemExit(f'{path}: no /product node')


def d421ap_product_child(child, path=None):
    """Properties of /product/CHILD of the real D421AP tree (None if missing). /product/haptics
    ("closed-loop", MobileGestalt's DeviceSupportsClosedLoopHaptics) makes iOS play its haptics as
    waveforms on the Actuator audio device (HackiOS mkidentity.py); without it UIKit plays none."""
    path = path or D421AP_ADT
    if not os.path.exists(path):
        return None
    root, _ = adt.parse(open(path, 'rb').read())
    for c in root.children:
        if dict((k, v) for k, f, v in c.props).get('name') == b'product\0':
            for g in c.children:
                d = dict((k, v) for k, f, v in g.props)
                if d.get('name') == cstr(child):
                    return [(k, v) for k, f, v in g.props if not f and k not in ('name', 'AAPL,phandle')]
    return None

def d421ap_backlight(max_nits, path=None):
    """--backlight (redfin 0973, opt-in): the D421AP tree's /backlight node (max-nit-value, Nits2DAC and marketing
    tables, restriction factors), for anything in the userland that reads the panel's nits from the device tree.
    max-nit-value, aab-constraint-lmax and LmaxProduct (16.16) are redfin's panel (S6E3HC2, 500 nits, as
    SweetFramebuffer.cpp's 500 nits <-> level 1023); LminProduct and LmidProduct stay.
    The function-* references (iBoot callbacks into nodes we do not have) are left out."""
    path = path or D421AP_ADT
    if not os.path.exists(path):
        print(f'warning: {path} missing, no /backlight node', file=sys.stderr)
        return None
    root, _ = adt.parse(open(path, 'rb').read())
    for c in root.children:
        if dict((k, v) for k, f, v in c.props).get('name') == b'backlight\0':
            props = [(k, v) for k, f, v in c.props
                     if not f and k not in ('name', 'AAPL,phandle') and not k.startswith('function-')]
            over = {'max-nit-value': struct.pack('<I', max_nits), 'aab-constraint-lmax': struct.pack('<I', max_nits),
                    'LmaxProduct': struct.pack('<I', max_nits << 16)}
            return [(k, over.get(k, v)) for k, v in props]
    print(f'warning: {path}: no /backlight node', file=sys.stderr)
    return None

u32 = lambda *v: struct.pack('<%dI' % len(v), *v)
u64 = lambda *v: struct.pack('<%dQ' % len(v), *v)
cstr = lambda s: s.encode() + b'\0'


PANIC_LOG_PA = PANIC_LOG_PA_REDFIN  # was 0x1f9000000 (sunfish), inside XNU's range since 1033
PANIC_LOG_SIZE = 0x80000


# CAMERA (HackiOS xnuloader/loader.c, cam=5 / torch=N): MobileGestalt finds the cameras at
# IODeviceTree:/arm-io/isp (its camera-rear / camera-front: still-camera, rear-/front-facing-camera),
# and SpringBoard shows Camera.app only then. The node has neither compatible nor device_type, so no
# driver matches it. /product/camera "flash" is MobileGestalt's camera-flash: without it Control
# Center has no flashlight button. Only what this phone has is said; the rest of the iPhone X's
# camera node (pearl, burst, slow motion ...) is left out. MobileGestalt caches its answers: move
# its cache aside once after changing these (/private/var/containers/Shared/SystemGroup/
# systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist).
def isp_node(ph):
    return node('isp', [ph(), ('camera-rear', u32(1)), ('camera-front', u32(1))])


def product_camera_node(ph, flash):
    return node('camera', [ph()] + ([('flash', u32(1))] if flash else []))


# --mesa (opt-in, default off): IODeviceTree:/arm-io/mesa, the Touch ID sensor node of the iPhone 8
# (D20AP /arm-io/spi3/mesa), plain properties only. MobileGestalt's DeviceMesaType walks IODeviceTree:/arm-io
# for a child named "mesa" and reads mesaType; libBKDM1 (biometrickitd -module 1) looks the sensor up with
# IOServiceNameMatching("biosensor,mesa"). No interrupts, no function-* GPIO/power references and no reg:
# nothing on this phone drives it; the kernel persona (SweetMesa, kern.sweet_mesa) is a separate object.
# Timings copied from D20AP as found (no reader on our side; kept so property lookups see real values).
def mesa_node(ph, mesa_type=2):
    return node('mesa', [
        ph(),
        ('compatible', cstr('biosensor,mesa')),
        ('device_type', cstr('mesa')),
        ('mesaType', u32(mesa_type)),
        ('sensor-id', cstr('X3' if mesa_type == 2 else 'R3')),
        ('dispatch-hid-events', u32(0)),
        ('spi-frequency', u32(0x7a1200)),
        ('time-between-scans', u32(0x20000)),
        ('max-scan-time', u32(0x13333)),
        ('scan-timer-reset-time', u32(0x9999)),
        ('power-on-delay', u32(7)),
        ('power-off-delay', u32(6)),
        ('power-on-1v8-3v0-delay', u32(3)),
        ('power-off-3v0-1v8-delay', u32(4)),
    ])


def node(name, props=(), children=()):
    n = adt.Node()
    n.props = [('name', 0, cstr(name))] + [(k, 0, v) for k, v in props]
    n.children = list(children)
    return n


# Pixel 5 (redfin) button geometry in micrometers (active OLED 1080x2340 @ 432 ppi = 63.500 x 137.583 mm;
# body 144.7 x 70.4 mm, ~3.56 mm top bezel). Power button and volume rocker are ALL on the right edge (edge=1).
# libMobileGestalt ButtonRects.c (0x1afe68bdc / 0x1afe68f24) reads the 24-byte <6I form:
#   (display_w, display_h, offset_from_top, length, scale, edge) where edge: 0=top, 1=right, 2=bottom, 3=left.
# Calibrated from live Pixel 5 side-rail photos on r27-dsp21b (1D homography vs Home Screen icon rows; ~0.2 mm residual).
PIXEL5_BUTTONS_DEFAULT = {
    'w': 63500,
    'h': 137583,
    'scale': 1000,
    'power': (28800, 11400, 1),   # y = 0.209..0.292 (right edge, center 0.251, 11.4 mm)
    'volup': (51300, 10500, 1),   # y = 0.373..0.449 (right edge, center 0.411, 10.5 mm)
    'voldown': (62200, 10500, 1), # y = 0.452..0.528 (right edge, center 0.490, 10.5 mm)
}


def parse_button_spec(spec=None):
    """Parse None/'1'/'default' or 'W,H,poff,plen,vuoff,vulen,vdoff,vdlen[,scale[,pedge,vuedge,vdedge]]'."""
    cfg = dict(PIXEL5_BUTTONS_DEFAULT)
    if spec is None or str(spec).strip() in ('', '1', 'default', 'pixel5'):
        return cfg
    parts = [int(x.strip()) for x in str(spec).split(',')]
    if len(parts) not in (8, 9, 12):
        raise ValueError(f'bad button spec ({len(parts)} fields; expected 8, 9, or 12): {spec}')
    w, h, poff, plen, vuoff, vulen, vdoff, vdlen = parts[:8]
    if w <= 0 or h <= 0 or plen <= 0 or vulen <= 0 or vdlen <= 0:
        raise ValueError(f'button spec dimensions must be > 0: {spec}')
    scale = parts[8] if len(parts) >= 9 else 1000
    pedge, vuedge, vdedge = parts[9:12] if len(parts) == 12 else (1, 1, 1)
    for e in (pedge, vuedge, vdedge):
        if e not in (0, 1, 2, 3):
            raise ValueError(f'button edge must be 0..3 (got {e}): {spec}')
    return {
        'w': w, 'h': h, 'scale': scale,
        'power': (poff, plen, pedge),
        'volup': (vuoff, vulen, vuedge),
        'voldown': (vdoff, vdlen, vdedge),
    }


def _set_prop(n, key, val):
    n.props = [p for p in n.props if p[0] != key] + [(key, 0, val)]


def apply_pixel5_buttons(root, spec=None):
    """Update /product button-location props (24-byte <6I with explicit edge) and /buttons opposed-power-vol-buttons."""
    cfg = parse_button_spec(spec)
    prod = next((c for c in root.children if c.name == 'product'), None)
    if prod is None:
        raise ValueError('ADT has no /product node')
    btns = next((c for c in root.children if c.name == 'buttons'), None)
    if btns is None:
        raise ValueError('ADT has no /buttons node')
    w, h, scale = cfg['w'], cfg['h'], cfg['scale']
    for prop_name, key in (
        ('side-button-location', 'power'),
        ('volume-up-button-location', 'volup'),
        ('volume-down-button-location', 'voldown'),
    ):
        off, length, edge = cfg[key]
        _set_prop(prod, prop_name, u32(w, h, off, length, scale, edge))
    p_edge = cfg['power'][2]
    same_side = (cfg['volup'][2] == p_edge and cfg['voldown'][2] == p_edge)
    _set_prop(btns, 'opposed-power-vol-buttons', u32(0 if same_side else 1))
    return (
        f"buttons {w}x{h}/{scale} "
        f"power=({cfg['power'][0]},{cfg['power'][1]},e{p_edge}) "
        f"volup=({cfg['volup'][0]},{cfg['volup'][1]},e{cfg['volup'][2]}) "
        f"voldown=({cfg['voldown'][0]},{cfg['voldown'][1]},e{cfg['voldown'][2]}) "
        f"opposed={0 if same_side else 1}"
    )


def apply_touchid_label(root, center=0.5, width=0.272):
    """SYS-05: keep the lock screen's "Rest to Open" text on the screen (Touch ID images only).

    SBUIPoseidonIconView (SpringBoardUIServices) places it at MobileGestalt UserIntentPhysicalButtonNormalizedCGRect =
    /product/side-button-location, right-aligned to x = W * (rect.x + length). A right-edge button (x = 1.0) puts it 31 pt
    past the edge of a 375 pt screen; the layout is made for a Touch ID button on the top edge. The power button's press
    animation asks for the location of display 0 first (SBButtonBezelGeometryInfo, MGCopyAnswerForDisplayAtIndex), so
    /product/display0 (as in Apple's V68 tree) keeps the real positions and /product gets a top-edge rect.
    libMobileGestalt counts display nodes by surface-type; every user of the count only asks whether it is > 1.
    """
    import adt
    prod = next((c for c in root.children if c.name == 'product'), None)
    if prod is None or prod.prop('side-button-location') is None:
        raise ValueError('ADT has no /product/side-button-location')
    if any(c.name == 'display0' for c in prod.children):
        return None
    keys = ('side-button-location', 'volume-up-button-location', 'volume-down-button-location')
    side = prod.prop('side-button-location')
    if len(side) != 24:
        raise ValueError('side-button-location is not the 24-byte form')
    hi, stack = 0, [root]
    while stack:
        n = stack.pop()
        v = n.prop('AAPL,phandle')
        hi = max(hi, struct.unpack('<I', v[:4])[0] if v and len(v) >= 4 else 0)
        stack += n.children
    d = adt.Node()
    d.props = [('name', 0, cstr('display0')), ('AAPL,phandle', 0, u32(hi + 1)), ('display-index', 0, u32(0)),
               ('surface-type', 0, u32(0))]
    d.props += [(k, 0, prod.prop(k)) for k in keys if prod.prop(k) is not None]
    prod.children.append(d)
    w, h = struct.unpack('<2I', side[:8])
    scale = struct.unpack('<I', side[16:20])[0]
    length = round(w * width)
    # edge 0 (top): libMobileGestalt computes x = (w - offset - length) / w
    off = round(w - w * center - length / 2)
    _set_prop(prod, 'side-button-location', u32(w, h, off, length, scale, 0))
    return f'/product/display0 = real buttons, /product/side-button-location = top edge {off}+{length} (Rest to Open text)'


def build(seed=None, qemu=False, highmem=False, camera=False, flash=False, backlight=False, gamut=False, mesa=False,
          pixel5_buttons=False, adt_path=None):
    """qemu=True: same tree, but with QEMU virt's GIC addresses and CNTFRQ (tools/legacy/qemu-sweet.py).
    camera=True: /arm-io/isp (Camera.app on the home screen); flash=True: /product/camera flash
    (the flashlight in Control Center). See CAMERA below.
    gamut=True (--gamut, opt-in): /product artwork-display-gamut P3 -> sRGB (see below)."""
    phys_base, mem_size = (HIGH_PHYS_BASE, HIGH_MEM_SIZE) if highmem else (PHYS_BASE, MEM_SIZE)
    gicd, gicr, timebase = (QEMU_GICD, QEMU_GICR, QEMU_TIMEBASE) if qemu else (GICD, GICR, TIMEBASE)
    seed = seed if seed is not None else os.urandom(256)
    phandle = iter(range(1, 1000))
    ph = lambda: ('AAPL,phandle', u32(next(phandle)))

    chosen = node('chosen', [
        ph(),
        ('dram-base', u64(phys_base)),
        ('dram-size', u64(mem_size)),
        ('random-seed', seed),
        ('debug-enabled', u32(1)),
        ('firmware-version', cstr('redfin27-shim')),
        # iBoot's OS environment name, 32 NULs on a normal boot. IOMFB_bics_daemon
        # calls CFDataGetLength on it before its NULL check (USR-12: SIGSEGV every
        # launch without it), and strncmp(.., length)s it with "darwinos-ramdisk":
        # a zero-length property would match and park the daemon in a 1 s loop.
        ('osenvironment', bytes(32)),
        ('system-firmware-version', cstr('redfin27-shim')),
        # iBoot's SHA-384 of the boot manifest; /sbin/mount -P 1 exits unless
        # it exists (bind mounts /private/preboot/<hex>/usr/standalone/firmware,
        # tolerating a missing directory). Fixed stand-in value.
        ('boot-manifest-hash', BOOT_MANIFEST_HASH),
        # libimg4 (cryptexd) aborts "failed to get crypto algorithm" without
        # it; real A11+ device trees say sha2-384.
        ('crypto-hash-method', cstr('sha2-384')),
        # MobileGestalt's screen class: display-scale (u32, default 0) comes
        # from /chosen, the pixel size from IOMobileFramebuffer. Scale 0 makes
        # SpringBoard's FBSDisplayMode "infxinf@0x" invalid. The display is
        # presented as the iPhone X's 1125x2436 @3x.
        ('display-scale', u32(3)),
        # XNU derives IOPlatformUUID (gethostuuid) from these on arm; without
        # them CFPreferences cannot use kCFPreferencesCurrentHost (no ByHost
        # Synthetic ECID (not the phone's); chip-id of Apple A13 (t8030) for D421AP / iPhone12,3.
        ('unique-chip-id', struct.pack('<Q', SWEET_ECID)),
        ('chip-id', u32(0x8030)),
        # Security status as on a dev-fused, undemoted board (tuple 0,0,1,1):
        # MobileGestalt reads these from /chosen, and mobileactivationd's
        # DeviceType then takes its native "Hactivation" branch (state
        # Activated without an activation record; no SEP, no baseband here).
        ('certificate-production-status', u32(0)),
        ('effective-production-status-ap', u32(0)),
        ('certificate-security-mode', u32(1)),
        ('effective-security-mode-sep', u32(1)),
        # MobileGestalt's WiFi/Bluetooth/Ethernet addresses: without them each
        # WifiAddress answer waits 5 s for an IONetworkController (sdio, wlan,
        # marconi-wifi) that never comes, and the old-style UniqueDeviceID needs
        # it: installd then takes 5 s per bundle, LaunchServices never finishes
        # registering extensions, and PosterBoard (no poster providers) asserts:
        # black wallpaper. Locally administered addresses, not the phone's.
        ('mac-address-wifi0', bytes([0x02, 0x50, 0x49, 0x58, 0x45, 0x4c])),
        ('mac-address-bluetooth0', bytes([0x02, 0x50, 0x49, 0x58, 0x45, 0x4d])),
        ('mac-address-ethernet0', bytes([0x02, 0x50, 0x49, 0x58, 0x45, 0x4e])),
        # Panic region size (with /pram below): XNU's SavePanicInfo spins forever
        # without one, so panics printed no backtrace.
        ('embedded-panic-log-size', u32(PANIC_LOG_SIZE)),
        # xnu-12377 ml_unsafe_kernel_text_init() asserts if /chosen/kernel-ctrr-to-be-enabled is absent.
        ('kernel-ctrr-to-be-enabled', u32(0)),
    ], [node('memory-map', [ph()]),
        # libimage4 (cryptexd on iOS 27) requires /chosen/manifest-properties.
        node('manifest-properties', [
            ph(),
            ('CHIP', u32(0x8030)),
            ('BORD', u32(0x06)),
            ('ECID', u64(SWEET_ECID)),
            ('CPRO', u32(0)),
            ('CSEC', u32(1)),
            ('SDOM', u32(1)),
            ('EPRO', u32(0)),
            ('ESEC', u32(1)),
            ('BNCH', BOOT_MANIFEST_HASH),
        ]),
        # Local boot policy (kern_csr.c): SIP relaxed like `csrutil disable`
        # (lp-sip0: untrusted kexts, unrestricted FS, task_for_pid, kernel
        # debugger, dtrace, nvram), lp-sip1: unauthenticated (unsealed) root.
        # The iOS shared cache is in no trust cache, so dyld can only map it
        # with CSR_ALLOW_UNRESTRICTED_FS (vm_unix.c shared region checks).
        node('asmb', [ph(), ('lp-sip0', u64(0x6f)), ('lp-sip1', u32(1))])])

    # SMP: all eight cores in physical-core order (redfin/lito: 0-5 Cortex-A55
    # "silver", 6 the A76 "gold", 7 the A76 "prime"), one homogeneous cluster.
    # The kernel defaults to one and uses cpus=N to select an initial prefix.
    # cluster-type stays 0: this kernel has MAX_CPU_CLUSTERS 1 and no
    # __ARM_AMP__, and ml_parse_cpu_topology() would give a 'P' core cluster
    # id 1 (out of range). Big-core placement is patch 0147/0962 (sweetbig).
    # QEMU retains its original single-CPU tree: its MPIDRs differ.
    cpu_nodes = []
    for core in range(1 if qemu else 8):
        cpu_nodes.append(node(f'cpu{core}', [
            ph(),
            ('device_type', cstr('cpu')),
            ('compatible', cstr('qcom,kryo470') + cstr('qcom,kryo485') + cstr('ARM,v8')),
            ('reg', u32(core << 8)),  # actual MPIDR Aff1:Aff0, NOT logical ID
            ('cpu-id', u32(core)),   # descriptive: XNU assigns IDs by DT order
            ('cluster-id', u32(0)),  # descriptive; see ml_parse_cpu_topology
            ('cluster-type', u32(0)),  # homogeneous CLUSTER_TYPE_SMP, not AMP
            ('die-cluster-id', u32(0)),
            ('cluster-core-id', u32(core)),
            ('l2-cache-id', u32(core)),  # per-core L2 nodes in the live FDT
            ('l3-cache-id', u32(0)),     # shared L3
            ('state', cstr('running' if core == 0 else 'stopped')),
            ('timebase-frequency', u32(timebase)),
            # redfin cpufreq-hw top rows (0962): silver 1804.8, gold 2208, prime 2400 MHz
            ('clock-frequency', u32(2400000000 if core == 7 else 2208000000 if core == 6 else 1804800000)),
            ('bus-frequency', u32(100000000)),
            ('memory-frequency', u32(1866000000)),
            ('peripheral-frequency', u32(timebase)),
            ('fixed-frequency', u32(timebase)),
        ]))
    cpus = node('cpus', [ph(), ('#address-cells', u32(1)),
                         ('#size-cells', u32(0))], cpu_nodes)

    gic = node('gic', [
        ph(),
        ('compatible', cstr('arm,gic-v3')),
        ('interrupt-controller', b''),
        ('virtual-timer-intid', u32(QEMU_VTIMER_INTID if qemu else VTIMER_INTID)),
        ('reg', u64(gicd - SOC_BASE, GICD_SIZE, gicr - SOC_BASE, GICR_SIZE)),
    ])
    arm_io = node('arm-io', [
        ph(),
        ('device_type', cstr('sweet-io')),
        ('compatible', cstr('sweet-io') + cstr('arm-io')),
        # D421AP (A13 t8030) SoC generation; queried by SpringBoard/backboardd via copyDeviceTreeProperty.
        ('soc-generation', cstr('H12')),
        ('#address-cells', u32(2)),
        ('#size-cells', u32(2)),
        ('ranges', u64(0, SOC_BASE, 0x100000000 - SOC_BASE)),
    ], [gic,
        # No hardware: watchdogd checks IODeviceTree:/arm-io/wdt for no-pmu and
        # otherwise crashes trying to set the PMU boot stage (customer builds
        # ignore the -wdt_no_pmu boot-arg).
        node('wdt', [ph(), ('no-pmu', u32(1))]),
        # Main display: IOMobileFramebuffer.framework counts /arm-io children
        # with this device_type and reads the canvas size from the node
        # (the presented iPhone X size, see SweetFramebuffer.cpp);
        # the kernel's AppleCLCD matches the compatible string.
        # launchd starts wifid only when the device tree has a "wlan" node
        # (com.apple.wifid _LimitLoadToDeviceTree = wlan, marconi-wifi); the
        # kernel's en0 + Apple80211 (bsd/dev/flame_wlan.c) answer it (as ios-topaz)
        node('wlan', [
            ph(),
            ('device_type', cstr('wlan')),
            ('compatible', cstr('flame,wcn3990')),
        ]),
        node('disp0', [
            ph(),
            ('device_type', cstr('display-subsystem')),
            ('compatible', cstr('sweet,display')),
            ('canvas-width', u32(1125)),
            ('canvas-height', u32(2436)),
        ])] + ([isp_node(ph)] if camera else []) + ([mesa_node(ph)] if mesa else []))

    fbcon = node('sweet-fbcon', [
        ph(),
        ('reg', u64(FB, FB_SIZE)),
        ('width', u32(FB_W)),
        ('height', u32(FB_H)),
        ('stride', u32(FB_STRIDE)),
    ])

    # iBoot's panic region (pe_init.c check_for_panic_log): RAM above XNU's range
    # (which ends at 0x27ec00000 on redfin since 1033) and below the console mirror at 0x27f200000.
    pram = node('pram', [ph(), ('reg', struct.pack('<2Q', PANIC_LOG_PA, PANIC_LOG_SIZE))])

    # bsd/dev/sweet_ufs.c: the UFS host ABL leaves running (absolute physical reg).
    ufs = node('sweet-ufs', [
        ph(),
        ('compatible', cstr('qcom,ufshc')),
        ('reg', u64(UFS, UFS_SIZE)),
    ])

    # pmap_compute_max_asids requires the node even when no overrides are set.
    # An absent pmap-max-asids property selects XNU's own MAX_ASIDS default.
    # No effaceable storage: keybagd then reads /private/var/keybags/systembag.kb
    # as a plain plist instead of decrypting it with the effaceable key.
    defaults = node('defaults', [ph(), ('no-effaceable-storage', u32(1))])

    # MobileGestalt HomeButtonType = IODeviceTree:/buttons home-button-type
    # (D22AP: 2, no Home button; absent = 0 = Home-button device).
    buttons = node('buttons', [
        ph(),
        ('button-names', cstr('volup') + cstr('voldown') + cstr('hold')),
        ('home-button-type', u32(2)),
        ('opposed-power-vol-buttons', u32(1)),
    ])

    product_props = d421ap_product(adt_path)
    # Explicitly disable exclaves on SM7250 (no SPTM/exclaves hardware), and
    # override baseband-chipset from D421AP's 'ice19' (Intel ARI) to 'mav17'
    # (Qualcomm QMI) so MobileGestalt / locationd / CommCenter match SweetABP/QMUX.
    if product_props is not None:
        _over = {'exclaves-enabled': u32(0), 'has-exclaves': u32(0), 'baseband-chipset': cstr('mav17')}
        product_props = [(k, _over.get(k, v)) for k, v in product_props]
        _keys = {k for k, _ in product_props}
        for _k, _v in _over.items():
            if _k not in _keys:
                product_props.append((_k, _v))
    # --gamut (from ios-topaz 3eacb48 / HackiOS 40e4ddc): P3 -> sRGB opt-in.
    if gamut and product_props:
        product_props = [(k, cstr('sRGB') if k == 'artwork-display-gamut' else v) for k, v in product_props]
    haptics = d421ap_product_child('haptics', adt_path)
    product_children = [node('haptics', [ph()] + haptics)] if haptics else []
    if flash or camera:
        product_children.append(product_camera_node(ph, flash))
    product = [node('product', [ph()] + product_props, product_children)] if product_props else []
    bl_props = d421ap_backlight(500, adt_path) if backlight else None
    if bl_props:
        product.append(node('backlight', [ph()] + bl_props))

    # Identity of iPhone 11 Pro (iPhone12,3 / D421AP) whose 24C69 userland runs here:
    # compatible[0] is hw.model/hw.target (D421AP), model is hw.machine/hw.product
    # (iPhone12,3). 'xiaomi,sweet' stays for SweetPlatformExpert matching.
    root = node('device-tree', [
        ph(),
        ('compatible', cstr('D421AP') + cstr('iPhone12,3') + cstr('xiaomi,sweet') + cstr('google,flame') + cstr('qcom,sm8150') + cstr('AppleARM')),
        ('model', cstr('iPhone12,3')),
        ('target-type', cstr('D421')),
        ('target-sub-type', cstr('D421AP')),
        ('manufacturer', cstr('Apple Inc.')),
        ('#address-cells', u32(2)),
        ('#size-cells', u32(2)),
    ], [chosen, defaults, cpus, arm_io, fbcon, buttons] + product + ([] if qemu else [ufs, pram]))
    if pixel5_buttons and product_props:
        apply_pixel5_buttons(root, pixel5_buttons if isinstance(pixel5_buttons, str) else None)
    return root


if __name__ == '__main__':
    adt_path = None
    if '--adt' in sys.argv:
        i = sys.argv.index('--adt')
        adt_path = sys.argv[i + 1]
    btn_spec = False
    if '--pixel5-buttons' in sys.argv:
        i = sys.argv.index('--pixel5-buttons')
        if i + 1 < len(sys.argv) and not sys.argv[i + 1].startswith('-'):
            btn_spec = sys.argv[i + 1]
        else:
            btn_spec = True
    root = build(qemu='--qemu' in sys.argv, highmem='--highmem' in sys.argv,
                 camera='--camera' in sys.argv, flash='--flash' in sys.argv, backlight='--backlight' in sys.argv,
                 gamut='--gamut' in sys.argv, mesa='--mesa' in sys.argv, pixel5_buttons=btn_spec, adt_path=adt_path)
    blob = adt.serialize(root)
    open(sys.argv[1], 'wb').write(blob)
    if '--dump' in sys.argv:
        adt.dump(adt.parse(blob)[0])
    print(f'{sys.argv[1]}: {len(blob)} bytes', file=sys.stderr)
