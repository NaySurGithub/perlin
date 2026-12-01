#!/usr/bin/env python3
"""Small MCP stdio bridge for Perlin's authenticated localhost developer endpoint.
No dependencies or network listener. Start Perlin separately; pass its control token
through PERLIN_CONTROL_TOKEN and port through PERLIN_CONTROL_PORT.
"""
import base64
import json
import os
import sys
import time
import urllib.error
import urllib.request


def request(path, data=None):
    token = os.environ.get("PERLIN_CONTROL_TOKEN", "")
    if not token:
        raise RuntimeError("Set PERLIN_CONTROL_TOKEN to the token printed by Perlin")
    port = int(os.environ.get("PERLIN_CONTROL_PORT", "39000"))
    if not 1024 <= port <= 65535:
        raise ValueError("Invalid control port")
    headers = {"X-Perlin-Token": token}
    payload = None
    if data is not None:
        headers["Content-Type"] = "application/json"
        payload = json.dumps(data, allow_nan=False).encode()
    req = urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=payload, headers=headers)
    # Never route credentials through an HTTP proxy or follow a redirect.
    class NoRedirect(urllib.request.HTTPRedirectHandler):
        def redirect_request(self, *args, **kwargs):
            return None
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())
    with opener.open(req, timeout=10) as resp:
        return resp.status, resp.headers.get_content_type(), resp.read(32 * 1024 * 1024 + 1)


def tool(name, description, properties=None, required=(), additional=False):
    return {"name": name, "description": description, "inputSchema": {
        "type": "object", "properties": properties or {}, "required": list(required),
        "additionalProperties": additional}}


TOOLS = [
    tool("state", "Read client, player, connection, and probe state."),
    tool("frame", "Read a JPEG of the offscreen or visible client frame."),
    tool("command", "Submit a developer control command. See ClientControl.hpp for fields.",
         {"op": {"type": "string", "enum": ["input", "release", "look", "key", "character", "pointer", "scroll", "mouse", "chat", "command", "probe", "shutdown"]}}, ["op"], True),
    tool("replay_submit", "Submit a typed replay action: 0 record start, 1 stop, 2 open, 3 close, 4 seek, 5 transport, 6 set timeline, 7 save, 8 export, 9 cancel, 10 marker. Times are milliseconds.", {
        "action": {"type": "integer", "minimum": 0, "maximum": 10}, "path": {"type": "string"},
        "timeMs": {"type": "number"}, "paused": {"type": "boolean"}, "speed": {"type": "number"},
        "cameraMode": {"type": "integer", "minimum": 0, "maximum": 2}, "timeline": {"type": "object"},
        "exportSettings": {"type": "object"}, "marker": {"type": "string"}}, ["action"]),
    tool("replay_result", "Check completion of a replay command ticket.", {"ticket": {"type": "integer", "minimum": 1}}, ["ticket"]),
    tool("replay_status", "Read current recording, playback, and export status."),
    tool("replay_timeline", "Read the current camera, speed, and world-time tracks."),
]


def call(name, args):
    if name == "frame":
        for _ in range(20):
            status, mime, data = request("/frame")
            if status == 200 and mime == "image/jpeg" and len(data) <= 32 * 1024 * 1024:
                return {"content": [{"type": "image", "mimeType": mime, "data": base64.b64encode(data).decode()}]}
            time.sleep(0.1)
        raise RuntimeError("No rendered frame available yet")
    if name == "command":
        status, _, data = request("/command", args)
    elif name == "replay_submit":
        status, _, data = request("/replay/submit", args)
    elif name == "replay_result":
        ticket = args.get("ticket")
        if type(ticket) is not int or ticket < 1:
            raise ValueError("Invalid ticket")
        status, _, data = request(f"/replay/result?ticket={ticket}")
    else:
        paths = {"state": "/state", "replay_status": "/replay/status", "replay_timeline": "/replay/timeline"}
        if name not in paths:
            raise ValueError("Unknown tool")
        status, _, data = request(paths[name])
    if len(data) > 32 * 1024 * 1024:
        raise RuntimeError("Response too large")
    return {"content": [{"type": "text", "text": data.decode("utf-8")}], "isError": status >= 400}


def dispatch(msg):
    method = msg.get("method")
    params = msg.get("params") or {}
    if method == "initialize":
        version = params.get("protocolVersion")
        return {"protocolVersion": version if version in ("2024-11-05", "2025-03-26", "2025-06-18", "2025-11-25") else "2025-11-25",
                "capabilities": {"tools": {}}, "serverInfo": {"name": "perlin-control", "version": "1.0.0"}}
    if method == "ping":
        return {}
    if method == "tools/list":
        return {"tools": TOOLS}
    if method == "tools/call":
        try:
            return call(params.get("name"), params.get("arguments") or {})
        except (OSError, ValueError, RuntimeError) as exc:
            return {"isError": True, "content": [{"type": "text", "text": str(exc)}]}
    raise LookupError("Method not found")


def main():
    for line in sys.stdin:
        try:
            msg = json.loads(line)
        except ValueError:
            print(json.dumps({"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": "Parse error"}}), flush=True)
            continue
        if not isinstance(msg, dict) or msg.get("jsonrpc") != "2.0" or not isinstance(msg.get("method"), str):
            print(json.dumps({"jsonrpc": "2.0", "id": None, "error": {"code": -32600, "message": "Invalid request"}}), flush=True)
            continue
        if "id" not in msg:
            continue  # Notifications, including notifications/initialized, have no response.
        response = {"jsonrpc": "2.0", "id": msg["id"]}
        try:
            response["result"] = dispatch(msg)
        except LookupError as exc:
            response["error"] = {"code": -32601, "message": str(exc)}
        except Exception:
            response["error"] = {"code": -32603, "message": "Internal error"}
        print(json.dumps(response), flush=True)


if __name__ == "__main__":
    main()
