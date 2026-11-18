#!/usr/bin/env python3
"""Regression checks for API defects that answered OK while losing or corrupting data.

Standard library only.  This script WRITES to the open documents and SAVES them, so run it only
against a scratch copy of a project, with a board editor and a schematic editor open:

    cp -r demos/pic_programmer /tmp/scratch && cd /tmp/scratch
    KICAD_MCP_PORT=8380 pcbnew pic_programmer.kicad_pcb &
    KICAD_MCP_PORT=8381 eeschema pic_programmer.kicad_sch &
    ALLOW_WRITES=1 PCB_PORT=8380 SCH_PORT=8381 python3 qa/tests/mcp/api_fixes.py

Each check reads the result back from the saved file or the generated output, not from the
reply of the call that made the change: the bugs these guard against all replied with success.
Exit code 1 on any failure, 2 if the editors cannot be reached or writes were not allowed.
"""

import json
import os
import re
import sys
import tempfile
import urllib.request

PCB_PORT = int(os.environ.get("PCB_PORT", "8380"))
SCH_PORT = int(os.environ.get("SCH_PORT", "8381"))

failures = 0
next_id = 0


def report(ok, label, detail=""):
    global failures
    if not ok:
        failures += 1
    print(("PASS" if ok else "FAIL"), label, "" if ok else detail)


def tool(port, name, arguments=None):
    """Call an MCP tool; return (text, is_error)."""
    global next_id
    next_id += 1
    message = {"jsonrpc": "2.0", "id": next_id, "method": "tools/call",
               "params": {"name": name, "arguments": arguments or {}}}
    request = urllib.request.Request(f"http://127.0.0.1:{port}/mcp",
                                     data=json.dumps(message).encode(),
                                     headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(request, timeout=600) as response:
        result = json.load(response)["result"]
    text = "\n".join(c["text"] for c in result.get("content", []) if c["type"] == "text")
    return text, bool(result.get("isError"))


def api(port, request_type, request):
    text, error = tool(port, "kicad_api_call", {"type": request_type, "request": request})
    return (None, text) if error else (json.loads(text), None)


def open_file(port, key):
    status, _ = tool(port, "kicad_status")
    return json.loads(status)["open_documents"][key][0]


def main():
    if os.environ.get("ALLOW_WRITES") != "1":
        print("refusing to run: this script edits and saves the open documents; "
              "set ALLOW_WRITES=1 and point it at a scratch copy")
        return 2

    try:
        board_doc = open_file(PCB_PORT, "pcb")
        sch_doc = open_file(SCH_PORT, "schematic")
    except Exception as error:  # noqa: BLE001 - any failure here means no usable editors
        print(f"cannot reach a board editor on {PCB_PORT} and a schematic editor on "
              f"{SCH_PORT}: {error}")
        return 2

    project_dir = board_doc["project"]["path"]
    board_file = os.path.join(project_dir, board_doc["board_filename"])
    project_file = os.path.join(project_dir, board_doc["project"]["name"] + ".kicad_pro")
    print(f"board {board_file}")

    # --- Net classes: a read, edit, write round trip keeps the values ---------------------
    got, err = api(PCB_PORT, "GetNetClasses", {})
    classes = got["response"]["net_classes"]
    report(all(c.get("type") == "NCT_EXPLICIT" for c in classes),
           "GetNetClasses reports user classes as NCT_EXPLICIT",
           [(c["name"], c.get("type")) for c in classes])

    edited = json.loads(json.dumps(classes[0]))
    edited["name"] = "RT_CHECK"
    edited.setdefault("board", {})["clearance"] = {"value_nm": "333000"}
    _, err = api(PCB_PORT, "SetNetClasses", {"net_classes": [edited], "merge_mode": "MMM_MERGE"})
    report(err is None, "SetNetClasses accepts a class as GetNetClasses returned it", err)

    _, err = api(PCB_PORT, "SaveDocument", {})
    with open(project_file) as handle:
        project = json.load(handle)
    saved = [c for c in project["net_settings"]["classes"] if c["name"] == "RT_CHECK"]
    report(bool(saved) and abs(saved[0].get("clearance", 0) - 0.333) < 1e-9,
           "net class edited through the API is saved with its clearance", saved)

    implicit = dict(edited, name="RT_IMPLICIT", type="NCT_IMPLICIT")
    _, err = api(PCB_PORT, "SetNetClasses", {"net_classes": [implicit], "merge_mode": "MMM_MERGE"})
    report(err is not None and "NCT_IMPLICIT" in err,
           "SetNetClasses refuses an implicit class instead of answering OK", err)
    got, _ = api(PCB_PORT, "GetNetClasses", {})
    report("RT_IMPLICIT" not in [c["name"] for c in got["response"]["net_classes"]],
           "a refused SetNetClasses changes nothing")

    # --- A via with no size takes its net class's size ----------------------------------
    via = {"@type": "type.googleapis.com/kiapi.board.types.Via",
           "position": {"x_nm": "71234000", "y_nm": "151234000"}}
    created, err = api(PCB_PORT, "CreateItems", {"items": [via]})
    report(err is None, "CreateItems makes a via from a position alone", err)
    api(PCB_PORT, "SaveDocument", {})
    with open(board_file) as handle:
        text = handle.read()
    match = re.search(r"\(via\s+\(at 71\.234 151\.234\)\s+\(size ([\d.]+)\)\s+\(drill ([\d.]+)\)",
                      text)
    report(bool(match) and float(match.group(1)) > 0 and float(match.group(2)) > 0,
           "the saved via has a real size and drill", match.groups() if match else "not found")

    # An update that leaves the size out keeps the via's size, not zero.
    via_id = created["response"]["created_items"][0]["item"]["id"]
    moved = {"@type": "type.googleapis.com/kiapi.board.types.Via", "id": via_id,
             "position": {"x_nm": "72345000", "y_nm": "151234000"}}
    _, err = api(PCB_PORT, "UpdateItems", {"items": [moved]})
    api(PCB_PORT, "SaveDocument", {})
    with open(board_file) as handle:
        text = handle.read()
    after = re.search(r"\(via\s+\(at 72\.345 151\.234\)\s+\(size ([\d.]+)\)\s+\(drill ([\d.]+)\)",
                      text)
    report(bool(after) and match and after.groups() == match.groups(),
           "UpdateItems without a size keeps the via's size",
           (after.groups() if after else "not found", match.groups() if match else None))

    # A track with no width takes its net class's width.
    track = {"@type": "type.googleapis.com/kiapi.board.types.Track",
             "start": {"x_nm": "71234000", "y_nm": "155000000"},
             "end": {"x_nm": "79876000", "y_nm": "155000000"}, "layer": "BL_F_Cu"}
    _, err = api(PCB_PORT, "CreateItems", {"items": [track]})
    api(PCB_PORT, "SaveDocument", {})
    with open(board_file) as handle:
        text = handle.read()
    width = re.search(r"\(segment\s+\(start 71\.234 155\)\s+\(end 79\.876 155\)\s+"
                      r"\(width ([\d.]+)\)", text)
    report(bool(width) and float(width.group(1)) > 0,
           "the saved track has a real width", width.group(1) if width else "not found")

    # A net class with no name is refused.
    _, err = api(PCB_PORT, "SetNetClasses",
                 {"net_classes": [dict(edited, name="")], "merge_mode": "MMM_MERGE"})
    report(err is not None, "SetNetClasses refuses a class with no name", err)

    # --- ERC reports positions in millimetres -------------------------------------------
    label = {"@type": "type.googleapis.com/kiapi.schematic.types.LocalLabel",
             "position": {"x_nm": "63500000", "y_nm": "38100000"},
             "text": {"text": "RT_DANGLING",
                      "position": {"x_nm": "63500000", "y_nm": "38100000"}}}
    _, err = api(SCH_PORT, "CreateItems", {"items": [label]})
    text, error = tool(SCH_PORT, "kicad_sch_erc", {"full": True})
    erc = json.loads(text) if not error else {}
    positions = [item["pos"]
                 for sheet in erc.get("report", {}).get("sheets", [])
                 for violation in sheet.get("violations", [])
                 for item in violation.get("items", [])
                 if "RT_DANGLING" in item.get("description", "")]
    report(bool(positions) and abs(positions[0]["x"] - 63.5) < 0.01
           and abs(positions[0]["y"] - 38.1) < 0.01,
           "ERC places a label at 63.5, 38.1 mm where it is", positions)

    # --- A symbol without its definition is refused ---------------------------------------
    bare = {"@type": "type.googleapis.com/kiapi.schematic.types.SchematicSymbolInstance",
            "position": {"x_nm": "25400000", "y_nm": "25400000"}}
    created, err = api(SCH_PORT, "CreateItems", {"items": [bare]})
    codes = [i["status"]["code"] for i in (created or {}).get("response", {})
             .get("created_items", [])]
    report(codes == ["ISC_INVALID_DATA"], "a symbol with no definition is refused", codes or err)

    # --- A default BOM is a real CSV ----------------------------------------------------
    out = os.path.join(tempfile.mkdtemp(prefix="kicad-bom-"), "bom.csv")
    _, err = api(SCH_PORT, "RunSchematicJobExportBOM", {"job_settings": {"output_path": out}})
    lines = open(out).read().splitlines() if os.path.exists(out) else []
    header = [cell.strip('"') for cell in lines[0].split(",")] if lines else []
    report(len(lines) > 1 and header[:4] == ["Refs", "Value", "Footprint", "Qty"],
           "RunSchematicJobExportBOM with no options writes a delimited CSV",
           lines[:2] or err)

    # A TSV request that asks for no quoting gets no quoting.
    out = os.path.join(tempfile.mkdtemp(prefix="kicad-bom-"), "bom.tsv")
    _, err = api(SCH_PORT, "RunSchematicJobExportBOM",
                 {"job_settings": {"output_path": out},
                  "format": {"field_delimiter": "\t", "ref_delimiter": ","}})
    lines = open(out).read().splitlines() if os.path.exists(out) else []
    report(len(lines) > 1 and "\t" in lines[0] and '"' not in lines[0],
           "a BOM asked for tab-separated, unquoted cells gets them", lines[:2] or err)

    # --- The request list no longer points clients at OpenDocument --------------------------
    text, _ = tool(SCH_PORT, "kicad_api_list")
    report("AS_UNIMPLEMENTED" in json.loads(text)["note"],
           "kicad_api_list says OpenDocument is unavailable in the desktop app")

    api(SCH_PORT, "SaveDocument", {})
    print(f"\n{failures} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
