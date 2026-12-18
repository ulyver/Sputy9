<#
.SYNOPSIS
    Ejemplo de Agente IA / Automatización externa para DiscNativePro Radio.
    Lee el estado y metadatos en vivo desde ai_radio_state.json e inyecta comandos
    ("next_track", "crossfade", "trigger_voiceover") en ai_radio_commands.json.
#>
param(
    [ValidateSet("status", "next_track", "crossfade", "voiceover", "start_radio", "stop_radio")]
    [string]$Action = "status",
    [string]$VoiceoverText = "Estás escuchando Radio Patiperro, Power by D Z L, música continua las 24 horas.",
    [double]$DurationSec = 4.0
)

$appData = Join-Path $env:APPDATA "DiscNativePro"
$stateFile = Join-Path $appData "ai_radio_state.json"
$cmdFile   = Join-Path $appData "ai_radio_commands.json"

if ($Action -eq "status") {
    if (Test-Path $stateFile) {
        Get-Content $stateFile -Raw
    } else {
        Write-Host "DiscNativePro no ha publicado estado todavía ($stateFile)."
    }
    exit 0
}

$payload = switch ($Action) {
    "next_track"  { @{ action = "next_track"; params = @{ reason = "AI DJ transition" } } }
    "crossfade"   { @{ action = "crossfade";  params = @{ durationSec = $DurationSec; targetDeck = -1; reason = "AI timed crossfade" } } }
    "voiceover"   { @{ action = "trigger_voiceover"; params = @{ slot = 7; text = $VoiceoverText; duckMusic = $true } } }
    "start_radio" { @{ action = "start_radio" } }
    "stop_radio"  { @{ action = "stop_radio" } }
}

$json = $payload | ConvertTo-Json -Depth 4
[System.IO.File]::WriteAllText($cmdFile, $json, [System.Text.Encoding]::UTF8)
Write-Host "Comando '$Action' inyectado en $cmdFile" -ForegroundColor Green
