#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QWidget>
#include "overlaymask.h"
#include <QList>
#include <QStringList>
#include <QTimer>
#include <QPointer>
#include <QDateTime>
#include "model/product.h"
#include "dataentrynotify.h"

class QLineEdit;
class QPushButton;
class QComboBox;
class QTableWidget;
class QCheckBox;
class NdCheckBox;
class QLabel;
class QButtonGroup;
class QTextBrowser;
class QListWidget;
class QSplitter;
class QMouseEvent;
class QEvent;
class QStackedWidget;
class QProcess;
class QSystemTrayIcon;
class OcrImageDrop;
class OcrResultPopup;
class QPdfDocument;
class QPdfView;
class LanHttpServer;
class EntryDialog;
class ManagePage;
class SettingsDialog;
class ToolsPage;
class TechPage;
class MoldTerminalPage;
class MoldQueryPage;
class CutTaskPage;
struct UpdateInfo;

// 主窗口：无边框深色风格，分类Tab + 搜索 + 列表 + 图纸预览
class MainWindow : public QWidget
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // 每日通知点「确 定」：唤起主窗口并进入「录入 → 数量录入」
    void openQuantityEntry();
    // 从托盘 / 单实例唤醒请求恢复主窗口
    void showMainWindow();

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override; // 首帧显示后再加载数据，避免半初始化态被绘制
    void changeEvent(QEvent *event) override; // 最大化/还原时重排左右比例
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void onPrimaryMenuClicked(int id);   // 一级菜单：图纸 / 线束 / 工具 / 设置（网页为外链不入组）
    void onSubMenuClicked(int page);     // 二级子页：直接切到 m_stack 指定页
    void onSearch();
    void onCategoryChanged(int index);
    void onRowSelected(int row, int column);
    void onTableDoubleClicked(int row, int column); // 双击行：复制整行数据
    void onTableContextMenu(const QPoint &pos);     // 右键表格：按列复制该行数据
    void onPreviewDoubleClicked();
    void onPreviewContextMenu(const QPoint &globalPos); // 右键图纸框：资源管理器打开路径
    void onSupplementClicked(); // 选中的记录带入录入页补充信息
    void onPrintDrawingClicked(); // 打印当前预览图纸
    void refreshSyncStatus();   // 定时刷新局域网同步状态栏
    void checkDailyQtyNotify(); // 每分钟检查是否到每日数量录入提醒时间
    void checkUpdateNotify();   // 每分钟检查是否到每日更新通知时刻
    void checkTechPlanNotify(); // 每分钟检查是否到技术计划提醒时刻

private:
    void buildTitleBar();
    void buildSubMenuBar();     // 二级菜单栏：图纸/线束 各自的业务子页
    void navigateToPage(int pageIndex, bool checkLogin = true, bool resetEntryForm = true); // 统一页跳转（含登录拦截与菜单选中态）
    void syncMenuButtons(int pageIndex); // 按当前页同步一级/二级按钮选中态
    void buildSystemTray();     // 关闭后隐藏到后台：托盘图标用于恢复界面 / 真正退出
    void buildCategoryTabs();
    void buildToolBar();
    void buildBody();
    void buildLoginOverlay();   // 登录验证：半透明遮罩 + 账号密码卡
    void restoreLoginCredentials(); // 每次打开登录卡时回填上次保存的账号密码
    void doLogin();             // 登录成功后更新状态并跳转
    void updateLoginLabel();    // 刷新标题栏登录状态
    void restartApplication();  // 切换本机角色后重新启动程序使配置生效
    void reloadTable();
    void startInitialLoad();            // 首帧后统一启动首轮探测/加载，冻结状态栏与通知
    void showProductDetail(int productId);
    void previewDrawing(const Drawing &d); // 把指定图纸加载到右侧预览区
    void updatePreviewPixmap();           // 按预览框当前尺寸重新缩放图片
    void refitPdfView();                  // 按预览框当前尺寸重新适配 PDF 页面
    void applySplitRatio();               // 左右强制比例：普通 3:2，最大化/全屏 1:1
    void clearClientCache();              // 客户端：清理本机图纸预览缓存
    void applyStyle();
    void showDailyQtyNotify();  // 右下角无遮罩通知（不用 OverlayMask 全屏黑幕）
    void showUpdateNotify(const UpdateInfo &info); // 右下角更新通知：确认后打开更新窗口

    // 图片拖入 → 异步 OCR → 多型号一次性搜索
    void onImageDropped(const QString &path);
    void onOcrFinished(bool ok, const QString &text);
    void clearOcrSearch(bool resetSearchText = true, bool refresh = true);
    void positionOcrPopup();
    QList<int> ocrMatchCounts() const; // 弹窗里每个识别型号的命中条数

    // 标题栏
    QPoint m_dragPos;
    bool m_dragging = false;
    QSystemTrayIcon *m_tray = nullptr;
    bool m_restarting = false; // 切换角色重启中：防止按钮连点启动多个进程
    bool m_initialLoadScheduled = false; // 首帧 showEvent 后只排一次初始加载
    bool m_initializing = false;         // 首轮探测期间冻结状态栏/通知，避免嵌套事件循环闪烁

    // 导航
    // 一级菜单 id：0图纸 1线束 2工具 3设置（网页为外链，id=-1 不进组）
    QButtonGroup *m_menuGroup = nullptr;
    QStackedWidget *m_subBarStack = nullptr;  // 二级菜单栏：0图纸子栏 1线束子栏
    QWidget *m_drawingSubBar = nullptr;
    QWidget *m_wireSubBar = nullptr;
    QButtonGroup *m_subGroup = nullptr;       // 二级子页按钮组：id = m_stack 页索引
    QButtonGroup *m_catGroup = nullptr;
    QString m_currentCat;

    // 工具栏
    QLineEdit *m_searchEdit = nullptr;
    QPushButton *m_btnSearch = nullptr;
    QComboBox *m_cmbDrawingType = nullptr;
    OcrImageDrop *m_imgDrop = nullptr;      // 工具栏「拖入图片」框
    NdCheckBox *m_chkExactModel = nullptr;   // 「型号一致」：勾选后只搜完全相同的型号
    OcrResultPopup *m_ocrPopup = nullptr;   // 右侧半透明 OCR 结果浮层
    QProcess *m_ocrProc = nullptr;          // 当前 OCR 进程（换图时中止）
    QWidget *m_ocrResultBar = nullptr;      // 表格上方的搜索结果提示条
    QLabel *m_ocrResultLabel = nullptr;
    QStringList m_ocrModels;               // 非空 = 多型号搜索模式（已按库纠错）
    QStringList m_ocrRawModels;            // 纠错前的原始 OCR 型号，弹窗里标注用
    QString m_ocrRawText;                  // OCR 原文，切换精确/包含时重刷弹窗用

    // 列表
    QTableWidget *m_table = nullptr;
    QList<Product> m_products;

    // 预览
    QLabel *m_dtypeLabel = nullptr;      // 图纸类型：下发图 / 会签图 / 待补充
    QPushButton *m_btnPrint = nullptr;      // 打印当前预览图纸
    QPushButton *m_btnSupplement = nullptr; // 补充信息（选中行后可用）
    int m_selectedProductId = -1;
    QStackedWidget *m_previewStack = nullptr;
    QLabel *m_previewLabel = nullptr;
    QPdfDocument *m_pdfDoc = nullptr;
    QPdfView *m_pdfView = nullptr;
    QLabel *m_previewInfo = nullptr;
    QString m_currentPreviewFile;
    QPixmap m_previewPix;  // 当前图纸原图，预览框尺寸变化时据此重新缩放
    QSize m_pdfFitSize;         // 上次 PDF 适配时的预览框尺寸，避免重复重排
    bool m_pdfRefitting = false; // refit 重入保护，防止 resize↔refit 死循环

    // 详情
    QTextBrowser *m_extFieldView = nullptr; // 分类特有字段（护套针数/硬件版本号等）
    QTextBrowser *m_remarkView = nullptr;
    QTextBrowser *m_changeLogView = nullptr;
    QLabel *m_moreTitle = nullptr;         // 「更多图纸」标题（框内，与另两栏一致）
    QListWidget *m_moreDrawings = nullptr; // 更多图纸：同一产品全部图纸缩略图
    QList<Drawing> m_drawings;             // 当前产品图纸（缩略图索引与之对应）
    QSplitter *m_split = nullptr;          // 列表 / 预览的分割器（左侧宽度按列宽自适应）

    LanHttpServer *m_httpServer = nullptr;
    OverlayMask *m_pwdOverlay = nullptr; // 登录/验证全屏遮罩
    QLabel *m_pwdTitle = nullptr;
    QLineEdit *m_userEdit = nullptr;
    QLineEdit *m_pwdEdit = nullptr;
    QLabel *m_pwdError = nullptr;
    // 验证通过后进入的页面：0图纸查询 1录入 2管理 3设置 4录入页的「数量录入」
    int m_pwdTargetPage = 0;

    // 登录状态
    QLabel *m_loginLabel = nullptr;
    QString m_currentUser;
    bool m_isAdmin = false;

    // 局域网服务器信息（标题栏显示，可点击复制）+ 下一行版本号（点击检查更新）
    QLabel *m_serverInfo = nullptr;
    QLabel *m_versionLabel = nullptr;
    quint16 m_serverPort = 0;
    QString m_accessUrl;
    void updateServerInfo(); // 刷新标题栏显示的局域网IP与端口

    // 局域网同步状态（底部状态栏显示连接设备与进度）
    QLabel *m_syncStatusLabel = nullptr;
    QLabel *m_webStatusLabel = nullptr;     // 状态栏中间：已连接网页端 IP（仅服务器显示）
    QLabel *m_clientStatusLabel = nullptr;  // 状态栏右侧：已连接客户端 IP（仅服务器显示）
    QTimer *m_syncTimer = nullptr;

    // 每日数量录入提醒：到设定时刻弹一次，启动晚于设定时刻不补弹
    QTimer *m_notifyTimer = nullptr;
    QDateTime m_lastNotifyCheck; // 上次检查时刻，用于判断是否刚跨过设定时刻
    QPointer<DataEntryNotify> m_notify;

    // 每日更新通知：到设定时刻查服务器版本，有新版本则右下角提示
    QTimer *m_updateTimer = nullptr;
    QDateTime m_lastUpdateCheck;
    QPointer<DataEntryNotify> m_updateNotify;

    // 页面切换：0图纸查询 1录入 2管理 3设置 4工具 5模具端子 6下线任务
    QStackedWidget *m_stack = nullptr;
    EntryDialog *m_entryPage = nullptr;
    ManagePage *m_managePage = nullptr;
    SettingsDialog *m_settingsPage = nullptr;
    ToolsPage *m_toolsPage = nullptr;
    TechPage *m_techPage = nullptr;              // 技术板块（页8）
    MoldTerminalPage *m_moldPage = nullptr;      // 模具端子录入（页5）
    MoldQueryPage *m_moldQueryPage = nullptr;    // 模具端子查询（页7）
    CutTaskPage *m_cutTaskPage = nullptr;
};

#endif // MAINWINDOW_H
