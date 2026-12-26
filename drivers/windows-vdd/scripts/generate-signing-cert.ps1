<#
.SYNOPSIS
  Generates a Code-Signing-only certificate (.pfx + .cer) for SideLanternVDD.

.DESCRIPTION
  Creates a self-signed RSA 3072-bit SHA-256 certificate strictly restricted to the
  Code Signing EKU (1.3.6.1.5.5.7.3.3). Server Authentication (1.3.6.1.5.5.7.3.1)
  is intentionally excluded so the certificate cannot be abused for TLS interception.

  For official releases, run this once offline and upload the base64-encoded .pfx
  and its password to GitHub Actions secrets:
    - WINDOWS_VDD_CERT_PFX_B64
    - WINDOWS_VDD_CERT_PASSWORD

  Never commit .pfx files or passwords to Git.
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)]
  [string]$OutputDirectory,

  [string]$Subject = 'CN=SideLantern Virtual Display Driver',

  [string]$FilePrefix = 'SideLanternVDD',

  [int]$ValidYears = 10,

  [Parameter(Mandatory = $true)]
  [string]$Password,

  [switch]$Ephemeral
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$codeSigningEkuOid = '1.3.6.1.5.5.7.3.3'
$serverAuthEkuOid = '1.3.6.1.5.5.7.3.1'

if (-not (Test-Path -LiteralPath $OutputDirectory)) {
  New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
}

$resolvedOut = (Resolve-Path -LiteralPath $OutputDirectory).Path
$pfxPath = Join-Path $resolvedOut "$FilePrefix.pfx"
$cerPath = Join-Path $resolvedOut "$FilePrefix.cer"
$thumbPath = Join-Path $resolvedOut "$FilePrefix.thumbprint.txt"

$notAfter = if ($Ephemeral) {
  (Get-Date).AddDays(7)
} else {
  (Get-Date).AddYears($ValidYears)
}

# Restrict EKU strictly to Code Signing (1.3.6.1.5.5.7.3.3) as an end-entity cert (CA=false).
# Windows WinVerifyTrust rejects CA=true self-signed leaf Authenticode signers (0x80096019).
# 2.5.29.37 = Enhanced Key Usage, 2.5.29.19 = Basic Constraints.
$textExtensions = @(
  "2.5.29.37={text}$codeSigningEkuOid",
  '2.5.29.19={critical}{text}CA=false'
)

$cert = New-SelfSignedCertificate `
  -Type Custom `
  -Subject $Subject `
  -KeyAlgorithm RSA `
  -KeyLength 3072 `
  -HashAlgorithm SHA256 `
  -KeyExportPolicy Exportable `
  -KeyUsage DigitalSignature `
  -TextExtension $textExtensions `
  -CertStoreLocation 'Cert:\CurrentUser\My' `
  -NotBefore (Get-Date).AddMinutes(-5) `
  -NotAfter $notAfter

try {
  # Verify EKU restriction before exporting.
  $ekuExt = $cert.Extensions | Where-Object { $_.Oid.Value -eq '2.5.29.37' }
  if (-not $ekuExt) {
    throw 'Generated certificate is missing the Enhanced Key Usage extension.'
  }
  $ekuValues = @($ekuExt.EnhancedKeyUsages | ForEach-Object { $_.Value })
  if ($ekuValues -notcontains $codeSigningEkuOid) {
    throw "Generated certificate is missing Code Signing EKU ($codeSigningEkuOid)."
  }
  if ($ekuValues -contains $serverAuthEkuOid) {
    throw "Generated certificate MUST NOT include Server Authentication EKU ($serverAuthEkuOid)."
  }
  if ($ekuValues.Count -ne 1) {
    throw "Generated certificate has unexpected extra EKUs: $($ekuValues -join ', ')"
  }
  $bcExt = $cert.Extensions | Where-Object { $_.Oid.Value -eq '2.5.29.19' }
  if (-not $bcExt -or $bcExt.CertificateAuthority) {
    throw 'Generated certificate must be an end-entity signer (BasicConstraints CA=false).'
  }

  $securePassword = ConvertTo-SecureString -String $Password -Force -AsPlainText
  Export-PfxCertificate -Cert $cert -FilePath $pfxPath -Password $securePassword | Out-Null
  Export-Certificate -Cert $cert -FilePath $cerPath -Type CERT | Out-Null
  $thumbprint = $cert.Thumbprint.ToUpperInvariant()
  Set-Content -LiteralPath $thumbPath -Value $thumbprint -Encoding ascii -NoNewline

  Write-Host "Generated Code-Signing-only certificate:"
  Write-Host "  Subject:    $($cert.Subject)"
  Write-Host "  Thumbprint: $thumbprint"
  Write-Host "  EKUs:       $($ekuValues -join ', ')"
  Write-Host "  NotAfter:   $($cert.NotAfter.ToString('o'))"
  Write-Host "  PFX:        $pfxPath"
  Write-Host "  CER:        $cerPath"
} finally {
  Remove-Item -LiteralPath "Cert:\CurrentUser\My\$($cert.Thumbprint)" -ErrorAction SilentlyContinue
}
