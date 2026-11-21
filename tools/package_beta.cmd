@echo off
rem Builds the Windows beta and zips it for colleagues who do not compile:
rem   out\beta\RedSquirrel_<version>-beta\       the app, rs.exe, the C++ runtime DLLs and docs\beta
rem   out\beta\RedSquirrel_<version>-beta.zip
rem Plain cmd on purpose: the laptops run PowerShell with AllSigned, so no .ps1 and no powershell -Command.
rem Before zipping, a privacy scan refuses the package when it holds a private word, a secret or a file that must stay
rem home (team rules, databases, UserData, logs, test cases). Run it from anywhere: it works from the repository root.
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0.."
set "ROOT=%CD%"

rem ---- 1. The version, from the one place the app reads it (RSCore\Common\RedSquirrelVersion.h). --------------------
rem The line is:  inline constexpr const char* kRedSquirrelVersion = "0.9.12";  so the 2nd token between quotes is it.
set "VERSION="
for /f tokens^=2^ delims^=^" %%V in ('findstr /c:"kRedSquirrelVersion =" "RSCore\Common\RedSquirrelVersion.h"') do set "VERSION=%%V"
if not defined VERSION (
  echo Could not read the version from RSCore\Common\RedSquirrelVersion.h.
  exit /b 1
)
set "NAME=RedSquirrel_%VERSION%-beta"
set "STAGE=%ROOT%\out\beta\%NAME%"
set "ZIP=%ROOT%\out\beta\%NAME%.zip"
echo Packaging %NAME%

rem ---- 2. The Visual Studio build environment (cl.exe, the runtime DLL folder), unless this is a developer prompt. ---
rem vswhere ships with every Visual Studio 2017+ installer; vcvars64 sets PATH, INCLUDE, LIB and VCToolsRedistDir.
if defined VCToolsRedistDir goto :haveVcvars
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
  echo Visual Studio 2022 with "Desktop development with C++" is needed: vswhere.exe was not found.
  exit /b 1
)
set "VSINSTALL="
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%I"
if not defined VSINSTALL (
  echo No Visual Studio with the C++ x64 tools was found.
  exit /b 1
)
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:haveVcvars

rem The presets use Ninja and cl.exe; Visual Studio brings its own CMake and Ninja, so nothing else needs installing.
where cmake >nul 2>nul || set "PATH=%VSINSTALL%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%PATH%"
where ninja >nul 2>nul || set "PATH=%VSINSTALL%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
where cmake >nul 2>nul || (echo CMake not found: install "C++ CMake tools for Windows" in the Visual Studio Installer. & exit /b 1)
where ninja >nul 2>nul || (echo Ninja not found: install "C++ CMake tools for Windows" in the Visual Studio Installer. & exit /b 1)

rem ---- 3. Configure and build x64 Release with the existing preset (CMakePresets.json: x64-release). ---------------
rem Its own build folder, so the day-to-day x64-release build keeps its settings: here the demo data is left out
rem (REDSQUIRREL_DEMO_DATA=OFF: no recorded Azure DevOps replies or stand-in samples in the programs; the views show
rem their empty states). Only the two programs colleagues run: the app and the command line (RedSquirrelCli, rs.exe).
set "BUILD=%ROOT%\out\build\x64-release-beta"
rem Phase I (offline): TestBench is left out, so the zip holds no code that can reach a machine (its ApaceLink speaks TCP
rem to an APACE host); the MCP server stays at its default OFF. Both come back only with IT approval in Phase II.
cmake --preset x64-release -B "%BUILD%" -DREDSQUIRREL_DEMO_DATA=OFF -DREDSQUIRREL_WITH_TESTBENCH=OFF -DREDSQUIRREL_WITH_MCP_SERVER=OFF -DREDSQUIRREL_WITH_APACE_LINK=OFF -DREDSQUIRREL_PHASE1=ON || exit /b 1
cmake --build "%BUILD%" --target RedSquirrelApp RedSquirrelCli || exit /b 1

rem Ninja puts each program in its own folder of the build tree; look for them rather than guess the layout.
set "APP="
set "CLI="
for /r "%BUILD%" %%F in (RedSquirrelApp.exe) do if exist "%%F" set "APP=%%F"
for /r "%BUILD%" %%F in (rs.exe) do if exist "%%F" set "CLI=%%F"
if not defined APP (echo RedSquirrelApp.exe was not built. & exit /b 1)
if not defined CLI (echo rs.exe was not built. & exit /b 1)

rem ---- 4. Stage a clean folder: an old stage could hold files from another build or a manual copy. -------------------
if exist "%STAGE%" rmdir /s /q "%STAGE%"
if exist "%ZIP%" del /q "%ZIP%"
mkdir "%STAGE%" || exit /b 1
mkdir "%STAGE%\docs" || exit /b 1
copy /y "%APP%" "%STAGE%\" >nul || exit /b 1
copy /y "%CLI%" "%STAGE%\" >nul || exit /b 1
rem The APACE link is never part of this package: it is configured OFF above, and its simulator must not be staged.
findstr /c:"REDSQUIRREL_WITH_APACE_LINK:BOOL=OFF" "%BUILD%\CMakeCache.txt" >nul || (echo The package build has the APACE link on. & exit /b 1)
if exist "%STAGE%\apace_simulator.exe" (echo apace_simulator.exe must not be in the package. & exit /b 1)

rem DLLs the build put next to either program (none today: the libraries are linked in, but a new dependency would be).
for %%D in ("%APP%" "%CLI%") do if exist "%%~dpD*.dll" copy /y "%%~dpD*.dll" "%STAGE%\" >nul

rem The C++ runtime, deployed next to the app: a laptop without the Visual C++ Redistributable still starts it.
rem VCToolsRedistDir comes from vcvars; the CRT folder is Microsoft.VC143.CRT for VS 2022 (any VC version is taken).
set "CRT="
for /d %%C in ("%VCToolsRedistDir%x64\Microsoft.VC*.CRT") do set "CRT=%%C"
if not defined CRT (echo The Visual C++ runtime folder was not found under "%VCToolsRedistDir%". & exit /b 1)
copy /y "%CRT%\msvcp140*.dll" "%STAGE%\" >nul || exit /b 1
copy /y "%CRT%\vcruntime140*.dll" "%STAGE%\" >nul || exit /b 1

rem Fonts, icons and the default settings are compiled into the app (ui\imgui\CMakeLists.txt, "Compiled-in assets"):
rem the first start writes UserData\settings.json itself, so there is no assets or config folder to copy.

rem The beta's own documents (QuickStart and anything else put in docs\beta).
if not exist "docs\beta\QuickStart.md" (echo docs\beta\QuickStart.md is missing. & exit /b 1)
copy /y "docs\beta\*" "%STAGE%\docs\" >nul || exit /b 1

rem What is in the package, for the person who unzips it and for the scan below. Relative paths only: the full stage
rem path would carry the builder's user folder into the zip (and could itself match a refused name in step 5a).
set "CONTENTS=%STAGE%\CONTENTS.txt"
rem Plain %%-expansion for the folder and the file (they are set before this block is read); the delayed !FILE:...!
rem cuts the stage prefix from each line, which needs delayed expansion inside the loop.
set "PREFIX=%STAGE%\"
setlocal EnableDelayedExpansion
(
  echo %NAME%
  echo.
  for /f "delims=" %%F in ('dir /s /b /a-d "%STAGE%"') do (
    set "FILE=%%F"
    echo !FILE:%PREFIX%=!
  )
) > "%CONTENTS%"
endlocal

rem ---- 5. Privacy scan of the staged folder, before anything is zipped. --------------------------------------------
set "HITS=%TEMP%\rs_beta_hits.txt"
if exist "%HITS%" del /q "%HITS%"

rem 5a. Files that must never leave this PC: team rules and notes (.redsquirrel\), databases, UserData, logs, test cases.
rem Read from CONTENTS.txt (paths relative to the package), so where the repository lives on this PC cannot match.
rem Program databases (.pdb) are refused too: they carry the build machine's paths.
findstr /i /r /c:"\.redsquirrel\\" /c:"\.db$" /c:"\.db-wal$" /c:"\.db-shm$" /c:"UserData\\" /c:"\.log$" /c:"logs\\" /c:"\.rsui$" /c:"tests\\" /c:"test-suites" /c:"\.pdb$" "%CONTENTS%" > "%HITS%"
if not errorlevel 1 (
  echo REFUSED: these files must not be in the beta:
  type "%HITS%"
  exit /b 1
)

rem 5b. Private words (optional): %USERPROFILE%\.redsquirrel\private-words.txt, one per line (colleague names, internal
rem hosts), saved as plain text without a byte order mark. Blank lines are dropped first: findstr /g treats an empty line
rem as "matches everything". /i also avoids findstr's known miss with several case-sensitive literal strings of
rem different lengths. Every staged file is searched, the programs too (a name built into a binary counts).
set "WORDS=%USERPROFILE%\.redsquirrel\private-words.txt"
if not exist "%WORDS%" (
  echo No private word list at %WORDS%: only the secret patterns are checked.
  goto :secrets
)
findstr /r /v /c:"^ *$" "%WORDS%" > "%TEMP%\rs_beta_words.txt"
for %%W in ("%TEMP%\rs_beta_words.txt") do if %%~zW EQU 0 goto :secrets
findstr /s /i /m /l /g:"%TEMP%\rs_beta_words.txt" "%STAGE%\*" > "%HITS%"
if not errorlevel 1 (
  echo REFUSED: these files contain a word from %WORDS%:
  type "%HITS%"
  del /q "%TEMP%\rs_beta_words.txt" 2>nul
  exit /b 1
)
del /q "%TEMP%\rs_beta_words.txt" 2>nul

:secrets
rem 5c. Secret patterns in the text files (the programs are binary and would give false alarms on short patterns):
rem GitHub tokens, Slack tokens, AWS key ids, private key blocks, and a token, password or API key given a value of
rem 16 (password: 8) letters or digits after ":" or "=". No quote characters in the patterns: cmd and findstr disagree
rem on escaping them. A mask that matches no file only makes findstr complain on stderr (errorlevel 2: not a hit).
set "V8=[a-z0-9_][a-z0-9_][a-z0-9_][a-z0-9_][a-z0-9_][a-z0-9_][a-z0-9_][a-z0-9_]"
findstr /s /i /m /r /c:"ghp_%V8%" /c:"github_pat_" /c:"xox[bpas]-[0-9]" /c:"AKIA%V8%" /c:"BEGIN [a-z ]*PRIVATE KEY" /c:"token[^a-z0-9_]*[:=][^a-z0-9_]*%V8%%V8%" /c:"password[^a-z0-9_]*[:=][^a-z0-9_]*%V8%" /c:"api_*key[^a-z0-9_]*[:=][^a-z0-9_]*%V8%%V8%" "%STAGE%\*.md" "%STAGE%\*.txt" "%STAGE%\*.json" "%STAGE%\*.toml" "%STAGE%\*.ini" "%STAGE%\*.cmd" > "%HITS%" 2>nul
if not errorlevel 1 (
  echo REFUSED: these files look like they hold a token, key or password:
  type "%HITS%"
  exit /b 1
)
del /q "%HITS%" 2>nul

rem ---- 6. Zip with the tar.exe Windows ships (System32): Git's tar would not write a zip. -------------------------
"%SystemRoot%\System32\tar.exe" -a -c -f "%ZIP%" -C "%ROOT%\out\beta" "%NAME%" || exit /b 1

echo.
echo Included:
type "%STAGE%\CONTENTS.txt"
echo.
echo Wrote %ZIP%
endlocal
exit /b 0
