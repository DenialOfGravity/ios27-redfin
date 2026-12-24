#!/usr/bin/env python3
"""Metal selectors Apple's driver has and HakiosMetal does not, with who calls them on iOS 27.3.

Reads the saved decompiles (~/redfin27-work/re/NAME/{index.tsv,NAME-all.c}, made by its scripts/sweep.sh and
symbolicate.py) and phone/hmetal/bench/plugin/*.m. For each driver class it prints the selectors that Apple's class
(AGX + IOGPU) or Metal's debug wrapper has and ours lacks: what answers instead (the size of _MTL*'s own method, or
nothing) and the frameworks that send it. A selector name is all that is matched: a caller may mean another class.
"""
import collections, glob, os, re, sys
RE = os.path.expanduser('~/redfin27-work/re')
HERE = os.path.dirname(os.path.abspath(__file__))
PLUG = os.path.join(HERE, '../../../phone/hmetal/bench/plugin')
USERS = ['quartzcore', 'renderbox', 'coreimage', 'vfx', 'corere', 'realitycorerenderer', 'scenekit', 'spritekit',
         'metalfx', 'metalkit', 'mpscore', 'mpsneuralnetwork', 'webgpu', 'libangle', 'applemetalglrenderer', 'shadergraph',
         'mtl3on4', 'shellscenekit']
# ours: (Apple's classes, Metal's base classes, Metal's wrapper)
MAP = {
 'HakiosMetalDevice': (['AGXA13FamilyDevice', 'IOGPUMetalDevice'], ['_MTLDevice'], 'MTLToolsDevice'),
 'HakiosMetalCommandQueue': (['AGXA13FamilyCommandQueue', 'IOGPUMetalCommandQueue'], ['_MTLCommandQueue'], 'MTLToolsCommandQueue'),
 'HakiosMetalCommandBuffer': (['AGXA13FamilyCommandBuffer', 'IOGPUMetalCommandBuffer'], ['_MTLCommandBuffer'], 'MTLToolsCommandBuffer'),
 'HakiosMetalRenderCommandEncoder': (['AGXA13FamilyRenderContext', 'IOGPUMetalRenderCommandEncoder', 'IOGPUMetalCommandEncoder'], ['_MTLCommandEncoder'], 'MTLToolsRenderCommandEncoder'),
 'HakiosMetalComputeCommandEncoder': (['AGXA13FamilyComputeContext', 'IOGPUMetalComputeCommandEncoder', 'IOGPUMetalCommandEncoder'], ['_MTLCommandEncoder'], 'MTLToolsComputeCommandEncoder'),
 'HakiosMetalBlitCommandEncoder': (['AGXA13FamilyBlitContext', 'IOGPUMetalBlitCommandEncoder', 'IOGPUMetalCommandEncoder'], ['_MTLCommandEncoder'], 'MTLToolsBlitCommandEncoder'),
 'HakiosMetalParallelRenderCommandEncoder': (['AGXA13FamilyThreadedRenderPass', 'IOGPUMetalParallelRenderCommandEncoder'], ['_MTLCommandEncoder'], 'MTLToolsParallelRenderCommandEncoder'),
 'HakiosMetalBuffer': (['AGXA13FamilyBuffer', 'AGXBuffer', 'IOGPUMetalBuffer', 'IOGPUMetalResource'], ['_MTLResource'], 'MTLToolsBuffer'),
 'HakiosMetalTexture': (['AGXA13FamilyTexture', 'AGXTexture', 'IOGPUMetalTexture', 'IOGPUMetalResource'], ['_MTLTexture', '_MTLResource'], 'MTLToolsTexture'),
 'HakiosMetalHeap': (['AGXA13FamilyHeap', 'IOGPUMetalHeap'], [], 'MTLToolsHeap'),
 'HakiosMetalArgumentEncoder': (['AGXA13FamilyIndirectArgumentEncoder', 'IOGPUMetalIndirectArgumentEncoder'], [], 'MTLToolsArgumentEncoder'),
 'HakiosMetalRenderPipelineState': (['AGXA13FamilyRenderPipeline'], ['_MTLRenderPipelineState'], 'MTLToolsRenderPipelineState'),
 'HakiosMetalComputePipelineState': (['AGXA13FamilyComputePipeline'], ['_MTLComputePipelineState'], 'MTLToolsComputePipelineState'),
 'HakiosMetalSamplerState': (['AGXA13FamilySampler'], ['_MTLSamplerState'], 'MTLToolsSamplerState'),
 'HakiosMetalEvent': (['IOGPUMTLEvent', '_IOGPUMetalMTLEvent'], ['_MTLSharedEvent'], 'MTLToolsSharedEvent'),
}
meth = collections.defaultdict(dict)      # class -> selector -> lines of its decompiled body
for lib in ('metal', 'iogpu', 'agxmetala13', 'metaltools'):
    for l in open(f'{RE}/{lib}/index.tsv'):
        c = l.split('\t')
        m = re.match(r'-\[([^ (]+)(?:\([^)]*\))? ([^\]]+)\]', c[4])
        if m: meth[m[1]].setdefault(m[2], int(c[2]))
def ours():
    out = collections.defaultdict(set)
    for f in glob.glob(PLUG + '/*.m'):
        t = open(f).read(); t = re.sub(r'/\*.*?\*/', ' ', t, flags=re.S); t = re.sub(r'//[^\n]*', '', t); cls = None
        for m in re.finditer(r'^@implementation (\w+)|^@end|^-\s*\([^)]*(?:\([^)]*\)[^)]*)*\)\s*([^{;]+)\{|^@synthesize ([^;]+);|^HM_\w+\(([^)\n]*)\)', t, flags=re.M):
            if m[1]: cls = m[1]
            elif m[2] and cls:
                s = m[2]; parts = re.findall(r'(\w*)\s*:', re.sub(r'\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)', '', s))
                out[cls].add(''.join(p + ':' for p in parts) if parts else s.strip())
    return out
def headers():
    """@property in our @interface blocks: auto-synthesised getters and setters"""
    out = collections.defaultdict(set)
    for f in glob.glob(PLUG + '/*.[hm]'):
        cls = None
        for l in open(f):
            m = re.match(r'@interface (\w+)', l)
            if m: cls = m[1]
            m = re.match(r'@property.*?(\w+)\s*(?:;|,)', l)
            if m and cls: out[cls].add(m[1]); out[cls].add('set' + m[1][0].upper() + m[1][1:] + ':')
    return out
uses = collections.defaultdict(collections.Counter)
for u in USERS:
    p = f'{RE}/{u}/{u}-all.c'
    if not os.path.exists(p): continue
    with open(p) as f:
        for l in f:
            if 'objc_msgSend$' in l:
                for s in re.findall(r'objc_msgSend\$([\w:]+)', l): uses[s][u] += 1
O, H = ours(), headers()
if __name__ == '__main__':
    every = '--all' in sys.argv
    for k, (apple, base, tools) in MAP.items():
        have = O[k] | H[k]
        a = {s for c in apple for s in meth.get(c, {})}; w = set(meth.get(tools, {})) | set(meth.get(tools.replace('MTLTools', 'MTLDebug'), {}))
        miss = []
        for s in (a | w) - have:
            if s.startswith(('.cxx', '_')) or s in ('dealloc', 'description', 'formattedDescription:', 'baseObject', 'originalObject'): continue
            b = next((f'{c} {meth[c][s]}l' for c in base if s in meth.get(c, {})), '-')
            if every or uses[s]: miss.append((-sum(uses[s].values()), s, 'A' if s in a else ' ', b))
        print(f'\n## {k}: has {len(have)}, lacks {len(miss)} that a client sends')
        for n, s, d, b in sorted(miss): print(f'{-n:5d} {d} {s:80s} base:{b:28s}', ' '.join(f'{u}:{c}' for u, c in uses[s].most_common(6)))
