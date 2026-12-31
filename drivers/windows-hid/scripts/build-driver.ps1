<#
.SYNOPSIS
  Builds, stamps, catalogs, signs, verifies, and packages SideLanternHID (x64 Release).

.DESCRIPTION
  Runs deterministic MSBuild compilation against WDK NuGet packages (10.0.26100.6584),
  asserts Gate 0 presence of vhf.h and VhfUm.lib, verifies inbox VhfUm.dll / vhf.sys
  are NOT redistributed, executes stampinf + inf2cat, signs SideLanternHID.dll and
  sidelanternhid.cat with a strict Code-Signing-only certificate (RFC 3161 timestamped),
  and packages SideLanternHID-x64.zip with manifest.json and SHA-256 digests.
#>
[CmdletBinding()]
param(
  [string]$Version = '1.0.0',
  [string]$Configuration = 'Release',
  [string]$Platform = 'x64',
  [string]$OutputDirectory = '',
  [string]$PfxPath = '',
  [string]$PfxPassword = '',
  [string]$CerPath = '',
  [string]$TimestampUrl = 'http://timestamp.digicert.com',
  [switch]$SkipTimestampOnFailure,
  [switch]$IsEphemeralCert,
  [string]$ArchiveName = 'SideLanternHID-x64.zip'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$codeSigningEkuOid = '1.3.6.1.5.5.7.3.3'
$serverAuthEkuOid = '1.3.6.1.5.5.7.3.1'

$driverRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$packagesDir = Join-Path $driverRoot 'packages'
$srcDir = Join-Path $driverRoot 'src'
$solutionPath = Join-Path $driverRoot 'SideLanternHID.sln'
$packagesConfigPath = Join-Path $driverRoot 'packages.config'

if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
  $OutputDirectory = Join-Path $driverRoot 'dist'
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$OutputDirectory = (Resolve-Path -LiteralPath $OutputDirectory).Path

$stageDir = Join-Path $OutputDirectory 'stage'
if (Test-Path -LiteralPath $stageDir) {
  Remove-Item -LiteralPath $stageDir -Recurse -Force
}
New-Item -ItemType Directory -Path $stageDir -Force | Out-Null

function Find-WdkArtifact {
  param(
    [Parameter(Mandatory = $true)][string]$FileName,
    [string[]]$PreferredSubpaths = @()
  )

  if (Test-Path -LiteralPath $packagesDir) {
    foreach ($sub in $PreferredSubpaths) {
      $foundFiles = @(Get-ChildItem -Path $packagesDir -Filter $FileName -Recurse -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -like "*$sub*" } |
        Sort-Object FullName -Descending)
      if ($foundFiles.Count -gt 0) {
        return $foundFiles[0].FullName
      }
    }
    $anyFiles = @(Get-ChildItem -Path $packagesDir -Filter $FileName -Recurse -ErrorAction SilentlyContinue |
      Sort-Object FullName -Descending)
    if ($anyFiles.Count -gt 0) {
      return $anyFiles[0].FullName
    }
  }

  $kitsRoot = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10'
  if (Test-Path -LiteralPath $kitsRoot) {
    foreach ($sub in $PreferredSubpaths) {
      $kitPreferred = @(Get-ChildItem -Path $kitsRoot -Filter $FileName -Recurse -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -like "*$sub*" } |
        Sort-Object FullName -Descending)
      if ($kitPreferred.Count -gt 0) {
        return $kitPreferred[0].FullName
      }
    }
    $kitFiles = @(Get-ChildItem -Path $kitsRoot -Filter $FileName -Recurse -ErrorAction SilentlyContinue |
      Sort-Object FullName -Descending)
    if ($kitFiles.Count -gt 0) {
      return $kitFiles[0].FullName
    }
  }

  return $null
}

function Find-WdkTool {
  param(
    [Parameter(Mandatory = $true)][string]$ToolName,
    [string[]]$PreferredSubpaths = @()
  )

  $resolved = Find-WdkArtifact -FileName $ToolName -PreferredSubpaths $PreferredSubpaths
  if ($resolved) {
    return $resolved
  }

  $cmd = Get-Command $ToolName -ErrorAction SilentlyContinue
  if ($cmd) {
    return $cmd.Source
  }

  throw "Required WDK/SDK tool not found: $ToolName"
}

function Assert-CodeSigningOnlyCert {
  param([Parameter(Mandatory = $true)][System.Security.Cryptography.X509Certificates.X509Certificate2]$Cert)

  $ekuExt = $Cert.Extensions | Where-Object { $_.Oid.Value -eq '2.5.29.37' }
  if (-not $ekuExt) {
    throw "Certificate $($Cert.Thumbprint) is missing the Enhanced Key Usage extension."
  }
  $ekuValues = @($ekuExt.EnhancedKeyUsages | ForEach-Object { $_.Value })
  if ($ekuValues -notcontains $codeSigningEkuOid) {
    throw "Certificate $($Cert.Thumbprint) lacks Code Signing EKU ($codeSigningEkuOid)."
  }
  if ($ekuValues -contains $serverAuthEkuOid) {
    throw "Certificate $($Cert.Thumbprint) MUST NOT contain Server Authentication EKU ($serverAuthEkuOid)."
  }
  if ($ekuValues.Count -ne 1) {
    throw "Certificate $($Cert.Thumbprint) has unexpected extra EKUs: $($ekuValues -join ', ')"
  }
  $bcExt = $Cert.Extensions | Where-Object { $_.Oid.Value -eq '2.5.29.19' }
  if (-not $bcExt -or $bcExt.CertificateAuthority) {
    throw "Certificate $($Cert.Thumbprint) must be an end-entity signer (BasicConstraints CA=false)."
  }
  Write-Host "Verified strict Code-Signing-only end-entity cert on $($Cert.Thumbprint): EKU=$($ekuValues -join ', '), CA=false"
}

function Invoke-SignFile {
  param(
    [Parameter(Mandatory = $true)][string]$SignTool,
    [Parameter(Mandatory = $true)][string]$FilePath,
    [Parameter(Mandatory = $true)][string]$Pfx,
    [Parameter(Mandatory = $true)][string]$Password
  )

  $argsWithTs = @(
    'sign', '/fd', 'SHA256',
    '/f', $Pfx, '/p', $Password,
    '/tr', $TimestampUrl, '/td', 'SHA256',
    $FilePath
  )
  & $SignTool @argsWithTs
  if ($LASTEXITCODE -eq 0) {
    return
  }

  if (-not $SkipTimestampOnFailure) {
    throw "signtool sign (timestamped) failed for $FilePath with exit code $LASTEXITCODE"
  }

  Write-Warning "Timestamped signing failed for $FilePath (exit $LASTEXITCODE); retrying without timestamp."
  & $SignTool 'sign' '/fd' 'SHA256' '/f' $Pfx '/p' $Password $FilePath
  if ($LASTEXITCODE -ne 0) {
    throw "signtool sign failed for $FilePath with exit code $LASTEXITCODE"
  }
}

# Step 1: Restore WDK/SDK NuGet packages if not already restored.
if (-not (Test-Path -LiteralPath $packagesDir)) {
  $nuget = Get-Command nuget.exe -ErrorAction SilentlyContinue
  if (-not $nuget) {
    throw 'nuget.exe is required to restore WDK NuGet packages.'
  }
  Write-Host "Restoring NuGet packages from $packagesConfigPath..."
  & $nuget.Source restore $packagesConfigPath -PackagesDirectory $packagesDir -NonInteractive
  if ($LASTEXITCODE -ne 0) {
    throw "nuget restore failed with exit code $LASTEXITCODE"
  }
}

# Gate 0: Assert vhf.h and target-arch VhfUm.lib exist in WDK NuGet packages or Windows Kits.
$libArchSubpath = if ($Platform -ieq 'ARM64') { '\um\arm64\' } else { '\um\x64\' }
$vhfHeader = Find-WdkArtifact -FileName 'vhf.h' -PreferredSubpaths @('\um\', '\shared\')
$vhfUmLib = Find-WdkArtifact -FileName 'VhfUm.lib' -PreferredSubpaths @($libArchSubpath)
if (-not $vhfHeader) {
  throw 'Gate 0 FAILED: vhf.h not found in WDK NuGet packages or Windows Kits.'
}
if (-not $vhfUmLib) {
  throw "Gate 0 FAILED: VhfUm.lib ($libArchSubpath) not found in WDK NuGet packages or Windows Kits."
}
Write-Host "Gate 0 PASSED:"
Write-Host "  vhf.h:     $vhfHeader"
Write-Host "  VhfUm.lib: $vhfUmLib"

# Step 1.5: Discover WDK/SDK tools and prepend their directories to PATH BEFORE MSBuild.
$stampinf = Find-WdkTool -ToolName 'stampinf.exe' -PreferredSubpaths @('\x64\', '\x86\')
$inf2cat = Find-WdkTool -ToolName 'inf2cat.exe' -PreferredSubpaths @('\x86\', '\x64\')
$signtool = Find-WdkTool -ToolName 'signtool.exe' -PreferredSubpaths @('\x64\signtool.exe', '\x86\signtool.exe')

$toolDirs = New-Object 'System.Collections.Generic.List[string]'
foreach ($candidate in @(
  (Split-Path -Path $stampinf -Parent),
  (Split-Path -Path $inf2cat -Parent),
  (Split-Path -Path $signtool -Parent)
)) {
  if (-not [string]::IsNullOrWhiteSpace($candidate) -and -not $toolDirs.Contains($candidate)) {
    $toolDirs.Add($candidate)
  }
}
$extraBins = @(
  'Microsoft.Windows.WDK.x64.*\c\bin\*\x64',
  'Microsoft.Windows.WDK.x64.*\c\bin\*\x86',
  'Microsoft.Windows.WDK.x64.*\c\bin\x86',
  'Microsoft.Windows.WDK.x64.*\c\bin\x64',
  'Microsoft.Windows.SDK.CPP.*\c\bin\*\x64',
  'Microsoft.Windows.SDK.CPP.*\c\bin\*\x86'
)
foreach ($pattern in $extraBins) {
  $resolved = @(Get-Item -Path (Join-Path $packagesDir $pattern) -ErrorAction SilentlyContinue | Where-Object { $_.PSIsContainer })
  foreach ($dir in $resolved) {
    if (-not $toolDirs.Contains($dir.FullName)) {
      $toolDirs.Add($dir.FullName)
    }
  }
}
$env:PATH = (($toolDirs -join ';') + ';' + $env:PATH)

# Step 2: Locate 64-bit MSBuild.exe.
function Find-MSBuildX64 {
  $candidates = @(Get-Command msbuild.exe -All -ErrorAction SilentlyContinue | ForEach-Object { $_.Source })
  $amd64Hit = $candidates | Where-Object { $_ -match '\\amd64\\msbuild\.exe$' } | Select-Object -First 1
  if ($amd64Hit) {
    return $amd64Hit
  }
  $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
  if (Test-Path -LiteralPath $vswhere -PathType Leaf) {
    $vsMsbuild = & $vswhere -latest -version '[17.0,18.0)' -requires Microsoft.Component.MSBuild -find 'MSBuild\Current\Bin\amd64\MSBuild.exe' | Select-Object -First 1
    if ($vsMsbuild -and (Test-Path -LiteralPath $vsMsbuild -PathType Leaf)) {
      return $vsMsbuild
    }
    $anyVsMsbuild = & $vswhere -latest -requires Microsoft.Component.MSBuild -find 'MSBuild\Current\Bin\amd64\MSBuild.exe' | Select-Object -First 1
    if ($anyVsMsbuild -and (Test-Path -LiteralPath $anyVsMsbuild -PathType Leaf)) {
      return $anyVsMsbuild
    }
  }
  if ($candidates.Count -gt 0) {
    return $candidates[0]
  }
  throw 'msbuild.exe not found on PATH or via vswhere.'
}

$msbuildPath = Find-MSBuildX64
Write-Host "Resolved MSBuild: $msbuildPath"

$buildOutDir = Join-Path $driverRoot "bin\$Platform\$Configuration\"
Write-Host "Building $solutionPath ($Configuration|$Platform)..."
& $msbuildPath $solutionPath `
  "/p:Configuration=$Configuration" `
  "/p:Platform=$Platform" `
  "/p:OutDir=$buildOutDir" `
  '/p:PreferredToolArchitecture=x64' `
  '/p:SignMode=Off' `
  '/p:TestCertificate=' `
  '/p:DriverTargetPlatform=Universal' `
  '/m'
if ($LASTEXITCODE -ne 0) {
  throw "MSBuild failed with exit code $LASTEXITCODE"
}

$dllFiles = @(Get-ChildItem -Path $buildOutDir -Filter 'SideLanternHID.dll' -Recurse -File)
if ($dllFiles.Count -eq 0) {
  throw "SideLanternHID.dll was not produced under $buildOutDir"
}
$builtDll = $dllFiles[0].FullName
Copy-Item -LiteralPath $builtDll -Destination (Join-Path $stageDir 'SideLanternHID.dll') -Force
Copy-Item -LiteralPath (Join-Path $srcDir 'SideLanternHID.inf') -Destination (Join-Path $stageDir 'SideLanternHID.inf') -Force
Copy-Item -LiteralPath (Join-Path $driverRoot 'LICENSE.txt') -Destination (Join-Path $stageDir 'LICENSE.txt') -Force
Copy-Item -LiteralPath (Join-Path $driverRoot 'NOTICE.txt') -Destination (Join-Path $stageDir 'NOTICE.txt') -Force

# Explicit inbox component guard: NEVER redistribute VhfUm.dll or vhf.sys.
foreach ($forbidden in @('VhfUm.dll', 'vhf.sys')) {
  $hit = Get-ChildItem -Path $stageDir -Filter $forbidden -Recurse -ErrorAction SilentlyContinue
  if ($hit) {
    throw "Refusing to package inbox Windows component: $forbidden"
  }
}

# Step 3: Stamp INF version/date/architecture.
$infPath = Join-Path $stageDir 'SideLanternHID.inf'
$infArch = if ($Platform -ieq 'x64') { 'amd64' } elseif ($Platform -ieq 'ARM64') { 'arm64' } else { $Platform }
$infVer = if ($Version -match '^\d+\.\d+\.\d+\.\d+$') {
  $Version
} elseif ($Version -match '^\d+\.\d+\.\d+$') {
  $runNum = 0
  if (-not [string]::IsNullOrWhiteSpace($env:GITHUB_RUN_NUMBER) -and [int]::TryParse($env:GITHUB_RUN_NUMBER, [ref]$runNum) -and $runNum -gt 0) {
    $buildNum = 1 + ($runNum % 65534)
    "$Version.$buildNum"
  } else {
    "$Version.0"
  }
} else {
  '1.0.0.0'
}
$stampDate = (Get-Date).ToString('MM/dd/yyyy')

Write-Host "Running stampinf ($stampinf) -a $infArch -d $stampDate -v $infVer -u 2.25.0..."
& $stampinf -f $infPath -a $infArch -d $stampDate -v $infVer -u '2.25.0'
if ($LASTEXITCODE -ne 0) {
  throw "stampinf failed with exit code $LASTEXITCODE"
}

# Step 4: Generate catalog via inf2cat.
$inf2catOs = if ($Platform -ieq 'ARM64') { '10_VB_ARM64' } else { '10_VB_X64' }
Write-Host "Running inf2cat ($inf2cat) /driver:$stageDir /os:$inf2catOs..."
& $inf2cat "/driver:$stageDir" "/os:$inf2catOs" '/uselocaltime'
if ($LASTEXITCODE -ne 0) {
  throw "inf2cat failed with exit code $LASTEXITCODE"
}

$catPath = Join-Path $stageDir 'sidelanternhid.cat'
if (-not (Test-Path -LiteralPath $catPath -PathType Leaf)) {
  throw "Expected catalog file not produced: $catPath"
}

# Step 5: Sign DLL and CAT with strict Code-Signing-only certificate.
if ([string]::IsNullOrWhiteSpace($PfxPath)) {
  throw 'PfxPath must be provided (reuse WINDOWS_VDD_CERT_PFX_B64 or generate an ephemeral cert for non-release CI).'
}
if (-not (Test-Path -LiteralPath $PfxPath -PathType Leaf)) {
  throw "Signing certificate PFX not found: $PfxPath"
}

$securePassword = ConvertTo-SecureString -String $PfxPassword -Force -AsPlainText
$pfxCert = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($PfxPath, $securePassword)
try {
  Assert-CodeSigningOnlyCert -Cert $pfxCert
  $thumbprint = $pfxCert.Thumbprint.ToUpperInvariant()

  $stagedCerPath = Join-Path $stageDir 'SideLanternHID.cer'
  if (-not [string]::IsNullOrWhiteSpace($CerPath) -and (Test-Path -LiteralPath $CerPath -PathType Leaf)) {
    $cerCert = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($CerPath)
    try {
      Assert-CodeSigningOnlyCert -Cert $cerCert
      $cerThumbprint = $cerCert.Thumbprint.ToUpperInvariant()
      if ($cerThumbprint -ne $thumbprint) {
        throw "Provided CerPath thumbprint ($cerThumbprint) does not match PFX thumbprint ($thumbprint)."
      }
    } finally {
      $cerCert.Dispose()
    }
    Copy-Item -LiteralPath $CerPath -Destination $stagedCerPath -Force
  } else {
    Export-Certificate -Cert $pfxCert -FilePath $stagedCerPath -Type CERT | Out-Null
  }
} finally {
  $pfxCert.Dispose()
}

$stagedDllPath = Join-Path $stageDir 'SideLanternHID.dll'

Write-Host "Signing SideLanternHID.dll and sidelanternhid.cat with thumbprint $thumbprint..."
Invoke-SignFile -SignTool $signtool -FilePath $stagedDllPath -Pfx $PfxPath -Password $PfxPassword
Invoke-SignFile -SignTool $signtool -FilePath $catPath -Pfx $PfxPath -Password $PfxPassword

# Step 6: Verify Authenticode signatures and signer thumbprint/EKU directly on signed files.
foreach ($signedFile in @($stagedDllPath, $catPath)) {
  $sig = Get-AuthenticodeSignature -LiteralPath $signedFile
  if (-not $sig.SignerCertificate) {
    throw "No signer certificate found on $signedFile"
  }
  if ($sig.SignerCertificate.Thumbprint.ToUpperInvariant() -ne $thumbprint) {
    throw "Unexpected signer thumbprint on ${signedFile}: $($sig.SignerCertificate.Thumbprint)"
  }
  Assert-CodeSigningOnlyCert -Cert $sig.SignerCertificate
  if ($sig.Status -notin @('Valid', 'UnknownError')) {
    throw "Unexpected Authenticode signature status on ${signedFile}: $($sig.Status) ($($sig.StatusMessage))"
  }
  Write-Host "Verified signature on $signedFile (status=$($sig.Status), thumbprint=$thumbprint)"
}

# Step 7: Write manifest.json with SHA-256 digests and package archive.
$files = @{}
foreach ($name in @('SideLanternHID.dll', 'SideLanternHID.inf', 'sidelanternhid.cat', 'SideLanternHID.cer', 'LICENSE.txt', 'NOTICE.txt')) {
  $full = Join-Path $stageDir $name
  $files[$name] = (Get-FileHash -LiteralPath $full -Algorithm SHA256).Hash.ToUpperInvariant()
}

$manifest = [ordered]@{
  name = 'SideLanternHID'
  version = $Version
  infVersion = $infVer
  protocolVersion = '1.0.0'
  platform = $Platform
  hardwareId = 'Root\SideLantern\HID'
  slotHardwareId = 'SWD\SideLantern\HID_Slot'
  controlInterfaceGuid = '{6A3C2E81-5D4B-4F19-9E72-1C8B4A0D3F56}'
  slotInterfaceGuid = '{B84D71F2-9E03-4C5A-8216-7F3E5D9A2C41}'
  certThumbprint = $thumbprint
  ephemeralCert = [bool]$IsEphemeralCert
  commit = if ($env:GITHUB_SHA) { $env:GITHUB_SHA } else { '' }
  builtAtUtc = (Get-Date).ToUniversalTime().ToString('o')
  sha256 = $files
}

$manifestPath = Join-Path $stageDir 'manifest.json'
$manifestJson = $manifest | ConvertTo-Json -Depth 4
[System.IO.File]::WriteAllText($manifestPath, $manifestJson + "`n", [System.Text.UTF8Encoding]::new($false))

$archivePath = Join-Path $OutputDirectory $ArchiveName
if (Test-Path -LiteralPath $archivePath) {
  Remove-Item -LiteralPath $archivePath -Force
}
Compress-Archive -Path (Join-Path $stageDir '*') -DestinationPath $archivePath -CompressionLevel Optimal

$archiveSha = (Get-FileHash -LiteralPath $archivePath -Algorithm SHA256).Hash.ToLowerInvariant()
Set-Content -LiteralPath (Join-Path $OutputDirectory 'SHA256SUMS-sidelantern-hid.txt') -Value "$archiveSha  $ArchiveName" -Encoding ascii

Write-Host "Packaged $archivePath ($((Get-Item -LiteralPath $archivePath).Length) bytes, sha256=$archiveSha)"
