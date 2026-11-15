#pragma once

// tests.targeted on the real index: the call graph answers "which functions does this file define" and "who calls this function", the include
// edges answer "which files include this header". Read only; a query is short, but it opens the database, so call it from a Background lane.

#include <string>

#include "RedSquirrelAgentTools.h"
#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// The database must outlive the returned object's callbacks.
	TestImpactIndex AgentGraphTestImpact(Database& database, const std::string& repositoryId, double minConfidence = 0.4);
}
