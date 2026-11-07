#include "RedSquirrelPythonRuntime.h"

#include <cstdlib>
#include <filesystem>
#include <string>

#include <pybind11/embed.h>

namespace py = pybind11;

namespace redsquirrel
{
	namespace
	{
		std::filesystem::path SourceFolder()
		{
			// REDSQUIRREL_SRC overrides the source tree the build points at.
			if (const char* custom = std::getenv("REDSQUIRREL_SRC"); custom != nullptr && *custom != '\0')
				return custom;
			return REDSQUIRREL_PYTHON_SRC;
		}
	}

	RedSquirrelPythonRuntime::RedSquirrelPythonRuntime()
	{
		if (!Py_IsInitialized())
		{
			py::initialize_interpreter();
			startedHere = true;
		}
		{
			py::gil_scoped_acquire gil;
			py::list path = py::module_::import("sys").attr("path");
			const py::str source(SourceFolder().string());
			if (!path.contains(source))
				path.insert(0, source);
		}
		if (startedHere)
			savedThread = PyEval_SaveThread();   // the bridge worker takes the GIL per job
	}

	RedSquirrelPythonRuntime::~RedSquirrelPythonRuntime()
	{
		if (!startedHere)
			return;
		PyEval_RestoreThread(static_cast<PyThreadState*>(savedThread));
		py::finalize_interpreter();
	}
}
