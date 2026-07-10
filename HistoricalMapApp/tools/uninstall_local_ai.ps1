# ============================================================================
#  uninstall_local_ai.ps1 - remove the local AI completely (M126)
#
#  Mirror of setup_local_ai.ps1: stops the service, runs the Ollama
#  uninstaller, deletes the runtime and every model under tools/AI models/,
#  clears the OLLAMA_MODELS environment variable, and flips the app config
#  back to use_local=false. The bundled OllamaSetup.exe and README.md are
#  kept so you can reinstall with one click later - delete them by hand (or
#  delete the whole "AI models" folder) if you want zero trace.
#
#  Usage:
#    powershell -ExecutionPolicy Bypass -File tools\uninstall_local_ai.ps1
# ============================================================================
$ErrorActionPreference = "Continue"

$AiRoot     = Join-Path $PSScriptRoot "AI models"
$InstallDir = Join-Path $AiRoot "Ollama"
$ModelsDir  = Join-Path $AiRoot "models"
$AppDir     = Split-Path $PSScriptRoot -Parent
$ConfigPath = Join-Path $AppDir "assets\ai_config.json"

Write-Host "=== Removing HistoricalMapApp local AI ===" -ForegroundColor Cyan

# 1. Stop anything running.
Get-Process -Name "ollama*" -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 1
Write-Host "[OK] Ollama processes stopped."

# 2. Run the uninstaller - project-local install first, then a system-wide
#    install if one exists from an earlier setup.
foreach ($unins in @(
    (Join-Path $InstallDir "unins000.exe"),
    (Join-Path $env:LOCALAPPDATA "Programs\Ollama\unins000.exe")))
{
    if (Test-Path $unins) {
        Write-Host "[..] Uninstalling: $unins"
        Start-Process -FilePath $unins `
            -ArgumentList "/VERYSILENT","/SUPPRESSMSGBOXES","/NORESTART" -Wait
    }
}

# 3. Delete the runtime + every model (this is where the gigabytes live).
foreach ($d in @($ModelsDir, $InstallDir)) {
    if (Test-Path $d) {
        Write-Host "[..] Deleting $d"
        Remove-Item -Recurse -Force $d -ErrorAction SilentlyContinue
    }
}

# 4. Clear the models-location environment variable.
[Environment]::SetEnvironmentVariable("OLLAMA_MODELS", $null, "User")
Write-Host "[OK] OLLAMA_MODELS cleared."

# 5. Flip the app config back to non-local (other fields untouched).
if (Test-Path $ConfigPath) {
    try {
        $cfg = Get-Content $ConfigPath -Raw | ConvertFrom-Json
        if ($null -ne $cfg -and $cfg.PSObject.Properties["use_local"]) {
            $cfg.use_local = $false
            $cfg | ConvertTo-Json | Set-Content -Path $ConfigPath -Encoding ASCII
            Write-Host "[OK] App config: use_local = false."
        }
    } catch {}
}

Write-Host ""
Write-Host "[DONE] Local AI removed (runtime + models + config flag)." -ForegroundColor Cyan
Write-Host "Reinstall any time: tools\setup_local_ai.ps1 (or the button in Settings)."
