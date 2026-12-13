# Packs a build into dist\WebBug2-<version>-win32.zip (one folder, WebBug2\) and dist\WebBug2-<version>-symbols.zip.
#   WebBug2\SM2Launcher.exe, sm2.exe, sm2rt.dll       the launcher finds or sets up the game on first start
#   WebBug2\SDL3.dll                                   controllers other than Xbox ones (zlib, licenses\SDL3-zlib.txt)
#   WebBug2\patches\<language>.sm2p                   language patches (new bytes only, applied by the launcher)
#   WebBug2\recomplauncher.json                        how RecompLauncher sets the game up and starts it
#   WebBug2\README.md, LICENSE, licenses\
# The symbols zip holds the .pdb and .map files of the same build, to read crash reports.
# Nothing from the game is packed. Build first: cmake --build --preset ci-release
param(
    [string]$Bin = '',              # default: build\ci\port\loader\RelWithDebInfo
    [string]$Version = '',          # default: project(VERSION) in port\loader\CMakeLists.txt
    [string]$Out = ''               # default: dist\
)
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
if (-not $Bin) { $Bin = Join-Path $root 'build\ci\port\loader\RelWithDebInfo' }
if (-not $Out) { $Out = Join-Path $root 'dist' }
if (-not $Version) {
    $cmake = Get-Content (Join-Path $root 'port\loader\CMakeLists.txt') -Raw
    if ($cmake -notmatch 'project\(\S+ VERSION (\d+\.\d+(?:\.\d+)?)') { throw 'no project VERSION in port\loader\CMakeLists.txt' }
    $Version = $Matches[1]
}
$name = "WebBug2-$Version-win32"
$symName = "WebBug2-$Version-symbols"
New-Item -ItemType Directory -Force $Out | Out-Null

# Staged under %TEMP%, so nothing in the repository has to be deleted.
$stage = Join-Path ([IO.Path]::GetTempPath()) "$name-$PID"
$app = Join-Path $stage 'WebBug2'
$sym = Join-Path $stage 'symbols'
New-Item -ItemType Directory -Force $app, $sym, (Join-Path $app 'patches'), (Join-Path $app 'licenses') | Out-Null
foreach ($f in 'SM2Launcher.exe', 'sm2.exe', 'sm2rt.dll', 'SDL3.dll') { Copy-Item (Join-Path $Bin $f) $app -ErrorAction Stop }
foreach ($language in 'zh-Hans', 'en') {
    Copy-Item -LiteralPath (Join-Path $root "l10n\patches\$language.sm2p") (Join-Path $app 'patches') -ErrorAction Stop
}
Copy-Item (Join-Path $root 'README.md'), (Join-Path $root 'LICENSE'), (Join-Path $root 'recomplauncher.json') $app
Copy-Item (Join-Path $root 'licenses\*') (Join-Path $app 'licenses')
foreach ($f in 'sm2rt.pdb', 'sm2rt.map', 'sm2.pdb', 'SM2Launcher.pdb') {
    $p = Join-Path $Bin $f
    if (Test-Path $p) { Copy-Item $p $sym }
}

# Entries are written by hand with '/' separators: Windows PowerShell 5.1's Compress-Archive writes '\', which other
# unzip tools take as part of the file name.
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
function New-Zip([string]$Dir, [string]$Prefix, [string]$Zip) {
    if (Test-Path $Zip) { Remove-Item $Zip }
    $z = [IO.Compression.ZipFile]::Open($Zip, 'Create')
    try {
        $base = (Resolve-Path $Dir).Path.TrimEnd('\') + '\'
        foreach ($f in Get-ChildItem $Dir -Recurse -File | Sort-Object FullName) {
            $rel = $Prefix + $f.FullName.Substring($base.Length).Replace('\', '/')
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($z, $f.FullName, $rel, 'Optimal')
        }
    } finally { $z.Dispose() }
}
$zip = Join-Path $Out "$name.zip"
$symZip = Join-Path $Out "$symName.zip"
New-Zip $app 'WebBug2/' $zip
New-Zip $sym '' $symZip
Remove-Item -Recurse -Force $stage

$sums = foreach ($z in $zip, $symZip) {
    '{0}  {1}' -f (Get-FileHash $z -Algorithm SHA256).Hash.ToLower(), (Split-Path $z -Leaf)
}
$sums | Set-Content -Encoding ascii (Join-Path $Out "WebBug2-$Version-SHA256SUMS.txt")
$sums
