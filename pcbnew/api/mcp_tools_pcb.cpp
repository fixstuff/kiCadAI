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

#include <api/mcp_tools_pcb.h>

#include <algorithm>
#include <set>

#include <api/api_server.h>
#include <api/mcp_server.h>
#include <api/mcp_tools_common.h>
#include <base_units.h>
#include <board.h>
#include <board_commit.h>
#include <board_design_settings.h>
#include <core/mirror.h>
#include <drc/drc_engine.h>
#include <drc/drc_item.h>
#include <drc/drc_report.h>
#include <footprint.h>
#include <footprint_library_adapter.h>
#include <kiface_base.h>
#include <netlist_reader/pcb_netlist.h>
#include <pcb_draw_panel_gal.h>
#include <pcb_edit_frame.h>
#include <pcb_marker.h>
#include <pcb_track.h>
#include <pgm_base.h>
#include <project_pcb.h>
#include <string_utils.h>
#include <tool/tool_manager.h>
#include <tools/zone_filler_tool.h>
#include <view/view.h>
#include <widgets/report_severity.h>

using nlohmann::json;


static double mm( int aIU )
{
    return MCP_TOOLS::Round( pcbIUScale.IUTomm( aIU ) );
}


static int iu( double aMm )
{
    return pcbIUScale.mmToIU( aMm );
}


static json boxMm( const BOX2I& aBox )
{
    return json{ { "x1", mm( aBox.GetLeft() ) },
                 { "y1", mm( aBox.GetTop() ) },
                 { "x2", mm( aBox.GetRight() ) },
                 { "y2", mm( aBox.GetBottom() ) },
                 { "width", mm( aBox.GetWidth() ) },
                 { "height", mm( aBox.GetHeight() ) } };
}


static bool lessReference( const FOOTPRINT* aA, const FOOTPRINT* aB )
{
    return StrNumCmp( aA->GetReference(), aB->GetReference(), true ) < 0;
}


MCP_TOOLS_PCB::MCP_TOOLS_PCB( PCB_EDIT_FRAME* aFrame ) :
        m_frame( aFrame )
{
    add( "kicad_pcb_screenshot",
         "A picture of the board editor's canvas as the user sees it, with the visible area in "
         "millimetres so pixels can be related to board coordinates. Zoom or pan first through "
         "the GUI if a different view is needed.",
         { { "type", "object" }, { "properties", json::object() } },
         [this]( const json& a, json& r, std::string& e ) { return screenshot( a, r, e ); } );

    add( "kicad_pcb_summary",
         "The open board at a glance: file, outline bounds in mm, layers, counts of footprints, "
         "tracks, vias, zones, nets and DRC markers, and the board-wide design-rule minimums.",
         { { "type", "object" }, { "properties", json::object() } },
         [this]( const json& a, json& r, std::string& e ) { return summary( a, r, e ); } );

    add( "kicad_pcb_footprints",
         "Every footprint on the board with its reference, value, library id, position and "
         "rotation, side, lock state, bounding box in mm and whether it sits inside the board "
         "outline. Optionally only the given references.",
         { { "type", "object" },
           { "properties",
             { { "references", { { "type", "array" },
                                 { "items", { { "type", "string" } } },
                                 { "description", "limit to these reference designators" } } } } } },
         [this]( const json& a, json& r, std::string& e ) { return footprints( a, r, e ); } );

    add( "kicad_pcb_place",
         "Move, rotate, flip or lock footprints by reference designator, in millimetres, as one "
         "undoable step. Fields left out are left alone. This is the right way to position a "
         "footprint (never rewrite one with UpdateItems).",
         { { "type", "object" },
           { "properties",
             { { "placements",
                 { { "type", "array" },
                   { "minItems", 1 },
                   { "items",
                     { { "type", "object" },
                       { "properties",
                         { { "reference", { { "type", "string" } } },
                           { "x_mm", { { "type", "number" } } },
                           { "y_mm", { { "type", "number" } } },
                           { "rotation_deg", { { "type", "number" } } },
                           { "side", { { "type", "string" }, { "enum", { "front", "back" } } } },
                           { "locked", { { "type", "boolean" } } } } },
                       { "required", { "reference" } } } } } } } },
           { "required", { "placements" } } },
         [this]( const json& a, json& r, std::string& e ) { return place( a, r, e ); } );

    add( "kicad_pcb_stage",
         "Lay the footprints that are not yet inside the board outline out in tidy rows beside "
         "the board (sorted by reference, bounding boxes never overlapping) so a person can drag "
         "them into place. Locked parts and parts already inside the outline are left alone "
         "unless restage is set. dry_run reports the plan without moving anything.",
         { { "type", "object" },
           { "properties",
             { { "side", { { "type", "string" },
                           { "enum", { "right", "left", "top", "bottom" } },
                           { "description", "which side of the outline, default right" } } },
               { "margin_mm", { { "type", "number" }, { "description", "gap from the outline, default 5" } } },
               { "gap_mm", { { "type", "number" }, { "description", "gap between parts, default 2" } } },
               { "row_width_mm", { { "type", "number" },
                                   { "description", "wrap rows at this width; default: the outline's "
                                                    "width (right/left: its height)" } } },
               { "references", { { "type", "array" }, { "items", { { "type", "string" } } } } },
               { "restage", { { "type", "boolean" },
                              { "description", "also move parts already inside the outline" } } },
               { "dry_run", { { "type", "boolean" } } } } } },
         [this]( const json& a, json& r, std::string& e ) { return stage( a, r, e ); } );

    add( "kicad_pcb_drc",
         "Run the design rule check on the live board (zones refilled and schematic parity "
         "checked by default), update the markers in the editor, and return a summary: counts "
         "by type with a few positioned examples each, unconnected items and parity issues. "
         "The full JSON report is written to report_path.",
         { { "type", "object" },
           { "properties",
             { { "refill_zones", { { "type", "boolean" }, { "description", "default true" } } },
               { "schematic_parity", { { "type", "boolean" }, { "description", "default true" } } },
               { "report_all_track_errors", { { "type", "boolean" }, { "description", "default false" } } },
               { "max_examples", { { "type", "integer" }, { "description", "per type, default 5" } } },
               { "full", { { "type", "boolean" },
                           { "description", "include the whole report inline (can be large)" } } } } } },
         [this]( const json& a, json& r, std::string& e ) { return runDrc( a, r, e ); } );

    add( "kicad_pcb_search_footprints",
         "Find footprints in the libraries this project can see, by case-insensitive substring "
         "of 'Library:Name' (e.g. 'SOIC-8', 'Resistor_SMD:R_0603'). With no query, lists the "
         "libraries and how many footprints each holds.",
         { { "type", "object" },
           { "properties",
             { { "query", { { "type", "string" } } },
               { "library", { { "type", "string" }, { "description", "restrict to one library nickname" } } },
               { "limit", { { "type", "integer" }, { "description", "default 50" } } } } } },
         [this]( const json& a, json& r, std::string& e ) { return searchFootprints( a, r, e ); } );
}


MCP_TOOLS_PCB::~MCP_TOOLS_PCB()
{
    if( KICAD_MCP_SERVER* mcp = server() )
    {
        for( const std::string& name : m_names )
            mcp->DeregisterTool( name );
    }
}


KICAD_MCP_SERVER* MCP_TOOLS_PCB::server() const
{
    return Pgm().ApiServerOrNull() ? Pgm().GetApiServer().McpOrNull() : nullptr;
}


void MCP_TOOLS_PCB::add( const std::string& aName, const std::string& aDescription,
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


bool MCP_TOOLS_PCB::screenshot( const json& aArgs, json& aResult, std::string& aError )
{
    if( !MCP_TOOLS::CanvasScreenshot( m_frame->GetCanvas(), aResult, aError ) )
        return false;

    BOX2D viewport = m_frame->GetCanvas()->GetView()->GetViewport();
    aResult["view_mm"] = { { "x1", MCP_TOOLS::Round( pcbIUScale.IUTomm( viewport.GetLeft() ) ) },
                           { "y1", MCP_TOOLS::Round( pcbIUScale.IUTomm( viewport.GetTop() ) ) },
                           { "x2", MCP_TOOLS::Round( pcbIUScale.IUTomm( viewport.GetRight() ) ) },
                           { "y2", MCP_TOOLS::Round( pcbIUScale.IUTomm( viewport.GetBottom() ) ) } };
    return true;
}


bool MCP_TOOLS_PCB::summary( const json& aArgs, json& aResult, std::string& aError )
{
    BOARD* board = m_frame->GetBoard();

    if( !board )
    {
        aError = "no board is open";
        return false;
    }

    aResult = json::object();
    aResult["file"] = board->GetFileName().ToStdString();

    BOX2I outline = board->GetBoardEdgesBoundingBox();

    if( outline.GetWidth() > 0 && outline.GetHeight() > 0 )
        aResult["outline_mm"] = boxMm( outline );
    else
        aResult["outline_mm"] = nullptr;

    aResult["copper_layers"] = board->GetCopperLayerCount();

    json layers = json::array();

    for( PCB_LAYER_ID layer : board->GetEnabledLayers().Seq() )
        layers.push_back( board->GetLayerName( layer ).ToStdString() );

    aResult["enabled_layers"] = layers;

    int vias = 0;

    for( PCB_TRACK* track : board->Tracks() )
    {
        if( track->Type() == PCB_VIA_T )
            vias++;
    }

    aResult["footprints"] = board->Footprints().size();
    aResult["tracks"] = board->Tracks().size() - vias;
    aResult["vias"] = vias;
    aResult["zones"] = board->Zones().size();
    aResult["drawings"] = board->Drawings().size();
    aResult["nets"] = board->GetNetCount() > 0 ? board->GetNetCount() - 1 : 0; // net 0 is "no net"
    aResult["drc_markers"] = board->Markers().size();

    BOARD_DESIGN_SETTINGS& bds = board->GetDesignSettings();
    aResult["design_rules_mm"] = { { "min_clearance", mm( bds.m_MinClearance ) },
                                   { "min_track_width", mm( bds.m_TrackMinWidth ) },
                                   { "min_via_diameter", mm( bds.m_ViasMinSize ) },
                                   { "min_through_hole", mm( bds.m_MinThroughDrill ) },
                                   { "copper_to_edge_clearance", mm( bds.m_CopperEdgeClearance ) } };
    return true;
}


bool MCP_TOOLS_PCB::footprints( const json& aArgs, json& aResult, std::string& aError )
{
    BOARD* board = m_frame->GetBoard();

    if( !board )
    {
        aError = "no board is open";
        return false;
    }

    std::set<std::string> wanted;

    if( aArgs.contains( "references" ) && aArgs["references"].is_array() )
    {
        for( const json& ref : aArgs["references"] )
        {
            if( ref.is_string() )
                wanted.insert( ref.get<std::string>() );
        }
    }

    std::vector<FOOTPRINT*> sorted( board->Footprints().begin(), board->Footprints().end() );
    std::sort( sorted.begin(), sorted.end(), lessReference );

    BOX2I outline = board->GetBoardEdgesBoundingBox();
    bool  hasOutline = outline.GetWidth() > 0 && outline.GetHeight() > 0;

    json list = json::array();

    for( FOOTPRINT* fp : sorted )
    {
        std::string reference = fp->GetReference().ToStdString();

        if( !wanted.empty() && !wanted.count( reference ) )
            continue;

        BOX2I bbox = fp->GetBoundingBox( false );

        json entry = { { "reference", reference },
                       { "value", fp->GetValue().ToStdString() },
                       { "footprint", fp->GetFPIDAsString().ToStdString() },
                       { "x_mm", mm( fp->GetPosition().x ) },
                       { "y_mm", mm( fp->GetPosition().y ) },
                       { "rotation_deg", MCP_TOOLS::Round( fp->GetOrientationDegrees() ) },
                       { "side", fp->IsFlipped() ? "back" : "front" },
                       { "locked", fp->IsLocked() },
                       { "pads", fp->Pads().size() },
                       { "bbox_mm", boxMm( bbox ) } };

        if( hasOutline )
            entry["inside_outline"] = outline.Contains( bbox.GetCenter() );

        list.push_back( entry );
    }

    aResult = { { "count", list.size() }, { "footprints", list } };
    aResult["outline_mm"] = hasOutline ? boxMm( outline ) : json();
    return true;
}


bool MCP_TOOLS_PCB::place( const json& aArgs, json& aResult, std::string& aError )
{
    BOARD* board = m_frame->GetBoard();

    if( !board )
    {
        aError = "no board is open";
        return false;
    }

    if( !aArgs.contains( "placements" ) || !aArgs["placements"].is_array()
        || aArgs["placements"].empty() )
    {
        aError = "placements must be a non-empty array";
        return false;
    }

    BOARD_COMMIT commit( m_frame );
    json         placed = json::array();
    json         errors = json::array();

    for( const json& item : aArgs["placements"] )
    {
        if( !item.is_object() || !item.contains( "reference" ) || !item["reference"].is_string() )
        {
            errors.push_back( "a placement needs a reference" );
            continue;
        }

        std::string reference = item["reference"].get<std::string>();
        FOOTPRINT*  fp = board->FindFootprintByReference( wxString::FromUTF8( reference ) );

        if( !fp )
        {
            errors.push_back( "no footprint with reference " + reference );
            continue;
        }

        commit.Modify( fp );

        VECTOR2I position = fp->GetPosition();

        if( item.contains( "x_mm" ) && item["x_mm"].is_number() )
            position.x = iu( item["x_mm"].get<double>() );

        if( item.contains( "y_mm" ) && item["y_mm"].is_number() )
            position.y = iu( item["y_mm"].get<double>() );

        fp->SetPosition( position );

        if( item.contains( "side" ) && item["side"].is_string() )
        {
            bool wantBack = item["side"].get<std::string>() == "back";

            if( fp->IsFlipped() != wantBack )
                fp->Flip( fp->GetPosition(), FLIP_DIRECTION::LEFT_RIGHT );
        }

        if( item.contains( "rotation_deg" ) && item["rotation_deg"].is_number() )
            fp->SetOrientationDegrees( item["rotation_deg"].get<double>() );

        if( item.contains( "locked" ) && item["locked"].is_boolean() )
            fp->SetLocked( item["locked"].get<bool>() );

        placed.push_back( { { "reference", reference },
                            { "x_mm", mm( fp->GetPosition().x ) },
                            { "y_mm", mm( fp->GetPosition().y ) },
                            { "rotation_deg", MCP_TOOLS::Round( fp->GetOrientationDegrees() ) },
                            { "side", fp->IsFlipped() ? "back" : "front" },
                            { "locked", fp->IsLocked() } } );
    }

    if( !placed.empty() )
    {
        commit.Push( _( "Place footprints (MCP)" ) );
        m_frame->GetCanvas()->Refresh();
    }

    aResult = { { "placed", placed }, { "errors", errors } };
    return true;
}


bool MCP_TOOLS_PCB::stage( const json& aArgs, json& aResult, std::string& aError )
{
    BOARD* board = m_frame->GetBoard();

    if( !board )
    {
        aError = "no board is open";
        return false;
    }

    std::string side = aArgs.value( "side", std::string( "right" ) );
    double      margin = aArgs.value( "margin_mm", 5.0 );
    double      gap = aArgs.value( "gap_mm", 2.0 );
    bool        restage = aArgs.value( "restage", false );
    bool        dryRun = aArgs.value( "dry_run", false );

    std::set<std::string> wanted;

    if( aArgs.contains( "references" ) && aArgs["references"].is_array() )
    {
        for( const json& ref : aArgs["references"] )
        {
            if( ref.is_string() )
                wanted.insert( ref.get<std::string>() );
        }
    }

    BOX2I outline = board->GetBoardEdgesBoundingBox();
    bool  hasOutline = outline.GetWidth() > 0 && outline.GetHeight() > 0;

    // Without an outline, everything not locked is "unplaced" and the rows start at the origin.
    if( !hasOutline )
        outline = BOX2I( VECTOR2I( 0, 0 ), VECTOR2I( 0, 0 ) );

    bool   vertical = side == "left" || side == "right";
    double rowWidth = aArgs.value( "row_width_mm",
                                   hasOutline ? pcbIUScale.IUTomm( vertical ? outline.GetHeight()
                                                                            : outline.GetWidth() )
                                              : 100.0 );

    if( rowWidth < 10.0 )
        rowWidth = 100.0;

    std::vector<FOOTPRINT*> candidates;

    for( FOOTPRINT* fp : board->Footprints() )
    {
        std::string reference = fp->GetReference().ToStdString();

        if( !wanted.empty() && !wanted.count( reference ) )
            continue;

        if( fp->IsLocked() )
            continue;

        if( hasOutline && !restage && outline.Contains( fp->GetBoundingBox( false ).GetCenter() ) )
            continue;

        candidates.push_back( fp );
    }

    std::sort( candidates.begin(), candidates.end(), lessReference );

    // Pack rows in a local frame whose origin is the top-left of the staging area.  Row
    // direction is X for top/bottom staging and also for left/right (rows run along the
    // outline's edge either way; for left/right the wrap width is the outline's height and we
    // rotate the frame by swapping the axes).
    struct SLOT
    {
        FOOTPRINT* fp;
        VECTOR2I   localOrigin; // where the bbox's top-left lands, local frame
        BOX2I      bbox;
    };

    std::vector<SLOT> slots;
    int               gapIU = iu( gap );
    int               wrapIU = iu( rowWidth );
    int               cursorAlong = 0;
    int               cursorAcross = 0;
    int               rowDepth = 0;
    int               extentAlong = 0;

    for( FOOTPRINT* fp : candidates )
    {
        BOX2I bbox = fp->GetBoundingBox( true );
        int   along = vertical ? bbox.GetHeight() : bbox.GetWidth();
        int   across = vertical ? bbox.GetWidth() : bbox.GetHeight();

        if( cursorAlong > 0 && cursorAlong + along > wrapIU )
        {
            cursorAcross += rowDepth + gapIU;
            cursorAlong = 0;
            rowDepth = 0;
        }

        SLOT slot;
        slot.fp = fp;
        slot.bbox = bbox;
        slot.localOrigin = vertical ? VECTOR2I( cursorAcross, cursorAlong )
                                    : VECTOR2I( cursorAlong, cursorAcross );
        slots.push_back( slot );

        cursorAlong += along + gapIU;
        rowDepth = std::max( rowDepth, across );
        extentAlong = std::max( extentAlong, cursorAlong - gapIU );
    }

    int extentAcross = slots.empty() ? 0 : cursorAcross + rowDepth;
    int marginIU = iu( margin );

    // The local frame's origin in board coordinates
    VECTOR2I origin;

    if( side == "right" )
        origin = VECTOR2I( outline.GetRight() + marginIU, outline.GetTop() );
    else if( side == "left" )
        origin = VECTOR2I( outline.GetLeft() - marginIU - extentAcross, outline.GetTop() );
    else if( side == "top" )
        origin = VECTOR2I( outline.GetLeft(), outline.GetTop() - marginIU - extentAcross );
    else
        origin = VECTOR2I( outline.GetLeft(), outline.GetBottom() + marginIU );

    json         staged = json::array();
    BOARD_COMMIT commit( m_frame );

    for( const SLOT& slot : slots )
    {
        VECTOR2I target = origin + slot.localOrigin;
        VECTOR2I delta = target - slot.bbox.GetOrigin();
        VECTOR2I newPosition = slot.fp->GetPosition() + delta;

        staged.push_back( { { "reference", slot.fp->GetReference().ToStdString() },
                            { "x_mm", mm( newPosition.x ) },
                            { "y_mm", mm( newPosition.y ) } } );

        if( !dryRun )
        {
            commit.Modify( slot.fp );
            slot.fp->SetPosition( newPosition );
        }
    }

    if( !dryRun && !slots.empty() )
    {
        commit.Push( _( "Stage footprints (MCP)" ) );
        m_frame->GetCanvas()->Refresh();
    }

    BOX2I area( origin, vertical ? VECTOR2I( extentAcross, extentAlong )
                                 : VECTOR2I( extentAlong, extentAcross ) );

    aResult = { { "staged", staged },
                { "count", staged.size() },
                { "dry_run", dryRun },
                { "side", side },
                { "area_mm", slots.empty() ? json() : boxMm( area ) },
                { "outline_mm", hasOutline ? boxMm( outline ) : json() } };
    return true;
}


bool MCP_TOOLS_PCB::runDrc( const json& aArgs, json& aResult, std::string& aError )
{
    BOARD* board = m_frame->GetBoard();

    if( !board )
    {
        aError = "no board is open";
        return false;
    }

    bool refill = aArgs.value( "refill_zones", true );
    bool parity = aArgs.value( "schematic_parity", true );
    bool allTrackErrors = aArgs.value( "report_all_track_errors", false );
    int  maxExamples = aArgs.value( "max_examples", 5 );
    bool full = aArgs.value( "full", false );

    std::shared_ptr<DRC_ENGINE> engine = board->GetDesignSettings().m_DRCEngine;

    if( !engine )
    {
        aError = "the board has no DRC engine yet";
        return false;
    }

    TOOL_MANAGER* toolManager = m_frame->GetToolManager();

    if( refill )
    {
        if( ZONE_FILLER_TOOL* filler = toolManager->GetTool<ZONE_FILLER_TOOL>() )
            filler->FillAllZones( m_frame, nullptr, true );
    }

    engine->SetDrawingSheet( m_frame->GetCanvas()->GetDrawingSheet() );

    NETLIST netlist;
    bool    parityRun = false;
    json    notes = json::array();

    if( parity )
    {
        if( Kiface().IsSingle() )
        {
            notes.push_back( "schematic parity skipped: the board editor is running standalone, "
                             "without the schematic" );
        }
        else if( m_frame->FetchNetlistFromSchematic(
                         netlist, _( "Schematic parity tests require a fully annotated schematic." ) ) )
        {
            engine->SetSchematicNetlist( &netlist );
            parityRun = true;
        }
        else
        {
            notes.push_back( "schematic parity skipped: the schematic netlist could not be "
                             "fetched (is the schematic annotated and open?)" );
        }
    }

    BOARD_COMMIT commit( m_frame );

    engine->SetProgressReporter( nullptr );
    engine->SetViolationHandler(
            [&]( const std::shared_ptr<DRC_ITEM>& aItem, const VECTOR2I& aPos, int aLayer,
                 const std::function<void( PCB_MARKER* )>& aPathGenerator )
            {
                PCB_MARKER* marker = new PCB_MARKER( aItem, aPos, aLayer );
                aPathGenerator( marker );
                commit.Add( marker );
            } );

    board->RecordDRCExclusions();
    board->DeleteMARKERs( true, true );
    engine->RunTests( EDA_UNITS::MM, allTrackErrors, parityRun, &commit );
    engine->ClearViolationHandler();
    engine->SetSchematicNetlist( nullptr );

    commit.Push( _( "DRC" ), SKIP_UNDO | SKIP_SET_DIRTY );
    m_frame->ResolveDRCExclusions( false );
    m_frame->GetCanvas()->Refresh();

    std::shared_ptr<DRC_ITEMS_PROVIDER> markers = std::make_shared<DRC_ITEMS_PROVIDER>(
            board, MARKER_BASE::MARKER_DRC, MARKER_BASE::MARKER_DRAWING_SHEET );
    std::shared_ptr<DRC_ITEMS_PROVIDER> ratsnest =
            std::make_shared<DRC_ITEMS_PROVIDER>( board, MARKER_BASE::MARKER_RATSNEST );
    std::shared_ptr<DRC_ITEMS_PROVIDER> parityItems =
            std::make_shared<DRC_ITEMS_PROVIDER>( board, MARKER_BASE::MARKER_PARITY );

    int severities = RPT_SEVERITY_ERROR | RPT_SEVERITY_WARNING;
    markers->SetSeverities( severities );
    ratsnest->SetSeverities( severities );
    parityItems->SetSeverities( severities );

    std::string reportPath = MCP_TOOLS::TempReportPath( "drc", "json" );
    DRC_REPORT  report( board, EDA_UNITS::MM, markers, ratsnest, parityItems );

    if( !report.WriteJsonReport( wxString::FromUTF8( reportPath ) ) )
    {
        aError = "DRC ran but the report could not be written to " + reportPath;
        return false;
    }

    json reportJson;

    if( !MCP_TOOLS::ReadJsonFile( reportPath, reportJson, aError ) )
        return false;

    aResult = json::object();
    aResult["violations"] = MCP_TOOLS::SummarizeViolations( reportJson.value( "violations", json::array() ),
                                                             maxExamples );
    aResult["unconnected_items"] = MCP_TOOLS::SummarizeViolations(
            reportJson.value( "unconnected_items", json::array() ), maxExamples );
    aResult["schematic_parity"] = MCP_TOOLS::SummarizeViolations(
            reportJson.value( "schematic_parity", json::array() ), maxExamples );
    aResult["schematic_parity_checked"] = parityRun;
    aResult["zones_refilled"] = refill;
    aResult["coordinate_units"] = "mm";
    aResult["report_path"] = reportPath;
    aResult["notes"] = notes;

    if( full )
        aResult["report"] = reportJson;

    return true;
}


bool MCP_TOOLS_PCB::searchFootprints( const json& aArgs, json& aResult, std::string& aError )
{
    FOOTPRINT_LIBRARY_ADAPTER* adapter = PROJECT_PCB::FootprintLibAdapter( &m_frame->Prj() );

    if( !adapter )
    {
        aError = "no footprint library adapter for this project";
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

        std::vector<wxString> names = adapter->GetFootprintNames( nickname, true );

        if( query.empty() )
        {
            json entry = { { "library", nick }, { "footprints", names.size() } };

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
        aResult = { { "footprints", matches }, { "count", matches.size() }, { "truncated", truncated } };

    return true;
}
