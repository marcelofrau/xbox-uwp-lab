// Example compiled native C++17 module for xbox-probe Phase 2.
// Compile & run live on Xbox Series X|S in ~1 second (zero MSIX rebuild):
//   python harness/mcp/xbox_probe_mcp.py compile-run --src harness/examples/hello_probe.cpp --input "series-x"

#include "xbox_probe_abi.h"

#include <immintrin.h>
#include <intrin.h>
#include <cstdio>
#include <cstdint>
#include <cstring>

extern "C" __declspec(dllexport)
int64_t ProbeEntry(
    const XboxProbeHostApi* host,
    const char* input,
    char* out_buf,
    size_t out_cap) {

    if (!host || host->abi_version != XBOX_PROBE_HOST_ABI_VERSION) {
        return -1;
    }

    host->log_info("hello_mod", "Executing uploaded compiled C++17 DLL on Xbox!");

    // 1. Query Zen 2 CPU brand string via CPUID.
    char brand[49] = {};
    int regs[4] = {};
    for (int i = 0; i < 3; ++i) {
        __cpuid(regs, static_cast<int>(0x80000002u + static_cast<unsigned>(i)));
        std::memcpy(brand + i * 16, regs, 16);
    }

    // 2. Run a tiny AVX2 FMA micro-benchmark (8M float32 FMAs = 16M FLOPs).
    constexpr int kIters = 1000000;
    __m256 a = _mm256_set1_ps(1.000001f);
    __m256 b = _mm256_set1_ps(0.999999f);
    __m256 acc = _mm256_set1_ps(1.0f);

    double t0 = host->qpc_now_us();
    uint64_t tsc0 = __rdtsc();
    for (int i = 0; i < kIters; ++i) {
        acc = _mm256_fmadd_ps(acc, a, b);
    }
    uint64_t tsc1 = __rdtsc();
    double dt_us = host->qpc_now_us() - t0;

    alignas(32) float lanes[8];
    _mm256_store_ps(lanes, acc);
    double gflops = (dt_us > 0.0) ? ((static_cast<double>(kIters) * 16.0) / (dt_us * 1000.0)) : 0.0;

    double usage_mb = static_cast<double>(host->get_memory_usage_bytes()) / (1024.0 * 1024.0);
    double limit_mb = static_cast<double>(host->get_memory_limit_bytes()) / (1024.0 * 1024.0);

    std::snprintf(
        out_buf, out_cap,
        "{\"hello\":\"compiled_cpp17_on_xbox\",\"input\":\"%s\",\"cpu\":\"%s\","
        "\"avx2_fma_us\":%.2f,\"avx2_gflops\":%.2f,\"rdtsc_delta\":%llu,"
        "\"acc0\":%.4f,\"mem_usage_mb\":%.2f,\"mem_limit_mb\":%.2f,\"temp\":\"%s\"}",
        input ? input : "",
        brand,
        dt_us,
        gflops,
        static_cast<unsigned long long>(tsc1 - tsc0),
        static_cast<double>(lanes[0]),
        usage_mb,
        limit_mb,
        host->get_temp_folder() ? host->get_temp_folder() : "");

    host->log_info("hello_mod", "Done! AVX2 FMA benchmark complete.");
    return 0;
}
