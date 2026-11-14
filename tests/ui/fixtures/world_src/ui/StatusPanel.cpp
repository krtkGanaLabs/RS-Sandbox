#include "StatusPanel.h"

namespace mach
{
// Source of the last messages.
void StatusPanel::SetLog(Logger* log)
{
	mLog = log;
}

// Writes one status row.
void StatusPanel::SetRow(std::size_t index, const std::string& text)
{
	if (index >= mRows.size())
		mRows.resize(index + 1);
	mRows[index] = text;
}

// All rows as one text.
std::string StatusPanel::Render() const
{
	std::string text;
	for (const std::string& row : mRows)
		text += row + "\n";
	return text;
}

// Number of rows.
std::size_t StatusPanel::RowCount() const
{
	return mRows.size();
}

// Removes the rows.
void StatusPanel::Clear()
{
	mRows.clear();
}
}
