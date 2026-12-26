// (GPU-10) Zero-idle-cost binary per-call frame capture ring in HakiosMetal.

#include "hakios-metal/framecap.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <unordered_set>

#if defined(__APPLE__)
#include <mach/mach_time.h>
#endif

#include "hakios-metal/perf.hpp"

namespace hakios::metal::framecap {

namespace {

constexpr char kMagic[4] = {'H', 'M', 'C', '1'};
constexpr uint32_t kFormatVersion = 1;
constexpr uint64_t kGpuHz = 19200000ull;

enum RecordType : uint8_t {
    kRecFrameBegin = 1,
    kRecFrameEnd = 2,
    kRecCbBegin = 3,
    kRecCbEnd = 4,
    kRecPipelineDef = 5,
    kRecCall = 6,
};

struct Config {
    bool disabled = false;
    bool immediate = false;
    bool wfiOnCounters = true;
    bool frameOnCommit = false;
    uint32_t defaultFrames = 1;
    uint32_t maxConstBytes = 256;
    uint32_t maxCalls = 65536;
    std::string triggerPath = "/var/tmp/hm-framecap-go";
    std::string outDir = "/var/tmp";
    std::string outExplicit;
    std::string procFilter;
};

std::string processName() {
#if defined(__APPLE__)
    const char* p = getprogname();
    return (p != nullptr && p[0] != '\0') ? std::string(p) : std::string("unknown");
#else
    FILE* f = fopen("/proc/self/comm", "r");
    if (f == nullptr) return "host";
    char buf[128] = {};
    const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    std::string s(buf, n);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s.empty() ? std::string("host") : s;
#endif
}

Config loadConfig() {
    Config c;
    const char* e = getenv("HM_FRAMECAP");
    if (e != nullptr && e[0] != '\0') {
        if (strcmp(e, "0") == 0 || strcmp(e, "off") == 0 || strcmp(e, "false") == 0) {
            c.disabled = true;
        } else if (strcmp(e, "always") == 0 || strcmp(e, "immediate") == 0 || strcmp(e, "now") == 0 || strcmp(e, "capture") == 0) {
            c.immediate = true;
        } else {
            char* stop = nullptr;
            const unsigned long v = strtoul(e, &stop, 0);
            if (stop != e && *stop == '\0' && v > 1) {
                c.immediate = true;
                c.defaultFrames = uint32_t(v);
            }
        }
    }
    if (const char* t = getenv("HM_FRAMECAP_TRIGGER"); t != nullptr && t[0] != '\0') c.triggerPath = t;
    if (const char* d = getenv("HM_FRAMECAP_DIR"); d != nullptr && d[0] != '\0') c.outDir = d;
    if (const char* o = getenv("HM_FRAMECAP_OUT"); o != nullptr && o[0] != '\0') c.outExplicit = o;
    if (const char* p = getenv("HM_FRAMECAP_PROC"); p != nullptr && p[0] != '\0') c.procFilter = p;
    if (const char* f = getenv("HM_FRAMECAP_FRAMES"); f != nullptr && f[0] != '\0') {
        const long v = strtol(f, nullptr, 0);
        if (v > 0 && v <= 128) c.defaultFrames = uint32_t(v);
    }
    if (const char* cb = getenv("HM_FRAMECAP_CONST_BYTES"); cb != nullptr && cb[0] != '\0') {
        const long v = strtol(cb, nullptr, 0);
        if (v >= 0 && v <= 4096) c.maxConstBytes = uint32_t(v);
    }
    if (const char* mc = getenv("HM_FRAMECAP_MAX_CALLS"); mc != nullptr && mc[0] != '\0') {
        const long v = strtol(mc, nullptr, 0);
        if (v >= 128 && v <= 1048576) c.maxCalls = uint32_t(v);
    }
    if (const char* wfi = getenv("HM_FRAMECAP_WFI"); wfi != nullptr && wfi[0] != '\0') {
        c.wfiOnCounters = (atoi(wfi) != 0);
    }
    if (const char* foc = getenv("HM_FRAMECAP_FRAME_ON_COMMIT"); foc != nullptr && foc[0] != '\0') {
        c.frameOnCommit = (atoi(foc) != 0);
    }
    return c;
}

class BinaryWriter {
public:
    std::vector<uint8_t> buf;

    void u8(uint8_t v) { buf.push_back(v); }
    void u16(uint16_t v) {
        buf.push_back(uint8_t(v));
        buf.push_back(uint8_t(v >> 8));
    }
    void u32(uint32_t v) {
        for (int i = 0; i < 4; i++) buf.push_back(uint8_t(v >> (8 * i)));
    }
    void u64(uint64_t v) {
        for (int i = 0; i < 8; i++) buf.push_back(uint8_t(v >> (8 * i)));
    }
    void raw(const void* p, size_t n) {
        if (n == 0) return;
        const auto* b = static_cast<const uint8_t*>(p);
        buf.insert(buf.end(), b, b + n);
    }
    void str16(const std::string& s) {
        const uint16_t n = uint16_t(std::min<size_t>(s.size(), 65535u));
        u16(n);
        raw(s.data(), n);
    }
    void bytes16(const std::vector<uint8_t>& v) {
        const uint16_t n = uint16_t(std::min<size_t>(v.size(), 65535u));
        u16(n);
        raw(v.data(), n);
    }
    void record(uint8_t type, const std::vector<uint8_t>& payload) {
        u8(type);
        u8(0);
        u16(0);
        u32(uint32_t(payload.size()));
        raw(payload.data(), payload.size());
    }
};

uint64_t unixNowNs() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

}  // namespace

class Session : public std::enable_shared_from_this<Session> {
public:
    Session(uint32_t sessionSeq, uint32_t targetFrames, std::string outPath, Config cfg)
        : framesRemaining_(targetFrames),
          outPath_(std::move(outPath)),
          cfg_(std::move(cfg)),
          proc_(processName()),
          pid_(uint32_t(getpid())),
          startUnixNs_(unixNowNs()),
          frameStartNs_(nowNs()) {
        (void)sessionSeq;
        for (const perf::CounterSpec& sp : perf::counterSpecs(true)) {
            counters_.push_back(CounterDesc{sp.reg, sp.name});
        }
        frameBegins_.push_back({0u, frameStartNs_});
    }

    const std::vector<CounterDesc>& counters() const { return counters_; }
    bool wfiOnCounters() const { return cfg_.wfiOnCounters && !counters_.empty(); }
    uint32_t maxCalls() const { return cfg_.maxCalls; }

    uint32_t nextCallSeq() { return nextCallSeq_.fetch_add(1, std::memory_order_relaxed); }

    bool definePipelineLocked(const PipelineInfo& info) {
        std::lock_guard<std::mutex> g(mu_);
        if (seenPipelines_.count(info.pipelineId) != 0) return false;
        seenPipelines_.insert(info.pipelineId);
        pipelines_.push_back(info);
        return true;
    }

    bool noteDroppedCall() {
        droppedCalls_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    std::shared_ptr<CbCollector> attachCb(const char* label) {
        std::lock_guard<std::mutex> g(mu_);
        if (sealed_) return nullptr;
        const uint32_t id = ++nextCbId_;
        const uint32_t frame = curFrameIdx_;
        pendingCbs_++;
        auto col = std::make_shared<CbCollector>(shared_from_this(), id, frame, label);
        cbs_.push_back(col);
        return col;
    }

    void onCbFinished(const CbCollector* col) {
        (void)col;
        bool doFlush = false;
        {
            std::lock_guard<std::mutex> g(mu_);
            if (pendingCbs_ > 0) pendingCbs_--;
            if (sealed_ && pendingCbs_ == 0 && !flushed_) {
                flushed_ = true;
                doFlush = true;
            }
        }
        if (doFlush) writeFile();
    }

    void markFrameEnd(bool fromCommitFallback) {
        bool doFlush = false;
        {
            std::lock_guard<std::mutex> g(mu_);
            if (sealed_) return;
            if (fromCommitFallback && !cfg_.frameOnCommit) {
                // Safety auto-seal only if huge number of CBs happened without presentDrawable
                if (nextCbId_ < 128) return;
            }
            const uint64_t t = nowNs();
            frameEnds_.push_back({curFrameIdx_, t, uint32_t(cbs_.size())});
            framesCaptured_++;
            if (framesRemaining_ > 0) framesRemaining_--;
            if (framesRemaining_ == 0) {
                sealed_ = true;
                gActive.store(false, std::memory_order_release);
                if (pendingCbs_ == 0 && !flushed_) {
                    flushed_ = true;
                    doFlush = true;
                }
            } else {
                curFrameIdx_++;
                frameBegins_.push_back({curFrameIdx_, t});
            }
        }
        if (doFlush) writeFile();
    }

    void forceSealAndFlush() {
        bool doFlush = false;
        {
            std::lock_guard<std::mutex> g(mu_);
            if (!sealed_) {
                sealed_ = true;
                gActive.store(false, std::memory_order_release);
                frameEnds_.push_back({curFrameIdx_, nowNs(), uint32_t(cbs_.size())});
                if (framesCaptured_ == 0) framesCaptured_ = 1;
            }
            if (!flushed_) {
                flushed_ = true;
                doFlush = true;
            }
        }
        if (doFlush) writeFile();
    }

private:
    struct FrameBegin {
        uint32_t idx;
        uint64_t tsNs;
    };
    struct FrameEnd {
        uint32_t idx;
        uint64_t tsNs;
        uint32_t cbCount;
    };

    void writeFile();

    uint32_t framesRemaining_ = 1;
    uint32_t framesCaptured_ = 0;
    uint32_t curFrameIdx_ = 0;
    uint32_t nextCbId_ = 0;
    uint32_t pendingCbs_ = 0;
    bool sealed_ = false;
    bool flushed_ = false;
    std::string outPath_;
    Config cfg_;
    std::string proc_;
    uint32_t pid_ = 0;
    uint64_t startUnixNs_ = 0;
    uint64_t frameStartNs_ = 0;
    std::vector<CounterDesc> counters_;
    std::atomic<uint32_t> nextCallSeq_{1};
    std::atomic<uint32_t> droppedCalls_{0};

    std::mutex mu_;
    std::unordered_set<uint64_t> seenPipelines_;
    std::vector<PipelineInfo> pipelines_;
    std::vector<FrameBegin> frameBegins_;
    std::vector<FrameEnd> frameEnds_;
    std::vector<std::shared_ptr<CbCollector>> cbs_;
};

namespace {

struct Manager {
    std::mutex mu;
    std::condition_variable cv;
    Config cfg;
    bool initialized = false;
    bool immediateArmed = false;
    uint32_t sessionSeq = 0;
    std::shared_ptr<Session> activeSession;
    std::string lastOut;
    bool writeInProgress = false;
    std::atomic<int64_t> nextPollNs{0};
    struct TriggerSig {
        bool valid = false;
        int64_t sec = 0;
        int64_t nsec = 0;
        uint64_t size = 0;
        uint64_t hash = 0;
    } lastTrigger;
};

Manager& mgr() {
    static Manager* m = new Manager();
    return *m;
}

void refreshConfigLocked(Manager& m) {
    m.initialized = true;
    m.cfg = loadConfig();
    if (!m.cfg.procFilter.empty() && processName() != m.cfg.procFilter) {
        m.cfg.disabled = true;
    }
}

void ensureInitLocked(Manager& m) {
    if (m.initialized) return;
    refreshConfigLocked(m);
}

void startSessionLocked(Manager& m, uint32_t frames, const std::string& explicitOut, bool forceFrameOnCommit = false) {
    const uint32_t seq = ++m.sessionSeq;
    std::string outPath = explicitOut.empty() ? m.cfg.outExplicit : explicitOut;
    if (outPath.empty()) {
        std::string dir = m.cfg.outDir.empty() ? std::string("/var/tmp") : m.cfg.outDir;
        while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
        char nameBuf[256];
        snprintf(nameBuf, sizeof(nameBuf), "%s/hmcap-%s-%u-%u.hmcap", dir.c_str(), processName().c_str(), unsigned(getpid()), seq);
        outPath = nameBuf;
    }
    Config cfg = m.cfg;
    if (forceFrameOnCommit) cfg.frameOnCommit = true;
    m.activeSession = std::make_shared<Session>(seq, frames, std::move(outPath), std::move(cfg));
    gActive.store(true, std::memory_order_release);
}

void initOnceAtStartup() {
    Manager& m = mgr();
    std::lock_guard<std::mutex> g(m.mu);
    refreshConfigLocked(m);
    if (!m.cfg.disabled && m.cfg.immediate && !m.immediateArmed) {
        m.immediateArmed = true;
        startSessionLocked(m, m.cfg.defaultFrames, "");
    }
}

struct BootHook {
    BootHook() { initOnceAtStartup(); }
} gBootHook;

bool parseTriggerContent(const std::string& content, const std::string& proc, uint32_t defaultFrames, uint32_t* outFrames,
                         bool* outFrameOnCommit) {
    std::string s = content;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) start++;
    s = s.substr(start);

    *outFrames = defaultFrames;
    if (outFrameOnCommit != nullptr) *outFrameOnCommit = false;
    if (s.empty()) return true;

    std::vector<std::string> parts;
    size_t pos = 0;
    for (;;) {
        const size_t colon = s.find(':', pos);
        if (colon == std::string::npos) {
            parts.push_back(s.substr(pos));
            break;
        }
        parts.push_back(s.substr(pos, colon - pos));
        pos = colon + 1;
    }

    if (parts.size() == 1) {
        const std::string& tok = parts[0];
        if (tok == "commit") {
            if (outFrameOnCommit != nullptr) *outFrameOnCommit = true;
            return true;
        }
        char* stop = nullptr;
        const long v = strtol(tok.c_str(), &stop, 10);
        if (stop != tok.c_str() && *stop == '\0') {
            if (v > 0 && v <= 128) *outFrames = uint32_t(v);
            return v > 0;
        }
        return tok == "*" || tok == "all" || tok == proc;
    }

    const std::string& target = parts[0];
    if (!target.empty() && target != "*" && target != "all" && target != proc) return false;
    const std::string& framesStr = parts[1];
    if (framesStr == "commit") {
        if (outFrameOnCommit != nullptr) *outFrameOnCommit = true;
    } else if (!framesStr.empty()) {
        char* stop = nullptr;
        errno = 0;
        const long v = strtol(framesStr.c_str(), &stop, 10);
        if (errno != 0 || stop == framesStr.c_str() || *stop != '\0' || v <= 0 || v > 128) {
            fprintf(stderr, "hakios-metal: framecap: ignoring invalid trigger frame count '%s'\n", framesStr.c_str());
            return false;
        }
        *outFrames = uint32_t(v);
    }
    for (size_t i = 2; i < parts.size(); i++) {
        if (parts[i] == "commit") {
            if (outFrameOnCommit != nullptr) *outFrameOnCommit = true;
        }
    }
    return true;
}

}  // namespace

void Session::writeFile() {
    BinaryWriter w;
    // Header (64 bytes fixed + variable proc name & counters)
    w.raw(kMagic, 4);
    w.u32(kFormatVersion);
    w.u32(0);  // flags
    w.u32(pid_);
    w.u32(1);  // timebaseNumer (already converted to ns)
    w.u32(1);  // timebaseDenom
    w.u64(kGpuHz);
    w.u32(framesCaptured_);
    w.u32(droppedCalls_.load(std::memory_order_relaxed));
    w.u32(uint32_t(counters_.size()));
    w.u32(0);  // reserved
    w.u64(startUnixNs_);
    const uint16_t procLen = uint16_t(std::min<size_t>(proc_.size(), 65535u));
    w.u16(procLen);
    w.u16(0);
    w.raw(proc_.data(), procLen);
    for (const CounterDesc& c : counters_) {
        w.u32(c.regLo);
        w.str16(c.name);
    }

    std::vector<FrameBegin> fBegins;
    std::vector<FrameEnd> fEnds;
    std::vector<PipelineInfo> pipes;
    std::vector<std::shared_ptr<CbCollector>> cbs;
    {
        std::lock_guard<std::mutex> g(mu_);
        fBegins = frameBegins_;
        fEnds = frameEnds_;
        pipes = pipelines_;
        cbs = cbs_;
    }

    for (const PipelineInfo& p : pipes) {
        BinaryWriter pw;
        pw.u64(p.pipelineId);
        pw.u32(p.flags);
        pw.str16(p.label);
        pw.str16(p.vsName);
        pw.str16(p.fsName);
        pw.u64(p.vsHash);
        pw.u64(p.fsHash);
        pw.u32(p.vsWords);
        pw.u32(p.vsMaxReg);
        pw.u32(p.vsMaxHalfReg);
        pw.u32(p.vsPvtBytes);
        pw.u32(p.vsWaveDoubled);
        pw.u32(p.vsConstLen);
        pw.u32(p.fsWords);
        pw.u32(p.fsMaxReg);
        pw.u32(p.fsMaxHalfReg);
        pw.u32(p.fsPvtBytes);
        pw.u32(p.fsWaveDoubled);
        pw.u32(p.fsConstLen);
        pw.u8(p.emulatedFlags);
        w.record(kRecPipelineDef, pw.buf);
    }

    for (const FrameBegin& fb : fBegins) {
        BinaryWriter pw;
        pw.u32(fb.idx);
        pw.u64(fb.tsNs);
        w.record(kRecFrameBegin, pw.buf);
    }

    uint32_t totalCalls = 0;
    for (const std::shared_ptr<CbCollector>& cb : cbs) {
        std::lock_guard<std::mutex> cg(cb->mu_);
        {
            BinaryWriter pw;
            pw.u32(cb->cbId_);
            pw.u32(cb->frameIdx_);
            pw.u64(cb->cpuCreateNs_);
            pw.u32(cb->flags_);
            pw.str16(cb->label_);
            w.record(kRecCbBegin, pw.buf);
        }
        for (const CallRecord& r : cb->calls_) {
            BinaryWriter pw;
            pw.u32(r.cbId);
            pw.u32(r.frameIdx);
            pw.u32(r.seq);
            pw.u32(r.passIdx);
            pw.u8(uint8_t(r.kind));
            pw.u8(r.stage);
            pw.u16(r.lowerFlags);
            pw.u64(r.cpuStartNs);
            pw.u64(r.cpuDurNs);
            pw.u64(r.gpuTicks);
            pw.u64(r.pipelineId);
            for (int i = 0; i < 6; i++) pw.u32(r.args[i]);
            pw.str16(r.name);
            pw.str16(r.detail);
            pw.bytes16(r.constBytes);
            pw.u32(uint32_t(r.counterDeltas.size()));
            for (uint64_t d : r.counterDeltas) pw.u64(d);
            w.record(kRecCall, pw.buf);
            totalCalls++;
        }
        {
            BinaryWriter pw;
            pw.u32(cb->cbId_);
            pw.u32(cb->status_);
            pw.u64(cb->cpuSubmitNs_);
            pw.u64(cb->cpuCompleteNs_);
            pw.u64(cb->gpuStartTicks_);
            pw.u64(cb->gpuEndTicks_);
            pw.u64(cb->preGpuTicks_);
            pw.u32(cb->drawCount_);
            pw.u32(cb->dispatchCount_);
            pw.u32(cb->passCount_);
            pw.u32(cb->refusedCount_);
            w.record(kRecCbEnd, pw.buf);
        }
    }

    for (const FrameEnd& fe : fEnds) {
        BinaryWriter pw;
        pw.u32(fe.idx);
        pw.u64(fe.tsNs);
        pw.u32(fe.cbCount);
        w.record(kRecFrameEnd, pw.buf);
    }

    const std::string tmpPath = outPath_ + ".tmp";
    FILE* f = fopen(tmpPath.c_str(), "wb");
    bool ok = false;
    if (f != nullptr) {
        ok = w.buf.empty() || fwrite(w.buf.data(), 1, w.buf.size(), f) == w.buf.size();
        if (fflush(f) != 0) ok = false;
        fclose(f);
        if (ok) {
            chmod(tmpPath.c_str(), 0644);
            if (rename(tmpPath.c_str(), outPath_.c_str()) != 0) {
                unlink(tmpPath.c_str());
                ok = false;
            }
        } else {
            unlink(tmpPath.c_str());
        }
    }

    {
        Manager& m = mgr();
        std::lock_guard<std::mutex> mg(m.mu);
        if (ok) m.lastOut = outPath_;
        if (m.activeSession.get() == this && sealed_) m.activeSession.reset();
        m.writeInProgress = false;
        m.cv.notify_all();
    }

    if (ok) {
        fprintf(stderr, "[hm-framecap] wrote %s (%u frames, %zu cbs, %u calls, %u dropped, %zu bytes)\n",
                outPath_.c_str(), framesCaptured_, cbs.size(), totalCalls,
                droppedCalls_.load(std::memory_order_relaxed), w.buf.size());
    } else {
        fprintf(stderr, "[hm-framecap] failed to write %s\n", outPath_.c_str());
    }
}

CbCollector::CbCollector(std::shared_ptr<Session> session, uint32_t cbId, uint32_t frameIdx, const char* label)
    : session_(std::move(session)),
      cbId_(cbId),
      frameIdx_(frameIdx),
      label_(label != nullptr ? label : ""),
      cpuCreateNs_(nowNs()) {}

CbCollector::~CbCollector() {
    if (!finished_ && session_ != nullptr) {
        finish(0, nowNs(), 0, 0, 0, 0, 0, 0, 0);
    }
}

const std::vector<CounterDesc>& CbCollector::counters() const { return session_->counters(); }
bool CbCollector::wfiOnCounters() const { return session_->wfiOnCounters(); }

void CbCollector::setLabel(const char* label) {
    if (label == nullptr) return;
    std::lock_guard<std::mutex> g(mu_);
    label_ = label;
}

void CbCollector::definePipeline(const PipelineInfo& info) {
    if (session_ != nullptr) session_->definePipelineLocked(info);
}

uint32_t CbCollector::addCall(CallRecord r) {
    if (session_ == nullptr) return 0xffffffffu;
    r.cbId = cbId_;
    r.frameIdx = frameIdx_;
    r.seq = session_->nextCallSeq();
    if (r.cpuStartNs == 0) r.cpuStartNs = nowNs();
    std::lock_guard<std::mutex> g(mu_);
    if (calls_.size() >= session_->maxCalls()) {
        session_->noteDroppedCall();
        return 0xffffffffu;
    }
    const uint32_t idx = uint32_t(calls_.size());
    calls_.push_back(std::move(r));
    return idx;
}

void CbCollector::patchCallCpuDur(uint32_t callIdx, uint64_t durNs) {
    std::lock_guard<std::mutex> g(mu_);
    if (callIdx < calls_.size()) calls_[callIdx].cpuDurNs = durNs;
}

void CbCollector::patchDrawLowering(uint32_t callIdx, uint16_t lowerFlags, uint32_t passIdx, uint32_t stampSlot, const char* detail) {
    std::lock_guard<std::mutex> g(mu_);
    if (callIdx >= calls_.size()) return;
    CallRecord& r = calls_[callIdx];
    r.lowerFlags |= lowerFlags;
    r.passIdx = passIdx;
    r.stampSlot = stampSlot;
    if (detail != nullptr && detail[0] != '\0') {
        if (!r.detail.empty()) r.detail += "; ";
        r.detail += detail;
    }
}

void CbCollector::setPassLowering(uint32_t passIdx, uint16_t addFlags, uint32_t binCount, uint32_t sampleCount, const char* why) {
    std::lock_guard<std::mutex> g(mu_);
    for (CallRecord& r : calls_) {
        if (r.passIdx != passIdx) continue;
        if (r.kind == CallKind::kDraw || r.kind == CallKind::kDrawIndexed || r.kind == CallKind::kDrawIndirect || r.kind == CallKind::kRenderBegin) {
            r.lowerFlags |= addFlags;
            if (r.kind == CallKind::kRenderBegin) {
                if (binCount != 0) r.args[5] = binCount;
                if (sampleCount != 0) r.args[3] = sampleCount;
            }
            if (why != nullptr && why[0] != '\0' && r.detail.find(why) == std::string::npos) {
                if (!r.detail.empty()) r.detail += "; ";
                r.detail += why;
            }
        }
    }
}

void CbCollector::noteCommit(uint64_t cpuSubmitNs) {
    std::lock_guard<std::mutex> g(mu_);
    cpuSubmitNs_ = cpuSubmitNs;
}

void CbCollector::resolveStamp(uint32_t stampSlot, uint64_t gpuTicks, const uint64_t* deltas, size_t count) {
    std::lock_guard<std::mutex> g(mu_);
    for (CallRecord& r : calls_) {
        if (r.stampSlot != stampSlot) continue;
        r.gpuTicks = gpuTicks;
        if (deltas != nullptr && count != 0) {
            r.counterDeltas.assign(deltas, deltas + count);
        }
    }
}

void CbCollector::finish(uint32_t status, uint64_t cpuCompleteNs, uint64_t gpuStartTicks, uint64_t gpuEndTicks, uint64_t preGpuTicks,
                         uint32_t passes, uint32_t draws, uint32_t dispatches, uint32_t refused) {
    {
        std::lock_guard<std::mutex> g(mu_);
        if (finished_) return;
        finished_ = true;
        status_ = status;
        cpuCompleteNs_ = cpuCompleteNs;
        gpuStartTicks_ = gpuStartTicks;
        gpuEndTicks_ = gpuEndTicks;
        preGpuTicks_ = preGpuTicks;
        passCount_ = passes;
        drawCount_ = draws;
        dispatchCount_ = dispatches;
        refusedCount_ = refused;
    }
    if (session_ != nullptr) session_->onCbFinished(this);
}

uint64_t nowNs() {
#if defined(__APPLE__)
    static mach_timebase_info_data_t tb = [] {
        mach_timebase_info_data_t d{1, 1};
        mach_timebase_info(&d);
        if (d.denom == 0) d.denom = 1;
        return d;
    }();
    return uint64_t((__uint128_t(mach_absolute_time()) * tb.numer) / tb.denom);
#else
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
#endif
}

uint64_t hashBytes(const void* data, size_t len) {
    if (data == nullptr || len == 0) return 0;
    const auto* p = static_cast<const uint8_t*>(data);
    uint64_t h = 14695981039346656037ull;
    // Sample if huge to bound CPU overhead while covering code body
    const size_t step = len > 4096 ? (len / 2048) : 1;
    for (size_t i = 0; i < len; i += step) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    h ^= uint64_t(len);
    h *= 1099511628211ull;
    return h;
}

uint32_t maxConstBytes() {
    Manager& m = mgr();
    std::lock_guard<std::mutex> g(m.mu);
    ensureInitLocked(m);
    return m.cfg.maxConstBytes;
}

void pollTriggerOnCommit() {
    Manager& m = mgr();
    if (active()) return;
    const int64_t now = int64_t(nowNs());
    const int64_t next = m.nextPollNs.load(std::memory_order_relaxed);
    if (now < next) return;
    m.nextPollNs.store(now + 200000000ll, std::memory_order_relaxed);

    std::lock_guard<std::mutex> g(m.mu);
    // Re-read HM_FRAMECAP* env vars so settings applied by HMPluginEnv after C++ static init take effect.
    refreshConfigLocked(m);
    if (m.cfg.disabled || active()) return;
    if (m.cfg.immediate && !m.immediateArmed) {
        m.immediateArmed = true;
        startSessionLocked(m, m.cfg.defaultFrames, "");
        return;
    }

    struct stat st {};
    if (stat(m.cfg.triggerPath.c_str(), &st) != 0) return;

#if defined(__APPLE__)
    const int64_t mSec = st.st_mtimespec.tv_sec;
    const int64_t mNsec = st.st_mtimespec.tv_nsec;
#else
    const int64_t mSec = st.st_mtim.tv_sec;
    const int64_t mNsec = st.st_mtim.tv_nsec;
#endif

    std::string content;
    const int fd = open(m.cfg.triggerPath.c_str(), O_RDONLY);
    if (fd >= 0) {
        char buf[256];
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n > 0) content.assign(buf, size_t(n));
        close(fd);
    }
    const uint64_t ch = hashBytes(content.data(), content.size());
    if (m.lastTrigger.valid && m.lastTrigger.sec == mSec && m.lastTrigger.nsec == mNsec &&
        m.lastTrigger.size == uint64_t(st.st_size) && m.lastTrigger.hash == ch) {
        return;
    }

    uint32_t frames = m.cfg.defaultFrames;
    bool trigFrameOnCommit = false;
    if (!parseTriggerContent(content, processName(), m.cfg.defaultFrames, &frames, &trigFrameOnCommit)) {
        return;
    }
    m.lastTrigger = Manager::TriggerSig{true, mSec, mNsec, uint64_t(st.st_size), ch};
    startSessionLocked(m, frames, "", trigFrameOnCommit);
}

std::shared_ptr<CbCollector> attachCb(const char* label) {
    if (!active()) return nullptr;
    Manager& m = mgr();
    std::lock_guard<std::mutex> g(m.mu);
    if (!m.activeSession) return nullptr;
    return m.activeSession->attachCb(label);
}

void markFrameEnd(const char* source) {
    if (!active()) return;
    const bool fallback = source != nullptr && strcmp(source, "commit") == 0;
    std::shared_ptr<Session> s;
    {
        Manager& m = mgr();
        std::lock_guard<std::mutex> g(m.mu);
        s = m.activeSession;
    }
    if (s != nullptr) s->markFrameEnd(fallback);
}

void forceFlush() {
    std::shared_ptr<Session> s;
    {
        Manager& m = mgr();
        std::lock_guard<std::mutex> g(m.mu);
        s = m.activeSession;
    }
    if (s != nullptr) s->forceSealAndFlush();
}

void reloadEnvForTesting() {
    Manager& m = mgr();
    std::lock_guard<std::mutex> g(m.mu);
    m.activeSession.reset();
    gActive.store(false, std::memory_order_release);
    m.initialized = false;
    m.immediateArmed = false;
    m.lastTrigger = Manager::TriggerSig{};
    m.nextPollNs.store(0, std::memory_order_relaxed);
    refreshConfigLocked(m);
    if (!m.cfg.disabled && m.cfg.immediate) {
        m.immediateArmed = true;
        startSessionLocked(m, m.cfg.defaultFrames, "");
    }
}

void armForTesting(uint32_t frames, const std::string& explicitOutPath) {
    Manager& m = mgr();
    std::lock_guard<std::mutex> g(m.mu);
    ensureInitLocked(m);
    startSessionLocked(m, frames == 0 ? 1 : frames, explicitOutPath);
}

std::string lastOutputPath() {
    Manager& m = mgr();
    std::lock_guard<std::mutex> g(m.mu);
    return m.lastOut;
}

bool flushWaitForTesting(uint32_t timeoutMs) {
    Manager& m = mgr();
    std::unique_lock<std::mutex> g(m.mu);
    return m.cv.wait_for(g, std::chrono::milliseconds(timeoutMs), [&] { return !m.activeSession && !m.writeInProgress; });
}

}  // namespace hakios::metal::framecap
