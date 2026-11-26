; 下线机设备端 - DL-720C 标签打印
; 默认按 40x100mm、TSPL 指令生成标签；字体/间距可在配置里调整。
; 修复记录：
;   v3 - 标签行1~5标题列压缩、内容列加宽；「截面积」改「截面」、「机台号」改「机台」
;      - 所有标签文字最小字号提升到 24；线号优先 32、放不下用 24，不再降到 16/12
;      - 内容位置不够时保持 24 号全量打印，不再截断或缩成小字
;   v2 - DOCINFOW 补全 dwMode/dwJobId，StartDocPrinterW cbDocInfo 用真实结构大小
;      - OpenPrinter 失败自动回退默认打印机
;      - _PrintDebug 输出详细日志便于排查

Func _TsplEscape($s)
    $s = StringReplace($s, "\", "\\")
    $s = StringReplace($s, '"', '\"')
    Return $s
EndFunc

Func _TsplText($iX, $iY, $sText, $sFont = "", $iScale = 1)
    If $sFont = "" Then $sFont = $gLabelFont
    If $iScale < 1 Then $iScale = 1
    ; TSPL TEXT 第 5/6 参数是横向/纵向放大倍数，用 24 号字放大比依赖 TSS32 字体名更通用
    Return 'TEXT ' & $iX & ',' & $iY & ',"' & $sFont & '",0,' & $iScale & ',' & $iScale & ',"' & _TsplEscape($sText) & '"' & @LF
EndFunc

; 从字体名推断点阵尺寸（TSS24.BF2 → 24）
Func _FontSizeOf($sFont)
    If StringInStr($sFont, "12") > 0 Then Return 12
    If StringInStr($sFont, "16") > 0 Then Return 16
    If StringInStr($sFont, "32") > 0 Then Return 32
    Return 24
EndFunc

; 估算文字像素宽度：汉字 = 全高，ASCII = 半高
Func _TextWidthPx($s, $iSize)
    Local $w = 0, $iCh
    For $i = 1 To StringLen($s)
        $iCh = AscW(StringMid($s, $i, 1))
        If $iCh < 0 Then $iCh += 65536
        If $iCh > 127 Then
            $w += $iSize
        Else
            $w += Round($iSize / 2)
        EndIf
    Next
    Return $w
EndFunc

; 按宽度截断（放不下时丢弃尾部字符）
Func _TruncToWidth($s, $iSize, $iMax)
    If _TextWidthPx($s, $iSize) <= $iMax Then Return $s
    Local $r = ""
    For $i = 1 To StringLen($s)
        If _TextWidthPx($r & StringMid($s, $i, 1), $iSize) > $iMax Then ExitLoop
        $r &= StringMid($s, $i, 1)
    Next
    Return $r
EndFunc

; 标签字体下限：配置字体小于 24 号时统一回退到 TSS24.BF2
Func _LabelFontMin24()
    Local $iSize = _FontSizeOf($gLabelFont)
    If $iSize >= 24 Then Return $gLabelFont
    Return "TSS24.BF2"
EndFunc

; 单元格文字：强制最小 24 号并居中；位置不足时保持 24 号全量打印，不再截断或降级
Func _TsplCell($x1, $x2, $yTop, $iRowH, $sText)
    Local $sFont = _LabelFontMin24()
    Local $iSize = _FontSizeOf($sFont)
    Local $x = $x1 + Int(($x2 - $x1 - _TextWidthPx($sText, $iSize)) / 2)
    If $x < $x1 + 2 Then $x = $x1 + 2
    Local $y = $yTop + Int(($iRowH - $iSize) / 2)
    If $y < $yTop + 1 Then $y = $yTop + 1
    Return _TsplText($x, $y, $sText, $sFont)
EndFunc

; 单元格文字（大字优先）：32→24；24 放不下也保持 24 号全量打印，不再降到 16/12
Func _TsplCellBig($x1, $x2, $yTop, $iRowH, $sText)
    Local $avail = $x2 - $x1 - 4
    Local $sFont = "TSS24.BF2", $iSize = 24
    If _TextWidthPx($sText, 32) <= $avail Then
        $sFont = "TSS32.BF2"
        $iSize = 32
    EndIf
    Local $x = $x1 + Int(($x2 - $x1 - _TextWidthPx($sText, $iSize)) / 2)
    If $x < $x1 + 2 Then $x = $x1 + 2
    Local $y = $yTop + Int(($iRowH - $iSize) / 2)
    If $y < $yTop + 1 Then $y = $yTop + 1
    Return _TsplText($x, $y, $sText, $sFont)
EndFunc

; 单元格两行文字（表格里的"左压前作业"等长标签）
Func _TsplCellTwoLine($x1, $x2, $yTop, $s1, $s2)
    Local $s = "", $sFont = _LabelFontMin24()
    Local $iSize = _FontSizeOf($sFont)
    Local $x1p = $x1 + Int(($x2 - $x1 - _TextWidthPx($s1, $iSize)) / 2)
    Local $x2p = $x1 + Int(($x2 - $x1 - _TextWidthPx($s2, $iSize)) / 2)
    If $x1p < $x1 + 2 Then $x1p = $x1 + 2
    If $x2p < $x1 + 2 Then $x2p = $x1 + 2
    $s &= _TsplText($x1p, $yTop + 2, $s1, $sFont)
    $s &= _TsplText($x2p, $yTop + 26, $s2, $sFont)
    Return $s
EndFunc

; 按可用宽度把长文本拆行（汉字按字号、ASCII 按半宽估算），返回实际行数
Func _SplitToLines($sText, $iSize, $avail, ByRef $aOut, $iMaxLines = 3)
    If $iMaxLines < 1 Then $iMaxLines = 1
    Local $n = 0, $i, $c
    Local $sRest = $sText
    ReDim $aOut[$iMaxLines]
    While $n < $iMaxLines And StringLen($sRest) > 0
        Local $sLine = ""
        For $i = 1 To StringLen($sRest)
            $c = StringMid($sRest, $i, 1)
            If StringLen($sLine) > 0 And _TextWidthPx($sLine & $c, $iSize) > $avail Then ExitLoop
            $sLine &= $c
        Next
        If $sLine = "" Then $sLine = StringLeft($sRest, 1)
        $aOut[$n] = $sLine
        $n += 1
        $sRest = StringMid($sRest, StringLen($sLine) + 1)
    WEnd
    Return $n
EndFunc

; 压前作业行高：基础 52；最小 24 号字放不下时按行数加高（每行 26 dots）
Func _WorkRowHeight($sText, $avail)
    Local $iBase = 52
    Local $sFont = _LabelFontMin24()
    Local $iSize = _FontSizeOf($sFont)
    If _TextWidthPx($sText, $iSize) <= $avail Then Return $iBase
    Local $aLines[3]
    Local $n = _SplitToLines($sText, $iSize, $avail, $aLines)
    If $n < 1 Then $n = 1
    Return $iBase + ($n - 1) * 26
EndFunc

; 端子值需要的行数（最多 3 行），用于提前决定行6/7高度
Func _TerminalWrapLines($sText, $avail)
    Local $sFont = _LabelFontMin24()
    Local $iSize = _FontSizeOf($sFont)
    If _TextWidthPx($sText, $iSize) <= $avail Then Return 1
    Local $aLines[3]
    Local $n = _SplitToLines($sText, $iSize, $avail, $aLines, 3)
    If $n < 1 Then $n = 1
    Return $n
EndFunc

; 跨列单元格：文字过长时按最小 24 号字换行显示并垂直居中（配合调用方设置行高）
Func _TsplCellWrapped($x1, $x2, $yTop, $iRowH, $sText, $iMaxLines = 3)
    Local $avail = $x2 - $x1 - 8
    Local $sFont = _LabelFontMin24()
    Local $iSize = _FontSizeOf($sFont)
    If _TextWidthPx($sText, $iSize) <= $avail Then
        Return _TsplCell($x1, $x2, $yTop, $iRowH, $sText)
    EndIf
    Local $aLines[$iMaxLines]
    Local $n = _SplitToLines($sText, $iSize, $avail, $aLines, $iMaxLines)
    If $n < 1 Then $n = 1
    Local $gap = 26
    Local $y = $yTop + Int(($iRowH - $n * $gap) / 2)
    If $y < $yTop + 2 Then $y = $yTop + 2
    Local $s = "", $i, $x
    For $i = 0 To $n - 1
        $x = $x1 + Int(($x2 - $x1 - _TextWidthPx($aLines[$i], $iSize)) / 2)
        If $x < $x1 + 2 Then $x = $x1 + 2
        $s &= _TsplText($x, $y + $i * $gap, $aLines[$i], $sFont)
    Next
    Return $s
EndFunc

; 标签版式：带边框的表格（40mm 宽 = 320 dots @203dpi）
; ┌─────────────────────────┐
; │ 型号  ND-HY-FT-F008…     │  行0
; │ 序号 │ 68 │ 机台 │ 0    │
; │ 材质 │ …  │ 数量 │ …    │
; │ 截面 │ …  │ 颜色 │ …    │
; │ 线号 │ …  │ 长度 │ …    │
; │ 左剥皮│ … │ 右剥皮│ …   │
; │ 左端子 │ …（跨列）        │  行6
; │ 右端子 │ …（跨列）        │  行7
; ├─────────────────────────┤
; │        （空行）           │  行8：368..432，中心 400 = 纸张正中折叠线
; ├─────────────────────────┤
; │ 左压前 │ …（跨列，可加高） │  行9
; │ 右压前 │ …（跨列，可加高） │  行10
; │ 批次号 │ …（跨列）        │  行11
; │ 下线时间│ …（跨列）        │  行12
; │ 操作员 │ …（跨列）        │  行13
; ├─────────────────────────┤
; │      （底部大空框）        │  表格底边..792，高度随压前行弹性变化
; └─────────────────────────┘
Func _BuildLabel($aTask, $iCurrent, $iTotal, $iCopies = -1)
    If $iCopies < 1 Then $iCopies = $gCopies
    Local $s = ""
    $s &= 'SIZE ' & $gPaperW & ' mm,' & $gPaperH & ' mm' & @LF
    $s &= 'GAP ' & $gGap & ' mm,0 mm' & @LF
    $s &= 'DIRECTION 1' & @LF
    $s &= 'CLS' & @LF

    ; 列边界：L(左) B(值列1末) R(右)；A/C 用于下半部分和默认列
    ; 行1~4 用更窄的标题列（60/50 dots），把空间让给内容值；
    ; 行5 标题仍是三字，只小幅收窄，确保 24 号字完整显示；
    ; 下半部分 A 放宽到 108，保证「下线时间」等四字标题也能用 24 号完整打印。
    Local $L = 8, $A = 108, $B = 176, $C = 256, $R = 312
    Local $A_TIGHT = 68, $C_TIGHT = 226
    Local $A_STRIP = 84, $C_STRIP = 252

    ; ---- 行位置表 ----
    ; 关键：纸张 100mm × 8 dots/mm = 800 dots，折叠线在正中 y=400
    ; 上半区仍占 360 dots（8..368）+ 空行 64（368..432，中心 400）固定不动：
    ;   行0~5 单行内容，压缩到 42/43，腾出 14 dots；
    ;   行6/7 左/右端子各 52 dots，刚好显示两行 24 号字；
    ;   总高度 (42+42+43*4)+(52*2)=360，空白行高度与中心位置都不变。
    ; 下半区：行9/10 压前作业按文字长度加高，行11~13 各 52；
    ; 底部大空框 = 792 - 表格底边，随压前行高度弹性收缩（最少留 40）
    Local $aTop[14], $aH[14]
    Local $aHeadH[8] = [42, 42, 43, 43, 43, 43, 52, 52]
    Local $yy = 8
    Local $i
    For $i = 0 To 7
        $aTop[$i] = $yy
        $aH[$i] = $aHeadH[$i]
        $yy += $aHeadH[$i]
    Next
    $aTop[8] = $yy                       ; 仍是 368
    $aH[8] = 64                          ; 368..432 → 中心 400（纸张正中）
    $yy += 64

    Local $avail = $R - $A - 8           ; 压前作业跨列可用宽度 196
    Local $extraL = _WorkRowHeight($aTask[$T_WORK_L], $avail) - 52
    Local $extraR = _WorkRowHeight($aTask[$T_WORK_R], $avail) - 52
    If $extraL < 0 Then $extraL = 0
    If $extraR < 0 Then $extraR = 0
    If $extraL + $extraR > 60 Then       ; 基础底边 692，最多加 60 → 底部框仍 >= 40
        Local $scale = 60 / ($extraL + $extraR)
        $extraL = Int($extraL * $scale)
        $extraR = 60 - $extraL
    EndIf
    $aH[9] = 52 + $extraL
    $aH[10] = 52 + $extraR
    For $i = 11 To 13
        $aH[$i] = 52
    Next
    For $i = 9 To 13
        $aTop[$i] = $yy
        $yy += $aH[$i]
    Next
    Local $BOT = $yy                     ; 692 + 压前加高（表格底边）
    Local $BIGBOT = 792                  ; 底部大空框下边（100mm = 800 dots）

    ; 外框（一直画到底部大空框）
    $s &= 'BOX ' & $L & ',' & $aTop[0] & ',' & $R & ',' & $BIGBOT & ',2' & @LF

    ; 横线：每行上边 + 表格底边
    For $i = 1 To 13
        $s &= 'BAR ' & $L & ',' & $aTop[$i] & ',' & ($R - $L) & ',2' & @LF
    Next
    $s &= 'BAR ' & $L & ',' & $BOT & ',' & ($R - $L) & ',2' & @LF

    ; 竖线：第 1 列分隔（空行、型号行不画）；第 2/3 列分隔只在双列行（1~5 行）有
    ; 行1~4 的标题列比行5/下半部分更窄，所以这里逐行取对应边界。
    For $i = 0 To 13
        If $i = 8 Or $i = 0 Then ContinueLoop
        Local $rowA = $A
        If $i >= 1 And $i <= 4 Then $rowA = $A_TIGHT
        If $i = 5 Then $rowA = $A_STRIP
        $s &= 'BAR ' & $rowA & ',' & $aTop[$i] & ',2,' & $aH[$i] & @LF
        If $i >= 1 And $i <= 5 Then
            Local $rowC = $C_TIGHT
            If $i = 5 Then $rowC = $C_STRIP
            $s &= 'BAR ' & $B & ',' & $aTop[$i] & ',2,' & $aH[$i] & @LF
            $s &= 'BAR ' & $rowC & ',' & $aTop[$i] & ',2,' & $aH[$i] & @LF
        EndIf
    Next

    ; ---- 行0：型号（小标签在上，值跨整行；强制最小 24 号，长型号不降级、不截断）----
    Local $sModel = $aTask[$T_BATCH]
    $sModel = StringReplace($sModel, "（", "(")   ; 全角括号转半角，省约 24 dots
    $sModel = StringReplace($sModel, "）", ")")
    Local $sModelFont = _LabelFontMin24()
    Local $iModelSize = _FontSizeOf($sModelFont)
    Local $txtModel = $sModel
    Local $xModel = $L + Int(($R - $L - _TextWidthPx($txtModel, $iModelSize)) / 2)
    If $xModel < $L + 2 Then $xModel = $L + 2
    Local $yModel = $aTop[0] + Int(($aH[0] - $iModelSize) / 2)
    If $yModel < $aTop[0] + 2 Then $yModel = $aTop[0] + 2
    $s &= _TsplText($xModel, $yModel, $txtModel, $sModelFont)

    ; ---- 行1：序号 / 机台 ----
    $s &= _TsplCell($L, $A_TIGHT, $aTop[1], $aH[1], '序号')
    $s &= _TsplCell($A_TIGHT, $B, $aTop[1], $aH[1], $aTask[$T_SEQ])
    $s &= _TsplCell($B, $C_TIGHT, $aTop[1], $aH[1], '机台')
    $s &= _TsplCell($C_TIGHT, $R, $aTop[1], $aH[1], String($gMachineNo))

    ; ---- 行2：材质 / 数量 ----
    $s &= _TsplCell($L, $A_TIGHT, $aTop[2], $aH[2], '材质')
    $s &= _TsplCell($A_TIGHT, $B, $aTop[2], $aH[2], $aTask[$T_MATERIAL])
    $s &= _TsplCell($B, $C_TIGHT, $aTop[2], $aH[2], '数量')
    $s &= _TsplCell($C_TIGHT, $R, $aTop[2], $aH[2], $iCurrent & '/' & $iTotal)

    ; ---- 行3：截面 / 颜色 ----
    $s &= _TsplCell($L, $A_TIGHT, $aTop[3], $aH[3], '截面')
    $s &= _TsplCell($A_TIGHT, $B, $aTop[3], $aH[3], $aTask[$T_SECTION])
    $s &= _TsplCell($B, $C_TIGHT, $aTop[3], $aH[3], '颜色')
    $s &= _TsplCell($C_TIGHT, $R, $aTop[3], $aH[3], $aTask[$T_COLOR])

    ; ---- 行4：线号 / 长度 ----
    $s &= _TsplCell($L, $A_TIGHT, $aTop[4], $aH[4], '线号')
    $s &= _TsplCellBig($A_TIGHT, $B, $aTop[4], $aH[4], $aTask[$T_CIRCUIT])
    $s &= _TsplCell($B, $C_TIGHT, $aTop[4], $aH[4], '长度')
    $s &= _TsplCell($C_TIGHT, $R, $aTop[4], $aH[4], $aTask[$T_LENGTH])

    ; ---- 行5：左剥皮 / 右剥皮（三字标题保留原可读宽度，内容列略加宽）----
    $s &= _TsplCell($L, $A_STRIP, $aTop[5], $aH[5], '左剥皮')
    $s &= _TsplCell($A_STRIP, $B, $aTop[5], $aH[5], $aTask[$T_STRIP_L])
    $s &= _TsplCell($B, $C_STRIP, $aTop[5], $aH[5], '右剥皮')
    $s &= _TsplCell($C_STRIP, $R, $aTop[5], $aH[5], $aTask[$T_STRIP_R])

    ; ---- 行6：左端子（跨列，最多两行 24 号字）----
    $s &= _TsplCell($L, $A, $aTop[6], $aH[6], '左端子')
    $s &= _TsplCellWrapped($A, $R, $aTop[6], $aH[6], $aTask[$T_TERM_L], 2)

    ; ---- 行7：右端子（跨列，最多两行 24 号字）----
    $s &= _TsplCell($L, $A, $aTop[7], $aH[7], '右端子')
    $s &= _TsplCellWrapped($A, $R, $aTop[7], $aH[7], $aTask[$T_TERM_R], 2)

    ; ---- 行8：空行（纸张正中折叠区，无竖线、无文字）----

    ; ---- 行9：左压前作业（标签两行，值跨列、过长自动换行加高）----
    $s &= _TsplCellTwoLine($L, $A, $aTop[9], '左压前', '作业')
    $s &= _TsplCellWrapped($A, $R, $aTop[9], $aH[9], $aTask[$T_WORK_L])

    ; ---- 行10：右压前作业 ----
    $s &= _TsplCellTwoLine($L, $A, $aTop[10], '右压前', '作业')
    $s &= _TsplCellWrapped($A, $R, $aTop[10], $aH[10], $aTask[$T_WORK_R])

    ; ---- 行11：批次号（跨列）----
    $s &= _TsplCell($L, $A, $aTop[11], $aH[11], '批次号')
    $s &= _TsplCell($A, $R, $aTop[11], $aH[11], $aTask[$T_BATCHNO])

    ; ---- 行12：下线时间（打印当时的日期时间）----
    $s &= _TsplCell($L, $A, $aTop[12], $aH[12], '下线时间')
    $s &= _TsplCell($A, $R, $aTop[12], $aH[12], @YEAR & '-' & @MON & '-' & @MDAY & ' ' & @HOUR & ':' & @MIN)

    ; ---- 行13：操作员 ----
    Local $sOper = $aTask[$T_OPERATOR]
    If $sOper = "" Then $sOper = $gOperator
    $s &= _TsplCell($L, $A, $aTop[13], $aH[13], '操作员')
    $s &= _TsplCell($A, $R, $aTop[13], $aH[13], $sOper)

    $s &= 'PRINT ' & $iCopies & ',1' & @LF
    Return $s
EndFunc

; 列出系统所有打印机 —— 用 WMI Win32_Printer，最简单可靠
; 返回一维数组，$ret[0]=数量，$ret[1..N]=打印机名称
Func _ListPrinters()
    Local $aResult[1] = [0]
    Local $objSWbemServices = ObjGet("winmgmts:\root\cimv2")
    If Not IsObj($objSWbemServices) Then Return $aResult
    Local $colPrinters = $objSWbemServices.ExecQuery("SELECT Name FROM Win32_Printer")
    If Not IsObj($colPrinters) Then Return $aResult
    Local $n = $colPrinters.Count
    If $n = 0 Then Return $aResult
    ReDim $aResult[$n + 1]
    $aResult[0] = $n
    Local $i = 1
    For $obj In $colPrinters
        $aResult[$i] = $obj.Name
        $i += 1
    Next
    Return $aResult
EndFunc

; 辅助：用 DllStruct 正确调用 OpenPrinterW（AutoIt 的 ptr* ByRef 不工作！）
; 把 DllStruct 的内存地址传给 API，再从 DllStruct 读回句柄
Func _OpenPrinterByName($sName)
    Local $tH = DllStructCreate("ptr")
    Local $a = DllCall("winspool.drv", "int", "OpenPrinterW", _
        "wstr", $sName, _
        "ptr",  DllStructGetPtr($tH), _
        "ptr",  0)
    If @error Or $a[0] = 0 Then Return 0
    Return DllStructGetData($tH, 1)
EndFunc

Func _OpenPrinterDefault()
    Local $tH = DllStructCreate("ptr")
    Local $a = DllCall("winspool.drv", "int", "OpenPrinterW", _
        "ptr",  0, _
        "ptr",  DllStructGetPtr($tH), _
        "ptr",  0)
    If @error Or $a[0] = 0 Then Return 0
    Return DllStructGetData($tH, 1)
EndFunc

; 把配置里的打印机名解析成系统真实打印机名：
; 精确 → 忽略大小写 → 去空格/横线后包含匹配（配置 "DL-720C"，实际 "Deli DL-720C" 也能命中）
; 返回 "" 表示用系统默认打印机
Func _ResolvePrinterName($sName)
    If $sName = "" Or $sName = "*" Or $sName = "<默认打印机>*" Then Return ""
    Local $a = _ListPrinters()
    If Not IsArray($a) Or UBound($a) < 2 Or $a[0] < 1 Then Return $sName
    For $i = 1 To $a[0]
        If $a[$i] = $sName Then Return $sName
    Next
    For $i = 1 To $a[0]
        If StringLower($a[$i]) = StringLower($sName) Then Return $a[$i]
    Next
    Local $sKey = StringLower(StringRegExpReplace($sName, "[\s_\-]", ""))
    If $sKey = "" Then Return $sName
    For $i = 1 To $a[0]
        Local $sCand = StringLower(StringRegExpReplace($a[$i], "[\s_\-]", ""))
        If StringInStr($sCand, $sKey) > 0 Then Return $a[$i]
    Next
    Return $sName
EndFunc

; 核心：用 Win32 RAW 打印 API 直接把 TSPL 指令送给打印机
; $sPrinter = "" / "*" / "<默认打印机>*" → 都用系统默认打印机
Func _RawPrint($sPrinter, $sData)
    Local $sName = _ResolvePrinterName($sPrinter)
    ; 配置名与实际打印机名不一致（如少写了品牌前缀）：用真实名打印并回写配置，避免每次都退回默认打印机
    If $sPrinter <> "" And $sPrinter <> "*" And $sPrinter <> "<默认打印机>*" _
            And $sName <> "" And $sName <> $sPrinter Then
        _LogLine("打印机名匹配：配置 '" & $sPrinter & "' → 实际 '" & $sName & "'（已写回配置）")
        $gPrinterName = $sName
        IniWrite($gConfigPath, "printer", "name", $sName)
    EndIf
    If $sName = "<默认打印机>*" Then $sName = ""
    Local $hPrinter = 0
    If $sName <> "" And $sName <> "*" Then
        $hPrinter = _OpenPrinterByName($sName)
    EndIf
    If $hPrinter = 0 Then
        $hPrinter = _OpenPrinterDefault()
        If $hPrinter = 0 Then
            Return _PrintViaFallback($sData, $sName)
        EndIf
        $sName = "<默认打印机>"
    EndIf
    _LogLine("OpenPrinterW 成功: hPrinter=" & $hPrinter & "  目标=" & $sName)

    ; ====== StartDocPrinterW ======
    ; 关键：第 2 个参数是 Level（1 或 2），不是结构字节数！
    ; Level=1 → DOC_INFO_1 { pDocName, pOutputFile, pDatatype } 共 3 个指针
    Local $tDocName = DllStructCreate("wchar[128]")
    DllStructSetData($tDocName, 1, "CutDevice Label")
    Local $tDataType = DllStructCreate("wchar[32]")
    DllStructSetData($tDataType, 1, "RAW")

    ; --- 尝试 A: Level=1 + datatype "RAW" ---
    Local $tDI1 = DllStructCreate("ptr;ptr;ptr")
    DllStructSetData($tDI1, 1, DllStructGetPtr($tDocName))
    DllStructSetData($tDI1, 2, 0)
    DllStructSetData($tDI1, 3, DllStructGetPtr($tDataType))
    DllCall("kernel32.dll", "int", "SetLastError", "dword", 0)
    Local $aStart = DllCall("winspool.drv", "dword", "StartDocPrinterW", _
        "ptr", $hPrinter, "dword", 1, "ptr", DllStructGetPtr($tDI1))
    Local $errStart = DllCall("kernel32.dll", "dword", "GetLastError")
    _LogLine("StartDocPrinterW[Level1,RAW] 返回=" & $aStart[0] & " err=" & $errStart[0])

    ; --- 尝试 B: Level=1 + datatype NULL（让驱动自选）---
    If @error Or $aStart[0] = 0 Then
        DllStructSetData($tDI1, 3, 0)
        DllCall("kernel32.dll", "int", "SetLastError", "dword", 0)
        $aStart = DllCall("winspool.drv", "dword", "StartDocPrinterW", _
            "ptr", $hPrinter, "dword", 1, "ptr", DllStructGetPtr($tDI1))
        $errStart = DllCall("kernel32.dll", "dword", "GetLastError")
        _LogLine("StartDocPrinterW[Level1,NULL] 返回=" & $aStart[0] & " err=" & $errStart[0])
    EndIf

    ; --- 尝试 C: Level=2 → DOC_INFO_2 { ..., dwMode, dwJobId } ---
    If @error Or $aStart[0] = 0 Then
        Local $tDI2 = DllStructCreate("ptr;ptr;ptr;dword;dword")
        DllStructSetData($tDI2, 1, DllStructGetPtr($tDocName))
        DllStructSetData($tDI2, 2, 0)
        DllStructSetData($tDI2, 3, DllStructGetPtr($tDataType))
        DllStructSetData($tDI2, 4, 1)
        DllStructSetData($tDI2, 5, 0)
        DllCall("kernel32.dll", "int", "SetLastError", "dword", 0)
        $aStart = DllCall("winspool.drv", "dword", "StartDocPrinterW", _
            "ptr", $hPrinter, "dword", 2, "ptr", DllStructGetPtr($tDI2))
        $errStart = DllCall("kernel32.dll", "dword", "GetLastError")
        _LogLine("StartDocPrinterW[Level2,RAW] 返回=" & $aStart[0] & " err=" & $errStart[0])
    EndIf

    If @error Or $aStart[0] = 0 Then
        ; XP 上常见：OpenPrinterW 成功但 StartDocPrinterW 报 err=6（句柄无效）、Level2 报 err=124
        ; 这类老驱动走 ANSI 通道（OpenPrinterA/StartDocPrinterA）通常可以直接打印
        DllCall("winspool.drv", "int", "ClosePrinter", "ptr", $hPrinter)
        _LogLine("StartDocPrinterW 全部失败，尝试 ANSI 通道（OpenPrinterA/StartDocPrinterA）")
        If _RawPrintAnsi($sName, $sData) Then Return True
        _LogLine("ANSI 通道失败 → Fallback")
        Return _PrintViaFallback($sData, $sName)
    EndIf
    Local $iDocId = $aStart[0]

    ; ====== WritePrinter ======
    DllCall("winspool.drv", "int", "StartPagePrinter", "ptr", $hPrinter)
    Local $bin = StringToBinary($sData, 0)
    Local $len = BinaryLen($bin)
    Local $buf = DllStructCreate("byte[" & $len & "]")
    DllStructSetData($buf, 1, $bin)
    Local $tWritten = DllStructCreate("dword")
    Local $aW = DllCall("winspool.drv", "int", "WritePrinter", _
        "ptr", $hPrinter, "ptr", DllStructGetPtr($buf), "dword", $len, "ptr", DllStructGetPtr($tWritten))
    Local $written = DllStructGetData($tWritten, 1)
    _LogLine("WritePrinter: 请求" & $len & " 字节，实际写入" & $written)

    DllCall("winspool.drv", "int", "EndPagePrinter", "ptr", $hPrinter)
    DllCall("winspool.drv", "int", "EndDocPrinter", "ptr", $hPrinter)
    DllCall("winspool.drv", "int", "ClosePrinter", "ptr", $hPrinter)

    If $written = 0 Then
        _LogLine("WritePrinter 写入 0 字节 → Fallback")
        Return _PrintViaFallback($sData, $sName)
    EndIf
    _LogLine("打印成功！目标=" & $sName & "  写入=" & $written & " 字节")
    Return True
EndFunc

; ========== ANSI 通道 RAW 打印（WinXP 老驱动兼容）==========
; 与 _RawPrint 相同的流程，只是全部用 A 版 API：OpenPrinterA / StartDocPrinterA(Level=1)
Func _RawPrintAnsi($sName, $sData)
    Local $tH = DllStructCreate("ptr")
    Local $a
    If $sName = "" Or $sName = "*" Or $sName = "<默认打印机>" Or $sName = "<默认打印机>*" Then
        $a = DllCall("winspool.drv", "int", "OpenPrinterA", _
            "ptr", 0, "ptr", DllStructGetPtr($tH), "ptr", 0)
    Else
        $a = DllCall("winspool.drv", "int", "OpenPrinterA", _
            "str", $sName, "ptr", DllStructGetPtr($tH), "ptr", 0)
    EndIf
    If @error Or $a[0] = 0 Then
        _LogLine("ANSI: OpenPrinterA 失败")
        Return False
    EndIf
    Local $hPrinter = DllStructGetData($tH, 1)

    Local $tDocName = DllStructCreate("char[64]")
    DllStructSetData($tDocName, 1, "CutDevice Label")
    Local $tDataType = DllStructCreate("char[8]")
    DllStructSetData($tDataType, 1, "RAW")
    Local $tDI = DllStructCreate("ptr;ptr;ptr")
    DllStructSetData($tDI, 1, DllStructGetPtr($tDocName))
    DllStructSetData($tDI, 2, 0)
    DllStructSetData($tDI, 3, DllStructGetPtr($tDataType))

    DllCall("kernel32.dll", "int", "SetLastError", "dword", 0)
    Local $aStart = DllCall("winspool.drv", "dword", "StartDocPrinterA", _
        "ptr", $hPrinter, "dword", 1, "ptr", DllStructGetPtr($tDI))
    Local $errStart = DllCall("kernel32.dll", "dword", "GetLastError")
    _LogLine("ANSI: StartDocPrinterA[Level1,RAW] 返回=" & $aStart[0] & " err=" & $errStart[0])
    If @error Or $aStart[0] = 0 Then
        DllCall("winspool.drv", "int", "ClosePrinter", "ptr", $hPrinter)
        Return False
    EndIf

    DllCall("winspool.drv", "int", "StartPagePrinter", "ptr", $hPrinter)
    Local $bin = StringToBinary($sData, 0)
    Local $len = BinaryLen($bin)
    Local $buf = DllStructCreate("byte[" & $len & "]")
    DllStructSetData($buf, 1, $bin)
    Local $tWritten = DllStructCreate("dword")
    DllCall("winspool.drv", "int", "WritePrinter", _
        "ptr", $hPrinter, "ptr", DllStructGetPtr($buf), "dword", $len, "ptr", DllStructGetPtr($tWritten))
    Local $written = DllStructGetData($tWritten, 1)
    DllCall("winspool.drv", "int", "EndPagePrinter", "ptr", $hPrinter)
    DllCall("winspool.drv", "int", "EndDocPrinter", "ptr", $hPrinter)
    DllCall("winspool.drv", "int", "ClosePrinter", "ptr", $hPrinter)
    _LogLine("ANSI: WritePrinter 请求" & $len & " 字节，实际写入" & $written)
    If $written > 0 Then
        _LogLine("打印成功（ANSI 通道）！目标=" & $sName & "  写入=" & $written & " 字节")
        Return True
    EndIf
    Return False
EndFunc

; ========== 终极 fallback：用 .NET (C# P/Invoke) 直接发 RAW 数据 ==========
; 生成 .ps1 脚本文件再执行，彻底规避 AutoIt 里的引号嵌套问题
; 支持未共享的本地 USB 打印机（不需要 \\localhost\ 共享）
Func _PrintViaFallback($sData, $sPrinterName)
    Local $tmp = @TempDir & "\cut_label_" & @AutoItPID & ".prn"
    Local $h = FileOpen($tmp, 18)   ; FO_BINARY + FO_CREATE
    If $h = -1 Then Return SetError(4, 0, False)
    FileWrite($h, $sData)
    FileClose($h)
    _LogLine("Fallback(.NET): 写入 " & $tmp & " 大小=" & FileGetSize($tmp))

    ; 确定目标打印机名
    Local $sPrn = $sPrinterName
    If $sPrn = "" Or $sPrn = "*" Or $sPrn = "<默认打印机>*" Or $sPrn = "<默认打印机>" Then
        $sPrn = _GetDefaultPrinterName()
    EndIf
    If $sPrn = "" Then
        _LogLine("Fallback(.NET): 无法确定打印机名，放弃")
        Return False
    EndIf
    _LogLine("Fallback(.NET): 目标打印机=" & $sPrn)

    ; WinXP 没有 PowerShell（日志里 'powershell' 不是内部或外部命令）：
    ; 直接改走 copy /b 到打印机共享名，不再生成 ps1 脚本
    If Not _HasPowerShell() Then
        _LogLine("本机无 PowerShell，改用 copy /b 通道")
        Return _PrintViaCopyRaw($tmp, $sPrn)
    EndIf

    ; 生成 ps1（用单引号字符串，内部双引号无需转义）
    Local $s = ""
    $s &= 'param([string]$PrinterName, [string]$FilePath)' & @CRLF
    $s &= 'Add-Type -TypeDefinition @"' & @CRLF
    $s &= 'using System;' & @CRLF
    $s &= 'using System.IO;' & @CRLF
    $s &= 'using System.Runtime.InteropServices;' & @CRLF
    $s &= 'public class RP {' & @CRLF
    $s &= ' [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)]' & @CRLF
    $s &= ' public struct DI { public string n; public string o; public string d; }' & @CRLF
    $s &= ' [DllImport("winspool.drv", CharSet=CharSet.Unicode, SetLastError=true)]' & @CRLF
    $s &= ' public static extern bool OpenPrinter(string s, out IntPtr h, IntPtr p);' & @CRLF
    $s &= ' [DllImport("winspool.drv", SetLastError=true)]' & @CRLF
    $s &= ' public static extern bool ClosePrinter(IntPtr h);' & @CRLF
    $s &= ' [DllImport("winspool.drv", CharSet=CharSet.Unicode, SetLastError=true)]' & @CRLF
    $s &= ' public static extern bool StartDocPrinter(IntPtr h, int l, ref DI di);' & @CRLF
    $s &= ' [DllImport("winspool.drv", SetLastError=true)]' & @CRLF
    $s &= ' public static extern bool EndDocPrinter(IntPtr h);' & @CRLF
    $s &= ' [DllImport("winspool.drv", SetLastError=true)]' & @CRLF
    $s &= ' public static extern bool StartPagePrinter(IntPtr h);' & @CRLF
    $s &= ' [DllImport("winspool.drv", SetLastError=true)]' & @CRLF
    $s &= ' public static extern bool EndPagePrinter(IntPtr h);' & @CRLF
    $s &= ' [DllImport("winspool.drv", SetLastError=true)]' & @CRLF
    $s &= ' public static extern bool WritePrinter(IntPtr h, IntPtr b, int c, out int w);' & @CRLF
    $s &= ' public static string Send(string printer, string file) {' & @CRLF
    $s &= '  IntPtr h;' & @CRLF
    $s &= '  if (!OpenPrinter(printer, out h, IntPtr.Zero)) return "OPEN_FAIL " + Marshal.GetLastWin32Error();' & @CRLF
    $s &= '  DI di = new DI(); di.n = "CutDevice Label"; di.d = "RAW";' & @CRLF
    $s &= '  if (!StartDocPrinter(h, 1, ref di)) { int e = Marshal.GetLastWin32Error(); ClosePrinter(h); return "STARTDOC_FAIL " + e; }' & @CRLF
    $s &= '  StartPagePrinter(h);' & @CRLF
    $s &= '  byte[] b = File.ReadAllBytes(file);' & @CRLF
    $s &= '  IntPtr p = Marshal.AllocCoTaskMem(b.Length);' & @CRLF
    $s &= '  Marshal.Copy(b, 0, p, b.Length);' & @CRLF
    $s &= '  int w;' & @CRLF
    $s &= '  bool ok = WritePrinter(h, p, b.Length, out w);' & @CRLF
    $s &= '  Marshal.FreeCoTaskMem(p);' & @CRLF
    $s &= '  EndPagePrinter(h); EndDocPrinter(h); ClosePrinter(h);' & @CRLF
    $s &= '  return ok ? ("OK " + w) : ("WRITE_FAIL " + Marshal.GetLastWin32Error());' & @CRLF
    $s &= ' }' & @CRLF
    $s &= '}' & @CRLF
    $s &= '"@' & @CRLF
    $s &= 'Write-Output ([RP]::Send($PrinterName, $FilePath))' & @CRLF

    Local $ps1 = @TempDir & "\cut_rawprint.ps1"
    Local $out = @TempDir & "\cut_rawprint_out.txt"
    Local $hPs = FileOpen($ps1, 2 + 128)   ; 写 + UTF8
    If $hPs = -1 Then
        _LogLine("Fallback(.NET): 无法创建 ps1 脚本")
        Return False
    EndIf
    FileWrite($hPs, $s)
    FileClose($hPs)

    FileDelete($out)
    RunWait(@ComSpec & ' /c powershell -NoProfile -ExecutionPolicy Bypass -File "' & $ps1 & '" -PrinterName "' & $sPrn & '" -FilePath "' & $tmp & '" > "' & $out & '" 2>&1', @TempDir, @SW_HIDE)

    Local $sRes = ""
    If FileExists($out) Then
        Local $hf = FileOpen($out, 0)
        If $hf <> -1 Then
            $sRes = FileRead($hf)
            FileClose($hf)
        EndIf
    EndIf
    _LogLine("Fallback(.NET) 输出: " & StringStripWS($sRes, 3))

    Local $bOk = StringInStr($sRes, "OK ") > 0
    If $bOk Then
        _LogLine("Fallback(.NET) 打印成功")
        FileDelete($tmp)
    Else
        _LogLine("Fallback(.NET) 打印失败，保留 prn 供手动处理: " & $tmp)
    EndIf
    Return $bOk
EndFunc

; 本机是否有 PowerShell（XP 默认没有）
Func _HasPowerShell()
    If FileExists(@SystemDir & "\WindowsPowerShell\v1.0\powershell.exe") Then Return True
    If FileExists(@WindowsDir & "\System32\WindowsPowerShell\v1.0\powershell.exe") Then Return True
    Return False
EndFunc

; 无 PowerShell 时的兜底：copy /b 把 RAW 数据直接写到打印机共享名
; 共享名取 config.ini [printer] shareName（未配置时用打印机名），前提是打印机已共享
Func _PrintViaCopyRaw($sPrnFile, $sPrinterName)
    Local $sShare = IniRead($gConfigPath, "printer", "shareName", "")
    If $sShare = "" Then $sShare = $sPrinterName
    If $sShare = "" Then
        _LogLine("Fallback(copy): 无共享名可用，保留 prn 供手动处理: " & $sPrnFile)
        Return False
    EndIf
    Local $sTarget = "\\127.0.0.1\" & $sShare
    _LogLine("Fallback(copy): copy /b → " & $sTarget)
    Local $iRc = RunWait(@ComSpec & ' /c copy /b "' & $sPrnFile & '" "' & $sTarget & '"', @TempDir, @SW_HIDE)
    If $iRc = 0 Then
        _LogLine("Fallback(copy) 打印成功")
        FileDelete($sPrnFile)
        Return True
    EndIf
    _LogLine("Fallback(copy) 失败 rc=" & $iRc & "：请在打印机属性中共享该打印机，" & _
        "或在 config.ini [printer] shareName 填共享名；prn 已保留: " & $sPrnFile)
    Return False
EndFunc

; 终极回退：生成 .prn 文件后用 ShellExecute "print" 动词
; 前提：Windows 已安装打印机驱动且关联正确
Func _FallbackPrint($sData)
    Local $tmp = @TempDir & "\cut_label_" & @AutoItPID & ".prn"
    Local $h = FileOpen($tmp, 18)  ; 18 = FO_BINARY + FO_CREATE
    If $h = -1 Then Return SetError(4, 0, False)
    FileWrite($h, $sData)
    FileClose($h)
    _LogLine("Fallback: 写入临时文件 " & $tmp & "（" & StringLen($sData) & " 字符）")
    Local $hInst = ShellExecute($tmp, "", "", "print", @SW_HIDE)
    If $hInst <= 32 Then
        _LogLine("ShellExecute print 失败，error=" & $hInst)
        Return SetError(4, 0, False)
    EndIf
    _LogLine("Fallback: ShellExecute print 已触发")
    ; 打印后删掉临时文件（等几秒让打印后台处理完）
    AdLibRegister("_CleanupPrn", 10000)
    Return True
EndFunc

Func _CleanupPrn()
    Local $tmp = @TempDir & "\cut_label_" & @AutoItPID & ".prn"
    If FileExists($tmp) Then FileDelete($tmp)
    AdLibUnRegister("_CleanupPrn")
EndFunc

; 对外入口：按捆打印一条任务的标签
; 线径小于等于阈值：50根/捆；大于阈值：25根/捆。
; 标签数量显示累计完成数/总需求，例如 120根、50根/捆 → 50/120、100/120、120/120。
Func _PrintTaskLabel($aTask, $iCurrent, $iTotal, ByRef $sErr)
    $sErr = ""
    Local $iTotalQty = Int($iTotal)
    If $iTotalQty < 1 Then $iTotalQty = 1

    ; 截面字段可能为 "1.0mm2"，只取开头第一组数字，避免把单位里的 2 也拼进数值
    Local $aSection = StringRegExp(String($aTask[$T_SECTION]), "([0-9]+(?:\.[0-9]+)?)", 1)
    Local $nSection = IsArray($aSection) ? Number($aSection[0]) : 0
    Local $iBundle = ($nSection > $gBundleSectionLimit) ? 25 : 50
    Local $iCount = Ceiling($iTotalQty / $iBundle)

    _LogLine("=== 开始打印 任务ID=" & $aTask[$T_ID] & " 序号=" & $aTask[$T_SEQ] _
        & " 总需求=" & $iTotalQty & "根 线径=" & $aTask[$T_SECTION] _
        & " 阈值=" & $gBundleSectionLimit & " 每捆=" & $iBundle & "根 共" & $iCount & "张 ===")
    _LogLine("配置打印机: '" & $gPrinterName & "'  实际尝试: 配置名 → 默认打印机")

    Local $iDone = 0
    For $i = 1 To $iCount
        $iDone += $iBundle
        If $iDone > $iTotalQty Then $iDone = $iTotalQty
        Local $sData = _BuildLabel($aTask, $iDone, $iTotalQty, 1)
        If Not _RawPrint($gPrinterName, $sData) Then
            $sErr = "标签打印失败（第 " & $i & "/" & $iCount & " 张，数量 " & $iDone & "/" & $iTotalQty & "）。请检查：1) 打印机是否联机 2) 设置里的打印机名称是否与系统一致"
            _LogLine("打印彻底失败（第" & $i & "/" & $iCount & "张，数量" & $iDone & "/" & $iTotalQty & "）")
            Return False
        EndIf
        _LogLine("第 " & $i & "/" & $iCount & " 张打印完成，标签数量=" & $iDone & "/" & $iTotalQty)

        Local $sLabelNo = $iDone & "/" & $iTotalQty
        Local $sResp
        If Not _ApiLogPrint($aTask[$T_ID], $gMachineNo, $gOperator, $sLabelNo, 1, "success", $sResp) Then
            $sErr = "标签已打印，但打印记录未上传：" & $sResp
            _LogLine($sErr)
        EndIf
    Next

    _LogLine("=== 打印完成（共 " & $iCount & " 张，累计 " & $iDone & "/" & $iTotalQty & " 根）===")
    Return True
EndFunc
