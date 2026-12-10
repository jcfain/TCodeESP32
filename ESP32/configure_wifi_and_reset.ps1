param(
    [Parameter(Mandatory = $true)]
    [string]$Ssid,

    [Parameter(Mandatory = $true)]
    [string]$Password,

    [string]$Port,

    [int]$Baud = 115200,

    [int]$CommandResponseTimeoutSeconds = 5,

    [int]$IpReadTimeoutSeconds = 30
)

$ErrorActionPreference = "Continue"

function Get-AutoPort {
    $available = [System.IO.Ports.SerialPort]::GetPortNames() | Sort-Object
    if (-not $available -or $available.Count -eq 0) {
        throw "No serial ports found."
    }

    # USB ids that can be a TCode controller, best first: Espressif native
    # USB-serial/JTAG (SR6PCB, SSR1PCB V2), then the USB-UART bridges on dev
    # boards and the SSR1PCB V1. Anything else (a headset, another vendor's
    # dev board) is ignored rather than guessed at.
    $knownIds = @(
        "303A:1001", "303A:0002",                         # Espressif USB JTAG/serial, USB CDC
        "10C4:EA60", "10C4:EA70",                         # Silicon Labs CP210x
        "1A86:7523", "1A86:55D4",                         # WCH CH340 / CH9102
        "0403:6001", "0403:6010", "0403:6014", "0403:6015" # FTDI
    )

    $found = @()
    try {
        $deviceRows = Get-CimInstance Win32_PnPEntity | Where-Object { $_.Name -match "\(COM\d+\)" }
        foreach ($row in $deviceRows) {
            if ($row.Name -notmatch "\((COM\d+)\)") { continue }
            $com = $Matches[1]
            if ($available -notcontains $com) { continue }
            $id = ""
            if ($row.PNPDeviceID -match "VID_([0-9A-Fa-f]{4})&PID_([0-9A-Fa-f]{4})") {
                $id = ("{0}:{1}" -f $Matches[1], $Matches[2]).ToUpper()
            }
            $rank = [array]::IndexOf($knownIds, $id)
            if ($rank -lt 0) {
                Write-Host "Ignoring $com ($($row.Name)): not an ESP32 serial interface"
                continue
            }
            $found += [pscustomobject]@{ Rank = $rank; Port = $com; Name = $row.Name; Id = $id }
        }
    }
    catch {
        Write-Warning "Could not query USB ids ($_); falling back to the first serial port ($($available[0]))."
        return $available[0]
    }

    if ($found.Count -eq 0) {
        throw "No ESP32 serial port found among: $($available -join ', '). Pass -Port explicitly."
    }
    $found = @($found | Sort-Object Rank, Port)
    $best = $found[0]
    $ties = @($found | Where-Object { $_.Rank -eq $best.Rank })
    if ($ties.Count -gt 1) {
        $list = ($ties | ForEach-Object { "$($_.Port) $($_.Name)" }) -join '; '
        throw "More than one ESP32 board is connected ($list). Pass -Port explicitly."
    }
    if ($found.Count -gt 1) {
        $others = ($found | Select-Object -Skip 1 | ForEach-Object { "$($_.Port) $($_.Name)" }) -join '; '
        Write-Host "Other ESP32-class ports present (lower priority): $others"
    }
    Write-Host "Detected $($best.Port): $($best.Name) [$($best.Id)]"
    return $best.Port
}

if (-not $Port) {
    $Port = Get-AutoPort
}

Write-Host "Using serial port: $Port"
Write-Host "Baud: $Baud"

$serial = New-Object System.IO.Ports.SerialPort $Port, $Baud, ([System.IO.Ports.Parity]::None), 8, ([System.IO.Ports.StopBits]::One)
$serial.NewLine = "`n"
$serial.ReadTimeout = 300
$serial.WriteTimeout = 1000
$serial.DtrEnable = $false
$serial.RtsEnable = $false

function Read-Until {
    param(
        [int]$TimeoutSeconds,
        [string[]]$SuccessPatterns,
        [string[]]$FailurePatterns
    )

    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    $lines = New-Object System.Collections.Generic.List[string]

    while ((Get-Date) -lt $deadline) {
        try {
            $line = $serial.ReadLine()
            if ($null -eq $line) {
                continue
            }

            $line = $line.Trim()
            if ($line.Length -eq 0) {
                continue
            }

            Write-Host "< $line"
            $lines.Add($line)

            foreach ($failPattern in $FailurePatterns) {
                if ($line -match $failPattern) {
                    throw "Device reported an error: $line"
                }
            }

            foreach ($successPattern in $SuccessPatterns) {
                if ($line -match $successPattern) {
                    return @{ Matched = $true; Lines = $lines }
                }
            }
        }
        catch [System.TimeoutException] {
            Start-Sleep -Milliseconds 80
        }
    }

    return @{ Matched = $false; Lines = $lines }
}

function Send-And-Validate {
    param(
        [string]$Command,
        [string]$Display,
        [string[]]$SuccessPatterns,
        [switch]$RequireMatch
    )

    $failPatterns = @(
        "Unknown command",
        "Unknown save command",
        "Invalid command",
        "Invalid value"
    )

    Write-Host "Sending: $Display"
    $serial.WriteLine($Command)

    $result = Read-Until -TimeoutSeconds $CommandResponseTimeoutSeconds -SuccessPatterns $SuccessPatterns -FailurePatterns $failPatterns

    if ($RequireMatch -and -not $result.Matched) {
        throw "Did not receive expected confirmation for command: $Display"
    }
}

function Read-DeviceIp {
    $ipPatterns = @(
        "IP\s*Address:\s*([0-9]{1,3}(\.[0-9]{1,3}){3})",
        "WiFi\s*connected:\s*([0-9]{1,3}(\.[0-9]{1,3}){3})",
        "Captive\s*portal\s*IP:\s*([0-9]{1,3}(\.[0-9]{1,3}){3})"
    )

    $deadline = (Get-Date).AddSeconds($IpReadTimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        Write-Host "Sending: #ip"
        $serial.WriteLine("#ip")

        $result = Read-Until -TimeoutSeconds 2 -SuccessPatterns $ipPatterns -FailurePatterns @()
        if ($result.Matched) {
            foreach ($line in $result.Lines) {
                foreach ($pattern in $ipPatterns) {
                    if ($line -match $pattern) {
                        $candidate = $Matches[1]
                        if ($candidate -and $candidate -ne "0.0.0.0") {
                            return $candidate
                        }
                    }
                }
            }
        }

        Start-Sleep -Milliseconds 500
    }

    throw "Did not detect device IP via #ip query within timeout."
}

try {
    $serial.Open()
    Start-Sleep -Milliseconds 500

    # Drain boot noise before issuing commands.
    $null = Read-Until -TimeoutSeconds 1 -SuccessPatterns @() -FailurePatterns @()

    Send-And-Validate -Command "#wifi-ssid:$Ssid" -Display "#wifi-ssid:<ssid>" -SuccessPatterns @("Wifi SSID changed to:", "Restart is required after save") -RequireMatch
    Send-And-Validate -Command "#wifi-pass:$Password" -Display "#wifi-pass:<password>" -SuccessPatterns @("Wifi password changed to a value of", "Restart is required after save") -RequireMatch
    Send-And-Validate -Command '$save' -Display '$save' -SuccessPatterns @("Settings saved!") -RequireMatch
    Send-And-Validate -Command "#restart" -Display "#restart" -SuccessPatterns @()

    Write-Host "Waiting for device to reboot and report Wi-Fi IP..."
    $ip = Read-DeviceIp
    Write-Host "Device IP: $ip"
    Write-Host "Done. Validation passed and device restart completed."
}
finally {
    if ($serial.IsOpen) {
        $serial.Close()
    }
    $serial.Dispose()
}
