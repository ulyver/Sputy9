<#
.SYNOPSIS
    Arranca el stack completo de Radio Online en https://radio.tudominio.com :
      1. Icecast2 local en 127.0.0.1:8000 (baja latencia)
      2. Cloudflare Tunnel (cloudflared) conectado a https://radio.tudominio.com (Mode=Named)
         o túnel rápido temporal (Mode=Quick)
      3. Opcionalmente inicia DiscNativePro con --chat --radio
#>
param(
    [ValidateSet("Named", "Quick")]
    [string]$Mode = "Named",
    [switch]$LaunchApp
)

$ErrorActionPreference = "Stop"
$iceDir = "C:\Users\DZL\.gemini\antigravity\scratch\tools\icecast"
$iceExe = Join-Path $iceDir "bin\icecast.exe"
$cfExe  = "C:\Users\DZL\.gemini\antigravity\scratch\tools\cloudflared\cloudflared.exe"
$appExe = "C:\Users\DZL\.gemini\antigravity\scratch\DiscNativePro\build\DiscNativePro_artefacts\Release\DiscNativePro.exe"
$tokenFile = Join-Path $env:APPDATA "DiscNativePro\cloudflared_tunnel.token"

# Copiar configuración optimizada y reproductor web a Icecast2
Copy-Item -Path (Join-Path $PSScriptRoot "icecast.xml") -Destination (Join-Path $iceDir "icecast.xml") -Force
Copy-Item -Path (Join-Path $PSScriptRoot "player.html") -Destination (Join-Path $iceDir "web\player.html") -Force

# 1. Iniciar Icecast2 si no está activo
$existingIce = Get-Process -Name "icecast" -ErrorAction SilentlyContinue
if (-not $existingIce) {
    Write-Host "[1/3] Iniciando Icecast2 en http://127.0.0.1:8000 ..." -ForegroundColor Cyan
    Start-Process -FilePath $iceExe -ArgumentList "-c", "icecast.xml" -WorkingDirectory $iceDir -WindowStyle Minimized
    Start-Sleep -Seconds 2
} else {
    Write-Host "[1/3] Icecast2 ya está en ejecución (PID: $($existingIce.Id))." -ForegroundColor Green
}

# 1b. Iniciar servidor de Control Remoto Móvil / Sputy9 en http://127.0.0.1:8088 (si no está ya escuchando)
$remoteScript = Join-Path $PSScriptRoot "remote_control_server.ps1"
if (Test-Path $remoteScript) {
    $port8088Busy = $false
    try {
        $tcp = New-Object System.Net.Sockets.TcpClient
        $iar = $tcp.BeginConnect("127.0.0.1", 8088, $null, $null)
        if ($iar.AsyncWaitHandle.WaitOne(300, $false)) {
            $tcp.EndConnect($iar)
            $port8088Busy = $true
        }
        $tcp.Close()
    } catch {}
    if (-not $port8088Busy) {
        Write-Host "[1b/3] Iniciando Servidor Sputy9 / Control Remoto (https://control.tudominio.com)..." -ForegroundColor Cyan
        $psBin = (Get-Command pwsh -ErrorAction SilentlyContinue).Source
        if (-not $psBin) { $psBin = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" }
        Start-Process -FilePath $psBin -ArgumentList "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $remoteScript -WindowStyle Minimized
    } else {
        Write-Host "[1b/3] Servidor Sputy9 / Control Remoto ya está activo en 127.0.0.1:8088." -ForegroundColor Green
    }
}

# 2. Iniciar Cloudflare Tunnel
Write-Host "[2/3] Iniciando Cloudflare Tunnel ($Mode)..." -ForegroundColor Cyan
$existingCf = Get-Process -Name "cloudflared" -ErrorAction SilentlyContinue
if ($existingCf) {
    $existingCf | Stop-Process -Force
    Start-Sleep -Milliseconds 300
}

if ($Mode -eq "Named") {
    if (Test-Path $tokenFile) {
        $token = (Get-Content $tokenFile -Raw).Trim()
        Start-Process -FilePath $cfExe -ArgumentList "tunnel", "--no-autoupdate", "run", "--token", $token -WindowStyle Minimized
        Write-Host "Túnel 'discnative-radio' activo en https://radio.tudominio.com/" -ForegroundColor Green
    } else {
        $cfgPath = Join-Path $PSScriptRoot "cloudflared_config.yml"
        if (!(Test-Path $cfgPath)) {
            Write-Error "No existe token ni $cfgPath. Ejecuta .\setup_cloudflare_domain.ps1 -Domain 'radio.tudominio.com'"
            exit 1
        }
        Start-Process -FilePath $cfExe -ArgumentList "tunnel", "--config", $cfgPath, "run" -WindowStyle Minimized
    }
} else {
    Start-Process -FilePath $cfExe -ArgumentList "tunnel", "--url", "http://127.0.0.1:8000" -WindowStyle Normal
}

# 3. Opcional: lanzar DiscNativePro en modo AI DJ + Radio (si no está ya abierto)
if ($LaunchApp -and (Test-Path $appExe)) {
    $existingApp = Get-Process -Name "DiscNativePro" -ErrorAction SilentlyContinue
    if (-not $existingApp) {
        Write-Host "[3/3] Iniciando DiscNativePro (--chat --radio)..." -ForegroundColor Cyan
        Start-Process -FilePath $appExe -ArgumentList "--chat", "--radio" -WorkingDirectory (Split-Path $appExe)
    } else {
        Write-Host "[3/3] DiscNativePro ya está abierto (PID: $($existingApp.Id))." -ForegroundColor Green
    }
}

Write-Host "`nRadio lista:" -ForegroundColor Green
Write-Host "  Web Player : https://radio.tudominio.com/" -ForegroundColor Yellow
Write-Host "  Stream OGG : /radio.ogg" -ForegroundColor Yellow

