#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    constexpr size_t chunk = 256ULL * 1024ULL * 1024ULL;
    std::vector<void*> blocks;
    DWORD error = 0;
    for (size_t n = 0; n < 6ULL * 1024ULL / 256ULL; ++n) {
        void* p = VirtualAlloc(nullptr, chunk, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!p) { error = GetLastError(); break; }
        volatile uint8_t* bytes = static_cast<volatile uint8_t*>(p);
        for (size_t off = 0; off < chunk; off += 4096) bytes[off] = 0xA5;
        blocks.push_back(p);
    }

    wchar_t path[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", path, MAX_PATH);
    if (n && n < MAX_PATH) {
        std::wstring marker = std::wstring(path) + L"\\Packages\\XboxUwpLab.Probe_z6wkybe4bv71c\\LocalState\\helper-memory.txt";
        FILE* f = nullptr;
        _wfopen_s(&f, marker.c_str(), L"w");
        if (f) {
            std::fprintf(f, "pid=%lu error=%lu held_bytes=%llu blocks=%zu\n",
                GetCurrentProcessId(), error, static_cast<unsigned long long>(blocks.size() * chunk), blocks.size());
            std::fclose(f);
        }
    }

    Sleep(30000);
    for (void* p : blocks) VirtualFree(p, 0, MEM_RELEASE);
    return 0;
}
