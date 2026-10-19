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

#ifndef MCP_TOOLS_PCB_H
#define MCP_TOOLS_PCB_H

#include <functional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

class KICAD_MCP_SERVER;
class PCB_EDIT_FRAME;

/**
 * The board editor's MCP tools.  Constructed by PCB_EDIT_FRAME after its API handler and
 * destroyed before it, so every tool is registered exactly while the frame it acts on exists.
 *
 * These are the conveniences the generic kicad_api_call cannot give: a picture of the canvas,
 * a DRC run on the live board, positions in millimetres by reference designator, and the
 * "stage the unplaced parts beside the board" step of the AI-builds-then-I-route workflow.
 */
class MCP_TOOLS_PCB
{
public:
    MCP_TOOLS_PCB( PCB_EDIT_FRAME* aFrame );

    ~MCP_TOOLS_PCB();

private:
    using json = nlohmann::json;
    using RUNNER = std::function<bool( const json&, json&, std::string& )>;

    KICAD_MCP_SERVER* server() const;

    void add( const std::string& aName, const std::string& aDescription, const json& aSchema,
              RUNNER aRun );

    bool screenshot( const json& aArgs, json& aResult, std::string& aError );
    bool summary( const json& aArgs, json& aResult, std::string& aError );
    bool footprints( const json& aArgs, json& aResult, std::string& aError );
    bool place( const json& aArgs, json& aResult, std::string& aError );
    bool stage( const json& aArgs, json& aResult, std::string& aError );
    bool runDrc( const json& aArgs, json& aResult, std::string& aError );
    bool searchFootprints( const json& aArgs, json& aResult, std::string& aError );

    PCB_EDIT_FRAME*          m_frame;
    std::vector<std::string> m_names;
};

#endif // MCP_TOOLS_PCB_H
