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

#ifndef MCP_TOOLS_SCH_H
#define MCP_TOOLS_SCH_H

#include <functional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

class KICAD_MCP_SERVER;
class SCH_EDIT_FRAME;

/**
 * The schematic editor's MCP tools, registered for as long as the SCH_EDIT_FRAME exists:
 * a picture of the canvas, the symbol inventory across the hierarchy, an ERC run on the live
 * schematic, and symbol library search.
 */
class MCP_TOOLS_SCH
{
public:
    MCP_TOOLS_SCH( SCH_EDIT_FRAME* aFrame );

    ~MCP_TOOLS_SCH();

private:
    using json = nlohmann::json;
    using RUNNER = std::function<bool( const json&, json&, std::string& )>;

    KICAD_MCP_SERVER* server() const;

    void add( const std::string& aName, const std::string& aDescription, const json& aSchema,
              RUNNER aRun );

    bool screenshot( const json& aArgs, json& aResult, std::string& aError );
    bool symbols( const json& aArgs, json& aResult, std::string& aError );
    bool runErc( const json& aArgs, json& aResult, std::string& aError );
    bool searchSymbols( const json& aArgs, json& aResult, std::string& aError );
    bool placeSymbol( const json& aArgs, json& aResult, std::string& aError );
    bool clearSheet( const json& aArgs, json& aResult, std::string& aError );

    SCH_EDIT_FRAME*          m_frame;
    std::vector<std::string> m_names;
};

#endif // MCP_TOOLS_SCH_H
