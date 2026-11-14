#include "Config.h"

namespace mach
{
// Stores a value.
void Config::Set(const std::string& key, const std::string& value)
{
	mValues[key] = value;
}

// Returns the value of a key, if there is one.
std::optional<std::string> Config::Get(const std::string& key) const
{
	const auto found = mValues.find(key);
	if (found == mValues.end())
		return std::nullopt;
	return found->second;
}

// A numeric value, or the fallback.
double Config::GetNumber(const std::string& key, double fallback) const
{
	const auto text = Get(key);
	if (!text)
		return fallback;
	return std::stod(*text);
}

// True when the key is stored.
bool Config::Has(const std::string& key) const
{
	return (mValues.count(key) > 0);
}

// Reads one 'key = value' line.
bool Config::Parse(const std::string& line)
{
	const std::size_t split = line.find('=');
	if (split == std::string::npos)
		return false;
	Set(line.substr(0, split), line.substr(split + 1));
	return true;
}

// Number of stored keys.
std::size_t Config::Size() const
{
	return mValues.size();
}
}
