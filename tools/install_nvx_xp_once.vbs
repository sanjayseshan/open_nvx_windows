Option Explicit

Const ForAppending = 8
Const TriStateTrue = -1

Dim fso, logFile, wmi, devices, device, hardwareIds, hardwareId
Dim parts, updateId, command, result, updated, shell, flagPath, infPath, devconPath
Dim exactId

Set fso = CreateObject("Scripting.FileSystemObject")
Set logFile = fso.OpenTextFile("C:\test_accel\install_nvx.log", ForAppending, True)
flagPath = "C:\test_accel\install_nvx_once.flag"
infPath = "C:\nvx_driver\nvx.inf"
devconPath = "C:\test_accel\devcon.exe"
updated = False

If Not fso.FileExists(infPath) Or Not fso.FileExists(devconPath) Then
    logFile.WriteLine "[NVX_INSTALL] Missing staged INF or DevCon."
    logFile.Close
    WScript.Quit 2
End If

On Error Resume Next
Set wmi = GetObject("winmgmts:\\.\root\cimv2")
If Err.Number <> 0 Then
    logFile.WriteLine "[NVX_INSTALL] WMI connection failed: " & Hex(Err.Number)
    logFile.Close
    WScript.Quit 3
End If
Set devices = wmi.ExecQuery("SELECT PNPDeviceID, HardwareID FROM Win32_PnPEntity WHERE PNPClass='Display'")
If Err.Number <> 0 Then
    logFile.WriteLine "[NVX_INSTALL] Display-device query failed: " & Hex(Err.Number)
    logFile.Close
    WScript.Quit 4
End If
On Error GoTo 0

Set shell = CreateObject("WScript.Shell")
For Each device In devices
    logFile.WriteLine "[NVX_INSTALL] Display instance " & CStr(device.PNPDeviceID)
    exactId = ""
    If IsArray(device.HardwareID) Then
        hardwareIds = device.HardwareID
        For Each hardwareId In hardwareIds
            If UCase(Left(CStr(hardwareId), 17)) = "PCI\VEN_10DE&DEV_" Then
                ' Use the exact VEN/DEV hardware ID represented in the INF.
                parts = Split(CStr(hardwareId), "&")
                If UBound(parts) >= 1 Then
                    exactId = parts(0) & "&" & parts(1)
                    Exit For
                End If
            End If
        Next
    End If
    If exactId <> "" Then
        logFile.WriteLine "[NVX_INSTALL] Trying exact hardware ID " & exactId
        command = Chr(34) & devconPath & Chr(34) & " updateni " & _
                  Chr(34) & infPath & Chr(34) & " " & Chr(34) & exactId & Chr(34)
        result = shell.Run(command, 0, True)
        If result = 0 Then
            logFile.WriteLine "[NVX_INSTALL] DevCon accepted " & exactId
            If fso.FileExists(flagPath) Then fso.DeleteFile flagPath, True
            updated = True
        Else
            logFile.WriteLine "[NVX_INSTALL] DevCon exit=" & CStr(result) & " for " & exactId
        End If
    End If
    If updated Then Exit For
Next

If Not updated Then logFile.WriteLine "[NVX_INSTALL] No NVIDIA display update succeeded; retry flag retained."
logFile.Close
If updated Then
    WScript.Quit 0
Else
    WScript.Quit 5
End If
