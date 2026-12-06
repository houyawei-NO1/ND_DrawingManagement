; 编译图标统一使用 Qt 工程里的 logo.ico（相对本脚本目录）
#Icon "..\ND_DrawingManagement_PC\logo.ico"

#include <GUIConstantsEx.au3>
#include <WindowsConstants.au3>
#include <EditConstants.au3>
#include <ComboConstants.au3>
#include <StaticConstants.au3>
#include <GuiListView.au3>
#include <GuiImageList.au3>
#include <GuiEdit.au3>
#include <ScrollBarsConstants.au3>
#include <TrayConstants.au3>
#include <WinAPI.au3>
#include <WinAPIConstants.au3>
#include <ButtonConstants.au3>
#include <Misc.au3>

#include "Config.au3"
#include "Json.au3"
#include "Http.au3"
#include "Api.au3"
#include "Print.au3"
#include "Win10App.au3"   ; 依赖 Api.au3 里的 $T_* 常量，必须放在它之后

Opt("GUIOnEventMode", 0)
Opt("TrayOnEventMode", 1)
Opt("TrayMenuMode", 3)

; 单实例：从桌面/托盘图标重复双击时不再启动第二个进程，
; 直接把已运行的窗口调到最前面，然后退出本次启动。
If _Singleton("ND_DrawingManagement_Device", 1) = 0 Then
    Local $aWin[2] = ["下线任务", "设备任务"]
    For $i = 0 To 1
        If WinExists($aWin[$i]) Then
            WinSetState($aWin[$i], "", @SW_SHOW)
            WinActivate($aWin[$i])
            ExitLoop
        EndIf
    Next
    Exit
EndIf

; 接管 COM 异常：WinHttp 连不上服务器时不再弹 AutoIt 原生错误框，改由 _ShowServerError 提示
Global $gComErrHook
$gComErrHook = ObjEvent("AutoIt.Error", "_ComErrorHandler")

Global $gTasks[1][$T_COLS]
Global $gCurrent = 0
Global $gNeedInitialPending = True   ; 首次成功加载任务时，定位到第一条非已完成数据
; 版本号唯一基准：build_device.ps1 从这里读取，统一用 AutoIt 3.3.16.1 只编 32 位安装包。
; 格式 yyyyMMdd（不再带 -bXX），后缀固定 -x86：XP 与 Win10 共用，上位机文件名校验也要求这个后缀。
; 同一天多次构建会覆盖同名包，版本号不变；需要重装时直接在主界面点「检查更新」下载覆盖。
Global $gAppVerBase = "20261130"
Global $gAppArch = "x86"
Global $gAppVer = $gAppVerBase & "-" & $gAppArch
Global Const $CLR_BTN_GREEN = 0x2E8B57
Global Const $CLR_BTN_RED = 0xC0392B
Global Const $CLR_BTN_NEUTRAL = 0x3A4258
Global Const $FLOAT_W = 430
Global Const $FLOAT_H = 770   ; 底部：3 个自动化按钮 + 操作日志区（原 560）
Global $gFloatLogH = 140      ; 日志框实际高度（小屏幕自动压缩）

; 浮窗鼠标穿透：只有按钮能点，其余区域鼠标事件送到下层第三方软件
Global $gClickThrough = 1     ; 由 config.ini [float] clickThrough 覆盖
Global $gAutoOperate = 1      ; 「自动操作」勾选框：1=开始后自动填数，0=只打印等人工
Global $gFloatTransparent = False   ; 当前是否已加 WS_EX_TRANSPARENT
Global $gFloatOpacity = 100   ; 浮窗视觉透明度 10~100（100=不透明），由 [float] opacity 覆盖
Global $gMainW = 1000
Global $gMainH = 650
Global $gCurTab = 0                   ; 当前主界面 Tab：0 全部 / 1 未完成 / 2 已完成
Global $gMaximizedCutTitle = ""       ; _MaximizeCutApp 命中的实际窗口标题（日志区分 802S / 802 G0653）
Global $gBlockStartUntil = 0          ; 改派拦截后短时间内抑制回车/点击自动开始，避免误开工下一条

Global $hFloat, $hMain, $hSet
Global $hAutoOverlay = 0, $lblAutoHint1, $lblAutoHint2  ; 自动化运行提示窗（半透明黑、鼠标穿透）
Global $hReassignOverlay = 0, $lblReassignHint1, $lblReassignHint2 ; 通用半透明黑提示窗（改派/失败/保存等）
Global $lblFloatTitle, $lblTaskNo, $lblSeq, $lblBatchBig, $lblPlan, $lblBatchNo, $lblOperator
Global $lblCircuit, $lblSection, $lblLength, $lblStripL, $lblStripR, $lblWorkL, $lblWorkR
Global $lblQty, $lblStatus
Global $btnPrev, $btnNext, $btnStart, $btnConfirm, $btnMain, $btnTray, $btnFloatRefresh
Global $btnOpenApp, $btnW10LoginBtn, $btnRefill, $chkAutoOp
; 单个 ListView + 自绘标签按钮，避免原生 Tab 的白色客户区
Global $lvTasks = 0
Global $btnTabAll, $btnTabPending, $btnTabDone
Global $btnRefresh, $btnSetCurrent, $btnMainPrint, $btnMainStart, $btnMainConfirm, $btnBackFloat, $btnSettings
Global $btnCheckUpdate, $lblVersion
Global $btnFilterAll, $btnFilterPending, $btnFilterDoing, $btnFilterDone
Global $gStatusFilter = -1   ; -1=全部，1=待生产，2=进行中，3=已完成（设备端无待派工/已作废）
Global $lblPrinterInfo, $btnPrinterTest, $btnEnumPrinters
Global $inpServer, $cmbMachine, $inpDeviceKey, $cmbPrinter
Global $inpOperator, $inpPaperW, $inpPaperH, $inpGap, $inpFont, $inpNewPassword, $inpBundleSectionLimit
Global $inpAppPath, $inpW10Pwd, $chkClickThrough, $sldOpacity, $lblOpacity
Global $inpMainOperator = 0, $btnBrowseApp = 0
Global $btnSetSave, $btnSetCancel, $btnOpenPosSet
; 填数坐标设置窗口
Global $hPosSet, $inpPosX[13], $inpPosY[13], $btnPosCap[13]
Global $btnPosSave, $btnPosCancel, $gCapIdx = -1
Global $lblDetail
Global $gMapAll[1], $gMapPending[1], $gMapDone[1]
Global $gLastSelLv = 0, $gLastSelIdx = -1  ; 轮询缓存：上次选中的 ListView + 行号
; 快捷键：回车=开始/打印；ESC=中断正在运行的自动化填数
; $gAbortAuto / $gAutoRunning 均在 Win10App.au3 顶部声明（include 在前）

_ConfigLoad()
_BuildUi()
; 主界面「操作员」输入框：离开输入框（EN_KILLFOCUS）即保存，不需要设置密码
GUIRegisterMsg($WM_COMMAND, "_OnMainOperatorCmd")
_LogLine("系统：" & @OSVersion & "（build " & @OSBuild & "），目标下线软件：" & _TargetCutAppName())
_EnsureCutApp()   ; 启动下线机控制软件（802S / 802 G0653）并最大化，失败提示手动打开
_W10Login()       ; Win10 802 G0653：自动管理员登陆（XP/未启用时内部直接返回）

; 快捷键：回车触发「开始/打印」（输入框内除外），ESC 强制中断自动化
HotKeySet("{ENTER}", "_OnEnterStart")
HotKeySet("{ESC}", "_OnEscAbort")

; 每 50ms 主动查一次 ListView 选中状态（AdLib 在 GUIGetMsg 阻塞等待期间也会触发）
AdLibRegister("_PollSelection", 50)

; 启动时也尝试连服务器：连不上就弹友好提示，而不是让 WinHttp 抛 COM 原生错误框
If $gRefreshOnStart Then _RefreshTasks(True)
_UpdateFloat()

TrayCreateItem("显示浮窗")
TrayItemSetOnEvent(-1, "_TrayShowFloat")
TrayCreateItem("主界面")
TrayItemSetOnEvent(-1, "_TrayShowMain")
TrayCreateItem("")
TrayCreateItem("退出")
TrayItemSetOnEvent(-1, "_TrayExit")
TraySetOnEvent($TRAY_EVENT_PRIMARYDOUBLE, "_TrayShowFloat")
TraySetToolTip("下线机设备端 - " & $gMachineName)

; 浮窗鼠标穿透：每 80ms 检测鼠标是否落在按钮矩形内，动态加/去掉 WS_EX_TRANSPARENT
If $gClickThrough Then AdlibRegister("_FloatClickThroughTick", 80)

While 1
    Local $aMsg = GUIGetMsg(1)
    Local $id = $aMsg[0]
    Local $win = $aMsg[1]

    If $id = $GUI_EVENT_CLOSE Then
        If $win = $hFloat Then
            GUISetState(@SW_HIDE, $hFloat)
        ElseIf $win = $hMain Then
            GUISetState(@SW_HIDE, $hMain)
            GUISetState(@SW_SHOW, $hFloat)
        ElseIf $win = $hSet Then
            GUISetState(@SW_HIDE, $hSet)
        ElseIf $win = $hPosSet Then
            GUISetState(@SW_HIDE, $hPosSet)
        EndIf
        ContinueLoop
    EndIf

    If $id = $GUI_EVENT_PRIMARYDOWN And $win = $hFloat Then _FloatDrag()

    If $win = $hFloat Then
        Select
            Case $id = $btnPrev
                _PrevTask()
            Case $id = $btnNext
                _NextTask()
            Case $id = $btnStart
                _DoStart()
            Case $id = $btnConfirm
                _DoConfirm()
            Case $id = $btnMain
                GUISetState(@SW_HIDE, $hFloat)
                GUISetState(@SW_SHOW, $hMain)
                _RefreshTasks(False)   ; 从浮窗进主界面时自动刷新一次任务列表
            Case $id = $btnTray
                GUISetState(@SW_HIDE, $hFloat)
            Case $id = $btnFloatRefresh
                _RefreshTaskButton()
            Case $id = $chkAutoOp
                If $gAutoOperate = 0 Then
                    ; 开启前先由人工把第三方软件校准到已知状态，程序才能可靠地避免重复反选
                    Local $iCalibrate = MsgBox(49, "界面状态校准", _
                        "开启自动操作前，请先在下线软件中完成界面校准：" & @CRLF & @CRLF & _
                        "1. 打开线束两端的剥皮设置。" & @CRLF & _
                        "2. 确认「左剥皮」和「右剥皮」都已经勾选。" & @CRLF & _
                        "3. 校准完成后回到本窗口，点击「确定」。" & @CRLF & @CRLF & _
                        "程序将把当前状态保存为：左剥皮=已勾选，右剥皮=已勾选。" & @CRLF & _
                        "点击「取消」则不开启自动操作。")
                    If $iCalibrate = 2 Then
                        $gAutoOperate = 0
                        _LogLine("取消界面状态校准，「自动操作」保持关闭")
                    Else
                        $gAutoOperate = 1
                        $gW10StripState[0] = 1
                        $gW10StripState[1] = 1
                        _LogLine("界面状态校准完成：左剥皮=已勾选，右剥皮=已勾选")
                        _LogLine("已勾选「自动操作」：开始/打印时自动填数")
                    EndIf
                Else
                    $gAutoOperate = 0
                    _LogLine("已取消「自动操作」：开始只打印，请手动填写后点「已完成」")
                EndIf
                _UpdateAutoOpBtn()
                IniWrite($gConfigPath, "float", "autoOperate", String($gAutoOperate))
            Case $id = $btnOpenApp
                _EnsureCutApp(True)      ; 手动打开下线软件（强制，不受 auto.enabled 限制）
            Case $id = $btnW10LoginBtn
                _W10DoLogin()            ; 管理员登录（手动触发）
            Case $id = $btnRefill
                If UBound($gTasks) <= 1 Then
                    _LogLine("!! 没有当前任务，无法重新填数")
                    _ShowDarkToast("当前没有任务，无法填数。", "请先刷新任务列表。")
                Else
                    _W10RefillCurrent()  ; 重新填当前任务数据
                EndIf
        EndSelect
    ElseIf $win = $hMain Then
        Select
            Case $id = $btnTabAll
                _SwitchTab(0)
            Case $id = $btnTabPending
                _SwitchTab(1)
            Case $id = $btnTabDone
                _SwitchTab(2)
            Case $id = $btnFilterAll
                _ApplyStatusFilter(-1)
            Case $id = $btnFilterPending
                _ApplyStatusFilter(1)
            Case $id = $btnFilterDoing
                _ApplyStatusFilter(2)
            Case $id = $btnFilterDone
                _ApplyStatusFilter(3)
            Case $id = $btnRefresh
                _RefreshTasks(True)
            Case $id = $btnSetCurrent
                _MainSetCurrent()
            Case $id = $btnMainPrint
                _DoPrint()
            Case $id = $btnMainStart
                _DoStart()
            Case $id = $btnMainConfirm
                _DoConfirm()
            Case $id = $btnBackFloat
                GUISetState(@SW_HIDE, $hMain)
                GUISetState(@SW_SHOW, $hFloat)
            Case $id = $btnSettings
                _OpenSettings()
            Case $id = $btnCheckUpdate
                _DoCheckUpdate()
        EndSelect
    ElseIf $win = $hSet Then
        ; 拖动透明度滑块时实时更新百分比显示
        If $id = $sldOpacity Then GUICtrlSetData($lblOpacity, GUICtrlRead($sldOpacity) & "%")
        Select
            Case $id = $btnSetSave
                _SaveSettings()
            Case $id = $btnSetCancel
                GUISetState(@SW_HIDE, $hSet)
            Case $id = $btnEnumPrinters
                _EnumShowPrinters()
            Case $id = $btnBrowseApp
                ; 直接选择下线软件 exe（或桌面快捷方式），路径随设置一起保存到 config.ini
                Local $sExe = FileOpenDialog("选择下线软件程序", @DesktopDir, _
                    "可执行程序/快捷方式 (*.exe;*.lnk)", 1, "", $hSet)
                If Not @error And $sExe <> "" Then
                    GUICtrlSetData($inpAppPath, $sExe)
                    _LogLine("已选择下线软件：" & $sExe & "（点「保存」后生效）")
                EndIf
            Case $id = $btnPrinterTest
                _TestPrint()
            Case $id = $btnOpenPosSet
                _OpenPosSettings()
        EndSelect
    ElseIf $win = $hPosSet Then
        If $id = $btnPosSave Then
            _SavePosSettings()
        ElseIf $id = $btnPosCancel Then
            GUISetState(@SW_HIDE, $hPosSet)
        Else
            For $i = 0 To 12
                If $id = $btnPosCap[$i] Then
                    _CapturePos($i)
                    ExitLoop
                EndIf
            Next
        EndIf
    EndIf
WEnd

; ---- 快捷键处理 ----
; 回车：只要没有模态弹窗，一律等价于点「开始/打印」（不管焦点在哪个输入框）。
; 只有系统消息框(MsgBox)和本程序的设置类弹窗打开时，回车才交给它们自己处理。
Func _OnEnterStart()
    Local $sTitle = WinGetTitle("[ACTIVE]")
    If WinActive("[CLASS:#32770]") Or $sTitle = "设置密码" Or _
       $sTitle = "设备设置" Or $sTitle = "填数坐标设置" Then
        HotKeySet("{ENTER}")
        Send("{ENTER}")
        HotKeySet("{ENTER}", "_OnEnterStart")
        Return
    EndIf
    ; 第三方下线软件窗口里按回车是它自己的操作（如确认填数），不触发设备端开始/打印
    If $sTitle = $gW10TitleMain Or $sTitle = $gW10TitleHead Or $sTitle = $gW10TitleLogin Then Return
    _DoStart()
EndFunc

; ESC：自动化运行中强制中断；否则把 ESC 交给系统（关闭弹窗等）
Func _OnEscAbort()
    If $gAutoRunning Then
        $gAbortAuto = True
        _LogLine("!! 用户按 ESC，正在中断自动化操作…")
    EndIf
    HotKeySet("{ESC}")
    Send("{ESC}")
    HotKeySet("{ESC}", "_OnEscAbort")
EndFunc

; 主界面操作员输入框：EN_KILLFOCUS（离开输入框）时保存到 config.ini
Func _OnMainOperatorCmd($hWnd, $iMsg, $wParam, $lParam)
    If $inpMainOperator <> 0 And $lParam = GUICtrlGetHandle($inpMainOperator) Then
        Local $iCode = BitAND(BitShift($wParam, 16), 0xFFFF)
        If $iCode = $EN_KILLFOCUS Then _SaveMainOperator()
    EndIf
    Return $GUI_RUNDEFMSG
EndFunc

; 读取主界面操作员输入框并保存（空则回退为「操作员+机台号」）
Func _SaveMainOperator()
    If $inpMainOperator = 0 Then Return
    Local $s = StringStripWS(GUICtrlRead($inpMainOperator), 3)
    If $s = "" Then $s = "操作员" & $gMachineName
    If $s = $gOperator Then Return
    $gOperator = $s
    IniWrite($gConfigPath, "operator", "name", $gOperator)
    _LogLine("操作员已更新：" & $gOperator)
EndFunc

Func _StyleBtn($id, $color)
    Local $h = GUICtrlGetHandle($id)
    If $h Then DllCall("uxtheme.dll", "int", "SetWindowTheme", "hwnd", $h, "wstr", "", "wstr", "")
    GUICtrlSetBkColor($id, $color)
    GUICtrlSetColor($id, 0xFFFFFF)
    GUICtrlSetFont($id, 11, 700)
EndFunc

; 「自动操作」状态按钮：用文字「开/关」+ 与整窗一致的颜色区分状态
; 开 = 绿底白字（同「开始/打印」），关 = 中性灰底浅灰字（同其它按钮）
Func _UpdateAutoOpBtn()
    If $chkAutoOp = 0 Then Return
    If $gAutoOperate Then
        GUICtrlSetData($chkAutoOp, "自动操作：开")
        _StyleBtn($chkAutoOp, $CLR_BTN_GREEN)
        GUICtrlSetColor($chkAutoOp, 0xFFFFFF)
    Else
        GUICtrlSetData($chkAutoOp, "自动操作：关")
        _StyleBtn($chkAutoOp, $CLR_BTN_NEUTRAL)
        GUICtrlSetColor($chkAutoOp, 0x9FB0C9)
    EndIf
    GUICtrlSetFont($chkAutoOp, 10, 700)
EndFunc

Func _ColorRef($r, $g, $b)
    Return $b * 65536 + $g * 256 + $r
EndFunc

Func _FloatLabel($text, $y, $h, $size = 16, $color = 0xC8D2E4, $x = 16, $w = 398, $iStyle = 0)
    Local $id = GUICtrlCreateLabel($text, $x, $y, $w, $h, $iStyle)
    GUICtrlSetFont($id, $size, 400)
    GUICtrlSetColor($id, $color)
    Return $id
EndFunc

Func _BuildUi()
    $gMainW = @DesktopWidth - 40
    If $gMainW < 1000 Then $gMainW = 1000
    $gMainH = @DesktopHeight - 80
    If $gMainH < 620 Then $gMainH = 620

    ; 浮窗高度自适应：小屏幕（远程桌面/1280×720 以下）压缩日志区，保证不超出屏幕顶
    Local $iFloatH = $FLOAT_H
    Local $iAvailH = @DesktopHeight - 46
    If $iFloatH > $iAvailH Then $iFloatH = $iAvailH
    ; 日志框从 y=612 开始，高度随窗口实际高度伸缩（最少 40）
    $gFloatLogH = $iFloatH - 612 - 14
    If $gFloatLogH < 40 Then $gFloatLogH = 40

    $hFloat = GUICreate("下线任务", $FLOAT_W, $iFloatH, -1, -1, $WS_POPUP, BitOR($WS_EX_TOPMOST, $WS_EX_TOOLWINDOW))
    GUISetBkColor(0x22293C, $hFloat)
    WinMove($hFloat, "", @DesktopWidth - $FLOAT_W - 8, @DesktopHeight - $iFloatH - 42, $FLOAT_W, $iFloatH)
    $lblFloatTitle = GUICtrlCreateLabel("南都汽车  " & $gMachineName, 16, 10, 280, 32)
    GUICtrlSetFont($lblFloatTitle, 18, 700)
    GUICtrlSetColor($lblFloatTitle, 0xDCEAFF)
    $btnMain = GUICtrlCreateButton("主界面", 340, 10, 76, 34)
    _StyleBtn($btnMain, $CLR_BTN_NEUTRAL)

    ; 顶部三行：任务 + 原表序号同一行 / 型号（大号）/ 计划
    $lblTaskNo = _FloatLabel("", 48, 28, 18, 0xFFFFFF, 16, 214)
    GUICtrlSetFont($lblTaskNo, 18, 700)
    $lblSeq = _FloatLabel("", 48, 28, 18, 0xFFFFFF, 234, 180, $SS_RIGHT)
    GUICtrlSetFont($lblSeq, 18, 700)
    $lblBatchBig = _FloatLabel("", 84, 32, 18, 0xFFFFFF)   ; 型号（大号）
    GUICtrlSetFont($lblBatchBig, 18, 700)

    $lblPlan = _FloatLabel("", 120, 40, 14)    ; 计划（PC 端 cut_plan.name / 日期，超长自动换行）
    $lblBatchNo = _FloatLabel("", 164, 22)     ; 批次号
    $lblOperator = _FloatLabel("", 186, 22)
    $lblCircuit = _FloatLabel("", 208, 22)
    $lblSection = _FloatLabel("", 230, 22)
    $lblLength = _FloatLabel("", 252, 22)
    $lblStripL = _FloatLabel("", 274, 22)
    $lblStripR = _FloatLabel("", 296, 22)
    $lblWorkL = _FloatLabel("", 318, 34, 14)
    $lblWorkR = _FloatLabel("", 352, 34, 14)

    $lblQty = GUICtrlCreateLabel("", 16, 394, 190, 32)
    GUICtrlSetFont($lblQty, 16, 700)
    GUICtrlSetColor($lblQty, 0x43CF7C)
    $lblStatus = GUICtrlCreateLabel("", 214, 394, 200, 32)
    GUICtrlSetFont($lblStatus, 16, 700)
    GUICtrlSetColor($lblStatus, 0x9FB0C9)

    $btnPrev = GUICtrlCreateButton("上一条", 16, 440, 80, 46)
    $btnNext = GUICtrlCreateButton("下一条", 104, 440, 80, 46)
    $btnStart = GUICtrlCreateButton("开始/打印", 192, 440, 110, 46)
    $btnConfirm = GUICtrlCreateButton("已完成", 310, 440, 104, 46)
    $btnTray = GUICtrlCreateButton("最小化", 16, 492, 192, 40)
    $btnFloatRefresh = GUICtrlCreateButton("刷新任务", 222, 492, 192, 40)
    _StyleBtn($btnPrev, $CLR_BTN_NEUTRAL)
    _StyleBtn($btnNext, $CLR_BTN_NEUTRAL)
    _StyleBtn($btnStart, $CLR_BTN_GREEN)
    _StyleBtn($btnConfirm, $CLR_BTN_RED)
    _StyleBtn($btnTray, $CLR_BTN_NEUTRAL)
    _StyleBtn($btnFloatRefresh, $CLR_BTN_GREEN)

    ; ---- 最小化下方：自动操作状态按钮 + 3 个自动化快捷按钮 ----
    ; 与普通按钮同款自绘风格，「开/关」文字 + 绿/灰底色让状态一眼可辨
    $chkAutoOp = GUICtrlCreateButton("自动操作", 16, 538, 96, 40)
    _UpdateAutoOpBtn()
    $btnOpenApp = GUICtrlCreateButton("下线软件", 116, 538, 96, 40)
    $btnW10LoginBtn = GUICtrlCreateButton("管理员登录", 216, 538, 96, 40)
    $btnRefill = GUICtrlCreateButton("重新填数", 316, 538, 98, 40)
    _StyleBtn($btnOpenApp, $CLR_BTN_NEUTRAL)
    _StyleBtn($btnW10LoginBtn, $CLR_BTN_NEUTRAL)
    _StyleBtn($btnRefill, $CLR_BTN_NEUTRAL)

    ; ---- 底部：自动化操作日志窗口（任务栏上方）----
    GUICtrlCreateLabel("自动化操作日志", 16, 588, 200, 20)
    GUICtrlSetColor(-1, 0x9FB0C9)
    GUICtrlSetFont(-1, 10, 600)
    GUICtrlCreateLabel("打印 / 自动化实时提示", 250, 588, 164, 20)
    GUICtrlSetColor(-1, 0x6B7C93)
    GUICtrlSetFont(-1, 9)
    $gLogFloatEdit = GUICtrlCreateEdit("", 16, 612, 398, $gFloatLogH, _
        BitOR($ES_READONLY, $ES_MULTILINE, $WS_VSCROLL, $ES_AUTOVSCROLL))
    GUICtrlSetBkColor(-1, 0x11151F)
    GUICtrlSetColor(-1, 0xC8D4E4)
    GUICtrlSetFont(-1, 9, 400, 0, "Consolas")

    GUISetState(@SW_SHOW, $hFloat)
    _FloatSetOpacity($gFloatOpacity)   ; 应用启动时配置的透明度

    ; 自动化运行提示窗：屏幕居中、半透明黑、置顶但鼠标穿透，避免挡住第三方软件的自动点击
    $hAutoOverlay = GUICreate("自动化运行中", 560, 180, -1, -1, $WS_POPUP, _
        BitOR($WS_EX_TOPMOST, $WS_EX_TOOLWINDOW, $WS_EX_LAYERED, $WS_EX_TRANSPARENT))
    GUISetBkColor(0x000000, $hAutoOverlay)
    $lblAutoHint1 = GUICtrlCreateLabel("自动化运行中，请勿操作鼠标和键盘。", 20, 48, 520, 44, $SS_CENTER)
    GUICtrlSetFont($lblAutoHint1, 16, 700, 0, "Microsoft YaHei")
    GUICtrlSetColor($lblAutoHint1, 0xFFFFFF)
    GUICtrlSetBkColor($lblAutoHint1, $GUI_BKCOLOR_TRANSPARENT)
    $lblAutoHint2 = GUICtrlCreateLabel("按ESC退出本次自动化", 20, 104, 520, 36, $SS_CENTER)
    GUICtrlSetFont($lblAutoHint2, 12, 600, 0, "Microsoft YaHei")
    GUICtrlSetColor($lblAutoHint2, 0xC8D2E4)
    GUICtrlSetBkColor($lblAutoHint2, $GUI_BKCOLOR_TRANSPARENT)
    GUISetState(@SW_HIDE, $hAutoOverlay)

    ; 通用半透明提示窗：与自动化提示同款（居中、半透明黑、置顶、鼠标穿透）
    $hReassignOverlay = GUICreate("提示", 620, 200, -1, -1, $WS_POPUP, _
        BitOR($WS_EX_TOPMOST, $WS_EX_TOOLWINDOW, $WS_EX_LAYERED, $WS_EX_TRANSPARENT))
    GUISetBkColor(0x000000, $hReassignOverlay)
    $lblReassignHint1 = GUICtrlCreateLabel("", 24, 40, 572, 52, $SS_CENTER)
    GUICtrlSetFont($lblReassignHint1, 16, 700, 0, "Microsoft YaHei")
    GUICtrlSetColor($lblReassignHint1, 0xFFFFFF)
    GUICtrlSetBkColor($lblReassignHint1, $GUI_BKCOLOR_TRANSPARENT)
    $lblReassignHint2 = GUICtrlCreateLabel("", 24, 104, 572, 68, $SS_CENTER)
    GUICtrlSetFont($lblReassignHint2, 12, 600, 0, "Microsoft YaHei")
    GUICtrlSetColor($lblReassignHint2, 0xC8D2E4)
    GUICtrlSetBkColor($lblReassignHint2, $GUI_BKCOLOR_TRANSPARENT)
    GUISetState(@SW_HIDE, $hReassignOverlay)

    $hMain = GUICreate("设备任务 - " & $gMachineName, $gMainW, $gMainH, 20, 20)
    GUISetBkColor(0x2B3046, $hMain)
    ; 自绘标签按钮 + 单个 ListView：彻底避开原生 Tab 的白色客户区
    $btnTabAll = GUICtrlCreateButton("全部任务", 18, 10, 106, 28)
    $btnTabPending = GUICtrlCreateButton("未完成任务", 130, 10, 124, 28)
    $btnTabDone = GUICtrlCreateButton("已完成任务", 260, 10, 124, 28)
    _RefreshTabButtons()
    $lvTasks = _CreateTaskList(18, 72, $gMainW - 36, $gMainH - 392)

    ; 状态筛选：四个按钮，风格与主按钮一致；设备端任务已分配，不显示待派工/已作废
    GUICtrlCreateLabel("状态：", $gMainW - 392, 46, 52, 22)
    GUICtrlSetColor(-1, 0xC8D2E4)
    $btnFilterAll = GUICtrlCreateButton("全部", $gMainW - 336, 40, 62, 28)
    $btnFilterPending = GUICtrlCreateButton("待生产", $gMainW - 268, 40, 62, 28)
    $btnFilterDoing = GUICtrlCreateButton("进行中", $gMainW - 200, 40, 62, 28)
    $btnFilterDone = GUICtrlCreateButton("已完成", $gMainW - 132, 40, 62, 28)
    _RefreshFilterButtons()

    $lblDetail = GUICtrlCreateLabel("", 18, $gMainH - 310, $gMainW - 36, 150)
    GUICtrlSetFont($lblDetail, 12, 400)
    GUICtrlSetColor($lblDetail, 0xDCE6F5)
    GUICtrlSetBkColor($lblDetail, 0x1F2536)

    ; 主界面底部操作日志（与浮窗同一份内容）
    GUICtrlCreateLabel("自动化操作日志", 18, $gMainH - 144, 200, 18)
    GUICtrlSetColor(-1, 0x9FB0C9)
    $gLogMainEdit = GUICtrlCreateEdit("", 18, $gMainH - 124, $gMainW - 36, 68, _
        BitOR($ES_READONLY, $ES_MULTILINE, $WS_VSCROLL, $ES_AUTOVSCROLL))
    GUICtrlSetBkColor(-1, 0x11151F)
    GUICtrlSetColor(-1, 0xC8D4E4)
    GUICtrlSetFont(-1, 9, 400, 0, "Consolas")

    ; 版本号 + 检查更新统一放到右下角，排在「设备设置」右边，不再占用上方信息区
    Local $by = $gMainH - 52
    Local $rightW = 470
    ; 小屏隐藏版本号，把空间让给「操作员」输入框
    If $gMainW < 1250 Then $rightW = 300
    Local $bWide = ($rightW >= 470)
    Local $rx = $gMainW - $rightW - 16
    $btnRefresh = GUICtrlCreateButton("刷新", 16, $by, 70, 36)
    $btnSetCurrent = GUICtrlCreateButton("设为当前任务", 90, $by, 110, 36)
    $btnMainPrint = GUICtrlCreateButton("打印标签", 204, $by, 80, 36)
    $btnMainStart = GUICtrlCreateButton("开始/打印", 288, $by, 96, 36)
    $btnMainConfirm = GUICtrlCreateButton("已完成", 388, $by, 72, 36)
    ; 操作员：主界面直接填写，离开输入框自动保存，不需要设置密码
    GUICtrlCreateLabel("操作员", 466, $by + 8, 48, 24)
    GUICtrlSetColor(-1, 0xC8D2E4)
    Local $opW = $rx - 518 - 8
    If $opW < 90 Then $opW = 90
    $inpMainOperator = GUICtrlCreateInput($gOperator, 518, $by + 2, $opW, 32)
    GUICtrlSetFont($inpMainOperator, 11, 700)
    GUICtrlSetTip($inpMainOperator, "操作员姓名，随任务一起回传；离开输入框自动保存，无需密码")
    $btnBackFloat = GUICtrlCreateButton("返回浮窗", $rx, $by, 88, 36)
    $btnSettings = GUICtrlCreateButton("设备设置", $rx + 94, $by, 88, 36)
    $lblVersion = GUICtrlCreateLabel(($bWide ? "v" & $gAppVer : ""), $rx + 184, $by + 4, ($bWide ? 190 : 0), 28, $SS_RIGHT)
    GUICtrlSetFont($lblVersion, 12, 700)
    GUICtrlSetColor($lblVersion, 0xC8D2E4)
    $btnCheckUpdate = GUICtrlCreateButton("检查更新", ($bWide ? $rx + 374 : $rx + 188), $by, 96, 36)
    _StyleBtn($btnRefresh, $CLR_BTN_NEUTRAL)
    _StyleBtn($btnSetCurrent, $CLR_BTN_NEUTRAL)
    _StyleBtn($btnMainPrint, $CLR_BTN_NEUTRAL)
    _StyleBtn($btnMainStart, $CLR_BTN_GREEN)
    _StyleBtn($btnMainConfirm, $CLR_BTN_RED)
    _StyleBtn($btnBackFloat, $CLR_BTN_NEUTRAL)
    _StyleBtn($btnSettings, $CLR_BTN_NEUTRAL)
    _StyleBtn($btnCheckUpdate, $CLR_BTN_NEUTRAL)
    GUISetState(@SW_HIDE, $hMain)

    _BuildSettingsUi()
    _BuildPosSettingsUi()
EndFunc

; 状态筛选按钮：-1=全部，1=待生产，2=进行中，3=已完成
Func _ApplyStatusFilter($iStatus)
    $gStatusFilter = $iStatus
    _RefreshFilterButtons()
    _FillLists()
EndFunc

Func _RefreshFilterButtons()
    If $gStatusFilter = -1 Then
        _StyleBtn($btnFilterAll, $CLR_BTN_GREEN)
    Else
        _StyleBtn($btnFilterAll, $CLR_BTN_NEUTRAL)
    EndIf
    If $gStatusFilter = 1 Then
        _StyleBtn($btnFilterPending, $CLR_BTN_GREEN)
    Else
        _StyleBtn($btnFilterPending, $CLR_BTN_NEUTRAL)
    EndIf
    If $gStatusFilter = 2 Then
        _StyleBtn($btnFilterDoing, $CLR_BTN_GREEN)
    Else
        _StyleBtn($btnFilterDoing, $CLR_BTN_NEUTRAL)
    EndIf
    If $gStatusFilter = 3 Then
        _StyleBtn($btnFilterDone, $CLR_BTN_GREEN)
    Else
        _StyleBtn($btnFilterDone, $CLR_BTN_NEUTRAL)
    EndIf
EndFunc

; 自绘标签按钮：0=全部 / 1=未完成 / 2=已完成
Func _SwitchTab($iTab)
    $gCurTab = $iTab
    _RefreshTabButtons()
    _FillLists()
EndFunc

Func _RefreshTabButtons()
    If $gCurTab = 0 Then
        _StyleBtn($btnTabAll, $CLR_BTN_GREEN)
    Else
        _StyleBtn($btnTabAll, $CLR_BTN_NEUTRAL)
    EndIf
    If $gCurTab = 1 Then
        _StyleBtn($btnTabPending, $CLR_BTN_GREEN)
    Else
        _StyleBtn($btnTabPending, $CLR_BTN_NEUTRAL)
    EndIf
    If $gCurTab = 2 Then
        _StyleBtn($btnTabDone, $CLR_BTN_GREEN)
    Else
        _StyleBtn($btnTabDone, $CLR_BTN_NEUTRAL)
    EndIf
EndFunc

; 创建原生 ListView；原生表头是白色系统风格，改为自绘深色标题 Label + 隐藏原生表头
Func _CreateTaskList($iX, $iY, $iW, $iH)
    Local $headers[16] = ["序号", "任务号", "型号", "批次号", "原表序号", "回路", "材质", "截面", _
        "颜色", "长度", "左压前", "右压前", "数量", "完成", "状态", "操作员"]
    ; 基准权重：任务号收窄、型号加宽；左端子/右端子移出表格，只在下方详情显示
    Local $w[16] = [30, 110, 140, 60, 40, 60, 70, 40, 40, 60, 150, 150, 30, 30, 70, 80]
    Local $sum = 0
    For $c = 0 To 15
        $sum += $w[$c]
    Next
    Local $avail = $iW - 20
    Local $scale = $avail / $sum
    Local $fixed[16]
    For $c = 0 To 15
        $fixed[$c] = Int($w[$c] * $scale)
        If $fixed[$c] < 22 Then $fixed[$c] = 22
    Next

    Local $headerY = $iY
    Local $listY = $iY + 26
    Local $id = GUICtrlCreateListView(_ArrayJoin($headers, "|"), _
        $iX, $listY, $iW, $iH - 26, BitOR($LVS_REPORT, $LVS_SINGLESEL, $WS_VSCROLL, 0x4000))
    For $c = 0 To 15
        _GUICtrlListView_SetColumn($id, $c, $headers[$c], $fixed[$c], 2)
    Next
    ; 自绘表头：深底浅字，避免原生表头白色背景
    Local $x = $iX
    For $c = 0 To 15
        Local $hHead = GUICtrlCreateLabel($headers[$c], $x, $headerY, $fixed[$c], 24, $SS_CENTER)
        GUICtrlSetFont($hHead, 10, 700, 0, "Microsoft YaHei")
        GUICtrlSetColor($hHead, 0xDCE6F5)
        GUICtrlSetBkColor($hHead, 0x252C40)
        $x += $fixed[$c]
    Next

    GUICtrlSetFont($id, 11, 700, 0, "Microsoft YaHei")
    _GUICtrlListView_SetExtendedListViewStyle($id, BitOR(0x20, 0x1, 0x10000, 0x400))
    _GUICtrlListView_SetBkColor($id, _ColorRef(31, 37, 54))
    _GUICtrlListView_SetTextBkColor($id, _ColorRef(31, 37, 54))
    _GUICtrlListView_SetTextColor($id, _ColorRef(220, 230, 245))
    Local $img = _GUIImageList_Create(1, 36, 5, 1)
    _GUICtrlListView_SetImageList($id, $img, 1)
    Return $id
EndFunc

Func _ArrayJoin($a, $sep)
    Local $s = ""
    For $i = 0 To UBound($a) - 1
        If $i > 0 Then $s &= $sep
        $s &= $a[$i]
    Next
    Return $s
EndFunc

Func _BuildSettingsUi()
    $hSet = GUICreate("设备设置", 540, 720, -1, -1, BitOR($WS_SYSMENU, $WS_CAPTION))
    GUISetBkColor(0x2B3046, $hSet)
    GUICtrlCreateLabel("服务器地址：", 20, 20, 100, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    $inpServer = GUICtrlCreateInput($gServer, 130, 16, 380, 28)
    GUICtrlCreateLabel("机台号：", 20, 60, 100, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    $cmbMachine = GUICtrlCreateCombo("", 130, 56, 150, 28, $CBS_DROPDOWNLIST)
    GUICtrlSetData($cmbMachine, "一号机|二号机|三号机|四号机|五号机", $gMachineName)
    GUICtrlCreateLabel("设备密钥：", 20, 100, 100, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    $inpDeviceKey = GUICtrlCreateCombo("", 130, 96, 380, 28, $CBS_DROPDOWNLIST)
    GUICtrlSetData($inpDeviceKey, "ND-M1|ND-M2|ND-M3|ND-M4|ND-M5", $gDeviceKey)
    GUICtrlCreateLabel("打印机：", 20, 140, 100, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    $cmbPrinter = GUICtrlCreateCombo("", 130, 136, 250, 200)
    ; 预填充系统打印机列表（WMI 枚举）
    Local $aP = _ListPrinters()
    Local $sList = "<默认打印机>*"
    For $i = 1 To $aP[0]
        $sList &= "|" & $aP[$i]
    Next
    If $gPrinterName <> "" Then
        GUICtrlSetData($cmbPrinter, $sList, $gPrinterName)
    Else
        GUICtrlSetData($cmbPrinter, $sList, "<默认打印机>*")
    EndIf
    $btnEnumPrinters = GUICtrlCreateButton("刷新列表", 390, 134, 110, 28)
    GUICtrlSetFont($btnEnumPrinters, 9, 400)
    GUICtrlCreateLabel("操作员：", 20, 180, 100, 24)
    GUICtrlSetColor(-1, 0x8892B0)
    ; 操作员已移到主界面「已完成」按钮右边，免密码直接改；这里保留控件仅用于读取当前值
    $inpOperator = GUICtrlCreateInput($gOperator, 130, 176, 380, 28)
    GUICtrlSetState($inpOperator, $GUI_HIDE)
    GUICtrlCreateLabel("在主界面「已完成」右边直接修改，无需密码", 130, 180, 380, 24)
    GUICtrlSetColor(-1, 0x8892B0)

    ; ===== 打印机信息区：打印机下拉已列出全部，这里只保留配置和默认打印机 =====
    GUICtrlCreateLabel("— 打印机信息 —", 20, 214, 120, 20)
    GUICtrlSetColor(-1, 0x8892B0)
    $lblPrinterInfo = GUICtrlCreateLabel("配置打印机：" & $gPrinterName & @CRLF & "系统默认：<未检测>", 20, 238, 480, 50)
    GUICtrlSetColor($lblPrinterInfo, 0xFFFFFF)
    GUICtrlSetBkColor($lblPrinterInfo, 0x1F2536)
    $btnPrinterTest = GUICtrlCreateButton("测试打印（标签）", 20, 300, 150, 30)
    GUICtrlSetFont($btnPrinterTest, 9, 400)
    GUICtrlCreateLabel("线径大于：", 190, 304, 90, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    $inpBundleSectionLimit = GUICtrlCreateInput(String($gBundleSectionLimit), 280, 300, 70, 28)
    GUICtrlCreateLabel("mm²，25根/捆", 356, 304, 160, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    GUICtrlCreateLabel("小于等于该线径按50根/捆", 190, 328, 320, 18)
    GUICtrlSetColor(-1, 0x8892B0)
    GUICtrlSetFont(-1, 8, 400)

    GUICtrlCreateLabel("标签宽(mm)：", 20, 350, 100, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    $inpPaperW = GUICtrlCreateInput(String($gPaperW), 130, 346, 80, 28)
    GUICtrlCreateLabel("标签高(mm)：", 230, 350, 100, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    $inpPaperH = GUICtrlCreateInput(String($gPaperH), 340, 346, 80, 28)
    GUICtrlCreateLabel("间距(mm)：", 20, 390, 100, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    $inpGap = GUICtrlCreateInput(String($gGap), 130, 386, 80, 28)
    GUICtrlCreateLabel("字体：", 230, 390, 60, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    $inpFont = GUICtrlCreateInput($gLabelFont, 300, 386, 210, 28)
    GUICtrlCreateLabel("新密码：", 20, 430, 100, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    $inpNewPassword = GUICtrlCreateInput("", 130, 426, 200, 28, $ES_PASSWORD)
    GUICtrlCreateLabel("默认 0000，留空表示不修改", 345, 430, 180, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)

    ; ===== 下线机自动化配置（Win10 802 G0653 / 通用）=====
    GUICtrlCreateLabel("— 下线机自动化 —", 20, 466, 160, 20)
    GUICtrlSetColor(-1, 0x8892B0)
    GUICtrlCreateLabel("下线软件路径：", 20, 492, 100, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    $inpAppPath = GUICtrlCreateInput($gAutoAppPath, 130, 488, 280, 28)
    $btnBrowseApp = GUICtrlCreateButton("浏览…", 416, 486, 94, 30)
    GUICtrlSetFont($btnBrowseApp, 9, 400)
    _StyleBtn($btnBrowseApp, $CLR_BTN_NEUTRAL)
    GUICtrlCreateLabel("点「浏览…」直接选 exe（或快捷方式）；留空=不启用自动化", 130, 518, 380, 20)
    GUICtrlSetColor(-1, 0x8892B0)
    GUICtrlCreateLabel("天海下线机软件管理员密码：", 20, 548, 200, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    $inpW10Pwd = GUICtrlCreateInput($gW10Pwd, 226, 544, 180, 28, $ES_PASSWORD)
    GUICtrlCreateLabel("浮窗透明度：", 20, 582, 90, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    $sldOpacity = GUICtrlCreateSlider(115, 578, 260, 28)
    GUICtrlSetLimit($sldOpacity, 100, 10)
    GUICtrlSetData($sldOpacity, $gFloatOpacity)
    $lblOpacity = GUICtrlCreateLabel($gFloatOpacity & "%", 385, 582, 60, 24)
    GUICtrlSetColor($lblOpacity, 0x7FE3A0)

    $chkClickThrough = GUICtrlCreateCheckbox("浮窗鼠标穿透（只有按钮可点击）", 20, 614, 320, 24)
    GUICtrlSetState($chkClickThrough, $gClickThrough ? $GUI_CHECKED : $GUI_UNCHECKED)
    GUICtrlSetColor(-1, 0xFFFFFF)

    $btnOpenPosSet = GUICtrlCreateButton("填数坐标设置", 20, 656, 140, 36)
    $btnSetSave = GUICtrlCreateButton("保存", 330, 656, 90, 36)
    $btnSetCancel = GUICtrlCreateButton("取消", 430, 656, 90, 36)
    _StyleBtn($btnSetSave, $CLR_BTN_GREEN)
    _StyleBtn($btnSetCancel, $CLR_BTN_NEUTRAL)
    _StyleBtn($btnEnumPrinters, $CLR_BTN_NEUTRAL)
    _StyleBtn($btnPrinterTest, $CLR_BTN_GREEN)
    _StyleBtn($btnOpenPosSet, $CLR_BTN_NEUTRAL)
    GUISetState(@SW_HIDE, $hSet)
EndFunc

; ---- 填数坐标设置：13 个步骤，每项 X/Y 可手填或点「抓取」后在目标位置点一下 ----
Func _BuildPosSettingsUi()
    ; 标题不要含「802」等目标软件关键词，否则 _EnsureCutApp 按标题查找时会误命中本窗口并最大化它
    $hPosSet = GUICreate("填数坐标设置", 560, 620, -1, -1, BitOR($WS_SYSMENU, $WS_CAPTION))
    GUISetBkColor(0x2B3046, $hPosSet)
    Local $lbl = GUICtrlCreateLabel("点击「抓取」后，在弹出提示的 5 秒内到下线软件里点一下目标位置；也可直接填屏幕坐标。", 20, 14, 520, 36)
    GUICtrlSetColor($lbl, 0x8892B0)

    For $i = 0 To 12
        Local $y = 56 + $i * 39
        Local $lb = GUICtrlCreateLabel(String($i + 1) & ". " & $gW10PosNames[$i], 20, $y + 5, 160, 24)
        GUICtrlSetColor($lb, 0xFFFFFF)
        GUICtrlCreateLabel("X:", 190, $y + 5, 24, 24)
        GUICtrlSetColor(-1, 0xFFFFFF)
        $inpPosX[$i] = GUICtrlCreateInput("", 216, $y, 78, 26)
        GUICtrlCreateLabel("Y:", 302, $y + 5, 24, 24)
        GUICtrlSetColor(-1, 0xFFFFFF)
        $inpPosY[$i] = GUICtrlCreateInput("", 328, $y, 78, 26)
        $btnPosCap[$i] = GUICtrlCreateButton("抓取", 420, $y - 2, 70, 30)
        _StyleBtn($btnPosCap[$i], $CLR_BTN_NEUTRAL)
    Next

    $btnPosSave = GUICtrlCreateButton("保存坐标", 350, 566, 90, 34)
    $btnPosCancel = GUICtrlCreateButton("返回", 450, 566, 90, 34)
    _StyleBtn($btnPosSave, $CLR_BTN_GREEN)
    _StyleBtn($btnPosCancel, $CLR_BTN_NEUTRAL)
    GUISetState(@SW_HIDE, $hPosSet)
EndFunc

Func _OpenPosSettings()
    For $i = 0 To 12
        GUICtrlSetData($inpPosX[$i], $gW10Pos[$i][0] > 0 ? String($gW10Pos[$i][0]) : "")
        GUICtrlSetData($inpPosY[$i], $gW10Pos[$i][1] > 0 ? String($gW10Pos[$i][1]) : "")
    Next
    GUISetState(@SW_SHOW, $hPosSet)
EndFunc

Func _SavePosSettings()
    For $i = 0 To 12
        $gW10Pos[$i][0] = Int(GUICtrlRead($inpPosX[$i]))
        $gW10Pos[$i][1] = Int(GUICtrlRead($inpPosY[$i]))
    Next
    _ConfigSaveW10Pos()
    GUISetState(@SW_HIDE, $hPosSet)
    _ShowDarkToast("填数坐标已保存。", "已配置坐标时按坐标依次操作；长度框留空则回退到 INSTANCE 方式。", 5000)
EndFunc

; 坐标抓取：隐藏本窗口 → 倒计时 → 用户鼠标点目标 → 记录屏幕坐标
Func _CapturePos($iIdx)
    $gCapIdx = $iIdx
    ; 隐藏设置窗口，露出下层第三方软件以便点击目标
    GUISetState(@SW_HIDE, $hPosSet)
    GUISetState(@SW_HIDE, $hSet)
    Local $sName = $gW10PosNames[$iIdx]
    For $t = 5 To 1 Step -1
        ToolTip("请在 " & $t & " 秒内点击目标位置：" & $sName, 0, 0)
        Sleep(1000)
    Next
    ToolTip("请现在点击：" & $sName, 0, 0)
    Local $aPos = -1
    ; 等待左键按下（最多 8 秒）
    Local $timer = TimerInit()
    While TimerDiff($timer) < 8000
        If _IsPressedCustom("01") Then
            Sleep(150)
            $aPos = MouseGetPos()
            ExitLoop
        EndIf
        Sleep(50)
    WEnd
    ToolTip("")
    If IsArray($aPos) Then
        $gW10Pos[$iIdx][0] = $aPos[0]
        $gW10Pos[$iIdx][1] = $aPos[1]
        GUICtrlSetData($inpPosX[$iIdx], String($aPos[0]))
        GUICtrlSetData($inpPosY[$iIdx], String($aPos[1]))
        _LogLine("抓取坐标 " & $sName & " = " & $aPos[0] & "," & $aPos[1])
    EndIf
    $gCapIdx = -1
    GUISetState(@SW_SHOW, $hSet)
    GUISetState(@SW_SHOW, $hPosSet)
EndFunc

; 简化版取鼠标按键状态（避免依赖额外 UDF）
Func _IsPressedCustom($sHexKey)
    Local $a = DllCall("user32.dll", "int", "GetAsyncKeyState", "int", "0x" & $sHexKey)
    If @error Then Return False
    Return BitAND($a[0], 0x8000) <> 0
EndFunc

Func _AskPassword()
    Local $h = GUICreate("设置密码", 340, 130, -1, -1, BitOR($WS_SYSMENU, $WS_CAPTION))
    GUISetBkColor(0x2B3046, $h)
    GUICtrlCreateLabel("请输入设置密码：", 20, 24, 130, 24)
    GUICtrlSetColor(-1, 0xFFFFFF)
    Local $inp = GUICtrlCreateInput("", 160, 20, 150, 28, $ES_PASSWORD)
    Local $ok = GUICtrlCreateButton("确定", 100, 80, 80, 30)
    Local $cancel = GUICtrlCreateButton("取消", 190, 80, 80, 30)
    _StyleBtn($ok, $CLR_BTN_GREEN)
    _StyleBtn($cancel, $CLR_BTN_NEUTRAL)
    ; 输入框内直接回车即确认（不必去点「确定」）
    GUICtrlSetState($ok, $GUI_DEFBUTTON)
    Local $aAccel[1][2] = [["{ENTER}", $ok]]
    GUISetAccelerators($aAccel, $h)
    GUICtrlSetState($inp, $GUI_FOCUS)
    GUISetState(@SW_SHOW, $h)
    While 1
        Local $m = GUIGetMsg()
        If $m = $ok Then
            Local $v = GUICtrlRead($inp)
            GUISetAccelerators(0, $h)
            GUIDelete($h)
            Return $v
        EndIf
        If $m = $cancel Or $m = $GUI_EVENT_CLOSE Then
            GUISetAccelerators(0, $h)
            GUIDelete($h)
            Return ""
        EndIf
    WEnd
EndFunc

; PowerShell 单引号字符串：内部单引号翻倍，避免路径里的特殊字符破坏脚本
Func _PsQ($s)
    Return "'" & StringReplace($s, "'", "''") & "'"
EndFunc

; 当前 exe 的构建戳：服务端 build_stamp 取的就是安装包文件修改时间
Func _DeviceUpdateStamp()
    Local $s = FileGetTime(@AutoItExe, 0, 1)
    If @error Then Return ""
    Return $s
EndFunc

; 生成两套更新脚本：
;   Win10/Win7 用 PowerShell 提权脚本（结束旧进程 → 重试覆盖 → 启动新版本 → 写日志）
;   XP 没有 PowerShell，保留 cmd 版本，但增加强杀和重试
Func _WriteDeviceUpdateScripts($sCmdPath, $sPsPath, $sMyPid, $sTarget, $sNewExe, $sLogFile)
    Local $sPs = _
        '$ErrorActionPreference = "Stop"' & @CRLF & _
        '$PidToWait = ' & $sMyPid & @CRLF & _
        '$Target = ' & _PsQ($sTarget) & @CRLF & _
        '$NewFile = ' & _PsQ($sNewExe) & @CRLF & _
        '$LogFile = ' & _PsQ($sLogFile) & @CRLF & _
        '$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)' & @CRLF & _
        'if (-not $isAdmin) {' & @CRLF & _
        '    $arg = ''-NoProfile -ExecutionPolicy Bypass -File "{0}"'' -f $PSCommandPath' & @CRLF & _
        '    Start-Process -FilePath ''powershell.exe'' -ArgumentList $arg -Verb RunAs | Out-Null' & @CRLF & _
        '    exit 0' & @CRLF & _
        '}' & @CRLF & _
        'function Write-ULog($m) { Add-Content -LiteralPath $LogFile -Value ((Get-Date).ToString("yyyy-MM-dd HH:mm:ss") + " " + $m) }' & @CRLF & _
        'try {' & @CRLF & _
        '    Write-ULog "update start"' & @CRLF & _
        '    for ($i=0; $i -lt 60; $i++) { if (-not (Get-Process -Id $PidToWait -ErrorAction SilentlyContinue)) { break }; Start-Sleep -Milliseconds 500 }' & @CRLF & _
        '    if (Get-Process -Id $PidToWait -ErrorAction SilentlyContinue) {' & @CRLF & _
        '        Write-ULog "force stop old process"' & @CRLF & _
        '        Stop-Process -Id $PidToWait -Force -ErrorAction SilentlyContinue' & @CRLF & _
        '        Start-Sleep -Milliseconds 800' & @CRLF & _
        '    }' & @CRLF & _
        '    if (-not (Test-Path -LiteralPath $NewFile)) { throw "new exe missing" }' & @CRLF & _
        '    $f = Get-Item -LiteralPath $NewFile' & @CRLF & _
        '    if ($f.Length -lt 100000) { throw ("new exe too small: " + $f.Length) }' & @CRLF & _
        '    $bak = $Target + ".old"' & @CRLF & _
        '    if (Test-Path -LiteralPath $Target) { Copy-Item -LiteralPath $Target -Destination $bak -Force -ErrorAction SilentlyContinue }' & @CRLF & _
        '    for ($i=0; $i -lt 10; $i++) {' & @CRLF & _
        '        try { Copy-Item -LiteralPath $NewFile -Destination $Target -Force; break } catch { if ($i -eq 9) { throw }; Start-Sleep -Milliseconds 500 }' & @CRLF & _
        '    }' & @CRLF & _
        '    $inst = Get-Item -LiteralPath $Target' & @CRLF & _
        '    Write-ULog ("installed " + $inst.Length + " bytes")' & @CRLF & _
        '    Start-Process -FilePath $Target' & @CRLF & _
        '    Write-ULog "started new version"' & @CRLF & _
        '    Remove-Item -LiteralPath $NewFile -Force -ErrorAction SilentlyContinue' & @CRLF & _
        '    Remove-Item -LiteralPath $PSCommandPath -Force -ErrorAction SilentlyContinue' & @CRLF & _
        '} catch {' & @CRLF & _
        '    Write-ULog ("FAILED: " + $_.Exception.Message)' & @CRLF & _
        '    exit 1' & @CRLF & _
        '}' & @CRLF

    Local $sBatch = '@echo off' & @CRLF & _
        'set "TARGET=' & $sTarget & '"' & @CRLF & _
        'set "NEWFILE=' & $sNewExe & '"' & @CRLF & _
        'set "LOGFILE=' & $sLogFile & '"' & @CRLF & _
        'echo %DATE% %TIME% update start >> "%LOGFILE%"' & @CRLF & _
        'set /a WAIT=0' & @CRLF & _
        ':wait_loop' & @CRLF & _
        'tasklist /fi "PID eq ' & $sMyPid & '" 2>nul | find "' & $sMyPid & '" >nul' & @CRLF & _
        'if errorlevel 1 goto do_update' & @CRLF & _
        'set /a WAIT+=1' & @CRLF & _
        'if %WAIT% GEQ 60 goto force_stop' & @CRLF & _
        'ping 127.0.0.1 -n 2 >nul' & @CRLF & _
        'goto wait_loop' & @CRLF & _
        ':force_stop' & @CRLF & _
        'echo %DATE% %TIME% force stop old process >> "%LOGFILE%"' & @CRLF & _
        'taskkill /F /PID ' & $sMyPid & ' >nul 2>&1' & @CRLF & _
        'ping 127.0.0.1 -n 2 >nul' & @CRLF & _
        ':do_update' & @CRLF & _
        'set /a TRY=0' & @CRLF & _
        ':copy_loop' & @CRLF & _
        'copy /Y "%NEWFILE%" "%TARGET%" >nul' & @CRLF & _
        'if not errorlevel 1 goto copied' & @CRLF & _
        'set /a TRY+=1' & @CRLF & _
        'if %TRY% GEQ 10 goto copy_fail' & @CRLF & _
        'ping 127.0.0.1 -n 2 >nul' & @CRLF & _
        'goto copy_loop' & @CRLF & _
        ':copy_fail' & @CRLF & _
        'echo %DATE% %TIME% copy failed >> "%LOGFILE%"' & @CRLF & _
        'start "" notepad "%LOGFILE%"' & @CRLF & _
        'del "%~f0"' & @CRLF & _
        'exit /b 1' & @CRLF & _
        ':copied' & @CRLF & _
        'echo %DATE% %TIME% installed >> "%LOGFILE%"' & @CRLF & _
        'start "" "%TARGET%"' & @CRLF & _
        'del "%~f0"' & @CRLF & _
        'exit /b 0' & @CRLF

    FileWrite($sPsPath, $sPs)
    FileWrite($sCmdPath, $sBatch)
    FileSetAttrib($sPsPath, "-R")
    FileSetAttrib($sCmdPath, "-R")
EndFunc

; 检查更新 + 下载 + 覆盖安装
Func _DoCheckUpdate()
    ; 设备端已统一为 32 位一套包（XP / Win10 通用），服务端仍按 arch=x86 取包
    Local $sArchText = "32 位"
    Local $sInfo
    If Not _HttpGet(_Url("/api/update/device/info?arch=" & $gAppArch), $sInfo, 5000) Then
        _ShowServerError("检查更新")
        Return
    EndIf

    Local $bAvail   = _JsonGetBool($sInfo, "available", False)
    Local $sVer     = _JsonGetString($sInfo, "version", "")
    Local $sFile    = _JsonGetString($sInfo, "file", "")
    Local $sStamp   = _JsonGetString($sInfo, "build_stamp", "")
    Local $iSize    = _JsonGetInt($sInfo, "size", 0)
    Local $sLog     = _JsonGetString($sInfo, "changelog", "")
    If $sLog <> "" Then
        $sLog = StringReplace($sLog, @LF, @CRLF)
        If StringLen($sLog) > 600 Then $sLog = StringLeft($sLog, 600) & "..."
    EndIf
    If Not $bAvail Or $sVer = "" Then
        _ShowDarkToast("服务器没有可用的下线机安装包。", "请联系服务器管理员上传安装包。")
        Return
    EndIf

    ; 同一天多次构建版本号相同，要用 build_stamp（安装包修改时间）判断是否是新包
    Local $sLocalStamp = _DeviceUpdateStamp()
    Local $sState = "服务器版本与当前一致，可覆盖安装（重装）。"
    If $sStamp <> "" And $sLocalStamp <> "" And $sStamp > $sLocalStamp Then
        $sState = "发现新构建（同日重编也可识别），建议立即更新。"
    ElseIf $sVer <> $gAppVer Then
        $sState = "发现新版本，建议立即更新。"
    EndIf

    Local $sMsg = "服务器最新版本（" & $sArchText & "）：" & $sVer & @CRLF
    If $iSize > 0 Then $sMsg &= "文件大小：" & Round($iSize / 1048576, 2) & " MB" & @CRLF
    If $sStamp <> "" Then $sMsg &= "服务器构建戳：" & $sStamp & @CRLF
    $sMsg &= @CRLF & "当前版本：v" & $gAppVer & @CRLF
    If $sLocalStamp <> "" Then $sMsg &= "当前构建戳：" & $sLocalStamp & @CRLF
    If $sLog <> "" Then $sMsg &= "更新内容：" & @CRLF & $sLog & @CRLF & @CRLF
    $sMsg &= @CRLF & $sState & @CRLF & @CRLF & "是否下载并覆盖安装？" & @CRLF & @CRLF
    $sMsg &= "下载完成后会自动退出，用管理员权限覆盖 exe 并启动新版本。"

    Local $res = MsgBox(4, "检查更新", $sMsg)
    If $res <> 6 Then Return

    ; 目标文件名用服务器包的日期名，避免更新后文件名还是旧日期
    Local $sExeDir  = @ScriptDir
    Local $sExeName = StringRegExpReplace(@AutoItExe, "^.*\\", "")
    If $sExeName = "" Then $sExeName = "下线机设备.exe"
    $sFile = StringRegExpReplace($sFile, "^.*[\\/]", "")
    If $sFile = "" Or StringRight(StringLower($sFile), 4) <> ".exe" Then $sFile = $sExeName
    Local $sTarget = $sExeDir & "\" & $sFile

    Local $sMyPid   = @AutoItPID
    Local $sNewExe  = @TempDir & "\CutDevice_new.exe"
    Local $sCmdPath = @TempDir & "\CutDevice_update.cmd"
    Local $sPsPath  = @TempDir & "\CutDevice_update.ps1"
    If FileExists($sNewExe) Then FileDelete($sNewExe)

    ToolTip("正在下载更新...", 0, 0)
    Local $iProg = 0
    Local $bOk = _HttpGetBinary(_Url("/api/update/device/package?arch=" & $gAppArch), $sNewExe, $iProg, 120000)
    ToolTip("")

    If Not $bOk Or Not FileExists($sNewExe) Then
        FileDelete($sNewExe)
        _ShowDarkToast("下载失败", "服务器未返回 200 或网络异常，请稍后重试。")
        Return
    EndIf

    ; 至少校验大小和 PE 头，防止把错误页当 exe 覆盖
    Local $iNewSize = FileGetSize($sNewExe)
    Local $hNew = FileOpen($sNewExe, 16)
    Local $bHead = ""
    If $hNew <> -1 Then $bHead = FileRead($hNew, 2)
    If $hNew <> -1 Then FileClose($hNew)
    If $iNewSize < 100000 Or BinaryToString($bHead, 2) <> "MZ" Then
        FileDelete($sNewExe)
        _ShowDarkToast("下载失败", "下载内容不是有效的 exe 文件（大小：" & $iNewSize & " 字节）。")
        Return
    EndIf

    DirCreate($gLogDir)
    Local $sLogFile = $gLogDir & "\update.log"
    _WriteDeviceUpdateScripts($sCmdPath, $sPsPath, $sMyPid, $sTarget, $sNewExe, $sLogFile)

    _ShowDarkToast("下载完成，即将退出并覆盖安装", $sTarget & "；Win10/Win7 会弹出 UAC 请点「是」。", 6000)
    Sleep(1500)   ; 给提示窗留出显示时间再退出

    Local $iRet
    If _HasPowerShell() Then
        $iRet = ShellExecute("powershell.exe", '-NoProfile -ExecutionPolicy Bypass -File "' & $sPsPath & '"', "", "runas", @SW_HIDE)
    Else
        $iRet = ShellExecute($sCmdPath, "", "", "open", @SW_HIDE)
    EndIf
    If @error Or $iRet <= 32 Then
        MsgBox(16, "更新未启动", "无法启动更新脚本，请手动运行：" & @CRLF & _
            (_HasPowerShell() ? $sPsPath : $sCmdPath) & @CRLF & @CRLF & _
            "如果弹出了 UAC，请点「是」。")
        Return
    EndIf
    Exit
EndFunc

; 刷新打印机简要信息；系统已安装打印机列表在「打印机」下拉里已经能看到
Func _EnumShowPrinters()
    Local $sInfo = "配置打印机：" & $gPrinterName
    Local $sDefault = _GetDefaultPrinterName()
    If $sDefault <> "" Then $sInfo &= @CRLF & "系统默认打印机：" & $sDefault
    GUICtrlSetData($lblPrinterInfo, $sInfo)
EndFunc

; 获取系统默认打印机名称 —— 读注册表，比 GetDefaultPrinterW DllCall 更稳
; HKCU\Software\Microsoft\Windows NT\CurrentVersion\Windows 下 Device 值
; 格式: "Microsoft Print to PDF,winspool,FILE:" → 取第一个逗号前的
Func _GetDefaultPrinterName()
    Local $sDevice = RegRead("HKCU\Software\Microsoft\Windows NT\CurrentVersion\Windows", "Device")
    If @error Or $sDevice = "" Then Return ""
    Local $iComma = StringInStr($sDevice, ",")
    If $iComma > 0 Then Return StringLeft($sDevice, $iComma - 1)
    Return $sDevice
EndFunc

; 测试打印 —— 造一条假任务打印一条标签
Func _TestPrint()
    Local $sSelected = GUICtrlRead($cmbPrinter)
    If $sSelected = "" Then
        Local $res = MsgBox(4, "测试打印", "当前打印机字段为空，将使用系统默认打印机测试。" & @CRLF & @CRLF & "继续？")
        If $res <> 6 Then Return
    EndIf
    Local $aFake[$T_COLS]
    $aFake[$T_ID] = 0
    $aFake[$T_BATCH]     = "测试型号 TEST-001"
    $aFake[$T_SEQ]       = "999"
    $aFake[$T_CIRCUIT]   = "T-001"
    $aFake[$T_MATERIAL]  = "测试材质"
    $aFake[$T_SECTION]   = "0.5mm2"
    $aFake[$T_COLOR]     = "红"
    $aFake[$T_LENGTH]    = "1000"
    $aFake[$T_STRIP_L]   = "15"
    $aFake[$T_STRIP_R]   = "25"
    $aFake[$T_TERM_L]    = "DJ611-4.8A"
    $aFake[$T_TERM_R]    = "DJ611-4.8B"
    $aFake[$T_WORK_L]    = "左压前作业测试内容"
    $aFake[$T_WORK_R]    = "右压前作业测试内容"
    $aFake[$T_BATCHNO]   = "B20261118-TEST"
    $aFake[$T_QTY]       = 1
    $aFake[$T_DONE]      = 0
    $aFake[$T_STATUS]    = 0
    $aFake[$T_OPERATOR]  = $gOperator
    Local $sErr = ""
    If _PrintTaskLabel($aFake, 1, 1, $sErr) Then
        _ShowDarkToast("测试标签已发送到打印机！", "请确认打印机是否出纸。")
    Else
        _ShowDarkToast("测试打印失败", $sErr & "；详见 D:\ND_DrawingManagement_Device\logs。", 6000)
    EndIf
EndFunc

Func _OpenSettings()
    If _AskPassword() <> $gPassword Then
        _ShowDarkToast("设置密码不正确。", "请联系管理员。")
        Return
    EndIf
    GUICtrlSetData($inpServer, $gServer)
    GUICtrlSetData($cmbMachine, $gMachineName)
    GUICtrlSetData($inpDeviceKey, $gDeviceKey)
    GUICtrlSetData($cmbPrinter, $gPrinterName)
    GUICtrlSetData($inpOperator, $gOperator)
    GUICtrlSetData($inpPaperW, String($gPaperW))
    GUICtrlSetData($inpPaperH, String($gPaperH))
    GUICtrlSetData($inpGap, String($gGap))
    GUICtrlSetData($inpBundleSectionLimit, String($gBundleSectionLimit))
    GUICtrlSetData($inpFont, $gLabelFont)
    GUICtrlSetData($inpNewPassword, "")
    GUICtrlSetData($inpAppPath, $gAutoAppPath)
    GUICtrlSetData($inpW10Pwd, $gW10Pwd)
    GUICtrlSetState($chkClickThrough, $gClickThrough ? $GUI_CHECKED : $GUI_UNCHECKED)
    GUICtrlSetData($sldOpacity, $gFloatOpacity)
    GUICtrlSetData($lblOpacity, $gFloatOpacity & "%")
    GUISetState(@SW_SHOW, $hSet)
    ; 不在此处自动枚举 —— DllCall 可能因空指针崩溃，改成用户点按钮时才执行
EndFunc

Func _SaveSettings()
    Local $name = GUICtrlRead($cmbMachine)
    Local $no = 1
    Switch $name
        Case "二号机"
            $no = 2
        Case "三号机"
            $no = 3
        Case "四号机"
            $no = 4
        Case "五号机"
            $no = 5
    EndSwitch
    Local $pwd = GUICtrlRead($inpNewPassword)
    If $pwd = "" Then $pwd = $gPassword

    ; 每张 TSPL 标签只出 1 份；总张数由线径阈值对应的 50/25 根每捆规则计算
    Local $sAppPath = GUICtrlRead($inpAppPath)
    ; 填了路径但文件不存在 → 提示，仍允许保存（现场可能先填后放文件）
    If $sAppPath <> "" And Not FileExists($sAppPath) Then
        _LogLine("!! 下线软件路径不存在：" & $sAppPath)
    EndIf
    ; 打印机名自动纠正为系统真实名称（如 DL-720C → Deli DL-720C），随设置一起写入配置文件
    Local $sPrinter = _ResolvePrinterName(GUICtrlRead($cmbPrinter))
    If $sPrinter = "" Then $sPrinter = "<默认打印机>*"
    Local $sBundleLimit = StringStripWS(GUICtrlRead($inpBundleSectionLimit), 3)
    Local $nBundleLimit = ($sBundleLimit = "") ? 1.0 : Number($sBundleLimit)
    If $nBundleLimit < 0 Then $nBundleLimit = 1.0
    _ConfigSave(GUICtrlRead($inpServer), $no, _MachineName($no), GUICtrlRead($inpDeviceKey), _
        $sPrinter, 1, $gOperator, $pwd, _
        Int(GUICtrlRead($inpPaperW)), Int(GUICtrlRead($inpPaperH)), Int(GUICtrlRead($inpGap)), _
        GUICtrlRead($inpFont), $sAppPath, _
        (BitAND(GUICtrlRead($chkClickThrough), $GUI_CHECKED) = $GUI_CHECKED ? 1 : 0), _
        GUICtrlRead($inpW10Pwd), Int(GUICtrlRead($sldOpacity)), $nBundleLimit)
    ; 立即应用透明度和穿透开关（无需重启）
    $gClickThrough = Int(IniRead($gConfigPath, "float", "clickThrough", "1"))
    $gFloatOpacity = Int(IniRead($gConfigPath, "float", "opacity", "100"))
    _FloatSetOpacity($gFloatOpacity)
    AdlibUnRegister("_FloatClickThroughTick")
    If $gClickThrough Then AdlibRegister("_FloatClickThroughTick", 80)
    If Not $gClickThrough Then _FloatSetTransparent(False)
    $gToken = ""
    GUICtrlSetData($lblFloatTitle, "南都汽车  " & $gMachineName)
    ; 操作员仍是自动命名（操作员+机台号）时跟随机台号更新；用户自定义过名字则不覆盖
    If StringLeft($gOperator, 3) = "操作员" Then
        $gOperator = "操作员" & $gMachineName
        IniWrite($gConfigPath, "operator", "name", $gOperator)
    EndIf
    If $inpMainOperator <> 0 Then GUICtrlSetData($inpMainOperator, $gOperator)
    TraySetToolTip("下线机设备端 - " & $gMachineName)
    GUISetState(@SW_HIDE, $hSet)
    _ShowDarkToast("设备设置已保存。", "")
EndFunc

Func _RefreshTasks($bShowMsg)
    Local $a
    If Not _ApiTasks($a) Then
        If $bShowMsg Then
            If $gLastError <> "" And $gLastError <> "无法连接服务器" Then
                _ShowDarkToast("读取任务失败", $gLastError & "；请检查服务器设置后重试。", 5000)
            Else
                _ShowServerError("读取任务")
            EndIf
        EndIf
        Return False
    EndIf
    $gTasks = $a
    If $gCurrent >= UBound($gTasks) Then $gCurrent = 0
    If $gNeedInitialPending Then
        $gNeedInitialPending = False
        For $i = 0 To UBound($gTasks) - 1
            If Int($gTasks[$i][$T_STATUS]) <> 3 Then
                $gCurrent = $i
                ExitLoop
            EndIf
        Next
    EndIf
    _FillLists()
    _UpdateFloat()
    Return True
EndFunc

Func _FillLists()
    Switch $gCurTab
        Case 0
            _FillOneList($lvTasks, "all", $gMapAll)
        Case 1
            _FillOneList($lvTasks, "pending", $gMapPending)
        Case 2
            _FillOneList($lvTasks, "done", $gMapDone)
    EndSwitch
    _ShowTaskDetail($gCurrent)
EndFunc

; 往原生 ListView 里填行
Func _FillOneList($iLv, $sFilter, ByRef $map)
    _GUICtrlListView_DeleteAllItems($iLv)
    ReDim $map[1]
    If UBound($gTasks) <= 1 Then Return
    Local $cnt = 0
    For $i = 0 To UBound($gTasks) - 1
        Local $st = Int($gTasks[$i][$T_STATUS])
        If $sFilter = "pending" And ($st = 3 Or $st = 4) Then ContinueLoop
        If $sFilter = "done" And $st <> 3 Then ContinueLoop
        If $gStatusFilter >= 0 And $st <> $gStatusFilter Then ContinueLoop
        Local $oper = $gTasks[$i][$T_OPERATOR]
        If $oper = "" Then $oper = $gOperator
        ; 第 1 列（序号）作为主项
        Local $rowIdx = _GUICtrlListView_AddItem($iLv, String($cnt + 1), -1)
        ; 其余 15 列：型号 + 批次号，左/右端子只在详情区显示
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, $gTasks[$i][$T_TASKNO], 1)
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, $gTasks[$i][$T_BATCH], 2)
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, $gTasks[$i][$T_BATCHNO], 3)
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, String($gTasks[$i][$T_SEQ]), 4)
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, $gTasks[$i][$T_CIRCUIT], 5)
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, $gTasks[$i][$T_MATERIAL], 6)
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, $gTasks[$i][$T_SECTION], 7)
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, $gTasks[$i][$T_COLOR], 8)
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, $gTasks[$i][$T_LENGTH], 9)
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, $gTasks[$i][$T_WORK_L], 10)
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, $gTasks[$i][$T_WORK_R], 11)
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, String($gTasks[$i][$T_QTY]), 12)
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, String($gTasks[$i][$T_DONE]), 13)
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, _StatusText($st), 14)
        _GUICtrlListView_AddSubItem($iLv, $rowIdx, $oper, 15)
        ; 映射表：map[cnt] = gTasks 的原始索引 i
        ReDim $map[$cnt + 1]
        $map[$cnt] = $i
        $cnt += 1
    Next
EndFunc

Func _ShowTaskDetail($iTask)
    If UBound($gTasks) <= 1 Or $iTask < 0 Or $iTask >= UBound($gTasks) Then
        GUICtrlSetData($lblDetail, "")
        Return
    EndIf
    Local $r = $iTask
    Local $oper = $gTasks[$r][$T_OPERATOR]
    If $oper = "" Then $oper = $gOperator
    Local $s = _
        "任务号:" & $gTasks[$r][$T_TASKNO] & "    原表序号:" & $gTasks[$r][$T_SEQ] & "    型号:" & $gTasks[$r][$T_BATCH] & _
        "    批次号:" & $gTasks[$r][$T_BATCHNO] & @CRLF & _
        "线号:" & $gTasks[$r][$T_CIRCUIT] & "    材质:" & $gTasks[$r][$T_MATERIAL] & "    截面:" & $gTasks[$r][$T_SECTION] & _
        "    颜色:" & $gTasks[$r][$T_COLOR] & "    长度:" & $gTasks[$r][$T_LENGTH] & @CRLF & _
        "左端子:" & $gTasks[$r][$T_TERM_L] & "    右端子:" & $gTasks[$r][$T_TERM_R] & @CRLF & _
        "左剥皮:" & $gTasks[$r][$T_STRIP_L] & "    右剥皮:" & $gTasks[$r][$T_STRIP_R] & @CRLF & _
        "左压前:" & $gTasks[$r][$T_WORK_L] & @CRLF & _
        "右压前:" & $gTasks[$r][$T_WORK_R] & @CRLF & _
        "数量:" & $gTasks[$r][$T_QTY] & "    完成:" & $gTasks[$r][$T_DONE] & _
        "    状态:" & _StatusText($gTasks[$r][$T_STATUS]) & "    操作员:" & $oper
    GUICtrlSetData($lblDetail, $s)
    _UpdateConfirmButtons()
EndFunc

; 从原生 ListView 读当前选中行，用映射表转成 $gTasks 的索引
Func _SelectFromList($iLv, ByRef $map)
    Local $aSel = _GUICtrlListView_GetSelectedIndices($iLv, True)
    If @error Or Not IsArray($aSel) Then Return
    If $aSel[0] = 0 Then Return
    Local $rowIdx = $aSel[1]
    If $rowIdx < 0 Or $rowIdx >= UBound($map) Then Return
    $gCurrent = $map[$rowIdx]
    _ShowTaskDetail($gCurrent)
EndFunc

; 主动轮询：查当前 Tab 页的 ListView 选中状态，变化时刷新详情
; 比 GUIRegisterMsg 可靠 100 倍——Tab 嵌套控件的 WM_NOTIFY 经常收不到
Func _PollSelection()
    Local $iCurTab = $gCurTab
    Local $map = $gMapAll
    Switch $iCurTab
        Case 0
            $map = $gMapAll
        Case 1
            $map = $gMapPending
        Case 2
            $map = $gMapDone
    EndSwitch
    Local $aSel = _GUICtrlListView_GetSelectedIndices($lvTasks, True)
    If Not IsArray($aSel) Or $aSel[0] = 0 Then Return
    Local $rowIdx = $aSel[1]
    If $rowIdx < 0 Or $rowIdx >= UBound($map) Then Return
    ; 对比缓存：选中没变就跳过（避免每帧重绘）
    If $iCurTab = $gLastSelLv And $rowIdx = $gLastSelIdx Then Return
    $gLastSelLv = $iCurTab
    $gLastSelIdx = $rowIdx
    $gCurrent = $map[$rowIdx]
    _ShowTaskDetail($gCurrent)
EndFunc

Func _StatusText($i)
    $i = Int($i)
    Switch $i
        Case 1
            Return "待生产"
        Case 2
            Return "进行中"
        Case 3
            Return "已完成"
        Case 4
            Return "已作废"
        Case Else
            Return "待派工"
    EndSwitch
EndFunc

Func _CurrentTask()
    Local $a[$T_COLS]
    If UBound($gTasks) <= 1 Or $gCurrent < 0 Or $gCurrent >= UBound($gTasks) Then Return $a
    For $c = 0 To $T_COLS - 1
        $a[$c] = $gTasks[$gCurrent][$c]
    Next
    Return $a
EndFunc

; 找到标题含指定文字的窗口并最大化；找不到返回 False。
; 注意：必须跳过本程序自己的窗口——「填数坐标设置（802 G0653）」标题也含 "802"，
; 否则启动时会误匹配到这个隐藏窗口，最大化+激活把它弹出来（且因 _OpenPosSettings
; 未调用而为空白），同时日志误报「下线软件已在运行」。
Func _MaximizeCutApp($sTitle)
    $gMaximizedCutTitle = ""
    Local $aList = WinList("[REGEXPTITLE:(?i).*" & $sTitle & ".*]")
    If Not IsArray($aList) Then Return False
    For $i = 1 To $aList[0][0]
        Local $hWin = $aList[$i][1]
        If $hWin = 0 Then ContinueLoop
        If WinGetProcess($hWin) = @AutoItPID Then ContinueLoop   ; 本程序窗口，跳过
        If WinGetState($hWin) = 0 Then ContinueLoop
        ; 取实际窗口标题存入全局，日志据此区分 802S（XP）/ 802 G0653（Win10）
        $gMaximizedCutTitle = WinGetTitle($hWin)
        If $gMaximizedCutTitle = "" Then $gMaximizedCutTitle = $sTitle
        WinSetState($hWin, "", @SW_MAXIMIZE)
        WinActivate($hWin)
        Return True
    Next
    Return False
EndFunc

; 提示用户手动打开下线软件（自动启动失败/未配置路径时）
Func _PromptOpenCutApp($sTitle, $sReason)
    _LogLine("下线软件自启动失败：" & $sReason)
    _ShowDarkToast("请手动打开下线软件（" & $sTitle & "）", _
        $sReason & "；要自动打开请在「设备设置 → 下线机自动化」填写下线软件路径。", 6000)
EndFunc

; 启动/最大化下线机控制软件：
; 统一读 [auto] appPath（每台机器按实际控制的软件填，XP 多为 802S，Win10 多为 G0653）。
; 程序已在运行则只做最大化，不重复启动。
Func _EnsureCutApp($bForce = False)
    ; 手动点「下线软件」按钮时强制启动（$bForce=True），不受 auto.enabled 限制；
    ; 启动阶段的自动拉起仍受 $gAutoEnabled 控制（未启用时静默返回，不打扰）。
    If Not $gAutoEnabled And Not $bForce Then Return
    Local $sTitle = $gAutoAppTitle
    If $sTitle = "" Then $sTitle = "802"
    If _MaximizeCutApp($sTitle) Then
        _LogLine("下线软件已在运行（" & $gMaximizedCutTitle & "），已最大化")
        Return
    EndIf

    Local $sPath = $gAutoAppPath
    If $sPath = "" Or Not FileExists($sPath) Then
        ; 启动阶段（非手动按钮）且未配置路径：静默返回，避免用弹窗打扰；
        ; 手动点浮窗「下线软件」按钮（$bForce）时才引导用户去配置路径。
        If Not $bForce Then Return
        _PromptOpenCutApp($sTitle, "未配置下线软件路径 appPath（当前：" & StringStripWS($sPath, 3) & "）")
        Return
    EndIf

    _LogLine("启动下线软件：" & $sPath)
    Run($sPath, "", @SW_SHOWMAXIMIZED)
    Local $iWait = $gAutoWaitSec
    If $iWait < 5 Then $iWait = 5
    Local $iStart = TimerInit()
    While TimerDiff($iStart) < $iWait * 1000
        If _MaximizeCutApp($sTitle) Then
            _LogLine("下线软件已启动并最大化（" & $gMaximizedCutTitle & "）")
            Return
        EndIf
        Sleep(300)
    WEnd
    _PromptOpenCutApp($sTitle, "等待窗口「" & $sTitle & "」超时（" & $iWait & " 秒）")
EndFunc

; 「已完成」按钮只在当前任务「进行中」(状态=2) 时可点；
; 待生产(1) / 已完成(3) 时禁用，避免跳过「开始/打印」直接完工。其它按钮状态不受影响。
; 配色：可点 = 绿底白字；禁用 = 与「最小化」按键同款灰底 + 灰字。
Func _UpdateConfirmButtons()
    Local $bEnable = False
    If UBound($gTasks) > 1 And $gCurrent >= 0 And $gCurrent < UBound($gTasks) Then
        $bEnable = ($gTasks[$gCurrent][$T_STATUS] = 2)
    EndIf
    Local $iState = $GUI_DISABLE
    Local $iBk = $CLR_BTN_NEUTRAL
    Local $iFg = 0x9FB0C9
    If $bEnable Then
        $iState = $GUI_ENABLE
        $iBk = $CLR_BTN_GREEN
        $iFg = 0xFFFFFF
    EndIf
    Local $sText = "已完成"
    If UBound($gTasks) > 1 And $gCurrent >= 0 And $gCurrent < UBound($gTasks) _
            And Int($gTasks[$gCurrent][$T_STATUS]) = 1 Then
        $sText = "待生产"
    EndIf
    GUICtrlSetData($btnConfirm, $sText)
    GUICtrlSetData($btnMainConfirm, $sText)
    GUICtrlSetState($btnConfirm, $iState)
    GUICtrlSetState($btnMainConfirm, $iState)
    GUICtrlSetBkColor($btnConfirm, $iBk)
    GUICtrlSetBkColor($btnMainConfirm, $iBk)
    GUICtrlSetColor($btnConfirm, $iFg)
    GUICtrlSetColor($btnMainConfirm, $iFg)
EndFunc

Func _UpdateFloat()
    If UBound($gTasks) <= 1 Then
        GUICtrlSetData($lblTaskNo, "暂无任务")
        GUICtrlSetData($lblSeq, "")
        GUICtrlSetData($lblBatchBig, "")
        GUICtrlSetData($lblPlan, "")
        GUICtrlSetData($lblBatchNo, "")
        GUICtrlSetData($lblOperator, "")
        GUICtrlSetData($lblCircuit, "")
        GUICtrlSetData($lblSection, "")
        GUICtrlSetData($lblLength, "")
        GUICtrlSetData($lblStripL, "")
        GUICtrlSetData($lblStripR, "")
        GUICtrlSetData($lblWorkL, "")
        GUICtrlSetData($lblWorkR, "")
        GUICtrlSetData($lblQty, "")
        GUICtrlSetData($lblStatus, "")
        _UpdateConfirmButtons()
        Return
    EndIf
    Local $a = _CurrentTask()
    Local $oper = $a[$T_OPERATOR]
    If $oper = "" Then $oper = $gOperator
    GUICtrlSetData($lblTaskNo, "任务 " & $a[$T_TASKNO])
    GUICtrlSetData($lblSeq, "原表序号 " & $a[$T_SEQ])
    GUICtrlSetData($lblBatchBig, $a[$T_BATCH])
    GUICtrlSetData($lblPlan, "计划:" & ($a[$T_PLAN] = "" ? "—" : $a[$T_PLAN]))
    GUICtrlSetData($lblBatchNo, "批次号:" & $a[$T_BATCHNO])
    GUICtrlSetData($lblOperator, "操作员:" & $oper)
    GUICtrlSetData($lblCircuit, "线号:" & $a[$T_CIRCUIT] & "    材质:" & $a[$T_MATERIAL])
    GUICtrlSetData($lblSection, "截面:" & $a[$T_SECTION] & "    颜色:" & $a[$T_COLOR])
    GUICtrlSetData($lblLength, "长度:" & $a[$T_LENGTH])
    GUICtrlSetData($lblStripL, "左剥皮:" & $a[$T_STRIP_L] & "    左端子:" & $a[$T_TERM_L])
    GUICtrlSetData($lblStripR, "右剥皮:" & $a[$T_STRIP_R] & "    右端子:" & $a[$T_TERM_R])
    GUICtrlSetData($lblWorkL, "左压前:" & $a[$T_WORK_L])
    GUICtrlSetData($lblWorkR, "右压前:" & $a[$T_WORK_R])
    GUICtrlSetData($lblQty, "数量:" & $a[$T_QTY])
    GUICtrlSetData($lblStatus, "状态:" & _StatusText($a[$T_STATUS]))
    _UpdateConfirmButtons()
EndFunc

Func _PrevTask()
    If UBound($gTasks) <= 1 Then Return
    $gCurrent -= 1
    If $gCurrent < 0 Then $gCurrent = UBound($gTasks) - 1
    _UpdateFloat()
EndFunc

Func _NextTask()
    If UBound($gTasks) <= 1 Then Return
    $gCurrent += 1
    If $gCurrent >= UBound($gTasks) Then $gCurrent = 0
    _UpdateFloat()
EndFunc

; 定位到第一条可开工任务（status=1 待生产 或 2 进行中），同步列表视图。返回是否找到。
Func _LocateFirstPending()
    $gCurrent = 0
    Local $bFound = False
    If UBound($gTasks) > 1 Then
        Local $n = UBound($gTasks)
        For $i = 0 To $n - 1
            Local $st = Int($gTasks[$i][$T_STATUS])
            If $st = 1 Or $st = 2 Then
                $gCurrent = $i
                $bFound = True
                ExitLoop
            EndIf
        Next
    EndIf
    _FillLists()
    _UpdateFloat()
    Return $bFound
EndFunc

; 浮窗「刷新任务」：重新拉取服务器任务列表，并定位到第一条非已完成（status<>3 且 <>4）任务。
; 用于改派后旧机台缓存未刷新、仍显示旧任务的情况。
Func _RefreshTaskButton()
    _LogLine(">>> 手动刷新任务列表")
    If Not _RefreshTasks(False) Then
        _ShowServerError("刷新任务")
        Return
    EndIf
    Local $bFound = _LocateFirstPending()
    _LogLine("<<< 刷新完成，已定位到第一条非已完成任务（找到=" & $bFound & "）")
EndFunc

; 完成后自动切到下一条可开工的任务：只认「待生产(1) / 进行中(2)」，
; 跳过已完成(3)、已作废(4) 以及待分配(0，未派工/未指定机台，设备端无法开工)
Func _MoveNextPending()
    If UBound($gTasks) <= 1 Then Return
    Local $n = UBound($gTasks)
    For $k = 1 To $n
        Local $i = $gCurrent + $k
        If $i >= $n Then $i -= $n
        Local $st = Int($gTasks[$i][$T_STATUS])
        If $st = 1 Or $st = 2 Then
            $gCurrent = $i
            ExitLoop
        EndIf
    Next
EndFunc

Func _ShowSubmitError($sMsg)
    _ShowDarkToast("提交失败：本次操作未保存。", $sMsg & "；请检查局域网后重试。", 5000)
EndFunc

Func _DoStart()
    If $gAutoRunning Then
        _LogLine("!! 自动化正在运行，忽略重复开始请求")
        Return
    EndIf
    If $gBlockStartUntil > 0 And TimerDiff($gBlockStartUntil) < 3000 Then
        _LogLine("!! 改派拦截后短暂抑制自动开始，请勿连续按回车")
        Return
    EndIf
    $gBlockStartUntil = 0
    _SaveMainOperator()   ; 主界面改的操作员立即生效
    If UBound($gTasks) <= 1 Then Return
    Local $a = _CurrentTask()
    ; 开始/打印前先刷新：任务已改派到其他机台时服务器不再返回它，直接拦截并弹提示。
    ; （不能只靠 _ApiStart 的错误文本判断——中文编码不一致时 StringInStr 会匹配失败）
    Local $iTaskId = $a[$T_ID]
    If Not _RefreshTasks(False) Then
        _LogLine("!! 开始前刷新任务失败，已取消，请重试")
        _ShowDarkToast("刷新任务失败", "无法连接服务器，本次未开始任务。", 5000)
        Return
    EndIf
    Local $bOwned = False
    For $i = 0 To UBound($gTasks) - 1
        If $gTasks[$i][$T_ID] = $iTaskId Then
            $bOwned = True
            $gCurrent = $i   ; 刷新后按 ID 重新定位，避免取到别的任务
            ExitLoop
        EndIf
    Next
    If Not $bOwned Then
        _LogLine("!! 任务 " & $a[$T_TASKNO] & " 已不在本机台任务列表（可能已改派），已取消开始")
        ; 自动定位到第一条未完成任务；3 秒内抑制回车/点击，避免误把下一条任务开工
        Local $bFound = _LocateFirstPending()
        $gBlockStartUntil = TimerInit()
        _LogLine("改派拦截后自动定位：" & ($bFound ? "已跳到下一条未完成任务" : "本机台无未完成任务"))
        _ShowReassignOverlay()
        Return
    EndIf
    $a = _CurrentTask()
    Local $sResp = ""
    If Not _ApiStart($a[$T_ID], $gMachineNo, $sResp, $gOperator) Then
        _LogLine("!! 开始任务失败：任务 " & $a[$T_TASKNO] & " - " & $sResp)
        ; 任务已改派/不属于本机台：用半透明黑提示窗（同自动化提示），不阻塞操作
        If StringInStr($sResp, "不属于当前机台") > 0 Or StringInStr($sResp, "已改派") > 0 Then
            _ShowReassignOverlay()
        Else
            _ShowSubmitError($sResp)
        EndIf
        Return
    EndIf
    _LogLine("开始任务：" & $a[$T_TASKNO] & "  线束 " & $a[$T_BATCH] & "  数量 " & $a[$T_QTY])
    $gTasks[$gCurrent][$T_STATUS] = 2
    Local $sErr = ""
    If _PrintTaskLabel($a, 1, $a[$T_QTY], $sErr) Then
        _LogLine("打印成功：" & $a[$T_TASKNO] & "  总需求 " & $a[$T_QTY] & " 根")
    Else
        _LogLine("!! 打印失败：" & $a[$T_TASKNO] & " - " & $sErr)
        _ShowDarkToast("打印失败：" & $a[$T_TASKNO], $sErr, 5000)
    EndIf
    ; 自动操作勾选：打印的同时把本条任务数据填进第三方软件；
    ; 未勾选只打印，等用户手动在下线软件填写后再点「已完成」
    If $gAutoOperate Then
        $gAutoRunning = True
        $gAbortAuto = False
        _AutoOverlayShow()
        _W10FillTask($a)
        If $gAbortAuto Then
            _LogLine("!! 自动化已被 ESC 中断，后续步骤已跳过")
            $gAbortAuto = False
        EndIf
        $gAutoRunning = False
        _AutoOverlayHide()
    Else
        _LogLine("未勾选「自动操作」：仅打印，请手动填写下线软件后点「已完成」")
    EndIf
    _ApiDeviceLogFlush()   ; 本条任务日志即时上报服务器（含未勾选自动操作的场景）
    _FillLists()
    _UpdateFloat()
EndFunc

; 点「已完成」= 整条任务一次完成（不按数量分批），完成后自动跳到下一条
Func _DoConfirm()
    _SaveMainOperator()   ; 完成回传使用主界面填写的操作员
    If UBound($gTasks) <= 1 Then Return
    Local $a = _CurrentTask()
    Local $iRest = $a[$T_QTY] - $a[$T_DONE]
    If $iRest < 1 Then $iRest = 1
    Local $sResp = ""
    If Not _ApiConfirm($a[$T_ID], $gMachineNo, $gOperator, $sResp, $iRest) Then
        _LogLine("!! 完成任务失败：任务 " & $a[$T_TASKNO] & " - " & $sResp)
        _ShowSubmitError($sResp)
        Return
    EndIf
    _LogLine("任务已完成：" & $a[$T_TASKNO] & "  本次 +" & $iRest & " 条")
    $gTasks[$gCurrent][$T_DONE] = _JsonGetInt($sResp, "doneQty", $a[$T_QTY])
    $gTasks[$gCurrent][$T_STATUS] = _JsonGetInt($sResp, "status", 3)
    _MoveNextPending()
    Local $aNext = _CurrentTask()
    If $aNext[$T_ID] > 0 And $aNext[$T_ID] <> $a[$T_ID] Then
        _LogLine("自动切换到下一条任务：" & $aNext[$T_TASKNO] & "（" & _StatusText($aNext[$T_STATUS]) & "）")
    Else
        _LogLine("没有其他待生产/进行中的任务")
    EndIf
    _ApiDeviceLogFlush()   ; 完成/报产日志即时上报服务器
    _FillLists()
    _UpdateFloat()
EndFunc

Func _DoPrint()
    If UBound($gTasks) <= 1 Then Return
    Local $a = _CurrentTask()
    ; 打印前刷新：若任务已被改派/删除，服务器返回的任务列表里不再有它
    Local $iTaskId = $a[$T_ID]
    If Not _RefreshTasks(False) Then
        _LogLine("!! 打印前刷新任务失败，已取消打印，请重试")
        _ShowServerError("打印前刷新任务")
        Return
    EndIf
    Local $bOwned = False
    For $i = 0 To UBound($gTasks) - 1
        If $gTasks[$i][$T_ID] = $iTaskId Then
            $bOwned = True
            $gCurrent = $i
            ExitLoop
        EndIf
    Next
    If Not $bOwned Then
        _LogLine("!! 任务 " & $a[$T_TASKNO] & " 已不在本机台任务列表（可能已改派），已取消打印")
        Local $bFound = _LocateFirstPending()
        $gBlockStartUntil = TimerInit()
        _LogLine("改派拦截后自动定位：" & ($bFound ? "已跳到下一条未完成任务" : "本机台无未完成任务"))
        _ShowReassignOverlay()
        Return
    EndIf
    $a = _CurrentTask()
    Local $sErr = ""
    If _PrintTaskLabel($a, 1, $a[$T_QTY], $sErr) Then
        _LogLine("打印成功（主界面）：" & $a[$T_TASKNO] & "  总需求 " & $a[$T_QTY] & " 根")
    Else
        _LogLine("!! 打印失败（主界面）：" & $a[$T_TASKNO] & " - " & $sErr)
        _ShowDarkToast("打印失败：" & $a[$T_TASKNO], $sErr, 5000)
    EndIf
EndFunc

Func _MainSetCurrent()
    _UpdateFloat()
    GUISetState(@SW_HIDE, $hMain)
    GUISetState(@SW_SHOW, $hFloat)
EndFunc

Func _FloatDrag()
    Local $a = GUIGetCursorInfo($hFloat)
    If @error Or $a[4] <> $lblFloatTitle Then Return
    DllCall("user32.dll", "int", "ReleaseCapture")
    DllCall("user32.dll", "int", "SendMessage", "hwnd", $hFloat, "uint", 0x0112, "wparam", 0xF012, "lparam", 0)
EndFunc

Func _TrayShowFloat()
    GUISetState(@SW_SHOW, $hFloat)
    WinActivate($hFloat)
EndFunc

Func _TrayHideFloat()
    GUISetState(@SW_HIDE, $hFloat)
EndFunc

Func _TrayShowMain()
    _RefreshTasks(False)
    GUISetState(@SW_SHOW, $hMain)
    WinActivate($hMain)
EndFunc

Func _TrayExit()
    Exit
EndFunc

; ============================================================================
; 浮窗鼠标穿透
;   整体加 WS_EX_TRANSPARENT：鼠标事件直接送到下层第三方软件（802 G0653）；
;   当鼠标落在按钮矩形或操作日志框上时临时去掉该样式，让按钮可点击、日志框可滚动。
; ============================================================================
Func _FloatClickThroughTick()
    If Not $gClickThrough Then Return
    If Not IsHWnd($hFloat) Then Return
    ; 浮窗隐藏或主界面/设置窗口激活时不处理
    Local $aState = WinGetState($hFloat)
    If BitAND($aState, 2) = 0 Then
        _FloatSetTransparent(False)
        Return
    EndIf

    Local $aPos = WinGetPos($hFloat)
    If @error Then Return
    Local $aMouse = MouseGetPos()
    Local $rx = $aMouse[0] - $aPos[0]
    Local $ry = $aMouse[1] - $aPos[1]

    ; 按钮矩形（相对浮窗坐标，与 _BuildUi 中一致）
    Local $bOnButton = False
    If $rx >= 340 And $rx <= 416 And $ry >= 10 And $ry <= 44 Then $bOnButton = True       ; 主界面
    If $rx >= 16  And $rx <= 414 And $ry >= 440 And $ry <= 486 Then $bOnButton = True     ; 上一条/下一条/开始/已完成
    If $rx >= 16  And $rx <= 414 And $ry >= 492 And $ry <= 532 Then $bOnButton = True     ; 最小化
    If $rx >= 16  And $rx <= 414 And $ry >= 538 And $ry <= 578 Then $bOnButton = True     ; 下线软件/管理员登录/重新填数
    If $rx >= 16  And $rx <= 414 And $ry >= 612 And $ry <= 612 + $gFloatLogH Then $bOnButton = True   ; 操作日志框（可滚动）

    ; 鼠标在按钮上 → 关闭穿透（可点击）；其余区域 → 开启穿透（透给下层）
    _FloatSetTransparent(Not $bOnButton)
EndFunc

Func _FloatSetTransparent($bOn)
    If Not IsHWnd($hFloat) Then Return
    If $gFloatTransparent = $bOn Then Return
    Local $iStyle = _WinAPI_GetWindowLong($hFloat, $GWL_EXSTYLE)
    If @error Then Return
    If $bOn Then
        _WinAPI_SetWindowLong($hFloat, $GWL_EXSTYLE, BitOR($iStyle, $WS_EX_TRANSPARENT))
    Else
        _WinAPI_SetWindowLong($hFloat, $GWL_EXSTYLE, BitAND($iStyle, BitNOT($WS_EX_TRANSPARENT)))
    EndIf
    $gFloatTransparent = $bOn
EndFunc

; 设置浮窗视觉透明度：$iPercent 10~100（100=完全不透明）
; 用 WS_EX_LAYERED + SetLayeredWindowAttributes(LWA_ALPHA)，与鼠标穿透 WS_EX_TRANSPARENT 互不冲突
Func _FloatSetOpacity($iPercent)
    If Not IsHWnd($hFloat) Then Return
    If $iPercent < 10 Then $iPercent = 10
    If $iPercent > 100 Then $iPercent = 100
    Local $iAlpha = Int($iPercent * 255 / 100)   ; 百分比 → 0~255
    If $iAlpha < 26 Then $iAlpha = 26

    Local $iStyle = _WinAPI_GetWindowLong($hFloat, $GWL_EXSTYLE)
    If BitAND($iStyle, 0x80000) = 0 Then   ; 0x80000 = WS_EX_LAYERED
        _WinAPI_SetWindowLong($hFloat, $GWL_EXSTYLE, BitOR($iStyle, 0x80000))
    EndIf
    DllCall("user32.dll", "bool", "SetLayeredWindowAttributes", _
        "hwnd", $hFloat, "dword", 0, "byte", $iAlpha, "dword", 0x2)   ; 0x2 = LWA_ALPHA
EndFunc

; 自动化提示窗：仅显示/隐藏，不改变焦点；WS_EX_TRANSPARENT 让鼠标点击穿过提示窗
Func _AutoOverlayShow()
    If Not IsHWnd($hAutoOverlay) Then Return
    Local $iW = 560, $iH = 180
    Local $iX = Int((@DesktopWidth - $iW) / 2)
    Local $iY = Int((@DesktopHeight - $iH) / 2)
    If $iX < 0 Then $iX = 0
    If $iY < 0 Then $iY = 0
    WinMove($hAutoOverlay, "", $iX, $iY, $iW, $iH)
    DllCall("user32.dll", "bool", "SetLayeredWindowAttributes", _
        "hwnd", $hAutoOverlay, "dword", 0, "byte", 178, "dword", 0x2) ; alpha≈70% 黑
    GUISetState(@SW_SHOWNOACTIVATE, $hAutoOverlay)
EndFunc

Func _AutoOverlayHide()
    If Not IsHWnd($hAutoOverlay) Then Return
    GUISetState(@SW_HIDE, $hAutoOverlay)
EndFunc

; 通用半透明提示窗：屏幕居中、半透明黑、置顶但鼠标穿透，$iMs 毫秒后自动隐藏。
; $sTitle 第一行（白色加粗），$sDetail 第二行（灰色小字），长文本按 @CRLF 折行显示。
Func _ShowDarkToast($sTitle, $sDetail = "", $iMs = 4000)
    If Not IsHWnd($hReassignOverlay) Then Return
    ; 长文本折叠：最多保留 3 行，超出末尾加省略号
    Local $sD = StringReplace($sDetail, @CRLF, "  ")
    If StringLen($sD) > 90 Then $sD = StringLeft($sD, 88) & "..."
    GUICtrlSetData($lblReassignHint1, $sTitle)
    GUICtrlSetData($lblReassignHint2, $sD)
    Local $iW = 620, $iH = 200
    Local $iX = Int((@DesktopWidth - $iW) / 2)
    Local $iY = Int((@DesktopHeight - $iH) / 2)
    If $iX < 0 Then $iX = 0
    If $iY < 0 Then $iY = 0
    WinMove($hReassignOverlay, "", $iX, $iY, $iW, $iH)
    DllCall("user32.dll", "bool", "SetLayeredWindowAttributes", _
        "hwnd", $hReassignOverlay, "dword", 0, "byte", 190, "dword", 0x2)
    GUISetState(@SW_SHOWNOACTIVATE, $hReassignOverlay)
    AdlibUnRegister("_HideReassignOverlay")
    AdlibRegister("_HideReassignOverlay", $iMs)
EndFunc

; 兼容旧调用：任务已改派专用提示
Func _ShowReassignOverlay()
    _ShowDarkToast("当前任务已改派到其他机器。", "请点击右下角「刷新任务」按钮。", 5000)
EndFunc

Func _HideReassignOverlay()
    AdlibUnRegister("_HideReassignOverlay")
    If IsHWnd($hReassignOverlay) Then GUISetState(@SW_HIDE, $hReassignOverlay)
EndFunc
