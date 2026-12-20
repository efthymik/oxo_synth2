# Build, validate and package the Windows x64 VST3 with clang-cl (static CRT).
# Produces dist/windows/OxoSynth2-windows-x64.zip.
$ErrorActionPreference = 'Stop'
$repoRoot = (Get-Location).Path

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "vswhere not found at $vswhere" }
$vsPath = & $vswhere -latest -products * `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
    -property installationPath | Select-Object -First 1
if (-not $vsPath) { throw 'Visual Studio with the C++ workload not found' }
$vsPath = $vsPath.Trim()

Import-Module (Join-Path $vsPath 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
Enter-VsDevShell -VsInstallPath $vsPath -SkipAutomaticLocation `
    -DevCmdArguments '-arch=x64 -host_arch=x64'
Set-Location $repoRoot

if (-not (Get-Command clang-cl -ErrorAction SilentlyContinue)) {
    $llvmCandidates = @(
        (Join-Path $vsPath 'VC\Tools\Llvm\x64\bin'),
        "${env:ProgramFiles}\LLVM\bin"
    )
    foreach ($dir in $llvmCandidates) {
        if (Test-Path (Join-Path $dir 'clang-cl.exe')) {
            $env:PATH = "$dir;$env:PATH"
            break
        }
    }
    if (-not (Get-Command clang-cl -ErrorAction SilentlyContinue)) {
        throw 'clang-cl not found (install the LLVM/clang-cl tools)'
    }
}
if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) { throw 'ninja not found' }

Write-Host '== tools'
clang-cl --version
cmake --version
ninja --version

$jobs = [Environment]::ProcessorCount
$buildDir = Join-Path $repoRoot 'Windows_Build\build-ci'
if (Test-Path $buildDir) { Remove-Item -Recurse -Force $buildDir }

Write-Host '== configure (Windows x64 VST3, clang-cl, static CRT)'
& cmake -S Windows_Build -B $buildDir -G Ninja -DCMAKE_BUILD_TYPE=Release `
    -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl `
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 `
    -DSMTG_USE_STATIC_CRT=ON -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host '== build'
& cmake --build $buildDir --target OxoSynth2VST3 validator synth2_storage_tests -j $jobs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$storageTests = @(
    (Join-Path $buildDir 'bin\Release\synth2_storage_tests.exe'),
    (Join-Path $buildDir 'bin\synth2_storage_tests.exe')
) | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $storageTests) { throw 'synth2_storage_tests.exe not found' }

Write-Host '== storage tests'
& $storageTests
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$validator = @(
    (Join-Path $buildDir 'bin\Release\validator.exe'),
    (Join-Path $buildDir 'bin\validator.exe')
) | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $validator) { throw 'validator.exe not found' }

$bundle = Join-Path $buildDir 'VST3\Release\OxoSynth2.vst3'
if (-not (Test-Path -LiteralPath $bundle)) { throw "built bundle not found at $bundle" }

Write-Host '== stage bundle'
$distRoot = Join-Path $repoRoot 'dist\windows'
if (Test-Path $distRoot) { Remove-Item -Recurse -Force $distRoot }
$stageRoot = Join-Path $distRoot 'stage'
New-Item -ItemType Directory -Force -Path $stageRoot | Out-Null
Copy-Item -Recurse -Force $bundle $stageRoot
$stagedBundle = Join-Path $stageRoot 'OxoSynth2.vst3'

$dll = Join-Path $stagedBundle 'Contents\x86_64-win\OxoSynth2.vst3'
if (-not (Test-Path -LiteralPath $dll)) { throw "missing bundle dll: $dll" }
$factoryDir = Join-Path $stagedBundle 'Contents\Resources\Synth2 Factory'
$factoryPatches = @(Get-ChildItem -LiteralPath $factoryDir -Filter '*.sy1' -File -ErrorAction SilentlyContinue)
if ($factoryPatches.Count -eq 0) { throw "no factory bank patches in $factoryDir" }
$starterDir = Join-Path $stagedBundle 'Contents\Resources\Synth2 Starter Banks'
$starterPatches = @(Get-ChildItem -LiteralPath $starterDir -Recurse -Filter '*.sy1' -File -ErrorAction SilentlyContinue)
if ($starterPatches.Count -eq 0) { throw "no starter bank patches in $starterDir" }

Write-Host '== validator (portable mode)'
$portableData = Join-Path $stageRoot 'Synth2_Data'
New-Item -ItemType Directory -Force -Path $portableData | Out-Null
& $validator $stagedBundle
$validatorRc = $LASTEXITCODE
Remove-Item -Recurse -Force $portableData
if ($validatorRc -ne 0) { throw "validator failed with exit code $validatorRc" }

Write-Host "== imports: $dll"
$dependents = @(& dumpbin /nologo /dependents $dll)
if ($LASTEXITCODE -ne 0) { throw 'dumpbin /dependents failed' }
$sharedCrt = @($dependents | Select-String -Pattern 'vcruntime|msvcp|api-ms-win-crt')
if ($sharedCrt.Count -gt 0) {
    $sharedCrt | ForEach-Object { Write-Host $_.Line.Trim() }
    throw 'the dll imports the shared VC++ runtime although the build is static'
}
$imports = & dumpbin /nologo /imports $dll | Select-String -Pattern '\.dll' |
    ForEach-Object { $_.Line.Trim() } | Sort-Object -Unique
$imports | ForEach-Object { Write-Host $_ }

Write-Host '== PE versions'
& dumpbin /nologo /headers $dll |
    Select-String 'operating system version|subsystem version' |
    ForEach-Object { Write-Host $_.Line.Trim() }
if ($LASTEXITCODE -ne 0) { throw 'dumpbin /headers failed' }

function Get-Exports([string] $path) {
    $reader = Get-Command llvm-readobj -ErrorAction SilentlyContinue
    if ($reader) {
        $lines = @(& $reader.Source --coff-exports $path)
        if ($LASTEXITCODE -ne 0) { throw 'llvm-readobj --coff-exports failed' }
        foreach ($line in $lines) {
            $m = [regex]::Match($line, '^\s*Name:\s*(\S+)\s*$')
            if ($m.Success) { $m.Groups[1].Value }
        }
        return
    }
    $dumpbin = Get-Command dumpbin -ErrorAction SilentlyContinue
    if (-not $dumpbin) { throw 'neither llvm-readobj nor dumpbin found' }
    $lines = @(& $dumpbin.Source /nologo /exports $path)
    if ($LASTEXITCODE -ne 0) { throw 'dumpbin /exports failed' }
    foreach ($line in $lines) {
        $m = [regex]::Match($line, '^\s*\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]+\s+(\S+)\s*$')
        if ($m.Success) { $m.Groups[1].Value }
    }
}

function Assert-Exports([string] $label, [string] $file, [string[]] $expected) {
    $actual = @(Get-Exports $file | Sort-Object -Unique)
    Write-Host "== exports ($label): $($actual -join ', ')"
    $unexpected = @($actual | Where-Object { $_ -notin $expected })
    $missing = @($expected | Where-Object { $_ -notin $actual })
    if ($unexpected.Count -gt 0) {
        throw "$label has unexpected exports: $($unexpected -join ', ')"
    }
    if ($missing.Count -gt 0) {
        throw "$label is missing exports: $($missing -join ', ')"
    }
}

Write-Host '== export audit'
Assert-Exports 'OxoSynth2 VST3' $dll @('GetPluginFactory', 'InitDll', 'ExitDll')

Write-Host '== package'
$payload = Join-Path $distRoot 'OxoSynth2'
New-Item -ItemType Directory -Force -Path $payload | Out-Null
Copy-Item -Recurse -Force $stagedBundle $payload
Remove-Item -Recurse -Force $stageRoot
$zip = Join-Path $distRoot 'OxoSynth2-windows-x64.zip'
Compress-Archive -Path $payload -DestinationPath $zip -Force
Write-Host "== packaged $zip"
