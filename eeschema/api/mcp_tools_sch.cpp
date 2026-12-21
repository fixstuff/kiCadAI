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

#include <api/mcp_tools_sch.h>

#include <algorithm>
#include <optional>

#include <api/api_server.h>
#include <api/mcp_server.h>
#include <api/mcp_tools_common.h>
#include <base_units.h>
#include <erc/erc.h>
#include <erc/erc_report.h>
#include <erc/erc_settings.h>
#include <kiway.h>
#include <libraries/symbol_library_adapter.h>
#include <pgm_base.h>
#include <project_sch.h>
#include <sch_draw_panel.h>
#include <sch_edit_frame.h>
#include <sch_marker.h>
#include <sch_screen.h>
#include <sch_sheet_path.h>
#include <lib_id.h>
#include <lib_symbol.h>
#include <sch_commit.h>
#include <sch_pin.h>
#include <sch_symbol.h>
#include <schematic.h>
#include <view/view.h>
#include <widgets/report_severity.h>

using nlohmann::json;


static double mm( int aIU )
{
    return MCP_TOOLS::Round( schIUScale.IUTomm( aIU ) );
}


MCP_TOOLS_SCH::MCP_TOOLS_SCH( SCH_EDIT_FRAME* aFrame ) :
        m_frame( aFrame )
{
    add( "kicad_sch_screenshot",
         "A picture of the schematic editor's canvas as the user sees it (the current sheet), "
         "with the visible area in millimetres.",
         { { "type", "object" }, { "properties", json::object() } },
         [this]( const json& a, json& r, std::string& e ) { return screenshot( a, r, e ); } );

    add( "kicad_sch_symbols",
         "Every symbol in the schematic hierarchy: sheet, reference, value, footprint, library "
         "id, unit, position in mm, and whether it is a power symbol. The quick way to see what "
         "the design contains and which parts still lack a footprint.",
         { { "type", "object" },
           { "properties",
             { { "sheet", { { "type", "string" },
                            { "description", "only this sheet path (as returned in 'sheets')" } } },
               { "missing_footprint_only", { { "type", "boolean" } } } } } },
         [this]( const json& a, json& r, std::string& e ) { return symbols( a, r, e ); } );

    add( "kicad_sch_erc",
         "Run the electrical rules check on the live schematic, update the markers in the "
         "editor, and return a summary by type with positioned examples. The full JSON report "
         "is written to report_path.",
         { { "type", "object" },
           { "properties",
             { { "max_examples", { { "type", "integer" }, { "description", "per type, default 5" } } },
               { "full", { { "type", "boolean" }, { "description", "include the whole report inline" } } } } } },
         [this]( const json& a, json& r, std::string& e ) { return runErc( a, r, e ); } );

    add( "kicad_sch_search_symbols",
         "Find symbols in the libraries this project can see, by case-insensitive substring of "
         "'Library:Name' (e.g. 'LM358', 'Device:R'). With no query, lists the libraries and how "
         "many symbols each holds. Use the full 'Library:Name' as lib_id when placing.",
         { { "type", "object" },
           { "properties",
             { { "query", { { "type", "string" } } },
               { "library", { { "type", "string" }, { "description", "restrict to one library nickname" } } },
               { "limit", { { "type", "integer" }, { "description", "default 50" } } } } } },
         [this]( const json& a, json& r, std::string& e ) { return searchSymbols( a, r, e ); } );

    add( "kicad_sch_place_symbol",
         "Place a real library symbol (with full graphics and pins) onto the current schematic "
         "sheet at (x_mm, y_mm) in one undoable step, and return its UUID and exact pin positions "
         "in mm for wiring.",
         { { "type", "object" },
           { "required", { "lib_id", "x_mm", "y_mm" } },
           { "properties",
             { { "lib_id", { { "type", "string" }, { "description", "Library:SymbolName, e.g. 'Device:R' or 'power:+5V'" } } },
               { "x_mm", { { "type", "number" } } },
               { "y_mm", { { "type", "number" } } },
               { "reference", { { "type", "string" }, { "description", "Reference designator, e.g. 'R1' or '#PWR01'" } } },
               { "value", { { "type", "string" }, { "description", "Symbol value, e.g. '330'" } } },
               { "footprint", { { "type", "string" } } },
               { "orientation_deg", { { "type", "integer" }, { "enum", { 0, 90, 180, 270 } }, { "description", "Rotation in degrees (0, 90, 180, 270)" } } },
               { "mirror", { { "type", "string" }, { "enum", { "none", "x", "y" } } } },
               { "unit", { { "type", "integer" }, { "description", "1-based symbol unit, default 1" } } } } } },
         [this]( const json& a, json& r, std::string& e ) { return placeSymbol( a, r, e ); } );

    add( "kicad_sch_clear",
         "Clear all items on the current schematic sheet in one undoable step.",
         { { "type", "object" }, { "properties", json::object() } },
         [this]( const json& a, json& r, std::string& e ) { return clearSheet( a, r, e ); } );
}


MCP_TOOLS_SCH::~MCP_TOOLS_SCH()
{
    if( KICAD_MCP_SERVER* mcp = server() )
    {
        for( const std::string& name : m_names )
            mcp->DeregisterTool( name );
    }
}


KICAD_MCP_SERVER* MCP_TOOLS_SCH::server() const
{
    return Pgm().ApiServerOrNull() ? Pgm().GetApiServer().McpOrNull() : nullptr;
}


void MCP_TOOLS_SCH::add( const std::string& aName, const std::string& aDescription,
                         const json& aSchema, RUNNER aRun )
{
    KICAD_MCP_SERVER* mcp = server();

    if( !mcp )
        return;

    MCP_TOOL tool;
    tool.name = aName;
    tool.description = aDescription;
    tool.inputSchema = aSchema;
    tool.run = std::move( aRun );
    mcp->RegisterTool( tool );
    m_names.push_back( aName );
}


bool MCP_TOOLS_SCH::screenshot( const json& aArgs, json& aResult, std::string& aError )
{
    if( !MCP_TOOLS::CanvasScreenshot( m_frame->GetCanvas(), aResult, aError ) )
        return false;

    BOX2D viewport = m_frame->GetCanvas()->GetView()->GetViewport();
    aResult["view_mm"] = { { "x1", MCP_TOOLS::Round( schIUScale.IUTomm( viewport.GetLeft() ) ) },
                           { "y1", MCP_TOOLS::Round( schIUScale.IUTomm( viewport.GetTop() ) ) },
                           { "x2", MCP_TOOLS::Round( schIUScale.IUTomm( viewport.GetRight() ) ) },
                           { "y2", MCP_TOOLS::Round( schIUScale.IUTomm( viewport.GetBottom() ) ) } };
    aResult["sheet"] = m_frame->GetCurrentSheet().PathHumanReadable().ToStdString();
    return true;
}


bool MCP_TOOLS_SCH::symbols( const json& aArgs, json& aResult, std::string& aError )
{
    SCHEMATIC& schematic = m_frame->Schematic();

    if( !schematic.IsValid() )
    {
        aError = "no schematic is open";
        return false;
    }

    std::string onlySheet = aArgs.value( "sheet", std::string() );
    bool        missingOnly = aArgs.value( "missing_footprint_only", false );

    json sheets = json::array();
    json list = json::array();

    for( const SCH_SHEET_PATH& sheet : schematic.Hierarchy() )
    {
        std::string path = sheet.PathHumanReadable().ToStdString();
        SCH_SCREEN* screen = sheet.LastScreen();

        if( !screen )
            continue;

        int onThisSheet = 0;

        for( SCH_ITEM* item : screen->Items().OfType( SCH_SYMBOL_T ) )
        {
            SCH_SYMBOL* symbol = static_cast<SCH_SYMBOL*>( item );
            onThisSheet++;

            if( !onlySheet.empty() && path != onlySheet )
                continue;

            std::string footprint = symbol->GetFootprintFieldText( true, &sheet, false ).ToStdString();

            if( missingOnly && !footprint.empty() )
                continue;

            list.push_back( { { "sheet", path },
                              { "reference", symbol->GetRef( &sheet, true ).ToStdString() },
                              { "value", symbol->GetValue( true, &sheet, false ).ToStdString() },
                              { "footprint", footprint },
                              { "lib_id", symbol->GetLibId().GetUniStringLibId().ToStdString() },
                              { "unit", symbol->GetUnit() },
                              { "x_mm", mm( symbol->GetPosition().x ) },
                              { "y_mm", mm( symbol->GetPosition().y ) },
                              { "power", symbol->IsPower() },
                              { "uuid", symbol->m_Uuid.AsStdString() } } );
        }

        sheets.push_back( { { "path", path },
                            { "file", screen->GetFileName().ToStdString() },
                            { "symbols", onThisSheet } } );
    }

    aResult = { { "sheets", sheets }, { "count", list.size() }, { "symbols", list } };
    return true;
}


bool MCP_TOOLS_SCH::runErc( const json& aArgs, json& aResult, std::string& aError )
{
    SCHEMATIC& schematic = m_frame->Schematic();

    if( !schematic.IsValid() )
    {
        aError = "no schematic is open";
        return false;
    }

    int  maxExamples = aArgs.value( "max_examples", 5 );
    bool full = aArgs.value( "full", false );

    // Start clean, as the ERC dialog does, so stale markers do not count twice.
    SCH_SCREENS screens( schematic.Root() );
    screens.DeleteAllMarkers( MARKER_BASE::MARKER_ERC, true );

    ERC_TESTER tester( &schematic );
    tester.RunTests( m_frame->GetCanvas()->GetView()->GetDrawingSheet(), m_frame,
                     m_frame->Kiway().KiFACE( KIWAY::FACE_CVPCB ), &m_frame->Prj(), nullptr );

    // Show the new markers on the current sheet
    for( SCH_ITEM* marker : m_frame->GetScreen()->Items().OfType( SCH_MARKER_T ) )
    {
        m_frame->GetCanvas()->GetView()->Remove( marker );
        m_frame->GetCanvas()->GetView()->Add( marker );
    }

    m_frame->GetCanvas()->Refresh();

    std::shared_ptr<SHEETLIST_ERC_ITEMS_PROVIDER> provider =
            std::make_shared<SHEETLIST_ERC_ITEMS_PROVIDER>( &schematic );
    provider->SetSeverities( RPT_SEVERITY_ERROR | RPT_SEVERITY_WARNING );

    std::string reportPath = MCP_TOOLS::TempReportPath( "erc", "json" );
    ERC_REPORT  report( &schematic, EDA_UNITS::MM, provider );

    if( !report.WriteJsonReport( wxString::FromUTF8( reportPath ) ) )
    {
        aError = "ERC ran but the report could not be written to " + reportPath;
        return false;
    }

    json reportJson;

    if( !MCP_TOOLS::ReadJsonFile( reportPath, reportJson, aError ) )
        return false;

    // The ERC report nests violations per sheet; flatten them, remembering the sheet.
    json flat = json::array();

    if( reportJson.contains( "sheets" ) && reportJson["sheets"].is_array() )
    {
        for( const json& sheet : reportJson["sheets"] )
        {
            if( !sheet.is_object() || !sheet.contains( "violations" ) )
                continue;

            for( json violation : sheet["violations"] )
            {
                violation["sheet"] = sheet.value( "path", std::string() );
                flat.push_back( violation );
            }
        }
    }

    aResult = json::object();
    aResult["violations"] = MCP_TOOLS::SummarizeViolations( flat, maxExamples );
    aResult["coordinate_units"] = "mm";
    aResult["report_path"] = reportPath;

    if( full )
        aResult["report"] = reportJson;

    return true;
}


bool MCP_TOOLS_SCH::searchSymbols( const json& aArgs, json& aResult, std::string& aError )
{
    SYMBOL_LIBRARY_ADAPTER* adapter = PROJECT_SCH::SymbolLibAdapter( &m_frame->Prj() );

    if( !adapter )
    {
        aError = "no symbol library adapter for this project";
        return false;
    }

    adapter->AsyncLoad();
    adapter->BlockUntilLoaded();

    std::string query = MCP_TOOLS::Lowercase( aArgs.value( "query", std::string() ) );
    std::string library = aArgs.value( "library", std::string() );
    int         limit = std::max( 1, aArgs.value( "limit", 50 ) );

    json libraries = json::array();
    json matches = json::array();
    bool truncated = false;

    for( const wxString& nickname : adapter->GetLibraryNames() )
    {
        std::string nick = nickname.ToStdString();

        if( !library.empty() && nick != library )
            continue;

        std::vector<wxString> names = adapter->GetSymbolNames( nickname );

        if( query.empty() )
        {
            json entry = { { "library", nick }, { "symbols", names.size() } };

            if( std::optional<wxString> description = adapter->GetLibraryDescription( nickname ) )
                entry["description"] = description->ToStdString();

            libraries.push_back( entry );
            continue;
        }

        for( const wxString& name : names )
        {
            std::string full = nick + ":" + name.ToStdString();

            if( MCP_TOOLS::Lowercase( full ).find( query ) == std::string::npos )
                continue;

            if( (int) matches.size() >= limit )
            {
                truncated = true;
                break;
            }

            matches.push_back( full );
        }

        if( truncated )
            break;
    }

    if( query.empty() )
        aResult = { { "libraries", libraries }, { "count", libraries.size() } };
    else
        aResult = { { "symbols", matches }, { "count", matches.size() }, { "truncated", truncated } };

    return true;
}


bool MCP_TOOLS_SCH::placeSymbol( const json& aArgs, json& aResult, std::string& aError )
{
    SCHEMATIC& schematic = m_frame->Schematic();

    if( !schematic.IsValid() )
    {
        aError = "no schematic is open";
        return false;
    }

    std::string libIdStr = aArgs.value( "lib_id", std::string() );

    if( libIdStr.empty() || !aArgs.contains( "x_mm" ) || !aArgs.contains( "y_mm" ) )
    {
        aError = "lib_id, x_mm, and y_mm are required";
        return false;
    }

    LIB_ID libId;

    if( libId.Parse( UTF8( libIdStr ) ) >= 0 || !libId.IsValid() )
    {
        aError = "invalid lib_id (expected 'Library:SymbolName'): " + libIdStr;
        return false;
    }

    if( SYMBOL_LIBRARY_ADAPTER* adapter = PROJECT_SCH::SymbolLibAdapter( &m_frame->Prj() ) )
    {
        adapter->AsyncLoad();
        adapter->BlockUntilLoaded();
    }

    LIB_SYMBOL* libSymbol = m_frame->GetLibSymbol( libId, false, false );

    if( !libSymbol )
    {
        aError = "symbol not found in configured libraries: " + libIdStr;
        return false;
    }

    SCH_SHEET_PATH& sheet = m_frame->GetCurrentSheet();
    SCH_SCREEN*     screen = m_frame->GetScreen();

    if( !screen )
    {
        aError = "no active schematic screen";
        return false;
    }

    double xMm = aArgs["x_mm"].get<double>();
    double yMm = aArgs["y_mm"].get<double>();
    int    unit = std::max( 1, aArgs.value( "unit", 1 ) );
    int    orientDeg = aArgs.value( "orientation_deg", 0 );
    std::string mirror = aArgs.value( "mirror", std::string( "none" ) );

    VECTOR2I pos( schIUScale.mmToIU( xMm ), schIUScale.mmToIU( yMm ) );
    SCH_SYMBOL* symbol = new SCH_SYMBOL( *libSymbol, libId, &sheet, unit, 0, pos, &schematic );

    int orient = SYM_ORIENT_0;

    switch( ( ( orientDeg % 360 ) + 360 ) % 360 )
    {
    case 90:  orient = SYM_ORIENT_90;  break;
    case 180: orient = SYM_ORIENT_180; break;
    case 270: orient = SYM_ORIENT_270; break;
    default:  orient = SYM_ORIENT_0;   break;
    }

    if( mirror == "x" )
        orient |= SYM_MIRROR_X;
    else if( mirror == "y" )
        orient |= SYM_MIRROR_Y;

    symbol->SetOrientation( orient );

    if( aArgs.contains( "reference" ) && aArgs["reference"].is_string() )
    {
        std::string ref = aArgs["reference"].get<std::string>();

        if( !ref.empty() )
            symbol->SetRef( &sheet, wxString::FromUTF8( ref ) );
    }

    if( aArgs.contains( "value" ) && aArgs["value"].is_string() )
    {
        std::string val = aArgs["value"].get<std::string>();

        if( !val.empty() )
            symbol->SetValueFieldText( wxString::FromUTF8( val ), &sheet );
    }

    if( aArgs.contains( "footprint" ) && aArgs["footprint"].is_string() )
    {
        std::string fp = aArgs["footprint"].get<std::string>();
        symbol->SetFootprintFieldText( wxString::FromUTF8( fp ) );
    }

    m_frame->AddToScreen( symbol, screen );

    SCH_COMMIT commit( m_frame );
    commit.Added( symbol, screen );
    commit.Push( _( "Place Symbol via MCP" ) );

    m_frame->GetCanvas()->Refresh();

    json pins = json::array();

    for( const SCH_PIN* pin : symbol->GetPins( &sheet ) )
    {
        VECTOR2I ppos = pin->GetLibPin() ? symbol->GetPinPhysicalPosition( pin->GetLibPin() )
                                         : pin->GetPosition();
        pins.push_back( { { "number", pin->GetNumber().ToStdString() },
                          { "name", pin->GetName().ToStdString() },
                          { "x_mm", mm( ppos.x ) },
                          { "y_mm", mm( ppos.y ) } } );
    }

    aResult = { { "uuid", symbol->m_Uuid.AsStdString() },
                { "lib_id", symbol->GetLibId().GetUniStringLibId().ToStdString() },
                { "reference", symbol->GetRef( &sheet, true ).ToStdString() },
                { "value", symbol->GetValue( true, &sheet, false ).ToStdString() },
                { "footprint", symbol->GetFootprintFieldText( true, &sheet, false ).ToStdString() },
                { "power", symbol->IsPower() },
                { "x_mm", mm( symbol->GetPosition().x ) },
                { "y_mm", mm( symbol->GetPosition().y ) },
                { "pins", pins } };
    return true;
}


bool MCP_TOOLS_SCH::clearSheet( const json& aArgs, json& aResult, std::string& aError )
{
    SCHEMATIC& schematic = m_frame->Schematic();

    if( !schematic.IsValid() )
    {
        aError = "no schematic is open";
        return false;
    }

    SCH_SCREEN* screen = m_frame->GetScreen();

    if( !screen )
    {
        aError = "no active schematic screen";
        return false;
    }

    std::vector<SCH_ITEM*> toRemove;

    for( SCH_ITEM* item : screen->Items() )
    {
        if( item->Type() != SCH_MARKER_T )
            toRemove.push_back( item );
    }

    SCH_COMMIT commit( m_frame );

    for( SCH_ITEM* item : toRemove )
        commit.Remove( item, screen );

    commit.Push( _( "Clear Sheet via MCP" ) );
    m_frame->GetCanvas()->Refresh();

    aResult = { { "removed", toRemove.size() } };
    return true;
}
