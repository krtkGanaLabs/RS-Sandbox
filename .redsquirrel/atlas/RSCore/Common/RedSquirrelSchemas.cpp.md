---
source: RSCore/Common/RedSquirrelSchemas.cpp
sha256: 8b3478d7b4e58d812d1940ab338632317324f3b63e4872733571f0d77858901c
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelSchemas.cpp
**In one line:** Holds the built-in schemas for every file RedSquirrel keeps or exports, and writes them to a folder.

## How it works
- `SchemaKinds` is a fixed table: each kind has a name, a file name, a description and the files that use it.
- `SchemaText` returns the text of one schema. Most come from the embedded table; `flow-nodes`, `flow-conditions` and `test-steps` are built separately.
- `SchemaIndexJson` writes the index that lists every kind, its file and the files that use it.
- `WriteSchemaFolder` writes `index.json` and each schema into a folder. It skips a file that is the same text or was written by a newer version, unless `force` is set. Writes are atomic.
- `MissingRequiredKeys` checks the "required" keys of a schema against a document, following `` references. It is a small check, not a full validator.
- `kSchemaSetVersion` marks the set. Raising it lets older copies on disk be replaced.

## Who uses it
- `RSCore/Common/RedSquirrelUserData.cpp` -> `WriteSchemaFolder` writes the schema folder into the user data.
- `RSCore/Command/RedSquirrelSettingsCommands.cpp` -> `SchemaIndexJson` and `SchemaText` for the schema command.
- `RSCore/Cli/RedSquirrelCliMain.cpp` -> `SchemaIndexJson`, `SchemaText` and `WriteSchemaFolder` for the `rs schema` command.

## Watch out for
- The version check in `WriteSchemaFolder` relies on `VersionOf` reading the version from the text. A schema text without a version breaks that comparison.
- Raise `kSchemaSetVersion` whenever a schema changes, or older copies on disk stay in place.
- `SchemaKinds` names the files that use each schema. Renaming a file there breaks the link for anyone who reads the index.
- The settings schema must never list a secret. Its description says so.
