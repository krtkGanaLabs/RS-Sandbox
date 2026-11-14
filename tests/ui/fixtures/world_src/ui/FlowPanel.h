#pragma once
//
// Displays the progress of a process flow.
// Module: ui
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <string>
#include "../process/ProcessFlow.h"

namespace mach
{
class FlowPanel
{
public:
	// The flow to display.
	void Show(const ProcessFlow* flow);
	// Text such as '2 of 5'.
	std::string Progress() const;
	// True when all steps ran.
	bool Finished() const;
	// True when a flow is shown.
	bool Visible() const;
	// Progress in percent.
	int Percent() const;

private:
	const ProcessFlow* mFlow = nullptr;
};
}
