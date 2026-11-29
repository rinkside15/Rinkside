@echo off
REM PGO STAGE 2 (use): final optimized app build with -fprofile-use, guided by the
REM gameplay profile captured from the instrumented build (Stage 1). Release base
REM (-O3 -DNDEBUG) + -march=x86-64-v3 + ThinLTO, linking the Release+ThinLTO FFX SDK
REM (rexruntime.dll, no "rd" suffix). ThinLTO is per-binary: this whole-program-opts
REM the exe incl. the ~13.4M-line recompiled guest code (the guest-CPU hot path).
REM Expects the merged profile at pgo\nhllegacy.profdata (produced by:
REM llvm-profdata merge -output=... *.profraw). Re-capture the profile after any
REM base/flag change (Stage 1 -> play a session -> merge). Separate build dir;
REM dev/opt/pgogen builds untouched.
call "%~dp0_env.bat" || exit /b 1
set "VKSDK=%REXGLUE_SDK_INSTALL%"
set "BDIR=%REPO_ROOT%/out/build/win-amd64-vk-pgo"
REM tdb-rx2-ffi (CMakeLists.txt): a release without it ignores loose .dds textures, so the
REM configure fails unless RX2FFI_LIB (or the build dir's cached value) names the lib.
set "RX2FFI_ARG="
if defined RX2FFI_LIB set RX2FFI_ARG="-DRX2FFI_LIB=%RX2FFI_LIB%"
set "PROFDATA=%REPO_ROOT%/pgo/nhllegacy.profdata"
if "%1"=="configure" (
  cmake -S %REPO_ROOT% -B %BDIR% -G Ninja ^
    -DCMAKE_BUILD_TYPE=Release ^
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ ^
    -DCMAKE_C_FLAGS_RELEASE="-O3 -DNDEBUG -march=x86-64-v3 -flto=thin -fprofile-use=%PROFDATA% -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date" ^
    -DCMAKE_CXX_FLAGS_RELEASE="-O3 -DNDEBUG -march=x86-64-v3 -flto=thin -fprofile-use=%PROFDATA% -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date" ^
    -DCMAKE_EXE_LINKER_FLAGS="-flto=thin -fuse-ld=lld %THINLTO_LINK_FLAGS%" ^
    %CCACHE_ARGS% ^
    %RX2FFI_ARG% -DNHLLEGACY_REQUIRE_RX2FFI=ON ^
    -DCMAKE_PREFIX_PATH=%VKSDK% ^
    -DNHLLEGACY_VULKAN_BACKEND=ON ^
    -DNHLLEGACY_BUILD_PACKAGER=ON -DNHLLEGACY_BUILD_TRACE_TOOLS=OFF
  if errorlevel 1 (echo CONFIGURE_EXIT=1) else (echo CONFIGURE_EXIT=0)
) else (
  REM Build both the port and the installer so they link the SAME Vulkan runtime
  REM DLL (the ThinLTO rexruntimerd.dll), required for the Vulkan-primary release.
  cmake --build %BDIR% --target nhllegacy
  cmake --build %BDIR% --target nhl-legacy-builder
  if errorlevel 1 (echo BUILD_EXIT=1) else (echo BUILD_EXIT=0)
)
