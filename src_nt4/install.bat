@echo off
rem NVX Windows NT 4.0 installer. Run from the extracted package directory
rem as an administrator, then reboot.
if not exist nvxmp.sys goto no_package
if not exist nvxdisp.dll goto no_package
if not exist nvx_nt4_driver.reg goto no_package

echo Installing the NVX display miniport and display driver...
rem A running driver cannot be overwritten but can be renamed: move the
rem current copy to *.old, which the next install after a restart deletes.
rem NT 4.0 COPY has no /Y switch, so destinations are cleared first.
if exist %SystemRoot%\system32\drivers\nvxmp.old del %SystemRoot%\system32\drivers\nvxmp.old
if exist %SystemRoot%\system32\drivers\nvxmp.sys ren %SystemRoot%\system32\drivers\nvxmp.sys nvxmp.old
copy nvxmp.sys %SystemRoot%\system32\drivers\nvxmp.sys >nul
if errorlevel 1 goto copy_failed
if exist %SystemRoot%\system32\nvxdisp.old del %SystemRoot%\system32\nvxdisp.old
if exist %SystemRoot%\system32\nvxdisp.dll ren %SystemRoot%\system32\nvxdisp.dll nvxdisp.old
copy nvxdisp.dll %SystemRoot%\system32\nvxdisp.dll >nul
if errorlevel 1 goto copy_failed
regedit /s nvx_nt4_driver.reg
if errorlevel 1 goto registry_failed

if not exist 3d\nvxogl32.dll goto done
echo Installing the OpenGL ICD and Gallium Nine Direct3D 9 runtime...
if exist %SystemRoot%\system32\nvxogl32.old del %SystemRoot%\system32\nvxogl32.old
if exist %SystemRoot%\system32\nvxogl32.dll ren %SystemRoot%\system32\nvxogl32.dll nvxogl32.old
copy 3d\nvxogl32.dll %SystemRoot%\system32\nvxogl32.dll >nul
if errorlevel 1 goto copy_failed
if exist %SystemRoot%\system32\mesa99.dll del %SystemRoot%\system32\mesa99.dll
copy 3d\mesa99.dll %SystemRoot%\system32\mesa99.dll >nul
if errorlevel 1 goto copy_failed
if exist %SystemRoot%\system32\d3d9.dll del %SystemRoot%\system32\d3d9.dll
copy 3d\d3d9.dll %SystemRoot%\system32\d3d9.dll >nul
if errorlevel 1 goto copy_failed
regedit /s 3d\nvx_nt4_3d.reg
if errorlevel 1 goto registry_failed

:done
echo.
echo Done. Restart Windows NT. The desktop starts at 1024x768x32; change the
echo mode in Display Properties afterwards. Other display miniports stay
echo installed; disable them in Control Panel - Devices if a second adapter
echo claims the display.
goto end

:no_package
echo ERROR: run install.bat from the extracted NVX package directory.
goto end

:copy_failed
echo ERROR: a file could not be copied. Run as an administrator and retry.
goto end

:registry_failed
echo ERROR: the registry import failed. Run as an administrator and retry.

:end
