Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.IO.Compression.FileSystem
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$base = Split-Path -Parent $MyInvocation.MyCommand.Path
$manifest = 'https://raw.githubusercontent.com/TheOmega-hash/Golden-Axe-HD-Assets/main/manifest.json'
$form = New-Object System.Windows.Forms.Form
$form.Text = 'Golden Axe Recomp HD'
$form.ClientSize = New-Object System.Drawing.Size(440,245)
$form.StartPosition = 'CenterScreen'
$label = New-Object System.Windows.Forms.Label
$label.SetBounds(20,15,400,30)
$label.Text = 'Downloads opcionais'
$form.Controls.Add($label)
$hd = New-Object System.Windows.Forms.Button
$hd.SetBounds(20,50,400,38)
$hd.Text = 'Baixar ou atualizar texturas HD'
$form.Controls.Add($hd)
$pc6 = New-Object System.Windows.Forms.Button
$pc6.SetBounds(20,95,400,38)
$pc6.Text = 'Baixar cenários HD 6x para PC'
$form.Controls.Add($pc6)
$release = New-Object System.Windows.Forms.Button
$release.SetBounds(20,140,400,38)
$release.Text = 'Baixar nova versão para Windows'
$form.Controls.Add($release)
$play = New-Object System.Windows.Forms.Button
$play.SetBounds(20,185,400,38)
$play.Text = 'Continuar para o jogo'
$form.Controls.Add($play)
$release.Add_Click({
  try {
    $release.Enabled=$false; $label.Text='Consultando novas versões...'; $form.Refresh()
    $info=Invoke-RestMethod -Uri 'https://api.github.com/repos/TheOmega-hash/Golden-Axe_Recomp_HD/releases/latest' -Headers @{'User-Agent'='Golden-Axe-Recomp-HD'} -TimeoutSec 30
    $asset=$info.assets | Where-Object { $_.name -match '(?i)windows.*\.zip$' -and $_.browser_download_url -match '^https://github\.com/TheOmega-hash/Golden-Axe_Recomp_HD/releases/download/' } | Select-Object -First 1
    if (!$asset) { throw 'Nenhum pacote Windows disponível na release.' }
    $save=New-Object System.Windows.Forms.SaveFileDialog; $save.FileName=$asset.name; $save.Filter='Arquivo ZIP (*.zip)|*.zip'
    if ($save.ShowDialog() -eq [Windows.Forms.DialogResult]::OK) {
      $label.Text='Baixando nova versão...'; $form.Refresh()
      $client=New-Object System.Net.WebClient
      try { $client.DownloadFile($asset.browser_download_url, $save.FileName) } finally { $client.Dispose() }
      [Windows.Forms.MessageBox]::Show('Download concluído. Extraia o ZIP para usar a nova versão.','Golden Axe') | Out-Null
    }
  } catch { [Windows.Forms.MessageBox]::Show(('Não foi possível baixar a versão: ' + $_.Exception.Message),'Versão indisponível') | Out-Null }
  finally { $label.Text='Downloads opcionais'; $release.Enabled=$true }
})
$play.Add_Click({ $form.Close() })
function Install-HD([bool]$pc) {
  $temp = Join-Path $base ('hd-download-' + [Guid]::NewGuid().ToString('N'))
  $keep = $false
  try {
    $hd.Enabled = $false; $pc6.Enabled = $false
    $label.Text = 'Consultando pacote HD...'; $form.Refresh()
    $index = Invoke-RestMethod -Uri $manifest -TimeoutSec 30
    $p = if ($pc) { $index.textures_pc } else { $index.textures }
    if (-not $p -or $p.url -notmatch '^https://github\.com/TheOmega-hash/Golden-Axe-HD-Assets/releases/download/[A-Za-z0-9._/-]+\.zip$' -or $p.sha256 -notmatch '^[a-f0-9]{64}$' -or $p.size -lt 1 -or $p.size -gt 536870912) { throw 'Manifesto inválido.' }
    New-Item -ItemType Directory -Path $temp | Out-Null
    $archive = Join-Path $temp 'pacote.zip'
    $label.Text = 'Baixando texturas...'; $form.Refresh()
    $client = New-Object System.Net.WebClient
    try { $client.DownloadFile($p.url, $archive) } finally { $client.Dispose() }
    if ((Get-Item -LiteralPath $archive).Length -ne $p.size -or (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant() -ne $p.sha256) { throw 'A verificação do pacote falhou.' }
    $label.Text = 'Instalando texturas...'; $form.Refresh()
    $out = Join-Path $temp 'extraido'; New-Item -ItemType Directory $out | Out-Null
    $names = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    $zip = [IO.Compression.ZipFile]::OpenRead($archive)
    try {
      $total = 0; $count = 0
      foreach ($entry in $zip.Entries) {
        if ($entry.FullName.EndsWith('/')) { continue }
        $name = $entry.FullName; $count++; $total += $entry.Length
        $valid = if ($pc) { $name -match '^data/hd_bg_pc_realesrgan/[A-Za-z0-9_-]+\.(png|ref)$' } else { $name -match '^data/(hd_bg_v8|hdobj|hd_tex|menu)/[A-Za-z0-9_./-]+\.(png|txt|ref)$' }
        if ($count -gt 10000 -or $total -gt 1073741824 -or !$names.Add($name) -or $name.Contains('..') -or !$valid) { throw 'Caminho ou tamanho inválido no pacote.' }
        $dest = Join-Path $out ($name.Replace('/', '\'))
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dest) | Out-Null
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $dest)
      }
    } finally { $zip.Dispose() }
    $folders = if ($pc) { @('hd_bg_pc_realesrgan') } else { @('hd_bg_v8','hdobj','hd_tex','menu') }
    if ($pc) {
      foreach ($name in @('bonus_night','select','stage1','stage2','stage3','stage4','stage5','stage6','stage7','stage8','title')) {
        if (!(Test-Path -LiteralPath (Join-Path $out "data/hd_bg_pc_realesrgan/$name.png") -PathType Leaf)) { throw 'Pacote PC incompleto.' }
      }
      foreach ($name in @('bonus_night','stage1','stage2','stage3','stage4','stage5','stage6','stage7','stage8')) {
        if (!(Test-Path -LiteralPath (Join-Path $out "data/hd_bg_pc_realesrgan/$name.ref") -PathType Leaf)) { throw 'Referência PC ausente.' }
      }
      Set-Content -LiteralPath (Join-Path $out 'data/hd_bg_pc_realesrgan/complete.ok') -Encoding ASCII -Value 'Real-ESRGAN 6x'
    }
    foreach ($folder in $folders) { if (!(Test-Path -LiteralPath (Join-Path $out "data/$folder") -PathType Container)) { throw 'Pacote incompleto.' } }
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
      for ($i=$done.Count-1; $i -ge 0; $i--) {
        $old=Join-Path $data $done[$i]; $saved=Join-Path $backup $done[$i]
        try { Remove-Item -LiteralPath $old -Recurse -Force; if (Test-Path -LiteralPath $saved) { Move-Item -LiteralPath $saved -Destination $old } } catch { $keep = $true }
      }
      throw
    }
    [Windows.Forms.MessageBox]::Show('Texturas HD instaladas.','Golden Axe') | Out-Null
  } catch { [Windows.Forms.MessageBox]::Show(('Não foi possível instalar as texturas: ' + $_.Exception.Message),'Download indisponível') | Out-Null }
  finally { if (!$keep -and (Test-Path -LiteralPath $temp)) { Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue }; $label.Text='Downloads opcionais'; $hd.Enabled=$true; $pc6.Enabled=$true }
}
$hd.Add_Click({ Install-HD $false })
$pc6.Add_Click({ Install-HD $true })
[void]$form.ShowDialog()
