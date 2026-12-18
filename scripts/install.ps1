<#
 Installs the Studio Display camera driver (elevated PowerShell; the Setup program calls this script).
   scripts\install.ps1 -Package .\build\pkg -Cert .\certs\openboot-driver-signing.cer
 Steps (uninstall.ps1 undoes all of them):
   1. trusts the project's signing certificate in LocalMachine Root + TrustedPublisher, ONLY if it is not trusted there yet
      (what was added is recorded, so uninstall removes only what this installer added)
   2. copies xdrcamsrc.dll + hevcdec.dll to C:\ProgramData\XdrCam\bin and registers the camera source COM class
   3. creates HKLM\SOFTWARE\XdrCam (per-display settings, writable by users)
   4. adds the driver package to the driver store and installs it on the Studio Display cameras
   5. makes the display use its USB config 3 (the one that carries the HEVC stream with Center Stage)
   6. restarts the display's USB interfaces and the Windows Camera Frame Server
 No Test Mode. Secure Boot can stay on. Log: C:\ProgramData\XdrCam\install.log
#>
#Requires -RunAsAdministrator
param([string]$Package = '.\build\pkg', [Parameter(Mandatory)][string]$Cert, [switch]$Quiet)
$ErrorActionPreference = 'Stop'
$root = 'C:\ProgramData\XdrCam'; $bin = Join-Path $root 'bin'; $marker = Join-Path $root 'cert-added.txt'
$clsid = '{7B1F3E52-9C4A-4D8E-A6B3-2F50C8D9E147}'
New-Item -ItemType Directory -Force $bin | Out-Null
Start-Transcript -Path (Join-Path $root 'install.log') -Append | Out-Null
try {
    $Package = (Resolve-Path $Package).Path
    foreach ($f in 'xdrcam.inf', 'xdrcam.cat', 'xdrcamsrc.dll', 'hevcdec.dll') { if (-not (Test-Path (Join-Path $Package $f))) { throw "missing $f in $Package" } }

    # 1. certificate: only add what is not there yet
    $certObj = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2((Resolve-Path $Cert).Path)
    $tp = $certObj.Thumbprint
    foreach ($s in 'Root', 'TrustedPublisher') {
        if (Get-ChildItem "Cert:\LocalMachine\$s" | Where-Object Thumbprint -eq $tp) { "certificate $tp already trusted in $s - left as it is" }
        else {
            Import-Certificate -FilePath $Cert -CertStoreLocation "Cert:\LocalMachine\$s" | Out-Null
            Add-Content $marker "$s $tp"; "certificate $tp added to $s"
        }
    }

    # 2. files and COM registration
    Stop-Service FrameServer, FrameServerMonitor -Force -ErrorAction SilentlyContinue
    Start-Sleep 2
    Copy-Item (Join-Path $Package 'xdrcamsrc.dll') $bin -Force
    Copy-Item (Join-Path $Package 'hevcdec.dll') $bin -Force
    icacls $root /grant '*S-1-5-19:(OI)(CI)M' '*S-1-1-0:(OI)(CI)RX' | Out-Null   # LocalService modify, Everyone read+execute
    $k = "HKLM:\SOFTWARE\Classes\CLSID\$clsid\InprocServer32"
    New-Item -Path $k -Force | Out-Null
    Set-ItemProperty $k '(default)' (Join-Path $bin 'xdrcamsrc.dll')
    Set-ItemProperty $k 'ThreadingModel' 'Both'

    # 3. settings key
    $rk = [Microsoft.Win32.Registry]::LocalMachine.CreateSubKey('SOFTWARE\XdrCam')
    $acl = $rk.GetAccessControl()
    $acl.AddAccessRule((New-Object System.Security.AccessControl.RegistryAccessRule('BUILTIN\Users', 'SetValue,QueryValues,ReadKey', 'ContainerInherit', 'None', 'Allow')))
    $rk.SetAccessControl($acl); $rk.Close()

    # 4. driver package
    pnputil /add-driver (Join-Path $Package 'xdrcam.inf') /install | Out-Host

    # 5. USB config 3 (OriginalConfigurationValue 2 = zero-based index)
    Get-ChildItem 'HKLM:\SYSTEM\CurrentControlSet\Enum\USB\VID_05AC&PID_1116' -ErrorAction SilentlyContinue | ForEach-Object {
        $p = Join-Path $_.PSPath 'Device Parameters'
        if (-not (Test-Path $p)) { New-Item $p -Force | Out-Null }
        New-ItemProperty $p -Name OriginalConfigurationValue -Value 2 -PropertyType DWord -Force | Out-Null
        "display $($_.PSChildName): config 3 selected"
    }

    # 6. restart the devices and the camera service
    Get-PnpDevice | Where-Object { $_.InstanceId -match '^USB\\VID_05AC&PID_1116\\' } | ForEach-Object { pnputil /restart-device $_.InstanceId | Out-Null }
    Start-Sleep 8
    Stop-Service FrameServer, FrameServerMonitor -Force -ErrorAction SilentlyContinue
    "installed"
    if (-not $Quiet) { "Open the Camera app or Settings > Bluetooth & devices > Cameras. Tool: csctl status" }
    $code = 0
} catch { "ERROR: $($_.Exception.Message)"; $code = 1 }
Stop-Transcript | Out-Null
exit $code
