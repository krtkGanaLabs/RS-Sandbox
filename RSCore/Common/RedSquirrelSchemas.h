#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// The schemas of everything RedSquirrel keeps or exports as a file, under one generic name ("rs-schema/<kind>"), so an
	// agent can fetch one (rs schema get <kind>, or the MCP tool schema) and know exactly what to return. Built into the
	// binary, written to UserData/schema on start and copied to docs/schema in the repository.
	struct SchemaKind
	{
		std::string name;                   // "settings"
		std::string file;                   // "settings.schema.json"; the flow XML has "flow.xsd"
		std::string description;
		std::vector<std::string> usedBy;    // the files that follow it
	};

	constexpr int kSchemaSetVersion = 1;   // raised whenever a schema changes, so older copies on disk are replaced

	const std::vector<SchemaKind>& SchemaKinds();
	const SchemaKind* FindSchemaKind(const std::string& name);
	// "rs-schema/settings.schema.json": what a file names in its "$schema".
	std::string SchemaId(const std::string& kind);
	// The schema file's text (JSON Schema draft 2020-12, or XSD for the flow); nothing for an unknown kind.
	std::optional<std::string> SchemaText(const std::string& kind);
	// index.json: every kind with its file, description and the files that use it, plus what is kept elsewhere and why.
	std::string SchemaIndexJson();
	// Writes index.json and every schema into the folder where one is missing or older. force writes them all.
	// Returns the files written.
	std::vector<std::filesystem::path> WriteSchemaFolder(const std::filesystem::path& folder, bool force = false);

	// A small check without a validator library: the "required" keys of the schema (and of the objects, arrays and
	// "$defs" references below it) that the document lacks, as JSON pointers ("/settings", "/findings/0/path").
	std::vector<std::string> MissingRequiredKeys(const nlohmann::json& schema, const nlohmann::json& document);
}
