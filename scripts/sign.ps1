# Signs files with the project certificate. The password comes from -Password or the PFX_PASSWORD environment variable.
param([Parameter(Mandatory)][string]$Pfx, [string]$Password = $env:PFX_PASSWORD, [Parameter(Mandatory)][string[]]$Files)
if (-not $Password) { throw "no pfx password (use -Password or PFX_PASSWORD)" }
$c = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($Pfx, $Password, [System.Security.Cryptography.X509Certificates.X509KeyStorageFlags]::EphemeralKeySet)
foreach ($f in ($Files | ForEach-Object { $_ -split ',' })) {   # powershell -File passes a comma list as one string
    Set-AuthenticodeSignature -FilePath $f -Certificate $c -HashAlgorithm SHA256 | Out-Null
    $t = (Get-AuthenticodeSignature $f).SignerCertificate.Thumbprint
    if ($t -ne $c.Thumbprint) { throw "signing failed: $f" }
    "$(Split-Path $f -Leaf) signed: $t"
}
