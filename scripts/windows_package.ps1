# Oxbow Windows 独立发行打包（N210）：组 staging → 打便携 7z → 调 ISCC 编安装器。
#   windows_package.ps1 -MediaInfoDll <path> -LibmpvDir <dir>
#                      [-BuildDir build] [-IsccPath <ISCC.exe>]
#                      [-SetupBaseName <name>] [-WorkDir <dir>]
#
# 版本单点 <BuildDir>/oxbow-version.txt 由 cmake configure 期写出
[CmdletBinding()]
param(
    [string]$BuildDir = 'build',
    [string]$MediaInfoDll = '',
    [string]$LibmpvDir = '',
    [string]$IsccPath = 'ISCC',
    [string]$SetupBaseName = 'oxbow-windows-x64-setup',
    [string]$WorkDir = ''
)

$ErrorActionPreference = 'Stop'
$RepoRoot = Split-Path -Parent $PSScriptRoot

function JoinRepo([string]$Path) {
    if ([IO.Path]::IsPathRooted($Path)) { return $Path }
    return Join-Path $RepoRoot $Path
}

function ResolveTool([string]$Name, [string]$Label) {
    $cmd = Get-Command $Name -ErrorAction SilentlyContinue
    if (-not $cmd) { throw "$Label not found: '$Name' is not on PATH and is not an existing path" }
    return $cmd.Source
}

$buildRoot = JoinRepo $BuildDir
$versionFile = Join-Path $buildRoot 'oxbow-version.txt'
if (-not (Test-Path $versionFile)) {
    throw "oxbow-version.txt not found at $versionFile; configure the build first (written by CMakeLists.txt at configure time)"
}
$version = (Get-Content $versionFile -TotalCount 1 | Out-String).Trim()
if (-not $version) { throw "oxbow-version.txt at $versionFile is empty" }

foreach ($artifact in 'oxbow.exe', 'oxbow_console.com', 'oxbowcore.dll', 'oxbowiconlib.dll') {
    if (-not (Test-Path (Join-Path $buildRoot $artifact))) {
        throw "build artifact missing: $(Join-Path $buildRoot $artifact)"
    }
}

if (-not $MediaInfoDll) { throw '-MediaInfoDll is required' }
$MediaInfoDll = JoinRepo $MediaInfoDll
if (-not (Test-Path $MediaInfoDll)) { throw "MediaInfo.dll not found: $MediaInfoDll" }

if (-not $LibmpvDir) { throw '-LibmpvDir is required' }
$LibmpvDir = JoinRepo $LibmpvDir
if (-not (Test-Path $LibmpvDir)) { throw "libmpv directory not found: $LibmpvDir" }
$mpvDll = @(Get-ChildItem $LibmpvDir -Recurse -Filter 'libmpv-2.dll' -File)
if ($mpvDll.Count -ne 1) {
    throw "expected exactly one libmpv-2.dll under $LibmpvDir, found $($mpvDll.Count)"
}
$jars = @(Get-ChildItem $LibmpvDir -Recurse -Filter 'libbluray-*.jar' -File)
if ($jars.Count -ne 2) {
    throw "expected exactly two libbluray-*.jar under $LibmpvDir, found $($jars.Count)"
}

$bats = foreach ($name in 'oxbow-register.bat', 'oxbow-unregister.bat') {
    $p = Join-Path (JoinRepo 'scripts') $name
    if (-not (Test-Path $p)) { throw "registry bat missing: $p" }
    $p
}

$work = if ($WorkDir) { JoinRepo $WorkDir } else { $RepoRoot }
$portableStaging = Join-Path $work 'staging\portable\oxbow'
$setupStaging = Join-Path $work 'staging\setup\oxbow'
foreach ($d in (Join-Path $work 'staging\portable'), (Join-Path $work 'staging\setup')) {
    if (Test-Path $d) { Remove-Item $d -Recurse -Force }
}
New-Item $portableStaging, $setupStaging -ItemType Directory -Force | Out-Null

$common = @(
    (Join-Path $buildRoot 'oxbow.exe'),
    (Join-Path $buildRoot 'oxbowcore.dll'),
    (Join-Path $buildRoot 'oxbowiconlib.dll'),
    $MediaInfoDll,
    $mpvDll[0].FullName,
    $jars[0].FullName,
    $jars[1].FullName
) + @($bats)
foreach ($src in $common) {
    Copy-Item $src $portableStaging
    Copy-Item $src $setupStaging
}
# 控制台宿主的构建名跟目标名，发布名回到 oxbow.com（N217）
$consoleCom = Join-Path $buildRoot 'oxbow_console.com'
Copy-Item $consoleCom (Join-Path $portableStaging 'oxbow.com')
Copy-Item $consoleCom (Join-Path $setupStaging 'oxbow.com')
# 空目录随 7z 条目保存；shim 的缺省配置目录即它（N139 / N202）
New-Item (Join-Path $portableStaging 'portable_config') -ItemType Directory -Force | Out-Null

$sevenZip = ResolveTool '7z' '7z'
$portable7z = Join-Path $work 'oxbow-windows-x64-portable.7z'
if (Test-Path $portable7z) { Remove-Item $portable7z -Force }
& $sevenZip a $portable7z $portableStaging | Out-Null
if ($LASTEXITCODE) { throw "7z a failed for $portable7z (exit $LASTEXITCODE)" }

$iscc = ResolveTool $IsccPath 'ISCC'
& $iscc "/DMyAppVersion=$version" "/DStageDir=$setupStaging" "/DOutputDir=$work" `
    "/DSetupBaseName=$SetupBaseName" (Join-Path $RepoRoot 'scripts\oxbow.iss')
if ($LASTEXITCODE) { throw "ISCC failed (exit $LASTEXITCODE)" }

$setupExe = Join-Path $work "$SetupBaseName.exe"
if (-not (Test-Path $setupExe)) { throw "ISCC did not produce $setupExe" }

Write-Host "packaged: $portable7z"
Write-Host "packaged: $setupExe (version $version)"
