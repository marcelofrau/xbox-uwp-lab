#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XBOX_PROBE_HOST_ABI_VERSION 1u

typedef struct XboxProbeHostApi {
    uint32_t abi_version;
    uint32_t struct_size;

    // Logging (appears live on TV Direct2D HUD + /api/logs + xbox-probe.log).
    void (*log_info)(const char* tag, const char* msg);
    void (*log_error)(const char* tag, const char* msg);

    // High-resolution monotonic timestamp in microseconds (QPC).
    double (*qpc_now_us)(void);

    // WinRT MemoryManager telemetry (no /ZW required inside dynamic modules).
    uint64_t (*get_memory_usage_bytes)(void);
    uint64_t (*get_memory_limit_bytes)(void);

    // UWP package writable storage paths (UTF-8, static pointers valid for process lifetime).
    const char* (*get_local_folder)(void);
    const char* (*get_temp_folder)(void);

    // Dynamic symbol & UWP memory helpers.
    void* (*get_module_handle_w)(const wchar_t* name);
    void* (*get_proc_address)(void* module, const char* proc_name);
    void* (*load_packaged_library)(const wchar_t* name, uint32_t flags);

    void* (*virtual_alloc_from_app)(void* addr, size_t size, uint32_t alloc_type, uint32_t protect);
    int (*virtual_protect_from_app)(void* addr, size_t size, uint32_t new_protect, uint32_t* old_protect);
    int (*virtual_free)(void* addr, size_t size, uint32_t free_type);

    void* (*create_file_mapping_from_app)(void* file_handle, void* sec_attr, uint32_t page_protect, uint64_t max_size, const wchar_t* name);
    void* (*map_view_of_file_from_app)(void* mapping, uint32_t access, uint64_t offset, size_t num_bytes);
    int (*unmap_view_of_file)(const void* base_addr);
} XboxProbeHostApi;

// Standard entry point signature for uploaded compiled DLLs:
//   extern "C" __declspec(dllexport)
//   int64_t ProbeEntry(const XboxProbeHostApi* host, const char* input, char* out_buf, size_t out_cap);
typedef int64_t (*XboxProbeModuleEntryFn)(
    const XboxProbeHostApi* host,
    const char* input,
    char* out_buf,
    size_t out_cap);

#ifdef __cplusplus
}
#endif
