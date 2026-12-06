#include "mainwindow.h"
#include "db/databasemanager.h"
#include "entrydialog.h"
#include "managepage.h"
#include "settingsdialog.h"
#include "toolspage.h"
#include "techpage.h"
#include "moldterminalpage.h"
#include "moldquerypage.h"
#include "cuttaskpage.h"
#include "updatedialog.h"
#include "server/lanhttpserver.h"
#include "server/updatemanager.h"
#include "server/remoteapiclient.h"
#include "roledialog.h"
#include "ocrimagedrop.h"
#include "ocrresultpopup.h"
#include "ocrhelper.h"
#include "util/modelcodec.h"
#include "util/autostart.h"
#include "util/singleinstance.h"
#include "util/ndcheckbox.h"

#include <QCoreApplication>
#include <QTimer>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QComboBox>
#include <QNetworkInterface>
#include <QHostAddress>
#include <QClipboard>
#include <QGuiApplication>
#include <QTableWidget>
#include <QHeaderView>
#include <QButtonGroup>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextOption>
#include <QListWidget>
#include <QFrame>
#include <QScrollBar>
#include <QStyle>
#include <QFileDialog>
#include <QMessageBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QPdfDocument>
#include <QPdfView>
#include <QPrinter>
#include <QPrintDialog>
#include <QPainter>
#include <QMouseEvent>
#include <QShowEvent>
#include <QInputDialog>
#include <QSettings>
#include <QPixmap>
#include <QImageReader>
#include <QPainter>
#include <QIcon>
#include "ndmessagebox.h"
#include "roundedmenu.h"
#include <QDesktopServices>
#include <QUrl>
#include <QFileInfo>
#include <QScrollArea>
#include <QApplication>
#include <QScreen>
#include <QMenu>
#include <QWidgetAction>
#include <QAction>
#include <QProcess>
#include <QSystemTrayIcon>
#include <QToolTip>
#include <QCursor>
#include <QDir>
#include <QContextMenuEvent>
#include <QSet>
#include <QHash>
#include <QColor>
#include <QPointer>
#include <QImage>
#include <QDateTime>
#include <QDate>
#include <QCheckBox>
#include <QShortcut>
#include <QKeySequence>
#include <QMimeData>
#include <cstdlib>

namespace {
const char *kBgDark = "#22293C";
const char *kBgPanel = "#2B3046";
const char *kGreen = "#43CF7C";

// 自动更新通知只比较版本日期：同日重编译不打扰，服务器旧包也不能误报为新版本。
bool isNewerVersionDate(const QString &remote, const QString &local)
{
    if (remote.isEmpty() || local.isEmpty()) return false;
    auto normalize = [](const QString &v) {
        const QString s = v.trimmed();
        const QDate d = QDate::fromString(s.left(10), Qt::ISODate);
        return d.isValid() ? d.toString(Qt::ISODate) : s;
    };
    return normalize(remote) > normalize(local);
}
}

MainWindow::MainWindow(QWidget *parent) : QWidget(parent)
{
    setWindowFlags(Qt::FramelessWindowHint);
    applyStyle(); // 先套全局 QSS：即使子页构造期进入同步等待，也不会画出默认浅色界面
    setWindowTitle(QStringLiteral("南都工作平台"));
    resize(1400, 860);

    buildTitleBar();
    buildSubMenuBar();
    buildSystemTray();
    buildCategoryTabs();
    buildToolBar();
    buildBody();

    // 页面0：主界面（分类Tab + 工具栏 + 列表/预览）
    QWidget *page0 = new QWidget(this);
    QVBoxLayout *p0 = new QVBoxLayout(page0);
    p0->setContentsMargins(0, 0, 0, 0);
    p0->setSpacing(0);
    QWidget *catBar = findChild<QWidget *>(QStringLiteral("catBar"));
    QWidget *toolBar = findChild<QWidget *>(QStringLiteral("toolBar"));
    QWidget *body = findChild<QWidget *>(QStringLiteral("bodyWid"));
    // 与手机端主页一致：第一行标题栏，第二行搜索框+搜索键，第三行几大分类
    p0->addWidget(toolBar);
    p0->addWidget(catBar);
    p0->addWidget(body, 1);

    // 复制订单截图后按 Ctrl+V 直接粘进拖拽框。只绑在主界面页 page0：
    // 录入页 / 数量录入页有各自的 Ctrl+V，绑到 MainWindow 会形成 ambiguous shortcut。
    auto *pasteShortcut = new QShortcut(QKeySequence::Paste, page0);
    pasteShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(pasteShortcut, &QShortcut::activated, this, [this] {
        if (!m_imgDrop)
            return;
        const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
        if (auto *le = qobject_cast<QLineEdit *>(QApplication::focusWidget())) {
            if (!mime || !mime->hasImage()) {
                le->paste(); // 焦点在文本框且剪贴板是文字：保持普通粘贴
                return;
            }
        }
        m_imgDrop->pasteFromClipboard();
    });

    // OCR 结果浮层挂在页面 0：切到录入/管理等页面时随页面一起隐藏
    m_ocrPopup = new OcrResultPopup(page0);
    m_ocrPopup->hide();

    // 页面1录入 2管理 3设置 4工具 5模具端子 6下线任务
    m_entryPage = new EntryDialog(this);
    m_managePage = new ManagePage(this);
    m_settingsPage = new SettingsDialog(this);
    m_toolsPage = new ToolsPage(this);
    m_techPage = new TechPage(this);
    m_moldPage = new MoldTerminalPage(this);
    m_moldQueryPage = new MoldQueryPage(this);
    m_cutTaskPage = new CutTaskPage(this);

    m_stack = new QStackedWidget(this);
    m_stack->addWidget(page0);              // 0 图纸查询
    m_stack->addWidget(m_entryPage);        // 1 录入
    m_stack->addWidget(m_managePage);       // 2 管理
    m_stack->addWidget(m_settingsPage);     // 3 设置
    m_stack->addWidget(m_toolsPage);        // 4 工具
    m_stack->addWidget(m_moldPage);         // 5 模具端子录入
    m_stack->addWidget(m_cutTaskPage);      // 6 下线任务
    m_stack->addWidget(m_moldQueryPage);    // 7 模具端子查询
    m_stack->addWidget(m_techPage);         // 8 技术板块
    m_stack->setCurrentIndex(0);            // 防御性固定启动页：图纸查询

    // 管理页「修改」→ 跳转录入页编辑
    connect(m_managePage, &ManagePage::requestEditProduct, this, [this](int pid) {
        m_entryPage->loadProduct(pid);
        navigateToPage(1, false, false);
    });

    QVBoxLayout *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    QWidget *titleBar = findChild<QWidget *>(QStringLiteral("titleBar"));
    root->addWidget(titleBar);
    // 菜单栏下方的浅灰细线放在共用根布局里，切到任何页面都会保留
    QWidget *titleLine = new QWidget(this);
    titleLine->setObjectName(QStringLiteral("titleLine"));
    titleLine->setFixedHeight(1);
    root->addWidget(titleLine);
    root->addWidget(m_subBarStack); // 二级菜单栏（图纸/线束时显示，工具/设置时隐藏）
    root->addWidget(m_stack, 1);

    // 录入页保存成功 / 取消 → 回到主界面并刷新列表
    connect(m_entryPage, &EntryDialog::saved, this, [this] {
        reloadTable();
        navigateToPage(0, false);
    });
    connect(m_entryPage, &EntryDialog::cancelled, this, [this] {
        navigateToPage(0, false);
    });
    // 编辑页逐张删除图纸后立即生效，同步刷新列表，避免残留已删图纸
    connect(m_entryPage, &EntryDialog::drawingsChanged, this, [this] {
        reloadTable();
        m_managePage->refresh();
    });
    // 备份还原后数据库文件已被替换，重新查询列表
    connect(m_settingsPage, &SettingsDialog::databaseRestored, this, [this] {
        reloadTable();
    });
    // 客户端在「服务器连接/本机角色」页改了地址后：立即刷新标题栏，并重新探测服务器、
    // 重载图纸列表。改完新 IP 不必重启，也不用手动刷新即可看到是否连上新服务器。
    connect(m_settingsPage, &SettingsDialog::serverAddressChanged, this, [this] {
        updateServerInfo();
        if (DatabaseManager::isServer()) return; // 服务器主机改的是监听端口，不涉及远端探测
        // reloadTable() 内部已经 ping；这里不要再单独 ping，避免两次 3 秒嵌套事件循环叠加
        QTimer::singleShot(0, this, [this] {
            reloadTable();                          // 用新地址探测并重新拉取图纸
            refreshSyncStatus();                    // 以 reloadTable() 后的 reachable 为准
        });
    });
    // 「本机角色」页切换角色后重启：服务启停、数据库来源都要按新角色重新初始化
    connect(m_settingsPage, &SettingsDialog::roleChanged, this, [this] {
        restartApplication();
    });

    syncMenuButtons(0);  // 初始落在图纸查询页：一级选中图纸、显示二级栏
    m_currentCat.clear(); // 默认「所有类别」：不限分类（与手机端首页一致）
    // 首轮加载放到 showEvent 之后：ping 走同步 QEventLoop，过早触发会在首帧绘制前
    // 卡住 3 秒，用户会先看到空白/半初始化页面。样式放到构造函数末尾统一应用。

    buildLoginOverlay();

    // 只有「服务器主机」提供网页查询与手机 App 同步服务；客户端只记录服务器地址
    if (DatabaseManager::isServer()) {
        m_httpServer = new LanHttpServer(this);
        m_serverPort = static_cast<quint16>(DatabaseManager::serverPort());
        m_httpServer->start(m_serverPort);
        if (m_settingsPage)
            m_settingsPage->setServer(m_httpServer, m_serverPort); // 「手机同步」tab 实时信息
    } else {
        m_httpServer = nullptr;
        m_serverPort = static_cast<quint16>(DatabaseManager::serverPort());
    }
    updateServerInfo();

    // 状态栏：服务器显示手机同步进度，客户端显示数据来源
    m_syncStatusLabel = new QLabel(DatabaseManager::isServer()
        ? QStringLiteral("手机：暂无设备同步")
        : QStringLiteral("客户端：数据来自服务器主机"), this);
    m_syncStatusLabel->setObjectName(QStringLiteral("syncStatus"));
    m_syncStatusLabel->setStyleSheet(QStringLiteral(
        "background:#22293C;color:#8a90a6;padding:6px 14px;font-size:13px;"));

    // 状态栏中间：显示局域网内正在访问网页端的 IP（客户端模式下隐藏）
    m_webStatusLabel = new QLabel(QStringLiteral("网页端：暂无 IP 连接"), this);
    m_webStatusLabel->setObjectName(QStringLiteral("webStatus"));
    m_webStatusLabel->setStyleSheet(QStringLiteral(
        "background:#22293C;color:#8a90a6;padding:6px 14px;font-size:13px;"));
    m_webStatusLabel->setVisible(DatabaseManager::isServer());

    // 状态栏右侧：服务器显示已连接客户端 IP（客户端模式下隐藏）
    m_clientStatusLabel = new QLabel(QStringLiteral("客户端：暂无连接"), this);
    m_clientStatusLabel->setObjectName(QStringLiteral("clientStatus"));
    m_clientStatusLabel->setStyleSheet(QStringLiteral(
        "background:#22293C;color:#8a90a6;padding:6px 14px;font-size:13px;"));
    m_clientStatusLabel->setVisible(DatabaseManager::isServer());

    // 状态栏底层横向布局：左=手机同步/客户端连接，中=网页端 IP，右=已连接客户端 IP
    QWidget *statusBar = new QWidget(this);
    statusBar->setObjectName(QStringLiteral("statusBar"));
    QHBoxLayout *sbl = new QHBoxLayout(statusBar);
    sbl->setContentsMargins(0, 0, 0, 0);
    sbl->setSpacing(0);
    sbl->addWidget(m_syncStatusLabel);
    sbl->addStretch(1);
    sbl->addWidget(m_webStatusLabel);
    sbl->addStretch(1);
    sbl->addWidget(m_clientStatusLabel);
    root->addWidget(statusBar);

    m_syncTimer = new QTimer(this);
    connect(m_syncTimer, &QTimer::timeout, this, &MainWindow::refreshSyncStatus);

    // 每日数量录入提醒：每分钟检查是否「刚跨过」设定时刻。
    // 启动晚于设定时刻不再补弹，避免每次打开程序都弹通知。
    m_lastNotifyCheck = QDateTime::currentDateTime();
    m_notifyTimer = new QTimer(this);
    m_notifyTimer->setTimerType(Qt::PreciseTimer);
    connect(m_notifyTimer, &QTimer::timeout, this, &MainWindow::checkDailyQtyNotify);
    connect(m_notifyTimer, &QTimer::timeout, this, &MainWindow::checkTechPlanNotify);
    m_notifyTimer->start(60 * 1000);
    // 启动后 3 秒的补检放到 startInitialLoad() 里，避免和首轮 ping 的嵌套事件循环撞在一起

    // 每日更新通知：每分钟检查是否「刚跨过」设定时刻，到点查服务器版本
    m_lastUpdateCheck = QDateTime::currentDateTime();
    m_updateTimer = new QTimer(this);
    m_updateTimer->setTimerType(Qt::PreciseTimer);
    connect(m_updateTimer, &QTimer::timeout, this, &MainWindow::checkUpdateNotify);
    m_updateTimer->start(60 * 1000);
}

MainWindow::~MainWindow()
{
    // 析构时先停掉定时器，并断开所有子对象发往本窗口的信号。
    // 子控件（尤其 QComboBox）在进入基类 ~QObject 销毁时会发出 currentIndexChanged，
    // 而此刻本对象已不再是 MainWindow，连接若仍存在会触发 Qt 断言
    // “Called object is not the correct type (class destructor may have already run)”。
    if (m_syncTimer)
        m_syncTimer->stop();
    if (m_notifyTimer)
        m_notifyTimer->stop();
    if (m_updateTimer)
        m_updateTimer->stop();
    // 通知是独立顶层窗口，不是本窗口子对象，退出时需显式回收
    if (m_notify) {
        m_notify->disconnect();
        delete m_notify.data();
    }
    if (m_updateNotify) {
        m_updateNotify->disconnect();
        delete m_updateNotify.data();
    }
    const QList<QObject *> kids = findChildren<QObject *>();
    for (QObject *o : kids)
        disconnect(o, nullptr, this, nullptr);
}

// 自绘标题栏按钮图标：线框风格，与深色主题协调
static QIcon makeTitleIcon(const QString &type)
{
    const int s = 32;
    QPixmap pm(s, s);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(QStringLiteral("#cfd3e0")), 1.8, Qt::SolidLine, Qt::RoundCap));
    const QRectF r(10, 10, 12, 12);
    if (type == QLatin1String("min"))
        p.drawLine(QPointF(r.left(), r.center().y()), QPointF(r.right(), r.center().y()));
    else if (type == QLatin1String("max"))
        p.drawRect(r);
    else {
        p.drawLine(r.topLeft(), r.bottomRight());
        p.drawLine(r.topRight(), r.bottomLeft());
    }
    return QIcon(pm);
}

// 搜索框内的一键清除按钮：与「拖入图片」框、OCR 原文查找框共用同一套图标
static QIcon makeClearSearchIcon()
{
    return OcrHelper::makeClearIcon();
}

// ---------- 标题栏 ----------
void MainWindow::buildTitleBar()
{
    QWidget *bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("titleBar"));
    bar->setFixedHeight(60);
    QHBoxLayout *lay = new QHBoxLayout(bar);
    lay->setContentsMargins(10, 0, 10, 0);
    lay->setSpacing(15);

    QLabel *logo = new QLabel(bar);
    QPixmap pm(QStringLiteral(":/image/logo.png"));
    if (!pm.isNull())
        logo->setPixmap(pm.scaled(50, 50, Qt::KeepAspectRatioByExpanding));
    QLabel *title = new QLabel(QStringLiteral("南都工作平台"), bar);
    title->setObjectName(QStringLiteral("appTitle"));
    lay->addWidget(logo);
    lay->addWidget(title);

    // 一级菜单：图纸 / 线束 / 工具 / 网页 / 设置。
    // 一级 id：0图纸 1线束 2工具 3设置；「网页」为外链，id=-1 不进按钮组。
    // 图纸/线束各有二级子页（见 buildSubMenuBar），工具/设置无二级。
    QHBoxLayout *menuLay = new QHBoxLayout();
    menuLay->setSpacing(24);
    menuLay->setContentsMargins(50, 0, 0, 0);
    m_menuGroup = new QButtonGroup(this);
    m_menuGroup->setExclusive(true);
    auto addMenuButton = [this, bar, menuLay](const QString &text, int menuId) {
        QPushButton *b = new QPushButton(text, bar);
        b->setObjectName(QStringLiteral("menuBtn"));
        b->setFixedSize(80, 60);
        b->setCheckable(menuId >= 0);
        b->setFocusPolicy(Qt::NoFocus);
        b->setCursor(Qt::PointingHandCursor);
        if (menuId >= 0) {
            m_menuGroup->addButton(b, menuId);
            if (menuId == 0) b->setChecked(true);
        } else {
            b->setToolTip(QStringLiteral("在浏览器中打开网页端（图纸/库存/模具端子查询）"));
            connect(b, &QPushButton::clicked, this, [this]() {
                if (m_accessUrl.isEmpty()) {
                    NdMessageBox::information(this, QStringLiteral("网页端"),
                        QStringLiteral("尚未获取到网页服务地址，请确认服务器程序已运行、客户端已配置服务器地址。"));
                    return;
                }
                QDesktopServices::openUrl(QUrl(m_accessUrl + QStringLiteral("/")));
            });
        }
        menuLay->addWidget(b, 0, Qt::AlignHCenter);
    };
    addMenuButton(QStringLiteral("图纸"), 0);
    addMenuButton(QStringLiteral("线束"), 1);
    addMenuButton(QStringLiteral("技术"), 4);
    addMenuButton(QStringLiteral("工具"), 2);
    addMenuButton(QStringLiteral("网页"), -1);
    addMenuButton(QStringLiteral("设置"), 3);
    lay->addLayout(menuLay);
    lay->addStretch();

    connect(m_menuGroup, &QButtonGroup::idClicked, this, &MainWindow::onPrimaryMenuClicked);

    // 右侧信息列：登录状态 / 服务器地址 / 版本号三行统一放到「服务器」这一列，
    // 共用 #titleInfo 样式（登录标签的灰色 + 悬停绿色），行间距为 0
    lay->addStretch();
    QWidget *infoBox = new QWidget(bar);
    QVBoxLayout *infoLay = new QVBoxLayout(infoBox);
    infoLay->setContentsMargins(0, 0, 0, 0);
    infoLay->setSpacing(0);

    m_loginLabel = new QLabel(infoBox);
    m_loginLabel->setObjectName(QStringLiteral("titleInfo"));
    m_loginLabel->setCursor(Qt::PointingHandCursor);
    m_loginLabel->setToolTip(QStringLiteral("点击登录或退出"));
    m_loginLabel->installEventFilter(this);
    infoLay->addWidget(m_loginLabel);
    updateLoginLabel();

    m_serverInfo = new QLabel(infoBox);
    m_serverInfo->setObjectName(QStringLiteral("titleInfo"));
    m_serverInfo->setCursor(Qt::PointingHandCursor);
    m_serverInfo->setToolTip(QStringLiteral("点击打开网页查询"));
    m_serverInfo->installEventFilter(this);
    infoLay->addWidget(m_serverInfo);

    m_versionLabel = new QLabel(infoBox);
    m_versionLabel->setObjectName(QStringLiteral("titleInfo"));
    m_versionLabel->setCursor(Qt::PointingHandCursor);
    m_versionLabel->setToolTip(QStringLiteral("点击检查版本更新"));
    m_versionLabel->installEventFilter(this);
    infoLay->addWidget(m_versionLabel);
    lay->addWidget(infoBox);
    lay->addSpacing(12);

    auto mkBtn = [bar](const QString &iconType, const QString &name) {
        QPushButton *b = new QPushButton(bar);
        b->setObjectName(name);
        b->setIcon(makeTitleIcon(iconType));
        b->setIconSize(QSize(16, 16));
        b->setFixedSize(36, 26);
        b->setCursor(Qt::PointingHandCursor);
        return b;
    };
    QPushButton *btnMin = mkBtn(QStringLiteral("min"), QStringLiteral("btnMin"));
    QPushButton *btnMax = mkBtn(QStringLiteral("max"), QStringLiteral("btnMax"));
    QPushButton *btnClose = mkBtn(QStringLiteral("close"), QStringLiteral("btnClose"));
    lay->addWidget(btnMin);
    lay->addWidget(btnMax);
    lay->addWidget(btnClose);

    connect(btnMin, &QPushButton::clicked, this, &QWidget::showMinimized);
    connect(btnMax, &QPushButton::clicked, this, [this] {
        isMaximized() ? showNormal() : showMaximized();
    });
    connect(btnClose, &QPushButton::clicked, this, [this] {
        // 只隐藏界面：网页端、自动备份、数据录入提醒等后台任务继续运行
        if (!m_tray) { // 极少数系统无托盘：无法从后台恢复，退化为正常退出
            qApp->quit();
            return;
        }
        hide();
        m_tray->showMessage(QStringLiteral("南都工作平台"),
            QStringLiteral("已隐藏到后台运行，点击托盘图标可重新打开界面。"),
            QSystemTrayIcon::Information, 3000);
    });
}

// 二级菜单栏：图纸（查询/录入/管理）、线束（模具端子/下线任务）；工具/设置无二级。
// 两组各自一个容器，切换一级菜单时只显示对应组；按钮沿用工程原生 #catTab 样式。
void MainWindow::buildSubMenuBar()
{
    m_subBarStack = new QStackedWidget(this);
    m_subBarStack->setObjectName(QStringLiteral("subBarStack"));
    m_subBarStack->setFixedHeight(48);

    m_subGroup = new QButtonGroup(this);
    m_subGroup->setExclusive(true);

    auto makeBar = [this](const QString &name) {
        QWidget *bar = new QWidget(m_subBarStack);
        bar->setObjectName(name);
        QHBoxLayout *lay = new QHBoxLayout(bar);
        lay->setContentsMargins(24, 0, 10, 0);
        lay->setSpacing(6);
        return bar;
    };
    auto addSub = [this](QWidget *bar, const QString &text, int page) {
        QPushButton *b = new QPushButton(text, bar);
        b->setObjectName(QStringLiteral("catTab"));   // 与「所有类别/控制器」同款风格
        b->setCheckable(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setCursor(Qt::PointingHandCursor);
        b->setFixedWidth(170);   // 左对齐、固定宽，不再均分撑满整行
        m_subGroup->addButton(b, page);
        qobject_cast<QHBoxLayout *>(bar->layout())->addWidget(b);
    };

    m_drawingSubBar = makeBar(QStringLiteral("subDrawingBar"));
    addSub(m_drawingSubBar, QStringLiteral("图纸查询"), 0);
    addSub(m_drawingSubBar, QStringLiteral("图纸录入"), 1);
    addSub(m_drawingSubBar, QStringLiteral("图纸管理"), 2);
    qobject_cast<QHBoxLayout *>(m_drawingSubBar->layout())->addStretch(1);  // 右侧弹簧
    m_subBarStack->addWidget(m_drawingSubBar);

    m_wireSubBar = makeBar(QStringLiteral("subWireBar"));
    addSub(m_wireSubBar, QStringLiteral("模具端子查询"), 7);
    addSub(m_wireSubBar, QStringLiteral("模具端子管理"), 5);
    addSub(m_wireSubBar, QStringLiteral("下线任务"), 6);
    qobject_cast<QHBoxLayout *>(m_wireSubBar->layout())->addStretch(1);  // 右侧弹簧
    m_subBarStack->addWidget(m_wireSubBar);

    connect(m_subGroup, &QButtonGroup::idClicked, this, &MainWindow::onSubMenuClicked);
    m_subBarStack->hide();
}

// 一级菜单点击：图纸→图纸查询页，线束→模具端子页，工具→工具页，设置→设置页。
void MainWindow::onPrimaryMenuClicked(int id)
{
    switch (id) {
    case 0: navigateToPage(0); break; // 图纸：默认图纸查询
    case 1: navigateToPage(7); break; // 线束：默认模具端子查询（免登录）
    case 2: navigateToPage(4, false); break; // 工具：只读查询，免登录；onPageShown 由 navigateToPage 统一调用
    case 3: navigateToPage(3); break;        // 设置：免登录（原因见 navigateToPage 注释）
    case 4: navigateToPage(8, false); break; // 技术：未登录只读，登录后增删改
    default: break;
    }
}

void MainWindow::onSubMenuClicked(int page)
{
    navigateToPage(page);
}

// 统一页跳转：需要登录的页只有 1录入/2管理/5模具端子管理/6下线任务。
// 免登录：3设置（改本机配置，避免旧 IP 死锁）、4工具（只读查询）、7模具端子查询。
void MainWindow::navigateToPage(int pageIndex, bool checkLogin, bool resetEntryForm)
{
    const bool needLogin = (pageIndex == 1 || pageIndex == 2 ||
                            pageIndex == 5 || pageIndex == 6);
    if (checkLogin && needLogin && m_currentUser.isEmpty()) {
        m_pwdTargetPage = pageIndex;
        static const QHash<int, QString> titles = {
            {1, QStringLiteral("录入验证")}, {2, QStringLiteral("管理验证")},
            {3, QStringLiteral("设置验证")}, {5, QStringLiteral("线束部门验证")},
            {6, QStringLiteral("线束部门验证")}, {7, QStringLiteral("线束部门验证")}
        };
        m_pwdTitle->setText(titles.value(pageIndex, QStringLiteral("登录验证")));
        restoreLoginCredentials();
        m_pwdError->clear();
        m_pwdOverlay->showOverlay();
        m_userEdit->setFocus();
        // 保持当前选中态，不跳页
        syncMenuButtons(m_stack->currentIndex());
        return;
    }

    // 进入页面前的准备动作
    if (pageIndex == 1 && resetEntryForm) m_entryPage->resetForm(); // 编辑入口已 loadProduct，跳页时不能再清空
    if (pageIndex == 2) m_managePage->refresh();
    if (pageIndex == 4) m_toolsPage->onPageShown();
    if (pageIndex == 5) m_moldPage->onPageShown();
    if (pageIndex == 6) m_cutTaskPage->onPageShown();
    if (pageIndex == 7) m_moldQueryPage->onPageShown();
    if (pageIndex == 8) m_techPage->onPageShown();

    m_stack->setCurrentIndex(pageIndex);
    syncMenuButtons(pageIndex);
}

// 按当前页同步一级/二级按钮选中态，并决定二级栏显隐。
void MainWindow::syncMenuButtons(int pageIndex)
{
    // 页 → 一级 id：0/1/2图纸 5/6线束 4工具 3设置
    int primary = 0;
    bool showSub = true;
    if (pageIndex == 3)      { primary = 3; showSub = false; }
    else if (pageIndex == 4) { primary = 2; showSub = false; }
    else if (pageIndex == 5 || pageIndex == 6 || pageIndex == 7) primary = 1;
    else if (pageIndex == 8) { primary = 4; showSub = false; }

    if (QAbstractButton *b = m_menuGroup->button(primary))
        b->setChecked(true);
    m_subBarStack->setVisible(showSub);
    if (showSub) {
        // 图纸(0/1/2) → 图纸子栏(0)；线束(5/6) → 线束子栏(1)
        m_subBarStack->setCurrentIndex(primary == 1 ? 1 : 0);
        if (QAbstractButton *sb = m_subGroup->button(pageIndex))
            sb->setChecked(true);
    }
}

void MainWindow::buildSystemTray()
{
    if (!QSystemTrayIcon::isSystemTrayAvailable())
        return;

    QMenu *menu = new QMenu(this);
    QAction *showAct = menu->addAction(QStringLiteral("显示主界面"));
    connect(showAct, &QAction::triggered, this, &MainWindow::showMainWindow);
    menu->addSeparator();
    QAction *quitAct = menu->addAction(QStringLiteral("退出程序"));
    connect(quitAct, &QAction::triggered, qApp, &QCoreApplication::quit);

    m_tray = new QSystemTrayIcon(this);
    m_tray->setIcon(QIcon(QStringLiteral(":/image/logo.png")));
    m_tray->setToolTip(QStringLiteral("南都工作平台（后台运行中）"));
    m_tray->setContextMenu(menu);
    connect(m_tray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger
                    || reason == QSystemTrayIcon::DoubleClick)
                    showMainWindow();
            });
    m_tray->show();
}

void MainWindow::showMainWindow()
{
    if (isMinimized())
        showNormal();
    show();
    raise();
    activateWindow();
}

// 取局域网 IPv4 地址（排除回环与链路本地 169.254.*）
static QString lanIpAddress()
{
    const QList<QHostAddress> list = QNetworkInterface::allAddresses();
    for (const QHostAddress &a : list) {
        if (a.protocol() == QAbstractSocket::IPv4Protocol
            && a != QHostAddress::LocalHost
            && !a.isInSubnet(QHostAddress(QStringLiteral("169.254.0.0")), 16))
            return a.toString();
    }
    return QStringLiteral("192.168.1.233");
}

void MainWindow::updateServerInfo()
{
    if (!m_serverInfo) return;
    const bool server = DatabaseManager::isServer();
    // 服务器显示本机 IP；客户端显示要连接的服务器地址，两者点击都打开同一个网页
    const QString ip = server ? lanIpAddress() : DatabaseManager::serverHost();
    const int port = server ? m_serverPort : DatabaseManager::serverPort();
    m_accessUrl = QStringLiteral("http://%1:%2").arg(ip).arg(port);
    const QString label = server ? QStringLiteral("服务器") : QStringLiteral("客户端");
    // 已登录时不再显示局域网 IP（用户名已在左上角，右下角只保留角色 + 端口）
    if (!m_currentUser.isEmpty()) {
        m_serverInfo->setText(QStringLiteral("%1　端口%2").arg(label).arg(QString::number(port)));
    } else {
        m_serverInfo->setText(QStringLiteral("%1　%2:%3").arg(label, ip, QString::number(port)));
    }
    m_serverInfo->setToolTip(QStringLiteral("点击打开网页：%1").arg(m_accessUrl));
    if (m_versionLabel)
        m_versionLabel->setText(QStringLiteral("版本号　%1")
                                    .arg(UpdateManager::instance().localVersion()));
}

void MainWindow::refreshSyncStatus()
{
    if (!m_syncStatusLabel) return;
    // 首轮 ping 走同步 QEventLoop；期间不要切换状态栏文案/内联样式，避免半初始化闪烁
    if (m_initializing) return;
    // 客户端不跑同步服务：状态栏显示与服务器主机的连通情况
    if (!DatabaseManager::isServer()) {
        const bool ok = RemoteApiClient::instance().reachable();
        if (ok) {
            // 已登录（下线机有明确机台名/操作员）→ 不再显示服务器 IP，只显示本机身份
            if (!m_currentUser.isEmpty()) {
                m_syncStatusLabel->setText(QStringLiteral("客户端：下线机 %1 已连接").arg(m_currentUser));
            } else {
                m_syncStatusLabel->setText(QStringLiteral("客户端：已连接服务器主机 %1:%2")
                    .arg(DatabaseManager::serverHost()).arg(DatabaseManager::serverPort()));
            }
        } else {
            m_syncStatusLabel->setText(QStringLiteral("客户端：未连接服务器，请确认服务器主机程序已启动、地址与端口正确"));
        }
        m_syncStatusLabel->setStyleSheet(ok
            ? "background:#1E3B2C;color:#43CF7C;padding:6px 14px;font-size:13px;"
            : "background:#3A2630;color:#E8A0A8;padding:6px 14px;font-size:13px;");
        return;
    }
    if (!m_httpServer) return;

    // 中间状态条：已连接网页端 IP（近 2 分钟内有网页请求即视为在线）
    const QStringList webIps = m_httpServer->webClients();
    if (webIps.isEmpty()) {
        m_webStatusLabel->setText(QStringLiteral("网页端：暂无 IP 连接"));
        m_webStatusLabel->setStyleSheet(
            "background:#22293C;color:#8a90a6;padding:6px 14px;font-size:13px;");
    } else {
        m_webStatusLabel->setText(QStringLiteral("网页端 IP（%1）已连接：%2")
                                      .arg(webIps.size()).arg(webIps.join(QStringLiteral("，"))));
        m_webStatusLabel->setStyleSheet(
            "background:#1E3B2C;color:#43CF7C;padding:6px 14px;font-size:13px;");
    }

    // 右侧状态条：已连接客户端（近 2 分钟有活动即视为在线）
    const QList<LanHttpServer::ClientConn> cls = m_httpServer->clients();
    if (cls.isEmpty()) {
        m_clientStatusLabel->setText(QStringLiteral("客户端：暂无连接"));
        m_clientStatusLabel->setStyleSheet(
            "background:#22293C;color:#8a90a6;padding:6px 14px;font-size:13px;");
    } else {
        QStringList parts;
        for (const LanHttpServer::ClientConn &c : cls) {
            // 有设备名/用户名的只显示名称，不写 IP；确实只有 IP 时才显示 IP
            if (c.account.startsWith(QStringLiteral("设备:"))) {
                const QString name = c.account.mid(3).trimmed();
                parts.append(name.isEmpty()
                    ? QStringLiteral("下线机设备 %1 已连接").arg(c.ip)
                    : QStringLiteral("下线机 %1 已连接").arg(name));
            } else if (c.account.isEmpty()) {
                parts.append(QStringLiteral("客户端 %1 已连接（未登录）").arg(c.ip));
            } else {
                parts.append(QStringLiteral("客户端 %1 已连接").arg(c.account));
            }
        }
        m_clientStatusLabel->setText(
            QStringLiteral("客户端连接（%1）：%2").arg(cls.size()).arg(parts.join(QStringLiteral("，"))));
        m_clientStatusLabel->setStyleSheet(
            "background:#1E3B2C;color:#43CF7C;padding:6px 14px;font-size:13px;");
    }

    const LanHttpServer::SyncActivity a = m_httpServer->activity();
    const qint64 secs = a.lastSeen.isValid()
        ? a.lastSeen.secsTo(QDateTime::currentDateTime()) : -1;
    // 单张大图传输可能超过 30s，放宽到 120s，避免传输途中被误判为「无设备」
    if (!a.active || secs < 0 || secs > 120) {
        m_syncStatusLabel->setText(QStringLiteral("手机：暂无设备同步"));
        m_syncStatusLabel->setStyleSheet(
            "background:#22293C;color:#8a90a6;padding:6px 14px;font-size:13px;");
        return;
    }
    QString ip = a.clientIp;
    if (ip.startsWith(QStringLiteral("::ffff:")))
        ip = ip.mid(7);
    m_syncStatusLabel->setText(
        QStringLiteral("手机 %1 已同步｜%2（%3 秒前）").arg(ip, a.action).arg(secs));
    m_syncStatusLabel->setStyleSheet(
        "background:#1E3B2C;color:#43CF7C;padding:6px 14px;font-size:13px;");
}

// ---------- 分类 Tab ----------
void MainWindow::buildCategoryTabs()
{
    QWidget *bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("catBar"));
    bar->setFixedHeight(40);
    QHBoxLayout *lay = new QHBoxLayout(bar);
    lay->setContentsMargins(10, 0, 10, 0);
    lay->setSpacing(2);

    m_catGroup = new QButtonGroup(this);
    m_catGroup->setExclusive(true);
    // 首位「所有类别」：不限分类（id=0）；其后为几大分类（id=1..N）
    const QStringList cats = QStringList{QStringLiteral("所有类别")}
                             + DatabaseManager::categories();
    for (int i = 0; i < cats.size(); ++i) {
        QPushButton *b = new QPushButton(cats.at(i), bar);
        b->setObjectName(QStringLiteral("catTab3"));
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        // 点击后不获取键盘焦点，避免文字周围出现白色焦点虚框（与主菜单按钮一致）
        b->setFocusPolicy(Qt::NoFocus);
        if (i == 0) b->setChecked(true);
        m_catGroup->addButton(b, i);
        lay->addWidget(b);
    }
    lay->addStretch();
    connect(m_catGroup, &QButtonGroup::idClicked, this, &MainWindow::onCategoryChanged);
}

// ---------- 工具栏 ----------
void MainWindow::buildToolBar()
{
    QWidget *bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("toolBar"));
    bar->setFixedHeight(48);
    QHBoxLayout *lay = new QHBoxLayout(bar);
    lay->setContentsMargins(10, 6, 10, 6);
    lay->setSpacing(8);

    m_searchEdit = new QLineEdit(bar);
    m_searchEdit->setPlaceholderText(QStringLiteral("型号 / 物料编码 / 名称…"));
    m_searchEdit->setFixedWidth(320);
    m_btnSearch = new QPushButton(QStringLiteral("搜 索"), bar);
    m_btnSearch->setObjectName(QStringLiteral("btnSearch"));

    m_cmbDrawingType = new QComboBox(bar);
    m_cmbDrawingType->addItem(QStringLiteral("图纸：全部"), -1);
    m_cmbDrawingType->addItem(QStringLiteral("下发图"), TypeIssued);
    m_cmbDrawingType->addItem(QStringLiteral("会签图"), TypeCountersign);

    lay->addWidget(m_searchEdit);
    lay->addWidget(m_btnSearch);
    lay->addWidget(m_cmbDrawingType);

    // 图纸筛选后面：拖入订单截图 → 自动 OCR → 多型号一次性搜索
    m_imgDrop = new OcrImageDrop(bar);
    lay->addWidget(m_imgDrop);
    connect(m_imgDrop, &OcrImageDrop::imageDropped,
            this, &MainWindow::onImageDropped);
    connect(m_imgDrop, &OcrImageDrop::cleared, this, [this] { clearOcrSearch(); });

    // 默认搜索所有包含的型号；勾选后只显示与识别型号一模一样的记录
    m_chkExactModel = new NdCheckBox(QStringLiteral("型号一致"), bar);
    m_chkExactModel->setObjectName(QStringLiteral("chkExactModel"));
    m_chkExactModel->setToolTip(QStringLiteral(
        "不勾选：搜索所有包含识别型号的记录；勾选：只搜索型号完全一致的记录"));
    m_chkExactModel->setChecked(false);
    m_chkExactModel->setStyleSheet(QStringLiteral(
        "QCheckBox{color:rgba(255,255,255,0.72);font-size:11px;spacing:5px;}"
        "QCheckBox::indicator{width:14px;height:14px;border:1px solid #4A5468;"
        "border-radius:3px;background:rgba(0,0,0,0.20);}"
        "QCheckBox::indicator:hover{border-color:#43CF7C;}"
        "QCheckBox::indicator:checked{background:#43CF7C;border-color:#43CF7C;}"));
    lay->addWidget(m_chkExactModel);
    connect(m_chkExactModel, &QCheckBox::toggled, this, [this](bool) {
        if (m_ocrModels.isEmpty())
            return;
        reloadTable();
        // 匹配条数随口径变化，弹窗里的「匹配 N 条」也要跟着刷新
        if (m_ocrPopup && m_ocrPopup->isVisible())
            m_ocrPopup->setResult(m_ocrRawText, m_ocrModels, ocrMatchCounts(),
                QFileInfo(m_imgDrop ? m_imgDrop->imagePath() : QString()).fileName(),
                m_ocrRawModels);
    });

    lay->addStretch();

    // 搜索框右侧红色叉号：点一下清空并恢复全部列表；无输入时不显示
    auto *clearAct = new QAction(makeClearSearchIcon(),
                                 QStringLiteral("清除搜索内容"), m_searchEdit);
    clearAct->setToolTip(QStringLiteral("清除搜索内容"));
    clearAct->setVisible(false);
    m_searchEdit->addAction(clearAct, QLineEdit::TrailingPosition);
    // 显式开启内部按钮的鼠标跟踪，保证 QSS :hover 与图标 Active 状态都能生效
    for (QObject *o : clearAct->associatedObjects()) {
        if (QWidget *w = qobject_cast<QWidget *>(o)) {
            w->setAttribute(Qt::WA_Hover, true);
            w->setCursor(Qt::PointingHandCursor);
        }
    }
    connect(clearAct, &QAction::triggered, this, [this] {
        clearOcrSearch(); // 清空内容，同时退出图片 OCR 的多型号搜索模式
        m_searchEdit->setFocus();
    });
    connect(m_searchEdit, &QLineEdit::textChanged, this,
            [clearAct](const QString &s) { clearAct->setVisible(!s.isEmpty()); });
    // 用户手动改关键字就退出 OCR 模式（程序 setText 不会触发 textEdited）。
    // 不立即刷新表格，避免逐字触发数据库/网络查询，等回车或点搜索再查。
    connect(m_searchEdit, &QLineEdit::textEdited, this, [this](const QString &) {
        if (!m_ocrModels.isEmpty())
            clearOcrSearch(false, false);
    });

    connect(m_btnSearch, &QPushButton::clicked, this, &MainWindow::onSearch);
    connect(m_searchEdit, &QLineEdit::returnPressed, this, &MainWindow::onSearch);
    connect(m_cmbDrawingType, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onSearch);
}

// ---------- 主体 ----------
void MainWindow::buildBody()
{
    QWidget *body = new QWidget(this);
    body->setObjectName(QStringLiteral("bodyWid"));
    QVBoxLayout *lay = new QVBoxLayout(body);
    lay->setContentsMargins(10, 8, 10, 10);
    lay->setSpacing(8);

    QSplitter *split = new QSplitter(Qt::Horizontal, body);

    // 左列：产品列表 + 底部备注/更改记录。
    // 放进同一列后，备注与更改记录的总宽度始终等于左侧表格宽度，拖动分割条也不会错位。
    QWidget *leftCol = new QWidget(split);
    QVBoxLayout *lcolLay = new QVBoxLayout(leftCol);
    lcolLay->setContentsMargins(0, 0, 0, 0);
    lcolLay->setSpacing(8);

    // 左：产品列表
    m_table = new QTableWidget(leftCol);
    m_table->setObjectName(QStringLiteral("productTable"));
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setDefaultSectionSize(26); // 字号调小后行高同步收紧
    connect(m_table, &QTableWidget::cellClicked, this, &MainWindow::onRowSelected);
    // 双击行复制整行；右键弹出菜单按列复制
    connect(m_table, &QTableWidget::cellDoubleClicked, this, &MainWindow::onTableDoubleClicked);
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_table, &QTableWidget::customContextMenuRequested, this, &MainWindow::onTableContextMenu);

    // 图片 OCR 多型号搜索的结果提示条：平时隐藏
    m_ocrResultBar = new QWidget(leftCol);
    m_ocrResultBar->setObjectName(QStringLiteral("ocrResultBar"));
    m_ocrResultBar->setFixedHeight(26);
    auto *rbLay = new QHBoxLayout(m_ocrResultBar);
    rbLay->setContentsMargins(10, 0, 6, 0);
    rbLay->setSpacing(8);
    m_ocrResultLabel = new QLabel(m_ocrResultBar);
    rbLay->addWidget(m_ocrResultLabel);
    rbLay->addStretch();
    auto *ocrClear = new QPushButton(QStringLiteral("清除搜索 ×"), m_ocrResultBar);
    ocrClear->setObjectName(QStringLiteral("ocrClearBtn"));
    ocrClear->setFlat(true);
    ocrClear->setCursor(Qt::PointingHandCursor);
    connect(ocrClear, &QPushButton::clicked, this, [this] { clearOcrSearch(); });
    rbLay->addWidget(ocrClear);
    m_ocrResultBar->setStyleSheet(QStringLiteral(
        "#ocrResultBar{background:rgba(67,207,124,0.10);"
        "border:1px solid rgba(67,207,124,0.28);border-radius:4px;}"
        "#ocrResultBar QLabel{background:transparent;color:#8CE0B7;font-size:11px;}"
        "#ocrClearBtn{background:transparent;border:none;color:#8CE0B7;font-size:11px;}"
        "#ocrClearBtn:hover{color:#43CF7C;}"));
    m_ocrResultBar->hide();
    lcolLay->addWidget(m_ocrResultBar);
    lcolLay->addWidget(m_table, 1);

    // 右：图纸预览
    QWidget *right = new QWidget(split);
    QVBoxLayout *rlay = new QVBoxLayout(right);
    rlay->setContentsMargins(8, 0, 0, 0);
    rlay->setSpacing(6);
    // 图纸类型：预览区只保留这一处展示（下发图 / 会签图 / 待补充）+ 打印 / 补充信息入口
    QHBoxLayout *chipLay = new QHBoxLayout();
    m_dtypeLabel = new QLabel(QStringLiteral("图纸类型：待补充"), right);
    m_dtypeLabel->setObjectName(QStringLiteral("dtypeLabel"));
    chipLay->addWidget(m_dtypeLabel);
    chipLay->addStretch();
    m_btnPrint = new QPushButton(QStringLiteral("🖨️ 打印"), right);
    m_btnPrint->setObjectName(QStringLiteral("btnEntry"));
    m_btnPrint->setCursor(Qt::PointingHandCursor);
    m_btnPrint->setEnabled(false);
    m_btnPrint->setToolTip(QStringLiteral("打印当前预览图纸（支持图片 / PDF）"));
    chipLay->addWidget(m_btnPrint);
    m_btnSupplement = new QPushButton(QStringLiteral("补充信息"), right);
    m_btnSupplement->setObjectName(QStringLiteral("btnEntry"));
    m_btnSupplement->setCursor(Qt::PointingHandCursor);
    m_btnSupplement->setEnabled(false);
    m_btnSupplement->setToolTip(QStringLiteral("把该条记录已有信息带入录入页补充或修改"));
    chipLay->addWidget(m_btnSupplement);
    rlay->addLayout(chipLay);

    m_previewStack = new QStackedWidget(right);
    // 页0：图片预览（也用作占位提示）
    m_previewLabel = new QLabel(m_previewStack);
    m_previewLabel->setObjectName(QStringLiteral("preview"));
    m_previewLabel->setAlignment(Qt::AlignCenter);
    m_previewLabel->setMinimumHeight(280);
    m_previewLabel->setText(QStringLiteral("暂无图纸"));
    m_previewStack->addWidget(m_previewLabel);
    // 页1：PDF 内置预览
    m_pdfDoc = new QPdfDocument(this);
    m_pdfView = new QPdfView(m_previewStack);
    m_pdfView->setObjectName(QStringLiteral("preview"));
    m_pdfView->setDocument(m_pdfDoc);
    m_pdfView->setPageMode(QPdfView::PageMode::SinglePage);
    m_pdfView->setZoomMode(QPdfView::ZoomMode::FitInView);
    m_previewStack->addWidget(m_pdfView);
    rlay->addWidget(m_previewStack, 1);
    m_previewInfo = new QLabel(QStringLiteral("双击预览区可用系统默认程序打开"), right);
    m_previewInfo->setObjectName(QStringLiteral("previewInfo"));
    m_previewInfo->setAlignment(Qt::AlignCenter);
    rlay->addWidget(m_previewInfo);

    m_previewStack->installEventFilter(this); // 双击外部打开，见 eventFilter
    m_previewLabel->installEventFilter(this); // 尺寸变化后重缩放图片
    m_pdfView->installEventFilter(this);
    m_pdfView->viewport()->installEventFilter(this);
    split->addWidget(leftCol);
    split->addWidget(right);
    split->setChildrenCollapsible(false);
    m_split = split;
    // 左右强制比例：普通窗口 3:2，最大化/全屏 1:1（见 applySplitRatio）
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    lay->addWidget(split, 1);

    // 底部左：特有字段 / 备注 / 更改记录（三栏宽度合计等于左侧表格宽度）
    QHBoxLayout *detailLay = new QHBoxLayout();
    detailLay->setSpacing(8);

    m_extFieldView = new QTextBrowser(leftCol);
    m_extFieldView->setObjectName(QStringLiteral("detailBlk"));
    // 版本号这类长串中间没有空格，按单词换行不会断，改成允许在任意位置折行
    QTextOption extOpt = m_extFieldView->document()->defaultTextOption();
    extOpt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    m_extFieldView->document()->setDefaultTextOption(extOpt);
    m_remarkView = new QTextBrowser(leftCol);
    m_remarkView->setObjectName(QStringLiteral("detailBlk"));
    m_changeLogView = new QTextBrowser(leftCol);
    m_changeLogView->setObjectName(QStringLiteral("detailBlk"));
    // 三栏等高，标题都在框内（由 HTML 首行绘制，与「更多图纸」同款）
    // 高度 140：特有字段的值（版本号一类长串）折行后也能完整显示
    m_extFieldView->setFixedHeight(140);
    m_remarkView->setFixedHeight(140);
    m_changeLogView->setFixedHeight(140);
    // 宽度由左列决定，不让文档默认宽度撑大左列（否则表格右侧又会留白）
    m_extFieldView->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_remarkView->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_changeLogView->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    // 特有字段列略窄（通常 1~4 个短值），备注/更改记录各占一份
    detailLay->addWidget(m_extFieldView, 1);
    detailLay->addWidget(m_remarkView, 1);
    detailLay->addWidget(m_changeLogView, 1);
    lcolLay->addLayout(detailLay);

    // 底部右：更多图纸（放在预览栏内，宽度与上方预览框一致）
    // 同一产品的全部图纸缩略图，点选切换上方预览
    QFrame *moreBox = new QFrame(right);
    moreBox->setObjectName(QStringLiteral("detailBlk")); // 与左侧两栏同一外框样式
    moreBox->setFixedHeight(140); // 与左列三栏等高
    QVBoxLayout *moreLay = new QVBoxLayout(moreBox);
    moreLay->setContentsMargins(0, 0, 0, 0); // 内边距交给 #detailBlk 的 padding
    moreLay->setSpacing(2);
    m_moreTitle = new QLabel(QStringLiteral("更多图纸"), moreBox);
    m_moreTitle->setObjectName(QStringLiteral("detailTitle"));
    m_moreTitle->hide(); // 无选中行时与另两栏一样保持空白
    moreLay->addWidget(m_moreTitle);
    m_moreDrawings = new QListWidget(moreBox);
    m_moreDrawings->setObjectName(QStringLiteral("moreList")); // 透明、无边框，融入外框
    m_moreDrawings->setViewMode(QListView::IconMode);
    m_moreDrawings->setFlow(QListView::LeftToRight);
    m_moreDrawings->setWrapping(false);
    m_moreDrawings->setMovement(QListView::Static);
    m_moreDrawings->setResizeMode(QListView::Adjust);
    m_moreDrawings->setIconSize(QSize(68, 46));
    m_moreDrawings->setGridSize(QSize(78, 72));
    m_moreDrawings->setSpacing(2);
    m_moreDrawings->setUniformItemSizes(true);
    m_moreDrawings->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_moreDrawings->setTextElideMode(Qt::ElideMiddle);
    m_moreDrawings->setFrameShape(QFrame::NoFrame);
    moreLay->addWidget(m_moreDrawings, 1);
    rlay->addWidget(moreBox);

    // 点缩略图 → 上方预览切换为该图纸
    connect(m_moreDrawings, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) {
        const int idx = it ? it->data(Qt::UserRole).toInt() : -1;
        if (idx >= 0 && idx < m_drawings.size())
            previewDrawing(m_drawings.at(idx));
    });

    connect(m_btnSupplement, &QPushButton::clicked, this, &MainWindow::onSupplementClicked);
    connect(m_btnPrint, &QPushButton::clicked, this, &MainWindow::onPrintDrawingClicked);
}

// 预览区双击 → 系统默认程序打开图纸
bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    // 预览框尺寸变化（首次进入分类、窗口缩放、拖动分割条）时按新尺寸重缩放图片
    if (watched == m_previewLabel && event->type() == QEvent::Resize)
        updatePreviewPixmap();
    // 不再监听 PDF viewport 的 resize 去 refit：
    // 复杂矢量 PDF 在 FitInView 下改缩放会反复改变 viewport 尺寸（滚动条出现/消失），
    // 触发 resize→refit→resize 无限循环，主线程假死。改为只在加载文档时 refit 一次。
    if (watched == m_pwdOverlay && event->type() == QEvent::MouseButtonRelease) {
        m_pwdOverlay->hide();
        return true;
    }
    if (watched == m_loginLabel && event->type() == QEvent::MouseButtonRelease) {
        if (m_currentUser.isEmpty()) {
            // 未登录：打开登录卡，登录后回主界面（不再跳设置页，避免一登录就落到「服务器/客户端」切换）
            m_pwdTargetPage = 0;
            m_pwdTitle->setText(QStringLiteral("用户登录"));
            restoreLoginCredentials();
            m_pwdError->clear();
            m_pwdOverlay->showOverlay();
            m_userEdit->setFocus();
        } else {
            // 已登录：确认退出
            if (NdMessageBox::question(this, QStringLiteral("退出登录"),
                                       QStringLiteral("确定退出当前账号 %1？").arg(m_currentUser))) {
                m_currentUser.clear();
                m_isAdmin = false;
                // 主动退出后清掉记住的账号密码，避免下次启动又被自动登录回去
                {
                    QSettings s;
                    s.remove(QStringLiteral("login/user"));
                    s.remove(QStringLiteral("login/password"));
                    s.sync();
                }
                DatabaseManager::instance().setCurrentOperator(QString());
                m_entryPage->setCurrentUser(QString());
                updateLoginLabel();
                navigateToPage(0, false);
            }
        }
        return true;
    }
    if ((watched == m_previewStack || watched == m_previewLabel || watched == m_pdfView
        || watched == m_pdfView->viewport())
        && event->type() == QEvent::MouseButtonDblClick) {
        onPreviewDoubleClicked();
        return true;
    }
    // 图纸预览框右键：用资源管理器打开所在路径
    if ((watched == m_previewStack || watched == m_previewLabel || watched == m_pdfView
        || watched == m_pdfView->viewport())
        && event->type() == QEvent::ContextMenu) {
        auto *ce = static_cast<QContextMenuEvent *>(event);
        onPreviewContextMenu(ce->globalPos());
        return true;
    }
    if (watched == m_serverInfo && event->type() == QEvent::MouseButtonPress) {
        if (!m_accessUrl.isEmpty())
            QDesktopServices::openUrl(QUrl(m_accessUrl)); // 直接打开网页查询
        return true;
    }
    if (watched == m_versionLabel && event->type() == QEvent::MouseButtonPress) {
        UpdateDialog::checkForUpdate(this);
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void MainWindow::onCategoryChanged(int index)
{
    // id=0 →「所有类别」：不限分类；id=1..N → 对应各大分类
    m_currentCat = (index <= 0) ? QString()
                                : DatabaseManager::categories().value(index - 1);
    onSearch();
}

void MainWindow::onSearch() { reloadTable(); }

// 拖入图片后异步跑离线 OCR，避免识别期间卡住界面
void MainWindow::onImageDropped(const QString &path)
{
    const QString exe = OcrHelper::enginePath();
    if (exe.isEmpty()) {
        NdMessageBox::warning(this, QStringLiteral("识别失败"),
                              QStringLiteral("未找到离线识别引擎：ocr/PaddleOCR-json/PaddleOCR-json.exe"));
        return;
    }
    if (m_ocrProc) { // 换图时静默中止上一次识别
        m_ocrProc->disconnect(this);
        m_ocrProc->kill();
        m_ocrProc->deleteLater();
    }
    QProcess *proc = new QProcess(this);
    m_ocrProc = proc;
    if (m_imgDrop)
        m_imgDrop->setBusy(true);
    proc->setWorkingDirectory(QFileInfo(exe).absolutePath());
    connect(proc, &QProcess::finished, this, [this, proc](int, QProcess::ExitStatus) {
        if (m_ocrProc != proc)
            return;
        QString text;
        const bool ok = OcrHelper::parseOcrJsonText(proc->readAllStandardOutput(), &text);
        m_ocrProc = nullptr;
        proc->deleteLater();
        onOcrFinished(ok, text);
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError) {
        if (m_ocrProc != proc)
            return;
        m_ocrProc = nullptr;
        proc->deleteLater();
        onOcrFinished(false, QString());
    });
    // PaddleOCR-json 用窄字符路径，聊天/IDE 附件那种超长路径会报「Image path dose not exist」，
    // 统一复制到临时短路径；弹窗里仍显示拖入时的原始文件名。
    // 产品录入页只识别裁剪出来的标题栏 ROI，字大干扰少；采购单型号分布在整页，
    // 不能裁剪。实测把 1080px 宽的订单截图再放大 2 倍，小字笔画反而粘连、会漏识别
    // 型号，因此这里保持原尺寸，只做白底 + PNG 无损（与数量录入一致，避免 JPEG
    // 二次压缩糊掉 L/1、0/O 这类细笔画），仅对明显偏小/超大的图做温和缩放。
    QString workPath = path;
    const QImage src(path);
    if (!src.isNull()) {
        QImage work = src;
        if (work.hasAlphaChannel()) { // 透明底在引擎里会变成黑块，先铺白底
            QImage flat(work.size(), QImage::Format_RGB32);
            flat.fill(Qt::white);
            QPainter p(&flat);
            p.drawImage(0, 0, work);
            p.end();
            work = flat;
        }
        const int side = qMax(work.width(), work.height());
        int target = side;
        if (side < 900)
            target = 900;  // 小图才温和放大
        else if (side > 3600)
            target = 3600; // 超大图收一下，避免引擎内部缩放过度
        if (target != side) {
            work = (work.width() >= work.height())
                ? work.scaledToWidth(target, Qt::SmoothTransformation)
                : work.scaledToHeight(target, Qt::SmoothTransformation);
        }
        const QString tmp = QDir::tempPath()
            + QStringLiteral("/nd_main_ocr_%1.png")
                  .arg(QDateTime::currentDateTime().toString(
                      QStringLiteral("yyyyMMdd_HHmmss_zzz")));
        if (work.save(tmp, "PNG"))
            workPath = tmp;
    }
    proc->start(exe, {QStringLiteral("-image_path=") + QDir::toNativeSeparators(workPath),
                      QStringLiteral("-ensure_ascii=false")});
    // 兜底超时：引擎异常时不要一直停在「识别中」。
    // QPointer 防止进程已 deleteLater 后定时器访问悬空指针。
    QPointer<QProcess> guard(proc);
    QTimer::singleShot(120000, this, [this, proc, guard] {
        if (guard && m_ocrProc == proc && proc->state() != QProcess::NotRunning)
            proc->kill();
    });
}

void MainWindow::onOcrFinished(bool ok, const QString &text)
{
    if (m_imgDrop)
        m_imgDrop->setBusy(false);
    if (!ok || text.trimmed().isEmpty()) {
        NdMessageBox::warning(this, QStringLiteral("识别失败"),
                              QStringLiteral("未能从图片中识别到文字，请换一张清晰的订单截图。"));
        return;
    }
    m_ocrRawText = text;
    m_ocrRawModels = OcrHelper::extractModels(text);
    // 整页小字 OCR 会把 X 读成 3 / 漏字符 / 把 D 读成 I，直接用错型号搜库是搜不到的。
    // 拿数据库里的真实型号当词典，按形近字符编辑距离纠正后再搜索。
    QStringList dict;
    for (const Product &p : DatabaseManager::instance().searchProducts(
             QString(), QString(), -1))
        dict << p.model;
    m_ocrModels = OcrHelper::correctModels(m_ocrRawModels, dict);
    // 搜索框只做结果展示，真正的过滤用 m_ocrModels
    if (m_ocrModels.size() == 1)
        m_searchEdit->setText(m_ocrModels.first());
    else if (m_ocrModels.size() > 1)
        m_searchEdit->setText(QStringLiteral("%1 等 %2 个型号")
                                  .arg(m_ocrModels.first()).arg(m_ocrModels.size()));
    else
        m_searchEdit->clear();
    reloadTable();

    if (m_ocrPopup) {
        m_ocrPopup->setResult(m_ocrRawText, m_ocrModels, ocrMatchCounts(),
            QFileInfo(m_imgDrop ? m_imgDrop->imagePath() : QString()).fileName(),
            m_ocrRawModels);
        m_ocrPopup->show();
        positionOcrPopup();
    }
}

QList<int> MainWindow::ocrMatchCounts() const
{
    const bool exactOnly = m_chkExactModel && m_chkExactModel->isChecked();
    QList<int> counts;
    for (const QString &m : m_ocrModels) {
        QSet<QString> one;
        one.insert(OcrHelper::normalizeModelKey(m));
        int n = 0;
        for (const Product &p : m_products) {
            if (OcrHelper::modelHit(OcrHelper::normalizeModelKey(p.model), one, exactOnly))
                ++n;
        }
        counts << n;
    }
    return counts;
}

void MainWindow::clearOcrSearch(bool resetSearchText, bool refresh)
{
    m_ocrModels.clear();
    m_ocrRawModels.clear();
    m_ocrRawText.clear();
    if (m_ocrProc) { // 清除时也中止尚未结束的识别
        m_ocrProc->disconnect(this);
        m_ocrProc->kill();
        m_ocrProc->deleteLater();
        m_ocrProc = nullptr;
    }
    if (m_ocrPopup)
        m_ocrPopup->hide();
    if (m_ocrResultBar)
        m_ocrResultBar->hide();
    if (resetSearchText)
        m_searchEdit->clear();
    if (refresh)
        reloadTable();
}

void MainWindow::positionOcrPopup()
{
    if (!m_ocrPopup)
        return;
    QWidget *host = m_ocrPopup->parentWidget();
    if (!host)
        return;
    const int w = 378;
    const int h = qMin(566, qMax(300, host->height() - 120));
    m_ocrPopup->setGeometry(host->width() - w - 18, 88, w, h);
    m_ocrPopup->raise();
}

void MainWindow::reloadTable()
{
    // 客户端模式下先快速探测服务器（3 秒），连不上就别发 searchProducts 之类的请求——
    // 那些请求走 RemoteApiClient 的同步嵌套 QEventLoop，默认 30 秒超时；构造/点击时
    // 卡在里面会让界面处于半加载态，用户再点击就被嵌套事件循环重入，表现为「点一下就崩」。
    // 快速失败时清空列表并给出明确提示，界面仍是完整可交互的（可进设置改服务器 IP）。
    if (!DatabaseManager::isServer()) {
        if (!RemoteApiClient::instance().ping()) {
            m_products.clear();
            m_table->clear();
            m_table->setRowCount(0);
            if (m_syncStatusLabel)
                m_syncStatusLabel->setText(QStringLiteral(
                    "客户端：连不上服务器 %1，请到「设置」修改服务器 IP 后重启")
                    .arg(DatabaseManager::serverHost()));
            return;
        }
    }

    const int dtype = m_cmbDrawingType->currentData().toInt();
    const QString kw = m_searchEdit->text().trimmed();
    // 搜索范围由选中的页签决定：「所有类别」搜索全部分类，具体分类只搜该分类
    const bool all = m_currentCat.isEmpty();
    auto &db = DatabaseManager::instance();
    if (m_ocrModels.isEmpty()) {
        m_products = db.searchProducts(m_currentCat, kw, dtype);
    } else {
        // 订单图片识别出多个型号：一次取回（沿用分类/图纸筛选），本地按型号集合
        // 过滤并去重，所有型号的结果一起显示；客户端模式也只发一次请求。
        QSet<QString> keys;
        for (const QString &m : m_ocrModels)
            keys.insert(OcrHelper::normalizeModelKey(m));
        // 勾选「型号一致」只认完全相同；默认按包含匹配，OCR 截断或库中带
        // -1 之类后缀的相近型号也一起显示出来。
        const bool exactOnly = m_chkExactModel && m_chkExactModel->isChecked();
        const QList<Product> pool = db.searchProducts(m_currentCat, QString(), dtype);
        QSet<int> seen;
        m_products.clear();
        for (const Product &p : pool) {
            if (!OcrHelper::modelHit(OcrHelper::normalizeModelKey(p.model), keys, exactOnly)
                || seen.contains(p.id))
                continue;
            seen.insert(p.id);
            m_products << p;
        }
        if (m_ocrResultLabel)
            m_ocrResultLabel->setText(
                QStringLiteral("OCR 识别到 %1 个型号，已自动搜索，匹配 %2 条记录（%3）")
                    .arg(m_ocrModels.size()).arg(m_products.size())
                    .arg(exactOnly ? QStringLiteral("型号一致")
                                   : QStringLiteral("包含匹配，全部显示")));
    }
    if (m_ocrResultBar)
        m_ocrResultBar->setVisible(!m_ocrModels.isEmpty());

    // 特有字段列：仅选中具体分类时按该分类配置显示。
    // 「所有类别」下不显示特有字段；分类没有的字段（如“开关”无软件版本号）也不会出现。
    const QList<FieldConfig> extCols = all
        ? QList<FieldConfig>()
        : DatabaseManager::instance().fieldConfigs(m_currentCat);

    // 列：序号 物料编码 名称 型号 [分类] [特有字段...] 图纸 图纸时间 录入时间 备注
    QStringList headers;
    headers << QStringLiteral("序号") << QStringLiteral("物料编码") << QStringLiteral("名称")
            << QStringLiteral("型号");
    if (all)
        headers << QStringLiteral("分类"); // 「所有类别」下标明每条来源分类
    for (const FieldConfig &f : extCols)
        headers << f.fieldLabel;
    headers << QStringLiteral("图纸") << QStringLiteral("图纸时间")
            << QStringLiteral("录入时间") << QStringLiteral("备注");

    m_table->clear();
    m_table->setColumnCount(headers.size());
    m_table->setHorizontalHeaderLabels(headers);
    m_table->setRowCount(m_products.size());

    for (int r = 0; r < m_products.size(); ++r) {
        const Product &p = m_products.at(r);
        int c = 0;
        auto set = [&](const QString &text) {
            // 备注是最后一列，文字较长，左对齐便于阅读；其余列保持居中
            auto *it = new QTableWidgetItem(text);
            if (c == headers.size() - 1)
                it->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            else
                it->setTextAlignment(Qt::AlignCenter);
            if (!m_ocrModels.isEmpty()) {
                // OCR 结果行淡绿底、型号列绿字
                it->setBackground(QColor(67, 207, 124, 26));
                if (c == 3)
                    it->setForeground(QColor(0x63, 0xE6, 0xA8));
            }
            m_table->setItem(r, c++, it);
        };
        set(QString::number(r + 1));
        set(p.materialCode);
        set(p.name);
        set(p.model);
        if (all)
            set(p.category);
        for (const FieldConfig &f : extCols)
            set(p.extFields.value(f.fieldKey));
        set(p.hasDrawing ? QStringLiteral("●") : QStringLiteral("—"));
        // 图纸时间优先展示，无图纸则显示录入日期
        set(p.drawingDate.isValid() ? p.drawingDate.toString(QStringLiteral("yyyy-MM-dd"))
                                    : p.createdAt.toString(QStringLiteral("yyyy-MM-dd")));
        set(p.createdAt.toString(QStringLiteral("yyyy-MM-dd hh:mm")));
        set(p.remark);
    }
    m_table->resizeColumnsToContents();

    m_previewStack->setCurrentWidget(m_previewLabel);
    m_previewPix = QPixmap();
    m_previewLabel->setText(QStringLiteral("暂无图纸"));
    m_previewLabel->setPixmap(QPixmap());
    m_extFieldView->clear();
    m_remarkView->clear();
    m_changeLogView->clear();
    m_moreDrawings->clear();
    m_drawings.clear();
    m_moreTitle->hide(); // 无选中行时三栏都保持空白

    // 刷新后无选中行：打印 / 补充信息按钮禁用，图纸类型回到待补充
    m_selectedProductId = -1;
    m_btnPrint->setEnabled(false);
    m_btnSupplement->setEnabled(false);
    m_dtypeLabel->setText(QStringLiteral("图纸类型：待补充"));

    // 列数/列宽变了（切换分类会增减特有字段列），下一轮事件循环按新宽度重新分配左右
    QTimer::singleShot(0, this, [this] { applySplitRatio(); });
}

// 左右强制比例：普通窗口 3:2，最大化/全屏 1:1。
// 窗口尺寸一变就按比例重排，保证列表不会被表格列宽撑得忽宽忽窄。
void MainWindow::applySplitRatio()
{
    if (!m_split)
        return;
    const int avail = m_split->width() - m_split->handleWidth();
    if (avail <= 200)
        return;

    const bool full = isMaximized() || isFullScreen();
    const int lw = full ? 1 : 3;
    const int rw = full ? 1 : 2;
    m_split->setStretchFactor(0, lw);
    m_split->setStretchFactor(1, rw);

    const int left = avail * lw / (lw + rw);
    const QList<int> cur = m_split->sizes();
    if (cur.size() == 2 && qAbs(cur.at(0) - left) <= 2
        && qAbs(cur.at(1) - (avail - left)) <= 2)
        return; // 已经是目标比例，避免反复重排

    m_split->setSizes({left, avail - left});
}

void MainWindow::onRowSelected(int row, int column)
{
    Q_UNUSED(column);
    if (row < 0 || row >= m_products.size()) return;
    m_selectedProductId = m_products.at(row).id;
    m_btnSupplement->setEnabled(true); // 选中行后才允许补充信息
    showProductDetail(m_selectedProductId);
}

// 双击行：复制整行数据（制表符分隔，可直接粘贴到 Excel）
void MainWindow::onTableDoubleClicked(int row, int column)
{
    Q_UNUSED(column);
    if (row < 0 || row >= m_table->rowCount()) return;
    QStringList cells;
    for (int c = 0; c < m_table->columnCount(); ++c) {
        const QTableWidgetItem *it = m_table->item(row, c);
        cells << (it ? it->text() : QString());
    }
    QGuiApplication::clipboard()->setText(cells.join(QChar('\t')));
    QToolTip::showText(QCursor::pos(), QStringLiteral("已复制整行数据"), m_table);
}

// 右键表格：选中该行，并可按列复制对应的单元格数据。
// 右击哪一列，该列的「复制」就紧跟在「复制整行数据」之后；型号列后面额外提供转换编码型号。
void MainWindow::onTableContextMenu(const QPoint &pos)
{
    Q_UNUSED(pos); // 统一以鼠标全局位置换算，避免不同平台坐标系差异
    const QPoint vp = m_table->viewport()->mapFromGlobal(QCursor::pos());
    const int row = m_table->rowAt(vp.y());
    if (row < 0 || row >= m_table->rowCount()) return;
    const int clickedCol = m_table->columnAt(vp.x());

    // 只立即选中该行；详情/预览和编码转换都等菜单弹出后再刷新，
    // 避免加载图纸缩略图或计算转换时卡住菜单的出现
    m_table->selectRow(row);

    const int cols = m_table->columnCount();
    struct ColEntry {
        QAction *copy = nullptr;
        QAction *converted = nullptr; // 仅型号列：复制转换编码型号
    };
    RoundedMenu menu(this);
    QAction *aRow = menu.addAction(QStringLiteral("复制整行数据"));

    QList<ColEntry> entries;
    entries.reserve(cols);
    int modelCol = -1;
    for (int c = 0; c < cols; ++c) {
        const QTableWidgetItem *h = m_table->horizontalHeaderItem(c);
        const QString name = h ? h->text() : QString::number(c + 1);
        ColEntry e;
        e.copy = new QAction(QStringLiteral("复制「%1」").arg(name), &menu);
        if (c == clickedCol) { // 高亮当前右键所在列
            QFont f = e.copy->font();
            f.setBold(true);
            e.copy->setFont(f);
        }
        if (name == QStringLiteral("型号")) {
            modelCol = c;
            e.converted = new QAction(QStringLiteral("复制转换编码型号"), &menu);
        }
        entries << e;
    }

    // 转换结果等菜单弹出后再算；预览行先隐藏，算出来能转换才显示
    QString convertedModel, convertErr;
    bool convertDone = false;
    auto addColumn = [&](int c) {
        menu.addAction(entries.at(c).copy);
        if (entries.at(c).converted) {
            auto *preview = new QWidgetAction(&menu);
            preview->setObjectName(QStringLiteral("codecMenuPreview"));
            auto *lb = new QLabel();
            // 背景取菜单同色，避免全局 QWidget 底色把预览行画成一块方块
            lb->setStyleSheet(QStringLiteral(
                "background:#22293C;color:#8CE0B7;font-size:12px;font-weight:bold;"
                "padding:4px 26px 4px 18px;"));
            lb->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            preview->setDefaultWidget(lb);
            preview->setVisible(false);
            menu.addAction(preview);
            menu.addAction(entries.at(c).converted);
        }
    };
    // 右击列提到第二行，其余列保持原顺序；型号列的转换项始终紧跟在它后面
    if (clickedCol >= 0 && clickedCol < cols)
        addColumn(clickedCol);
    menu.addSeparator();
    for (int c = 0; c < cols; ++c)
        if (c != clickedCol)
            addColumn(c);

    // exec() 进入事件循环后立刻刷新预览：菜单已经显示，计算不再拖慢弹出
    QTimer::singleShot(0, &menu, [this, row, modelCol, &convertedModel, &convertErr,
                                  &convertDone, &menu]() {
        if (modelCol < 0)
            return;
        const QTableWidgetItem *mi = m_table->item(row, modelCol);
        convertedModel = ModelCode::convert(mi ? mi->text() : QString(), &convertErr);
        convertDone = true;
        if (convertedModel.isEmpty())
            return; // 不符合规则就不显示预览行
        auto *preview = menu.findChild<QWidgetAction *>(QStringLiteral("codecMenuPreview"));
        if (!preview)
            return;
        if (auto *lb = qobject_cast<QLabel *>(preview->defaultWidget()))
            lb->setText(QStringLiteral("转换后：%1").arg(convertedModel));
        preview->setVisible(true);
    });
    // 详情/图纸预览单独延迟，挂在 MainWindow 上：菜单被立刻关掉也照样刷新
    QTimer::singleShot(0, this, [this, row, clickedCol]() {
        if (row < m_products.size())
            onRowSelected(row, qMax(0, clickedCol));
    });

    QAction *chosen = menu.exec(QCursor::pos());
    if (!chosen) return;

    QString text;
    QString tip = QStringLiteral("已复制");
    if (chosen == aRow) {
        QStringList cells;
        for (int c = 0; c < cols; ++c) {
            const QTableWidgetItem *it = m_table->item(row, c);
            cells << (it ? it->text() : QString());
        }
        text = cells.join(QChar('\t'));
        tip = QStringLiteral("已复制整行数据");
    } else if (modelCol >= 0 && chosen == entries.at(modelCol).converted) {
        // 极快点击时异步刷新可能还没跑，这里补算一次（纯字符串计算，耗时可忽略）
        if (!convertDone) {
            const QTableWidgetItem *it = m_table->item(row, modelCol);
            convertedModel = ModelCode::convert(it ? it->text() : QString(), &convertErr);
            convertDone = true;
        }
        if (convertedModel.isEmpty()) {
            // 不符合规则时直接弹窗：全屏黑色半透明遮罩 + 深色卡片，与全局提示一致
            NdMessageBox::warning(this, QStringLiteral("编码转换"),
                convertErr.isEmpty()
                    ? QStringLiteral("该型号无法按规则转换，本规则仅适用于中小拖型号。")
                    : convertErr);
            return;
        }
        text = convertedModel;
        tip = QStringLiteral("已复制转换编码型号");
    } else {
        int c = -1;
        for (int i = 0; i < cols; ++i) {
            if (chosen == entries.at(i).copy) { c = i; break; }
        }
        if (c < 0) return;
        const QTableWidgetItem *it = m_table->item(row, c);
        text = it ? it->text() : QString();
    }
    QGuiApplication::clipboard()->setText(text);
    QToolTip::showText(QCursor::pos(), tip, m_table);
}

// 补充信息：把已有数据带入录入页（编辑模式），保存后更新修改时间
void MainWindow::onSupplementClicked()
{
    if (m_selectedProductId < 0) return;
    if (m_currentUser.isEmpty()) {
        NdMessageBox::information(this, QStringLiteral("提示"),
                                 QStringLiteral("请先登录后再补充或修改图纸信息"));
        return;
    }
    m_entryPage->loadProduct(m_selectedProductId);
    navigateToPage(1, false, false);
}

// 打印当前预览图纸：弹出系统打印对话框，支持 PDF 多页 / 图片自适应
void MainWindow::onPrintDrawingClicked()
{
    if (m_currentPreviewFile.isEmpty()) {
        NdMessageBox::information(this, QStringLiteral("提示"),
                                  QStringLiteral("请先选中一张图纸"));
        return;
    }
    QFileInfo fi(m_currentPreviewFile);
    if (!fi.exists()) {
        NdMessageBox::warning(this, QStringLiteral("提示"),
                              QStringLiteral("图纸文件不存在：\n%1").arg(m_currentPreviewFile));
        return;
    }

    QPrinter printer(QPrinter::HighResolution);
    // 默认纸张 A4、自适应、竖排，弹出对话框让用户改
    printer.setPageSize(QPageSize(QPageSize::A4));
    printer.setPageMargins(QMarginsF(5, 5, 5, 5), QPageLayout::Millimeter);
    printer.setPageOrientation(QPageLayout::Portrait);
    printer.setOutputFormat(QPrinter::NativeFormat);
    printer.setDocName(fi.fileName());

    QPrintDialog dlg(&printer, this);
    dlg.setWindowTitle(QStringLiteral("打印图纸 — %1").arg(fi.fileName()));
    dlg.setPrintRange(QAbstractPrintDialog::AllPages);
    dlg.setOption(QAbstractPrintDialog::PrintPageRange, false);
    if (dlg.exec() != QDialog::Accepted) return;

    // QPainter painter(&printer) 构造时已 begin；再 begin 会失败并跳过整个绘制块，
    // 导致打印任务/导出 PDF 是空白页。这里必须先默认构造，再显式 begin 一次。
    QPainter painter;
    if (!painter.begin(&printer)) {
        NdMessageBox::warning(this, QStringLiteral("打印失败"),
                              QStringLiteral("无法启动打印机绘图，请检查打印机驱动或输出设置。"));
        return;
    }
    {
        bool ok = false;
        const QString suffix = fi.suffix().toLower();
        if (suffix == QStringLiteral("pdf")) {
            // PDF：每页渲染到 QPrinter 对应的页面
            QPdfDocument doc;
            if (doc.load(m_currentPreviewFile) == QPdfDocument::Error::None) {
                const int pages = doc.pageCount();
                for (int i = 0; i < pages; ++i) {
                    if (i > 0) printer.newPage();
                    const QSize target = painter.viewport().size();
                    QImage img = doc.render(i, target);
                    if (img.isNull()) {
                        // 大图缩小也渲染试试
                        const QSizeF ps = doc.pagePointSize(i);
                        const qreal dpm = printer.resolution() * 25.4 / 72.0; // pt → mm → dpm
                        QSizeF pix(ps.width() * dpm, ps.height() * dpm);
                        img = doc.render(i, pix.toSize());
                    }
                    if (!img.isNull()) {
                        // PDF 透明底 → 合成到白纸背景
                        QImage canvas(img.size(), QImage::Format_RGB32);
                        canvas.fill(Qt::white);
                        QPainter cp(&canvas);
                        cp.drawImage(0, 0, img);
                        cp.end();
                        // 按 printer 的 pageRect 自适应缩放
                        const QRectF prf = printer.pageRect(QPrinter::DevicePixel);
                        const QRect pr = prf.toRect();
                        const QPixmap pm = QPixmap::fromImage(canvas);
                        const QPixmap scaled = pm.scaled(pr.size(), Qt::KeepAspectRatio,
                                                         Qt::SmoothTransformation);
                        // 居中
                        const int x = pr.x() + (pr.width() - scaled.width()) / 2;
                        const int y = pr.y() + (pr.height() - scaled.height()) / 2;
                        painter.drawPixmap(x, y, scaled);
                        ok = true;
                    }
                }
            }
        } else {
            // 图片：JPG / PNG / BMP / HEIF 等
            QImageReader r(m_currentPreviewFile);
            r.setAutoTransform(true);
            const QImage img = r.read();
            if (!img.isNull()) {
                const QRectF prf = printer.pageRect(QPrinter::DevicePixel);
                const QRect pr = prf.toRect();
                QPixmap pm = QPixmap::fromImage(img);
                // 按纸张方向自动旋转（图片是横版但用户选了竖排等场景）
                const bool imgWider = pm.width() > pm.height();
                const bool pageWider = pr.width() > pr.height();
                if (imgWider != pageWider) {
                    // 强制旋转 90° 让图纸方向与纸张匹配
                    QTransform t;
                    t.rotate(-90);
                    pm = pm.transformed(t, Qt::SmoothTransformation);
                }
                const QPixmap scaled = pm.scaled(pr.size(), Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation);
                const int x = pr.x() + (pr.width() - scaled.width()) / 2;
                const int y = pr.y() + (pr.height() - scaled.height()) / 2;
                painter.drawPixmap(x, y, scaled);
                ok = true;
            }
        }
        painter.end();
        if (!ok)
            NdMessageBox::warning(this, QStringLiteral("打印失败"),
                QStringLiteral("无法渲染文件：\n%1\n\n可能是文件格式不支持或已损坏。").arg(m_currentPreviewFile));
    }
}

void MainWindow::showProductDetail(int productId)
{
    DatabaseManager &db = DatabaseManager::instance();
    const Product p = db.productById(productId);

    // 详情：分类特有字段（如控制器类的护套针数 / 硬件版本号 / 软件版本号）
    // 用 <br/> 逐行拼接，与备注/更改记录一致；用 <div> 会带段落间距，首行前多出空行
    const QList<FieldConfig> exts = DatabaseManager::instance().fieldConfigs(p.category);
    QStringList extLines;
    for (const FieldConfig &f : exts) {
        const QString v = p.extFields.value(f.fieldKey);
        extLines << QStringLiteral("%1：%2")
                        .arg(f.fieldLabel.toHtmlEscaped(),
                             v.isEmpty() ? QStringLiteral("<span style='color:#666'>—</span>")
                                         : v.toHtmlEscaped());
    }
    QString extHtml = QStringLiteral("<b style='color:#8a90a6'>特有字段</b><br/>");
    extHtml += extLines.isEmpty() ? QStringLiteral("<span style='color:#666'>无</span>")
                                  : extLines.join(QStringLiteral("<br/>"));
    m_extFieldView->setHtml(extHtml);

    // 详情：备注
    QString remarkHtml = QStringLiteral("<b style='color:#8a90a6'>备注</b><br/>%1")
                             .arg(p.remark.toHtmlEscaped());
    m_remarkView->setHtml(remarkHtml);

    QString logHtml = QStringLiteral("<b style='color:#8a90a6'>更改记录</b><br/>");
    const QList<ChangeLog> logs = db.changeLogsOf(productId);
    if (logs.isEmpty())
        logHtml += QStringLiteral("<span style='color:#666'>暂无</span>");
    for (const ChangeLog &c : logs) {
        logHtml += QStringLiteral("<div>%1　%2 —— %3</div>")
                       .arg(c.createdAt.toString(QStringLiteral("yyyy-MM-dd")),
                            c.content.toHtmlEscaped(), c.oper.toHtmlEscaped());
    }
    m_changeLogView->setHtml(logHtml);

    // 更多图纸：列出该产品全部图纸（下发图 + 会签图），缩略图点选切换上方预览
    m_moreTitle->show(); // 与另两栏一致：选中记录后标题显示在框内
    m_drawings = db.drawingsOf(productId);
    m_moreDrawings->clear();
    const int thumbLimit = 8; // 只为前几张生成缩略图，图纸很多时避免卡顿
    for (int i = 0; i < m_drawings.size(); ++i) {
        const Drawing &dg = m_drawings.at(i);
        auto *it = new QListWidgetItem(m_moreDrawings);
        it->setData(Qt::UserRole, i);
        it->setText(QStringLiteral("图纸%1").arg(i + 1));
        it->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
        it->setToolTip(QStringLiteral("%1\n%2\n%3")
                           .arg(QFileInfo(dg.filePath).fileName(),
                                dg.dtype == TypeCountersign ? QStringLiteral("会签图")
                                                            : QStringLiteral("下发图"),
                                dg.drawingDate.isValid()
                                    ? dg.drawingDate.toString(QStringLiteral("yyyy-MM-dd"))
                                    : QStringLiteral("未标注日期")));

        QPixmap thumb;
        if (i < thumbLimit) {
            if (dg.format == QStringLiteral("pdf")) {
                QPdfDocument doc;
                if (doc.load(dg.filePath) == QPdfDocument::Error::None && doc.pageCount() > 0) {
                    const QSizeF ps = doc.pagePointSize(0);
                    QSize target(88, 64);
                    if (ps.width() > 0 && ps.height() > 0)
                        target = ps.scaled(QSizeF(88, 64), Qt::KeepAspectRatio).toSize();
                    const QImage img = doc.render(0, target);
                    if (!img.isNull()) {
                        // PDF 页面本身没有背景色，渲染结果是透明底；
                        // 直接贴到深色列表上会变成“深色缩略图”，这里合到白纸上
                        QImage canvas(img.size(), QImage::Format_RGB32);
                        canvas.fill(Qt::white);
                        QPainter p(&canvas);
                        p.drawImage(0, 0, img);
                        p.end();
                        thumb = QPixmap::fromImage(canvas);
                    }
                }
            } else {
                QImageReader r(dg.filePath);
                r.setAutoTransform(true);
                const QImage im = r.read();
                if (!im.isNull())
                    thumb = QPixmap::fromImage(im.scaled(QSize(88, 64), Qt::KeepAspectRatio,
                                                         Qt::SmoothTransformation));
            }
        }
        it->setIcon(thumb.isNull() ? style()->standardIcon(QStyle::SP_FileIcon) : QIcon(thumb));
    }

    if (m_drawings.isEmpty()) {
        m_dtypeLabel->setText(QStringLiteral("图纸类型：待补充"));
        m_previewStack->setCurrentWidget(m_previewLabel);
        m_previewPix = QPixmap();
        m_previewLabel->setText(QStringLiteral("暂无图纸"));
        m_previewLabel->setPixmap(QPixmap());
        m_currentPreviewFile.clear();
        m_btnPrint->setEnabled(false);
        m_previewInfo->setText(QStringLiteral("暂无图纸"));
        return;
    }
    m_moreDrawings->setCurrentRow(0);
    previewDrawing(m_drawings.first());
}

// 把指定图纸加载到右侧预览区（默认首张与缩略图点选共用）
void MainWindow::previewDrawing(const Drawing &d)
{
    m_dtypeLabel->setText(QStringLiteral("图纸类型：%1").arg(
        d.dtype == TypeCountersign ? QStringLiteral("会签图") : QStringLiteral("下发图")));
    m_currentPreviewFile = d.filePath;
    // 选中实际图纸后才允许打印；文件不存在时仍保持禁用，避免点了只弹错误框。
    m_btnPrint->setEnabled(QFileInfo::exists(d.filePath));
    if (d.format == QStringLiteral("pdf")) {
        // PDF 内置预览（Qt PDF）；图片原图一并清掉，避免预览框尺寸变化时
        // updatePreviewPixmap() 又把上一张图片贴回图片页
        m_previewPix = QPixmap();
        if (m_pdfDoc->load(d.filePath) == QPdfDocument::Error::None) {
            m_pdfFitSize = QSize(); // 新文档，下一次按当前尺寸重新适配
            m_previewStack->setCurrentWidget(m_pdfView);
            QTimer::singleShot(0, this, [this] { refitPdfView(); });
        }
        else {
            m_previewLabel->setPixmap(QPixmap());
            m_previewLabel->setText(QStringLiteral("PDF 加载失败"));
            m_previewStack->setCurrentWidget(m_previewLabel);
        }
    } else {
        // 按文件里的 EXIF 方向标记自动转正（手机拍的 JPEG 常带旋转标记）
        QImageReader r(d.filePath);
        r.setAutoTransform(true);
        const QPixmap pm = QPixmap::fromImage(r.read());
        m_previewPix = pm; // 空图时一并清掉，避免沿用上一张
        m_previewStack->setCurrentWidget(m_previewLabel);
        // 切换图纸必须先清掉 label 上的旧图：updatePreviewPixmap() 以「缩放后
        // 尺寸没变」为跳过条件，两张同尺寸图纸切换时会误判而一直显示上一张。
        m_previewLabel->setPixmap(QPixmap());
        if (pm.isNull())
            m_previewLabel->setText(QStringLiteral("图纸加载失败"));
        else
            updatePreviewPixmap();
    }
    m_previewInfo->setText(QStringLiteral("%1　图纸时间：%2　双击打开大图")
                               .arg(QFileInfo(d.filePath).fileName(),
                                    d.drawingDate.toString(QStringLiteral("yyyy-MM-dd"))));
}

// 按预览框“当前实际尺寸”缩放原图。
// 刚进入分类时右列宽度才由 applySplitRatio() 调整过，预览框还没完成布局，
// 此时按旧尺寸缩放的图会明显偏小；这里统一切换到图片页后再缩放，并在预览框
// 尺寸变化（窗口缩放、分割条拖动）时自动重算。
void MainWindow::updatePreviewPixmap()
{
    if (!m_previewLabel || m_previewPix.isNull())
        return;

    const QSize box = m_previewLabel->size() - QSize(8, 8);
    if (box.width() <= 0 || box.height() <= 0) {
        // 布局尚未完成，等下一轮事件循环再算
        QTimer::singleShot(0, this, [this] { updatePreviewPixmap(); });
        return;
    }

    const QPixmap scaled = m_previewPix.scaled(box, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const QPixmap cur = m_previewLabel->pixmap(Qt::ReturnByValue);
    // 仅「当前已有图 + 尺寸没变」时跳过，避免 setPixmap 引发重复重绘；
    // 切换图纸时 previewDrawing() 会先清空 label，保证这里必定刷新。
    if (!cur.isNull() && cur.size() == scaled.size() && m_previewLabel->text().isEmpty())
        return;

    m_previewLabel->setText(QString());
    m_previewLabel->setPixmap(scaled);
}

// QPdfView 的 FitInView 只在文档加载那一刻按 view 当时的尺寸算页面比例，
// 之后预览框变大（首次进入分类、窗口缩放）不会重算，PDF 页面就显得很小；
// 这里按当前尺寸强制重排一次。尺寸没变则跳过，避免反复重排。
void MainWindow::refitPdfView()
{
    if (m_pdfRefitting)
        return; // 防止 setZoomMode 触发 viewport resize 再次进入，形成死循环
    if (!m_pdfView || !m_pdfDoc || m_pdfDoc->pageCount() <= 0)
        return;
    if (m_pdfView->zoomMode() != QPdfView::ZoomMode::FitInView)
        return; // 用户自己缩放过了，不再干预

    const QSize vp = m_pdfView->viewport()->size();
    if (vp == m_pdfFitSize)
        return;
    m_pdfFitSize = vp;

    m_pdfRefitting = true;
    m_pdfView->setZoomFactor(1.0);
    m_pdfView->setZoomMode(QPdfView::ZoomMode::FitInView);
    // 本轮 refit 引起的 resize 事件已入队，用单次 shot 在事件队列清空后解锁，
    // 期间到达的 resize 会被 m_pdfRefitting 挡掉，不再产生新的 refit。
    QTimer::singleShot(0, this, [this] { m_pdfRefitting = false; });
}

void MainWindow::onPreviewDoubleClicked()
{
    if (!m_currentPreviewFile.isEmpty())
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_currentPreviewFile));
}

// 右键图纸框：用资源管理器打开对应图纸所在路径
void MainWindow::onPreviewContextMenu(const QPoint &globalPos)
{
    const QPoint gp = globalPos.isNull() ? QCursor::pos() : globalPos;
    if (m_currentPreviewFile.isEmpty()) {
        QToolTip::showText(gp, QStringLiteral("当前没有可打开的图纸"), this);
        return;
    }
    // 客户端模式下图纸只按需缓存在本机，第二项改为「清理客户端缓存」
    const bool clientMode = !DatabaseManager::isServer();

    RoundedMenu menu(this);
    QAction *aOpen = menu.addAction(QStringLiteral("用默认程序打开图纸"));
    QAction *aSecond = clientMode
        ? menu.addAction(QStringLiteral("清理客户端缓存"))
        : menu.addAction(QStringLiteral("在资源管理器中打开所在文件夹"));
    QAction *aCopy = menu.addAction(QStringLiteral("复制图纸完整路径"));
    QAction *chosen = menu.exec(gp);
    if (!chosen) return;
    if (chosen == aOpen) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_currentPreviewFile));
    } else if (chosen == aCopy) {
        QGuiApplication::clipboard()->setText(
            QDir::toNativeSeparators(m_currentPreviewFile));
        QToolTip::showText(gp, QStringLiteral("已复制图纸路径"), this);
    } else if (chosen == aSecond && clientMode) {
        clearClientCache();
    } else if (chosen == aSecond) {
        // explorer 的 /select,<路径> 必须原样传给 explorer：若把整个参数（含 /select,）
        // 交给 QProcess，路径带空格时 Qt 会给整串加引号，explorer 识别不到 /select 前缀，
        // 便会退回到默认目录（表现就是“打开的文件夹不是图纸所在路径”）。
        // 这里只给路径本身加引号，命令行形如 explorer.exe /select,"D:\...\xxx.jpg"
        const QString native = QDir::toNativeSeparators(m_currentPreviewFile);
        // 必须把 /select, 与路径拆成两个参数：QProcess 只会给含空格的路径单独加引号，
        // 生成 “explorer.exe /select, "E:\...\file.jpg"”，explorer 才能正确识别 /select, 前缀；
        // 若合成一个 token（如 "/select,\"path\""），QProcess 会把整串用引号包起来，
        // explorer 解析不到 /select 前缀，便会退回默认目录（文档）。
        if (!QProcess::startDetached(QStringLiteral("explorer.exe"),
                                     QStringList() << QStringLiteral("/select,") << native)) {
            // 极端情况下启动失败：直接打开所在文件夹
            QDesktopServices::openUrl(
                QUrl::fromLocalFile(QFileInfo(m_currentPreviewFile).absolutePath()));
        }
    }
}

// 客户端：清理本机图纸预览缓存（图纸都保存在服务器，本机文件可随时重新下载）
void MainWindow::clearClientCache()
{
    if (!NdMessageBox::question(this, QStringLiteral("清理客户端缓存"),
            QStringLiteral("将删除本机缓存的图纸文件。\n"
                           "服务器上的图纸不受影响，下次查看时按需重新下载。\n确定清理？"),
            true)) // 蓝色确认
        return;

    if (m_pdfDoc) m_pdfDoc->close(); // 先解除 PDF 对缓存文件的占用，否则删不掉

    QString err;
    qint64 bytes = 0;
    const int n = RemoteApiClient::clearDrawingCache(&err, &bytes);

    // 当前预览 / 缩略图指向的文件已被删除，清空避免再次打开失效
    m_currentPreviewFile.clear();
    m_drawings.clear();
    m_moreDrawings->clear();
    m_btnPrint->setEnabled(false);
    m_dtypeLabel->setText(QStringLiteral("图纸类型：待补充"));
    m_previewStack->setCurrentWidget(m_previewLabel);
    m_previewPix = QPixmap();
    m_previewLabel->setPixmap(QPixmap());
    m_previewLabel->setText(QStringLiteral("缓存已清理"));
    m_previewInfo->setText(QStringLiteral("本机图纸缓存已清理"));

    const QString sizeText = bytes >= 1024 * 1024
        ? QStringLiteral("%1 MB").arg(bytes / 1024.0 / 1024.0, 0, 'f', 1)
        : QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 0);
    if (!err.isEmpty())
        NdMessageBox::warning(this, QStringLiteral("清理完成"),
                              QStringLiteral("已删除 %1 个缓存文件（%2）。\n%3")
                                  .arg(n).arg(sizeText, err));
    else if (n > 0)
        NdMessageBox::information(this, QStringLiteral("清理完成"),
                                  QStringLiteral("已删除 %1 个缓存文件，释放 %2。")
                                      .arg(n).arg(sizeText));
    else
        NdMessageBox::information(this, QStringLiteral("清理完成"),
                                  QStringLiteral("本机还没有缓存文件，无需清理。"));
}

// 标题栏拖动
void MainWindow::mousePressEvent(QMouseEvent *event)
{
    QWidget *bar = findChild<QWidget *>(QStringLiteral("titleBar"));
    if (bar && bar->geometry().contains(event->pos()) && event->button() == Qt::LeftButton) {
        m_dragging = true;
        m_dragPos = event->globalPosition().toPoint() - frameGeometry().topLeft();
    }
    QWidget::mousePressEvent(event);
}

void MainWindow::mouseMoveEvent(QMouseEvent *event)
{
    if (m_dragging && (event->buttons() & Qt::LeftButton))
        move(event->globalPosition().toPoint() - m_dragPos);
    QWidget::mouseMoveEvent(event);
}

void MainWindow::mouseReleaseEvent(QMouseEvent *event)
{
    m_dragging = false;
    QWidget::mouseReleaseEvent(event);
}


// 切换角色后必须重启：服务是否启动、数据库走本地 SQLite 还是服务器，都在启动时决定
void MainWindow::restartApplication()
{
    // 按钮在 200ms 延迟内仍可能被连点，重复调用会拉起多个新进程（表现为打开两个界面）
    if (m_restarting)
        return;
    m_restarting = true;

    // 停掉 1 秒一次的同步状态刷新，避免退出过程被定时器/网络请求拖住
    if (m_syncTimer)
        m_syncTimer->stop();

    // 旧窗口先隐藏，新进程起来之前不会同时看到两个界面
    hide();

    QTimer::singleShot(200, qApp, [this] {
        const QString exe = QCoreApplication::applicationFilePath();
        const QStringList args = QCoreApplication::arguments().mid(1);
        // 新进程启动那一刻旧进程尚未退出，先释放单实例监听，
        // 否则新进程会被判定为「第二个实例」而只唤醒旧窗口、自己退出
        SingleInstanceGuard::instance().release();
        if (!QProcess::startDetached(exe, args)) {
            SingleInstanceGuard::instance().acquire(); // 重启失败：恢复监听
            m_restarting = false;
            show();
            NdMessageBox::warning(this, QStringLiteral("重启失败"),
                                  QStringLiteral("无法自动重启程序，请手动关闭后重新打开。"));
            return;
        }
        // 客户端模式下可能有正在等待响应的同步请求，普通 quit() 会被嵌套事件循环拖住，
        // 旧进程残留就变成「两个界面」；这里再加一道强制退出兜底
        QTimer::singleShot(300, qApp, [] { std::_Exit(0); });
        QCoreApplication::quit();
    });
}

// ---------- 登录/验证：黑色半透明遮罩 + 账号密码卡 ----------
void MainWindow::restoreLoginCredentials()
{
    if (!m_userEdit || !m_pwdEdit) return;
    QSettings s;
    m_userEdit->setText(s.value(QStringLiteral("login/user")).toString());
    m_pwdEdit->setText(s.value(QStringLiteral("login/password")).toString());
}

// 启动时用上次保存的账号密码静默登录；失败时保持未登录，不弹窗挡住首屏
void MainWindow::doLogin()
{
    if (!m_currentUser.isEmpty()) return;
    QSettings s;
    const QString user = s.value(QStringLiteral("login/user")).toString().trimmed();
    const QString pwd = s.value(QStringLiteral("login/password")).toString();
    if (user.isEmpty() || pwd.isEmpty()) return;
    const QString role = DatabaseManager::instance().userRole(user, pwd);
    if (role.isEmpty()) return;

    if (m_pwdOverlay) m_pwdOverlay->hide();
    m_currentUser = user;
    m_isAdmin = (role == QLatin1String("admin"));
    DatabaseManager::instance().setCurrentOperator(user);
    if (m_entryPage) m_entryPage->setCurrentUser(user);
    updateLoginLabel();
    navigateToPage(0, false);
}

void MainWindow::buildLoginOverlay()
{
    m_pwdOverlay = new OverlayMask(this);
    m_pwdOverlay->enableOverlay(); // 全屏半透明黑遮罩，与其它弹窗统一
    m_pwdOverlay->hide();

    QGridLayout *lay = new QGridLayout(m_pwdOverlay);
    lay->setContentsMargins(0, 0, 0, 0);

    QWidget *card = new QWidget(m_pwdOverlay);
    card->setObjectName(QStringLiteral("aboutCard"));
    card->setFixedSize(420, 360);
    QVBoxLayout *cl = new QVBoxLayout(card);
    cl->setContentsMargins(30, 24, 30, 22);
    cl->setSpacing(10);

    m_pwdTitle = new QLabel(QStringLiteral("用户登录"), card);
    m_pwdTitle->setObjectName(QStringLiteral("aboutTitle"));
    m_pwdTitle->setAlignment(Qt::AlignCenter);

    m_userEdit = new QLineEdit(card);
    m_userEdit->setPlaceholderText(QStringLiteral("账号"));
    m_pwdEdit = new QLineEdit(card);
    m_pwdEdit->setEchoMode(QLineEdit::Password);
    m_pwdEdit->setPlaceholderText(QStringLiteral("密码"));
    // 记住上次登录的账号密码，下次打开自动填好（只存本机，不上传）
    restoreLoginCredentials();

    m_pwdError = new QLabel(card);
    m_pwdError->setObjectName(QStringLiteral("pwdError"));
    m_pwdError->setAlignment(Qt::AlignCenter);
    m_pwdError->setWordWrap(true);
    m_pwdError->setMinimumHeight(18);

    QHBoxLayout *btns = new QHBoxLayout();
    btns->addStretch();
    QPushButton *btnCancel = new QPushButton(QStringLiteral("取 消"), card);
    btnCancel->setObjectName(QStringLiteral("btnDanger"));
    btnCancel->setCursor(Qt::PointingHandCursor);
    QPushButton *btnOk = new QPushButton(QStringLiteral("确 定"), card);
    btnOk->setObjectName(QStringLiteral("btnEntry"));
    btnOk->setCursor(Qt::PointingHandCursor);
    btnOk->setDefault(true);
    btns->addWidget(btnCancel);
    btns->addWidget(btnOk);
    btns->addStretch();

    cl->addWidget(m_pwdTitle);
    cl->addSpacing(6);
    cl->addWidget(m_userEdit);
    cl->addWidget(m_pwdEdit);
    cl->addWidget(m_pwdError);
    cl->addLayout(btns);
    // 兜底入口：客户端连不上服务器时账号无法验证，仍可从这里改角色/地址，
    // 不必手工删除注册表里的 system/role
    QPushButton *btnRole = new QPushButton(
        QStringLiteral("切换本机角色（服务器主机 / 客户端）"), card);
    btnRole->setObjectName(QStringLiteral("btnGhost"));
    btnRole->setCursor(Qt::PointingHandCursor);
    cl->addWidget(btnRole);
    lay->addWidget(card, 0, 0, Qt::AlignCenter);

    // 验证：账号密码正确即可录入 / 管理 / 设置；未登录的客户端只能只读查看
    auto verify = [this] {
        const QString user = m_userEdit->text().trimmed();
        const QString role = DatabaseManager::instance().userRole(user, m_pwdEdit->text());
        if (role.isEmpty()) {
            // 客户端区分「账号密码错」和「连不上服务器」，避免用户以为只是密码输错
            const QString remoteErr = DatabaseManager::isServer()
                ? QString() : RemoteApiClient::instance().lastError();
            m_pwdError->setText(remoteErr.isEmpty()
                ? QStringLiteral("账号或密码错误，请重试") : remoteErr);
            m_pwdEdit->clear();
            m_pwdEdit->setFocus();
            return;
        }
        m_pwdOverlay->hide();
        m_currentUser = user;
        m_isAdmin = (role == QLatin1String("admin"));
        {
            QSettings s;
            s.setValue(QStringLiteral("login/user"), user);
            s.setValue(QStringLiteral("login/password"), m_pwdEdit->text());
            s.sync();
        }
        DatabaseManager::instance().setCurrentOperator(user);
        m_entryPage->setCurrentUser(user);
        updateLoginLabel();

        if (m_pwdTargetPage == 1 || m_pwdTargetPage == 4) {
            // 每日通知点「确 定」但未登录：验证通过后直接落在数量录入 Tab
            navigateToPage(1, false);
            if (m_pwdTargetPage == 4)
                m_entryPage->switchToQuantityEntry();
        } else if (m_pwdTargetPage == 2 || m_pwdTargetPage == 3 ||
                   m_pwdTargetPage == 5 || m_pwdTargetPage == 6) {
            navigateToPage(m_pwdTargetPage, false);
        } else {
            // 从标题栏「登录」进入：登录成功直接回图纸查询页
            navigateToPage(0, false);
        }
    };
    connect(btnOk, &QPushButton::clicked, this, verify);
    connect(m_pwdEdit, &QLineEdit::returnPressed, this, verify);
    connect(m_userEdit, &QLineEdit::returnPressed, this, [this] { m_pwdEdit->setFocus(); });
    connect(btnCancel, &QPushButton::clicked, m_pwdOverlay, &QWidget::hide);
    connect(btnRole, &QPushButton::clicked, this, [this] {
        RoleChoice cur;
        cur.role = DatabaseManager::isServer() ? QStringLiteral("server")
                                              : QStringLiteral("client");
        cur.host = DatabaseManager::serverHost();
        cur.port = DatabaseManager::serverPort();
        const RoleChoice r = RoleSelectDialog::choose(cur);
        if (!r.ok) return;
        if (r.role == QLatin1String("client")) {
            DatabaseManager::setServerHost(r.host);
            DatabaseManager::setServerPort(r.port);
        }
        DatabaseManager::setSystemRole(r.role);
        m_pwdOverlay->hide();
        restartApplication();
    });

    m_pwdOverlay->installEventFilter(this); // 点击遮罩空白处关闭，见 eventFilter
}

void MainWindow::updateLoginLabel()
{
    // 登录 / 退出 / 初始化都走这里：把登录态推给工具页，决定芯片查询能否增删改
    if (m_toolsPage)
        m_toolsPage->setLoggedIn(m_currentUser);
    if (m_moldPage)
        m_moldPage->setLoggedIn(m_currentUser);
    if (m_cutTaskPage)
        m_cutTaskPage->setLoggedIn(m_currentUser);
    if (m_techPage)
        m_techPage->setLoggedIn(!m_currentUser.isEmpty());
    if (!m_loginLabel) return;
    if (m_currentUser.isEmpty())
        m_loginLabel->setText(QStringLiteral("未登录　点击登录"));
    else
        m_loginLabel->setText(QStringLiteral("已登录　%1%2").arg(m_currentUser)
                                  .arg(m_isAdmin ? QStringLiteral("（管理员）") : QString()));
}

void MainWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_initialLoadScheduled) {
        // 从后台恢复 / 托盘唤醒时保持用户当前所在页，只同步导航高亮，
        // 不再强制回图纸查询页（否则页面与菜单选中态不一致）。
        syncMenuButtons(m_stack->currentIndex());
        return;
    }
    m_initialLoadScheduled = true;
    m_stack->setCurrentIndex(0); // 仅首帧固定落在图纸查询页
    syncMenuButtons(0);
    // 让 show() 的首帧先进入事件队列，再开始首轮探测/加载
    QTimer::singleShot(0, this, [this] { startInitialLoad(); });
}

void MainWindow::startInitialLoad()
{
    if (m_initializing)
        return;
    m_initializing = true;
    if (m_syncTimer)
        m_syncTimer->stop();
    // 先把首帧绘制排空：ping 是同步 QEventLoop，避免它抢在窗口第一次 paint 前面
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

    reloadTable();

    m_initializing = false;
    if (m_syncTimer)
        m_syncTimer->start(1000);
    refreshSyncStatus();
    // 首轮加载结束后用保存的凭据静默登录；失败不弹窗，标题栏仍显示未登录
    QTimer::singleShot(0, this, &MainWindow::doLogin);
    // 首轮探测结束后再做启动补检，避免和 ping 的 3 秒等待重叠触发弹窗
    QTimer::singleShot(3000, this, &MainWindow::checkDailyQtyNotify);
    QTimer::singleShot(3200, this, &MainWindow::checkTechPlanNotify);
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_pwdOverlay && m_pwdOverlay->isVisible())
        m_pwdOverlay->syncOverlay(); // 屏幕/窗口变化后重新贴合整块屏幕
    // 窗口尺寸变化后按强制比例重排左右两栏（普通 3:2、最大化/全屏 1:1）
    positionOcrPopup(); // 右侧 OCR 浮层跟着窗口重新贴边
    QTimer::singleShot(0, this, [this] { applySplitRatio(); });
}

// 最大化/还原切换可能不改变控件尺寸，这里补一次比例重排
// 每日通知点「确 定」：唤起主窗口并进入「录入 → 数量录入」
void MainWindow::openQuantityEntry()
{
    if (isMinimized())
        showNormal();
    show();
    raise();
    activateWindow();

    // 未登录时复用录入页的验证流程，doLogin 里按目标页 4 切到数量录入 Tab
    if (m_currentUser.isEmpty()) {
        m_pwdTargetPage = 4;
        m_pwdTitle->setText(QStringLiteral("录入验证"));
        restoreLoginCredentials();
        m_pwdError->clear();
        m_pwdOverlay->showOverlay();
        m_userEdit->setFocus();
        syncMenuButtons(m_stack->currentIndex());
        return;
    }

    m_entryPage->resetForm();
    navigateToPage(1, false);
    m_entryPage->switchToQuantityEntry();
}

void MainWindow::showDailyQtyNotify()
{
    if (m_notify) { // 同一天不叠加多个提醒
        m_notify->hide();
        m_notify->deleteLater();
    }
    DataEntryNotify::Options opt;
    opt.title = QStringLiteral("数据录入通知");
    opt.text = QStringLiteral("是否录入微信群内最新每日数量？");
    opt.tip = QStringLiteral("点击「确 定」直接进入数量录入窗口");
    opt.showCancel = true;
    // 顶层独立窗口：主窗口隐藏到后台时通知依然能弹出
    DataEntryNotify *notify = new DataEntryNotify(opt, nullptr);
    m_notify = notify;
    connect(notify, &DataEntryNotify::accepted,
            this, &MainWindow::openQuantityEntry);
    notify->showAtBottomRight();
}

void MainWindow::checkDailyQtyNotify()
{
    const QDateTime now = QDateTime::currentDateTime();
    const QDateTime prev = m_lastNotifyCheck;
    m_lastNotifyCheck = now;

    QSettings s;
    if (!s.value(AutoStart::notifyEnabledKey(), false).toBool())
        return;
    if (!prev.isValid())
        return;

    const QTime target = AutoStart::configuredNotifyTime();
    QDateTime due = now;
    due.setTime(target);
    // 只在「上次检查还在设定时刻之前、本次已到或超过设定时刻」时提醒：
    // 启动晚于设定时刻不再补弹（这就是以前每次重开程序都弹通知的原因），
    // 系统睡眠后恢复检查仍能补上当次提醒。
    if (!(prev < due && now >= due))
        return;

    // 按「日期 + 设定时刻」去重：改了提醒时间，当天仍可按新时刻再提醒一次
    const QString stamp = now.date().toString(Qt::ISODate) + QStringLiteral(" ")
                        + target.toString(QStringLiteral("HH:mm"));
    if (s.value(AutoStart::notifyStampKey()).toString() == stamp)
        return;

    s.setValue(AutoStart::notifyStampKey(), stamp);
    s.sync();
    showDailyQtyNotify();
}

void MainWindow::checkTechPlanNotify()
{
    QSettings s;
    if (!s.value(AutoStart::techNotifyEnabledKey(), false).toBool())
        return;

    const QDateTime now = QDateTime::currentDateTime();
    const QTime target = AutoStart::configuredTechNotifyTime();
    if (now.time() < target)
        return;

    const QString stamp = now.date().toString(Qt::ISODate) + QStringLiteral(" ")
                        + target.toString(QStringLiteral("HH:mm"));
    if (s.value(AutoStart::techNotifyStampKey()).toString() == stamp)
        return;

    const QJsonArray plans = DatabaseManager::instance().techQuery(
        QStringLiteral("list_due_plans"), QJsonObject(), nullptr);
    const QJsonArray issues = DatabaseManager::instance().techQuery(
        QStringLiteral("list_due_issues"), QJsonObject(), nullptr);
    if (plans.isEmpty() && issues.isEmpty())
        return;

    s.setValue(AutoStart::techNotifyStampKey(), stamp);
    s.sync();

    DataEntryNotify::Options opt;
    opt.title = QStringLiteral("技术计划提醒");
    opt.text = QStringLiteral("有 %1 个到期/逾期计划节点，%2 个到期/逾期项目问题")
                   .arg(plans.size()).arg(issues.size());
    opt.tip = QStringLiteral("点击「确 定」打开技术板块，点击「取 消」本次不处理");
    DataEntryNotify *notify = new DataEntryNotify(opt, nullptr);
    connect(notify, &DataEntryNotify::accepted, this, [this] {
        navigateToPage(8, false);
        if (m_techPage)
            m_techPage->onPageShown();
    });
    connect(notify, &DataEntryNotify::accepted, notify, &QObject::deleteLater);
    connect(notify, &DataEntryNotify::rejected, notify, &QObject::deleteLater);
    notify->showAtBottomRight();
}

// 右下角更新通知：确认后走「检查更新」弹窗（可下载并安装）
void MainWindow::showUpdateNotify(const UpdateInfo &info)
{
    if (m_updateNotify) {
        m_updateNotify->hide();
        m_updateNotify->deleteLater();
    }
    DataEntryNotify::Options opt;
    opt.title = QStringLiteral("更新通知");
    // 更新通知同时展示 PC 端与网页端更新日志（各截取一段，完整内容在检查更新弹窗里）
    auto briefLog = [](const QString &src) {
        QString s = src.trimmed();
        s.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        s.replace(QStringLiteral("\n\n"), QStringLiteral("\n"));
        if (s.size() > 100)
            s = s.left(100) + QStringLiteral("…");
        return s;
    };
    const QString pcLog = briefLog(info.changeLog);
    const QString webLog = briefLog(info.webChangeLog);
    QStringList logs;
    if (!pcLog.isEmpty()) logs.append(QStringLiteral("PC 端：%1").arg(pcLog));
    if (!webLog.isEmpty()) logs.append(QStringLiteral("网页端：%1").arg(webLog));
    const QString logText = logs.join(QStringLiteral("\n"));
    opt.text = logText.isEmpty()
        ? QStringLiteral("服务器有新版本 %1，是否更新？").arg(info.version)
        : QStringLiteral("服务器有新版本 %1，是否更新？\n更新内容：\n%2")
              .arg(info.version, logText);
    opt.tip = logText.isEmpty()
        ? QStringLiteral("点击「确 定」打开更新窗口，可下载并立即安装")
        : QStringLiteral("点击「确 定」查看完整更新日志并下载安装");
    opt.showCancel = true;
    DataEntryNotify *notify = new DataEntryNotify(opt, nullptr);
    m_updateNotify = notify;
    connect(notify, &DataEntryNotify::accepted, this, [this] {
        UpdateDialog::checkForUpdate(this);
    });
    notify->showAtBottomRight();
}

void MainWindow::checkUpdateNotify()
{
    const QDateTime now = QDateTime::currentDateTime();
    const QDateTime prev = m_lastUpdateCheck;
    m_lastUpdateCheck = now;

    QSettings s;
    if (!s.value(AutoStart::updateEnabledKey(), false).toBool())
        return;
    if (!prev.isValid())
        return;

    const QTime target = AutoStart::configuredUpdateTime();
    QDateTime due = now;
    due.setTime(target);
    // 与录入提醒同一策略：只在刚跨过设定时刻时检查，启动晚于该时刻不补弹
    if (!(prev < due && now >= due))
        return;

    const QString stamp = now.date().toString(Qt::ISODate) + QStringLiteral(" ")
                        + target.toString(QStringLiteral("HH:mm"));
    if (s.value(AutoStart::updateStampKey()).toString() == stamp)
        return;
    s.setValue(AutoStart::updateStampKey(), stamp);
    s.sync();

    // 服务器/客户端都走同一查询接口；查询失败（离线）静默跳过，不打扰用户
    QString err;
    const UpdateInfo info = UpdateManager::instance().checkUpdate(&err, PackageKind::Pc);
    if (!err.isEmpty() || !info.available)
        return;
    // 自动通知只在服务器版本日期严格晚于本机时提醒：
    // 同日重编译不打扰，服务器上残留的旧包也不能误报为新版本。
    // 手动「检查更新」仍用构建戳判断，版本相同也允许「覆盖更新」重装。
    if (!isNewerVersionDate(info.version, UpdateManager::instance().localVersion()))
        return;
    showUpdateNotify(info);
}

void MainWindow::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange)
        QTimer::singleShot(0, this, [this] { applySplitRatio(); positionOcrPopup(); });
}

void MainWindow::applyStyle()
{
    qApp->setStyleSheet(QStringLiteral(R"(
QWidget { background:#2B3046; color:#ffffff; font-size:14px; }
/* 标题栏与表格表头同色（QHeaderView::section 的 #22293C），
   比主体 #2B3046 更深，和网页端 header/body 一样形成上下层次 */
#titleBar { background:#22293C; }
/* 标题栏内的子控件保持透明，避免全局 QWidget 背景盖住深色标题栏 */
#titleBar QWidget { background:transparent; }
/* 菜单栏下方浅灰细线：所有页面共用 */
#titleLine { background:rgba(255,255,255,0.08); border:none; }
/* 标题栏右侧信息列：登录状态 / 服务器地址 / 版本号
   三行统一字号与颜色（登录标签的灰色），悬停/点击可操作项变绿 */
#titleInfo { background:transparent; color:#9FB0C9; font-size:13px; padding:0 8px; }
#titleInfo:hover { color:#43CF7C; }
#appTitle { color:white; font-size:25px; }
#menuBtn { color:white; font-size:17px; border-radius:0px; background:transparent; border:none; }
#menuBtn:checked { color:#1a67c0; background:#273d64; border-bottom:1px solid #1673db; }
/* 二级菜单栏：图纸/线束的业务子页，btn 复用 #catTab 原生风格 */
/* 二级菜单栏：背景使用标题菜单栏的深色 #22293C，下方统一分隔线 */
#subBarStack { background:#22293C;
               border-top:1px solid rgba(255,255,255,0.08);
               border-bottom:1px solid rgba(255,255,255,0.12); }
#subWireBar, #subDrawingBar { background:#22293C; }
#btnMin,#btnMax,#btnClose { background:transparent; border:none; color:#cfd3e0; border-radius:4px; }
#btnMin:hover,#btnMax:hover { background:rgba(255,255,255,0.12); }
#btnClose:hover { background:#E8463A; color:#fff; }
#catBar { background:#2B3046; border-top:1px solid rgba(255,255,255,0.08); }
/* 二级菜单：淡蓝底 + 底部蓝线（一级菜单保持蓝色选中不变） */
#catTab { background:transparent; border:none; color:rgba(255,255,255,.62); font-size:16px;
          padding:10px 22px; border-radius:0px; }
#catTab:hover:!checked { color:#7FB6F5; }
#catTab:checked { color:#DCEAFF; background:rgba(45,127,224,.16); border-bottom:2px solid #3B8CE8; }

/* 三级菜单：淡蓝底 + 底部蓝线 */
QTabWidget::pane { border:none; background:transparent; }
QTabBar::tab { background:transparent; color:rgba(255,255,255,.60); font-size:16px;
               padding:10px 26px; border:none; }
QTabBar::tab:hover:!selected { color:#7FB6F5; }
QTabBar::tab:selected { color:#DCEAFF; background:rgba(45,127,224,.12);
                        border-bottom:2px solid #3B8CE8; }
/* 工具页/设置页的二级菜单：整条深色背景 + 与内容区之间的横线 */
#darkMenuTabs { background:#22293C; border:none; }
#darkMenuTabs QTabBar { background:#22293C; border:none; }
#darkMenuTabs QTabBar::tab { background:#22293C; color:#AFC0D8; }
#darkMenuTabs QTabBar::tab:selected { color:#DCEAFF; background:rgba(45,127,224,.16);
                                       border-bottom:2px solid #3B8CE8; }
#darkMenuTabs::pane { border:none; border-top:1px solid rgba(255,255,255,.12); background:transparent; }
#darkMenuTabs QStackedWidget { background:#2B3046; }
/* 三级/四级菜单：绿色选中（一级、二级仍保持蓝色） */
#catTab3 { background:transparent; border:none; color:rgba(255,255,255,.62); font-size:16px;
           padding:10px 22px; border-radius:0px; }
#catTab3:hover:!checked { color:#7FE8A8; }
#catTab3:checked { color:#DFFFEA; background:rgba(67,207,124,.16); border-bottom:2px solid #43CF7C; }
QTabWidget#techInnerTabs QTabBar::tab:hover:!selected { color:#7FE8A8; }
QTabWidget#techInnerTabs QTabBar::tab:selected { color:#DFFFEA; background:rgba(67,207,124,.14);
                                                 border-bottom:2px solid #43CF7C; }
#darkMenuTabsGreen { background:#22293C; border:none; }
#darkMenuTabsGreen QTabBar { background:#22293C; border:none; }
#darkMenuTabsGreen QTabBar::tab { background:#22293C; color:#AFC0D8; }
#darkMenuTabsGreen QTabBar::tab:hover:!selected { color:#7FE8A8; }
#darkMenuTabsGreen QTabBar::tab:selected { color:#DFFFEA; background:rgba(67,207,124,.16);
                                           border-bottom:2px solid #43CF7C; }
#darkMenuTabsGreen::pane { border:none; border-top:1px solid rgba(255,255,255,.12); background:transparent; }
/* 主界面顶部细线已由共用 #titleLine 提供，这里不再重复描边 */
#toolBar { background:#2B3046; }
QLineEdit { background:#22293C; border:1px solid #4A5468;
            border-radius:8px; padding:6px 10px; color:#fff; }
QLineEdit:focus { border:1px solid #43CF7C; }
/* 输入框内的一键清除按钮：透明底，避免深色主题下出现方块背景 */
QLineEdit QToolButton { background:transparent; border:none; padding:2px;
                        border-radius:10px; }
QLineEdit QToolButton:hover { background:rgba(255,82,82,0.16); }
QLineEdit QToolButton:pressed { background:rgba(255,82,82,0.30); }
QPushButton#btnSearch, #btnEntry { background:#43CF7C; color:#0B1F14; border:none;
            border-radius:8px; padding:7px 18px; font-weight:bold; }
QPushButton#btnSearch:hover, #btnEntry:hover { background:#5CE0A0; }
QPushButton#btnEntry:disabled { background:rgba(67,207,124,0.3); color:rgba(11,31,20,0.5); }
#btnDanger { background:#E06C75; color:#ffffff; border:none;
            border-radius:8px; padding:7px 18px; font-weight:bold; }
#btnDanger:hover { background:#C9606A; }
#btnDanger:pressed { background:#B05560; }
/* 与 btnEntry:disabled 对齐：选中规则被清空时，禁用/删除按钮也要明显变灰 */
#btnDanger:disabled { background:rgba(224,108,117,0.28); color:rgba(255,255,255,0.45); }
#pwdError { background:transparent; color:#E06C75; font-size:12px; }
/* 检查更新卡片中的状态/提示文字（与登录卡的深色卡片配套） */
#updateStatus { background:transparent; color:rgba(255,255,255,0.78); font-size:13px; }
#btnGhost { background:transparent; border:1px solid #4A5468;
            color:rgba(255,255,255,0.85); border-radius:8px; padding:7px 18px; }
QComboBox { background:#22293C; border:1px solid #4A5468;
            border-radius:8px; padding:5px 10px; color:#fff; }
QComboBox:focus { border:1px solid #43CF7C; }
QComboBox::drop-down { subcontrol-origin:padding; subcontrol-position:center right;
            width:24px; border:none; }
QComboBox::down-arrow { image:url(:/image/arrow_down.svg); width:10px; height:10px;
            margin-right:8px; }
QComboBox QAbstractItemView { background:#22293C; color:#fff; }
#productTable { background:#2B3046; gridline-color:rgba(255,255,255,0.08);
            border:none; color:rgba(255,255,255,0.85); font-size:13px; }
QGroupBox { border:1px solid #4A5468; border-radius:10px;
            margin-top:18px; padding-top:8px; }
QGroupBox::title { subcontrol-origin:margin; subcontrol-position:top left;
            left:12px; padding:0 8px; color:rgba(255,255,255,0.8); }
QDateEdit { background:#22293C; border:1px solid #4A5468;
            border-radius:8px; padding:6px 10px; color:#fff; }
QDateEdit::drop-down { subcontrol-origin:padding; subcontrol-position:center right;
            width:24px; border:none; }
QDateEdit::down-arrow { image:url(:/image/arrow_down.svg); width:10px; height:10px;
            margin-right:8px; }
QHeaderView::section { background:#22293C; color:rgba(255,255,255,0.55);
            border:none; border-bottom:1px solid rgba(255,255,255,0.1);
            padding:4px 6px; font-size:12px; }
#productTable::item:selected { background:rgba(67,207,124,0.18); color:#fff; }
#chip { background:transparent; border:1px solid #4A5468;
        color:rgba(255,255,255,0.7); border-radius:10px; padding:4px 14px; }
#chip:checked { background:#43CF7C; color:#0B1F14; border-color:#43CF7C; font-weight:bold; }
#preview { background:#22293C; border:1px dashed #4A5468;
           border-radius:8px; color:rgba(255,255,255,0.5); }
#previewInfo { color:rgba(255,255,255,0.5); font-size:12px; }
/* 上传/下载安装包进度条 */
QProgressBar { background:#22293C; border:1px solid #4A5468; border-radius:6px;
               height:18px; text-align:center; color:#ffffff; }
QProgressBar::chunk { background:#43CF7C; border-radius:5px; }
#dtypeLabel { color:#cfd3e0; font-size:13px; }
#detailBlk { background:#22293C; border:1px solid #4A5468;
             border-radius:8px; color:rgba(255,255,255,0.85); padding:6px; }
/* 「更多图纸」：标题在框内，与备注/更改记录同款；列表透明融入外框 */
#detailTitle { background:transparent; color:#8a90a6; font-size:12px; font-weight:bold; }
#moreList { background:transparent; border:none; padding:0; }
#moreList::item { color:rgba(255,255,255,0.85); }
#moreList::item:selected { background:rgba(67,207,124,0.18); color:#fff; border-radius:6px; }
/* 设置页「手机同步」（仅服务器主机）：信息分组与传输日志统一绿色边框 */
#infoBlock { background:#22293C; border:1px solid #43CF7C;
             border-radius:8px; padding:2px; }
#logPhone { background:#22293C; border:1px solid #43CF7C;
            border-radius:8px; color:rgba(255,255,255,0.85); padding:6px; }
QSplitter::handle { background:rgba(255,255,255,0.08); width:2px; }

/* 滚动条：细、无箭头、深色，表格/日志/预览统一（默认样式在深色界面里又粗又突兀） */
QScrollBar:vertical { background:transparent; width:9px; margin:0px; border:none; }
QScrollBar::handle:vertical { background:rgba(255,255,255,0.20);
            border-radius:4px; min-height:28px; }
QScrollBar::handle:vertical:hover { background:rgba(67,207,124,0.55); }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0px; background:transparent; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background:transparent; }
QScrollBar:horizontal { background:transparent; height:9px; margin:0px; border:none; }
QScrollBar::handle:horizontal { background:rgba(255,255,255,0.20);
            border-radius:4px; min-width:28px; }
QScrollBar::handle:horizontal:hover { background:rgba(67,207,124,0.55); }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width:0px; background:transparent; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background:transparent; }

/* 右键菜单：鼠标悬停/选中项变绿色 */
QMenu { background:#22293C; border:1px solid #4A5468; border-radius:8px;
        padding:4px; color:rgba(255,255,255,0.9); }
QMenu::item { background:transparent; padding:6px 26px 6px 18px; border-radius:6px; }
QMenu::item:selected { background:#1E3B2C; color:#43CF7C; }
QMenu::separator { height:1px; background:rgba(255,255,255,0.10); margin:5px 10px; }

/* 工具页「关于」tab 的信息卡片；#aboutOverlay 保留兼容，实际遮罩统一由 OverlayMask 绘制 */
#aboutOverlay { background:rgba(0,0,0,179); }
#aboutCard { background:#22293C; border:1px solid rgba(255,255,255,0.14); border-radius:14px; }
#aboutCard QLabel { background:transparent; }
#aboutCard QScrollArea, #aboutCard QScrollArea > QWidget > QWidget { background:transparent; }
#aboutTitle { color:#ffffff; font-size:23px; font-weight:bold; }
#aboutInfo { color:rgba(255,255,255,0.9); font-size:15px; line-height:1.75; }
#aboutTechTitle { color:#43CF7C; font-size:17px; font-weight:bold; }
#aboutGroup { color:rgba(255,255,255,0.62); font-size:13px; font-weight:bold; }
#aboutTech { color:rgba(255,255,255,0.92); font-size:15px; line-height:1.85; }
#aboutLine { background:rgba(255,255,255,0.14); border:none; }
)"));
}
