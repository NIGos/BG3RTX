# The test tree: a separate checkout of main that in-game jobs without a "tree" run on, so
# development and merges in the main checkout never change a build under a running game.
#
#   .\scripts\test-tree.ps1            # create it (first time) or move it to main's HEAD, then build
#   .\scripts\test-tree.ps1 -Status    # print the commit it is on
#   .\scripts\test-tree.ps1 -SkipBuild # sync only, after a docs/tooling-only merge; builds anyway when the last
#                                      # successful build here is from other sources (build\built_commit.txt)
#
# Location: .claude\worktrees\test-main (detached at a main commit). Don't sync it while a
# queued job runs on it: the core would hot-reload mid-run (this script refuses).
param([switch]$Status, [switch]$SkipBuild)

$ErrorActionPreference = "Continue"   # build.ps1 writes native stderr (vswhere) that is not an error
$root = Split-Path $PSScriptRoot -Parent
$tree = Join-Path $root ".claude\worktrees\test-main"

if ($Status) {
  if (Test-Path $tree) { git -C $tree log --oneline -1 } else { "no test tree yet" }
  return
}

$busy = Get-ChildItem (Join-Path $root "captures\queue\running\*.json") -ErrorAction SilentlyContinue |
        ForEach-Object { Get-Content $_.FullName -Raw | ConvertFrom-Json } |
        Where-Object { -not $_.tree -or $_.tree -match 'test-main' }
if ($busy) { Write-Host "NOT SYNCED: job $($busy.name) is running on the test tree"; exit 1 }

$head = (git -C $root rev-parse main).Trim()
if (-not (Test-Path $tree)) {
  git -C $root worktree add --detach $tree $head | Out-Null
} else {
  $said = git -C $tree checkout --detach $head 2>&1
}
if ($LASTEXITCODE -ne 0) { Write-Host "NOT SYNCED: git could not move the test tree to $head"; $said | Select-Object -Last 5 | ForEach-Object { Write-Host "  $_" }; exit 1 }
# A failed or skipped build must not leave old DLLs under a new commit: the queue would test the wrong code.
$record = Join-Path $tree 'build\built_commit.txt'
if ($SkipBuild) {
  $built = if (Test-Path -LiteralPath $record) { ([string](Get-Content -LiteralPath $record -TotalCount 1)).Trim() } else { '' }
  if ($built) { git -C $tree diff --quiet $built $head -- layer core common shaders tools/launcher tools/hairconv CMakeLists.txt 2>$null }
  if (-not $built -or $LASTEXITCODE -ne 0) {
    Write-Host "test tree: last good build is from $(if ($built) { "$built, with other sources" } else { 'an unknown commit' }); building"
    $SkipBuild = $false
  }
}
if (-not $SkipBuild) {
  Remove-Item -LiteralPath $record -ErrorAction SilentlyContinue
  & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tree "scripts\build.ps1") 2>&1 |
    Select-String 'error|FAILED' | ForEach-Object { Write-Host "  $_" }
  if ($LASTEXITCODE -ne 0) { Write-Host "BUILD FAILED in the test tree"; exit 1 }
  Set-Content -LiteralPath $record -Value $head
}
Write-Host "test tree at $(git -C $tree log --oneline -1)"
