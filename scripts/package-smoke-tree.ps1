# Unpacks a player ZIP OUTSIDE every checkout and adds only what the queue runner needs to drive it, so the release
# smoke runs the files a player gets. In a checkout or worktree the layer falls back to the repository's own
# data/assetdb (layer/assetdb.cpp main_checkout), which hid the cutout masks that no package contains (0.9.6, 0.9.7).
#   .\scripts\package-smoke-tree.ps1 -Zip dist\BG3RTX-0.9.7-beta.zip      -> ..\BG3RTX-package-smoke
# Then stage tools/live_batches_staged/package_smoke (its "tree" is that folder). Nothing is launched or queued here.
param([Parameter(Mandatory)][string]$Zip, [string]$Out = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
if (-not $Out) { $Out = Join-Path $root '..\BG3RTX-package-smoke' }
$Out = [IO.Path]::GetFullPath($Out)
$Zip = (Resolve-Path -LiteralPath $Zip).Path
if (Test-Path -LiteralPath $Out) { throw "$Out exists: delete it yourself first (never replaced here), or give -Out" }
for ($d = [IO.DirectoryInfo]$Out; $d; $d = $d.Parent) {
  if (Test-Path -LiteralPath (Join-Path $d.FullName '.git')) { throw "$Out is inside the checkout $($d.FullName): the layer could fall back to its data" }
}
. (Join-Path $PSScriptRoot 'linked-path.ps1')
$linked = Find-LinkedAncestor $Out
if ($linked) { throw "linked output path: $linked" }
$tmp = $Out + '.unpacking'
if (Test-Path -LiteralPath $tmp) { throw "$tmp exists: an earlier unpack was interrupted; delete it first" }
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::ExtractToDirectory($Zip, $tmp)
$top = @(Get-ChildItem -LiteralPath $tmp -Force)
if ($top.Count -ne 1 -or -not (Test-Path -LiteralPath (Join-Path $top[0].FullName 'bin\VkLayer_bg3rtx.dll'))) {
  throw "$Zip is not a player package (one top folder with bin\VkLayer_bg3rtx.dll); left in $tmp"
}
Move-Item -LiteralPath $top[0].FullName -Destination $Out
[IO.Directory]::Delete($tmp, $false)
# Runner files: the layer opens nothing below scripts\ or tools\. Tracked files only.
$files = @(& git -C $root ls-files -- scripts tools/live_batches/*.py tools/live_batches/*.json tools/live_batches_staged/package_smoke tools/__init__.py)
if ($LASTEXITCODE -ne 0 -or -not $files.Count) { throw 'git ls-files failed' }
foreach ($f in $files) {
  $dst = Join-Path $Out $f
  if (Test-Path -LiteralPath $dst) { throw "the package already contains $f" }
  [IO.Directory]::CreateDirectory((Split-Path $dst)) | Out-Null
  Copy-Item -LiteralPath (Join-Path $root $f) -Destination $dst
}
[IO.Directory]::CreateDirectory((Join-Path $Out 'captures')) | Out-Null
Write-Host "Package smoke tree: $Out ($((Get-Content -LiteralPath (Join-Path $Out 'VERSION.txt'))[0..1] -join ', ')), $($files.Count) runner files added"
