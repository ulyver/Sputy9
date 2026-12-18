<#
.SYNOPSIS
    Configura un Cloudflare Named Tunnel para exponer tu Icecast2 local (127.0.0.1:8000)
    en tu propio dominio HTTPS de Cloudflare SIN abrir puertos en tu router.
.EXAMPLE
    .\setup_cloudflare_domain.ps1 -Domain "radio.tudominio.com"
#>
param(
    [Parameter(Mandatory = $true)]
    [string]$Domain,
    [string]$TunnelName = "discnative-radio"
)

$ErrorActionPreference = "Stop"
$cfExe = "C:\Users\DZL\.gemini\antigravity\scratch\tools\cloudflared\cloudflared.exe"
$cfUserDir = Join-Path $env:USERPROFILE ".cloudflared"

if (!(Test-Path $cfExe)) {
    Write-Error "cloudflared.exe no encontrado en $cfExe"
    exit 1
}

Write-Host "=== PASO 1: Autenticación con Cloudflare ===" -ForegroundColor Cyan
Write-Host "Se abrirá tu navegador para elegir el dominio en tu cuenta de Cloudflare..."
& $cfExe tunnel login

Write-Host "`n=== PASO 2: Creando túnel '$TunnelName' ===" -ForegroundColor Cyan
& $cfExe tunnel create $TunnelName

# Obtener Tunnel UUID
$listJson = & $cfExe tunnel list --output json | ConvertFrom-Json
$tunnel = $listJson | Where-Object { $_.name -eq $TunnelName } | Select-Object -First 1
if (-not $tunnel) {
    Write-Error "No se pudo encontrar el túnel '$TunnelName'."
    exit 1
}
$tunnelId = $tunnel.id
$credFile = Join-Path $cfUserDir "$tunnelId.json"

Write-Host "Tunnel ID: $tunnelId" -ForegroundColor Green

Write-Host "`n=== PASO 3: Creando registro DNS CNAME para $Domain ===" -ForegroundColor Cyan
& $cfExe tunnel route dns $TunnelName $Domain

Write-Host "`n=== PASO 4: Generando cloudflared_config.yml ===" -ForegroundColor Cyan
$configPath = Join-Path $PSScriptRoot "cloudflared_config.yml"
$yaml = @"
tunnel: $tunnelId
credentials-file: $credFile

ingress:
  - hostname: $Domain
    service: http://127.0.0.1:8000
    originRequest:
      noTLSVerify: true
      disableChunkedEncoding: true
  - service: http_status:404
"@
[System.IO.File]::WriteAllText($configPath, $yaml, [System.Text.Encoding]::UTF8)

Write-Host "`n¡LISTO! Tu radio estará disponible en:" -ForegroundColor Green
Write-Host "  Reproductor Web : https://$Domain/" -ForegroundColor Yellow
Write-Host "  Stream OGG      : https://$Domain/radio.ogg" -ForegroundColor Yellow
Write-Host "`nAhora ejecuta: .\start_radio_stack.ps1 -Mode Named" -ForegroundColor Cyan
