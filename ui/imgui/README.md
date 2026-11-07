# RedSquirrel ImGui front end

`main.cpp` owns the Win32/D3D11 frame loop. `RedSquirrelBridge` starts RSCore and answers the panels'
requests on one worker thread; the UI takes the answers once per frame with `PollEvents()`. The chat
talks to RSCore directly through `RedSquirrelCoreSession` (flow runs, events, notes, approvals).

Needs: Dear ImGui (docking branch) and nlohmann/json, both found in `../../third_party`, plus SQLite
(`-DSQLITE_DIR`). Build commands are in the repository's README.
