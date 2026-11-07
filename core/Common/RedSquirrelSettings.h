#pragma once

#include <filesystem>

namespace redsquirrel
{
	struct StorageSettings
	{
		std::filesystem::path databaseFile;   // created with its folder on first start
	};

	struct CoreSettings
	{
		StorageSettings storage;
	};
}
