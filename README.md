# KiCad with a built-in MCP server

> **Shared as-is.** This is published so the work stays available to anyone who
> finds it useful. It is not actively maintained: issues and pull requests may go
> unanswered, and it comes with no warranty (see the license).

A fork of [KiCad](https://gitlab.com/kicad/code/kicad) that adds a
[Model Context Protocol](https://modelcontextprotocol.io) (MCP) server so AI
assistants can drive it. The server runs inside the KiCad process. An MCP client
on the same computer can read and edit the open board and schematic, take
screenshots of the canvas, and run DRC and ERC. There is no separate gateway
process.

![The PCB editor with the pic_programmer demo board open](docs/screenshots/pcb-editor.png)

## Branches

| Branch | What it holds |
| --- | --- |
| `mcp-server` | The MCP server, its tools, the Preferences panel, the tests, and four more fixes (IPC API and the ERC JSON report). **This README lives here.** |
| `master` | Upstream KiCad plus 17 fixes to KiCad's IPC API, so text angles, arcs, polylines, dimensions, footprint groups and other items survive a round trip through the API. No MCP server. `mcp-server` is built on top of it. |

## What you can do

Ask the running server with `tools/list`. The tool set changes with what is
open: board tools exist only while a board editor is open, and schematic tools
only while a schematic editor is open.

**The whole IPC API (always available)**

- `kicad_status`: KiCad version, the documents open in each editor, and which request types and tools are available right now.
- `kicad_api_list`: list the IPC API request types this instance handles, with an optional filter.
- `kicad_api_schema`: the JSON shape of any request, response or item type, derived from KiCad's own protobuf descriptors.
- `kicad_api_call`: run any IPC API request (`GetItems`, `CreateItems`, `SaveDocument`, `RunBoardJobExportGerbers`, ...) from JSON. The document header is filled in from the open documents when the request leaves it out.

**Board editor**

- `kicad_pcb_screenshot`: the canvas as a PNG, plus the visible area in mm.
- `kicad_pcb_summary`: file, outline, layers, item counts and design-rule minimums.
- `kicad_pcb_footprints`: every footprint, with reference, value, library id, position, rotation, side, lock state and bounding box.
- `kicad_pcb_place`: move, rotate, flip or lock footprints by reference designator, in mm, as one undo step.
- `kicad_pcb_stage`: lay out the footprints that are not yet placed in rows beside the board outline, for a person to drag in.
- `kicad_pcb_drc`: run DRC on the live board and update the markers. Returns a summary by violation type.
- `kicad_pcb_search_footprints`: search the project's footprint libraries.

**Schematic editor**

- `kicad_sch_screenshot`: the current sheet as a PNG.
- `kicad_sch_symbols`: every symbol across the hierarchy, with sheet, reference, value, footprint and position.
- `kicad_sch_erc`: run ERC on the live schematic and update the markers. Returns a summary.
- `kicad_sch_search_symbols`: search the project's symbol libraries.
- `kicad_sch_place_symbol`: place a real library symbol (with full graphics and pins) onto the current sheet in mm and return its pin coordinates.
- `kicad_sch_clear`: clear all items on the current schematic sheet in one undoable step.

Tool results that carry a picture come back as MCP image content, so the
client sees the image itself instead of a block of base64.

## Screenshots

All screenshots use KiCad's own `demos/pic_programmer` project.

The schematic as `kicad_sch_screenshot` returns it to the client:

![Schematic returned by kicad_sch_screenshot](docs/screenshots/sch-screenshot-tool.png)

Preferences > Plugins > MCP Server, where you turn the server on or off and set the port:

![The MCP Server section of the Plugins preferences](docs/screenshots/mcp-preferences.png)

## Build and run

Build it like upstream KiCad. The upstream instructions cover the dependencies
for each platform: [Building KiCad from source](https://dev-docs.kicad.org/en/build/).
The MCP server needs no extra CMake option or dependency. It uses the nng and
protobuf libraries that KiCad's IPC API already links.

```sh
git clone -b mcp-server <this repository> kicad
cd kicad
mkdir build && cd build
cmake -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr/local ..
make -j"$(nproc)"
sudo make install
```

Start KiCad (`kicad`, or `pcbnew` or `eeschema` on their own) as usual.

### Turning the server on

The server is **on by default** and listens on `http://127.0.0.1:8380/mcp`.

- **Preferences > Plugins > MCP Server** has the enable checkbox, the port, a status line and the
  registration command. A change takes effect when you press OK.
- The settings are stored in `kicad_common.json` as `api.enable_mcp_server` and `api.mcp_port`.
- The environment variable `KICAD_MCP_PORT` overrides the settings for one run: a port number,
  or `0` for off.
- `KICAD_MCP_TIMEOUT` (seconds, default 600) limits how long a request waits for KiCad's main
  thread. A modal dialog that stays open blocks requests until it closes.

The server does not need the IPC API socket ("Enable KiCad API") to be on.

One process serves one port. The project manager and the editors it opens are one
process, so one server covers all of them. A second KiCad process that finds the
port taken runs without MCP, and Preferences > Plugins shows why.

Check that it is up:

```sh
curl http://127.0.0.1:8380/health
```

## Connecting a client

Any MCP client that speaks streamable HTTP can connect. A generic configuration:

```json
{
  "mcpServers": {
    "kicad": {
      "type": "http",
      "url": "http://127.0.0.1:8380/mcp"
    }
  }
}
```

With Claude Code:

```sh
claude mcp add --transport http --scope user kicad http://127.0.0.1:8380/mcp
```

Plain JSON-RPC over HTTP works too:

```sh
curl -s http://127.0.0.1:8380/mcp \
  -H 'Content-Type: application/json' \
  -d '{"jsonrpc":"2.0","id":1,"method":"tools/list"}'

curl -s http://127.0.0.1:8380/mcp \
  -H 'Content-Type: application/json' \
  -d '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"kicad_pcb_summary","arguments":{}}}'
```

Protocol details: streamable HTTP with JSON responses (no SSE stream).
Revisions `2024-11-05`, `2025-03-26` and `2025-06-18` are accepted. A tool that
fails returns `isError: true`. More in
[Documentation/development/mcp-server.md](Documentation/development/mcp-server.md).

## Security

The server binds to `127.0.0.1` only and is never reachable from the network.
A request with an `Origin` header that names any other host is refused with
403, so a web page cannot use DNS rebinding to reach it. **There is no
authentication.** Any program running on this computer can drive KiCad through
it, the same way a person could through the GUI. It is meant for local use.
Turn it off in Preferences when you do not want it.

## Tests

- `qa/tests/common/test_mcp_protocol.cpp`: protocol unit tests (built with `KICAD_BUILD_QA_TESTS`).
- `qa/tests/mcp/e2e.py`: drives a running KiCad over the real protocol. Uses only the Python standard library.
- `qa/tests/mcp/api_fixes.py`: regression checks for the fixes on this branch. It writes to and saves the open documents, so it refuses to run without `ALLOW_WRITES=1`; use a scratch copy of a project (its header gives the commands).

## Authors

The AI-control work in this fork is by James Belcher ([fixstuff](https://github.com/fixstuff)), with Claude (Anthropic).

## License

The same license as upstream KiCad: GPL-3.0-or-later, with some third-party
parts under other compatible licenses. See [LICENSE](LICENSE) and
[LICENSE.README](LICENSE.README).

Not affiliated with or endorsed by the KiCad project.

The upstream KiCad README is kept unchanged in
[README.upstream.md](README.upstream.md).
