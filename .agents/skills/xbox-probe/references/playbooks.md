# Xbox Probe Playbooks

Structured experiment sequences to run against a live Xbox Series X|S running
`harness/xbox-probe`.

---

## Playbook A — Memory & >5 GB Allocation Exploration

Goal: map the exact hard boundaries of the 5,120 MB Game Mode limit and test
which legitimate Win32/UWP mechanisms can reserve, map, or stream beyond 5 GB.

1. **Baseline:**
   ```powershell
   python harness/mcp/xbox_probe_mcp.py health
   python harness/mcp/xbox_probe_mcp.py memory-info
   ```
   Confirm `limit_mb` (5,120 MB in Game Mode, ~1,024 MB in App Mode) and check
   whether `GlobalMemoryStatusEx` is callable and what `total_phys_mb` /
   `avail_pagefile_mb` it reports.

2. **Test `MemoryManager::TrySetAppMemoryUsageLimit`:**
   ```powershell
   python harness/mcp/xbox_probe_mcp.py memory-limit --mb 6144
   python harness/mcp/xbox_probe_mcp.py memory-limit --mb 8192
   python harness/mcp/xbox_probe_mcp.py memory-limit --mb 12288
   ```
   Record `accepted`, `before_limit_mb`, and `after_limit_mb`.

3. **Reserve vs. Commit Untouched vs. Commit Touched:**
   ```powershell
   python harness/mcp/xbox_probe_mcp.py memory-sweep --mode reserve --step 256 --max 32768
   python harness/mcp/xbox_probe_mcp.py memory-sweep --mode commit_untouched --step 128 --max 10240
   python harness/mcp/xbox_probe_mcp.py memory-sweep --mode commit_touched --step 128 --max 6144
   ```
   Key questions answered:
   - Does `MEM_RESERVE` succeed up to 32 GB+ (virtual address headroom)?
   - Does untouched `MEM_COMMIT` count toward `AppMemoryUsage`, or only touched
     resident pages?
   - What exact MB and `GetLastError()` stops `commit_touched`?

4. **Pagefile-backed vs. Disk-backed `CreateFileMappingFromApp`:**
   ```powershell
   python harness/mcp/xbox_probe_mcp.py memory-sweep --mode pagefile_map --step 128 --max 6144
   python harness/mcp/xbox_probe_mcp.py memory-sweep --mode file_map --step 128 --max 6144
   python harness/mcp/xbox_probe_mcp.py memory-sweep --mode file_map --step 128 --max 8192 --rolling-view
   ```
   If an external NTFS USB/SSD drive is attached (`XBOX_USB_ROOT`, e.g., `E:\`
   with `icacls` granted), also test:
   ```powershell
   python harness/mcp/xbox_probe_mcp.py memory-sweep --mode file_map --step 128 --max 8192 --path "E:\xbprobe_mmap.bin"
   ```
   Key question answered: **Does a disk-backed `MapViewOfFileFromApp` count
   against `AppMemoryUsageLimit`, or can apps map/stream >5 GB datasets cleanly
   through file-backed mappings + rolling views / `DiscardVirtualMemory`?**

5. **Advanced Memory APIs (Placeholders, Large Pages, VM Hints, W^X):**
   ```powershell
   python harness/mcp/xbox_probe_mcp.py memory-apis
   ```
   Resolves the historic PPSSPP (`ERROR_INVALID_ADDRESS` 487) vs. Xenia
   contradiction on `VirtualAlloc2FromApp(MEM_RESERVE_PLACEHOLDER)` +
   `MapViewOfFile3FromApp`, and checks `Offer`/`Reclaim`/`DiscardVirtualMemory`.

---

## Playbook B — Loopback & Local IPC Exploration

Goal: measure exactly which local socket and IPC paths succeed or fail inside
Xbox Dev Mode AppContainer, with exact `WSAError` / `HRESULT` codes.

1. **Enumerate interfaces:**
   ```powershell
   python harness/mcp/xbox_probe_mcp.py adapters
   ```

2. **Run the full 9–11 way Loopback & Local IPC matrix:**
   ```powershell
   python harness/mcp/xbox_probe_mcp.py loopback
   ```
   Compares side-by-side:
   - Winsock2 TCP & UDP on `127.0.0.1` and `::1`
   - Winsock2 TCP & UDP self-connect on the console's **own LAN IP**
   - **`AF_UNIX`** domain socket in `LocalFolder`
   - **Named Pipe** (`\\.\pipe\LOCAL\xbprobe_ipc_test`)
   - **WinRT `StreamSocketListener` + `StreamSocket`** on `127.0.0.1`,
     `localhost`, and own LAN IP

3. **Probe local & Device Portal ports from inside AppContainer:**
   ```powershell
   python harness/mcp/xbox_probe_mcp.py connect --target-host 127.0.0.1 --target-port 8765
   python harness/mcp/xbox_probe_mcp.py connect --target-host 127.0.0.1 --target-port 11443
   python harness/mcp/xbox_probe_mcp.py connect --target-host <XBOX_LAN_IP> --target-port 11443
   ```
   Compare results before and after adding a `CheckNetIsolation` / loopback
   exemption (if applicable) to isolate exact AppContainer policy boundaries.

---

## Playbook C — PE Export, WinRT & D3D12 Discovery

1. **D3D12 feature sweep (`SraKmd_arden`):**
   ```powershell
   python harness/mcp/xbox_probe_mcp.py d3d12
   ```

2. **Discover available memory, socket, and input APIs in system DLLs:**
   ```powershell
   python harness/mcp/xbox_probe_mcp.py api --dump-exports kernelbase.dll --filter Virtual
   python harness/mcp/xbox_probe_mcp.py api --dump-exports kernelbase.dll --filter FileMapping
   python harness/mcp/xbox_probe_mcp.py api --dump-exports ws2_32.dll --filter Socket
   python harness/mcp/xbox_probe_mcp.py api --dll GameInput.dll --exports GameInputCreate
   ```

3. **WinRT class availability sweep:**
   ```powershell
   python harness/mcp/xbox_probe_mcp.py api --winrt `
     Windows.System.MemoryManager `
     Windows.Gaming.Input.Gamepad `
     Windows.Devices.Custom.CustomDevice `
     Windows.Graphics.Display.Core.HdmiDisplayInformation `
     Windows.Networking.Sockets.StreamSocket
   ```
