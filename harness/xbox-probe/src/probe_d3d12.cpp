#include "probe_common.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <sstream>
#include <string>

using Microsoft::WRL::ComPtr;

namespace xbprobe {

std::string HandleD3D12Probe() {
    ComPtr<IDXGIFactory4> factory;
    HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        return "{\"ok\":false,\"stage\":\"CreateDXGIFactory2\",\"hr\":\"" + HexU32(static_cast<uint32_t>(hr)) + "\"}";
    }

    std::ostringstream os;
    os << "{\"ok\":true,\"adapters\":[";

    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND) break;
        if (i > 0) os << ',';

        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);

        os << "{\"index\":" << i
           << ",\"description\":\"" << JsonEscape(WideToUtf8(desc.Description)) << "\""
           << ",\"vendor_id\":\"" << HexU32(desc.VendorId) << "\""
           << ",\"device_id\":\"" << HexU32(desc.DeviceId) << "\""
           << ",\"dedicated_vram_mb\":" << (desc.DedicatedVideoMemory / (1024.0 * 1024.0))
           << ",\"shared_sys_mb\":" << (desc.SharedSystemMemory / (1024.0 * 1024.0))
           << ",\"flags\":\"" << HexU32(desc.Flags) << "\"";

        ComPtr<ID3D12Device> dev;
        HRESULT dhr = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev));
        os << ",\"d3d12_hr\":\"" << HexU32(static_cast<uint32_t>(dhr)) << "\"";

        if (SUCCEEDED(dhr)) {
            D3D12_FEATURE_DATA_D3D12_OPTIONS o0{};
            D3D12_FEATURE_DATA_D3D12_OPTIONS1 o1{};
            D3D12_FEATURE_DATA_D3D12_OPTIONS3 o3{};
            D3D12_FEATURE_DATA_D3D12_OPTIONS4 o4{};
            D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5{};
            D3D12_FEATURE_DATA_D3D12_OPTIONS6 o6{};
            D3D12_FEATURE_DATA_D3D12_OPTIONS7 o7{};
            D3D12_FEATURE_DATA_D3D12_OPTIONS12 o12{};
            D3D12_FEATURE_DATA_ARCHITECTURE1 arch{};
            D3D12_FEATURE_DATA_SHADER_MODEL sm{D3D_SHADER_MODEL_6_8};

            dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &o0, sizeof(o0));
            dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &o1, sizeof(o1));
            dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS3, &o3, sizeof(o3));
            dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS4, &o4, sizeof(o4));
            dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof(o5));
            dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS6, &o6, sizeof(o6));
            dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &o7, sizeof(o7));
            HRESULT hr12 = dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS12, &o12, sizeof(o12));
            dev->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE1, &arch, sizeof(arch));

            // Walk down shader model if driver rejects high probe value.
            D3D_SHADER_MODEL candidates[] = {
                D3D_SHADER_MODEL_6_8, D3D_SHADER_MODEL_6_7, D3D_SHADER_MODEL_6_6,
                D3D_SHADER_MODEL_6_5, D3D_SHADER_MODEL_6_4, D3D_SHADER_MODEL_6_3,
                D3D_SHADER_MODEL_6_2, D3D_SHADER_MODEL_6_1, D3D_SHADER_MODEL_6_0
            };
            D3D_SHADER_MODEL highest_sm = D3D_SHADER_MODEL_5_1;
            for (auto c : candidates) {
                sm.HighestShaderModel = c;
                if (SUCCEEDED(dev->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof(sm)))) {
                    highest_sm = sm.HighestShaderModel;
                    break;
                }
            }

            os << ",\"caps\":{\"highest_sm\":\"" << HexU32(static_cast<uint32_t>(highest_sm)) << "\""
               << ",\"uma\":" << (arch.UMA ? "true" : "false")
               << ",\"cache_coherent_uma\":" << (arch.CacheCoherentUMA ? "true" : "false")
               << ",\"heap_tier\":" << static_cast<int>(o0.ResourceHeapTier)
               << ",\"binding_tier\":" << static_cast<int>(o0.ResourceBindingTier)
               << ",\"typed_uav_load_ext\":" << (o0.TypedUAVLoadAdditionalFormats ? "true" : "false")
               << ",\"wave_ops\":" << (o1.WaveOps ? "true" : "false")
               << ",\"wave_lane_min\":" << o1.WaveLaneCountMin
               << ",\"wave_lane_max\":" << o1.WaveLaneCountMax
               << ",\"cast_fully_typed\":" << (o3.CastingFullyTypedFormatSupported ? "true" : "false")
               << ",\"view_inst_tier\":" << static_cast<int>(o3.ViewInstancingTier)
               << ",\"native_16bit\":" << (o4.Native16BitShaderOpsSupported ? "true" : "false")
               << ",\"raytracing_tier\":" << static_cast<int>(o5.RaytracingTier)
               << ",\"vrs_tier\":" << static_cast<int>(o6.VariableShadingRateTier)
               << ",\"mesh_shader_tier\":" << static_cast<int>(o7.MeshShaderTier)
               << ",\"options12_ok\":" << (SUCCEEDED(hr12) ? "true" : "false")
               << ",\"enhanced_barriers\":" << (SUCCEEDED(hr12) && o12.EnhancedBarriersSupported ? "true" : "false")
               << ",\"relaxed_casting\":" << (SUCCEEDED(hr12) && o12.RelaxedFormatCastingSupported ? "true" : "false")
               << "}";
        }
        os << "}";
    }

    os << "]}";
    return os.str();
}

} // namespace xbprobe
