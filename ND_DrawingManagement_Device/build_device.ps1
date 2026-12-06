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
# 文件名用 Unicode 码点拼接：PowerShell 5.1 按 ANSI 读 UTF-8 脚本时中文字面量会乱码，
# 导致 Aut2Exe 退出 0 但输出文件名错误（表现为「output missing」）。
$arch = 'x86'
$cnPrefix = -join ([char]0x4E0B, [char]0x7EBF, [char]0x673A, [char]0x8BBE, [char]0x5907)
$out = Join-Path $deviceDir ("{0}{1}-{2}.exe" -f $cnPrefix, $baseVer, $arch)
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

# 用 & 直接调用而非 Start-Process -ArgumentList：中文输出路径经 ArgumentList 拼接后
# 引号会被错误拆分，Aut2Exe 退出 0 却不写文件。直接调用能正确传递 Unicode 路径。
# Aut2Exe 是 GUI 子系统程序，& 调用后 $LASTEXITCODE 可能为空/不可靠；
# 以输出文件是否真实落盘为准（脚本原有注释里说的异步落盘也靠这里的等待兜底）。
& $aut2exeX86 /in $source /out $out /icon $icon /nopack
# Aut2Exe 异步落盘：轮询最多 15 秒等文件出现且大小稳定
for ($i = 0; $i -lt 30; $i++) {
    if (Test-Path -LiteralPath $out) {
        $s1 = (Get-Item -LiteralPath $out).Length
        Start-Sleep -Milliseconds 200
        $s2 = (Get-Item -LiteralPath $out).Length
        if ($s1 -gt 0 -and $s1 -eq $s2) { break }
    }
    Start-Sleep -Milliseconds 300
}
if (-not (Test-Path -LiteralPath $out)) {
    throw "Compile $arch failed: output file missing"
}

$fi = Get-Item -LiteralPath $out
Write-Host ("Built {0}  {1:N0} bytes" -f $fi.Name, $fi.Length)

Write-Host 'Done. Single x86 package for both WinXP and Win10 machines.'
