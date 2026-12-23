// (GPU-33) HM_REUSE (src/reuse.cpp): a pass whose target already holds its result is not drawn, a pass covered unread is
// not drawn, and everything that could change a pixel draws it again.
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "hakios-metal/command.hpp"
#include "hakios-metal/fake_gpu.hpp"
#include "hakios-metal/render.hpp"
#include "hakios-metal/texture.hpp"
#include "fixtures/tri_attr_vs_air.hpp"
#include "fixtures/tri_color_fs_air.hpp"
#include "fixtures/tri_color_vs_air.hpp"
#include "fixtures/tri_fb_fs_air.hpp"
#include "fixtures/tri_tex_fs_air.hpp"
#include "test.hpp"
#include "transport_hook.hpp"

using namespace hakios::metal;
namespace kernels = hakios::metal::kernels;

namespace {
struct ReuseRig {
    std::unique_ptr<Gpu> gpu;
    std::shared_ptr<CommandQueue> queue;
    FakeGpu* fake = nullptr;
    std::shared_ptr<Texture> image, screen[2], half, other, second;   // (SECOND: an attachment nothing writes)
    std::shared_ptr<Buffer> quadVb, topVb, mat, triVb;
    Sampler smp;
    Program cover{kernels::tri_attr_vs_air, kernels::tri_color_fs_air, Linkage{}, "cover"};
    Program sample{kernels::tri_color_vs_air, kernels::tri_tex_fs_air, Linkage{}, "sample"};
    Program fetches{kernels::tri_color_vs_air, kernels::tri_fb_fs_air, Linkage{}, "fetches"};
    render::Options o;
    explicit ReuseRig(const char* mode = "1") {
        setenv("HM_REUSE", mode, 1);
        setenv("HM_CULL", "3", 1);
        setenv("HM_CLEAR_DCE", "2", 1);
        render::reloadDrawEnvForTesting();
        auto f = std::make_unique<FakeGpu>();
        fake = f.get();
        gpu = std::make_unique<Gpu>(HMETAL_TRANSPORT_OF(f));
        std::string why;
        queue = CommandQueue::make(*gpu, &why);
        auto make = [&](uint32_t w, uint32_t h) {
            TextureDesc d;
            d.format = PixelFormat::kRGBA8Unorm;
            d.width = w, d.height = h;
            d.usage = kTextureUsageRenderTarget | kTextureUsageRead;
            auto t = Texture::make(*gpu, d, &why);
            CHECK(t != nullptr);
            return t;
        };
        image = make(16, 16);
        screen[0] = make(512, 512), screen[1] = make(512, 512);
        half = make(256, 256), other = make(256, 256);
        cover.vertexDescriptor.attributes[0] = VertexAttribute{VertexFormat::kFloat2, 0, 0};
        cover.vertexDescriptor.attributes[1] = VertexAttribute{VertexFormat::kUChar4Normalized, 8, 0};
        cover.vertexDescriptor.layouts[0] = VertexLayout{16, VertexStep::kPerVertex, 1};   // (4 stale bytes a vertex)
        cover.vs.k.name = "fixed_vert_lph_spc";
        for (Program* p : {&cover, &sample, &fetches}) {
            p->ssboWrites = 0;
            for (int st = 0; st < 2; st++) {
                const Kernel& k = st == 0 ? p->vs.k : p->fs.k;
                for (uint32_t j = 0; j < k.numUboRanges; j++) {
                    const auto& r = k.uboRanges[j];
                    if (r.block < kMaxUboBuffers) p->cbReadEnd[st][r.block] = std::max(p->cbReadEnd[st][r.block], 4 * (r.startDword + r.sizeDwords));
                }
            }
        }
        CHECK(makeSampler(SamplerDesc{}, &smp, &why));
        quadVb = newBuffer(*gpu, 6 * 16, &why);
        mat = newBuffer(*gpu, 64, &why);
        triVb = newBuffer(*gpu, 4096, &why);
        memset(triVb->contents(), 0, 4096);
        topVb = newBuffer(*gpu, 6 * 16, &why);
        quad(0xff00ff00u, 0);
        memcpy(topVb->contents(), quadVb->contents(), 6 * 16);
        quad(0xff0000ffu, 0);
        const float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        memcpy(mat->contents(), m, 64);
        o.gmem = false;
    }
    ~ReuseRig() {
        unsetenv("HM_REUSE"), unsetenv("HM_CULL"), unsetenv("HM_CLEAR_DCE");
        render::reloadDrawEnvForTesting();
    }
    void quad(uint32_t colour, uint32_t stale) {
        const float xy[6][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, -1}, {1, 1}, {-1, 1}};
        for (int i = 0; i < 6; i++) {
            uint8_t* v = static_cast<uint8_t*>(quadVb->contents()) + 16 * i;
            memcpy(v, xy[i], 8);
            memcpy(v + 8, &colour, 4);
            memcpy(v + 12, &stale, 4);
        }
    }
    void fill(CommandBuffer& cb, const Texture& t, LoadAction load = LoadAction::kLoad, const Buffer* vb = nullptr) {
        RenderPass p;
        p.color0 = &t, p.load = load;
        if (second != nullptr) p.more[0].texture = second.get();
        Draw d;
        d.vertexCount = 6;
        d.viewport = Viewport{0, 0, double(t.width()), double(t.height()), 0, 1};
        Bindings b;
        b.buffers = {Binding{vb != nullptr ? vb : quadVb.get(), 0}, Binding{mat.get(), 0}};
        CHECK(cb.draw(cover, p, d, b, Bindings{}, o));
    }
    void blit(CommandBuffer& cb, const Texture& from, const Texture& to, bool blended = false, LoadAction load = LoadAction::kLoad) {
        RenderPass p;
        p.color0 = &to, p.load = load;
        Draw d;
        d.vertexCount = 3;
        d.viewport = Viewport{0, 0, double(to.width()), double(to.height()), 0, 1};
        Bindings v, f;
        v.buffers.assign(8, Binding{triVb.get(), 0});
        f.textures = {&from}, f.samplers = {&smp};
        Program s = sample;
        s.blend.enabled = blended;
        if (blended) s.blend.dstRgb = s.blend.dstAlpha = 5;
        CHECK(cb.draw(s, p, d, v, f, o));
    }
    uint32_t run(const std::function<void(CommandBuffer&)>& rec) {
        const uint32_t before = fake->stats().draws;
        auto cb = queue->commandBuffer();
        rec(*cb);
        cb->commit();
        cb->waitUntilCompleted();
        CHECK(cb->status() == CommandBuffer::kCompleted);
        if (cb->status() != CommandBuffer::kCompleted) std::printf("       %s | %s\n", cb->error().c_str(), fake->stats().lastFault.c_str());
        CHECK_EQ(fake->stats().faults, 0u);
        return fake->stats().draws - before;
    }
};
}  // namespace

// the same pass twice: drawn once; stale bytes between the vertex attributes do not matter, a colour does
TEST(reuse_leaves_out_a_repeated_pass) {
    ReuseRig r;
    auto copy = [&](CommandBuffer& cb) { r.blit(cb, *r.image, *r.half); };
    CHECK_EQ(r.run(copy), 1u);
    CHECK_EQ(r.run(copy), 0u);
    CHECK_EQ(r.run(copy), 0u);
    auto fill = [&](CommandBuffer& cb) { r.fill(cb, *r.other); };
    CHECK_EQ(r.run(fill), 1u);
    r.quad(0xff0000ffu, 77);
    CHECK_EQ(r.run(fill), 0u);
    r.quad(0xff0000feu, 77);
    CHECK_EQ(r.run(fill), 1u);
    CHECK_EQ(r.run(fill), 0u);
}

// constants written between the encode and the commit count as the GPU will read them
TEST(reuse_reads_the_bytes_at_the_commit) {
    ReuseRig r;
    auto fill = [&](CommandBuffer& cb) { r.fill(cb, *r.other); };
    CHECK_EQ(r.run(fill), 1u);
    CHECK_EQ(r.run([&](CommandBuffer& cb) { r.fill(cb, *r.other); r.quad(0xff112233u, 0); }), 1u);
    CHECK_EQ(r.run(fill), 0u);
}

// anything that writes the source or the target, by the CPU or the GPU, draws again
TEST(reuse_draws_again_when_the_source_or_target_changed) {
    ReuseRig r;
    std::string why;
    std::vector<uint32_t> px(256 * 256, 0x01020304u);
    auto copy = [&](CommandBuffer& cb) { r.blit(cb, *r.image, *r.half); };
    CHECK_EQ(r.run(copy), 1u);
    CHECK(r.image->replace(0, 0, 16, 16, px.data(), 64, &why));
    CHECK_EQ(r.run(copy), 1u);
    CHECK_EQ(r.run(copy), 0u);
    CHECK(r.half->replace(0, 0, 4, 4, px.data(), 16, &why));
    CHECK_EQ(r.run(copy), 1u);
    CHECK_EQ(r.run(copy), 0u);
    r.run([&](CommandBuffer& cb) { cb.copy(*r.mat, 0, *r.half->buffer(), 0, 64); });
    CHECK_EQ(r.run(copy), 1u);
    r.run([&](CommandBuffer& cb) { cb.copy(*r.mat, 0, *r.image->buffer(), 0, 64); });
    CHECK_EQ(r.run(copy), 1u);
    CHECK_EQ(r.run(copy), 0u);
    r.run([&](CommandBuffer& cb) { r.fill(cb, *r.half); });
    CHECK_EQ(r.run(copy), 1u);
    CHECK_EQ(r.run(copy), 0u);
    reuseForget();   // (an error, a reset)
    CHECK_EQ(r.run(copy), 1u);
}

// two command buffers recorded together count in the order they are committed, and one never committed not at all
TEST(reuse_follows_commit_order) {
    ReuseRig r;
    auto a = r.queue->commandBuffer(), b = r.queue->commandBuffer();
    r.blit(*a, *r.image, *r.half);
    r.fill(*b, *r.half);
    const uint32_t before = r.fake->stats().draws;
    b->commit();
    a->commit();
    a->waitUntilCompleted();
    CHECK_EQ(r.fake->stats().draws - before, 2u);
    CHECK_EQ(r.run([&](CommandBuffer& cb) { r.blit(cb, *r.image, *r.half); }), 0u);
    { auto never = r.queue->commandBuffer(); r.blit(*never, *r.image, *r.other); }
    CHECK_EQ(r.run([&](CommandBuffer& cb) { r.blit(cb, *r.image, *r.other); }), 1u);
}

// a blended pass over what was there is never a repeat; from a Clear it is
TEST(reuse_blending_repeats_only_from_a_clear) {
    ReuseRig r;
    auto over = [&](CommandBuffer& cb) { r.blit(cb, *r.image, *r.half, true); };
    CHECK_EQ(r.run(over), 1u);
    CHECK_EQ(r.run(over), 1u);
    auto cleared = [&](CommandBuffer& cb) { r.blit(cb, *r.image, *r.half, true, LoadAction::kClear); };
    CHECK_EQ(r.run(cleared), 1u);
    CHECK_EQ(r.run(cleared), 0u);
}

// CoreAnimation's frame: the wallpaper into one of two screens by turns, a copy of it, a cover over the screen that
// samples the copy. From the second frame on only the cover is drawn, though the copy's source is the other screen
TEST(reuse_drops_the_wallpaper_its_copy_no_longer_needs) {
    ReuseRig r;
    uint64_t s0[8], s1[8];
    auto frame = [&](int i) {
        const uint32_t colour = 0xff0000ffu;
        return r.run([&](CommandBuffer& cb) {
            r.quad(colour, uint32_t(i));
            r.fill(cb, *r.screen[i & 1]);
            r.blit(cb, *r.screen[i & 1], *r.half);
            r.fill(cb, *r.screen[i & 1], LoadAction::kLoad, r.topVb.get());
        });
    };
    CHECK_EQ(frame(0), 3u);
    reuseStats(s0);
    CHECK_EQ(frame(1), 1u);
    CHECK_EQ(frame(2), 1u);
    reuseStats(s1);
    CHECK_EQ(s1[1] - s0[1], 2u);   // (the copy)
    CHECK_EQ(s1[2] - s0[2], 2u);   // (the wallpaper)
}

// a reader between keeps the covered pass: another copy that is not a repeat, or a buffer copy
// ...and with a second attachment that no draw writes, as CoreAnimation's main pass has
TEST(reuse_allows_an_attachment_nothing_writes) {
    ReuseRig r;
    std::string why;
    TextureDesc d;
    d.format = PixelFormat::kRGBA8Unorm;
    d.width = d.height = 512;
    d.usage = kTextureUsageRenderTarget;
    r.second = Texture::make(*r.gpu, d, &why);
    auto frame = [&](int i) {
        return r.run([&](CommandBuffer& cb) {
            r.fill(cb, *r.screen[i & 1]);
            r.blit(cb, *r.screen[i & 1], *r.half);
            r.fill(cb, *r.screen[i & 1], LoadAction::kLoad, r.topVb.get());
        });
    };
    CHECK_EQ(frame(0), 3u);
    CHECK_EQ(frame(1), 1u);
}

TEST(reuse_keeps_a_covered_pass_something_reads) {
    ReuseRig r;
    std::string why;
    auto spare = newBuffer(*r.gpu, 4096, &why);
    auto frame = [&](int i, bool read) {
        return r.run([&](CommandBuffer& cb) {
            r.fill(cb, *r.screen[i & 1]);
            r.blit(cb, *r.screen[i & 1], *r.half);
            if (read) cb.copy(*r.screen[i & 1]->buffer(), 0, *spare, 0, 64);
            r.fill(cb, *r.screen[i & 1], LoadAction::kLoad, r.topVb.get());
        });
    };
    CHECK_EQ(frame(0, false), 3u);
    CHECK_EQ(frame(1, true), 2u);
}

// a draw that reads its own target: repeated after a Clear or a cover, never when it read what the pass began with
TEST(reuse_follows_a_framebuffer_fetch) {
    ReuseRig r;
    auto fetch = [&](CommandBuffer& cb, LoadAction load) {
        RenderPass p;
        p.color0 = r.half.get(), p.load = load;
        Draw d;
        d.vertexCount = 3;
        d.viewport = Viewport{0, 0, 256, 256, 0, 1};
        Bindings v;
        v.buffers.assign(8, Binding{r.triVb.get(), 0});
        CHECK(cb.draw(r.fetches, p, d, v, Bindings{}, r.o));
    };
    auto cleared = [&](CommandBuffer& cb) { fetch(cb, LoadAction::kClear); };
    auto loaded = [&](CommandBuffer& cb) { fetch(cb, LoadAction::kLoad); };
    auto covered = [&](CommandBuffer& cb) {
        r.fill(cb, *r.half);
        fetch(cb, LoadAction::kLoad);
    };
    uint64_t a[8], b[8];
    reuseStats(a);
    CHECK_EQ(r.run(cleared), 1u);
    CHECK_EQ(r.run(cleared), 0u);
    CHECK_EQ(r.run(loaded), 1u);
    CHECK_EQ(r.run(loaded), 1u);   // (it read what the last one left)
    CHECK_EQ(r.run(cleared), 1u);
    CHECK_EQ(r.run(covered), 2u);
    CHECK_EQ(r.run(covered), 0u);
    reuseStats(b);
    CHECK_EQ(b[6] - a[6], 0u);
    // a copy, then a pass over it in place: both left out when the target holds what the two leave, unless the copy is read
    // before it is drawn over
    std::string why;
    auto spare = newBuffer(*r.gpu, 4096, &why);
    auto run = [&](const Buffer* colour, bool read) {
        return r.run([&](CommandBuffer& cb) {
            r.fill(cb, *r.half, LoadAction::kLoad, colour);
            if (read) cb.copy(*r.half->buffer(), 0, *spare, 0, 64);
            r.fill(cb, *r.other);   // (a pass between, always a repeat but the first time)
            fetch(cb, LoadAction::kLoad);
        });
    };
    CHECK_EQ(run(r.quadVb.get(), false), 3u);
    CHECK_EQ(run(r.quadVb.get(), false), 0u);
    CHECK_EQ(run(r.quadVb.get(), false), 0u);
    CHECK_EQ(run(r.quadVb.get(), true), 2u);
    CHECK_EQ(run(r.topVb.get(), false), 2u);
    CHECK_EQ(run(r.quadVb.get(), false), 2u);
    CHECK_EQ(run(r.quadVb.get(), false), 0u);
}

// what the compiler knows is not read may change: a constant the code does not use, an attribute the fragment stage drops
TEST(reuse_ignores_what_the_code_does_not_read) {
    ReuseRig r;
    auto copy = [&](CommandBuffer& cb) { r.fill(cb, *r.half); };
    r.cover.readsKnown = true;
    r.cover.cbReadEnd[0][1] = 64;   // (the matrix, as if the vertex stage read it)
    for (auto& st : r.cover.cbReads) for (auto& b : st) memset(b, 0xff, sizeof b);
    CHECK_EQ(r.run(copy), 1u);
    CHECK_EQ(r.run(copy), 0u);
    float* m = static_cast<float*>(r.mat->contents());
    m[3] = 0.25f;   // (4 bytes at 12: pieces 6 and 7)
    CHECK_EQ(r.run(copy), 1u);
    m[3] = 0;
    for (auto& st : r.cover.cbReads) for (auto& b : st) b[0] &= ~(3u << 6);
    CHECK_EQ(r.run(copy), 1u);
    r.quad(0xff00ffffu, 0);
    CHECK_EQ(r.run(copy), 1u);
    r.cover.vertexUnused = 1u << 1;   // (the colour)
    CHECK_EQ(r.run(copy), 1u);
    r.quad(0xffff00ffu, 0);
    CHECK_EQ(r.run(copy), 0u);
}

// vertices a command buffer writes: not known while it runs or in the buffer that writes them, known once it is done
TEST(reuse_waits_for_the_writer_of_what_a_draw_reads) {
    ReuseRig r;
    std::string why;
    auto from = newBuffer(*r.gpu, 6 * 16, &why);
    memcpy(from->contents(), r.quadVb->contents(), 6 * 16);
    auto fill = [&](CommandBuffer& cb) { r.fill(cb, *r.half); };
    auto both = [&](CommandBuffer& cb) {
        cb.copy(*from, 0, *r.quadVb, 0, 6 * 16);
        r.fill(cb, *r.half);
    };
    CHECK_EQ(r.run(fill), 1u);
    CHECK_EQ(r.run(fill), 0u);
    CHECK_EQ(r.run(both), 1u);
    CHECK_EQ(r.run(fill), 1u);
    CHECK_EQ(r.run(fill), 0u);
}

// HM_REUSE=2 draws everything, compares, and finds no difference; off, nothing is counted
TEST(reuse_check_mode_draws_and_compares) {
    {
        ReuseRig r("2");
        uint64_t a[8], b[8];
        reuseStats(a);
        auto copy = [&](CommandBuffer& cb) { r.blit(cb, *r.image, *r.half); };
        for (int i = 0; i < 4; i++) CHECK_EQ(r.run(copy), 1u);
        reuseStats(b);
        CHECK_EQ(b[1] - a[1], 3u);
        CHECK_EQ(b[4] - a[4], 3u);
        CHECK_EQ(b[5] - a[5], 0u);
    }
    ReuseRig r("0");
    uint64_t a[8], b[8];
    reuseStats(a);
    for (int i = 0; i < 2; i++) CHECK_EQ(r.run([&](CommandBuffer& cb) { r.blit(cb, *r.image, *r.half); }), 1u);
    reuseStats(b);
    CHECK_EQ(b[0] - a[0], 0u);
}
