// Compiled with /ZW (C++/CX) ONLY for this translation unit.
// Owns CoreApplication / IFrameworkView activation, minimal D3D11 heartbeat,
// and thin WinRT bridges used by standard C++17 probe modules.

#include "http_server.hpp"
#include "probe_common.hpp"
#include "uwp_bridge.hpp"

#include <d2d1_1.h>
#include <d3d11_2.h>
#include <dwrite.h>
#include <dxgi1_3.h>
#include <ppltasks.h>
#include <wrl/client.h>

#include <expandedresources.h>
#include <Windows.Foundation.h>
#include <inspectable.h>
#include <roapi.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <sstream>
#include <thread>

using namespace Platform;
using namespace Windows::ApplicationModel;
using namespace Windows::ApplicationModel::Activation;
using namespace Windows::ApplicationModel::Core;
using namespace Windows::Devices::Input;
using namespace Windows::Gaming::Input;
using namespace Windows::Graphics::Display::Core;
using namespace Windows::Networking;
using namespace Windows::Networking::Connectivity;
using namespace Windows::Networking::Sockets;
using namespace Windows::Storage;
using namespace Windows::Storage::Streams;
using namespace Windows::System;
using namespace Windows::System::Display;
using namespace Windows::System::Profile;
using namespace Windows::UI::Core;
using Microsoft::WRL::ComPtr;

namespace xbprobe {

namespace {

struct ExtendedMemoryInfo {
    uint64_t app_memory_usage;
    uint64_t app_memory_limit;
    uint64_t extended_memory_usage;
    uint64_t extended_memory_limit;
};

interface __declspec(uuid("dd36a017-b640-45f7-a023-1615cf098923"))
IApplicationResourcesStatics2 : ::IInspectable {
    virtual HRESULT GetExtendedMemoryInfo(ExtendedMemoryInfo* memory_info) = 0;
};

std::atomic<uint64_t> g_last_probe_ms{0};
std::atomic<uint64_t> g_mouse_core_events{0};
std::atomic<uint64_t> g_mouse_core_mouse_events{0};
std::atomic<uint64_t> g_mouse_core_touch_events{0};
std::atomic<uint64_t> g_mouse_core_pen_events{0};
std::atomic<uint64_t> g_mouse_core_move_events{0};
std::atomic<uint64_t> g_mouse_core_pressed_events{0};
std::atomic<uint64_t> g_mouse_core_released_events{0};
std::atomic<uint64_t> g_mouse_core_wheel_events{0};
std::atomic<uint64_t> g_mouse_device_events{0};
std::atomic<int32_t> g_mouse_last_delta_x{0};
std::atomic<int32_t> g_mouse_last_delta_y{0};
std::atomic<int32_t> g_mouse_last_wheel{0};
std::atomic<uint64_t> g_mouse_last_event_qpc{0};
std::atomic<uint64_t> g_limit_change_count{0};
std::atomic<uint64_t> g_limit_change_old_bytes{0};
std::atomic<uint64_t> g_limit_change_new_bytes{0};
std::atomic<uint64_t> g_limit_change_qpc_us{0};
std::atomic<uint64_t> g_entered_background_count{0};
std::atomic<uint64_t> g_entered_background_qpc_us{0};
std::atomic<uint64_t> g_leaving_background_count{0};
std::atomic<uint64_t> g_leaving_background_qpc_us{0};

std::string PlatformStringToUtf8(String^ s) {
    if (s == nullptr) return {};
    return WideToUtf8(std::wstring(s->Data(), s->Length()));
}
} // namespace

void UwpNotifyProbeActivity() {
    g_last_probe_ms.store(GetTickCount64());
}

UwpMemoryStats UwpGetMemoryStats() {
    UwpMemoryStats s{};
    try {
        s.usage_bytes = MemoryManager::AppMemoryUsage;
        s.limit_bytes = MemoryManager::AppMemoryUsageLimit;
        s.expected_limit_bytes = MemoryManager::ExpectedAppMemoryUsageLimit;
        s.usage_level = static_cast<int>(MemoryManager::AppMemoryUsageLevel);
    } catch (...) {}
    BOOL expanded = FALSE;
    s.has_expanded_resources_hr = HasExpandedResources(&expanded);
    s.has_expanded_resources = expanded != FALSE;
    return s;
}

UwpExtendedMemoryStats UwpGetExtendedMemoryStats() {
    UwpExtendedMemoryStats s{};
    try {
        HSTRING class_id = nullptr;
        constexpr wchar_t kResourcesClass[] = L"Windows.Xbox.ApplicationModel.ApplicationResources";
        s.activation_hr = WindowsCreateString(
            kResourcesClass, static_cast<uint32_t>(std::wcslen(kResourcesClass)), &class_id);
        ComPtr<IInspectable> factory;
        if (SUCCEEDED(s.activation_hr)) {
            s.activation_hr = RoGetActivationFactory(class_id, __uuidof(IInspectable), &factory);
        }
        WindowsDeleteString(class_id);
        if (!factory) return s;

        ComPtr<IApplicationResourcesStatics2> resources;
        s.query_hr = factory->QueryInterface(__uuidof(IApplicationResourcesStatics2), &resources);
        if (SUCCEEDED(s.query_hr)) {
            ExtendedMemoryInfo info{};
            s.get_hr = resources->GetExtendedMemoryInfo(&info);
            if (SUCCEEDED(s.get_hr)) {
                s.available = true;
                s.app_usage_bytes = info.app_memory_usage;
                s.app_limit_bytes = info.app_memory_limit;
                s.extended_usage_bytes = info.extended_memory_usage;
                s.extended_limit_bytes = info.extended_memory_limit;
            }
        }
    } catch (Exception^ ex) {
        s.activation_hr = ex->HResult;
    } catch (...) {
        s.activation_hr = E_FAIL;
    }
    return s;
}

bool UwpTrySetMemoryLimit(uint64_t requested_bytes, uint64_t* before_bytes, uint64_t* after_bytes) {
    try {
        if (before_bytes) *before_bytes = MemoryManager::AppMemoryUsageLimit;
        bool ok = MemoryManager::TrySetAppMemoryUsageLimit(requested_bytes);
        if (after_bytes) *after_bytes = MemoryManager::AppMemoryUsageLimit;
        return ok;
    } catch (...) {
        return false;
    }
}

std::string UwpRunOopBackgroundProbe(const std::string& body) {
    constexpr wchar_t kTaskName[] = L"XboxProbeMemoryOop";
    constexpr wchar_t kEntryPoint[] = L"XboxProbeBackground.MemoryTask";
    HRESULT register_hr = S_OK;
    HRESULT trigger_hr = S_OK;
    int trigger_result = -1;
    static Windows::ApplicationModel::Background::ApplicationTrigger^ trigger = nullptr;
    try {
        if (trigger == nullptr) {
            trigger = ref new Windows::ApplicationModel::Background::ApplicationTrigger();
            auto builder = ref new Windows::ApplicationModel::Background::BackgroundTaskBuilder();
            builder->Name = ref new String(kTaskName);
            builder->TaskEntryPoint = ref new String(kEntryPoint);
            builder->SetTrigger(trigger);
            builder->Register();
        }
        auto result = concurrency::create_task(trigger->RequestAsync()).get();
        trigger_result = static_cast<int>(result);
    } catch (Exception^ ex) {
        register_hr = ex->HResult;
    } catch (...) {
        register_hr = E_FAIL;
    }

    if (FAILED(register_hr)) trigger_hr = register_hr;
    auto mem = UwpGetMemoryStats();
    std::ostringstream os;
    os << "{\"ok\":true,\"task_name\":\"" << WideToUtf8(kTaskName) << "\""
       << ",\"entry_point\":\"" << WideToUtf8(kEntryPoint) << "\""
       << ",\"register_hr\":\"" << HexU32(static_cast<uint32_t>(register_hr)) << "\""
       << ",\"trigger_hr\":\"" << HexU32(static_cast<uint32_t>(trigger_hr)) << "\""
       << ",\"trigger_result\":" << trigger_result
       << ",\"main_pid\":" << GetCurrentProcessId()
       << ",\"main_usage_bytes\":" << mem.usage_bytes
       << ",\"main_limit_bytes\":" << mem.limit_bytes << "}";
    return os.str();
}

std::string UwpLaunchHelperProbe(const std::string& body) {
    std::string group_id = JsonGetString(body, "group_id", "XboxProbeHelper");
    HRESULT activation_hr = S_OK;
    HRESULT launch_hr = S_OK;
    HRESULT completion_hr = S_OK;
    interface __declspec(uuid("d784837f-1100-3c6b-a455-f6262cc331b6"))
    IFullTrustProbe : ::IInspectable {
        virtual HRESULT LaunchFullTrustProcessForCurrentAppAsync(::ABI::Windows::Foundation::IAsyncAction**) = 0;
        virtual HRESULT LaunchFullTrustProcessForCurrentAppWithParametersAsync(HSTRING, ::ABI::Windows::Foundation::IAsyncAction**) = 0;
        virtual HRESULT LaunchFullTrustProcessForAppAsync(HSTRING, ::ABI::Windows::Foundation::IAsyncAction**) = 0;
        virtual HRESULT LaunchFullTrustProcessForAppWithParametersAsync(HSTRING, HSTRING, ::ABI::Windows::Foundation::IAsyncAction**) = 0;
    };
    HSTRING class_id = nullptr;
    constexpr wchar_t kLauncherClass[] = L"Windows.ApplicationModel.FullTrustProcessLauncher";
    activation_hr = WindowsCreateString(kLauncherClass, static_cast<uint32_t>(std::wcslen(kLauncherClass)), &class_id);
    ComPtr<IInspectable> launcher_base;
    if (SUCCEEDED(activation_hr)) activation_hr = RoGetActivationFactory(class_id, __uuidof(IInspectable), &launcher_base);
    WindowsDeleteString(class_id);
    ComPtr<IFullTrustProbe> launcher;
    if (SUCCEEDED(activation_hr)) activation_hr = launcher_base.As(&launcher);
    ComPtr<::ABI::Windows::Foundation::IAsyncAction> action;
    HSTRING group_h = nullptr;
    HRESULT group_hr = WindowsCreateString(Utf8ToWide(group_id).c_str(), static_cast<uint32_t>(Utf8ToWide(group_id).size()), &group_h);
    if (FAILED(group_hr)) launch_hr = group_hr;
    else if (SUCCEEDED(activation_hr)) launch_hr = launcher->LaunchFullTrustProcessForCurrentAppWithParametersAsync(group_h, &action);
    WindowsDeleteString(group_h);
    if (SUCCEEDED(launch_hr) && action) {
        ComPtr<::ABI::Windows::Foundation::IAsyncInfo> info;
        completion_hr = action.As(&info);
        if (SUCCEEDED(completion_hr)) {
            ::ABI::Windows::Foundation::AsyncStatus status = ::ABI::Windows::Foundation::AsyncStatus::Started;
            for (int i = 0; i < 1000; ++i) {
                completion_hr = info->get_Status(&status);
                if (FAILED(completion_hr) || status != ::ABI::Windows::Foundation::AsyncStatus::Started) break;
                Sleep(10);
            }
            if (status == ::ABI::Windows::Foundation::AsyncStatus::Completed) completion_hr = S_OK;
            else if (status == ::ABI::Windows::Foundation::AsyncStatus::Error) completion_hr = info->get_ErrorCode(&completion_hr);
            else if (status == ::ABI::Windows::Foundation::AsyncStatus::Canceled) completion_hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            else completion_hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        }
    }
    auto mem = UwpGetMemoryStats();
    std::ostringstream os;
    os << "{\"ok\":true,\"group_id\":\"" << JsonEscape(group_id) << "\""
       << ",\"activation_hr\":\"" << HexU32(static_cast<uint32_t>(activation_hr)) << "\""
       << ",\"launch_hr\":\"" << HexU32(static_cast<uint32_t>(launch_hr)) << "\""
       << ",\"completion_hr\":\"" << HexU32(static_cast<uint32_t>(completion_hr)) << "\""
       << ",\"usage_bytes\":" << mem.usage_bytes
       << ",\"limit_bytes\":" << mem.limit_bytes << "}";
    return os.str();
}

std::string UwpGetLifecycleJson(const std::string& body) {
    bool reset = JsonGetBool(body, "reset", false);
    if (reset) {
        g_limit_change_count.store(0);
        g_limit_change_old_bytes.store(0);
        g_limit_change_new_bytes.store(0);
        g_limit_change_qpc_us.store(0);
        g_entered_background_count.store(0);
        g_entered_background_qpc_us.store(0);
        g_leaving_background_count.store(0);
        g_leaving_background_qpc_us.store(0);
    }
    auto mem = UwpGetMemoryStats();
    std::ostringstream os;
    os << "{\"ok\":true,\"reset\":" << (reset ? "true" : "false")
       << ",\"now_qpc_us\":" << static_cast<uint64_t>(QpcNowUs())
       << ",\"limit_change_count\":" << g_limit_change_count.load()
       << ",\"limit_change_old_bytes\":" << g_limit_change_old_bytes.load()
       << ",\"limit_change_new_bytes\":" << g_limit_change_new_bytes.load()
       << ",\"limit_change_qpc_us\":" << g_limit_change_qpc_us.load()
       << ",\"entered_background_count\":" << g_entered_background_count.load()
       << ",\"entered_background_qpc_us\":" << g_entered_background_qpc_us.load()
       << ",\"leaving_background_count\":" << g_leaving_background_count.load()
       << ",\"leaving_background_qpc_us\":" << g_leaving_background_qpc_us.load()
       << ",\"memory\":{\"usage_bytes\":" << mem.usage_bytes
       << ",\"limit_bytes\":" << mem.limit_bytes
       << ",\"expected_limit_bytes\":" << mem.expected_limit_bytes
       << ",\"level\":" << mem.usage_level << "}}";
    return os.str();
}

UwpPaths UwpGetPaths() {
    UwpPaths p{};
    try {
        p.local_folder = PlatformStringToUtf8(ApplicationData::Current->LocalFolder->Path);
        p.temp_folder = PlatformStringToUtf8(ApplicationData::Current->TemporaryFolder->Path);
        auto pkg = Package::Current;
        p.installed_location = PlatformStringToUtf8(pkg->InstalledLocation->Path);
        p.package_family_name = PlatformStringToUtf8(pkg->Id->FamilyName);
        auto v = pkg->Id->Version;
        char vbuf[64];
        std::snprintf(vbuf, sizeof(vbuf), "%u.%u.%u.%u", v.Major, v.Minor, v.Build, v.Revision);
        p.package_version = vbuf;
    } catch (...) {}
    return p;
}

UwpMouseStats UwpGetMouseStats() {
    UwpMouseStats s{};
    s.core_pointer_events = g_mouse_core_events.load();
    s.core_mouse_events = g_mouse_core_mouse_events.load();
    s.core_touch_events = g_mouse_core_touch_events.load();
    s.core_pen_events = g_mouse_core_pen_events.load();
    s.core_move_events = g_mouse_core_move_events.load();
    s.core_pressed_events = g_mouse_core_pressed_events.load();
    s.core_released_events = g_mouse_core_released_events.load();
    s.core_wheel_events = g_mouse_core_wheel_events.load();
    s.mouse_device_events = g_mouse_device_events.load();
    s.last_mouse_delta_x = g_mouse_last_delta_x.load();
    s.last_mouse_delta_y = g_mouse_last_delta_y.load();
    s.last_wheel_delta = g_mouse_last_wheel.load();
    uint64_t last = g_mouse_last_event_qpc.load();
    s.last_event_age_ms = last ? (QpcNowUs() - last) / 1000.0 : -1.0;
    return s;
}

void UwpResetMouseStats() {
    g_mouse_core_events.store(0);
    g_mouse_core_mouse_events.store(0);
    g_mouse_core_touch_events.store(0);
    g_mouse_core_pen_events.store(0);
    g_mouse_core_move_events.store(0);
    g_mouse_core_pressed_events.store(0);
    g_mouse_core_released_events.store(0);
    g_mouse_core_wheel_events.store(0);
    g_mouse_device_events.store(0);
    g_mouse_last_delta_x.store(0);
    g_mouse_last_delta_y.store(0);
    g_mouse_last_wheel.store(0);
    g_mouse_last_event_qpc.store(0);
}

UwpSystemMeta UwpGetSystemMeta() {
    UwpSystemMeta m{};
    try {
        auto vi = AnalyticsInfo::VersionInfo;
        m.device_family = PlatformStringToUtf8(vi->DeviceFamily);
        m.device_family_version = PlatformStringToUtf8(vi->DeviceFamilyVersion);
        uint64_t ver = std::strtoull(m.device_family_version.c_str(), nullptr, 10);
        char dec[64];
        std::snprintf(dec, sizeof(dec), "%llu.%llu.%llu.%llu",
                      (ver >> 48) & 0xFFFF, (ver >> 32) & 0xFFFF,
                      (ver >> 16) & 0xFFFF, ver & 0xFFFF);
        m.os_version_decoded = dec;
    } catch (...) {}

    try {
        auto hdmi = HdmiDisplayInformation::GetForCurrentView();
        if (hdmi != nullptr) {
            m.hdmi_available = true;
            auto cur = hdmi->GetCurrentDisplayMode();
            auto modes = hdmi->GetSupportedDisplayModes();
            for (unsigned int i = 0; i < modes->Size; ++i) {
                auto mode = modes->GetAt(i);
                UwpDisplayMode dm{};
                dm.width = mode->ResolutionWidthInRawPixels;
                dm.height = mode->ResolutionHeightInRawPixels;
                dm.refresh_rate = mode->RefreshRate;
                dm.hdr = mode->IsSmpte2084Supported;
                dm.current = (cur != nullptr &&
                              dm.width == cur->ResolutionWidthInRawPixels &&
                              dm.height == cur->ResolutionHeightInRawPixels &&
                              std::fabs(dm.refresh_rate - cur->RefreshRate) < 0.05);
                m.hdmi_modes.push_back(dm);
            }
        }
    } catch (...) {}
    return m;
}

std::vector<UwpHostEntry> UwpGetHostNames() {
    std::vector<UwpHostEntry> out;
    try {
        auto list = NetworkInformation::GetHostNames();
        for (unsigned int i = 0; i < list->Size; ++i) {
            auto h = list->GetAt(i);
            UwpHostEntry e{};
            e.canonical_name = PlatformStringToUtf8(h->CanonicalName);
            e.display_name = PlatformStringToUtf8(h->DisplayName);
            e.type = static_cast<int>(h->Type);
            out.push_back(std::move(e));
        }
    } catch (...) {}
    return out;
}

WinRtSocketResult UwpTestWinRtStreamSocket(const std::string& connect_host) {
    WinRtSocketResult res{};
    double t0 = QpcNowUs();
    try {
        auto listener = ref new StreamSocketListener();
        std::atomic<bool> accepted{false};
        listener->ConnectionReceived += ref new Windows::Foundation::TypedEventHandler<
            StreamSocketListener^, StreamSocketListenerConnectionReceivedEventArgs^>(
            [&accepted](StreamSocketListener^, StreamSocketListenerConnectionReceivedEventArgs^ args) {
                accepted.store(true);
                try {
                    auto writer = ref new DataWriter(args->Socket->OutputStream);
                    writer->WriteString(L"PONG");
                    concurrency::create_task(writer->StoreAsync()).wait();
                    delete args->Socket;
                } catch (...) {}
            });

        concurrency::create_task(listener->BindServiceNameAsync(L"")).wait();
        String^ bound_port = listener->Information->LocalPort;

        auto client = ref new StreamSocket();
        auto host = ref new HostName(ref new String(Utf8ToWide(connect_host).c_str()));
        concurrency::create_task(client->ConnectAsync(host, bound_port)).wait();

        auto reader = ref new DataReader(client->InputStream);
        reader->InputStreamOptions = InputStreamOptions::Partial;
        auto n = concurrency::create_task(reader->LoadAsync(16)).get();
        String^ reply = n > 0 ? reader->ReadString(n) : L"";

        res.ok = (reply == L"PONG");
        res.rtt_us = QpcNowUs() - t0;
        res.detail = "port=" + PlatformStringToUtf8(bound_port) + " reply=" + PlatformStringToUtf8(reply);

        delete client;
        delete listener;
    } catch (Exception^ ex) {
        res.ok = false;
        res.hresult = ex->HResult;
        res.rtt_us = QpcNowUs() - t0;
        res.detail = PlatformStringToUtf8(ex->Message);
    } catch (...) {
        res.ok = false;
        res.detail = "unknown_cpp_exception";
    }
    return res;
}

PackageManagerProbeResult UwpProbePackageManager() {
    PackageManagerProbeResult r{};
    try {
        auto pm = ref new Windows::Management::Deployment::PackageManager();
        r.constructed = true;

        try {
            auto pkgs = pm->FindPackagesForUser(L"");
            r.find_for_user_ok = true;
            for (auto it = pkgs->First(); it->HasCurrent; it->MoveNext()) {
                auto pkg = it->Current;
                ++r.find_for_user_count;
                if (r.sample_names.size() < 8) {
                    r.sample_names.push_back(PlatformStringToUtf8(pkg->Id->FamilyName));
                }
            }
        } catch (Exception^ ex) {
            r.find_for_user_hr = ex->HResult;
            r.detail += "FindPackagesForUser:" + PlatformStringToUtf8(ex->Message) + "; ";
        }

        try {
            auto pkgs = pm->FindPackages();
            r.find_all_ok = true;
            for (auto it = pkgs->First(); it->HasCurrent; it->MoveNext()) {
                ++r.find_all_count;
            }
        } catch (Exception^ ex) {
            r.find_all_hr = ex->HResult;
            r.detail += "FindPackages:" + PlatformStringToUtf8(ex->Message) + "; ";
        }
    } catch (Exception^ ex) {
        r.construct_hr = ex->HResult;
        r.detail = "Construct:" + PlatformStringToUtf8(ex->Message);
    } catch (...) {
        r.detail = "unknown_cpp_exception";
    }
    return r;
}

PackageManagerOpsResult UwpProbePackageManagerOps() {
    PackageManagerOpsResult r{};
    try {
        auto pm = ref new Windows::Management::Deployment::PackageManager();
        auto paths = UwpGetPaths();

        // 1. Dry-run AddPackageAsync with a nonexistent local file URI:
        //    0x80070005 (E_ACCESSDENIED) = OS blocks AddPackageAsync;
        //    0x80070002 / 0x80070003 (FILE_NOT_FOUND) = OS authorized AddPackageAsync!
        try {
            std::wstring dummy = Utf8ToWide("file:///" + paths.temp_folder + "/__xbprobe_nonexistent__.msix");
            for (auto& ch : dummy) if (ch == L'\\') ch = L'/';
            auto uri = ref new Windows::Foundation::Uri(ref new String(dummy.c_str()));
            auto op = pm->AddPackageAsync(uri, nullptr, Windows::Management::Deployment::DeploymentOptions::None);
            auto res = concurrency::create_task(op).get();
            r.add_hr = 0;
            if (res != nullptr) {
                r.add_ext_hr = res->ExtendedErrorCode.Value;
                r.add_error = PlatformStringToUtf8(res->ErrorText);
            }
        } catch (Exception^ ex) {
            r.add_hr = ex->HResult;
            r.add_error = PlatformStringToUtf8(ex->Message);
        }

        // 2. Dry-run RemovePackageAsync with a nonexistent PackageFullName:
        //    0x80070005 = blocked; 0x80073CF1 (PACKAGE_NOT_FOUND) / 0x80070057 = authorized!
        try {
            auto op = pm->RemovePackageAsync(L"XboxUwpLab.NonExistent_0.0.0.1_x64__0000000000000");
            auto res = concurrency::create_task(op).get();
            r.remove_hr = 0;
            if (res != nullptr) {
                r.remove_ext_hr = res->ExtendedErrorCode.Value;
                r.remove_error = PlatformStringToUtf8(res->ErrorText);
            }
        } catch (Exception^ ex) {
            r.remove_hr = ex->HResult;
            r.remove_error = PlatformStringToUtf8(ex->Message);
        }

        // 3. Check GetAppListEntriesAsync() on own package (AppListEntry::LaunchAsync capability)
        try {
            auto entries = concurrency::create_task(Package::Current->GetAppListEntriesAsync()).get();
            r.entries_hr = 0;
            r.launchable_entries = entries->Size;
        } catch (Exception^ ex) {
            r.entries_hr = ex->HResult;
        }
    } catch (Exception^ ex) {
        r.add_hr = ex->HResult;
        r.add_error = PlatformStringToUtf8(ex->Message);
    } catch (...) {
        r.add_error = "unknown_cpp_exception";
    }
    return r;
}

PackageDeployResult UwpAddPackage(const std::string& uri_str) {
    PackageDeployResult r{};
    double t0 = QpcNowUs();
    try {
        auto pm = ref new Windows::Management::Deployment::PackageManager();
        std::wstring wuri = Utf8ToWide(uri_str);
        auto uri = ref new Windows::Foundation::Uri(ref new String(wuri.c_str()));
        auto op = pm->AddPackageAsync(uri, nullptr, Windows::Management::Deployment::DeploymentOptions::ForceApplicationShutdown);
        auto res = concurrency::create_task(op).get();
        r.elapsed_ms = (QpcNowUs() - t0) / 1000.0;
        if (res != nullptr) {
            r.ext_hr = res->ExtendedErrorCode.Value;
            r.error = PlatformStringToUtf8(res->ErrorText);
            r.ok = (r.ext_hr == 0);
        } else {
            r.ok = true;
        }
    } catch (Exception^ ex) {
        r.elapsed_ms = (QpcNowUs() - t0) / 1000.0;
        r.hr = ex->HResult;
        r.error = PlatformStringToUtf8(ex->Message);
    } catch (...) {
        r.elapsed_ms = (QpcNowUs() - t0) / 1000.0;
        r.error = "unknown_cpp_exception";
    }
    return r;
}

PackageDeployResult UwpRemovePackage(const std::string& full_name) {
    PackageDeployResult r{};
    double t0 = QpcNowUs();
    try {
        auto pm = ref new Windows::Management::Deployment::PackageManager();
        std::wstring wfn = Utf8ToWide(full_name);
        auto op = pm->RemovePackageAsync(ref new String(wfn.c_str()));
        auto res = concurrency::create_task(op).get();
        r.elapsed_ms = (QpcNowUs() - t0) / 1000.0;
        if (res != nullptr) {
            r.ext_hr = res->ExtendedErrorCode.Value;
            r.error = PlatformStringToUtf8(res->ErrorText);
            r.ok = (r.ext_hr == 0);
        } else {
            r.ok = true;
        }
    } catch (Exception^ ex) {
        r.elapsed_ms = (QpcNowUs() - t0) / 1000.0;
        r.hr = ex->HResult;
        r.error = PlatformStringToUtf8(ex->Message);
    } catch (...) {
        r.elapsed_ms = (QpcNowUs() - t0) / 1000.0;
        r.error = "unknown_cpp_exception";
    }
    return r;
}

} // namespace xbprobe

ref class ProbeApp sealed : public IFrameworkView {
public:
    ProbeApp() {}

    virtual void Initialize(CoreApplicationView^ appView) {
        appView->Activated += ref new Windows::Foundation::TypedEventHandler<
            CoreApplicationView^, IActivatedEventArgs^>(this, &ProbeApp::OnActivated);
        MemoryManager::AppMemoryUsageLimitChanging += ref new Windows::Foundation::EventHandler<
            AppMemoryUsageLimitChangingEventArgs^>(this, &ProbeApp::OnAppMemoryUsageLimitChanging);
        Windows::ApplicationModel::Core::CoreApplication::EnteredBackground +=
            ref new Windows::Foundation::EventHandler<EnteredBackgroundEventArgs^>(this, &ProbeApp::OnEnteredBackground);
        Windows::ApplicationModel::Core::CoreApplication::LeavingBackground +=
            ref new Windows::Foundation::EventHandler<LeavingBackgroundEventArgs^>(this, &ProbeApp::OnLeavingBackground);
    }

    virtual void SetWindow(CoreWindow^ window) {
        m_window = window;
        window->Closed += ref new Windows::Foundation::TypedEventHandler<
            CoreWindow^, CoreWindowEventArgs^>(this, &ProbeApp::OnClosed);
        window->PointerMoved += ref new Windows::Foundation::TypedEventHandler<
            CoreWindow^, PointerEventArgs^>(this, &ProbeApp::OnPointerMoved);
        window->PointerPressed += ref new Windows::Foundation::TypedEventHandler<
            CoreWindow^, PointerEventArgs^>(this, &ProbeApp::OnPointerPressed);
        window->PointerReleased += ref new Windows::Foundation::TypedEventHandler<
            CoreWindow^, PointerEventArgs^>(this, &ProbeApp::OnPointerReleased);
        window->PointerWheelChanged += ref new Windows::Foundation::TypedEventHandler<
            CoreWindow^, PointerEventArgs^>(this, &ProbeApp::OnPointerWheelChanged);
        window->KeyDown += ref new Windows::Foundation::TypedEventHandler<
            CoreWindow^, KeyEventArgs^>(this, &ProbeApp::OnKeyDown);
        try {
            auto mouse = MouseDevice::GetForCurrentView();
            if (mouse != nullptr) {
                mouse->MouseMoved += ref new Windows::Foundation::TypedEventHandler<
                    MouseDevice^, MouseEventArgs^>(this, &ProbeApp::OnMouseDeviceMoved);
            }
        } catch (...) {}
    }

    virtual void Load(String^ /*entryPoint*/) {}

    virtual void Run() {
        // Immediate Activate() before any heavy init — required to survive Xbox tile launch!
        CoreWindow^ win = m_window.Get();
        if (win != nullptr) {
            win->Activate();
        }

        // Keep Xbox TV bright & prevent screen dim/sleep during long probe sessions.
        try {
            m_displayRequest = ref new DisplayRequest();
            m_displayRequest->RequestActive();
        } catch (...) {}

        xbprobe::InstallCrashHandler();
        auto paths = xbprobe::UwpGetPaths();
        xbprobe::InitFileLogging(paths.local_folder);
        xbprobe::LogInfo("boot", "xbox-probe starting version=" + paths.package_version);

        InitD3D11();

        xbprobe::HttpProbeServer server;
        if (!server.Start(8765)) {
            xbprobe::LogError("boot", "Failed to start HTTP probe server on :8765");
        }

        auto dispatcher = win->Dispatcher;
        while (!m_closed) {
            dispatcher->ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
            PollGamepadLogScroll();
            RenderHeartbeat();
            Sleep(33); // ~30 Hz idle heartbeat; zero CPU contention with probes
        }

        server.Stop();
        try {
            if (m_displayRequest != nullptr) m_displayRequest->RequestRelease();
        } catch (...) {}
    }

    virtual void Uninitialize() {}

private:
    void OnActivated(CoreApplicationView^ /*sender*/, IActivatedEventArgs^ /*args*/) {
        CoreWindow^ win = m_window.Get();
        if (win != nullptr) {
            win->Activate();
        }
    }

    void OnAppMemoryUsageLimitChanging(Platform::Object^, AppMemoryUsageLimitChangingEventArgs^ args) {
        xbprobe::g_limit_change_count.fetch_add(1);
        xbprobe::g_limit_change_old_bytes.store(args->OldLimit);
        xbprobe::g_limit_change_new_bytes.store(args->NewLimit);
        xbprobe::g_limit_change_qpc_us.store(static_cast<uint64_t>(xbprobe::QpcNowUs()));
        xbprobe::LogInfo("lifecycle", "memory-limit-changing old=" + std::to_string(args->OldLimit) +
            " new=" + std::to_string(args->NewLimit));
    }

    void OnEnteredBackground(Platform::Object^, EnteredBackgroundEventArgs^) {
        xbprobe::g_entered_background_count.fetch_add(1);
        xbprobe::g_entered_background_qpc_us.store(static_cast<uint64_t>(xbprobe::QpcNowUs()));
        xbprobe::LogInfo("lifecycle", "entered-background");
    }

    void OnLeavingBackground(Platform::Object^, LeavingBackgroundEventArgs^) {
        xbprobe::g_leaving_background_count.fetch_add(1);
        xbprobe::g_leaving_background_qpc_us.store(static_cast<uint64_t>(xbprobe::QpcNowUs()));
        xbprobe::LogInfo("lifecycle", "leaving-background");
    }

    void OnClosed(CoreWindow^ /*sender*/, CoreWindowEventArgs^ /*args*/) {
        m_closed = true;
    }

    void RecordPointer(PointerEventArgs^ args, int event_kind) {
        xbprobe::g_mouse_core_events.fetch_add(1);
        auto device_type = args->CurrentPoint->PointerDevice->PointerDeviceType;
        switch (device_type) {
            case PointerDeviceType::Mouse: xbprobe::g_mouse_core_mouse_events.fetch_add(1); break;
            case PointerDeviceType::Touch: xbprobe::g_mouse_core_touch_events.fetch_add(1); break;
            case PointerDeviceType::Pen: xbprobe::g_mouse_core_pen_events.fetch_add(1); break;
        }
        if (event_kind == 0) xbprobe::g_mouse_core_move_events.fetch_add(1);
        if (event_kind == 1) xbprobe::g_mouse_core_pressed_events.fetch_add(1);
        if (event_kind == 2) xbprobe::g_mouse_core_released_events.fetch_add(1);
        if (event_kind == 3) {
            xbprobe::g_mouse_core_wheel_events.fetch_add(1);
            const int wheel = args->CurrentPoint->Properties->MouseWheelDelta;
            xbprobe::g_mouse_last_wheel.store(wheel);
            ScrollLog(wheel > 0 ? 3 : -3);
        }
        xbprobe::g_mouse_last_event_qpc.store(static_cast<uint64_t>(xbprobe::QpcNowUs()));
    }

    void ScrollLog(int lines) {
        const size_t count = xbprobe::GetLogLineCount();
        constexpr size_t kVisibleLogLines = 24;
        const size_t max_start = count > kVisibleLogLines ? count - kVisibleLogLines : 0;
        if (m_logStart > max_start) m_logStart = max_start;

        if (lines == 0) {
            m_logFollowTail = true;
            m_logStart = max_start;
            return;
        }

        m_logFollowTail = false;
        const size_t step = static_cast<size_t>((std::abs)(lines));
        if (lines > 0) {
            m_logStart = m_logStart > step ? m_logStart - step : 0;
        } else {
            m_logStart = step > max_start - m_logStart
                ? max_start
                : m_logStart + step;
        }
        if (m_logStart >= max_start) m_logFollowTail = true;
    }

    void OnPointerMoved(CoreWindow^, PointerEventArgs^ args) { RecordPointer(args, 0); }
    void OnPointerPressed(CoreWindow^, PointerEventArgs^ args) { RecordPointer(args, 1); }
    void OnPointerReleased(CoreWindow^, PointerEventArgs^ args) { RecordPointer(args, 2); }
    void OnPointerWheelChanged(CoreWindow^, PointerEventArgs^ args) { RecordPointer(args, 3); }
    void OnKeyDown(CoreWindow^, KeyEventArgs^ args) {
        switch (args->VirtualKey) {
            case Windows::System::VirtualKey::Up: ScrollLog(1); break;
            case Windows::System::VirtualKey::Down: ScrollLog(-1); break;
            case Windows::System::VirtualKey::PageUp: ScrollLog(10); break;
            case Windows::System::VirtualKey::PageDown: ScrollLog(-10); break;
            case Windows::System::VirtualKey::Home: ScrollLog(1000000); break;
            case Windows::System::VirtualKey::End: ScrollLog(0); break;
            case Windows::System::VirtualKey::Escape: ScrollLog(0); break;
            default: break;
        }
    }

    void OnMouseDeviceMoved(MouseDevice^, MouseEventArgs^ args) {
        xbprobe::g_mouse_device_events.fetch_add(1);
        xbprobe::g_mouse_last_delta_x.store(args->MouseDelta.X);
        xbprobe::g_mouse_last_delta_y.store(args->MouseDelta.Y);
        xbprobe::g_mouse_last_event_qpc.store(static_cast<uint64_t>(xbprobe::QpcNowUs()));
    }

    void PollGamepadLogScroll() {
        auto gamepads = Gamepad::Gamepads;
        if (gamepads == nullptr || gamepads->Size == 0) {
            m_gamepadButtons = GamepadButtons::None;
            return;
        }

        const auto reading = gamepads->GetAt(0)->GetCurrentReading();
        const auto buttons = reading.Buttons;
        const uint32_t button_bits = static_cast<uint32_t>(buttons);
        const uint32_t previous_bits = static_cast<uint32_t>(m_gamepadButtons);
        const auto now = GetTickCount64();
        const bool can_repeat = now >= m_nextGamepadScrollMs;
        auto pressed = [button_bits, previous_bits, can_repeat](GamepadButtons button) {
            const uint32_t bit = static_cast<uint32_t>(button);
            return (button_bits & bit) != 0 &&
                (can_repeat || (previous_bits & bit) == 0);
        };

        if (pressed(GamepadButtons::DPadUp)) ScrollLog(1);
        else if (pressed(GamepadButtons::DPadDown)) ScrollLog(-1);
        else if (pressed(GamepadButtons::LeftShoulder)) ScrollLog(10);
        else if (pressed(GamepadButtons::RightShoulder)) ScrollLog(-10);
        else if ((button_bits & static_cast<uint32_t>(GamepadButtons::Y)) != 0 &&
                 (previous_bits & static_cast<uint32_t>(GamepadButtons::Y)) == 0) ScrollLog(0);
        else {
            m_nextGamepadScrollMs = now;
            m_gamepadButtons = buttons;
            return;
        }

        m_nextGamepadScrollMs = now + 140;
        m_gamepadButtons = buttons;
    }

    void InitD3D11() {
        D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1 };
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        HRESULT hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
            &m_device, nullptr, &m_context);
        if (FAILED(hr)) {
            xbprobe::LogError("d3d11", "D3D11CreateDevice failed hr=" + xbprobe::HexU32(static_cast<uint32_t>(hr)));
            return;
        }

        ComPtr<IDXGIDevice3> dxgi_dev;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        if (FAILED(m_device.As(&dxgi_dev)) || FAILED(dxgi_dev->GetAdapter(&adapter)) ||
            FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) {
            return;
        }

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = 1920;
        desc.Height = 1080;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.Scaling = DXGI_SCALING_STRETCH; // Required on Xbox CoreWindow swapchains!

        hr = factory->CreateSwapChainForCoreWindow(
            m_device.Get(), reinterpret_cast<IUnknown*>(m_window.Get()), &desc, nullptr, &m_swapchain);
        if (FAILED(hr)) {
            xbprobe::LogError("d3d11", "CreateSwapChainForCoreWindow failed hr=" + xbprobe::HexU32(static_cast<uint32_t>(hr)));
            return;
        }

        ComPtr<ID3D11Texture2D> backbuffer;
        if (SUCCEEDED(m_swapchain->GetBuffer(0, IID_PPV_ARGS(&backbuffer)))) {
            m_device->CreateRenderTargetView(backbuffer.Get(), nullptr, &m_rtv);
        }

        // Direct2D + DirectWrite HUD for live on-TV status & scrolling log tail
        if (SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf())) &&
            SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                          reinterpret_cast<IUnknown**>(m_dwriteFactory.GetAddressOf())))) {
            ComPtr<ID2D1Device> d2dDev;
            if (SUCCEEDED(m_d2dFactory->CreateDevice(dxgi_dev.Get(), &d2dDev)) &&
                SUCCEEDED(d2dDev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_d2dCtx))) {
                ComPtr<IDXGISurface> surf;
                if (SUCCEEDED(m_swapchain->GetBuffer(0, IID_PPV_ARGS(&surf)))) {
                    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
                        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                    if (SUCCEEDED(m_d2dCtx->CreateBitmapFromDxgiSurface(surf.Get(), &bp, &m_d2dTarget))) {
                        m_d2dCtx->SetTarget(m_d2dTarget.Get());
                    }
                }
                m_d2dCtx->CreateSolidColorBrush(D2D1::ColorF(0.24f, 0.86f, 0.52f, 1.0f), &m_brushGreen);
                m_d2dCtx->CreateSolidColorBrush(D2D1::ColorF(0.85f, 0.93f, 0.97f, 1.0f), &m_brushText);
                m_d2dCtx->CreateSolidColorBrush(D2D1::ColorF(0.45f, 0.65f, 0.78f, 1.0f), &m_brushDim);
                m_d2dCtx->CreateSolidColorBrush(D2D1::ColorF(0.05f, 0.13f, 0.19f, 0.92f), &m_brushPanel);
                m_dwriteFactory->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_BOLD,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 34.0f, L"en-us", &m_fmtTitle);
                m_dwriteFactory->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 22.0f, L"en-us", &m_fmtBody);
            }
        }
        auto paths = xbprobe::UwpGetPaths();
        m_version = paths.package_version;
        for (const auto& h : xbprobe::UwpGetHostNames()) {
            if (h.type == 1 && h.canonical_name != "127.0.0.1") { m_lanIp = h.canonical_name; break; }
        }
    }

    void RenderHeartbeat() {
        if (!m_context || !m_rtv || !m_swapchain) return;
        uint64_t age = GetTickCount64() - xbprobe::g_last_probe_ms.load();
        float pulse = (age < 800) ? (1.0f - static_cast<float>(age) / 800.0f) : 0.0f;
        float color[4] = {
            0.032f + 0.025f * pulse,
            0.075f + 0.18f * pulse,
            0.115f + 0.07f * pulse,
            1.0f
        };
        m_context->OMSetRenderTargets(1, m_rtv.GetAddressOf(), nullptr);
        m_context->ClearRenderTargetView(m_rtv.Get(), color);

        if (m_d2dCtx && m_d2dTarget && m_fmtTitle && m_fmtBody) {
            auto mem = xbprobe::UwpGetMemoryStats();
            double used_mb = mem.usage_bytes / (1024.0 * 1024.0);
            double lim_mb = mem.limit_bytes / (1024.0 * 1024.0);
            const char* mode_str = (lim_mb >= 4000.0) ? "GAME MODE" : "APP MODE";

            char hdrBuf[256];
            std::snprintf(hdrBuf, sizeof(hdrBuf),
                "XBOX UWP PROBE v%s  |  http://%s:8765  |  %s  |  RAM: %.1f / %.0f MB  |  UP: %llus",
                m_version.c_str(), m_lanIp.empty() ? "0.0.0.0" : m_lanIp.c_str(),
                mode_str, used_mb, lim_mb, static_cast<unsigned long long>(xbprobe::GetUptimeMs() / 1000));
            std::wstring wHdr = xbprobe::Utf8ToWide(hdrBuf);

            constexpr size_t kVisibleLogLines = 24;
            const size_t log_count = xbprobe::GetLogLineCount();
            const size_t max_log_start = log_count > kVisibleLogLines ? log_count - kVisibleLogLines : 0;
            if (m_logFollowTail) m_logStart = max_log_start;
            if (m_logStart > max_log_start) m_logStart = max_log_start;
            auto lines = xbprobe::GetLogLines(m_logStart, kVisibleLogLines);
            std::string body;
            body.reserve(4096);
            for (const auto& ln : lines) {
                body += ln;
                body += "\n";
            }
            char logStatusBuf[96];
            if (m_logFollowTail) {
                std::snprintf(logStatusBuf, sizeof(logStatusBuf),
                    "LOG  |  FOLLOW TAIL  |  %zu entries  |  Pad Up/Down: scroll  LB/RB: page  Y: tail", log_count);
            } else {
                std::snprintf(logStatusBuf, sizeof(logStatusBuf),
                    "LOG  |  lines %zu-%zu of %zu  |  End = follow",
                    m_logStart + 1, m_logStart + lines.size(), log_count);
            }
            std::wstring wLogStatus = xbprobe::Utf8ToWide(logStatusBuf);

            auto mouse = xbprobe::UwpGetMouseStats();
            auto paths = xbprobe::UwpGetPaths();
            char mouseBuf[768];
            std::snprintf(mouseBuf, sizeof(mouseBuf),
                "MOUSE INPUT  |  package: %s  |  %s\n"
                "CoreWindow: total=%llu mouse=%llu move=%llu press=%llu release=%llu wheel=%llu (delta=%d)  |  touch=%llu pen=%llu\n"
                "MouseDevice: move=%llu last=(%d,%d)  |  last event: %s",
                paths.package_family_name.c_str(),
                (mouse.core_mouse_events > 0 || mouse.mouse_device_events > 0) ? "RECEIVED" : "WAITING / BLOCKED",
                static_cast<unsigned long long>(mouse.core_pointer_events),
                static_cast<unsigned long long>(mouse.core_mouse_events),
                static_cast<unsigned long long>(mouse.core_move_events),
                static_cast<unsigned long long>(mouse.core_pressed_events),
                static_cast<unsigned long long>(mouse.core_released_events),
                static_cast<unsigned long long>(mouse.core_wheel_events),
                mouse.last_wheel_delta,
                static_cast<unsigned long long>(mouse.core_touch_events),
                static_cast<unsigned long long>(mouse.core_pen_events),
                static_cast<unsigned long long>(mouse.mouse_device_events),
                mouse.last_mouse_delta_x,
                mouse.last_mouse_delta_y,
                mouse.last_event_age_ms < 0 ? "never" : "see live counters");
            std::wstring wBody = xbprobe::Utf8ToWide(body);
            std::wstring wMouse = xbprobe::Utf8ToWide(mouseBuf);

            m_d2dCtx->BeginDraw();
            // Header bar
            m_d2dCtx->FillRectangle(D2D1::RectF(48.0f, 36.0f, 1872.0f, 108.0f), m_brushPanel.Get());
            m_d2dCtx->DrawRectangle(D2D1::RectF(48.0f, 36.0f, 1872.0f, 108.0f), m_brushGreen.Get(), 2.0f);
            m_d2dCtx->DrawText(wHdr.c_str(), static_cast<UINT32>(wHdr.size()), m_fmtTitle.Get(),
                               D2D1::RectF(68.0f, 48.0f, 1852.0f, 100.0f), m_brushGreen.Get());

            // Live benchmark panel (right) shrinks the log console when active.
            auto hud = xbprobe::HudGet();
            float logRight = hud.active ? 940.0f : 1872.0f;
            if (hud.active) {
                const float L = 960.0f, R = 1872.0f;
                m_d2dCtx->FillRectangle(D2D1::RectF(L, 128.0f, R, 1032.0f), m_brushPanel.Get());
                m_d2dCtx->DrawRectangle(D2D1::RectF(L, 128.0f, R, 1032.0f), m_brushGreen.Get(), 2.0f);
                std::wstring wt = xbprobe::Utf8ToWide(hud.title);
                m_d2dCtx->DrawText(wt.c_str(), static_cast<UINT32>(wt.size()), m_fmtTitle.Get(),
                                   D2D1::RectF(L + 20, 140.0f, R - 20, 190.0f), m_brushGreen.Get());
                float y = 204.0f;
                for (const auto& b : hud.bars) {
                    double v = b.value < 0 ? 0 : (b.value > 1 ? 1 : b.value);
                    std::wstring wl = xbprobe::Utf8ToWide(b.label + "  " + b.text);
                    m_d2dCtx->DrawText(wl.c_str(), static_cast<UINT32>(wl.size()), m_fmtBody.Get(),
                                       D2D1::RectF(L + 20, y, R - 20, y + 28), m_brushText.Get());
                    y += 30;
                    m_d2dCtx->DrawRectangle(D2D1::RectF(L + 20, y, R - 20, y + 18), m_brushDim.Get(), 1.0f);
                    m_d2dCtx->FillRectangle(D2D1::RectF(L + 22, y + 2, L + 22 + static_cast<float>(v) * (R - L - 44), y + 16), m_brushGreen.Get());
                    y += 30;
                }
                std::string txt;
                for (const auto& ln : hud.lines) { txt += ln; txt += "\n"; }
                std::wstring wtxt = xbprobe::Utf8ToWide(txt);
                m_d2dCtx->DrawText(wtxt.c_str(), static_cast<UINT32>(wtxt.size()), m_fmtBody.Get(),
                                   D2D1::RectF(L + 20, y + 8, R - 20, 1016.0f), m_brushText.Get());
            }

            // Permanent mouse telemetry strip remains visible during every probe.
            m_d2dCtx->FillRectangle(D2D1::RectF(48.0f, 128.0f, logRight, 250.0f), m_brushPanel.Get());
            m_d2dCtx->DrawRectangle(D2D1::RectF(48.0f, 128.0f, logRight, 250.0f), m_brushGreen.Get(), 1.5f);
            m_d2dCtx->DrawText(wMouse.c_str(), static_cast<UINT32>(wMouse.size()), m_fmtBody.Get(),
                               D2D1::RectF(68.0f, 140.0f, logRight - 20.0f, 240.0f), m_brushText.Get());

            // Live scrolling log console
            m_d2dCtx->FillRectangle(D2D1::RectF(48.0f, 262.0f, logRight, 1032.0f), m_brushPanel.Get());
            m_d2dCtx->DrawRectangle(D2D1::RectF(48.0f, 262.0f, logRight, 1032.0f), m_brushDim.Get(), 1.5f);
            m_d2dCtx->DrawText(wLogStatus.c_str(), static_cast<UINT32>(wLogStatus.size()), m_fmtBody.Get(),
                               D2D1::RectF(68.0f, 274.0f, logRight - 20.0f, 302.0f), m_brushGreen.Get());
            m_d2dCtx->DrawText(wBody.c_str(), static_cast<UINT32>(wBody.size()), m_fmtBody.Get(),
                               D2D1::RectF(68.0f, 310.0f, logRight - 20.0f, 1016.0f), m_brushText.Get());
            m_d2dCtx->EndDraw();
        }

        m_swapchain->Present(1, 0);
    }

    Platform::Agile<CoreWindow> m_window;
    DisplayRequest^ m_displayRequest = nullptr;
    bool m_closed = false;
    bool m_logFollowTail = true;
    size_t m_logStart = 0;
    uint64_t m_nextGamepadScrollMs = 0;
    GamepadButtons m_gamepadButtons = GamepadButtons::None;
    std::string m_version;
    std::string m_lanIp;
    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    ComPtr<IDXGISwapChain1> m_swapchain;
    ComPtr<ID3D11RenderTargetView> m_rtv;
    ComPtr<ID2D1Factory1> m_d2dFactory;
    ComPtr<ID2D1DeviceContext> m_d2dCtx;
    ComPtr<ID2D1Bitmap1> m_d2dTarget;
    ComPtr<ID2D1SolidColorBrush> m_brushGreen;
    ComPtr<ID2D1SolidColorBrush> m_brushText;
    ComPtr<ID2D1SolidColorBrush> m_brushDim;
    ComPtr<ID2D1SolidColorBrush> m_brushPanel;
    ComPtr<IDWriteFactory> m_dwriteFactory;
    ComPtr<IDWriteTextFormat> m_fmtTitle;
    ComPtr<IDWriteTextFormat> m_fmtBody;
};

ref class ProbeAppSource sealed : public IFrameworkViewSource {
public:
    virtual IFrameworkView^ CreateView() { return ref new ProbeApp(); }
};

[MTAThread]
int main(Array<String^>^) {
    auto source = ref new ProbeAppSource();
    CoreApplication::Run(source);
    return 0;
}
