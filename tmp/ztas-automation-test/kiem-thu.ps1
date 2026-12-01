param([string]$OpaUrl = '', [switch]$NoOpen)
$ErrorActionPreference = 'Stop'
$toolDir = if ($PSScriptRoot) { $PSScriptRoot } else { (Get-Location).Path }
$reportDir = Join-Path $toolDir 'Bao-cao'
$timestamp = Get-Date -Format 'yyyyMMdd-HHmmss-fff'
$results = [System.Collections.Generic.List[object]]::new()
function Make-Input($name, $role, $unit, $task, $device, $location, $resource, $auth) {
    return @{ subject = @{username=$name;role=$role;auth_level=$auth;allowed_device_ids=@($device);account_expires_at=0;organization_unit=$unit;assigned_tasks=@($task)}; device=@{id=$device;key_verified=$true;ip_verified=$true;source_ip='127.0.0.1'};context=@{location_id=$location};resource=@{id=$resource};action='read' }
}
$configPath = Join-Path $toolDir 'kich-ban.json'
try {
    $config = [System.IO.File]::ReadAllText($configPath, [System.Text.Encoding]::UTF8) | ConvertFrom-Json
    if (-not $config.cases -or -not $config.opa_url) { throw 'Thiếu opa_url hoặc danh sách cases.' }
    if (-not $OpaUrl) { $OpaUrl = $config.opa_url }
    $cases = @($config.cases | Where-Object { $_.enabled -ne $false })
    if (-not $cases.Count) { throw 'Không có kịch bản nào được bật.' }
    foreach ($case in $cases) {
        if (-not $case.id -or -not $case.description -or -not $case.subject -or -not $case.subject.role -or -not $case.device -or -not $case.resource -or @('PERMIT','DENY','STEP_UP') -notcontains $case.effect -or -not $case.reasons) { throw "Kịch bản $($case.id) thiếu thông tin hoặc kết quả dự kiến không hợp lệ." }
    }
} catch { Write-Host "Lỗi tệp cấu hình kich-ban.json: $($_.Exception.Message)" -ForegroundColor Red; exit 2 }
Write-Host "KIỂM THỬ $($cases.Count) KỊCH BẢN - OPA" -ForegroundColor Cyan
Write-Host "Địa chỉ: $OpaUrl"
foreach ($case in $cases) {
    $effect=''; $reason=''; $rule=''; $errorText=''; $status='ERROR'
    try {
        $inputData = Make-Input $case.subject.username $case.subject.role $case.subject.unit $case.subject.task $case.device $case.location $case.resource $case.subject.auth_level
        $body = @{input=$inputData} | ConvertTo-Json -Depth 12 -Compress
        $response = Invoke-RestMethod -Method Post -Uri "$OpaUrl/v1/data/zerotrust/authz/decision" -ContentType 'application/json' -Body ([System.Text.Encoding]::UTF8.GetBytes($body)) -TimeoutSec 5
        if (-not $response.result -or -not $response.result.effect -or -not $response.result.reason_code) { throw 'OPA không trả về quyết định hợp lệ.' }
        $effect=[string]$response.result.effect; $reason=[string]$response.result.reason_code; $rule=[string]$response.result.rule_id
        $status = if ($effect -eq $case.effect -and $case.reasons -contains $reason -and (-not $case.rule_id -or $case.rule_id -eq $rule)) { 'PASS' } else { 'FAIL' }
    } catch { $errorText = $_.Exception.Message }
    $color = if ($status -eq 'PASS') { 'Green' } elseif ($status -eq 'FAIL') { 'Red' } else { 'Yellow' }
    Write-Host ("[{0}] {1}: {2} / {3}" -f $status,$case.id,$effect,$reason) -ForegroundColor $color
    if ($errorText) { Write-Host "       Lỗi: $errorText" }
    $results.Add([pscustomobject]@{id=$case.id;description=$case.description;expected_effect=$case.effect;expected_reasons=$case.reasons;expected_rule_id=$case.rule_id;status=$status;actual_effect=$effect;reason_code=$reason;rule_id=$rule;error=$errorText})
}
New-Item -ItemType Directory -Path $reportDir -Force | Out-Null
$report = [pscustomobject]@{created_at=(Get-Date).ToString('o');opa_url=$OpaUrl;scope='Kiểm thử chính sách OPA bằng dữ liệu mô phỏng; không xác thực thiết bị, đăng nhập, MFA, HTTPS hay giao diện đầu cuối.';passed=@($results | Where-Object status -eq 'PASS').Count;failed=@($results | Where-Object status -eq 'FAIL').Count;errors=@($results | Where-Object status -eq 'ERROR').Count;results=@($results)}
$jsonPath=Join-Path $reportDir "ket-qua-$timestamp.json"
$htmlPath=Join-Path $reportDir "ket-qua-$timestamp.html"
[System.IO.File]::WriteAllText($jsonPath, ($report | ConvertTo-Json -Depth 12), [System.Text.UTF8Encoding]::new($false))
function ConvertTo-HtmlText($s) { return [System.Net.WebUtility]::HtmlEncode([string]$s) }
$rows = foreach ($item in $results) { '<tr><td>{0}</td><td>{1}</td><td>{2} / {3}</td><td>{4} / {5}<br>{6}</td><td>{7}</td></tr>' -f (ConvertTo-HtmlText $item.id),(ConvertTo-HtmlText $item.description),(ConvertTo-HtmlText $item.expected_effect),(ConvertTo-HtmlText ($item.expected_reasons -join ', ')),(ConvertTo-HtmlText $item.actual_effect),(ConvertTo-HtmlText $item.reason_code),(ConvertTo-HtmlText $item.error),(ConvertTo-HtmlText $item.status) }
$html = '<!doctype html><html lang="vi"><head><meta charset="utf-8"><title>Báo cáo kiểm thử ZTAS</title><style>body{font:16px Arial;max-width:1100px;margin:40px auto;color:#172437;padding:0 20px}table{border-collapse:collapse;width:100%}td,th{border:1px solid #aab8ca;padding:10px;text-align:left;vertical-align:top}th{background:#e7eff9}h1{color:#173b66}</style></head><body><h1>Báo cáo kiểm thử chính sách ZTAS</h1><p>Thời gian: '+(ConvertTo-HtmlText $report.created_at)+'<br>OPA: '+(ConvertTo-HtmlText $OpaUrl)+'</p><p>Đạt: '+$report.passed+' · Không đạt: '+$report.failed+' · Lỗi: '+$report.errors+'</p><p>'+ (ConvertTo-HtmlText $report.scope) +'</p><table><thead><tr><th>Ca</th><th>Kịch bản</th><th>Dự kiến</th><th>Thực tế / lỗi</th><th>Kết quả</th></tr></thead><tbody>'+($rows -join "`n")+'</tbody></table><p>Chú ý: Dữ liệu gửi vào là giả lập. Ca 1, 2, 4, 5 phụ thuộc thiết bị admin-console và chính sách tài liệu hiện tại của OPA.</p></body></html>'
[System.IO.File]::WriteAllText($htmlPath, $html, [System.Text.UTF8Encoding]::new($false))
Write-Host "`nBáo cáo: $htmlPath"
if (-not $NoOpen) { try { Start-Process -FilePath $htmlPath } catch { Write-Host 'Hãy mở tệp báo cáo HTML trong thư mục Bao-cao.' } }
if ($report.failed -or $report.errors) { exit 1 }
