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

#ifndef KICAD_MCP_SERVER_H
#define KICAD_MCP_SERVER_H

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include <wx/event.h>

#include <kicommon.h>
#include <api/mcp_protocol.h>

class KICAD_API_SERVER;
struct MCP_PENDING;
struct MCP_SERVER_IMPL;

namespace google::protobuf
{
class Message;
}


wxDECLARE_EVENT( MCP_REQUEST_EVENT, wxCommandEvent );


/**
 * One tool the MCP server offers.  Tools run on the main thread; whoever owns the state a
 * tool acts on (an editor frame, the program) registers it and deregisters it before that
 * state goes away, exactly as API_HANDLERs are registered with KICAD_API_SERVER.
 */
struct KICOMMON_API MCP_TOOL
{
    std::string    name;
    std::string    description;
    nlohmann::json inputSchema;

    /// Returns true and fills aResult (an object) on success, false and aError on failure.
    std::function<bool( const nlohmann::json& aArguments, nlohmann::json& aResult,
                        std::string& aError )> run;
};


/**
 * The Model Context Protocol server built into KiCad.
 *
 * Listens on loopback (default 127.0.0.1:8380, path /mcp) using nng's HTTP server.  Requests
 * arrive on an nng thread, are queued to the wxWidgets event loop the same way IPC API requests
 * are, run there, and the nng thread waits for the answer.  Tool calls therefore execute on the
 * main thread with the editors' state, and a modal dialog blocks the channel until it closes.
 *
 * Three built-in tools expose the whole IPC API through protobuf's JSON mapping: kicad_api_list,
 * kicad_api_schema and kicad_api_call.  Editors add higher-level tools with RegisterTool().
 */
class KICOMMON_API KICAD_MCP_SERVER : public wxEvtHandler
{
public:
    static constexpr int DEFAULT_PORT = 8380;

    KICAD_MCP_SERVER( KICAD_API_SERVER& aApiServer );

    ~KICAD_MCP_SERVER();

    /// Binds and starts listening; false (with LastError set) if the port is taken.
    bool Start( int aPort );

    void Stop();

    bool Running() const;

    int Port() const { return m_port; }

    std::string Url() const;

    const std::string& LastError() const { return m_lastError; }

    /// The one-liner that registers this server with Claude Code, produced here so it can
    /// never drift from the port.
    static std::string ClaudeRegistrationCommand( int aPort );

    /// Main thread only.  A tool registered twice replaces the earlier one.
    void RegisterTool( const MCP_TOOL& aTool );

    void DeregisterTool( const std::string& aName );

    std::vector<std::string> ToolNames() const;

    /**
     * Run one IPC API request from JSON on the main thread: build the request message of the
     * given (possibly abbreviated) type, dispatch it through the registered API handlers, and
     * return the response as JSON.  Tools that wrap an API call use this.
     */
    bool CallApi( const std::string& aType, const nlohmann::json& aRequest, nlohmann::json& aResponse,
                  std::string& aError );

    /// The workflow text handed to a client at initialize.
    static std::string Instructions();

    const MCP_PROTOCOL& Protocol() const { return m_protocol; }

private:
    friend struct MCP_SERVER_IMPL;

    /// nng thread: hand the request to the main thread and wait for the answer.
    MCP_HTTP_RESPONSE process( const MCP_HTTP_REQUEST& aRequest );

    /// main thread
    void handleEvent( wxCommandEvent& aEvent );

    nlohmann::json listTools() const;

    bool executeTool( const std::string& aName, const nlohmann::json& aArguments,
                      nlohmann::json& aResult, std::string& aError );

    void registerBuiltinTools();

    bool toolApiList( const nlohmann::json& aArgs, nlohmann::json& aResult, std::string& aError );
    bool toolApiSchema( const nlohmann::json& aArgs, nlohmann::json& aResult, std::string& aError );
    bool toolApiCall( const nlohmann::json& aArgs, nlohmann::json& aResult, std::string& aError );
    bool toolStatus( const nlohmann::json& aArgs, nlohmann::json& aResult, std::string& aError );

    /// Fill an unset document header from the open documents so callers need not repeat it.
    void fillDocumentHeader( google::protobuf::Message& aMessage );

    KICAD_API_SERVER&                m_api;
    MCP_PROTOCOL                     m_protocol;
    std::unique_ptr<MCP_SERVER_IMPL> m_impl;
    int                              m_port;
    std::atomic<bool>                m_running;
    std::string                      m_lastError;
    int                              m_timeoutSeconds;

    std::vector<std::string>        m_toolOrder;
    std::map<std::string, MCP_TOOL> m_tools;

    std::mutex                              m_pendingMutex;
    std::set<std::shared_ptr<MCP_PENDING>>  m_pending;
};

#endif // KICAD_MCP_SERVER_H
