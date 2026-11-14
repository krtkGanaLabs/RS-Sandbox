#include "Recipe.h"

namespace mach
{
// Name of the recipe.
void Recipe::SetName(const std::string& name)
{
	mName = name;
}

// Appends a step to the recipe.
void Recipe::AddStep(const std::string& stepName)
{
	mStepNames.push_back(stepName);
}

// The steps in order.
const std::vector<std::string>& Recipe::StepNames() const
{
	return mStepNames;
}

// Recipe values such as the pressure.
Config& Recipe::Settings()
{
	return mSettings;
}

// Reads steps and settings from text lines.
bool Recipe::Load(const std::vector<std::string>& lines)
{
	for (const std::string& line : lines)
	{
		if (line.rfind("step ", 0) == 0)
			AddStep(line.substr(5));
		else if (!mSettings.Parse(line))
			return false;
	}
	return !mStepNames.empty();
}

// The recipe name.
const std::string& Recipe::Name() const
{
	return mName;
}
}
