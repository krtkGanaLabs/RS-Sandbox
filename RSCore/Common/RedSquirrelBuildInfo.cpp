#include "RedSquirrelBuildInfo.h"

// The same placeholder switches as RedSquirrelCapabilities.h (models and remote providers); the real flags will replace both places.
#ifndef REDSQUIRREL_BUILD_MODELS
#define REDSQUIRREL_BUILD_MODELS 1
#endif
#ifndef REDSQUIRREL_BUILD_REMOTE
#define REDSQUIRREL_BUILD_REMOTE 1
#endif

namespace redsquirrel
{
	std::string BuildFeaturesText(const std::string& runtimeMode, bool scriptsAllowed)
	{
		const char* const mcpServer =
#ifdef REDSQUIRREL_WITH_MCP_SERVER
			"ON";
#else
			"OFF";
#endif
		// ON only when the reader is really built in (the option is ON and the WebView2 SDK was found).
		const char* const adoReader =
#ifdef RS_HAVE_WEBVIEW2
			"ON";
#else
			"OFF";
#endif
		std::string text = "Build features\n";
		text += std::string("  REDSQUIRREL_WITH_MCP_SERVER: ") + mcpServer + "\n";
		text += std::string("  REDSQUIRREL_WITH_ADO_READER: ") + adoReader + "\n";
		text += std::string("  REDSQUIRREL_BUILD_MODELS: ") + ((REDSQUIRREL_BUILD_MODELS != 0) ? "1" : "0") + "\n";
		text += std::string("  REDSQUIRREL_BUILD_REMOTE: ") + ((REDSQUIRREL_BUILD_REMOTE != 0) ? "1" : "0") + "\n";
		text += "Runtime mode: " + runtimeMode + "\n";
		text += std::string("Allow scripts: ") + (scriptsAllowed ? "on" : "off") + "\n";
		text += "Listening ports: none (RedSquirrel opens no port; MCP, when built in, uses standard input/output)";
		return text;
	}
}
