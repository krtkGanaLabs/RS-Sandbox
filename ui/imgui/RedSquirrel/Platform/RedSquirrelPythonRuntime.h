#pragma once

namespace redsquirrel
{
	// Embedded Python for RedSquirrel. Starts the interpreter only if the host has not, puts
	// RedSquirrel's source folder on sys.path, and leaves the GIL free for the bridge worker.
	// Declare it before the bridge so it outlives it. One per process; UI thread.
	class RedSquirrelPythonRuntime
	{
	public:
		RedSquirrelPythonRuntime();
		~RedSquirrelPythonRuntime();
		RedSquirrelPythonRuntime(const RedSquirrelPythonRuntime&) = delete;
		RedSquirrelPythonRuntime& operator=(const RedSquirrelPythonRuntime&) = delete;

	private:
		bool startedHere = false;
		void* savedThread = nullptr;   // PyThreadState*, kept opaque so callers need no Python headers
	};
}
