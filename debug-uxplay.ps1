param(
    [string]$BaseDir = ""
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

if ($BaseDir) {
    $base = (Resolve-Path -LiteralPath $BaseDir).Path
} else {
    $base = Split-Path -Parent $PSScriptRoot
}

$uxplayExe = Join-Path $base "_internal\bin\uxplay.exe"
if (-not (Test-Path -LiteralPath $uxplayExe)) {
    [Console]::Error.WriteLine("[ERROR] uxplay.exe not found in _internal\bin\.")
    exit 1
}

$running = Get-Process -Name "uxplay-windows", "uxplay" -ErrorAction SilentlyContinue
if ($running) {
    [Console]::WriteLine("[INFO] Stopping running UxPlay processes...")
    $running | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 300
}

$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$salt = [System.Guid]::NewGuid().ToString("N").Substring(0, 6)
$logName = "uxplay-debug-$stamp-$salt.log"
$logPath = Join-Path $base $logName

$svc = Get-Service -Name "Bonjour Service" -ErrorAction SilentlyContinue
$svcLine = if ($svc) {
    "[INFO] Bonjour Service: $($svc.Status) ($($svc.StartType))"
} else {
    "[WARN] Bonjour Service is not installed."
}

$extraArgs = @()
$argFile = Join-Path $env:APPDATA "uxplay-windows\arguments.txt"
if (Test-Path -LiteralPath $argFile) {
    $rawArgs = (Get-Content -LiteralPath $argFile -Raw -Encoding UTF8)
    if ($rawArgs) {
        $rawArgs = $rawArgs.Trim()
        if ($rawArgs) {
            $matches = [regex]::Matches($rawArgs, '"([^"]*)"|''([^'']*)''|(\S+)')
            foreach ($m in $matches) {
                if ($m.Groups[1].Success) {
                    $extraArgs += $m.Groups[1].Value
                } elseif ($m.Groups[2].Success) {
                    $extraArgs += $m.Groups[2].Value
                } elseif ($m.Groups[3].Success) {
                    $extraArgs += $m.Groups[3].Value
                }
            }
        }
    }
}

$env:GST_DEBUG = "d3d12window*:4,d3d12videosink:4,d3d11window*:4,d3d11videosink:4,autovideosink:4"
$env:GST_DEBUG_NO_COLOR = "1"

$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
$sw = New-Object System.IO.StreamWriter($logPath, $false, $utf8NoBom)
$sw.AutoFlush = $true

$writeBoth = {
    param([string]$text)
    [Console]::WriteLine($text)
    $sw.WriteLine($text)
}

$exitCode = 0
$prevEap = $ErrorActionPreference

try {
    & $writeBoth "=== UxPlay Debug Log ($logName) ==="
    & $writeBoth "[INFO] Privacy-filtered debug mode active (device/IP/MAC/hostname/username stripped)."
    if ($svc -and $svc.Status -ne "Running") {
        try {
            Start-Service -Name "Bonjour Service" -ErrorAction Stop
            $svc.WaitForStatus([System.ServiceProcess.ServiceControllerStatus]::Running, [TimeSpan]::FromSeconds(8))
            $svc.Refresh()
            $svcLine = "[INFO] Bonjour Service: $($svc.Status) ($($svc.StartType))"
            & $writeBoth "[INFO] Auto-started 'Bonjour Service'."
        } catch {
            & $writeBoth "[WARN] Could not auto-start 'Bonjour Service'. Re-run install-bonjour.ps1 -ManualStart as Administrator once to enable non-admin start, or start it manually."
        }
    }
    & $writeBoth $svcLine
    if ($svc -and $svc.Status -ne "Running") {
        & $writeBoth "[WARN] Bonjour Service is not running. Start it in elevated PowerShell if device discovery fails."
    }
    & $writeBoth "[INFO] Log file (same folder as uxplay-windows.exe): $logName"
    & $writeBoth "[INFO] Press Ctrl+C to stop."
    & $writeBoth ""

    $ErrorActionPreference = "Continue"
    & $uxplayExe @extraArgs -d 1 2>&1 | ForEach-Object {
        if ($_ -is [System.Management.Automation.ErrorRecord]) {
            $line = if ($_.Exception -and $_.Exception.Message) { $_.Exception.Message } else { $_.ToString() }
        } else {
            $line = [string]$_
        }
        $line = [regex]::Replace($line, '(?i)(Users[\\/])[^\\/\s"'']+', '$1<USER>')
        [Console]::WriteLine($line)
        $sw.WriteLine($line)
    }
    $exitCode = if ($null -ne $LASTEXITCODE) { $LASTEXITCODE } else { 0 }
} catch {
    $errMsg = [regex]::Replace($_.Exception.Message, '(?i)(Users[\\/])[^\\/\s"'']+', '$1<USER>')
    & $writeBoth "[ERROR] $errMsg"
    $exitCode = 1
} finally {
    $ErrorActionPreference = $prevEap
    $sw.Flush()
    $sw.Dispose()
    [Console]::WriteLine("")
    [Console]::WriteLine("[INFO] Debug log saved: $logName")
}

exit $exitCode
