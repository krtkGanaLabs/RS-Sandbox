#pragma once
//
// Key and value settings of the machine.
// Module: common
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <map>
#include <string>
#include <optional>

namespace mach
{
class Config
{
public:
	// Stores a value.
	void Set(const std::string& key, const std::string& value);
	// Returns the value of a key, if there is one.
	std::optional<std::string> Get(const std::string& key) const;
	// A numeric value, or the fallback.
	double GetNumber(const std::string& key, double fallback) const;
	// True when the key is stored.
	bool Has(const std::string& key) const;
	// Reads one 'key = value' line.
	bool Parse(const std::string& line);
	// Number of stored keys.
	std::size_t Size() const;

private:
	std::map<std::string, std::string> mValues;
};
}
