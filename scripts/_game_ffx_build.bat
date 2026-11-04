@echo off
REM Build through the shared view path so checkouts share caches (build_view.ps1).
if "%RINKSIDE_IN_VIEW%"=="1" goto in_view
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_view.ps1" "%~f0" %*
exit /b %errorlevel%
:in_view
call "%~dp0_env.bat" || exit /b 1
set "BDIR=%REPO_ROOT%\out\build\win-amd64-vk-ffx"
REM Configure only a new build dir: after that Ninja reruns CMake by itself when
REM a CMakeLists.txt or included .cmake file changes. Delete the build dir to
REM change the options below.
REM -fuse-ld=lld is REQUIRED now that the SDK is built with -flto=thin: its static
REM libs (e.g. snappyrd.lib) are LLVM bitcode, which the default MSVC link.exe can't
REM consume but lld can. (The shipping vk-pgo/vk-opt builds already pass it.)
REM The same bitcode is why the ThinLTO cache speeds up this link too.
if not exist "%BDIR%\build.ninja" (
  cmake -S "%REPO_ROOT%" -B "%BDIR%" ^
    -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo ^
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ ^
    -DCMAKE_EXE_LINKER_FLAGS="-fuse-ld=lld %THINLTO_LINK_FLAGS%" ^
    %CCACHE_ARGS% ^
    "-DCMAKE_PREFIX_PATH=%REXGLUE_SDK_INSTALL%" ^
    -DNHLLEGACY_VULKAN_BACKEND=ON
  if errorlevel 1 exit /b 1
)
cmake --build "%BDIR%" --target nhllegacy
