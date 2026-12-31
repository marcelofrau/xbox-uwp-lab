#include "probe_common.hpp"
#include "uwp_bridge.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <gamingdeviceinformation.h>
#include <intrin.h>

#include <cstring>
#include <sstream>
#include <string>

namespace xbprobe {

namespace {

std::string ReadCpuBrand() {
    int regs[4] = {};
    char brand[49] = {};
    __cpuid(regs, 0x80000000);
    if (static_cast<unsigned>(regs[0]) >= 0x80000004u) {
        for (int i = 0; i < 3; ++i) {
            __cpuid(regs, 0x80000002 + i);
            std::memcpy(brand + i * 16, regs, 16);
        }
    }
    std::string s(brand);
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    return s;
}

std::string ReadCpuVendor() {
    int regs[4] = {};
    char vendor[13] = {};
    __cpuid(regs, 0);
    std::memcpy(vendor + 0, &regs[1], 4);
    std::memcpy(vendor + 4, &regs[3], 4);
    std::memcpy(vendor + 8, &regs[2], 4);
    return vendor;
}

} // namespace

std::string HandleMouseInfo(const std::string& body) {
    if (JsonGetBool(body, "reset", false)) UwpResetMouseStats();
    auto paths = UwpGetPaths();
    auto mouse = UwpGetMouseStats();

    std::ostringstream os;
    os << "{\"ok\":true"
       << ",\"package_family_name\":\"" << JsonEscape(paths.package_family_name) << "\""
       << ",\"package_version\":\"" << JsonEscape(paths.package_version) << "\""
       << ",\"received_mouse_input\":" << ((mouse.core_mouse_events > 0 || mouse.mouse_device_events > 0) ? "true" : "false")
       << ",\"core_window\":{"
       << "\"pointer_events\":" << mouse.core_pointer_events
       << ",\"mouse_events\":" << mouse.core_mouse_events
       << ",\"touch_events\":" << mouse.core_touch_events
       << ",\"pen_events\":" << mouse.core_pen_events
       << ",\"move_events\":" << mouse.core_move_events
       << ",\"pressed_events\":" << mouse.core_pressed_events
       << ",\"released_events\":" << mouse.core_released_events
       << ",\"wheel_events\":" << mouse.core_wheel_events
       << ",\"last_wheel_delta\":" << mouse.last_wheel_delta << "}"
       << ",\"mouse_device\":{"
       << "\"move_events\":" << mouse.mouse_device_events
       << ",\"last_delta_x\":" << mouse.last_mouse_delta_x
       << ",\"last_delta_y\":" << mouse.last_mouse_delta_y << "}"
       << ",\"last_event_age_ms\":" << mouse.last_event_age_ms
       << ",\"note\":\"Counters begin at app activation; POST reset=true to start a fresh observation window.\"}"
    ;
    return os.str();
}

std::string HandleSystemInfo() {
    auto meta = UwpGetSystemMeta();
    auto paths = UwpGetPaths();

    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);

    GAMING_DEVICE_MODEL_INFORMATION gdi{};
    HRESULT gdi_hr = GetGamingDeviceModelInformation(&gdi);

    int cpuid1[4] = {};
    int cpuid7[4] = {};
    __cpuid(cpuid1, 1);
    __cpuidex(cpuid7, 7, 0);
    bool has_avx = (cpuid1[2] & (1 << 28)) != 0;
    bool has_fma = (cpuid1[2] & (1 << 12)) != 0;
    bool has_avx2 = (cpuid7[1] & (1 << 5)) != 0;
    bool has_bmi2 = (cpuid7[1] & (1 << 8)) != 0;

    std::ostringstream os;
    os << "{\"ok\":true"
       << ",\"device_family\":\"" << JsonEscape(meta.device_family) << "\""
       << ",\"device_family_version\":\"" << JsonEscape(meta.device_family_version) << "\""
       << ",\"os_version\":\"" << JsonEscape(meta.os_version_decoded) << "\""
       << ",\"gaming_device\":{\"hr\":\"" << HexU32(static_cast<uint32_t>(gdi_hr)) << "\""
       << ",\"vendor_id\":" << static_cast<int>(gdi.vendorId)
       << ",\"device_id\":" << static_cast<int>(gdi.deviceId) << "}"
       << ",\"cpu\":{\"vendor\":\"" << JsonEscape(ReadCpuVendor()) << "\""
       << ",\"brand\":\"" << JsonEscape(ReadCpuBrand()) << "\""
       << ",\"logical_processors\":" << si.dwNumberOfProcessors
       << ",\"page_size\":" << si.dwPageSize
       << ",\"alloc_granularity\":" << si.dwAllocationGranularity
       << ",\"avx\":" << (has_avx ? "true" : "false")
       << ",\"avx2\":" << (has_avx2 ? "true" : "false")
       << ",\"fma\":" << (has_fma ? "true" : "false")
       << ",\"bmi2\":" << (has_bmi2 ? "true" : "false") << "}"
       << ",\"paths\":{\"local\":\"" << JsonEscape(paths.local_folder) << "\""
       << ",\"temp\":\"" << JsonEscape(paths.temp_folder) << "\""
       << ",\"installed\":\"" << JsonEscape(paths.installed_location) << "\""
       << ",\"pfn\":\"" << JsonEscape(paths.package_family_name) << "\""
       << ",\"version\":\"" << JsonEscape(paths.package_version) << "\"}"
       << ",\"hdmi_available\":" << (meta.hdmi_available ? "true" : "false")
       << ",\"hdmi_modes\":[";
    for (size_t i = 0; i < meta.hdmi_modes.size(); ++i) {
        const auto& dm = meta.hdmi_modes[i];
        if (i > 0) os << ',';
        os << "{\"w\":" << dm.width
           << ",\"h\":" << dm.height
           << ",\"hz\":" << dm.refresh_rate
           << ",\"hdr\":" << (dm.hdr ? "true" : "false")
           << ",\"current\":" << (dm.current ? "true" : "false") << "}";
    }
    os << "]}";
    return os.str();
}

} // namespace xbprobe
