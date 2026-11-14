#pragma once
//
// A named list of steps and its settings.
// Module: process
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <string>
#include <vector>
#include "../common/Config.h"

namespace mach
{
class Recipe
{
public:
	// Name of the recipe.
	void SetName(const std::string& name);
	// Appends a step to the recipe.
	void AddStep(const std::string& stepName);
	// The steps in order.
	const std::vector<std::string>& StepNames() const;
	// Recipe values such as the pressure.
	Config& Settings();
	// Reads steps and settings from text lines.
	bool Load(const std::vector<std::string>& lines);
	// The recipe name.
	const std::string& Name() const;

private:
	std::string mName;
	std::vector<std::string> mStepNames;
	Config mSettings;
};
}
