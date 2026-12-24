# The MCP server built into KiCad

This fork serves the [Model Context Protocol](https://modelcontextprotocol.io) from inside the
running application, so an AI assistant on the same computer (Claude Code, or anything that
speaks MCP over HTTP) can act on the open editors: read and write board items, run DRC and
exports, and so on, through the same handlers KiCad's IPC API uses.

There is no second process to start, no socket path to find, and no generated bindings to keep
in step with the `.proto` files: the server reads the protobuf descriptors linked into KiCad
itself.

## Turning it on

The server is on by default in this fork, listening at `http://127.0.0.1:8380/mcp`.

- **Preferences > Plugins > MCP Server** has the enable checkbox, the port, a live status line
  and the registration command.  Applying a change restarts the server at once.
- The environment variable `KICAD_MCP_PORT` overrides the settings for one run: a port number,
  or `0` to keep the server off.  `KICAD_MCP_TIMEOUT` (seconds, default 600) bounds how long a
  request waits for the main thread.
- The settings live in `kicad_common.json` as `api.enable_mcp_server` and `api.mcp_port`.

It does not depend on the IPC API socket being enabled; both talk to the same handlers.

The server binds loopback only.  A request with a non-local `Origin` header is refused with 403
even so, because a browser page on this machine could otherwise reach a loopback port.

To connect Claude Code, run once:

    claude mcp add --transport http --scope user kicad http://127.0.0.1:8380/mcp

The Preferences panel prints this line with whatever port is configured.

One KiCad process serves one port.  The project manager and the editors it opens are one
process, so one server covers all of them; a second standalone instance (say `pcbnew` launched
on its own) fails to bind and says so in the log, and keeps working without MCP.

## Tools

Four built-in tools expose the whole IPC API, with no per-request code:

| Tool | What it does |
| --- | --- |
| `kicad_status` | Version, the documents open in each editor, the request types handled right now, the tool list. |
| `kicad_api_list` | The request types this instance handles at the moment, with an optional substring filter.  PCB commands appear only while a board editor is open, schematic commands only while a schematic editor is open. |
| `kicad_api_schema` | A JSON Schema for one message type, derived from its descriptor: an API request and its response, or any item type such as `kiapi.board.types.Track`. |
| `kicad_api_call` | Build a request of the given type from JSON, dispatch it to the handlers, return the response as JSON. |

Type names may be abbreviated to their last segment when that is unambiguous (`GetItems`,
`CreateItems`, `RunBoardJobExportGerbers`).  JSON field names are the `.proto` names.  A
request's document header (`ItemHeader.document` or a bare `document` field) is filled in from
the open documents when the caller leaves it out, so `GetItems { types: [KOT_PCB_FOOTPRINT] }`
just works against the open board.

Editors add higher-level tools with `KICAD_MCP_SERVER::RegisterTool()` (through
`Pgm().GetApiServer().Mcp()`), the way they register `API_HANDLER`s, and deregister them before
the state a tool acts on goes away.  The ones that exist today, all in millimetres and by
reference designator so a model never has to think in nanometres or UUIDs:

| Tool | Lives while | What it does |
| --- | --- | --- |
| `kicad_pcb_screenshot` | a board editor is open | The canvas as a PNG image block, plus the visible area in mm. |
| `kicad_pcb_summary` | " | File, outline bounds, layers, item counts, design-rule minimums. |
| `kicad_pcb_footprints` | " | Every footprint: reference, value, library id, position, rotation, side, lock, bbox, inside-outline flag. |
| `kicad_pcb_place` | " | Move / rotate / flip / lock footprints by reference in one undoable commit. |
| `kicad_pcb_stage` | " | Lay the not-yet-placed footprints out in rows beside the outline for a person to drag in. |
| `kicad_pcb_drc` | " | Run DRC on the live board (zone refill and schematic parity by default), update the markers, summarize by type with positioned examples; the JSON report goes to `report_path`. |
| `kicad_pcb_search_footprints` | " | Substring search over the project's footprint libraries, or the library list. |
| `kicad_sch_screenshot` | a schematic editor is open | The current sheet's canvas as an image block. |
| `kicad_sch_symbols` | " | Every symbol across the hierarchy: sheet, reference, value, footprint, lib id, unit, position. |
| `kicad_sch_erc` | " | Run ERC on the live schematic, update the markers, summarize. |
| `kicad_sch_search_symbols` | " | Substring search over the project's symbol libraries, or the library list. |
| `kicad_sch_place_symbol` | " | Place a real library symbol (graphics + pins) at `(x_mm, y_mm)` in one undoable commit and return its exact pin coordinates. |
| `kicad_sch_clear` | " | Clear all items on the current schematic sheet in one undoable commit. |

Everything else the IPC API offers (nets, netclasses, design rules, layers, origin, tracks,
vias, outline shapes, exports, netlist import, creating and editing items in both editors) is
reachable through `kicad_api_call`.  There is no built-in autorouter: this fork serves an "AI
builds, a person places and routes" workflow.  To route a saved board file automatically, use the
separate [kicadAI-router](https://github.com/fixstuff/kicadAI-router).

The implementation lives in `pcbnew/api/mcp_tools_pcb.cpp` and `eeschema/api/mcp_tools_sch.cpp`,
with shared helpers (PNG encoding, canvas capture, report summarizing) in
`common/api/mcp_tools_common.cpp`.

## Protocol

Streamable HTTP, JSON responses, no streaming:

- `POST /mcp` carries JSON-RPC 2.0, single or batch.  `initialize`, `ping`, `tools/list`,
  `tools/call`, and the empty `resources/list`, `resources/templates/list`, `prompts/list`.
  Notifications (any `notifications/*`, and any id-less request) get `202` with no body.
- `DELETE /mcp` answers `200`: there are no sessions to end.
- `GET /mcp` (an SSE request) answers `405` with `Allow: POST, DELETE`.
- `GET /` and `GET /health` return a short text banner with the tool count.

Protocol versions offered: `2024-11-05`, `2025-03-26`, `2025-06-18`; an unknown or absent
client version is answered with the newest.

A tool that fails returns a normal result with `isError: true` and the reason as its text
content.  Only an unknown tool name is a JSON-RPC error (`-32602`).  When a tool result carries
`png_base64` (and optionally `mime`), it is lifted out into an image content block ahead of the
text block, so the client sees a picture rather than a wall of base64.

## How it runs

`KICAD_MCP_SERVER` (`common/api/mcp_server.cpp`) owns an nng HTTP server.  A request arrives on
an nng thread, is queued to the wxWidgets event loop as `MCP_REQUEST_EVENT` (the same path
`KICAD_API_SERVER` takes for socket requests), runs on the main thread with the editors' state,
and the nng thread waits for the answer.  A modal dialog therefore blocks the channel until it
closes; after `KICAD_MCP_TIMEOUT` seconds the waiting request is answered with `504`.

`MCP_PROTOCOL` (`common/api/mcp_protocol.cpp`) is the transport-free protocol layer: routing over
an already-parsed request, JSON-RPC dispatch, the tool-call envelope.  It takes a tool lister
and an executor and nothing else, which is what makes it testable without a socket or a running
KiCad.  `MCP_PROTO_JSON` (`common/api/mcp_proto_json.cpp`) is the protobuf bridge: descriptor
lookup, name resolution, JSON to message and back, and the schema walker.

`KICAD_API_SERVER::Dispatch()` is the shared main-thread entry: it runs a request through the
registered handlers and returns the response; the socket path wraps it with the token check
and wire logging, the MCP path calls it directly.

## Tests

- `qa/tests/common/test_mcp_protocol.cpp` drives `MCP_PROTOCOL` with a stub tool table and
  executor: version negotiation, notifications, tools/list, the call envelope, failures as
  `isError`, unknown tools, image lifting, batches, the error codes, HTTP routing, the Origin
  check.  Built with the `qa_common` target when `KICAD_BUILD_QA_TESTS` is on.
- `qa/tests/mcp/e2e.py` (standard library only) checks a live instance: health, handshake,
  the built-in tools, a real `GetVersion` and `Ping` through `kicad_api_call`, header fill-in
  on `GetItems` when a board is open, and the protocol hygiene cases.
