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

#ifndef KICAD_MCP_TOOLS_COMMON_H
#define KICAD_MCP_TOOLS_COMMON_H

#include <string>

#include <nlohmann/json.hpp>

class EDA_DRAW_PANEL_GAL;
class wxImage;

/**
 * Helpers shared by the editors' MCP tools.  These live in the `common` library (not kicommon)
 * because they reach into the GAL canvas.
 */
namespace MCP_TOOLS
{
/// Encode an image as PNG and put it in aResult as "png_base64" + "mime" + "width"/"height",
/// which MCP_PROTOCOL turns into an image content block.
bool PngFromImage( const wxImage& aImage, nlohmann::json& aResult, std::string& aError );

/// Capture what the canvas currently shows.  Works with the accelerated (OpenGL) backend by
/// reading the GAL's frame buffer; falls back to a window grab for the fallback backend.
bool CanvasScreenshot( EDA_DRAW_PANEL_GAL* aCanvas, nlohmann::json& aResult, std::string& aError );

/// Round to a fixed number of decimals so JSON coordinates read as millimetres, not noise.
double Round( double aValue, int aDecimals = 4 );

/// Read a JSON file written by one of KiCad's report writers.
bool ReadJsonFile( const std::string& aPath, nlohmann::json& aJson, std::string& aError );

/// A unique temporary path for a report this process writes and reads back.
std::string TempReportPath( const std::string& aStem, const std::string& aExtension );

/**
 * Compress an array of DRC/ERC violations (the "violations" entries of KiCad's JSON reports)
 * into { count, by_type: {type: n}, examples: [...] } with at most aMaxExamples examples per
 * type, each carrying type, severity, description, the first item's position in report units
 * and the item descriptions.  Big enough to act on, small enough to read.
 */
nlohmann::json SummarizeViolations( const nlohmann::json& aViolations, int aMaxExamples );

/// Lower-case copy for case-insensitive matching.
std::string Lowercase( std::string aText );
} // namespace MCP_TOOLS

#endif // KICAD_MCP_TOOLS_COMMON_H
