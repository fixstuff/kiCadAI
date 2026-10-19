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

#include <api/mcp_protocol.h>

#include <algorithm>
#include <cctype>

using nlohmann::json;


std::string MCP_HTTP_REQUEST::Header( const std::string& aName ) const
{
    std::string key = aName;
    std::transform( key.begin(), key.end(), key.begin(),
                    []( unsigned char c ) { return std::tolower( c ); } );

    auto it = headers.find( key );
    return it == headers.end() ? std::string() : it->second;
}


const std::vector<std::string>& MCP_PROTOCOL::SupportedVersions()
{
    // Newest last; an unknown or absent client version is answered with the newest.
    static const std::vector<std::string> versions = { "2024-11-05", "2025-03-26", "2025-06-18" };
    return versions;
}


std::string MCP_PROTOCOL::StatusText( int aStatus )
{
    switch( aStatus )
    {
    case 200: return "OK";
    case 202: return "Accepted";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    default:  return "Unknown";
    }
}


MCP_PROTOCOL::MCP_PROTOCOL( const std::string& aServerName, const std::string& aServerVersion,
                            const std::string& aInstructions, MCP_TOOL_LISTER aLister,
                            MCP_TOOL_EXECUTOR aExecutor ) :
        m_name( aServerName ),
        m_version( aServerVersion ),
        m_instructions( aInstructions ),
        m_lister( std::move( aLister ) ),
        m_executor( std::move( aExecutor ) )
{
}


MCP_HTTP_RESPONSE MCP_PROTOCOL::textResponse( int aStatus, const std::string& aBody )
{
    MCP_HTTP_RESPONSE response;
    response.status = aStatus;
    response.contentType = "text/plain; charset=utf-8";
    response.body = aBody;
    return response;
}


MCP_HTTP_RESPONSE MCP_PROTOCOL::jsonResponse( int aStatus, const json& aBody )
{
    MCP_HTTP_RESPONSE response;
    response.status = aStatus;
    response.contentType = "application/json";
    response.body = aBody.dump();
    return response;
}


static bool originIsLocal( const std::string& aOrigin )
{
    // Origin is scheme://host[:port]; only the host matters.
    std::string host = aOrigin;
    size_t      schemeEnd = host.find( "://" );

    if( schemeEnd != std::string::npos )
        host = host.substr( schemeEnd + 3 );

    // IPv6 literal in brackets
    if( !host.empty() && host.front() == '[' )
    {
        size_t close = host.find( ']' );
        host = close == std::string::npos ? host : host.substr( 1, close - 1 );
    }
    else
    {
        size_t colon = host.find( ':' );

        if( colon != std::string::npos )
            host = host.substr( 0, colon );
    }

    size_t slash = host.find( '/' );

    if( slash != std::string::npos )
        host = host.substr( 0, slash );

    std::transform( host.begin(), host.end(), host.begin(),
                    []( unsigned char c ) { return std::tolower( c ); } );

    return host == "localhost" || host == "127.0.0.1" || host == "::1";
}


MCP_HTTP_RESPONSE MCP_PROTOCOL::Handle( const MCP_HTTP_REQUEST& aRequest ) const
{
    // The transport binds loopback, but a browser page on this machine can still reach a
    // loopback port.  A browser always sends Origin; a native MCP client never does.
    std::string origin = aRequest.Header( "origin" );

    if( !origin.empty() && !originIsLocal( origin ) )
        return textResponse( 403, "origin not allowed\n" );

    if( aRequest.path == "/mcp" )
    {
        if( aRequest.method == "POST" )
        {
            json message = json::parse( aRequest.body, nullptr, false );

            if( message.is_discarded() || !( message.is_object() || message.is_array() ) )
            {
                return jsonResponse( 400, rpcError( json(), PARSE_ERROR_CODE,
                                                    "parse error: body is not a JSON object or array" ) );
            }

            bool hasResponse = false;
            json response = HandleJsonRpc( message, hasResponse );

            if( !hasResponse )
            {
                MCP_HTTP_RESPONSE accepted;
                accepted.status = 202;
                return accepted;
            }

            return jsonResponse( 200, response );
        }

        if( aRequest.method == "DELETE" )
        {
            // Session termination.  There are no sessions, so there is nothing to end, and
            // saying so is friendlier than 405.
            MCP_HTTP_RESPONSE ok;
            ok.status = 200;
            return ok;
        }

        MCP_HTTP_RESPONSE notAllowed =
                textResponse( 405, "this server answers POST only; it does not stream\n" );
        notAllowed.extraHeaders.emplace_back( "Allow", "POST, DELETE" );
        return notAllowed;
    }

    if( aRequest.path == "/" || aRequest.path == "/health" )
    {
        json   tools = m_lister ? m_lister() : json::array();
        size_t count = tools.is_array() ? tools.size() : 0;

        return textResponse( 200, m_name + " " + m_version
                                          + " \xE2\x80\x94 Model Context Protocol server\n"
                                            "endpoint: POST /mcp (streamable HTTP, JSON responses)\n"
                                            "tools: "
                                          + std::to_string( count ) + "\n" );
    }

    return textResponse( 404, "not found\n" );
}


json MCP_PROTOCOL::HandleJsonRpc( const json& aMessage, bool& aHasResponse ) const
{
    aHasResponse = false;

    if( aMessage.is_array() )
    {
        if( aMessage.empty() )
        {
            aHasResponse = true;
            return rpcError( json(), INVALID_REQUEST_CODE, "empty batch" );
        }

        json responses = json::array();

        for( const json& element : aMessage )
        {
            if( !element.is_object() )
            {
                responses.push_back( rpcError( json(), INVALID_REQUEST_CODE,
                                               "a request must be an object" ) );
                continue;
            }

            bool has = false;
            json response = dispatch( element, has );

            if( has )
                responses.push_back( response );
        }

        aHasResponse = !responses.empty();
        return responses;
    }

    if( !aMessage.is_object() )
    {
        aHasResponse = true;
        return rpcError( json(), INVALID_REQUEST_CODE, "a request must be an object" );
    }

    return dispatch( aMessage, aHasResponse );
}


json MCP_PROTOCOL::dispatch( const json& aMessage, bool& aHasResponse ) const
{
    aHasResponse = false;

    json id = aMessage.contains( "id" ) ? aMessage["id"] : json();
    bool isNotification = id.is_null();

    if( !aMessage.contains( "method" ) )
    {
        // A response to something this server never sent: swallow it.
        if( aMessage.contains( "result" ) || aMessage.contains( "error" ) )
            return json();

        aHasResponse = !isNotification;
        return rpcError( id, INVALID_REQUEST_CODE, "missing method" );
    }

    if( !aMessage.contains( "jsonrpc" ) || aMessage["jsonrpc"] != "2.0" )
    {
        aHasResponse = !isNotification;
        return rpcError( id, INVALID_REQUEST_CODE, "jsonrpc must be \"2.0\"" );
    }

    if( !aMessage["method"].is_string() )
    {
        aHasResponse = !isNotification;
        return rpcError( id, INVALID_REQUEST_CODE, "method must be a string" );
    }

    std::string method = aMessage["method"].get<std::string>();

    // notifications/initialized, notifications/cancelled, ...: never answered.
    if( method.rfind( "notifications/", 0 ) == 0 )
        return json();

    if( isNotification )
        return json();

    json params = aMessage.contains( "params" ) && aMessage["params"].is_object()
                          ? aMessage["params"]
                          : json::object();

    aHasResponse = true;

    if( method == "initialize" )
    {
        const std::vector<std::string>& versions = SupportedVersions();
        std::string                     requested;

        if( params.contains( "protocolVersion" ) && params["protocolVersion"].is_string() )
            requested = params["protocolVersion"].get<std::string>();

        std::string negotiated = versions.back();

        if( std::find( versions.begin(), versions.end(), requested ) != versions.end() )
            negotiated = requested;

        json result = {
            { "protocolVersion", negotiated },
            { "capabilities", { { "tools", { { "listChanged", false } } } } },
            { "serverInfo", { { "name", m_name }, { "version", m_version } } },
        };

        if( !m_instructions.empty() )
            result["instructions"] = m_instructions;

        return rpcResult( id, result );
    }

    if( method == "ping" )
        return rpcResult( id, json::object() );

    if( method == "tools/list" )
    {
        json tools = m_lister ? m_lister() : json::array();
        return rpcResult( id, { { "tools", tools.is_array() ? tools : json::array() } } );
    }

    if( method == "tools/call" )
    {
        if( !params.contains( "name" ) || !params["name"].is_string() )
            return rpcError( id, INVALID_PARAMS_CODE, "tools/call needs a tool name" );

        std::string name = params["name"].get<std::string>();
        json        arguments = params.contains( "arguments" ) && params["arguments"].is_object()
                                        ? params["arguments"]
                                        : json::object();

        bool unknown = false;
        json result = CallTool( name, arguments, unknown );

        if( unknown )
            return rpcError( id, INVALID_PARAMS_CODE, "unknown tool: " + name );

        return rpcResult( id, result );
    }

    // Not offered, but a client that asks anyway deserves an empty list rather than an error
    // it has to special-case.
    if( method == "resources/list" )
        return rpcResult( id, { { "resources", json::array() } } );

    if( method == "resources/templates/list" )
        return rpcResult( id, { { "resourceTemplates", json::array() } } );

    if( method == "prompts/list" )
        return rpcResult( id, { { "prompts", json::array() } } );

    return rpcError( id, METHOD_NOT_FOUND_CODE, "method not found: " + method );
}


json MCP_PROTOCOL::CallTool( const std::string& aName, const json& aArguments,
                             bool& aUnknownTool ) const
{
    aUnknownTool = true;

    json tools = m_lister ? m_lister() : json::array();

    if( tools.is_array() )
    {
        for( const json& tool : tools )
        {
            if( tool.is_object() && tool.value( "name", std::string() ) == aName )
            {
                aUnknownTool = false;
                break;
            }
        }
    }

    if( aUnknownTool )
        return json();

    json        result = json::object();
    std::string error;
    json        content = json::array();
    json        reply = json::object();

    bool ok = m_executor && m_executor( aName, aArguments, result, error );

    if( !ok )
    {
        content.push_back( textContent( error.empty() ? "the command failed" : error ) );
        reply["content"] = content;
        reply["isError"] = true;
        return reply;
    }

    if( !result.is_object() )
        result = json{ { "value", result } };

    // Lift an image out of the result so the client sees a picture, and so the base64 does
    // not also appear inside the text block.
    if( result.contains( "png_base64" ) && result["png_base64"].is_string() )
    {
        json image = { { "type", "image" }, { "data", result["png_base64"] } };
        result.erase( "png_base64" );

        if( result.contains( "mime" ) && result["mime"].is_string() )
        {
            image["mimeType"] = result["mime"];
            result.erase( "mime" );
        }
        else
        {
            image["mimeType"] = "image/png";
        }

        content.push_back( image );
    }

    content.push_back( textContent( result.dump() ) );
    reply["content"] = content;
    reply["isError"] = false;
    return reply;
}


json MCP_PROTOCOL::rpcResult( const json& aId, const json& aResult )
{
    return json{ { "jsonrpc", "2.0" }, { "id", aId }, { "result", aResult } };
}


json MCP_PROTOCOL::rpcError( const json& aId, int aCode, const std::string& aMessage )
{
    return json{ { "jsonrpc", "2.0" },
                 { "id", aId },
                 { "error", { { "code", aCode }, { "message", aMessage } } } };
}


json MCP_PROTOCOL::textContent( const std::string& aText )
{
    return json{ { "type", "text" }, { "text", aText } };
}
