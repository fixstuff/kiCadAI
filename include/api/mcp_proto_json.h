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

#ifndef KICAD_MCP_PROTO_JSON_H
#define KICAD_MCP_PROTO_JSON_H

#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <kicommon.h>

namespace google::protobuf
{
class Descriptor;
class Message;
}

/**
 * The bridge between the IPC API's protobuf messages and the JSON an MCP client speaks.
 *
 * Every request type the API handlers register is reachable by name through the generated
 * descriptor pool, so the MCP layer can build a request of any type from JSON, hand it to the
 * same handler the IPC socket would, and turn the response back into JSON, with no per-type code.
 * The JSON field names are the .proto names (snake_case) so the proto files read as the docs.
 */
namespace MCP_PROTO_JSON
{
/// Look a message type up by its full name (e.g. "kiapi.board.commands.GetItems").
KICOMMON_API const google::protobuf::Descriptor* FindType( const std::string& aFullName );

/// A fresh, empty message of the given type; nullptr if the type is unknown.
KICOMMON_API std::unique_ptr<google::protobuf::Message> NewMessage( const google::protobuf::Descriptor* aType );

/**
 * Resolve a name a client typed against the list of full type names the server handles.
 * Accepts the full name, or a suffix such as "GetItems" or "commands.GetItems" when that suffix
 * matches exactly one candidate.  Returns the full name, or an empty string with aError set.
 */
KICOMMON_API std::string ResolveType( const std::string& aName, const std::vector<std::string>& aCandidates,
                                      std::string& aError );

/// JSON object -> message.  Unknown fields are an error: a made-up field must fail loudly.
KICOMMON_API bool JsonToMessage( const nlohmann::json& aJson, google::protobuf::Message& aMessage,
                                 std::string& aError );

/// message -> JSON object, proto field names preserved.
KICOMMON_API bool MessageToJson( const google::protobuf::Message& aMessage, nlohmann::json& aJson,
                                 std::string& aError );

/**
 * A JSON Schema for a message type, derived from its descriptor: proto field names, enums as
 * string enums, 64-bit integers as integer-or-string (protobuf's JSON mapping carries them as
 * strings), google.protobuf.Any as an object with an "@type" key.  Recursion is cut at aMaxDepth.
 */
KICOMMON_API nlohmann::json SchemaFor( const google::protobuf::Descriptor* aType, int aMaxDepth = 6 );
} // namespace MCP_PROTO_JSON

#endif // KICAD_MCP_PROTO_JSON_H
