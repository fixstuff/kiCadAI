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

#include <api/mcp_server.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <future>

#include <nng/nng.h>
#include <nng/supplemental/http/http.h>

#include <google/protobuf/any.pb.h>
#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>

#include <wx/log.h>

#include <api/api_server.h>
#include <api/api_utils.h> // traceApi
#include <api/mcp_proto_json.h>
#include <build_version.h>

#include <api/common/envelope.pb.h>
#include <api/common/commands/editor_commands.pb.h>
#include <api/common/types/base_types.pb.h>

using nlohmann::json;
using kiapi::common::ApiRequest;
using kiapi::common::ApiResponse;
using kiapi::common::ApiStatusCode;


wxDEFINE_EVENT( MCP_REQUEST_EVENT, wxCommandEvent );


/// One request in flight between the nng thread that received it and the main thread that
/// answers it.  Answer() wins exactly once, whichever side gets there first.
struct MCP_PENDING
{
    MCP_HTTP_REQUEST                request;
    std::promise<MCP_HTTP_RESPONSE> promise;
    std::atomic<bool>               answered{ false };

    void Answer( MCP_HTTP_RESPONSE aResponse )
    {
        bool expected = false;

        if( answered.compare_exchange_strong( expected, true ) )
            promise.set_value( std::move( aResponse ) );
    }
};


struct MCP_SERVER_IMPL
{
    nng_http_server* server = nullptr;
    nng_url*         url = nullptr;

    static void Callback( nng_aio* aAio );
};


static MCP_HTTP_RESPONSE plainResponse( int aStatus, const std::string& aText )
{
    MCP_HTTP_RESPONSE response;
    response.status = aStatus;
    response.contentType = "text/plain; charset=utf-8";
    response.body = aText;
    return response;
}


void MCP_SERVER_IMPL::Callback( nng_aio* aAio )
{
    nng_http_req*     req = static_cast<nng_http_req*>( nng_aio_get_input( aAio, 0 ) );
    nng_http_handler* handler = static_cast<nng_http_handler*>( nng_aio_get_input( aAio, 1 ) );
    KICAD_MCP_SERVER* self =
            handler ? static_cast<KICAD_MCP_SERVER*>( nng_http_handler_get_data( handler ) ) : nullptr;

    MCP_HTTP_REQUEST request;

    if( const char* method = nng_http_req_get_method( req ) )
        request.method = method;

    if( const char* uri = nng_http_req_get_uri( req ) )
    {
        std::string full( uri );
        request.path = full.substr( 0, full.find( '?' ) );
    }

    for( const char* name : { "origin", "content-type", "accept", "connection", "host",
                              "mcp-session-id", "mcp-protocol-version" } )
    {
        if( const char* value = nng_http_req_get_header( req, name ) )
            request.headers[name] = value;
    }

    void*  data = nullptr;
    size_t len = 0;
    nng_http_req_get_data( req, &data, &len );

    if( data && len )
        request.body.assign( static_cast<const char*>( data ), len );

    MCP_HTTP_RESPONSE response =
            self ? self->process( request ) : plainResponse( 503, "the MCP server is not running\n" );

    nng_http_res* res = nullptr;

    if( nng_http_res_alloc( &res ) != 0 )
    {
        nng_aio_finish( aAio, NNG_ENOMEM );
        return;
    }

    nng_http_res_set_status( res, static_cast<uint16_t>( response.status ) );
    nng_http_res_set_reason( res, MCP_PROTOCOL::StatusText( response.status ).c_str() );

    for( const auto& [name, value] : response.extraHeaders )
        nng_http_res_set_header( res, name.c_str(), value.c_str() );

    if( !response.body.empty() )
    {
        nng_http_res_set_header( res, "Content-Type", response.contentType.c_str() );
        nng_http_res_copy_data( res, response.body.data(), response.body.size() );
    }
    else
    {
        nng_http_res_set_header( res, "Content-Length", "0" );
    }

    nng_aio_set_output( aAio, 0, res );
    nng_aio_finish( aAio, 0 );
}


KICAD_MCP_SERVER::KICAD_MCP_SERVER( KICAD_API_SERVER& aApiServer ) :
        wxEvtHandler(),
        m_api( aApiServer ),
        m_protocol( "kicad", GetBuildVersion().ToStdString(), Instructions(),
                    [this]() { return listTools(); },
                    [this]( const std::string& aTool, const json& aArgs, json& aResult,
                            std::string& aError )
                    {
                        return executeTool( aTool, aArgs, aResult, aError );
                    } ),
        m_impl( std::make_unique<MCP_SERVER_IMPL>() ),
        m_port( 0 ),
        m_running( false ),
        m_timeoutSeconds( 600 )
{
    if( const char* env = std::getenv( "KICAD_MCP_TIMEOUT" ) )
    {
        int seconds = std::atoi( env );

        if( seconds > 0 )
            m_timeoutSeconds = seconds;
    }

    registerBuiltinTools();
    Bind( MCP_REQUEST_EVENT, &KICAD_MCP_SERVER::handleEvent, this );
}


KICAD_MCP_SERVER::~KICAD_MCP_SERVER()
{
    Stop();
    Unbind( MCP_REQUEST_EVENT, &KICAD_MCP_SERVER::handleEvent, this );
}


std::string KICAD_MCP_SERVER::ClaudeRegistrationCommand( int aPort )
{
    return "claude mcp add --transport http --scope user kicad http://127.0.0.1:"
           + std::to_string( aPort ) + "/mcp";
}


std::string KICAD_MCP_SERVER::Url() const
{
    return "http://127.0.0.1:" + std::to_string( m_port ) + "/mcp";
}


bool KICAD_MCP_SERVER::Running() const
{
    return m_running.load( std::memory_order_acquire );
}


bool KICAD_MCP_SERVER::Start( int aPort )
{
    if( Running() )
        return true;

    m_lastError.clear();

    if( aPort <= 0 || aPort > 65535 )
    {
        m_lastError = "MCP port " + std::to_string( aPort ) + " is out of range";
        return false;
    }

    std::string urlString = "http://127.0.0.1:" + std::to_string( aPort );
    int         rc = nng_url_parse( &m_impl->url, urlString.c_str() );

    if( rc != 0 )
    {
        m_lastError = std::string( "could not parse " ) + urlString + ": " + nng_strerror( rc );
        return false;
    }

    rc = nng_http_server_hold( &m_impl->server, m_impl->url );

    if( rc != 0 )
    {
        m_lastError = std::string( "could not create the HTTP server: " ) + nng_strerror( rc );
        nng_url_free( m_impl->url );
        m_impl->url = nullptr;
        return false;
    }

    for( const char* path : { "/mcp", "/", "/health" } )
    {
        nng_http_handler* handler = nullptr;
        rc = nng_http_handler_alloc( &handler, path, &MCP_SERVER_IMPL::Callback );

        if( rc == 0 )
        {
            // Every method reaches the protocol, which answers 405 itself where it must.
            nng_http_handler_set_method( handler, nullptr );
            nng_http_handler_collect_body( handler, true, 64 * 1024 * 1024 );
            nng_http_handler_set_data( handler, this, nullptr );
            rc = nng_http_server_add_handler( m_impl->server, handler );

            if( rc != 0 )
                nng_http_handler_free( handler );
        }

        if( rc != 0 )
        {
            m_lastError = std::string( "could not install the handler for " ) + path + ": "
                          + nng_strerror( rc );
            nng_http_server_release( m_impl->server );
            m_impl->server = nullptr;
            nng_url_free( m_impl->url );
            m_impl->url = nullptr;
            return false;
        }
    }

    rc = nng_http_server_start( m_impl->server );

    if( rc != 0 )
    {
        m_lastError = "cannot listen on 127.0.0.1 port " + std::to_string( aPort ) + ": "
                      + nng_strerror( rc )
                      + " (is another KiCad serving it? change the port in Preferences > "
                        "Plugins)";
        nng_http_server_release( m_impl->server );
        m_impl->server = nullptr;
        nng_url_free( m_impl->url );
        m_impl->url = nullptr;
        return false;
    }

    m_port = aPort;
    m_running.store( true, std::memory_order_release );

    wxLogTrace( traceApi, wxString::Format( "MCP: serving at %s", Url() ) );
    return true;
}


void KICAD_MCP_SERVER::Stop()
{
    if( !Running() )
        return;

    m_running.store( false, std::memory_order_release );

    // Anyone waiting on the main thread gets an answer now, so nng can shut down its threads.
    {
        std::lock_guard<std::mutex> lock( m_pendingMutex );

        for( const std::shared_ptr<MCP_PENDING>& pending : m_pending )
            pending->Answer( plainResponse( 503, "the MCP server is stopping\n" ) );

        m_pending.clear();
    }

    if( m_impl->server )
    {
        nng_http_server_stop( m_impl->server );
        nng_http_server_release( m_impl->server );
        m_impl->server = nullptr;
    }

    if( m_impl->url )
    {
        nng_url_free( m_impl->url );
        m_impl->url = nullptr;
    }

    wxLogTrace( traceApi, "MCP: stopped" );
}


MCP_HTTP_RESPONSE KICAD_MCP_SERVER::process( const MCP_HTTP_REQUEST& aRequest )
{
    std::shared_ptr<MCP_PENDING> pending = std::make_shared<MCP_PENDING>();
    pending->request = aRequest;

    std::future<MCP_HTTP_RESPONSE> future = pending->promise.get_future();

    {
        std::lock_guard<std::mutex> lock( m_pendingMutex );

        if( !Running() )
            return plainResponse( 503, "the MCP server is not running\n" );

        m_pending.insert( pending );
    }

    wxCommandEvent* evt = new wxCommandEvent( MCP_REQUEST_EVENT );
    evt->SetClientData( new std::shared_ptr<MCP_PENDING>( pending ) );
    QueueEvent( evt ); // takes ownership of the event

    if( future.wait_for( std::chrono::seconds( m_timeoutSeconds ) ) != std::future_status::ready )
    {
        // The main thread is stuck (a modal dialog, most likely).  Answer for it; a late answer
        // from the main thread is dropped by MCP_PENDING::Answer.
        pending->Answer( plainResponse(
                504, "KiCad did not answer within " + std::to_string( m_timeoutSeconds )
                             + " s; it is probably waiting on a dialog\n" ) );
    }

    {
        std::lock_guard<std::mutex> lock( m_pendingMutex );
        m_pending.erase( pending );
    }

    return future.get();
}


void KICAD_MCP_SERVER::handleEvent( wxCommandEvent& aEvent )
{
    std::shared_ptr<MCP_PENDING>* holder =
            static_cast<std::shared_ptr<MCP_PENDING>*>( aEvent.GetClientData() );

    if( !holder )
        return;

    std::shared_ptr<MCP_PENDING> pending = *holder;
    delete holder;

    if( pending->answered.load() )
        return;

    MCP_HTTP_RESPONSE response;

    try
    {
        response = m_protocol.Handle( pending->request );
    }
    catch( const std::exception& e )
    {
        response = plainResponse( 500, std::string( "internal error: " ) + e.what() + "\n" );
    }
    catch( ... )
    {
        response = plainResponse( 500, "internal error\n" );
    }

    pending->Answer( std::move( response ) );
}


void KICAD_MCP_SERVER::RegisterTool( const MCP_TOOL& aTool )
{
    if( aTool.name.empty() )
        return;

    if( !m_tools.count( aTool.name ) )
        m_toolOrder.push_back( aTool.name );

    m_tools[aTool.name] = aTool;
}


void KICAD_MCP_SERVER::DeregisterTool( const std::string& aName )
{
    m_tools.erase( aName );
    m_toolOrder.erase( std::remove( m_toolOrder.begin(), m_toolOrder.end(), aName ),
                       m_toolOrder.end() );
}


std::vector<std::string> KICAD_MCP_SERVER::ToolNames() const
{
    return m_toolOrder;
}


json KICAD_MCP_SERVER::listTools() const
{
    json tools = json::array();

    for( const std::string& name : m_toolOrder )
    {
        auto it = m_tools.find( name );

        if( it == m_tools.end() )
            continue;

        json schema = it->second.inputSchema;

        if( !schema.is_object() )
            schema = json{ { "type", "object" }, { "properties", json::object() } };

        tools.push_back( { { "name", it->second.name },
                           { "description", it->second.description },
                           { "inputSchema", schema } } );
    }

    return tools;
}


bool KICAD_MCP_SERVER::executeTool( const std::string& aName, const json& aArguments, json& aResult,
                                    std::string& aError )
{
    auto it = m_tools.find( aName );

    if( it == m_tools.end() )
    {
        aError = "unknown tool: " + aName;
        return false;
    }

    if( !m_api.ReadyToReply() )
    {
        aError = "KiCad is still starting and cannot act yet; try again in a moment";
        return false;
    }

    try
    {
        bool ok = it->second.run( aArguments, aResult, aError );

        if( ok )
            wxLogTrace( traceApi, wxString::Format( "MCP: %s OK", aName ) );
        else
            wxLogTrace( traceApi, wxString::Format( "MCP: %s failed: %s", aName, aError ) );

        return ok;
    }
    catch( const std::exception& e )
    {
        aError = aName + " threw: " + e.what();
        return false;
    }
}


std::string KICAD_MCP_SERVER::Instructions()
{
    return "This is KiCad's own MCP server: the tools act on the live editors of this KiCad "
           "instance (project manager, schematic editor, PCB editor, whichever are open). "
           "Nothing here edits files behind KiCad's back, and the user may be working in the "
           "same windows.\n\n"
           "Three tools expose the entire IPC API. kicad_api_list says which request types this "
           "instance handles right now: PCB commands exist only while a board editor is open, "
           "schematic commands only while a schematic editor is open. kicad_api_schema gives one "
           "type's request and response shape, derived from the .proto definition. "
           "kicad_api_call builds the request from JSON and runs it. Type names may be "
           "abbreviated to their last segment (GetItems, CreateItems, RunBoardJobExportGerbers). "
           "A request's document header is filled in for you from the open documents when you "
           "leave it out; set it only to target a specific document or container.\n\n"
           "Units: lengths are integers in nanometres (1 mm = 1000000), angles are degrees, "
           "64-bit integers come back as decimal strings. Coordinates are board or sheet "
           "coordinates with Y increasing downward. Layers are BoardLayer enum names such as "
           "BL_F_Cu and BL_Edge_Cuts.\n\n"
           "Items in CreateItems, UpdateItems and GetItems are protobuf Any objects: each carries "
           "\"@type\": \"type.googleapis.com/kiapi.board.types.Track\" plus that type's fields. "
           "Ask kicad_api_schema for the item type (kiapi.board.types.Track, FootprintInstance, "
           "Pad, Via, Zone, BoardGraphicShape, BoardText, Field) before writing one. Each "
           "Create, Update or Delete is its own undoable commit unless several are wrapped in "
           "BeginCommit and EndCommit.\n\n"
           "Never move a footprint with UpdateItems: it rebuilds the part and can lose geometry; "
           "use PlaceItems. Verify a change through a different channel than the one that made "
           "it: read the item back, save and inspect the file, or run DRC. An API echo is not "
           "proof.";
}


void KICAD_MCP_SERVER::registerBuiltinTools()
{
    MCP_TOOL status;
    status.name = "kicad_status";
    status.description = "KiCad version, the documents open in each editor, and which API "
                         "request types and MCP tools this instance offers right now.";
    status.inputSchema = { { "type", "object" }, { "properties", json::object() } };
    status.run = [this]( const json& aArgs, json& aResult, std::string& aError )
    {
        return toolStatus( aArgs, aResult, aError );
    };
    RegisterTool( status );

    MCP_TOOL list;
    list.name = "kicad_api_list";
    list.description = "List the IPC API request types this KiCad instance handles right now "
                       "(the set grows when a board or schematic editor opens). Optional "
                       "substring filter. Follow with kicad_api_schema for a type's shape and "
                       "kicad_api_call to run it.";
    list.inputSchema = { { "type", "object" },
                         { "properties",
                           { { "filter", { { "type", "string" },
                                           { "description", "case-insensitive substring to "
                                                            "match against the type name" } } } } } };
    list.run = [this]( const json& aArgs, json& aResult, std::string& aError )
    {
        return toolApiList( aArgs, aResult, aError );
    };
    RegisterTool( list );

    MCP_TOOL schema;
    schema.name = "kicad_api_schema";
    schema.description = "The JSON shape of one protobuf message type: an API request type "
                         "(GetItems, kiapi.board.commands.GetItems) and its response, or any "
                         "item type (kiapi.board.types.Track). Field names are the .proto names.";
    schema.inputSchema = { { "type", "object" },
                           { "properties",
                             { { "type", { { "type", "string" },
                                           { "description", "full or abbreviated message type "
                                                            "name" } } } } },
                           { "required", json::array( { "type" } ) } };
    schema.run = [this]( const json& aArgs, json& aResult, std::string& aError )
    {
        return toolApiSchema( aArgs, aResult, aError );
    };
    RegisterTool( schema );

    MCP_TOOL call;
    call.name = "kicad_api_call";
    call.description = "Run one IPC API request against the live editors: give the request type "
                       "(GetItems, CreateItems, SaveDocument, RunBoardJobExportGerbers, ...) and "
                       "the request as a JSON object in that type's shape. The document header "
                       "is filled from the open documents when omitted. Returns the response "
                       "message as JSON; a KiCad-side refusal is returned as a tool error with "
                       "its status code.";
    call.inputSchema = { { "type", "object" },
                         { "properties",
                           { { "type", { { "type", "string" },
                                         { "description", "full or abbreviated request type" } } },
                             { "request", { { "type", "object" },
                                            { "description", "the request message as JSON; "
                                                             "empty for parameterless "
                                                             "requests" } } } } },
                         { "required", json::array( { "type" } ) } };
    call.run = [this]( const json& aArgs, json& aResult, std::string& aError )
    {
        return toolApiCall( aArgs, aResult, aError );
    };
    RegisterTool( call );
}


static std::string lastSegment( const std::string& aFullName )
{
    size_t dot = aFullName.rfind( '.' );
    return dot == std::string::npos ? aFullName : aFullName.substr( dot + 1 );
}


static std::string lowercase( std::string aText )
{
    std::transform( aText.begin(), aText.end(), aText.begin(),
                    []( unsigned char c ) { return std::tolower( c ); } );
    return aText;
}


bool KICAD_MCP_SERVER::toolApiList( const json& aArgs, json& aResult, std::string& aError )
{
    std::string filter = lowercase( aArgs.value( "filter", std::string() ) );

    std::vector<std::string> types = m_api.HandledTypes();
    std::sort( types.begin(), types.end() );

    json list = json::array();

    for( const std::string& type : types )
    {
        if( !filter.empty() && lowercase( type ).find( filter ) == std::string::npos )
            continue;

        json entry = { { "request", type }, { "short", lastSegment( type ) } };

        if( MCP_PROTO_JSON::FindType( type + "Response" ) )
            entry["response"] = type + "Response";

        list.push_back( entry );
    }

    aResult = { { "count", list.size() },
                { "types", list },
                { "note", "PCB and schematic command sets appear only while that editor is "
                          "open.  Open the board or schematic from the KiCad window to extend "
                          "the list: OpenDocument answers AS_UNIMPLEMENTED in the desktop app "
                          "(only `kicad-cli api-server` implements it)." } };
    return true;
}


bool KICAD_MCP_SERVER::toolApiSchema( const json& aArgs, json& aResult, std::string& aError )
{
    std::string name = aArgs.value( "type", std::string() );

    if( name.empty() )
    {
        aError = "give a message type name";
        return false;
    }

    const google::protobuf::Descriptor* type = MCP_PROTO_JSON::FindType( name );

    if( !type )
    {
        // Try the handled request types, then any kiapi message by suffix.
        std::string resolveError;
        std::string full = MCP_PROTO_JSON::ResolveType( name, m_api.HandledTypes(), resolveError );

        if( full.empty() )
        {
            static const char* packages[] = { "kiapi.board.types.", "kiapi.board.commands.",
                                              "kiapi.common.types.", "kiapi.common.commands.",
                                              "kiapi.common.project.", "kiapi.schematic.types.",
                                              "kiapi.schematic.commands.", "kiapi.board.",
                                              "kiapi.schematic.", "kiapi.common." };

            for( const char* package : packages )
            {
                type = MCP_PROTO_JSON::FindType( std::string( package ) + name );

                if( type )
                    break;
            }
        }
        else
        {
            type = MCP_PROTO_JSON::FindType( full );
        }
    }

    if( !type )
    {
        aError = "no message type named '" + name + "'";
        return false;
    }

    aResult = { { "type", type->full_name() },
                { "schema", MCP_PROTO_JSON::SchemaFor( type ) } };

    const google::protobuf::Descriptor* response =
            MCP_PROTO_JSON::FindType( type->full_name() + "Response" );

    if( response )
    {
        aResult["response_type"] = response->full_name();
        aResult["response_schema"] = MCP_PROTO_JSON::SchemaFor( response );
    }

    return true;
}


bool KICAD_MCP_SERVER::CallApi( const std::string& aType, const json& aRequest, json& aResponse,
                                std::string& aError )
{
    std::string full = MCP_PROTO_JSON::ResolveType( aType, m_api.HandledTypes(), aError );

    if( full.empty() )
        return false;

    const google::protobuf::Descriptor* type = MCP_PROTO_JSON::FindType( full );

    if( !type )
    {
        aError = "the API handles '" + full + "' but its message type is not linked in";
        return false;
    }

    std::unique_ptr<google::protobuf::Message> message = MCP_PROTO_JSON::NewMessage( type );

    if( !message )
    {
        aError = "could not create a " + full;
        return false;
    }

    if( !MCP_PROTO_JSON::JsonToMessage( aRequest.is_null() ? json::object() : aRequest, *message,
                                        aError ) )
    {
        return false;
    }

    fillDocumentHeader( *message );

    ApiRequest request;
    request.mutable_header()->set_client_name( "kicad-mcp" );
    request.mutable_message()->PackFrom( *message );

    ApiResponse response = m_api.Dispatch( request );

    if( response.status().status() != ApiStatusCode::AS_OK )
    {
        aError = ApiStatusCode_Name( response.status().status() ) + ": "
                 + response.status().error_message();
        return false;
    }

    std::string responseType;
    google::protobuf::Any::ParseAnyTypeUrl( response.message().type_url(), &responseType );

    const google::protobuf::Descriptor* responseDescriptor = MCP_PROTO_JSON::FindType( responseType );
    std::unique_ptr<google::protobuf::Message> responseMessage =
            MCP_PROTO_JSON::NewMessage( responseDescriptor );

    if( !responseMessage || !response.message().UnpackTo( responseMessage.get() ) )
    {
        aResponse = json{ { "response_type", responseType }, { "response", nullptr } };
        return true;
    }

    json body;

    if( !MCP_PROTO_JSON::MessageToJson( *responseMessage, body, aError ) )
        return false;

    aResponse = json{ { "response_type", responseType }, { "response", body } };
    return true;
}


bool KICAD_MCP_SERVER::toolApiCall( const json& aArgs, json& aResult, std::string& aError )
{
    std::string type = aArgs.value( "type", std::string() );
    json        request = aArgs.contains( "request" ) ? aArgs["request"] : json::object();

    if( !request.is_object() )
    {
        aError = "'request' must be a JSON object";
        return false;
    }

    json response;

    if( !CallApi( type, request, response, aError ) )
        return false;

    aResult = response;
    aResult["status"] = "AS_OK";
    return true;
}


static bool firstOpenDocument( KICAD_API_SERVER& aApi, kiapi::common::types::DocumentType aType,
                               kiapi::common::types::DocumentSpecifier& aDocument )
{
    kiapi::common::commands::GetOpenDocuments query;
    query.set_type( aType );

    ApiRequest request;
    request.mutable_header()->set_client_name( "kicad-mcp" );
    request.mutable_message()->PackFrom( query );

    ApiResponse response = aApi.Dispatch( request );

    if( response.status().status() != ApiStatusCode::AS_OK )
        return false;

    kiapi::common::commands::GetOpenDocumentsResponse documents;

    if( !response.message().UnpackTo( &documents ) || documents.documents_size() == 0 )
        return false;

    aDocument.CopyFrom( documents.documents( 0 ) );
    return true;
}


/**
 * Find the singular DocumentSpecifier fields a request carries, wherever the .proto put them:
 * ItemHeader.document, a bare "document", GetNets' "board", a job's "job_settings.document".
 * Only fields the caller left empty are returned; nested messages are entered only when they
 * are already present or are the well-known header/settings containers, so nothing is created
 * that the request did not ask for.
 */
static void findEmptyDocumentFields( google::protobuf::Message& aMessage, int aDepth,
                                     std::vector<std::pair<google::protobuf::Message*,
                                                           const google::protobuf::FieldDescriptor*>>& aOut )
{
    using google::protobuf::Descriptor;
    using google::protobuf::FieldDescriptor;
    using google::protobuf::Reflection;

    const Descriptor* descriptor = aMessage.GetDescriptor();
    const Reflection* reflection = aMessage.GetReflection();

    for( int i = 0; i < descriptor->field_count(); ++i )
    {
        const FieldDescriptor* field = descriptor->field( i );

        if( field->cpp_type() != FieldDescriptor::CPPTYPE_MESSAGE || field->is_repeated() )
            continue;

        const std::string& typeName = field->message_type()->full_name();

        if( typeName == "kiapi.common.types.DocumentSpecifier" )
        {
            if( !reflection->HasField( aMessage, field )
                || reflection->GetMessage( aMessage, field ).ByteSizeLong() == 0 )
            {
                aOut.emplace_back( &aMessage, field );
            }
        }
        else if( aDepth > 0
                 && ( typeName == "kiapi.common.types.ItemHeader"
                      || field->name() == "job_settings"
                      || reflection->HasField( aMessage, field ) ) )
        {
            findEmptyDocumentFields( *reflection->MutableMessage( &aMessage, field ), aDepth - 1, aOut );
        }
    }
}


void KICAD_MCP_SERVER::fillDocumentHeader( google::protobuf::Message& aMessage )
{
    using google::protobuf::FieldDescriptor;
    using google::protobuf::Message;

    std::vector<std::pair<Message*, const FieldDescriptor*>> empties;
    findEmptyDocumentFields( aMessage, 2, empties );

    if( empties.empty() )
        return;

    using kiapi::common::types::DocumentType;

    std::vector<DocumentType> order;
    const std::string&        package = aMessage.GetDescriptor()->file()->package();

    if( package.rfind( "kiapi.schematic", 0 ) == 0 )
        order = { DocumentType::DOCTYPE_SCHEMATIC, DocumentType::DOCTYPE_SYMBOL };
    else if( package.rfind( "kiapi.board", 0 ) == 0 )
        order = { DocumentType::DOCTYPE_PCB, DocumentType::DOCTYPE_FOOTPRINT };
    else
        order = { DocumentType::DOCTYPE_PCB, DocumentType::DOCTYPE_SCHEMATIC,
                  DocumentType::DOCTYPE_FOOTPRINT, DocumentType::DOCTYPE_SYMBOL };

    kiapi::common::types::DocumentSpecifier document;

    for( DocumentType type : order )
    {
        if( firstOpenDocument( m_api, type, document ) )
        {
            for( auto& [message, field] : empties )
                message->GetReflection()->MutableMessage( message, field )->CopyFrom( document );

            return;
        }
    }
}


bool KICAD_MCP_SERVER::toolStatus( const json& aArgs, json& aResult, std::string& aError )
{
    using kiapi::common::types::DocumentType;

    aResult = json::object();
    aResult["kicad_version"] = GetBuildVersion().ToStdString();
    aResult["mcp_url"] = Url();
    aResult["ipc_api_socket"] = m_api.Running() ? m_api.SocketPath() : "";

    json documents = json::object();

    struct
    {
        DocumentType type;
        const char*  key;
    } kinds[] = { { DocumentType::DOCTYPE_PCB, "pcb" },
                  { DocumentType::DOCTYPE_SCHEMATIC, "schematic" },
                  { DocumentType::DOCTYPE_FOOTPRINT, "footprint" },
                  { DocumentType::DOCTYPE_SYMBOL, "symbol" } };

    for( const auto& kind : kinds )
    {
        kiapi::common::commands::GetOpenDocuments query;
        query.set_type( kind.type );

        ApiRequest request;
        request.mutable_header()->set_client_name( "kicad-mcp" );
        request.mutable_message()->PackFrom( query );

        ApiResponse response = m_api.Dispatch( request );

        if( response.status().status() != ApiStatusCode::AS_OK )
            continue;

        kiapi::common::commands::GetOpenDocumentsResponse open;

        if( !response.message().UnpackTo( &open ) )
            continue;

        json list = json::array();

        for( const auto& doc : open.documents() )
        {
            json entry;
            std::string error;

            if( MCP_PROTO_JSON::MessageToJson( doc, entry, error ) )
                list.push_back( entry );
        }

        documents[kind.key] = list;
    }

    aResult["open_documents"] = documents;

    std::vector<std::string> types = m_api.HandledTypes();
    std::sort( types.begin(), types.end() );
    json shortNames = json::array();

    for( const std::string& type : types )
        shortNames.push_back( lastSegment( type ) );

    aResult["api_request_types"] = shortNames;
    aResult["tools"] = ToolNames();
    return true;
}
