[CmdletBinding()]
param(
    [switch]$Uninstall,
    [switch]$ManualStart,
    [switch]$AllowPublicFirewall
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Error "Administrator privileges are required. Re-run PowerShell as Administrator."
    exit 1
}

$ServiceName = "Bonjour Service"
$ServiceRegPath = "HKLM:\SYSTEM\CurrentControlSet\Services\Bonjour Service"
$ExePath = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot "mDNSResponder.exe"))
$ExpectedImagePath = '"' + $ExePath + '"'

function Test-IsQuotedPath {
    param([string]$Value)
    if ([string]::IsNullOrWhiteSpace($Value)) {
        return $false
    }
    return ($Value.Trim() -match '^"[^"]+"(\s.*)?$')
}

function Remove-ExistingBonjourService {
    param([string]$ResponderExe)

    $svc = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
    if ($svc -and $svc.Status -ne [System.ServiceProcess.ServiceControllerStatus]::Stopped) {
        Write-Host "[INFO] Stopping existing '$ServiceName'..."
        Stop-Service -Name $ServiceName -Force -ErrorAction SilentlyContinue
        $svc.WaitForStatus([System.ServiceProcess.ServiceControllerStatus]::Stopped, [TimeSpan]::FromSeconds(10))
    }

    if (Test-Path -LiteralPath $ResponderExe) {
        & $ResponderExe -remove | Out-Null
        $global:LASTEXITCODE = 0
    }

    if (Test-Path -LiteralPath $ServiceRegPath) {
        & sc.exe delete $ServiceName | Out-Null
        $global:LASTEXITCODE = 0
    }

    for ($i = 0; $i -lt 20; $i++) {
        if (-not (Test-Path -LiteralPath $ServiceRegPath)) {
            return
        }
        Start-Sleep -Milliseconds 500
    }

    if (Test-Path -LiteralPath $ServiceRegPath) {
        $props = Get-ItemProperty -LiteralPath $ServiceRegPath -ErrorAction SilentlyContinue
        if ($props -and $props.PSObject.Properties.Name -contains "DeleteFlag") {
            throw "'$ServiceName' is marked for deletion (DeleteFlag set). Close services.msc/Event Viewer or reboot, then retry."
        }
        throw "Failed to remove existing '$ServiceName' at $ServiceRegPath."
    }
}

function Restart-BonjourServiceSafely {
    $svc = Get-Service -Name $ServiceName -ErrorAction Stop
    for ($i = 0; $i -lt 30; $i++) {
        $svc.Refresh()
        if ($svc.Status -ne [System.ServiceProcess.ServiceControllerStatus]::StartPending) {
            break
        }
        Start-Sleep -Milliseconds 500
    }

    $svc.Refresh()
    if ($svc.Status -eq [System.ServiceProcess.ServiceControllerStatus]::Running) {
        for ($attempt = 1; $attempt -le 3; $attempt++) {
            try {
                Stop-Service -Name $ServiceName -Force -ErrorAction Stop
                break
            } catch {
                if ($attempt -eq 3) {
                    throw
                }
                Start-Sleep -Seconds 1
            }
        }
        $svc.WaitForStatus([System.ServiceProcess.ServiceControllerStatus]::Stopped, [TimeSpan]::FromSeconds(15))
    }

    Start-Service -Name $ServiceName
    $svc.WaitForStatus([System.ServiceProcess.ServiceControllerStatus]::Running, [TimeSpan]::FromSeconds(15))
}

function Test-WritableAclWarning {
    param([string]$TargetPath)

    $riskPrincipals = @("Everyone", "BUILTIN\Users", "NT AUTHORITY\Authenticated Users")
    $writeRights = @(
        [System.Security.AccessControl.FileSystemRights]::Write,
        [System.Security.AccessControl.FileSystemRights]::WriteData,
        [System.Security.AccessControl.FileSystemRights]::CreateFiles,
        [System.Security.AccessControl.FileSystemRights]::Modify,
        [System.Security.AccessControl.FileSystemRights]::FullControl
    )

    $acl = Get-Acl -LiteralPath $TargetPath
    foreach ($rule in $acl.Access) {
        if ($rule.AccessControlType -ne [System.Security.AccessControl.AccessControlType]::Allow) {
            continue
        }
        $id = $rule.IdentityReference.Value
        if ($riskPrincipals -contains $id) {
            foreach ($right in $writeRights) {
                if (($rule.FileSystemRights -band $right) -eq $right) {
                    Write-Warning "[WARNING] ACL risk: '$TargetPath' grants $right to '$id'. Prefer an admin-owned folder (e.g. C:\Program Files\uxplay-windows or C:\uxplay-windows)."
                    break
                }
            }
        }
    }
}

if ($Uninstall) {
    if ((Test-Path -LiteralPath $ServiceRegPath) -or (Get-Service -Name $ServiceName -ErrorAction SilentlyContinue)) {
        Remove-ExistingBonjourService -ResponderExe $ExePath
        Write-Host "[OK] '$ServiceName' removed."
    } else {
        Write-Host "[INFO] '$ServiceName' is not installed."
    }

    try {
        $filters = @(Get-NetFirewallApplicationFilter -ErrorAction SilentlyContinue | Where-Object {
            -not [string]::IsNullOrWhiteSpace([string]$_.Program) -and
            ([System.Environment]::ExpandEnvironmentVariables([string]$_.Program) -ieq $ExePath)
        })
        foreach ($flt in $filters) {
            $flt | Get-NetFirewallRule -ErrorAction SilentlyContinue | Remove-NetFirewallRule -ErrorAction SilentlyContinue
        }
        if ($filters.Count -gt 0) {
            Write-Host "[OK] Removed firewall rules for $ExePath."
        }
    } catch {
        Write-Warning "[WARNING] Could not clean up firewall rules automatically: $($_.Exception.Message)"
    }
    exit 0
}

if (-not (Test-Path -LiteralPath $ExePath)) {
    throw "mDNSResponder.exe not found next to this script at: $ExePath"
}

# 1. Folder/binary ACL audit (warn-only)
Test-WritableAclWarning -TargetPath $PSScriptRoot
Test-WritableAclWarning -TargetPath $ExePath

# 2. Space-in-path warning
if ($ExePath -match '\s') {
    Write-Warning "[WARNING] Install path contains spaces ('$ExePath'). Upstream mDNSResponder.exe -install writes an unquoted ImagePath; this script will auto-quote and verify it."
}

# 3. Pre-install existing service registry audit & cleanup
if (Test-Path -LiteralPath $ServiceRegPath) {
    $oldProps = Get-ItemProperty -LiteralPath $ServiceRegPath -ErrorAction SilentlyContinue
    $oldImg = if ($oldProps -and ($oldProps.PSObject.Properties.Name -contains "ImagePath")) { [string]$oldProps.ImagePath } else { "" }

    if ($oldImg -and -not (Test-IsQuotedPath -Value $oldImg)) {
        Write-Warning "[WARNING] Existing '$ServiceName' has an unquoted ImagePath (Unquoted Service Path LPE risk): $oldImg"
    }
    if ($oldImg -and ($oldImg.Trim('"') -ine $ExePath)) {
        Write-Warning "[WARNING] Replacing legacy/external '$ServiceName' binary ($oldImg) with $ExePath"
    }

    Remove-ExistingBonjourService -ResponderExe $ExePath
    Write-Host "[FIXED] Removed previous '$ServiceName' registration before clean install."
}

# 4. Register service via mDNSResponder.exe -install
Write-Host "[INFO] Installing '$ServiceName' from $ExePath..."
& $ExePath -install
if ($LASTEXITCODE -ne 0) {
    throw "mDNSResponder.exe -install failed with exit code $LASTEXITCODE."
}
if (-not (Test-Path -LiteralPath $ServiceRegPath)) {
    throw "Service registry key not found after install: $ServiceRegPath"
}

# 5. Post-install ImagePath audit & auto-repair
$curImg = [string](Get-ItemProperty -LiteralPath $ServiceRegPath -Name "ImagePath" -ErrorAction Stop).ImagePath
if ($curImg -ne $ExpectedImagePath) {
    Write-Warning "[WARNING] Upstream mDNSResponder.exe -install wrote unquoted/unexpected ImagePath: $curImg"
    Set-ItemProperty -LiteralPath $ServiceRegPath -Name "ImagePath" -Value $ExpectedImagePath -Type ExpandString
    $verifiedImg = [string](Get-ItemProperty -LiteralPath $ServiceRegPath -Name "ImagePath" -ErrorAction Stop).ImagePath
    if ($verifiedImg -ne $ExpectedImagePath) {
        throw "Failed to repair ImagePath. Expected '$ExpectedImagePath', got '$verifiedImg'."
    }
    Restart-BonjourServiceSafely
    Write-Host "[FIXED] Quoted service ImagePath and restarted '$ServiceName': $verifiedImg"
} else {
    Write-Host "[OK] Service ImagePath is properly quoted: $curImg"
}

# 6. Startup type
if ($ManualStart) {
    Set-Service -Name $ServiceName -StartupType Manual
    Write-Host "[OK] Set '$ServiceName' StartupType to Manual."
} else {
    Write-Host "[INFO] '$ServiceName' StartupType is Automatic (pass -ManualStart to set Manual)."
}

# 6b. Minimal non-admin Start/Stop permission (RP/WP only; no DC/SD/WD/WO)
$nonAdminStartStatus = "Skipped"
function Grant-BonjourNonAdminStartPermission {
    $targetSids = [System.Collections.Generic.List[string]]::new()
    $currentSid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    if ($currentSid) {
        [void]$targetSids.Add($currentSid)
    }

    try {
        $cs = Get-CimInstance -ClassName Win32_ComputerSystem -ErrorAction SilentlyContinue
        $interactiveUser = if ($cs -and $cs.UserName) { [string]$cs.UserName } else { "" }
        if ($interactiveUser) {
            $intSid = ([System.Security.Principal.NTAccount]$interactiveUser).Translate([System.Security.Principal.SecurityIdentifier]).Value
            if ($intSid -and $intSid.StartsWith("S-1-5-21-") -and -not $targetSids.Contains($intSid)) {
                [void]$targetSids.Add($intSid)
            }
        }
    } catch {
        # Best-effort only; current user SID is always granted.
    }

    if ($targetSids.Count -eq 0) {
        Write-Warning "[WARNING] Could not determine user SID for non-admin Bonjour start permission."
        return $false
    }

    $sdLines = @(& sc.exe sdshow $ServiceName 2>&1)
    if ($LASTEXITCODE -ne 0) {
        Write-Warning "[WARNING] sc.exe sdshow failed for '$ServiceName': $($sdLines -join ' ')"
        return $false
    }

    $sddl = ($sdLines | ForEach-Object { ([string]$_).Trim() } | Where-Object { $_ -and $_.StartsWith("D:") } | Select-Object -First 1)
    if (-not $sddl) {
        Write-Warning "[WARNING] Unexpected SDDL output from sc.exe sdshow for '$ServiceName'."
        return $false
    }

    if ($sddl -notmatch '^(?<dacl>D:.*?)(?<sacl>S:[A-Z]*\(.*)?$') {
        Write-Warning "[WARNING] Could not parse SDDL for '$ServiceName': $sddl"
        return $false
    }

    $dacl = $Matches["dacl"]
    $sacl = if ($Matches["sacl"]) { $Matches["sacl"] } else { "" }

    foreach ($sid in $targetSids) {
        $dacl = [regex]::Replace($dacl, '\([^()]*;' + [regex]::Escape($sid) + '\)', '')
        $dacl += "(A;;CCLCSWRPWPLOCRRC;;;$sid)"
    }

    $newSddl = $dacl + $sacl
    $sdOut = @(& sc.exe sdset $ServiceName $newSddl 2>&1)
    if ($LASTEXITCODE -ne 0) {
        Write-Warning "[WARNING] sc.exe sdset failed for '$ServiceName': $($sdOut -join ' ')"
        return $false
    }

    Write-Host "[OK] Granted non-admin Start/Stop (RP/WP) permission on '$ServiceName' to current user."
    return $true
}

if (Grant-BonjourNonAdminStartPermission) {
    $nonAdminStartStatus = "Enabled (current user RP/WP only)"
} else {
    $nonAdminStartStatus = "Not granted (see warning above)"
}

# 7. HKCU Run (uxplay-windows) audit & auto-repair
$runKeyPath = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
if (Test-Path -LiteralPath $runKeyPath) {
    $runProps = Get-ItemProperty -LiteralPath $runKeyPath -ErrorAction SilentlyContinue
    if ($runProps -and ($runProps.PSObject.Properties.Name -contains "uxplay-windows")) {
        $runVal = [string]$runProps."uxplay-windows"
        if (-not (Test-IsQuotedPath -Value $runVal)) {
            Write-Warning "[WARNING] HKCU Run 'uxplay-windows' is unquoted: $runVal"
            $fixedRunVal = '"' + $runVal.Trim() + '"'
            Set-ItemProperty -LiteralPath $runKeyPath -Name "uxplay-windows" -Value $fixedRunVal -Type String
            $verifiedRun = [string](Get-ItemProperty -LiteralPath $runKeyPath -Name "uxplay-windows" -ErrorAction Stop)."uxplay-windows"
            if ($verifiedRun -ne $fixedRunVal) {
                throw "Failed to repair HKCU Run 'uxplay-windows'."
            }
            Write-Host "[FIXED] Quoted HKCU Run 'uxplay-windows': $verifiedRun"
        } else {
            Write-Host "[OK] HKCU Run 'uxplay-windows' is properly quoted."
        }
    }
}

# 8. Windows Firewall audit & auto-tightening (Private profile only by default)
if (-not $AllowPublicFirewall) {
    try {
        Start-Sleep -Seconds 1
        $fwFilters = @(Get-NetFirewallApplicationFilter -ErrorAction SilentlyContinue | Where-Object {
            -not [string]::IsNullOrWhiteSpace([string]$_.Program) -and
            ([System.Environment]::ExpandEnvironmentVariables([string]$_.Program) -ieq $ExePath)
        })
        foreach ($flt in $fwFilters) {
            $rules = @($flt | Get-NetFirewallRule -ErrorAction SilentlyContinue | Where-Object { $_.Direction -eq "Inbound" -and $_.Action -eq "Allow" })
            foreach ($rule in $rules) {
                $prof = [string]$rule.Profile
                if ($prof -match "Public|Any") {
                    Write-Warning "[WARNING] Firewall rule '$($rule.DisplayName)' ($($rule.Name)) allows '$prof' profile."
                    Set-NetFirewallRule -Name $rule.Name -Profile Private
                    Write-Host "[FIXED] Restricted firewall rule '$($rule.DisplayName)' to Private profile only."
                } else {
                    Write-Host "[OK] Firewall rule '$($rule.DisplayName)' profile is '$prof'."
                }
            }
        }
    } catch {
        Write-Warning "[WARNING] Could not audit/tighten firewall rules automatically: $($_.Exception.Message)"
    }
} else {
    Write-Host "[INFO] -AllowPublicFirewall specified; skipping firewall profile restriction."
}

# 9. Final verification summary
$finalSvc = Get-Service -Name $ServiceName -ErrorAction Stop
$finalImg = [string](Get-ItemProperty -LiteralPath $ServiceRegPath -Name "ImagePath" -ErrorAction Stop).ImagePath
$scLine = (& sc.exe qc $ServiceName | Select-String -Pattern "BINARY_PATH_NAME").ToString().Trim()

Write-Host ""
Write-Host "=== Final Bonjour Service Status ==="
Write-Host "Status          : $($finalSvc.Status)"
Write-Host "StartType       : $($finalSvc.StartType)"
Write-Host "NonAdminStart   : $nonAdminStartStatus"
Write-Host "Registry        : $finalImg"
Write-Host "SCM             : $scLine"
