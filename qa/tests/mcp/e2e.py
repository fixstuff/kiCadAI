#!/usr/bin/env python3
"""End-to-end check of KiCad's built-in MCP server against a running instance.

Standard library only.  Run KiCad (the project manager or any editor), then:

    python3 qa/tests/mcp/e2e.py            # PORT=8380 unless overridden

Every step prints PASS or FAIL; the exit code is 1 on any failure and 2 when the server
cannot be reached at all.  The board-level steps run only when a PCB editor is open with a
board loaded; they read, never write.
"""

import json
import os
import sys
import urllib.error
import urllib.request

PORT = int(os.environ.get("PORT", "8380"))
BASE = f"http://127.0.0.1:{PORT}"
MCP = BASE + "/mcp"

failures = 0
next_id = 0


def report(ok, label, detail=""):
    global failures
    if not ok:
        failures += 1
    print(("PASS" if ok else "FAIL"), label, detail if not ok else "")


def http(method, url, body=None, headers=None, timeout=60):
    data = body.encode() if isinstance(body, str) else body
    request = urllib.request.Request(url, data=data, method=method, headers=headers or {})
    try:
        with urllib.request.urlopen(request, timeout=timeout) as response:
            return response.status, dict(response.headers), response.read()
    except urllib.error.HTTPError as error:
        return error.code, dict(error.headers), error.read()


def rpc(method, params=None, notification=False):
    global next_id
    message = {"jsonrpc": "2.0", "method": method, "params": params or {}}
    if not notification:
        next_id += 1
        message["id"] = next_id
    status, headers, body = http(
        "POST", MCP, json.dumps(message), {"Content-Type": "application/json"}
    )
    return status, headers, (json.loads(body) if body else None)


def call(tool, arguments=None):
    status, _, reply = rpc("tools/call", {"name": tool, "arguments": arguments or {}})
    if status != 200 or reply is None or "result" not in reply:
        return None, f"HTTP {status}: {reply}"
    result = reply["result"]
    text = next((c["text"] for c in result["content"] if c["type"] == "text"), "")
    if result.get("isError"):
        return None, text
    return json.loads(text), None


def main():
    # Reachability
    try:
        status, _, body = http("GET", BASE + "/health")
    except urllib.error.URLError:
        print(f"cannot reach {BASE}: is KiCad running with the MCP server on?")
        return 2
    report(status == 200 and b"tools:" in body, "GET /health")

    # Handshake
    status, _, reply = rpc("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                                          "clientInfo": {"name": "e2e", "version": "0"}})
    result = (reply or {}).get("result", {})
    report(status == 200 and result.get("protocolVersion") == "2025-06-18", "initialize")
    report(result.get("serverInfo", {}).get("name") == "kicad", "serverInfo.name == kicad")
    report("instructions" in result, "instructions present")

    status, _, body = rpc("notifications/initialized", notification=True)
    report(status == 202 and body is None, "notifications/initialized -> 202 empty")

    # Tool table
    status, _, reply = rpc("tools/list")
    tools = {t["name"]: t for t in (reply or {}).get("result", {}).get("tools", [])}
    wanted = {"kicad_status", "kicad_api_list", "kicad_api_schema", "kicad_api_call"}
    report(wanted <= set(tools), "tools/list has the built-in tools", str(sorted(tools)))
    report(
        "type" in tools.get("kicad_api_call", {}).get("inputSchema", {}).get("required", []),
        "kicad_api_call.inputSchema.required has type",
    )

    # Built-in tools
    status_result, error = call("kicad_status")
    report(status_result is not None and "kicad_version" in status_result, "kicad_status", error)
    if status_result:
        print("     version:", status_result["kicad_version"])
        print("     open documents:", json.dumps(status_result.get("open_documents")))

    listing, error = call("kicad_api_list")
    report(listing is not None and listing.get("count", 0) > 0, "kicad_api_list", error)
    shorts = {t["short"] for t in (listing or {}).get("types", [])}
    report("GetVersion" in shorts and "Ping" in shorts, "api list has GetVersion and Ping")

    filtered, error = call("kicad_api_list", {"filter": "netclass"})
    report(filtered is not None and all("etClass" in t["request"] or "netclass" in t["request"].lower()
                                        for t in filtered["types"]), "kicad_api_list filter", error)

    schema, error = call("kicad_api_schema", {"type": "GetVersion"})
    report(schema is not None and schema.get("type") == "kiapi.common.commands.GetVersion",
           "kicad_api_schema GetVersion resolves the full name", error)
    report(schema is not None and "version" in schema.get("response_schema", {}).get("properties", {}),
           "GetVersion response schema has version")

    track, error = call("kicad_api_schema", {"type": "kiapi.board.types.Track"})
    report(track is not None and "start" in track["schema"]["properties"], "item type schema (Track)", error)

    version, error = call("kicad_api_call", {"type": "GetVersion", "request": {}})
    report(version is not None and version.get("status") == "AS_OK"
           and "full_version" in version.get("response", {}).get("version", {}),
           "kicad_api_call GetVersion", error)

    ping, error = call("kicad_api_call", {"type": "Ping"})
    report(ping is not None and ping.get("status") == "AS_OK", "kicad_api_call Ping (no request)", error)

    _, error = call("kicad_api_call", {"type": "NoSuchRequest"})
    report(error is not None and "NoSuchRequest" in error, "unknown request type is a tool error", error)

    _, error = call("kicad_api_call", {"type": "GetVersion", "request": {"bogus_field": 1}})
    report(error is not None and "bogus_field" in error, "a made-up field fails loudly", error)

    def image_block_ok(tool, arguments=None):
        status, _, reply = rpc("tools/call", {"name": tool, "arguments": arguments or {}})
        result = (reply or {}).get("result", {})
        if status != 200 or result.get("isError"):
            return False, str(result.get("content"))
        blocks = result.get("content", [])
        image = next((b for b in blocks if b.get("type") == "image"), None)
        text = next((b for b in blocks if b.get("type") == "text"), None)
        if image is None or text is None:
            return False, "expected an image block and a text block"
        import base64
        raw = base64.b64decode(image["data"])
        if not raw.startswith(b"\x89PNG\r\n\x1a\n"):
            return False, "image is not a PNG"
        if "png_base64" in text["text"]:
            return False, "base64 leaked into the text block"
        return True, ""

    # Board-level steps when a PCB editor is open (reads, a DRC run, and a dry-run stage)
    pcbs = (status_result or {}).get("open_documents", {}).get("pcb", [])
    if pcbs:
        items, error = call("kicad_api_call", {"type": "GetItems",
                                               "request": {"types": ["KOT_PCB_FOOTPRINT"]}})
        report(items is not None and "items" in items.get("response", {}),
               "GetItems with the header filled in for us", error)
        if items:
            print("     footprints:", len(items["response"]["items"]))
        nets, error = call("kicad_api_call", {"type": "GetNets", "request": {}})
        report(nets is not None, "GetNets", error)
        if nets:
            print("     nets:", len(nets["response"].get("nets", [])))

        summary, error = call("kicad_pcb_summary")
        report(summary is not None and "enabled_layers" in summary, "kicad_pcb_summary", error)
        fps, error = call("kicad_pcb_footprints")
        report(fps is not None and fps.get("count") == len(fps.get("footprints", [])),
               "kicad_pcb_footprints", error)
        ok, detail = image_block_ok("kicad_pcb_screenshot")
        report(ok, "kicad_pcb_screenshot returns a PNG image block", detail)
        staged, error = call("kicad_pcb_stage", {"dry_run": True})
        report(staged is not None and staged.get("dry_run") is True, "kicad_pcb_stage dry run", error)
        drc, error = call("kicad_pcb_drc", {"schematic_parity": False, "max_examples": 2})
        report(drc is not None and "violations" in drc and "report_path" in drc, "kicad_pcb_drc", error)
        if drc:
            print("     DRC violations:", drc["violations"]["count"],
                  "unconnected:", drc["unconnected_items"]["count"])
        libs, error = call("kicad_pcb_search_footprints", {"query": "0603", "limit": 3})
        report(libs is not None and libs.get("count", 0) >= 0, "kicad_pcb_search_footprints", error)
    else:
        print("skip board steps: no PCB editor open")

    # Schematic-level steps when a schematic editor is open
    schs = (status_result or {}).get("open_documents", {}).get("schematic", [])
    if schs:
        report({"kicad_sch_place_symbol", "kicad_sch_clear"} <= set(tools),
               "tools/list has schematic placement & clear tools", str(sorted(tools)))
        syms, error = call("kicad_sch_symbols")
        report(syms is not None and "sheets" in syms, "kicad_sch_symbols", error)
        if syms:
            print("     symbols:", syms["count"], "sheets:", len(syms["sheets"]))
        ok, detail = image_block_ok("kicad_sch_screenshot")
        report(ok, "kicad_sch_screenshot returns a PNG image block", detail)
        erc, error = call("kicad_sch_erc", {"max_examples": 2})
        report(erc is not None and "violations" in erc, "kicad_sch_erc", error)
        if erc:
            print("     ERC violations:", erc["violations"]["count"])
        found, error = call("kicad_sch_search_symbols", {"query": "Device:R", "limit": 3})
        report(found is not None, "kicad_sch_search_symbols", error)
    else:
        print("skip schematic steps: no schematic editor open")

    # Protocol hygiene
    status, _, reply = rpc("tools/call", {"name": "no_such_tool", "arguments": {}})
    report(status == 200 and (reply or {}).get("error", {}).get("code") == -32602, "unknown tool -> -32602")

    status, _, _ = http("POST", MCP, "not json", {"Content-Type": "application/json"})
    report(status == 400, "POST not-json -> 400")

    status, headers, _ = http("GET", MCP)
    report(status == 405, "GET /mcp -> 405")

    status, _, _ = http("POST", MCP, json.dumps({"jsonrpc": "2.0", "id": 1, "method": "ping"}),
                        {"Content-Type": "application/json", "Origin": "http://evil.example"})
    report(status == 403, "foreign Origin -> 403")

    status, _, _ = http("DELETE", MCP)
    report(status == 200, "DELETE /mcp -> 200")

    print(f"\n{failures} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
