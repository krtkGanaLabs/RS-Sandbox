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
		const std::string saved = RSCore::Instance().IsRunning() ? ReadSetting(RSCore::Instance().AppConfig(), "model_mode") : std::string();
		currentMode.store(saved == "connected" ? ModelMode::Connected : ModelMode::Offline, std::memory_order_release);
	}

	void RedSquirrelCapabilities::SetMode(ModelMode mode)
	{
		currentMode.store(mode, std::memory_order_release);
		if (RSCore::Instance().IsRunning())
			WriteSetting(RSCore::Instance().AppConfig(), "model_mode", Name(mode));
	}

	bool RedSquirrelCapabilities::Chat()
	{
		return (Mode() == ModelMode::Connected);
	}

	bool RedSquirrelCapabilities::Flows()
	{
		return (Mode() == ModelMode::Connected);
	}

	bool RedSquirrelCapabilities::ModelSettings()
	{
		return (Mode() == ModelMode::Connected);
	}

	bool RedSquirrelCapabilities::Handoff()
	{
		return (Mode() == ModelMode::Offline);
	}

	const char* RedSquirrelCapabilities::Name(ModelMode mode)
	{
		return mode == ModelMode::Connected ? "connected" : "offline";
	}
}
