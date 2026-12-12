# 通过 GitHub REST API 推送当前工作树。
#
# 为什么要这个：本机到 github.com:443 的 git 通道被重置，
# 但 api.github.com 可用（gh 已登录，token 含 repo 权限）。
# 所以绕开 git 传输层，直接用 Git Data API 建 blob/tree/commit 再更新 ref。
#
# 用法:  pwsh -File scripts/gh-push.ps1 -Message "xxx"

param(
    [string]$Message = "sync",
    [string]$Repo = "ssx-computer/qca9377-macos",
    [string]$Branch = "main"
)

$ErrorActionPreference = "Stop"
$root = (Get-Location).Path

function Invoke-Gh($argsList) {
    $out = & gh @argsList
    if ($LASTEXITCODE -ne 0) { throw "gh failed: gh $($argsList -join ' ')" }
    return $out
}

Write-Host "==> remote head"
$headSha = (Invoke-Gh @("api", "repos/$Repo/git/ref/heads/$Branch", "--jq", ".object.sha")) | Out-String
$headSha = $headSha.Trim()

$commitJson = (Invoke-Gh @("api", "repos/$Repo/git/commits/$headSha")) | Out-String
$baseTree = ($commitJson | ConvertFrom-Json).tree.sha
Write-Host "    head=$headSha tree=$baseTree"

$files = (& git ls-files) | Where-Object { $_ -ne "" }
Write-Host "==> $($files.Count) files"

$entries = New-Object System.Collections.ArrayList

foreach ($f in $files) {
    $full = Join-Path $root ($f -replace '/', '\')
    if (-not (Test-Path $full)) { Write-Host "    [skip missing] $f"; continue }

    $bytes = [IO.File]::ReadAllBytes($full)
    $b64   = [Convert]::ToBase64String($bytes)

    $tmp = [IO.Path]::GetTempFileName()
    $obj = @{ content = $b64; encoding = "base64" } | ConvertTo-Json -Compress
    [IO.File]::WriteAllText($tmp, $obj, [Text.UTF8Encoding]::new($false))

    $sha = (Invoke-Gh @("api", "repos/$Repo/git/blobs", "-X", "POST", "--input", $tmp, "--jq", ".sha")) | Out-String
    $sha = $sha.Trim()
    Remove-Item $tmp -Force

    $mode = if ($f.EndsWith(".sh")) { "100755" } else { "100644" }
    [void]$entries.Add(@{ path = $f; mode = $mode; type = "blob"; sha = $sha })
    Write-Host "    blob $f"
}

Write-Host "==> tree"
$treeTmp = [IO.Path]::GetTempFileName()
$treeObj = @{ tree = $entries } | ConvertTo-Json -Depth 6 -Compress
[IO.File]::WriteAllText($treeTmp, $treeObj, [Text.UTF8Encoding]::new($false))
$treeSha = (Invoke-Gh @("api", "repos/$Repo/git/trees", "-X", "POST", "--input", $treeTmp, "--jq", ".sha")) | Out-String
$treeSha = $treeSha.Trim()
Remove-Item $treeTmp -Force
Write-Host "    tree=$treeSha"

Write-Host "==> commit"
$commitTmp = [IO.Path]::GetTempFileName()
$newCommit = @{ message = $Message; tree = $treeSha; parents = @($headSha) } | ConvertTo-Json -Depth 4 -Compress
[IO.File]::WriteAllText($commitTmp, $newCommit, [Text.UTF8Encoding]::new($false))
$commitSha = (Invoke-Gh @("api", "repos/$Repo/git/commits", "-X", "POST", "--input", $commitTmp, "--jq", ".sha")) | Out-String
$commitSha = $commitSha.Trim()
Remove-Item $commitTmp -Force
Write-Host "    commit=$commitSha"

Write-Host "==> update ref"
$refTmp = [IO.Path]::GetTempFileName()
$refObj = @{ sha = $commitSha; force = $true } | ConvertTo-Json -Compress
[IO.File]::WriteAllText($refTmp, $refObj, [Text.UTF8Encoding]::new($false))
Invoke-Gh @("api", "repos/$Repo/git/refs/heads/$Branch", "-X", "PATCH", "--input", $refTmp) | Out-Null
Remove-Item $refTmp -Force

Write-Host "OK -> https://github.com/$Repo/commit/$commitSha"
