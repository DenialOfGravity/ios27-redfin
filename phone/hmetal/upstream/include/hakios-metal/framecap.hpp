// (GPU-10) Zero-idle-cost binary per-call frame capture ring in HakiosMetal.
//
// Idle overhead:
// - Every API/encode hot path checks framecap::active() -> single relaxed atomic<bool> load.
// - Trigger polling (pollTriggerOnCommit) runs at most once per 200ms on commit boundaries when
//   HM_FRAMECAP != "0", stat()'ing HM_FRAMECAP_TRIGGER (default /var/tmp/hm-framecap-go).
// - When armed for N frames, captures ordered API calls, CPU durations, RB_DONE_TS GPU timestamps,
//   per-draw CP_REG_TO_MEM counter deltas, pushed constants, and HakiosMetal lowering metadata,
//   flushing an atomic .hmcap binary file under HM_FRAMECAP_DIR (default /var/tmp).
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace hakios::metal::framecap {

inline std::atomic<bool> gActive{false};
inline std::atomic<bool> gNeedCbAttach{false};

inline bool active() { return gActive.load(std::memory_order_relaxed); }

enum class CallKind : uint8_t {
    kCbNew = 1,
    kCbCommit = 2,
    kCbPresent = 3,
    kRenderBegin = 10,
    kRenderEnd = 11,
    kComputeBegin = 12,
    kComputeEnd = 13,
    kBlitBegin = 14,
    kBlitEnd = 15,
    kSetRenderPipeline = 20,
    kSetComputePipeline = 21,
    kSetViewport = 22,
    kSetScissor = 23,
    kSetBlendColor = 24,
    kSetDepthStencil = 25,
    kSetRasterState = 26,
    kBindBuffer = 27,
    kBindTexture = 28,
    kBindSampler = 29,
    kDraw = 30,
    kDrawIndexed = 31,
    kDrawIndirect = 32,
    kClear = 33,
    kDispatch = 40,
    kDispatchIndirect = 41,
    kBlitCopy = 50,
    kBlitFill = 51,
    kBlitResolve = 52,
    kBlitGenMips = 53,
    kSpecWait = 60,
};

enum LowerFlags : uint16_t {
    kLowerGmem = 1u << 0,
    kLowerBinned = 1u << 1,
    kLowerDual = 1u << 2,
    kLowerDirect = 1u << 3,
    kLowerXr = 1u << 4,
    kLowerYcbcr = 1u << 5,
    kLowerResolve = 1u << 6,
    kLowerEmulated = 1u << 7,
    kLowerIndexed = 1u << 8,
    kLowerIndirect = 1u << 9,
    kLowerSpecWait = 1u << 10,
    kLowerFbRead = 1u << 11,
    kLowerUbwc = 1u << 12,
    kLowerMemoryless = 1u << 13,
    kLowerRefused = 1u << 14,
    kLowerSwitchedSysmem = 1u << 15,
};

enum PipelineFlags : uint32_t {
    kPipeCompute = 1u << 0,
    kPipeBlend = 1u << 1,
    kPipeDepth = 1u << 2,
    kPipeEmulated = 1u << 3,
};

enum EmulatedFlags : uint8_t {
    kEmuTileDisabled = 1u << 0,
    kEmuTessFallback = 1u << 1,
    kEmuXr = 1u << 2,
    kEmuYcbcr = 1u << 3,
    kEmuRotation = 1u << 4,
};

enum StageKind : uint8_t {
    kStageNone = 0,
    kStageVs = 1,
    kStageFs = 2,
    kStageCs = 3,
};

struct CounterDesc {
    uint32_t regLo = 0;
    std::string name;
};

struct PipelineInfo {
    uint64_t pipelineId = 0;
    uint32_t flags = 0;
    std::string label;
    std::string vsName;
    std::string fsName;
    uint64_t vsHash = 0;
    uint64_t fsHash = 0;
    uint32_t vsWords = 0;
    uint32_t vsMaxReg = 0;
    uint32_t vsMaxHalfReg = 0;
    uint32_t vsPvtBytes = 0;
    uint32_t vsWaveDoubled = 0;
    uint32_t vsConstLen = 0;
    uint32_t fsWords = 0;
    uint32_t fsMaxReg = 0;
    uint32_t fsMaxHalfReg = 0;
    uint32_t fsPvtBytes = 0;
    uint32_t fsWaveDoubled = 0;
    uint32_t fsConstLen = 0;
    uint8_t emulatedFlags = 0;
};

struct CallRecord {
    uint32_t cbId = 0;
    uint32_t frameIdx = 0;
    uint32_t seq = 0;
    uint32_t passIdx = 0xffffffffu;
    CallKind kind = CallKind::kDraw;
    uint8_t stage = kStageNone;
    uint16_t lowerFlags = 0;
    uint64_t cpuStartNs = 0;
    uint64_t cpuDurNs = 0;
    uint64_t gpuTicks = 0;
    uint64_t pipelineId = 0;
    uint32_t stampSlot = 0xffffffffu;
    uint32_t args[6] = {};
    std::string name;
    std::string detail;
    std::vector<uint8_t> constBytes;
    std::vector<uint64_t> counterDeltas;
};

class Session;

class CbCollector {
public:
    CbCollector(std::shared_ptr<Session> session, uint32_t cbId, uint32_t frameIdx, const char* label);
    ~CbCollector();

    uint32_t cbId() const { return cbId_; }
    uint32_t frameIdx() const { return frameIdx_; }
    const std::vector<CounterDesc>& counters() const;
    bool wfiOnCounters() const;

    void setLabel(const char* label);
    void definePipeline(const PipelineInfo& info);
    uint32_t addCall(CallRecord r);
    void patchCallCpuDur(uint32_t callIdx, uint64_t durNs);
    void patchDrawLowering(uint32_t callIdx, uint16_t lowerFlags, uint32_t passIdx, uint32_t stampSlot, const char* detail);
    void setPassLowering(uint32_t passIdx, uint16_t addFlags, uint32_t binCount, uint32_t sampleCount, const char* why);
    void noteCommit(uint64_t cpuSubmitNs);
    void resolveStamp(uint32_t stampSlot, uint64_t gpuTicks, const uint64_t* deltas, size_t count);
    void finish(uint32_t status, uint64_t cpuCompleteNs, uint64_t gpuStartTicks, uint64_t gpuEndTicks, uint64_t preGpuTicks,
                uint32_t passes, uint32_t draws, uint32_t dispatches, uint32_t refused);

private:
    friend class Session;
    std::shared_ptr<Session> session_;
    uint32_t cbId_ = 0;
    uint32_t frameIdx_ = 0;
    uint32_t flags_ = 0;
    std::string label_;
    uint64_t cpuCreateNs_ = 0;
    uint64_t cpuSubmitNs_ = 0;
    uint64_t cpuCompleteNs_ = 0;
    uint64_t gpuStartTicks_ = 0;
    uint64_t gpuEndTicks_ = 0;
    uint64_t preGpuTicks_ = 0;
    uint32_t status_ = 0;
    uint32_t passCount_ = 0;
    uint32_t drawCount_ = 0;
    uint32_t dispatchCount_ = 0;
    uint32_t refusedCount_ = 0;
    std::mutex mu_;
    std::vector<CallRecord> calls_;
    bool finished_ = false;
};

uint64_t nowNs();
uint64_t hashBytes(const void* data, size_t len);
uint32_t maxConstBytes();

void pollTriggerOnCommit();
std::shared_ptr<CbCollector> attachCb(const char* label = nullptr);
void markFrameEnd(const char* source = nullptr);
void forceFlush();

// Testing helpers
void reloadEnvForTesting();
void armForTesting(uint32_t frames, const std::string& explicitOutPath = "");
std::string lastOutputPath();
bool flushWaitForTesting(uint32_t timeoutMs = 5000);

// RAII timer for entry points (noop unless framecap::active())
struct CallTimer {
    bool enabled = false;
    uint64_t t0 = 0;
    CallTimer() : enabled(active()), t0(enabled ? nowNs() : 0) {}
    uint64_t elapsedNs() const {
        if (!enabled) return 0;
        const uint64_t t1 = nowNs();
        return t1 >= t0 ? (t1 - t0) : 0;
    }
};

}  // namespace hakios::metal::framecap
