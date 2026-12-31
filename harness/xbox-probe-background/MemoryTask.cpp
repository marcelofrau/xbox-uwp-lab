#include "pch.h"
#include "MemoryTask.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace XboxProbeBackground;
using namespace Windows::ApplicationModel::Background;
using namespace Windows::Storage;
using namespace Windows::System;

void MemoryTask::Run(IBackgroundTaskInstance^ taskInstance)
{
    auto deferral = taskInstance->GetDeferral();
    constexpr size_t kChunkBytes = 16ULL * 1024ULL * 1024ULL;
    std::vector<void*> blocks;
    DWORD alloc_error = 0;
    while (blocks.size() < 7) {
        void* p = VirtualAllocFromApp(nullptr, kChunkBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!p) { alloc_error = GetLastError(); break; }
        volatile uint8_t* bytes = static_cast<volatile uint8_t*>(p);
        for (size_t off = 0; off < kChunkBytes; off += 4096) bytes[off] = 0xA5;
        blocks.push_back(p);
    }

    auto folder = ApplicationData::Current->LocalFolder->Path;
    std::wstring marker(folder->Data(), folder->Length());
    marker += L"\\background-task.txt";
    FILE* file = nullptr;
    _wfopen_s(&file, marker.c_str(), L"w");
    if (file) {
        std::fprintf(file, "pid=%lu usage=%llu limit=%llu expected=%llu level=%d held=%llu blocks=%zu alloc_error=%lu\n",
            GetCurrentProcessId(),
            static_cast<unsigned long long>(MemoryManager::AppMemoryUsage),
            static_cast<unsigned long long>(MemoryManager::AppMemoryUsageLimit),
            static_cast<unsigned long long>(MemoryManager::ExpectedAppMemoryUsageLimit),
            static_cast<int>(MemoryManager::AppMemoryUsageLevel),
            static_cast<unsigned long long>(blocks.size() * kChunkBytes),
            blocks.size(), alloc_error);
        std::fclose(file);
    }
    Sleep(60000);
    for (void* p : blocks) VirtualFree(p, 0, MEM_RELEASE);
    deferral->Complete();
}
