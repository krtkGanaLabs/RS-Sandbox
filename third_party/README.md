# Third-party sources

Kept in the repository, so nothing is downloaded at build time (the build machines sit behind a proxy).

| Folder | Version | Used for |
|---|---|---|
| `tree-sitter/lib` | 0.25.3 | parsing C/C++ (C API) |
| `tree-sitter-cpp/src` | 0.23.4 | the C++ grammar |
| `tinyxml2` | 10.0.0 | .vcxproj/.filters and XML layouts |
| `googletest` | 1.15.2 | unit tests |
| `nlohmann/json.hpp` | 3.x | JSON |
| `glfw` | 3.3 or later | the standalone window (as in APACE); not in git, put the GLFW source here or set `GLFW_DIR` to APACE's copy |
| `imgui` | docking branch | the UI; not in git, clone it here or set `IMGUI_DIR` |
| `sqlite` | 3.50.4 amalgamation | the database; not in git (9 MB). Put `sqlite3.c` and `sqlite3.h` from the "amalgamation" zip on sqlite.org here and pass `-DSQLITE_DIR=<this folder>`; inside APACE use the copy in its ExternalLibraries |

To update one, replace its folder with the same parts of the new release and change the version here.
