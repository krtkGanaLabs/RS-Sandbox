# RedSquirrel ImGui front end

`main.cpp` opens a GLFW and OpenGL 3 window (as APACE does), so the app builds on Windows, Linux and macOS. `RedSquirrelBridge` starts RSCore and answers the panels'
requests on one worker thread; the UI takes the answers once per frame with `PollEvents()`. The chat
talks to RSCore directly through `RedSquirrelCoreSession` (flow runs, events, notes, approvals).

Needs: Dear ImGui (docking branch) and nlohmann/json, both found in `../../third_party`, SQLite
(`-DSQLITE_DIR`) and GLFW (`third_party/glfw` or `-DGLFW_DIR`, e.g. APACE's copy). Build commands are in the repository's README.
