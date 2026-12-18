@echo off
REM Incremental dev build. _game_ffx_build.bat builds through the view and
REM configures only a new build dir; building out\build directly would compile
REM whichever checkout the view points at (documentation/workflows/build-speed.md).
call "%~dp0_game_ffx_build.bat" %*
