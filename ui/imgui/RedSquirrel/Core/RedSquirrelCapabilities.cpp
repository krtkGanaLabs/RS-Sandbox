#include "RedSquirrelCapabilities.h"

#include <atomic>
#include <string>

#include "RedSquirrelAppSettings.h"
#include "RSCore.h"

namespace redsquirrel
{
	namespace
	{
		std::atomic<ModelMode> currentMode{ ModelMode::Offline };   // read from any thread, set on the UI thread
	}

	ModelMode RedSquirrelCapabilities::Mode()
	{
		return currentMode.load(std::memory_order_acquire);
	}

	void RedSquirrelCapabilities::Load()
	{
		// For now RedSquirrel always starts offline, whatever was saved (owner, 2026-11-17); tests and stand-ins may still switch.
		currentMode.store(ModelMode::Offline, std::memory_order_release);
	}

	void RedSquirrelCapabilities::SetMode(ModelMode mode)
	{
		currentMode.store(mode, std::memory_order_release);
		if (RSCore::Instance().IsRunning())
			WriteSetting(RSCore::Instance().AppConfig(), "model_mode", Name(mode));
	}

	bool RedSquirrelCapabilities::ChatPanel()
	{
		return true;
	}

	FeatureState RedSquirrelCapabilities::Check(Feature feature)
	{
		const bool inBuild = (feature == Feature::RemoteProviders ? (kBuildModels && kBuildRemote) : kBuildModels);
		if (Mode() == ModelMode::Offline)
			return { false, kReasonPhaseOne };
		if (!inBuild)
			return { false, kReasonNotInBuild };
		return { true, "" };
	}

	bool RedSquirrelCapabilities::Chat()
	{
		// Offline, Ask answers from the index (meaning search, cards) and "Ask about" becomes Copy to agent.
		return Check(Feature::Chat).allowed;
	}

	bool RedSquirrelCapabilities::Flows()
	{
		return true;
	}

	bool RedSquirrelCapabilities::ModelFlows()
	{
		return true;   // the chains with a model step are always listed; Check(Feature::ModelChains) greys their Run
	}

	bool RedSquirrelCapabilities::ModelSettings()
	{
		return true;   // the pages are always listed; Check(Feature::ModelSettings) greys them
	}

	bool RedSquirrelCapabilities::Handoff()
	{
		return (Mode() == ModelMode::Offline);
	}

	const char* RedSquirrelCapabilities::Name(ModelMode mode)
	{
		return mode == ModelMode::Connected ? "connected" : "offline";
	}

	std::string RedSquirrelCapabilities::Setting(const std::string& key)
	{
		return (RSCore::Instance().IsRunning() ? ReadSetting(RSCore::Instance().AppConfig(), key) : std::string());
	}

	void RedSquirrelCapabilities::SetSetting(const std::string& key, const std::string& value)
	{
		if (RSCore::Instance().IsRunning())
			WriteSetting(RSCore::Instance().AppConfig(), key, value);
	}
}
