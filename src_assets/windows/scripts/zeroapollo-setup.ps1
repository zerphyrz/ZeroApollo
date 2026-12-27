<#
.SYNOPSIS
  Everything ZeroApollo needs from Windows, in one place.

  Install  Used by the installer: drivers, service, firewall and Windows settings.
  Repair   Used by the "Fix" button: same as Install, but leaves the running service alone.
  Status   Only looks, changes nothing.
  Undo     Used by the uninstaller: restores every setting that was changed.

.NOTES
  Status and Repair print a single JSON object. Previous values are kept in config\windows-setup.json.
#>
param(
    [Parameter(Mandatory)]
    [ValidateSet('Install', 'Repair', 'Status', 'Undo')]
    [string]$Action,

    # Undo only: also remove the controller and virtual display drivers
    [switch]$RemoveDrivers
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$Root = Split-Path -Parent $PSScriptRoot
$HostExe = Join-Path $Root 'zeroapollo-host.exe'
$ServiceExe = Join-Path $Root 'tools\zeroapollo-service.exe'
$ConfigDir = Join-Path $Root 'config'
$StateFile = Join-Path $ConfigDir 'windows-setup.json'
$ServiceName = 'ZeroApolloService'
$RuleGroup = 'ZeroApollo'

# Only devices on the same network may connect. This is every private address range plus whatever
# Windows considers the local subnet, which covers any phone hotspot.
$LocalAddresses = 'LocalSubnet,10.0.0.0/8,172.16.0.0/12,192.168.0.0/16,169.254.0.0/16,fc00::/7,fe80::/10'

$WcmPolicy = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\WcmSvc\GroupPolicy'
$WifiPowerGroup = '19cbb8fa-5279-450e-9fac-8a3d5fedd0c1'
$WifiPowerSetting = '12bbebe6-58d6-4636-95bb-3217ef867c1a'

$DisplayHardwareId = 'root\sudomaker\sudovda'
$DisplayClass = '4D36E968-E325-11CE-BFC1-08002BE10318'

$Problems = New-Object System.Collections.Generic.List[string]

function Log([string]$Text) {
    if ($Action -in 'Install', 'Undo') { Write-Output $Text }
}

# Run one step. A failing step must not keep the others from running.
function Step([string]$Name, [scriptblock]$Body) {
    Log "$Name..."
    try {
        & $Body
    } catch {
        $Problems.Add("${Name}: $($_.Exception.Message)")
        Log "  failed: $($_.Exception.Message)"
    }
}

# Run a program and return its exit code. Its output is discarded.
function Run([string]$File, [string[]]$Arguments, [int]$TimeoutSeconds = 180) {
    $process = Start-Process -FilePath $File -ArgumentList $Arguments -PassThru -WindowStyle Hidden
    $null = $process.Handle  # Without this, ExitCode is empty
    if (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
        $process.Kill()
        throw "$(Split-Path -Leaf $File) did not finish in $TimeoutSeconds seconds"
    }
    return $process.ExitCode
}

# ---- Previous values, for Undo ----------------------------------------------------------------

function Read-State {
    $state = @{}
    if (Test-Path -LiteralPath $StateFile) {
        $saved = Get-Content -LiteralPath $StateFile -Raw | ConvertFrom-Json
        foreach ($property in $saved.PSObject.Properties) { $state[$property.Name] = $property.Value }
    }
    return $state
}

# Remember the value from before our first change only
function Save-Previous([string]$Key, $Value) {
    $state = Read-State
    if (-not $state.ContainsKey($Key)) {
        $state[$Key] = $Value
        $state | ConvertTo-Json | Set-Content -LiteralPath $StateFile -Encoding UTF8
    }
}

# ---- Firewall ---------------------------------------------------------------------------------

function Get-FirewallState {
    $policy = New-Object -ComObject HNetCfg.FwPolicy2
    $ours = 0
    $blocking = @()
    foreach ($rule in $policy.Rules) {
        if ($rule.Direction -ne 1) { continue }
        if ($rule.Grouping -eq $RuleGroup) {
            if ($rule.Enabled -and $rule.Action -eq 1 -and (-not $rule.ApplicationName -or $rule.ApplicationName -eq $HostExe)) { $ours++ }
        } elseif ($rule.Enabled -and $rule.Action -eq 0 -and $rule.ApplicationName -eq $HostExe) {
            $blocking += $rule.Name
        }
    }

    # "Block all incoming connections, including those in the list of allowed apps"
    $lockedDown = $false
    foreach ($profile in 1, 2, 4) {
        if (($policy.CurrentProfileTypes -band $profile) -and $policy.BlockAllInboundTraffic($profile)) { $lockedDown = $true }
    }
    return @{ Policy = $policy; Ours = $ours; Blocking = $blocking; LockedDown = $lockedDown }
}

function Remove-FirewallRules {
    # Rules are removed by name, so give the ones that block us a unique name first
    $policy = New-Object -ComObject HNetCfg.FwPolicy2
    $names = @()
    foreach ($rule in @($policy.Rules)) {
        $isOurs = $rule.Grouping -eq $RuleGroup
        # Windows creates these when somebody dismisses its "allow access?" prompt, and they win over allow rules
        $blocksUs = $rule.Direction -eq 1 -and $rule.Action -eq 0 -and $rule.ApplicationName -eq $HostExe
        if ($isOurs -or $blocksUs) {
            $rule.Name = "ZeroApollo-remove-$([guid]::NewGuid())"
            $names += $rule.Name
        }
    }
    foreach ($name in $names) { $policy.Rules.Remove($name) }
}

function Add-FirewallRule([string]$Name, [int]$Protocol, [string]$Program, [string]$Port, [string]$From) {
    $rule = New-Object -ComObject HNetCfg.FWRule
    $rule.Name = $Name
    $rule.Description = 'Lets devices on the same Wi-Fi or hotspot reach ZeroApollo.'
    $rule.Protocol = $Protocol
    if ($Program) { $rule.ApplicationName = $Program }
    if ($Port) { $rule.LocalPorts = $Port }
    $rule.RemoteAddresses = $From
    $rule.Direction = 1
    $rule.Action = 1
    $rule.Profiles = 0x7FFFFFFF  # Including Public, which is what Windows picks for a new hotspot
    $rule.Grouping = $RuleGroup
    $rule.Enabled = $true
    (New-Object -ComObject HNetCfg.FwPolicy2).Rules.Add($rule)
}

function Set-Firewall {
    Remove-FirewallRules
    Add-FirewallRule 'ZeroApollo (TCP)' 6 $HostExe '' $LocalAddresses
    Add-FirewallRule 'ZeroApollo (UDP)' 17 $HostExe '' $LocalAddresses
    Add-FirewallRule 'ZeroApollo discovery (mDNS)' 17 '' '5353' 'LocalSubnet'
}

# ---- Drivers ----------------------------------------------------------------------------------

function Test-ControllerDriver {
    $driver = Get-CimInstance Win32_SystemDriver -Filter "Name='ViGEmBus'"
    return [bool]($driver -and $driver.State -eq 'Running')
}

function Install-ControllerDriver {
    if (Test-ControllerDriver) { return }
    $code = Run (Join-Path $Root 'drivers\vigembus\ViGEmBus.exe') @('/exenoui', '/exenoupdates', '/qn', '/norestart') 300
    if ($code -in 3010, 1641) { $script:NeedsRestart = $true; return }
    if ($code -ne 0) { throw "the controller driver installer returned $code" }
    for ($i = 0; $i -lt 20 -and -not (Test-ControllerDriver); $i++) { Start-Sleep -Milliseconds 500 }
    if (-not (Test-ControllerDriver)) { $script:NeedsRestart = $true }
}

function Get-DisplayDevice {
    return Get-CimInstance Win32_PnPEntity -Filter "PNPClass='Display'" | Where-Object { $_.HardwareID -contains $DisplayHardwareId } | Select-Object -First 1
}

function Test-DisplayDriver {
    $device = Get-DisplayDevice
    return [bool]($device -and $device.ConfigManagerErrorCode -eq 0)
}

function Remove-DisplayDriver {
    $null = Run (Join-Path $Root 'drivers\sudovda\nefconc.exe') @('--remove-device-node', '--hardware-id', $DisplayHardwareId, '--class-guid', $DisplayClass)
}

function Install-DisplayDriver {
    if (Test-DisplayDriver) { return }
    $folder = Join-Path $Root 'drivers\sudovda'
    $nefcon = Join-Path $folder 'nefconc.exe'
    foreach ($store in 'Root', 'TrustedPublisher') {
        $code = Run "$env:SystemRoot\System32\certutil.exe" @('-f', '-addstore', $store, "`"$folder\sudovda.cer`"")
        if ($code -ne 0) { throw "the driver certificate could not be added ($code)" }
    }
    if (Get-DisplayDevice) { Remove-DisplayDriver }
    $null = Run $nefcon @('--create-device-node', '--class-name', 'Display', '--class-guid', $DisplayClass, '--hardware-id', $DisplayHardwareId)
    $null = Run $nefcon @('--install-driver', '--inf-path', "`"$folder\SudoVDA.inf`"")
    for ($i = 0; $i -lt 20 -and -not (Test-DisplayDriver); $i++) { Start-Sleep -Milliseconds 500 }
    if (-not (Test-DisplayDriver)) { throw 'Windows did not start the virtual display driver' }
}

# ---- Wi-Fi and power --------------------------------------------------------------------------

function Get-WcmValue {
    return (Get-ItemProperty -Path $WcmPolicy -Name fMinimizeConnections -ErrorAction SilentlyContinue).fMinimizeConnections
}

# Windows drops a Wi-Fi without internet (a phone's hotspot) when it has a "better" connection.
# 0 means: keep every connection the user made.
function Set-KeepHotspot {
    $previous = Get-WcmValue
    if ($previous -eq 0) { return }
    Save-Previous 'fMinimizeConnections' $previous
    if (-not (Test-Path $WcmPolicy)) { $null = New-Item -Path $WcmPolicy -Force }
    $null = New-ItemProperty -Path $WcmPolicy -Name fMinimizeConnections -Value 0 -PropertyType DWord -Force
}

# Returns nothing on PCs without this setting. The last two numbers are the AC and battery values.
function Get-WifiPowerSaving {
    $numbers = [regex]::Matches((& powercfg.exe /qh SCHEME_CURRENT $WifiPowerGroup $WifiPowerSetting 2>$null | Out-String), '0x([0-9a-fA-F]{8})')
    if ($numbers.Count -ge 2) { return [Convert]::ToInt32($numbers[$numbers.Count - 2].Groups[1].Value, 16) }
}

function Set-WifiPowerSaving([int]$Value) {
    $null = & powercfg.exe /setacvalueindex SCHEME_CURRENT $WifiPowerGroup $WifiPowerSetting $Value 2>$null
    $null = & powercfg.exe /setactive SCHEME_CURRENT 2>$null
}

function Set-FastWifi {
    $previous = Get-WifiPowerSaving
    if ($null -ne $previous -and $previous -ne 0) {
        Save-Previous 'wifiPowerSaving' $previous
        Set-WifiPowerSaving 0
    }
}

# ---- Services ---------------------------------------------------------------------------------

# Apollo and Sunshine use the same ports, so only one of them can run
function Get-ConflictingServices {
    return @(Get-CimInstance Win32_Service -Filter "Name='ApolloService' OR Name='SunshineService' OR Name='sunshinesvc'" | Where-Object { $_.StartMode -ne 'Disabled' -or $_.State -ne 'Stopped' })
}

function Disable-ConflictingServices {
    foreach ($service in Get-ConflictingServices) {
        Log "  turning off $($service.DisplayName), it is turned back on if you uninstall ZeroApollo"
        if ($service.StartMode -ne 'Disabled') { Save-Previous "service:$($service.Name)" ($service.StartMode -replace '^Auto$', 'Automatic') }
        Set-Service -Name $service.Name -StartupType Disabled
        Stop-Service -Name $service.Name -Force
    }
}

function Install-HostService {
    $path = "`"$ServiceExe`""
    if (Get-Service -Name $ServiceName -ErrorAction SilentlyContinue) {
        Stop-Service -Name $ServiceName -Force
        $null = Get-CimInstance Win32_Service -Filter "Name='$ServiceName'" | Invoke-CimMethod -MethodName Change -Arguments @{ PathName = $path }
    } else {
        $null = New-Service -Name $ServiceName -BinaryPathName $path -DisplayName 'ZeroApollo' -StartupType Automatic -Description 'Streams this PC to your phone or tablet over the local network.'
    }
    # Same as the Windows default, except that the signed-in user (IU) may also start (RP) the service.
    # This saves an administrator prompt when opening ZeroApollo after quitting it.
    $null = & sc.exe sdset $ServiceName 'D:(A;;CCLCSWRPWPDTLOCRRC;;;SY)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;CCLCSWRPLOCRRC;;;IU)(A;;CCLCSWLOCRRC;;;SU)'
    $null = & sc.exe failure $ServiceName reset= 86400 actions= restart/5000/restart/5000/restart/30000
    Start-Service -Name $ServiceName
}

function Initialize-ConfigFolder {
    $credentials = Join-Path $ConfigDir 'credentials'
    $null = New-Item -ItemType Directory -Force -Path $credentials
    # Private keys: administrators only. SIDs, because the group names are translated.
    $null = & icacls.exe $credentials /inheritance:r /grant:r '*S-1-5-32-544:(OI)(CI)(F)' '*S-1-5-18:(OI)(CI)(F)' '*S-1-5-32-545:(R)'
}

# ---- Status -----------------------------------------------------------------------------------

function Get-Status {
    $firewall = Get-FirewallState
    $conflicts = @(Get-ConflictingServices)
    $wifi = Get-WifiPowerSaving
    $checks = @(
        @{ id = 'firewall'; ok = ($firewall.Ours -ge 3 -and $firewall.Blocking.Count -eq 0) }
        @{ id = 'lockdown'; ok = (-not $firewall.LockedDown) }
        @{ id = 'controller'; ok = (Test-ControllerDriver) }
        @{ id = 'display'; ok = (Test-DisplayDriver) }
        @{ id = 'hotspot'; ok = ((Get-WcmValue) -eq 0) }
        @{ id = 'wifi_power'; ok = ($null -eq $wifi -or $wifi -eq 0) }
        @{ id = 'conflicts'; ok = ($conflicts.Count -eq 0) }
    )
    return @{ checks = $checks; problems = @($Problems); restart = [bool]$script:NeedsRestart }
}

# ---- Actions ----------------------------------------------------------------------------------

$NeedsRestart = $false

switch ($Action) {
    'Status' {
        Get-Status | ConvertTo-Json -Depth 4 -Compress
    }

    'Repair' {
        Step 'Conflicting apps' { Disable-ConflictingServices }
        Step 'Controller driver' { Install-ControllerDriver }
        Step 'Virtual display driver' { Install-DisplayDriver }
        Step 'Firewall' { Set-Firewall }
        # Only here: the user asked for it by pressing the button, and it is their own setting
        Step 'Firewall lockdown' {
            if ((Get-FirewallState).LockedDown) { Set-NetFirewallProfile -All -AllowInboundRules True }
        }
        Step 'Hotspot' { Set-KeepHotspot }
        Step 'Wi-Fi speed' { Set-FastWifi }
        Get-Status | ConvertTo-Json -Depth 4 -Compress
    }

    'Install' {
        Step 'Preparing settings' { Initialize-ConfigFolder }
        Step 'Checking for other streaming apps' { Disable-ConflictingServices }
        Step 'Installing controller support' { Install-ControllerDriver }
        Step 'Installing the virtual display' { Install-DisplayDriver }
        Step 'Allowing your devices through the firewall' { Set-Firewall }
        Step 'Keeping hotspot connections alive' { Set-KeepHotspot }
        Step 'Turning off Wi-Fi power saving while plugged in' { Set-FastWifi }
        Step 'Starting ZeroApollo' { Install-HostService }
        if ($NeedsRestart) { Log 'Restart the PC to finish installing the drivers.' }
        if ($Problems.Count) { exit 1 }
        if ($NeedsRestart) { exit 3010 }
    }

    'Undo' {
        Step 'Stopping ZeroApollo' {
            if (Get-Service -Name $ServiceName -ErrorAction SilentlyContinue) {
                Stop-Service -Name $ServiceName -Force
                $null = & sc.exe delete $ServiceName
            }
        }
        Step 'Removing firewall rules' { Remove-FirewallRules }
        Step 'Restoring Windows settings' {
            $state = Read-State
            if ($state.ContainsKey('fMinimizeConnections')) {
                if ($null -eq $state['fMinimizeConnections']) {
                    Remove-ItemProperty -Path $WcmPolicy -Name fMinimizeConnections -ErrorAction SilentlyContinue
                } else {
                    Set-ItemProperty -Path $WcmPolicy -Name fMinimizeConnections -Value ([int]$state['fMinimizeConnections'])
                }
            }
            if ($state.ContainsKey('wifiPowerSaving')) { Set-WifiPowerSaving $state['wifiPowerSaving'] }
            foreach ($key in $state.Keys | Where-Object { $_ -like 'service:*' }) {
                $name = $key.Substring(8)
                if (Get-Service -Name $name -ErrorAction SilentlyContinue) { Set-Service -Name $name -StartupType $state[$key] }
            }
            Remove-Item -LiteralPath $StateFile -ErrorAction SilentlyContinue
        }
        if ($RemoveDrivers) {
            Step 'Removing the virtual display' { Remove-DisplayDriver }
            Step 'Removing controller support' {
                $uninstall = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*', 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*'
                Get-ItemProperty $uninstall -ErrorAction SilentlyContinue |
                    Where-Object { $_.DisplayName -like '*ViGEm Bus Driver*' -or $_.DisplayName -like '*Virtual Gamepad Emulation Bus*' } |
                    Where-Object { $_.PSChildName -match '^\{[0-9A-Fa-f-]+\}$' } |
                    ForEach-Object { $null = Run "$env:SystemRoot\System32\msiexec.exe" @('/x', $_.PSChildName, '/qn', '/norestart') 300 }
            }
        }
        if ($Problems.Count) { exit 1 }
    }
}
exit 0
