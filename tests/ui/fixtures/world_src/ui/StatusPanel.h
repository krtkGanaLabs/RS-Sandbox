#pragma once
//
// Shows the machine state as text rows.
// Module: ui
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <string>
#include <vector>
#include "../common/Logger.h"

namespace mach
{
class StatusPanel
{
public:
	// Source of the last messages.
	void SetLog(Logger* log);
	// Writes one status row.
	void SetRow(std::size_t index, const std::string& text);
	// All rows as one text.
	std::string Render() const;
	// Number of rows.
	std::size_t RowCount() const;
	// Removes the rows.
	void Clear();

private:
	std::vector<std::string> mRows;
	Logger* mLog = nullptr;
};
}
