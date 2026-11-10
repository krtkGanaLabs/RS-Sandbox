@echo off
rem Writes the two Visual Studio solutions from CMakePresets.json:
rem   out\vs-standalone\RedSquirrel.sln   RedSquirrel's own libraries (third_party)
rem   out\vs-apace\RedSquirrel.sln        ImGui, GLFW and SQLite from APACE next to this folder
rem Uses the CMake that comes with Visual Studio 2022, so nothing else needs installing. Run it again after
rem pulling changes that add or remove files.
setlocal
cd /d "%~dp0.."
set "CMAKE="
for /d %%E in ("%ProgramFiles%\Microsoft Visual Studio\2022\*") do (
  if exist "%%~E\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" set "CMAKE=%%~E\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
)
if not defined CMAKE (
  where cmake >nul 2>nul && set "CMAKE=cmake"
)
if not defined CMAKE (
  echo CMake not found: install "C++ CMake tools for Windows" in the Visual Studio Installer.
  exit /b 1
)
echo Standalone solution...
"%CMAKE%" --preset vs-standalone || exit /b 1
if exist "..\APACE\ExternalLibraries\src" (
  echo With-APACE solution...
  "%CMAKE%" --preset vs-apace || exit /b 1
) else (
  echo No APACE next to this folder: only the standalone solution was written.
)
echo.
echo Open out\vs-standalone\RedSquirrel.sln or out\vs-apace\RedSquirrel.sln, set RedSquirrelApp as the startup project, F5.
endlocal
