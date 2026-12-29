#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace xbprobe {

struct UwpMemoryStats {
    uint64_t usage_bytes = 0;
    uint64_t limit_bytes = 0;
    int usage_level = 0; // 0=Low, 1=Medium, 2=High, 3=OverLimit
};

struct UwpPaths {
    std::string local_folder;
    std::string temp_folder;
    std::string installed_location;
    std::string package_family_name;
    std::string package_version;
};

struct UwpHostEntry {
    std::string canonical_name;
    std::string display_name;
    int type = 0; // 0=Domain, 1=Ipv4, 2=Ipv6, 3=Bluetooth
};

struct UwpDisplayMode {
    uint32_t width = 0;
    uint32_t height = 0;
    double refresh_rate = 0.0;
    bool hdr = false;
    bool current = false;
};

struct UwpSystemMeta {
    std::string device_family;
    std::string device_family_version;
    std::string os_version_decoded;
    std::vector<UwpDisplayMode> hdmi_modes;
    bool hdmi_available = false;
};

struct WinRtSocketResult {
    bool ok = false;
    int32_t hresult = 0;
    double rtt_us = 0.0;
    std::string detail;
};

struct PackageManagerProbeResult {
    bool constructed = false;
    int32_t construct_hr = 0;
    bool find_for_user_ok = false;
    int32_t find_for_user_hr = 0;
    uint32_t find_for_user_count = 0;
    bool find_all_ok = false;
    int32_t find_all_hr = 0;
    uint32_t find_all_count = 0;
    std::vector<std::string> sample_names;
    std::string detail;
};

struct PackageManagerOpsResult {
    int32_t add_hr = 0;
    int32_t add_ext_hr = 0;
    std::string add_error;
    int32_t remove_hr = 0;
    int32_t remove_ext_hr = 0;
    std::string remove_error;
    uint32_t launchable_entries = 0;
    int32_t entries_hr = 0;
};

struct PackageDeployResult {
    bool ok = false;
    int32_t hr = 0;
    int32_t ext_hr = 0;
    std::string error;
    double elapsed_ms = 0.0;
};

// Implemented in main.cpp (/ZW) and called from standard C++17 probe modules.
UwpMemoryStats UwpGetMemoryStats();
bool UwpTrySetMemoryLimit(uint64_t requested_bytes, uint64_t* before_bytes, uint64_t* after_bytes);
UwpPaths UwpGetPaths();
UwpSystemMeta UwpGetSystemMeta();
std::vector<UwpHostEntry> UwpGetHostNames();
WinRtSocketResult UwpTestWinRtStreamSocket(const std::string& connect_host);
PackageManagerProbeResult UwpProbePackageManager();
PackageManagerOpsResult UwpProbePackageManagerOps();
PackageDeployResult UwpAddPackage(const std::string& uri_str);
PackageDeployResult UwpRemovePackage(const std::string& full_name);
void UwpNotifyProbeActivity();

} // namespace xbprobe
