param([Parameter(Mandatory)][string]$Make, [Parameter(Mandatory)][string]$Target,
      [string]$ServerIp)

$ErrorActionPreference = 'Stop'
$port = & "$PSScriptRoot/select-https-port-windows.ps1"
$env:ZTAS_HTTPS_PORT = [string]$port
if ($Target -eq 'deploy-https-configured') {
    & $Make --no-print-directory $Target "ZTAS_SERVER_IP=$ServerIp"
} else {
    & $Make --no-print-directory $Target
}
exit $LASTEXITCODE
