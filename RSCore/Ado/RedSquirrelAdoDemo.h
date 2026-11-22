#pragma once

// Recorded Azure DevOps replies for tests, the tour and trying the views without a network: the shape of real replies
// (only the fields the parsers read) with invented people, organisation, ids and texts. Compiled in only with the
// CMake option REDSQUIRREL_DEMO_DATA (on for development, off for packages that leave the team). Reading a recorded folder
// is in RedSquirrelAdoRecorded.h and is always compiled in.

#include "RedSquirrelAdo.h"
#include "RedSquirrelAdoRecorded.h"   // DemoTarget

namespace redsquirrel::ado
{
	AdoFetch DemoFetch();            // answers SyncOnce's addresses for DemoTarget; 404 for anything else
	AdoSnapshot DemoSnapshot();      // SyncOnce over DemoFetch
}
