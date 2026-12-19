// (GPU-10) Zero-idle-cost binary per-call frame capture tests:
// 1. Unarmed zero-cost guard and absence of output without trigger.
// 2. Trigger-file arming, auto-disarm after N frames, and no duplicate trigger on same signature.
// 3. Full capture of sysmem draws, GMEM pass, indexed draw, pushed constants, compute dispatch,
//    clear/copy/fill, CPU durations, FakeGpu RB_DONE_TS timestamps, CP_REG_TO_MEM counter deltas,
//    and binary HMC1 format verification.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include <unistd.h>

#include "fixtures/fill_id.hpp"
#include "fixtures/tri_attr_vs_air.hpp"
#include "fixtures/tri_color_fs_air.hpp"
#include "fixtures/tri_color_vs_air.hpp"
#include "fixtures/tri_tex_fs_air.hpp"
#include "hakios-metal/command.hpp"
#include "hakios-metal/fake_gpu.hpp"
#include "hakios-metal/framecap.hpp"
#include "hakios-metal/hakios_metal.h"
#include "hakios-metal/perf.hpp"
#include "hakios-metal/render.hpp"
#include "hakios-metal/texture.hpp"
#include "test.hpp"
#include "transport_hook.hpp"

using namespace hakios::metal;
namespace kernels = hakios::metal::kernels;

namespace {

struct EnvGuard {
    std::string key, old;
    bool had = false;
    EnvGuard(const char* k, const char* v) : key(k) {
        const char* cur = getenv(k);
        had = cur != nullptr;
        if (had) old = cur;
        if (v != nullptr) setenv(k, v, 1);
        else unsetenv(k);
    }
    ~EnvGuard() {
        if (had) setenv(key.c_str(), old.c_str(), 1);
        else unsetenv(key.c_str());
        framecap::reloadEnvForTesting();
    }
};

struct CapRig {
    std::unique_ptr<Gpu> gpu;
    std::shared_ptr<CommandQueue> queue;
    FakeGpu* fake = nullptr;
    CapRig() {
        auto f = std::make_unique<FakeGpu>();
        fake = f.get();
        gpu = std::make_unique<Gpu>(HMETAL_TRANSPORT_OF(f));
        std::string why;
        queue = CommandQueue::make(*gpu, &why);
        CHECK(queue != nullptr);
    }
};

uint32_t readU32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
uint16_t readU16(const uint8_t* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
uint64_t readU64(const uint8_t* p) { return uint64_t(readU32(p)) | (uint64_t(readU32(p + 4)) << 32); }

}  // namespace

TEST(framecap_zero_idle_overhead) {
    EnvGuard e1("HM_FRAMECAP", "0");
    EnvGuard e2("HM_FRAMECAP_OUT", "");
    framecap::reloadEnvForTesting();
    CHECK(!framecap::active());
    CHECK_EQ(hakios_metal_framecap_active(), 0);

    CapRig rig;
    auto cb = rig.queue->commandBuffer();
    CHECK(cb != nullptr);
    CHECK(!cb->capOn());
    std::string why;
    auto buf = newBuffer(*rig.gpu, 1024, &why);
    CHECK(buf != nullptr);
    CHECK(cb->fill(*buf, 0, 256, 0xaa));
    CHECK(!cb->capOn());
    cb->commit();
    cb->waitUntilCompleted();
    CHECK(cb->status() == CommandBuffer::kCompleted);
    CHECK(!framecap::active());
}

TEST(framecap_trigger_counters_constants_and_binary) {
    const std::string pidStr = std::to_string(unsigned(getpid()));
    const std::string trigPath = "/tmp/hm-fc-trig-" + pidStr;
    const std::string outPath = "/tmp/hm-fc-out-" + pidStr + ".hmcap";
    unlink(trigPath.c_str());
    unlink(outPath.c_str());

    EnvGuard e1("HM_FRAMECAP", "1");
    EnvGuard e2("HM_FRAMECAP_TRIGGER", trigPath.c_str());
    EnvGuard e3("HM_FRAMECAP_OUT", outPath.c_str());
    EnvGuard e4("HM_PERF_REGS_FOR_TESTING",
                "SP:PERF_SP_BUSY_CYCLES@0=0x04a6 TP:PERF_TP_L1_CACHELINE_MISSES@0=0x048e "
                "RB:PERF_RB_3D_PIXELS@0=0x04d6 UCHE:PERF_UCHE_BUSY_CYCLES@0=0x0476");
    framecap::reloadEnvForTesting();
    CHECK(!framecap::active());

    CapRig rig;
    std::string why;

    TextureDesc rtDesc;
    rtDesc.format = PixelFormat::kRGBA8Unorm;
    rtDesc.width = 64;
    rtDesc.height = 64;
    rtDesc.usage = kTextureUsageRenderTarget | kTextureUsageRead;
    auto rt = Texture::make(*rig.gpu, rtDesc, &why);
    CHECK(rt != nullptr);

    TextureDesc texDesc;
    texDesc.format = PixelFormat::kRGBA8Unorm;
    texDesc.width = 16;
    texDesc.height = 16;
    texDesc.usage = kTextureUsageRead;
    auto tex = Texture::make(*rig.gpu, texDesc, &why);
    CHECK(tex != nullptr);

    Sampler smp;
    CHECK(makeSampler(SamplerDesc{}, &smp, &why));

    auto vb = newBuffer(*rig.gpu, 1024, &why);
    auto ubo = newBuffer(*rig.gpu, 256, &why);
    auto ib = newBuffer(*rig.gpu, 64, &why);
    auto csOut = newBuffer(*rig.gpu, 4096, &why);
    auto copyDst = newBuffer(*rig.gpu, 4096, &why);
    CHECK(vb != nullptr && ubo != nullptr && ib != nullptr && csOut != nullptr && copyDst != nullptr);

    const uint32_t uboMagic[4] = {0xdeadbeefu, 0xcafebabeu, 0x11223344u, 0x55667788u};
    memcpy(ubo->contents(), uboMagic, sizeof(uboMagic));
    const uint16_t indices[3] = {0, 1, 2};
    memcpy(ib->contents(), indices, sizeof(indices));

    // Step A: commit a CB with NO trigger file -> unarmed, nothing written
    {
        auto cb0 = rig.queue->commandBuffer();
        framecap::pollTriggerOnCommit();
        CHECK(!framecap::active());
        CHECK(cb0->fill(*copyDst, 0, 128, 1));
        cb0->commit();
        cb0->waitUntilCompleted();
        CHECK(access(outPath.c_str(), F_OK) != 0);
    }

    // Step B: write trigger file for 1 frame
    {
        FILE* tf = fopen(trigPath.c_str(), "w");
        CHECK(tf != nullptr);
        fprintf(tf, "*:1:nonce1\n");
        fclose(tf);
    }
    framecap::reloadEnvForTesting();  // reset poll timer so pollTriggerOnCommit checks immediately
    framecap::pollTriggerOnCommit();
    CHECK(framecap::active());

    Program texp{kernels::tri_color_vs_air, kernels::tri_tex_fs_air, Linkage{}, "tri_tex"};
    Program solid{kernels::tri_attr_vs_air, kernels::tri_color_fs_air, Linkage{}, "solid_blend"};
    solid.vertexDescriptor.attributes[0] = VertexAttribute{VertexFormat::kFloat2, 0, 0};
    solid.vertexDescriptor.attributes[1] = VertexAttribute{VertexFormat::kUChar4Normalized, 8, 0};
    solid.vertexDescriptor.layouts[0] = VertexLayout{12, VertexStep::kPerVertex, 1};
    solid.blend.enabled = true;
    solid.blend.srcRgb = solid.blend.srcAlpha = 1;
    solid.blend.dstRgb = solid.blend.dstAlpha = 5;

    auto cb = rig.queue->commandBuffer();
    CHECK(cb->capEnsureAttached("test_cb"));
    CHECK(cb->capOn());

    // 1) Sysmem clear + textured draw with UBO pushed constants & sampler
    {
        cb->setGmem(false);
        RenderPass pass;
        pass.color0 = rt.get();
        pass.load = LoadAction::kClear;
        pass.store = StoreAction::kStore;
        CHECK(cb->clear(pass, render::Options{}));

        pass.load = LoadAction::kLoad;
        Draw d;
        d.primitive = Primitive::kTriangle;
        d.vertexCount = 3;
        d.instanceCount = 1;
        d.viewport = Viewport{0, 0, 64, 64, 0, 1};
        d.scissor = Scissor{0, 0, 64, 64};

        Bindings vsb, fsb;
        fsb.buffers = {Binding{ubo.get(), 0}};
        fsb.textures = {tex.get()};
        fsb.samplers = {&smp};
        render::Options ro;
        ro.gmem = false;
        CHECK(cb->draw(texp, pass, d, vsb, fsb, ro));
    }

    // 2) Indexed draw inside sysmem
    {
        RenderPass pass;
        pass.color0 = rt.get();
        pass.load = LoadAction::kLoad;
        pass.store = StoreAction::kStore;
        Draw d;
        d.primitive = Primitive::kTriangle;
        d.vertexCount = 3;
        d.instanceCount = 1;
        d.indexBuffer = ib.get();
        d.indexType = 0;
        d.viewport = Viewport{0, 0, 64, 64, 0, 1};
        Bindings vsb;
        vsb.buffers = {Binding{vb.get(), 0}};
        render::Options ro;
        ro.gmem = false;
        CHECK(cb->draw(solid, pass, d, vsb, Bindings{}, ro));
    }

    // 3) GMEM pass (2 draws with load=kDontCare, gmem=true)
    {
        cb->setGmem(true);
        cb->setGmemMinDraws(1);
        RenderPass gpass;
        gpass.color0 = rt.get();
        gpass.load = LoadAction::kDontCare;
        gpass.store = StoreAction::kStore;
        Draw d;
        d.primitive = Primitive::kTriangle;
        d.vertexCount = 3;
        d.instanceCount = 1;
        d.viewport = Viewport{0, 0, 64, 64, 0, 1};
        Bindings vsb;
        vsb.buffers = {Binding{vb.get(), 0}};
        render::Options ro;
        ro.gmem = true;
        CHECK(cb->draw(solid, gpass, d, vsb, Bindings{}, ro));
        CHECK(cb->draw(solid, gpass, d, vsb, Bindings{}, ro));
    }

    // 4) Compute dispatch with immediates
    {
        const uint32_t groups[3] = {4, 1, 1};
        const uint32_t local[3] = {64, 1, 1};
        Bindings b;
        b.buffers = {Binding{csOut.get(), 0}};
        CHECK(cb->dispatch(kernels::fill_id, groups, local, b, kernels::fill_id_immediates));
    }

    // 5) Blit copy + fill
    CHECK(cb->copy(*csOut, 0, *copyDst, 0, 512));
    CHECK(cb->fill(*copyDst, 512, 256, 0x5a));

    cb->commit();
    cb->waitUntilCompleted();
    CHECK(cb->status() == CommandBuffer::kCompleted);

    // End the frame -> must auto-disarm and flush capture file cleanly
    hakios_metal_framecap_frame_end("present");
    CHECK(!framecap::active());
    CHECK(framecap::flushWaitForTesting(5000));
    CHECK(framecap::lastOutputPath() == outPath);

    // Same trigger signature must NOT re-trigger
    framecap::pollTriggerOnCommit();
    CHECK(!framecap::active());

    // Read & validate the binary .hmcap file
    FILE* cf = fopen(outPath.c_str(), "rb");
    CHECK(cf != nullptr);
    fseek(cf, 0, SEEK_END);
    const long fsize = ftell(cf);
    fseek(cf, 0, SEEK_SET);
    std::vector<uint8_t> bin(size_t(fsize > 0 ? fsize : 0));
    CHECK(fsize > 64);
    CHECK_EQ(fread(bin.data(), 1, bin.size(), cf), bin.size());
    fclose(cf);

    // Verify header (60-byte fixed header before procName)
    CHECK(memcmp(bin.data(), "HMC1", 4) == 0);
    CHECK_EQ(readU32(&bin[4]), 1u);       // version
    CHECK_EQ(readU32(&bin[32]), 1u);      // framesCaptured
    CHECK_EQ(readU32(&bin[36]), 0u);      // droppedCalls
    const uint32_t ctrCount = readU32(&bin[40]);
    CHECK_EQ(ctrCount, 4u);               // 4 counters from HM_PERF_REGS_FOR_TESTING
    const uint16_t procLen = readU16(&bin[56]);
    size_t pos = 60 + procLen;
    for (uint32_t i = 0; i < ctrCount; i++) {
        pos += 4;  // regLo
        const uint16_t nlen = readU16(&bin[pos]);
        pos += 2 + nlen;
    }

    uint32_t pipeDefs = 0, callRecs = 0, drawsWithGpu = 0, drawsWithCtrs = 0, dispatchesWithCtrs = 0;
    uint32_t gmemCalls = 0, indexedCalls = 0, callsWithConstBytes = 0;
    while (pos + 8 <= bin.size()) {
        const uint8_t recType = bin[pos];
        const uint32_t payloadSz = readU32(&bin[pos + 4]);
        pos += 8;
        CHECK(pos + payloadSz <= bin.size());
        const uint8_t* p = &bin[pos];
        pos += payloadSz;

        if (recType == 5) {
            pipeDefs++;
        } else if (recType == 6) {
            callRecs++;
            const uint8_t kind = p[16];
            const uint16_t lflags = readU16(&p[18]);
            const uint64_t gpuTicks = readU64(&p[36]);
            size_t off = 44 + 8 + 24;  // pipelineId + 6*args
            const uint16_t nlen = readU16(&p[off]);
            off += 2 + nlen;
            const uint16_t dlen = readU16(&p[off]);
            off += 2 + dlen;
            const uint16_t clen = readU16(&p[off]);
            off += 2;
            const uint8_t* cbytes = &p[off];
            off += clen;
            const uint32_t nc = readU32(&p[off]);
            off += 4;

            if (clen >= 8) {
                const uint32_t w0 = readU32(cbytes);
                if (w0 == 0xdeadbeefu || w0 == kernels::fill_id_immediates[0]) callsWithConstBytes++;
            }
            if (lflags & framecap::kLowerGmem) gmemCalls++;
            if (lflags & framecap::kLowerIndexed) indexedCalls++;
            if (kind == uint8_t(framecap::CallKind::kDraw) || kind == uint8_t(framecap::CallKind::kDrawIndexed)) {
                if (gpuTicks > 0) drawsWithGpu++;
                if (nc == 4) {
                    uint64_t sum = 0;
                    for (uint32_t ci = 0; ci < nc; ci++) sum += readU64(&p[off + ci * 8]);
                    if (sum > 0) drawsWithCtrs++;
                }
            } else if (kind == uint8_t(framecap::CallKind::kDispatch)) {
                if (nc == 4) {
                    uint64_t sum = 0;
                    for (uint32_t ci = 0; ci < nc; ci++) sum += readU64(&p[off + ci * 8]);
                    if (sum > 0) dispatchesWithCtrs++;
                }
            }
        }
    }

    CHECK(pipeDefs >= 3);
    CHECK(callRecs >= 10);
    CHECK(drawsWithGpu >= 2);
    CHECK(drawsWithCtrs >= 2);
    CHECK(dispatchesWithCtrs >= 1);
    CHECK(gmemCalls >= 2);
    CHECK(indexedCalls >= 1);
    CHECK(callsWithConstBytes >= 2);

    unlink(trigPath.c_str());
    if (getenv("HM_FRAMECAP_TEST_KEEP") == nullptr) unlink(outPath.c_str());
}

TEST(framecap_late_env_and_commit_trigger) {
    const std::string pidStr = std::to_string(unsigned(getpid()));
    const std::string trigPath = "/tmp/hm-fc-commit-trig-" + pidStr;
    const std::string out1 = "/tmp/hm-fc-commit-out1-" + pidStr + ".hmcap";
    const std::string out2 = "/tmp/hm-fc-commit-out2-" + pidStr + ".hmcap";
    unlink(trigPath.c_str());
    unlink(out1.c_str());
    unlink(out2.c_str());

    // 1) Simulate HMPluginEnv setting HM_FRAMECAP_FRAME_ON_COMMIT=1 *after* static BootHook init:
    //    do NOT call reloadEnvForTesting() after setting the late env vars.
    {
        EnvGuard e1("HM_FRAMECAP", "1");
        EnvGuard e2("HM_FRAMECAP_TRIGGER", trigPath.c_str());
        EnvGuard e3("HM_FRAMECAP_OUT", out1.c_str());
        EnvGuard e4("HM_FRAMECAP_FRAME_ON_COMMIT", nullptr);
        framecap::reloadEnvForTesting();

        EnvGuard eLate("HM_FRAMECAP_FRAME_ON_COMMIT", "1");
        FILE* tf = fopen(trigPath.c_str(), "w");
        CHECK(tf != nullptr);
        fprintf(tf, "*:2:late-env\n");
        fclose(tf);

        CapRig rig;
        std::string why;
        auto buf = newBuffer(*rig.gpu, 1024, &why);
        CHECK(buf != nullptr);

        // CB 1: pollTriggerOnCommit refreshes config and picks up late HM_FRAMECAP_FRAME_ON_COMMIT=1.
        framecap::pollTriggerOnCommit();
        CHECK(framecap::active());
        auto cb1 = rig.queue->commandBuffer();
        CHECK(cb1->capEnsureAttached("late_cb1"));
        CHECK(cb1->fill(*buf, 0, 128, 0x11));
        cb1->commit();
        cb1->waitUntilCompleted();
        CHECK(framecap::active());  // 1 of 2 frames captured

        auto cb2 = rig.queue->commandBuffer();
        CHECK(cb2->capEnsureAttached("late_cb2"));
        CHECK(cb2->fill(*buf, 128, 128, 0x22));
        cb2->commit();
        cb2->waitUntilCompleted();
        // Sealed & flushed on 2nd commit without presentDrawable
        CHECK(!framecap::active());
        CHECK(framecap::flushWaitForTesting(5000));
        CHECK(framecap::lastOutputPath() == out1);

        FILE* cf = fopen(out1.c_str(), "rb");
        CHECK(cf != nullptr);
        uint8_t hdr[60] = {};
        CHECK_EQ(fread(hdr, 1, sizeof(hdr), cf), sizeof(hdr));
        fclose(cf);
        CHECK(memcmp(hdr, "HMC1", 4) == 0);
        CHECK_EQ(readU32(&hdr[32]), 2u);  // framesCaptured == 2
    }

    // 2) Trigger-file ":commit" token works even when HM_FRAMECAP_FRAME_ON_COMMIT is unset.
    {
        EnvGuard e1("HM_FRAMECAP", "1");
        EnvGuard e2("HM_FRAMECAP_TRIGGER", trigPath.c_str());
        EnvGuard e3("HM_FRAMECAP_OUT", out2.c_str());
        EnvGuard e4("HM_FRAMECAP_FRAME_ON_COMMIT", nullptr);
        framecap::reloadEnvForTesting();

        FILE* tf = fopen(trigPath.c_str(), "w");
        CHECK(tf != nullptr);
        fprintf(tf, "*:2:nonce-commit:commit\n");
        fclose(tf);

        CapRig rig;
        std::string why;
        auto buf = newBuffer(*rig.gpu, 1024, &why);
        CHECK(buf != nullptr);

        framecap::pollTriggerOnCommit();
        CHECK(framecap::active());
        for (int i = 0; i < 2; i++) {
            auto cb = rig.queue->commandBuffer();
            CHECK(cb->capEnsureAttached("tok_cb"));
            CHECK(cb->fill(*buf, uint32_t(i * 128), 128, uint8_t(0x30 + i)));
            cb->commit();
            cb->waitUntilCompleted();
        }
        CHECK(!framecap::active());
        CHECK(framecap::flushWaitForTesting(5000));
        CHECK(framecap::lastOutputPath() == out2);

        FILE* cf = fopen(out2.c_str(), "rb");
        CHECK(cf != nullptr);
        uint8_t hdr[60] = {};
        CHECK_EQ(fread(hdr, 1, sizeof(hdr), cf), sizeof(hdr));
        fclose(cf);
        CHECK(memcmp(hdr, "HMC1", 4) == 0);
        CHECK_EQ(readU32(&hdr[32]), 2u);
    }

    // 3) (GPU-21) Multi-part trigger rejects non-numeric or out-of-range frame counts instead of falling back.
    {
        EnvGuard e1("HM_FRAMECAP", "1");
        EnvGuard e2("HM_FRAMECAP_TRIGGER", trigPath.c_str());
        EnvGuard e3("HM_FRAMECAP_OUT", out2.c_str());
        for (const char* badTrig : {"*:bogus:n1", "*:2abc:n2", "*:0:n3", "*:129:n4"}) {
            framecap::reloadEnvForTesting();
            FILE* tf = fopen(trigPath.c_str(), "w");
            CHECK(tf != nullptr);
            fprintf(tf, "%s\n", badTrig);
            fclose(tf);
            framecap::pollTriggerOnCommit();
            CHECK(!framecap::active());
        }
    }

    unlink(trigPath.c_str());
    unlink(out1.c_str());
    unlink(out2.c_str());
}
