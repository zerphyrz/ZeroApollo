<#
  End-to-end test of the installer on a clean Windows machine. Changes the machine, so only for CI.

  Installs over a fake "Apollo" and a blocking firewall rule, then talks to ZeroApollo the way its window
  and a tablet do, and finally checks that uninstalling restores everything.
#>
param(
    [Parameter(Mandatory)] [string]$Installer,
    [Parameter(Mandatory)] [string]$Results,
    [Parameter(Mandatory)] [string]$TabletStream
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$null = New-Item -ItemType Directory -Force $Results
$Results = (Resolve-Path $Results).Path
$Root = "$env:ProgramFiles\ZeroApollo"
$Failures = 0
# Windows Server has no driver for Xbox controllers, and there is no virtual display driver for ARM
$hasXbox = Test-Path "$env:SystemRoot\INF\xusb22.inf"
$hasDisplay = $env:PROCESSOR_ARCHITECTURE -ne 'ARM64'
$null = Start-Transcript (Join-Path $Results 'test.log')

function Check([string]$Name, [scriptblock]$Test) {
    try { $ok = & $Test; $detail = '' } catch { $ok = $false; $detail = " ($($_.Exception.Message))" }
    if ($ok) { Write-Host "PASS  $Name" } else { Write-Host "FAIL  $Name$detail"; $script:Failures++ }
}

function Wait-Until([scriptblock]$Test, [int]$Seconds = 60) {
    for ($i = 0; $i -lt $Seconds; $i++) {
        try { if (& $Test) { return $true } } catch { }
        Start-Sleep -Seconds 1
    }
    return $false
}

function Request([string[]]$Arguments) {
    return (& curl.exe -sk --max-time 120 @Arguments) -join "`n"
}

function Post([string]$Path, $Body) {
    $file = Join-Path $env:TEMP 'body.json'
    [IO.File]::WriteAllText($file, ($Body | ConvertTo-Json -Compress))
    return Request @('-b', $Cookies, '-c', $Cookies, '-H', 'Content-Type: application/json', '--data-binary', "@$file", "https://localhost:47990$Path")
}

function Get-Wcm {
    return (Get-ItemProperty 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\WcmSvc\GroupPolicy' -ErrorAction SilentlyContinue).fMinimizeConnections
}

function Screenshot([string]$Name) {
    Add-Type -AssemblyName System.Windows.Forms, System.Drawing
    $area = [Windows.Forms.SystemInformation]::VirtualScreen
    $bitmap = New-Object Drawing.Bitmap $area.Width, $area.Height
    [Drawing.Graphics]::FromImage($bitmap).CopyFromScreen($area.Location, [Drawing.Point]::Empty, $area.Size)
    $bitmap.Save((Join-Path $Results $Name))
}

$Cookies = Join-Path $env:TEMP 'cookies.txt'
$wcmBefore = Get-Wcm

Write-Host '--- Before: another streaming app and a firewall rule that blocks us'
$null = New-Service -Name ApolloService -BinaryPathName "$env:SystemRoot\System32\svchost.exe -k none" -StartupType Automatic
$null = & netsh advfirewall firewall add rule name=zeroapollo-host dir=in action=block protocol=udp "program=$Root\zeroapollo-host.exe"

Write-Host '--- Install'
$setup = Start-Process $Installer '/S' -PassThru -Wait
Write-Host "Installer returned $($setup.ExitCode)"
Check 'installer succeeds' { $setup.ExitCode -in 0, 3010 }
Check 'installer does not need a restart' { $setup.ExitCode -eq 0 }
if ($setup.ExitCode -ne 0) {
    # Show what the installer would have shown
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$Root\scripts\zeroapollo-setup.ps1" -Action Install
}

$status = & powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$Root\scripts\zeroapollo-setup.ps1" -Action Status
Write-Host $status
$checks = @{}
($status | ConvertFrom-Json).checks | ForEach-Object { $checks[$_.id] = $_.ok }
foreach ($id in 'firewall', 'lockdown', 'controller', 'display', 'hotspot', 'wifi_power', 'conflicts') { Check "setup check: $id" { $checks[$id] } }

Check 'Apollo is turned off' { (Get-Service ApolloService).StartType -eq 'Disabled' }
Check 'service starts with Windows' { (Get-Service ZeroApolloService).StartType -eq 'Automatic' }
Check 'service runs' { (Get-Service ZeroApolloService).Status -eq 'Running' }
Check 'blocking firewall rule is gone' {
    $policy = New-Object -ComObject HNetCfg.FwPolicy2
    -not @($policy.Rules | Where-Object { $_.ApplicationName -eq "$Root\zeroapollo-host.exe" -and $_.Action -eq 0 })
}
Check 'private keys are closed to normal users' { -not ((& icacls "$Root\config\credentials") -match 'Users:.*\((F|M|W)\)') }

Write-Host '--- Host'
Check 'web UI comes up' { Wait-Until { (Request @('-o', 'NUL', '-w', '%{http_code}', 'https://localhost:47990/welcome')) -eq '200' } 90 }

$ip = (Get-NetIPConfiguration | Where-Object IPv4DefaultGateway | Select-Object -First 1).IPv4Address.IPAddress | Select-Object -First 1
Check "other devices can't claim the PC before setup" { (Request @('-o', 'NUL', '-w', '%{http_code}', "https://${ip}:47990/welcome")) -eq '403' }

$window = Start-Process "$Root\ZeroApollo.exe" -PassThru
Start-Sleep -Seconds 12
Screenshot 'window-welcome.png'
Check 'window stays open' { -not $window.HasExited }

Check 'create account' { (Post '/api/password' @{ newUsername = 'zero'; newPassword = 'test-only'; confirmNewPassword = 'test-only' }) -match '"status":true' }
$null = Post '/api/login' @{ username = 'zero'; password = 'test-only' }

$live = Request @('-b', $Cookies, 'https://localhost:47990/api/status')
Write-Host $live
$live = $live | ConvertFrom-Json
Check 'status lists the network' { $live.networks[0].ip -eq $ip }
Check 'host has a controller driver' { $live.controller }
if ($hasDisplay) { Check 'host has a virtual display' { $live.vdisplay } }

$controller = Post '/api/controller-test' @{}
Write-Host $controller
if ($hasXbox) { Check 'a game sees the virtual controller (XInput)' { ($controller | ConvertFrom-Json).status } }

$fix = Post '/api/setup' @{ action = 'Repair' }
Write-Host $fix
Check 'Fix button works' { $r = $fix | ConvertFrom-Json; $r.status -and -not $r.problems.Count -and -not @($r.checks | Where-Object { -not $_.ok }) }
Check 'setup needs a login' { (Request @('-H', 'Content-Type: application/json', '-d', '{"action":"Repair"}', 'https://localhost:47990/api/setup')) -match 'Unauthorized' }

$otp = Post '/api/otp' @{ passphrase = 'abcd1234'; deviceName = 'Tablet' }
Check 'pairing code uses the network address' { ($otp | ConvertFrom-Json).ip -eq $ip }
$testStart = Get-Date
$tablet = & python "$PSScriptRoot\tablet.py" $ip 47989 ($otp | ConvertFrom-Json).otp abcd1234 $TabletStream
Write-Host $tablet
$tablet = $tablet | ConvertFrom-Json
Check 'a tablet pairs with the code' { $tablet.code_accepted -and $tablet.paired }
Check 'the tablet may use controllers' { $tablet.permissions -band 0x100 }
Check 'the tablet sees the apps' { $tablet.apps -contains 'Desktop' }
$round = 0
foreach ($stream in $tablet.streams) {
    $round++
    Write-Host "Stream ${round}: $($stream | ConvertTo-Json -Compress)"
    Check "$round. the desktop streams to the tablet" { $stream.launched -and $stream.connected -and $stream.frames -gt 100 }
    Check "$round. the host doesn't end the stream" { -not $stream.terminated }
    if ($hasXbox) {
        Check "$round. a PlayStation controller on the tablet works in a game without Steam" { $stream.slot -ge 0 -and $stream.presses -gt 0 }
        Check "$round. no button press is lost" { $stream.presses -gt 0 -and $stream.missed_presses -eq 0 }
        Check "$round. buttons arrive within a frame (16 ms)" { $stream.delay_median_ms -ge 0 -and $stream.delay_median_ms -lt 16 }
        Check "$round. games can rumble the controller" { $stream.rumble }
    }
}
Check 'the host never restarted' { (Get-Process zeroapollo-host).StartTime -lt $testStart }
Get-WinEvent -FilterHashtable @{ LogName = 'Application'; ProviderName = 'Application Error', 'Windows Error Reporting'; StartTime = (Get-Date).AddMinutes(-15) } -ErrorAction SilentlyContinue |
    Where-Object Message -match 'zeroapollo' | Select-Object -Last 4 | ForEach-Object { Write-Host $_.Message }
Copy-Item "$Root\config\sunshine.log*" $Results
Copy-Item (Join-Path (Split-Path $TabletStream) 'tablet-stream.log') $Results
Check 'the tablet is listed' { (Request @('-b', $Cookies, 'https://localhost:47990/api/clients/list')) -match 'Tablet' }
$info = Request @("http://${ip}:47989/serverinfo?uniqueid=0123456789ABCDEF")
Write-Host $info
Check 'answers a tablet on the network address' { $info -match '<state>' }

Write-Host '--- Discovery'
Check 'announced over mDNS' { Wait-Until { (Get-Content "$Root\config\sunshine.log" -Raw) -match 'Registered ZeroApollo mDNS service' } 10 }
Check 'announced again after joining a network' {
    # A second address looks the same to Windows as joining a hotspot
    $before = ([regex]::Matches((Get-Content "$Root\config\sunshine.log" -Raw), 'Registered ZeroApollo mDNS service')).Count
    # On the loopback interface, because a fixed address on the real one would cut this machine off
    $null = New-NetIPAddress -InterfaceIndex (Get-NetIPInterface -AddressFamily IPv4 | Where-Object InterfaceAlias -like 'Loopback*').InterfaceIndex -IPAddress 192.168.43.77 -PrefixLength 24 -PolicyStore ActiveStore
    $again = Wait-Until { ([regex]::Matches((Get-Content "$Root\config\sunshine.log" -Raw), 'Registered ZeroApollo mDNS service')).Count -gt $before } 30
    $again -and ((Request @('http://192.168.43.77:47989/serverinfo?uniqueid=0123456789ABCDEF')) -match '<state>')
}
Remove-NetIPAddress -IPAddress 192.168.43.77 -Confirm:$false -ErrorAction SilentlyContinue

# Automatic sign-in is off, so this shows the login page
Screenshot 'window-later.png'
Get-Content "$Root\config\sunshine.log" | Select-String 'Warning:|Gamepad' | Select-Object -Last 25 | ForEach-Object Line
Copy-Item "$Root\config\sunshine.log" (Join-Path $Results 'host.log') -ErrorAction SilentlyContinue

Write-Host '--- Windows and the graphics driver interrupt the stream, like games do in loading screens'
Add-Content "$Root\config\sunshine.conf" "`ntest_fault_interval = 4"
Restart-Service ZeroApolloService
$null = Wait-Until { (Request @('-o', 'NUL', '-w', '%{http_code}', 'https://localhost:47990/login')) -eq '200' } 90
$null = Post '/api/login' @{ username = 'zero'; password = 'test-only' }
$otp = Post '/api/otp' @{ passphrase = 'abcd1234'; deviceName = 'Tablet 2' }
$tablet = & python "$PSScriptRoot\tablet.py" $ip 47989 ($otp | ConvertFrom-Json).otp abcd1234 $TabletStream
$tablet = $tablet | ConvertFrom-Json
foreach ($stream in $tablet.streams) {
    Write-Host "Interrupted stream: $($stream | ConvertTo-Json -Compress)"
    Check 'the stream survives interruptions' { $stream.connected -and -not $stream.terminated -and $stream.frames -gt 100 }
    Check 'the picture is back within 2.5 seconds' { $stream.gap_max_ms -gt 0 -and $stream.gap_max_ms -lt 2500 }
}
Check 'faults were simulated' { (Get-Content "$Root\config\sunshine.log" -Raw) -match 'Simulating fault' }
Copy-Item "$Root\config\sunshine.log" (Join-Path $Results 'faults.log')
Copy-Item (Join-Path (Split-Path $TabletStream) 'tablet-stream.log') $Results
(Get-Content "$Root\config\sunshine.conf") -notmatch 'test_fault_interval' | Set-Content "$Root\config\sunshine.conf"

Write-Host '--- Update over the running version'
$setup = Start-Process $Installer '/S' -PassThru -Wait
Check 'update succeeds' { $setup.ExitCode -eq 0 }
Check 'update keeps the account' { Wait-Until { (Request @('-o', 'NUL', '-w', '%{http_code}', 'https://localhost:47990/login')) -eq '200' } 90 }

Write-Host '--- Uninstall'
$null = Start-Process "$Root\uninstall.exe" "/S _?=$Root" -PassThru -Wait
Check 'service is gone' { -not (Get-Service ZeroApolloService -ErrorAction SilentlyContinue) }
Check 'Apollo is back' { (Get-Service ApolloService).StartType -eq 'Automatic' }
Check 'Windows setting is restored' { (Get-Wcm) -eq $wcmBefore }
Check 'firewall rules are gone' { -not (Get-NetFirewallRule -Group ZeroApollo -ErrorAction SilentlyContinue) }
Check 'program is gone' { -not (Test-Path "$Root\zeroapollo-host.exe") }

Write-Host "$Failures failed"
exit [int]($Failures -gt 0)
