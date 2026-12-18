<#
 Removes everything install.ps1 added (elevated PowerShell; the Setup program's uninstaller calls this script).
   scripts\uninstall.ps1
 The signing certificate is removed only if install.ps1 was the one that added it (recorded in cert-added.txt).
#>
#Requires -RunAsAdministrator
param()
$root = 'C:\ProgramData\XdrCam'; $marker = Join-Path $root 'cert-added.txt'
$clsid = '{7B1F3E52-9C4A-4D8E-A6B3-2F50C8D9E147}'
$added = @(); if (Test-Path $marker) { $added = Get-Content $marker | Where-Object { $_ -match '^\w+ [0-9A-Fa-f]{40}$' } }

Stop-Service FrameServer, FrameServerMonitor -Force -ErrorAction SilentlyContinue
Start-Sleep 2

# driver packages
$pkgs = (pnputil /enum-drivers | Out-String) -split "(?m)^\s*$" | Where-Object { $_ -match 'xdrcam\.inf' } | ForEach-Object { if ($_ -match '(oem\d+\.inf)') { $matches[1] } }
foreach ($i in $pkgs) { pnputil /delete-driver $i /uninstall /force | Out-Host }

# display back to its original USB config
Get-ChildItem 'HKLM:\SYSTEM\CurrentControlSet\Enum\USB\VID_05AC&PID_1116' -ErrorAction SilentlyContinue | ForEach-Object {
    Remove-ItemProperty (Join-Path $_.PSPath 'Device Parameters') -Name OriginalConfigurationValue -ErrorAction SilentlyContinue
}
Get-PnpDevice | Where-Object { $_.InstanceId -match '^USB\\VID_05AC&PID_1116\\' } | ForEach-Object { pnputil /restart-device $_.InstanceId | Out-Null }

# registry, published sensor groups, files
Remove-Item "HKLM:\SOFTWARE\Classes\CLSID\$clsid" -Recurse -Force -ErrorAction SilentlyContinue
reg delete HKLM\SOFTWARE\XdrCam /f 2>$null | Out-Null
Get-ChildItem 'HKLM:\SOFTWARE\Microsoft\Windows Media Foundation\FrameServer\SensorGroups' -ErrorAction SilentlyContinue | ForEach-Object {
    if ((Get-ItemProperty $_.PSPath | Out-String) -match 'VID_05AC') { Remove-Item $_.PSPath -Recurse -Force -ErrorAction SilentlyContinue }
}
Stop-Service FrameServer, FrameServerMonitor -Force -ErrorAction SilentlyContinue
Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue

# certificate: only what the installer added
foreach ($line in $added) {
    $store, $tp = $line -split ' '
    Get-ChildItem "Cert:\LocalMachine\$store" | Where-Object Thumbprint -eq $tp | Remove-Item -Force
    "certificate $tp removed from $store"
}
if (-not $added) { "certificate was already trusted before the install - left in place" }
"uninstalled"
