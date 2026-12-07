# Headless download helper used by the in-game menu (no window).
# usage: powershell -NoProfile -ExecutionPolicy Bypass -File downloads.ps1 -Action hd|pc6|release|check -Status <file>
# The status file always holds one line: state|percent|detail   (state = run, done or error)
param([ValidateSet('hd','pc6','release','check')][string]$Action = 'check', [string]$Status = '')
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$base = Split-Path -Parent $MyInvocation.MyCommand.Path
$manifest = 'https://raw.githubusercontent.com/TheOmega-hash/Golden-Axe-HD-Assets/main/manifest.json'
$releases = 'https://api.github.com/repos/TheOmega-hash/Golden-Axe_Recomp_HD/releases/latest'
$ua = @{ 'User-Agent' = 'Golden-Axe-Recomp-HD' }

function Set-Status([string]$state, [int]$pct, [string]$detail) {
  if (!$Status) { Write-Output "$state|$pct|$detail"; return }
  $tmp = "$Status.tmp"
  [IO.File]::WriteAllText($tmp, "$state|$pct|$detail", (New-Object Text.UTF8Encoding($false)))
  Move-Item -LiteralPath $tmp -Destination $Status -Force
}

# streamed download with progress between $from and $to percent
function Get-File([string]$url, [string]$dest, [int]$from, [int]$to) {
  $req = [Net.HttpWebRequest]::Create($url); $req.UserAgent = $ua['User-Agent']; $req.Timeout = 60000
  $resp = $req.GetResponse(); $len = $resp.ContentLength
  $in = $resp.GetResponseStream(); $out = [IO.File]::Create($dest)
  try {
    $buf = New-Object byte[] 1048576; $got = 0; $last = -1
    while (($n = $in.Read($buf, 0, $buf.Length)) -gt 0) {
      $out.Write($buf, 0, $n); $got += $n
      if ($len -gt 0) { $p = [int]($from + ($to - $from) * $got / $len); if ($p -ne $last) { Set-Status 'run' $p 'download'; $last = $p } }
    }
  } finally { $out.Dispose(); $in.Dispose(); $resp.Dispose() }
}

function Install-Pack([bool]$pc) {
  $temp = Join-Path $base ('hd-download-' + [Guid]::NewGuid().ToString('N'))
  $keep = $false
  try {
    Set-Status 'run' 1 'manifest'
    $index = Invoke-RestMethod -Uri $manifest -TimeoutSec 30
    $p = if ($pc) { $index.textures_pc } else { $index.textures }
    if (-not $p -or $p.url -notmatch '^https://github\.com/TheOmega-hash/Golden-Axe-HD-Assets/releases/download/[A-Za-z0-9._/-]+\.zip$' -or $p.sha256 -notmatch '^[a-f0-9]{64}$' -or $p.size -lt 1 -or $p.size -gt 536870912) { throw 'Invalid manifest.' }
    New-Item -ItemType Directory -Path $temp | Out-Null
    $archive = Join-Path $temp 'pack.zip'
    Get-File $p.url $archive 2 85
    Set-Status 'run' 86 'verify'
    if ((Get-Item -LiteralPath $archive).Length -ne $p.size -or (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant() -ne $p.sha256) { throw 'Package verification failed.' }
    $out = Join-Path $temp 'extracted'; New-Item -ItemType Directory $out | Out-Null
    $names = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    $zip = [IO.Compression.ZipFile]::OpenRead($archive)
    try {
      $total = 0; $count = 0; $all = $zip.Entries.Count; $last = -1
      foreach ($entry in $zip.Entries) {
        if ($entry.FullName.EndsWith('/')) { continue }
        $name = $entry.FullName; $count++; $total += $entry.Length
        $valid = if ($pc) { $name -match '^data/hd_bg_pc_realesrgan/[A-Za-z0-9_-]+\.(png|ref)$' } else { $name -match '^data/(hd_bg_v8|hdobj|hd_tex|menu)/[A-Za-z0-9_./-]+\.(png|txt|ref)$' }
        if ($count -gt 10000 -or $total -gt 1073741824 -or !$names.Add($name) -or $name.Contains('..') -or !$valid) { throw 'Invalid path or size in the package.' }
        $dest = Join-Path $out ($name.Replace('/', '\'))
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dest) | Out-Null
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $dest)
        $pp = 87 + [int](10 * $count / [Math]::Max(1, $all)); if ($pp -ne $last) { Set-Status 'run' $pp 'install'; $last = $pp }
      }
    } finally { $zip.Dispose() }
    $folders = if ($pc) { @('hd_bg_pc_realesrgan') } else { @('hd_bg_v8','hdobj','hd_tex','menu') }
    if ($pc) {
      foreach ($name in @('bonus_night','select','stage1','stage2','stage3','stage4','stage5','stage6','stage7','stage8','title')) {
        if (!(Test-Path -LiteralPath (Join-Path $out "data/hd_bg_pc_realesrgan/$name.png") -PathType Leaf)) { throw 'Incomplete PC package.' }
      }
      foreach ($name in @('bonus_night','stage1','stage2','stage3','stage4','stage5','stage6','stage7','stage8')) {
        if (!(Test-Path -LiteralPath (Join-Path $out "data/hd_bg_pc_realesrgan/$name.ref") -PathType Leaf)) { throw 'Missing PC reference.' }
      }
      Set-Content -LiteralPath (Join-Path $out 'data/hd_bg_pc_realesrgan/complete.ok') -Encoding ASCII -Value 'PC 6x'
    }
    foreach ($folder in $folders) { if (!(Test-Path -LiteralPath (Join-Path $out "data/$folder") -PathType Container)) { throw 'Incomplete package.' } }
    Set-Status 'run' 98 'install'
    $data = Join-Path $base 'data'; $backup = Join-Path $temp 'backup'
    New-Item -ItemType Directory -Force $data,$backup | Out-Null
    $done = New-Object 'System.Collections.Generic.List[string]'
    try {
      foreach ($folder in $folders) {
        $old = Join-Path $data $folder; $saved = Join-Path $backup $folder
        if (Test-Path -LiteralPath $old) { Move-Item -LiteralPath $old -Destination $saved }
        try { Move-Item -LiteralPath (Join-Path $out "data/$folder") -Destination $old }
        catch { if (Test-Path -LiteralPath $saved) { try { Move-Item -LiteralPath $saved -Destination $old } catch { $keep = $true } }; throw }
        $done.Add($folder)
      }
    } catch {
      for ($i = $done.Count - 1; $i -ge 0; $i--) {
        $old = Join-Path $data $done[$i]; $saved = Join-Path $backup $done[$i]
        try { Remove-Item -LiteralPath $old -Recurse -Force; if (Test-Path -LiteralPath $saved) { Move-Item -LiteralPath $saved -Destination $old } } catch { $keep = $true }
      }
      throw
    }
    Set-Status 'done' 100 'installed'
  } finally { if (!$keep -and (Test-Path -LiteralPath $temp)) { Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue } }
}

function Get-LatestWindowsAsset {
  $info = Invoke-RestMethod -Uri $releases -Headers $ua -TimeoutSec 30
  $asset = $info.assets | Where-Object { $_.name -match '(?i)windows.*\.zip$' -and $_.browser_download_url -match '^https://github\.com/TheOmega-hash/Golden-Axe_Recomp_HD/releases/download/' } | Select-Object -First 1
  return @($info.tag_name, $asset)
}

try {
  switch ($Action) {
    'check' {
      $tag, $asset = Get-LatestWindowsAsset
      Set-Status 'done' 100 $tag
    }
    'release' {
      Set-Status 'run' 1 'check'
      $tag, $asset = Get-LatestWindowsAsset
      if (!$asset) { throw 'No Windows package available in the release.' }
      $dl = Join-Path ([Environment]::GetFolderPath('UserProfile')) 'Downloads'
      if (!(Test-Path -LiteralPath $dl)) { $dl = $base }
      $dest = Join-Path $dl $asset.name
      Get-File $asset.browser_download_url $dest 2 99
      Start-Process explorer.exe -ArgumentList "/select,`"$dest`""
      Set-Status 'done' 100 $dest
    }
    'hd'  { Install-Pack $false }
    'pc6' { Install-Pack $true }
  }
} catch {
  Set-Status 'error' 0 ($_.Exception.Message -replace '[\r\n|]', ' ')
  exit 1
}
