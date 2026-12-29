#include "probe_common.hpp"
#include "uwp_bridge.hpp"

// Sustained-load and real-codec benchmarks (/api/probe/bench). Live progress is
// pushed to the TV HUD through HudSet().
//
//   test=stress : CPU scaling 1..N threads, then a sustained all-core burst over a
//                 large resident buffer (bandwidth per second, CPU share, integrity)
//   test=codec  : LZ4 / LZ4HC / zstd (vendored) vs ntdll XPRESS - ratio, speed, MT scaling
//   test=zram   : end-to-end VEH pager: 12 GB+ guest VA over hot RAM + LZ4 pool +
//                 TempState cold file, with fault-latency histograms and data verification
//   test=ioring : IoRing (v3) batched unbuffered reads vs. queue depth

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <fileapifromapp.h>
#include <memoryapi.h>

#include "../../third_party/lz4/lz4.h"
#include "../../third_party/lz4/lz4hc.h"
#include "../../third_party/zstd/zstd.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace xbprobe {

namespace {

constexpr size_t kMB = 1024ull * 1024ull;
constexpr size_t kChunk = 64 * 1024;

double UsageMb() { return static_cast<double>(UwpGetMemoryStats().usage_bytes) / kMB; }

FARPROC KbProc(const char* name) {
    HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
    return kb ? GetProcAddress(kb, name) : nullptr;
}

uint64_t XorShift(uint64_t& s) {
    s ^= s << 13; s ^= s >> 7; s ^= s << 17;
    return s;
}

std::string Fmt(const char* f, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, f);
    vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    return buf;
}

std::vector<HudBar> MemBars() {
    auto m = UwpGetMemoryStats();
    double used = static_cast<double>(m.usage_bytes) / kMB, lim = static_cast<double>(m.limit_bytes) / kMB;
    return { { "App RAM", lim > 0 ? used / lim : 0, Fmt("%.0f / %.0f MB", used, lim) } };
}

double ThreadCpuSec(HANDLE th) {
    FILETIME c, e, k, u;
    if (!GetThreadTimes(th, &c, &e, &k, &u)) return 0;
    auto f = [](FILETIME t) { return (static_cast<uint64_t>(t.dwHighDateTime) << 32 | t.dwLowDateTime) / 1e7; };
    return f(k) + f(u);
}

bool PinThread(int core) {
    using Fn = DWORD_PTR(WINAPI*)(HANDLE, DWORD_PTR);
    auto fn = reinterpret_cast<Fn>(KbProc("SetThreadAffinityMask"));
    return fn && fn(GetCurrentThread(), DWORD_PTR(1) << core) != 0;
}

struct alignas(64) PaddedCounter { std::atomic<uint64_t> v{ 0 }; double cpu_sec = 0; bool pinned = false; };

// =============================================================== test=stress
uint64_t ComputeKernel(std::atomic<bool>& stop, std::atomic<uint64_t>& ctr) {
    uint64_t x = 0x9E3779B97F4A7C15ull ^ reinterpret_cast<uintptr_t>(&ctr);
    double f = 1.0;
    while (!stop.load(std::memory_order_relaxed)) {
        for (int i = 0; i < 100000; ++i) {
            x = x * 6364136223846793005ull + 1442695040888963407ull;
            f = f * 1.0000001 + static_cast<double>(x >> 40) * 1e-12;
        }
        ctr.fetch_add(100000, std::memory_order_relaxed);
    }
    return x ^ static_cast<uint64_t>(f);
}

std::string TestStress(const std::string& body) {
    int ncpu = static_cast<int>(std::thread::hardware_concurrency());
    int threads = static_cast<int>(JsonGetInt(body, "threads", 0));
    if (threads <= 0 || threads > 64) threads = ncpu;
    int seconds = static_cast<int>((std::max<int64_t>)(3, JsonGetInt(body, "seconds", 20)));
    int64_t mem_mb = (std::max<int64_t>)(64, JsonGetInt(body, "mem_mb", 4096));
    bool pin = JsonGetBool(body, "pin", true);
    std::ostringstream os;
    os << "{\"ok\":true,\"test\":\"stress\",\"hw_threads\":" << ncpu << ",\"threads\":" << threads
       << ",\"seconds\":" << seconds << ",\"mem_mb\":" << mem_mb;

    // ---- Phase 1: compute scaling 1..threads (1.5 s each)
    std::vector<int> steps;
    for (int t = 1; t <= threads; t = (t < 4 ? t + 1 : t + 2)) steps.push_back(t);
    if (steps.back() != threads) steps.push_back(threads);
    double single = 0;
    os << ",\"scaling\":[";
    for (size_t si = 0; si < steps.size(); ++si) {
        int t = steps[si];
        HudSet("CPU scaling", { Fmt("threads=%d / %d hw", t, ncpu) }, MemBars());
        std::atomic<bool> stop{ false };
        std::vector<PaddedCounter> c(t);
        std::vector<std::thread> th;
        for (int i = 0; i < t; ++i)
            th.emplace_back([&, i] {
                c[i].pinned = pin && PinThread(i % ncpu);
                ComputeKernel(stop, c[i].v);
                c[i].cpu_sec = ThreadCpuSec(GetCurrentThread());
            });
        double t0 = QpcNowUs();
        Sleep(1500);
        stop = true;
        for (auto& x : th) x.join();
        double sec = (QpcNowUs() - t0) / 1e6;
        double total = 0, mn = 1e300, mx = 0, cpu = 0;
        for (auto& k : c) {
            double r = k.v.load() / sec / 1e6;
            total += r; mn = (std::min)(mn, r); mx = (std::max)(mx, r); cpu += k.cpu_sec;
        }
        if (t == 1) single = total;
        os << (si ? "," : "") << "{\"threads\":" << t << ",\"mops\":" << total << ",\"min_thread_mops\":" << mn
           << ",\"max_thread_mops\":" << mx << ",\"speedup\":" << (single > 0 ? total / single : 0)
           << ",\"cpu_share\":" << cpu / (sec * t) << ",\"pinned\":" << (c[0].pinned ? "true" : "false") << "}";
    }
    os << "]";

    // ---- Phase 2: allocate + touch the resident buffer
    HudSet("Burst: allocating", { Fmt("target %lld MB", static_cast<long long>(mem_mb)) }, MemBars());
    std::vector<uint8_t*> blocks;
    DWORD alloc_err = 0;
    double a0 = QpcNowUs();
    for (int64_t m = 0; m < mem_mb; m += 64) {
        auto* p = static_cast<uint8_t*>(VirtualAllocFromApp(nullptr, 64 * kMB, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!p) { alloc_err = GetLastError(); break; }
        for (size_t o = 0; o < 64 * kMB; o += 4096) *reinterpret_cast<uint64_t*>(p + o) = (blocks.size() << 32) | (o >> 12);
        blocks.push_back(p);
    }
    double alloc_ms = (QpcNowUs() - a0) / 1000.0;
    size_t nblk = blocks.size();
    os << ",\"alloc\":{\"mb\":" << nblk * 64 << ",\"err\":" << alloc_err << ",\"ms\":" << alloc_ms
       << ",\"touch_mbs\":" << (alloc_ms > 0 ? nblk * 64 / (alloc_ms / 1000) : 0) << ",\"app_usage_mb\":" << UsageMb() << "}";
    if (nblk == 0) { os << "}"; return os.str(); }

    // ---- Phase 3: streaming read bandwidth, all threads (2 s)
    {
        std::atomic<bool> stop{ false };
        std::vector<PaddedCounter> c(threads);
        std::vector<std::thread> th;
        for (int i = 0; i < threads; ++i)
            th.emplace_back([&, i] {
                if (pin) PinThread(i % ncpu);
                uint64_t acc = 0;
                size_t b = i % nblk;
                while (!stop.load(std::memory_order_relaxed)) {
                    const uint64_t* q = reinterpret_cast<const uint64_t*>(blocks[b]);
                    for (size_t k = 0; k < 64 * kMB / 8; k += 8) acc += q[k] ^ q[k + 4];
                    c[i].v.fetch_add(64 * kMB, std::memory_order_relaxed);
                    b = (b + threads) % nblk;
                }
                c[i].cpu_sec = static_cast<double>(acc & 1);
            });
        HudSet("Burst: stream read BW", { Fmt("%d threads", threads) }, MemBars());
        double t0 = QpcNowUs();
        Sleep(2000);
        stop = true;
        for (auto& x : th) x.join();
        double sec = (QpcNowUs() - t0) / 1e6;
        uint64_t bytes = 0;
        for (auto& k : c) bytes += k.v.load();
        os << ",\"stream_read_gbs\":" << bytes / sec / 1e9;
    }

    // ---- Phase 4: sustained burst - random 64 B read-modify-write + ALU, per-second samples
    std::atomic<bool> stop{ false };
    std::vector<PaddedCounter> c(threads);
    std::vector<std::thread> th;
    for (int i = 0; i < threads; ++i)
        th.emplace_back([&, i] {
            c[i].pinned = pin && PinThread(i % ncpu);
            uint64_t s = 0xC0FFEEull + i * 7919;
            while (!stop.load(std::memory_order_relaxed)) {
                for (int k = 0; k < 4096; ++k) {
                    uint64_t r = XorShift(s);
                    uint8_t* blk = blocks[r % nblk];
                    size_t page = (r >> 20) % (64 * kMB / 4096);
                    size_t line = 1 + ((r >> 40) % 63);  // never touch line 0 (integrity header)
                    uint64_t* q = reinterpret_cast<uint64_t*>(blk + page * 4096 + line * 64);
                    q[0] = q[0] * 31 + r;
                    q[1] ^= q[0];
                }
                c[i].v.fetch_add(4096 * 64, std::memory_order_relaxed);
            }
            c[i].cpu_sec = ThreadCpuSec(GetCurrentThread());
        });

    os << ",\"burst\":[";
    std::vector<uint64_t> prev(threads, 0);
    double first_gbs = 0, last_gbs = 0, min_gbs = 1e300;
    int max_level = 0;
    for (int sec = 1; sec <= seconds; ++sec) {
        double t0 = QpcNowUs();
        Sleep(1000);
        double dt = (QpcNowUs() - t0) / 1e6;
        double total = 0, mn = 1e300, mx = 0;
        for (int i = 0; i < threads; ++i) {
            uint64_t v = c[i].v.load();
            double r = (v - prev[i]) / dt / 1e9;
            prev[i] = v;
            total += r; mn = (std::min)(mn, r); mx = (std::max)(mx, r);
        }
        auto ms = UwpGetMemoryStats();
        max_level = (std::max)(max_level, ms.usage_level);
        if (sec == 1) first_gbs = total;
        last_gbs = total;
        min_gbs = (std::min)(min_gbs, total);
        os << (sec > 1 ? "," : "") << "{\"s\":" << sec << ",\"gbs\":" << total << ",\"min_thread_gbs\":" << mn
           << ",\"max_thread_gbs\":" << mx << ",\"app_mb\":" << static_cast<double>(ms.usage_bytes) / kMB
           << ",\"level\":" << ms.usage_level << "}";
        auto bars = MemBars();
        bars.push_back({ "Progress", static_cast<double>(sec) / seconds, Fmt("%d / %d s", sec, seconds) });
        bars.push_back({ "Thread balance", mx > 0 ? mn / mx : 0, Fmt("min %.2f / max %.2f GB/s", mn, mx) });
        HudSet("Sustained burst (all cores + RAM)",
               { Fmt("threads %d  resident %zu MB", threads, nblk * 64),
                 Fmt("random 64B RMW: %.2f GB/s (first %.2f)", total, first_gbs),
                 Fmt("usage level %d", ms.usage_level) }, bars);
    }
    stop = true;
    for (auto& x : th) x.join();
    double cpu = 0, wall = seconds;
    for (auto& k : c) cpu += k.cpu_sec;
    os << "]";

    // ---- Phase 5: integrity (every page header written in phase 2 must be intact)
    uint64_t bad = 0;
    for (size_t b = 0; b < nblk; ++b)
        for (size_t o = 0; o < 64 * kMB; o += 4096)
            if (*reinterpret_cast<uint64_t*>(blocks[b] + o) != ((static_cast<uint64_t>(b) << 32) | (o >> 12))) ++bad;
    for (auto* p : blocks) VirtualFree(p, 0, MEM_RELEASE);

    os << ",\"burst_summary\":{\"first_gbs\":" << first_gbs << ",\"last_gbs\":" << last_gbs << ",\"min_gbs\":" << min_gbs
       << ",\"sustain_ratio\":" << (first_gbs > 0 ? last_gbs / first_gbs : 0)
       << ",\"cpu_share\":" << cpu / (wall * threads) << ",\"max_usage_level\":" << max_level
       << ",\"integrity_bad_pages\":" << bad << ",\"pinned\":" << (c[0].pinned ? "true" : "false") << "}}";
    HudSet("Stress DONE", { Fmt("burst %.2f -> %.2f GB/s, bad pages %llu", first_gbs, last_gbs, static_cast<unsigned long long>(bad)),
                            Fmt("cpu share %.2f", cpu / (wall * threads)) }, MemBars());
    return os.str();
}

// =============================================================== test=codec
using FnWs = LONG(NTAPI*)(USHORT, PULONG, PULONG);
using FnComp = LONG(NTAPI*)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, ULONG, PULONG, PVOID);
using FnDecomp = LONG(NTAPI*)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, PULONG, PVOID);

struct Codec {
    std::string name;
    int kind;   // 0=lz4, 1=lz4hc, 2=zstd, 3=xpress(rtl)
    int level;
};

struct CodecCtx {
    ZSTD_CCtx* zc = nullptr;
    ZSTD_DCtx* zd = nullptr;
    std::vector<uint8_t> lz4hc_state, rtl_ws;
    FnComp rc = nullptr;
    FnDecomp rd = nullptr;
    CodecCtx() {
        zc = ZSTD_createCCtx();
        zd = ZSTD_createDCtx();
        lz4hc_state.resize(LZ4_sizeofStateHC());
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        auto ws = reinterpret_cast<FnWs>(GetProcAddress(nt, "RtlGetCompressionWorkSpaceSize"));
        rc = reinterpret_cast<FnComp>(GetProcAddress(nt, "RtlCompressBuffer"));
        rd = reinterpret_cast<FnDecomp>(GetProcAddress(nt, "RtlDecompressBufferEx"));
        ULONG a = 0, b = 0;
        if (ws) ws(4, &a, &b);
        rtl_ws.resize(a ? a : 1);
    }
    ~CodecCtx() { ZSTD_freeCCtx(zc); ZSTD_freeDCtx(zd); }
    // Returns compressed size, 0 on failure.
    size_t Compress(const Codec& c, const uint8_t* src, size_t n, uint8_t* dst, size_t cap) {
        switch (c.kind) {
        case 0: { int r = LZ4_compress_fast(reinterpret_cast<const char*>(src), reinterpret_cast<char*>(dst), static_cast<int>(n), static_cast<int>(cap), c.level); return r > 0 ? r : 0; }
        case 1: { int r = LZ4_compress_HC_extStateHC(lz4hc_state.data(), reinterpret_cast<const char*>(src), reinterpret_cast<char*>(dst), static_cast<int>(n), static_cast<int>(cap), c.level); return r > 0 ? r : 0; }
        case 2: { size_t r = ZSTD_compressCCtx(zc, dst, cap, src, n, c.level); return ZSTD_isError(r) ? 0 : r; }
        default: { ULONG out = 0; LONG st = rc ? rc(4, const_cast<PUCHAR>(src), static_cast<ULONG>(n), dst, static_cast<ULONG>(cap), 4096, &out, rtl_ws.data()) : -1; return st == 0 ? out : 0; }
        }
    }
    bool Decompress(const Codec& c, const uint8_t* src, size_t n, uint8_t* dst, size_t out_n) {
        switch (c.kind) {
        case 0: case 1: return LZ4_decompress_safe(reinterpret_cast<const char*>(src), reinterpret_cast<char*>(dst), static_cast<int>(n), static_cast<int>(out_n)) == static_cast<int>(out_n);
        case 2: return ZSTD_decompressDCtx(zd, dst, out_n, src, n) == out_n;
        default: { ULONG got = 0; return rd && rd(4, dst, static_cast<ULONG>(out_n), const_cast<PUCHAR>(src), static_cast<ULONG>(n), &got, rtl_ws.data()) == 0 && got == out_n; }
        }
    }
};

const std::vector<Codec>& AllCodecs() {
    static const std::vector<Codec> v = {
        { "lz4", 0, 1 }, { "lz4_fast8", 0, 8 }, { "lz4hc9", 1, 9 },
        { "zstd-3", 2, -3 }, { "zstd1", 2, 1 }, { "zstd3", 2, 3 }, { "zstd9", 2, 9 },
        { "rtl_xpress_huff", 3, 0 },
    };
    return v;
}

struct CodecResult { double ratio = 0, comp_mbs = 0, decomp_mbs = 0; bool verify = true; size_t raw_chunks = 0; };

CodecResult RunCodec(CodecCtx& cx, const Codec& c, const std::vector<uint8_t>& src, size_t chunk) {
    CodecResult r;
    std::vector<uint8_t> dst(chunk + chunk / 8 + 1024), back(chunk);
    uint64_t comp_total = 0;
    double tc = 0, td = 0;
    for (size_t off = 0; off + chunk <= src.size(); off += chunk) {
        double a = QpcNowUs();
        size_t n = cx.Compress(c, &src[off], chunk, dst.data(), dst.size());
        tc += QpcNowUs() - a;
        if (n == 0 || n >= chunk) { comp_total += chunk; ++r.raw_chunks; continue; }  // store raw
        comp_total += n;
        a = QpcNowUs();
        bool ok = cx.Decompress(c, dst.data(), n, back.data(), chunk);
        td += QpcNowUs() - a;
        if (!ok || memcmp(back.data(), &src[off], chunk) != 0) r.verify = false;
    }
    double mb = static_cast<double>(src.size()) / kMB;
    r.ratio = comp_total ? static_cast<double>(src.size()) / comp_total : 0;
    r.comp_mbs = tc > 0 ? mb / (tc / 1e6) : 0;
    r.decomp_mbs = td > 0 ? mb / (td / 1e6) : 0;
    return r;
}

std::string TestCodec(const std::string& body) {
    int64_t mb = (std::max<int64_t>)(4, (std::min<int64_t>)(256, JsonGetInt(body, "mb", 32)));
    size_t chunk = static_cast<size_t>((std::max<int64_t>)(4, JsonGetInt(body, "chunk_kb", 64))) * 1024;
    int ncpu = static_cast<int>(std::thread::hardware_concurrency());
    std::vector<uint8_t> src(static_cast<size_t>(mb) * kMB);
    CodecCtx cx;
    std::ostringstream os;
    os << "{\"ok\":true,\"test\":\"codec\",\"mb\":" << mb << ",\"chunk_kb\":" << chunk / 1024
       << ",\"lz4_version\":\"" << LZ4_versionString() << "\",\"zstd_version\":\"" << ZSTD_versionString() << "\",\"results\":[";
    const char* kinds[] = { "mixed", "sparse", "text", "vertex", "code", "random" };
    bool first = true;
    int idx = 0, total = static_cast<int>(sizeof(kinds) / sizeof(kinds[0]) * AllCodecs().size());
    std::vector<std::string> hud_lines;
    for (const char* kind : kinds) {
        FillBenchDataset(kind, src);
        for (const Codec& c : AllCodecs()) {
            CodecResult r = RunCodec(cx, c, src, chunk);
            ++idx;
            if (!first) os << ",";
            first = false;
            os << "{\"data\":\"" << kind << "\",\"codec\":\"" << c.name << "\",\"ratio\":" << r.ratio
               << ",\"comp_mbs\":" << r.comp_mbs << ",\"decomp_mbs\":" << r.decomp_mbs
               << ",\"raw_chunks\":" << r.raw_chunks << ",\"verify\":" << (r.verify ? "true" : "false") << "}";
            if (std::string(kind) == "mixed")
                hud_lines.push_back(Fmt("%-16s x%5.2f  C %6.0f  D %6.0f MB/s", c.name.c_str(), r.ratio, r.comp_mbs, r.decomp_mbs));
            HudSet(Fmt("Codec bench (%s data)", kind), hud_lines,
                   { { "Progress", static_cast<double>(idx) / total, Fmt("%d / %d", idx, total) } });
        }
    }
    os << "]";

    // Multi-thread decompression scaling on mixed data (each thread decodes its own stream).
    FillBenchDataset("mixed", src);
    const char* mt_names[] = { "lz4", "zstd1", "zstd3" };
    os << ",\"mt_decompress\":[";
    bool f2 = true;
    for (const char* nm : mt_names) {
        const Codec* c = nullptr;
        for (auto& k : AllCodecs()) if (k.name == nm) c = &k;
        std::vector<uint8_t> comp;
        std::vector<std::pair<size_t, size_t>> idxs;  // offset, size (0 = raw)
        std::vector<uint8_t> tmp(chunk * 2);
        for (size_t off = 0; off + chunk <= src.size(); off += chunk) {
            size_t n = cx.Compress(*c, &src[off], chunk, tmp.data(), tmp.size());
            idxs.push_back({ comp.size(), n });
            comp.insert(comp.end(), tmp.begin(), tmp.begin() + n);
        }
        for (int t : { 1, 2, 4, ncpu }) {
            std::atomic<uint64_t> bytes{ 0 };
            std::atomic<bool> stop{ false };
            std::vector<std::thread> th;
            for (int i = 0; i < t; ++i)
                th.emplace_back([&, i] {
                    CodecCtx lc;
                    std::vector<uint8_t> out(chunk);
                    size_t k = i;
                    while (!stop.load(std::memory_order_relaxed)) {
                        auto& e = idxs[k % idxs.size()];
                        if (e.second) lc.Decompress(*c, &comp[e.first], e.second, out.data(), chunk);
                        bytes.fetch_add(chunk, std::memory_order_relaxed);
                        k += t;
                    }
                });
            double t0 = QpcNowUs();
            Sleep(1000);
            stop = true;
            for (auto& x : th) x.join();
            double gbs = bytes.load() / ((QpcNowUs() - t0) / 1e6) / 1e9;
            os << (f2 ? "" : ",") << "{\"codec\":\"" << nm << "\",\"threads\":" << t << ",\"gbs\":" << gbs << "}";
            f2 = false;
            hud_lines.push_back(Fmt("MT %-6s %d thr: %.2f GB/s", nm, t, gbs));
            HudSet("Codec MT decompress", hud_lines, {});
        }
    }
    os << "]}";
    return os.str();
}

// =============================================================== test=zram
// Single-writer VEH pager. Every structure is preallocated; the handler never allocates.
struct Pager {
    uint8_t* base = nullptr;
    size_t nchunks = 0;
    uint8_t* state = nullptr;        // 0 never touched, 1 resident, 2 pool, 3 cold, 4 evicted-zero
    uint32_t* ring = nullptr;        // FIFO of resident chunks
    size_t hot_cap = 0, hot_count = 0, ring_head = 0;
    uint8_t* pool = nullptr;         // 4 KB granules holding LZ4 data
    uint32_t* free_gran = nullptr;
    size_t free_top = 0, granules = 0;
    uint32_t* chunk_gran = nullptr;  // nchunks * 16
    uint16_t* comp_len = nullptr;    // 0 = stored raw
    uint8_t* n_gran = nullptr;
    uint8_t* scratch = nullptr;      // 2 x 64 KB
    HANDLE cold = INVALID_HANDLE_VALUE;
    SRWLOCK lock = SRWLOCK_INIT;
    // stats
    uint64_t faults = 0, f_zero = 0, f_pool = 0, f_cold = 0, ev_zero = 0, ev_pool = 0, ev_cold = 0;
    uint64_t comp_bytes = 0, pool_raw_bytes = 0, cold_bytes = 0, errors = 0;
    uint64_t hist[3][24] = {};       // per source, log2(us) buckets
    double lat_sum[3] = {};
};
Pager* g_pager = nullptr;

void PagerHist(int src, double us) {
    int b = 0;
    double v = us;
    while (v >= 1.0 && b < 23) { v /= 2; ++b; }
    g_pager->hist[src][b]++;
    g_pager->lat_sum[src] += us;
}

bool AllZero(const uint8_t* p) {
    const uint64_t* q = reinterpret_cast<const uint64_t*>(p);
    for (size_t i = 0; i < kChunk / 8; ++i) if (q[i]) return false;
    return true;
}

void PagerEvict(Pager& P, uint32_t v) {
    uint8_t* p = P.base + static_cast<size_t>(v) * kChunk;
    if (AllZero(p)) {
        P.state[v] = 4; ++P.ev_zero;
    } else {
        int n = LZ4_compress_default(reinterpret_cast<const char*>(p), reinterpret_cast<char*>(P.scratch), kChunk, kChunk);
        bool raw = n <= 0 || n > static_cast<int>(kChunk - 4096);
        size_t len = raw ? kChunk : static_cast<size_t>(n);
        const uint8_t* srcp = raw ? p : P.scratch;
        size_t ng = (len + 4095) / 4096;
        if (P.free_top >= ng) {
            for (size_t g = 0; g < ng; ++g) {
                uint32_t gi = P.free_gran[--P.free_top];
                P.chunk_gran[static_cast<size_t>(v) * 16 + g] = gi;
                memcpy(P.pool + static_cast<size_t>(gi) * 4096, srcp + g * 4096, (std::min)(size_t(4096), len - g * 4096));
            }
            P.n_gran[v] = static_cast<uint8_t>(ng);
            P.comp_len[v] = raw ? 0 : static_cast<uint16_t>(len);
            P.comp_bytes += ng * 4096;
            P.pool_raw_bytes += kChunk;
            P.state[v] = 2; ++P.ev_pool;
        } else {
            OVERLAPPED ov{};
            uint64_t off = static_cast<uint64_t>(v) * kChunk;
            ov.Offset = static_cast<DWORD>(off); ov.OffsetHigh = static_cast<DWORD>(off >> 32);
            DWORD w = 0;
            if (!WriteFile(P.cold, p, kChunk, &w, &ov) || w != kChunk) ++P.errors;
            P.cold_bytes += kChunk;
            P.state[v] = 3; ++P.ev_cold;
        }
    }
    VirtualFree(p, kChunk, MEM_DECOMMIT);
}

LONG CALLBACK PagerVeh(EXCEPTION_POINTERS* ep) {
    Pager* P = g_pager;
    if (!P || ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t a = static_cast<uintptr_t>(ep->ExceptionRecord->ExceptionInformation[1]);
    uintptr_t b = reinterpret_cast<uintptr_t>(P->base);
    if (a < b || a >= b + P->nchunks * kChunk) return EXCEPTION_CONTINUE_SEARCH;
    AcquireSRWLockExclusive(&P->lock);
    uint32_t idx = static_cast<uint32_t>((a - b) / kChunk);
    if (P->state[idx] == 1) { ReleaseSRWLockExclusive(&P->lock); return EXCEPTION_CONTINUE_EXECUTION; }
    double t0 = QpcNowUs();
    if (P->hot_count == P->hot_cap) {
        uint32_t victim = P->ring[P->ring_head];
        PagerEvict(*P, victim);
        P->ring[P->ring_head] = idx;
        P->ring_head = (P->ring_head + 1) % P->hot_cap;
    } else {
        P->ring[P->hot_count++] = idx;
    }
    uint8_t* p = P->base + static_cast<size_t>(idx) * kChunk;
    if (!VirtualAllocFromApp(p, kChunk, MEM_COMMIT, PAGE_READWRITE)) {
        ++P->errors;
        ReleaseSRWLockExclusive(&P->lock);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    int src = 0;
    uint8_t st = P->state[idx];
    if (st == 2) {
        src = 1;
        size_t ng = P->n_gran[idx];
        uint8_t* gather = P->comp_len[idx] ? P->scratch + kChunk : p;
        for (size_t g = 0; g < ng; ++g) {
            uint32_t gi = P->chunk_gran[static_cast<size_t>(idx) * 16 + g];
            memcpy(gather + g * 4096, P->pool + static_cast<size_t>(gi) * 4096, 4096);
            P->free_gran[P->free_top++] = gi;
        }
        if (P->comp_len[idx] &&
            LZ4_decompress_safe(reinterpret_cast<const char*>(gather), reinterpret_cast<char*>(p), P->comp_len[idx], kChunk) != static_cast<int>(kChunk))
            ++P->errors;
        P->comp_bytes -= ng * 4096;
        P->pool_raw_bytes -= kChunk;
        ++P->f_pool;
    } else if (st == 3) {
        src = 2;
        OVERLAPPED ov{};
        uint64_t off = static_cast<uint64_t>(idx) * kChunk;
        ov.Offset = static_cast<DWORD>(off); ov.OffsetHigh = static_cast<DWORD>(off >> 32);
        DWORD r = 0;
        if (!ReadFile(P->cold, p, kChunk, &r, &ov) || r != kChunk) ++P->errors;
        P->cold_bytes -= kChunk;
        ++P->f_cold;
    } else {
        ++P->f_zero;
    }
    P->state[idx] = 1;
    ++P->faults;
    PagerHist(src, QpcNowUs() - t0);
    ReleaseSRWLockExclusive(&P->lock);
    return EXCEPTION_CONTINUE_EXECUTION;
}

double HistPct(const uint64_t* h, double pct) {
    uint64_t tot = 0;
    for (int i = 0; i < 24; ++i) tot += h[i];
    if (!tot) return 0;
    uint64_t need = static_cast<uint64_t>(std::ceil(tot * pct)), acc = 0;
    for (int i = 0; i < 24; ++i) { acc += h[i]; if (acc >= need) return std::ldexp(1.0, i); }
    return std::ldexp(1.0, 23);
}

struct ZramWork {
    uint8_t* base; size_t nchunks; const uint8_t* tmpl; size_t tmpl_chunks;
    uint64_t ops; size_t window_chunks; uint64_t* verify_bad; uint64_t* done; uint8_t* initialized;
    std::atomic<bool>* phase_flag;
};

void ZramFill(void* c) {
    auto* w = static_cast<ZramWork*>(c);
    for (size_t i = 0; i < w->nchunks; ++i) {
        uint8_t* p = w->base + i * kChunk;
        memcpy(p, w->tmpl + (i % w->tmpl_chunks) * kChunk, kChunk);
        reinterpret_cast<uint64_t*>(p)[0] = i ^ 0xA5A5A5A5ull;
        w->initialized[i] = 1;
        *w->done = i + 1;
    }
}

void ZramAccess(void* c) {
    auto* w = static_cast<ZramWork*>(c);
    uint64_t s = 0x1234567ull;
    size_t win_start = 0;
    for (uint64_t k = 0; k < w->ops; ++k) {
        uint64_t r = XorShift(s);
        size_t i;
        if ((r & 0xFF) < 230) {  // ~90 % inside a slowly drifting working window
            i = (win_start + (r >> 8) % w->window_chunks) % w->nchunks;
        } else {
            i = (r >> 8) % w->nchunks;
        }
        if ((k & 1023) == 0) win_start = (win_start + 1) % w->nchunks;
        uint64_t* q = reinterpret_cast<uint64_t*>(w->base + i * kChunk);
        if (q[0] != (i ^ 0xA5A5A5A5ull)) ++*w->verify_bad;
        q[1 + ((r >> 32) % (kChunk / 8 - 1))] += r;  // dirty the chunk
        *w->done = k + 1;
    }
}

std::string TestZram(const std::string& body) {
    int64_t virtual_mb = (std::max<int64_t>)(256, JsonGetInt(body, "virtual_mb", 12288));
    int64_t hot_mb = (std::max<int64_t>)(64, JsonGetInt(body, "hot_mb", 2048));
    int64_t pool_mb = (std::max<int64_t>)(16, JsonGetInt(body, "pool_mb", 1536));
    int64_t ops = (std::max<int64_t>)(1000, JsonGetInt(body, "ops", 2000000));
    int64_t window_mb = (std::max<int64_t>)(64, JsonGetInt(body, "window_mb", 1536));
    std::string data = JsonGetString(body, "data", "mixed");
    std::ostringstream os;
    os << "{\"ok\":true,\"test\":\"zram\",\"virtual_mb\":" << virtual_mb << ",\"hot_mb\":" << hot_mb
       << ",\"pool_mb\":" << pool_mb << ",\"window_mb\":" << window_mb << ",\"data\":\"" << JsonEscape(data) << "\"";

    using FnAddVeh = PVOID(WINAPI*)(ULONG, PVECTORED_EXCEPTION_HANDLER);
    using FnRemVeh = ULONG(WINAPI*)(PVOID);
    auto add_veh = reinterpret_cast<FnAddVeh>(KbProc("AddVectoredExceptionHandler"));
    auto rem_veh = reinterpret_cast<FnRemVeh>(KbProc("RemoveVectoredExceptionHandler"));
    if (!add_veh || !rem_veh) { os << ",\"error\":\"veh_unavailable\"}"; return os.str(); }

    Pager P;
    P.nchunks = static_cast<size_t>(virtual_mb) * kMB / kChunk;
    P.hot_cap = static_cast<size_t>(hot_mb) * kMB / kChunk;
    P.granules = static_cast<size_t>(pool_mb) * kMB / 4096;
    std::vector<uint8_t> state(P.nchunks, 0), ngran(P.nchunks, 0), initialized(P.nchunks, 0);
    std::vector<uint32_t> ring(P.hot_cap), freeg(P.granules), cg(P.nchunks * 16);
    std::vector<uint16_t> clen(P.nchunks, 0);
    for (size_t g = 0; g < P.granules; ++g) freeg[g] = static_cast<uint32_t>(P.granules - 1 - g);
    P.state = state.data(); P.n_gran = ngran.data(); P.ring = ring.data(); P.free_gran = freeg.data();
    P.free_top = P.granules; P.chunk_gran = cg.data(); P.comp_len = clen.data();
    P.base = static_cast<uint8_t*>(VirtualAllocFromApp(nullptr, P.nchunks * kChunk, MEM_RESERVE, PAGE_READWRITE));
    P.pool = static_cast<uint8_t*>(VirtualAllocFromApp(nullptr, P.granules * 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    P.scratch = static_cast<uint8_t*>(VirtualAllocFromApp(nullptr, 2 * kChunk, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    std::wstring cold_path = Utf8ToWide(UwpGetPaths().temp_folder + "\\zram_cold.bin");
    CREATEFILE2_EXTENDED_PARAMETERS ep{};
    ep.dwSize = sizeof(ep);
    ep.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
    ep.dwFileFlags = FILE_FLAG_NO_BUFFERING | FILE_FLAG_DELETE_ON_CLOSE;
    P.cold = CreateFile2FromAppW(cold_path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, CREATE_ALWAYS, &ep);
    if (!P.base || !P.pool || !P.scratch || P.cold == INVALID_HANDLE_VALUE) {
        os << ",\"error\":\"setup\",\"err\":" << GetLastError() << "}";
        if (P.base) VirtualFree(P.base, 0, MEM_RELEASE);
        if (P.pool) VirtualFree(P.pool, 0, MEM_RELEASE);
        if (P.scratch) VirtualFree(P.scratch, 0, MEM_RELEASE);
        if (P.cold != INVALID_HANDLE_VALUE) CloseHandle(P.cold);
        return os.str();
    }
    LARGE_INTEGER li; li.QuadPart = static_cast<LONGLONG>(P.nchunks * kChunk);
    SetFilePointerEx(P.cold, li, nullptr, FILE_BEGIN);
    SetEndOfFile(P.cold);

    std::vector<uint8_t> tmpl(64 * kMB);
    FillBenchDataset(data, tmpl);
    double setup_usage = UsageMb();

    g_pager = &P;
    PVOID veh = add_veh(1, PagerVeh);

    uint64_t verify_bad = 0, done = 0;
    std::atomic<bool> running{ true };
    ZramWork w{ P.base, P.nchunks, tmpl.data(), tmpl.size() / kChunk, static_cast<uint64_t>(ops),
                (std::min)(P.nchunks, static_cast<size_t>(window_mb) * kMB / kChunk), &verify_bad, &done,
                initialized.data(), &running };
    double peak_usage = setup_usage;
    std::string phase_name;
    uint64_t phase_total = 0;
    std::thread hud([&] {
        while (running.load()) {
            double u = UsageMb();
            peak_usage = (std::max)(peak_usage, u);
            double pool_ratio = P.comp_bytes ? static_cast<double>(P.pool_raw_bytes) / P.comp_bytes : 0;
            auto bars = MemBars();
            bars.push_back({ "Phase", phase_total ? static_cast<double>(done) / phase_total : 0,
                             Fmt("%s %llu / %llu", phase_name.c_str(), static_cast<unsigned long long>(done), static_cast<unsigned long long>(phase_total)) });
            bars.push_back({ "Hot RAM", static_cast<double>(P.hot_count) / P.hot_cap, Fmt("%zu MB", P.hot_count * kChunk / kMB) });
            bars.push_back({ "LZ4 pool", 1.0 - static_cast<double>(P.free_top) / P.granules,
                             Fmt("%llu MB -> holds %llu MB (x%.2f)", static_cast<unsigned long long>(P.comp_bytes / kMB), static_cast<unsigned long long>(P.pool_raw_bytes / kMB), pool_ratio) });
            bars.push_back({ "Cold NVMe", static_cast<double>(P.cold_bytes) / (P.nchunks * kChunk), Fmt("%llu MB", static_cast<unsigned long long>(P.cold_bytes / kMB)) });
            HudSet(Fmt("ZRAM pager: %lld MB guest over 5 GB VM", static_cast<long long>(virtual_mb)),
                   { Fmt("faults %llu  (zero %llu  pool %llu  cold %llu)", static_cast<unsigned long long>(P.faults),
                         static_cast<unsigned long long>(P.f_zero), static_cast<unsigned long long>(P.f_pool), static_cast<unsigned long long>(P.f_cold)),
                     Fmt("avg fault us: zero %.1f  pool %.1f  cold %.1f",
                         P.f_zero ? P.lat_sum[0] / P.f_zero : 0, P.f_pool ? P.lat_sum[1] / P.f_pool : 0, P.f_cold ? P.lat_sum[2] / P.f_cold : 0),
                     Fmt("verify errors %llu  io errors %llu", static_cast<unsigned long long>(verify_bad), static_cast<unsigned long long>(P.errors)) },
                   bars);
            Sleep(250);
        }
    });

    auto snapshot = [&](const char* name, double ms, uint64_t count) {
        os << ",\"" << name << "\":{\"ms\":" << ms << ",\"items\":" << count
           << ",\"mbs\":" << (ms > 0 ? count * (std::string(name) == "fill" ? kChunk : 64) / kMB / (ms / 1000) : 0)
           << ",\"faults\":" << P.faults << ",\"f_zero\":" << P.f_zero << ",\"f_pool\":" << P.f_pool << ",\"f_cold\":" << P.f_cold
           << ",\"ev_zero\":" << P.ev_zero << ",\"ev_pool\":" << P.ev_pool << ",\"ev_cold\":" << P.ev_cold
           << ",\"lat_us\":{";
        const char* srcn[] = { "zero", "pool", "cold" };
        for (int s = 0; s < 3; ++s) {
            uint64_t n = s == 0 ? P.f_zero : s == 1 ? P.f_pool : P.f_cold;
            os << (s ? "," : "") << "\"" << srcn[s] << "\":{\"avg\":" << (n ? P.lat_sum[s] / n : 0)
               << ",\"p50_le\":" << HistPct(P.hist[s], 0.5) << ",\"p99_le\":" << HistPct(P.hist[s], 0.99) << "}";
        }
        os << "},\"pool_used_mb\":" << P.comp_bytes / kMB << ",\"pool_holds_mb\":" << P.pool_raw_bytes / kMB
           << ",\"pool_ratio\":" << (P.comp_bytes ? static_cast<double>(P.pool_raw_bytes) / P.comp_bytes : 0)
           << ",\"cold_mb\":" << P.cold_bytes / kMB << ",\"io_errors\":" << P.errors
           << ",\"app_usage_mb\":" << UsageMb() << "}";
        for (auto& h : P.hist) memset(h, 0, sizeof(h));
        memset(P.lat_sum, 0, sizeof(P.lat_sum));
        P.faults = P.f_zero = P.f_pool = P.f_cold = P.ev_zero = P.ev_pool = P.ev_cold = 0;
    };

    uint32_t exc = 0;
    phase_name = "fill"; phase_total = P.nchunks; done = 0;
    double t0 = QpcNowUs();
    bool fill_ok = RunSehed(ZramFill, &w, &exc);
    snapshot("fill", (QpcNowUs() - t0) / 1000, done);
    os << ",\"fill_ok\":" << (fill_ok ? "true" : "false") << ",\"fill_exc\":\"" << HexU32(exc) << "\"";

    phase_name = "access"; phase_total = static_cast<uint64_t>(ops); done = 0;
    t0 = QpcNowUs();
    bool acc_ok = fill_ok && RunSehed(ZramAccess, &w, &exc);
    double acc_ms = (QpcNowUs() - t0) / 1000;
    uint64_t acc_done = done;
    snapshot("access", acc_ms, acc_done);
    os << ",\"access_ok\":" << (acc_ok ? "true" : "false") << ",\"access_exc\":\"" << HexU32(exc) << "\""
       << ",\"access_ns_per_op\":" << (acc_done ? acc_ms * 1e6 / acc_done : 0);

    // Final sweep: every chunk of guest data must still carry its own header.
    phase_name = "verify"; phase_total = P.nchunks; done = 0;
    struct V { Pager* P; uint64_t bad; uint64_t* done; } vc{ &P, 0, &done };
    t0 = QpcNowUs();
    bool ver_ok = acc_ok && RunSehed([](void* c) {
        auto* v = static_cast<V*>(c);
        for (size_t i = 0; i < v->P->nchunks; ++i) {
            if (reinterpret_cast<uint64_t*>(v->P->base + i * kChunk)[0] != (i ^ 0xA5A5A5A5ull)) ++v->bad;
            *v->done = i + 1;
        }
    }, &vc, &exc);
    snapshot("verify", (QpcNowUs() - t0) / 1000, done);

    running = false;
    hud.join();
    rem_veh(veh);
    g_pager = nullptr;
    os << ",\"verify_ok\":" << (ver_ok ? "true" : "false") << ",\"access_verify_bad\":" << verify_bad
       << ",\"final_verify_bad\":" << vc.bad << ",\"setup_usage_mb\":" << setup_usage << ",\"peak_usage_mb\":" << peak_usage
       << ",\"effective_x\":" << static_cast<double>(virtual_mb) / (std::max)(1.0, peak_usage) << "}";
    HudSet("ZRAM pager DONE",
           { Fmt("%lld MB guest data in %.0f MB app RAM (x%.2f)", static_cast<long long>(virtual_mb), peak_usage, virtual_mb / (std::max)(1.0, peak_usage)),
             Fmt("verify bad: access %llu  final %llu", static_cast<unsigned long long>(verify_bad), static_cast<unsigned long long>(vc.bad)) },
           MemBars());

    VirtualFree(P.base, 0, MEM_RELEASE);
    VirtualFree(P.pool, 0, MEM_RELEASE);
    VirtualFree(P.scratch, 0, MEM_RELEASE);
    CloseHandle(P.cold);
    return os.str();
}

// =============================================================== test=zram2
// Production-shaped pager:
//  - ONE pagefile section backs all hot slots (Xbox caps the number of sections at
//    ~16-17k, so one-section-per-chunk fails near 1 GB). A permanent RW "staging" view
//    is used to fill/drain slots; guest chunks get per-slot views mapped into
//    placeholders, so data appears atomically;
//  - eviction unmaps the guest view FIRST, then compresses from staging: guest
//    threads can never observe or write a chunk that is being evicted;
//  - background evictor thread(s) keep a free reserve (CLOCK second-chance);
//  - restored chunks are mapped read-only; the first write fault remaps them RW and
//    marks them dirty (VirtualProtect RO->RW on a RO-mapped view is refused on Xbox),
//    so clean evictions cost no I/O;
//  - faults from multiple guest threads load in parallel (state 6 = loading).
constexpr uint32_t kNone = 0xFFFFFFFFu;

struct Pager2 {
    uint8_t* base = nullptr;
    size_t n = 0, H = 0, target = 0, resident = 0, hand = 0;
    std::vector<uint8_t> state, dirty, ref, ngran;  // state: 0 new,1 resident,2 pool,3 cold,4 zero,5 evicting,6 loading
    // Hot slots are split across several <=1 GB committed sections (a single committed
    // pagefile section above ~1 GB fails on Xbox with 8 / 1455).
    static constexpr size_t kSlotsPerSec = 16384;
    std::vector<HANDLE> hot_secs;
    std::vector<uint8_t*> stages;
    HANDLE SecOf(size_t s) const { return hot_secs[s / kSlotsPerSec]; }
    ULONG64 OffOf(size_t s) const { return static_cast<ULONG64>(s % kSlotsPerSec) * kChunk; }
    uint8_t* StageOf(size_t s) const { return stages[s / kSlotsPerSec] + (s % kSlotsPerSec) * kChunk; }
    std::vector<uint32_t> slots, free_slots, slot_of, cold_slot, cold_free, free_gran, chunk_gran;
    std::vector<uint16_t> comp_len;
    size_t free_slot_top = 0, cold_top = 0, free_top = 0, granules = 0;
    uint8_t* pool = nullptr;
    HANDLE cold = INVALID_HANDLE_VALUE, wake = nullptr;
    SRWLOCK lock = SRWLOCK_INIT;
    std::atomic<bool> run{ true };
    using FnUnmap2 = BOOL(WINAPI*)(HANDLE, PVOID, ULONG);
    FnUnmap2 unmap2 = nullptr;
    // stats (under lock)
    uint64_t f[3] = {}, hist[3][24] = {}, wfaults = 0, stalls = 0, waits = 0, errors = 0, protect_fail = 0;
    double lat[3] = {}, wlat = 0;
    uint64_t ev_clean = 0, ev_pool = 0, ev_cold = 0, ev_zero = 0, comp_bytes = 0, pool_raw = 0, cold_live = 0;
    void ResetStats() {
        memset(f, 0, sizeof(f)); memset(hist, 0, sizeof(hist)); memset(lat, 0, sizeof(lat));
        wfaults = stalls = waits = ev_clean = ev_pool = ev_cold = ev_zero = 0; wlat = 0;
    }
};
Pager2* g_p2 = nullptr;

void P2FreeGran(Pager2& P, uint32_t idx) {
    for (size_t g = 0; g < P.ngran[idx]; ++g) P.free_gran[P.free_top++] = P.chunk_gran[static_cast<size_t>(idx) * 16 + g];
    if (P.ngran[idx]) { P.comp_bytes -= P.ngran[idx] * 4096ull; P.pool_raw -= kChunk; }
    P.ngran[idx] = 0;
}
void P2FreeCold(Pager2& P, uint32_t idx) {
    if (P.cold_slot[idx] != kNone) { P.cold_free[P.cold_top++] = P.cold_slot[idx]; P.cold_slot[idx] = kNone; P.cold_live -= kChunk; }
}

LONG CALLBACK P2Veh(EXCEPTION_POINTERS* ep) {
    Pager2* P = g_p2;
    if (!P || ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t a = static_cast<uintptr_t>(ep->ExceptionRecord->ExceptionInformation[1]);
    uintptr_t b = reinterpret_cast<uintptr_t>(P->base);
    if (a < b || a >= b + P->n * kChunk) return EXCEPTION_CONTINUE_SEARCH;
    bool write = ep->ExceptionRecord->ExceptionInformation[0] == 1;
    uint32_t idx = static_cast<uint32_t>((a - b) / kChunk);
    uint8_t* p = P->base + static_cast<size_t>(idx) * kChunk;
    double t0 = QpcNowUs();
    uint8_t src;
    uint32_t cslot, slot = 0, gran[16];
    size_t ng;
    uint16_t clen;
    for (;;) {
        AcquireSRWLockExclusive(&P->lock);
        uint8_t st = P->state[idx];
        if (st == 1) {
            if (write) {
                // Upgrade RO -> RW. A view mapped PAGE_READONLY may refuse VirtualProtect,
                // so fall back to remapping the same section RW. Never loop on failure.
                ULONG old = 0;
                bool ok = VirtualProtectFromApp(p, kChunk, PAGE_READWRITE, &old) != FALSE;
                if (!ok) {
                    ++P->protect_fail;
                    ok = P->unmap2(GetCurrentProcess(), p, MEM_PRESERVE_PLACEHOLDER) &&
                         MapViewOfFile3FromApp(P->SecOf(P->slot_of[idx]), nullptr, p, P->OffOf(P->slot_of[idx]), kChunk,
                                               MEM_REPLACE_PLACEHOLDER, PAGE_READWRITE, nullptr, 0) != nullptr;
                }
                if (!ok) { ++P->errors; ReleaseSRWLockExclusive(&P->lock); return EXCEPTION_CONTINUE_SEARCH; }
                if (!P->dirty[idx]) {
                    P->dirty[idx] = 1;
                    P2FreeGran(*P, idx);
                    ++P->wfaults;
                    P->wlat += QpcNowUs() - t0;
                }
            }
            P->ref[idx] = 1;
            ReleaseSRWLockExclusive(&P->lock);
            return EXCEPTION_CONTINUE_EXECUTION;
        }
        if (st == 5 || st == 6) { ++P->waits; ReleaseSRWLockExclusive(&P->lock); SwitchToThread(); continue; }
        if (P->resident >= P->H) { ++P->stalls; ReleaseSRWLockExclusive(&P->lock); SetEvent(P->wake); SwitchToThread(); continue; }
        uint32_t s = P->free_slots[--P->free_slot_top];
        P->slots[s] = idx;
        P->slot_of[idx] = s;
        if (++P->resident > P->target) SetEvent(P->wake);
        P->state[idx] = 6;
        src = st;
        slot = s;
        cslot = P->cold_slot[idx];
        ng = P->ngran[idx];
        clen = P->comp_len[idx];
        for (size_t g = 0; g < ng; ++g) gran[g] = P->chunk_gran[static_cast<size_t>(idx) * 16 + g];
        ReleaseSRWLockExclusive(&P->lock);
        break;
    }

    // Load outside the lock into the staging alias of our slot (chunk is owned: state 6).
    bool fresh = (src == 0 || src == 4);
    bool err = false;
    uint8_t* stg = P->StageOf(slot);
    if (fresh) {
        memset(stg, 0, kChunk);
    } else if (src == 2) {
        alignas(64) uint8_t gather[kChunk];
        uint8_t* dst = clen ? gather : stg;
        for (size_t g = 0; g < ng; ++g) memcpy(dst + g * 4096, P->pool + static_cast<size_t>(gran[g]) * 4096, 4096);
        if (clen && LZ4_decompress_safe(reinterpret_cast<const char*>(gather), reinterpret_cast<char*>(stg), clen, kChunk) != static_cast<int>(kChunk)) err = true;
    } else {
        OVERLAPPED ov{};
        uint64_t off = static_cast<uint64_t>(cslot) * kChunk;
        ov.Offset = static_cast<DWORD>(off); ov.OffsetHigh = static_cast<DWORD>(off >> 32);
        DWORD r = 0;
        if (!ReadFile(P->cold, stg, kChunk, &r, &ov) || r != kChunk) err = true;
    }
    if (!err && !MapViewOfFile3FromApp(P->SecOf(slot), nullptr, p, P->OffOf(slot), kChunk, MEM_REPLACE_PLACEHOLDER,
                                       fresh ? PAGE_READWRITE : PAGE_READONLY, nullptr, 0))
        err = true;
    int k = src == 2 ? 1 : src == 3 ? 2 : 0;
    double us = QpcNowUs() - t0;
    AcquireSRWLockExclusive(&P->lock);
    if (err) {
        ++P->errors;
        ReleaseSRWLockExclusive(&P->lock);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    P->state[idx] = 1;
    P->dirty[idx] = fresh ? 1 : 0;
    P->ref[idx] = 1;
    ++P->f[k];
    P->lat[k] += us;
    int bkt = 0;
    for (double x = us; x >= 1.0 && bkt < 23; x /= 2) ++bkt;
    P->hist[k][bkt]++;
    ReleaseSRWLockExclusive(&P->lock);
    return EXCEPTION_CONTINUE_EXECUTION;
}

bool P2EvictOne(Pager2& P, uint8_t* scratch) {
    AcquireSRWLockExclusive(&P.lock);
    if (P.resident <= P.target) { ReleaseSRWLockExclusive(&P.lock); return false; }
    uint32_t idx = kNone, s = 0;
    for (size_t tries = 0; tries < 2 * P.H + 1; ++tries) {
        s = static_cast<uint32_t>(P.hand);
        P.hand = (P.hand + 1) % P.H;
        uint32_t c = P.slots[s];
        if (c == kNone || P.state[c] != 1) continue;
        if (P.ref[c]) { P.ref[c] = 0; continue; }
        idx = c;
        break;
    }
    if (idx == kNone) { ReleaseSRWLockExclusive(&P.lock); return false; }
    uint8_t* p = P.base + static_cast<size_t>(idx) * kChunk;
    // Unmap the guest view first: any guest access now faults and waits on state 5.
    bool err = !P.unmap2(GetCurrentProcess(), p, MEM_PRESERVE_PLACEHOLDER);
    P.state[idx] = 5;
    bool d = P.dirty[idx] != 0;
    ReleaseSRWLockExclusive(&P.lock);
    const uint8_t* stg = P.StageOf(s);

    uint8_t kind;
    int n = 0;
    bool zero = false;
    if (d) {
        zero = AllZero(stg);
        if (!zero) n = LZ4_compress_default(reinterpret_cast<const char*>(stg), reinterpret_cast<char*>(scratch), kChunk, kChunk);
    }
    bool write_cold = false;
    uint32_t cslot = kNone;
    AcquireSRWLockExclusive(&P.lock);
    if (!d) {
        kind = P.ngran[idx] ? 2 : 3;
        ++P.ev_clean;
    } else if (zero) {
        P2FreeCold(P, idx);
        kind = 4;
        ++P.ev_zero;
    } else {
        bool raw = n <= 0 || n > static_cast<int>(kChunk - 4096);
        size_t len = raw ? kChunk : static_cast<size_t>(n);
        size_t ng = (len + 4095) / 4096;
        const uint8_t* srcp = raw ? stg : scratch;
        if (P.free_top >= ng) {
            for (size_t g = 0; g < ng; ++g) {
                uint32_t gi = P.free_gran[--P.free_top];
                P.chunk_gran[static_cast<size_t>(idx) * 16 + g] = gi;
                memcpy(P.pool + static_cast<size_t>(gi) * 4096, srcp + g * 4096, (std::min)(size_t(4096), len - g * 4096));
            }
            P.ngran[idx] = static_cast<uint8_t>(ng);
            P.comp_len[idx] = raw ? 0 : static_cast<uint16_t>(len);
            P.comp_bytes += ng * 4096ull;
            P.pool_raw += kChunk;
            P2FreeCold(P, idx);
            kind = 2;
            ++P.ev_pool;
        } else {
            if (P.cold_slot[idx] == kNone) { P.cold_slot[idx] = P.cold_free[--P.cold_top]; P.cold_live += kChunk; }
            cslot = P.cold_slot[idx];
            write_cold = true;
            kind = 3;
            ++P.ev_cold;
        }
    }
    ReleaseSRWLockExclusive(&P.lock);

    if (write_cold) {
        OVERLAPPED ov{};
        uint64_t off = static_cast<uint64_t>(cslot) * kChunk;
        ov.Offset = static_cast<DWORD>(off); ov.OffsetHigh = static_cast<DWORD>(off >> 32);
        DWORD w = 0;
        if (!WriteFile(P.cold, stg, kChunk, &w, &ov) || w != kChunk) err = true;
    }

    AcquireSRWLockExclusive(&P.lock);
    P.state[idx] = kind;
    P.dirty[idx] = 0;
    P.slots[s] = kNone;
    P.free_slots[P.free_slot_top++] = s;
    --P.resident;
    if (err) ++P.errors;
    ReleaseSRWLockExclusive(&P.lock);
    return true;
}

struct Z2Work {
    Pager2* P; const uint8_t* tmpl; size_t tmpl_chunks; LONG64* expected;
    uint64_t ops; size_t window; int tid, nthreads;
    std::atomic<uint64_t>* done; std::atomic<uint64_t>* bad;
};

void Z2Fill(void* c) {
    auto* w = static_cast<Z2Work*>(c);
    for (size_t i = w->tid; i < w->P->n; i += w->nthreads) {
        uint8_t* p = w->P->base + i * kChunk;
        memcpy(p, w->tmpl + (i % w->tmpl_chunks) * kChunk, kChunk);
        reinterpret_cast<uint64_t*>(p)[0] = i ^ 0xA5A5A5A5ull;
        reinterpret_cast<uint64_t*>(p)[1] = 0;
        w->done->fetch_add(1, std::memory_order_relaxed);
    }
}

void Z2Access(void* c) {
    auto* w = static_cast<Z2Work*>(c);
    uint64_t s = 0x1234567ull + w->tid * 977;
    size_t n = w->P->n, win = 0;
    uint64_t bad = 0;
    for (uint64_t k = 0; k < w->ops; ++k) {
        uint64_t r = XorShift(s);
        size_t i = ((r & 0xFF) < 230) ? (win + (r >> 8) % w->window) % n : (r >> 8) % n;
        if ((k & 1023) == 0) win = (win + w->nthreads) % n;
        uint64_t* q = reinterpret_cast<uint64_t*>(w->P->base + i * kChunk);
        if (q[0] != (i ^ 0xA5A5A5A5ull)) ++bad;
        if ((r >> 60) & 1) {  // ~50 % writes: shared atomic counter detects lost updates
            InterlockedIncrement64(reinterpret_cast<LONG64*>(&q[1]));
            InterlockedIncrement64(&w->expected[i]);
        } else {
            bad += (q[2 + ((r >> 32) % (kChunk / 8 - 2))] == 0xDEADBEEFDEADBEEFull);  // read-only touch
        }
        w->done->fetch_add(1, std::memory_order_relaxed);
    }
    w->bad->fetch_add(bad);
}

std::string TestZram2(const std::string& body) {
    int64_t virtual_mb = (std::max<int64_t>)(256, JsonGetInt(body, "virtual_mb", 12288));
    int64_t hot_mb = (std::max<int64_t>)(64, JsonGetInt(body, "hot_mb", 2048));
    int64_t pool_mb = (std::max<int64_t>)(16, JsonGetInt(body, "pool_mb", 1536));
    int64_t reserve_mb = (std::max<int64_t>)(4, JsonGetInt(body, "reserve_mb", 128));
    int64_t ops = (std::max<int64_t>)(1000, JsonGetInt(body, "ops", 4000000));
    int64_t window_mb = (std::max<int64_t>)(64, JsonGetInt(body, "window_mb", 1536));
    int threads = static_cast<int>((std::max<int64_t>)(1, JsonGetInt(body, "threads", 4)));
    int evictors = static_cast<int>((std::max<int64_t>)(1, JsonGetInt(body, "evictors", 2)));
    std::string data = JsonGetString(body, "data", "mixed");
    std::ostringstream os;
    os << "{\"ok\":true,\"test\":\"zram2\",\"virtual_mb\":" << virtual_mb << ",\"hot_mb\":" << hot_mb
       << ",\"pool_mb\":" << pool_mb << ",\"reserve_mb\":" << reserve_mb << ",\"window_mb\":" << window_mb
       << ",\"threads\":" << threads << ",\"evictors\":" << evictors << ",\"data\":\"" << JsonEscape(data) << "\"";

    using FnAddVeh = PVOID(WINAPI*)(ULONG, PVECTORED_EXCEPTION_HANDLER);
    using FnRemVeh = ULONG(WINAPI*)(PVOID);
    auto add_veh = reinterpret_cast<FnAddVeh>(KbProc("AddVectoredExceptionHandler"));
    auto rem_veh = reinterpret_cast<FnRemVeh>(KbProc("RemoveVectoredExceptionHandler"));
    Pager2 P;
    P.unmap2 = reinterpret_cast<Pager2::FnUnmap2>(KbProc("UnmapViewOfFile2"));
    if (!add_veh || !rem_veh || !P.unmap2) { os << ",\"error\":\"exports_missing\"}"; return os.str(); }

    P.n = static_cast<size_t>(virtual_mb) * kMB / kChunk;
    P.H = static_cast<size_t>(hot_mb) * kMB / kChunk;
    P.target = P.H - (std::min)(P.H / 2, static_cast<size_t>(reserve_mb) * kMB / kChunk);
    P.granules = static_cast<size_t>(pool_mb) * kMB / 4096;
    P.state.assign(P.n, 0); P.dirty.assign(P.n, 0); P.ref.assign(P.n, 0); P.ngran.assign(P.n, 0);
    P.slot_of.assign(P.n, kNone); P.cold_slot.assign(P.n, kNone);
    P.comp_len.assign(P.n, 0); P.chunk_gran.assign(P.n * 16, 0);
    P.slots.assign(P.H, kNone); P.free_slots.resize(P.H); P.free_slot_top = P.H;
    for (size_t i = 0; i < P.H; ++i) P.free_slots[i] = static_cast<uint32_t>(P.H - 1 - i);
    P.cold_free.resize(P.n); P.cold_top = P.n;
    for (size_t i = 0; i < P.n; ++i) P.cold_free[i] = static_cast<uint32_t>(P.n - 1 - i);
    P.free_gran.resize(P.granules); P.free_top = P.granules;
    for (size_t g = 0; g < P.granules; ++g) P.free_gran[g] = static_cast<uint32_t>(P.granules - 1 - g);
    std::vector<LONG64> expected(P.n, 0);

    P.base = static_cast<uint8_t*>(VirtualAlloc2FromApp(nullptr, nullptr, P.n * kChunk,
        MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS, nullptr, 0));
    P.pool = static_cast<uint8_t*>(VirtualAllocFromApp(nullptr, P.granules * 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    bool hot_ok = true;
    DWORD hot_err = 0;
    for (size_t s0 = 0; s0 < P.H && hot_ok; s0 += Pager2::kSlotsPerSec) {
        size_t bytes = (std::min)(Pager2::kSlotsPerSec, P.H - s0) * kChunk;
        HANDLE h = CreateFileMappingFromApp(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_COMMIT, bytes, nullptr);
        uint8_t* v = h ? static_cast<uint8_t*>(MapViewOfFileFromApp(h, FILE_MAP_READ | FILE_MAP_WRITE, 0, bytes)) : nullptr;
        if (!v) { hot_ok = false; hot_err = GetLastError(); if (h) CloseHandle(h); break; }
        P.hot_secs.push_back(h);
        P.stages.push_back(v);
    }
    if (!hot_ok) {
        os << ",\"error\":\"hot_section\",\"err\":" << hot_err << ",\"hot_sections_ok\":" << P.hot_secs.size() << "}";
        for (size_t i = 0; i < P.hot_secs.size(); ++i) { UnmapViewOfFile(P.stages[i]); CloseHandle(P.hot_secs[i]); }
        if (P.base) VirtualFree(P.base, 0, MEM_RELEASE);
        if (P.pool) VirtualFree(P.pool, 0, MEM_RELEASE);
        return os.str();
    }
    P.wake = CreateEventExW(nullptr, nullptr, 0, EVENT_ALL_ACCESS);
    std::wstring cold_path = Utf8ToWide(UwpGetPaths().temp_folder + "\\zram2_cold.bin");
    CREATEFILE2_EXTENDED_PARAMETERS ep{};
    ep.dwSize = sizeof(ep);
    ep.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
    ep.dwFileFlags = FILE_FLAG_NO_BUFFERING | FILE_FLAG_DELETE_ON_CLOSE;
    P.cold = CreateFile2FromAppW(cold_path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, CREATE_ALWAYS, &ep);
    if (!P.base || !P.pool || P.cold == INVALID_HANDLE_VALUE) {
        os << ",\"error\":\"setup\",\"err\":" << GetLastError() << "}";
        if (P.base) VirtualFree(P.base, 0, MEM_RELEASE);
        if (P.pool) VirtualFree(P.pool, 0, MEM_RELEASE);
        if (P.cold != INVALID_HANDLE_VALUE) CloseHandle(P.cold);
        if (P.wake) CloseHandle(P.wake);
        return os.str();
    }
    // Cold file grows on demand (slots are handed out lowest-first), so guest size is
    // bounded by pool + hot + free NVMe space instead of a full-size preallocation.
    {
        ULARGE_INTEGER avail{}, total{};
        GetDiskFreeSpaceExW(Utf8ToWide(UwpGetPaths().temp_folder).c_str(), &avail, &total, nullptr);
        os << ",\"temp_free_mb\":" << avail.QuadPart / kMB;
    }
    double s0 = QpcNowUs();
    size_t split = 1;
    for (size_t i = 0; i + 1 < P.n; ++i, ++split)
        if (!VirtualFree(P.base + i * kChunk, kChunk, MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER)) break;
    os << ",\"split_ms\":" << (QpcNowUs() - s0) / 1000 << ",\"split_ok\":" << (split == P.n ? "true" : "false");

    std::vector<uint8_t> tmpl(64 * kMB);
    FillBenchDataset(data, tmpl);
    double setup_usage = UsageMb();

    g_p2 = &P;
    PVOID veh = add_veh(1, P2Veh);
    std::vector<std::thread> ev;
    std::vector<double> ev_cpu(evictors, 0);
    for (int e = 0; e < evictors; ++e)
        ev.emplace_back([&, e] {
            std::vector<uint8_t> scratch(kChunk + 1024);
            while (P.run.load()) if (!P2EvictOne(P, scratch.data())) WaitForSingleObject(P.wake, 2);
            ev_cpu[e] = ThreadCpuSec(GetCurrentThread());
        });

    std::atomic<uint64_t> done{ 0 }, bad{ 0 };
    std::atomic<bool> hud_run{ true };
    double peak_usage = setup_usage;
    const char* phase = "fill";
    uint64_t phase_total = P.n;
    std::thread hud([&] {
        while (hud_run.load()) {
            peak_usage = (std::max)(peak_usage, UsageMb());
            AcquireSRWLockShared(&P.lock);
            size_t res = P.resident;
            uint64_t f0 = P.f[0], f1 = P.f[1], f2 = P.f[2], cb = P.comp_bytes, pr = P.pool_raw, cl = P.cold_live, st = P.stalls, er = P.errors;
            double l1 = f1 ? P.lat[1] / f1 : 0, l2 = f2 ? P.lat[2] / f2 : 0, l0 = f0 ? P.lat[0] / f0 : 0;
            size_t ft = P.free_top;
            ReleaseSRWLockShared(&P.lock);
            auto bars = MemBars();
            bars.push_back({ "Phase", phase_total ? static_cast<double>(done.load()) / phase_total : 0,
                             Fmt("%s %llu / %llu", phase, static_cast<unsigned long long>(done.load()), static_cast<unsigned long long>(phase_total)) });
            bars.push_back({ "Hot RAM", static_cast<double>(res) / P.H, Fmt("%zu MB (target %zu)", res * kChunk / kMB, P.target * kChunk / kMB) });
            bars.push_back({ "LZ4 pool", 1.0 - static_cast<double>(ft) / P.granules,
                             Fmt("%llu MB -> %llu MB (x%.2f)", static_cast<unsigned long long>(cb / kMB), static_cast<unsigned long long>(pr / kMB), cb ? static_cast<double>(pr) / cb : 0) });
            bars.push_back({ "Cold NVMe", static_cast<double>(cl) / (P.n * kChunk), Fmt("%llu MB", static_cast<unsigned long long>(cl / kMB)) });
            HudSet(Fmt("ZRAM pager v2: %lld MB guest, %d threads", static_cast<long long>(virtual_mb), threads),
                   { Fmt("avg fault us: new %.1f  pool %.1f  cold %.1f", l0, l1, l2),
                     Fmt("faults new %llu pool %llu cold %llu  stalls %llu",
                         static_cast<unsigned long long>(f0), static_cast<unsigned long long>(f1), static_cast<unsigned long long>(f2), static_cast<unsigned long long>(st)),
                     Fmt("bad %llu  errors %llu", static_cast<unsigned long long>(bad.load()), static_cast<unsigned long long>(er)) }, bars);
            Sleep(250);
        }
    });

    auto run_phase = [&](void (*fn)(void*), uint64_t per_thread_ops) -> bool {
        std::vector<Z2Work> w(threads);
        std::vector<std::thread> th;
        std::atomic<int> failed{ 0 };
        for (int t = 0; t < threads; ++t) {
            w[t] = Z2Work{ &P, tmpl.data(), tmpl.size() / kChunk, expected.data(), per_thread_ops,
                           (std::min)(P.n, static_cast<size_t>(window_mb) * kMB / kChunk), t, threads, &done, &bad };
            th.emplace_back([&, t] { uint32_t exc = 0; if (!RunSehed(fn, &w[t], &exc)) failed++; });
        }
        for (auto& x : th) x.join();
        return failed.load() == 0;
    };
    auto snapshot = [&](const char* name, double ms, bool ok) {
        AcquireSRWLockExclusive(&P.lock);
        uint64_t items = done.load();
        os << ",\"" << name << "\":{\"ok\":" << (ok ? "true" : "false") << ",\"ms\":" << ms << ",\"items\":" << items
           << ",\"ns_per_item\":" << (items ? ms * 1e6 / items : 0)
           << ",\"faults\":{\"new\":" << P.f[0] << ",\"pool\":" << P.f[1] << ",\"cold\":" << P.f[2]
           << ",\"write_upgrade\":" << P.wfaults << "},\"lat_us\":{";
        const char* nm[] = { "new", "pool", "cold" };
        for (int k = 0; k < 3; ++k)
            os << (k ? "," : "") << "\"" << nm[k] << "\":{\"avg\":" << (P.f[k] ? P.lat[k] / P.f[k] : 0)
               << ",\"p50_le\":" << HistPct(P.hist[k], 0.5) << ",\"p99_le\":" << HistPct(P.hist[k], 0.99) << "}";
        os << ",\"write_upgrade_avg\":" << (P.wfaults ? P.wlat / P.wfaults : 0) << "}"
           << ",\"evict\":{\"clean\":" << P.ev_clean << ",\"pool\":" << P.ev_pool << ",\"cold\":" << P.ev_cold << ",\"zero\":" << P.ev_zero << "}"
           << ",\"stalls\":" << P.stalls << ",\"waits\":" << P.waits << ",\"errors\":" << P.errors << ",\"protect_fail\":" << P.protect_fail
           << ",\"pool_used_mb\":" << P.comp_bytes / kMB << ",\"pool_holds_mb\":" << P.pool_raw / kMB
           << ",\"cold_mb\":" << P.cold_live / kMB << ",\"resident_mb\":" << P.resident * kChunk / kMB
           << ",\"app_usage_mb\":" << UsageMb() << "}";
        P.ResetStats();
        ReleaseSRWLockExclusive(&P.lock);
        done = 0;
    };

    double t0 = QpcNowUs();
    bool ok_fill = run_phase(Z2Fill, 0);
    snapshot("fill", (QpcNowUs() - t0) / 1000, ok_fill);

    phase = "access"; phase_total = static_cast<uint64_t>(ops);
    t0 = QpcNowUs();
    bool ok_acc = ok_fill && run_phase(Z2Access, static_cast<uint64_t>(ops) / threads);
    snapshot("access", (QpcNowUs() - t0) / 1000, ok_acc);
    uint64_t access_bad = bad.load();

    // Final verify: header + lost-update counter for every chunk.
    phase = "verify"; phase_total = P.n;
    struct V { Pager2* P; LONG64* exp; uint64_t hdr_bad, cnt_bad; std::atomic<uint64_t>* done; } vc{ &P, expected.data(), 0, 0, &done };
    uint32_t exc = 0;
    t0 = QpcNowUs();
    bool ok_ver = ok_acc && RunSehed([](void* c) {
        auto* v = static_cast<V*>(c);
        for (size_t i = 0; i < v->P->n; ++i) {
            const uint64_t* q = reinterpret_cast<const uint64_t*>(v->P->base + i * kChunk);
            if (q[0] != (i ^ 0xA5A5A5A5ull)) ++v->hdr_bad;
            if (static_cast<LONG64>(q[1]) != v->exp[i]) ++v->cnt_bad;
            v->done->fetch_add(1, std::memory_order_relaxed);
        }
    }, &vc, &exc);
    snapshot("verify", (QpcNowUs() - t0) / 1000, ok_ver);

    hud_run = false;
    hud.join();
    P.run = false;
    SetEvent(P.wake);
    for (auto& x : ev) x.join();
    rem_veh(veh);
    g_p2 = nullptr;
    double ev_cpu_total = 0;
    for (double c : ev_cpu) ev_cpu_total += c;
    os << ",\"verify_exc\":\"" << HexU32(exc) << "\",\"access_bad\":" << access_bad << ",\"final_header_bad\":" << vc.hdr_bad
       << ",\"final_lost_updates\":" << vc.cnt_bad << ",\"evictor_cpu_s\":" << ev_cpu_total
       << ",\"setup_usage_mb\":" << setup_usage << ",\"peak_usage_mb\":" << peak_usage
       << ",\"effective_x\":" << static_cast<double>(virtual_mb) / (std::max)(1.0, peak_usage) << "}";
    HudSet("ZRAM pager v2 DONE",
           { Fmt("%lld MB guest in %.0f MB app RAM (x%.2f)", static_cast<long long>(virtual_mb), peak_usage, virtual_mb / (std::max)(1.0, peak_usage)),
             Fmt("bad: access %llu  header %llu  lost updates %llu", static_cast<unsigned long long>(access_bad),
                 static_cast<unsigned long long>(vc.hdr_bad), static_cast<unsigned long long>(vc.cnt_bad)) }, MemBars());

    for (size_t i = 0; i < P.n; ++i) {
        if (P.state[i] == 1) P.unmap2(GetCurrentProcess(), P.base + i * kChunk, MEM_PRESERVE_PLACEHOLDER);
        VirtualFree(P.base + i * kChunk, 0, MEM_RELEASE);
    }
    for (size_t i = 0; i < P.hot_secs.size(); ++i) { UnmapViewOfFile(P.stages[i]); CloseHandle(P.hot_secs[i]); }
    VirtualFree(P.pool, 0, MEM_RELEASE);
    CloseHandle(P.cold);
    CloseHandle(P.wake);
    return os.str();
}

// =============================================================== test=ioring
struct IorCreateFlags { int Required; int Advisory; };
struct IorHandleRef { int Kind; union { HANDLE Handle; UINT32 Index; } u; };
struct IorBufferRef { int Kind; union { void* Address; struct { UINT32 Index; UINT32 Offset; } Reg; } u; };
struct IorCqe { UINT_PTR UserData; HRESULT ResultCode; ULONG_PTR Information; };
using HIORING_ = void*;
using FnCreateIoRing = HRESULT(WINAPI*)(int, IorCreateFlags, UINT32, UINT32, HIORING_*);
using FnBuildRead = HRESULT(WINAPI*)(HIORING_, IorHandleRef, IorBufferRef, UINT32, UINT64, UINT_PTR, int);
using FnSubmit = HRESULT(WINAPI*)(HIORING_, UINT32, UINT32, UINT32*);
using FnPop = HRESULT(WINAPI*)(HIORING_, IorCqe*);
using FnCloseRing = HRESULT(WINAPI*)(HIORING_);

std::string TestIoRing(const std::string& body) {
    int64_t mb = (std::max<int64_t>)(256, JsonGetInt(body, "mb", 1024));
    int64_t ops = (std::max<int64_t>)(256, JsonGetInt(body, "ops", 8192));
    std::ostringstream os;
    os << "{\"ok\":true,\"test\":\"ioring\",\"file_mb\":" << mb;
    auto create = reinterpret_cast<FnCreateIoRing>(KbProc("CreateIoRing"));
    auto build = reinterpret_cast<FnBuildRead>(KbProc("BuildIoRingReadFile"));
    auto submit = reinterpret_cast<FnSubmit>(KbProc("SubmitIoRing"));
    auto pop = reinterpret_cast<FnPop>(KbProc("PopIoRingCompletion"));
    auto closer = reinterpret_cast<FnCloseRing>(KbProc("CloseIoRing"));
    if (!create || !build || !submit || !pop || !closer) { os << ",\"error\":\"exports_missing\"}"; return os.str(); }

    std::wstring path = Utf8ToWide(UwpGetPaths().temp_folder + "\\ioring.bin");
    {
        HANDLE f = CreateFile2FromAppW(path.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
        if (f == INVALID_HANDLE_VALUE) { os << ",\"error\":\"create\",\"err\":" << GetLastError() << "}"; return os.str(); }
        std::vector<uint8_t> buf(8 * kMB);
        uint64_t s = 7;
        for (size_t i = 0; i < buf.size(); i += 8) *reinterpret_cast<uint64_t*>(&buf[i]) = XorShift(s);
        HudSet("IoRing: writing test file", { Fmt("%lld MB", static_cast<long long>(mb)) }, MemBars());
        for (int64_t m = 0; m < mb; m += 8) { DWORD w = 0; WriteFile(f, buf.data(), static_cast<DWORD>(buf.size()), &w, nullptr); }
        CloseHandle(f);
    }
    CREATEFILE2_EXTENDED_PARAMETERS ep{};
    ep.dwSize = sizeof(ep);
    ep.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
    ep.dwFileFlags = FILE_FLAG_NO_BUFFERING | FILE_FLAG_OVERLAPPED;
    HANDLE hf = CreateFile2FromAppW(path.c_str(), GENERIC_READ, 0, OPEN_EXISTING, &ep);
    if (hf == INVALID_HANDLE_VALUE) { os << ",\"error\":\"open\",\"err\":" << GetLastError() << "}"; DeleteFileFromAppW(path.c_str()); return os.str(); }

    constexpr int kMaxQd = 128;
    const size_t max_blk = kMB;
    uint8_t* pool = static_cast<uint8_t*>(VirtualAllocFromApp(nullptr, kMaxQd * max_blk, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    struct Case { int qd; size_t kb; };
    const Case cases[] = { { 1, 64 }, { 8, 64 }, { 32, 64 }, { 128, 64 }, { 8, 256 }, { 32, 256 }, { 128, 256 }, { 32, 1024 } };
    os << ",\"results\":[";
    bool first = true;
    std::vector<std::string> hl;
    for (const Case& c : cases) {
        HIORING_ ring = nullptr;
        HRESULT hr = create(300, IorCreateFlags{ 0, 0 }, 256, 512, &ring);
        if (FAILED(hr)) {
            os << (first ? "" : ",") << "{\"qd\":" << c.qd << ",\"kb\":" << c.kb << ",\"create_hr\":\"" << HexU32(static_cast<uint32_t>(hr)) << "\"}";
            first = false;
            continue;
        }
        size_t blk = c.kb * 1024;
        uint64_t slots = static_cast<uint64_t>(mb) * kMB / blk, rs = 99 + c.qd;
        int64_t count = c.kb >= 1024 ? (std::min<int64_t>)(ops / 4, mb) : ops;
        int64_t issued = 0, done = 0, errs = 0;
        HRESULT last_hr = S_OK;
        double t0 = QpcNowUs();
        auto queue = [&](int slot) {
            IorHandleRef h{}; h.Kind = 0; h.u.Handle = hf;
            IorBufferRef b{}; b.Kind = 0; b.u.Address = pool + static_cast<size_t>(slot) * max_blk;
            uint64_t off = (XorShift(rs) % slots) * blk;
            HRESULT r = build(ring, h, b, static_cast<UINT32>(blk), off, static_cast<UINT_PTR>(slot), 0);
            if (FAILED(r)) { last_hr = r; ++errs; return false; }
            ++issued;
            return true;
        };
        for (int i = 0; i < c.qd && issued < count; ++i) queue(i);
        while (done < count && errs == 0) {
            UINT32 sub = 0;
            HRESULT r = submit(ring, 1, 5000, &sub);
            if (FAILED(r)) { last_hr = r; ++errs; break; }
            IorCqe cqe{};
            while (pop(ring, &cqe) == S_OK) {
                if (FAILED(cqe.ResultCode)) { last_hr = cqe.ResultCode; ++errs; }
                ++done;
                if (issued < count) queue(static_cast<int>(cqe.UserData));
            }
        }
        double sec = (QpcNowUs() - t0) / 1e6;
        closer(ring);
        double mbs = sec > 0 ? done * static_cast<double>(blk) / kMB / sec : 0;
        os << (first ? "" : ",") << "{\"qd\":" << c.qd << ",\"kb\":" << c.kb << ",\"ops\":" << done << ",\"mbs\":" << mbs
           << ",\"iops\":" << (sec > 0 ? done / sec : 0) << ",\"errors\":" << errs << ",\"hr\":\"" << HexU32(static_cast<uint32_t>(last_hr)) << "\"}";
        first = false;
        hl.push_back(Fmt("QD %3d  %4zu KB: %7.0f MB/s", c.qd, c.kb, mbs));
        HudSet("IoRing random reads (unbuffered)", hl, MemBars());
    }
    os << "]}";
    VirtualFree(pool, 0, MEM_RELEASE);
    CloseHandle(hf);
    DeleteFileFromAppW(path.c_str());
    return os.str();
}

} // namespace

std::string HandleBench(const std::string& body) {
    std::string test = JsonGetString(body, "test", "stress");
    LogInfo("bench", "test=" + test);
    if (test == "stress") return TestStress(body);
    if (test == "codec") return TestCodec(body);
    if (test == "zram") return TestZram(body);
    if (test == "zram2") return TestZram2(body);
    if (test == "ioring") return TestIoRing(body);
    return "{\"ok\":false,\"error\":\"unknown test (stress|codec|zram|zram2|ioring)\"}";
}

} // namespace xbprobe
