[CmdletBinding()]
param(
    [string]$QtRoot = $env:QTDIR,
    [string]$FFmpegBin = $env:FFMPEG_BIN,
    [ValidateSet('release','debug')][string]$Preset = 'release',
    [ValidateRange(1,32)][int]$Jobs = 4,
    [switch]$NoPackage,
    [ValidatePattern('^[0-9a-fA-F]{40}$')][string]$SignThumbprint,
    [string]$TimestampUrl
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$root = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
Push-Location -LiteralPath $root
$oldPath = $env:Path

function Invoke-CheckedTool([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program returned $LASTEXITCODE" }
}
function Get-PayloadChecksum([string]$FilePath) {
    $hasher = [System.Security.Cryptography.SHA256]::Create()
    try {
        $stream = [System.IO.File]::OpenRead($FilePath)
        try {
            return ([BitConverter]::ToString($hasher.ComputeHash($stream))).Replace('-','')
        } finally { $stream.Dispose() }
    } finally { $hasher.Dispose() }
}

function Import-DevTools {
    if (-not (Get-Command cmake.exe -ErrorAction SilentlyContinue) -or
        -not (Get-Command ninja.exe -ErrorAction SilentlyContinue)) {
        if (Test-Path -LiteralPath 'D:\Env\Agents\Use-Env.ps1') { & 'D:\Env\Agents\Use-Env.ps1' -Check }
    }
    if ($env:VSCMD_ARG_TGT_ARCH -eq 'x64' -and $env:VCToolsRedistDir) { return }
    $locator = @('D:\Env\Tools\VSInstaller\vswhere.exe',
        "$([Environment]::GetFolderPath('ProgramFilesX86'))\Microsoft Visual Studio\Installer\vswhere.exe") |
        Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
    if (-not $locator) {throw 'Could not locate vswhere. Use an x64 MSVC developer shell.'}
    $vs = & $locator -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'Install the x64 C++ workload in Visual Studio Build Tools.' }
    $vc = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    $vars = cmd.exe /d /s /c "call `"$vc`" >nul && set"
    if ($LASTEXITCODE -ne 0) { throw 'vcvars64 failed' }
    foreach ($item in $vars) {
        if ($item -match '^([^=]+)=(.*)$') {
            [Environment]::SetEnvironmentVariable($Matches[1],$Matches[2],'Process')
        }
    }
}

function Resolve-QtKit {
    if ($QtRoot) {
        $candidates = @($QtRoot)
    } elseif ($env:Qt6_DIR) {
        $candidates = @(Join-Path $env:Qt6_DIR '..\..\..')
    } else {
        $candidates = @(Get-ChildItem -Path 'D:\Env\Qt\6.*\msvc2022_64','C:\Qt\6.*\msvc2022_64' -Directory -ErrorAction SilentlyContinue |
            Sort-Object { [version]$_.Parent.Name } -Descending | Select-Object -ExpandProperty FullName)
    }
    foreach ($path in $candidates) {
        if ((Test-Path -LiteralPath "$path\lib\cmake\Qt6\Qt6Config.cmake") -and
            (Test-Path -LiteralPath "$path\bin\Qt6Widgets.dll") -and
            (Test-Path -LiteralPath "$path\bin\Qt6Svg.dll") -and
            ($FFmpegBin -or ((Test-Path -LiteralPath "$path\bin\avutil-59.dll") -and
                (Test-Path -LiteralPath "$path\bin\swresample-5.dll")))) {
            return (Resolve-Path -LiteralPath $path).Path
        }
    }
    throw 'Supply -QtRoot <Qt 6 MSVC x64 kit> and optionally -FFmpegBin <FFmpeg 7 shared runtime folder>.'
}

function Get-SigningTool {
    if (-not $SignThumbprint -and -not $TimestampUrl) { return }
    if ($NoPackage -or $Preset -ne 'release') { throw 'Signing requires a Release package.' }
    if (-not $SignThumbprint -or -not $TimestampUrl) {
        throw 'Supply both -SignThumbprint and -TimestampUrl to sign the portable application.'
    }
    $url = [uri]$TimestampUrl
    if (-not $url.IsAbsoluteUri -or $url.Scheme -notin 'https','http' -or $url.UserInfo) {
        throw 'Use the RFC 3161 HTTP(S) timestamp URL supplied by your certificate provider.'
    }
    $cert = Get-Item -LiteralPath "Cert:\CurrentUser\My\$SignThumbprint" -ErrorAction SilentlyContinue
    $now = Get-Date
    if (-not $cert -or -not $cert.HasPrivateKey -or $now -lt $cert.NotBefore -or $now -gt $cert.NotAfter) {
        throw 'A valid code-signing certificate with an accessible private key is required in CurrentUser\My.'
    }
    $tool = Get-Command signtool.exe -CommandType Application -ErrorAction Stop | Select-Object -First 1
    return $tool.Source
}

function Test-NativeDependencies([string]$Folder) {
    # Examine every binary including the Qt platform plugin. Do not count a
    # globally installed VC++ runtime or development kit as a bundled DLL.
    $system = [Environment]::SystemDirectory
    $binaries = @(Get-ChildItem -LiteralPath $Folder -Recurse -File -Force |
        Where-Object { $_.Extension -in '.exe','.dll' })
    foreach ($binary in $binaries) {
        $file = [IO.BinaryReader]::new([IO.File]::OpenRead($binary.FullName))
        try {
            $file.BaseStream.Position = 0x3c
            $offset = $file.ReadUInt32()
            $file.BaseStream.Position = $offset
            if ($file.ReadUInt32() -ne 0x4550 -or $file.ReadUInt16() -ne 0x8664) {
                throw "Expected an x64 PE file: $($binary.Name)"
            }
        } finally { $file.Dispose() }
        $imports = & dumpbin.exe /nologo /dependents $binary.FullName
        if ($LASTEXITCODE -ne 0) { throw "Failed to read imports: $($binary.Name)" }
        foreach ($line in $imports) {
            if ($line -notmatch '^\s+([\w.-]+\.dll)\s*$') { continue }
            $lib = $Matches[1]
            if (Test-Path -LiteralPath (Join-Path $Folder $lib) -PathType Leaf) { continue }
            if ($lib -match '^(api-ms-|ext-ms-)') { continue }
            if ($lib -match '^(msvcp|concrt|vcruntime|vccorlib|Qt6|avutil-|swresample-)' -or
                -not (Test-Path -LiteralPath (Join-Path $system $lib) -PathType Leaf)) {
                throw "$($binary.Name) requires $lib in the portable folder."
            }
        }
    }
    Write-Host "Checked architecture and imports for $($binaries.Count) x64 binaries."
}

function Test-PortableRun([string]$Folder) {
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = Join-Path $Folder 'AudioRepeater.exe'
    $info.Arguments = '--smoke-test'
    $info.UseShellExecute = $false
    $info.WorkingDirectory = $Folder
    $info.CreateNoWindow = $true
    $info.WindowStyle = 'Hidden'
    $info.EnvironmentVariables['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    foreach ($key in @($info.EnvironmentVariables.Keys)) {
        if ($key -match '^(QT|QML|CMAKE|FFMPEG)') { $info.EnvironmentVariables.Remove($key) }
    }
    $proc = [System.Diagnostics.Process]::Start($info)
    try {
        # The self-test keeps its window alive for one second. Capture paths
        # from the loader, including app-local libraries opened at runtime.
        $expected = @(Get-ChildItem -LiteralPath $Folder -Recurse -File -Filter '*.dll')
        $loaded = @{}
        $timer = [Diagnostics.Stopwatch]::StartNew()
        while (-not $proc.HasExited -and $timer.ElapsedMilliseconds -lt 15000) {
            $proc.Refresh()
            try {
                foreach ($module in $proc.Modules) { $loaded[$module.ModuleName] = $module.FileName }
            } catch {
                if (-not $proc.HasExited) { throw }
            }
            if ($loaded.ContainsKey('swresample-5.dll') -and $loaded.ContainsKey('qwindows.dll')) { break }
            Start-Sleep -Milliseconds 40
        }
        if (-not $proc.WaitForExit(15000)) { $proc.Kill(); throw 'Packaged app startup timed out' }
        if ($proc.ExitCode -ne 0) { throw "Packaged app returned $($proc.ExitCode)" }
        foreach ($lib in $expected) {
            if ($loaded[$lib.Name] -ne $lib.FullName) {
                throw "Did not observe app-local loading of $($lib.Name)."
            }
        }
        Write-Host "Verified $($expected.Count) DLL load paths in the extracted ZIP."
    } finally { $proc.Dispose() }
}

function Publish-Portable {
    $version = (Get-Item -LiteralPath 'build\release\bin\AudioRepeater.exe').VersionInfo.ProductVersion
    if ($version -notmatch '^\d+\.\d+\.\d+$') {throw 'Invalid product version in executable'}
    $name = "AudioRepeater_$($version)_windows-x64"
    $run = Join-Path $root ('build\package-' + [guid]::NewGuid().ToString('N'))
    $folder = Join-Path $run $name
    $archive = Join-Path $run ($name+'.zip')
    $out = Join-Path $root 'dist'
    $unpacked = Join-Path $out $name
    $verify = Join-Path $run 'verify'
    $null = New-Item -ItemType Directory -Path $folder -Force
    Invoke-CheckedTool cmake.exe @('--install','build/release','--config','Release','--prefix',$folder)

    $required = @('AudioRepeater.exe','swresample-5.dll','avutil-59.dll','Qt6Core.dll','Qt6Gui.dll',
        'Qt6Widgets.dll','Qt6Svg.dll','qt.conf','plugins\platforms\qwindows.dll','msvcp140.dll',
        'msvcp140_1.dll','msvcp140_2.dll','vcruntime140.dll','vcruntime140_1.dll',
        'licenses\LGPL-2.1.txt','licenses\LGPL-3.0.txt','licenses\GPL-3.0.txt','licenses\NOTICE.txt',
        'licenses\THIRD-PARTY-NOTICES.txt')
    foreach($f in $required){
        if(-not (Test-Path -LiteralPath (Join-Path $folder $f) -PathType Leaf)){throw "Missing $f"}
    }
    $guide = @(Get-ChildItem -LiteralPath (Join-Path $root 'resources') -File -Filter '*.txt')
    if ($guide.Count -ne 1 -or -not (Test-Path -LiteralPath (Join-Path $folder $guide[0].Name))) {
        throw 'The local usage guide is missing from the package.'
    }
    $required += $guide[0].Name
    $payload = @(Get-ChildItem -LiteralPath $folder -Recurse -File -Force)
    foreach($f in $payload) {
        $relative=$f.FullName.Substring($folder.Length+1)
        if ($relative -notin $required -and $relative -ne 'translations\qtbase_zh_CN.qm') {
            throw "Unexpected file: $relative"
        }
    }
    Test-NativeDependencies $folder
    if ($signTool) {
        $app = Join-Path $folder 'AudioRepeater.exe'
        Invoke-CheckedTool $signTool @('sign','/s','My','/sha1',$SignThumbprint,'/fd','SHA256',
                                      '/tr',$TimestampUrl,'/td','SHA256',$app)
        Invoke-CheckedTool $signTool @('verify','/pa','/all','/tw',$app)
    } else {
        Write-Host 'Building without an Authenticode signature.'
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::CreateFromDirectory($folder,$archive,[IO.Compression.CompressionLevel]::Optimal,
                                                $true,[Text.Encoding]::UTF8)
    [IO.Compression.ZipFile]::ExtractToDirectory($archive,$verify)
    $tested = Join-Path $verify $name
    if(@(Get-ChildItem -LiteralPath $tested -Recurse -File -Force).Count -ne $payload.Count){
        throw 'Unexpected zip payload count'
    }
    foreach($f in $payload) {
        $relative=$f.FullName.Substring($folder.Length+1)
        $check=Join-Path $tested $relative
        if((Get-PayloadChecksum $check) -ne (Get-PayloadChecksum $f.FullName)){
            throw "Zip payload mismatch: $relative"
        }
    }
    if ($signTool) {
        Invoke-CheckedTool $signTool @('verify','/pa','/all','/tw',(Join-Path $tested 'AudioRepeater.exe'))
    }
    Test-PortableRun $tested
    foreach ($dir in @($out,$unpacked)) {
        $null=New-Item -ItemType Directory -Path $dir -Force
        if ((Get-Item -LiteralPath $dir).Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Refusing to replace a linked output folder: $dir"
        }
    }
    foreach ($f in $payload) {
        $relative=$f.FullName.Substring($folder.Length+1)
        $target=Join-Path $unpacked $relative
        $null=New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force
        Copy-Item -LiteralPath $f.FullName -Destination $target -Force
        if ((Get-PayloadChecksum $target) -ne (Get-PayloadChecksum $f.FullName)) {
            throw "Portable directory mismatch: $relative"
        }
    }
    Copy-Item -LiteralPath $archive -Destination $out -Force
    $published = Join-Path $out ($name+'.zip')
    $hash = Get-PayloadChecksum $published
    if ($hash -ne (Get-PayloadChecksum $archive)) {throw 'Final zip checksum mismatch'}
    [IO.File]::WriteAllText($published+'.sha256',$hash+'  '+$name+'.zip'+[Environment]::NewLine)
    Write-Host "Ready: $unpacked\AudioRepeater.exe"
    Write-Host "ZIP: $published"
    Write-Host "SHA256 $hash"
    # Only reclaim files copied by this run, in the fresh workspace tree.
    # Unrelated or externally-created files are retained.
    $expected = [IO.Path]::GetFullPath($run)
    $base = [IO.Path]::GetFullPath((Join-Path $root 'build')) + '\'
    if ($expected.StartsWith($base, [StringComparison]::OrdinalIgnoreCase) -and
        (Split-Path -Leaf $run) -match '^package-[0-9a-f]{32}$' -and
        -not ((Get-Item -LiteralPath $run).Attributes -band [IO.FileAttributes]::ReparsePoint) -and
        -not (Get-ChildItem -LiteralPath $run -Recurse -Force -Attributes ReparsePoint)) {
        foreach($item in $payload){
            $relative=$item.FullName.Substring($folder.Length+1)
            Remove-Item -LiteralPath $item.FullName
            Remove-Item -LiteralPath (Join-Path $tested $relative)
        }
        Remove-Item -LiteralPath $archive
        $dirs = @(Get-ChildItem -LiteralPath $run -Directory -Recurse -Force | Sort-Object -Property FullName -Descending)
        foreach($d in $dirs){
            if(-not (Get-ChildItem -LiteralPath $d.FullName -Force)) { Remove-Item -LiteralPath $d.FullName }
        }
        if(-not (Get-ChildItem -LiteralPath $run -Force)){Remove-Item -LiteralPath $run}
    }
}
try {
    Import-DevTools
    $signTool = Get-SigningTool
    $qt = Resolve-QtKit
    if(-not $FFmpegBin){$FFmpegBin=Join-Path $qt 'bin'}
    $env:Path = "$qt\bin;$env:Path"
    $env:CMAKE_BUILD_PARALLEL_LEVEL = [string]$Jobs
    Write-Host "Qt kit: $qt"
    Invoke-CheckedTool cmake.exe @('--preset',$Preset,"-DQt6_DIR=$qt/lib/cmake/Qt6","-DFFMPEG_BIN=$FFmpegBin",
                                    '-DAUDIOREPEATER_UI=ON','-DBUILD_TESTING=ON')
    Invoke-CheckedTool cmake.exe @('--build','--preset',$Preset,'--parallel',[string]$Jobs)
    Invoke-CheckedTool ctest.exe @('--preset',$Preset,'--output-on-failure')
    if($Preset -eq 'release' -and -not $NoPackage){ Publish-Portable }
} finally {
    $env:Path = $oldPath
    Pop-Location
}
