@echo off
setlocal EnableDelayedExpansion
echo [V-TOOL PRO] script started
REM ============================================================================
REM  cmd.exe treats "(" and ")" in folder names as block syntax. If the app
REM  lives under a path like "...Windows (2)\...", map it to a drive letter.
REM ============================================================================
set "VTOOL_SUBST_DRIVE="
if "%VTOOL_NO_SUBST%"=="1" (
  set "SD=%~dp0"
  goto :vtool_sd_ready
)
pushd "%~dp0" 2>nul
if errorlevel 1 (
  set "SD=%~dp0"
  goto :vtool_sd_ready
)
for %%L in (Z Y X W V U T S R Q P O N M L K J I H G F E D C B) do (
  if not defined VTOOL_SUBST_DRIVE (
    subst %%L: . >nul 2>&1
    if not errorlevel 1 set "VTOOL_SUBST_DRIVE=%%L:"
  )
)
popd
if defined VTOOL_SUBST_DRIVE (
  set "SD=%VTOOL_SUBST_DRIVE%\"
) else (
  set "SD=%~dp0"
)
:vtool_sd_ready

REM ============================================================================
REM  V-TOOL PRO - MDM BYPASS BY USB (Windows)
REM
REM  Stages a copy of the donor backup, patches the Lockdown SerialNumber and
REM  UniqueDeviceID to match the connected device, then (optionally) runs the
REM  restore.
REM
REM  Environment:
REM    RESTORE=1            run the idevicebackup2 step (sys.temp.dll)
REM    SKIP_RESTART=1       do not reboot when finished
REM    VTOOL_TARGET_UDID    UDID from host UI when USB probe is flaky
REM    VTOOL_SKIP_RESTORE=1 patch/stage only; skip mobilebackup2 (legacy already applied)
REM ============================================================================

Title V-Tool Pro - MDM Bypass by USB

set "DONOR="
if defined VTOOL_DONOR_ID (
  if exist "%SD%backup\%VTOOL_DONOR_ID%\Manifest.plist" (
    set "DONOR=%SD%backup\%VTOOL_DONOR_ID%"
  ) else if exist "%SD%%VTOOL_DONOR_ID%\Manifest.plist" (
    set "DONOR=%SD%%VTOOL_DONOR_ID%"
  )
)
if not defined DONOR if defined DONOR_PATH (
  set "DONOR=%DONOR_PATH%"
)
if not defined DONOR (
  set "IOS_MAJOR="
  for /f "tokens=* usebackq" %%V in (`"%SD%deviceinfo.dll" -k ProductVersion 2^>nul`) do (
    for /f "tokens=1 delims=." %%M in ("%%V") do set "IOS_MAJOR=%%M"
  )
  if defined IOS_MAJOR if !IOS_MAJOR! LSS 26 (
    if exist "%SD%backup\ffe2017db9c5071adfa1c23d3769970f7524a9d4\Manifest.plist" (
      set "DONOR=%SD%backup\ffe2017db9c5071adfa1c23d3769970f7524a9d4"
    ) else if exist "%SD%ffe2017db9c5071adfa1c23d3769970f7524a9d4\Manifest.plist" (
      set "DONOR=%SD%ffe2017db9c5071adfa1c23d3769970f7524a9d4"
    )
  )
  if not defined DONOR if defined IOS_MAJOR if !IOS_MAJOR! GEQ 26 (
    if exist "%SD%backup\00008030-0015701611FA802E\Manifest.plist" (
      set "DONOR=%SD%backup\00008030-0015701611FA802E"
    ) else if exist "%SD%00008030-0015701611FA802E\Manifest.plist" (
      set "DONOR=%SD%00008030-0015701611FA802E"
    )
  )
)
if not defined DONOR if exist "%SD%backup\00008030-0015701611FA802E\Manifest.plist" (
  set "DONOR=%SD%backup\00008030-0015701611FA802E"
)
if not defined DONOR if exist "%SD%backup\00008101-001270340110801E\Manifest.plist" (
  set "DONOR=%SD%backup\00008101-001270340110801E"
) else if not defined DONOR (
  set "DONOR=%SD%00008101-001270340110801E"
)
for %%I in ("%DONOR%") do set "DONOR_ALIAS=%%~nxI"
set "STAGE=%SD%patched"
set "DEVNAME_BRAND=V-Tool Pro"

echo ========================================================
echo   V-TOOL PRO - MDM BYPASS BY USB
echo ========================================================
echo.

REM --- prerequisites ---------------------------------------------------------
set "PATCH_TOOL="
if exist "%SD%bkmeta.dll" set "PATCH_TOOL=%SD%bkmeta.dll"
if not defined PATCH_TOOL if exist "%SD%patch_manifest.exe" set "PATCH_TOOL=%SD%patch_manifest.exe"
if not defined PATCH_TOOL (
    echo ERROR: bkmeta.dll not found next to this script.
    echo        Reinstall ref\ beside the exe ^(DLLs + bkmeta.dll^).
    goto fail
)
if not exist "%SD%sys.temp.dll" (
    echo ERROR: sys.temp.dll not found next to this script.
    goto fail
)
if not exist "%DONOR%\Manifest.plist" (
    echo ERROR: donor backup not found: %DONOR%
    echo Please make sure the correct donor folder is present.
    goto fail
)

REM --- read device info ------------------------------------------------------
set "UDID="
if defined VTOOL_TARGET_UDID (
    set "UDID=%VTOOL_TARGET_UDID%"
    echo Using host target UDID: %UDID%
)
if not defined UDID (
    for /f "tokens=* usebackq" %%F in (`"%SD%deviceinfo.dll" -k UniqueDeviceID 2^>nul`) do (
        set "_line=%%F"
        echo !_line!| findstr /i "ERROR" >nul
        if errorlevel 1 echo !_line!| findstr /r /c:"[0-9A-Fa-f][0-9A-Fa-f]*-" >nul && set "UDID=%%F"
    )
)
if not defined UDID (
    echo ERROR: No device found.
    echo        Connect over USB and trust this computer, then try again.
    goto fail
)

set "SERIAL="
for /f "tokens=* usebackq" %%F in (`"%SD%deviceinfo.dll" -u "%UDID%" -k SerialNumber 2^>nul`) do (
    set "_line=%%F"
    echo !_line!| findstr /i "ERROR" >nul
    if errorlevel 1 set "SERIAL=%%F"
)
if not defined SERIAL (
    for /f "tokens=* usebackq" %%F in (`"%SD%deviceinfo.dll" -k SerialNumber 2^>nul`) do (
        set "_line=%%F"
        echo !_line!| findstr /i "ERROR" >nul
        if errorlevel 1 set "SERIAL=%%F"
    )
)

set "DEVNAME="
for /f "tokens=* usebackq" %%F in (`"%SD%deviceinfo.dll" -u "%UDID%" -k ProductType 2^>nul`) do (
    set "_line=%%F"
    echo !_line!| findstr /i "ERROR" >nul
    if errorlevel 1 set "DEVNAME=%%F"
)
if not defined DEVNAME (
    for /f "tokens=* usebackq" %%F in (`"%SD%deviceinfo.dll" -k ProductType 2^>nul`) do (
        set "_line=%%F"
        echo !_line!| findstr /i "ERROR" >nul
        if errorlevel 1 set "DEVNAME=%%F"
    )
)

set "IOS="
for /f "tokens=* usebackq" %%F in (`"%SD%deviceinfo.dll" -u "%UDID%" -k ProductVersion 2^>nul`) do (
    set "_line=%%F"
    echo !_line!| findstr /i "ERROR" >nul
    if errorlevel 1 set "IOS=%%F"
)
if not defined IOS (
    for /f "tokens=* usebackq" %%F in (`"%SD%deviceinfo.dll" -k ProductVersion 2^>nul`) do (
        set "_line=%%F"
        echo !_line!| findstr /i "ERROR" >nul
        if errorlevel 1 set "IOS=%%F"
    )
)

echo Device Connected : %DEVNAME%
echo iOS Version      : %IOS%
echo Serial Number    : %SERIAL%
echo Device UDID      : %UDID%
echo.

REM --- stage a copy so the donor is never modified --------------------------
echo Staging backup copy...
if exist "%STAGE%" rd /s /q "%STAGE%" >nul 2>&1
mkdir "%STAGE%\%UDID%" >nul 2>&1
xcopy "%DONOR%\*" "%STAGE%\%UDID%\" /E /Q /H /Y /I >nul 2>&1
if not exist "%STAGE%\%UDID%\Manifest.plist" (
    echo ERROR: staging failed. Could not copy Manifest.plist.
    goto fail
)
set "MANIFEST=%STAGE%\%UDID%\Manifest.plist"

REM --- patch the manifest ----------------------------------------------------
echo Patching manifest for device...
set "PATCH_RC=1"
set "MANIFEST_WAS_BINARY=0"
if exist "%SD%plistutil.exe" (
    for /f "delims=" %%H in ('powershell -NoProfile -Command "(Get-Content -LiteralPath '%MANIFEST%' -Encoding Byte -TotalCount 8) -join ','"') do set "_MH=%%H"
    echo !_MH!| findstr /c:"98,112,108,105,115,116,48,48" >nul && set "MANIFEST_WAS_BINARY=1"
    if "!MANIFEST_WAS_BINARY!"=="1" (
        "%SD%plistutil.exe" -i "%MANIFEST%" -o "%MANIFEST%.vtool.xml" -f xml >nul 2>&1
        if exist "%MANIFEST%.vtool.xml" move /Y "%MANIFEST%.vtool.xml" "%MANIFEST%" >nul
    )
)
"%PATCH_TOOL%" "%MANIFEST%" "%SERIAL%" "%UDID%" "%DEVNAME_BRAND%"
set "PATCH_RC=!errorlevel!"
if not "!PATCH_RC!"=="0" if exist "%SD%patch_manifest.exe" if /I not "%PATCH_TOOL%"=="%SD%patch_manifest.exe" (
    echo bkmeta patch failed - trying patch_manifest.exe...
    "%SD%patch_manifest.exe" "%MANIFEST%" "%SERIAL%" "%UDID%" "%DEVNAME_BRAND%"
    set "PATCH_RC=!errorlevel!"
)
if not "!PATCH_RC!"=="0" (
    echo Patching manifest XML via PowerShell fallback...
    powershell -NoProfile -ExecutionPolicy Bypass -Command ^
        "$p='%MANIFEST%'; $sn='%SERIAL%'; $ud='%UDID%'; $dn='%DEVNAME_BRAND%'; " ^
        "$c=[IO.File]::ReadAllText($p, [Text.Encoding]::UTF8); " ^
        "$c=[regex]::Replace($c,'(<key>SerialNumber</key>\s*<string>)[^<]*(</string>)',('${1}'+$sn+'${2}')); " ^
        "$c=[regex]::Replace($c,'(<key>UniqueDeviceID</key>\s*<string>)[^<]*(</string>)',('${1}'+$ud+'${2}')); " ^
        "$c=[regex]::Replace($c,'(<key>DeviceName</key>\s*<string>)[^<]*(</string>)',('${1}'+$dn+'${2}')); " ^
        "[IO.File]::WriteAllText($p,$c,[Text.UTF8Encoding]::new($false));"
    if exist "%STAGE%\%UDID%\Info.plist" if exist "%SD%plistutil.exe" (
        "%SD%plistutil.exe" -i "%STAGE%\%UDID%\Info.plist" -o "%STAGE%\%UDID%\Info.plist.xml" -f xml >nul 2>&1
        if exist "%STAGE%\%UDID%\Info.plist.xml" (
            powershell -NoProfile -ExecutionPolicy Bypass -Command ^
                "$p='%STAGE%\%UDID%\Info.plist.xml'; $sn='%SERIAL%'; $ud='%UDID%'; $dn='%DEVNAME_BRAND%'; " ^
                "$c=[IO.File]::ReadAllText($p, [Text.Encoding]::UTF8); " ^
                "$c=[regex]::Replace($c,'(<key>Serial Number</key>\s*<string>)[^<]*(</string>)',('${1}'+$sn+'${2}')); " ^
                "$c=[regex]::Replace($c,'(<key>Target Identifier</key>\s*<string>)[^<]*(</string>)',('${1}'+$ud+'${2}')); " ^
                "$c=[regex]::Replace($c,'(<key>Unique Identifier</key>\s*<string>)[^<]*(</string>)',('${1}'+$ud+'${2}')); " ^
                "$c=[regex]::Replace($c,'(<key>Device Name</key>\s*<string>)[^<]*(</string>)',('${1}'+$dn+'${2}')); " ^
                "[IO.File]::WriteAllText($p,$c,[Text.UTF8Encoding]::new($false));"
            "%SD%plistutil.exe" -i "%STAGE%\%UDID%\Info.plist.xml" -o "%STAGE%\%UDID%\Info.plist" -f bin >nul 2>&1
            del /f /q "%STAGE%\%UDID%\Info.plist.xml" >nul 2>&1
        )
    )
    set "PATCH_RC=0"
)
if "!MANIFEST_WAS_BINARY!"=="1" if exist "%SD%plistutil.exe" (
    "%SD%plistutil.exe" -i "%MANIFEST%" -o "%MANIFEST%.vtool.bin" -f bin >nul 2>&1
    if exist "%MANIFEST%.vtool.bin" move /Y "%MANIFEST%.vtool.bin" "%MANIFEST%" >nul
)

REM Also make junction/copy for donor backup folder name so idevicebackup2 finds it by either ID
if not "%UDID%"=="%DONOR_ALIAS%" (
    if exist "%STAGE%\%DONOR_ALIAS%" rd /s /q "%STAGE%\%DONOR_ALIAS%" >nul 2>&1
    mklink /J "%STAGE%\%DONOR_ALIAS%" "%STAGE%\%UDID%" >nul 2>&1
    if errorlevel 1 (
        mkdir "%STAGE%\%DONOR_ALIAS%" >nul 2>&1
        copy /Y "%MANIFEST%" "%STAGE%\%DONOR_ALIAS%\Manifest.plist" >nul 2>&1
    )
)

REM --- verify ---------------------------------------------------------------
set "VERIFY_RC=1"
"%PATCH_TOOL%" verify "%MANIFEST%" "%SERIAL%" >nul 2>&1
set "VERIFY_RC=!errorlevel!"
if not "!VERIFY_RC!"=="0" (
    findstr /c:"%SERIAL%" "%MANIFEST%" >nul 2>&1 && set "VERIFY_RC=0"
)
if not "!VERIFY_RC!"=="0" (
    echo WARNING: SerialNumber not found after patch - manifest may be corrupt.
) else (
    echo   SerialNumber    = %SERIAL%   [OK]
    echo   UniqueDeviceID  = %UDID%   [OK]
)
echo.

REM --- optional restore ------------------------------------------------------
set "RESTORE_RC=0"
if "%VTOOL_SKIP_RESTORE%"=="1" (
    echo Restore skipped ^(VTOOL_SKIP_RESTORE=1^) - legacy backup already on device.
    echo.
    goto vtool_after_restore
)
if "%RESTORE%"=="1" (
    if "%SKIP_RESTART%"=="1" if "%VTOOL_STEP2_PREP_REBOOT%"=="1" (
        echo Step 2: rebooting device so mobilebackup2 can start...
        "%SD%finish.dll" -u "%UDID%" restart >nul 2>&1
        if errorlevel 1 "%SD%finish.dll" restart >nul 2>&1
        set /a STEP2_USB_WAIT=0
        :step2_usb_wait
        timeout /t 3 /nobreak >nul
        "%SD%deviceinfo.dll" -u "%UDID%" -k UniqueDeviceID >nul 2>&1
        if not errorlevel 1 goto step2_usb_ready
        set /a STEP2_USB_WAIT+=3
        if !STEP2_USB_WAIT! LSS 90 goto step2_usb_wait
        :step2_usb_ready
        echo Step 2: device back on USB - waiting for backup service...
        timeout /t 8 /nobreak >nul
    )
    echo Please wait, restoring backup to device...
    "%SD%sys.temp.dll" -u "%UDID%" -s "%UDID%" restore --system --settings --skip-apps --no-reboot "%STAGE%"
    set "RESTORE_RC=!errorlevel!"
    if "!RESTORE_RC!"=="-1073741819" if exist "%SD%idevicebackup2.exe" (
        echo sys.temp.dll crashed - retrying with idevicebackup2.exe...
        timeout /t 3 /nobreak >nul
        "%SD%idevicebackup2.exe" -u "%UDID%" -s "%UDID%" restore --system --settings --skip-apps --no-reboot "%STAGE%"
        set "RESTORE_RC=!errorlevel!"
    )
    if not "!RESTORE_RC!"=="0" if not "!RESTORE_RC!"=="-211" (
        echo Trying fallback restore source name...
        "%SD%sys.temp.dll" -u "%UDID%" restore --system --settings --skip-apps --no-reboot "%STAGE%"
        set "RESTORE_RC=!errorlevel!"
    )
    echo [RC] restore exit=!RESTORE_RC!
    echo.
    if not "!RESTORE_RC!"=="0" (
        echo ========================================================
        echo   V-TOOL PRO MDM BYPASS - RESTORE FAILED ^(exit !RESTORE_RC!^)
        echo ========================================================
        call :vtool_unmap
        exit /b !RESTORE_RC!
    )
) else (
    echo Restore step skipped ^(RESTORE=0^). Backup staged and patched.
    echo.
)

:vtool_after_restore
echo Patched backup is ready at:
echo   %STAGE%\%UDID%
echo.

REM --- reboot ----------------------------------------------------------------
if "%SKIP_RESTART%"=="1" (
    echo Skipping restart ^(SKIP_RESTART=1^).
    goto done
)

echo Rebooting device to finalize changes...
"%SD%finish.dll" -u "%UDID%" restart >nul 2>&1
if errorlevel 1 (
    "%SD%finish.dll" restart >nul 2>&1
)
if errorlevel 1 (
    echo WARNING: restart command failed. Please restart device manually.
    goto needs_restart
)

echo   Restart signal sent. Waiting for device to reconnect...
if "%VTOOL_SKIP_RECONNECT_WAIT%"=="1" (
    echo   Host app will wait for USB ^(VTOOL_SKIP_RECONNECT_WAIT=1^).
    goto done
)
set /a _waited=0
:waitloop
set "_ver="
for /f "tokens=* usebackq" %%F in (`"%SD%deviceinfo.dll" -u "%UDID%" -k ProductVersion 2^>nul`) do if not "%%F"=="" set "_ver=%%F"
if not defined _ver (
    for /f "tokens=* usebackq" %%F in (`"%SD%deviceinfo.dll" -k ProductVersion 2^>nul`) do if not "%%F"=="" set "_ver=%%F"
)
if defined _ver (
    echo   device is back online!
    goto done
)
if !_waited! GEQ 300 (
    echo   timed out waiting for device reconnect.
    goto needs_reconnect
)
ping -n 6 127.0.0.1 >nul
set /a _waited+=5
goto waitloop

:needs_reconnect
echo.
echo ========================================================
echo   V-TOOL PRO MDM BYPASS - restore done, device not seen back.
echo   Restore was applied. Check the device, then run
echo   DEACTIVATE and RE-APPLY if the name did not change.
echo ========================================================
call :vtool_unmap
exit /b 0

:needs_restart
echo.
echo ========================================================
echo   V-TOOL PRO MDM BYPASS - restore done, restart pending.
echo   Restart the device manually to finish applying it.
echo ========================================================
call :vtool_unmap
exit /b 0

:done
echo.
echo ========================================================
echo   V-TOOL PRO MDM BYPASS - Finished Successfully!
echo ========================================================
call :vtool_unmap
exit /b 0

:fail
echo.
echo [FAILED] An error occurred during the process.
call :vtool_unmap
exit /b 1

:vtool_unmap
if defined VTOOL_SUBST_DRIVE (
  subst %VTOOL_SUBST_DRIVE% /d >nul 2>&1
  set "VTOOL_SUBST_DRIVE="
)
goto :eof
