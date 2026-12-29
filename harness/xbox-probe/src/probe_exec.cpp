#include "probe_common.hpp"
#include "uwp_bridge.hpp"
#include "../include/xbox_probe_abi.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <fileapifromapp.h>
#include <memoryapi.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace xbprobe {

namespace {

// ---------------------------------------------------------------------------
// Host API table exposed to dynamic x64 snippets & uploaded compiled DLLs
// ---------------------------------------------------------------------------

void HostLogInfo(const char* tag, const char* msg) {
    LogInfo(tag ? tag : "mod", msg ? msg : "");
}

void HostLogError(const char* tag, const char* msg) {
    LogError(tag ? tag : "mod", msg ? msg : "");
}

double HostQpcNowUs() { return QpcNowUs(); }

uint64_t HostMemUsage() { return UwpGetMemoryStats().usage_bytes; }
uint64_t HostMemLimit() { return UwpGetMemoryStats().limit_bytes; }

const char* HostLocalFolder() {
    static std::string s = UwpGetPaths().local_folder;
    return s.c_str();
}

const char* HostTempFolder() {
    static std::string s = UwpGetPaths().temp_folder;
    return s.c_str();
}

void* HostGetModuleHandleW(const wchar_t* name) {
    return reinterpret_cast<void*>(GetModuleHandleW(name));
}

void* HostGetProcAddress(void* mod, const char* proc) {
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(mod), proc));
}

void* HostLoadPackagedLibrary(const wchar_t* name, uint32_t flags) {
    return reinterpret_cast<void*>(LoadPackagedLibrary(name, flags));
}

void* HostVirtualAllocFromApp(void* addr, size_t size, uint32_t alloc_type, uint32_t protect) {
    return VirtualAllocFromApp(addr, size, alloc_type, protect);
}

int HostVirtualProtectFromApp(void* addr, size_t size, uint32_t new_protect, uint32_t* old_protect) {
    ULONG old_p = 0;
    BOOL ok = VirtualProtectFromApp(addr, size, new_protect, &old_p);
    if (old_protect) *old_protect = static_cast<uint32_t>(old_p);
    return ok ? 1 : 0;
}

int HostVirtualFree(void* addr, size_t size, uint32_t free_type) {
    return VirtualFree(addr, size, free_type) ? 1 : 0;
}

void* HostCreateFileMappingFromApp(void* file_handle, void* sec_attr, uint32_t page_protect, uint64_t max_size, const wchar_t* name) {
    return CreateFileMappingFromApp(
        reinterpret_cast<HANDLE>(file_handle),
        reinterpret_cast<PSECURITY_ATTRIBUTES>(sec_attr),
        page_protect,
        max_size,
        name);
}

void* HostMapViewOfFileFromApp(void* mapping, uint32_t access, uint64_t offset, size_t num_bytes) {
    return MapViewOfFileFromApp(reinterpret_cast<HANDLE>(mapping), access, offset, num_bytes);
}

int HostUnmapViewOfFile(const void* base_addr) {
    return UnmapViewOfFile(base_addr) ? 1 : 0;
}

const XboxProbeHostApi* GetHostApi() {
    static const XboxProbeHostApi api = {
        XBOX_PROBE_HOST_ABI_VERSION,
        static_cast<uint32_t>(sizeof(XboxProbeHostApi)),
        HostLogInfo,
        HostLogError,
        HostQpcNowUs,
        HostMemUsage,
        HostMemLimit,
        HostLocalFolder,
        HostTempFolder,
        HostGetModuleHandleW,
        HostGetProcAddress,
        HostLoadPackagedLibrary,
        HostVirtualAllocFromApp,
        HostVirtualProtectFromApp,
        HostVirtualFree,
        HostCreateFileMappingFromApp,
        HostMapViewOfFileFromApp,
        HostUnmapViewOfFile,
    };
    return &api;
}

// ---------------------------------------------------------------------------
// Base64 & Hex utilities (zero external dependencies)
// ---------------------------------------------------------------------------

std::vector<uint8_t> Base64Decode(const std::string& in) {
    static const int8_t T[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    std::vector<uint8_t> out;
    out.reserve((in.size() * 3) / 4);
    int val = 0, valb = -8;
    for (unsigned char c : in) {
        if (c == '=') break;
        int8_t d = T[c];
        if (d == -1) continue;
        val = (val << 6) + d;
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

std::string Base64Encode(const uint8_t* data, size_t len) {
    static const char* B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    int val = 0, valb = -6;
    for (size_t i = 0; i < len; ++i) {
        val = (val << 8) + data[i];
        valb += 8;
        while (valb >= 0) {
            out.push_back(B64[(val >> valb) & 0x3F]);
            valb -= 6;
        }
    }
    if (valb > -6) out.push_back(B64[((val << 8) >> (valb + 8)) & 0x3F]);
    while (out.size() % 4) out.push_back('=');
    return out;
}

std::string BytesToHex(const uint8_t* data, size_t len, size_t max_bytes = 512) {
    static const char* H = "0123456789abcdef";
    size_t n = std::min(len, max_bytes);
    std::string out;
    out.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        out.push_back(H[(data[i] >> 4) & 0xF]);
        out.push_back(H[data[i] & 0xF]);
    }
    return out;
}

std::string ExtractPrintableCString(const uint8_t* data, size_t len, size_t max_len = 4096) {
    size_t n = std::min(len, max_len);
    size_t end = 0;
    while (end < n && data[end] != 0) ++end;
    std::string out;
    out.reserve(end);
    for (size_t i = 0; i < end; ++i) {
        unsigned char c = data[i];
        if (c == '\n' || c == '\r' || c == '\t' || (c >= 0x20 && c <= 0x7E) || c >= 0x80) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('.');
        }
    }
    return out;
}

std::string QueryGetParam(const std::string& query, const std::string& key, const std::string& def = "") {
    size_t pos = 0;
    while (pos < query.size()) {
        size_t amp = query.find('&', pos);
        std::string pair = (amp == std::string::npos) ? query.substr(pos) : query.substr(pos, amp - pos);
        size_t eq = pair.find('=');
        if (eq != std::string::npos && pair.substr(0, eq) == key) {
            return pair.substr(eq + 1);
        }
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return def;
}

HMODULE ResolveDllDynamic(const std::string& dll_name, bool allow_load_packaged = true) {
    std::wstring w = Utf8ToWide(dll_name);
    HMODULE h = GetModuleHandleW(w.c_str());
    if (h) return h;
    if (allow_load_packaged) {
        h = LoadPackagedLibrary(w.c_str(), 0);
        if (h) return h;
    }
    // Dynamic LoadLibraryExW lookup (present in kernelbase.dll on Xbox OS 26100).
    HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
    if (kb) {
        using LoadLibExWFn = HMODULE(WINAPI*)(LPCWSTR, HANDLE, DWORD);
        auto fn = reinterpret_cast<LoadLibExWFn>(GetProcAddress(kb, "LoadLibraryExW"));
        if (fn) {
            h = fn(w.c_str(), nullptr, 0);
            if (h) return h;
        }
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Loaded Module Registry (both native LoadLibraryExW & in-memory PE64 loader)
// ---------------------------------------------------------------------------

struct LoadedModule {
    std::string name;
    std::string loader; // "memory_pe64" or "native_loadlibrary"
    uint8_t* base = nullptr;
    size_t image_size = 0;
    HMODULE native_handle = nullptr;
    PRUNTIME_FUNCTION pdata_table = nullptr;
    uint32_t pdata_count = 0;
    uint32_t entry_rva = 0;
    bool dllmain_called = false;
    bool dllmain_ok = false;
    uint32_t relocs_applied = 0;
    uint32_t imports_resolved = 0;
    std::vector<std::string> exports;
};

std::mutex g_mod_mu;
std::map<std::string, LoadedModule> g_modules;

std::vector<std::string> EnumeratePeExports(const uint8_t* base) {
    std::vector<std::string> names;
    if (!base) return names;
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return names;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return names;
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (dir.VirtualAddress == 0 || dir.Size == 0) return names;
    auto* exp = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + dir.VirtualAddress);
    auto* name_rvas = reinterpret_cast<const uint32_t*>(base + exp->AddressOfNames);
    for (uint32_t i = 0; i < exp->NumberOfNames; ++i) {
        const char* s = reinterpret_cast<const char*>(base + name_rvas[i]);
        if (s && *s) names.emplace_back(s);
    }
    return names;
}

void* FindPeExport(const uint8_t* base, const std::string& target) {
    if (!base) return nullptr;
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (dir.VirtualAddress == 0 || dir.Size == 0) return nullptr;
    auto* exp = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + dir.VirtualAddress);
    auto* name_rvas = reinterpret_cast<const uint32_t*>(base + exp->AddressOfNames);
    auto* ord_table = reinterpret_cast<const uint16_t*>(base + exp->AddressOfNameOrdinals);
    auto* func_rvas = reinterpret_cast<const uint32_t*>(base + exp->AddressOfFunctions);
    for (uint32_t i = 0; i < exp->NumberOfNames; ++i) {
        const char* s = reinterpret_cast<const char*>(base + name_rvas[i]);
        if (s && target == s) {
            uint16_t ord = ord_table[i];
            uint32_t rva = func_rvas[ord];
            return const_cast<uint8_t*>(base + rva);
        }
    }
    return nullptr;
}

void UnloadModuleLocked(LoadedModule& m) {
    if (m.loader == "native_loadlibrary") {
        if (m.native_handle) {
            FreeLibrary(m.native_handle);
            m.native_handle = nullptr;
        }
        return;
    }
    if (m.base) {
        if (m.dllmain_called && m.entry_rva != 0) {
            struct DetachCtx {
                uint8_t* base;
                uint32_t entry_rva;
            } dctx{m.base, m.entry_rva};
            uint32_t exc = 0;
            RunSehed([](void* p) {
                auto* c = static_cast<DetachCtx*>(p);
                using DllMainFn = BOOL(WINAPI*)(HINSTANCE, DWORD, LPVOID);
                auto fn = reinterpret_cast<DllMainFn>(c->base + c->entry_rva);
                fn(reinterpret_cast<HINSTANCE>(c->base), DLL_PROCESS_DETACH, nullptr);
            }, &dctx, &exc);
        }
        if (m.pdata_table) {
            RtlDeleteFunctionTable(m.pdata_table);
            m.pdata_table = nullptr;
        }
        VirtualFree(m.base, 0, MEM_RELEASE);
        m.base = nullptr;
    }
}

bool LoadPe64InMemory(
    const std::string& name,
    const uint8_t* raw,
    size_t raw_size,
    bool skip_dllmain,
    LoadedModule& out_mod,
    std::string& err_out) {

    if (raw_size < sizeof(IMAGE_DOS_HEADER) + sizeof(IMAGE_NT_HEADERS64)) {
        err_out = "image_too_small";
        return false;
    }
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(raw);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        err_out = "invalid_dos_signature";
        return false;
    }
    if (dos->e_lfanew < 0 || static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > raw_size) {
        err_out = "invalid_e_lfanew";
        return false;
    }
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(raw + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) {
        err_out = "invalid_nt_signature";
        return false;
    }
    if (nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        err_out = "not_x64_pe64";
        return false;
    }

    const size_t img_size = nt->OptionalHeader.SizeOfImage;
    const size_t hdr_size = nt->OptionalHeader.SizeOfHeaders;
    if (img_size == 0 || img_size > 64 * 1024 * 1024 || hdr_size > raw_size || hdr_size > img_size) {
        err_out = "invalid_image_or_header_size";
        return false;
    }

    // Allocate RW memory via UWP VirtualAllocFromApp (we transition RX sections via VirtualProtectFromApp).
    uint8_t* base = static_cast<uint8_t*>(VirtualAllocFromApp(
        reinterpret_cast<void*>(nt->OptionalHeader.ImageBase),
        img_size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!base) {
        base = static_cast<uint8_t*>(VirtualAllocFromApp(
            nullptr, img_size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    }
    if (!base) {
        err_out = "VirtualAllocFromApp_failed_err_" + std::to_string(GetLastError());
        return false;
    }

    auto cleanup_fail = [&]() {
        VirtualFree(base, 0, MEM_RELEASE);
    };

    std::memcpy(base, raw, hdr_size);

    const auto* sec = IMAGE_FIRST_SECTION(nt);
    for (uint16_t i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        const auto& s = sec[i];
        if (s.SizeOfRawData == 0) continue;
        if (static_cast<size_t>(s.PointerToRawData) + s.SizeOfRawData > raw_size ||
            static_cast<size_t>(s.VirtualAddress) + s.SizeOfRawData > img_size) {
            err_out = "section_out_of_bounds_" + std::to_string(i);
            cleanup_fail();
            return false;
        }
        std::memcpy(base + s.VirtualAddress, raw + s.PointerToRawData, s.SizeOfRawData);
    }

    // Apply base relocations if loaded away from preferred ImageBase.
    int64_t delta = reinterpret_cast<int64_t>(base) - static_cast<int64_t>(nt->OptionalHeader.ImageBase);
    uint32_t relocs_applied = 0;
    if (delta != 0) {
        const auto& rdir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
        if (rdir.VirtualAddress == 0 || rdir.Size == 0) {
            err_out = "image_relocated_without_reloc_table";
            cleanup_fail();
            return false;
        }
        size_t off = 0;
        while (off + sizeof(IMAGE_BASE_RELOCATION) <= rdir.Size) {
            auto* blk = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(base + rdir.VirtualAddress + off);
            if (blk->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION)) break;
            size_t count = (blk->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(uint16_t);
            auto* entries = reinterpret_cast<const uint16_t*>(blk + 1);
            for (size_t i = 0; i < count; ++i) {
                uint16_t type = entries[i] >> 12;
                uint16_t r_off = entries[i] & 0x0FFF;
                uint8_t* patch_addr = base + blk->VirtualAddress + r_off;
                if (type == IMAGE_REL_BASED_DIR64) {
                    int64_t val = 0;
                    std::memcpy(&val, patch_addr, sizeof(val));
                    val += delta;
                    std::memcpy(patch_addr, &val, sizeof(val));
                    ++relocs_applied;
                } else if (type == IMAGE_REL_BASED_HIGHLOW) {
                    int32_t val = 0;
                    std::memcpy(&val, patch_addr, sizeof(val));
                    val += static_cast<int32_t>(delta);
                    std::memcpy(patch_addr, &val, sizeof(val));
                    ++relocs_applied;
                }
            }
            off += blk->SizeOfBlock;
        }
    }

    // Resolve Import Address Table (IAT).
    uint32_t imports_resolved = 0;
    const auto& idir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (idir.VirtualAddress != 0 && idir.Size != 0) {
        auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + idir.VirtualAddress);
        while (desc->Name != 0) {
            const char* dll_name = reinterpret_cast<const char*>(base + desc->Name);
            HMODULE dep = ResolveDllDynamic(dll_name, true);
            if (!dep) {
                err_out = std::string("unresolved_import_dll:") + dll_name;
                cleanup_fail();
                return false;
            }
            auto* orig_thunk = reinterpret_cast<const IMAGE_THUNK_DATA64*>(
                base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk));
            auto* iat_thunk = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + desc->FirstThunk);
            while (orig_thunk->u1.AddressOfData != 0) {
                FARPROC fn = nullptr;
                if (IMAGE_SNAP_BY_ORDINAL64(orig_thunk->u1.Ordinal)) {
                    fn = GetProcAddress(dep, MAKEINTRESOURCEA(IMAGE_ORDINAL64(orig_thunk->u1.Ordinal)));
                } else {
                    auto* ibn = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + orig_thunk->u1.AddressOfData);
                    fn = GetProcAddress(dep, ibn->Name);
                    if (!fn) {
                        err_out = std::string("unresolved_import_sym:") + dll_name + "!" + ibn->Name;
                        cleanup_fail();
                        return false;
                    }
                }
                if (!fn) {
                    err_out = std::string("unresolved_import_ord:") + dll_name;
                    cleanup_fail();
                    return false;
                }
                iat_thunk->u1.Function = reinterpret_cast<uint64_t>(fn);
                ++imports_resolved;
                ++orig_thunk;
                ++iat_thunk;
            }
            ++desc;
        }
    }

    // Apply per-section page protections (RW -> RX / RO via VirtualProtectFromApp).
    ULONG old_p = 0;
    VirtualProtectFromApp(base, hdr_size, PAGE_READONLY, &old_p);
    for (uint16_t i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        const auto& s = sec[i];
        size_t vsize = std::max<size_t>(s.Misc.VirtualSize, s.SizeOfRawData);
        if (vsize == 0) continue;
        bool exec = (s.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
        bool write = (s.Characteristics & IMAGE_SCN_MEM_WRITE) != 0;
        ULONG prot = PAGE_READONLY;
        if (exec && write) prot = PAGE_EXECUTE_READWRITE;
        else if (exec) prot = PAGE_EXECUTE_READ;
        else if (write) prot = PAGE_READWRITE;
        if (!VirtualProtectFromApp(base + s.VirtualAddress, vsize, prot, &old_p)) {
            if (prot == PAGE_EXECUTE_READWRITE) {
                // Fallback under strict W^X: RX if RWX rejected.
                if (!VirtualProtectFromApp(base + s.VirtualAddress, vsize, PAGE_EXECUTE_READ, &old_p)) {
                    err_out = "VirtualProtectFromApp_RX_failed_sec_" + std::to_string(i) + "_err_" + std::to_string(GetLastError());
                    cleanup_fail();
                    return false;
                }
            } else {
                err_out = "VirtualProtectFromApp_failed_sec_" + std::to_string(i) + "_err_" + std::to_string(GetLastError());
                cleanup_fail();
                return false;
            }
        }
    }
    FlushInstructionCache(GetCurrentProcess(), base, img_size);

    // Register x64 unwind info (.pdata) so SEH and C++ exceptions inside the module work cleanly.
    PRUNTIME_FUNCTION pdata_table = nullptr;
    uint32_t pdata_count = 0;
    const auto& edir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (edir.VirtualAddress != 0 && edir.Size >= sizeof(RUNTIME_FUNCTION)) {
        pdata_table = reinterpret_cast<PRUNTIME_FUNCTION>(base + edir.VirtualAddress);
        pdata_count = edir.Size / sizeof(RUNTIME_FUNCTION);
        if (!RtlAddFunctionTable(pdata_table, pdata_count, reinterpret_cast<DWORD64>(base))) {
            pdata_table = nullptr;
            pdata_count = 0;
        }
    }

    // Invoke DllMain(DLL_PROCESS_ATTACH) inside SEH.
    bool dllmain_called = false;
    bool dllmain_ok = true;
    uint32_t entry_rva = nt->OptionalHeader.AddressOfEntryPoint;
    if (!skip_dllmain && entry_rva != 0) {
        struct AttachCtx {
            uint8_t* base;
            uint32_t entry_rva;
            BOOL ret = FALSE;
        } actx{base, entry_rva, FALSE};
        uint32_t exc = 0;
        dllmain_called = true;
        bool no_exc = RunSehed([](void* p) {
            auto* c = static_cast<AttachCtx*>(p);
            using DllMainFn = BOOL(WINAPI*)(HINSTANCE, DWORD, LPVOID);
            auto fn = reinterpret_cast<DllMainFn>(c->base + c->entry_rva);
            c->ret = fn(reinterpret_cast<HINSTANCE>(c->base), DLL_PROCESS_ATTACH, nullptr);
        }, &actx, &exc);
        if (!no_exc) {
            err_out = "DllMain_SEH_" + HexU32(exc);
            if (pdata_table) RtlDeleteFunctionTable(pdata_table);
            cleanup_fail();
            return false;
        }
        dllmain_ok = (actx.ret != FALSE);
        if (!dllmain_ok) {
            err_out = "DllMain_returned_FALSE";
            if (pdata_table) RtlDeleteFunctionTable(pdata_table);
            cleanup_fail();
            return false;
        }
    }

    out_mod = LoadedModule{};
    out_mod.name = name;
    out_mod.loader = "memory_pe64";
    out_mod.base = base;
    out_mod.image_size = img_size;
    out_mod.pdata_table = pdata_table;
    out_mod.pdata_count = pdata_count;
    out_mod.entry_rva = entry_rva;
    out_mod.dllmain_called = dllmain_called;
    out_mod.dllmain_ok = dllmain_ok;
    out_mod.relocs_applied = relocs_applied;
    out_mod.imports_resolved = imports_resolved;
    out_mod.exports = EnumeratePeExports(base);
    return true;
}

} // namespace

// ===========================================================================
// 1. POST /api/probe/call — SEH-guarded Generic Win64 FFI Caller
// ===========================================================================
// Request JSON:
//   {
//     "dll": "kernelbase.dll",
//     "export": "GetTickCount64",
//     "args": ["u64:0", "buf:64", "utf8:hello", "utf16:hello", "null"]
//   }
std::string HandleFfiCall(const std::string& body) {
    std::string dll = JsonGetString(body, "dll", "kernelbase.dll");
    std::string exp = JsonGetString(body, "export", "");
    auto arg_specs = JsonGetStringArray(body, "args");

    if (exp.empty()) {
        return "{\"ok\":false,\"error\":\"missing_export\"}";
    }

    HMODULE mod = ResolveDllDynamic(dll, true);
    if (!mod) {
        return "{\"ok\":false,\"error\":\"dll_not_found\",\"dll\":\"" + JsonEscape(dll) +
               "\",\"last_error\":" + std::to_string(GetLastError()) + "}";
    }
    FARPROC proc = GetProcAddress(mod, exp.c_str());
    if (!proc) {
        return "{\"ok\":false,\"error\":\"export_not_found\",\"dll\":\"" + JsonEscape(dll) +
               "\",\"export\":\"" + JsonEscape(exp) + "\"}";
    }

    struct OwnedBuf {
        size_t arg_index = 0;
        std::vector<uint8_t> data;
    };
    std::vector<OwnedBuf> out_bufs;
    std::vector<std::string> owned_utf8;
    std::vector<std::wstring> owned_utf16;
    out_bufs.reserve(8);
    owned_utf8.reserve(8);
    owned_utf16.reserve(8);

    uint64_t a[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    const size_t nargs = std::min<size_t>(arg_specs.size(), 8);
    for (size_t i = 0; i < nargs; ++i) {
        const std::string& s = arg_specs[i];
        if (s == "null" || s == "NULL" || s.empty()) {
            a[i] = 0;
        } else if (s.rfind("buf:", 0) == 0) {
            size_t sz = static_cast<size_t>(std::strtoull(s.c_str() + 4, nullptr, 0));
            sz = std::clamp<size_t>(sz, 1, 1024 * 1024);
            out_bufs.push_back(OwnedBuf{i, std::vector<uint8_t>(sz, 0)});
            a[i] = reinterpret_cast<uint64_t>(out_bufs.back().data.data());
        } else if (s.rfind("utf8:", 0) == 0) {
            owned_utf8.push_back(s.substr(5));
            a[i] = reinterpret_cast<uint64_t>(owned_utf8.back().c_str());
        } else if (s.rfind("utf16:", 0) == 0) {
            owned_utf16.push_back(Utf8ToWide(s.substr(6)));
            a[i] = reinterpret_cast<uint64_t>(owned_utf16.back().c_str());
        } else if (s.rfind("u64:", 0) == 0) {
            a[i] = std::strtoull(s.c_str() + 4, nullptr, 0);
        } else {
            a[i] = std::strtoull(s.c_str(), nullptr, 0);
        }
    }

    struct CallCtx {
        FARPROC fn;
        uint64_t a[8];
        uint64_t ret = 0;
        DWORD last_err = 0;
    } cctx{proc, {a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]}, 0, 0};

    double t0 = QpcNowUs();
    uint32_t exc = 0;
    bool ok = RunSehed([](void* p) {
        auto* c = static_cast<CallCtx*>(p);
        using Fn8 = uint64_t(__cdecl*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
        auto fn = reinterpret_cast<Fn8>(c->fn);
        SetLastError(0);
        c->ret = fn(c->a[0], c->a[1], c->a[2], c->a[3], c->a[4], c->a[5], c->a[6], c->a[7]);
        c->last_err = GetLastError();
    }, &cctx, &exc);
    double dur_us = QpcNowUs() - t0;

    LogInfo("ffi", dll + "!" + exp + " -> " + (ok ? HexU64(cctx.ret) : ("SEH " + HexU32(exc))));

    std::ostringstream os;
    os << "{\"ok\":" << (ok ? "true" : "false")
       << ",\"dll\":\"" << JsonEscape(dll) << "\""
       << ",\"export\":\"" << JsonEscape(exp) << "\""
       << ",\"proc_addr\":\"" << HexU64(reinterpret_cast<uint64_t>(proc)) << "\""
       << ",\"arg_count\":" << nargs
       << ",\"rax\":" << cctx.ret
       << ",\"rax_hex\":\"" << HexU64(cctx.ret) << "\""
       << ",\"last_error\":" << cctx.last_err
       << ",\"duration_us\":" << dur_us;
    if (!ok) {
        os << ",\"seh_exception\":\"" << HexU32(exc) << "\"";
    }
    os << ",\"buffers\":[";
    for (size_t i = 0; i < out_bufs.size(); ++i) {
        if (i) os << ',';
        const auto& b = out_bufs[i];
        os << "{\"arg_index\":" << b.arg_index
           << ",\"size\":" << b.data.size()
           << ",\"hex\":\"" << BytesToHex(b.data.data(), b.data.size(), 512) << "\""
           << ",\"b64\":\"" << Base64Encode(b.data.data(), b.data.size()) << "\""
           << ",\"utf8\":\"" << JsonEscape(ExtractPrintableCString(b.data.data(), b.data.size(), 1024)) << "\"}";
    }
    os << "]}";
    return os.str();
}

// ===========================================================================
// 2. POST /api/probe/exec_x64 — Dual-View RW/RX Native x64 Micro-Runner
// ===========================================================================
// Signature invoked at RX view:
//   uint64_t fn(uint8_t* scratch_buf, size_t scratch_size, uint64_t u64_arg, const XboxProbeHostApi* host)
std::string HandleExecX64(const std::string& body) {
    std::string code_b64 = JsonGetString(body, "code_b64", "");
    std::string input_b64 = JsonGetString(body, "input_b64", "");
    std::string input_str = JsonGetString(body, "input", "");
    size_t out_size = static_cast<size_t>(std::clamp<int64_t>(JsonGetInt(body, "out_size", 4096), 64, 1024 * 1024));
    uint64_t u64_arg = static_cast<uint64_t>(JsonGetInt(body, "u64_arg", 0));

    auto code = Base64Decode(code_b64);
    if (code.empty() || code.size() > 1024 * 1024) {
        return "{\"ok\":false,\"error\":\"invalid_code_b64_size\"}";
    }

    const size_t page_size = 4096;
    const size_t map_size = ((code.size() + page_size - 1) / page_size) * page_size;

    HANDLE sec = CreateFileMappingFromApp(
        INVALID_HANDLE_VALUE, nullptr, PAGE_EXECUTE_READWRITE,
        static_cast<ULONG64>(map_size), nullptr);
    if (!sec) {
        return "{\"ok\":false,\"error\":\"CreateFileMappingFromApp_failed\",\"last_error\":" +
               std::to_string(GetLastError()) + "}";
    }

    void* rw = MapViewOfFileFromApp(sec, FILE_MAP_WRITE, 0, map_size);
    void* rx = MapViewOfFileFromApp(sec, FILE_MAP_EXECUTE | FILE_MAP_READ, 0, map_size);
    if (!rw || !rx) {
        DWORD err = GetLastError();
        if (rw) UnmapViewOfFile(rw);
        if (rx) UnmapViewOfFile(rx);
        CloseHandle(sec);
        return "{\"ok\":false,\"error\":\"MapViewOfFileFromApp_failed\",\"last_error\":" + std::to_string(err) + "}";
    }

    std::memset(rw, 0xCC, map_size); // INT3 padding
    std::memcpy(rw, code.data(), code.size());
    FlushInstructionCache(GetCurrentProcess(), rx, map_size);

    std::vector<uint8_t> scratch(out_size, 0);
    if (!input_b64.empty()) {
        auto in = Base64Decode(input_b64);
        std::memcpy(scratch.data(), in.data(), std::min(in.size(), scratch.size()));
    } else if (!input_str.empty()) {
        size_t n = std::min(input_str.size(), scratch.size() - 1);
        std::memcpy(scratch.data(), input_str.data(), n);
    }

    struct ExecCtx {
        void* rx;
        uint8_t* buf;
        size_t buf_size;
        uint64_t u64_arg;
        const XboxProbeHostApi* host;
        uint64_t ret = 0;
        DWORD last_err = 0;
    } ectx{rx, scratch.data(), scratch.size(), u64_arg, GetHostApi(), 0, 0};

    double t0 = QpcNowUs();
    uint32_t exc = 0;
    bool ok = RunSehed([](void* p) {
        auto* c = static_cast<ExecCtx*>(p);
        using X64Fn = uint64_t(__cdecl*)(uint8_t*, size_t, uint64_t, const XboxProbeHostApi*);
        auto fn = reinterpret_cast<X64Fn>(c->rx);
        SetLastError(0);
        c->ret = fn(c->buf, c->buf_size, c->u64_arg, c->host);
        c->last_err = GetLastError();
    }, &ectx, &exc);
    double dur_us = QpcNowUs() - t0;

    UnmapViewOfFile(rx);
    UnmapViewOfFile(rw);
    CloseHandle(sec);

    LogInfo("x64", "exec " + std::to_string(code.size()) + "B -> " +
            (ok ? (HexU64(ectx.ret) + " in " + std::to_string(static_cast<int>(dur_us)) + "us")
                : ("SEH " + HexU32(exc))));

    // Trim trailing zero bytes when encoding out_b64 for readability, keeping at least 64 bytes if non-empty.
    size_t used_len = scratch.size();
    while (used_len > 0 && scratch[used_len - 1] == 0) --used_len;

    std::ostringstream os;
    os << "{\"ok\":" << (ok ? "true" : "false")
       << ",\"code_bytes\":" << code.size()
       << ",\"rax\":" << ectx.ret
       << ",\"rax_hex\":\"" << HexU64(ectx.ret) << "\""
       << ",\"last_error\":" << ectx.last_err
       << ",\"duration_us\":" << dur_us
       << ",\"out_used_bytes\":" << used_len
       << ",\"out_hex\":\"" << BytesToHex(scratch.data(), used_len, 512) << "\""
       << ",\"out_b64\":\"" << Base64Encode(scratch.data(), std::min<size_t>(used_len, 65536)) << "\""
       << ",\"out_utf8\":\"" << JsonEscape(ExtractPrintableCString(scratch.data(), scratch.size(), 4096)) << "\"";
    if (!ok) {
        os << ",\"seh_exception\":\"" << HexU32(exc) << "\"";
    }
    os << "}";
    return os.str();
}

// ===========================================================================
// 3. Compiled PE64 DLL Module Upload / Run / List / Unload
// ===========================================================================

std::string HandleModuleUpload(const std::string& query, const std::string& body) {
    std::string name = QueryGetParam(query, "name", "");
    std::string mode = QueryGetParam(query, "mode", "memory");
    bool skip_dllmain = (QueryGetParam(query, "skip_dllmain", "0") == "1");

    std::vector<uint8_t> pe_bytes;
    if (!body.empty() && body[0] == '{') {
        if (name.empty()) name = JsonGetString(body, "name", "mod0");
        std::string m = JsonGetString(body, "mode", "");
        if (!m.empty()) mode = m;
        if (JsonGetBool(body, "skip_dllmain", false)) skip_dllmain = true;
        pe_bytes = Base64Decode(JsonGetString(body, "dll_b64", ""));
    } else {
        if (name.empty()) name = "mod0";
        pe_bytes.assign(reinterpret_cast<const uint8_t*>(body.data()),
                        reinterpret_cast<const uint8_t*>(body.data()) + body.size());
    }

    if (pe_bytes.empty()) {
        return "{\"ok\":false,\"error\":\"empty_module_payload\"}";
    }

    double t0 = QpcNowUs();
    LoadedModule mod{};
    std::string err;

    if (mode == "native") {
        // Save to TempState\modules\<name>.dll and probe OS LoadLibraryExW directly.
        auto paths = UwpGetPaths();
        std::wstring dir = Utf8ToWide(paths.temp_folder + "\\modules");
        CreateDirectoryFromAppW(dir.c_str(), nullptr);
        std::wstring full_path = dir + L"\\" + Utf8ToWide(name) + L".dll";
        HANDLE hf = CreateFile2FromAppW(full_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, CREATE_ALWAYS, nullptr);
        if (hf == INVALID_HANDLE_VALUE) {
            return "{\"ok\":false,\"error\":\"write_temp_dll_failed\",\"last_error\":" + std::to_string(GetLastError()) + "}";
        }
        DWORD written = 0;
        WriteFile(hf, pe_bytes.data(), static_cast<DWORD>(pe_bytes.size()), &written, nullptr);
        CloseHandle(hf);

        HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
        using LoadLibExWFn = HMODULE(WINAPI*)(LPCWSTR, HANDLE, DWORD);
        auto fn = kb ? reinterpret_cast<LoadLibExWFn>(GetProcAddress(kb, "LoadLibraryExW")) : nullptr;
        if (!fn) {
            return "{\"ok\":false,\"error\":\"LoadLibraryExW_missing\"}";
        }
        SetLastError(0);
        HMODULE h = fn(full_path.c_str(), nullptr, 0);
        DWORD le = GetLastError();
        if (!h) {
            LogError("mod", "native LoadLibraryExW(" + name + ") failed err=" + std::to_string(le));
            return "{\"ok\":false,\"loader\":\"native_loadlibrary\",\"error\":\"LoadLibraryExW_failed\",\"last_error\":" +
                   std::to_string(le) + ",\"path\":\"" + JsonEscape(WideToUtf8(full_path)) + "\"}";
        }
        mod.name = name;
        mod.loader = "native_loadlibrary";
        mod.native_handle = h;
        mod.base = reinterpret_cast<uint8_t*>(h);
        mod.dllmain_called = true;
        mod.dllmain_ok = true;
        mod.exports = EnumeratePeExports(mod.base);
    } else {
        if (!LoadPe64InMemory(name, pe_bytes.data(), pe_bytes.size(), skip_dllmain, mod, err)) {
            LogError("mod", "memory_pe64 load(" + name + ") failed: " + err);
            return "{\"ok\":false,\"loader\":\"memory_pe64\",\"error\":\"" + JsonEscape(err) +
                   "\",\"raw_bytes\":" + std::to_string(pe_bytes.size()) + "}";
        }
    }

    double load_us = QpcNowUs() - t0;
    {
        std::lock_guard<std::mutex> lock(g_mod_mu);
        auto it = g_modules.find(name);
        if (it != g_modules.end()) {
            UnloadModuleLocked(it->second);
            g_modules.erase(it);
        }
        g_modules.emplace(name, mod);
    }

    LogInfo("mod", "loaded '" + name + "' via " + mod.loader + " (" + std::to_string(pe_bytes.size()) + "B, " +
            std::to_string(mod.exports.size()) + " exports, " + std::to_string(static_cast<int>(load_us)) + "us)");

    std::ostringstream os;
    os << "{\"ok\":true"
       << ",\"name\":\"" << JsonEscape(name) << "\""
       << ",\"loader\":\"" << mod.loader << "\""
       << ",\"raw_bytes\":" << pe_bytes.size()
       << ",\"image_base\":\"" << HexU64(reinterpret_cast<uint64_t>(mod.base)) << "\""
       << ",\"image_size\":" << mod.image_size
       << ",\"relocs_applied\":" << mod.relocs_applied
       << ",\"imports_resolved\":" << mod.imports_resolved
       << ",\"pdata_entries\":" << mod.pdata_count
       << ",\"dllmain_called\":" << (mod.dllmain_called ? "true" : "false")
       << ",\"dllmain_ok\":" << (mod.dllmain_ok ? "true" : "false")
       << ",\"load_us\":" << load_us
       << ",\"exports\":[";
    for (size_t i = 0; i < mod.exports.size(); ++i) {
        if (i) os << ',';
        os << "\"" << JsonEscape(mod.exports[i]) << "\"";
    }
    os << "]}";
    return os.str();
}

std::string HandleModuleRun(const std::string& body) {
    std::string name = JsonGetString(body, "name", "");
    std::string entry = JsonGetString(body, "entry", "ProbeEntry");
    std::string input = JsonGetString(body, "input", "");
    size_t out_cap = static_cast<size_t>(std::clamp<int64_t>(JsonGetInt(body, "out_size", 65536), 256, 2 * 1024 * 1024));

    if (name.empty()) {
        return "{\"ok\":false,\"error\":\"missing_name\"}";
    }

    void* fn_ptr = nullptr;
    std::string loader;
    {
        std::lock_guard<std::mutex> lock(g_mod_mu);
        auto it = g_modules.find(name);
        if (it == g_modules.end()) {
            return "{\"ok\":false,\"error\":\"module_not_loaded\",\"name\":\"" + JsonEscape(name) + "\"}";
        }
        loader = it->second.loader;
        if (it->second.loader == "native_loadlibrary") {
            fn_ptr = reinterpret_cast<void*>(GetProcAddress(it->second.native_handle, entry.c_str()));
        } else {
            fn_ptr = FindPeExport(it->second.base, entry);
        }
    }

    if (!fn_ptr) {
        return "{\"ok\":false,\"error\":\"entry_export_not_found\",\"name\":\"" + JsonEscape(name) +
               "\",\"entry\":\"" + JsonEscape(entry) + "\"}";
    }

    std::vector<char> out_buf(out_cap, 0);
    struct RunCtx {
        XboxProbeModuleEntryFn fn;
        const XboxProbeHostApi* host;
        const char* input;
        char* out_buf;
        size_t out_cap;
        int64_t ret = 0;
        DWORD last_err = 0;
    } rctx{
        reinterpret_cast<XboxProbeModuleEntryFn>(fn_ptr),
        GetHostApi(),
        input.c_str(),
        out_buf.data(),
        out_buf.size(),
        0,
        0
    };

    double t0 = QpcNowUs();
    uint32_t exc = 0;
    bool ok = RunSehed([](void* p) {
        auto* c = static_cast<RunCtx*>(p);
        SetLastError(0);
        c->ret = c->fn(c->host, c->input, c->out_buf, c->out_cap);
        c->last_err = GetLastError();
    }, &rctx, &exc);
    double dur_us = QpcNowUs() - t0;

    out_buf.back() = '\0';
    std::string out_str(out_buf.data());

    LogInfo("mod", "run " + name + "!" + entry + " -> " +
            (ok ? (std::to_string(rctx.ret) + " (" + std::to_string(static_cast<int>(dur_us)) + "us)")
                : ("SEH " + HexU32(exc))));

    std::ostringstream os;
    os << "{\"ok\":" << (ok ? "true" : "false")
       << ",\"name\":\"" << JsonEscape(name) << "\""
       << ",\"entry\":\"" << JsonEscape(entry) << "\""
       << ",\"loader\":\"" << loader << "\""
       << ",\"return_code\":" << rctx.ret
       << ",\"last_error\":" << rctx.last_err
       << ",\"duration_us\":" << dur_us
       << ",\"output\":\"" << JsonEscape(out_str) << "\"";
    if (!ok) {
        os << ",\"seh_exception\":\"" << HexU32(exc) << "\"";
    }
    os << "}";
    return os.str();
}

std::string HandleModuleList() {
    std::lock_guard<std::mutex> lock(g_mod_mu);
    std::ostringstream os;
    os << "{\"ok\":true,\"count\":" << g_modules.size() << ",\"modules\":[";
    bool first = true;
    for (const auto& kv : g_modules) {
        if (!first) os << ',';
        first = false;
        const auto& m = kv.second;
        os << "{\"name\":\"" << JsonEscape(m.name) << "\""
           << ",\"loader\":\"" << m.loader << "\""
           << ",\"image_base\":\"" << HexU64(reinterpret_cast<uint64_t>(m.base)) << "\""
           << ",\"image_size\":" << m.image_size
           << ",\"exports\":[";
        for (size_t i = 0; i < m.exports.size(); ++i) {
            if (i) os << ',';
            os << "\"" << JsonEscape(m.exports[i]) << "\"";
        }
        os << "]}";
    }
    os << "]}";
    return os.str();
}

std::string HandleModuleUnload(const std::string& body) {
    std::string name = JsonGetString(body, "name", "");
    std::lock_guard<std::mutex> lock(g_mod_mu);
    if (name == "*" || name == "all") {
        size_t n = g_modules.size();
        for (auto& kv : g_modules) UnloadModuleLocked(kv.second);
        g_modules.clear();
        LogInfo("mod", "unloaded all modules (" + std::to_string(n) + ")");
        return "{\"ok\":true,\"unloaded\":" + std::to_string(n) + "}";
    }
    auto it = g_modules.find(name);
    if (it == g_modules.end()) {
        return "{\"ok\":false,\"error\":\"module_not_loaded\",\"name\":\"" + JsonEscape(name) + "\"}";
    }
    UnloadModuleLocked(it->second);
    g_modules.erase(it);
    LogInfo("mod", "unloaded '" + name + "'");
    return "{\"ok\":true,\"unloaded\":\"" + JsonEscape(name) + "\"}";
}

} // namespace xbprobe
