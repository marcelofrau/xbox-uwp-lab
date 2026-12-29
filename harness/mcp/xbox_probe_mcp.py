#!/usr/bin/env python3
"""
xbox_probe_mcp.py — Dual-mode PC bridge for the Xbox Dev Mode UWP Probe Harness.
Zero external dependencies (Python 3 stdlib only).

Modes:
  1. Stdio MCP Server (default when run with --mcp):
       python xbox_probe_mcp.py --mcp --host 192.168.1.50
     Exposes structured probe tools to Antigravity / Claude / Codex.

  2. Direct CLI:
       python xbox_probe_mcp.py --host 192.168.1.50 health
       python xbox_probe_mcp.py --host 192.168.1.50 system
       python xbox_probe_mcp.py --host 192.168.1.50 memory-info
       python xbox_probe_mcp.py --host 192.168.1.50 memory-limit --mb 8192
       python xbox_probe_mcp.py --host 192.168.1.50 memory-sweep --mode file_map --step 128 --max 8192
       python xbox_probe_mcp.py --host 192.168.1.50 memory-apis
       python xbox_probe_mcp.py --host 192.168.1.50 adapters
       python xbox_probe_mcp.py --host 192.168.1.50 loopback
       python xbox_probe_mcp.py --host 192.168.1.50 connect --target-host 127.0.0.1 --target-port 11443
       python xbox_probe_mcp.py --host 192.168.1.50 api --dump-exports kernelbase.dll --filter Alloc
       python xbox_probe_mcp.py --host 192.168.1.50 d3d12
       python xbox_probe_mcp.py --host 192.168.1.50 logs --since 0
"""

from __future__ import annotations

import argparse
import http.client
import json
import os
import sys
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


TOOLS = [
    {
        "name": "xbox_health",
        "description": "Check Xbox probe liveness, version, RAM usage/limit, debugger flag, and LAN IPs.",
        "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}},
    },
    {
        "name": "xbox_system",
        "description": "Query OS version, GamingDeviceModelInformation, Zen 2 CPUID features, HDMI modes, and UWP storage paths.",
        "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}},
    },
    {
        "name": "xbox_memory_info",
        "description": "Query MemoryManager usage/limit, GlobalMemoryStatusEx, SystemInfo, and large-page minimum.",
        "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}},
    },
    {
        "name": "xbox_memory_limit",
        "description": "Call MemoryManager::TrySetAppMemoryUsageLimit(request_mb) on Xbox and report before/after ceilings.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "request_mb": {"type": "integer", "default": 8192},
                "host": {"type": "string"},
                "port": {"type": "integer"},
            },
            "required": ["request_mb"],
        },
    },
    {
        "name": "xbox_memory_sweep",
        "description": "Sweep allocations up to max_mb in step_mb increments across modes: reserve, commit_untouched, commit_touched, pagefile_map, or disk-backed file_map.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "mode": {"type": "string", "enum": ["reserve", "commit_untouched", "commit_touched", "pagefile_map", "file_map"]},
                "step_mb": {"type": "integer", "default": 64},
                "max_mb": {"type": "integer", "default": 6144},
                "rolling_view": {"type": "boolean", "default": False},
                "path": {"type": "string"},
                "host": {"type": "string"},
                "port": {"type": "integer"},
            },
            "required": ["mode"],
        },
    },
    {
        "name": "xbox_memory_apis",
        "description": "Probe VirtualAlloc2FromApp placeholder aliasing, MEM_LARGE_PAGES, Offer/Reclaim/DiscardVirtualMemory, and W^X RW->RX / RX->RW / Dual-View.",
        "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}},
    },
    {
        "name": "xbox_network_adapters",
        "description": "Enumerate WinRT hostnames and GetAdaptersAddresses IPv4/IPv6 interfaces inside Xbox AppContainer.",
        "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}},
    },
    {
        "name": "xbox_network_loopback",
        "description": "Run the 9-way loopback & local IPC matrix (Winsock2 TCP/UDP 127.0.0.1/::1/LAN IP, AF_UNIX, local Named Pipe, WinRT StreamSocket).",
        "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}},
    },
    {
        "name": "xbox_network_connect",
        "description": "Probe outbound TCP or UDP connectivity from inside Xbox AppContainer to any host:port (e.g. 127.0.0.1:11443).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "target_host": {"type": "string"},
                "target_port": {"type": "integer"},
                "proto": {"type": "string", "enum": ["tcp", "udp"], "default": "tcp"},
                "timeout_ms": {"type": "integer", "default": 2000},
                "host": {"type": "string"},
                "port": {"type": "integer"},
            },
            "required": ["target_host", "target_port"],
        },
    },
    {
        "name": "xbox_api_probe",
        "description": "Check DLL exports (GetProcAddress), walk in-memory PE Export Table with filter, and probe WinRT RoGetActivationFactory classes.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "dll": {"type": "string"},
                "exports": {"type": "array", "items": {"type": "string"}},
                "dump_exports": {"type": "string"},
                "filter": {"type": "string"},
                "limit": {"type": "integer", "default": 200},
                "winrt_classes": {"type": "array", "items": {"type": "string"}},
                "host": {"type": "string"},
                "port": {"type": "integer"},
            },
        },
    },
    {
        "name": "xbox_d3d12_caps",
        "description": "Enumerate DXGI adapters and D3D12 CheckFeatureSupport (OPTIONS..OPTIONS12, shader model, wave size, UMA).",
        "inputSchema": {"type": "object", "properties": {"host": {"type": "string"}, "port": {"type": "integer"}}},
    },
    {
        "name": "xbox_logs",
        "description": "Fetch ring-buffered structured logs from the Xbox probe app.",
        "inputSchema": {
            "type": "object",
            "properties": {"since": {"type": "integer", "default": 0}, "host": {"type": "string"}, "port": {"type": "integer"}},
        },
    },
]


def dispatch_tool(name: str, args: dict[str, Any], default_host: str, default_port: int) -> dict[str, Any]:
    host = args.get("host") or default_host
    port = int(args.get("port") or default_port)

    if name == "xbox_health":
        return call_xbox(host, port, "GET", "/api/health")
    if name == "xbox_system":
        return call_xbox(host, port, "GET", "/api/system")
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
    if name == "xbox_memory_apis":
        return call_xbox(host, port, "POST", "/api/probe/memory/apis", {})
    if name == "xbox_network_adapters":
        return call_xbox(host, port, "GET", "/api/probe/network/adapters")
    if name == "xbox_network_loopback":
        return call_xbox(host, port, "POST", "/api/probe/network/loopback", {})
    if name == "xbox_network_connect":
        return call_xbox(
            host,
            port,
            "POST",
            "/api/probe/network/connect",
            {
                "host": args["target_host"],
                "port": int(args["target_port"]),
                "proto": args.get("proto", "tcp"),
                "timeout_ms": int(args.get("timeout_ms", 2000)),
            },
        )
    if name == "xbox_api_probe":
        body = {k: v for k, v in args.items() if k not in ("host", "port") and v is not None}
        return call_xbox(host, port, "POST", "/api/probe/api", body)
    if name == "xbox_d3d12_caps":
        return call_xbox(host, port, "POST", "/api/probe/d3d12", {})
    if name == "xbox_logs":
        since = int(args.get("since", 0))
        return call_xbox(host, port, "GET", f"/api/logs?since={since}")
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
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {
                    "protocolVersion": "2024-11-05",
                    "capabilities": {"tools": {}},
                    "serverInfo": {"name": "xbox-probe-mcp", "version": "0.1.0"},
                },
            }
        elif method == "notifications/initialized":
            continue
        elif method == "tools/list":
            resp = {"jsonrpc": "2.0", "id": req_id, "result": {"tools": TOOLS}}
        elif method == "tools/call":
            tool_name = params.get("name", "")
            tool_args = params.get("arguments") or {}
            res = dispatch_tool(tool_name, tool_args, default_host, default_port)
            resp = {
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {"content": [{"type": "text", "text": json.dumps(res, indent=2)}]},
            }
        else:
            if req_id is None:
                continue
            resp = {"jsonrpc": "2.0", "id": req_id, "error": {"code": -32601, "message": f"Method not found: {method}"}}

        sys.stdout.write(json.dumps(resp) + "\n")
        sys.stdout.flush()


def main() -> int:
    p = argparse.ArgumentParser(description="Xbox Dev Mode Probe Harness MCP server & CLI")
    p.add_argument("--host", default=DEFAULT_HOST, help="Xbox IP (default: $XBOX_IP or 127.0.0.1)")
    p.add_argument("--port", type=int, default=DEFAULT_PORT, help="Probe HTTP port (default: 8765)")
    p.add_argument("--mcp", action="store_true", help="Run as stdio MCP server")
    sub = p.add_subparsers(dest="cmd")

    sub.add_parser("health")
    sub.add_parser("system")
    sub.add_parser("memory-info")

    ml = sub.add_parser("memory-limit")
    ml.add_argument("--mb", type=int, default=8192)

    ms = sub.add_parser("memory-sweep")
    ms.add_argument("--mode", required=True, choices=["reserve", "commit_untouched", "commit_touched", "pagefile_map", "file_map"])
    ms.add_argument("--step", type=int, default=64)
    ms.add_argument("--max", type=int, default=6144)
    ms.add_argument("--rolling-view", action="store_true")
    ms.add_argument("--path", default="")

    sub.add_parser("memory-apis")
    sub.add_parser("adapters")
    sub.add_parser("loopback")

    nc = sub.add_parser("connect")
    nc.add_argument("--target-host", required=True)
    nc.add_argument("--target-port", type=int, required=True)
    nc.add_argument("--proto", default="tcp", choices=["tcp", "udp"])
    nc.add_argument("--timeout-ms", type=int, default=2000)

    ap = sub.add_parser("api")
    ap.add_argument("--dll", default="")
    ap.add_argument("--exports", nargs="*", default=[])
    ap.add_argument("--dump-exports", default="")
    ap.add_argument("--filter", default="")
    ap.add_argument("--limit", type=int, default=200)
    ap.add_argument("--winrt", nargs="*", default=[])

    sub.add_parser("d3d12")

    lg = sub.add_parser("logs")
    lg.add_argument("--since", type=int, default=0)

    args = p.parse_args()
    if args.mcp:
        run_mcp_stdio(args.host, args.port)
        return 0
    if not args.cmd:
        p.print_help()
        return 1

    mapping = {
        "health": ("xbox_health", {}),
        "system": ("xbox_system", {}),
        "memory-info": ("xbox_memory_info", {}),
        "memory-limit": ("xbox_memory_limit", {"request_mb": getattr(args, "mb", 8192)}),
        "memory-sweep": (
            "xbox_memory_sweep",
            {
                "mode": getattr(args, "mode", "commit_touched"),
                "step_mb": getattr(args, "step", 64),
                "max_mb": getattr(args, "max", 6144),
                "rolling_view": getattr(args, "rolling_view", False),
                "path": getattr(args, "path", ""),
            },
        ),
        "memory-apis": ("xbox_memory_apis", {}),
        "adapters": ("xbox_network_adapters", {}),
        "loopback": ("xbox_network_loopback", {}),
        "connect": (
            "xbox_network_connect",
            {
                "target_host": getattr(args, "target_host", ""),
                "target_port": getattr(args, "target_port", 11443),
                "proto": getattr(args, "proto", "tcp"),
                "timeout_ms": getattr(args, "timeout_ms", 2000),
            },
        ),
        "api": (
            "xbox_api_probe",
            {
                "dll": getattr(args, "dll", ""),
                "exports": getattr(args, "exports", []),
                "dump_exports": getattr(args, "dump_exports", ""),
                "filter": getattr(args, "filter", ""),
                "limit": getattr(args, "limit", 200),
                "winrt_classes": getattr(args, "winrt", []),
            },
        ),
        "d3d12": ("xbox_d3d12_caps", {}),
        "logs": ("xbox_logs", {"since": getattr(args, "since", 0)}),
    }
    tool, targs = mapping[args.cmd]
    result = dispatch_tool(tool, targs, args.host, args.port)
    print(json.dumps(result, indent=2))
    return 0 if result.get("http_status") == 200 else 1


if __name__ == "__main__":
    raise SystemExit(main())
