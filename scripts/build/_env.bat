@echo off
REM Shared build environment for all scripts/ drivers. Every location can be
REM overridden by setting the variable before calling a script; the defaults
REM assume the layout created by scripts\build\setup_sdk.ps1 (SDK vendored under
REM third_party\rexglue-sdk inside this repo).
REM
REM Variables:
REM   REPO_ROOT            this repository (derived from this file's location)
REM   REXGLUE_SDK_SRC      ReXGlue SDK source tree (pinned + patched)
REM   REXGLUE_SDK_BUILD    SDK build dir   (win-amd64-ffx, Ninja Multi-Config)
REM   REXGLUE_SDK_INSTALL  SDK install prefix the game links against
REM   REXGLUE_FFX_PREBUILT prebuilt amd_fidelityfx_vk.dll/.lib (VS-generator build)
REM   VULKAN_SDK           LunarG Vulkan SDK
REM   VCVARS64             VS2022 vcvars64.bat (auto-discovered if unset)
REM   RINKSIDE_CACHE_DIR   build caches shared by every checkout (documentation/workflows/build-speed.md)
REM   RINKSIDE_BUILD_VIEW  path every checkout builds through (build_view.ps1; "off" disables)

for %%i in ("%~dp0..\..") do set "REPO_ROOT=%%~fi"
if not defined REXGLUE_SDK_SRC set "REXGLUE_SDK_SRC=%REPO_ROOT%\third_party\rexglue-sdk"
set "REXGLUE_SDK_BUILD=%REXGLUE_SDK_SRC%\out\build\win-amd64-ffx"
set "REXGLUE_SDK_INSTALL=%REXGLUE_SDK_SRC%\out\install\win-amd64-ffx"
set "REXGLUE_FFX_PREBUILT=%REXGLUE_SDK_SRC%\out\ffx-prebuilt\vk"

REM Vulkan SDK: honor an existing VULKAN_SDK env var, else pick the newest
REM installed under C:\VulkanSDK.
if not defined VULKAN_SDK (
  for /d %%v in ("C:\VulkanSDK\*") do set "VULKAN_SDK=%%~fv"
)
if not defined VULKAN_SDK (
  echo [env] ERROR: Vulkan SDK not found ^(install LunarG Vulkan SDK or set VULKAN_SDK^)
  exit /b 1
)

REM MSVC environment: BuildTools first, then Community/Professional/Enterprise,
REM both Program Files flavors.
if not defined VCVARS64 (
  for %%e in (BuildTools Community Professional Enterprise) do (
    if not defined VCVARS64 if exist "C:\Program Files (x86)\Microsoft Visual Studio\2022\%%e\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS64=C:\Program Files (x86)\Microsoft Visual Studio\2022\%%e\VC\Auxiliary\Build\vcvars64.bat"
    if not defined VCVARS64 if exist "C:\Program Files\Microsoft Visual Studio\2022\%%e\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS64=C:\Program Files\Microsoft Visual Studio\2022\%%e\VC\Auxiliary\Build\vcvars64.bat"
  )
)
if not defined VCVARS64 (
  echo [env] ERROR: Visual Studio 2022 vcvars64.bat not found ^(install VS2022 Build Tools with the C++ workload, or set VCVARS64^)
  exit /b 1
)
call "%VCVARS64%" >nul
if errorlevel 1 exit /b 1

REM Prefer a standalone LLVM (clang 20+) when present; vcvars puts the VS-bundled
REM clang on PATH otherwise.
if exist "C:\Program Files\LLVM\bin\clang.exe" set "PATH=C:\Program Files\LLVM\bin;%PATH%"
set "PATH=%VULKAN_SDK%\Bin;%PATH%"

REM Build caches (documentation/workflows/build-speed.md): ccache for compiles when it is on PATH
REM (CCACHE_DISABLE=1 bypasses it), the ThinLTO cache for LTO links. Both are
REM baked in at configure time. Depend mode takes include lists from the -MD
REM files the build already writes, so a miss costs no extra preprocessor run.
REM The sloppiness lets ccache cache sources built with a precompiled header
REM (no source uses __DATE__ or __TIME__); changing it re-keys every entry.
if not defined RINKSIDE_CACHE_DIR set "RINKSIDE_CACHE_DIR=%LOCALAPPDATA%\rinkside-build-cache"
set "CCACHE_ARGS="
for /f "delims=" %%c in ('where ccache 2^>nul') do if not defined CCACHE_ARGS set "CCACHE_ARGS=%%c;cache_dir=%RINKSIDE_CACHE_DIR%\ccache;max_size=20G;depend_mode=true;sloppiness=pch_defines,time_macros"
if defined CCACHE_ARGS set "CCACHE_ARGS=-DCMAKE_C_COMPILER_LAUNCHER="%CCACHE_ARGS%" -DCMAKE_CXX_COMPILER_LAUNCHER="%CCACHE_ARGS%""
REM CMake's FetchContent clones glslang and plume's DXC binaries from GitHub into
REM every new build dir (15-60 s each); point those URLs at local mirrors
REM instead (made once, here).
set "GIT_CONFIG_COUNT=0"
call :git_mirror glslang https://github.com/KhronosGroup/glslang.git
call :git_mirror dxc-bin https://github.com/renderbag/dxc-bin.git
set "THINLTO_LINK_FLAGS=-Xlinker /lldltocache:%RINKSIDE_CACHE_DIR%\thinlto -Xlinker /lldltocachepolicy:cache_size_bytes=10g -Xlinker /opt:lldltojobs=all"
exit /b 0

:git_mirror
set "_mirror=%RINKSIDE_CACHE_DIR%\git\%1.git"
if not exist "%_mirror%\HEAD" git clone -q --mirror %2 "%_mirror%"
if not exist "%_mirror%\HEAD" exit /b 0
set "GIT_CONFIG_KEY_%GIT_CONFIG_COUNT%=url.%_mirror:\=/%.insteadOf"
set "GIT_CONFIG_VALUE_%GIT_CONFIG_COUNT%=%2"
set /a GIT_CONFIG_COUNT+=1
exit /b 0
