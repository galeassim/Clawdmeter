# Saves a Wi-Fi network on the Clawdmeter over USB serial, then joins it.
# The password is typed here, sent once over the cable, and kept in the
# board's flash. Neither this script nor the board ever prints it.
#
#   pwsh tools/wifi-setup.ps1            # COM3
#   pwsh tools/wifi-setup.ps1 -Port COM5
#   pwsh tools/wifi-setup.ps1 -Forget    # clear the saved network
param(
    [string]$Port = 'COM3',
    [switch]$Forget
)
$ErrorActionPreference = 'Stop'

function Send-Line([System.IO.Ports.SerialPort]$sp, [string]$line) {
    $sp.Write("$line`n")
    Start-Sleep -Milliseconds 300
}

# Board lines starting with "wifi:", skipping the rest of the log.
function Read-Wifi([System.IO.Ports.SerialPort]$sp, [int]$seconds, [string]$until) {
    $end = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $end) {
        try { $l = $sp.ReadLine().Trim() } catch [TimeoutException] { continue }
        if ($l -like 'wifi:*') {
            Write-Host "  $l"
            if ($until -and $l -match $until) { return $true }
        }
    }
    return $false
}

$sp = [System.IO.Ports.SerialPort]::new($Port, 115200)
$sp.DtrEnable = $false   # DTR/RTS high resets the board
$sp.RtsEnable = $false
$sp.ReadTimeout = 500
$sp.NewLine = "`n"
$sp.Open()
try {
    if ($Forget) {
        Send-Line $sp 'wifi forget'
        [void](Read-Wifi $sp 3 'forgotten')
        return
    }

    $current = (netsh wlan show interfaces) -match '^\s*SSID\s*:' | Select-Object -First 1
    $default = if ($current) { ($current -split ':', 2)[1].Trim() } else { '' }
    $ssid = Read-Host "Network name$(if ($default) { " [$default]" })"
    if (-not $ssid) { $ssid = $default }
    if (-not $ssid -or $ssid.Length -gt 32) { throw 'Network name must be 1 to 32 characters.' }

    $secure = Read-Host 'Password' -AsSecureString
    $bstr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure)
    try {
        $pass = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($bstr)
        if ($pass.Length -gt 64) { throw 'Password must be at most 64 characters.' }
        $sp.DiscardInBuffer()
        Send-Line $sp "wifi ssid $ssid"
        Send-Line $sp "wifi pass $pass"
    } finally {
        [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($bstr)
        $pass = $null
    }
    Send-Line $sp 'wifi join'
    Write-Host 'Joining (up to 30 s)...'
    if (Read-Wifi $sp 30 'wifi: up') {
        Write-Host 'Done. The desktop app finds it as clawdmeter.local within a minute.'
    } else {
        Write-Host 'Not up yet. Check the name and password, then run this again.'
        Send-Line $sp 'wifi'
        [void](Read-Wifi $sp 2 '')
    }
} finally {
    $sp.Close()
}
