# Remove a worktree under .claude/worktrees safely: unlink every junction without following it
# ([IO.Directory]::Delete(path,false)), check that the shared external/ + data/assetdb file count is
# unchanged before and after, then git worktree remove. Never use rm -rf / git worktree remove directly.
#   powershell -File scripts/remove-worktree.ps1 -Name <folder>            refuses uncommitted or unpushed work
#   powershell -File scripts/remove-worktree.ps1 -Name <folder> -Discard   removes it with that work
# Run the main checkout's copy: a worktree's copy would count that worktree's own (missing or linked) shared folders.
# A folder that is not a registered worktree only gets its junctions unlinked; the folder itself is left in place.
param([Parameter(Mandatory = $true)][string]$Name, [switch]$Discard)
$ErrorActionPreference = 'Stop'
$m = Split-Path $PSScriptRoot  # the checkout that holds this script (the repo moved from C: to E: in 2026-11)
if (-not (Test-Path -LiteralPath (Join-Path $m '.git') -PathType Container)) {
  throw "remove-worktree.ps1 must be run from the main checkout: $m is a linked worktree (or not a checkout), so its external/ and data/assetdb are not the shared folders this script protects. Run <main checkout>\scripts\remove-worktree.ps1 -Name $Name"
}
if ($Name -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]*$') { throw "worktree name '$Name': a folder name under .claude\worktrees, without path separators" }
if ($Name -eq 'test-main') { throw 'test-main is the live test tree of merge-green and the queue runner: it is never removed' }
$wt = Join-Path $m ".claude\worktrees\$Name"
# Recursive: vt_alpha, hair_grooms and hair_capture are shared too. A running game may add captures: only a loss counts.
function SharedCount { @(Get-ChildItem -LiteralPath "$m\external" -Recurse -Force -File).Count + @(Get-ChildItem -LiteralPath "$m\data\assetdb" -Recurse -Force -File).Count }
# Folder links below a folder, never entering one (what is behind it belongs to somebody else). An unreadable folder
# stops the script: a link nobody saw would be followed by git worktree remove.
function Get-Links([string]$dir) {
  foreach ($d in [IO.Directory]::GetDirectories($dir)) {
    if ([IO.File]::GetAttributes($d) -band [IO.FileAttributes]::ReparsePoint) { $d } else { Get-Links $d }
  }
}
$before = SharedCount
if ($before -lt 990) { throw "shared folders already incomplete ($before files): stop" }
if (-not (Test-Path -LiteralPath $wt)) { "missing $wt"; exit 0 }
Set-Location $m
$registered = @(git worktree list --porcelain | Where-Object { $_ -like 'worktree *' } | ForEach-Object { [IO.Path]::GetFullPath($_.Substring(9)) }) -contains [IO.Path]::GetFullPath($wt)
if ($registered -and -not $Discard) {
  $changes = @(git -C $wt status --porcelain)
  if ($LASTEXITCODE) { throw "cannot read the state of ${wt}: nothing removed" }
  if ($changes.Count) { throw "$Name has $($changes.Count) uncommitted or untracked file(s), first: $($changes[0].Trim()). Nothing removed; commit them, or give -Discard" }
  $unpushed = [int](git -C $wt rev-list --count HEAD --not --remotes main)
  if ($LASTEXITCODE) { throw "cannot read the commits of ${wt}: nothing removed" }
  if ($unpushed) { throw "$Name has $unpushed commit(s) on no remote branch and not in main. Nothing removed; push them, or give -Discard" }
}
# Unlink every reparse point without following it: Directory.Delete(path, false) on a junction removes only the link.
$links = @(Get-Links $wt)
foreach ($l in $links) { [System.IO.Directory]::Delete($l, $false) }
$left = @(Get-Links $wt).Count
if ($left -ne 0) { throw "$left reparse points still in ${wt}, not removing" }
if ((SharedCount) -lt $before) { throw 'shared folders lost files while unlinking: stop' }
if (-not $registered) {
  "$Name is not a registered worktree: $($links.Count) links unlinked, shared files $before intact; the folder is left in place (delete it by hand once you have looked inside)"
  exit 0
}
git worktree remove --force $wt
if ($LASTEXITCODE) { throw "git worktree remove failed (exit $LASTEXITCODE): $wt is still there; its junctions are already unlinked" }
if ((SharedCount) -lt $before) { throw 'SHARED FOLDERS LOST FILES during worktree removal' }
"removed $Name ($($links.Count) links unlinked, shared files $before intact)"
