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
for %%f in (GSP_GA10X.BIN GSP_TU10X.BIN UC_GA10X.BIN UC_TU10X.BIN) do if not exist %%f goto no_package
for %%f in (GSP_GA10X.BIN GSP_TU10X.BIN UC_GA10X.BIN UC_TU10X.BIN) do copy %%f %SystemRoot%\system32\%%f >nul
if errorlevel 1 goto copy_failed
if exist %SystemRoot%\system32\nvxdisp.old del %SystemRoot%\system32\nvxdisp.old
if exist %SystemRoot%\system32\nvxdisp.dll ren %SystemRoot%\system32\nvxdisp.dll nvxdisp.old
copy nvxdisp.dll %SystemRoot%\system32\nvxdisp.dll >nul
if errorlevel 1 goto copy_failed
regedit /s nvx_nt4_driver.reg
if errorlevel 1 goto registry_failed

if not exist 3d\nvxogl32.dll goto done
echo Installing the OpenGL ICD (Zink on NVK) and WineD3D Direct3D 6-9...
if exist %SystemRoot%\system32\nvxogl32.old del %SystemRoot%\system32\nvxogl32.old
if exist %SystemRoot%\system32\nvxogl32.dll ren %SystemRoot%\system32\nvxogl32.dll nvxogl32.old
copy 3d\nvxogl32.dll %SystemRoot%\system32\nvxogl32.dll >nul
if errorlevel 1 goto copy_failed
if exist %SystemRoot%\system32\nvx_nvk.old del %SystemRoot%\system32\nvx_nvk.old
if exist %SystemRoot%\system32\nvx_nvk.dll ren %SystemRoot%\system32\nvx_nvk.dll nvx_nvk.old
copy 3d\nvx_nvk.dll %SystemRoot%\system32\nvx_nvk.dll >nul
if errorlevel 1 goto copy_failed
if exist %SystemRoot%\system32\wined3d.dll del %SystemRoot%\system32\wined3d.dll
copy 3d\wined3d.dll %SystemRoot%\system32\wined3d.dll >nul
if errorlevel 1 goto copy_failed
rem NT 4.0 has no Direct3D 8/9; Wine's d3d9/d3d8 are installed directly.
rem NT 4.0 SP3+ ships DirectX 3 ddraw.dll: keep it as ddsys.dll once.
if exist %SystemRoot%\system32\d3d9.dll del %SystemRoot%\system32\d3d9.dll
copy 3d\wined9.dll %SystemRoot%\system32\d3d9.dll >nul
if errorlevel 1 goto copy_failed
if exist %SystemRoot%\system32\d3d8.dll del %SystemRoot%\system32\d3d8.dll
copy 3d\wined8.dll %SystemRoot%\system32\d3d8.dll >nul
if errorlevel 1 goto copy_failed
if not exist %SystemRoot%\system32\ddsys.dll if exist %SystemRoot%\system32\ddraw.dll copy %SystemRoot%\system32\ddraw.dll %SystemRoot%\system32\ddsys.dll >nul
if exist %SystemRoot%\system32\ddraw.old del %SystemRoot%\system32\ddraw.old
if exist %SystemRoot%\system32\ddraw.dll ren %SystemRoot%\system32\ddraw.dll ddraw.old
copy 3d\winedd.dll %SystemRoot%\system32\ddraw.dll >nul
if errorlevel 1 goto copy_failed
if exist %SystemRoot%\system32\mesa99.dll del %SystemRoot%\system32\mesa99.dll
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
