#include "FlowPanel.h"

namespace mach
{
// The flow to display.
void FlowPanel::Show(const ProcessFlow* flow)
{
	mFlow = flow;
}

// Text such as '2 of 5'.
std::string FlowPanel::Progress() const
{
	if (!mFlow)
		return {};
	return std::to_string(mFlow->CurrentIndex()) + " of " + std::to_string(mFlow->StepCount());
}

// True when all steps ran.
bool FlowPanel::Finished() const
{
	return (mFlow && mFlow->CurrentIndex() >= mFlow->StepCount());
}

// True when a flow is shown.
bool FlowPanel::Visible() const
{
	return (mFlow != nullptr);
}

// Progress in percent.
int FlowPanel::Percent() const
{
	if (!mFlow || mFlow->StepCount() == 0)
		return 0;
	return static_cast<int>(100 * mFlow->CurrentIndex() / mFlow->StepCount());
}
}
