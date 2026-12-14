@echo off
rem Builds mruby for VxAce3DS: host mrbc.exe/mruby.exe (MSVC) and libmruby.a for the 3DS (devkitARM).
rem Output: runtime\third_party\mruby\build\host\bin\mrbc.exe and ...\build\3ds\lib\libmruby.a
rem Extra arguments go to rake, e.g.  build_mruby.cmd clean
setlocal
set "HERE=%~dp0"
set "RUBYBIN=%HERE%tools\ruby\bin"
if not defined DEVKITPRO_WIN set "DEVKITPRO_WIN=C:\Modding\3ds\devkitPro"

if not exist "%RUBYBIN%\ruby.exe" (
  echo Portable Ruby not found in %RUBYBIN%
  echo See runtime\README.md, "Building".
  exit /b 1
)

rem A fresh submodule checkout is stock mruby: apply our local changes once.
findstr /c:"VxAce3DS patch" "%HERE%third_party\mruby\lib\mruby\build\command.rb" >nul 2>&1
if errorlevel 1 (
  if not exist "%HERE%third_party\mruby\Rakefile" (
    echo mruby is missing. Run: git submodule update --init --recursive
    exit /b 1
  )
  echo Applying mruby-local.patch
  git -C "%HERE%third_party\mruby" apply --ignore-whitespace ../mruby-local.patch || exit /b 1
)

rem Ask vswhere where Visual Studio is. (Not via for /f: "(x86)" breaks its parsing.)
set "VSINSTALL="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSTMP=%TEMP%\vxace3ds-vsinstall.txt"
if exist "%VSWHERE%" "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath > "%VSTMP%"
if exist "%VSTMP%" set /p VSINSTALL=<"%VSTMP%"
if exist "%VSTMP%" del "%VSTMP%"
if not defined VSINSTALL (
  echo Visual Studio C++ tools not found.
  exit /b 1
)
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

rem Ruby first on PATH so rake and its helpers resolve to the portable copy.
set "PATH=%RUBYBIN%;%PATH%"
cd /d "%HERE%third_party\mruby" || exit /b 1
rem Branch counts for profile-guided optimization go next to the objects they belong to (tools/pgo.md).
if exist "%HERE%pgo\mruby" xcopy /q /y /e /i "%HERE%pgo\mruby" build\3ds >nul
call rake.bat -j4 MRUBY_CONFIG="%HERE%mruby_config\3ds.rb" %*
