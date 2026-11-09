#pragma once

// Recorded Azure DevOps replies for tests, the tour and trying the views without a network. Trimmed from
// real replies of the APACE project (only the fields the parsers read); the open comment thread and the
// stories named "Demo" are made up in the same shape.

#include "RedSquirrelAdo.h"

namespace redsquirrel::ado
{
	AdoTarget DemoTarget();          // AMICRA-DevOps / APACE / APACE
	AdoFetch DemoFetch();            // answers SyncOnce's addresses for DemoTarget; 404 for anything else
	AdoSnapshot DemoSnapshot();      // SyncOnce over DemoFetch
}
