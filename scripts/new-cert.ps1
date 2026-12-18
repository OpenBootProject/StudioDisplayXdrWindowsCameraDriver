<#
 Creates YOUR OWN code-signing certificate for the driver package (never reuse someone else's: whoever holds the key
 of a certificate you trust as a root can sign code your PC will accept).
   scripts\new-cert.ps1 -Out .\cert -Password <pfx password>
 Produces cert\xdrcam-dev.pfx (keep private, never commit) and cert\xdrcam-dev.cer (public, used by install.ps1).
#>
param([string]$Out = '.\cert', [Parameter(Mandatory)][string]$Password, [string]$Subject = 'CN=Studio Display Camera Dev Signing')
New-Item -ItemType Directory -Force $Out | Out-Null
$c = New-SelfSignedCertificate -Type CodeSigningCert -Subject $Subject -KeyAlgorithm RSA -KeyLength 3072 -HashAlgorithm SHA256 `
     -KeyExportPolicy Exportable -NotAfter (Get-Date).AddYears(5) -CertStoreLocation Cert:\CurrentUser\My
$sec = ConvertTo-SecureString $Password -AsPlainText -Force
Export-PfxCertificate -Cert $c -FilePath (Join-Path $Out 'xdrcam-dev.pfx') -Password $sec | Out-Null
Export-Certificate -Cert $c -FilePath (Join-Path $Out 'xdrcam-dev.cer') | Out-Null
Remove-Item "Cert:\CurrentUser\My\$($c.Thumbprint)" -Force
"created $Out\xdrcam-dev.pfx (private) and $Out\xdrcam-dev.cer (public), thumbprint $($c.Thumbprint)"
