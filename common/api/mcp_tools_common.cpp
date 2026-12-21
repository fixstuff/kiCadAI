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

#include <api/mcp_tools_common.h>

#include <algorithm>
#ifndef _WIN32
#include <unistd.h>
#endif
#include <cctype>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>

#include <wx/base64.h>
#include <wx/bitmap.h>
#include <wx/dcclient.h>
#include <wx/dcmemory.h>
#include <wx/filename.h>
#include <wx/image.h>
#include <wx/mstream.h>
#include <wx/utils.h>

#include <class_draw_panel_gal.h>
#include <gal/opengl/opengl_gal.h>

using nlohmann::json;


bool MCP_TOOLS::PngFromImage( const wxImage& aImage, json& aResult, std::string& aError )
{
    if( !aImage.IsOk() )
    {
        aError = "no image to encode";
        return false;
    }

    wxMemoryOutputStream stream;

    if( !aImage.SaveFile( stream, wxBITMAP_TYPE_PNG ) )
    {
        aError = "could not encode the image as PNG";
        return false;
    }

    wxStreamBuffer* buffer = stream.GetOutputStreamBuffer();
    wxString        encoded = wxBase64Encode( buffer->GetBufferStart(), buffer->GetBufferSize() );

    aResult["png_base64"] = encoded.ToStdString();
    aResult["mime"] = "image/png";
    aResult["width"] = aImage.GetWidth();
    aResult["height"] = aImage.GetHeight();
    return true;
}


bool MCP_TOOLS::CanvasScreenshot( EDA_DRAW_PANEL_GAL* aCanvas, json& aResult, std::string& aError )
{
    if( !aCanvas )
    {
        aError = "the editor has no canvas";
        return false;
    }

    // Make sure what we read is what the user sees: paint anything pending first.
    aCanvas->Refresh();
    aCanvas->Update();

    wxImage image;

    if( KIGFX::OPENGL_GAL* gl = dynamic_cast<KIGFX::OPENGL_GAL*>( aCanvas->GetGAL() ) )
    {
        if( !gl->GetScreenshot( image ) )
        {
            aError = "the OpenGL canvas could not be read back (is it initialised and visible?)";
            return false;
        }
    }
    else
    {
        wxSize size = aCanvas->GetClientSize();

        if( size.x <= 0 || size.y <= 0 )
        {
            aError = "the canvas has no size";
            return false;
        }

        wxClientDC dc( aCanvas );
        wxBitmap   bitmap( size.x, size.y );
        wxMemoryDC memory( bitmap );
        memory.Blit( 0, 0, size.x, size.y, &dc, 0, 0 );
        memory.SelectObject( wxNullBitmap );
        image = bitmap.ConvertToImage();
    }

    return PngFromImage( image, aResult, aError );
}


double MCP_TOOLS::Round( double aValue, int aDecimals )
{
    double scale = std::pow( 10.0, aDecimals );
    double rounded = std::round( aValue * scale ) / scale;

    // -0.0 reads as noise
    return rounded == 0.0 ? 0.0 : rounded;
}


bool MCP_TOOLS::ReadJsonFile( const std::string& aPath, json& aJson, std::string& aError )
{
    std::ifstream in( aPath );

    if( !in )
    {
        aError = "could not read " + aPath;
        return false;
    }

    std::stringstream text;
    text << in.rdbuf();

    aJson = json::parse( text.str(), nullptr, false );

    if( aJson.is_discarded() )
    {
        aError = aPath + " is not valid JSON";
        return false;
    }

    return true;
}


std::string MCP_TOOLS::TempReportPath( const std::string& aStem, const std::string& aExtension )
{
#ifndef _WIN32
    wxString base = wxString::Format( wxS( "kicad-mcp-%s-%lu-%lu" ), aStem,
                                      static_cast<unsigned long>( ::geteuid() ),
                                      ::wxGetProcessId() );
#else
    wxString base = wxString::Format( wxS( "kicad-mcp-%s-%lu" ), aStem, ::wxGetProcessId() );
#endif
    wxFileName path( wxFileName::GetTempDir(), base );
    path.SetExt( aExtension );
    return path.GetFullPath().ToStdString();
}


std::string MCP_TOOLS::Lowercase( std::string aText )
{
    std::transform( aText.begin(), aText.end(), aText.begin(),
                    []( unsigned char c ) { return std::tolower( c ); } );
    return aText;
}


json MCP_TOOLS::SummarizeViolations( const json& aViolations, int aMaxExamples )
{
    json summary = { { "count", 0 }, { "by_type", json::object() }, { "examples", json::array() } };

    if( !aViolations.is_array() )
        return summary;

    std::map<std::string, int> perType;
    std::map<std::string, int> shown;

    for( const json& violation : aViolations )
    {
        if( !violation.is_object() )
            continue;

        std::string type = violation.value( "type", std::string( "unknown" ) );
        perType[type]++;

        if( shown[type] >= aMaxExamples )
            continue;

        shown[type]++;

        json example = { { "type", type },
                         { "severity", violation.value( "severity", std::string() ) },
                         { "description", violation.value( "description", std::string() ) } };

        if( violation.contains( "sheet" ) )
            example["sheet"] = violation["sheet"];

        json items = json::array();

        if( violation.contains( "items" ) && violation["items"].is_array() )
        {
            bool positioned = false;

            for( const json& item : violation["items"] )
            {
                if( !item.is_object() )
                    continue;

                items.push_back( item.value( "description", std::string() ) );

                if( !positioned && item.contains( "pos" ) && item["pos"].is_object() )
                {
                    example["x"] = item["pos"].value( "x", 0.0 );
                    example["y"] = item["pos"].value( "y", 0.0 );
                    positioned = true;
                }
            }
        }

        example["items"] = items;
        summary["examples"].push_back( example );
    }

    int total = 0;

    for( const auto& [type, count] : perType )
    {
        summary["by_type"][type] = count;
        total += count;
    }

    summary["count"] = total;
    return summary;
}
