param([switch]$List)

$ErrorActionPreference = 'Stop'
$runtime = Join-Path $PSScriptRoot '..\runtime'
$caddyPidFile = Join-Path $runtime 'caddy.pid'
$caddyPortFile = Join-Path $runtime 'https-port.txt'
$activePort = $null
if ((Test-Path $caddyPidFile) -and (Test-Path $caddyPortFile)) {
    $caddyId = Get-Content $caddyPidFile
    $caddyPort = Get-Content $caddyPortFile
    $process = Get-Process -Id $caddyId -ErrorAction SilentlyContinue
    if ($process.ProcessName -eq 'caddy' -and
        (Get-NetTCPConnection -State Listen -LocalPort $caddyPort -OwningProcess $caddyId -ErrorAction SilentlyContinue)) {
        $activePort = [int]$caddyPort
    }
}
function Test-Port([int]$Port) {
    if ($Port -in 8020, 8181) { return $false }
    if ($Port -eq $activePort) { return $true }
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::IPv6Any, $Port)
    try {
        $listener.Server.DualMode = $true
        $listener.Server.ExclusiveAddressUse = $true
        $listener.Start()
        return $true
    } catch [Net.Sockets.SocketException] {
        return $false
    } finally {
        $listener.Stop()
    }
}

if ($env:ZTAS_HTTPS_PORT) {
    $port = 0
    if (-not [int]::TryParse($env:ZTAS_HTTPS_PORT, [ref]$port) -or
        $port -lt 1024 -or $port -gt 65535) {
        throw 'ZTAS_HTTPS_PORT phai la so tu 1024 den 65535.'
    }
    if (-not (Test-Port $port)) { throw "Cong HTTPS $port dang duoc su dung hoac bi Windows giu." }
    $port
    exit
}

$candidates = @($activePort, 8443, 9443, 10443, 11443, 12443)
$ports = @($candidates | Where-Object { $_ -and (Test-Port $_) } | Select-Object -Unique)
if ($List) { $ports; exit }
if (-not $ports.Count) { throw 'Khong co cong goi y. Dat ZTAS_HTTPS_PORT de thu cong khac.' }

[Console]::Error.WriteLine("Cong HTTPS kha dung: $($ports -join ', ')")
while ($true) {
    [Console]::Error.Write("Chon cong HTTPS [Enter = $($ports[0])]: ")
    $choice = [Console]::ReadLine()
    if ($null -eq $choice) { throw 'Dat ZTAS_HTTPS_PORT khi chay tu dong.' }
    if ($choice -eq '') { $choice = [string]$ports[0] }
    $port = 0
    if ([int]::TryParse($choice, [ref]$port) -and $port -ge 1024 -and
        $port -le 65535 -and (Test-Port $port)) {
        $port
        exit
    }
    [Console]::Error.WriteLine('Cong khong kha dung. Nhap mot cong TCP tu 1024 den 65535.')
}
