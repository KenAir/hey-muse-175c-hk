param(
    [int]$Port = 5050,
    [string]$Voice = "zh-HK-HiuMaanNeural",
    [string]$Pitch = "+0Hz"
)

$ErrorActionPreference = "Stop"
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path

python -c "import edge_tts, aiohttp" 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "Installing edge-tts..." -ForegroundColor Cyan
    python -m pip install -r (Join-Path $ScriptDir "requirements.txt")
}

Write-Host "Starting Edge TTS Relay on port $Port (voice: $Voice, pitch: $Pitch)..." -ForegroundColor Green
Write-Host "If Windows Defender Firewall prompts, click 'Allow' on Private networks so Hey Muse on Wi-Fi can reach this PC." -ForegroundColor Yellow
python (Join-Path $ScriptDir "server.py") --host 0.0.0.0 --port $Port --voice $Voice --pitch $Pitch
