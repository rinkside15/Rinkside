@echo off
REM Build through the shared view path so checkouts share caches (build_view.ps1).
if "%RINKSIDE_IN_VIEW%"=="1" goto in_view
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_view.ps1" "%~f0" %*
exit /b %errorlevel%
:in_view
REM Optimized Vulkan build (PERF: docs/vulkan-enhancements / profile verdict =
REM dense gameplay is CPU/draw-submission bound). Separate build dir so the dev
REM RelWithDebInfo build (win-amd64-vk) stays intact for iteration.
REM
REM This script: Release (-O3 -DNDEBUG, drops -g + asserts) + -march=x86-64-v3
REM   (AVX2/BMI/MOVBE codegen for the recomp's byte-swap/FP hot paths) + ThinLTO
REM   (-flto=thin + lld; whole-program opt over the ~13.4M-line recompiled guest
REM   code). NOTE: use a PORTABLE arch, NOT -march=native. native on an AMD dev box
REM   enables SSE4a, and LLVM then emits EXTRQ/INSERTQ (66 0F 78), which #UD ->
REM   0xC000001D on Intel CPUs (confirmed from an end-user crash dump). x86-64-v3
REM   matches the SDK's FFX build. PGO (the bigger lever) layers on via the
REM   _build_vk_pgogen.bat -> _build_vk_pgo.bat flow.
call "%~dp0_env.bat" || exit /b 1
set "VKSDK=%REXGLUE_SDK_INSTALL%"
set "BDIR=%REPO_ROOT%/out/build/win-amd64-vk-opt"
REM tdb-rx2-ffi (CMakeLists.txt): a release without it ignores loose .dds textures, so
REM release.ps1 sets RX2FFI_REQUIRE=ON and the configure then fails unless RX2FFI_LIB (or the
REM build dir's cached value) names the lib. Other optimized builds only warn.
set "RX2FFI_ARG="
if defined RX2FFI_LIB set RX2FFI_ARG="-DRX2FFI_LIB=%RX2FFI_LIB%"
if not defined RX2FFI_REQUIRE set "RX2FFI_REQUIRE=OFF"
if "%1"=="configure" (
  REM Base config stays RelWithDebInfo so the prebuilt SDK's "rd"-suffixed imported
  REM libs (snappyrd.lib, etc.) resolve and the perf-instrumentation ABI matches the
  REM SDK binary. We just OVERRIDE the RelWithDebInfo flags to Release-grade codegen:
  REM -O3 (was -O2), keep -DNDEBUG (asserts off), drop -g (no debug info), and add
  REM -march=x86-64-v3 (AVX2/BMI/MOVBE for the recomp's byte-swap/FP hot paths).
  cmake -S %REPO_ROOT% -B %BDIR% -G Ninja ^
    -DCMAKE_BUILD_TYPE=Release ^
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ ^
    -DCMAKE_C_FLAGS_RELEASE="-O3 -DNDEBUG -march=x86-64-v3 -flto=thin" ^
    -DCMAKE_CXX_FLAGS_RELEASE="-O3 -DNDEBUG -march=x86-64-v3 -flto=thin" ^
    -DCMAKE_EXE_LINKER_FLAGS="-flto=thin -fuse-ld=lld %THINLTO_LINK_FLAGS%" ^
    %CCACHE_ARGS% ^
    %RX2FFI_ARG% -DNHLLEGACY_REQUIRE_RX2FFI=%RX2FFI_REQUIRE% ^
    -DCMAKE_PREFIX_PATH=%VKSDK% ^
    -DNHLLEGACY_VULKAN_BACKEND=ON ^
    -DNHLLEGACY_BUILD_PACKAGER=OFF -DNHLLEGACY_BUILD_TRACE_TOOLS=OFF
  if errorlevel 1 (echo CONFIGURE_EXIT=1) else (echo CONFIGURE_EXIT=0)
) else (
  cmake --build %BDIR% --target nhllegacy
  if errorlevel 1 (echo BUILD_EXIT=1) else (echo BUILD_EXIT=0)
)
