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

/**
 * The MCP protocol layer, driven without a socket and without KiCad: a stub tool table and a
 * stub executor stand in for the application, so what is tested is routing, JSON-RPC and the
 * tool-call envelope, which is the whole of what MCP_PROTOCOL owns.
 */

#include <boost/test/unit_test.hpp>

#include <api/mcp_protocol.h>

using nlohmann::json;


namespace
{

json stubTools()
{
    return json::array( {
            { { "name", "echo" },
              { "description", "returns its arguments" },
              { "inputSchema", { { "type", "object" } } } },
            { { "name", "picture" },
              { "description", "returns an image" },
              { "inputSchema", { { "type", "object" } } } },
            { { "name", "failing" },
              { "description", "always fails" },
              { "inputSchema", { { "type", "object" } } } },
    } );
}


bool stubExecutor( const std::string& aTool, const json& aArguments, json& aResult, std::string& aError )
{
    if( aTool == "echo" )
    {
        aResult = { { "tool", aTool }, { "arguments", aArguments } };
        return true;
    }

    if( aTool == "picture" )
    {
        aResult = { { "png_base64", "iVBORw0KGgo=" }, { "width", 4 } };
        return true;
    }

    if( aTool == "failing" )
    {
        aError = "no board editor is open";
        return false;
    }

    aError = "should not be reached: " + aTool;
    return false;
}


MCP_PROTOCOL makeProtocol()
{
    return MCP_PROTOCOL( "kicad-test", "1.2.3", "do the thing carefully", &stubTools, &stubExecutor );
}


MCP_HTTP_REQUEST post( const json& aBody, const std::string& aOrigin = "" )
{
    MCP_HTTP_REQUEST request;
    request.method = "POST";
    request.path = "/mcp";
    request.headers["content-type"] = "application/json";
    request.body = aBody.dump();

    if( !aOrigin.empty() )
        request.headers["origin"] = aOrigin;

    return request;
}


json rpc( const std::string& aMethod, const json& aParams = json::object(), const json& aId = 1 )
{
    json message = { { "jsonrpc", "2.0" }, { "method", aMethod }, { "params", aParams } };

    if( !aId.is_null() )
        message["id"] = aId;

    return message;
}

} // namespace


BOOST_AUTO_TEST_SUITE( McpProtocol )


BOOST_AUTO_TEST_CASE( InitializeNegotiatesVersion )
{
    MCP_PROTOCOL protocol = makeProtocol();
    bool         has = false;

    json reply = protocol.HandleJsonRpc( rpc( "initialize", { { "protocolVersion", "2025-03-26" } } ), has );
    BOOST_CHECK( has );
    BOOST_CHECK_EQUAL( reply["result"]["protocolVersion"], "2025-03-26" );
    BOOST_CHECK_EQUAL( reply["result"]["serverInfo"]["name"], "kicad-test" );
    BOOST_CHECK_EQUAL( reply["result"]["serverInfo"]["version"], "1.2.3" );
    BOOST_CHECK_EQUAL( reply["result"]["instructions"], "do the thing carefully" );
    BOOST_CHECK_EQUAL( reply["result"]["capabilities"]["tools"]["listChanged"], false );

    reply = protocol.HandleJsonRpc( rpc( "initialize", { { "protocolVersion", "1999-01-01" } } ), has );
    BOOST_CHECK_EQUAL( reply["result"]["protocolVersion"], MCP_PROTOCOL::SupportedVersions().back() );
}


BOOST_AUTO_TEST_CASE( NotificationsGetNoResponse )
{
    MCP_PROTOCOL protocol = makeProtocol();
    bool         has = true;

    json reply = protocol.HandleJsonRpc( rpc( "notifications/initialized", json::object(), json() ), has );
    BOOST_CHECK( !has );

    // A notification with an id is still a notification by its name
    reply = protocol.HandleJsonRpc( rpc( "notifications/cancelled", json::object(), 7 ), has );
    BOOST_CHECK( !has );

    // Any id-less request is a notification
    reply = protocol.HandleJsonRpc( rpc( "tools/list", json::object(), json() ), has );
    BOOST_CHECK( !has );

    MCP_HTTP_RESPONSE http = protocol.Handle( post( rpc( "notifications/initialized", json::object(), json() ) ) );
    BOOST_CHECK_EQUAL( http.status, 202 );
    BOOST_CHECK( http.body.empty() );
}


BOOST_AUTO_TEST_CASE( ToolsListReturnsTheTable )
{
    MCP_PROTOCOL protocol = makeProtocol();
    bool         has = false;

    json reply = protocol.HandleJsonRpc( rpc( "tools/list" ), has );
    BOOST_CHECK( has );
    BOOST_CHECK_EQUAL( reply["id"], 1 );
    BOOST_CHECK_EQUAL( reply["result"]["tools"].size(), 3 );
    BOOST_CHECK_EQUAL( reply["result"]["tools"][0]["name"], "echo" );
}


BOOST_AUTO_TEST_CASE( ToolsCallWrapsTheResult )
{
    MCP_PROTOCOL protocol = makeProtocol();
    bool         has = false;

    json reply = protocol.HandleJsonRpc(
            rpc( "tools/call", { { "name", "echo" }, { "arguments", { { "x", 5 } } } }, "abc" ), has );

    BOOST_CHECK( has );
    BOOST_CHECK_EQUAL( reply["id"], "abc" );
    BOOST_CHECK_EQUAL( reply["result"]["isError"], false );
    BOOST_REQUIRE_EQUAL( reply["result"]["content"].size(), 1 );
    BOOST_CHECK_EQUAL( reply["result"]["content"][0]["type"], "text" );

    json inner = json::parse( reply["result"]["content"][0]["text"].get<std::string>() );
    BOOST_CHECK_EQUAL( inner["tool"], "echo" );
    BOOST_CHECK_EQUAL( inner["arguments"]["x"], 5 );
}


BOOST_AUTO_TEST_CASE( FailedToolIsAnErrorResultNotAProtocolError )
{
    MCP_PROTOCOL protocol = makeProtocol();
    bool         has = false;

    json reply = protocol.HandleJsonRpc( rpc( "tools/call", { { "name", "failing" } } ), has );

    BOOST_CHECK( reply.contains( "result" ) );
    BOOST_CHECK( !reply.contains( "error" ) );
    BOOST_CHECK_EQUAL( reply["result"]["isError"], true );
    BOOST_CHECK_EQUAL( reply["result"]["content"][0]["text"], "no board editor is open" );
}


BOOST_AUTO_TEST_CASE( UnknownToolIsInvalidParams )
{
    MCP_PROTOCOL protocol = makeProtocol();
    bool         has = false;

    json reply = protocol.HandleJsonRpc( rpc( "tools/call", { { "name", "no_such_tool" } } ), has );

    BOOST_CHECK( reply.contains( "error" ) );
    BOOST_CHECK_EQUAL( reply["error"]["code"], MCP_PROTOCOL::INVALID_PARAMS_CODE );
}


BOOST_AUTO_TEST_CASE( ImageIsLiftedOutOfTheText )
{
    MCP_PROTOCOL protocol = makeProtocol();
    bool         has = false;

    json reply = protocol.HandleJsonRpc( rpc( "tools/call", { { "name", "picture" } } ), has );
    json content = reply["result"]["content"];

    BOOST_REQUIRE_EQUAL( content.size(), 2 );
    BOOST_CHECK_EQUAL( content[0]["type"], "image" );
    BOOST_CHECK_EQUAL( content[0]["mimeType"], "image/png" );
    BOOST_CHECK_EQUAL( content[0]["data"], "iVBORw0KGgo=" );
    BOOST_CHECK_EQUAL( content[1]["type"], "text" );

    std::string text = content[1]["text"].get<std::string>();
    BOOST_CHECK( text.find( "png_base64" ) == std::string::npos );
    BOOST_CHECK( text.find( "\"width\":4" ) != std::string::npos );
}


BOOST_AUTO_TEST_CASE( BatchDropsNotificationsAndKeepsIds )
{
    MCP_PROTOCOL protocol = makeProtocol();
    bool         has = false;

    json batch = json::array( { rpc( "ping", json::object(), 10 ),
                                rpc( "notifications/initialized", json::object(), json() ),
                                rpc( "tools/list", json::object(), 11 ) } );

    json reply = protocol.HandleJsonRpc( batch, has );
    BOOST_CHECK( has );
    BOOST_REQUIRE( reply.is_array() );
    BOOST_REQUIRE_EQUAL( reply.size(), 2 );
    BOOST_CHECK_EQUAL( reply[0]["id"], 10 );
    BOOST_CHECK_EQUAL( reply[1]["id"], 11 );

    reply = protocol.HandleJsonRpc( json::array(), has );
    BOOST_CHECK_EQUAL( reply["error"]["code"], MCP_PROTOCOL::INVALID_REQUEST_CODE );
}


BOOST_AUTO_TEST_CASE( BadRequestsGetTheRightCodes )
{
    MCP_PROTOCOL protocol = makeProtocol();
    bool         has = false;

    json reply = protocol.HandleJsonRpc( rpc( "no/such/method" ), has );
    BOOST_CHECK_EQUAL( reply["error"]["code"], MCP_PROTOCOL::METHOD_NOT_FOUND_CODE );

    json noMethod = { { "jsonrpc", "2.0" }, { "id", 3 } };
    reply = protocol.HandleJsonRpc( noMethod, has );
    BOOST_CHECK_EQUAL( reply["error"]["code"], MCP_PROTOCOL::INVALID_REQUEST_CODE );

    json wrongVersion = { { "jsonrpc", "1.0" }, { "id", 4 }, { "method", "ping" } };
    reply = protocol.HandleJsonRpc( wrongVersion, has );
    BOOST_CHECK_EQUAL( reply["error"]["code"], MCP_PROTOCOL::INVALID_REQUEST_CODE );

    // A stray response is swallowed, not answered
    json strayResponse = { { "jsonrpc", "2.0" }, { "id", 5 }, { "result", json::object() } };
    reply = protocol.HandleJsonRpc( strayResponse, has );
    BOOST_CHECK( !has );

    reply = protocol.HandleJsonRpc( rpc( "prompts/list" ), has );
    BOOST_CHECK( reply["result"]["prompts"].is_array() );
    BOOST_CHECK( reply["result"]["prompts"].empty() );
}


BOOST_AUTO_TEST_CASE( HttpRouting )
{
    MCP_PROTOCOL protocol = makeProtocol();

    MCP_HTTP_REQUEST health;
    health.method = "GET";
    health.path = "/health";
    MCP_HTTP_RESPONSE response = protocol.Handle( health );
    BOOST_CHECK_EQUAL( response.status, 200 );
    BOOST_CHECK( response.body.find( "tools: 3" ) != std::string::npos );

    MCP_HTTP_REQUEST get;
    get.method = "GET";
    get.path = "/mcp";
    response = protocol.Handle( get );
    BOOST_CHECK_EQUAL( response.status, 405 );
    BOOST_REQUIRE_EQUAL( response.extraHeaders.size(), 1 );
    BOOST_CHECK_EQUAL( response.extraHeaders[0].first, "Allow" );

    MCP_HTTP_REQUEST del;
    del.method = "DELETE";
    del.path = "/mcp";
    response = protocol.Handle( del );
    BOOST_CHECK_EQUAL( response.status, 200 );

    MCP_HTTP_REQUEST missing;
    missing.method = "GET";
    missing.path = "/nothing";
    response = protocol.Handle( missing );
    BOOST_CHECK_EQUAL( response.status, 404 );

    MCP_HTTP_REQUEST garbage = post( json::object() );
    garbage.body = "not json";
    response = protocol.Handle( garbage );
    BOOST_CHECK_EQUAL( response.status, 400 );
    json body = json::parse( response.body );
    BOOST_CHECK_EQUAL( body["error"]["code"], MCP_PROTOCOL::PARSE_ERROR_CODE );
    BOOST_CHECK( body["id"].is_null() );

    response = protocol.Handle( post( rpc( "ping" ) ) );
    BOOST_CHECK_EQUAL( response.status, 200 );
    BOOST_CHECK_EQUAL( response.contentType, "application/json" );
    BOOST_CHECK( json::parse( response.body )["result"].is_object() );
}


BOOST_AUTO_TEST_CASE( OriginCheck )
{
    MCP_PROTOCOL protocol = makeProtocol();

    BOOST_CHECK_EQUAL( protocol.Handle( post( rpc( "ping" ), "http://evil.example" ) ).status, 403 );
    BOOST_CHECK_EQUAL( protocol.Handle( post( rpc( "ping" ), "http://localhost:1234" ) ).status, 200 );
    BOOST_CHECK_EQUAL( protocol.Handle( post( rpc( "ping" ), "http://127.0.0.1" ) ).status, 200 );
    BOOST_CHECK_EQUAL( protocol.Handle( post( rpc( "ping" ), "http://[::1]:8380" ) ).status, 200 );
}


BOOST_AUTO_TEST_SUITE_END()
