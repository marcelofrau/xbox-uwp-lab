#!/usr/bin/env python3
"""
xbox_probe_mcp.py — Unified PC bridge for Xbox Dev Mode UWP Probe (:8765)
and Xbox Device Portal (:11443). Zero external dependencies (Python 3 stdlib only).

Reads XBOX_IP, XBOX_PORT, XBOX_USER, XBOX_PASS, XBOX_PROBE_PORT from repo `.env`.

Probe (:8765) commands:
  health | system | memory-info | memory-limit | memory-sweep | memory-apis
  adapters | loopback | connect | api | d3d12 | logs

Device Portal (:11443) commands:
  wdp-info | wdp-packages | wdp-processes | wdp-running | wdp-launch | wdp-stop
  wdp-settings | wdp-screenshot | wdp-dumps | wdp-devices | wdp-reg | wdp-fs

Optional MCP stdio server mode:
  python xbox_probe_mcp.py --mcp
"""

from __future__ import annotations

import argparse
import base64
import http.client
import json
import os
import re
import ssl
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any


def _load_dotenv() -> dict[str, str]:
    vals: dict[str, str] = {}
    env_path = Path(__file__).resolve().parents[2] / ".env"
    if not env_path.is_file():
        return vals
    for raw in env_path.read_text(encoding="utf-8", errors="ignore").splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        k, v = line.split("=", 1)
        vals[k.strip()] = v.strip().strip('"').strip("'")
    return vals


_DOTENV = _load_dotenv()
DEFAULT_HOST = os.environ.get("XBOX_IP") or _DOTENV.get("XBOX_IP") or "127.0.0.1"
DEFAULT_PORT = int(os.environ.get("XBOX_PROBE_PORT") or _DOTENV.get("XBOX_PROBE_PORT") or "8765")
DEFAULT_WDP_PORT = int(os.environ.get("XBOX_PORT") or _DOTENV.get("XBOX_PORT") or "11443")
DEFAULT_WDP_USER = os.environ.get("XBOX_USER") or _DOTENV.get("XBOX_USER") or ""
DEFAULT_WDP_PASS = os.environ.get("XBOX_PASS") or _DOTENV.get("XBOX_PASS") or ""


def call_xbox(host: str, port: int, method: str, path: str, body: dict[str, Any] | None = None, timeout: float = 60.0) -> dict[str, Any]:
    conn = http.client.HTTPConnection(host, port, timeout=timeout)
    headers = {"Accept": "application/json"}
    payload = None
    if method == "POST":
        headers["X-Probe-Control"] = "1"
        headers["Content-Type"] = "application/json"
        payload = json.dumps(body or {}).encode("utf-8")
    try:
        conn.request(method, path, body=payload, headers=headers)
        resp = conn.getresponse()
        raw = resp.read().decode("utf-8", errors="replace")
        try:
            data = json.loads(raw)
        except json.JSONDecodeError:
            data = {"raw": raw}
        return {"http_status": resp.status, "data": data}
    except Exception as exc:
        return {"http_status": 0, "error": str(exc)}
    finally:
        conn.close()


def call_xbox_raw(host: str, port: int, path: str, payload: bytes, timeout: float = 60.0) -> dict[str, Any]:
    conn = http.client.HTTPConnection(host, port, timeout=timeout)
    headers = {
        "Accept": "application/json",
        "X-Probe-Control": "1",
        "Content-Type": "application/octet-stream",
    }
    try:
        conn.request("POST", path, body=payload, headers=headers)
        resp = conn.getresponse()
        raw = resp.read().decode("utf-8", errors="replace")
        try:
            data = json.loads(raw)
        except json.JSONDecodeError:
            data = {"raw": raw}
        return {"http_status": resp.status, "data": data}
    except Exception as exc:
        return {"http_status": 0, "error": str(exc)}
    finally:
        conn.close()


def _wdp_request(
    host: str,
    wdp_port: int,
    method: str,
    path: str,
    *,
    need_csrf: bool = False,
    raw_bytes: bool = False,
    timeout: float = 15.0,
    body: dict[str, Any] | None = None,
) -> tuple[int, Any]:
    ctx = ssl._create_unverified_context()
    hdrs: dict[str, str] = {}
    if DEFAULT_WDP_USER:
        tok = base64.b64encode(f"{DEFAULT_WDP_USER}:{DEFAULT_WDP_PASS}".encode()).decode()
        hdrs["Authorization"] = f"Basic {tok}"

    if need_csrf:
        req0 = urllib.request.Request(f"https://{host}:{wdp_port}/api/os/info", headers=hdrs)
        with urllib.request.urlopen(req0, context=ctx, timeout=timeout) as r0:
            sc = r0.headers.get("Set-Cookie", "")
            m = re.search(r"CSRF-Token=([^;\s]+)", sc)
            if m:
                hdrs["X-CSRF-Token"] = m.group(1)
                hdrs["Cookie"] = f"CSRF-Token={m.group(1)}"

    request_data = json.dumps(body).encode("utf-8") if body is not None else (b"" if method in ("POST", "PUT") else None)
    if body is not None:
        hdrs["Content-Type"] = "application/json"
    req = urllib.request.Request(
        f"https://{host}:{wdp_port}{path}",
        method=method,
        headers=hdrs,
        data=request_data,
    )
    try:
        with urllib.request.urlopen(req, context=ctx, timeout=timeout) as r:
            body = r.read()
            if raw_bytes:
                return r.status, body
            txt = body.decode("utf-8", errors="replace")
            try:
                return r.status, json.loads(txt)
            except json.JSONDecodeError:
                return r.status, {"raw": txt}
    except urllib.error.HTTPError as e:
        txt = e.read().decode("utf-8", errors="replace")
        try:
            return e.code, json.loads(txt)
        except json.JSONDecodeError:
            return e.code, {"raw": txt}
    except Exception as exc:
        return 0, {"error": str(exc)}


def wdp_action(cmd: str, host: str, wdp_port: int, args: dict[str, Any]) -> dict[str, Any]:
    if cmd == "wdp-info":
        st1, d1 = _wdp_request(host, wdp_port, "GET", "/api/os/info")
        _, d2 = _wdp_request(host, wdp_port, "GET", "/ext/xbox/info")
        _, d3 = _wdp_request(host, wdp_port, "GET", "/ext/status")
        return {"http_status": st1, "data": {"os_info": d1, "xbox_info": d2, "status": d3}}

    if cmd == "wdp-packages":
        st, d = _wdp_request(host, wdp_port, "GET", "/api/app/packagemanager/packages")
        if isinstance(d, dict) and args.get("filter"):
            f = args["filter"].lower()
            d["InstalledPackages"] = [
                p for p in d.get("InstalledPackages", [])
                if f in (p.get("PackageFamilyName", "") + p.get("Name", "")).lower()
            ]
        return {"http_status": st, "data": d}

    if cmd == "wdp-processes":
        st1, p = _wdp_request(host, wdp_port, "GET", "/api/resourcemanager/processes")
        _, perf = _wdp_request(host, wdp_port, "GET", "/api/resourcemanager/systemperf")
        return {"http_status": st1, "data": {"systemperf": perf, "processes": p}}

    if cmd == "wdp-running":
        st, d = _wdp_request(host, wdp_port, "GET", "/ext/app/runningtitle")
        return {"http_status": st, "data": d}

    if cmd in ("wdp-launch", "wdp-stop"):
        requested_pfn = args.get("pfn") or "XboxUwpLab.Probe"
        package_needle = requested_pfn.split("!", 1)[0]
        needle = package_needle.lower()
        st, d = _wdp_request(host, wdp_port, "GET", "/api/app/packagemanager/packages")
        if st != 200 or not isinstance(d, dict):
            return {"http_status": st, "data": d}
        matches = [
            p for p in d.get("InstalledPackages", [])
            if needle in (p.get("PackageFamilyName", "") + p.get("PackageFullName", "") + p.get("PackageRelativeId", "") + p.get("Name", "")).lower()
        ]
        matches.sort(
            key=lambda p: (
                int((p.get("Version") or {}).get("Major", 0)),
                int((p.get("Version") or {}).get("Minor", 0)),
                int((p.get("Version") or {}).get("Build", 0)),
                int((p.get("Version") or {}).get("Revision", 0)),
            ),
            reverse=True,
        )
        pkg = matches[0] if matches else None
        if not pkg:
            return {"http_status": 404, "error": f"No installed package matched '{needle}'"}
        pfn_b64 = base64.b64encode(pkg["PackageFullName"].encode()).decode()
        if cmd == "wdp-launch":
            requested = args.get("pfn") or pkg["PackageRelativeId"]
            aumid = requested if "!" in requested else pkg["PackageRelativeId"]
            aumid_b64 = base64.b64encode(aumid.encode()).decode()
            q = urllib.parse.urlencode({"appid": aumid_b64, "package": pfn_b64})
            st2, d2 = _wdp_request(host, wdp_port, "POST", f"/api/taskmanager/app?{q}", need_csrf=True)
            return {"http_status": st2, "data": {"launched": aumid, "response": d2}}
        q = urllib.parse.urlencode({"package": pfn_b64})
        st2, d2 = _wdp_request(host, wdp_port, "DELETE", f"/api/taskmanager/app?{q}", need_csrf=True)
        return {"http_status": st2, "data": {"stopped": pkg["PackageFullName"], "response": d2}}

    if cmd == "wdp-settings":
        if args.get("set_name"):
            name = urllib.parse.quote(args["set_name"], safe="")
            st, d = _wdp_request(host, wdp_port, "PUT", f"/ext/settings/{name}",
                                  need_csrf=True, body={"Value": str(args.get("set_value", ""))})
            return {"http_status": st, "data": d}
        st, d = _wdp_request(host, wdp_port, "GET", "/ext/settings")
        if isinstance(d, dict) and "Settings" in d:
            # Redact account email addresses before returning.
            for s in d["Settings"]:
                if s.get("Name") == "AutoSignInUser" and s.get("Value"):
                    s["Value"] = "<REDACTED>"
        return {"http_status": st, "data": d}

    if cmd == "wdp-screenshot":
        st, raw = _wdp_request(host, wdp_port, "GET", "/ext/screenshot", raw_bytes=True)
        out = Path(args.get("out") or "out/xbox-screenshot.png")
        if st == 200 and isinstance(raw, (bytes, bytearray)):
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(raw)
            return {"http_status": 200, "data": {"saved": str(out), "bytes": len(raw)}}
        return {"http_status": st, "data": raw}

    if cmd == "wdp-dumps":
        st1, u = _wdp_request(host, wdp_port, "GET", "/api/debug/dump/usermode/dumps")
        _, k = _wdp_request(host, wdp_port, "GET", "/api/debug/dump/kernel/dumplist")
        _, w = _wdp_request(host, wdp_port, "GET", "/api/wer/reports")
        return {"http_status": st1, "data": {"usermode_dumps": u, "kernel_dumps": k, "wer_reports": w}}

    if cmd == "wdp-devices":
        st, d = _wdp_request(host, wdp_port, "GET", "/api/devicemanager/devices")
        if isinstance(d, dict) and args.get("filter"):
            f = args["filter"].lower()
            d["DeviceList"] = [x for x in d.get("DeviceList", []) if f in json.dumps(x).lower()]
        return {"http_status": st, "data": d}

    if cmd == "wdp-reg":
        root = args.get("root") or ""
        subkey = args.get("subkey") or ""
        if not root:
            st, d = _wdp_request(host, wdp_port, "GET", "/api/registryeditor/rootkeys")
            return {"http_status": st, "data": d}
        q = urllib.parse.urlencode({"rootkey": root, "subkey": subkey})
        st1, sk = _wdp_request(host, wdp_port, "GET", f"/api/registryeditor/subkeys?{q}")
        _, vals = _wdp_request(host, wdp_port, "GET", f"/api/registryeditor/values?{q}")
        return {"http_status": st1, "data": {"root": root, "subkey": subkey, "subkeys": sk, "values": vals}}

    if cmd == "wdp-fs":
        folder = args.get("folder") or "LocalAppData"
        qmap: dict[str, str] = {"knownfolderid": folder}
        if args.get("package"):
            qmap["packagefullname"] = args["package"]
        if args.get("path"):
            qmap["path"] = args["path"]
        q = urllib.parse.urlencode(qmap)
        st, d = _wdp_request(host, wdp_port, "GET", f"/api/filesystem/apps/files?{q}")
        return {"http_status": st, "data": d}

    return {"http_status": 0, "error": f"unknown wdp command: {cmd}"}


TOOLS = [
    {"name": "xbox_health", "description": "Check xbox-probe liveness, version, RAM usage/limit, debugger flag, and LAN IPs.", "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_system", "description": "Query OS version, GamingDeviceModelInformation, Zen 2 CPUID features, HDMI modes, and UWP storage paths.", "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_input_mouse", "description": "Report physical mouse/pen/touch pointer counters from CoreWindow and MouseDevice for the active Xbox package identity. reset starts a fresh observation window.", "inputSchema": {"type": "object", "properties": {"reset": {"type": "boolean", "default": False}, "host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_lifecycle", "description": "Snapshot AppMemoryUsageLimitChanging and foreground/background lifecycle counters with monotonic timestamps.", "inputSchema": {"type": "object", "properties": {"reset": {"type": "boolean", "default": False}, "host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_memory_info", "description": "Query MemoryManager usage/limit, GlobalMemoryStatusEx, SystemInfo, and large-page minimum.", "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_memory_limit", "description": "Call MemoryManager::TrySetAppMemoryUsageLimit(request_mb) on Xbox and report before/after ceilings.", "inputSchema": {"type": "object", "properties": {"request_mb": {"type": "integer", "default": 8192}, "host": {"type": "string"}, "port": {"type": "integer"}}, "required": ["request_mb"]}},
    {"name": "xbox_memory_sweep", "description": "Sweep allocations up to max_mb in step_mb increments across reserve, commit_untouched, commit_touched, pagefile_map, or disk-backed file_map.", "inputSchema": {"type": "object", "properties": {"mode": {"type": "string", "enum": ["reserve", "commit_untouched", "commit_touched", "pagefile_map", "file_map"]}, "step_mb": {"type": "integer", "default": 64}, "max_mb": {"type": "integer", "default": 6144}, "rolling_view": {"type": "boolean", "default": False}, "path": {"type": "string"}, "host": {"type": "string"}, "port": {"type": "integer"}}, "required": ["mode"]}},
    {"name": "xbox_memory_recovery", "description": "Drive private commit to failure, release 512 MiB, retry the exact released amount, and report exact AppMemoryUsage/limit transitions.", "inputSchema": {"type": "object", "properties": {"step_mb": {"type": "integer", "default": 256}, "max_mb": {"type": "integer", "default": 6144}, "release_mb": {"type": "integer", "default": 512}, "host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_memory_allocator_matrix", "description": "Compare native allocator enforcement and exact AppMemoryUsage accounting for VirtualAllocFromApp versus HeapAlloc.", "inputSchema": {"type": "object", "properties": {"allocator": {"type": "string", "enum": ["virtualalloc", "heapalloc"], "default": "virtualalloc"}, "step_mb": {"type": "integer", "default": 256}, "max_mb": {"type": "integer", "default": 6144}, "host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_debugger_boundary", "description": "Attempt package-owned process creation with DEBUG_ONLY_THIS_PROCESS and report exact API/debug-event/termination outcomes.", "inputSchema": {"type": "object", "properties": {"attach": {"type": "boolean", "default": True}, "child_arg": {"type": "string", "default": "--probe-child"}, "host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_helper_launch", "description": "Invoke the FullTrustProcessLauncher ABI for the current package and report activation, launch, and async completion HRESULTs.", "inputSchema": {"type": "object", "properties": {"group_id": {"type": "string", "default": "XboxProbeHelper"}, "host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_oop_background", "description": "Register and trigger the package-owned out-of-process ApplicationTrigger background task for T3 quota measurement.", "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_system_observability", "description": "Query process job membership/limits, memory counters, and ETW API export availability without modifying platform state.", "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_memory_apis", "description": "Probe VirtualAlloc2FromApp placeholder aliasing, MEM_LARGE_PAGES, Offer/Reclaim/DiscardVirtualMemory, and W^X RW->RX / RX->RW / Dual-View.", "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_network_adapters", "description": "Enumerate WinRT hostnames and GetAdaptersAddresses IPv4/IPv6 interfaces inside Xbox AppContainer.", "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_network_loopback", "description": "Run the 9-11 way loopback & local IPC matrix (Winsock2 TCP/UDP 127.0.0.1/::1/LAN IP, AF_UNIX, local Named Pipe, WinRT StreamSocket).", "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_network_connect", "description": "Probe outbound TCP or UDP connectivity from inside Xbox AppContainer to any host:port.", "inputSchema": {"type": "object", "properties": {"target_host": {"type": "string"}, "target_port": {"type": "integer"}, "proto": {"type": "string", "enum": ["tcp", "udp"], "default": "tcp"}, "timeout_ms": {"type": "integer", "default": 2000}, "host": {"type": "string"}, "port": {"type": "integer"}}, "required": ["target_host", "target_port"]}},
    {"name": "xbox_api_probe", "description": "Check DLL exports (GetProcAddress), walk in-memory PE Export Table with filter, and probe WinRT RoGetActivationFactory classes.", "inputSchema": {"type": "object", "properties": {"dll": {"type": "string"}, "exports": {"type": "array", "items": {"type": "string"}}, "dump_exports": {"type": "string"}, "filter": {"type": "string"}, "limit": {"type": "integer", "default": 200}, "winrt_classes": {"type": "array", "items": {"type": "string"}}, "host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_d3d12_caps", "description": "Enumerate DXGI adapters and D3D12 CheckFeatureSupport (OPTIONS..OPTIONS12, shader model, wave size, UMA).", "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "xbox_logs", "description": "Fetch ring-buffered structured logs from the Xbox probe app.", "inputSchema": {"type": "object", "properties": {"since": {"type": "integer", "default": 0}, "host": {"type": "string"}, "port": {"type": "integer"}}}},
]


def dispatch_tool(name: str, args: dict[str, Any], default_host: str, default_port: int, wdp_port: int = DEFAULT_WDP_PORT) -> dict[str, Any]:
    host = args.get("host") or default_host
    port = int(args.get("port") or default_port)
    if name.startswith("wdp-"):
        return wdp_action(name, host, wdp_port, args)

    if name == "xbox_health":
        return call_xbox(host, port, "GET", "/api/health")
    if name == "xbox_system":
        return call_xbox(host, port, "GET", "/api/system")
    if name == "xbox_input_mouse":
        if args.get("reset"):
            return call_xbox(host, port, "POST", "/api/probe/input/mouse", {"reset": True})
        return call_xbox(host, port, "GET", "/api/probe/input/mouse")
    if name == "xbox_lifecycle":
        if args.get("reset"):
            return call_xbox(host, port, "POST", "/api/probe/lifecycle", {"reset": True})
        return call_xbox(host, port, "GET", "/api/probe/lifecycle")
    if name == "xbox_memory_info":
        return call_xbox(host, port, "GET", "/api/probe/memory/info")
    if name == "xbox_memory_limit":
        return call_xbox(host, port, "POST", "/api/probe/memory/limit", {"request_mb": int(args.get("request_mb", 8192))})
    if name == "xbox_memory_sweep":
        payload: dict[str, Any] = {
            "mode": args.get("mode", "commit_touched"),
            "step_mb": int(args.get("step_mb", 64)),
            "max_mb": int(args.get("max_mb", 6144)),
            "rolling_view": bool(args.get("rolling_view", False)),
        }
        if args.get("path"):
            payload["path"] = args["path"]
        return call_xbox(host, port, "POST", "/api/probe/memory/sweep", payload, timeout=180.0)
    if name == "xbox_memory_recovery":
        body = {k: int(v) for k, v in args.items() if k in ("step_mb", "max_mb", "release_mb") and v is not None}
        return call_xbox(host, port, "POST", "/api/probe/memory/recovery", body, timeout=180.0)
    if name == "xbox_memory_allocator_matrix":
        body = {k: v for k, v in args.items() if k in ("allocator", "step_mb", "max_mb") and v is not None}
        return call_xbox(host, port, "POST", "/api/probe/memory/allocator-matrix", body, timeout=180.0)
    if name == "xbox_debugger_boundary":
        body = {k: v for k, v in args.items() if k in ("attach", "child_arg") and v is not None}
        return call_xbox(host, port, "POST", "/api/probe/debugger-boundary", body, timeout=30.0)
    if name == "xbox_helper_launch":
        return call_xbox(host, port, "POST", "/api/probe/helper/launch", {"group_id": args.get("group_id", "XboxProbeHelper")}, timeout=30.0)
    if name == "xbox_oop_background":
        return call_xbox(host, port, "POST", "/api/probe/oop-background", {}, timeout=30.0)
    if name == "xbox_system_observability":
        return call_xbox(host, port, "GET", "/api/probe/system-observability")
    if name == "xbox_memory_apis":
        return call_xbox(host, port, "POST", "/api/probe/memory/apis", {})
    if name == "xbox_memory_combined":
        return call_xbox(host, port, "POST", "/api/probe/memory/combined", args, timeout=180.0)
    if name == "xbox_memory_cachesize":
        return call_xbox(host, port, "POST", "/api/probe/memory/cachesize", args, timeout=180.0)
    if name == "xbox_memory_deep":
        return call_xbox(host, port, "POST", "/api/probe/memory/deep", args, timeout=180.0)
    if name == "xbox_memory_pager":
        return call_xbox(host, port, "POST", "/api/probe/memory/pager", args, timeout=120.0)
    if name == "xbox_bench":
        body = {k: v for k, v in args.items() if k not in ("host", "port") and v is not None}
        return call_xbox(host, port, "POST", "/api/probe/bench", body, timeout=1800.0)
    if name == "xbox_memory_x":
        body = {k: v for k, v in args.items() if k not in ("host", "port") and v is not None}
        return call_xbox(host, port, "POST", "/api/probe/memory/x", body, timeout=600.0)
    if name == "xbox_packagemanager":
        return call_xbox(host, port, "POST", "/api/probe/packagemanager", {})
    if name == "xbox_packagemanager_ops":
        return call_xbox(host, port, "POST", "/api/probe/packagemanager/ops", {})
    if name == "xbox_package_install":
        return call_xbox(host, port, "POST", "/api/probe/packagemanager/install", {"uri": args["uri"]}, timeout=120.0)
    if name == "xbox_package_remove":
        return call_xbox(host, port, "POST", "/api/probe/packagemanager/remove", {"full_name": args["full_name"]}, timeout=120.0)
    if name == "xbox_network_adapters":
        return call_xbox(host, port, "GET", "/api/probe/network/adapters")
    if name == "xbox_network_loopback":
        return call_xbox(host, port, "POST", "/api/probe/network/loopback", {})
    if name == "xbox_network_connect":
        return call_xbox(
            host, port, "POST", "/api/probe/network/connect",
            {"host": args["target_host"], "port": int(args["target_port"]), "proto": args.get("proto", "tcp"), "timeout_ms": int(args.get("timeout_ms", 2000))},
        )
    if name == "xbox_api_probe":
        body = {k: v for k, v in args.items() if k not in ("host", "port") and v is not None}
        return call_xbox(host, port, "POST", "/api/probe/api", body)
    if name == "xbox_d3d12_caps":
        return call_xbox(host, port, "POST", "/api/probe/d3d12", {})
    if name == "xbox_ffi_call":
        return call_xbox(host, port, "POST", "/api/probe/call", {
            "dll": args.get("dll", "kernelbase.dll"),
            "export": args["export"],
            "args": args.get("args") or [],
        })
    if name == "xbox_exec_x64":
        code_b64 = args.get("code_b64") or ""
        if not code_b64 and args.get("hex"):
            raw_hex = re.sub(r"[^0-9a-fA-F]", "", args["hex"])
            code_b64 = base64.b64encode(bytes.fromhex(raw_hex)).decode("ascii")
        payload = {
            "code_b64": code_b64,
            "u64_arg": int(args.get("u64_arg", 0)),
            "out_size": int(args.get("out_size", 4096)),
        }
        if args.get("input"):
            payload["input"] = args["input"]
        if args.get("input_b64"):
            payload["input_b64"] = args["input_b64"]
        return call_xbox(host, port, "POST", "/api/probe/exec_x64", payload)
    if name == "xbox_module_upload":
        dll_path = Path(args["dll"])
        raw_bytes = dll_path.read_bytes()
        q = urllib.parse.urlencode({
            "name": args.get("name") or dll_path.stem,
            "mode": args.get("mode") or "memory",
            "skip_dllmain": "1" if args.get("skip_dllmain") else "0",
        })
        return call_xbox_raw(host, port, f"/api/probe/module/upload?{q}", raw_bytes)
    if name == "xbox_module_run":
        return call_xbox(host, port, "POST", "/api/probe/module/run", {
            "name": args["name"],
            "entry": args.get("entry") or "ProbeEntry",
            "input": args.get("input") or "",
            "out_size": int(args.get("out_size", 65536)),
        }, timeout=120.0)
    if name == "xbox_module_list":
        return call_xbox(host, port, "GET", "/api/probe/module/list")
    if name == "xbox_module_unload":
        return call_xbox(host, port, "POST", "/api/probe/module/unload", {"name": args["name"]})
    if name == "xbox_compile_run":
        script = Path(__file__).resolve().parents[1] / "scripts" / "compile-module.ps1"
        src = Path(args["src"]).resolve()
        mod_name = args.get("name") or src.stem
        cmd_ps = ["pwsh", "-NoProfile", "-File", str(script), "-Source", str(src), "-Name", mod_name]
        if args.get("no_crt"):
            cmd_ps.append("-NoCrt")
        cp = subprocess.run(cmd_ps, capture_output=True, text=True)
        if cp.returncode != 0:
            return {"http_status": 0, "error": "compile_failed", "stdout": cp.stdout, "stderr": cp.stderr}
        dll_lines = [l.strip() for l in cp.stdout.splitlines() if l.strip().lower().endswith(".dll")]
        if not dll_lines:
            return {"http_status": 0, "error": "dll_path_not_found", "stdout": cp.stdout}
        dll_file = dll_lines[-1]
        up = dispatch_tool("xbox_module_upload", {
            "host": host, "port": port, "name": mod_name, "dll": dll_file,
            "mode": args.get("mode") or "memory", "skip_dllmain": bool(args.get("skip_dllmain", False)),
        }, host, port, wdp_port)
        if up.get("http_status") != 200 or not (up.get("data") or {}).get("ok"):
            return {"http_status": up.get("http_status", 0), "stage": "upload", "compile_log": cp.stdout.strip(), "upload": up}
        run = dispatch_tool("xbox_module_run", {
            "host": host, "port": port, "name": mod_name,
            "entry": args.get("entry") or "ProbeEntry",
            "input": args.get("input") or "",
            "out_size": int(args.get("out_size", 65536)),
        }, host, port, wdp_port)
        return {"http_status": run.get("http_status", 0), "compile_log": cp.stdout.strip(), "upload": up.get("data"), "run": run.get("data")}
    if name == "xbox_logs":
        return call_xbox(host, port, "GET", f"/api/logs?since={int(args.get('since', 0))}")
    return {"error": f"unknown tool: {name}"}


def run_mcp_stdio(default_host: str, default_port: int) -> None:
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            req = json.loads(line)
        except json.JSONDecodeError:
            continue
        req_id = req.get("id")
        method = req.get("method", "")
        params = req.get("params") or {}

        if method == "initialize":
            resp = {
                "jsonrpc": "2.0", "id": req_id,
                "result": {"protocolVersion": "2024-11-05", "capabilities": {"tools": {}}, "serverInfo": {"name": "xbox-probe-mcp", "version": "0.2.0"}},
            }
        elif method == "notifications/initialized":
            continue
        elif method == "tools/list":
            resp = {"jsonrpc": "2.0", "id": req_id, "result": {"tools": TOOLS}}
        elif method == "tools/call":
            res = dispatch_tool(params.get("name", ""), params.get("arguments") or {}, default_host, default_port)
            resp = {"jsonrpc": "2.0", "id": req_id, "result": {"content": [{"type": "text", "text": json.dumps(res, indent=2)}]}}
        else:
            if req_id is None:
                continue
            resp = {"jsonrpc": "2.0", "id": req_id, "error": {"code": -32601, "message": f"Method not found: {method}"}}

        sys.stdout.write(json.dumps(resp) + "\n")
        sys.stdout.flush()


def main() -> int:
    p = argparse.ArgumentParser(description="Xbox Dev Mode Probe & Device Portal CLI / MCP server")
    p.add_argument("--host", default=DEFAULT_HOST, help="Xbox IP (default: .env XBOX_IP)")
    p.add_argument("--port", type=int, default=DEFAULT_PORT, help="xbox-probe HTTP port (default: 8765)")
    p.add_argument("--wdp-port", type=int, default=DEFAULT_WDP_PORT, help="Device Portal HTTPS port (default: 11443)")
    p.add_argument("--mcp", action="store_true", help="Run as stdio MCP server")
    sub = p.add_subparsers(dest="cmd")

    # Probe (:8765) subcommands
    sub.add_parser("health")
    sub.add_parser("system")
    mouse = sub.add_parser("input-mouse")
    mouse.add_argument("--reset", action="store_true")
    lifecycle = sub.add_parser("lifecycle")
    lifecycle.add_argument("--reset", action="store_true")
    sub.add_parser("memory-info")
    ml = sub.add_parser("memory-limit"); ml.add_argument("--mb", type=int, default=8192)
    ms = sub.add_parser("memory-sweep")
    ms.add_argument("--mode", required=True, choices=["reserve", "commit_untouched", "commit_touched", "pagefile_map", "file_map"])
    ms.add_argument("--step", type=int, default=64); ms.add_argument("--max", type=int, default=6144)
    ms.add_argument("--rolling-view", action="store_true"); ms.add_argument("--path", default="")
    mr = sub.add_parser("memory-recovery")
    mr.add_argument("--step", type=int, default=256); mr.add_argument("--max", type=int, default=6144)
    mr.add_argument("--release", type=int, default=512)
    ma = sub.add_parser("memory-allocator-matrix")
    ma.add_argument("--allocator", choices=["virtualalloc", "heapalloc"], default="virtualalloc")
    ma.add_argument("--step", type=int, default=256); ma.add_argument("--max", type=int, default=6144)
    db = sub.add_parser("debugger-boundary")
    db.add_argument("--no-attach", action="store_true"); db.add_argument("--child-arg", default="--probe-child")
    hl = sub.add_parser("helper-launch"); hl.add_argument("--group-id", default="XboxProbeHelper")
    sub.add_parser("oop-background")
    sub.add_parser("system-observability")
    sub.add_parser("memory-apis")
    mc = sub.add_parser("memory-combined")
    mc.add_argument("--private-mb", type=int, default=4608)
    mc.add_argument("--file-mb", type=int, default=1024)
    mc.add_argument("--d3d-max-mb", type=int, default=4096)
    mc.add_argument("--d3d-step-mb", type=int, default=64)
    mc.add_argument("--bench-mb", type=int, default=256)
    mc.add_argument("--d3d-solo", action="store_true")
    cs = sub.add_parser("memory-cachesize")
    cs.add_argument("--private-mb", type=int, default=0)
    cs.add_argument("--total-mb", type=int, default=4096)
    cs.add_argument("--step-mb", type=int, default=128)
    md = sub.add_parser("memory-deep")
    md.add_argument("--private-mb", type=int, default=0)
    mp = sub.add_parser("memory-pager")
    mp.add_argument("--virtual-gb", type=int, default=8)
    mp.add_argument("--faults", type=int, default=512)
    mx = sub.add_parser("memory-x", help="Phase 2 >5 GB exploration: vm|commit|alias|quota|compress|io")
    mx.add_argument("--test", required=True, choices=["vm", "commit", "alias", "quota", "compress", "io"])
    mx.add_argument("--private-mb", type=int, default=None); mx.add_argument("--section-mb", type=int, default=None)
    mx.add_argument("--file-mb", type=int, default=None); mx.add_argument("--unique-mb", type=int, default=None)
    mx.add_argument("--virtual-mb", type=int, default=None); mx.add_argument("--churn", type=int, default=None)
    mx.add_argument("--view-mb", type=int, default=None); mx.add_argument("--mb", type=int, default=None)
    mx.add_argument("--reads", type=int, default=None)
    mx.add_argument("--backing", default=None, choices=["reserve", "commit", "file"])
    mx.add_argument("--d3d-mb", type=int, default=None)
    bn = sub.add_parser("bench", help="Sustained load + real codecs: stress|codec|zram|ioring (live on TV HUD)")
    bn.add_argument("--test", required=True, choices=["stress", "codec", "zram", "zram2", "ioring"])
    for a in ("threads", "seconds", "mem-mb", "mb", "chunk-kb", "virtual-mb", "hot-mb", "pool-mb", "ops", "window-mb",
              "reserve-mb", "evictors"):
        bn.add_argument(f"--{a}", type=int, default=None)
    bn.add_argument("--no-pin", action="store_true"); bn.add_argument("--data", default=None)
    sub.add_parser("packagemanager")
    sub.add_parser("packagemanager-ops")
    pi = sub.add_parser("package-install"); pi.add_argument("--uri", required=True)
    pr = sub.add_parser("package-remove"); pr.add_argument("--full-name", required=True)
    sub.add_parser("adapters")
    sub.add_parser("loopback")
    nc = sub.add_parser("connect")
    nc.add_argument("--target-host", required=True); nc.add_argument("--target-port", type=int, required=True)
    nc.add_argument("--proto", default="tcp", choices=["tcp", "udp"]); nc.add_argument("--timeout-ms", type=int, default=2000)
    ap = sub.add_parser("api")
    ap.add_argument("--dll", default=""); ap.add_argument("--exports", nargs="*", default=[])
    ap.add_argument("--dump-exports", default=""); ap.add_argument("--filter", default="")
    ap.add_argument("--limit", type=int, default=200); ap.add_argument("--winrt", nargs="*", default=[])
    sub.add_parser("d3d12")
    fc = sub.add_parser("call")
    fc.add_argument("--dll", default="kernelbase.dll"); fc.add_argument("--export", required=True)
    fc.add_argument("--args", nargs="*", default=[])
    ex = sub.add_parser("exec-x64")
    ex.add_argument("--hex", default=""); ex.add_argument("--b64", default="")
    ex.add_argument("--input", default=""); ex.add_argument("--u64-arg", type=lambda x: int(x, 0), default=0)
    ex.add_argument("--out-size", type=int, default=4096)
    mu = sub.add_parser("module-upload")
    mu.add_argument("--name", default=""); mu.add_argument("--dll", required=True)
    mu.add_argument("--mode", default="memory", choices=["memory", "native"])
    mu.add_argument("--skip-dllmain", action="store_true")
    mr = sub.add_parser("module-run")
    mr.add_argument("--name", required=True); mr.add_argument("--entry", default="ProbeEntry")
    mr.add_argument("--input", default=""); mr.add_argument("--out-size", type=int, default=65536)
    sub.add_parser("module-list")
    mlu = sub.add_parser("module-unload"); mlu.add_argument("--name", required=True)
    cr = sub.add_parser("compile-run")
    cr.add_argument("--src", required=True); cr.add_argument("--name", default="")
    cr.add_argument("--entry", default="ProbeEntry"); cr.add_argument("--input", default="")
    cr.add_argument("--mode", default="memory", choices=["memory", "native"])
    cr.add_argument("--no-crt", action="store_true"); cr.add_argument("--skip-dllmain", action="store_true")
    cr.add_argument("--out-size", type=int, default=65536)
    lg = sub.add_parser("logs"); lg.add_argument("--since", type=int, default=0)

    # Device Portal (:11443) subcommands
    sub.add_parser("wdp-info")
    wp = sub.add_parser("wdp-packages"); wp.add_argument("--filter", default="")
    sub.add_parser("wdp-processes")
    sub.add_parser("wdp-running")
    wl = sub.add_parser("wdp-launch"); wl.add_argument("--pfn", default="XboxUwpLab.Probe")
    ws = sub.add_parser("wdp-stop"); ws.add_argument("--pfn", default="XboxUwpLab.Probe")
    wset = sub.add_parser("wdp-settings")
    wset.add_argument("--set-name", default="")
    wset.add_argument("--set-value", default="")
    wsc = sub.add_parser("wdp-screenshot"); wsc.add_argument("--out", default="out/xbox-screenshot.png")
    sub.add_parser("wdp-dumps")
    wd = sub.add_parser("wdp-devices"); wd.add_argument("--filter", default="")
    wr = sub.add_parser("wdp-reg"); wr.add_argument("--root", default=""); wr.add_argument("--subkey", default="")
    wf = sub.add_parser("wdp-fs"); wf.add_argument("--folder", default="LocalAppData")
    wf.add_argument("--package", default=""); wf.add_argument("--path", default="")

    args = p.parse_args()
    if args.mcp:
        run_mcp_stdio(args.host, args.port)
        return 0
    if not args.cmd:
        p.print_help()
        return 1

    if args.cmd.startswith("wdp-"):
        result = dispatch_tool(args.cmd, vars(args), args.host, args.port, args.wdp_port)
        print(json.dumps(result, indent=2))
        return 0 if result.get("http_status") in (200, 202, 204) else 1

    mapping = {
        "health": ("xbox_health", {}),
        "system": ("xbox_system", {}),
        "input-mouse": ("xbox_input_mouse", {"reset": getattr(args, "reset", False)}),
        "lifecycle": ("xbox_lifecycle", {"reset": getattr(args, "reset", False)}),
        "memory-info": ("xbox_memory_info", {}),
        "memory-limit": ("xbox_memory_limit", {"request_mb": getattr(args, "mb", 8192)}),
        "memory-sweep": ("xbox_memory_sweep", {"mode": getattr(args, "mode", "commit_touched"), "step_mb": getattr(args, "step", 64), "max_mb": getattr(args, "max", 6144), "rolling_view": getattr(args, "rolling_view", False), "path": getattr(args, "path", "")}),
        "memory-recovery": ("xbox_memory_recovery", {"step_mb": getattr(args, "step", 256), "max_mb": getattr(args, "max", 6144), "release_mb": getattr(args, "release", 512)}),
        "memory-allocator-matrix": ("xbox_memory_allocator_matrix", {"allocator": getattr(args, "allocator", "virtualalloc"), "step_mb": getattr(args, "step", 256), "max_mb": getattr(args, "max", 6144)}),
        "debugger-boundary": ("xbox_debugger_boundary", {"attach": not getattr(args, "no_attach", False), "child_arg": getattr(args, "child_arg", "--probe-child")}),
        "helper-launch": ("xbox_helper_launch", {"group_id": getattr(args, "group_id", "XboxProbeHelper")}),
        "oop-background": ("xbox_oop_background", {}),
        "system-observability": ("xbox_system_observability", {}),
        "memory-apis": ("xbox_memory_apis", {}),
        "memory-combined": ("xbox_memory_combined", {
            "private_mb": getattr(args, "private_mb", 4608),
            "file_mb": getattr(args, "file_mb", 1024),
            "d3d_max_mb": getattr(args, "d3d_max_mb", 4096),
            "d3d_step_mb": getattr(args, "d3d_step_mb", 64),
            "bench_mb": getattr(args, "bench_mb", 256),
            "d3d_solo": getattr(args, "d3d_solo", False),
        }),
        "memory-cachesize": ("xbox_memory_cachesize", {
            "private_mb": getattr(args, "private_mb", 0),
            "total_mb": getattr(args, "total_mb", 4096),
            "step_mb": getattr(args, "step_mb", 128),
        }),
        "memory-deep": ("xbox_memory_deep", {"private_mb": getattr(args, "private_mb", 0)}),
        "memory-pager": ("xbox_memory_pager", {
            "virtual_gb": getattr(args, "virtual_gb", 8),
            "faults": getattr(args, "faults", 512),
        }),
        "memory-x": ("xbox_memory_x", {k: getattr(args, k, None) for k in (
            "test", "private_mb", "section_mb", "file_mb", "unique_mb", "virtual_mb", "churn", "view_mb", "mb", "reads",
            "backing", "d3d_mb")}),
        "bench": ("xbox_bench", {**{k: getattr(args, k, None) for k in (
            "test", "threads", "seconds", "mem_mb", "mb", "chunk_kb", "virtual_mb", "hot_mb", "pool_mb", "ops",
            "window_mb", "data", "reserve_mb", "evictors")}, **({"pin": False} if getattr(args, "no_pin", False) else {})}),
        "packagemanager": ("xbox_packagemanager", {}),
        "packagemanager-ops": ("xbox_packagemanager_ops", {}),
        "package-install": ("xbox_package_install", {"uri": getattr(args, "uri", "")}),
        "package-remove": ("xbox_package_remove", {"full_name": getattr(args, "full_name", "")}),
        "adapters": ("xbox_network_adapters", {}),
        "loopback": ("xbox_network_loopback", {}),
        "connect": ("xbox_network_connect", {"target_host": getattr(args, "target_host", ""), "target_port": getattr(args, "target_port", 11443), "proto": getattr(args, "proto", "tcp"), "timeout_ms": getattr(args, "timeout_ms", 2000)}),
        "api": ("xbox_api_probe", {"dll": getattr(args, "dll", ""), "exports": getattr(args, "exports", []), "dump_exports": getattr(args, "dump_exports", ""), "filter": getattr(args, "filter", ""), "limit": getattr(args, "limit", 200), "winrt_classes": getattr(args, "winrt", [])}),
        "d3d12": ("xbox_d3d12_caps", {}),
        "call": ("xbox_ffi_call", {"dll": getattr(args, "dll", "kernelbase.dll"), "export": getattr(args, "export", ""), "args": getattr(args, "args", [])}),
        "exec-x64": ("xbox_exec_x64", {"hex": getattr(args, "hex", ""), "code_b64": getattr(args, "b64", ""), "input": getattr(args, "input", ""), "u64_arg": getattr(args, "u64_arg", 0), "out_size": getattr(args, "out_size", 4096)}),
        "module-upload": ("xbox_module_upload", {"name": getattr(args, "name", ""), "dll": getattr(args, "dll", ""), "mode": getattr(args, "mode", "memory"), "skip_dllmain": getattr(args, "skip_dllmain", False)}),
        "module-run": ("xbox_module_run", {"name": getattr(args, "name", ""), "entry": getattr(args, "entry", "ProbeEntry"), "input": getattr(args, "input", ""), "out_size": getattr(args, "out_size", 65536)}),
        "module-list": ("xbox_module_list", {}),
        "module-unload": ("xbox_module_unload", {"name": getattr(args, "name", "")}),
        "compile-run": ("xbox_compile_run", {"src": getattr(args, "src", ""), "name": getattr(args, "name", ""), "entry": getattr(args, "entry", "ProbeEntry"), "input": getattr(args, "input", ""), "mode": getattr(args, "mode", "memory"), "no_crt": getattr(args, "no_crt", False), "skip_dllmain": getattr(args, "skip_dllmain", False), "out_size": getattr(args, "out_size", 65536)}),
        "logs": ("xbox_logs", {"since": getattr(args, "since", 0)}),
    }
    tool, targs = mapping[args.cmd]
    result = dispatch_tool(tool, targs, args.host, args.port, args.wdp_port)
    print(json.dumps(result, indent=2))
    return 0 if result.get("http_status") == 200 else 1


if __name__ == "__main__":
    raise SystemExit(main())
