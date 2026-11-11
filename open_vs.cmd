@echo off
rem Opens this folder's RedSquirrel solution: only RedSquirrel's targets, RedSquirrelApp as startup.
rem Writes the solution first when it is missing, so a freshly copied version opens with one double-click.
setlocal
cd /d "%~dp0"
if not exist "out\vs-standalone\RedSquirrel.sln" call tools\solutions.cmd || exit /b 1
rem Folder View users: hide third-party and build folders from the startup list.
if not exist ".vs" mkdir ".vs"
if not exist ".vs\VSWorkspaceSettings.json" (echo {"ExcludedFolders": ["third_party", "out", "beta", "gamma", "theta", "think"]}) > ".vs\VSWorkspaceSettings.json"
start "" "out\vs-standalone\RedSquirrel.sln"
endlocal
