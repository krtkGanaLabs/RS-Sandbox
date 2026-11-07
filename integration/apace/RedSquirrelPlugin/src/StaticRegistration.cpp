// Nothing references this file, so the plugin library must be linked with /WHOLEARCHIVE.
#include <memory>

#include <PluginManager/StaticPluginRegistry.h>

#include "RedSquirrelPlugin.h"

namespace
{
	const bool registered = StaticPluginRegistry::Add([] { return std::make_unique<RedSquirrelPlugin>(); });
}
