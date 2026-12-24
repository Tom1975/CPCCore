@echo off
rem crtc_trace.exe in the current directory. GateArray::Tick* are not linked (never called) : /FORCE:UNRESOLVED
setlocal
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath`) do set VS=%%i
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
set C=%~dp0..\..\..
if not exist crtc_trace_obj mkdir crtc_trace_obj
cl /nologo /EHsc /std:c++17 /O2 /MD /w /I"%C%\CPCCoreEmu" /I"%C%" /DNOMINMAX "%~dp0crtc_trace.cpp" "%C%\CPCCoreEmu\CRTC.cpp" "%C%\CPCCoreEmu\CRTC_0.cpp" "%C%\CPCCoreEmu\CRTC_1.cpp" "%C%\CPCCoreEmu\CRTC_2.cpp" "%C%\CPCCoreEmu\CRTC_3_4.cpp" /Fe:crtc_trace.exe /Fo:crtc_trace_obj\ /link /FORCE:UNRESOLVED
