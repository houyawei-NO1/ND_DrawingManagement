# 以管理员身份运行：把安装包数据目录里的 PC exe 和 version.txt 安装到 D 盘目录
# 右键本文件 → 「使用 PowerShell 运行」，若弹出 UAC 请点「是」

$ErrorActionPreference = 'Stop'

# 自动提权
$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    $arg = '-NoProfile -ExecutionPolicy Bypass -File "{0}"' -f $PSCommandPath
    Start-Process -FilePath 'powershell.exe' -ArgumentList $arg -Verb RunAs | Out-Null
    Write-Host 'Requested admin. Please click Yes in the UAC prompt.'
    exit 0
}

$srcDir = 'E:\HouYawei\01.QTProject\ND_DrawingManagement\ND_DrawingManagement_PC\installer\packages\com.nd.ndmpc\data'
$dstDir = 'D:\Program Files\ND_DrawingManagement_PC'

# 结束正在运行的旧客户端，否则 exe 被占用无法覆盖
Get-Process ND_DrawingManagement_PC -ErrorAction SilentlyContinue | ForEach-Object {
    Write-Host ("结束旧进程 PID=" + $_.Id)
    Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue
}
Start-Sleep -Milliseconds 800

foreach ($name in @('ND_DrawingManagement_PC.exe', 'version.txt')) {
    $s = Join-Path $srcDir $name
    $d = Join-Path $dstDir $name
    if (-not (Test-Path -LiteralPath $s)) { throw "缺少源文件: $s" }
    Copy-Item -LiteralPath $s -Destination $d -Force
    $f = Get-Item -LiteralPath $d
    Write-Host ("已更新: {0}  {1} 字节  {2}" -f $d, $f.Length, $f.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))
}

Write-Host ''
Write-Host '完成。现在启动 D:\Program Files\ND_DrawingManagement_PC\ND_DrawingManagement_PC.exe，'
Write-Host '界面版本号应显示 2026-11-29，点「设置」无需登录即可进入改服务器 IP。'
Read-Host '按回车键关闭'
