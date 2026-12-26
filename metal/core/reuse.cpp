// (GPU-33) HM_REUSE: render passes whose result is already in their target are not drawn again.
//
// CoreAnimation draws a frame from scratch: the still wallpaper, its half-size copy and that copy's blur are drawn in
// every frame of an App Library swipe, though nothing they read has changed. Each texture's bytes are given a content id.
// A pass is keyed by all its pixels are made of (code, state, vertex attributes, the constants its code reads, and the
// content ids of the textures it samples). When the target was last written by a pass of the same key, drawing again
// would write the same bytes: the pass's draw packets, and its Clear, become CP_NOPs. With its copy left out, the
// wallpaper drawn before it has no reader either when a later pass covers it whole: dropped too.
//
// Decided at the commit, under one lock held until the buffer is sent, so that ids follow the order the GPU runs work in
// (every queue feeds one ring) and the constants are read as the GPU will read them. Any doubt gives the target a new
// id and draws. What is known of memory something else may write (an IOSurface, an application's buffer) holds within
// one command buffer. An error or a GPU reset forgets everything.
// SPDX-License-Identifier: MIT
#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#include "hakios-metal/a6xx.hpp"
#include "hakios-metal/command.hpp"
#include "hakios-metal/render.hpp"
#include "hakios-metal/texture.hpp"
#include "render_internal.hpp"

namespace hakios::metal {
namespace {
std::atomic<int> gMode{INT_MIN};
std::atomic<uint64_t> gStats[8];
std::atomic<uint64_t> gEpoch{1};
std::mutex gLock;                       // everything below, and each Buffer's Content
uint64_t gNextId = 0, gSerial = 0, gChecks = 0;
constexpr uint64_t kMinPixels = 40000;   // a smaller pass costs less than its key
constexpr uint32_t kMaxBytes = 4096;
constexpr uint32_t kGammaLutSlot = 7, kGammaLutBytes = 0x20000;   // (reuseDraw)

uint64_t mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    h ^= h >> 32;
    h *= 0xd6e8feb86659fd93ull;
    h ^= h >> 32;
    return h;
}
uint64_t mixBytes(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = static_cast<const uint8_t*>(p);
    for (; n >= 8; b += 8, n -= 8) {
        uint64_t v;
        memcpy(&v, b, 8);
        h = mix(h, v);
    }
    uint64_t v = n;
    for (size_t i = 0; i < n; i++) v = v << 8 | b[i];
    return mix(h, v);
}
uint64_t mixDouble(uint64_t h, double d) { return mixBytes(h, &d, sizeof d); }

bool logOn() {   // HM_REUSE_LOG=1: counts every 600 command buffers, and why passes had no key
    static const bool on = [] { const char* l = getenv("HM_REUSE_LOG"); return l != nullptr && atoi(l) != 0; }();
    return on;
}

// both stages' code, or 1 when they can read memory no key holds: a global load, an image, a device buffer. (A cat6
// word is an instruction or, past the code, constant data that looks like one: refused either way.)
uint64_t codeOf(const Program& p) {
    uint64_t h = __atomic_load_n(&p.reuseCode, __ATOMIC_RELAXED);
    if (h != 0) return h;
    h = 0x52655573;
    bool pure = p.ssboWrites == 0;   // (not linkProgram's: cbReadEnd is not known either)
    std::string why = pure ? "" : " ssboWrites";
    for (int st = 0; st < 2; st++) {
        const Kernel& k = st == 0 ? p.vs.k : p.fs.k;
        if (k.numSsbos != 0 || k.numIbos != 0 || k.numBufs != 0) {
            pure = false;
            why += " st" + std::to_string(st) + " ssbos" + std::to_string(k.numSsbos) + " ibos" + std::to_string(k.numIbos);
        }
        for (uint32_t i = 0; i + 1 < k.numWords; i += 2) {
            const uint32_t hi = k.words[i + 1];
            if ((hi >> 29) != 6) continue;
            // (ir3-cat6.xml, gen 6) opcode bits 54..58: ldp 2, stp 5 (private memory), stc 28, stsc 29 (the preamble's
            // constants; stgb and stib of older chips), ldc 30, ldlv 31; or 0, gen 6's own form, whose bits 14..19 name it:
            // ldc 30 (bits 52..53 not 0: ldg, a global load, has them 0)
            const uint32_t op = (hi >> 22) & 0x1f, own = (k.words[i] >> 14) & 0x3f;
            const bool ldc = op == 0 && own == 30 && ((hi >> 20) & 3) != 0;
            if (!ldc && op != 2 && op != 5 && op != 28 && op != 29 && op != 30 && op != 31) {
                pure = false;
                why += " st" + std::to_string(st) + " cat6." + std::to_string(op) + "." + std::to_string(own) + "@" + std::to_string(i / 2);
            }
        }
        for (uint32_t j = 0; j < k.numUboRanges && j < kMaxUboRanges; j++) {   // (a block read that cbReadEnd does not know)
            const uint32_t raw = k.uboRanges[j].block;
            if (k.constantDataUbo != 0 && raw + 1 == k.constantDataUbo) continue;
            const uint32_t b = k.uboMapped && raw < kMaxHwUbos ? k.uboMap[raw] : raw;
            if (b >= kMaxUboBuffers || p.cbReadEnd[st][b] == 0) {
                pure = false;
                why += " st" + std::to_string(st) + " ubo" + std::to_string(b);
            }
        }
        h = mix(mixBytes(h, k.words, size_t(k.numWords) * 4), k.numWords);
        h = mix(mixBytes(h, k.immediates, size_t(k.numImmediates) * 4), k.numImmediates);
    }
    static std::atomic<uint32_t> said{0};
    if (!pure && logOn() && said.fetch_add(1) < 60) render::notify(std::string("reuse: no key for ") + (p.name != nullptr ? p.name : "?") + ":" + why.substr(0, 200));
    if (!pure) h = 1;
    else if (h < 2) h = 2;
    __atomic_store_n(&p.reuseCode, h, __ATOMIC_RELAXED);
    return h;
}

// how a texture's bytes are laid out and read, its address apart
uint64_t shapeOf(const Texture& t) {
    a6xx::TexConst d = t.sampledDescriptor();
    d.dword[4] = 0;             // BASE_LO
    d.dword[5] &= ~0x1ffffu;    // BASE_HI
    uint64_t h = mix(mix(0x5368, uint64_t(t.format()) << 32 | uint32_t(t.type())), uint64_t(t.width()) << 32 | t.height());
    h = mix(h, uint64_t(t.levels()) << 32 | t.depth());
    h = mixBytes(h, d.dword, 6 * sizeof d.dword[0]);
    h = mix(h, t.gpuAddress() - t.buffer()->gpuAddress());
    return t.compressed() ? mix(mix(h, t.flagAddress() - t.buffer()->gpuAddress()), t.flagPitch()) : h;
}

// what BUFFER is known to hold (SERIAL the command buffer asking); a new id when nothing is
Buffer::Content& known(const Buffer& b, uint64_t serial) {
    Buffer::Content& c = b.content();
    const uint64_t epoch = gEpoch.load(std::memory_order_relaxed), gen = b.cpuGen();
    if (c.id == 0 || c.epoch != epoch || c.cpuGen != gen || (!b.owned() && c.serial != serial)) {
        c.id = mix(0x4e6577, ++gNextId);
        c.key = 0;
    }
    c.epoch = epoch, c.cpuGen = gen, c.serial = serial;
    return c;
}
void unknown(const Buffer& b, uint64_t serial) {
    Buffer::Content& c = known(b, serial);
    c.id = mix(0x4e6577, ++gNextId);
    c.key = 0;
}

struct Snapshots {
    std::vector<std::pair<uint64_t, std::shared_ptr<Buffer>>> last;   // (content id, the bytes), newest last
    std::vector<std::pair<std::shared_ptr<Buffer>, std::shared_ptr<Texture>>> spare;   // (a texture's own Buffer, or a Buffer alone)
};
// (HM_REUSE=2; never destroyed: at exit the Gpu its buffers came from may be gone already)
std::map<const Buffer*, Snapshots>& gSnapshots = *new std::map<const Buffer*, Snapshots>();
}  // namespace

int reuseMode() {
    int v = gMode.load(std::memory_order_relaxed);
    if (v == INT_MIN) {
        const char* e = getenv("HM_REUSE");
        v = e != nullptr && e[0] != 0 ? atoi(e) : 0;
        v = v < 0 || v > 2 ? 0 : v;
        gMode.store(v, std::memory_order_relaxed);
    }
    // HM_REUSE_AB=N (to measure): HM_REUSE as given and 0 in turn, N seconds each, without a new process
    static const int turn = [] { const char* e = getenv("HM_REUSE_AB"); return e != nullptr ? std::max(atoi(e), 0) : 0; }();
    if (turn == 0 || v == 0) return v;
    static std::atomic<int64_t> last{-1};
    const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count() / turn;
    int64_t was = last.load(std::memory_order_relaxed);
    if (was != now && last.compare_exchange_strong(was, now)) render::notify(std::string("reuse: AB ") + ((now & 1) != 0 ? "on" : "off"));
    return (now & 1) != 0 ? v : 0;
}
bool reuseTurns() {
    static const bool on = getenv("HM_REUSE_AB") != nullptr;
    return on;
}
void reloadReuseEnvForTesting() {
    gMode = INT_MIN;
    std::lock_guard<std::mutex> g(gLock);
    gSnapshots.clear();
}
void reuseStats(uint64_t out[8]) {
    for (int i = 0; i < 8; i++) out[i] = gStats[i].load(std::memory_order_relaxed);
}
void reuseForget() {
    gEpoch.fetch_add(1);
    gStats[7]++;
}
std::unique_lock<std::mutex> reuseLock() { return std::unique_lock<std::mutex>(gLock); }

void CommandBuffer::reuseUse(const Buffer& b, bool write) {
    const int32_t pass = open_ != nullptr ? open_->reuse : -1;
    if (write) {
        b.noteGpuWrite();
        if (pass >= 0 && reusePasses_[size_t(pass)].target == &b) return;   // (the pass's own target: its event says so)
    } else if (std::find(reuseTargets_.begin(), reuseTargets_.end(), &b) == reuseTargets_.end()) {
        return;
    }
    const ReuseEvent e{write ? ReuseEvent::kWrite : ReuseEvent::kRead, pass, &b};
    if (!reuseEvents_.empty()) {
        const ReuseEvent& l = reuseEvents_.back();
        if (l.kind == e.kind && l.pass == e.pass && l.buffer == e.buffer) return;
    }
    reuseEvents_.push_back(e);
}

// a pass just opened (open_, before its attachments are noted as written). GIVEN: the caller's own, not one put in its
// place (an extended-range companion)
void CommandBuffer::reuseOpen(const RenderPass& pass, bool given) {
    open_->reuse = -1;
    if (!given || !open_->cullOk || open_->dual || pass.color0 == nullptr || pass.rotation != 0 || pass.level != 0 || pass.slice != 0 || pass.layers() > 1) return;
    const Texture& t = *pass.color0;
    if (uint64_t(t.width()) * t.height() < kMinPixels || t.levels() != 1 || t.depth() != 1 || t.samples() != 1 || t.memoryless() ||
        t.info().twoPlane || t.info().xr != 0) {
        return;
    }
    ReusePass p;
    p.target = t.buffer().get();
    p.targetShape = shapeOf(t);
    p.px = uint64_t(t.width()) * t.height();
    p.clear = pass.load == LoadAction::kClear;
    if (p.clear) p.state = mixBytes(mix(p.state, 2), pass.clearColor, sizeof pass.clearColor);
    if (open_->gmem) p.refused = "tiles";
    // (other attachments, CoreAnimation's memoryless ones: they do not matter to a pass whose draws write colour 0
    // alone, reuseClose, but for the window)
    const auto [w, h] = render::windowOf(pass);
    if (w != t.width() || h != t.height() || pass.depth != nullptr || pass.stencil != nullptr) p.refused = "a smaller window";
    open_->reuse = int32_t(reusePasses_.size());
    if (reuseTargets_.size() < 16 && std::find(reuseTargets_.begin(), reuseTargets_.end(), p.target) == reuseTargets_.end()) reuseTargets_.push_back(p.target);
    reuseEvents_.push_back(ReuseEvent{ReuseEvent::kPass, open_->reuse, p.target});
    reusePasses_.push_back(std::move(p));
}

void CommandBuffer::reuseDraw(const Program& program, const RenderPass& pass, const Draw& d, const Bindings& vs, const Bindings& fs, bool opaque) {
    ReusePass& p = reusePasses_[size_t(open_->reuse)];
    if (p.draws.size() > kReuseMaxDraws) return;
    if (p.refused == nullptr && program.fs.k.name != nullptr) p.name = program.fs.k.name;   // (once refused: by this draw)
    p.draws.push_back(ReuseDraw{p.sources.size(), p.bytes.size(), p.indices.size(), p.state, opaque});
    if (p.draws.size() > kReuseMaxDraws) p.refused = "many draws";
    if (p.refused != nullptr) return;
    const uint64_t code = codeOf(program);
    if (code == 1) {
        p.refused = "reads other memory";
        return;
    }
    if (d.indirect != nullptr || d.visibilityMode != 0 || program.samples != 1 || pass.color0 == nullptr || program.rasterDiscard || program.vs.clipMask != 0 || program.vs.writesViewport || d.fillMode != 0 ||
        d.depthClamp || d.lineWidth != 1 || d.baseVertex < 0) {
        p.refused = "an indirect or counting draw";
        return;
    }
    uint64_t h = mix(p.state, code);
    auto add = [&](uint64_t v) { h = mix(h, v); };
    const ColorBlend& b = program.blend;
    for (uint32_t v : {uint32_t(b.enabled), b.rgbOp, b.alphaOp, b.srcRgb, b.dstRgb, b.srcAlpha, b.dstAlpha, b.writeMask, uint32_t(d.primitive), d.cullMode, d.winding,
                       d.vertexStart, d.vertexCount, d.instanceCount, d.baseInstance, uint32_t(d.baseVertex), uint32_t(d.indexBuffer != nullptr), d.indexType,
                       d.scissor.x, d.scissor.y, d.scissor.width, d.scissor.height}) {
        add(v);
    }
    for (double v : {d.viewport.x, d.viewport.y, d.viewport.width, d.viewport.height, d.viewport.znear, d.viewport.zfar}) h = mixDouble(h, v);
    h = mixBytes(h, d.blendColor, sizeof d.blendColor);
    int32_t index = -1;
    if (d.indexBuffer != nullptr) {
        index = int32_t(p.indices.size());
        p.indices.push_back(ReuseIndex{d.indexBuffer, d.indexOffset, d.indexType == 0 ? 2u : 4u, d.vertexCount, d.baseVertex});
    }
    if (d.vertexCount > 96 || d.instanceCount > 8) p.refused = "many vertices";
    // the vertex attributes the stage reads, and only their bytes: what lies between them in a vertex is stale
    constexpr uint32_t kGeneric0 = 15;   // (render_encode.cpp: kVertAttribGeneric0)
    for (uint32_t i = 0; i < program.vs.numInputs; i++) {
        const StageInput& in = program.vs.inputs[i];
        if (in.sysval || in.regid == a6xx::kRegidNone) continue;
        const uint32_t loc = in.slot - kGeneric0;
        if (program.readsKnown && loc < 32 && ((program.vertexUnused >> loc) & 1)) continue;   // (CoreAnimation leaves such ones unwritten)
        if (loc >= kMaxVertexAttributes) {
            p.refused = "a vertex input";
            return;
        }
        const VertexAttribute& a = program.vertexDescriptor.attributes[loc];
        const uint32_t bytes = render::vertexFormatBytes(a.format);
        if (bytes == 0 || a.bufferIndex >= kMaxVertexBuffers || a.bufferIndex >= vs.buffers.size() || vs.buffers[a.bufferIndex].buffer == nullptr) {
            p.refused = "a vertex input";
            return;
        }
        const VertexLayout& l = program.vertexDescriptor.layouts[a.bufferIndex];
        const Binding& x = vs.buffers[a.bufferIndex];
        add(uint64_t(loc) << 48 | uint64_t(a.format) << 16 | uint32_t(l.step) << 8 | bytes);
        add(l.stepRate);
        ReuseBytes r{x.buffer, x.offset + a.offset, bytes, l.stride, 1, -1};
        if (l.step == VertexStep::kPerVertex) {
            r.count = d.vertexCount;
            if (index >= 0) r.index = index;
            else r.offset += uint64_t(d.vertexStart) * l.stride;
        } else if (l.step == VertexStep::kPerInstance) {
            r.offset += uint64_t(d.baseInstance) * l.stride;
            r.count = (d.instanceCount - 1) / std::max(l.stepRate, 1u) + 1;
        }
        p.bytes.push_back(r);
    }
    for (int st = 0; st < 2; st++) {
        const Kernel& k = st == 0 ? program.vs.k : program.fs.k;
        const Bindings& bind = st == 0 ? vs : fs;
        for (uint32_t i = 0; i < kMaxUboBuffers; i++) {
            const uint32_t end = program.cbReadEnd[st][i];
            if (end == 0) continue;
            const Binding x = i < bind.buffers.size() ? bind.buffers[i] : Binding{};
            if (end > kMaxBytes) {
                p.refused = "constants of unknown reach";
                return;
            }
            if (x.buffer == nullptr || x.offset >= x.buffer->length()) {
                add(uint64_t(st) << 32 | i);
                continue;
            }
            const uint32_t len = uint32_t(std::min<uint64_t>(end, x.buffer->length() - x.offset));
            add(uint64_t(st) << 48 | uint64_t(i) << 32 | len);
            ReuseBytes r{x.buffer, x.offset, len, 0, 1, -1};
            if (program.readsKnown) {   // (fields the code does not use hold whatever the buffer held before)
                r.some = true;
                memcpy(r.reads, program.cbReads[st][i], sizeof r.reads);
            }
            p.bytes.push_back(r);
        }
        for (uint32_t i = 0; i < kMaxTextureSlots; i++) {
            if (k.textures[i].kind == kTexNone) continue;
            const Texture* t = i < bind.textures.size() ? bind.textures[i] : nullptr;
            // (its own target, read where it draws: what it holds there comes from the pass's earlier draws, or from what the
            // pass began with, which reuseClose then counts in)
            if (k.textures[i].fbTarget == 1 && st == 1) {
                add(uint64_t(0xfb) << 32 | i);
                continue;
            }
            // (CoreAnimation's gamma tables: CA::OGL::MetalContext::ensure_gamma_lut_buffer makes one buffer a context, fills
            // it from fixed curves before its first use, and nothing writes it again. All hold the same bytes.)
            if (k.textures[i].lutBuffer == kGammaLutSlot + 1 && ((bind.nullMask >> i) & 1) == 0 && kGammaLutSlot < bind.buffers.size()) {
                const Binding& x = bind.buffers[kGammaLutSlot];
                if (x.buffer != nullptr && x.offset == 0 && x.buffer->length() == kGammaLutBytes && !x.buffer->gpuWritten()) {
                    add(uint64_t(0x10e) << 32 | i);
                    continue;
                }
            }
            if (k.textures[i].kind != kTexSampled || k.textures[i].fbTarget != 0 || k.textures[i].lutBuffer != 0 || t == nullptr || t->info().twoPlane ||
                t->info().depth || t->samples() != 1) {
                p.refused = k.textures[i].fbTarget != 0 ? "another attachment" : k.textures[i].kind != kTexSampled ? "an image" : k.textures[i].lutBuffer != 0 ? "a table" :
                            t == nullptr ? "an unbound texture" : t->info().twoPlane ? "a two-plane texture" : "a depth texture";
                return;
            }
            add(uint64_t(st) << 32 | i);
            p.sources.push_back(ReuseSource{t->buffer().get(), shapeOf(*t)});
        }
        for (size_t i = 0; i < bind.samplers.size() && i < 32; i++) {
            if (!((k.samplerMask >> i) & 1) || bind.samplers[i] == nullptr) continue;
            add(i);
            h = mixBytes(h, bind.samplers[i]->words, sizeof bind.samplers[i]->words);
        }
        add(bind.nullMask);
    }
    p.state = h;
}

// HM_DEADFILL took the pass's last draw back
void CommandBuffer::reuseUndraw() {
    ReusePass& p = reusePasses_[size_t(open_->reuse)];
    if (p.draws.empty()) return;
    const ReuseDraw d = p.draws.back();
    p.draws.pop_back();
    if (p.refused != nullptr) return;
    p.sources.resize(d.sources);
    p.bytes.resize(d.bytes);
    p.indices.resize(d.indices);
    p.state = d.state;
}

// the pass as it ends, NOTES its draws as HM_CULL left them
void CommandBuffer::reuseClose(const std::vector<PassCullNote>& notes) {
    ReusePass& p = reusePasses_[size_t(open_->reuse)];
    // a draw that covers the whole target before anything in the pass reads it: what was there is not seen again
    p.coverFirst = p.clear;
    for (const PassCullNote& n : notes) {
        if (p.coverFirst || ((n.reads | n.readsFull) & 1u) != 0 || n.fetch) break;
        p.coverFirst = !n.dead && n.cover && n.full && (n.over & 1u) != 0;
    }
    if (p.refused == nullptr && (notes.size() != p.draws.size() || notes.size() != open_->draws || notes.empty())) p.refused = "draws not noted";
    if (p.refused != nullptr) return;
    bool fetches = false;
    for (size_t i = 0; i < notes.size(); i++) {
        const PassCullNote& n = notes[i];
        if (n.writes != 1) {
            p.refused = "writes other attachments";
            return;
        }
        p.opaque = p.opaque && p.draws[i].opaque;
        p.full = p.full || (!n.dead && n.cover && n.full && (n.over & 1u) != 0);
        if (n.readsFull != 0 || (n.reads & ~1u) != 0 || (n.fetch && n.reads == 0)) {
            p.refused = "reads an attachment";
            return;
        }
        fetches = fetches || n.fetch;
        for (uint32_t k = 0; k < n.nAt; k++) p.at.push_back(n.at[k]);
    }
    // (a cover may be made of what a fetch before it, or its own, took from the target: only one before every fetch hides
    // what the pass began with)
    if (fetches) p.full = p.coverFirst;
    p.keyed = p.droppable = true;
    if (!p.clear) return;
    const OpenPass::ClearSpan sp = open_->memlessClears[0];
    if (sp.end <= sp.start || sp.end > stream_.size()) {
        p.droppable = false;
        return;
    }
    for (size_t i = sp.start; i < sp.end;) {
        const pm4::Header h = pm4::decode(stream_.words()[i]);
        if (h.kind == pm4::Header::kBad) {
            p.droppable = false;
            return;
        }
        if (h.kind == pm4::Header::kCommand) p.at.push_back(uint32_t(i));
        i += 1 + h.count;
    }
}

// (HM_REUSE=2) the target's pixels after the pass, for the next one's comparison. A compressed target is copied out of its
// compression: the same pixels can be stored as different bytes, by which triangle reached a block first.
void CommandBuffer::reuseSnapshot(int32_t pass, const Texture& from) {
    const std::shared_ptr<Buffer> target = from.buffer();
    if (!reusePasses_[size_t(pass)].keyed || !target->owned() || target->contents() == nullptr) return;
    std::shared_ptr<Buffer> to;
    std::shared_ptr<Texture> plain;
    std::string why;
    {
        std::lock_guard<std::mutex> g(gLock);
        if (gSnapshots.size() > 24) gSnapshots.clear();
        Snapshots& s = gSnapshots[target.get()];
        for (auto& [b, t] : s.spare) {
            // (its own reference, and the texture's to it)
            if (b.use_count() > (t != nullptr ? 2 : 1) || (t != nullptr) != from.compressed()) continue;
            if (t != nullptr ? t->format() != from.format() || t->width() != from.width() || t->height() != from.height() : b->length() != target->length()) continue;
            to = b, plain = t;
        }
        if (to == nullptr) {
            if (from.compressed()) {
                TextureDesc d;
                d.format = from.format(), d.width = from.width(), d.height = from.height();
                d.usage = kTextureUsageRenderTarget | kTextureUsageRead;
                plain = Texture::make(queue_.gpu(), d, &why);
                if (plain != nullptr) to = plain->buffer();
            } else {
                to = newBuffer(queue_.gpu(), target->length(), &why, kPoolTable);
            }
            if (to == nullptr || to->contents() == nullptr) return;
            memset(to->contents(), 0, to->length());   // (what no pixel covers)
            if (s.spare.size() >= 8) s.spare.clear();
            s.spare.emplace_back(to, plain);
        }
    }
    keep(to);
    if (plain != nullptr) {
        keepAlive(plain);
        const render::BlitRect all{0, 0, from.width(), from.height()};
        if (blit(from, 0, all, *plain, 0, all, false)) reusePasses_[size_t(pass)].after = to;
    } else if (copy(*target, 0, *to, 0, target->length() & ~3ull)) {
        reusePasses_[size_t(pass)].after = to;
    }
}

// (HM_REUSE=2) P's result against the last one of the same content id: the same bytes, or an id says too much
void CommandBuffer::reuseCompare(ReusePass& p) {
    if (p.after == nullptr) return;
    Snapshots& s = gSnapshots[p.target];
    std::shared_ptr<Buffer> before;
    for (const auto& [id, b] : s.last) {
        if (id == p.left && b != p.after && b->length() == p.after->length()) before = b;
    }
    const size_t kept = p.px < 1000000 ? 3 : 1;
    s.last.erase(std::remove_if(s.last.begin(), s.last.end(), [&](const auto& e) { return e.first == p.left; }), s.last.end());
    s.last.emplace_back(p.left, p.after);
    while (s.last.size() > kept) s.last.erase(s.last.begin());
    if (before == nullptr) return;
    gStats[4]++;
    const std::shared_ptr<Buffer> after = p.after;
    const uint64_t phase = gChecks++ % 4, px = p.px;
    const std::string name = p.name;
    addCompletedHandler([before, after, phase, name, px](CommandBuffer& cb) {
        if (cb.status() != kCompleted) return;
        const auto* a = static_cast<const uint8_t*>(before->contents());
        const auto* b = static_cast<const uint8_t*>(after->contents());
        uint64_t bad = 0, first = 0;
        std::vector<uint8_t> x(4096), y(4096);
        for (uint64_t o = phase * 4096; o + 4096 <= before->length(); o += 4 * 4096) {
            memcpy(x.data(), a + o, 4096);
            memcpy(y.data(), b + o, 4096);
            if (memcmp(x.data(), y.data(), 4096) != 0 && bad++ == 0) first = o;
        }
        if (bad == 0) return;
        gStats[5]++;
        render::notify("reuse: DIFFERS: " + name + ", " + std::to_string(px) + " px: " + std::to_string(bad) + " of the pages compared, the first at " +
                       std::to_string(first) + " of " + std::to_string(before->length()));
    });
}

void CommandBuffer::reuseDrop(ReusePass& p) {
    for (uint32_t at : p.at) {
        const pm4::Header h = pm4::decode(stream_.words()[at]);
        if (h.kind == pm4::Header::kCommand) stream_.patch(at, pm4::type7(pm4::kNop, h.count));
    }
    p.dropped = true;
}

void CommandBuffer::reuseResolve() {
    if (reuseTurns()) {   // (what a buffer of the other turn wrote was not followed, and it may still be running)
        static std::chrono::steady_clock::time_point quiet;
        const auto now = std::chrono::steady_clock::now();
        if (!reuseOn_) quiet = now + std::chrono::milliseconds(500);
        if (now < quiet) {
            reuseForget();
            return;
        }
    }
    if (!reuseOn_ || reuseEvents_.empty()) return;
    if (reuseBroken_) {
        reuseForget();
        reuseEvents_.clear();
        return;
    }
    const uint64_t serial = ++gSerial;
    const int mode = reuseMode();
    static std::map<std::string, uint64_t>& refusals = *new std::map<std::string, uint64_t>();
    struct Last { uint64_t state, sources, bytes, target; };   // (HM_REUSE_LOG: what a pass had that its like before had not)
    static std::map<std::string, Last>& lasts = *new std::map<std::string, Last>();
    uint64_t hSources = 0, hBytes = 0;
    // Bytes a command buffer still on its way writes cannot be read here: this one's (its order does not matter: refused),
    // or an earlier one's not finished. The ring runs them in order, so the last writer's end is every writer's.
    for (const ReuseEvent& e : reuseEvents_) {
        if (e.kind == ReuseEvent::kRead) continue;
        if (reuseDone_ == nullptr) reuseDone_ = std::make_shared<std::atomic<bool>>(false);
        e.buffer->content().writer = reuseDone_;
    }
    auto pending = [](const Buffer& b) {
        const auto& w = b.content().writer;
        return w != nullptr && !w->load(std::memory_order_acquire);
    };
    // the bytes a pass is made of, as they are now
    auto keyOf = [&](const ReusePass& p, uint64_t* key) {
        uint64_t h = mix(p.state, p.targetShape);
        uint8_t row[256];
        std::vector<uint8_t> ix;
        auto read = [&](const Buffer& b, uint64_t off, uint32_t n, const ReuseBytes* some = nullptr) {
            if (off > b.length() || n > b.length() - off || b.contents() == nullptr || pending(b)) return false;
            const uint8_t* from = b.shadow() != nullptr && off + n <= b.shadowLength() ? b.shadow() + off : static_cast<const uint8_t*>(b.contents()) + off;
            for (uint32_t i = 0; i < n; i += sizeof row) {
                const uint32_t m = std::min<uint32_t>(sizeof row, n - i);
                memcpy(row, from + i, m);
                for (uint32_t k = 0; some != nullptr && k < m && i + k < kConstReadBytes; k++) {
                    const uint32_t two = (i + k) / 2;
                    if (((some->reads[two / 32] >> (two % 32)) & 1) == 0) row[k] = 0;
                }
                hBytes = mixBytes(hBytes, row, m);
            }
            return true;
        };
        hSources = hBytes = 1;
        for (const ReuseSource& s : p.sources) hSources = mix(mix(hSources, s.shape), known(*s.buffer, serial).id);
        h = mix(h, hSources);
        for (const ReuseBytes& r : p.bytes) {
            if (r.index < 0) {
                for (uint32_t i = 0; i < r.count; i++) {
                    if (!read(*r.buffer, r.offset + uint64_t(i) * r.stride, r.length, r.some ? &r : nullptr)) return false;
                }
                continue;
            }
            const ReuseIndex& x = p.indices[size_t(r.index)];
            const uint64_t n = uint64_t(x.count) * x.size;
            if (x.buffer->contents() == nullptr || pending(*x.buffer) || x.offset > x.buffer->length() || n > x.buffer->length() - x.offset) return false;
            ix.resize(size_t(n));
            memcpy(ix.data(), static_cast<const uint8_t*>(x.buffer->contents()) + x.offset, size_t(n));
            for (uint32_t i = 0; i < x.count; i++) {
                uint32_t v = 0;
                memcpy(&v, ix.data() + size_t(i) * x.size, x.size);
                if (!read(*r.buffer, r.offset + uint64_t(int64_t(v) + x.base) * r.stride, r.length)) return false;
            }
        }
        h = mix(h, hBytes);
        *key = h < 1 ? 1 : h;
        return true;
    };
    for (const ReuseEvent& e : reuseEvents_) {
        if (e.kind == ReuseEvent::kRead) continue;
        if (e.kind == ReuseEvent::kWrite) {
            unknown(*e.buffer, serial);
            continue;
        }
        ReusePass& p = reusePasses_[size_t(e.pass)];
        uint64_t key = 0;
        if (!p.keyed || !keyOf(p, &key)) {
            gStats[6]++;
            if (logOn()) refusals[(p.refused != nullptr ? p.refused : "bytes the GPU is writing, or out of reach") + (" " + p.name) + " " + std::to_string(p.px / 1000) + "k"]++;
            unknown(*p.target, serial);
            p.left = p.target->content().id;
            continue;
        }
        gStats[0]++;
        Buffer::Content& c = known(*p.target, serial);
        const bool whole = p.clear || p.full, again = whole || p.opaque;   // (AGAIN: drawn twice it leaves what once did)
        const bool same = again && c.key == key;
        p.before = c.id;
        if (logOn()) {
            const std::string like = p.name + " " + std::to_string(p.px / 1000) + "k " + std::to_string(p.draws.size()) + " draws";
            Last& l = lasts[like];
            const Last n{p.state, hSources, hBytes, uint64_t(uintptr_t(p.target))};
            std::string why = same ? "REPEAT" : !again ? "built on what was there" : "";
            if (why.empty()) {
                why = std::string(l.state != n.state ? " state" : "") + (l.sources != n.sources ? " sources" : "") + (l.bytes != n.bytes ? " bytes" : "") +
                      (l.target != n.target ? " target" : "");
                why = why.empty() ? "target reused in between" : "other" + why;
            }
            l = n;
            refusals["keyed: " + like + ": " + why]++;
        }
        if (same) {
            gStats[1]++;
            gStats[3] += p.px;
            if (mode == 1 && p.droppable) reuseDrop(p);
        } else {
            c.id = whole ? mix(0x57, key) : mix(c.id, key);
            c.key = again ? key : 0;
        }
        p.left = c.id;
        if (mode == 2) reuseCompare(p);
    }
    // a run of passes on one target, the first of them made of nothing that was there, whose last leaves what the target
    // held before the run (CoreAnimation draws a layer's copy, then its colours over it in place), with no reader between
    for (size_t i = 0; i < reuseEvents_.size(); i++) {
        if (reuseEvents_[i].kind != ReuseEvent::kPass) continue;
        ReusePass& p = reusePasses_[size_t(reuseEvents_[i].pass)];
        if (!p.keyed || !p.droppable || p.dropped || p.left == p.before || !(p.clear || p.full)) continue;
        size_t run[8] = {i}, n = 1;
        bool back = false;
        for (size_t j = i + 1; j < reuseEvents_.size() && n < 8 && !back; j++) {
            const ReuseEvent& l = reuseEvents_[j];
            if (l.buffer != p.target) continue;
            if (l.kind == ReuseEvent::kRead && l.pass == reuseEvents_[run[n - 1]].pass) continue;   // (a fetch)
            if (l.kind != ReuseEvent::kPass) break;
            const ReusePass& q = reusePasses_[size_t(l.pass)];
            if (!q.keyed || !q.droppable || q.dropped) break;
            run[n++] = j;
            back = q.left == p.before;
        }
        if (!back) continue;
        for (size_t k = 0; k < n; k++) {
            ReusePass& q = reusePasses_[size_t(reuseEvents_[run[k]].pass)];
            gStats[1]++;
            gStats[3] += q.px;
            if (logOn()) refusals["keyed: " + q.name + " " + std::to_string(q.px / 1000) + "k: REPEAT in a run"]++;
            if (mode == 1) reuseDrop(q);
        }
        i = run[n - 1];
    }
    // a pass whose target a later pass covers whole before anything reads it
    for (size_t i = 0; i < reuseEvents_.size(); i++) {
        const ReuseEvent& e = reuseEvents_[i];
        if (e.kind != ReuseEvent::kPass) continue;
        ReusePass& p = reusePasses_[size_t(e.pass)];
        if (!p.keyed || !p.droppable || p.dropped || std::find(reuseTargets_.begin(), reuseTargets_.end(), p.target) == reuseTargets_.end()) continue;
        bool dead = false;
        for (size_t j = i + 1; j < reuseEvents_.size(); j++) {
            const ReuseEvent& l = reuseEvents_[j];
            if (l.buffer != p.target) continue;
            if (l.kind == ReuseEvent::kRead) {
                if (l.pass >= 0 && reusePasses_[size_t(l.pass)].dropped) continue;
                break;
            }
            if (l.kind == ReuseEvent::kWrite) break;
            const ReusePass& q = reusePasses_[size_t(l.pass)];
            if (q.dropped) continue;
            if (q.coverFirst && q.targetShape == p.targetShape) {
                dead = true;
                break;
            }
            if (!q.keyed) break;   // (it may read what it draws over)
        }
        if (!dead) continue;
        gStats[2]++;
        gStats[3] += p.px;
        if (mode == 1) reuseDrop(p);
    }
    static uint64_t said = 0;
    if (logOn() && gSerial - said >= 600) {
        said = gSerial;
        uint64_t s[8];
        reuseStats(s);
        render::notify("reuse: " + std::to_string(s[0]) + " passes keyed, " + std::to_string(s[6]) + " not, " + std::to_string(s[1]) + " repeats, " + std::to_string(s[2]) +
                       " covered unread, " + std::to_string(s[3] / 1000000) + " Mpx; checked " + std::to_string(s[4]) + ", differing " + std::to_string(s[5]) +
                       ", forgotten " + std::to_string(s[7]));
        std::vector<std::pair<uint64_t, std::string>> top;
        for (const auto& [k, n] : refusals) top.emplace_back(n, k);
        std::sort(top.rbegin(), top.rend());
        for (size_t i = 0; i < top.size() && i < 48; i++) render::notify("reuse: " + std::to_string(top[i].first) + "x " + top[i].second);
    }
}

}  // namespace hakios::metal
