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

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>

using namespace Platform;
using namespace Windows::ApplicationModel;
using namespace Windows::ApplicationModel::Activation;
using namespace Windows::ApplicationModel::Core;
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
std::atomic<uint64_t> g_last_probe_ms{0};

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
        s.usage_level = static_cast<int>(MemoryManager::AppMemoryUsageLevel);
    } catch (...) {}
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
    }

    virtual void SetWindow(CoreWindow^ window) {
        m_window = window;
        window->Closed += ref new Windows::Foundation::TypedEventHandler<
            CoreWindow^, CoreWindowEventArgs^>(this, &ProbeApp::OnClosed);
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

    void OnClosed(CoreWindow^ /*sender*/, CoreWindowEventArgs^ /*args*/) {
        m_closed = true;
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

            auto lines = xbprobe::GetRecentLogLines(28);
            std::string body;
            body.reserve(4096);
            for (const auto& ln : lines) {
                body += ln;
                body += "\n";
            }
            std::wstring wBody = xbprobe::Utf8ToWide(body);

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

            // Live scrolling log console
            m_d2dCtx->FillRectangle(D2D1::RectF(48.0f, 128.0f, logRight, 1032.0f), m_brushPanel.Get());
            m_d2dCtx->DrawRectangle(D2D1::RectF(48.0f, 128.0f, logRight, 1032.0f), m_brushDim.Get(), 1.5f);
            m_d2dCtx->DrawText(wBody.c_str(), static_cast<UINT32>(wBody.size()), m_fmtBody.Get(),
                               D2D1::RectF(68.0f, 144.0f, logRight - 20.0f, 1016.0f), m_brushText.Get());
            m_d2dCtx->EndDraw();
        }

        m_swapchain->Present(1, 0);
    }

    Platform::Agile<CoreWindow> m_window;
    DisplayRequest^ m_displayRequest = nullptr;
    bool m_closed = false;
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
