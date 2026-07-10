# ============================================================================
#  setup_local_ai.ps1 - one-click provisioning for HistoricalMapApp's local AI
#  (M125, reworked in M126: fully automatic + self-contained in this folder)
#
#  The whole local AI lives INSIDE the project:
#      tools/AI models/OllamaSetup.exe   - installer (auto-downloaded if absent)
#      tools/AI models/Ollama/           - the Ollama runtime (installed here)
#      tools/AI models/models/           - every model file (OLLAMA_MODELS)
#  Nothing under "AI models/" is committed to git (see .gitignore); deleting
#  the folder (or running uninstall_local_ai.ps1) removes everything.
#
#  Steps, in order - idempotent, re-run any time to repair:
#    1. Already answering on the endpoint?            -> skip to the model
#    2. Runtime present (here / PATH / default dir)?  -> start it
#    3. Missing? Download OllamaSetup.exe if needed, then silent-install
#       INTO tools/AI models/Ollama (no clicks, no system-wide footprint).
#    4. Pull the model (default qwen2.5:3b) into tools/AI models/models.
#    5. Write assets/ai_config.json: use_local=true + this model, so the
#       app DEFAULTS to the local AI on next start.
#
#  Usage:
#    powershell -ExecutionPolicy Bypass -File tools\setup_local_ai.ps1
#    powershell -ExecutionPolicy Bypass -File tools\setup_local_ai.ps1 -Model qwen2.5:7b
# ============================================================================
param(
    [string]$Model    = "qwen2.5:3b",
    [string]$Endpoint = "http://127.0.0.1:11434"
)

$ErrorActionPreference = "Continue"

$AiRoot     = Join-Path $PSScriptRoot "AI models"
$InstallDir = Join-Path $AiRoot "Ollama"
$ModelsDir  = Join-Path $AiRoot "models"
$Installer  = Join-Path $AiRoot "OllamaSetup.exe"
$AppDir     = Split-Path $PSScriptRoot -Parent
$ConfigPath = Join-Path $AppDir "assets\ai_config.json"
$DownloadUrl = "https://ollama.com/download/OllamaSetup.exe"

New-Item -ItemType Directory -Force -Path $AiRoot, $ModelsDir | Out-Null

# All models live in the project folder - for this session AND future ones.
$env:OLLAMA_MODELS = $ModelsDir
[Environment]::SetEnvironmentVariable("OLLAMA_MODELS", $ModelsDir, "User")

function Test-Ollama {
    try {
        Invoke-RestMethod -Uri "$Endpoint/api/tags" -TimeoutSec 3 | Out-Null
        return $true
    } catch { return $false }
}

function Find-OllamaExe {
    $here = Join-Path $InstallDir "ollama.exe"
    if (Test-Path $here) { return $here }                       # project-local first
    $cmd = Get-Command ollama -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $default = Join-Path $env:LOCALAPPDATA "Programs\Ollama\ollama.exe"
    if (Test-Path $default) { return $default }
    return $null
}

Write-Host "=== HistoricalMapApp local AI setup ===" -ForegroundColor Cyan
Write-Host "Endpoint: $Endpoint    Model: $Model"
Write-Host "Runtime : $InstallDir"
Write-Host "Models  : $ModelsDir"
Write-Host ""

# ---- 1. already running? ----------------------------------------------------
if (Test-Ollama) {
    Write-Host "[OK] Ollama is already running." -ForegroundColor Green
}
else {
    # ---- 2./3. runtime present? if not, download + install locally ---------
    $exe = Find-OllamaExe
    if (-not $exe) {
        if (-not (Test-Path $Installer)) {
            Write-Host "[..] Downloading Ollama installer (~1.4 GB)..."
            try {
                Invoke-WebRequest -Uri $DownloadUrl -OutFile $Installer -UseBasicParsing
            } catch {
                Write-Host "[XX] Download failed: $($_.Exception.Message)" -ForegroundColor Red
                Write-Host "     Get it from https://ollama.com/download and place it at:"
                Write-Host "     $Installer"
                exit 1
            }
        }
        Write-Host "[..] Installing silently into the project folder..."
        Start-Process -FilePath $Installer `
            -ArgumentList "/VERYSILENT","/SUPPRESSMSGBOXES","/NORESTART","/DIR=`"$InstallDir`"" -Wait

        $exe = Find-OllamaExe
        if (-not $exe) {
            Write-Host "[XX] Install finished but ollama.exe was not found." -ForegroundColor Red
            exit 1
        }
        Write-Host "[OK] Ollama installed: $exe" -ForegroundColor Green
    }

    # ---- start the service (inherits OLLAMA_MODELS) and wait ----------------
    if (-not (Test-Ollama)) {
        Write-Host "[..] Starting the Ollama service..."
        Start-Process -FilePath $exe -ArgumentList "serve" -WindowStyle Hidden
        $tries = 0
        while (-not (Test-Ollama) -and $tries -lt 30) {
            Start-Sleep -Seconds 1
            $tries++
        }
    }
    if (-not (Test-Ollama)) {
        Write-Host "[XX] Could not reach $Endpoint - start Ollama manually and re-run." -ForegroundColor Red
        exit 1
    }
    Write-Host "[OK] Ollama is running." -ForegroundColor Green
}

# ---- 4. model present? -------------------------------------------------------
$exe  = Find-OllamaExe
$tags = Invoke-RestMethod -Uri "$Endpoint/api/tags"
$have = @($tags.models | Where-Object { $_.name -like "$Model*" })
if ($have.Count -gt 0) {
    Write-Host "[OK] Model '$Model' is already installed." -ForegroundColor Green
}
else {
    Write-Host "[..] Pulling '$Model' (a few GB - this can take a while, resume-safe)..."
    & $exe pull $Model
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[XX] Pull failed - check your network and re-run." -ForegroundColor Red
        exit 1
    }
    Write-Host "[OK] Model '$Model' pulled." -ForegroundColor Green
}

# ---- 5. make the local model the app's DEFAULT -------------------------------
# Merge into assets/ai_config.json without touching other fields (API keys,
# Google credentials...). The app reads this file at startup.
try {
    $cfg = New-Object psobject
    if (Test-Path $ConfigPath) {
        try { $cfg = Get-Content $ConfigPath -Raw | ConvertFrom-Json } catch {}
        if ($null -eq $cfg) { $cfg = New-Object psobject }
    }
    foreach ($pair in @(
        @{ k = "use_local";      v = $true },
        @{ k = "local_endpoint"; v = $Endpoint },
        @{ k = "local_model";    v = $Model }))
    {
        if ($cfg.PSObject.Properties[$pair.k]) { $cfg.($pair.k) = $pair.v }
        else { $cfg | Add-Member -NotePropertyName $pair.k -NotePropertyValue $pair.v }
    }
    New-Item -ItemType Directory -Force -Path (Split-Path $ConfigPath) | Out-Null
    $cfg | ConvertTo-Json | Set-Content -Path $ConfigPath -Encoding ASCII
    Write-Host "[OK] App config updated: local AI is now the default provider." -ForegroundColor Green
} catch {
    Write-Host "[!] Could not update $ConfigPath - set it in the app's Settings instead."
}

# ---- done ---------------------------------------------------------------------
Write-Host ""
Write-Host "[DONE] Local AI ready at $Endpoint with model '$Model'." -ForegroundColor Cyan
Write-Host "Start (or restart) the app - it will use the local model by default."
Write-Host "More models: see 'tools\AI models\README.md' (pull any model, then"
Write-Host "pick it in Settings -> AI -> Refresh model list)."
