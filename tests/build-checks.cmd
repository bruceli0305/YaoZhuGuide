@echo off
setlocal
if not defined VCToolsInstallDir (
  echo Run in an x64 Native Tools prompt.
  exit /b 1
)
pushd "%~dp0.."
cl /nologo /std:c++20 /EHsc /utf-8 /MT /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /Ivendor\WebView2\build\native\include tests\single-dll.cpp BrowserPlayback.cpp BrowserMediaTransport.cpp /Febuild\single-dll-test.exe /Fobuild\ /link /LIBPATH:vendor\WebView2\build\native\x64 WebView2LoaderStatic.lib dbghelp.lib windowsapp.lib winhttp.lib user32.lib gdi32.lib comctl32.lib shell32.lib ole32.lib oleaut32.lib advapi32.lib version.lib shlwapi.lib
if errorlevel 1 (popd & exit /b 1)
build\single-dll-test.exe
set "checkExit=%errorlevel%"
if not "%checkExit%"=="0" (popd & exit /b %checkExit%)
cl /nologo /std:c++20 /EHsc /utf-8 /MT /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /Ivendor\WebView2\build\native\include tests\media-failures.cpp /Febuild\media-failures.exe /Fobuild\ /link winhttp.lib
if errorlevel 1 (popd & exit /b 1)
build\media-failures.exe
set "checkExit=%errorlevel%"
if not "%checkExit%"=="0" (popd & exit /b %checkExit%)
if /i "%~1"=="preview" (
  cl /nologo /std:c++20 /EHsc /utf-8 /MT /DUNICODE /D_UNICODE tests\preview.cpp /Febuild\preview.exe /Fobuild\ /link user32.lib
  if errorlevel 1 (popd & exit /b 1)
)
popd
exit /b %checkExit%
