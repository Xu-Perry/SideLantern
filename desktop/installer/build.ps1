param(
    [Parameter(Mandatory)][string] $TauriExecutable,
    [Parameter(Mandatory)][string] $EngineDirectory,
    [Parameter(Mandatory)][string] $Makensis,
    [Parameter(Mandatory)][string] $ResourceEditor,
    [Parameter(Mandatory)][string] $OutputDirectory,
    [string] $ServiceExecutable,
    [string] $TsnetExecutable,
    [string] $EasytierExecutable,
    [string] $PlayerExecutable,
    [string] $PlayerDllDirectory,
    [string] $ViGEmBusInstaller,
    [switch] $WithoutViGEmBus,
    [string] $VirtualDisplayArchive,
    [string] $VirtualDisplaySha256,
    [string] $VirtualDisplayDirectory,
    [switch] $AllowEphemeralVddCert,
    [string] $VirtualHidArchive,
    [string] $VirtualHidSha256,
    [string] $VirtualHidDirectory,
    [switch] $AllowEphemeralHidCert,
    [string] $SignTool,
    [switch] $KeepStaging
)

$ErrorActionPreference = 'Stop'
$desktop = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$repository = (Resolve-Path -LiteralPath (Join-Path $desktop '..')).Path
$package = Get-Content -LiteralPath (Join-Path $desktop 'package.json') -Raw | ConvertFrom-Json
$encoder = [System.Text.UTF8Encoding]::new($true)
$compiler = Join-Path $env:SystemRoot 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
$TauriExecutable = (Resolve-Path -LiteralPath $TauriExecutable).Path
$EngineDirectory = (Resolve-Path -LiteralPath $EngineDirectory).Path
$Makensis = (Resolve-Path -LiteralPath $Makensis).Path
$ResourceEditor = (Resolve-Path -LiteralPath $ResourceEditor).Path
$appIcon = Join-Path $desktop 'assets\app.ico'
$tauriConf = Get-Content -LiteralPath (Join-Path $desktop 'src-tauri\tauri.conf.json') -Raw | ConvertFrom-Json
$cargoToml = Get-Content -LiteralPath (Join-Path $desktop 'src-tauri\Cargo.toml') -Raw
$cargoVersionMatch = [regex]::Match($cargoToml, '(?m)^version\s*=\s*"([^"]+)"')
$cargoVersion = if ($cargoVersionMatch.Success) { $cargoVersionMatch.Groups[1].Value } else { '' }
if ($tauriConf.version -ne $package.version -or $cargoVersion -ne $package.version) {
    throw "Version mismatch: desktop/package.json=$($package.version), tauri.conf.json=$($tauriConf.version), Cargo.toml=$cargoVersion"
}

function Assert-X64Executable([string] $Path) {
    $file = [System.IO.File]::OpenRead($Path)
    try {
        $reader = [System.IO.BinaryReader]::new($file)
        if ($reader.ReadUInt16() -ne 0x5A4D) { throw "Not a PE executable: $Path" }
        $file.Position = 0x3C
        $file.Position = $reader.ReadUInt32()
        if ($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664) {
            throw "Expected an AMD64 executable: $Path"
        }
    } finally {
        $file.Dispose()
    }
}

function Copy-BundleItem([System.IO.FileSystemInfo] $Item, [string] $Destination) {
    if ($Item.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
        throw "Release payload contains a redirected path: $($Item.FullName)"
    }
    if ($Item.PSIsContainer) {
        $target = Join-Path $Destination $Item.Name
        New-Item -ItemType Directory -Path $target -Force | Out-Null
        foreach ($child in Get-ChildItem -LiteralPath $Item.FullName -Force) {
            Copy-BundleItem $child $target
        }
        return
    }
    Copy-Item -LiteralPath $Item.FullName -Destination $Destination
}

function Assert-SideLanternVddPackage([string] $Directory, [bool] $AllowEphemeral) {
    $codeSigningEkuOid = '1.3.6.1.5.5.7.3.3'
    $serverAuthEkuOid = '1.3.6.1.5.5.7.3.1'
    $required = @('SideLanternVDD.inf', 'SideLanternVDD.dll', 'sidelanternvdd.cat', 'SideLanternVDD.cer', 'manifest.json', 'LICENSE.txt', 'NOTICE.txt')
    foreach ($name in $required) {
        $itemPath = Join-Path $Directory $name
        if (-not (Test-Path -LiteralPath $itemPath -PathType Leaf)) {
            throw "SideLanternVDD package is missing required file: $name"
        }
        $item = Get-Item -LiteralPath $itemPath
        if ($item.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
            throw "SideLanternVDD package file cannot be a reparse point: $name"
        }
    }

    $manifest = Get-Content -LiteralPath (Join-Path $Directory 'manifest.json') -Raw | ConvertFrom-Json
    if ($manifest.name -ne 'SideLanternVDD') {
        throw "Unexpected SideLanternVDD name in manifest.json: $($manifest.name)"
    }
    if (-not $manifest.version -or ([string]$manifest.version) -notmatch '^\d+\.\d+\.\d+') {
        throw "Invalid SideLanternVDD version in manifest.json: $($manifest.version)"
    }
    if ($manifest.hardwareId -ne 'Root\SideLantern\VDD') {
        throw "Unexpected SideLanternVDD hardwareId in manifest.json: $($manifest.hardwareId)"
    }
    $manifestThumb = ([string]$manifest.certThumbprint).Replace(' ', '').Replace(':', '').ToUpperInvariant()
    if ($manifestThumb -notmatch '^[0-9A-F]{40}$') {
        throw "Invalid SideLanternVDD certThumbprint in manifest.json: $($manifest.certThumbprint)"
    }
    if (-not $AllowEphemeral -and $manifest.ephemeralCert) {
        throw 'Refusing to bundle an ephemerally signed SideLanternVDD package in a release installer build.'
    }
    if (-not $manifest.sha256) {
        throw 'SideLanternVDD manifest.json is missing sha256 digests.'
    }
    foreach ($reqName in @('SideLanternVDD.inf', 'SideLanternVDD.dll', 'sidelanternvdd.cat', 'SideLanternVDD.cer')) {
        if (-not $manifest.sha256.PSObject.Properties[$reqName]) {
            throw "SideLanternVDD manifest.json is missing required SHA-256 entry: $reqName"
        }
    }
    foreach ($prop in $manifest.sha256.PSObject.Properties) {
        if ([string]::IsNullOrWhiteSpace($prop.Name) -or $prop.Name -match '[\\/]' -or $prop.Name -eq '.' -or $prop.Name -eq '..') {
            throw "SideLanternVDD manifest.json contains an invalid file name: $($prop.Name)"
        }
        $target = Join-Path $Directory $prop.Name
        if (-not (Test-Path -LiteralPath $target -PathType Leaf)) {
            throw "SideLanternVDD manifest references missing file: $($prop.Name)"
        }
        $targetItem = Get-Item -LiteralPath $target
        if ($targetItem.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
            throw "SideLanternVDD manifest file cannot be a reparse point: $($prop.Name)"
        }
        $expectedHash = ([string]$prop.Value).Trim().ToUpperInvariant()
        if ($expectedHash -notmatch '^[0-9A-F]{64}$') {
            throw "SideLanternVDD manifest.json contains invalid SHA-256 digest for $($prop.Name): $expectedHash"
        }
        $actualHash = (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToUpperInvariant()
        if ($actualHash -ne $expectedHash) {
            throw "SideLanternVDD SHA-256 mismatch for $($prop.Name): expected $expectedHash, got $actualHash"
        }
    }

    $cerPath = Join-Path $Directory 'SideLanternVDD.cer'
    $cert = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($cerPath)
    try {
        if ($cert.Thumbprint.ToUpperInvariant() -ne $manifestThumb) {
            throw "SideLanternVDD certificate thumbprint mismatch: cert=$($cert.Thumbprint), manifest=$manifestThumb"
        }
        $ekuExt = $cert.Extensions | Where-Object { $_.Oid.Value -eq '2.5.29.37' }
        if (-not $ekuExt) {
            throw 'SideLanternVDD.cer is missing the Enhanced Key Usage extension.'
        }
        $ekus = @($ekuExt.EnhancedKeyUsages | ForEach-Object { $_.Value })
        if ($ekus -contains $serverAuthEkuOid -or $ekus.Count -ne 1 -or $ekus[0] -ne $codeSigningEkuOid) {
            throw "SideLanternVDD.cer EKU check failed. Expected strictly $codeSigningEkuOid, got: $($ekus -join ', ')"
        }
        $bcExt = $cert.Extensions | Where-Object { $_.Oid.Value -eq '2.5.29.19' }
        if (-not $bcExt -or $bcExt.CertificateAuthority) {
            throw 'SideLanternVDD.cer must be an end-entity certificate (BasicConstraints CA=false).'
        }
    } finally {
        $cert.Reset()
    }
    Write-Host "SideLanternVDD package verified (version=$($manifest.version), thumbprint=$($manifest.certThumbprint), ephemeral=$($manifest.ephemeralCert))."
}

function Assert-SideLanternHidPackage([string] $Directory, [bool] $AllowEphemeral) {
    $codeSigningEkuOid = '1.3.6.1.5.5.7.3.3'
    $serverAuthEkuOid = '1.3.6.1.5.5.7.3.1'
    $required = @('SideLanternHID.inf', 'SideLanternHID.dll', 'sidelanternhid.cat', 'SideLanternHID.cer', 'manifest.json', 'LICENSE.txt', 'NOTICE.txt')
    foreach ($name in $required) {
        $itemPath = Join-Path $Directory $name
        if (-not (Test-Path -LiteralPath $itemPath -PathType Leaf)) {
            throw "SideLanternHID package is missing required file: $name"
        }
        $item = Get-Item -LiteralPath $itemPath
        if ($item.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
            throw "SideLanternHID package file cannot be a reparse point: $name"
        }
    }

    $manifest = Get-Content -LiteralPath (Join-Path $Directory 'manifest.json') -Raw | ConvertFrom-Json
    if ($manifest.name -ne 'SideLanternHID') {
        throw "Unexpected SideLanternHID name in manifest.json: $($manifest.name)"
    }
    if (-not $manifest.version -or ([string]$manifest.version) -notmatch '^\d+\.\d+\.\d+') {
        throw "Invalid SideLanternHID version in manifest.json: $($manifest.version)"
    }
    if ($manifest.hardwareId -ne 'Root\SideLantern\HID') {
        throw "Unexpected SideLanternHID hardwareId in manifest.json: $($manifest.hardwareId)"
    }
    $manifestThumb = ([string]$manifest.certThumbprint).Replace(' ', '').Replace(':', '').ToUpperInvariant()
    if ($manifestThumb -notmatch '^[0-9A-F]{40}$') {
        throw "Invalid SideLanternHID certThumbprint in manifest.json: $($manifest.certThumbprint)"
    }
    if (-not $AllowEphemeral -and $manifest.ephemeralCert) {
        throw 'Refusing to bundle an ephemerally signed SideLanternHID package in a release installer build.'
    }
    if (-not $manifest.sha256) {
        throw 'SideLanternHID manifest.json is missing sha256 digests.'
    }
    foreach ($reqName in @('SideLanternHID.inf', 'SideLanternHID.dll', 'sidelanternhid.cat', 'SideLanternHID.cer')) {
        if (-not $manifest.sha256.PSObject.Properties[$reqName]) {
            throw "SideLanternHID manifest.json is missing required SHA-256 entry: $reqName"
        }
    }
    foreach ($prop in $manifest.sha256.PSObject.Properties) {
        if ([string]::IsNullOrWhiteSpace($prop.Name) -or $prop.Name -match '[\\/]' -or $prop.Name -eq '.' -or $prop.Name -eq '..') {
            throw "SideLanternHID manifest.json contains an invalid file name: $($prop.Name)"
        }
        $target = Join-Path $Directory $prop.Name
        if (-not (Test-Path -LiteralPath $target -PathType Leaf)) {
            throw "SideLanternHID manifest references missing file: $($prop.Name)"
        }
        $targetItem = Get-Item -LiteralPath $target
        if ($targetItem.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
            throw "SideLanternHID manifest file cannot be a reparse point: $($prop.Name)"
        }
        $expectedHash = ([string]$prop.Value).Trim().ToUpperInvariant()
        if ($expectedHash -notmatch '^[0-9A-F]{64}$') {
            throw "SideLanternHID manifest.json contains invalid SHA-256 digest for $($prop.Name): $expectedHash"
        }
        $actualHash = (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToUpperInvariant()
        if ($actualHash -ne $expectedHash) {
            throw "SideLanternHID SHA-256 mismatch for $($prop.Name): expected $expectedHash, got $actualHash"
        }
    }

    $cerPath = Join-Path $Directory 'SideLanternHID.cer'
    $cert = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($cerPath)
    try {
        if ($cert.Thumbprint.ToUpperInvariant() -ne $manifestThumb) {
            throw "SideLanternHID certificate thumbprint mismatch: cert=$($cert.Thumbprint), manifest=$manifestThumb"
        }
        $ekuExt = $cert.Extensions | Where-Object { $_.Oid.Value -eq '2.5.29.37' }
        if (-not $ekuExt) {
            throw 'SideLanternHID.cer is missing the Enhanced Key Usage extension.'
        }
        $ekus = @($ekuExt.EnhancedKeyUsages | ForEach-Object { $_.Value })
        if ($ekus -contains $serverAuthEkuOid -or $ekus.Count -ne 1 -or $ekus[0] -ne $codeSigningEkuOid) {
            throw "SideLanternHID.cer EKU check failed. Expected strictly $codeSigningEkuOid, got: $($ekus -join ', ')"
        }
        $bcExt = $cert.Extensions | Where-Object { $_.Oid.Value -eq '2.5.29.19' }
        if (-not $bcExt -or $bcExt.CertificateAuthority) {
            throw 'SideLanternHID.cer must be an end-entity certificate (BasicConstraints CA=false).'
        }
    } finally {
        $cert.Reset()
    }
    Write-Host "SideLanternHID package verified (version=$($manifest.version), thumbprint=$($manifest.certThumbprint), ephemeral=$($manifest.ephemeralCert))."
}

if ($WithoutViGEmBus -and $ViGEmBusInstaller) { throw 'Select either a ViGEmBus payload or -WithoutViGEmBus.' }
if (-not $WithoutViGEmBus) {
    if (-not $ViGEmBusInstaller) { throw 'Supply the official ViGEmBus 1.22.0 setup or explicitly select -WithoutViGEmBus.' }
    $ViGEmBusInstaller = (Resolve-Path -LiteralPath $ViGEmBusInstaller).Path
    $expectedHash = '89220A7865076B342892F98865F3499FB7C4CFD673159E89D352C360FD014C6A'
    if ((Get-FileHash -LiteralPath $ViGEmBusInstaller -Algorithm SHA256).Hash -ne $expectedHash -or
        (Get-AuthenticodeSignature -LiteralPath $ViGEmBusInstaller).Status -ne 'Valid') {
        throw 'The ViGEmBus setup must match the verified 1.22.0 release.'
    }
}
if ($VirtualDisplayArchive -and $VirtualDisplayDirectory) {
    throw 'Supply either -VirtualDisplayArchive or -VirtualDisplayDirectory, not both.'
}
if ($VirtualDisplayDirectory) {
    $VirtualDisplayDirectory = (Resolve-Path -LiteralPath $VirtualDisplayDirectory).Path
    Assert-SideLanternVddPackage $VirtualDisplayDirectory ([bool]$AllowEphemeralVddCert)
}
if ($VirtualDisplayArchive) {
    $VirtualDisplayArchive = (Resolve-Path -LiteralPath $VirtualDisplayArchive).Path
    if ($VirtualDisplaySha256) {
        $expectedArchiveHash = $VirtualDisplaySha256.Trim().ToUpperInvariant()
        $actualArchiveHash = (Get-FileHash -LiteralPath $VirtualDisplayArchive -Algorithm SHA256).Hash.ToUpperInvariant()
        if ($actualArchiveHash -ne $expectedArchiveHash) {
            throw "SideLanternVDD archive SHA-256 mismatch: expected $expectedArchiveHash, got $actualArchiveHash"
        }
    }
}
if ($VirtualHidArchive -and $VirtualHidDirectory) {
    throw 'Supply either -VirtualHidArchive or -VirtualHidDirectory, not both.'
}
if ($VirtualHidDirectory) {
    $VirtualHidDirectory = (Resolve-Path -LiteralPath $VirtualHidDirectory).Path
    Assert-SideLanternHidPackage $VirtualHidDirectory ([bool]$AllowEphemeralHidCert)
}
if ($VirtualHidArchive) {
    $VirtualHidArchive = (Resolve-Path -LiteralPath $VirtualHidArchive).Path
    if ($VirtualHidSha256) {
        $expectedHidArchiveHash = $VirtualHidSha256.Trim().ToUpperInvariant()
        $actualHidArchiveHash = (Get-FileHash -LiteralPath $VirtualHidArchive -Algorithm SHA256).Hash.ToUpperInvariant()
        if ($actualHidArchiveHash -ne $expectedHidArchiveHash) {
            throw "SideLanternHID archive SHA-256 mismatch: expected $expectedHidArchiveHash, got $actualHidArchiveHash"
        }
    }
}

$engine = Join-Path $EngineDirectory 'sunshine.exe'
Assert-X64Executable $TauriExecutable
Assert-X64Executable $engine
if (-not (Test-Path -LiteralPath (Join-Path $EngineDirectory 'assets\apps.json') -PathType Leaf)) {
    throw 'Supply an installed or staged Sunshine engine with assets\apps.json.'
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$output = (Resolve-Path -LiteralPath $OutputDirectory).Path
$stageDirectory = Join-Path $output ('.sidelantern-stage-' + [guid]::NewGuid().ToString('N'))
$payload = Join-Path $stageDirectory 'payload'
$resources = Join-Path $payload 'resources'
$engineStage = Join-Path $resources 'engine'
New-Item -ItemType Directory -Path $engineStage | Out-Null

try {
    $driverPackage = $null
    if ($VirtualDisplayArchive) {
        $driverStage = Join-Path $stageDirectory 'vdd'
        Expand-Archive -LiteralPath $VirtualDisplayArchive -DestinationPath $driverStage
        $driverPackage = $driverStage
        if (-not (Test-Path -LiteralPath (Join-Path $driverPackage 'manifest.json') -PathType Leaf)) {
            $nested = @(Get-ChildItem -LiteralPath $driverStage -Directory)
            if ($nested.Count -eq 1 -and (Test-Path -LiteralPath (Join-Path $nested[0].FullName 'manifest.json') -PathType Leaf)) {
                $driverPackage = $nested[0].FullName
            }
        }
        Assert-SideLanternVddPackage $driverPackage ([bool]$AllowEphemeralVddCert)
    } elseif ($VirtualDisplayDirectory) {
        $driverPackage = $VirtualDisplayDirectory
    }
    $hidDriverPackage = $null
    if ($VirtualHidArchive) {
        $hidStage = Join-Path $stageDirectory 'hid'
        Expand-Archive -LiteralPath $VirtualHidArchive -DestinationPath $hidStage
        $hidDriverPackage = $hidStage
        if (-not (Test-Path -LiteralPath (Join-Path $hidDriverPackage 'manifest.json') -PathType Leaf)) {
            $nestedHid = @(Get-ChildItem -LiteralPath $hidStage -Directory)
            if ($nestedHid.Count -eq 1 -and (Test-Path -LiteralPath (Join-Path $nestedHid[0].FullName 'manifest.json') -PathType Leaf)) {
                $hidDriverPackage = $nestedHid[0].FullName
            }
        }
        Assert-SideLanternHidPackage $hidDriverPackage ([bool]$AllowEphemeralHidCert)
    } elseif ($VirtualHidDirectory) {
        $hidDriverPackage = $VirtualHidDirectory
    }
    $appExecutable = Join-Path $payload 'SideLantern.exe'
    Copy-Item -LiteralPath $TauriExecutable -Destination $appExecutable
    & $ResourceEditor $appExecutable `
        --set-icon $appIcon `
        --set-version-string 'ProductName' 'SideLantern' `
        --set-version-string 'FileDescription' 'SideLantern' `
        --set-version-string 'CompanyName' 'SideLantern' `
        --set-version-string 'OriginalFilename' 'SideLantern.exe'
    if ($LASTEXITCODE -ne 0) { throw 'SideLantern.exe could not be branded with the application icon and metadata.' }
    $branding = (Get-Item -LiteralPath $appExecutable).VersionInfo
    if ($branding.ProductName -ne 'SideLantern' -or $branding.FileDescription -ne 'SideLantern' -or
        $branding.CompanyName -ne 'SideLantern' -or $branding.OriginalFilename -ne 'SideLantern.exe') {
        throw 'SideLantern.exe branding metadata did not apply.'
    }
    $engineAssets = Join-Path $engineStage 'assets'
    New-Item -ItemType Directory -Path $engineAssets | Out-Null
    foreach ($item in Get-ChildItem -LiteralPath (Join-Path $EngineDirectory 'assets') -Force) {
        if ($item.Name -ne 'web') { Copy-BundleItem $item $engineAssets }
    }
    foreach ($item in Get-ChildItem -LiteralPath $EngineDirectory -File) {
        if ($item.Name -eq 'sunshine.exe' -or $item.Extension -eq '.dll') { Copy-BundleItem $item $engineStage }
    }
    if ($TsnetExecutable) {
        $TsnetExecutable = (Resolve-Path -LiteralPath $TsnetExecutable).Path
        Assert-X64Executable $TsnetExecutable
        Copy-Item -LiteralPath $TsnetExecutable -Destination (Join-Path $engineStage 'side-lantern-tsnet.exe')
    }
    if ($EasytierExecutable) {
        $EasytierExecutable = (Resolve-Path -LiteralPath $EasytierExecutable).Path
        Assert-X64Executable $EasytierExecutable
        Copy-Item -LiteralPath $EasytierExecutable -Destination (Join-Path $engineStage 'side-lantern-easytier.exe')
    }
    if ($PlayerExecutable) {
        $PlayerExecutable = (Resolve-Path -LiteralPath $PlayerExecutable).Path
        Assert-X64Executable $PlayerExecutable
        $playerStage = Join-Path $resources 'player'
        New-Item -ItemType Directory -Path $playerStage -Force | Out-Null
        Copy-Item -LiteralPath $PlayerExecutable -Destination (Join-Path $playerStage 'sidelantern-player.exe')

        $playerDllDirs = @()
        $playerExeDir = Split-Path -Parent $PlayerExecutable
        if ($playerExeDir -and (Test-Path -LiteralPath $playerExeDir -PathType Container)) {
            $playerDllDirs += $playerExeDir
        }
        if ($PlayerDllDirectory) {
            $resolvedDllDir = (Resolve-Path -LiteralPath $PlayerDllDirectory).Path
            if ($resolvedDllDir -notin $playerDllDirs) {
                $playerDllDirs += $resolvedDllDir
            }
        }
        foreach ($dllDir in $playerDllDirs) {
            foreach ($item in Get-ChildItem -LiteralPath $dllDir -File) {
                if ($item.Extension -eq '.dll') {
                    Copy-BundleItem $item $playerStage
                }
            }
        }
    }
    Copy-Item -LiteralPath (Join-Path $repository 'LICENSE') -Destination (Join-Path $engineStage 'LICENSE-Sunshine.txt')
    if ($ServiceExecutable) {
        $ServiceExecutable = (Resolve-Path -LiteralPath $ServiceExecutable).Path
        Assert-X64Executable $ServiceExecutable
        Copy-Item -LiteralPath $ServiceExecutable -Destination (Join-Path $resources 'SideLanternService.exe')
    } else {
        & (Join-Path $desktop 'native\service\build.ps1') -OutFile (Join-Path $resources 'SideLanternService.exe')
        if ($LASTEXITCODE -ne 0) { throw 'SideLanternService could not be built.' }
    }
    & $compiler /nologo /platform:x64 /target:exe "/out:$(Join-Path $resources 'ProbeVirtualDisplay.exe')" (Join-Path $desktop 'native\ProbeVirtualDisplay.cs')
    if ($LASTEXITCODE -ne 0) { throw 'ProbeVirtualDisplay could not be built.' }
    & $compiler /nologo /platform:x64 /target:exe /main:SetupSupport /r:System.ServiceProcess.dll /r:Microsoft.CSharp.dll `
        "/out:$(Join-Path $resources 'SetupSupport.exe')" (Join-Path $PSScriptRoot 'SetupSupport.cs') (Join-Path $PSScriptRoot 'InstallVirtualDisplay.cs') (Join-Path $PSScriptRoot 'InstallVirtualHid.cs') `
        (Join-Path $desktop 'native\ProtectedInstallPath.cs') (Join-Path $desktop 'native\ProtectedDataPath.cs') `
        (Join-Path $desktop 'native\SimpleJson.cs') (Join-Path $desktop 'native\DataMigration.cs') `
        (Join-Path $desktop 'native\ProbeVirtualDisplay.cs')
    if ($LASTEXITCODE -ne 0) { throw 'SideLantern Setup helper could not be built.' }

    $cleanup = Join-Path $stageDirectory 'payload-cleanup.nsh'
    $files = Get-ChildItem -LiteralPath $payload -File -Recurse
    $directories = Get-ChildItem -LiteralPath $payload -Directory -Recurse | Sort-Object { $_.FullName.Length } -Descending
    $commands = foreach ($file in $files) {
        $path = $file.FullName.Substring($payload.Length).Replace('$', '$$')
        '  Delete "$INSTDIR' + $path + '"'
    }
    $removeDirectories = foreach ($directory in $directories) {
        $path = $directory.FullName.Substring($payload.Length).Replace('$', '$$')
        '  RMDir "$INSTDIR' + $path + '"'
    }
    [System.IO.File]::WriteAllLines($cleanup, [string[]](@('!macro DeletePayload') + $commands + $removeDirectories + '!macroend'), $encoder)

    $setup = Join-Path $output "SideLantern-$($package.version)-win-x64-setup.exe"
    $version = ($package.version -split '[-+]')[0] + '.0'
    $argsForNsis = @('/V3', "/DPRODUCT_VERSION=$($package.version)", "/DVERSION_NUMBER=$version",
        "/DPAYLOAD=$payload", "/DPAYLOAD_CLEANUP=$cleanup", "/DSETUP_EXE=$setup", "/DAPP_ICON=$appIcon")
    if (-not $WithoutViGEmBus) { $argsForNsis += "/DVIGEM_SETUP=$ViGEmBusInstaller" }
    if ($driverPackage) { $argsForNsis += "/DVDD_PACKAGE=$driverPackage" }
    if ($hidDriverPackage) { $argsForNsis += "/DHID_PACKAGE=$hidDriverPackage" }
    & $Makensis @argsForNsis (Join-Path $PSScriptRoot 'SideLantern.nsi')
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $setup -PathType Leaf)) {
        throw "NSIS setup could not be built (exit code $LASTEXITCODE)."
    }
    Get-Item -LiteralPath $setup
} finally {
    if ($KeepStaging) {
        Write-Host "Staging files: $stageDirectory"
    } elseif (Test-Path -LiteralPath $stageDirectory -PathType Container) {
        $resolved = (Resolve-Path -LiteralPath $stageDirectory).Path
        if ($resolved -eq $stageDirectory -and (Split-Path -Parent $resolved) -eq $output) {
            Remove-Item -LiteralPath $resolved -Recurse -Force
        }
    }
}
