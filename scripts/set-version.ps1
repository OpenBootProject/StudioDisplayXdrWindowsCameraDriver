# Writes the version and today's date into the INF (DriverVer). A new DriverVer is what makes Windows take a changed DLL.
param([Parameter(Mandatory)][string]$Version)   # four numbers, e.g. 1.13.0.0
if ($Version -notmatch '^\d+\.\d+\.\d+\.\d+$') { throw "version must be a.b.c.d" }
$inf = Join-Path (Split-Path -Parent $PSScriptRoot) 'src\driver\xdrcam.inf'
$date = (Get-Date).ToString('MM/dd/yyyy', (New-Object Globalization.CultureInfo 'en-US'))
$t = [IO.File]::ReadAllText($inf) -replace 'DriverVer\s*=\s*[^\r\n]+', "DriverVer   = $date,$Version"
[IO.File]::WriteAllText($inf, $t)
"DriverVer = $date,$Version"
