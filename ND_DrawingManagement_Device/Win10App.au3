#include <GuiButton.au3>

; ESC 中断标志：由主程序 CutDevice.au3 的快捷键处理函数置位，这里只读
Global $gAbortAuto = False
; 自动化运行门闩：主程序 _DoStart 和本文件「重新填数」共同管理，防止重入
Global $gAutoRunning = False

; ============================================================================
; Win10 下线机第三方软件（802 G0653）自动操作模块
; ----------------------------------------------------------------------------
; 与 WinXP 的 802S 完全不同，这是 .NET WinForms 程序，控件类名带随机 hash：
;   WindowsForms10.Window.8.app.0.34f5582_r7_a81
; 因此一律用 REGEXPCLASS + INSTANCE 定位，hash 变化也不受影响。
;
; 所有 INSTANCE 都从 config.ini [win10] 读取（见文件末尾默认值）。
; 现场若控件对不上：用 AutoIt Window Info 抓一次，把 Instance 填进 config.ini
; 即可，无需重新编译。
;
; 两个对外入口：
;   _W10Login()        启动阶段：打开/最大化软件 → 管理员登陆 → 输密码
;   _W10FillTask($a)   开始/打印阶段：填长度/线径/线束两端剥皮 → 退出
; ============================================================================

; ---- 窗口标题 ----
Global $gW10TitleMain  = "802 G0653"
Global $gW10TitleLogin = "管理员登陆"
Global $gW10TitleHead  = "头部设置"

; ---- 主窗口控件 INSTANCE（来自现场截图，可在 config.ini 覆盖）----
; instLength=0 表示用「位置自动识别」：主窗口最靠上的 EDIT 就是长度框
Global $gW10InstLength   = 0     ; 长度输入框   EDIT（0=自动识别，规避现场 INSTANCE 不一致）
Global $gW10InstMainLine = 144   ; 主线图形     Window.8（点一下弹出线径框）
Global $gW10InstLeftEnd  = 0     ; 线束左端图形（需在现场抓，0=用坐标回退）

; ---- 线径弹窗控件 ----
Global $gW10InstDiaEdit  = 1     ; 线径输入框   EDIT（截图"生产-线径" Instance=1/7 待现场确认）

; ---- 头部设置控件 INSTANCE ----
Global $gW10InstLeftStripChk = 4   ; 左剥皮勾选  BUTTON
Global $gW10InstLeftStripEdit = 1  ; 左剥皮长度  EDIT
Global $gW10InstRightStripChk = 11 ; 右剥皮勾选  BUTTON
Global $gW10InstRightStripEdit = 4 ; 右剥皮长度  EDIT
Global $gW10InstExit = 2           ; 退出按钮    BUTTON

; ---- 登录对话框控件 ----
Global $gW10InstLoginUser  = 1    ; 用户下拉 COMBOBOX
Global $gW10InstLoginPwd   = 1    ; 密码框   EDIT
Global $gW10InstLoginBtn   = 2    ; 管理员登陆按钮 BUTTON

; ---- 行为开关 ----
Global $gW10Enabled = 0            ; 默认关闭，config.ini [win10] enabled=1 才启用
Global $gW10Pwd = "123546"         ; 现场密码，可配置
Global $gW10User = "administrator"
Global $gW10MenuClicks = 1         ; 1=执行菜单点击，0=只记录日志（现场先设 0 观察）
Global $gW10WaitSec = 8            ; 等窗口超时秒数
Global $gW10LogFile = ""
Global $gW10XpNotified = False     ; XP 跳过日志是否已记过（避免刷屏）
; 剥皮勾选状态只能由本程序记录：BM_GETCHECK 恒为 0，长度框又始终可用，均不能用于判断
; [左,右]：-1=未知，0=本程序已设为未勾选，1=本程序已设为勾选；人工改动后需重启设备端重置
Global $gW10StripState[2] = [-1, -1]

; ---- 类正则（避开 WinForms 随机 hash）----
Global Const $W10_CLS_EDIT  = "WindowsForms10\.EDIT\.app\..*"
Global Const $W10_CLS_BTN   = "WindowsForms10\.BUTTON\.app\..*"
Global Const $W10_CLS_COMBO = "WindowsForms10\.COMBOBOX\.app\..*"
Global Const $W10_CLS_WND8  = "WindowsForms10\.Window\.8\.app\..*"
Global Const $W10_CLS_TAB   = "WindowsForms10\.SysTabControl32.*"

; ============================================================================
; 配置加载：在 _ConfigLoad() 之后调用
; ============================================================================
Func _W10LoadConfig()
    ; 主窗口标题默认跟随系统：Win10=802 G0653，XP=802S；可在 config.ini [win10] winTitle 覆盖
    $gW10TitleMain = IniRead($gConfigPath, "win10", "winTitle", _TargetCutAppName())
    If $gW10TitleMain = "" Then $gW10TitleMain = _TargetCutAppName()
    ; XP 机器上若配置里残留 Win10 的 G0653 标题（同一 config 在两台机器共用），纠正为 802S
    If _IsWinXP() And StringInStr($gW10TitleMain, "G0653") > 0 Then $gW10TitleMain = "802S"
    $gW10Enabled  = Int(IniRead($gConfigPath, "win10", "enabled", "0"))
    ; 旧版本在 XP 上把 enabled 强制写成 0：XP 只要配置了软件路径就启用坐标模式自动化
    If _IsWinXP() And $gAutoAppPath <> "" Then $gW10Enabled = 1
    $gW10Pwd      = IniRead($gConfigPath, "win10", "password", "123546")
    $gW10User     = IniRead($gConfigPath, "win10", "user", "administrator")
    $gW10MenuClicks = Int(IniRead($gConfigPath, "win10", "clicks", "1"))
    $gW10WaitSec  = Int(IniRead($gConfigPath, "win10", "waitSec", "8"))
    If $gW10WaitSec < 3 Then $gW10WaitSec = 3

    $gW10InstLength   = Int(IniRead($gConfigPath, "win10", "instLength", "0"))
    $gW10InstMainLine = Int(IniRead($gConfigPath, "win10", "instMainLine", "144"))
    $gW10InstLeftEnd  = Int(IniRead($gConfigPath, "win10", "instLeftEnd", "0"))
    $gW10InstDiaEdit  = Int(IniRead($gConfigPath, "win10", "instDiaEdit", "1"))

    $gW10InstLeftStripChk  = Int(IniRead($gConfigPath, "win10", "instLeftStripChk", "4"))
    $gW10InstLeftStripEdit = Int(IniRead($gConfigPath, "win10", "instLeftStripEdit", "1"))
    $gW10InstRightStripChk = Int(IniRead($gConfigPath, "win10", "instRightStripChk", "11"))
    $gW10InstRightStripEdit= Int(IniRead($gConfigPath, "win10", "instRightStripEdit", "4"))
    $gW10InstExit          = Int(IniRead($gConfigPath, "win10", "instExit", "2"))

    $gW10InstLoginUser = Int(IniRead($gConfigPath, "win10", "instLoginUser", "1"))
    $gW10InstLoginPwd  = Int(IniRead($gConfigPath, "win10", "instLoginPwd", "1"))
    $gW10InstLoginBtn  = Int(IniRead($gConfigPath, "win10", "instLoginBtn", "2"))

    ; 日志文件按系统区分：Win10=win10app.log（802 G0653），XP=winxpapp.log（802S）
    Local $sLogName = "\win10app.log"
    If _IsWinXP() Then $sLogName = "\winxpapp.log"
    $gW10LogFile = $gLogDir & $sLogName
EndFunc

Func _W10Log($sText)
    If $gW10LogFile <> "" Then
        Local $h = FileOpen($gW10LogFile, 9)
        If $h <> -1 Then
            FileWriteLine($h, @YEAR & "-" & @MON & "-" & @MDAY & " " & @HOUR & ":" & @MIN & ":" & @SEC & "  " & $sText)
            FileClose($h)
        EndIf
    EndIf
    ; 同步到界面日志框（XP 与 Win10 用不同前缀便于区分）
    _UiLogAppend((_IsWinXP() ? "[XP]" : "[WIN10] ") & $sText)
    ; 缓冲到服务器日志（服务端写「工作路径/数据库/设备日志.txt」），不写 QT 用户日志表
    _ApiDeviceLogBuffer((_IsWinXP() ? "[XP]" : "[WIN10] ") & $sText)
EndFunc

; XP 的 802S 没有「管理员登陆」对话框，登录步骤跳过；填数走坐标模式（见 _W10FillTask）
Func _W10XpSkip()
    If Not _IsWinXP() Then Return False
    If Not $gW10XpNotified Then
        $gW10XpNotified = True
        _LogLine("本机为 WinXP，目标下线软件 802S：跳过管理员登录，填数使用坐标模式")
    EndIf
    Return True
EndFunc

; 是否可执行自动化：必须配置了下线软件路径 + 主窗口存在。
; 说明：enabled 只控制「启动时自动登录」；手动按钮和填数只看路径，路径为空一律不自动化。
; 解析真实可命中的主窗口标题：优先配置值，找不到时按系统回退候选
; （XP 的下线软件窗口标题就是 802S）
Func _W10ResolveTitle()
    If $gW10TitleMain <> "" And WinExists($gW10TitleMain) <> 0 Then Return $gW10TitleMain
    Local $aCand
    If _IsWinXP() Then
        Local $aXp[2] = ["802S", "802"]
        $aCand = $aXp
    Else
        Local $aW10[2] = ["802 G0653", "802"]
        $aCand = $aW10
    EndIf
    For $s In $aCand
        If $s <> "" And WinExists($s) <> 0 Then
            $gW10TitleMain = $s
            Return $s
        EndIf
    Next
    Return $gW10TitleMain
EndFunc

Func _W10Active()
    If $gAutoAppPath = "" Then Return False
    If _W10ResolveTitle() = "" Or WinExists($gW10TitleMain) = 0 Then Return False
    Return True
EndFunc

; ---- 激活坐标所属窗口 ----
; $bPopup=True 表示这个坐标在弹出对话框（头部设置/线径弹窗）里，必须激活弹窗；
; 误激活主窗口会把弹窗盖住，导致点击落到主窗口上（线径填不进去的根因）。
Func _W10ActivateForXY($bPopup)
    ; XP 的 802S 没有独立弹窗，所有坐标都在主窗口上，一律激活主窗口
    If _IsWinXP() Then
        WinActivate($gW10TitleMain)
        Sleep(120)
        Return
    EndIf
    If $bPopup Then
        Local $hPop = WinGetHandle($gW10TitleHead)
        If $hPop <> 0 Then
            WinActivate($hPop)
            Sleep(120)
            Return
        EndIf
        ; 弹窗标题取不到时用前台窗口，不强行激活主窗口
        Return
    EndIf
    WinActivate($gW10TitleMain)
    Sleep(120)
EndFunc

; ---- 坐标点击：gW10Pos[index] = (x,y)，屏幕绝对坐标；未配置(0,0)返回 False ----
Func _W10ClickXY($iIdx, $sDesc, $bPopup = False)
    Local $x = $gW10Pos[$iIdx][0], $y = $gW10Pos[$iIdx][1]
    If $x <= 0 Or $y <= 0 Then
        _W10Log("!! 未配置坐标：" & $sDesc & "（请在设备设置→填数坐标设置里抓取）")
        Return False
    EndIf
    _W10Log("坐标点击：" & $sDesc & " (" & $x & "," & $y & ")")
    If Not $gW10MenuClicks Then Return True
    _W10ActivateForXY($bPopup)
    MouseClick("left", $x, $y, 1, 0)
    Sleep(280)
    Return True
EndFunc

; ---- 坐标填输入框：优先按坐标句柄 ControlSetText 整体替换 → 失败再鼠标全选重输 → 读回校验 ----
; XP 上「点击 → Ctrl+A → Send」常因焦点/控件差异变成插入，旧数字残留（如 534 变 6853430），
; 所以改为先发 WM_SETTEXT；Win10 若 SetText 不生效再回退到鼠标+Ctrl+A。
Func _W10SetTextXY($iIdx, $sVal, $sDesc, $bPopup = False, $bPressEnter = False)
    Local $x = $gW10Pos[$iIdx][0], $y = $gW10Pos[$iIdx][1]
    If $x <= 0 Or $y <= 0 Then
        _W10Log("!! 未配置坐标：" & $sDesc & "（请在设备设置→填数坐标设置里抓取）")
        Return False
    EndIf
    _W10Log("坐标填写：" & $sDesc & " = " & $sVal & " (" & $x & "," & $y & ")")
    If Not $gW10MenuClicks Then Return True
    _W10ActivateForXY($bPopup)

    Local $hCtrl = _W10HwndAtPoint($x, $y)
    Local $sNow = ($hCtrl <> 0) ? ControlGetText("", "", $hCtrl) : ""
    If $sNow = $sVal Then
        _W10Log("跳过输入：" & $sDesc & " 当前已是目标值 " & $sVal)
        If $bPressEnter Then _W10CommitTextXY($x, $y, $sDesc)
        Return True
    EndIf
    Local $sHow = "ControlSetText"
    If $hCtrl <> 0 Then
        ControlSetText("", "", $hCtrl, $sVal)
        Sleep(120)
    EndIf
    $sNow = ($hCtrl <> 0) ? ControlGetText("", "", $hCtrl) : ""
    If $sNow <> $sVal Then
        ; 回退：点击 + Ctrl+A 全选 + 删除 + 重输（延长焦点等待）
        $sHow = "鼠标+Ctrl+A"
        MouseClick("left", $x, $y, 1, 0)
        Sleep(300)
        Send("^a")
        Sleep(120)
        Send("{DEL}")
        Sleep(80)
        Send($sVal)
        Sleep(180)
        $hCtrl = _W10HwndAtPoint($x, $y)
        If $hCtrl <> 0 Then $sNow = ControlGetText("", "", $hCtrl)
    EndIf
    If $sNow = $sVal Then
        _W10Log("校验通过：" & $sDesc & " 读回=" & $sNow & " 方式=" & $sHow)
    Else
        _W10Log("!! 校验失败：" & $sDesc & " 写入后读回=" & $sNow & "（期望=" & $sVal & "，请重抓该坐标）")
    EndIf
    If $bPressEnter Then _W10CommitTextXY($x, $y, $sDesc)
    Return True
EndFunc

; 剥皮长度必须像人工操作一样按回车提交；Win10/XP 统一写入一位小数（7 → 7.0）。
; 本程序全局注册了回车快捷键，发送前临时注销，避免被 _OnEnterStart 截获。
Func _W10CommitTextXY($x, $y, $sDesc)
    MouseClick("left", $x, $y, 1, 0)
    Sleep(150)
    HotKeySet("{ENTER}")
    Send("{ENTER}")
    HotKeySet("{ENTER}", "_OnEnterStart")
    Sleep(250)
    Local $hCtrl = _W10HwndAtPoint($x, $y)
    Local $sAfter = ($hCtrl <> 0) ? ControlGetText("", "", $hCtrl) : ""
    _W10Log("回车提交：" & $sDesc & " 读回=" & $sAfter)
EndFunc

; ---- 取屏幕坐标处的控件句柄（用于读勾选状态 / 读回输入值）----
Func _W10HwndAtPoint($x, $y)
    Local $a = DllCall("user32.dll", "hwnd", "WindowFromPoint", "int", $x, "int", $y)
    If @error Then Return 0
    Return $a[0]
EndFunc

; ---- 读 BUTTON/CheckBox 勾选状态：BM_GETCHECK（WinForms 外部按钮上比 ControlCommand IsChecked 可靠）----
Func _W10BtnChecked($hBtn)
    If $hBtn = 0 Then Return -1
    Local $iState = _GUICtrlButton_GetCheck($hBtn)
    If @error Then Return -1
    Return $iState
EndFunc

; ---- 坐标模式设置剥皮勾选 ----
; 现场证实 BM_SETCHECK 对 802 G0653 / 802S 都不生效：虽然发到了 BUTTON 句柄，
; 界面仍不勾选。必须发真实 ControlClick / 鼠标点击，让软件收到点击事件并更新内部数据。
; BM_GETCHECK 恒为 0，且现场证实长度框无论是否勾选都始终可用，二者均不能判断状态。
; 因此由本程序记录左右两边上次实际设置的状态；目标相同不重复点击，目标变化才真实点击。
Func _W10CheckByXY($iIdx, $sDesc, $bWantChecked = True)
    Local $x = $gW10Pos[$iIdx][0], $y = $gW10Pos[$iIdx][1]
    If $x <= 0 Or $y <= 0 Then
        _W10Log("!! 未配置坐标：" & $sDesc)
        Return False
    EndIf
    If Not $gW10MenuClicks Then Return True
    _W10ActivateForXY(True)

    Local $sBtnText = "", $iInst = 0
    If $iIdx = 4 Then
        $sBtnText = "左剥皮"
        $iInst = $gW10InstLeftStripChk
    ElseIf $iIdx = 7 Then
        $sBtnText = "右剥皮"
        $iInst = $gW10InstRightStripChk
    EndIf

    Local $hParent = WinGetHandle($gW10TitleHead)
    If $hParent = 0 Then $hParent = WinGetHandle($gW10TitleMain)
    Local $h = 0, $sHow = "REGEXPCLASS+TEXT"
    If $sBtnText <> "" And $hParent <> 0 Then
        $h = ControlGetHandle($hParent, "", _
            "[REGEXPCLASS:^WindowsForms10\.BUTTON; TEXT:" & $sBtnText & "]")
    EndIf
    If $h = 0 And $iInst > 0 And $hParent <> 0 Then
        $h = _W10Ctrl($hParent, $W10_CLS_BTN, $iInst)
        $sHow = "INSTANCE=" & $iInst
    EndIf
    If $h = 0 Then
        $h = _W10HwndAtPoint($x, $y)
        $sHow = "坐标"
    EndIf

    Local $iTarget = $bWantChecked ? 1 : 0
    Local $iSide = ($iIdx = 4) ? 0 : 1
    Local $iBefore = _W10BtnChecked($h)
    _W10Log("勾选：" & $sDesc & " 目标=" & $iTarget & " BM状态=" & $iBefore _
        & " 记录状态=" & $gW10StripState[$iSide] & " 句柄=" & $h & " 定位=" & $sHow)

    ; 只依据本程序上次实际点击后记录的状态跳过重复操作，不再读取长度框启用状态
    If $gW10StripState[$iSide] = $iTarget Then
        _W10Log("无需点击：" & $sDesc & " 本程序此前已设置为目标状态")
        Return True
    EndIf
    ; 启动后第一次遇到不需要剥皮的任务，按软件初始未勾选处理，避免无故点成勾选
    If $gW10StripState[$iSide] = -1 And $iTarget = 0 Then
        $gW10StripState[$iSide] = 0
        _W10Log("初始无需点击：" & $sDesc & " 目标为未勾选")
        Return True
    EndIf

    Local $sAction = "ControlClick"
    If $h <> 0 And $hParent <> 0 And $sHow <> "坐标" Then
        ControlClick($hParent, "", $h)
    Else
        ; 坐标处常是子窗口，对它 ControlClick 不可靠，直接在勾选框上真实点击
        $sAction = "坐标点击"
        MouseClick("left", $x, $y, 1, 0)
    EndIf
    Sleep(350)
    $gW10StripState[$iSide] = $iTarget
    _W10Log("已真实点击：" & $sDesc & " 方式=" & $sAction & " 记录状态=" & $iTarget)
    Return True
EndFunc

; ---- 取控件句柄：类正则 + INSTANCE ----
Func _W10Ctrl($hWin, $sClassRe, $iInst)
    If $iInst <= 0 Then Return 0
    Local $sSpec = "[REGEXPCLASS:" & $sClassRe & "; INSTANCE:" & $iInst & "]"
    Local $h = ControlGetHandle($hWin, "", $sSpec)
    If @error Then Return 0
    Return $h
EndFunc

; ---- 诊断：把窗口内所有 EDIT 的 instance / 坐标 / 当前值写进日志 ----
Func _W10DumpEdits($hWin, $sTag)
    Local $i = 1
    While $i <= 200
        Local $h = _W10Ctrl($hWin, $W10_CLS_EDIT, $i)
        If $h = 0 Then ExitLoop
        Local $p = ControlGetPos($hWin, "", $h)
        Local $txt = ControlGetText($hWin, "", $h)
        If @error Then $txt = ""
        _W10Log("[" & $sTag & "] EDIT instance=" & $i & " x=" & $p[0] & " y=" & $p[1] _
             & " w=" & $p[2] & " h=" & $p[3] & " text=" & StringLeft($txt, 30))
        $i += 1
    WEnd
    If $i = 1 Then _W10Log("[" & $sTag & "] 没有枚举到任何 EDIT 控件（类名正则可能不匹配）")
EndFunc

; ---- 自动识别长度框：主窗口里最靠上、且宽度足够的 EDIT（现场 640 那个框）----
; 返回 handle，找不到返回 0；找到后把 instance 记回全局变量供后续复用。
Func _W10FindLengthCtrl($hWin)
    Local $bestH = 0, $bestY = 999999, $bestInst = 0
    Local $i = 1
    While $i <= 200
        Local $h = _W10Ctrl($hWin, $W10_CLS_EDIT, $i)
        If $h = 0 Then ExitLoop
        Local $p = ControlGetPos($hWin, "", $h)
        If Not @error And $p[2] >= 80 And $p[1] < $bestY Then
            $bestY = $p[1]
            $bestH = $h
            $bestInst = $i
        EndIf
        $i += 1
    WEnd
    If $bestH <> 0 Then
        _W10Log("自动识别长度框：instance=" & $bestInst & " y=" & $bestY & " handle=" & $bestH)
        $gW10InstLength = $bestInst
    EndIf
    Return $bestH
EndFunc

; ---- 点控件（先激活窗口，再点句柄；clicks=0 时只记日志）----
Func _W10Click($hWin, $hCtrl, $sDesc)
    If $hCtrl = 0 Then
        _W10Log("!! 未找到控件：" & $sDesc & "（instance 需在 config.ini [win10] 调整）")
        Return False
    EndIf
    _W10Log("点击：" & $sDesc & "  handle=" & $hCtrl)
    If Not $gW10MenuClicks Then Return True
    WinActivate($hWin)
    Sleep(120)
    ControlClick($hWin, "", $hCtrl)
    Sleep(250)
    Return True
EndFunc

; ---- 填写输入框 ----
Func _W10SetText($hWin, $hCtrl, $sVal, $sDesc)
    If $hCtrl = 0 Then
        _W10Log("!! 未找到输入框：" & $sDesc)
        Return False
    EndIf
    Local $sNow = ControlGetText($hWin, "", $hCtrl)
    If $sNow = $sVal Then
        _W10Log("跳过填写：" & $sDesc & " 当前已是目标值 " & $sVal)
        Return True
    EndIf
    _W10Log("填写：" & $sDesc & " = " & $sVal)
    If Not $gW10MenuClicks Then Return True
    ControlFocus($hWin, "", $hCtrl)
    Sleep(80)
    ControlSetText($hWin, "", $hCtrl, $sVal)
    Sleep(120)
    Return True
EndFunc

; ---- 勾选 CheckBox（WinForms 的 CheckBox 是 BUTTON 类，用 IsChecked 判断避免反选）----
Func _W10Check($hWin, $hCtrl, $sDesc)
    If $hCtrl = 0 Then
        _W10Log("!! 未找到勾选框：" & $sDesc)
        Return False
    EndIf
    Local $bChecked = False
    Local $sState = ControlCommand($hWin, "", $hCtrl, "IsChecked", "")
    If $sState = 1 Then $bChecked = True
    _W10Log("勾选：" & $sDesc & "  当前=" & ($bChecked ? "已选" : "未选"))
    If Not $gW10MenuClicks Then Return True
    If Not $bChecked Then
        ControlClick($hWin, "", $hCtrl)
        Sleep(250)
        Local $sAfter = ControlCommand($hWin, "", $hCtrl, "IsChecked", "")
        If $sAfter = 1 Then
            _W10Log("勾选成功：" & $sDesc)
        Else
            _W10Log("!! 勾选失败：" & $sDesc & "（点击后仍未选中）")
            Return False
        EndIf
    Else
        _W10Log("勾选成功：" & $sDesc & "（原本已选中，无需重复点击）")
    EndIf
    Return True
EndFunc

; ============================================================================
; 入口 1：启动登录 / 手动点「管理员登录」按钮
;   _EnsureCutApp() 已把 802 G0653 打开并最大化，这里接着做管理员登陆。
;   $bFromStart=True 表示软件刚启动（受 enabled 开关控制）；手动按钮调用时
;   即使 enabled=0 也允许执行（只要配置了下线软件路径）。
; ============================================================================
Func _W10Login()
    If Not $gW10Enabled Then Return
    _W10DoLogin()
EndFunc

Func _W10DoLogin()
    If _W10XpSkip() Then Return
    If $gAutoAppPath = "" Then
        _W10Log("!! 未配置下线软件路径，无法登录；请在设备设置页填写")
        _ShowDarkToast("未配置下线软件路径", "请先在「设备设置 → 下线机自动化」填写路径。")
        Return
    EndIf
    _W10Log("=== 管理员登录流程开始 ===")
    Local $hMain = WinGetHandle($gW10TitleMain)
    If $hMain = 0 Then
        ; 手动点登录按钮时若软件没开，先尝试打开
        _W10Log("主窗口不存在，尝试启动下线软件")
        Run($gAutoAppPath)
        $hMain = WinWait($gW10TitleMain, "", $gW10WaitSec)
    EndIf
    If $hMain = 0 Then
        _W10Log("!! 未找到主窗口 " & $gW10TitleMain & "，跳过")
        Return
    EndIf
    WinSetState($hMain, "", @SW_MAXIMIZE)
    WinActivate($hMain)

    ; 若登录框已存在，直接走登录框；否则点「设置」→「管理员登陆」菜单
    Local $hDlg = WinGetHandle($gW10TitleLogin)
    If $hDlg = 0 Then
        _W10Log("尝试打开管理员登陆菜单（菜单项用坐标，见 config.ini menuX/menuY）")
        If $gW10MenuClicks Then
            Local $mx = Int(IniRead($gConfigPath, "win10", "menuSetX", "0"))
            Local $my = Int(IniRead($gConfigPath, "win10", "menuSetY", "0"))
            Local $ix = Int(IniRead($gConfigPath, "win10", "menuLoginX", "0"))
            Local $iy = Int(IniRead($gConfigPath, "win10", "menuLoginY", "0"))
            If $mx > 0 And $my > 0 Then
                Local $aPos = WinGetPos($hMain)
                MouseClick("left", $aPos[0] + $mx, $aPos[1] + $my, 1, 0)
                Sleep(300)
                If $ix > 0 And $iy > 0 Then
                    MouseClick("left", $aPos[0] + $ix, $aPos[1] + $iy, 1, 0)
                    Sleep(300)
                EndIf
            Else
                _W10Log("!! 未配置菜单坐标 menuSetX/menuSetY，无法自动点菜单；请在 config.ini 填写或手动登陆")
            EndIf
        EndIf
        $hDlg = WinWait($gW10TitleLogin, "", $gW10WaitSec)
    EndIf

    If $hDlg = 0 Then
        _W10Log("未出现管理员登陆对话框（可能已登录或需手动点菜单），跳过")
        Return
    EndIf

    ; 用户下拉 + 密码框 + 登陆按钮
    Local $hUser = _W10Ctrl($hDlg, $W10_CLS_COMBO, $gW10InstLoginUser)
    Local $hPwd  = _W10Ctrl($hDlg, $W10_CLS_EDIT, $gW10InstLoginPwd)
    Local $hBtn  = _W10Ctrl($hDlg, $W10_CLS_BTN, $gW10InstLoginBtn)
    _W10Log("登录控件：user=" & $hUser & " pwd=" & $hPwd & " btn=" & $hBtn)

    If $hUser <> 0 And $gW10User <> "" Then _W10SetText($hDlg, $hUser, $gW10User, "用户名")
    If Not _W10SetText($hDlg, $hPwd, $gW10Pwd, "天海下线机软件管理员密码") Then
        _W10Log("!! 密码框定位失败，终止登录（避免误操作）")
        Return
    EndIf
    _W10Click($hDlg, $hBtn, "管理员登陆按钮")

    If WinWaitNotActive($gW10TitleLogin, "", $gW10WaitSec) Then
        _W10Log("登录完成，对话框已关闭")
    Else
        _W10Log("!! 登录对话框仍存在，请现场检查密码/用户名是否正确")
    EndIf
    _W10Log("=== 管理员登录流程结束 ===")
EndFunc

; 手动点「重新填数」：把当前任务数据重新填进 802 G0653
Func _W10RefillCurrent()
    If $gAutoAppPath = "" Then
        _W10Log("!! 未配置下线软件路径，无法重新填数")
        _ShowDarkToast("未配置下线软件路径", "请先在「设备设置 → 下线机自动化」填写路径。")
        Return
    EndIf
    If $gAutoRunning Then
        _W10Log("!! 自动化正在运行，忽略重复重新填数请求")
        Return
    EndIf
    _W10Log("=== 手动重新填数（按钮）===")
    $gAutoRunning = True
    $gAbortAuto = False
    _AutoOverlayShow()
    _W10FillTask(_CurrentTask())
    If $gAbortAuto Then
        _W10Log("!! 手动重新填数已被 ESC 中断")
        $gAbortAuto = False
    EndIf
    $gAutoRunning = False
    _AutoOverlayHide()
EndFunc

; ============================================================================
; 入口 2：填当前任务数据（在 _DoStart 打印标签之后调用）
;   $a = _CurrentTask() 返回的任务数组，字段索引见 Api.au3
; ============================================================================
Func _W10FillTask($a)
    If Not $gW10Enabled Then Return
    If Not _W10Active() Then
        _W10Log("本机未启用或主窗口不存在，跳过填数")
        Return
    EndIf
    Local $bXp = _IsWinXP()
    _W10ResolveTitle()
    _W10Log("=== 任务填数开始  task=" & $a[$T_TASKNO] & "  目标=" & $gW10TitleMain & " ===")

    Local $hMain = WinGetHandle($gW10TitleMain)
    WinActivate($hMain)
    _W10Sleep(150)
    If $gAbortAuto Then Return

    Local $sLen = _W10Num($a[$T_LENGTH])
    Local $sDia = _W10Num($a[$T_SECTION])
    Local $sLeft = _W10StripNum($a[$T_STRIP_L])
    Local $sRight = _W10StripNum($a[$T_STRIP_R])
    Local $sMode = "坐标"

    ; 是否配置了坐标：长度框坐标有值即认为是坐标模式
    Local $bByPos = ($gW10Pos[0][0] > 0 And $gW10Pos[0][1] > 0)
    If $bXp Then
        ; XP 的 802S 不是 WinForms 程序，控件句柄定位不可用，一律走坐标点击 + 键盘输入
        $sMode = "XP坐标"
        If Not $bByPos Then
            _W10Log("!! XP 尚未配置填数坐标，请到「设备设置 → 填数坐标设置」逐项抓取后再试")
            Return
        EndIf
        $bByPos = True
    EndIf
    If Not $bByPos Then
        $sMode = "INSTANCE"
        _W10Log("未配置填数坐标，回退到 INSTANCE 方式（建议到设备设置抓取坐标，更稳定）")
    EndIf

    ; 1. 长度输入框
    If $gAbortAuto Then Return
    If $bByPos Then
        If Not _W10SetTextXY(0, $sLen, "长度") Then Return
    Else
        Local $hLen = _W10Ctrl($hMain, $W10_CLS_EDIT, $gW10InstLength)
        If $hLen = 0 Then
            _W10Log("长度框 instance=" & $gW10InstLength & " 未命中，扫描主窗口 EDIT：")
            _W10DumpEdits($hMain, "主窗口")
            $hLen = _W10FindLengthCtrl($hMain)
        EndIf
        If Not _W10SetText($hMain, $hLen, $sLen, "长度") Then
            _W10Log("!! 长度框定位失败，终止本条任务填数")
            Return
        EndIf
    EndIf

    ; 2. 点主线 → 弹出头部设置
    If $bByPos Then
        If Not _W10ClickXY(1, "主线") Then Return
    Else
        Local $hLine = _W10Ctrl($hMain, $W10_CLS_WND8, $gW10InstMainLine)
        If Not _W10Click($hMain, $hLine, "主线图形") Then Return
    EndIf
    _W10Sleep(400)
    If $gAbortAuto Then Return

    ; 3. 线径填写：点线中图标 → 点线径图标 → 线径输入框 → 加载（都在主线弹窗里，bPopup=True）
    If $bByPos Then
        If $gW10Pos[10][0] > 0 And $gW10Pos[10][1] > 0 Then
            _W10ClickXY(10, "线中图标", True)
            _W10Sleep(300)
            If $gAbortAuto Then Return
        Else
            _W10Log("线中图标坐标未采集，跳过该步")
        EndIf
        If $gW10Pos[11][0] > 0 And $gW10Pos[11][1] > 0 Then
            _W10ClickXY(11, "线径图标", True)
            _W10Sleep(300)
            If $gAbortAuto Then Return
        Else
            _W10Log("线径图标坐标未采集，跳过该步")
        EndIf
        ; 线径输入框：点线径图标后弹窗里才出现输入框，激活弹窗再填
        If Not _W10SetTextXY(2, $sDia, "线径", True) Then Return
        If $gW10Pos[12][0] > 0 And $gW10Pos[12][1] > 0 Then
            _W10ClickXY(12, "加载按键", True)
            _W10Sleep(400)
            If $gAbortAuto Then Return
        Else
            _W10Log("加载按键坐标未采集，跳过该步")
        EndIf
    Else
        ; INSTANCE 回退：线中/线径图标/加载是无句柄图形，只能直接填线径 EDIT
        Local $hDiaWin = WinGetHandle($gW10TitleHead)
        If $hDiaWin = 0 Then $hDiaWin = WinGetHandle("")
        Local $hDia = _W10Ctrl($hDiaWin, $W10_CLS_EDIT, $gW10InstDiaEdit)
        If Not _W10SetText($hDiaWin, $hDia, $sDia, "线径") Then Return
    EndIf

    ; 4. 点击线左端 → 弹出左剥皮设置
    If $bByPos Then
        If Not _W10ClickXY(3, "线左端") Then Return
    ElseIf $gW10InstLeftEnd > 0 Then
        Local $hLeft = _W10Ctrl($hMain, $W10_CLS_WND8, $gW10InstLeftEnd)
        _W10Click($hMain, $hLeft, "线束左端图形")
    EndIf
    _W10Sleep(300)
    If $gAbortAuto Then Return

    ; 5. 左剥皮勾选 + 左剥皮长度（头部设置弹窗里，bPopup=True）
    Local $hHead = WinGetHandle($gW10TitleHead)
    If $bByPos Then
        ; 目标状态由剥皮长度决定（>0 才勾），真实点击并由本程序记录状态避免反向
        _W10CheckByXY(4, "左剥皮勾选", (Number($sLeft) > 0))
        If Not _W10SetTextXY(5, $sLeft, "左剥皮长度", True, True) Then Return
    Else
        If $hHead = 0 Then
            _W10Log("!! 未找到头部设置窗口，终止剥皮设置")
            Return
        EndIf
        WinActivate($hHead)
        Sleep(150)
        Local $hLChk = _W10Ctrl($hHead, $W10_CLS_BTN, $gW10InstLeftStripChk)
        Local $hLEdt = _W10Ctrl($hHead, $W10_CLS_EDIT, $gW10InstLeftStripEdit)
        _W10Check($hHead, $hLChk, "左剥皮勾选")
        _W10SetText($hHead, $hLEdt, $sLeft, "左剥皮长度")
    EndIf

    ; 6. 点击线右端 → 弹出右剥皮设置
    If $gAbortAuto Then Return
    If $bByPos Then
        If Not _W10ClickXY(6, "线右端") Then Return
    Else
        WinActivate($hMain)
        _W10Sleep(120)
    EndIf
    _W10Sleep(300)
    If $gAbortAuto Then Return

    ; 7. 右剥皮勾选 + 右剥皮长度（头部设置弹窗里，bPopup=True）
    If $bByPos Then
        _W10CheckByXY(7, "右剥皮勾选", (Number($sRight) > 0))
        If Not _W10SetTextXY(8, $sRight, "右剥皮长度", True, True) Then Return
    Else
        $hHead = WinGetHandle($gW10TitleHead)
        If $hHead = 0 Then
            _W10Log("!! 未找到头部设置窗口，终止剥皮设置")
            Return
        EndIf
        WinActivate($hHead)
        Sleep(150)
        Local $hRChk = _W10Ctrl($hHead, $W10_CLS_BTN, $gW10InstRightStripChk)
        Local $hREdt = _W10Ctrl($hHead, $W10_CLS_EDIT, $gW10InstRightStripEdit)
        _W10Check($hHead, $hRChk, "右剥皮勾选")
        _W10SetText($hHead, $hREdt, $sRight, "右剥皮长度")
    EndIf

    ; 8. 点击退出（头部设置弹窗里，bPopup=True）
    If $bByPos Then
        If Not _W10ClickXY(9, "退出", True) Then Return
    Else
        $hHead = WinGetHandle($gW10TitleHead)
        Local $hExit = _W10Ctrl($hHead, $W10_CLS_BTN, $gW10InstExit)
        _W10Click($hHead, $hExit, "退出（关闭头部设置）")
    EndIf

    _W10Log("=== 任务填数结束（" & $sMode & "）===")
    _ApiDeviceLogFlush()   ; 本条任务日志一次性上报服务器
EndFunc

; ---- 可中断等待：ESC 置 $gAbortAuto=True 后立即返回，自动化流程据此提前退出 ----
Func _W10Sleep($iMs)
    If $iMs <= 0 Then Return
    Local $t = TimerInit()
    While TimerDiff($t) < $iMs
        If $gAbortAuto Then Return
        Sleep(20)
    WEnd
EndFunc

; 从 "1.5mm²" / "0.75" / "4.5" 里取数字部分，避免把单位填进软件
Func _W10Num($s)
    Local $v = StringRegExpReplace(String($s), "[^\d\.]", "")
    If $v = "" Then Return "0"
    Return $v
EndFunc

; 剥皮长度统一为一位小数：7 → 7.0，4.5 → 4.5，空值 → 0.0
Func _W10StripNum($s)
    Return StringFormat("%.1f", Number(_W10Num($s)))
EndFunc
