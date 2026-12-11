<#
.SYNOPSIS
    Một script cho cả dự án: firmware logger, công cụ DDSU666, broker MQTT để test.

.DESCRIPTION
    Chạy qua dev.bat:  dev.bat <lệnh> [-Port COMx] [tùy chọn]
    dev.bat help in danh sách lệnh và tùy chọn.
#>
[CmdletBinding()]
param(
    [Parameter(Position = 0)]
    [string]$Command = "help",
    [Parameter(Position = 1)]
    [string]$Value = "",
    [string]$Port = "",
    [int]$FlashBaud = 460800,
    [switch]$NoMonitor,
    [int]$BrokerPort = 1883,
    [string]$SshHost = "",
    [int]$SshPort = 0,
    [string]$IdfPath = ""
)

$ErrorActionPreference = "Continue"
try { [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

$Root = $PSScriptRoot
$LoggerFw = Join-Path $Root "firmware"
$BridgeFw = Join-Path $Root "tools\ddsu666\firmware"
$Gui = Join-Path $Root "tools\ddsu666\gui"
$Shm = Join-Path $Root "tools\smart-home-monitor"
$Broker = Join-Path $Root "tools\local-broker"
$LinuxBroker = Join-Path $Root "tools\linux-broker"
$VersionFile = Join-Path $LoggerFw "version.txt"

$Help = @"
Cách dùng:  dev.bat <lệnh> [-Port COMx] [tùy chọn]

Firmware logger (firmware\)
  build          build firmware logger
  flash          build, nạp logger rồi mở log (thêm -NoMonitor để không mở log)
  monitor        xem log của board (Ctrl+] để thoát)
  config         giá trị mặc định của logger: Wi-Fi, MQTT, mã tòa, chân RS485... (menuconfig);
                 trên board, Smart Home Monitor đổi được Wi-Fi, MQTT, mã tòa và danh sách đồng hồ
  clean          xóa thư mục build của logger và firmware cầu nối
  version        xem phiên bản firmware (firmwareersion.txt, dạng Vxx.yy.zz);
                 version patch | minor | major: tăng một bậc; version V01.02.03: đặt hẳn

Smart Home Monitor (tools\smart-home-monitor\)
  shm            mở app: cấu hình board qua USB (Wi-Fi, MQTT, danh sách đồng hồ), quản lý qua MQTT

Công cụ đồng hồ DDSU666 (tools\ddsu666\)
  bridge         build, nạp firmware cầu nối RS485 rồi mở app, tự kết nối
  bridge-build   chỉ build firmware cầu nối
  app            chỉ mở app (board đã có firmware cầu nối)

Broker MQTT
  broker         chạy broker để test trên máy này (tools\local-broker\, Ctrl+C để dừng)
  broker-deploy  cài broker Mosquitto lên host Linux qua SSH (cần -SshHost); cổng và tài khoản
                 MQTT của ESP32 lưu trên host (/etc/logsigt/broker.env), lần đầu script hỏi

Firmware cho OTA trên server (cần -SshHost; server có Caddy)
  fw-upload      đưa firmware\build\water_logger.bin (hoặc file chỉ định) lên server thành
                 http://<server>/firmware/water_logger_Vxx.yy.zz.bin; lần đầu tự cấu hình Caddy
  fw-list        liệt kê firmware trên server
  fw-remove      xóa một file: dev.bat fw-remove water_logger_V01.00.01.bin -SshHost ...

Khác
  test           chạy toàn bộ test (Smart Home Monitor, app DDSU666, broker)
  ports          liệt kê cổng COM
  help           in trang này

Tùy chọn
  -Port COM16       cổng của board; bỏ trống thì tự tìm cổng USB-serial
  -FlashBaud 115200 tốc độ nạp (mặc định 460800; giảm nếu nạp lỗi)
  -NoMonitor        flash xong không mở log
  -BrokerPort 1884  cổng broker chạy trên máy này (mặc định 1883)
  -SshHost user@IP  host Linux (Debian/Ubuntu) cho broker-deploy; tài khoản cần quyền sudo
  -SshPort 2222     cổng SSH của host (mặc định 22, hoặc Port đặt cho host đó trong ~/.ssh/config)
  -IdfPath C:\...   thư mục ESP-IDF (mặc định tìm C:\Espressif\frameworks\esp-idf-v5.*)

Ví dụ
  dev.bat flash -Port COM16
  dev.bat version patch
  dev.bat shm
  dev.bat bridge -Port COM16
  dev.bat broker
  dev.bat broker-deploy -SshHost ubuntu@192.168.1.50
  dev.bat broker-deploy -SshHost ubuntu@192.168.1.50 -SshPort 2222
  dev.bat fw-upload -SshHost iot@103.56.160.173 -SshPort 24700
"@

$Commands = @("help", "build", "flash", "monitor", "config", "clean", "version", "shm", "bridge", "bridge-build", "app", "broker",
              "broker-deploy", "fw-upload", "fw-list", "fw-remove", "test", "ports")

function Write-Step([string]$Text) {
    Write-Host ""
    Write-Host "==> $Text" -ForegroundColor Cyan
}

function Write-Note([string]$Text) {
    Write-Host "  ! $Text" -ForegroundColor Yellow
}

function Stop-WithError([string]$Text) {
    Write-Host ""
    Write-Host "LỖI: $Text" -ForegroundColor Red
    exit 1
}

# ---------------------------------------------------------------- COM ports

function Get-SerialPorts {
    Get-CimInstance Win32_PnPEntity -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '\(COM\d+\)' } |
        ForEach-Object {
            [pscustomobject]@{ Port = ($_.Name -replace '^.*\((COM\d+)\).*$', '$1'); Name = $_.Name }
        } |
        Sort-Object { [int]($_.Port -replace '\D', '') }
}

function Resolve-Port {
    if ($Port) { return $Port.ToUpper() }
    $ports = @(Get-SerialPorts)
    if ($ports.Count -eq 0) {
        Stop-WithError "Không thấy cổng COM nào. Cắm ESP32 vào USB (cần driver CH340/CP210x) rồi chạy lại."
    }
    $usb = @($ports | Where-Object { $_.Name -match 'CH34|CH91|CP210|USB.?SERIAL|USB.?UART|FTDI|Silicon Labs|JTAG' })
    if ($usb.Count -eq 1) { $pick = $usb[0] }
    elseif ($ports.Count -eq 1) { $pick = $ports[0] }
    else {
        Write-Host "Có nhiều cổng COM:"
        for ($i = 0; $i -lt $ports.Count; $i++) { Write-Host ("  [{0}] {1}" -f ($i + 1), $ports[$i].Name) }
        $answer = Read-Host "Chọn số thứ tự cổng của ESP32"
        $index = 0
        if (-not [int]::TryParse($answer, [ref]$index) -or $index -lt 1 -or $index -gt $ports.Count) {
            Stop-WithError "Lựa chọn không hợp lệ: '$answer'"
        }
        $pick = $ports[$index - 1]
    }
    Write-Host "Dùng cổng $($pick.Name)"
    return $pick.Port
}

# ---------------------------------------------------------------- Python (app DDSU666)

function Find-Python {
    # Resolve before activating ESP-IDF: its export script puts its own venv Python first in PATH.
    $candidates = @()
    foreach ($command in @(Get-Command python -All -ErrorAction SilentlyContinue)) {
        if ($command.Source -and $command.Source -notmatch 'WindowsApps') { $candidates += $command.Source }
    }
    if (Get-Command py -ErrorAction SilentlyContinue) {
        $fromLauncher = & py -3 -c "import sys; print(sys.executable)" 2>$null
        if ($LASTEXITCODE -eq 0 -and $fromLauncher) { $candidates += $fromLauncher.Trim() }
    }
    foreach ($exe in $candidates) {
        & $exe -c "import tkinter" 2>$null
        if ($LASTEXITCODE -eq 0) { return $exe }
    }
    Stop-WithError "Không tìm thấy Python 3 có Tkinter. Cài Python từ https://www.python.org (chọn 'tcl/tk and IDLE')."
}

function Install-AppRequirements([string]$Python) {
    & $Python -c "import serial" 2>$null
    if ($LASTEXITCODE -ne 0) {
        Write-Step "Cài thư viện pyserial"
        & $Python -m pip install -r (Join-Path $Gui "requirements.txt")
        if ($LASTEXITCODE -ne 0) { Stop-WithError "Không cài được pyserial (kiểm tra mạng / pip)." }
    }
}

function Install-ShmRequirements([string]$Python) {
    & $Python -c "import PySide6, paho.mqtt, serial" 2>$null
    if ($LASTEXITCODE -ne 0) {
        Write-Step "Cài thư viện cho Smart Home Monitor (PySide6, paho-mqtt, pyserial; lần đầu mất vài phút)"
        & $Python -m pip install -r (Join-Path $Shm "requirements.txt")
        if ($LASTEXITCODE -ne 0) { Stop-WithError "Không cài được thư viện (kiểm tra mạng / pip)." }
    }
}

function Start-App([string]$Python, [string[]]$AppArgs) {
    Install-AppRequirements $Python
    Write-Step "Mở app DDSU666 $($AppArgs -join ' ')"
    Push-Location $Gui
    try { & $Python (Join-Path $Gui "ddsu666_gui.py") @AppArgs } finally { Pop-Location }
    if ($LASTEXITCODE -ne 0) { Stop-WithError "App thoát với mã lỗi $LASTEXITCODE." }
}

# ---------------------------------------------------------------- Node.js (broker)

function Find-Node {
    if (-not (Get-Command node -ErrorAction SilentlyContinue)) {
        Stop-WithError "Không tìm thấy Node.js. Cài bản 20 trở lên từ https://nodejs.org rồi chạy lại."
    }
    $major = [int]((& node -v) -replace '^v(\d+).*$', '$1')
    if ($major -lt 20) { Stop-WithError "Broker cần Node.js 20 trở lên (máy đang có $(& node -v))." }
}

function Install-BrokerPackages {
    if (-not (Test-Path (Join-Path $Broker "node_modules"))) {
        Write-Step "Cài thư viện cho broker (npm install)"
        Push-Location $Broker
        try { & npm.cmd install --no-fund --no-audit } finally { Pop-Location }
        if ($LASTEXITCODE -ne 0) { Stop-WithError "npm install thất bại (kiểm tra mạng)." }
    }
}

function Wait-TcpPort([int]$Number, [double]$Seconds) {
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        $client = New-Object System.Net.Sockets.TcpClient
        try { $client.Connect("127.0.0.1", $Number); return $true } catch { Start-Sleep -Milliseconds 100 }
        finally { $client.Dispose() }
    }
    return $false
}

# ---------------------------------------------------------------- ESP-IDF

function Find-IdfExport {
    $roots = @()
    if ($IdfPath) { $roots += $IdfPath }
    elseif ($env:IDF_PATH) { $roots += $env:IDF_PATH }
    else {
        $frameworks = "C:\Espressif\frameworks"
        if (Test-Path $frameworks) {
            $roots += Get-ChildItem $frameworks -Directory -Filter "esp-idf-v5*" |
                Sort-Object Name -Descending | ForEach-Object { $_.FullName }
        }
    }
    foreach ($candidate in $roots) {
        $export = Join-Path $candidate "export.ps1"
        if (Test-Path $export) { return $export }
    }
    Stop-WithError ("Không tìm thấy ESP-IDF 5.x. Mở 'ESP-IDF 5.3 PowerShell' rồi chạy lại, " +
                    "hoặc truyền -IdfPath C:\duong\dan\esp-idf.")
}

function Invoke-Idf([string]$Project, [string[]]$IdfArgs) {
    idf.py -C $Project @IdfArgs
    if ($LASTEXITCODE -ne 0) { Stop-WithError "idf.py $($IdfArgs -join ' ') thất bại (mã $LASTEXITCODE)." }
}

function Read-Sdkconfig([string]$Name) {
    $file = Join-Path $LoggerFw "sdkconfig"
    if (-not (Test-Path $file)) { return $null }
    $line = Select-String -Path $file -Pattern "^CONFIG_$Name=(.*)$" | Select-Object -First 1
    if (-not $line) { return $null }
    return $line.Matches[0].Groups[1].Value.Trim('"')
}

function Update-LoggerSdkconfig {
    # An sdkconfig made before OTA has rollback explicitly off, and sdkconfig.defaults never overrides
    # a value that is already set: switch it on, or a bad update could not undo itself.
    $file = Join-Path $LoggerFw "sdkconfig"
    if (Test-Path $file) {
        $text = [IO.File]::ReadAllText($file)
        if ($text -match "# CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE is not set") {
            Write-Note "Bật rollback cho OTA trong firmware\sdkconfig (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y)"
            $text = $text -replace "# CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE is not set", "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y"
            [IO.File]::WriteAllText($file, $text, (New-Object System.Text.UTF8Encoding($false)))
        }
    }
    # ninja does not rerun the configuration when Kconfig.projbuild or the defaults change: new
    # options would be missing from sdkconfig.h.
    $header = Join-Path $LoggerFw "build\config\sdkconfig.h"
    if (Test-Path $header) {
        $built = (Get-Item $header).LastWriteTime
        $inputs = @("application\Kconfig.projbuild", "sdkconfig.defaults", "partitions.csv", "sdkconfig") |
            ForEach-Object { Join-Path $LoggerFw $_ } | Where-Object { Test-Path $_ }
        if (@($inputs | Where-Object { (Get-Item $_).LastWriteTime -gt $built }).Count -gt 0) {
            Write-Step "Cấu hình firmware đã đổi: chạy lại idf.py reconfigure"
            Invoke-Idf $LoggerFw @("reconfigure")
        }
    }
}

function Test-LoggerConfig {
    # Notes only: settings saved on the board (Smart Home Monitor) override these defaults, and a
    # board without Wi-Fi or meters still starts and waits for the app.
    $uri = Read-Sdkconfig "LOGGER_MQTT_URI"
    $ssid = Read-Sdkconfig "LOGGER_WIFI_SSID"
    if (-not $uri -or -not $ssid) {
        Write-Note "sdkconfig chưa có Wi-Fi/MQTT mặc định: đặt trên board bằng Smart Home Monitor (dev.bat shm)."
    }
    if ($uri -and (Read-Sdkconfig "LOGGER_MQTT_QOS") -eq "0") {
        Write-Note "MQTT QoS = 0: bản ghi bị xóa khỏi hàng đợi ngay khi gửi, không chờ broker xác nhận (dùng QoS 1)."
    }
    if ((Read-Sdkconfig "LOGGER_FAKE_ELECTRIC") -eq "y") {
        Write-Note "Đang BẬT dữ liệu điện GIẢ LẬP (status `"simulated`"): chỉ để test, tắt trước khi lắp thật."
    }
    if (Read-Sdkconfig "LOGGER_POSITIONS") {
        Write-Note "sdkconfig còn 'Meter positions' kiểu cũ: không dùng nữa. Danh sách đồng hồ (loại + địa chỉ) đặt bằng dev.bat shm."
    }
    return $true
}

# ---------------------------------------------------------------- Linux broker (broker-deploy)

function Invoke-BrokerDeploy {
    if (-not $SshHost) { Stop-WithError "Thiếu -SshHost, ví dụ: dev.bat broker-deploy -SshHost ubuntu@192.168.1.50" }
    foreach ($tool in @("ssh", "tar")) {
        if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
            Stop-WithError "Không tìm thấy $tool. Bật OpenSSH Client trong Settings > System > Optional features."
        }
    }
    if ($SshPort -lt 0 -or $SshPort -gt 65535) { Stop-WithError "-SshPort phải là số từ 1 đến 65535." }
    $hostName = ($SshHost -split '@')[-1]
    # No -SshPort: leave the port to ssh (22, or the Port set for this host in ~/.ssh/config).
    $sshOptions = @()
    if ($SshPort) { $sshOptions = @("-p", "$SshPort") }
    $ssh = (@("ssh") + $sshOptions) -join " "

    # Send the script (LF line endings, whatever git did on checkout) as a tar stream into a fresh
    # mktemp directory, then run it with sudo in a terminal: the first run asks for the MQTT account,
    # which stays on the host in /etc/logsigt/broker.env.
    $stage = Join-Path $env:TEMP "esp32-water-logger_broker_deploy"
    Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
    New-Item -ItemType Directory $stage | Out-Null
    $utf8 = New-Object System.Text.UTF8Encoding($false)
    try {
        $script = [IO.File]::ReadAllText((Join-Path $LinuxBroker "setup-broker.sh")) -replace "`r`n", "`n"
        [IO.File]::WriteAllText((Join-Path $stage "setup-broker.sh"), $script, $utf8)
        $send = Join-Path $stage "send.cmd"
        [IO.File]::WriteAllText($send, ("@tar --format=ustar -cf - -C `"$stage`" setup-broker.sh | " +
            "$ssh $SshHost `"d=`$(mktemp -d) && tar -xf - -C `$d && echo `$d`"`r`n"), $utf8)
        Write-Step "Gửi script cài đặt lên $SshHost (ssh có thể hỏi mật khẩu đăng nhập host)"
        $remoteDir = (& cmd /c $send | Select-Object -Last 1)
        if ($LASTEXITCODE -ne 0 -or $remoteDir -notmatch '^/[\w./-]+$') {
            Stop-WithError "Không gửi được lên $SshHost. Thử '$ssh $SshHost' để kiểm tra đăng nhập và cổng SSH."
        }
    } finally {
        Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
    }

    Write-Step "Cài broker trên $SshHost (sudo có thể hỏi mật khẩu; lần đầu script hỏi tài khoản MQTT cho ESP32)"
    & ssh @sshOptions -t $SshHost "sudo bash $remoteDir/setup-broker.sh; s=`$?; rm -rf $remoteDir; exit `$s"
    if ($LASTEXITCODE -ne 0) { Stop-WithError "Cài broker trên $SshHost thất bại (xem log ở trên)." }

    # The port is a host setting: read it back from the broker configuration (world-readable, no secret).
    $port = & ssh @sshOptions $SshHost "sed -n 's/^listener //p' /etc/mosquitto/conf.d/logsigt.conf" |
                Select-Object -First 1
    if ($port -match '^\d+$') { $port = [int]$port } else { $port = $BrokerPort }

    Write-Step "Kiểm tra từ máy này: $hostName cổng $port"
    $client = New-Object System.Net.Sockets.TcpClient
    try {
        $client.ConnectAsync($hostName, $port).Wait(5000) | Out-Null
        if ($client.Connected) { Write-Host "Kết nối được tới ${hostName}:$port." -ForegroundColor Green }
        else { Write-Note "Không kết nối được tới ${hostName}:${port}: kiểm tra firewall/security group của host." }
    } catch {
        Write-Note "Không kết nối được tới ${hostName}:$port ($($_.Exception.InnerException.Message))."
    } finally { $client.Dispose() }

    $uri = Read-Sdkconfig "LOGGER_MQTT_URI"
    if ($uri -notmatch "^mqtts?://$([regex]::Escape($hostName)):$port/?$") {
        Write-Note ("Firmware đang dùng MQTT URI `"$uri`". Để logger gửi lên broker này: dev.bat config, đặt " +
                    "'MQTT broker URI' = mqtt://${hostName}:$port, rồi dev.bat flash.")
    }
    if (-not (Read-Sdkconfig "LOGGER_MQTT_USER")) {
        Write-Note ("Firmware chưa đặt 'MQTT username'/'MQTT password': đặt giống tài khoản trên host " +
                    "(xem: $ssh -t $SshHost sudo cat /etc/logsigt/broker.env), rồi dev.bat flash.")
    }
}

function Get-FirmwareVersion {
    if (-not (Test-Path $VersionFile)) { Stop-WithError "Không có $VersionFile" }
    return (Get-Content $VersionFile -TotalCount 1).Trim()
}

function Invoke-Version {
    $current = Get-FirmwareVersion
    if ($current -notmatch '^V(\d{2})\.(\d{2})\.(\d{2})$') {
        Stop-WithError "$VersionFile phải có dạng Vxx.yy.zz (ví dụ V01.02.03), đang là '$current'."
    }
    if (-not $Value) {
        Write-Host "Phiên bản firmware: $current  ($VersionFile)"
        Write-Host "Đổi: dev.bat version patch | minor | major | Vxx.yy.zz"
        return
    }
    $major = [int]$Matches[1]; $minor = [int]$Matches[2]; $patch = [int]$Matches[3]
    switch ($Value.ToLower()) {
        "major" { $major++; $minor = 0; $patch = 0 }
        "minor" { $minor++; $patch = 0 }
        "patch" { $patch++ }
        default {
            if ($Value.ToUpper() -notmatch '^V(\d{2})\.(\d{2})\.(\d{2})$') {
                Stop-WithError "Phiên bản phải có dạng Vxx.yy.zz (ví dụ V01.02.03), hoặc patch / minor / major."
            }
            $major = [int]$Matches[1]; $minor = [int]$Matches[2]; $patch = [int]$Matches[3]
        }
    }
    if ($major -gt 99 -or $minor -gt 99 -or $patch -gt 99) { Stop-WithError "Mỗi phần của phiên bản tối đa 99." }
    $new = "V{0:D2}.{1:D2}.{2:D2}" -f $major, $minor, $patch
    [System.IO.File]::WriteAllText($VersionFile, "$new`n", (New-Object System.Text.UTF8Encoding $false))
    Write-Host "Phiên bản firmware: $current -> $new"
    Write-Host "Tiếp theo: dev.bat build (file: firmware\build\water_logger.bin), rồi cập nhật bằng Smart Home Monitor."
}

# ---------------------------------------------------------------- firmware on the server

$FirmwareDir = "/srv/logsigt/firmware"

function Get-SshTarget {
    if (-not $SshHost) {
        Stop-WithError ("Thiếu -SshHost, ví dụ: dev.bat $Command -SshHost iot@103.56.160.173 -SshPort 24700 " +
                        "(hoặc tên Host đặt trong ~/.ssh/config).")
    }
    foreach ($tool in @("ssh", "tar")) {
        if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
            Stop-WithError "Không tìm thấy $tool. Bật OpenSSH Client trong Settings > System > Optional features."
        }
    }
    $options = @()
    if ($SshPort) { $options = @("-p", "$SshPort") }
    # The address boards use: the real host name behind an ~/.ssh/config alias.
    $resolved = & ssh @options -G $SshHost 2>$null | Where-Object { $_ -match '^hostname ' } | Select-Object -First 1
    $hostName = if ($resolved) { ($resolved -replace '^hostname ', '').Trim() } else { ($SshHost -split '@')[-1] }
    return @{ Options = $options; HostName = $hostName; Ssh = ((@("ssh") + $options) -join " ") }
}

# Version inside an ESP-IDF application image (esp_app_desc_t after the image and segment headers;
# its magic word is parsed from text: the literal 0xABCD5432 would be a negative Int32 here).
function Get-ImageVersion([byte[]]$Bytes) {
    if ($Bytes.Length -lt 80 -or $Bytes[0] -ne 0xE9 -or [BitConverter]::ToUInt32($Bytes, 32) -ne [Convert]::ToUInt32('ABCD5432', 16)) {
        return $null
    }
    return ([Text.Encoding]::ASCII.GetString($Bytes, 48, 32) -split "`0")[0]
}

# Names of the default passwords (dev.bat config) found in the image: published, anyone could read them.
function Find-ImageSecrets([byte[]]$Bytes) {
    $latin1 = [Text.Encoding]::GetEncoding(28591)
    $text = $latin1.GetString($Bytes)
    $found = @()
    foreach ($name in @("LOGGER_WIFI_PASSWORD", "LOGGER_MQTT_PASSWORD")) {
        $value = Read-Sdkconfig $name
        if ($value -and $value.Length -ge 4) {
            $needle = $latin1.GetString([Text.Encoding]::UTF8.GetBytes($value))
            if ($text.IndexOf($needle, [StringComparison]::Ordinal) -ge 0) { $found += $name }
        }
    }
    return $found
}

function Invoke-FirmwareUpload {
    $target = Get-SshTarget
    $file = if ($Value) { $Value } else { Join-Path $LoggerFw "build\water_logger.bin" }
    if (-not (Test-Path $file)) { Stop-WithError "Không có $file. Chạy dev.bat build trước." }
    $file = (Resolve-Path $file).Path
    $bytes = [IO.File]::ReadAllBytes($file)
    $version = Get-ImageVersion $bytes
    if ($version -notmatch '^V\d{2}\.\d{2}\.\d{2}$') {
        Stop-WithError "$file không phải firmware logger có phiên bản dạng Vxx.yy.zz (đọc được: '$version')."
    }
    $name = "water_logger_$version.bin"
    $sha = (Get-FileHash -Algorithm SHA256 $file).Hash.ToLower()
    $url = "http://$($target.HostName)/firmware/$name"

    $secrets = @(Find-ImageSecrets $bytes)
    if ($secrets.Count -gt 0) {
        Write-Note ("File này chứa mật khẩu mặc định ($($secrets -join ', ')) từ dev.bat config. Đặt lên $url " +
                    "thì ai tải được file cũng đọc được. Nên xóa các mật khẩu đó trong dev.bat config rồi build lại.")
        $answer = Read-Host "  Vẫn đưa lên? (y/N)"
        if ($answer -notmatch '^(y|yes|c|co)$') { Stop-WithError "Đã hủy." }
    }

    $stage = Join-Path $env:TEMP "esp32-water-logger_fw_upload"
    Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
    New-Item -ItemType Directory $stage | Out-Null
    $utf8 = New-Object System.Text.UTF8Encoding($false)
    try {
        Copy-Item $file (Join-Path $stage $name)
        $script = [IO.File]::ReadAllText((Join-Path $LinuxBroker "setup-firmware.sh")) -replace "`r`n", "`n"
        [IO.File]::WriteAllText((Join-Path $stage "setup-firmware.sh"), $script, $utf8)
        # Through cmd: a PowerShell 5.1 pipe would mangle the binary tar stream.
        $send = Join-Path $stage "send.cmd"
        [IO.File]::WriteAllText($send, ("@tar --format=ustar -cf - -C `"$stage`" setup-firmware.sh $name | " +
            "$($target.Ssh) $SshHost `"d=`$(mktemp -d) && tar -xf - -C `$d && echo `$d`"`r`n"), $utf8)
        Write-Step "Gửi $name ($([math]::Round($bytes.Length / 1024)) KB) lên $SshHost (ssh có thể hỏi mật khẩu đăng nhập)"
        $remoteDir = (& cmd /c $send | Select-Object -Last 1)
        if ($LASTEXITCODE -ne 0 -or $remoteDir -notmatch '^/[\w./-]+$') {
            Stop-WithError "Không gửi được lên $SshHost. Thử '$($target.Ssh) $SshHost' để kiểm tra đăng nhập và cổng SSH."
        }
    } finally {
        Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
    }

    Write-Step "Đặt file vào $FirmwareDir trên server (sudo có thể hỏi mật khẩu; lần đầu cấu hình Caddy)"
    & ssh @($target.Options) -t $SshHost ("sudo bash $remoteDir/setup-firmware.sh $($target.HostName) " +
                                         "$remoteDir/$name; s=`$?; rm -rf $remoteDir; exit `$s")
    if ($LASTEXITCODE -ne 0) { Stop-WithError "Đặt firmware lên server thất bại (xem log ở trên)." }

    Write-Step "Kiểm tra từ máy này: tải lại $url"
    $check = Join-Path $env:TEMP "esp32-water-logger_fw_check.bin"
    try {
        (New-Object System.Net.WebClient).DownloadFile($url, $check)
        $remoteSha = (Get-FileHash -Algorithm SHA256 $check).Hash.ToLower()
    } catch {
        Stop-WithError ("Không tải được $url từ máy này: $($_.Exception.InnerException.Message). " +
                        "Board cũng sẽ không tải được: kiểm tra cấu hình Caddy và cổng 80 của server.")
    } finally {
        Remove-Item $check -Force -ErrorAction SilentlyContinue
    }
    if ($remoteSha -ne $sha) { Stop-WithError "File tải về khác file gốc (SHA-256 $remoteSha)." }

    try { Set-Clipboard -Value $url } catch { }
    Write-Host ""
    Write-Host "Xong. Firmware $version đã có trên server:" -ForegroundColor Green
    Write-Host "  URL:     $url   (đã chép vào clipboard)"
    Write-Host "  SHA-256: $sha"
    Write-Host "Cập nhật: dev.bat shm > tab Cập nhật firmware > chọn file $file"
    Write-Host "          > Từ server > dán URL > Cập nhật board đang chọn."
}

function Invoke-FirmwareList {
    $target = Get-SshTarget
    Write-Step "Firmware trên $SshHost ($FirmwareDir, URL http://$($target.HostName)/firmware/<tên file>)"
    & ssh @($target.Options) $SshHost "ls -l --time-style=+%Y-%m-%d\ %H:%M $FirmwareDir 2>/dev/null || echo '(chưa có, chạy dev.bat fw-upload)'"
}

function Invoke-FirmwareRemove {
    $target = Get-SshTarget
    if ($Value -notmatch '^water_logger_V\d{2}\.\d{2}\.\d{2}\.bin$') {
        Stop-WithError "Cho tên file, ví dụ: dev.bat fw-remove water_logger_V01.00.01.bin -SshHost $SshHost"
    }
    Write-Step "Xóa $Value trên $SshHost (sudo có thể hỏi mật khẩu)"
    & ssh @($target.Options) -t $SshHost "sudo rm -f $FirmwareDir/$Value && ls -l $FirmwareDir"
    if ($LASTEXITCODE -ne 0) { Stop-WithError "Xóa thất bại." }
}

# ---------------------------------------------------------------- main

if ($Commands -notcontains $Command) {
    Write-Host $Help
    Stop-WithError "Không có lệnh '$Command'."
}

if ($Command -eq "help") { Write-Host $Help; exit 0 }

if ($Command -eq "version") { Invoke-Version; exit 0 }
if ($Command -eq "fw-upload") { Invoke-FirmwareUpload; exit 0 }
if ($Command -eq "fw-list") { Invoke-FirmwareList; exit 0 }
if ($Command -eq "fw-remove") { Invoke-FirmwareRemove; exit 0 }

if ($Command -eq "ports") {
    $ports = @(Get-SerialPorts)
    if ($ports.Count -eq 0) { Write-Host "Không có cổng COM nào." } else { $ports | ForEach-Object { Write-Host $_.Name } }
    exit 0
}

$Python = $null
if ($Command -in @("bridge", "app", "test", "shm")) { $Python = Find-Python }
if ($Command -in @("broker", "test")) { Find-Node }

if ($Command -in @("build", "flash", "monitor", "config", "clean", "bridge", "bridge-build")) {
    if (Get-Command idf.py -ErrorAction SilentlyContinue) {
        Write-Host "Dùng ESP-IDF đang mở: $env:IDF_PATH"
    } else {
        $export = Find-IdfExport
        if (-not $env:IDF_TOOLS_PATH -and (Test-Path "C:\Espressif\python_env")) { $env:IDF_TOOLS_PATH = "C:\Espressif" }
        $exportLog = Join-Path $env:TEMP "esp32-water-logger_idf_export.log"
        Write-Step "Kích hoạt ESP-IDF: $(Split-Path $export -Parent) (log: $exportLog)"
        # Dot-sourced at script scope so that the idf.py function it defines stays available.
        . $export *> $exportLog
        if (-not (Get-Command idf.py -ErrorAction SilentlyContinue)) {
            Stop-WithError "Kích hoạt ESP-IDF thất bại, xem $exportLog"
        }
    }
}

switch ($Command) {
    "build" {
        Update-LoggerSdkconfig
        Write-Step "Build firmware logger $(Get-FirmwareVersion)"
        Invoke-Idf $LoggerFw @("build")
        $null = Test-LoggerConfig
    }
    "flash" {
        $comPort = Resolve-Port
        Update-LoggerSdkconfig
        Write-Step "Build firmware logger $(Get-FirmwareVersion)"
        Invoke-Idf $LoggerFw @("build")
        $null = Test-LoggerConfig
        $idfArgs = @("-p", $comPort, "-b", "$FlashBaud", "flash")
        if ($NoMonitor) {
            Write-Step "Nạp firmware logger vào $comPort"
        } else {
            $idfArgs += "monitor"
            Write-Step "Nạp firmware logger vào $comPort rồi mở log (Ctrl+] để thoát)"
        }
        Invoke-Idf $LoggerFw $idfArgs
    }
    "monitor" {
        $comPort = Resolve-Port
        Write-Step "Log của board ở $comPort (Ctrl+] để thoát)"
        Invoke-Idf $LoggerFw @("-p", $comPort, "monitor")
    }
    "config" {
        Write-Step "Cấu hình logger: vào menu 'Water logger'; S để lưu, Q để thoát"
        Invoke-Idf $LoggerFw @("menuconfig")
        $null = Test-LoggerConfig
    }
    "clean" {
        foreach ($project in @($LoggerFw, $BridgeFw)) {
            if (Test-Path (Join-Path $project "build")) {
                Write-Step "Xóa build: $project"
                Invoke-Idf $project @("fullclean")
            }
        }
    }
    "bridge" {
        $comPort = Resolve-Port
        Write-Step "Build firmware cầu nối DDSU666"
        Invoke-Idf $BridgeFw @("build")
        Write-Step "Nạp firmware cầu nối vào $comPort (thay cho firmware logger)"
        Invoke-Idf $BridgeFw @("-p", $comPort, "-b", "$FlashBaud", "flash")
        Start-App $Python @("--port", $comPort, "--mode", "bridge", "--connect")
    }
    "bridge-build" {
        Write-Step "Build firmware cầu nối DDSU666"
        Invoke-Idf $BridgeFw @("build")
    }
    "shm" {
        Install-ShmRequirements $Python
        Write-Step "Mở Smart Home Monitor"
        Push-Location $Shm
        try { & $Python (Join-Path $Shm "smart_home_monitor.py") } finally { Pop-Location }
        if ($LASTEXITCODE -ne 0) { Stop-WithError "App thoát với mã lỗi $LASTEXITCODE." }
    }
    "app" {
        $appArgs = @()
        if ($Port) { $appArgs = @("--port", $Port.ToUpper(), "--mode", "bridge") }
        Start-App $Python $appArgs
    }
    "broker-deploy" {
        Invoke-BrokerDeploy
    }
    "broker" {
        Install-BrokerPackages
        Write-Step "Chạy broker MQTT, cổng $BrokerPort (Ctrl+C để dừng)"
        $env:PORT = "$BrokerPort"
        Push-Location $Broker
        try { & node broker.mjs } finally { Pop-Location }
    }
    "test" {
        $failed = @()
        Write-Step "Test Smart Home Monitor (phần giao thức)"
        Push-Location $Shm
        try { & $Python -m unittest discover -s tests } finally { Pop-Location }
        if ($LASTEXITCODE -ne 0) { $failed += "Smart Home Monitor" }

        Write-Step "Test app DDSU666"
        Install-AppRequirements $Python
        Push-Location $Gui
        try { & $Python -m unittest discover -s tests } finally { Pop-Location }
        if ($LASTEXITCODE -ne 0) { $failed += "app DDSU666" }

        Write-Step "Test broker MQTT (chạy tạm một broker ở cổng 18830)"
        Install-BrokerPackages
        $env:PORT = "18830"
        $brokerLog = Join-Path $env:TEMP "esp32-water-logger_broker_test.log"
        $process = Start-Process node -ArgumentList "broker.mjs" -WorkingDirectory $Broker -PassThru `
                       -WindowStyle Hidden -RedirectStandardOutput $brokerLog -RedirectStandardError "$brokerLog.err"
        Remove-Item Env:PORT
        try {
            if (-not (Wait-TcpPort 18830 10)) {
                $failed += "broker (không khởi động được, xem $brokerLog.err)"
            } else {
                Push-Location $Broker
                try { & node test.mjs "mqtt://127.0.0.1:18830" } finally { Pop-Location }
                if ($LASTEXITCODE -ne 0) { $failed += "broker" }
            }
        } finally {
            if (-not $process.HasExited) { Stop-Process -Id $process.Id -Force }
        }

        if ($failed.Count) { Stop-WithError "Test thất bại: $($failed -join ', ')" }
        Write-Host ""
        Write-Host "Tất cả test đều đạt." -ForegroundColor Green
    }
}
exit 0
