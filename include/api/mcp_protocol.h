/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef KICAD_MCP_PROTOCOL_H
#define KICAD_MCP_PROTOCOL_H

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <kicommon.h>

/**
 * One HTTP request as the transport hands it to the protocol: the method, the path with any
 * query string already removed, the headers with their names lower-cased, and the body.
 *
 * The transport (KICAD_MCP_SERVER) owns the sockets and the HTTP framing; this struct is the
 * whole of what the protocol needs to know about a request, which is what keeps the protocol
 * testable without a socket.
 */
struct KICOMMON_API MCP_HTTP_REQUEST
{
    std::string                        method;
    std::string                        path;
    std::map<std::string, std::string> headers;
    std::string                        body;

    /// Convenience: header lookup by lower-cased name; empty when absent.
    std::string Header( const std::string& aName ) const;
};


struct KICOMMON_API MCP_HTTP_RESPONSE
{
    int                                              status = 200;
    std::string                                      contentType;
    std::string                                      body;
    std::vector<std::pair<std::string, std::string>> extraHeaders;
};


/**
 * Executes one tool call.  Returns true and fills aResult (a JSON object) on success; returns
 * false and fills aError with a human-readable reason on failure.  A failed call is reported to
 * the client as a tool result with isError set, never as a protocol error: a failed command is
 * the client's problem to reason about, not a broken connection.
 *
 * If aResult carries a "png_base64" string (and optionally "mime"), the protocol lifts it out
 * into an image content block so the client sees a picture rather than a wall of base64.
 */
using MCP_TOOL_EXECUTOR = std::function<bool( const std::string& aTool, const nlohmann::json& aArguments,
                                              nlohmann::json& aResult, std::string& aError )>;

/// Produces the current tools/list array (each entry: name, description, inputSchema).
using MCP_TOOL_LISTER = std::function<nlohmann::json()>;


/**
 * The Model Context Protocol server logic, free of any transport or application dependency:
 * HTTP routing over an already-parsed request, JSON-RPC 2.0 dispatch (single and batch), and
 * the tools/call envelope.  Everything application-specific arrives through the two callbacks.
 *
 * What it answers:
 *   - POST /mcp        JSON-RPC (initialize, ping, tools/list, tools/call, the empty
 *                      resources/prompts lists; notifications get 202 with no body)
 *   - DELETE /mcp      200, nothing to end: there are no sessions
 *   - anything else on /mcp   405 (this server does not stream; there is no SSE)
 *   - / and /health    a short text banner with the tool count
 *
 * A non-loopback Origin header is refused with 403 even though the transport binds loopback:
 * a browser page on this machine can still reach a loopback port (DNS rebinding), a native
 * client never sends Origin.
 */
class KICOMMON_API MCP_PROTOCOL
{
public:
    MCP_PROTOCOL( const std::string& aServerName, const std::string& aServerVersion,
                  const std::string& aInstructions, MCP_TOOL_LISTER aLister,
                  MCP_TOOL_EXECUTOR aExecutor );

    /// Full HTTP handling: routing, origin check, JSON-RPC over POST /mcp.
    MCP_HTTP_RESPONSE Handle( const MCP_HTTP_REQUEST& aRequest ) const;

    /**
     * JSON-RPC dispatch for one message (object) or a batch (array).  aHasResponse is false
     * when nothing should be sent back (notifications only).
     */
    nlohmann::json HandleJsonRpc( const nlohmann::json& aMessage, bool& aHasResponse ) const;

    /// Executes a tool and wraps the outcome in an MCP tool result (content + isError).
    nlohmann::json CallTool( const std::string& aName, const nlohmann::json& aArguments,
                             bool& aUnknownTool ) const;

    static const std::vector<std::string>& SupportedVersions();

    static std::string StatusText( int aStatus );

    static constexpr int PARSE_ERROR_CODE = -32700;
    static constexpr int INVALID_REQUEST_CODE = -32600;
    static constexpr int METHOD_NOT_FOUND_CODE = -32601;
    static constexpr int INVALID_PARAMS_CODE = -32602;

    const std::string& ServerName() const { return m_name; }
    const std::string& ServerVersion() const { return m_version; }

private:
    nlohmann::json dispatch( const nlohmann::json& aMessage, bool& aHasResponse ) const;

    static nlohmann::json rpcResult( const nlohmann::json& aId, const nlohmann::json& aResult );
    static nlohmann::json rpcError( const nlohmann::json& aId, int aCode, const std::string& aMessage );
    static nlohmann::json textContent( const std::string& aText );

    static MCP_HTTP_RESPONSE textResponse( int aStatus, const std::string& aBody );
    static MCP_HTTP_RESPONSE jsonResponse( int aStatus, const nlohmann::json& aBody );

    std::string       m_name;
    std::string       m_version;
    std::string       m_instructions;
    MCP_TOOL_LISTER   m_lister;
    MCP_TOOL_EXECUTOR m_executor;
};

#endif // KICAD_MCP_PROTOCOL_H
