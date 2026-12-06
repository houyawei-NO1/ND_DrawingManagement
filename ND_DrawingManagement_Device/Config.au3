; 下线机设备端 - 配置模块
; 默认设置密码 0000，可在设置界面修改。

; 配置与日志统一放 D 盘独立目录：WinXP 程序目录可能只读，且更新时会被整包替换
Global $gAppDataDir = "D:\ND_DrawingManagement_Device"
If DriveStatus("D:\") <> "READY" Then $gAppDataDir = @ScriptDir & "\ND_DrawingManagement_Device"
If Not DirCreate($gAppDataDir) Then $gAppDataDir = @ScriptDir & "\ND_DrawingManagement_Device"
Global $gConfigPath = $gAppDataDir & "\config.ini"
Global $gLogDir = $gAppDataDir & "\logs"

Global $gServer = ""
Global $gMachineNo = 1
Global $gMachineName = ""
Global $gDeviceKey = ""
Global $gPrinterName = ""
Global $gCopies = 1
Global $gOperator = ""
Global $gPassword = "0000"
Global $gPaperW = 40
Global $gPaperH = 100
Global $gGap = 2
; 线径分捆阈值：大于该值 25 根/捆，否则 50 根/捆
Global $gBundleSectionLimit = 1.0
Global $gLabelFont = "TSS24.BF2"
Global $gRefreshOnStart = 1
; 下线机控制软件（802S / 802 G0653）自动启动：统一用 appPath 配置，
; 每台机器 config.ini 填自己对应的控制软件路径（XP 填 802S，Win10 填 G0653）。
; 可用 .exe 或桌面快捷方式 .lnk 的完整路径；appTitle 用于找窗口并最大化。
; appPath32 / appPath64 仅作旧配置回退（设备端已统一 x86 包，不再按位数选路径）。
Global $gAutoEnabled = 1
Global $gAutoAppPath = ""
Global $gAutoAppPath32 = ""
Global $gAutoAppPath64 = ""
Global $gAutoAppTitle = "802"
Global $gAutoWaitSec = 20

; Win10 填数坐标（屏幕绝对坐标；软件窗口需固定大小/位置，通常最大化）
; 每项 "X,Y"，0,0 表示未配置 → 退回 instance 方式
; 顺序：长度输入框 / 主线 / 线径输入框 / 线左端 / 左剥皮勾选 / 左剥皮长度 /
;       线右端 / 右剥皮勾选 / 右剥皮长度 / 退出 /
;       线中图标 / 线径图标 / 加载按键（后三项是线径填写弹窗里的图形/按钮）
Global $gW10PosKeys[13] = ["length", "mainline", "dia", "leftend", "leftchk", "leftlen", _
                           "rightend", "rightchk", "rightlen", "exit", _
                           "linecenter", "diaicon", "load"]
Global $gW10PosNames[13] = ["长度输入框", "主线", "线径输入框", "线左端", "左剥皮勾选", "左剥皮长度", _
                            "线右端", "右剥皮勾选", "右剥皮长度", "退出按钮", _
                            "线中图标", "线径图标", "加载按键"]
Global $gW10Pos[13][2]
For $i = 0 To 12
    $gW10Pos[$i][0] = 0
    $gW10Pos[$i][1] = 0
Next

; 界面操作日志框控件 ID 与缓存文本（由 _BuildUi 创建后填入）
Global $gLogFloatEdit = 0
Global $gLogMainEdit = 0
Global $gUiLogText = ""
Global $gUiLogLines = 0

Func _MachineName($iNo)
    Switch $iNo
        Case 2
            Return "二号机"
        Case 3
            Return "三号机"
        Case 4
            Return "四号机"
        Case 5
            Return "五号机"
        Case Else
            Return "一号机"
    EndSwitch
EndFunc

Func _ConfigLoad()
    ; 老版本配置在程序目录，升级到 D 盘目录时自动迁移一次，避免现场参数丢失
    Local $sLegacyConfig = @ScriptDir & "\config.ini"
    If Not FileExists($gConfigPath) And FileExists($sLegacyConfig) Then
        FileCopy($sLegacyConfig, $gConfigPath, 1)
    EndIf
    If Not FileExists($gConfigPath) Then _ConfigCreateDefault()

    $gServer = IniRead($gConfigPath, "device", "server", "http://192.168.1.233:8080")
    $gMachineNo = Int(IniRead($gConfigPath, "device", "machineNo", "1"))
    $gDeviceKey = IniRead($gConfigPath, "device", "deviceKey", "ND-M1")
    $gPrinterName = IniRead($gConfigPath, "printer", "name", "DL-720C")
    $gCopies = Int(IniRead($gConfigPath, "printer", "copies", "1"))
    $gPaperW = Int(IniRead($gConfigPath, "printer", "paperWidth", "40"))
    $gPaperH = Int(IniRead($gConfigPath, "printer", "paperHeight", "100"))
    $gGap = Int(IniRead($gConfigPath, "printer", "gap", "2"))
    $gBundleSectionLimit = Number(IniRead($gConfigPath, "printer", "bundleSectionLimit", "1.0"))
    If $gBundleSectionLimit < 0 Then $gBundleSectionLimit = 1.0
    $gLabelFont = IniRead($gConfigPath, "printer", "font", "TSS24.BF2")
    $gOperator = IniRead($gConfigPath, "operator", "name", "")
    $gPassword = IniRead($gConfigPath, "security", "password", "0000")
    $gRefreshOnStart = Int(IniRead($gConfigPath, "ui", "refreshOnStart", "1"))
    $gAutoEnabled = Int(IniRead($gConfigPath, "auto", "enabled", "1"))
    $gAutoAppPath = IniRead($gConfigPath, "auto", "appPath", "")
    $gAutoAppPath32 = IniRead($gConfigPath, "auto", "appPath32", "")
    $gAutoAppPath64 = IniRead($gConfigPath, "auto", "appPath64", "")
    ; 老配置只有 appPath32 / appPath64：32 位机器沿用 appPath32，64 位机器沿用 appPath64
    If $gAutoAppPath = "" Then
        If @AutoItX64 Then
            $gAutoAppPath = $gAutoAppPath64
        Else
            $gAutoAppPath = $gAutoAppPath32
        EndIf
    EndIf
    $gAutoAppTitle = IniRead($gConfigPath, "auto", "appTitle", "802")
    $gAutoWaitSec = Int(IniRead($gConfigPath, "auto", "waitSec", "20"))
    If $gAutoWaitSec < 5 Then $gAutoWaitSec = 5
    If $gAutoAppTitle = "" Then $gAutoAppTitle = "802"

    ; Win10 第三方软件（802 G0653）自动登录/填数：默认关闭，现场确认控件后再开
    _W10LoadConfig()
    ; 填数坐标按系统分段：Win10 用 [win10pos]，XP（802S）用 [xppos]；
    ; XP 还没抓过坐标时先沿用 win10pos（两软件界面几乎一致），在 XP 上抓一次后即写入 xppos
    Local $sPosSec = _PosSection()
    If _IsWinXP() Then
        ; XP 首次启动补建 [xppos] 空段（已抓过则不动）；未抓过时先沿用 win10pos 作可编辑起点
        Local $aXpSec = IniReadSection($gConfigPath, "xppos")
        If Not IsArray($aXpSec) Then _ConfigWriteXpPosDefaults()
        If Int(IniRead($gConfigPath, "xppos", "lengthX", "0")) = 0 Then $sPosSec = "win10pos"
    Else
        ; 填数坐标兜底：旧配置（legacy 迁移）可能没有 win10pos 段，或段存在但从未配置（lengthX=0），
        ; 两种情况都补写默认坐标；用户现场已抓过坐标（lengthX 非 0）则不覆盖。
        If Not _ConfigHasPosSection() Or Int(IniRead($gConfigPath, "win10pos", "lengthX", "0")) = 0 Then
            _ConfigWritePosDefaults()
        EndIf
    EndIf
    ; 填数坐标（屏幕绝对坐标）
    For $i = 0 To 12
        $gW10Pos[$i][0] = Int(IniRead($gConfigPath, $sPosSec, $gW10PosKeys[$i] & "X", "0"))
        $gW10Pos[$i][1] = Int(IniRead($gConfigPath, $sPosSec, $gW10PosKeys[$i] & "Y", "0"))
    Next
    ; 浮窗鼠标穿透：1=只有按钮可点、其余区域透传给下层软件（默认开）
    $gClickThrough = Int(IniRead($gConfigPath, "float", "clickThrough", "1"))
    ; 浮窗视觉透明度百分比 10~100（100=完全不透明）
    $gFloatOpacity = Int(IniRead($gConfigPath, "float", "opacity", "100"))
    If $gFloatOpacity < 10 Then $gFloatOpacity = 10
    If $gFloatOpacity > 100 Then $gFloatOpacity = 100
    ; 自动操作：勾选后「开始/打印」同时自动填数；不勾选只打印，等人工填写后点「已完成」
    $gAutoOperate = Int(IniRead($gConfigPath, "float", "autoOperate", "1"))
    If $gAutoOperate <> 0 And $gAutoOperate <> 1 Then $gAutoOperate = 1

    If $gMachineNo < 1 Or $gMachineNo > 5 Then $gMachineNo = 1
    $gMachineName = _MachineName($gMachineNo)
    If $gCopies < 1 Then $gCopies = 1
    If $gPaperW <= 0 Then $gPaperW = 40
    If $gPaperH <= 0 Then $gPaperH = 100
    If $gGap < 0 Then $gGap = 2
    If $gOperator = "" Then $gOperator = "操作员" & $gMachineName   ; 默认「操作员+机台号」，主界面可直接改
    If $gPassword = "" Then $gPassword = "0000"

    If Not FileExists($gLogDir) Then DirCreate($gLogDir)
EndFunc

Func _ConfigCreateDefault()
    IniWrite($gConfigPath, "device", "server", "http://192.168.1.233:8080")
    IniWrite($gConfigPath, "device", "machineNo", "1")
    IniWrite($gConfigPath, "device", "machineName", "")
    IniWrite($gConfigPath, "device", "deviceKey", "ND-M1")
    IniWrite($gConfigPath, "printer", "name", "DL-720C")
    IniWrite($gConfigPath, "printer", "shareName", "")   ; XP 无 PowerShell 时 copy /b 用的共享名
    IniWrite($gConfigPath, "printer", "copies", "1")
    IniWrite($gConfigPath, "printer", "paperWidth", "40")
    IniWrite($gConfigPath, "printer", "paperHeight", "100")
    IniWrite($gConfigPath, "printer", "gap", "2")
    IniWrite($gConfigPath, "printer", "font", "TSS24.BF2")
    IniWrite($gConfigPath, "operator", "name", "")
    IniWrite($gConfigPath, "security", "password", "0000")
    IniWrite($gConfigPath, "ui", "refreshOnStart", "1")
    IniWrite($gConfigPath, "auto", "enabled", "1")
    IniWrite($gConfigPath, "auto", "appPath", "")
    IniWrite($gConfigPath, "auto", "appPath32", "")
    IniWrite($gConfigPath, "auto", "appPath64", "")
    IniWrite($gConfigPath, "auto", "appTitle", "802")
    IniWrite($gConfigPath, "auto", "waitSec", "20")
    ; 浮窗鼠标穿透：只有按钮可点，其余区域透传给下层软件
    IniWrite($gConfigPath, "float", "clickThrough", "1")
    IniWrite($gConfigPath, "float", "opacity", "100")
    IniWrite($gConfigPath, "float", "autoOperate", "1")
    ; Win10 第三方软件自动化（默认关闭；instance 现场抓图后填入）
    IniWrite($gConfigPath, "win10", "enabled", "0")
    IniWrite($gConfigPath, "win10", "password", "123546")
    IniWrite($gConfigPath, "win10", "winTitle", "802 G0653")
    IniWrite($gConfigPath, "win10", "user", "administrator")
    IniWrite($gConfigPath, "win10", "clicks", "1")
    IniWrite($gConfigPath, "win10", "waitSec", "8")
    IniWrite($gConfigPath, "win10", "instLength", "0")   ; 0=自动识别长度框（最靠上的 EDIT）
    IniWrite($gConfigPath, "win10", "instMainLine", "144")
    IniWrite($gConfigPath, "win10", "instLeftEnd", "0")
    IniWrite($gConfigPath, "win10", "instDiaEdit", "1")
    IniWrite($gConfigPath, "win10", "instLeftStripChk", "4")
    IniWrite($gConfigPath, "win10", "instLeftStripEdit", "1")
    IniWrite($gConfigPath, "win10", "instRightStripChk", "11")
    IniWrite($gConfigPath, "win10", "instRightStripEdit", "4")
    IniWrite($gConfigPath, "win10", "instExit", "2")
    IniWrite($gConfigPath, "win10", "instLoginUser", "1")
    IniWrite($gConfigPath, "win10", "instLoginPwd", "1")
    IniWrite($gConfigPath, "win10", "instLoginBtn", "2")
    ; 填数坐标：预置 Win10 802 G0653 的屏幕坐标（现场抓取，同型号机器通用）
    _ConfigWritePosDefaults()
    _ConfigWriteXpPosDefaults()
EndFunc

; 写入 Win10 填数坐标默认值（13 项全部为现场实测，2026-11-21 取自 win10logs/config.ini）。
; 独立成函数，供 _ConfigCreateDefault 与 _ConfigLoad 的兜底补写共用。
Func _ConfigWritePosDefaults()
    Local $aDefX[13] = [998, 964, 744, 756, 759, 1066, 885, 758, 1099, 1132, 823, 942, 1006]
    Local $aDefY[13] = [138, 276, 437, 382, 426, 430, 385, 419, 422, 634, 383, 483, 708]
    For $i = 0 To 12
        IniWrite($gConfigPath, "win10pos", $gW10PosKeys[$i] & "X", String($aDefX[$i]))
        IniWrite($gConfigPath, "win10pos", $gW10PosKeys[$i] & "Y", String($aDefY[$i]))
    Next
EndFunc

; XP（802S）填数坐标默认值：2026-11-21 取自三号机 XP 现场实测 config.ini [xppos]，
; 与 Win10 的 13 项坐标全部不同。新装/缺段时直接可用；用户在设置窗口改过则保留用户值。
Func _ConfigWriteXpPosDefaults()
    Local $aXpDefX[13] = [975, 965, 772, 769, 755, 1077, 908, 759, 1097, 1108, 832, 927, 981]
    Local $aXpDefY[13] = [115, 205, 449, 390, 436, 439, 396, 431, 435, 647, 392, 484, 725]
    For $i = 0 To 12
        IniWrite($gConfigPath, "xppos", $gW10PosKeys[$i] & "X", String($aXpDefX[$i]))
        IniWrite($gConfigPath, "xppos", $gW10PosKeys[$i] & "Y", String($aXpDefY[$i]))
    Next
EndFunc

; 判断 config.ini 是否已有 [win10pos] 段（用于兜底补写默认坐标）
Func _ConfigHasPosSection()
    Local $a = IniReadSection($gConfigPath, "win10pos")
    Return IsArray($a)
EndFunc

; 保存 13 个填数坐标（Win10 → [win10pos]，XP/802S → [xppos]）
Func _ConfigSaveW10Pos()
    Local $sSec = _PosSection()
    For $i = 0 To 12
        IniWrite($gConfigPath, $sSec, $gW10PosKeys[$i] & "X", String($gW10Pos[$i][0]))
        IniWrite($gConfigPath, $sSec, $gW10PosKeys[$i] & "Y", String($gW10Pos[$i][1]))
    Next
EndFunc

; 填数坐标配置段：XP 的 802S 与 Win10 的 802 G0653 坐标分别保存，互不覆盖
Func _PosSection()
    Return _IsWinXP() ? "xppos" : "win10pos"
EndFunc

Func _ConfigSave($sServer, $iMachineNo, $sMachineName, $sDeviceKey, $sPrinter, $iCopies, $sOperator, $sPassword, $iPaperW, $iPaperH, $iGap, $sFont, $sAppPath, $iClickThrough, $sWin10Pwd, $iOpacity, $nBundleLimit)
    IniWrite($gConfigPath, "device", "server", $sServer)
    IniWrite($gConfigPath, "device", "machineNo", String($iMachineNo))
    IniWrite($gConfigPath, "device", "machineName", $sMachineName)
    IniWrite($gConfigPath, "device", "deviceKey", $sDeviceKey)
    IniWrite($gConfigPath, "printer", "name", $sPrinter)
    IniWrite($gConfigPath, "printer", "copies", String($iCopies))
    IniWrite($gConfigPath, "printer", "paperWidth", String($iPaperW))
    IniWrite($gConfigPath, "printer", "paperHeight", String($iPaperH))
    IniWrite($gConfigPath, "printer", "gap", String($iGap))
    IniWrite($gConfigPath, "printer", "bundleSectionLimit", String($nBundleLimit))
    IniWrite($gConfigPath, "printer", "font", $sFont)
    IniWrite($gConfigPath, "operator", "name", $sOperator)
    IniWrite($gConfigPath, "security", "password", $sPassword)
    ; 浮窗透明/鼠标穿透 + 第三方下线软件路径 + 管理员密码
    IniWrite($gConfigPath, "float", "clickThrough", String($iClickThrough))
    IniWrite($gConfigPath, "float", "opacity", String($iOpacity))
    IniWrite($gConfigPath, "auto", "appPath", $sAppPath)
    ; 自动化开关：Win10 操作 802 G0653，XP 操作 802S（坐标模式），两者都只要求配置了软件路径
    IniWrite($gConfigPath, "win10", "enabled", ($sAppPath <> "") ? "1" : "0")
    IniWrite($gConfigPath, "win10", "password", $sWin10Pwd)
    _ConfigLoad()
EndFunc

Func _LogLine($sText)
    If Not FileExists($gLogDir) Then DirCreate($gLogDir)
    Local $sFile = $gLogDir & "\client-" & @YEAR & @MON & @MDAY & ".log"
    Local $h = FileOpen($sFile, 1)
    If $h = -1 Then Return
    Local $sStamp = @HOUR & ":" & @MIN & ":" & @SEC
    FileWriteLine($h, @YEAR & "-" & @MON & "-" & @MDAY & " " & $sStamp & " " & $sText)
    FileClose($h)
    ; 同步到界面操作日志框（浮窗 / 主界面），两者共用同一份内容
    _UiLogAppend($sStamp & "  " & $sText)
EndFunc

; 界面操作日志：追加一行到浮窗和主界面的只读日志框
; 超过 80 行时裁掉最旧的 20 行（保留最近 60 行），并自动滚动到最新一行
Func _UiLogAppend($sLine)
    If $gLogFloatEdit = 0 And $gLogMainEdit = 0 Then Return
    $gUiLogLines += 1
    If $gUiLogLines > 80 Then
        Local $a = StringSplit(StringStripCR(StringTrimRight($gUiLogText, 2)), @LF)
        Local $sKeep = ""
        Local $iStart = $a[0] - 59
        If $iStart < 1 Then $iStart = 1
        For $i = $iStart To $a[0]
            $sKeep &= $a[$i] & @CRLF
        Next
        $gUiLogText = $sKeep
        $gUiLogLines = $a[0] - $iStart + 1
    EndIf
    $gUiLogText &= $sLine & @CRLF
    If $gLogFloatEdit <> 0 Then
        GUICtrlSetData($gLogFloatEdit, $gUiLogText)
        _GUICtrlEdit_Scroll(GUICtrlGetHandle($gLogFloatEdit), $SB_BOTTOM)   ; 只读 EDIT 也能可靠滚到底
    EndIf
    If $gLogMainEdit <> 0 Then
        GUICtrlSetData($gLogMainEdit, $gUiLogText)
        _GUICtrlEdit_Scroll(GUICtrlGetHandle($gLogMainEdit), $SB_BOTTOM)
    EndIf
EndFunc

; 判断当前系统是否为 Windows XP（XP 操作 802S，Win10 操作 802 G0653）
; @OSVersion 在 XP 上返回 "WIN_XP"；@OSBuild XP=2600、Vista 起 >= 6000
Func _IsWinXP()
    If @OSVersion = "WIN_XP" Then Return True
    Local $iBuild = Number(@OSBuild)
    If $iBuild > 0 And $iBuild < 6000 Then Return True
    Return False
EndFunc

; 当前系统应操作的下线软件名称（用于日志显示）
Func _TargetCutAppName()
    If _IsWinXP() Then Return "802S"
    Return "802 G0653"
EndFunc
