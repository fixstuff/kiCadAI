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

#include <api/mcp_proto_json.h>

#include <set>

#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>
#include <google/protobuf/util/json_util.h>

using nlohmann::json;
using google::protobuf::Descriptor;
using google::protobuf::DescriptorPool;
using google::protobuf::EnumDescriptor;
using google::protobuf::FieldDescriptor;
using google::protobuf::Message;
using google::protobuf::MessageFactory;


const Descriptor* MCP_PROTO_JSON::FindType( const std::string& aFullName )
{
    return DescriptorPool::generated_pool()->FindMessageTypeByName( aFullName );
}


std::unique_ptr<Message> MCP_PROTO_JSON::NewMessage( const Descriptor* aType )
{
    if( !aType )
        return nullptr;

    const Message* prototype = MessageFactory::generated_factory()->GetPrototype( aType );

    if( !prototype )
        return nullptr;

    return std::unique_ptr<Message>( prototype->New() );
}


std::string MCP_PROTO_JSON::ResolveType( const std::string& aName,
                                         const std::vector<std::string>& aCandidates,
                                         std::string& aError )
{
    if( aName.empty() )
    {
        aError = "no type given";
        return "";
    }

    std::vector<std::string> matches;

    for( const std::string& candidate : aCandidates )
    {
        if( candidate == aName )
            return candidate;

        // A suffix match must land on a name boundary: "Items" must not match "GetItems".
        if( candidate.size() > aName.size()
            && candidate.compare( candidate.size() - aName.size(), aName.size(), aName ) == 0
            && candidate[candidate.size() - aName.size() - 1] == '.' )
        {
            matches.push_back( candidate );
        }
    }

    if( matches.size() == 1 )
        return matches.front();

    if( matches.empty() )
    {
        aError = "no API request type named '" + aName
                 + "' is handled by this KiCad instance (see kicad_api_list; some types only "
                   "exist while a board or schematic editor is open)";
        return "";
    }

    aError = "'" + aName + "' is ambiguous:";

    for( const std::string& match : matches )
        aError += " " + match;

    return "";
}


bool MCP_PROTO_JSON::JsonToMessage( const json& aJson, Message& aMessage, std::string& aError )
{
    if( !aJson.is_object() )
    {
        aError = "the request must be a JSON object";
        return false;
    }

    google::protobuf::util::JsonParseOptions options;
    options.ignore_unknown_fields = false;
    options.case_insensitive_enum_parsing = true;

    google::protobuf::util::Status status =
            google::protobuf::util::JsonStringToMessage( aJson.dump(), &aMessage, options );

    if( !status.ok() )
    {
        aError = "request does not fit " + aMessage.GetTypeName() + ": " + status.ToString();
        return false;
    }

    return true;
}


bool MCP_PROTO_JSON::MessageToJson( const Message& aMessage, json& aJson, std::string& aError )
{
    google::protobuf::util::JsonPrintOptions options;
    options.preserve_proto_field_names = true;
    options.always_print_enums_as_ints = false;
    options.add_whitespace = false;

    std::string                     out;
    google::protobuf::util::Status status =
            google::protobuf::util::MessageToJsonString( aMessage, &out, options );

    if( !status.ok() )
    {
        aError = "could not encode " + aMessage.GetTypeName() + " as JSON: " + status.ToString();
        return false;
    }

    aJson = json::parse( out, nullptr, false );

    if( aJson.is_discarded() )
    {
        aError = "protobuf produced JSON that does not parse for " + aMessage.GetTypeName();
        return false;
    }

    return true;
}


static json schemaForMessage( const Descriptor* aType, int aDepth, std::set<std::string>& aStack );


static json schemaForField( const FieldDescriptor* aField, int aDepth, std::set<std::string>& aStack )
{
    json schema;

    switch( aField->cpp_type() )
    {
    case FieldDescriptor::CPPTYPE_INT32:
    case FieldDescriptor::CPPTYPE_UINT32:
        schema["type"] = "integer";
        break;

    case FieldDescriptor::CPPTYPE_INT64:
    case FieldDescriptor::CPPTYPE_UINT64:
        schema["type"] = json::array( { "integer", "string" } );
        schema["description"] = "64-bit integer (returned as a decimal string)";
        break;

    case FieldDescriptor::CPPTYPE_DOUBLE:
    case FieldDescriptor::CPPTYPE_FLOAT:
        schema["type"] = "number";
        break;

    case FieldDescriptor::CPPTYPE_BOOL:
        schema["type"] = "boolean";
        break;

    case FieldDescriptor::CPPTYPE_STRING:
        schema["type"] = "string";

        if( aField->type() == FieldDescriptor::TYPE_BYTES )
            schema["description"] = "bytes, base64";

        break;

    case FieldDescriptor::CPPTYPE_ENUM:
    {
        const EnumDescriptor* e = aField->enum_type();
        json                  values = json::array();

        for( int i = 0; i < e->value_count(); ++i )
            values.push_back( e->value( i )->name() );

        schema["type"] = "string";
        schema["enum"] = values;
        schema["description"] = e->full_name();
        break;
    }

    case FieldDescriptor::CPPTYPE_MESSAGE:
    {
        const Descriptor* m = aField->message_type();
        const std::string full = m->full_name();

        if( full == "google.protobuf.Any" )
        {
            schema["type"] = "object";
            schema["description"] = "protobuf Any: an object carrying \"@type\": "
                                    "\"type.googleapis.com/<full message name>\" plus that "
                                    "message's fields";
        }
        else if( full == "google.protobuf.Empty" )
        {
            schema["type"] = "object";
            schema["additionalProperties"] = false;
        }
        else if( full == "google.protobuf.FieldMask" )
        {
            schema["type"] = "object";
            schema["properties"] = { { "paths", { { "type", "array" },
                                                  { "items", { { "type", "string" } } } } } };
        }
        else if( full == "google.protobuf.Timestamp" || full == "google.protobuf.Duration" )
        {
            schema["type"] = "string";
            schema["description"] = full;
        }
        else if( full.rfind( "google.protobuf.", 0 ) == 0 && full.size() > 5
                 && full.compare( full.size() - 5, 5, "Value" ) == 0 )
        {
            // Wrapper types carry a bare scalar in JSON
            if( full == "google.protobuf.BoolValue" )
                schema["type"] = "boolean";
            else if( full == "google.protobuf.StringValue" || full == "google.protobuf.BytesValue" )
                schema["type"] = "string";
            else if( full == "google.protobuf.Int64Value" || full == "google.protobuf.UInt64Value" )
                schema["type"] = json::array( { "integer", "string" } );
            else if( full == "google.protobuf.DoubleValue" || full == "google.protobuf.FloatValue" )
                schema["type"] = "number";
            else
                schema["type"] = "integer";
        }
        else
        {
            schema = schemaForMessage( m, aDepth - 1, aStack );
        }

        break;
    }
    }

    if( aField->is_map() )
    {
        const Descriptor* entry = aField->message_type();
        json              value = schemaForField( entry->FindFieldByName( "value" ), aDepth, aStack );

        schema = json{ { "type", "object" }, { "additionalProperties", value } };
    }
    else if( aField->is_repeated() )
    {
        schema = json{ { "type", "array" }, { "items", schema } };
    }

    if( aField->containing_oneof() )
    {
        std::string note = "one of '" + aField->containing_oneof()->name() + "'";
        schema["description"] = schema.contains( "description" )
                                        ? schema["description"].get<std::string>() + "; " + note
                                        : note;
    }

    return schema;
}


static json schemaForMessage( const Descriptor* aType, int aDepth, std::set<std::string>& aStack )
{
    json schema = { { "type", "object" }, { "title", aType->full_name() } };

    if( aDepth <= 0 || aStack.count( aType->full_name() ) )
    {
        schema["description"] = aType->full_name() + " (nested too deep to expand; ask "
                                                     "kicad_api_schema for it by name)";
        return schema;
    }

    aStack.insert( aType->full_name() );

    json properties = json::object();

    for( int i = 0; i < aType->field_count(); ++i )
    {
        const FieldDescriptor* field = aType->field( i );
        properties[field->name()] = schemaForField( field, aDepth, aStack );
    }

    aStack.erase( aType->full_name() );

    schema["properties"] = properties;
    schema["additionalProperties"] = false;
    return schema;
}


json MCP_PROTO_JSON::SchemaFor( const Descriptor* aType, int aMaxDepth )
{
    if( !aType )
        return json{ { "type", "object" }, { "description", "unknown type" } };

    std::set<std::string> stack;
    return schemaForMessage( aType, aMaxDepth, stack );
}
