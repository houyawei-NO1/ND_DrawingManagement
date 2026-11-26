# 南都工作平台（ND_DrawingManagement）现状文档

> 本文件是项目现状的单一事实源。接手改动前先读这里；发现文档与代码不一致时，先修正文档再改代码。
>
> 最后更新：2026-11-26。当前基线：PC 端安装包 stamp `20261126195552`，设备端安装包 `下线机设备20261123-x86.exe`。

---

## 1. 项目定位与目录

| 端 | 技术 | 目录 | 角色 |
|---|---|---|---|
| PC 主程序 | Qt 6.8.3 / C++17 / CMake | `ND_DrawingManagement_PC/` | 权威数据源，内置 HTTP 服务端口 `8080`，所有业务数据由服务器主机落盘 |
| 手机端 | Kotlin / Android | `ND_DrawingManagement_Android/` | 离线只读 + 增量同步，管端子线束库存和扫码入库 |
| 下线机 | AutoIt 3 | `ND_DrawingManagement_Device/` | 通过 HTTP 取下线任务、执行填数、回写结果、打印标签 |

根目录 `build/` 为旧版残留，新构建一律走 `ND_DrawingManagement_PC/CMakeLists.txt` 或 `ND_DrawingManagement_Device/build_device.ps1`。

---

## 2. 当前运行路径与构建

### 2.1 PC 端

- 默认工作根：`E:/HouYawei/0000图纸`（可由 `QSettings storage/root` 覆盖）。
- 数据库：`E:/HouYawei/0000图纸/数据库/nd_drawings.db`。
- 安装包数据目录：`ND_DrawingManagement_PC/installer/packages/com.nd.ndmpc/data/`。
  - `ND_DrawingManagement_PC.exe`
  - `version.txt`：`version=yyyy-MM-dd`、`stamp=yyyyMMddHHmmss`，用于检查更新识别同日重编。
- 构建目录：`ND_DrawingManagement_PC/_build_check`（当前可用 MinGW/Ninja 配置）。

```powershell
$env:PATH = "D:\Qt\Tools\mingw1310_64\bin;D:\Qt\Tools\Ninja;D:\Qt\Tools\CMake_64\bin;$env:PATH"
& "D:\Qt\Tools\CMake_64\bin\cmake.exe" --build "ND_DrawingManagement_PC\_build_check" --config Release
```

构建后把 `_build_check\bin\ND_DrawingManagement_PC.exe` 同步到 installer data，并更新 `stamp`。

### 2.2 设备端

- 只发布 **x86 一套包**，XP / Win10 共用：`下线机设备yyyyMMdd-x86.exe`。
- 版本号在 `CutDevice.au3` 的 `$gAppVerBase = "yyyyMMdd"`，build 脚本读取后生成文件名。
- 配置与日志目录：`D:\ND_DrawingManagement_Device\`。
  - `config.ini`
  - `logs\update.log`：设备端自更新日志。
- 构建脚本：`ND_DrawingManagement_Device/build_device.ps1`，完成 Au3Check + Aut2Exe，已增加 Aut2Exe 异步落盘等待。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File "ND_DrawingManagement_Device\build_device.ps1"
```

### 2.3 手机端

```bash
cd ND_DrawingManagement_Android
./gradlew assembleDebug
```

APK 版本仍按文件名/修改日期识别。

---

## 3. PC 端模块现状

### 3.1 页面栈 `m_stack`

| 页索引 | 板块 | 类 / 文件 | 登录要求 |
|---:|---|---|---|
| 0 | 图纸 | `MainWindow` 内嵌 body（分类、搜索、列表、预览） | 免登录 |
| 1 | 图纸 | `EntryDialog` / `ui/entrydialog.cpp` | 需登录 |
| 2 | 图纸 | `ManagePage` / `ui/managepage.cpp` | 需登录 |
| 3 | 全局 | `SettingsDialog` / `ui/settingsdialog.cpp` | 免登录，用于改服务器地址/角色，避免旧 IP 死锁 |
| 4 | 工具 | `ToolsPage` / `ui/toolspage.cpp` | 免登录 |
| 5 | 线束 | `MoldTerminalPage` / `ui/moldterminalpage.cpp` | 需登录 |
| 6 | 线束 | `CutTaskPage` / `ui/cuttaskpage.cpp` | 需登录 |
| 7 | 线束 | `MoldQueryPage` / `ui/moldquerypage.cpp` | 免登录 |

离线时免登录查询页不得发同步 HTTP：`MoldQueryPage`、`ChipQueryPage` 都先检查 `RemoteApiClient::reachable()`。
- 启动时若本机保存过 `login/user` 与 `login/password`，首轮加载后自动静默登录；验证失败保持未登录且不弹窗；主动退出登录会清除保存凭据，避免下次又被自动登录。

### 3.2 独立窗口 / 公共控件

- `NdMessageBox`：统一深色半透明提示窗，禁止再使用原生 `QMessageBox`。
- `NdCheckBox`：统一勾选框，选中态为方框内白色对勾，禁止绿色实心块。
- `OverlayMask`：通用遮罩基类。
- `OcrImageDrop`、`OcrResultPopup`：图纸 OCR 拖入框和结果浮层。
- `UpdateDialog`、`ChangeLogDialog`、`RoleSelectDialog`、`MaterialCodeDialog`：版本更新、更改记录、角色选择、物料编码/数量录入面板。

### 3.3 核心数据表

- `product` / `product_ext` / `field_config` / `drawing` / `change_log` / `user`
- `app_meta`：应用元信息，当前也保存 `qty_batch_import_date`。
- `product_qty_log`：每日结存数量日志。
- `op_log`：用户操作日志，`detail` 统一使用 JSON 数组：`[{"field":"…","before":"…","after":"…"}]`。
- `stock_batch` / `stock_archive`：库存批次/归档。
- `chip_item`、`mold_item`：芯片/端子、模具端子主数据。
- 下线业务：`cut_harness` / `cut_item` / `cut_task` / `cut_machine` / `cut_rule` / `cut_device_state` / `cut_print_log`。

### 3.4 关键业务口径

- 产品唯一性：`分类 + 型号`。
- 图纸类型：下发图 / 会签图；OCR 识别到外发/下发按下发图，会签按会签图，其余默认下发图。
- 分类：控制器 / 电器盒 / 开关 / 传感器 / 仪表 / 线束 / 方向盘。
- 下线材料归组：`截面 + 颜色`。该策略会让机台任务数量不均，但每台机少换线，是现场确认的取舍。
- 已派工任务列表按 `cutSectionNumber()` 数值升序 + 颜色排序，避免字符串排序把 `4.0` 排到 `0.5` 前。
- 生产计划 ID 列表显示连续序号；真实数据库 ID 存 `Qt::UserRole`，显示序号不参与外键。
- `xx改xx / xx改为xx` 规则只取“改”后面的有效编码参与匹配。

### 3.5 操作日志规范

- 写入统一走 `DatabaseManager::addOpLog()`；连接类每日日志走 `DatabaseManager::addOpLogOncePerDay()`。
- 手机端登录/同步、客户机端连接、下线机端连接、网页端连接：每类每天只记一条，用户名为“系统”，详情记录 IP / 设备 / 接口 / 状态；同日再次连接时刷新该行详情与时间，不按 IP 拆成多条。
- 用户日志列表从详情解析连接信息，在“名称”列显示“手机 IP 已同步”“客户端 IP 已连接，用户 X 已登录”“网页端 IP 已连接”等具体文案；底部状态栏同步使用同一口径。
- `model`：真实型号；没有型号的业务（如部分打印）才允许为空。
- `name`：用户可识别对象，例如下线任务号 `20261123-37`；派单规则日志显示“匹配值 → 目标机台”。
- `detail`：必须是 JSON 变更数组，使用 `opRow()` + `opRowsJson()`；不要写普通文本，否则详情显示“无字段变化”。旧的非 JSON 详情按“日志说明”兼容显示。
- 任务改派详情：`任务 XXXX 的机台 | 旧机台 → 新机台`。
- 下线任务完成/报产详情：真实型号 + 用户任务号，变更项为完成数量和任务状态。

### 3.6 批量数量导入

- 数量录入 OCR 点击“应用到数据库”时，服务器记录 `app_meta.qty_batch_import_date`。
- 若产品历史有数量、本次日期未录入、且不在截图识别结果中，统一弹窗询问：确认截图未截全还是数量确实为 0。
  - 确定：写入数量 `0` 和当天 `product_qty_log`。
  - 取消：本次不写，提示手动到图纸/图纸管理/数量管理修改。
- 数量管理弹窗可按指定日期新增或覆盖数量，数量允许填 `0`；写入后同步更新当前数量。
- 批量识别点击“应用到数据库”后不再逐条记录“录入/修改每日数量”，统一写一条“批量录入数量”；单独操作数量仍逐条记录。
- 连续两天已写入 0 的产品不再重复追问；重新录入非 0 后恢复追问逻辑。

### 3.7 技术板块

- PC 主导航在“线束”后新增“技术”，内部三个页签：项目管理、技术确认、技术通知。
- 有账号的办公室人员可增删改；未登录只读，所有写按钮禁用。
- 技术确认字段：日期、名字、简要描述、具体细节、我方验证及回复、状态（`待验证 / 已回复 / 已关闭`）。
- 技术通知字段：日期、名字、产品、描述、具体细节；产品必须从产品库多选，不设状态。
- 富文本字段可直接粘贴图片，图片以 Base64 内嵌并随记录保存，不提供独立附件管理界面。
- 数据表：`tech_confirm`、`tech_notice`、`tech_project`、`tech_project_item`、`tech_project_progress`、`tech_project_issue`、`tech_project_plan`、`tech_project_plan_log`。
- 项目管理按项目展示进度、工作项、问题、计划；左侧项目列表按优先级排序。
- 项目列表新增可折叠分类：「已完成」（状态完成或进度 100%）与「折叠」（超过两个月没有动态，或手动归类），默认收起，点击分组头可展开/收起并显示该类数量。
- 右键项目可“归类到折叠 / 移出折叠”；状态保存在 `tech_project.fold_state`（0 自动、1 手动折叠、2 手动移出），手动移出覆盖自动归类，且不刷新 `updated_at`。写入走 `tech_write` + `set_project_fold`。
- 技术页二级页签与三级页签统一使用工程 QSS：选中淡蓝底 + 底部蓝线，取消原绿色下划线局部样式。
- 计划节点支持完成打勾和推迟；推迟原因必填，当前节点及后续未完成节点整体顺延，已完成节点不变。
- 关于页运行设置新增“技术计划提醒”，默认关闭；到点检查到期/逾期计划节点和项目问题，有事项时右下角提醒。
- 第一阶段只做 PC 端；网页端后续做只读展示。

### 3.8 下线任务智能分配

- 每台机器的「线径(截面)」范围规则只允许一条；保存时自动合并到该机器已有范围规则，编辑其它规则为线径时替换旧范围规则。
- 「任务与派工」的型号筛选只显示派工中计划下已有任务的型号，未派工或历史计划型号不进入列表；切换计划时同步刷新。
- 点击「智能分配」时，弹窗可勾选本次参与分配的机台和派单规则字段；规则字段为线径(截面)、端子、防水栓(压前作业)、颜色、材质，默认全部勾选。
- 取消勾选的规则字段或目标机台，对应规则本次不参与匹配；命中这类规则的明细改为按线材归组和各机台任务量，分配到已勾选机台。
- 线径字段取消勾选时，所有已勾选机台都作为候选；线径字段保持勾选但没有规则覆盖的明细，仍归「其他」人工/手动下线。
- 多计划预览请求 `plan_preview_dispatch` 携带 `ruleFields`；老请求不带该参数时按全部字段处理。
- 左下角统计区分正式派工任务与待确认预览；没有正式派工任务时不再把预览数量写成“任务数量”，预览条数/机台分布只按当前计划、型号、机台、状态筛选计算。
- 「任务与派工」页只展示和统计 `dispatching=1` 的派工中计划任务；计划下拉默认项为“全部派工中计划”，历史/已完成计划的任务只在「历史计划」页查看。

---

## 4. HTTP 服务

服务实现：`ND_DrawingManagement_PC/server/lanhttpserver.cpp`。

### 4.1 浏览器只读

- `GET /`：内嵌查询网页。
- `GET /drawing?id=N`：图纸预览。
- `POST /api/stock`：库存页数据，返回 `batch_date` 和每条记录的 `latest_qty_date`。
- 网页「关于 / 客户端下载」展示 PC、Android、下线机设备端版本与下载入口。

### 4.2 PC 客户端

- `POST /api/auth/login`：登录并返回 token/角色。
- `POST /api/data`：只读查询 action 分发，例如 `list_op_logs`、`list_missing_qty_products`、`tech_query`。
- `POST /api/write`：写操作 action 分发，必须带有效 token；技术板块统一使用 `tech_write` + `kind`。

### 4.3 手机端离线同步

- `/api/sync/schema`、`/api/sync/meta`
- `/api/sync/products`、`/api/sync/drawings`、`/api/sync/qty_logs`
- `/api/sync/categories`、`/api/sync/fields`
- `/api/sync/file?path=相对路径`

### 4.4 设备端

- `POST /api/device/auth`：`machineNo + deviceKey` 鉴权。
- `POST /api/data`：action=`cut_query`，what=`tasks`。
- `POST /api/write`：op=`start_task` / `confirm_task` / `log_print` / `device_log`。
- 检查更新：
  - `GET /api/update/device/info?arch=x86`
  - `GET /api/update/device/package?arch=x86`

### 4.5 三端更新

- `POST /api/update/info`、`POST /api/update/upload`
- `GET /api/update/package`、`GET /api/update/android/info`、`GET /api/update/android/package`
- 版本元数据 `changelog` 保存该端更新日志，留空自动沿用同类型上一版本的日志；PC / Android / Device 各自独立。
- PC 与网页端共用同一安装包，但日志分开填写：`changelog` 为 PC 端日志，`changelog_web` 为网页端日志；上传完成用户日志也分别记录两类内容。
- PC 版本查询接口返回 `changelog` / `changelog_web`；网页端「关于」页左侧为平台介绍/下载卡片，右侧按 PC、网页、手机、下线机设备四栏展示更新日期（`uploaded_at`）和更新日志。
- 设备端只保留 x86 最新包；历史按 `build_stamp` 识别同日重编。

---

## 5. 网页库存显示规则

- 库存接口返回批量导入日期 `batch_date` 和每条产品最新数量日期 `latest_qty_date`。
- `latest_qty_date < batch_date` 且数量非 `0`：视为陈旧数量。
  - 数量显示为 `78（4天前）`。
  - 行样式 `row-stale`：紫色系，与低库存红色区分。
  - 排序进入报警区最前。
- 最新数量为 `0` 时不再显示紫色陈旧提示，仍按最小/最大预警规则显示红/黄/绿/白。
- 排序优先级：陈旧（紫）→ 低于下限（红）→ 高于上限（黄）→ 安全区间（绿）→ 未设预警（白）。

---

## 6. 设备端现状

### 6.1 主界面与交互

- 右侧常驻浮窗：`430 × 770`，右下角，`WS_POPUP + TOPMOST + TOOLWINDOW`。
- 主窗口：自绘标签按钮 + 原生 ListView，AdLib 轮询选中行刷新详情。
- 按钮：上一条、下一条、开始/打印、已完成、最小化、重新填数、管理员登录、下线软件、自动操作。
- 回车触发开始/打印；ESC 中断自动化。
- 自动化执行时屏幕中央显示半透明黑色提示窗：
  - “自动化运行中，请勿操作鼠标和键盘。”
  - “按ESC退出本次自动化”
  - 置顶但不抢焦点，鼠标穿透，不影响下层软件自动点击。

### 6.2 自更新

- 点击“检查更新”后校验 HTTP 200、文件大小和 PE 头 `MZ`；提示框显示服务器返回的 `changelog` 更新内容。
- 用 `build_stamp` 与当前 exe 修改时间比较，可识别同一天重编的新包。
- Win10/Win7 使用 PowerShell `runas` 提权：结束旧 PID → 重试覆盖 → 启动新版本 → 写日志。
- XP 使用 cmd 兜底：`taskkill` + 重试复制 + 日志。

### 6.3 标签打印

- 打印机：Deli DL-720C，TSPL，40mm × 100mm，203dpi（8 dots/mm），GAP 2mm。
- 标签 12 行表格 + 底部大空框；中间空白行必须保持中心 `y=400`。
- 字体最小 24 号；线号值优先 32，放不下用 24，不再降到 16/12。
- 标题：已改为“截面”“机台”。
- 第 1~6 行压缩为 `42/42/43/43/43/43`，匀出高度给左/右端子。
- 左/右端子行高 `52`，端子值最多两行 24 号字居中。
- 上半区总高度仍为 `360`，空白行仍为 `368..432`，中心 `400`。
- RAW 打印主链路通过 Win32 `OpenPrinterW / StartDocPrinterW / WritePrinter`；fallback 写 `.prn` + PowerShell C# P/Invoke。

---

## 7. 架构红线

1. **服务器主机是唯一写入点**：PC 客户端和设备端都通过 `/api/write` 写，不直接操作 SQLite。
2. **数据库路径**以 `defaultStorageRoot()` 为准，默认 `E:/HouYawei/0000图纸/数据库/nd_drawings.db`，不要再写“exe 同级 data”。
3. **所有提示窗**必须使用 `NdMessageBox`；不得新增 `QMessageBox`。
4. **勾选框**优先 `NdCheckBox`。
5. **启动期禁止同步网络请求**：首帧前不要 ping / fieldConfigs / searchProducts；初始化加载放到 `MainWindow::showEvent()` 后的 `startInitialLoad()`。
6. **操作日志 detail 必须是 JSON 数组**，否则详情显示“无字段变化”。
7. **PC 安装包只维护 64 位**；设备端只维护 x86 一套包。
8. **设备端包必须按当天日期重新生成版本号**：`下线机设备yyyyMMdd-x86.exe`。
9. **标签空白行中心固定 `y=400`**；调整上半区行高时必须同步保持总高度。
10. **Qt 端打印/查询页面不要使用同步 HTTP 阻塞首帧**；离线直接显示未连接提示。
11. **首次启动默认客户端**：未配置角色或服务器工作路径不可用时先弹出角色选择；数据库初始化失败允许重新选择角色，不再直接退出。

---

## 8. 当前已知限制

- 历史操作日志中未保存旧机台/型号快照的记录，无法补成完整“从 X 到 Y”。
- 原生 ListView 不支持真正单元格换行，设备端靠加宽列和底部完整详情区规避。
- 手机端增量同步目前没有“已删除记录”通知机制。
- OCR 每次仍启动独立 PaddleOCR-json 进程，未做常驻优化。
- 设备端 win10 自动化依赖第三方软件控件实例和坐标，现场变更布局后需重新校准坐标。

---

## 9. 近期变更记录

> 只保留近期关键记录；历史细节请查 git 或 IDE History。以下按端和变更主题记录，不再使用内部版本简称。

### 9.1 设备端

| 变更主题 | 简述 |
|---|---|
| 端子两行显示 | 左/右端子值支持两行 24 号字；从上 6 行匀高度，空白行中心不变。 |
| 自动化提示窗 | 自动化运行时居中半透明黑窗提示，支持 ESC 中断，鼠标穿透。 |
| 自更新覆盖 | 检查更新改为提权覆盖、强杀旧进程、重试复制、启动新版本；校验 HTTP 200、文件大小、PE 头、build_stamp。 |
| 标签字号与列宽 | 标签标题改“截面/机台”；字体最小 24；线号窄格加宽；型号不再降级或截断。 |
| 按线径分捆打印 | ≤1.0 每捆 50，>1.0 每捆 25。 |
| 早期设备端改动 | 设备 UI、坐标校准、打印、派工、日志、异常处理等历史改动。 |

### 9.2 PC 端

| 变更主题 | 简述 |
|---|---|
| 版本更新日志链路 | 版本管理页改为卡片式布局；PC 安装包可分填 PC 端/网页端日志，留空沿用上次；上传写入用户日志；网页端关于页左右分栏展示 PC/网页/手机/设备四端更新日期与日志。 |
| 启动自动登录 | 有保存账号密码时启动时静默登录；失败静默回退，主动退出会清除凭据。 |
| 项目列表折叠分类 | 已完成与超过两个月未更新的项目归入“折叠”；右键可手动归类/移出，状态持久化且手动移出覆盖自动归类。 |
| 技术页页签风格 | 技术页二级、三级页签改为工程统一 QSS，选中项为淡蓝底 + 底部蓝线。 |
| 派工中任务统计 | 「任务与派工」页左下角只统计派工中计划的任务；计划下拉改为“全部派工中计划”，历史/已完成计划任务不再混入数量。 |
| 连接日志与状态栏 | 用户日志/状态栏直接显示手机 IP 已同步、客户端 IP 与登录用户名、网页端 IP；每日同类连接日志保留一条并刷新为最新信息。 |
| 派工统计与规则日志 | 派单规则日志显示目标机台；无正式派工任务时不再把预览数量写成“任务数量”，预览统计只按当前筛选计算。 |
| 下线任务派单规则 | 每台机器线径范围规则唯一；型号筛选只列已派工型号；智能分配弹窗新增规则字段勾选，取消勾选的字段/机台不参与本次匹配，相关明细按线材和任务量均衡分配。 |
| 技术板块 | 新增项目管理、技术确认、技术通知；支持粘贴图片、产品库多选、项目进度/问题/计划/工作项、计划推迟与每日提醒。 |
| 用户日志增量 | 新增手机登录/同步、客户机、下线机、网页端连接日志，每类每天一条；批量识别数量改为单条汇总日志，单独数量操作保持逐条记录。 |
| 数量管理手动新增 | 可按指定日期新增或覆盖数量（含 0），并同步当前数量；网页最新数量为 0 时不再按陈旧提示，非 0 旧数量仍显示紫色。 |
| 新电脑首次启动 | 未配置角色或服务器工作路径不可用时先进入角色选择；数据库初始化失败可重新选择客户端和服务器地址。 |
| 关于页运行设置与设备端信息 | 运行设置三个勾选框统一为对勾样式；关于页补充设备端功能与 AutoIt 技术信息，网页客户端下载新增设备端入口。 |
| 下线任务完成/报产日志 | 改为真实型号 + 用户任务号，详情显示完成数量和状态变化。 |
| 连续写 0 免追问 | 连续两天写 0 的产品不再按“当天未录入”弹窗追问。 |
| 网页库存陈旧样式 | 陈旧数据置顶并改紫色，排序优先级更新。 |
| 任务改派与数量导入 | 任务改派日志显示机台从旧到新；批量数量导入记录日期并询问未识别产品是否写 0；网页库存显示陈旧天数。 |
| 免登录页离线处理 | 线束/工具免登录页离线时不再发同步 HTTP；工具页去掉重复加载。 |
| 启动闪屏修复 | 修复错误服务器 IP 时启动前 ping、构造期 HTTP 和样式时机导致的半初始化闪屏。 |
| 生产计划序号 | ID 显示连续序号，真实 ID 存 UserRole。 |
| 任务排序 | 已派工任务列表按截面数值升序排序。 |
| 材料归组回退 | 材料归组键恢复“截面+颜色”，保留少换线策略。 |
| 离线点击崩溃修复 | 启动加载延后，ping 3 秒快速失败。 |

---

## 10. 关键文件索引

| 模块 | 路径 |
|---|---|
| PC 构建 | `ND_DrawingManagement_PC/CMakeLists.txt` |
| 主窗口 | `ND_DrawingManagement_PC/ui/mainwindow.cpp/h` |
| 录入页 / 管理页 / 设置页 | `ND_DrawingManagement_PC/ui/entrydialog.*`、`managepage.*`、`settingsdialog.*` |
| 工具页 / 芯片查询 / 模具查询 | `ND_DrawingManagement_PC/ui/toolspage.*`、`chipquerypage.*`、`moldquerypage.*` |
| 下线任务页 | `ND_DrawingManagement_PC/ui/cuttaskpage.*` |
| 统一提示窗 / 勾选框 | `ND_DrawingManagement_PC/ui/ndmessagebox.*`、`util/ndcheckbox.h` |
| 数据库 | `ND_DrawingManagement_PC/db/databasemanager.cpp/h` |
| HTTP 服务 | `ND_DrawingManagement_PC/server/lanhttpserver.cpp/h` |
| 远程客户端 | `ND_DrawingManagement_PC/server/remoteapiclient.cpp/h` |
| 更新管理 | `ND_DrawingManagement_PC/server/updatemanager.cpp/h` |
| 设备端主程序 | `ND_DrawingManagement_Device/CutDevice.au3` |
| 设备端 API / 打印 / 配置 | `ND_DrawingManagement_Device/Api.au3`、`Print.au3`、`Config.au3` |
| 设备端构建 | `ND_DrawingManagement_Device/build_device.ps1` |
| 本文档 | `docs/PLATFORM.md` |
