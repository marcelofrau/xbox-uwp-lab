#include "probe_common.hpp"
#include "uwp_bridge.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <roapi.h>
#include <winstring.h>

#include <algorithm>
#include <cctype>
#include <sstream>
#include <string>
#include <vector>

namespace xbprobe {

namespace {

std::string ToLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

struct ExportWalkCtx {
    HMODULE mod = nullptr;
    std::string filter_low;
    size_t max_count = 200;
    std::vector<std::string> names;
    size_t total_exports = 0;
};

void WalkPeExportsThunk(void* p) {
    auto* ctx = static_cast<ExportWalkCtx*>(p);
    auto* base = reinterpret_cast<const uint8_t*>(ctx->mod);
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (dir.VirtualAddress == 0 || dir.Size == 0) return;
    auto* exp = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + dir.VirtualAddress);
    ctx->total_exports = exp->NumberOfNames;
    auto* name_rvas = reinterpret_cast<const uint32_t*>(base + exp->AddressOfNames);
    for (DWORD i = 0; i < exp->NumberOfNames; ++i) {
        const char* nm = reinterpret_cast<const char*>(base + name_rvas[i]);
        if (!nm) continue;
        std::string s(nm);
        if (ctx->filter_low.empty() || ToLower(s).find(ctx->filter_low) != std::string::npos) {
            if (ctx->names.size() < ctx->max_count) {
                ctx->names.push_back(std::move(s));
            }
        }
    }
}

} // namespace

std::string HandleApiProbe(const std::string& body) {
    std::string dll = JsonGetString(body, "dll", "");
    std::string dump_exports = JsonGetString(body, "dump_exports", "");
    std::string filter = JsonGetString(body, "filter", "");
    int64_t limit = JsonGetInt(body, "limit", 200);
    if (limit < 1) limit = 1;
    if (limit > 2000) limit = 2000;

    auto exports_req = JsonGetStringArray(body, "exports");
    auto winrt_req = JsonGetStringArray(body, "winrt_classes");

    std::ostringstream os;
    os << "{\"ok\":true";

    // 1. Specific DLL + GetProcAddress checks
    if (!dll.empty()) {
        std::wstring wdll = Utf8ToWide(dll);
        bool via_packaged = false;
        HMODULE mod = GetModuleHandleW(wdll.c_str());
        if (!mod) {
            mod = LoadPackagedLibrary(wdll.c_str(), 0);
            via_packaged = (mod != nullptr);
        }
        DWORD err = mod ? 0 : GetLastError();
        os << ",\"dll\":{\"name\":\"" << JsonEscape(dll) << "\""
           << ",\"loaded\":" << (mod ? "true" : "false")
           << ",\"via_packaged\":" << (via_packaged ? "true" : "false")
           << ",\"base\":\"" << HexU64(reinterpret_cast<uintptr_t>(mod)) << "\""
           << ",\"last_error\":" << err
           << ",\"exports\":{";
        for (size_t i = 0; i < exports_req.size(); ++i) {
            if (i > 0) os << ',';
            FARPROC fp = mod ? GetProcAddress(mod, exports_req[i].c_str()) : nullptr;
            os << "\"" << JsonEscape(exports_req[i]) << "\":\""
               << HexU64(reinterpret_cast<uintptr_t>(fp)) << "\"";
        }
        os << "}}";
    }

    // 2. In-memory PE Export Table walker
    if (!dump_exports.empty()) {
        std::wstring wdll = Utf8ToWide(dump_exports);
        HMODULE mod = GetModuleHandleW(wdll.c_str());
        if (!mod) mod = LoadPackagedLibrary(wdll.c_str(), 0);
        ExportWalkCtx wctx{mod, ToLower(filter), static_cast<size_t>(limit), {}, 0};
        uint32_t seh_exc = 0;
        bool walked = mod && RunSehed(WalkPeExportsThunk, &wctx, &seh_exc);
        os << ",\"pe_exports\":{\"dll\":\"" << JsonEscape(dump_exports) << "\""
           << ",\"loaded\":" << (mod ? "true" : "false")
           << ",\"walked\":" << (walked ? "true" : "false")
           << ",\"seh_exception\":\"" << HexU32(seh_exc) << "\""
           << ",\"total_exports\":" << wctx.total_exports
           << ",\"filter\":\"" << JsonEscape(filter) << "\""
           << ",\"matched\":[";
        for (size_t i = 0; i < wctx.names.size(); ++i) {
            if (i > 0) os << ',';
            os << "\"" << JsonEscape(wctx.names[i]) << "\"";
        }
        os << "]}";
    }

    // 3. WinRT RoGetActivationFactory checks
    if (!winrt_req.empty()) {
        os << ",\"winrt_classes\":[";
        for (size_t i = 0; i < winrt_req.size(); ++i) {
            if (i > 0) os << ',';
            std::wstring wcls = Utf8ToWide(winrt_req[i]);
            HSTRING hs = nullptr;
            HRESULT hr = WindowsCreateString(wcls.c_str(), static_cast<UINT32>(wcls.size()), &hs);
            IInspectable* factory = nullptr;
            if (SUCCEEDED(hr)) {
                hr = RoGetActivationFactory(hs, IID_PPV_ARGS(&factory));
                if (factory) factory->Release();
                WindowsDeleteString(hs);
            }
            os << "{\"class\":\"" << JsonEscape(winrt_req[i]) << "\""
               << ",\"available\":" << (SUCCEEDED(hr) ? "true" : "false")
               << ",\"hr\":\"" << HexU32(static_cast<uint32_t>(hr)) << "\"}";
        }
        os << "]";
    }

    os << "}";
    return os.str();
}

std::string HandlePackageManagerProbe() {
    auto r = UwpProbePackageManager();
    std::ostringstream os;
    os << "{\"ok\":true"
       << ",\"constructed\":" << (r.constructed ? "true" : "false")
       << ",\"construct_hr\":\"" << HexU32(static_cast<uint32_t>(r.construct_hr)) << "\""
       << ",\"find_for_user_ok\":" << (r.find_for_user_ok ? "true" : "false")
       << ",\"find_for_user_hr\":\"" << HexU32(static_cast<uint32_t>(r.find_for_user_hr)) << "\""
       << ",\"find_for_user_count\":" << r.find_for_user_count
       << ",\"find_all_ok\":" << (r.find_all_ok ? "true" : "false")
       << ",\"find_all_hr\":\"" << HexU32(static_cast<uint32_t>(r.find_all_hr)) << "\""
       << ",\"find_all_count\":" << r.find_all_count
       << ",\"detail\":\"" << JsonEscape(r.detail) << "\""
       << ",\"sample_names\":[";
    for (size_t i = 0; i < r.sample_names.size(); ++i) {
        if (i > 0) os << ',';
        os << "\"" << JsonEscape(r.sample_names[i]) << "\"";
    }
    os << "]}";
    return os.str();
}

std::string HandlePackageManagerOpsProbe() {
    auto r = UwpProbePackageManagerOps();
    std::ostringstream os;
    os << "{\"ok\":true"
       << ",\"add_package\":{\"hr\":\"" << HexU32(static_cast<uint32_t>(r.add_hr)) << "\""
       << ",\"ext_hr\":\"" << HexU32(static_cast<uint32_t>(r.add_ext_hr)) << "\""
       << ",\"error\":\"" << JsonEscape(r.add_error) << "\"}"
       << ",\"remove_package\":{\"hr\":\"" << HexU32(static_cast<uint32_t>(r.remove_hr)) << "\""
       << ",\"ext_hr\":\"" << HexU32(static_cast<uint32_t>(r.remove_ext_hr)) << "\""
       << ",\"error\":\"" << JsonEscape(r.remove_error) << "\"}"
       << ",\"app_list_entries\":{\"hr\":\"" << HexU32(static_cast<uint32_t>(r.entries_hr)) << "\""
       << ",\"count\":" << r.launchable_entries << "}}";
    return os.str();
}

std::string HandlePackageInstall(const std::string& body) {
    std::string uri = JsonGetString(body, "uri", "");
    if (uri.empty()) return "{\"ok\":false,\"error\":\"missing_uri\"}";
    auto r = UwpAddPackage(uri);
    std::ostringstream os;
    os << "{\"ok\":" << (r.ok ? "true" : "false")
       << ",\"uri\":\"" << JsonEscape(uri) << "\""
       << ",\"hr\":\"" << HexU32(static_cast<uint32_t>(r.hr)) << "\""
       << ",\"ext_hr\":\"" << HexU32(static_cast<uint32_t>(r.ext_hr)) << "\""
       << ",\"elapsed_ms\":" << r.elapsed_ms
       << ",\"error\":\"" << JsonEscape(r.error) << "\"}";
    return os.str();
}

std::string HandlePackageRemove(const std::string& body) {
    std::string fn = JsonGetString(body, "full_name", "");
    if (fn.empty()) return "{\"ok\":false,\"error\":\"missing_full_name\"}";
    auto r = UwpRemovePackage(fn);
    std::ostringstream os;
    os << "{\"ok\":" << (r.ok ? "true" : "false")
       << ",\"full_name\":\"" << JsonEscape(fn) << "\""
       << ",\"hr\":\"" << HexU32(static_cast<uint32_t>(r.hr)) << "\""
       << ",\"ext_hr\":\"" << HexU32(static_cast<uint32_t>(r.ext_hr)) << "\""
       << ",\"elapsed_ms\":" << r.elapsed_ms
       << ",\"error\":\"" << JsonEscape(r.error) << "\"}";
    return os.str();
}

} // namespace xbprobe
