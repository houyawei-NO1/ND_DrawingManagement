param(
    [string]$AutoItDir = 'D:\Program Files (x86)\AutoIt3',
    [switch]$SkipCheck
)

$ErrorActionPreference = 'Stop'

$deviceDir   = $PSScriptRoot
$projectRoot = Split-Path -Parent $deviceDir
$source      = Join-Path $deviceDir 'CutDevice.au3'
$icon        = Join-Path $projectRoot 'ND_DrawingManagement_PC\logo.ico'
$au3check    = Join-Path $AutoItDir 'Au3Check.exe'
$aut2exeX86  = Join-Path $AutoItDir 'Aut2Exe\Aut2exe.exe'

# 只编 32 位一套包：AutoIt 3.3.16.1 是最后支持 Windows XP 的版本，
# 3.3.18 起最低 Win7，编出的 exe 在 XP 上报 SleepConditionVariableSRW 缺失。
# 这套 x86 包在 Win10 x64 上通过 WoW64 正常运行，XP / Win10 共用。
foreach ($tool in @($source, $icon, $au3check, $aut2exeX86)) {
    if (-not (Test-Path -LiteralPath $tool)) {
        throw "Missing file or tool: $tool"
    }
}

$verMatch = Select-String -Path $source -Pattern '^\s*Global\s+\$gAppVerBase\s*=\s*"([^"]+)"'
if (-not $verMatch) {
    throw 'Cannot read $gAppVerBase from CutDevice.au3'
}
$baseVer = $verMatch.Matches[0].Groups[1].Value
# 版本号就是日期 yyyyMMdd，不再带 -bXX；同一天重编直接覆盖同名包
if ($baseVer -notmatch '^\d{8}$') {
    throw "Version must be yyyyMMdd, got: $baseVer"
}

if (-not $SkipCheck) {
    & $au3check -q $source
    if ($LASTEXITCODE -ne 0) {
        throw "Au3Check failed with exit code $LASTEXITCODE"
    }
}

Write-Host "Base version: $baseVer"
Write-Host "Icon: $icon"

# 中文包名与 PC 端上传校验共用同一条规则：<yyyyMMdd>-x86.exe 结尾
$arch = 'x86'
$out = Join-Path $deviceDir ("下线机设备{0}-{1}.exe" -f $baseVer, $arch)
if (Test-Path -LiteralPath $out) {
    Remove-Item -LiteralPath $out -Force
}

# Aut2Exe 附加图标时会把临时 exe 写到 %LOCALAPPDATA%\Autouit\v3\Aut2Exe，
# 该目录若不存在会报 "Unable to add resources" / exit 0 但输出文件缺失。
# 先确保目录存在，避免换机器/清理临时目录后打包失败。
$aut2Temp = Join-Path $env:LOCALAPPDATA 'Autouit\v3\Aut2Exe'
if (-not (Test-Path -LiteralPath $aut2Temp)) {
    New-Item -ItemType Directory -Path $aut2Temp -Force | Out-Null
    Write-Host "Created Aut2Exe temp dir: $aut2Temp"
}

$argLine = '/in "{0}" /out "{1}" /icon "{2}" /nopack' -f $source, $out, $icon
$proc = Start-Process -FilePath $aut2exeX86 -ArgumentList $argLine -Wait -PassThru
Start-Sleep -Milliseconds 500
if ($proc.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $out)) {
    throw "Compile $arch failed (exit $($proc.ExitCode), output missing)"
}

$fi = Get-Item -LiteralPath $out
Write-Host ("Built {0}  {1:N0} bytes" -f $fi.Name, $fi.Length)

Write-Host 'Done. Single x86 package for both WinXP and Win10 machines.'
