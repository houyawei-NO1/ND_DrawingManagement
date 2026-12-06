#include "techpage.h"
#include "db/databasemanager.h"
#include "model/product.h"
#include "ndmessagebox.h"
#include "overlaymask.h"
#include "util/xlsreader.h"

#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QTabWidget>
#include <QTableWidget>
#include <QListWidget>
#include <QHeaderView>
#include <QAbstractItemView>
#include <QPushButton>
#include <QLineEdit>
#include <QLabel>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QFormLayout>
#include <QDialog>
#include <QEventLoop>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QDateEdit>
#include <QSpinBox>
#include <QComboBox>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QTextBrowser>
#include <QTextDocument>
#include <QMimeData>
#include <QImage>
#include <QImageReader>
#include <QBuffer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QDate>
#include <QDateTime>
#include <QInputDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMap>
#include <QDesktopServices>
#include <QProcess>
#include <QSplitter>
#include <QScrollArea>
#include <QFrame>
#include <QSizePolicy>
#include <QStyledItemDelegate>
#include <QMenu>
#include <QAction>
#include <QPainter>
#include <QStyle>
#include <QFontMetrics>
#include <QScrollBar>
#include <QSet>
#include <QUrl>
#include <functional>

namespace {

// 超过两个月没有任何动态的项目自动进入「折叠」。
static const int kStaleProjectMonths = 2;

static QString techProjectGroup(const QJsonObject &project)
{
    // fold_state：0=自动，1=手动折叠，2=手动移出（覆盖自动归类）
    const int foldState = project.value(QStringLiteral("fold_state")).toInt();
    if (foldState == 1)
        return QStringLiteral("折叠");
    if (foldState == 2)
        return QString(); // 手动移出：覆盖「已完成 / 折叠」自动归类

    const QString status = project.value(QStringLiteral("status")).toString();
    if (status == QStringLiteral("完成") || project.value(QStringLiteral("progress")).toInt() >= 100)
        return QStringLiteral("已完成");

    QString stamp = project.value(QStringLiteral("updated_at")).toString();
    if (stamp.isEmpty())
        stamp = project.value(QStringLiteral("created_at")).toString();
    const QDateTime updated = QDateTime::fromString(stamp, Qt::ISODate);
    if (updated.isValid()
        && updated.date() < QDate::currentDate().addMonths(-kStaleProjectMonths))
        return QStringLiteral("折叠");
    return QString();
}

enum FieldType {
    FText,
    FMulti,
    FDate,
    FDateOptional,
    FDateEmpty,
    FCombo,
    FInt,
    FRich,
    FProducts,
    FProjectProduct,  // 项目落地专用：选产品后自动带出编码 / 名称+型号 / 型号
    FDocBom,          // 项目资料专用：选文件后自动带出名称和版本
    FPartDrawing      // 采购图纸专用：图纸文件选择 / 拖入 / 打开
    ,FAttachFile      // 评审单等附件：文件选择 / 拖入 / 打开（任意格式）
};

struct FieldDef {
    QString key;
    QString label;
    FieldType type;
    QString def;
    QStringList options;
};

QString techDialogStyle()
{
    return QStringLiteral(
        "QWidget#techEditMask{background:transparent;color:#E6EDF5;font-size:14px;}"
        "QWidget#techDialogTitleBar{background:rgba(34,41,60,0.94);border-bottom:1px solid #34405A;"
        "border-top-left-radius:14px;border-top-right-radius:14px;}"
        "QLabel#techDialogTitle{color:#D6DEEC;font-size:16px;font-weight:bold;"
        "background:transparent;padding-left:12px;}"
        "QLabel#techDialogHint{color:#8FA0BC;font-size:11px;background:transparent;padding-left:12px;}"
        "QPushButton#techDialogClose{background:transparent;color:#9FB0C9;border:none;"
        "font-size:22px;padding:0 12px;}"
        "QPushButton#techDialogClose:hover{color:#FFFFFF;}"
        "QWidget#techEditCard{background:rgba(35,43,63,0.94);border:1px solid #34405A;border-radius:14px;}"
        "QLabel#techFieldLabel{color:#B8C6DC;font-size:13px;font-weight:bold;background:transparent;}"
        "QLineEdit,QDateEdit,QSpinBox,QComboBox{background:#1B2233;border:1px solid #3A4660;"
        "border-radius:8px;padding:7px 10px;color:#FFFFFF;min-height:22px;"
        "selection-background-color:#2D7FE0;}"
        "QComboBox::drop-down{border:none;width:22px;}"
        "QPlainTextEdit,QTextEdit,QTextBrowser{background:#1B2233;border:1px solid #3A4660;"
        "border-radius:8px;color:#FFFFFF;padding:8px;selection-background-color:#2D7FE0;}"
        "QPushButton#btnEntry{background:#43CF7C;color:#0B1F14;border:none;border-radius:8px;"
        "padding:7px 18px;font-weight:bold;}"
        "QPushButton#btnEntry:hover{background:#5BE08F;}"
        "QPushButton#btnSearch,QPushButton#btnGhost{background:#2C344A;color:#FFFFFF;"
        "border:1px solid #4A5468;border-radius:8px;padding:7px 18px;}"
        "QPushButton#btnGhost:hover,QPushButton#btnSearch:hover{background:#38435E;}"
        "QPushButton#btnDanger{background:rgba(224,108,117,0.85);color:#FFFFFF;border:none;"
        "border-radius:8px;padding:7px 18px;}");
}

QString jsonText(const QJsonValue &v, const QString &def = QString())
{
    if (v.isUndefined() || v.isNull())
        return def;
    if (v.isBool())
        return v.toBool() ? QStringLiteral("是") : QStringLiteral("否");
    if (v.isDouble() || v.isString()) {
        const QString s = v.toString();
        return s.isEmpty() ? def : s;
    }
    return def;
}

QString dateText(const QJsonValue &v)
{
    const QString s = v.toString();
    const QDate d = QDate::fromString(s, Qt::ISODate);
    return d.isValid() ? d.toString(QStringLiteral("yyyy-MM-dd")) : QString();
}

// 技术板块富文本框：除剪贴板粘贴图片外，也支持把本机图片文件直接拖入，
// 图片统一转成 Base64 PNG 内嵌到 HTML，随记录保存。
class TechRichTextEdit : public QTextEdit
{
public:
    explicit TechRichTextEdit(QWidget *parent = nullptr) : QTextEdit(parent)
    {
        setAcceptDrops(true);
    }

protected:
    void insertFromMimeData(const QMimeData *source) override
    {
        if (source && source->hasImage()) {
            const QImage img = qvariant_cast<QImage>(source->imageData());
            if (!img.isNull()) {
                insertImage(img);
                return;
            }
        }
        QTextEdit::insertFromMimeData(source);
    }

    void dragEnterEvent(QDragEnterEvent *event) override
    {
        if (!imagePaths(event->mimeData()).isEmpty()) {
            event->acceptProposedAction();
            return;
        }
        QTextEdit::dragEnterEvent(event);
    }

    void dropEvent(QDropEvent *event) override
    {
        const QStringList paths = imagePaths(event->mimeData());
        if (!paths.isEmpty()) {
            for (const QString &path : paths) {
                QImageReader reader(path);
                const QImage img = reader.read();
                if (!img.isNull()) insertImage(img);
            }
            event->acceptProposedAction();
            return;
        }
        QTextEdit::dropEvent(event);
    }

private:
    void insertImage(const QImage &img)
    {
        QByteArray bytes;
        QBuffer buffer(&bytes);
        buffer.open(QIODevice::WriteOnly);
        img.save(&buffer, "PNG");
        insertHtml(QStringLiteral("<img src=\"data:image/png;base64,%1\">")
                       .arg(QString::fromLatin1(bytes.toBase64())));
    }

    static QStringList imagePaths(const QMimeData *mime)
    {
        QStringList paths;
        if (!mime || !mime->hasUrls()) return paths;
        for (const QUrl &url : mime->urls()) {
            const QString path = url.toLocalFile();
            if (path.isEmpty() || !QFileInfo::exists(path)) continue;
            const QString suffix = QFileInfo(path).suffix().toLower();
            if (suffix == QLatin1String("png") || suffix == QLatin1String("jpg")
                || suffix == QLatin1String("jpeg") || suffix == QLatin1String("gif")
                || suffix == QLatin1String("bmp") || suffix == QLatin1String("tif")
                || suffix == QLatin1String("tiff") || suffix == QLatin1String("webp"))
                paths << path;
        }
        return paths;
    }
};

static const int TechProjectGroupRole = Qt::UserRole + 5;
static const int TechProjectGroupCountRole = Qt::UserRole + 6;
static const int TechProjectGroupExpandedRole = Qt::UserRole + 7;
static const int TechProjectHasPlansRole = Qt::UserRole + 8;

class TechProjectDelegate : public QStyledItemDelegate
{
public:
    explicit TechProjectDelegate(QObject *parent = nullptr) : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const override
    {
        if (!index.data(TechProjectGroupRole).toString().isEmpty())
            return QSize(230, 30);
        return QSize(230, 58);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const QRect rect = option.rect.adjusted(3, 2, -3, -2);
        const bool selected = option.state & QStyle::State_Selected;
        const bool hovered = option.state & QStyle::State_MouseOver;

        const QString group = index.data(TechProjectGroupRole).toString();
        if (!group.isEmpty()) {
            const QRect gr = option.rect.adjusted(3, 1, -3, -1);
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing, true);
            painter->setPen(QPen(QColor(QStringLiteral("#2C344A")), 1));
            painter->setBrush(QColor(hovered ? QStringLiteral("#253049")
                                             : QStringLiteral("#20283A")));
            painter->drawRoundedRect(gr, 6, 6);
            QFont f = option.font;
            f.setPointSize(9);
            f.setBold(true);
            painter->setFont(f);
            painter->setPen(QColor(QStringLiteral("#9FB0C9")));
            const bool expanded = index.data(TechProjectGroupExpandedRole).toBool();
            const QString label = QStringLiteral("%1  %2（%3）")
                .arg(expanded ? QStringLiteral("▾") : QStringLiteral("▸"), group)
                .arg(index.data(TechProjectGroupCountRole).toInt());
            const int textW = gr.width() - 20;
            painter->drawText(gr.adjusted(10, 0, -10, 0), Qt::AlignLeft | Qt::AlignVCenter,
                              QFontMetrics(f).elidedText(label, Qt::ElideRight, textW));
            painter->restore();
            return;
        }

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(QPen(selected ? QColor(QStringLiteral("#43CF7C"))
                                       : QColor(QStringLiteral("#2C344A")),
                             selected ? 2 : 1));
        painter->setBrush(QColor(selected ? QStringLiteral("#2C344A")
                                          : (hovered ? QStringLiteral("#263048")
                                                     : QStringLiteral("#1F2637"))));
        painter->drawRoundedRect(rect, 8, 8);

        const QString priority = index.data(Qt::UserRole + 1).toString();
        QColor dot(QStringLiteral("#67C7A0"));
        if (priority == QStringLiteral("紧急")) dot = QColor(QStringLiteral("#FF8A8A"));
        else if (priority == QStringLiteral("高")) dot = QColor(QStringLiteral("#E5C07B"));
        else if (priority == QStringLiteral("低")) dot = QColor(QStringLiteral("#8B98B0"));
        else if (priority == QStringLiteral("完成")) dot = QColor(QStringLiteral("#43CF7C"));
        painter->setPen(Qt::NoPen);
        painter->setBrush(dot);
        painter->drawEllipse(QRect(rect.x() + 12, rect.y() + 16, 8, 8));

        const QString name = index.data(Qt::UserRole + 2).toString();
        const QString status = index.data(Qt::UserRole + 3).toString();
        const int progress = index.data(Qt::UserRole + 4).toInt();
        const bool hasPlans = index.data(TechProjectHasPlansRole).toBool();
        const int textX = rect.x() + 28;
        const int textW = rect.width() - 36;

        QFont nameFont = option.font;
        nameFont.setBold(true);
        nameFont.setPointSize(10);
        painter->setFont(nameFont);
        painter->setPen(QColor(QStringLiteral("#E8EEF9")));
        painter->drawText(QRect(textX, rect.y() + 8, textW, 20),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          QFontMetrics(nameFont).elidedText(name, Qt::ElideRight, textW));

        QFont smallFont = option.font;
        smallFont.setPointSize(9);
        painter->setFont(smallFont);
        painter->setPen(QColor(QStringLiteral("#9AA7C0")));
        const QString statusText = status.isEmpty() ? QStringLiteral("未设置状态") : status;
        const QString second = hasPlans
            ? QStringLiteral("%1　进度 %2%").arg(statusText).arg(progress)
            : statusText;
        painter->drawText(QRect(textX, rect.y() + 28, textW, 18),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          QFontMetrics(smallFont).elidedText(second, Qt::ElideRight, textW));
        painter->restore();
    }
};

QJsonObject chooseProducts(QWidget *parent, const QJsonObject &initial)
{
    QDialog dlg(parent);
    dlg.setWindowTitle(QStringLiteral("选择产品"));
    dlg.resize(720, 540);
    dlg.setStyleSheet(techDialogStyle());
    QVBoxLayout *root = new QVBoxLayout(&dlg);

    QHBoxLayout *filter = new QHBoxLayout();
    QLineEdit *edt = new QLineEdit(&dlg);
    edt->setPlaceholderText(QStringLiteral("输入型号 / 物料编码 / 名称搜索产品"));
    QPushButton *btnSearch = new QPushButton(QStringLiteral("搜索"), &dlg);
    btnSearch->setObjectName(QStringLiteral("btnSearch"));
    filter->addWidget(edt, 1);
    filter->addWidget(btnSearch);
    root->addLayout(filter);

    QTableWidget *table = new QTableWidget(0, 3, &dlg);
    table->setObjectName(QStringLiteral("productTable"));
    table->setHorizontalHeaderLabels({QStringLiteral("型号"), QStringLiteral("名称"),
                                      QStringLiteral("物料编码")});
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    root->addWidget(table, 1);

    const QJsonArray savedIds = initial.value(QStringLiteral("product_ids")).toArray();
    QList<int> selected;
    for (const QJsonValue &v : savedIds)
        if (!selected.contains(v.toInt())) selected.append(v.toInt());

    QLabel *label = new QLabel(&dlg);
    label->setWordWrap(true);
    auto refreshLabel = [&] {
        QStringList names;
        for (int id : selected) {
            const Product p = DatabaseManager::instance().productById(id);
            names << (p.model.isEmpty() ? p.name : p.model);
        }
        label->setText(QStringLiteral("已选产品：%1")
                           .arg(names.isEmpty() ? QStringLiteral("（未选择）") : names.join(QStringLiteral("、"))));
    };
    refreshLabel();
    root->addWidget(label);

    auto search = [&] {
        const QList<Product> products = DatabaseManager::instance().searchProducts(
            QString(), edt->text().trimmed(), -1);
        table->setRowCount(products.size());
        for (int i = 0; i < products.size(); ++i) {
            const Product &p = products.at(i);
            table->setItem(i, 0, new QTableWidgetItem(p.model));
            table->setItem(i, 1, new QTableWidgetItem(p.name));
            table->setItem(i, 2, new QTableWidgetItem(p.materialCode));
            table->item(i, 0)->setData(Qt::UserRole, p.id);
            if (selected.contains(p.id))
                table->selectRow(i);
        }
    };
    QObject::connect(btnSearch, &QPushButton::clicked, &dlg, [&](bool) { search(); });
    QObject::connect(edt, &QLineEdit::returnPressed, &dlg, [&] { search(); });
    QObject::connect(table, &QTableWidget::itemSelectionChanged, &dlg, [&] {
        selected.clear();
        const auto indexes = table->selectionModel()->selectedRows();
        for (const QModelIndex &idx : indexes) {
            const int id = table->item(idx.row(), 0)->data(Qt::UserRole).toInt();
            if (id > 0 && !selected.contains(id)) selected.append(id);
        }
        refreshLabel();
    });
    search();

    QHBoxLayout *btns = new QHBoxLayout();
    btns->addStretch();
    QPushButton *cancel = new QPushButton(QStringLiteral("取消"), &dlg);
    cancel->setObjectName(QStringLiteral("btnGhost"));
    QPushButton *ok = new QPushButton(QStringLiteral("确定"), &dlg);
    ok->setObjectName(QStringLiteral("btnEntry"));
    btns->addWidget(cancel);
    btns->addWidget(ok);
    root->addLayout(btns);
    QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
    QObject::connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
    if (dlg.exec() != QDialog::Accepted)
        return QJsonObject();

    QJsonArray ids;
    QStringList texts;
    for (int id : selected) {
        ids.append(id);
        const Product p = DatabaseManager::instance().productById(id);
        texts << (p.model.isEmpty() ? p.name : p.model);
    }
    QJsonObject out;
    out[QStringLiteral("product_ids")] = ids;
    out[QStringLiteral("product_text")] = texts.join(QStringLiteral(" / "));
    return out;
}

// 技术板块新增/修改弹窗：默认沿用工程统一的全屏黑色半透明遮罩；
// 项目落地相关弹窗使用普通模态窗口，避免遮罩拦截文件拖放。
class TechEditDialog : public OverlayMask
{
public:
    explicit TechEditDialog(QWidget *parent, bool plain = false)
        : OverlayMask(parent ? parent->window() : nullptr), m_plain(plain)
    {
        setObjectName(QStringLiteral("techEditMask"));
        setFocusPolicy(Qt::StrongFocus);
        if (m_plain) {
            setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
            setAttribute(Qt::WA_TranslucentBackground, true);
            setAttribute(Qt::WA_StyledBackground, true);
        } else {
            enableOverlay();
        }
        setStyleSheet(techDialogStyle());

        QVBoxLayout *outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->setSpacing(0);

        m_card = new QWidget(this);
        m_card->setObjectName(QStringLiteral("techEditCard"));
        m_card->setFixedWidth(820);
        if (QScreen *screen = QApplication::primaryScreen())
            m_card->setMaximumHeight(screen->availableGeometry().height() - 60);
        m_cardLay = new QVBoxLayout(m_card);
        m_cardLay->setContentsMargins(0, 0, 0, 0);
        m_cardLay->setSpacing(0);
        outer->addWidget(m_card, 0, Qt::AlignCenter);

        installEventFilter(this);
    }

    QWidget *card() const { return m_card; }
    QVBoxLayout *cardLayout() const { return m_cardLay; }

    bool execOverlay()
    {
        showOverlay();
        setFocus();
        QEventLoop loop;
        m_loop = &loop;
        loop.exec();
        m_loop = nullptr;
        return m_ok;
    }

    bool execPlain()
    {
        setWindowModality(Qt::ApplicationModal);
        adjustSize();
        QRect host;
        if (QWidget *w = parentWidget())
            host = w->geometry();
        if (host.isEmpty()) {
            if (QScreen *screen = QApplication::primaryScreen())
                host = screen->availableGeometry();
        }
        QRect g = rect();
        g.moveCenter(host.center());
        move(g.topLeft());
        show();
        raise();
        activateWindow();
        setFocus();
        QEventLoop loop;
        m_loop = &loop;
        loop.exec();
        m_loop = nullptr;
        return m_ok;
    }

    void finish(bool ok)
    {
        m_ok = ok;
        hide();
        if (m_loop)
            m_loop->quit();
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (!m_plain && watched == this && event->type() == QEvent::MouseButtonRelease) {
            auto *me = static_cast<QMouseEvent *>(event);
            if (!m_card || !m_card->geometry().contains(me->pos())) {
                finish(false);
                return true;
            }
        }
        return OverlayMask::eventFilter(watched, event);
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Escape)
            finish(false);
        else
            OverlayMask::keyPressEvent(event);
    }

private:
    QWidget *m_card = nullptr;
    QVBoxLayout *m_cardLay = nullptr;
    QEventLoop *m_loop = nullptr;
    bool m_plain = false;
    bool m_ok = false;
};

// 项目资料 / 采购图纸共用的文件行：路径框 + 拖入提示 + 选择按钮（图纸另有打开按钮），
// 布局与「下线任务 → 下线表导入」保持一致，整行接受本机文件拖入。
class TechFileDropField : public QWidget
{
public:
    using PathHandler = std::function<void(const QString &)>;
    using OpenHandler = std::function<void()>;

    explicit TechFileDropField(QWidget *parent, const QString &placeholder,
                               const QString &filter, bool withOpen)
        : QWidget(parent), m_filter(filter)
    {
        setObjectName(QStringLiteral("techFileDropField"));
        setAcceptDrops(true);
        setAttribute(Qt::WA_StyledBackground, true);

        QHBoxLayout *lay = new QHBoxLayout(this);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(6);
        m_edit = new QLineEdit(this);
        m_edit->setReadOnly(true);
        m_edit->setAcceptDrops(false);
        m_edit->setPlaceholderText(placeholder);
        lay->addWidget(m_edit, 1);

        m_hint = new QLabel(QStringLiteral("支持文件拖入"), this);
        m_hint->setObjectName(QStringLiteral("techDropHint"));
        m_hint->setAlignment(Qt::AlignCenter);
        m_hint->setFixedSize(160, 30);
        lay->addWidget(m_hint);

        QPushButton *pick = new QPushButton(QStringLiteral("选择文件"), this);
        pick->setObjectName(QStringLiteral("btnEntry"));
        lay->addWidget(pick);
        connect(pick, &QPushButton::clicked, this, &TechFileDropField::chooseFile);
        if (withOpen) {
            QPushButton *open = new QPushButton(QStringLiteral("打开"), this);
            open->setObjectName(QStringLiteral("btnSearch"));
            lay->addWidget(open);
            connect(open, &QPushButton::clicked, this, &TechFileDropField::openFile);
        }
        applyHover(false);
    }

    QString path() const { return m_edit->text(); }
    void setPath(const QString &path) { m_edit->setText(path); }

    PathHandler onPathChanged;
    OpenHandler onOpenRequested;

protected:
    void dragEnterEvent(QDragEnterEvent *event) override
    {
        if (firstLocalFile(event->mimeData()).isEmpty()) return;
        applyHover(true);
        event->acceptProposedAction();
    }

    void dragLeaveEvent(QDragLeaveEvent *event) override
    {
        applyHover(false);
        QWidget::dragLeaveEvent(event);
    }

    void dropEvent(QDropEvent *event) override
    {
        applyHover(false);
        const QString path = firstLocalFile(event->mimeData());
        if (path.isEmpty()) return;
        applyPath(path);
        event->acceptProposedAction();
    }

private:
    static QString firstLocalFile(const QMimeData *mime)
    {
        if (!mime || !mime->hasUrls()) return QString();
        for (const QUrl &url : mime->urls()) {
            const QString path = url.toLocalFile();
            if (!path.isEmpty() && QFileInfo::exists(path)) return path;
        }
        return QString();
    }

    void chooseFile()
    {
        const QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("选择文件"), DatabaseManager::instance().storageRoot(), m_filter);
        applyPath(path);
    }

    void openFile()
    {
        if (onOpenRequested)
            onOpenRequested();
    }

    void applyPath(const QString &path)
    {
        if (path.isEmpty()) return;
        setPath(path);
        setProperty("srcPath", path);
        applyHover(false);
        if (onPathChanged) onPathChanged(path);
    }

    void applyHover(bool on)
    {
        const QString border = on ? QStringLiteral("#43CF7C") : QStringLiteral("#4A5468");
        const QString color = on ? QStringLiteral("#43CF7C")
                                 : QStringLiteral("rgba(255,255,255,0.5)");
        const QString bg = on ? QStringLiteral("rgba(67,207,124,0.06)")
                              : QStringLiteral("transparent");
        setStyleSheet(QStringLiteral(
            "#techFileDropField{border:1px dashed %1;border-radius:6px;background:%2;}"
            "#techDropHint{border:1px dashed %1;border-radius:6px;color:%3;"
            "background:rgba(0,0,0,0.15);padding:3px 16px;}")
            .arg(border, bg, color));
    }

    QLineEdit *m_edit = nullptr;
    QLabel *m_hint = nullptr;
    QString m_filter;
};

QJsonObject showFieldsDialog(QWidget *parent, const QString &title,
                             const QList<FieldDef> &fields, const QJsonObject &initial,
                             bool plain = false)
{
    QJsonObject effective = initial;
    // 「负责人」新增时默认填当前登录账号；修改时仍以原值为准。
    if (effective.value(QStringLiteral("owner")).toString().isEmpty())
        effective[QStringLiteral("owner")] = DatabaseManager::instance().currentOperator();

    TechEditDialog dlg(parent, plain);
    QWidget *card = dlg.card();
    QVBoxLayout *root = dlg.cardLayout();

    QWidget *titleBar = new QWidget(card);
    titleBar->setObjectName(QStringLiteral("techDialogTitleBar"));
    titleBar->setFixedHeight(48);
    QHBoxLayout *th = new QHBoxLayout(titleBar);
    th->setContentsMargins(4, 3, 4, 3);
    QVBoxLayout *titleText = new QVBoxLayout();
    QLabel *tt = new QLabel(title, titleBar);
    tt->setObjectName(QStringLiteral("techDialogTitle"));
    QLabel *hint = new QLabel(QStringLiteral("内容支持粘贴图片；修改后点「保存」生效"), titleBar);
    hint->setObjectName(QStringLiteral("techDialogHint"));
    titleText->addWidget(tt);
    titleText->addWidget(hint);
    th->addLayout(titleText, 1);
    QPushButton *close = new QPushButton(QStringLiteral("×"), titleBar);
    close->setObjectName(QStringLiteral("techDialogClose"));
    close->setCursor(Qt::PointingHandCursor);
    close->setToolTip(QStringLiteral("关闭"));
    th->addWidget(close);
    QObject::connect(close, &QPushButton::clicked, &dlg, [&dlg] { dlg.finish(false); });
    root->addWidget(titleBar);

    QScrollArea *scroll = new QScrollArea(card);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setStyleSheet(QStringLiteral(
        "QScrollArea{background:transparent;border:none;}"
        "QScrollArea > QWidget{background:transparent;}"
        "QScrollArea > QWidget > QWidget{background:transparent;}"));
    scroll->viewport()->setAutoFillBackground(false);
    QWidget *formCard = new QWidget(scroll);
    QVBoxLayout *cardLay = new QVBoxLayout(formCard);
    cardLay->setContentsMargins(20, 16, 20, 16);
    QFormLayout *form = new QFormLayout();
    form->setHorizontalSpacing(20);
    form->setVerticalSpacing(12);
    cardLay->addLayout(form, 1);
    scroll->setWidget(formCard);
    root->addWidget(scroll, 1);

    QHash<QString, QWidget *> widgets;
    // 项目落地选产品：用产品库首条记录带出项目字段；名称+型号作为项目落地名。
    const auto applyProjectProduct = [&widgets](const QJsonArray &ids) {
        const auto setText = [&widgets](const QString &key, const QString &value) {
            if (QLineEdit *e = qobject_cast<QLineEdit *>(widgets.value(key)))
                e->setText(value);
        };
        if (ids.isEmpty()) {
            setText(QStringLiteral("project_code"), QString());
            setText(QStringLiteral("project_name"), QString());
            setText(QStringLiteral("product_model"), QString());
            return;
        }
        const Product p = DatabaseManager::instance().productById(ids.first().toInt());
        setText(QStringLiteral("project_code"), p.materialCode);
        setText(QStringLiteral("project_name"),
                p.name.isEmpty() ? p.model
                                 : (p.model.isEmpty() ? p.name : p.name + QStringLiteral(" ") + p.model));
        setText(QStringLiteral("product_model"), p.model);
    };
    // 项目资料选文件：资料名称直接取文件全名；资料版本默认填当前导入时间，可手动改。
    // 选择或拖入文件后由 TechFileDropField 回调这里，避免重复写文件对话框逻辑。
    const auto fillDocMeta = [&widgets](const QString &path) {
        if (path.isEmpty()) return;
        if (QLineEdit *e = qobject_cast<QLineEdit *>(widgets.value(QStringLiteral("doc_name"))))
            e->setText(QFileInfo(path).fileName());
        if (QLineEdit *e = qobject_cast<QLineEdit *>(widgets.value(QStringLiteral("doc_version"))))
            e->setText(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd")));
    };
    for (const FieldDef &f : fields) {
        QWidget *w = nullptr;
        const QJsonValue init = effective.value(f.key);
        if (f.type == FText) {
            QLineEdit *e = new QLineEdit(card);
            e->setText(jsonText(init, f.def));
            w = e;
        } else if (f.type == FMulti) {
            QPlainTextEdit *e = new QPlainTextEdit(card);
            e->setPlainText(jsonText(init, f.def));
            e->setMinimumHeight(90);
            w = e;
        } else if (f.type == FDate) {
            QDateEdit *e = new QDateEdit(card);
            e->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
            e->setCalendarPopup(true);
            const QString s = dateText(init);
            e->setDate(s.isEmpty() ? QDate::currentDate() : QDate::fromString(s, Qt::ISODate));
            w = e;
        } else if (f.type == FDateOptional || f.type == FDateEmpty) {
            QDateEdit *e = new QDateEdit(card);
            e->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
            e->setCalendarPopup(true);
            e->setMinimumDate(QDate(1900, 1, 1));
            e->setSpecialValueText(f.type == FDateEmpty ? QStringLiteral("未设置")
                                                        : QStringLiteral("立即确认"));
            const QString s = dateText(init);
            e->setDate(s.isEmpty() ? e->minimumDate() : QDate::fromString(s, Qt::ISODate));
            w = e;
        } else if (f.type == FCombo) {
            QComboBox *e = new QComboBox(card);
            e->addItems(f.options);
            const QString s = jsonText(init, f.def);
            const int idx = e->findText(s);
            if (idx >= 0) e->setCurrentIndex(idx);
            w = e;
        } else if (f.type == FInt) {
            QSpinBox *e = new QSpinBox(card);
            e->setRange(0, 100000000);
            e->setValue(init.toInt(f.def.toInt()));
            w = e;
        } else if (f.type == FRich) {
            TechRichTextEdit *e = new TechRichTextEdit(card);
            e->setHtml(jsonText(init, f.def));
            e->setMinimumHeight(150);
            w = e;
        } else if (f.type == FDocBom || f.type == FPartDrawing || f.type == FAttachFile) {
            const QString docFilter = QStringLiteral(
                "所有文件 (*.*);;PDF 文件 (*.pdf);;Excel 文件 (*.xls *.xlsx);;"
                "Word 文件 (*.doc *.docx);;图片文件 (*.png *.jpg *.jpeg *.gif *.bmp);;"
                "压缩包 (*.zip *.rar *.7z);;文本文件 (*.txt *.csv)");
            const QString drawingFilter = QStringLiteral(
                "图纸文件 (*.pdf *.dwg *.dxf *.png *.jpg *.jpeg *.bmp *.tif *.tiff);;"
                "所有文件 (*.*)");
            const bool isFileField = (f.type != FDocBom);
            auto *box = new TechFileDropField(
                card,
                f.type == FDocBom ? QStringLiteral("选择或拖入资料文件")
                                  : (f.type == FAttachFile ? QStringLiteral("选择或拖入附件文件（评审单扫描件 / 签字页等）")
                                                           : QStringLiteral("选择或拖入图纸文件")),
                f.type == FDocBom ? docFilter : drawingFilter,
                isFileField);
            const QString stored = jsonText(init, f.def);
            QString shown = stored;
            if (isFileField) {
                const QString displayName = initial.value(
                    f.type == FAttachFile ? QStringLiteral("attachment_name")
                                          : QStringLiteral("drawing_name")).toString();
                if (!displayName.isEmpty()) shown = displayName;
            }
            box->setPath(shown);
            if (f.type == FDocBom) {
                box->onPathChanged = fillDocMeta;
            } else {
                box->onOpenRequested = [box, stored, &dlg] {
                    QString target = box->path();
                    if (target.isEmpty() || !QFileInfo::exists(target)) {
                        target = stored;
                        if (!target.isEmpty() && !QDir::isAbsolutePath(target))
                            target = QDir::cleanPath(DatabaseManager::instance().storageRoot()
                                                     + QLatin1Char('/') + target);
                    }
                    if (target.isEmpty() || !QFileInfo::exists(target)) {
                        NdMessageBox::information(&dlg, QStringLiteral("提示"),
                            QStringLiteral("请先选择或拖入文件，或该文件已被移动。"));
                        return;
                    }
                    QDesktopServices::openUrl(QUrl::fromLocalFile(target));
                };
            }
            w = box;
        } else if (f.type == FProducts || f.type == FProjectProduct) {
            QWidget *box = new QWidget(card);
            QHBoxLayout *bl = new QHBoxLayout(box);
            bl->setContentsMargins(0, 0, 0, 0);
            QLabel *l = new QLabel(box);
            QPushButton *btn = new QPushButton(
                f.type == FProjectProduct ? QStringLiteral("选择图纸板块产品")
                                          : QStringLiteral("选择产品"), box);
            btn->setObjectName(QStringLiteral("btnSearch"));
            bl->addWidget(l, 1);
            bl->addWidget(btn);
            l->setText(jsonText(init, f.def));
            QJsonArray ids = initial.value(QStringLiteral("product_ids")).toArray();
            if (ids.isEmpty()) {
                // 数据库里可能存的是 JSON 字符串或逗号分隔文本，编辑时都要能还原选择。
                QString text = jsonText(initial.value(QStringLiteral("product_ids")));
                text.remove(QLatin1Char('[')).remove(QLatin1Char(']'));
                text.replace(QLatin1Char(';'), QLatin1Char(','))
                    .replace(QLatin1Char('/'), QLatin1Char(','));
                for (const QString &part : text.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                    bool ok = false;
                    const int id = part.trimmed().toInt(&ok);
                    if (ok && id > 0) ids.append(id);
                }
            }
            QList<int> idList;
            for (const QJsonValue &v : ids) idList.append(v.toInt());
            box->setProperty("productIds", QVariant::fromValue(idList));
            QObject::connect(btn, &QPushButton::clicked, &dlg,
                             [&, l, box, f, applyProjectProduct] {
                QJsonObject cur;
                cur[QStringLiteral("product_ids")] = box->property("productIds").toList().isEmpty()
                    ? QJsonArray() : QJsonArray::fromVariantList(box->property("productIds").toList());
                const QJsonObject r = chooseProducts(&dlg, cur);
                if (r.isEmpty()) return;
                const QJsonArray ids = r.value(QStringLiteral("product_ids")).toArray();
                box->setProperty("productIds", ids.toVariantList());
                l->setText(r.value(QStringLiteral("product_text")).toString());
                if (f.type == FProjectProduct) applyProjectProduct(ids);
            });
            w = box;
        }
        QLabel *lab = new QLabel(f.label, card);
        lab->setObjectName(QStringLiteral("techFieldLabel"));
        if (f.type == FRich || f.type == FMulti)
            lab->setAlignment(Qt::AlignTop);
        widgets.insert(f.key, w);
        form->addRow(lab, w);
    }
    cardLay->addStretch(1);

    QHBoxLayout *btns = new QHBoxLayout();
    btns->setContentsMargins(20, 0, 20, 14);
    btns->addStretch();
    QPushButton *cancel = new QPushButton(QStringLiteral("取消"), card);
    cancel->setObjectName(QStringLiteral("btnGhost"));
    QPushButton *ok = new QPushButton(QStringLiteral("保存"), card);
    ok->setObjectName(QStringLiteral("btnEntry"));
    ok->setDefault(true);
    btns->addWidget(cancel);
    btns->addWidget(ok);
    root->addLayout(btns);
    QObject::connect(cancel, &QPushButton::clicked, &dlg, [&dlg] { dlg.finish(false); });
    QObject::connect(ok, &QPushButton::clicked, &dlg, [&dlg] { dlg.finish(true); });
    const bool accepted = plain ? dlg.execPlain() : dlg.execOverlay();
    if (!accepted)
        return QJsonObject();

    QJsonObject out = initial;
    for (const FieldDef &f : fields) {
        QWidget *w = widgets.value(f.key);
        if (!w) continue;
        if (f.type == FText)
            out[f.key] = qobject_cast<QLineEdit *>(w)->text();
        else if (f.type == FMulti)
            out[f.key] = qobject_cast<QPlainTextEdit *>(w)->toPlainText();
        else if (f.type == FDate)
            out[f.key] = qobject_cast<QDateEdit *>(w)->date().toString(Qt::ISODate);
        else if (f.type == FDateOptional || f.type == FDateEmpty) {
            QDateEdit *e = qobject_cast<QDateEdit *>(w);
            const QDate d = e->date();
            out[f.key] = (d == e->minimumDate()) ? QString() : d.toString(Qt::ISODate);
        }
        else if (f.type == FCombo)
            out[f.key] = qobject_cast<QComboBox *>(w)->currentText();
        else if (f.type == FInt)
            out[f.key] = qobject_cast<QSpinBox *>(w)->value();
        else if (f.type == FRich)
            out[f.key] = static_cast<TechRichTextEdit *>(w)->toHtml();
        else if (f.type == FDocBom || f.type == FPartDrawing || f.type == FAttachFile) {
            auto *field = static_cast<TechFileDropField *>(w);
            out[f.key] = field->path();
            const QString path = w->property("srcPath").toString();
            if (!path.isEmpty()) out[QStringLiteral("_src_path")] = path;
        }
        else if (f.type == FProducts || f.type == FProjectProduct) {
            out[f.key] = w->findChild<QLabel *>()->text();
            const QVariant idsVar = w->property("productIds");
            QJsonArray ids;
            for (const QVariant &v : idsVar.toList()) ids.append(v.toInt());
            out[QStringLiteral("product_ids")] = ids;
        }
    }
    return out;
}

// 项目表单字段简写：用 UTF-8 字面量构造 FieldDef，避免几十处重复 QStringLiteral。
static QString landingRich(const QString &s)
{
    const QString t = s.trimmed();
    if (t.isEmpty())
        return QStringLiteral("<span style='color:#8a90a6'>无</span>");
    if (t.startsWith(QLatin1Char('<')))
        return t;   // 富文本（含粘贴的会后照片）
    return t.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"));
}

static FieldDef fieldDef(const char *key, const char *label, FieldType type,
                         const char *def = "", const QStringList &options = QStringList())
{
    return FieldDef{QString::fromUtf8(key), QString::fromUtf8(label), type,
                    QString::fromUtf8(def), options};
}

} // namespace

TechPage::TechPage(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("techPage"));
    // 已完成、折叠默认收起，点击分组头可展开
    m_collapsedGroups.insert(QStringLiteral("已完成"));
    m_collapsedGroups.insert(QStringLiteral("折叠"));
    setStyleSheet(QStringLiteral(
        "QWidget#techPage{background:#1B2233;}"
        "QListWidget#techProjectList{background:#1B2233;border:1px solid #2C344A;border-radius:10px;padding:6px;}"
        "QListWidget#techProjectList::item{border-radius:8px;margin:1px 0;padding:4px;}"
        "QListWidget#techProjectList::item:hover{background:#232C40;}"
        "QListWidget#techProjectList::item:selected{background:#2C344A;border-left:3px solid #43CF7C;}"
        "QTableWidget#techTable{background:#1B2233;alternate-background-color:#20283A;"
        "gridline-color:#2C344A;border:1px solid #2C344A;border-radius:10px;"
        "selection-background-color:#2C344A;selection-color:#FFFFFF;}"
        "QTableWidget#techTable::item{padding:6px;border-bottom:1px solid #293247;}"
        "QHeaderView::section{background:#242C40;color:#9AA7C0;border:none;"
        "border-bottom:1px solid #3A445D;padding:8px;font-weight:bold;}"
        "QLabel#techProjectTitle{background:#232B3E;border:1px solid #2C344A;border-radius:10px;"
        "padding:12px 16px;}"
        "QLabel#techSectionTitle{color:#43CF7C;font-weight:bold;font-size:14px;background:transparent;}"
        "QSplitter::handle{background:transparent;height:8px;}"
        "QWidget#techConfirmDetailWrap{background:transparent;}"
        "QFrame#techConfirmDetail{background:#1F2637;border:1px solid #43CF7C;border-radius:10px;}"
        "QLabel#techConfirmDetailTitle{color:#43CF7C;font-weight:bold;font-size:13px;"
        "background:transparent;padding:8px 12px 0 12px;}"
        "QTextBrowser#techConfirmBrowser{background:transparent;border:none;color:#D6DEEC;"
        "padding:6px 12px 10px 12px;font-size:13px;}"
        "QTextBrowser#techConfirmReplyBrowser{background:transparent;border:none;"
        "border-left:1px solid #34405A;color:#D6DEEC;"
        "padding:6px 12px 10px 12px;font-size:13px;}"));
    QVBoxLayout *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);

    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("darkMenuTabs"));
    m_tabs->setAttribute(Qt::WA_StyledBackground, true);
    m_tabs->tabBar()->setAttribute(Qt::WA_StyledBackground, true);

    m_projectPage = buildProjectPage();
    m_confirmPage = buildConfirmPage();
    m_noticePage = buildNoticePage();
    m_landingPage = buildLandingPage();
    m_tabs->addTab(m_projectPage, QStringLiteral("项目管理"));
    m_tabs->addTab(m_confirmPage, QStringLiteral("技术确认"));
    m_tabs->addTab(m_noticePage, QStringLiteral("技术通知"));
    m_tabs->addTab(m_landingPage, QStringLiteral("项目落地"));
    root->addWidget(m_tabs, 1);

    connect(m_confirmTable, &QTableWidget::doubleClicked, this,
            [this] { if (m_loggedIn) editConfirm(); });
    connect(m_noticeTable, &QTableWidget::doubleClicked, this,
            [this] { if (m_loggedIn) editNotice(); });
    connect(m_itemTable, &QTableWidget::doubleClicked, this,
            [this] { if (m_loggedIn) editItem(); });
    connect(m_issueTable, &QTableWidget::doubleClicked, this,
            [this] { if (m_loggedIn) editIssue(); });
    connect(m_planTable, &QTableWidget::doubleClicked, this,
            [this] { if (m_loggedIn) editPlan(); });

    applyLoginState();
}

void TechPage::setLoggedIn(bool loggedIn)
{
    m_loggedIn = loggedIn;
    applyLoginState();
}

void TechPage::onPageShown()
{
    reloadConfirm();
    reloadNotice();
    reloadProjects();
    reloadLanding();
}

QJsonArray TechPage::query(const QString &kind, const QJsonObject &args)
{
    QString err;
    const QJsonArray rows = DatabaseManager::instance().techQuery(kind, args, &err);
    if (!err.isEmpty())
        NdMessageBox::warning(this, QStringLiteral("读取失败"), err);
    return rows;
}

bool TechPage::write(const QString &kind, const QJsonObject &args)
{
    QString err;
    if (DatabaseManager::instance().techWrite(kind, args, &err))
        return true;
    NdMessageBox::warning(this, QStringLiteral("保存失败"),
                          err.isEmpty() ? QStringLiteral("写入失败") : err);
    return false;
}

// 项目落地表格的本地快速筛选：按可见单元格 + 行内原始 JSON 模糊匹配，不改动后端数据。
static void filterLandingTable(QTableWidget *table, const QString &keyword)
{
    if (!table) return;
    const QString kw = keyword.trimmed();
    for (int r = 0; r < table->rowCount(); ++r) {
        bool show = kw.isEmpty();
        if (!show) {
            for (int c = 0; c < table->columnCount(); ++c) {
                QTableWidgetItem *cell = table->item(r, c);
                if (cell && cell->text().contains(kw, Qt::CaseInsensitive)) {
                    show = true;
                    break;
                }
            }
            if (!show) {
                if (QTableWidgetItem *first = table->item(r, 0)) {
                    const QString raw = QString::fromUtf8(first->data(Qt::UserRole).toByteArray());
                    if (raw.contains(kw, Qt::CaseInsensitive)) show = true;
                }
            }
        }
        table->setRowHidden(r, !show);
    }
}

QJsonObject TechPage::currentRow(QTableWidget *table, int row) const
{
    if (!table || row < 0 || row >= table->rowCount())
        return QJsonObject();
    QTableWidgetItem *item = table->item(row, 0);
    if (!item) return QJsonObject();
    const QByteArray bytes = item->data(Qt::UserRole).toByteArray();
    return QJsonDocument::fromJson(bytes).object();
}

int TechPage::currentProjectId() const
{
    if (!m_projectList || !m_projectList->currentItem())
        return -1;
    return m_projectList->currentItem()->data(Qt::UserRole).toInt();
}

void TechPage::applyLoginState()
{
    for (QPushButton *b : m_writeButtons)
        if (b) b->setEnabled(m_loggedIn);
}

void TechPage::fillTable(QTableWidget *table, const QJsonArray &rows,
                         const QStringList &keys, const QStringList &headers)
{
    if (!table) return;
    table->setObjectName(QStringLiteral("techTable"));
    table->setAlternatingRowColors(true);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->verticalHeader()->setVisible(false);
    table->setFocusPolicy(Qt::NoFocus);
    table->verticalHeader()->setDefaultSectionSize(34);
    table->setRowCount(rows.size());
    table->setColumnCount(headers.size());
    table->setHorizontalHeaderLabels(headers);
    table->horizontalScrollBar()->setValue(0);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    if (!headers.isEmpty())
        table->horizontalHeader()->setSectionResizeMode(headers.size() - 1, QHeaderView::Stretch);
    for (int i = 0; i < rows.size(); ++i) {
        const QJsonObject row = rows.at(i).toObject();
        for (int c = 0; c < keys.size(); ++c) {
            const QJsonValue v = row.value(keys.at(c));
            QString text;
            if (v.isBool()) text = v.toBool() ? QStringLiteral("是") : QStringLiteral("否");
            else if (v.isDouble()) text = QString::number(v.toInt());
            else text = v.toString();
            const QString key = keys.at(c);
            if (text.trimmed().startsWith('<')
                && (key == QStringLiteral("details") || key == QStringLiteral("our_reply")
                    || key == QStringLiteral("content") || key == QStringLiteral("description")
                    || key == QStringLiteral("solution"))) {
                QTextDocument doc;
                doc.setHtml(text);
                text = doc.toPlainText().trimmed();
                if (text.size() > 80)
                    text = text.left(80) + QStringLiteral("…");
            }
            QTableWidgetItem *cell = new QTableWidgetItem(text);
            cell->setData(Qt::UserRole,
                          QJsonDocument(row).toJson(QJsonDocument::Compact));
            table->setItem(i, c, cell);
        }
    }
}

QString TechPage::projectPriority(const QJsonObject &project)
{
    if (project.value(QStringLiteral("status")).toString() == QStringLiteral("完成"))
        return QStringLiteral("完成");
    const int pid = project.value(QStringLiteral("id")).toInt();
    const QDate today = QDate::currentDate();
    const QJsonArray plans = query(QStringLiteral("list_plans"),
                                   QJsonObject{{QStringLiteral("project_id"), pid}});
    for (const QJsonValue &v : plans) {
        const QJsonObject p = v.toObject();
        if (p.value(QStringLiteral("status")).toString() == QStringLiteral("完成"))
            continue;
        const QDate d = QDate::fromString(p.value(QStringLiteral("planned_date")).toString(), Qt::ISODate);
        if (d.isValid() && d <= today)
            return QStringLiteral("紧急");
        if (d.isValid() && d.daysTo(today) >= -3)
            return QStringLiteral("高");
    }
    const QJsonArray issues = query(QStringLiteral("list_issues"),
                                    QJsonObject{{QStringLiteral("project_id"), pid}});
    for (const QJsonValue &v : issues) {
        const QJsonObject i = v.toObject();
        const QString st = i.value(QStringLiteral("status")).toString();
        if (st == QStringLiteral("已解决") || st == QStringLiteral("关闭"))
            continue;
        if (i.value(QStringLiteral("severity")).toString() == QStringLiteral("高"))
            return QStringLiteral("紧急");
    }
    // 无计划项目无法按节点日期判断优先级，退化为按最近工作日志活跃度判断。
    if (project.value(QStringLiteral("plan_count")).toInt() == 0) {
        const QDate last = QDate::fromString(
            project.value(QStringLiteral("last_item_date")).toString(), Qt::ISODate);
        if (last.isValid() && last >= today.addDays(-3))
            return QStringLiteral("高");
        if (last.isValid() && last >= today.addDays(-14))
            return QStringLiteral("中");
    }
    const int progress = project.value(QStringLiteral("progress")).toInt();
    if (progress == 0)
        return QStringLiteral("低");
    return QStringLiteral("中");
}

void TechPage::selectProject(int id)
{
    if (!m_projectList) return;
    for (int i = 0; i < m_projectList->count(); ++i) {
        QListWidgetItem *it = m_projectList->item(i);
        if (it->data(Qt::UserRole).toInt() == id) {
            m_projectList->setCurrentItem(it);
            onProjectSelected();
            return;
        }
    }
}

void TechPage::setProjectTitle(const QString &html)
{
    for (QLabel *label : m_projectTitleLabels)
        if (label) label->setText(html);
}

QWidget *TechPage::buildConfirmPage()
{
    QWidget *page = new QWidget(this);
    QVBoxLayout *l = new QVBoxLayout(page);
    QHBoxLayout *bar = new QHBoxLayout();
    m_btnConfirmAdd = new QPushButton(QStringLiteral("新增"), page);
    m_btnConfirmEdit = new QPushButton(QStringLiteral("修改"), page);
    m_btnConfirmDelete = new QPushButton(QStringLiteral("删除"), page);
    for (QPushButton *b : {m_btnConfirmAdd, m_btnConfirmEdit})
        b->setObjectName(QStringLiteral("btnEntry"));
    m_btnConfirmDelete->setObjectName(QStringLiteral("btnDanger"));
    bar->addWidget(m_btnConfirmAdd);
    bar->addWidget(m_btnConfirmEdit);
    bar->addWidget(m_btnConfirmDelete);
    bar->addStretch();
    l->addLayout(bar);

    QSplitter *split = new QSplitter(Qt::Vertical, page);
    m_confirmTable = new QTableWidget(0, 5, split);
    m_confirmTable->setObjectName(QStringLiteral("techTable"));
    m_confirmTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_confirmTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_confirmTable->setSelectionMode(QAbstractItemView::SingleSelection);
    split->addWidget(m_confirmTable);

    split->setHandleWidth(10);
    QWidget *detailWrap = new QWidget(split);
    detailWrap->setObjectName(QStringLiteral("techConfirmDetailWrap"));
    QVBoxLayout *wrapLay = new QVBoxLayout(detailWrap);
    wrapLay->setContentsMargins(8, 8, 8, 8);

    QFrame *detail = new QFrame(detailWrap);
    detail->setObjectName(QStringLiteral("techConfirmDetail"));
    detail->setFrameShape(QFrame::NoFrame);
    detail->setAttribute(Qt::WA_StyledBackground, true);
    QVBoxLayout *dl = new QVBoxLayout(detail);
    dl->setContentsMargins(0, 0, 0, 0);
    dl->setSpacing(0);
    QHBoxLayout *head = new QHBoxLayout();
    QLabel *detailTitle = new QLabel(QStringLiteral("选中信息的具体内容"), detail);
    detailTitle->setObjectName(QStringLiteral("techConfirmDetailTitle"));
    QLabel *replyTitle = new QLabel(QStringLiteral("我方确认及回复"), detail);
    replyTitle->setObjectName(QStringLiteral("techConfirmDetailTitle"));
    head->addWidget(detailTitle, 1);
    head->addWidget(replyTitle, 1);
    dl->addLayout(head);

    QSplitter *content = new QSplitter(Qt::Horizontal, detail);
    content->setHandleWidth(10);
    m_confirmDetail = new QTextBrowser(content);
    m_confirmDetail->setObjectName(QStringLiteral("techConfirmBrowser"));
    m_confirmDetail->setOpenExternalLinks(true);
    m_confirmDetail->setHtml(QStringLiteral(
        "<div style='color:#8a90a6;padding:12px;'>点击上方任意一行查看完整内容</div>"));
    m_confirmReplyDetail = new QTextBrowser(content);
    m_confirmReplyDetail->setObjectName(QStringLiteral("techConfirmReplyBrowser"));
    m_confirmReplyDetail->setOpenExternalLinks(true);
    m_confirmReplyDetail->setHtml(QStringLiteral(
        "<div style='color:#8a90a6;padding:12px;'>点击上方任意一行查看回复内容</div>"));
    content->addWidget(m_confirmDetail);
    content->addWidget(m_confirmReplyDetail);
    content->setStretchFactor(0, 1);
    content->setStretchFactor(1, 1);
    dl->addWidget(content, 1);
    wrapLay->addWidget(detail, 1);
    split->addWidget(detailWrap);
    split->setStretchFactor(0, 5);
    split->setStretchFactor(1, 3);
    l->addWidget(split, 1);

    connect(m_confirmTable, &QTableWidget::itemSelectionChanged,
            this, &TechPage::showConfirmDetail);

    m_writeButtons << m_btnConfirmAdd << m_btnConfirmEdit << m_btnConfirmDelete;
    connect(m_btnConfirmAdd, &QPushButton::clicked, this, &TechPage::addConfirm);
    connect(m_btnConfirmEdit, &QPushButton::clicked, this, &TechPage::editConfirm);
    connect(m_btnConfirmDelete, &QPushButton::clicked, this, &TechPage::deleteConfirm);
    return page;
}

QWidget *TechPage::buildNoticePage()
{
    QWidget *page = new QWidget(this);
    QVBoxLayout *l = new QVBoxLayout(page);
    QHBoxLayout *bar = new QHBoxLayout();
    m_btnNoticeAdd = new QPushButton(QStringLiteral("新增"), page);
    m_btnNoticeEdit = new QPushButton(QStringLiteral("修改"), page);
    m_btnNoticeDelete = new QPushButton(QStringLiteral("删除"), page);
    for (QPushButton *b : {m_btnNoticeAdd, m_btnNoticeEdit})
        b->setObjectName(QStringLiteral("btnEntry"));
    m_btnNoticeDelete->setObjectName(QStringLiteral("btnDanger"));
    bar->addWidget(m_btnNoticeAdd);
    bar->addWidget(m_btnNoticeEdit);
    bar->addWidget(m_btnNoticeDelete);
    bar->addStretch();
    l->addLayout(bar);

    m_noticeTable = new QTableWidget(0, 5, page);
    m_noticeTable->setObjectName(QStringLiteral("techTable"));
    m_noticeTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_noticeTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    l->addWidget(m_noticeTable, 1);

    m_writeButtons << m_btnNoticeAdd << m_btnNoticeEdit << m_btnNoticeDelete;
    connect(m_btnNoticeAdd, &QPushButton::clicked, this, &TechPage::addNotice);
    connect(m_btnNoticeEdit, &QPushButton::clicked, this, &TechPage::editNotice);
    connect(m_btnNoticeDelete, &QPushButton::clicked, this, &TechPage::deleteNotice);
    return page;
}

QWidget *TechPage::buildProjectPage()
{
    QWidget *page = new QWidget(this);
    QHBoxLayout *root = new QHBoxLayout(page);

    QWidget *left = new QWidget(page);
    QVBoxLayout *ll = new QVBoxLayout(left);
    m_edtProjectSearch = new QLineEdit(left);
    m_edtProjectSearch->setPlaceholderText(QStringLiteral("搜索项目名 / 编号 / 状态"));
    m_edtProjectSearch->setClearButtonEnabled(true);
    ll->addWidget(m_edtProjectSearch);
    m_projectList = new QListWidget(left);
    m_projectList->setObjectName(QStringLiteral("techProjectList"));
    m_projectList->setItemDelegate(new TechProjectDelegate(m_projectList));
    m_projectList->setSpacing(2);
    m_projectList->setContextMenuPolicy(Qt::CustomContextMenu);
    QLabel *projectListTitle = new QLabel(QStringLiteral("项目列表 · 按优先级排序"), left);
    projectListTitle->setObjectName(QStringLiteral("techSectionTitle"));
    ll->addWidget(projectListTitle);
    ll->addWidget(m_projectList, 1);
    QHBoxLayout *lbs = new QHBoxLayout();
    m_btnProjectAdd = new QPushButton(QStringLiteral("新增"), left);
    m_btnProjectEdit = new QPushButton(QStringLiteral("修改"), left);
    m_btnProjectDelete = new QPushButton(QStringLiteral("删除"), left);
    for (QPushButton *b : {m_btnProjectAdd, m_btnProjectEdit})
        b->setObjectName(QStringLiteral("btnEntry"));
    m_btnProjectDelete->setObjectName(QStringLiteral("btnDanger"));
    lbs->addWidget(m_btnProjectAdd);
    lbs->addWidget(m_btnProjectEdit);
    lbs->addWidget(m_btnProjectDelete);
    ll->addLayout(lbs);

    QWidget *right = new QWidget(page);
    QVBoxLayout *rl = new QVBoxLayout(right);

    auto makeProjectTitle = [this](QWidget *parent) {
        QLabel *label = new QLabel(QStringLiteral("请从左侧选择项目"), parent);
        label->setWordWrap(true);
        label->setTextFormat(Qt::RichText);
        label->setObjectName(QStringLiteral("techProjectTitle"));
        m_projectTitleLabels << label;
        return label;
    };

    QTabWidget *tabs = new QTabWidget(right);
    tabs->setObjectName(QStringLiteral("techInnerTabs"));
    tabs->setAttribute(Qt::WA_StyledBackground, true);
    tabs->tabBar()->setAttribute(Qt::WA_StyledBackground, true);

    QWidget *itemPage = new QWidget(tabs);
    QVBoxLayout *il = new QVBoxLayout(itemPage);
    m_projectInfo = makeProjectTitle(itemPage);
    il->insertWidget(0, m_projectInfo);
    QHBoxLayout *ib = new QHBoxLayout();
    QPushButton *btnItemAdd = new QPushButton(QStringLiteral("新增日志"), itemPage);
    QPushButton *btnItemEdit = new QPushButton(QStringLiteral("修改"), itemPage);
    QPushButton *btnItemDel = new QPushButton(QStringLiteral("删除"), itemPage);
    btnItemAdd->setObjectName(QStringLiteral("btnEntry"));
    btnItemEdit->setObjectName(QStringLiteral("btnEntry"));
    btnItemDel->setObjectName(QStringLiteral("btnDanger"));
    ib->addWidget(btnItemAdd);
    ib->addWidget(btnItemEdit);
    ib->addWidget(btnItemDel);
    ib->addStretch();
    il->addLayout(ib);
    m_itemTable = new QTableWidget(0, 5, itemPage);
    m_itemTable->setObjectName(QStringLiteral("techTable"));
    QSplitter *itemSplit = new QSplitter(Qt::Vertical, itemPage);
    itemSplit->addWidget(m_itemTable);
    m_itemDetail = new QTextBrowser(itemPage);
    m_itemDetail->setObjectName(QStringLiteral("techConfirmBrowser"));
    m_itemDetail->setReadOnly(true);
    m_itemDetail->setPlaceholderText(QStringLiteral("点击日志查看完整内容"));
    itemSplit->addWidget(m_itemDetail);
    itemSplit->setStretchFactor(0, 3);
    itemSplit->setStretchFactor(1, 2);
    il->addWidget(itemSplit, 1);

    QWidget *issuePage = new QWidget(tabs);
    QVBoxLayout *isl = new QVBoxLayout(issuePage);
    isl->insertWidget(0, makeProjectTitle(issuePage));
    QHBoxLayout *isb = new QHBoxLayout();
    QPushButton *btnIssueAdd = new QPushButton(QStringLiteral("新增问题"), issuePage);
    QPushButton *btnIssueEdit = new QPushButton(QStringLiteral("修改"), issuePage);
    QPushButton *btnIssueDel = new QPushButton(QStringLiteral("删除"), issuePage);
    btnIssueAdd->setObjectName(QStringLiteral("btnEntry"));
    btnIssueEdit->setObjectName(QStringLiteral("btnEntry"));
    btnIssueDel->setObjectName(QStringLiteral("btnDanger"));
    isb->addWidget(btnIssueAdd);
    isb->addWidget(btnIssueEdit);
    isb->addWidget(btnIssueDel);
    isb->addStretch();
    isl->addLayout(isb);
    m_issueTable = new QTableWidget(0, 8, issuePage);
    m_issueTable->setObjectName(QStringLiteral("techTable"));
    isl->addWidget(m_issueTable, 1);

    QWidget *planPage = new QWidget(tabs);
    QVBoxLayout *ppl = new QVBoxLayout(planPage);
    ppl->insertWidget(0, makeProjectTitle(planPage));
    QHBoxLayout *pbb = new QHBoxLayout();
    QPushButton *btnPlanAdd = new QPushButton(QStringLiteral("新增节点"), planPage);
    QPushButton *btnPlanEdit = new QPushButton(QStringLiteral("修改"), planPage);
    QPushButton *btnPlanDone = new QPushButton(QStringLiteral("完成"), planPage);
    QPushButton *btnPlanDelay = new QPushButton(QStringLiteral("推迟"), planPage);
    QPushButton *btnPlanUp = new QPushButton(QStringLiteral("上移"), planPage);
    QPushButton *btnPlanDown = new QPushButton(QStringLiteral("下移"), planPage);
    QPushButton *btnPlanDel = new QPushButton(QStringLiteral("删除"), planPage);
    btnPlanAdd->setObjectName(QStringLiteral("btnEntry"));
    btnPlanEdit->setObjectName(QStringLiteral("btnEntry"));
    btnPlanDone->setObjectName(QStringLiteral("btnEntry"));
    btnPlanDelay->setObjectName(QStringLiteral("btnEntry"));
    btnPlanUp->setObjectName(QStringLiteral("btnEntry"));
    btnPlanDown->setObjectName(QStringLiteral("btnEntry"));
    btnPlanDel->setObjectName(QStringLiteral("btnDanger"));
    pbb->addWidget(btnPlanAdd);
    pbb->addWidget(btnPlanEdit);
    pbb->addWidget(btnPlanDone);
    pbb->addWidget(btnPlanDelay);
    pbb->addWidget(btnPlanUp);
    pbb->addWidget(btnPlanDown);
    pbb->addWidget(btnPlanDel);
    pbb->addStretch();
    ppl->addLayout(pbb);
    m_planTable = new QTableWidget(0, 9, planPage);
    m_planTable->setObjectName(QStringLiteral("techTable"));
    ppl->addWidget(m_planTable, 1);

    tabs->addTab(itemPage, QStringLiteral("工作日志"));
    tabs->addTab(issuePage, QStringLiteral("问题"));
    tabs->addTab(planPage, QStringLiteral("计划"));
    rl->addWidget(tabs, 1);

    QSplitter *split = new QSplitter(page);
    split->addWidget(left);
    split->addWidget(right);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->setSizes({280, 900});
    root->addWidget(split, 1);

    for (QPushButton *b : {m_btnProjectAdd, m_btnProjectEdit, m_btnProjectDelete,
                           btnItemAdd, btnItemEdit, btnItemDel,
                           btnIssueAdd, btnIssueEdit, btnIssueDel, btnPlanAdd, btnPlanEdit,
                           btnPlanDone, btnPlanDelay, btnPlanUp, btnPlanDown, btnPlanDel})
        m_writeButtons << b;

    connect(m_edtProjectSearch, &QLineEdit::textChanged, this, [this] { renderProjects(); });
    connect(m_projectList, &QListWidget::currentRowChanged, this, &TechPage::onProjectSelected);
    connect(m_projectList, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        if (!item) return;
        const QString group = item->data(TechProjectGroupRole).toString();
        if (group.isEmpty()) return;
        if (m_collapsedGroups.contains(group))
            m_collapsedGroups.remove(group);
        else
            m_collapsedGroups.insert(group);
        renderProjects();
    });
    connect(m_projectList, &QListWidget::customContextMenuRequested, this,
            [this](const QPoint &pos) {
        QListWidgetItem *item = m_projectList->itemAt(pos);
        if (!item) return;
        const int id = item->data(Qt::UserRole).toInt();
        if (id <= 0) return;   // 分组头不参与手动归类
        QJsonObject row;
        for (const QJsonValue &v : m_projectRows) {
            if (v.toObject().value(QStringLiteral("id")).toInt() == id) {
                row = v.toObject();
                break;
            }
        }
        const QString group = techProjectGroup(row);
        const bool folded = group == QStringLiteral("折叠");
        const bool finished = group == QStringLiteral("已完成");
        QMenu menu(m_projectList);
        QAction *act = nullptr;
        if (folded)
            act = menu.addAction(QStringLiteral("移出折叠"));
        else if (finished)
            act = menu.addAction(QStringLiteral("移出已完成"));
        else
            act = menu.addAction(QStringLiteral("归类到折叠"));
        if (menu.exec(m_projectList->viewport()->mapToGlobal(pos)) != act) return;
        QJsonObject args;
        args[QStringLiteral("id")] = id;
        args[QStringLiteral("fold_state")] = (folded || finished) ? 2 : 1;
        args[QStringLiteral("project_name")] = item->data(Qt::UserRole + 2).toString();
        if (write(QStringLiteral("set_project_fold"), args)) reloadProjects();
    });
    connect(m_btnProjectAdd, &QPushButton::clicked, this, &TechPage::addProject);
    connect(m_btnProjectEdit, &QPushButton::clicked, this, &TechPage::editProject);
    connect(m_btnProjectDelete, &QPushButton::clicked, this, &TechPage::deleteProject);
    connect(btnItemAdd, &QPushButton::clicked, this, &TechPage::addItem);
    connect(m_itemTable, &QTableWidget::itemSelectionChanged, this, &TechPage::showItemDetail);
    connect(btnItemEdit, &QPushButton::clicked, this, &TechPage::editItem);
    connect(btnItemDel, &QPushButton::clicked, this, &TechPage::deleteItem);
    connect(btnIssueAdd, &QPushButton::clicked, this, &TechPage::addIssue);
    connect(btnIssueEdit, &QPushButton::clicked, this, &TechPage::editIssue);
    connect(btnIssueDel, &QPushButton::clicked, this, &TechPage::deleteIssue);
    connect(btnPlanAdd, &QPushButton::clicked, this, &TechPage::addPlan);
    connect(btnPlanEdit, &QPushButton::clicked, this, &TechPage::editPlan);
    connect(btnPlanDone, &QPushButton::clicked, this, &TechPage::completePlan);
    connect(btnPlanDelay, &QPushButton::clicked, this, &TechPage::delayPlan);
    connect(btnPlanUp, &QPushButton::clicked, this, &TechPage::movePlanUp);
    connect(btnPlanDown, &QPushButton::clicked, this, &TechPage::movePlanDown);
    connect(btnPlanDel, &QPushButton::clicked, this, &TechPage::deletePlan);
    return page;
}

void TechPage::reloadConfirm()
{
    const QJsonArray rows = query(QStringLiteral("list_confirms"));
    fillTable(m_confirmTable, rows,
              {QStringLiteral("record_date"), QStringLiteral("person_name"),
               QStringLiteral("due_date"), QStringLiteral("summary"),
               QStringLiteral("our_reply"), QStringLiteral("status"),
               QStringLiteral("created_by")},
              {QStringLiteral("日期"), QStringLiteral("名字"), QStringLiteral("要求确认日期"),
               QStringLiteral("简要描述"), QStringLiteral("我方回复摘要"),
               QStringLiteral("状态"), QStringLiteral("创建人")});
    const QList<int> fixedWidths = {105, 105, 110, 240, 90, 90, 100};
    for (int c = 0; c < fixedWidths.size(); ++c) {
        m_confirmTable->horizontalHeader()->setSectionResizeMode(c, QHeaderView::Fixed);
        m_confirmTable->setColumnWidth(c, fixedWidths.at(c));
    }
    m_confirmTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
    for (int i = 0; i < m_confirmTable->rowCount(); ++i) {
        QTableWidgetItem *due = m_confirmTable->item(i, 2);
        if (due && due->text().trimmed().isEmpty())
            due->setText(QStringLiteral("立即确认"));
        QTableWidgetItem *creator = m_confirmTable->item(i, 6);
        if (creator && creator->text().trimmed().isEmpty())
            creator->setText(QStringLiteral("—"));
    }
    showConfirmDetail();
}

void TechPage::showConfirmDetail()
{
    if (!m_confirmDetail || !m_confirmReplyDetail) return;
    const QJsonObject row = currentRow(m_confirmTable,
                                        m_confirmTable ? m_confirmTable->currentRow() : -1);
    if (row.isEmpty()) {
        m_confirmDetail->setHtml(QStringLiteral(
            "<div style='color:#8a90a6;padding:12px;'>点击上方任意一行查看完整内容</div>"));
        m_confirmReplyDetail->setHtml(QStringLiteral(
            "<div style='color:#8a90a6;padding:12px;'>点击上方任意一行查看回复内容</div>"));
        return;
    }
    auto rich = [](const QString &s) {
        const QString t = s.trimmed();
        if (t.isEmpty())
            return QStringLiteral("<span style='color:#8a90a6'>无</span>");
        if (t.startsWith(QLatin1Char('<')))
            return t;
        return t.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"));
    };
    const QString status = jsonText(row.value(QStringLiteral("status")));
    const QString statusColor = status == QStringLiteral("已回复") ? QStringLiteral("#43CF7C")
                              : status == QStringLiteral("已关闭") ? QStringLiteral("#8a90a6")
                                                                   : QStringLiteral("#E0A64C");
    const QString dueDate = jsonText(row.value(QStringLiteral("due_date")));
    const QString dueText = dueDate.isEmpty() ? QStringLiteral("立即确认") : dueDate;
    const QString creator = jsonText(row.value(QStringLiteral("created_by")), QStringLiteral("—"));
    QString html = QStringLiteral(
        "<table style='width:100%;border-collapse:collapse;font-size:13px;'>"
        "<tr><td style='color:#8fa0bc;width:72px;padding:3px 6px;'>日期</td>"
        "<td style='padding:3px 6px;'>%1</td></tr>"
        "<tr><td style='color:#8fa0bc;padding:3px 6px;'>名字</td>"
        "<td style='padding:3px 6px;'>%2</td></tr>"
        "<tr><td style='color:#8fa0bc;padding:3px 6px;'>状态</td>"
        "<td style='padding:3px 6px;color:%3;font-weight:bold;'>%4</td></tr>"
        "<tr><td style='color:#8fa0bc;padding:3px 6px;'>要求确认日期</td>"
        "<td style='padding:3px 6px;'>%5</td></tr>"
        "<tr><td style='color:#8fa0bc;padding:3px 6px;'>创建人</td>"
        "<td style='padding:3px 6px;'>%6</td></tr>"
        "<tr><td style='color:#8fa0bc;padding:3px 6px;'>简要描述</td>"
        "<td style='padding:3px 6px;'>%7</td></tr>"
        "</table>"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>具体细节</div>"
        "<div style='margin-top:4px;line-height:1.7;'>%8</div>")
        .arg(jsonText(row.value(QStringLiteral("record_date"))).toHtmlEscaped(),
             jsonText(row.value(QStringLiteral("person_name"))).toHtmlEscaped(),
             statusColor,
             status.toHtmlEscaped(),
             dueText.toHtmlEscaped(),
             creator.toHtmlEscaped(),
             jsonText(row.value(QStringLiteral("summary"))).toHtmlEscaped(),
             rich(jsonText(row.value(QStringLiteral("details")))));
    m_confirmDetail->setHtml(html);
    m_confirmReplyDetail->setHtml(rich(jsonText(row.value(QStringLiteral("our_reply")))));
}

void TechPage::addConfirm()
{
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("新增技术确认"), {
        {QStringLiteral("record_date"), QStringLiteral("日期"), FDate, QString(), {}},
        {QStringLiteral("person_name"), QStringLiteral("名字"), FText, QString(), {}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("待确认"),
         {QStringLiteral("待确认"), QStringLiteral("已回复"), QStringLiteral("已关闭")}},
        {QStringLiteral("due_date"), QStringLiteral("要求确认日期（不选为立即确认）"),
         FDateOptional, QString(), {}},
        {QStringLiteral("summary"), QStringLiteral("简要描述"), FText, QString(), {}},
        {QStringLiteral("details"), QStringLiteral("具体细节（可粘贴图片）"), FRich, QString(), {}},
        {QStringLiteral("our_reply"), QStringLiteral("我方确认及回复（可粘贴图片）"), FRich, QString(), {}}
    }, QJsonObject());
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_confirm"), args)) reloadConfirm();
}

void TechPage::editConfirm()
{
    const QJsonObject row = currentRow(m_confirmTable, m_confirmTable->currentRow());
    if (row.isEmpty()) { NdMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择一行")); return; }
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("修改技术确认"), {
        {QStringLiteral("record_date"), QStringLiteral("日期"), FDate, QString(), {}},
        {QStringLiteral("person_name"), QStringLiteral("名字"), FText, QString(), {}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("待确认"),
         {QStringLiteral("待确认"), QStringLiteral("已回复"), QStringLiteral("已关闭")}},
        {QStringLiteral("due_date"), QStringLiteral("要求确认日期（不选为立即确认）"),
         FDateOptional, QString(), {}},
        {QStringLiteral("summary"), QStringLiteral("简要描述"), FText, QString(), {}},
        {QStringLiteral("details"), QStringLiteral("具体细节（可粘贴图片）"), FRich, QString(), {}},
        {QStringLiteral("our_reply"), QStringLiteral("我方确认及回复（可粘贴图片）"), FRich, QString(), {}}
    }, row);
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_confirm"), args)) reloadConfirm();
}

void TechPage::deleteConfirm()
{
    const QJsonObject row = currentRow(m_confirmTable, m_confirmTable->currentRow());
    if (row.isEmpty()) return;
    if (!NdMessageBox::question(this, QStringLiteral("确认"), QStringLiteral("删除这条技术确认记录？")))
        return;
    if (write(QStringLiteral("delete_confirm"), row)) reloadConfirm();
}

void TechPage::reloadNotice()
{
    fillTable(m_noticeTable, query(QStringLiteral("list_notices")),
              {QStringLiteral("record_date"), QStringLiteral("person_name"),
               QStringLiteral("product_text"), QStringLiteral("summary"), QStringLiteral("details")},
              {QStringLiteral("日期"), QStringLiteral("名字"), QStringLiteral("产品"),
               QStringLiteral("描述"), QStringLiteral("具体细节")});
    m_noticeTable->setColumnWidth(0, 110);
    m_noticeTable->setColumnWidth(1, 110);
    m_noticeTable->setColumnWidth(2, 170);
    m_noticeTable->setColumnWidth(3, 280);
}

void TechPage::addNotice()
{
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("新增技术通知"), {
        {QStringLiteral("record_date"), QStringLiteral("日期"), FDate, QString(), {}},
        {QStringLiteral("person_name"), QStringLiteral("名字"), FText, QString(), {}},
        {QStringLiteral("product_text"), QStringLiteral("产品（量产产品，从产品库选择）"), FProducts, QString(), {}},
        {QStringLiteral("summary"), QStringLiteral("描述"), FText, QString(), {}},
        {QStringLiteral("details"), QStringLiteral("具体细节（可粘贴图片）"), FRich, QString(), {}}
    }, QJsonObject());
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_notice"), args)) reloadNotice();
}

void TechPage::editNotice()
{
    const QJsonObject row = currentRow(m_noticeTable, m_noticeTable->currentRow());
    if (row.isEmpty()) { NdMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择一行")); return; }
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("修改技术通知"), {
        {QStringLiteral("record_date"), QStringLiteral("日期"), FDate, QString(), {}},
        {QStringLiteral("person_name"), QStringLiteral("名字"), FText, QString(), {}},
        {QStringLiteral("product_text"), QStringLiteral("产品（量产产品，从产品库选择）"), FProducts, QString(), {}},
        {QStringLiteral("summary"), QStringLiteral("描述"), FText, QString(), {}},
        {QStringLiteral("details"), QStringLiteral("具体细节（可粘贴图片）"), FRich, QString(), {}}
    }, row);
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_notice"), args)) reloadNotice();
}

void TechPage::deleteNotice()
{
    const QJsonObject row = currentRow(m_noticeTable, m_noticeTable->currentRow());
    if (row.isEmpty()) return;
    if (!NdMessageBox::question(this, QStringLiteral("确认"), QStringLiteral("删除这条技术通知？")))
        return;
    if (write(QStringLiteral("delete_notice"), row)) reloadNotice();
}

void TechPage::reloadProjects()
{
    if (!m_projectList) return;
    m_projectRows = query(QStringLiteral("list_projects"));
    renderProjects();
}

void TechPage::renderProjects()
{
    if (!m_projectList) return;
    const int oldId = m_selectedProjectId;
    const QString keyword = m_edtProjectSearch ? m_edtProjectSearch->text().trimmed() : QString();
    struct Item { QString priority; QJsonObject row; int tier; QDate lastActivity; };
    QList<Item> active;
    QList<Item> finished;
    QList<Item> stale;
    for (const QJsonValue &v : m_projectRows) {
        const QJsonObject p = v.toObject();
        if (!keyword.isEmpty()) {
            const QString hay = p.value(QStringLiteral("project_name")).toString()
                + p.value(QStringLiteral("project_code")).toString()
                + p.value(QStringLiteral("category")).toString()
                + p.value(QStringLiteral("status")).toString()
                + p.value(QStringLiteral("owner")).toString()
                + p.value(QStringLiteral("customer")).toString();
            if (!hay.contains(keyword, Qt::CaseInsensitive)) continue;
        }
        const bool hasPlans = p.value(QStringLiteral("plan_count")).toInt() > 0;
        const QDate lastActivity = QDate::fromString(
            p.value(QStringLiteral("last_item_date")).toString(), Qt::ISODate);
        const Item it{projectPriority(p), p, hasPlans ? 0 : 1, lastActivity};
        const QString group = techProjectGroup(p);
        if (group == QStringLiteral("已完成")) finished.append(it);
        else if (group == QStringLiteral("折叠")) stale.append(it);
        else active.append(it);
    }
    const QStringList order = {QStringLiteral("紧急"), QStringLiteral("高"),
                               QStringLiteral("中"), QStringLiteral("低"), QStringLiteral("完成")};
    auto byPriority = [&order](const Item &a, const Item &b) {
        if (a.tier != b.tier) return a.tier < b.tier; // 有计划优先
        if (a.tier == 1 && a.lastActivity != b.lastActivity)
            return a.lastActivity > b.lastActivity; // 无计划按近期工作日志
        const int pa = order.indexOf(a.priority);
        const int pb = order.indexOf(b.priority);
        if (pa != pb) return pa < pb;
        return a.lastActivity > b.lastActivity;
    };
    std::sort(active.begin(), active.end(), byPriority);
    std::sort(finished.begin(), finished.end(), byPriority);
    std::sort(stale.begin(), stale.end(), byPriority);

    m_projectList->clear();
    auto addProjectItem = [this](const Item &it) {
        const QString name = it.row.value(QStringLiteral("project_name")).toString();
        const QString status = it.row.value(QStringLiteral("status")).toString();
        const int progress = it.row.value(QStringLiteral("progress")).toInt();
        const bool hasPlans = it.row.value(QStringLiteral("plan_count")).toInt() > 0;
        QListWidgetItem *w = new QListWidgetItem(name, m_projectList);
        w->setSizeHint(QSize(230, 58));
        w->setData(Qt::UserRole, it.row.value(QStringLiteral("id")).toInt());
        w->setData(Qt::UserRole + 1, it.priority);
        w->setData(Qt::UserRole + 2, name);
        w->setData(Qt::UserRole + 3, status);
        w->setData(Qt::UserRole + 4, progress);
        w->setData(TechProjectHasPlansRole, hasPlans);
        const QString statusText = status.isEmpty() ? QStringLiteral("未设置状态") : status;
        w->setToolTip(hasPlans
            ? QStringLiteral("%1\n优先级：%2\n状态：%3\n进度：%4%")
                  .arg(name, it.priority, statusText).arg(progress)
            : QStringLiteral("%1\n优先级：%2\n状态：%3")
                  .arg(name, it.priority, statusText));
    };
    auto addGroup = [this, &addProjectItem](const QString &group, const QList<Item> &list) {
        if (list.isEmpty()) return;
        const bool expanded = !m_collapsedGroups.contains(group);
        QListWidgetItem *h = new QListWidgetItem(group, m_projectList);
        h->setFlags(Qt::ItemIsEnabled);   // 不可选中，点击只切换展开/收起
        h->setSizeHint(QSize(230, 30));
        h->setData(Qt::UserRole, 0);
        h->setData(TechProjectGroupRole, group);
        h->setData(TechProjectGroupCountRole, list.size());
        h->setData(TechProjectGroupExpandedRole, expanded);
        h->setToolTip(expanded ? QStringLiteral("点击收起该分类")
                               : QStringLiteral("点击展开该分类"));
        if (expanded)
            for (const Item &it : list) addProjectItem(it);
    };
    for (const Item &it : active) addProjectItem(it);
    addGroup(QStringLiteral("已完成"), finished);
    addGroup(QStringLiteral("折叠"), stale);
    if (oldId > 0) selectProject(oldId);
}

void TechPage::onProjectSelected()
{
    m_selectedProjectId = currentProjectId();
    reloadProjectData();
}

void TechPage::addProject()
{
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("新增项目"), {
        {QStringLiteral("project_name"), QStringLiteral("项目名"), FText, QString(), {}},
        {QStringLiteral("project_code"), QStringLiteral("项目编号"), FText, QString(), {}},
        {QStringLiteral("category"), QStringLiteral("分类"), FCombo, QStringLiteral("软件"),
         {QStringLiteral("结构"), QStringLiteral("软件"), QStringLiteral("硬件"),
          QStringLiteral("工艺"), QStringLiteral("测试"), QStringLiteral("综合")}},
        {QStringLiteral("owner"), QStringLiteral("负责人"), FText, QString(), {}},
        {QStringLiteral("customer"), QStringLiteral("客户"), FText, QString(), {}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("进行中"),
         {QStringLiteral("未开始"), QStringLiteral("进行中"), QStringLiteral("暂停"),
          QStringLiteral("完成"), QStringLiteral("取消")}},
        {QStringLiteral("no_plan"), QStringLiteral("无固定时间节点"), FCombo, QStringLiteral("否"),
         {QStringLiteral("否"), QStringLiteral("是")}},
        {QStringLiteral("target_date"), QStringLiteral("目标日期"), FDate, QString(), {}},
        {QStringLiteral("description"), QStringLiteral("项目描述"), FMulti, QString(), {}}
    }, QJsonObject());
    if (args.isEmpty()) return;
    QJsonObject a = args;
    if (a.value(QStringLiteral("no_plan")).toString() == QStringLiteral("是"))
        a[QStringLiteral("target_date")] = QString();
    if (write(QStringLiteral("save_project"), a)) {
        reloadProjects();
        selectProject(a.value(QStringLiteral("id")).toInt(0));
    }
}

void TechPage::editProject()
{
    const int pid = currentProjectId();
    if (pid <= 0) { NdMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择项目")); return; }
    QJsonObject row;
    const QJsonArray projects = query(QStringLiteral("list_projects"));
    for (const QJsonValue &v : projects) {
        const QJsonObject p = v.toObject();
        if (p.value(QStringLiteral("id")).toInt() == pid) { row = p; break; }
    }
    if (row.isEmpty()) return;
    if (row.value(QStringLiteral("no_plan")).toBool())
        row[QStringLiteral("no_plan")] = QStringLiteral("是");
    else
        row[QStringLiteral("no_plan")] = QStringLiteral("否");
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("修改项目"), {
        {QStringLiteral("project_name"), QStringLiteral("项目名"), FText, QString(), {}},
        {QStringLiteral("project_code"), QStringLiteral("项目编号"), FText, QString(), {}},
        {QStringLiteral("category"), QStringLiteral("分类"), FCombo, QStringLiteral("软件"),
         {QStringLiteral("结构"), QStringLiteral("软件"), QStringLiteral("硬件"),
          QStringLiteral("工艺"), QStringLiteral("测试"), QStringLiteral("综合")}},
        {QStringLiteral("owner"), QStringLiteral("负责人"), FText, QString(), {}},
        {QStringLiteral("customer"), QStringLiteral("客户"), FText, QString(), {}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("进行中"),
         {QStringLiteral("未开始"), QStringLiteral("进行中"), QStringLiteral("暂停"),
          QStringLiteral("完成"), QStringLiteral("取消")}},
        {QStringLiteral("no_plan"), QStringLiteral("无固定时间节点"), FCombo, QStringLiteral("否"),
         {QStringLiteral("否"), QStringLiteral("是")}},
        {QStringLiteral("target_date"), QStringLiteral("目标日期"), FDate, QString(), {}},
        {QStringLiteral("description"), QStringLiteral("项目描述"), FMulti, QString(), {}}
    }, row);
    if (args.isEmpty()) return;
    QJsonObject a = args;
    if (a.value(QStringLiteral("no_plan")).toString() == QStringLiteral("是"))
        a[QStringLiteral("target_date")] = QString();
    if (write(QStringLiteral("save_project"), a)) {
        reloadProjects();
        selectProject(pid);
    }
}

void TechPage::deleteProject()
{
    const int pid = currentProjectId();
    if (pid <= 0) return;
    if (!NdMessageBox::question(this, QStringLiteral("确认"),
                                QStringLiteral("删除该项目及其全部工作日志、问题、计划？")))
        return;
    QJsonObject args;
    args[QStringLiteral("id")] = pid;
    if (write(QStringLiteral("delete_project"), args)) {
        m_selectedProjectId = -1;
        reloadProjects();
        reloadProjectData();
    }
}

void TechPage::reloadProjectData()
{
    const int pid = currentProjectId();
    QJsonObject project;
    const QJsonArray projects = query(QStringLiteral("list_projects"));
    for (const QJsonValue &v : projects) {
        const QJsonObject p = v.toObject();
        if (p.value(QStringLiteral("id")).toInt() == pid) { project = p; break; }
    }
    if (project.isEmpty()) {
        setProjectTitle(QStringLiteral(
            "<div style='color:#8B98B0;padding:8px 0;'>请从左侧选择项目</div>"));
        m_itemTable->setRowCount(0);
        m_itemDetail->clear();
        m_issueTable->setRowCount(0);
        m_planTable->setRowCount(0);
        return;
    }
    const QString target = dateText(project.value(QStringLiteral("target_date"))).isEmpty()
        ? QStringLiteral("无固定节点")
        : dateText(project.value(QStringLiteral("target_date")));
    const QString name = project.value(QStringLiteral("project_name")).toString().toHtmlEscaped();
    const QString code = project.value(QStringLiteral("project_code")).toString().toHtmlEscaped();
    const QString status = project.value(QStringLiteral("status")).toString().toHtmlEscaped();
    setProjectTitle(QStringLiteral(
        "<div>"
        "<div style='font-size:16px;font-weight:bold;color:#43CF7C;'>%1</div>"
        "<div style='margin-top:7px;color:#9AA7C0;'>"
        "编号：%2　状态：%3　总进度：%4%　目标：%5"
        "</div></div>")
        .arg(name, code.isEmpty() ? QStringLiteral("—") : code,
             status.isEmpty() ? QStringLiteral("—") : status)
        .arg(project.value(QStringLiteral("progress")).toInt())
        .arg(target));

    QJsonObject arg;
    arg[QStringLiteral("project_id")] = pid;
    fillTable(m_itemTable, query(QStringLiteral("list_items"), arg),
              {QStringLiteral("item_date"), QStringLiteral("category"), QStringLiteral("title"),
               QStringLiteral("status"), QStringLiteral("owner")},
              {QStringLiteral("日期"), QStringLiteral("分类"), QStringLiteral("标题"),
               QStringLiteral("状态"), QStringLiteral("负责人")});
    m_itemTable->horizontalHeader()->setStretchLastSection(false);
    m_itemTable->setColumnWidth(0, 130);
    m_itemTable->setColumnWidth(1, 120);
    m_itemTable->setColumnWidth(2, 260);
    m_itemTable->setColumnWidth(3, 100);
    m_itemTable->setColumnWidth(4, 120);
    m_itemTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    m_itemTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
    m_itemTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_itemTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
    m_itemTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Fixed);
    showItemDetail();
    fillTable(m_issueTable, query(QStringLiteral("list_issues"), arg),
              {QStringLiteral("found_date"), QStringLiteral("issue_type"), QStringLiteral("title"),
               QStringLiteral("severity"), QStringLiteral("status"), QStringLiteral("assignee"),
               QStringLiteral("due_date"), QStringLiteral("description")},
              {QStringLiteral("发现日期"), QStringLiteral("类型"), QStringLiteral("标题"),
               QStringLiteral("严重度"), QStringLiteral("状态"), QStringLiteral("负责人"),
               QStringLiteral("截止"), QStringLiteral("描述")});
    fillTable(m_planTable, query(QStringLiteral("list_plans"), arg),
              {QStringLiteral("node_name"), QStringLiteral("original_date"),
               QStringLiteral("planned_date"), QStringLiteral("planned_progress"),
               QStringLiteral("status"), QStringLiteral("completed_date"),
               QStringLiteral("delay_days"), QStringLiteral("delay_reason"),
               QStringLiteral("sort_no")},
              {QStringLiteral("节点"), QStringLiteral("原计划"), QStringLiteral("当前计划"),
               QStringLiteral("目标进度"), QStringLiteral("状态"), QStringLiteral("完成日期"),
               QStringLiteral("延期天数"), QStringLiteral("原因"), QStringLiteral("顺序")});
}

void TechPage::showItemDetail()
{
    if (!m_itemDetail) return;
    const QJsonObject row = currentRow(m_itemTable, m_itemTable->currentRow());
    if (row.isEmpty()) {
        m_itemDetail->clear();
        return;
    }
    QString content = row.value(QStringLiteral("content")).toString();
    if (content.trimmed().startsWith(QLatin1Char('<'))) {
        QTextDocument doc;
        doc.setHtml(content);
        content = doc.toPlainText();
    }
    if (content.trimmed().isEmpty()) content = QStringLiteral("（无详细内容）");
    const QString html = QStringLiteral(
        "<div style='color:#9AA7C0;'>%1　%2　状态：%3　负责人：%4</div>"
        "<div style='font-size:15px;font-weight:bold;color:#43CF7C;margin:6px 0 8px 0;'>%5</div>"
        "<div style='color:#D6DEEC;line-height:1.6;'>%6</div>")
        .arg(row.value(QStringLiteral("item_date")).toString().toHtmlEscaped(),
             row.value(QStringLiteral("category")).toString().toHtmlEscaped(),
             row.value(QStringLiteral("status")).toString().toHtmlEscaped(),
             row.value(QStringLiteral("owner")).toString().toHtmlEscaped(),
             row.value(QStringLiteral("title")).toString().toHtmlEscaped())
        .arg(content.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")));
    m_itemDetail->setHtml(html);
}

void TechPage::addItem()
{
    QJsonObject initial;
    initial[QStringLiteral("project_id")] = currentProjectId();
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("新增工作日志"), {
        {QStringLiteral("item_date"), QStringLiteral("日期"), FDate, QString(), {}},
        {QStringLiteral("category"), QStringLiteral("分类"), FCombo, QStringLiteral("软件"),
         {QStringLiteral("结构"), QStringLiteral("软件"), QStringLiteral("硬件"),
          QStringLiteral("工艺"), QStringLiteral("测试"), QStringLiteral("其他")}},
        {QStringLiteral("title"), QStringLiteral("标题"), FText, QString(), {}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("待处理"),
         {QStringLiteral("待处理"), QStringLiteral("进行中"), QStringLiteral("已完成"), QStringLiteral("取消")}},
        {QStringLiteral("owner"), QStringLiteral("负责人"), FText, QString(), {}},
        {QStringLiteral("content"), QStringLiteral("内容"), FMulti, QString(), {}}
    }, initial);
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_item"), args)) reloadProjectData();
}

void TechPage::editItem()
{
    const QJsonObject row = currentRow(m_itemTable, m_itemTable->currentRow());
    if (row.isEmpty()) return;
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("修改工作日志"), {
        {QStringLiteral("item_date"), QStringLiteral("日期"), FDate, QString(), {}},
        {QStringLiteral("category"), QStringLiteral("分类"), FCombo, QStringLiteral("软件"),
         {QStringLiteral("结构"), QStringLiteral("软件"), QStringLiteral("硬件"),
          QStringLiteral("工艺"), QStringLiteral("测试"), QStringLiteral("其他")}},
        {QStringLiteral("title"), QStringLiteral("标题"), FText, QString(), {}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("待处理"),
         {QStringLiteral("待处理"), QStringLiteral("进行中"), QStringLiteral("已完成"), QStringLiteral("取消")}},
        {QStringLiteral("owner"), QStringLiteral("负责人"), FText, QString(), {}},
        {QStringLiteral("content"), QStringLiteral("内容"), FMulti, QString(), {}}
    }, row);
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_item"), args)) reloadProjectData();
}

void TechPage::deleteItem()
{
    const QJsonObject row = currentRow(m_itemTable, m_itemTable->currentRow());
    if (row.isEmpty()) return;
    if (!NdMessageBox::question(this, QStringLiteral("确认"), QStringLiteral("删除该工作日志？")))
        return;
    if (write(QStringLiteral("delete_item"), row)) reloadProjectData();
}

void TechPage::addIssue()
{
    QJsonObject initial;
    initial[QStringLiteral("project_id")] = currentProjectId();
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("新增项目问题"), {
        {QStringLiteral("found_date"), QStringLiteral("发现日期"), FDate, QString(), {}},
        {QStringLiteral("issue_type"), QStringLiteral("类型"), FCombo, QStringLiteral("开发问题"),
         {QStringLiteral("开发问题"), QStringLiteral("客户问题"), QStringLiteral("量产问题"),
          QStringLiteral("供应商问题"), QStringLiteral("其他")}},
        {QStringLiteral("title"), QStringLiteral("标题"), FText, QString(), {}},
        {QStringLiteral("severity"), QStringLiteral("严重度"), FCombo, QStringLiteral("中"),
         {QStringLiteral("高"), QStringLiteral("中"), QStringLiteral("低")}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("待处理"),
         {QStringLiteral("待处理"), QStringLiteral("处理中"), QStringLiteral("已解决"), QStringLiteral("关闭")}},
        {QStringLiteral("assignee"), QStringLiteral("负责人"), FText, QString(), {}},
        {QStringLiteral("due_date"), QStringLiteral("截止日期"), FDate, QString(), {}},
        {QStringLiteral("description"), QStringLiteral("问题描述"), FMulti, QString(), {}},
        {QStringLiteral("solution"), QStringLiteral("解决方案"), FMulti, QString(), {}}
    }, initial);
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_issue"), args)) {
        reloadProjects();
        reloadProjectData();
    }
}

void TechPage::editIssue()
{
    const QJsonObject row = currentRow(m_issueTable, m_issueTable->currentRow());
    if (row.isEmpty()) return;
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("修改项目问题"), {
        {QStringLiteral("found_date"), QStringLiteral("发现日期"), FDate, QString(), {}},
        {QStringLiteral("issue_type"), QStringLiteral("类型"), FCombo, QStringLiteral("开发问题"),
         {QStringLiteral("开发问题"), QStringLiteral("客户问题"), QStringLiteral("量产问题"),
          QStringLiteral("供应商问题"), QStringLiteral("其他")}},
        {QStringLiteral("title"), QStringLiteral("标题"), FText, QString(), {}},
        {QStringLiteral("severity"), QStringLiteral("严重度"), FCombo, QStringLiteral("中"),
         {QStringLiteral("高"), QStringLiteral("中"), QStringLiteral("低")}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("待处理"),
         {QStringLiteral("待处理"), QStringLiteral("处理中"), QStringLiteral("已解决"), QStringLiteral("关闭")}},
        {QStringLiteral("assignee"), QStringLiteral("负责人"), FText, QString(), {}},
        {QStringLiteral("due_date"), QStringLiteral("截止日期"), FDate, QString(), {}},
        {QStringLiteral("description"), QStringLiteral("问题描述"), FMulti, QString(), {}},
        {QStringLiteral("solution"), QStringLiteral("解决方案"), FMulti, QString(), {}}
    }, row);
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_issue"), args)) {
        reloadProjects();
        reloadProjectData();
    }
}

void TechPage::deleteIssue()
{
    const QJsonObject row = currentRow(m_issueTable, m_issueTable->currentRow());
    if (row.isEmpty()) return;
    if (!NdMessageBox::question(this, QStringLiteral("确认"), QStringLiteral("删除该项目问题？")))
        return;
    if (write(QStringLiteral("delete_issue"), row)) {
        reloadProjects();
        reloadProjectData();
    }
}

void TechPage::addPlan()
{
    QJsonObject initial;
    initial[QStringLiteral("project_id")] = currentProjectId();
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("新增项目计划节点"), {
        {QStringLiteral("node_name"), QStringLiteral("节点名称"), FText, QString(), {}},
        {QStringLiteral("planned_date"), QStringLiteral("计划日期"), FDate, QString(), {}},
        {QStringLiteral("planned_progress"), QStringLiteral("目标进度"), FInt, QStringLiteral("0"), {}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("待办"),
         {QStringLiteral("待办"), QStringLiteral("延期"), QStringLiteral("完成"), QStringLiteral("取消")}}
    }, initial);
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_plan"), args)) {
        reloadProjects();
        reloadProjectData();
    }
}

void TechPage::editPlan()
{
    const QJsonObject row = currentRow(m_planTable, m_planTable->currentRow());
    if (row.isEmpty()) return;
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("修改项目计划节点"), {
        {QStringLiteral("node_name"), QStringLiteral("节点名称"), FText, QString(), {}},
        {QStringLiteral("planned_date"), QStringLiteral("计划日期"), FDate, QString(), {}},
        {QStringLiteral("planned_progress"), QStringLiteral("目标进度"), FInt, QStringLiteral("0"), {}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("待办"),
         {QStringLiteral("待办"), QStringLiteral("延期"), QStringLiteral("完成"), QStringLiteral("取消")}}
    }, row);
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_plan"), args)) {
        reloadProjects();
        reloadProjectData();
    }
}

void TechPage::deletePlan()
{
    const QJsonObject row = currentRow(m_planTable, m_planTable->currentRow());
    if (row.isEmpty()) return;
    if (!NdMessageBox::question(this, QStringLiteral("确认"), QStringLiteral("删除该计划节点及其变更记录？")))
        return;
    if (write(QStringLiteral("delete_plan"), row)) {
        reloadProjects();
        reloadProjectData();
    }
}

void TechPage::completePlan()
{
    const QJsonObject row = currentRow(m_planTable, m_planTable->currentRow());
    if (row.isEmpty()) return;
    if (write(QStringLiteral("complete_plan"), row)) {
        reloadProjects();
        reloadProjectData();
    }
}

void TechPage::delayPlan()
{
    const QJsonObject row = currentRow(m_planTable, m_planTable->currentRow());
    if (row.isEmpty()) return;
    bool ok = false;
    const int days = QInputDialog::getInt(this, QStringLiteral("推迟计划节点"),
                                          QStringLiteral("推迟天数："), 1, 1, 3650, 1, &ok);
    if (!ok) return;
    const QString reason = QInputDialog::getMultiLineText(
        this, QStringLiteral("推迟原因"), QStringLiteral("请填写推迟原因（必填）："));
    if (reason.trimmed().isEmpty()) {
        NdMessageBox::warning(this, QStringLiteral("推迟原因"), QStringLiteral("推迟原因不能为空"));
        return;
    }
    if (!NdMessageBox::question(this, QStringLiteral("确认推迟"),
                                QStringLiteral("当前节点及后续未完成节点将整体顺延 %1 天，是否继续？")
                                    .arg(days)))
        return;
    QJsonObject args = row;
    args[QStringLiteral("delay_days")] = days;
    args[QStringLiteral("delay_reason")] = reason.trimmed();
    if (write(QStringLiteral("delay_plan"), args)) {
        reloadProjects();
        reloadProjectData();
    }
}

void TechPage::movePlanUp()
{
    const int row = m_planTable ? m_planTable->currentRow() : -1;
    if (row < 0) return;
    if (row == 0) return;   // 已是第一个节点，无需上移
    const QJsonObject args = currentRow(m_planTable, row);
    if (args.isEmpty()) return;
    QJsonObject a = args;
    a[QStringLiteral("direction")] = QStringLiteral("up");
    if (write(QStringLiteral("reorder_plan"), a)) {
        reloadProjects();
        reloadProjectData();
        m_planTable->selectRow(row - 1);
    }
}

void TechPage::movePlanDown()
{
    const int row = m_planTable ? m_planTable->currentRow() : -1;
    if (row < 0 || !m_planTable) return;
    if (row >= m_planTable->rowCount() - 1) return;   // 已是最后一个节点
    const QJsonObject args = currentRow(m_planTable, row);
    if (args.isEmpty()) return;
    QJsonObject a = args;
    a[QStringLiteral("direction")] = QStringLiteral("down");
    if (write(QStringLiteral("reorder_plan"), a)) {
        reloadProjects();
        reloadProjectData();
        m_planTable->selectRow(row + 1);
    }
}

// ==================== 项目 / 量产导入 ====================
// 与研发过程的「项目管理」独立：技术部在这里汇总资料、记录办公室评审、按零件号维护
// 采购图纸版本，并发布生产 / 采购 / 质量状态；网页端只读，不做在线审批。
QWidget *TechPage::buildLandingPage()
{
    QWidget *page = new QWidget(this);
    QHBoxLayout *root = new QHBoxLayout(page);

    auto toolRow = [this](QVBoxLayout *lay, QWidget *parent,
                          const QStringList &labels, const QList<bool> &danger) {
        QHBoxLayout *h = new QHBoxLayout();
        QList<QPushButton *> out;
        for (int i = 0; i < labels.size(); ++i) {
            QPushButton *b = new QPushButton(labels.at(i), parent);
            b->setObjectName(danger.value(i) ? QStringLiteral("btnDanger")
                                             : QStringLiteral("btnEntry"));
            h->addWidget(b);
            out << b;
            m_writeButtons << b;
        }
        h->addStretch();
        lay->addLayout(h);
        return out;
    };
    // 在 toolRow 刚添加的按钮行末尾（stretch 之后）追加上线表风格输入框 + 搜索按钮。
    auto appendSearch = [](QVBoxLayout *lay, QWidget *parent, QLineEdit *&edit,
                           const QString &placeholder) -> QPushButton * {
        QHBoxLayout *h = qobject_cast<QHBoxLayout *>(lay->itemAt(lay->count() - 1)->layout());
        if (!h) return nullptr;
        h->addSpacing(12);
        edit = new QLineEdit(parent);
        edit->setPlaceholderText(placeholder);
        edit->setFixedWidth(220);
        edit->setClearButtonEnabled(true);
        h->addWidget(edit);
        QPushButton *btn = new QPushButton(QStringLiteral("搜 索"), parent);
        btn->setObjectName(QStringLiteral("btnSearch"));
        btn->setCursor(Qt::PointingHandCursor);
        h->addWidget(btn);
        return btn;
    };
    auto browser = [](QWidget *parent) {
        QTextBrowser *b = new QTextBrowser(parent);
        b->setObjectName(QStringLiteral("techConfirmBrowser"));
        b->setReadOnly(true);
        return b;
    };
    auto table = [](QWidget *parent) {
        QTableWidget *t = new QTableWidget(0, 1, parent);
        t->setObjectName(QStringLiteral("techTable"));
        return t;
    };
    auto sectionTip = [](QWidget *parent, const QString &text) {
        QLabel *l = new QLabel(text, parent);
        l->setWordWrap(true);
        l->setObjectName(QStringLiteral("techSectionTitle"));
        return l;
    };

    QWidget *left = new QWidget(page);
    QVBoxLayout *ll = new QVBoxLayout(left);
    m_edtLandingSearch = new QLineEdit(left);
    m_edtLandingSearch->setPlaceholderText(QStringLiteral("搜索项目名 / 编号 / 状态"));
    m_edtLandingSearch->setClearButtonEnabled(true);
    ll->addWidget(m_edtLandingSearch);
    ll->addWidget(sectionTip(left, QStringLiteral("项目落地 · 量产导入")));
    m_landingProjectList = new QListWidget(left);
    m_landingProjectList->setObjectName(QStringLiteral("techProjectList"));
    ll->addWidget(m_landingProjectList, 1);
    const QList<QPushButton *> projectBtns = toolRow(
        ll, left,
        {QStringLiteral("新增项目落地"), QStringLiteral("修改项目落地"), QStringLiteral("删除")},
        {false, false, true});

    QWidget *right = new QWidget(page);
    QVBoxLayout *rl = new QVBoxLayout(right);
    QTabWidget *tabs = new QTabWidget(right);
    tabs->setObjectName(QStringLiteral("techInnerTabs"));
    tabs->setAttribute(Qt::WA_StyledBackground, true);
    tabs->tabBar()->setAttribute(Qt::WA_StyledBackground, true);

    QWidget *overview = new QWidget(tabs);
    QVBoxLayout *ol = new QVBoxLayout(overview);
    const QList<QPushButton *> overviewBtns = toolRow(
        ol, overview, {QStringLiteral("发布当前状态"), QStringLiteral("刷新")}, {false, false});
    ol->addWidget(sectionTip(overview, QStringLiteral(
        "技术部维护：资料齐套 → 办公室评审 → 会后拍照上传 → 发布状态；"
        "生产 / 质量 / 采购在网页端只读查看，不设在线审批。")));
    m_landingStatus = browser(overview);
    ol->addWidget(m_landingStatus, 1);
    tabs->addTab(overview, QStringLiteral("项目总览"));

    QWidget *docPage = new QWidget(tabs);
    QVBoxLayout *dl = new QVBoxLayout(docPage);
    const QList<QPushButton *> docBtns = toolRow(
        dl, docPage,
        {QStringLiteral("新增资料"), QStringLiteral("修改"), QStringLiteral("删除"),
         QStringLiteral("打开文件"), QStringLiteral("打开所在目录")},
        {false, false, true, false, false});
    QSplitter *docSplit = new QSplitter(Qt::Vertical, docPage);
    m_landingDocTable = table(docPage);
    m_landingDocDetail = browser(docPage);
    docSplit->addWidget(m_landingDocTable);
    docSplit->addWidget(m_landingDocDetail);
    docSplit->setStretchFactor(0, 3);
    docSplit->setStretchFactor(1, 2);
    dl->addWidget(docSplit, 1);
    tabs->addTab(docPage, QStringLiteral("资料中心"));

    QWidget *partPage = new QWidget(tabs);
    QVBoxLayout *pl = new QVBoxLayout(partPage);
    const QList<QPushButton *> partBtns = toolRow(
        pl, partPage,
        {QStringLiteral("新增零件"), QStringLiteral("从总BOM更新"), QStringLiteral("修改"),
         QStringLiteral("删除"), QStringLiteral("打开图纸")},
        {false, false, true, true, false});
    QPushButton *partSearchBtn = appendSearch(
        pl, partPage, m_edtLandingPartSearch, QStringLiteral("零件号 / 名称 / 供应商 / 备注…"));
    pl->addWidget(sectionTip(partPage, QStringLiteral(
        "采购图纸按零件号管理：可从资料中心的总产品BOM同步零件，存货编号 / 存货全名 / 存货产地 / 存货型号"
        "分别对应零件号 / 零件名称 / 供应商 / 备注；每个零件单独维护图纸版本与图纸文件（可选择或拖入）。")));
    QSplitter *partSplit = new QSplitter(Qt::Vertical, partPage);
    QWidget *partTop = new QWidget(partPage);
    QVBoxLayout *ptl = new QVBoxLayout(partTop);
    QSplitter *partTopSplit = new QSplitter(Qt::Vertical, partTop);
    m_landingPartTable = table(partTop);
    m_landingPartDetail = browser(partTop);
    partTopSplit->addWidget(m_landingPartTable);
    partTopSplit->addWidget(m_landingPartDetail);
    partTopSplit->setStretchFactor(0, 3);
    partTopSplit->setStretchFactor(1, 1);
    ptl->addWidget(partTopSplit, 1);
    partSplit->addWidget(partTop);
    QTabWidget *partSub = new QTabWidget(partPage);
    partSub->setObjectName(QStringLiteral("techInnerTabs"));
    QWidget *revPage = new QWidget(partSub);
    QVBoxLayout *rvl = new QVBoxLayout(revPage);
    const QList<QPushButton *> revBtns = toolRow(
        rvl, revPage,
        {QStringLiteral("新增图纸版本 / 变更"), QStringLiteral("修改"), QStringLiteral("删除")},
        {false, false, true});
    QPushButton *revSearchBtn = appendSearch(
        rvl, revPage, m_edtLandingRevSearch, QStringLiteral("零件号 / 变更编号 / 版本 / 原因 / 责任人…"));
    m_landingRevTable = table(revPage);
    rvl->addWidget(m_landingRevTable, 1);
    partSub->addTab(revPage, QStringLiteral("零件图纸版本 / 变更"));
    QWidget *moldPage = new QWidget(partSub);
    QVBoxLayout *mol = new QVBoxLayout(moldPage);
    const QList<QPushButton *> moldBtns = toolRow(
        mol, moldPage,
        {QStringLiteral("新增开模"), QStringLiteral("修改"), QStringLiteral("删除")},
        {false, false, true});
    m_landingMoldTable = table(moldPage);
    mol->addWidget(m_landingMoldTable, 1);
    partSub->addTab(moldPage, QStringLiteral("开模记录"));
    partSplit->addWidget(partSub);
    partSplit->setStretchFactor(0, 2);
    partSplit->setStretchFactor(1, 3);
    pl->addWidget(partSplit, 1);
    tabs->addTab(partPage, QStringLiteral("采购图纸"));

    QWidget *reviewPage = new QWidget(tabs);
    QVBoxLayout *rel = new QVBoxLayout(reviewPage);
    const QList<QPushButton *> reviewBtns = toolRow(
        rel, reviewPage,
        {QStringLiteral("新增评审"), QStringLiteral("修改"), QStringLiteral("删除"),
         QStringLiteral("设为当前评审"), QStringLiteral("生成版本快照")},
        {false, false, true, false, false});
    QSplitter *reviewSplit = new QSplitter(Qt::Vertical, reviewPage);
    m_landingReviewTable = table(reviewPage);
    reviewSplit->addWidget(m_landingReviewTable);
    QWidget *reviewLower = new QWidget(reviewPage);
    QVBoxLayout *low = new QVBoxLayout(reviewLower);
    // 电子评审单：本版物料的问题与改进要求（选中哪一轮评审就显示哪一轮的明细）
    QWidget *findingBar = new QWidget(reviewLower);
    QHBoxLayout *fbLay = new QHBoxLayout(findingBar);
    fbLay->setContentsMargins(0, 0, 0, 0);
    fbLay->addWidget(sectionTip(findingBar,
        QStringLiteral("本版物料问题及改进要求（关联采购图纸零件号 + 图纸版本）")));
    fbLay->addStretch(1);
    QPushButton *btnFindingAdd = new QPushButton(QStringLiteral("新增问题"), findingBar);
    QPushButton *btnFindingEdit = new QPushButton(QStringLiteral("修改"), findingBar);
    QPushButton *btnFindingDel = new QPushButton(QStringLiteral("删除"), findingBar);
    btnFindingDel->setObjectName(QStringLiteral("btnDanger"));
    for (QPushButton *b : {btnFindingAdd, btnFindingEdit, btnFindingDel})
        fbLay->addWidget(b);
    m_landingFindingTable = table(reviewLower);
    m_landingFindingTable->setMinimumHeight(150);
    m_landingSnapshotTable = table(reviewLower);
    m_landingSnapshotTable->setMinimumHeight(150);
    m_landingReviewDetail = browser(reviewLower);
    m_landingReviewDetail->setMinimumHeight(120);
    // 三块内容纵向堆叠太挤：问题清单与快照左右并排，详情放下方可拖动
    QWidget *findingBox = new QWidget(reviewLower);
    QVBoxLayout *findingLay = new QVBoxLayout(findingBox);
    findingLay->setContentsMargins(0, 0, 0, 0);
    findingLay->addWidget(findingBar);
    findingLay->addWidget(m_landingFindingTable, 1);
    QWidget *snapBox = new QWidget(reviewLower);
    QVBoxLayout *snapLay = new QVBoxLayout(snapBox);
    snapLay->setContentsMargins(0, 0, 0, 0);
    snapLay->addWidget(sectionTip(snapBox,
        QStringLiteral("本次评审采用的零件版本清单（快照）")));
    snapLay->addWidget(m_landingSnapshotTable, 1);
    QSplitter *midSplit = new QSplitter(Qt::Horizontal, reviewLower);
    midSplit->addWidget(findingBox);
    midSplit->addWidget(snapBox);
    midSplit->setStretchFactor(0, 3);
    midSplit->setStretchFactor(1, 2);
    low->addWidget(midSplit, 3);
    low->addWidget(m_landingReviewDetail, 2);
    reviewSplit->addWidget(reviewLower);
    reviewSplit->setStretchFactor(0, 2);
    reviewSplit->setStretchFactor(1, 3);
    rel->addWidget(reviewSplit, 1);
    tabs->addTab(reviewPage, QStringLiteral("评审记录"));

    QWidget *changePage = new QWidget(tabs);
    QVBoxLayout *chl = new QVBoxLayout(changePage);
    const QList<QPushButton *> changeBtns = toolRow(
        chl, changePage,
        {QStringLiteral("新增更改记录"), QStringLiteral("修改"), QStringLiteral("删除")},
        {false, false, true});
    QSplitter *changeSplit = new QSplitter(Qt::Vertical, changePage);
    m_landingChangeTable = table(changePage);
    m_landingChangeDetail = browser(changePage);
    changeSplit->addWidget(m_landingChangeTable);
    changeSplit->addWidget(m_landingChangeDetail);
    changeSplit->setStretchFactor(0, 3);
    changeSplit->setStretchFactor(1, 2);
    chl->addWidget(changeSplit, 1);
    tabs->addTab(changePage, QStringLiteral("更改记录"));

    QWidget *sumPage = new QWidget(tabs);
    QVBoxLayout *sul = new QVBoxLayout(sumPage);
    sul->addWidget(sectionTip(sumPage, QStringLiteral(
        "本页只读汇总：数据来自「采购图纸 → 零件号」下的图纸版本变更与开模记录，不重复录入。")));
    m_landingSummaryTable = table(sumPage);
    sul->addWidget(m_landingSummaryTable, 1);
    tabs->addTab(sumPage, QStringLiteral("变更 / 开模汇总"));

    rl->addWidget(tabs, 1);
    QSplitter *split = new QSplitter(page);
    split->addWidget(left);
    split->addWidget(right);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->setSizes({280, 900});
    root->addWidget(split, 1);

    const QStringList yesNo = {QStringLiteral("是"), QStringLiteral("否")};
    // 项目状态只保留四个对外口径：资料准备中/有新问题都归「待评审」，
    // 临时方案生产归「有条件通过」，量产确认归「评审通过」。
    const QStringList projectStates = {
        QStringLiteral("待评审"), QStringLiteral("有条件通过"),
        QStringLiteral("评审通过"), QStringLiteral("暂停 / 冻结")};
    // 需要重新评审时新建一条「待评审」项目落地，不再单独保留该评审状态。
    const QStringList reviewResults = {
        QStringLiteral("未评审"), QStringLiteral("通过"), QStringLiteral("有条件通过"),
        QStringLiteral("不通过")};
    const QStringList produceStates = {
        QStringLiteral("不可生产"), QStringLiteral("可按正式方案生产"),
        QStringLiteral("可按临时方案生产"), QStringLiteral("待重新评审")};
    const QStringList purchaseStates = {
        QStringLiteral("图纸待发布"), QStringLiteral("可按当前图纸采购"),
        QStringLiteral("新版图纸冻结"), QStringLiteral("临时采购方案生效")};
    const QStringList changeStates = {
        QStringLiteral("待解决"), QStringLiteral("临时方案生效"), QStringLiteral("已解决"),
        QStringLiteral("已关闭"), QStringLiteral("需重新评审")};
    // 资料中心只放静态资料：采购图纸按零件号走「采购图纸」页，
    // 更改记录 / 评审记录有各自的结构化页签，不在这里重复建文档。
    // 产品图纸已通过项目关联产品 → 图纸板块自动带出只读行，不在此重复录入。
    const QStringList docTypes = {
        QStringLiteral("电子BOM"), QStringLiteral("物料BOM"), QStringLiteral("总产品BOM"),
        QStringLiteral("作业指导书"), QStringLiteral("其他")};
    // 资料类型 → 父级文件夹（磁盘目录只按父级建一层，子类型只在文件名体现）
    const QMap<QString, QString> docTypeParentDir = {
        {QStringLiteral("电子BOM"),    QStringLiteral("产品BOM")},
        {QStringLiteral("物料BOM"),    QStringLiteral("产品BOM")},
        {QStringLiteral("总产品BOM"),  QStringLiteral("产品BOM")},
        {QStringLiteral("作业指导书"), QStringLiteral("作业指导书")},
        {QStringLiteral("其他"),       QStringLiteral("其他")},
    };
    const QStringList partStates = {
        QStringLiteral("已生效"), QStringLiteral("待评审"), QStringLiteral("冻结"),
        QStringLiteral("停用")};
    const QStringList moldStates = {
        QStringLiteral("立项"), QStringLiteral("打样"), QStringLiteral("验证中"),
        QStringLiteral("完成"), QStringLiteral("量产")};
    const QStringList sources = {
        QStringLiteral("评审"), QStringLiteral("生产"), QStringLiteral("质量"),
        QStringLiteral("采购"), QStringLiteral("技术")};

    const QList<FieldDef> fProject = {
        fieldDef("product_text", "关联图纸板块产品（自动带出编码 / 名称+型号 / 型号 / 图纸）", FProjectProduct),
        fieldDef("project_name", "项目名称", FText),
        fieldDef("project_code", "项目编号", FText),
        fieldDef("customer", "客户", FText),
        fieldDef("product_model", "产品型号", FText),
        fieldDef("current_review", "当前评审版本", FText, "A0"),
        fieldDef("project_status", "项目状态", FCombo, "待评审", projectStates),
        fieldDef("review_result", "评审结论", FCombo, "未评审", reviewResults),
        fieldDef("produce_status", "生产状态", FCombo, "不可生产", produceStates),
        fieldDef("purchase_status", "采购状态", FCombo, "图纸待发布", purchaseStates),
        fieldDef("quality_status", "质量状态", FCombo, "未评审", reviewResults),
        fieldDef("temp_plan", "临时方案", FMulti),
        fieldDef("purchase_note", "采购说明", FMulti),
        fieldDef("notes", "备注", FMulti)};
    const QList<FieldDef> fStatus = {
        fieldDef("current_review", "当前评审版本", FText, "A0"),
        fieldDef("project_status", "项目状态", FCombo, "待评审", projectStates),
        fieldDef("review_result", "评审结论", FCombo, "未评审", reviewResults),
        fieldDef("produce_status", "生产状态", FCombo, "不可生产", produceStates),
        fieldDef("purchase_status", "采购状态", FCombo, "图纸待发布", purchaseStates),
        fieldDef("quality_status", "质量状态", FCombo, "未评审", reviewResults),
        fieldDef("temp_plan", "临时方案", FMulti),
        fieldDef("purchase_note", "采购说明", FMulti)};
    const QList<FieldDef> fDoc = {
        fieldDef("doc_type", "资料类型", FCombo, "其他", docTypes),
        fieldDef("src_file", "选择文件（按资料类型存放）", FDocBom),
        fieldDef("doc_name", "资料名称", FText),
        fieldDef("doc_version", "资料版本", FText),
        fieldDef("is_current", "当前生效", FCombo, "是", yesNo),
        fieldDef("review_version", "关联评审版本", FText),
        fieldDef("upload_date", "上传日期", FDate),
        fieldDef("uploader", "录入人", FText),
        fieldDef("remark", "备注", FMulti)};
    const QList<FieldDef> fPart = {
        fieldDef("part_no", "零件号", FText),
        fieldDef("part_name", "零件名称", FText),
        fieldDef("current_version", "当前图纸版本", FText),
        fieldDef("drawing_file", "图纸文件（可选择 / 拖入 / 打开）", FPartDrawing),
        fieldDef("version_status", "版本状态", FCombo, "已生效", partStates),
        fieldDef("supplier", "供应商", FText),
        fieldDef("effective_date", "生效日期", FDateEmpty),
        fieldDef("remark", "备注", FMulti),
        fieldDef("attachment", "示意图（可粘贴或拖入模型图片 / 照片）", FRich)};
    const QList<FieldDef> fRev = {
        fieldDef("part_no", "零件号", FText),
        fieldDef("change_no", "变更编号", FText),
        fieldDef("old_version", "原图纸版本", FText),
        fieldDef("new_version", "新图纸版本", FText),
        fieldDef("review_version", "引入评审版本", FText),
        fieldDef("change_date", "变更日期", FDate),
        fieldDef("reason", "变更原因 / 问题描述", FMulti),
        fieldDef("solution", "最终解决方案", FMulti),
        fieldDef("temp_plan", "临时方案", FMulti),
        fieldDef("impact", "影响范围（BOM / 图纸 / 采购 / 模具 / 工艺）", FMulti),
        fieldDef("status", "状态", FCombo, "待解决", changeStates),
        fieldDef("owner", "责任人", FText),
        fieldDef("apply_current", "同时设为该零件当前图纸版本", FCombo, "否", yesNo),
        fieldDef("attachment", "附件 / 照片（可直接粘贴图片）", FRich)};
    const QList<FieldDef> fMold = {
        fieldDef("part_no", "零件号", FText),
        fieldDef("mold_code", "模具编号", FText),
        fieldDef("supplier", "供应商", FText),
        fieldDef("reason", "开模原因", FMulti),
        fieldDef("status", "开模状态", FCombo, "立项", moldStates),
        fieldDef("drawing_version", "对应图纸版本", FText),
        fieldDef("plan_date", "计划完成日期", FDateEmpty),
        fieldDef("finish_date", "实际完成日期", FDateEmpty),
        fieldDef("cost", "费用", FText),
        fieldDef("attachment", "附件 / 照片（可直接粘贴图片）", FRich)};
    const QList<FieldDef> fReview = {
        // 版式对齐纸质《新品评审单》：抬头（型号/日期/数量/评审人员）→ 四部门意见及结论 + 签名/日期 → 结论与放行。
        fieldDef("review_version", "评审版本（A0 / A1 / A2 / A3）", FText, "A0"),
        fieldDef("review_date", "评审日期（日期：）", FDate),
        fieldDef("quantity", "数量", FText),
        fieldDef("attendees", "评审人员", FMulti),
        fieldDef("attachment_file", "会后附件：评审单扫描件 / 签字页（可直接拖入或选择文件）", FAttachFile),
        fieldDef("tech_opinion", "技术部 · 意见及结论（图纸和技术要求、结构、外观及安装方式、结构拆解、电气与耐久性）", FMulti),
        fieldDef("tech_signer", "技术部签名", FText),
        fieldDef("tech_sign_date", "技术部签名日期", FDateEmpty),
        fieldDef("produce_opinion", "生产部 · 意见及结论（人员能力、设备和工装夹具满足性、可制造性、可维修性、可测试性）", FMulti),
        fieldDef("produce_signer", "生产部签名", FText),
        fieldDef("produce_sign_date", "生产部签名日期", FDateEmpty),
        fieldDef("quality_opinion", "质量部 · 意见及结论（外观尺寸与图纸符合性、功能检测、执行标准的性能鉴定）", FMulti),
        fieldDef("quality_signer", "质量部签名", FText),
        fieldDef("quality_sign_date", "质量部签名日期", FDateEmpty),
        fieldDef("purchase_opinion", "采购部 · 意见及结论（物料特殊性、采购渠道、采购成本和周期）", FMulti),
        fieldDef("purchase_signer", "采购部签名", FText),
        fieldDef("purchase_sign_date", "采购部签名日期", FDateEmpty),
        fieldDef("conclusion", "会议结论", FCombo, "未评审", reviewResults),
        fieldDef("produce_allowed", "生产放行", FCombo, "不可生产", produceStates),
        fieldDef("purchase_allowed", "采购放行", FCombo, "图纸待发布", purchaseStates),
        fieldDef("temp_plan", "临时方案", FMulti),
        fieldDef("problems", "问题清单（可粘贴图片）", FRich),
        fieldDef("solutions", "解决方案 / 责任人 / 计划完成日期", FRich),
        fieldDef("attachment", "会后照片 / 白板（可粘贴图片）", FRich)};
    // 电子评审单明细：一条 = 某评审轮次下某个物料（零件号 + 图纸版本）的一个问题 + 改进要求。
    // 只记录本次评审的物料状态供大家查看，不记录提出部门和责任人。
    const QStringList findingStates = {QStringLiteral("待改进"), QStringLiteral("已改进"),
                                       QStringLiteral("已验证"), QStringLiteral("不改进")};
    const QList<FieldDef> fFinding = {
        fieldDef("part_no", "零件号（采购图纸）", FText),
        fieldDef("part_name", "零件名称", FText),
        fieldDef("drawing_version", "图纸版本", FText),
        fieldDef("review_version", "所属评审版本", FText),
        fieldDef("problem", "问题描述", FMulti),
        fieldDef("improvement", "改进要求 / 处理意见", FMulti),
        fieldDef("status", "状态", FCombo, "待改进", findingStates),
        fieldDef("remark", "备注", FMulti)};
    const QList<FieldDef> fChange = {
        fieldDef("change_no", "变更编号", FText),
        fieldDef("source", "来源", FCombo, "评审", sources),
        fieldDef("review_version", "关联评审版本", FText),
        fieldDef("part_no", "关联零件号", FText),
        fieldDef("title", "问题标题", FText),
        fieldDef("problem", "问题描述（可粘贴图片）", FRich),
        fieldDef("temp_plan", "临时方案", FMulti),
        fieldDef("solution", "最终解决方案（可粘贴图片）", FRich),
        fieldDef("impact", "影响范围", FMulti),
        fieldDef("owner", "责任人", FText),
        fieldDef("plan_date", "计划完成日期", FDateEmpty),
        fieldDef("finish_date", "实际完成日期", FDateEmpty),
        fieldDef("status", "状态", FCombo, "待解决", changeStates),
        fieldDef("attachment", "附件 / 照片（可直接粘贴图片）", FRich)};

    // 项目落地弹窗不使用半透明黑色遮罩，避免遮罩拦截文件拖放。
    auto dlg = [this](const QString &title, const QList<FieldDef> &fields,
                      const QJsonObject &init) {
        return showFieldsDialog(this, title, fields, init, true);
    };
    auto requireProject = [this]() {
        if (m_landingProjectId > 0) return true;
        NdMessageBox::information(this, QStringLiteral("提示"),
                                  QStringLiteral("请先在左侧选择项目"));
        return false;
    };
    auto requireRow = [this](QTableWidget *t, const QString &what) {
        const QJsonObject r = currentRow(t, t ? t->currentRow() : -1);
        if (r.isEmpty())
            NdMessageBox::information(this, QStringLiteral("提示"),
                                      QStringLiteral("请先选择%1").arg(what));
        return r;
    };
    auto projectRow = [this]() {
        for (const QJsonValue &v : m_landingProjects)
            if (v.toObject().value(QStringLiteral("id")).toInt() == m_landingProjectId)
                return v.toObject();
        return QJsonObject();
    };
    auto save = [this](const QString &kind, const QJsonObject &a) {
        if (write(kind, a)) reloadLanding();
    };
    auto withProject = [this](const QJsonObject &base) {
        QJsonObject a = base;
        a[QStringLiteral("project_id")] = m_landingProjectId;
        return a;
    };
    auto withPart = [this](const QJsonObject &base) {
        QJsonObject a = base;
        a[QStringLiteral("project_id")] = m_landingProjectId;
        const QJsonObject p = currentRow(m_landingPartTable,
                                         m_landingPartTable ? m_landingPartTable->currentRow() : -1);
        a[QStringLiteral("part_id")] = p.value(QStringLiteral("id")).toInt(-1);
        a[QStringLiteral("part_no")] = p.value(QStringLiteral("part_no")).toString();
        return a;
    };
    auto editRow = [this, dlg, requireRow, save](QTableWidget *t, const QString &what,
                                                 const QString &title,
                                                 const QList<FieldDef> &fields,
                                                 const QString &kind) {
        const QJsonObject r = requireRow(t, what);
        if (r.isEmpty()) return;
        if (r.value(QStringLiteral("_virtual")).toBool()) {
            NdMessageBox::information(this, QStringLiteral("提示"),
                QStringLiteral("该行来自图纸板块，只读；请到「图纸 → 图纸管理」修改或删除。"));
            return;
        }
        const QJsonObject a = dlg(title, fields, r);
        if (a.isEmpty()) return;
        save(kind, a);
    };
    auto removeRow = [this, requireRow, save](QTableWidget *t, const QString &what,
                                              const QString &kind) {
        const QJsonObject r = requireRow(t, what);
        if (r.isEmpty()) return;
        if (r.value(QStringLiteral("_virtual")).toBool()) {
            NdMessageBox::information(this, QStringLiteral("提示"),
                QStringLiteral("该行来自图纸板块，只读；请到「图纸 → 图纸管理」修改或删除。"));
            return;
        }
        if (!NdMessageBox::question(this, QStringLiteral("确认"),
                                    QStringLiteral("删除选中的%1？").arg(what)))
            return;
        save(kind, r);
    };

    connect(m_edtLandingSearch, &QLineEdit::textChanged, this, [this] { reloadLanding(); });
    connect(m_landingProjectList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0) return;
        QListWidgetItem *item = m_landingProjectList->item(row);
        if (!item) return;
        m_landingProjectId = item->data(Qt::UserRole).toInt();
        reloadLanding();
    });
    connect(projectBtns.at(0), &QPushButton::clicked, this, [=] {
        const QJsonObject a = dlg(QStringLiteral("新增项目落地"), fProject, QJsonObject());
        if (a.isEmpty()) return;
        save(QStringLiteral("save_landing_project"), a);
    });
    connect(projectBtns.at(1), &QPushButton::clicked, this, [=] {
        const QJsonObject r = projectRow();
        if (r.isEmpty()) { requireProject(); return; }
        const QJsonObject a = dlg(QStringLiteral("修改项目落地"), fProject, r);
        if (a.isEmpty()) return;
        save(QStringLiteral("save_landing_project"), a);
    });
    connect(projectBtns.at(2), &QPushButton::clicked, this, [=] {
        const QJsonObject r = projectRow();
        if (r.isEmpty()) { requireProject(); return; }
        if (!NdMessageBox::question(this, QStringLiteral("确认"),
                                    QStringLiteral("删除该项目及其资料、评审、零件、开模与更改记录？")))
            return;
        const int id = r.value(QStringLiteral("id")).toInt();
        save(QStringLiteral("delete_landing_project"), r);
        if (id == m_landingProjectId) m_landingProjectId = -1;
        reloadLanding();
    });
    connect(overviewBtns.at(0), &QPushButton::clicked, this, [=] {
        if (!requireProject()) return;
        const QJsonObject r = projectRow();
        const QJsonObject a = dlg(QStringLiteral("发布当前状态（技术部）"), fStatus, r);
        if (a.isEmpty()) return;
        save(QStringLiteral("save_landing_project"), a);
    });
    connect(overviewBtns.at(1), &QPushButton::clicked, this, [this] { reloadLanding(); });

    // 辅助：保存项目资料前，如果用户选了新文件，复制到 {storageRoot}/项目管理/{项目名}/{父级目录}/
    // 父级目录由 docTypeParentDir 映射决定（例如 doc_type="电子BOM" → 父级"产品BOM"文件夹），
    // 文件名自动带子类型前缀以便同一父级目录下区分不同资料类型。
    // 返回 true 表示可以继续保存；返回 false 表示复制失败，已弹窗，调用方应停止。
    auto prepareLandingDocFile = [this, projectRow, docTypeParentDir](
        QJsonObject &a, const QJsonObject *existing = nullptr) -> bool {
        const QString srcPath = a.value(QStringLiteral("_src_path")).toString();
        a.remove(QStringLiteral("_src_path"));
        a.remove(QStringLiteral("src_file"));   // 清除 UI 展示用字段
        // 如果没选新文件
        if (srcPath.isEmpty()) {
            // 修改时保留已有路径；新增时全部为空
            if (existing) {
                a[QStringLiteral("file_path")]   = existing->value(QStringLiteral("file_path"));
                a[QStringLiteral("stored_name")] = existing->value(QStringLiteral("stored_name"));
                a[QStringLiteral("orig_name")]   = existing->value(QStringLiteral("orig_name"));
            } else {
                a[QStringLiteral("file_path")]   = QString();
                a[QStringLiteral("stored_name")] = QString();
                a[QStringLiteral("orig_name")]   = QString();
            }
            return true;
        }
        // 用户选了新文件，执行复制
        const QJsonObject proj = projectRow();
        const QString projectName = proj.value(QStringLiteral("project_name")).toString();
        if (projectName.isEmpty()) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("当前项目没有名称，无法创建资料目录。"));
            return false;
        }
        const QString docType = a.value(QStringLiteral("doc_type")).toString();
        if (docType.isEmpty()) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("请先选择资料类型。"));
            return false;
        }
        // 查父级目录：doc_type → 父级文件夹，找不到则自身就是父级
        QString parentDir = docTypeParentDir.value(docType, docType);
        QFileInfo fi(srcPath);
        if (!fi.exists()) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("源文件不存在：\n%1").arg(srcPath));
            return false;
        }
        const QString landingDir = DatabaseManager::instance().landingDocDirectory();
        if (landingDir.isEmpty()) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("工作路径未配置，无法保存资料文件。"));
            return false;
        }
        const QString projDir = DatabaseManager::instance().landingDocProjectDir(projectName);
        const QString typeDir = QDir::cleanPath(projDir + QLatin1Char('/')
                                    + DatabaseManager::sanitizePathSegment(parentDir));
        if (!QDir().mkpath(typeDir)) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("无法创建目录：\n%1").arg(typeDir));
            return false;
        }
        // 构造目标文件名：子类型前缀 + 原文件名（便于同一父级目录下区分不同资料）
        const QString suffix = fi.suffix().isEmpty()
                                   ? QString()
                                   : (QLatin1Char('.') + fi.suffix());
        const QString baseNoSuffix = fi.completeBaseName();
        QString origName = fi.fileName();
        // 如果原文件名本身还没带子类型，自动加前缀
        const QString typePrefix = docType + QLatin1Char('_');
        QString finalBaseName;
        if (origName.startsWith(typePrefix) || origName.startsWith(docType)) {
            // 已经带了，直接用原名
            finalBaseName = baseNoSuffix;
        } else {
            finalBaseName = docType + QLatin1Char('_') + baseNoSuffix;
        }
        QString safeName = DatabaseManager::sanitizePathSegment(finalBaseName) + suffix;
        QString targetPath = QDir::cleanPath(typeDir + QLatin1Char('/') + safeName);
        // 重名自动加后缀
        int counter = 1;
        while (QFileInfo::exists(targetPath)) {
            QString baseName = DatabaseManager::sanitizePathSegment(finalBaseName)
                                   + QStringLiteral("(%1)").arg(counter++);
            safeName = baseName + suffix;
            targetPath = QDir::cleanPath(typeDir + QLatin1Char('/') + safeName);
        }
        // 如果是修改且原来有文件，且旧文件路径与新文件不同，删旧文件
        if (existing) {
            const QString oldRel = existing->value(QStringLiteral("file_path")).toString();
            if (!oldRel.isEmpty()) {
                const QString oldAbs = QDir::cleanPath(
                    DatabaseManager::instance().storageRoot() + QLatin1Char('/') + oldRel);
                if (QFileInfo::exists(oldAbs) && oldAbs != targetPath)
                    QFile::remove(oldAbs);
            }
        }
        if (!QFile::copy(srcPath, targetPath)) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("文件复制失败。请检查目录权限：\n%1").arg(typeDir));
            return false;
        }
        // 写数据库：file_path 存相对 storageRoot 的路径
        const QString relPath = QDir::cleanPath(
            QStringLiteral("项目管理/")
            + DatabaseManager::sanitizePathSegment(projectName)
            + QLatin1Char('/') + DatabaseManager::sanitizePathSegment(parentDir)
            + QLatin1Char('/') + safeName);
        a[QStringLiteral("file_path")]   = relPath;
        a[QStringLiteral("stored_name")] = safeName;
        a[QStringLiteral("orig_name")]   = origName;
        // 资料名称按用户口径固定为文件全名；资料版本默认取本次导入时间，允许手动改。
        a[QStringLiteral("doc_name")] = origName;
        if (a.value(QStringLiteral("doc_version")).toString().trimmed().isEmpty())
            a[QStringLiteral("doc_version")] =
                QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd"));
        return true;
    };

    // 采购图纸文件：选择或拖入后复制到 项目管理/<项目名>/采购图纸/<零件号>/，
    // 数据库只存相对 storageRoot 的路径，避免临时目录文件失效。
    auto prepareLandingPartDrawing = [this, projectRow](
        QJsonObject &a, const QJsonObject *existing = nullptr) -> bool {
        const QString srcPath = a.value(QStringLiteral("_src_path")).toString();
        a.remove(QStringLiteral("_src_path"));
        a.remove(QStringLiteral("src_file"));
        if (srcPath.isEmpty()) {
            if (existing) {
                a[QStringLiteral("drawing_file")] = existing->value(QStringLiteral("drawing_file"));
                a[QStringLiteral("drawing_name")] = existing->value(QStringLiteral("drawing_name"));
            }
            return true;
        }
        const QString projectName = projectRow().value(QStringLiteral("project_name")).toString();
        if (projectName.isEmpty()) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("当前项目没有名称，无法保存图纸文件。"));
            return false;
        }
        const QString partNo = a.value(QStringLiteral("part_no")).toString().trimmed();
        if (partNo.isEmpty()) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("请先填写零件号，再保存图纸文件。"));
            return false;
        }
        QFileInfo fi(srcPath);
        if (!fi.exists()) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("图纸文件不存在：\n%1").arg(srcPath));
            return false;
        }
        if (DatabaseManager::instance().landingDocDirectory().isEmpty()) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("工作路径未配置，无法保存图纸文件。"));
            return false;
        }
        const QString partDir = QDir::cleanPath(
            DatabaseManager::instance().landingDocProjectDir(projectName)
            + QLatin1Char('/') + QStringLiteral("采购图纸")
            + QLatin1Char('/') + DatabaseManager::sanitizePathSegment(partNo));
        if (!QDir().mkpath(partDir)) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("无法创建目录：\n%1").arg(partDir));
            return false;
        }
        const QString suffix = fi.suffix().isEmpty() ? QString()
                                                     : (QLatin1Char('.') + fi.suffix());
        const QString base = DatabaseManager::sanitizePathSegment(fi.completeBaseName());
        QString safeName = base + suffix;
        QString targetPath = QDir::cleanPath(partDir + QLatin1Char('/') + safeName);
        int counter = 1;
        while (QFileInfo::exists(targetPath)) {
            safeName = QStringLiteral("%1(%2)%3").arg(base).arg(counter++).arg(suffix);
            targetPath = QDir::cleanPath(partDir + QLatin1Char('/') + safeName);
        }
        if (existing) {
            const QString oldRel = existing->value(QStringLiteral("drawing_file")).toString();
            if (!oldRel.isEmpty()) {
                const QString oldAbs = QDir::cleanPath(
                    DatabaseManager::instance().storageRoot() + QLatin1Char('/') + oldRel);
                if (QFileInfo::exists(oldAbs) && oldAbs != targetPath)
                    QFile::remove(oldAbs);
            }
        }
        if (!QFile::copy(srcPath, targetPath)) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("图纸文件复制失败：\n%1").arg(partDir));
            return false;
        }
        const QString relPath = QStringLiteral("项目管理/")
            + DatabaseManager::sanitizePathSegment(projectName)
            + QStringLiteral("/采购图纸/")
            + DatabaseManager::sanitizePathSegment(partNo)
            + QLatin1Char('/') + safeName;
        a[QStringLiteral("drawing_file")] = relPath;
        a[QStringLiteral("drawing_name")] = fi.fileName();
        return true;
    };

    // 评审单附件：选择或拖入后复制到 项目管理/<项目名>/评审记录/<评审版本>/，
    // 数据库只存相对 storageRoot 的路径，避免临时目录文件失效。
    auto prepareLandingReviewAttachment = [this, projectRow](
        QJsonObject &a, const QJsonObject *existing = nullptr) -> bool {
        const QString srcPath = a.value(QStringLiteral("_src_path")).toString();
        a.remove(QStringLiteral("_src_path"));
        a.remove(QStringLiteral("src_file"));
        if (srcPath.isEmpty()) {
            if (existing) {
                a[QStringLiteral("attachment_file")] =
                    existing->value(QStringLiteral("attachment_file"));
                a[QStringLiteral("attachment_name")] =
                    existing->value(QStringLiteral("attachment_name"));
            }
            return true;
        }
        const QString projectName = projectRow().value(QStringLiteral("project_name")).toString();
        if (projectName.isEmpty()) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("当前项目没有名称，无法保存评审单附件。"));
            return false;
        }
        QFileInfo fi(srcPath);
        if (!fi.exists()) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("附件文件不存在：\n%1").arg(srcPath));
            return false;
        }
        if (DatabaseManager::instance().landingDocDirectory().isEmpty()) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("工作路径未配置，无法保存评审单附件。"));
            return false;
        }
        QString version = a.value(QStringLiteral("review_version")).toString().trimmed();
        if (version.isEmpty()) version = QStringLiteral("未标版本");
        const QString dir = QDir::cleanPath(
            DatabaseManager::instance().landingDocProjectDir(projectName)
            + QLatin1Char('/') + QStringLiteral("评审记录")
            + QLatin1Char('/') + DatabaseManager::sanitizePathSegment(version));
        if (!QDir().mkpath(dir)) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("无法创建目录：\n%1").arg(dir));
            return false;
        }
        const QString suffix = fi.suffix().isEmpty() ? QString()
                                                     : (QLatin1Char('.') + fi.suffix());
        const QString base = DatabaseManager::sanitizePathSegment(fi.completeBaseName());
        QString safeName = base + suffix;
        QString targetPath = QDir::cleanPath(dir + QLatin1Char('/') + safeName);
        int counter = 1;
        while (QFileInfo::exists(targetPath)) {
            safeName = QStringLiteral("%1(%2)%3").arg(base).arg(counter++).arg(suffix);
            targetPath = QDir::cleanPath(dir + QLatin1Char('/') + safeName);
        }
        if (existing) {
            const QString oldRel = existing->value(QStringLiteral("attachment_file")).toString();
            if (!oldRel.isEmpty()) {
                const QString oldAbs = QDir::cleanPath(
                    DatabaseManager::instance().storageRoot() + QLatin1Char('/') + oldRel);
                if (QFileInfo::exists(oldAbs) && oldAbs != targetPath)
                    QFile::remove(oldAbs);
            }
        }
        if (!QFile::copy(srcPath, targetPath)) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("附件文件复制失败：\n%1").arg(dir));
            return false;
        }
        a[QStringLiteral("attachment_file")] = QStringLiteral("项目管理/")
            + DatabaseManager::sanitizePathSegment(projectName)
            + QStringLiteral("/评审记录/")
            + DatabaseManager::sanitizePathSegment(version)
            + QLatin1Char('/') + safeName;
        a[QStringLiteral("attachment_name")] = fi.fileName();
        return true;
    };

    // 采购图纸从资料中心现有的「总产品BOM」同步，不再另开文件选择框：
    // 存货编号 / 存货全名 / 存货产地 / 存货型号 → 零件号 / 零件名称 / 供应商 / 备注。
    auto updatePartsFromBom = [this, requireProject]() {
        if (!requireProject()) return;
        QJsonObject qa;
        qa[QStringLiteral("project_id")] = m_landingProjectId;
        QJsonObject bomDoc;
        for (const QJsonValue &v : query(QStringLiteral("list_landing_docs"), qa)) {
            const QJsonObject d = v.toObject();
            if (d.value(QStringLiteral("doc_type")).toString() != QStringLiteral("总产品BOM"))
                continue;
            if (d.value(QStringLiteral("file_path")).toString().isEmpty())
                continue;
            bool better = bomDoc.isEmpty();
            if (!better) {
                const bool candCur = d.value(QStringLiteral("is_current")).toString()
                                     == QStringLiteral("是");
                const bool bestCur = bomDoc.value(QStringLiteral("is_current")).toString()
                                     == QStringLiteral("是");
                if (candCur != bestCur) {
                    better = candCur;
                } else {
                    const QString cv = d.value(QStringLiteral("doc_version")).toString();
                    const QString bv = bomDoc.value(QStringLiteral("doc_version")).toString();
                    if (cv != bv) {
                        better = cv > bv;
                    } else {
                        const QString cu = d.value(QStringLiteral("upload_date")).toString();
                        const QString bu = bomDoc.value(QStringLiteral("upload_date")).toString();
                        better = (cu != bu) ? (cu > bu)
                                            : (d.value(QStringLiteral("id")).toInt()
                                               > bomDoc.value(QStringLiteral("id")).toInt());
                    }
                }
            }
            if (better) bomDoc = d;
        }
        if (bomDoc.isEmpty()) {
            NdMessageBox::information(this, QStringLiteral("提示"),
                QStringLiteral("资料中心还没有带文件的「总产品BOM」，请先在资料中心新增资料并选择BOM文件。"));
            return;
        }
        const QString rel = bomDoc.value(QStringLiteral("file_path")).toString();
        const QString path = QDir::isAbsolutePath(rel)
            ? rel
            : QDir::cleanPath(DatabaseManager::instance().storageRoot() + QLatin1Char('/') + rel);
        if (!QFileInfo::exists(path)) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                QStringLiteral("资料中心的总BOM文件不存在：\n%1").arg(path));
            return;
        }
        QList<QStringList> rows;
        QString err;
        if (!XlsReader::read(path, rows, &err)) {
            NdMessageBox::warning(this, QStringLiteral("读取失败"),
                                  err.isEmpty() ? QStringLiteral("无法读取资料中心的总BOM文件") : err);
            return;
        }
        int header = -1;
        for (int i = 0; i < qMin(rows.size(), 20); ++i) {
            const QStringList &line = rows.at(i);
            if (line.contains(QStringLiteral("存货编号"))
                && (line.contains(QStringLiteral("存货全名"))
                    || line.contains(QStringLiteral("存货型号")))) {
                header = i;
                break;
            }
        }
        if (header < 0) {
            NdMessageBox::warning(this, QStringLiteral("读取失败"),
                QStringLiteral("未识别到总BOM表头，需包含「存货编号」「存货全名」或「存货型号」。"));
            return;
        }
        QHash<QString, int> idx;
        const QStringList &head = rows.at(header);
        for (int c = 0; c < head.size(); ++c)
            idx.insert(head.at(c).trimmed(), c);
        const auto col = [&idx](const QStringList &line, const QString &key) {
            const int c = idx.value(key, -1);
            return (c >= 0 && c < line.size()) ? line.at(c).trimmed() : QString();
        };
        QJsonArray parts;
        QStringList seen;
        for (int i = header + 1; i < rows.size(); ++i) {
            const QStringList &line = rows.at(i);
            const QString no = col(line, QStringLiteral("存货编号"));
            if (no.isEmpty() || seen.contains(no)) continue;
            seen << no;
            const QString name = col(line, QStringLiteral("存货全名"));
            const QString supplier = col(line, QStringLiteral("存货产地"));
            const QString model = col(line, QStringLiteral("存货型号"));
            QJsonObject p;
            p[QStringLiteral("part_no")] = no;
            p[QStringLiteral("part_name")] = name;
            p[QStringLiteral("supplier")] = supplier;
            p[QStringLiteral("remark")] = model.isEmpty()
                ? QString() : (QStringLiteral("存货型号：") + model);
            parts.append(p);
        }
        if (parts.isEmpty()) {
            NdMessageBox::information(this, QStringLiteral("提示"),
                                      QStringLiteral("未从资料中心总BOM中识别到有效零件行。"));
            return;
        }
        QHash<QString, QJsonObject> existing;
        for (const QJsonValue &v : query(QStringLiteral("list_landing_parts"), qa)) {
            const QJsonObject row = v.toObject();
            const QString no = row.value(QStringLiteral("part_no")).toString();
            if (!no.isEmpty()) existing.insert(no, row);
        }
        int fresh = 0;
        int changed = 0;
        for (const QJsonValue &v : parts) {
            const QJsonObject p = v.toObject();
            const QString no = p.value(QStringLiteral("part_no")).toString();
            if (!existing.contains(no)) { ++fresh; continue; }
            const QJsonObject old = existing.value(no);
            const bool nameChanged = !p.value(QStringLiteral("part_name")).toString().isEmpty()
                && p.value(QStringLiteral("part_name")).toString()
                   != old.value(QStringLiteral("part_name")).toString();
            const bool supplierChanged = !p.value(QStringLiteral("supplier")).toString().isEmpty()
                && p.value(QStringLiteral("supplier")).toString()
                   != old.value(QStringLiteral("supplier")).toString();
            const bool remarkChanged = !p.value(QStringLiteral("remark")).toString().isEmpty()
                && p.value(QStringLiteral("remark")).toString()
                   != old.value(QStringLiteral("remark")).toString();
            if (nameChanged || supplierChanged || remarkChanged) ++changed;
        }
        if (fresh <= 0 && changed <= 0) {
            NdMessageBox::information(this, QStringLiteral("提示"),
                QStringLiteral("总BOM与当前零件信息一致，无需更新。"));
            return;
        }
        const QString docName = bomDoc.value(QStringLiteral("doc_name")).toString();
        if (!NdMessageBox::question(this, QStringLiteral("确认"),
                QStringLiteral("资料中心总产品BOM「%1」包含 %2 个零件：新增 %3 个、更新 %4 个。"
                               "是否同步？手工维护的图纸版本、状态、图纸文件与示意图不会被覆盖。")
                    .arg(docName).arg(parts.size()).arg(fresh).arg(changed)))
            return;
        QJsonObject payload;
        payload[QStringLiteral("project_id")] = m_landingProjectId;
        payload[QStringLiteral("parts")] = parts;
        if (write(QStringLiteral("import_landing_parts_from_bom"), payload)) {
            reloadLanding();
            NdMessageBox::information(this, QStringLiteral("更新完成"),
                QStringLiteral("已从资料中心总产品BOM同步：新增 %1 个，更新 %2 个零件。")
                    .arg(fresh).arg(changed));
        }
    };

    connect(docBtns.at(0), &QPushButton::clicked, this, [=] {
        if (!requireProject()) return;
        QJsonObject init;
        init[QStringLiteral("uploader")] = DatabaseManager::instance().currentOperatorRaw();
        QJsonObject a = dlg(QStringLiteral("新增项目资料"), fDoc, init);
        if (a.isEmpty()) return;
        if (!prepareLandingDocFile(a)) return;
        save(QStringLiteral("save_landing_doc"), withProject(a));
    });
    connect(docBtns.at(1), &QPushButton::clicked, this, [=] {
        const QJsonObject r = requireRow(m_landingDocTable, QStringLiteral("资料"));
        if (r.isEmpty()) return;
        if (r.value(QStringLiteral("_virtual")).toBool()) {
            NdMessageBox::information(this, QStringLiteral("提示"),
                QStringLiteral("该行来自图纸板块，只读；请到「图纸 → 图纸管理」修改或删除。"));
            return;
        }
        QJsonObject a = dlg(QStringLiteral("修改项目资料"), fDoc, r);
        if (a.isEmpty()) return;
        if (!prepareLandingDocFile(a, &r)) return;
        save(QStringLiteral("save_landing_doc"), a);
    });
    connect(docBtns.at(2), &QPushButton::clicked, this, [=] {
        const QJsonObject r = requireRow(m_landingDocTable, QStringLiteral("资料"));
        if (r.isEmpty()) return;
        if (r.value(QStringLiteral("_virtual")).toBool()) {
            NdMessageBox::information(this, QStringLiteral("提示"),
                QStringLiteral("该行来自图纸板块，只读；请到「图纸 → 图纸管理」修改或删除。"));
            return;
        }
        if (!NdMessageBox::question(this, QStringLiteral("确认"),
                                    QStringLiteral("删除选中的资料？\n同时删除磁盘上的文件。")))
            return;
        // 删磁盘文件
        const QString oldPath = r.value(QStringLiteral("file_path")).toString();
        if (!oldPath.isEmpty()) {
            const QString abs = QDir::cleanPath(
                DatabaseManager::instance().storageRoot() + QLatin1Char('/') + oldPath);
            if (QFileInfo::exists(abs)) QFile::remove(abs);
        }
        save(QStringLiteral("delete_landing_doc"), r);
    });
    // 打开文件 / 打开所在目录（仅对有 file_path 的行生效，图纸板块只读行和未选文件的行跳过）
    auto resolveDocAbsPath = [this]() -> QString {
        const QJsonObject r = currentRow(m_landingDocTable,
                                         m_landingDocTable ? m_landingDocTable->currentRow() : -1);
        if (r.isEmpty()) return QString();
        if (r.value(QStringLiteral("_virtual")).toBool()) return QString();
        const QString rel = r.value(QStringLiteral("file_path")).toString();
        if (rel.isEmpty()) return QString();
        const QString abs = QDir::cleanPath(
            DatabaseManager::instance().storageRoot() + QLatin1Char('/') + rel);
        if (!QFileInfo::exists(abs)) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                QStringLiteral("磁盘文件不存在：\n%1\n可能已被手动移动或删除。").arg(abs));
            return QString();
        }
        return abs;
    };
    connect(docBtns.at(3), &QPushButton::clicked, this, [=] {
        const QString abs = resolveDocAbsPath();
        if (abs.isEmpty()) return;
        QDesktopServices::openUrl(QUrl::fromLocalFile(abs));
    });
    connect(docBtns.at(4), &QPushButton::clicked, this, [=] {
        const QString abs = resolveDocAbsPath();
        if (abs.isEmpty()) return;
        // Windows 用 explorer /select 定位到文件
        QProcess::startDetached(QStringLiteral("explorer"),
            {QStringLiteral("/select,"), QDir::toNativeSeparators(abs)});
    });

    connect(partBtns.at(0), &QPushButton::clicked, this, [=] {
        if (!requireProject()) return;
        QJsonObject a = dlg(QStringLiteral("新增采购图纸零件"), fPart, QJsonObject());
        if (a.isEmpty()) return;
        if (!prepareLandingPartDrawing(a)) return;
        save(QStringLiteral("save_landing_part"), withProject(a));
    });
    connect(partBtns.at(1), &QPushButton::clicked, this, [=] { updatePartsFromBom(); });
    connect(partBtns.at(2), &QPushButton::clicked, this, [=] {
        const QJsonObject r = requireRow(m_landingPartTable, QStringLiteral("零件号"));
        if (r.isEmpty()) return;
        if (r.value(QStringLiteral("_virtual")).toBool()) {
            NdMessageBox::information(this, QStringLiteral("提示"),
                QStringLiteral("该行来自图纸板块，只读；请到「图纸 → 图纸管理」修改或删除。"));
            return;
        }
        QJsonObject a = dlg(QStringLiteral("修改采购图纸零件"), fPart, r);
        if (a.isEmpty()) return;
        if (!prepareLandingPartDrawing(a, &r)) return;
        save(QStringLiteral("save_landing_part"), a);
    });
    connect(partBtns.at(3), &QPushButton::clicked, this, [=] {
        removeRow(m_landingPartTable, QStringLiteral("零件号"), QStringLiteral("delete_landing_part"));
    });
    connect(partBtns.at(4), &QPushButton::clicked, this, [=] {
        const QJsonObject r = currentRow(m_landingPartTable,
                                         m_landingPartTable ? m_landingPartTable->currentRow() : -1);
        if (r.isEmpty() || r.value(QStringLiteral("_virtual")).toBool()) return;
        const QString rel = r.value(QStringLiteral("drawing_file")).toString();
        if (rel.isEmpty()) {
            NdMessageBox::information(this, QStringLiteral("提示"),
                                      QStringLiteral("该零件尚未关联图纸文件。"));
            return;
        }
        const QString abs = QDir::isAbsolutePath(rel)
            ? rel
            : QDir::cleanPath(DatabaseManager::instance().storageRoot() + QLatin1Char('/') + rel);
        if (!QFileInfo::exists(abs)) {
            NdMessageBox::warning(this, QStringLiteral("提示"),
                                  QStringLiteral("图纸文件不存在：\n%1").arg(abs));
            return;
        }
        QDesktopServices::openUrl(QUrl::fromLocalFile(abs));
    });
    auto applyPartFilter = [this] {
        filterLandingTable(m_landingPartTable,
                           m_edtLandingPartSearch ? m_edtLandingPartSearch->text() : QString());
    };
    if (partSearchBtn)
        connect(partSearchBtn, &QPushButton::clicked, this, applyPartFilter);
    if (m_edtLandingPartSearch)
        connect(m_edtLandingPartSearch, &QLineEdit::returnPressed, this, applyPartFilter);
    connect(revBtns.at(0), &QPushButton::clicked, this, [=] {
        if (!requireProject()) return;
        const QJsonObject p = requireRow(m_landingPartTable, QStringLiteral("零件号"));
        if (p.isEmpty()) return;
        QJsonObject init;
        init[QStringLiteral("part_no")] = p.value(QStringLiteral("part_no")).toString();
        init[QStringLiteral("old_version")] = p.value(QStringLiteral("current_version")).toString();
        const QJsonObject a = dlg(QStringLiteral("新增零件图纸版本 / 变更"), fRev, init);
        if (a.isEmpty()) return;
        save(QStringLiteral("save_landing_part_rev"), withPart(a));
    });
    connect(revBtns.at(1), &QPushButton::clicked, this, [=] {
        editRow(m_landingRevTable, QStringLiteral("图纸版本"),
                QStringLiteral("修改零件图纸版本 / 变更"), fRev,
                QStringLiteral("save_landing_part_rev"));
    });
    connect(revBtns.at(2), &QPushButton::clicked, this, [=] {
        removeRow(m_landingRevTable, QStringLiteral("图纸版本"),
                  QStringLiteral("delete_landing_part_rev"));
    });
    auto applyRevFilter = [this] {
        filterLandingTable(m_landingRevTable,
                           m_edtLandingRevSearch ? m_edtLandingRevSearch->text() : QString());
    };
    if (revSearchBtn)
        connect(revSearchBtn, &QPushButton::clicked, this, applyRevFilter);
    if (m_edtLandingRevSearch)
        connect(m_edtLandingRevSearch, &QLineEdit::returnPressed, this, applyRevFilter);
    connect(moldBtns.at(0), &QPushButton::clicked, this, [=] {
        if (!requireProject()) return;
        const QJsonObject p = requireRow(m_landingPartTable, QStringLiteral("零件号"));
        if (p.isEmpty()) return;
        QJsonObject init;
        init[QStringLiteral("part_no")] = p.value(QStringLiteral("part_no")).toString();
        init[QStringLiteral("drawing_version")] = p.value(QStringLiteral("current_version")).toString();
        const QJsonObject a = dlg(QStringLiteral("新增开模记录"), fMold, init);
        if (a.isEmpty()) return;
        save(QStringLiteral("save_landing_mold"), withPart(a));
    });
    connect(moldBtns.at(1), &QPushButton::clicked, this, [=] {
        editRow(m_landingMoldTable, QStringLiteral("开模记录"),
                QStringLiteral("修改开模记录"), fMold, QStringLiteral("save_landing_mold"));
    });
    connect(moldBtns.at(2), &QPushButton::clicked, this, [=] {
        removeRow(m_landingMoldTable, QStringLiteral("开模记录"),
                  QStringLiteral("delete_landing_mold"));
    });

    connect(reviewBtns.at(0), &QPushButton::clicked, this, [=] {
        if (!requireProject()) return;
        QJsonObject a = dlg(QStringLiteral("新增评审会议记录"), fReview, QJsonObject());
        if (a.isEmpty()) return;
        if (!prepareLandingReviewAttachment(a)) return;
        save(QStringLiteral("save_landing_review"), withProject(a));
    });
    connect(reviewBtns.at(1), &QPushButton::clicked, this, [=] {
        const QJsonObject r = requireRow(m_landingReviewTable, QStringLiteral("评审记录"));
        if (r.isEmpty()) return;
        QJsonObject a = dlg(QStringLiteral("修改评审会议记录"), fReview, r);
        if (a.isEmpty()) return;
        if (!prepareLandingReviewAttachment(a, &r)) return;
        save(QStringLiteral("save_landing_review"), a);
    });
    connect(reviewBtns.at(2), &QPushButton::clicked, this, [=] {
        removeRow(m_landingReviewTable, QStringLiteral("评审记录"),
                  QStringLiteral("delete_landing_review"));
    });
    connect(reviewBtns.at(3), &QPushButton::clicked, this, [=] {
        const QJsonObject r = requireRow(m_landingReviewTable, QStringLiteral("评审记录"));
        if (r.isEmpty()) return;
        if (!NdMessageBox::question(this, QStringLiteral("确认"),
            QStringLiteral("把该评审设为当前生效版本，并将会议结论发布到项目总览？")))
            return;
        save(QStringLiteral("set_landing_current_review"), withProject(r));
    });
    connect(reviewBtns.at(4), &QPushButton::clicked, this, [=] {
        const QJsonObject r = requireRow(m_landingReviewTable, QStringLiteral("评审记录"));
        if (r.isEmpty()) return;
        save(QStringLiteral("snapshot_landing_review"), withProject(r));
    });

    connect(btnFindingAdd, &QPushButton::clicked, this, [=] {
        if (!m_loggedIn) return;
        const QJsonObject rv = requireRow(m_landingReviewTable, QStringLiteral("评审记录"));
        if (rv.isEmpty()) {
            NdMessageBox::information(this, QStringLiteral("提示"),
                                      QStringLiteral("请先在上方选择一条评审记录"));
            return;
        }
        QJsonObject init;
        init[QStringLiteral("review_version")] = jsonText(rv.value(QStringLiteral("review_version")));
        // 默认带出当前选中的采购图纸零件，减少手工输入
        const QJsonObject part = currentRow(m_landingPartTable,
                                            m_landingPartTable ? m_landingPartTable->currentRow() : -1);
        if (!part.isEmpty() && !part.value(QStringLiteral("_virtual")).toBool()) {
            init[QStringLiteral("part_id")] = part.value(QStringLiteral("id")).toInt();
            init[QStringLiteral("part_no")] = jsonText(part.value(QStringLiteral("part_no")));
            init[QStringLiteral("part_name")] = jsonText(part.value(QStringLiteral("part_name")));
            init[QStringLiteral("drawing_version")] =
                jsonText(part.value(QStringLiteral("current_version")));
        }
        const QJsonObject a = dlg(QStringLiteral("新增评审单物料问题"), fFinding, init);
        if (a.isEmpty()) return;
        QJsonObject payload = withProject(a);
        payload[QStringLiteral("review_id")] = rv.value(QStringLiteral("id")).toInt();
        if (jsonText(payload.value(QStringLiteral("review_version"))).isEmpty())
            payload[QStringLiteral("review_version")] = jsonText(rv.value(QStringLiteral("review_version")));
        save(QStringLiteral("save_landing_review_finding"), payload);
    });
    connect(btnFindingEdit, &QPushButton::clicked, this, [=] {
        if (m_loggedIn)
            editRow(m_landingFindingTable, QStringLiteral("评审单物料问题"),
                    QStringLiteral("修改评审单物料问题"), fFinding,
                    QStringLiteral("save_landing_review_finding"));
    });
    connect(btnFindingDel, &QPushButton::clicked, this, [=] {
        if (m_loggedIn)
            removeRow(m_landingFindingTable, QStringLiteral("评审单物料问题"),
                      QStringLiteral("delete_landing_review_finding"));
    });

    connect(changeBtns.at(0), &QPushButton::clicked, this, [=] {
        if (!requireProject()) return;
        const QJsonObject a = dlg(QStringLiteral("新增更改记录"), fChange, QJsonObject());
        if (a.isEmpty()) return;
        save(QStringLiteral("save_landing_change"), withProject(a));
    });
    connect(changeBtns.at(1), &QPushButton::clicked, this, [=] {
        editRow(m_landingChangeTable, QStringLiteral("更改记录"),
                QStringLiteral("修改更改记录"), fChange,
                QStringLiteral("save_landing_change"));
    });
    connect(changeBtns.at(2), &QPushButton::clicked, this, [=] {
        removeRow(m_landingChangeTable, QStringLiteral("更改记录"),
                  QStringLiteral("delete_landing_change"));
    });

    connect(m_landingDocTable, &QTableWidget::itemSelectionChanged,
            this, &TechPage::showLandingDocDetail);
    connect(m_landingPartTable, &QTableWidget::itemSelectionChanged,
            this, &TechPage::showLandingPartChildren);
    connect(m_landingReviewTable, &QTableWidget::itemSelectionChanged,
            this, &TechPage::showLandingReviewDetail);
    connect(m_landingChangeTable, &QTableWidget::itemSelectionChanged,
            this, &TechPage::showLandingChangeDetail);
    connect(m_landingDocTable, &QTableWidget::doubleClicked, this,
            [this, dlg, fDoc, prepareLandingDocFile, save] {
        if (!m_loggedIn) return;
        const QJsonObject r = currentRow(m_landingDocTable,
                                         m_landingDocTable->currentRow());
        if (r.isEmpty() || r.value(QStringLiteral("_virtual")).toBool()) return;
        QJsonObject a = dlg(QStringLiteral("修改项目资料"), fDoc, r);
        if (a.isEmpty()) return;
        if (!prepareLandingDocFile(a, &r)) return;
        save(QStringLiteral("save_landing_doc"), a);
    });
    connect(m_landingPartTable, &QTableWidget::doubleClicked, this, [=] {
        if (!m_loggedIn) return;
        const QJsonObject r = requireRow(m_landingPartTable, QStringLiteral("零件号"));
        if (r.isEmpty() || r.value(QStringLiteral("_virtual")).toBool()) return;
        QJsonObject a = dlg(QStringLiteral("修改采购图纸零件"), fPart, r);
        if (a.isEmpty()) return;
        if (!prepareLandingPartDrawing(a, &r)) return;
        save(QStringLiteral("save_landing_part"), a);
    });
    connect(m_landingRevTable, &QTableWidget::doubleClicked, this, [=] {
        if (m_loggedIn)
            editRow(m_landingRevTable, QStringLiteral("图纸版本"),
                    QStringLiteral("修改零件图纸版本 / 变更"), fRev,
                    QStringLiteral("save_landing_part_rev"));
    });
    connect(m_landingMoldTable, &QTableWidget::doubleClicked, this, [=] {
        if (m_loggedIn)
            editRow(m_landingMoldTable, QStringLiteral("开模记录"),
                    QStringLiteral("修改开模记录"), fMold,
                    QStringLiteral("save_landing_mold"));
    });
    connect(m_landingReviewTable, &QTableWidget::doubleClicked, this, [=] {
        if (m_loggedIn)
            editRow(m_landingReviewTable, QStringLiteral("评审记录"),
                    QStringLiteral("修改评审会议记录"), fReview,
                    QStringLiteral("save_landing_review"));
    });
    connect(m_landingChangeTable, &QTableWidget::doubleClicked, this, [=] {
        if (m_loggedIn)
            editRow(m_landingChangeTable, QStringLiteral("更改记录"),
                    QStringLiteral("修改更改记录"), fChange,
                    QStringLiteral("save_landing_change"));
    });
    return page;
}

void TechPage::showLandingPartChildren()
{
    if (!m_landingRevTable || !m_landingMoldTable) return;
    const QJsonObject p = currentRow(m_landingPartTable,
                                     m_landingPartTable ? m_landingPartTable->currentRow() : -1);
    QJsonObject args;
    args[QStringLiteral("part_id")] = p.value(QStringLiteral("id")).toInt(-1);
    fillTable(m_landingRevTable, query(QStringLiteral("list_landing_part_revs"), args),
              {QStringLiteral("part_no"), QStringLiteral("change_no"),
               QStringLiteral("old_version"), QStringLiteral("new_version"),
               QStringLiteral("review_version"), QStringLiteral("change_date"),
               QStringLiteral("reason"), QStringLiteral("status"), QStringLiteral("owner")},
              {QStringLiteral("零件号"), QStringLiteral("变更编号"), QStringLiteral("原版本"),
               QStringLiteral("新版本"), QStringLiteral("引入评审"), QStringLiteral("变更日期"),
               QStringLiteral("变更原因"), QStringLiteral("状态"), QStringLiteral("责任人")});
    filterLandingTable(m_landingRevTable,
                       m_edtLandingRevSearch ? m_edtLandingRevSearch->text() : QString());
    fillTable(m_landingMoldTable, query(QStringLiteral("list_landing_molds"), args),
              {QStringLiteral("part_no"), QStringLiteral("mold_code"),
               QStringLiteral("supplier"), QStringLiteral("status"),
               QStringLiteral("drawing_version"), QStringLiteral("plan_date"),
               QStringLiteral("finish_date"), QStringLiteral("cost")},
              {QStringLiteral("零件号"), QStringLiteral("模具编号"), QStringLiteral("供应商"),
               QStringLiteral("状态"), QStringLiteral("对应图纸版本"),
               QStringLiteral("计划完成"), QStringLiteral("实际完成"), QStringLiteral("费用")});
    if (!m_landingPartDetail) return;
    if (p.isEmpty()) {
        m_landingPartDetail->setHtml(QStringLiteral(
            "<div style='color:#8a90a6;padding:12px;'>点击零件查看该零件号下的示意图</div>"));
        return;
    }
    m_landingPartDetail->setHtml(QStringLiteral(
        "<div style='color:#43CF7C;font-weight:bold;font-size:14px;'>%1 · %2</div>"
        "<div style='font-size:13px;line-height:1.8;margin-top:6px;'>"
        "当前图纸版本：%3　版本状态：%4　供应商：%5　生效日期：%6</div>"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>备注</div>"
        "<div style='font-size:13px;'>%7</div>"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>示意图</div>"
        "<div style='font-size:13px;'>%8</div>")
        .arg(jsonText(p.value(QStringLiteral("part_no"))).toHtmlEscaped(),
             jsonText(p.value(QStringLiteral("part_name"))).toHtmlEscaped(),
             jsonText(p.value(QStringLiteral("current_version"))).toHtmlEscaped(),
             jsonText(p.value(QStringLiteral("version_status"))).toHtmlEscaped(),
             jsonText(p.value(QStringLiteral("supplier"))).toHtmlEscaped(),
             jsonText(p.value(QStringLiteral("effective_date"))).toHtmlEscaped(),
             landingRich(jsonText(p.value(QStringLiteral("remark")))),
             landingRich(jsonText(p.value(QStringLiteral("attachment"))))));
}

void TechPage::showLandingReviewDetail()
{
    const QJsonObject r = currentRow(m_landingReviewTable,
                                     m_landingReviewTable ? m_landingReviewTable->currentRow() : -1);
    QJsonObject args;
    args[QStringLiteral("review_id")] = r.value(QStringLiteral("id")).toInt(-1);
    fillTable(m_landingSnapshotTable,
              query(QStringLiteral("list_landing_review_parts"), args),
              {QStringLiteral("part_no"), QStringLiteral("part_name"),
               QStringLiteral("drawing_version"), QStringLiteral("changed"),
               QStringLiteral("remark")},
              {QStringLiteral("零件号"), QStringLiteral("零件名称"),
               QStringLiteral("本次采用图纸版本"), QStringLiteral("本次变更"),
               QStringLiteral("说明")});
    // 电子评审单：本轮评审的物料问题及改进要求（按零件号 + 图纸版本）
    fillTable(m_landingFindingTable,
              query(QStringLiteral("list_landing_review_findings"), args),
              {QStringLiteral("part_no"), QStringLiteral("part_name"),
               QStringLiteral("drawing_version"), QStringLiteral("problem"),
               QStringLiteral("improvement"), QStringLiteral("status"),
               QStringLiteral("remark")},
              {QStringLiteral("零件号"), QStringLiteral("零件名称"),
               QStringLiteral("图纸版本"), QStringLiteral("问题"),
               QStringLiteral("改进要求"), QStringLiteral("状态"),
               QStringLiteral("备注")});
    if (!m_landingReviewDetail) return;
    if (r.isEmpty()) {
        m_landingReviewDetail->setHtml(QStringLiteral(
            "<div style='color:#8a90a6;padding:12px;'>点击评审记录查看会议结论、意见摘要与会后照片</div>"));
        return;
    }
    auto opinionBlock = [&](const char *title, const char *opKey,
                            const char *signKey, const char *dateKey) {
        QString sign = jsonText(r.value(QLatin1String(signKey)));
        const QString date = jsonText(r.value(QLatin1String(dateKey)));
        if (sign.isEmpty()) sign = QStringLiteral("—");
        return QStringLiteral(
            "<div style='margin-top:6px;color:#B8C6DC;font-weight:bold;'>%1</div>"
            "<div style='font-size:13px;line-height:1.7;'>%2</div>"
            "<div style='font-size:12px;color:#8fa0bc;'>签名：%3　日期：%4</div>")
            .arg(QString::fromUtf8(title),
                 landingRich(jsonText(r.value(QLatin1String(opKey)))),
                 sign.toHtmlEscaped(),
                 date.isEmpty() ? QStringLiteral("—") : date.toHtmlEscaped());
    };
    QString attachHtml;
    const QString attachRel = jsonText(r.value(QStringLiteral("attachment_file")));
    if (!attachRel.isEmpty()) {
        const QString attachName = jsonText(r.value(QStringLiteral("attachment_name")));
        const QString absPath = QDir::cleanPath(
            DatabaseManager::instance().storageRoot() + QLatin1Char('/') + attachRel);
        attachHtml = QStringLiteral("<div>📎 %1<span style='color:#8fa0bc;'>（%2）</span></div>")
            .arg(attachName.isEmpty() ? QFileInfo(absPath).fileName() : attachName)
            .arg(attachRel);
    }
    attachHtml += landingRich(jsonText(r.value(QStringLiteral("attachment"))));
    const QString html = QStringLiteral(
        "<div style='color:#43CF7C;font-weight:bold;font-size:14px;'>"
        "评审 %1（%2） · 结论：%3</div>"
        "<table style='width:100%;border-collapse:collapse;font-size:13px;margin-top:6px;'>"
        "<tr><td style='color:#8fa0bc;width:90px;padding:3px 6px;'>数量</td>"
        "<td style='padding:3px 6px;'>%4</td></tr>"
        "<tr><td style='color:#8fa0bc;padding:3px 6px;'>评审人员</td>"
        "<td style='padding:3px 6px;'>%5</td></tr>"
        "<tr><td style='color:#8fa0bc;padding:3px 6px;'>生产放行</td>"
        "<td style='padding:3px 6px;'>%6</td></tr>"
        "<tr><td style='color:#8fa0bc;padding:3px 6px;'>采购放行</td>"
        "<td style='padding:3px 6px;'>%7</td></tr>"
        "<tr><td style='color:#8fa0bc;padding:3px 6px;'>临时方案</td>"
        "<td style='padding:3px 6px;'>%8</td></tr></table>"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>部门意见及结论</div>%9%10%11%12"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>问题清单</div>"
        "<div style='font-size:13px;line-height:1.7;'>%13</div>"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>解决方案</div>"
        "<div style='font-size:13px;line-height:1.7;'>%14</div>"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>会后附件（评审单扫描件 / 签字页 / 白板 / 会议照片）</div>"
        "<div style='font-size:13px;line-height:1.7;'>%15</div>")
        .arg(jsonText(r.value(QStringLiteral("review_version"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("review_date"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("conclusion"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("quantity"))).toHtmlEscaped(),
             landingRich(jsonText(r.value(QStringLiteral("attendees")))),
             jsonText(r.value(QStringLiteral("produce_allowed"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("purchase_allowed"))).toHtmlEscaped(),
             landingRich(jsonText(r.value(QStringLiteral("temp_plan")))),
             opinionBlock("技术部", "tech_opinion", "tech_signer", "tech_sign_date"),
             opinionBlock("生产部", "produce_opinion", "produce_signer", "produce_sign_date"),
             opinionBlock("质量部", "quality_opinion", "quality_signer", "quality_sign_date"),
             opinionBlock("采购部", "purchase_opinion", "purchase_signer", "purchase_sign_date"),
             landingRich(jsonText(r.value(QStringLiteral("problems")))),
             landingRich(jsonText(r.value(QStringLiteral("solutions")))),
             attachHtml);
    m_landingReviewDetail->setHtml(html);
}

void TechPage::showLandingDocDetail()
{
    if (!m_landingDocDetail) return;
    const QJsonObject r = currentRow(m_landingDocTable,
                                     m_landingDocTable ? m_landingDocTable->currentRow() : -1);
    if (r.isEmpty()) {
        m_landingDocDetail->setHtml(QStringLiteral(
            "<div style='color:#8a90a6;padding:12px;'>点击资料查看详情；选中后点工具栏「打开文件」或「打开所在目录」</div>"));
        return;
    }
    const QString origName = jsonText(r.value(QStringLiteral("orig_name")));
    const QString relPath = jsonText(r.value(QStringLiteral("file_path")));
    QString fileBlock;
    if (!relPath.isEmpty() && !r.value(QStringLiteral("_virtual")).toBool()) {
        const QString absPath = QDir::cleanPath(
            DatabaseManager::instance().storageRoot() + QLatin1Char('/') + relPath);
        const bool exists = QFileInfo::exists(absPath);
        fileBlock = QStringLiteral(
            "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>磁盘文件</div>"
            "<div style='font-size:13px;'>原文件名：<b>%1</b><br>"
            "存放路径：<code>%2</code><br>"
            "状态：<span style='color:%4;'>%5</span>"
            "<div style='margin-top:4px;color:#8a90a6;font-size:12px;'>"
            "点工具栏「打开文件」或「打开所在目录」按钮操作</div></div>")
            .arg(origName.toHtmlEscaped(),
                 QDir::toNativeSeparators(absPath).toHtmlEscaped(),
                 exists ? QStringLiteral("#43CF7C") : QStringLiteral("#ff6b6b"),
                 exists ? QStringLiteral("✓ 文件存在")
                        : QStringLiteral("✗ 文件不存在（可能被手动移动或删除）"));
    } else if (r.value(QStringLiteral("_virtual")).toBool()) {
        fileBlock = QStringLiteral(
            "<div style='margin-top:8px;color:#ffd166;font-weight:bold;'>来源</div>"
            "<div style='font-size:13px;'>图纸板块关联（只读，请到图纸板块打开原图）</div>");
    }
    m_landingDocDetail->setHtml(QStringLiteral(
        "<div style='color:#43CF7C;font-weight:bold;font-size:14px;'>%1 · %2</div>"
        "<div style='font-size:13px;line-height:1.8;margin-top:6px;'>"
        "类型：%3　版本：%4　当前生效：%5　关联评审：%6<br>"
        "上传日期：%7　录入人：%8</div>"
        "%9"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>备注</div>"
        "<div style='font-size:13px;'>%10</div>"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>附件 / 照片</div>"
        "<div style='font-size:13px;'>%11</div>")
        .arg(jsonText(r.value(QStringLiteral("doc_name"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("doc_version"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("doc_type"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("doc_version"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("is_current"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("review_version"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("upload_date"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("uploader"))).toHtmlEscaped(),
             fileBlock,
             landingRich(jsonText(r.value(QStringLiteral("remark")))),
             landingRich(jsonText(r.value(QStringLiteral("attachment"))))));
}

void TechPage::showLandingChangeDetail()
{
    if (!m_landingChangeDetail) return;
    const QJsonObject r = currentRow(m_landingChangeTable,
                                     m_landingChangeTable ? m_landingChangeTable->currentRow() : -1);
    if (r.isEmpty()) {
        m_landingChangeDetail->setHtml(QStringLiteral(
            "<div style='color:#8a90a6;padding:12px;'>点击更改记录查看问题、临时方案与最终解决方案</div>"));
        return;
    }
    m_landingChangeDetail->setHtml(QStringLiteral(
        "<div style='color:#43CF7C;font-weight:bold;font-size:14px;'>%1 · %2</div>"
        "<div style='font-size:13px;line-height:1.8;margin-top:6px;'>"
        "来源：%3　评审版本：%4　零件号：%5　状态：%6<br>"
        "责任人：%7　计划完成：%8　实际完成：%9</div>"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>问题描述</div>"
        "<div style='font-size:13px;'>%10</div>"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>临时方案</div>"
        "<div style='font-size:13px;'>%11</div>"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>最终解决方案</div>"
        "<div style='font-size:13px;'>%12</div>"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>影响范围</div>"
        "<div style='font-size:13px;'>%13</div>"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>附件 / 照片</div>"
        "<div style='font-size:13px;'>%14</div>")
        .arg(jsonText(r.value(QStringLiteral("change_no"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("title"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("source"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("review_version"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("part_no"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("status"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("owner"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("plan_date"))).toHtmlEscaped(),
             jsonText(r.value(QStringLiteral("finish_date"))).toHtmlEscaped(),
             landingRich(jsonText(r.value(QStringLiteral("problem")))),
             landingRich(jsonText(r.value(QStringLiteral("temp_plan")))),
             landingRich(jsonText(r.value(QStringLiteral("solution")))),
             landingRich(jsonText(r.value(QStringLiteral("impact")))),
             landingRich(jsonText(r.value(QStringLiteral("attachment"))))));
}

void TechPage::reloadLanding()
{
    if (!m_landingProjectList) return;
    m_landingProjects = query(QStringLiteral("list_landing_projects"));
    const QString kw = m_edtLandingSearch ? m_edtLandingSearch->text().trimmed() : QString();
    bool keepSelection = false;
    m_landingProjectList->blockSignals(true);
    m_landingProjectList->clear();
    for (const QJsonValue &v : m_landingProjects) {
        const QJsonObject p = v.toObject();
        const int id = p.value(QStringLiteral("id")).toInt();
        const QString name = jsonText(p.value(QStringLiteral("project_name")));
        const QString code = jsonText(p.value(QStringLiteral("project_code")));
        const QString state = jsonText(p.value(QStringLiteral("project_status")));
        if (!kw.isEmpty() && !name.contains(kw, Qt::CaseInsensitive)
            && !code.contains(kw, Qt::CaseInsensitive)
            && !state.contains(kw, Qt::CaseInsensitive))
            continue;
        QListWidgetItem *item = new QListWidgetItem(
            QStringLiteral("%1  [%2]").arg(name,
                jsonText(p.value(QStringLiteral("current_review")), QStringLiteral("A0"))),
            m_landingProjectList);
        item->setData(Qt::UserRole, id);
        item->setToolTip(QStringLiteral("%1 / %2 / %3").arg(code, state,
            jsonText(p.value(QStringLiteral("produce_status")))));
        if (id == m_landingProjectId) keepSelection = true;
    }
    if (!keepSelection) m_landingProjectId = -1;
    if (m_landingProjectId < 0 && m_landingProjectList->count() > 0)
        m_landingProjectId = m_landingProjectList->item(0)->data(Qt::UserRole).toInt();
    for (int i = 0; i < m_landingProjectList->count(); ++i) {
        if (m_landingProjectList->item(i)->data(Qt::UserRole).toInt() == m_landingProjectId) {
            m_landingProjectList->setCurrentRow(i);
            break;
        }
    }
    m_landingProjectList->blockSignals(false);

    QJsonObject args;
    args[QStringLiteral("project_id")] = m_landingProjectId;
    QJsonArray docs = query(QStringLiteral("list_landing_docs"), args);
    const QJsonArray parts = query(QStringLiteral("list_landing_parts"), args);
    const QJsonArray reviews = query(QStringLiteral("list_landing_reviews"), args);
    const QJsonArray changes = query(QStringLiteral("list_landing_changes"), args);
    const QJsonArray partChanges = query(QStringLiteral("list_landing_part_changes"), args);
    const QJsonArray molds = query(QStringLiteral("list_landing_mold_all"), args);
    // 项目落地已关联的产品图纸不在 tech_landing_doc 中重复建记录；这里作为只读行补进资料中心，
    // 修改 / 删除仍回图纸板块处理，避免项目里出现第二套图纸版本。
    const QJsonArray statusRows = query(QStringLiteral("landing_status"), args);
    const QJsonObject status = statusRows.isEmpty() ? QJsonObject() : statusRows.first().toObject();
    for (const QJsonValue &v : status.value(QStringLiteral("linked_drawings")).toArray()) {
        const QJsonObject d = v.toObject();
        if (d.value(QStringLiteral("source")).toString() != QStringLiteral("项目关联")) continue;
        const QString model = d.value(QStringLiteral("model")).toString();
        const QString productName = d.value(QStringLiteral("product_name")).toString();
        const QString date = d.value(QStringLiteral("drawing_date")).toString();
        QJsonObject o;
        o[QStringLiteral("doc_type")] = QStringLiteral("产品图纸");
        o[QStringLiteral("doc_name")] =
            (model.isEmpty() ? productName : model + QStringLiteral(" ") + d.value(QStringLiteral("type")).toString()).trimmed();
        o[QStringLiteral("doc_version")] = date;
        o[QStringLiteral("is_current")] = QStringLiteral("是");
        o[QStringLiteral("review_version")] = QString();
        o[QStringLiteral("upload_date")] = date;
        o[QStringLiteral("uploader")] = QStringLiteral("图纸板块");
        o[QStringLiteral("product_text")] =
            (model + (productName.isEmpty() ? QString() : QStringLiteral(" ") + productName)).trimmed();
        o[QStringLiteral("remark")] = QStringLiteral("项目关联（图纸板块只读，请到图纸板块修改）");
        o[QStringLiteral("_virtual")] = true;
        docs.append(o);
    }

    fillTable(m_landingDocTable, docs,
              {QStringLiteral("doc_type"), QStringLiteral("doc_name"),
               QStringLiteral("doc_version"), QStringLiteral("is_current"),
               QStringLiteral("review_version"), QStringLiteral("upload_date"),
               QStringLiteral("uploader"), QStringLiteral("remark"),
               QStringLiteral("file_path")},
              {QStringLiteral("资料类型"), QStringLiteral("名称"), QStringLiteral("版本"),
               QStringLiteral("当前生效"), QStringLiteral("关联评审"), QStringLiteral("上传日期"),
               QStringLiteral("录入人"), QStringLiteral("备注"), QStringLiteral("文件")});
    // 文件路径列（最后一列）隐藏，仅用于内部引用打开
    m_landingDocTable->setColumnHidden(m_landingDocTable->columnCount() - 1, true);
    fillTable(m_landingPartTable, parts,
              {QStringLiteral("part_no"), QStringLiteral("part_name"),
               QStringLiteral("current_version"), QStringLiteral("version_status"),
               QStringLiteral("supplier"), QStringLiteral("effective_date"),
               QStringLiteral("remark")},
              {QStringLiteral("零件号"), QStringLiteral("零件名称"), QStringLiteral("当前图纸版本"),
               QStringLiteral("版本状态"), QStringLiteral("供应商"), QStringLiteral("生效日期"),
               QStringLiteral("备注")});
    filterLandingTable(m_landingPartTable,
                       m_edtLandingPartSearch ? m_edtLandingPartSearch->text() : QString());
    fillTable(m_landingReviewTable, reviews,
              {QStringLiteral("review_version"), QStringLiteral("review_date"),
               QStringLiteral("is_current"), QStringLiteral("conclusion"),
               QStringLiteral("produce_allowed"), QStringLiteral("purchase_allowed"),
               QStringLiteral("attendees")},
              {QStringLiteral("评审版本"), QStringLiteral("评审日期"), QStringLiteral("是否当前"),
               QStringLiteral("会议结论"), QStringLiteral("生产放行"), QStringLiteral("采购放行"),
               QStringLiteral("参会人员")});
    for (int i = 0; i < m_landingReviewTable->rowCount(); ++i) {
        QTableWidgetItem *cell = m_landingReviewTable->item(i, 2);
        if (cell) cell->setText(cell->text() == QStringLiteral("1")
                                ? QStringLiteral("当前生效") : QStringLiteral("历史"));
    }
    // 评审表刷新后同步刷新「本版物料问题」明细（选中行可能被清空）
    showLandingReviewDetail();
    fillTable(m_landingChangeTable, changes,
              {QStringLiteral("change_no"), QStringLiteral("source"),
               QStringLiteral("review_version"), QStringLiteral("part_no"),
               QStringLiteral("title"), QStringLiteral("status"),
               QStringLiteral("owner"), QStringLiteral("plan_date")},
              {QStringLiteral("变更编号"), QStringLiteral("来源"), QStringLiteral("关联评审"),
               QStringLiteral("零件号"), QStringLiteral("问题标题"), QStringLiteral("状态"),
               QStringLiteral("责任人"), QStringLiteral("计划完成")});

    QJsonArray summary;
    for (const QJsonValue &v : partChanges) {
        const QJsonObject r = v.toObject();
        QJsonObject o;
        o[QStringLiteral("kind")] = QStringLiteral("零件变更");
        o[QStringLiteral("part_no")] = r.value(QStringLiteral("part_no"));
        o[QStringLiteral("part_name")] = r.value(QStringLiteral("part_name"));
        o[QStringLiteral("code")] = r.value(QStringLiteral("change_no"));
        o[QStringLiteral("version")] = QStringLiteral("%1 → %2")
            .arg(jsonText(r.value(QStringLiteral("old_version"))),
                 jsonText(r.value(QStringLiteral("new_version"))));
        o[QStringLiteral("status")] = r.value(QStringLiteral("status"));
        o[QStringLiteral("change_date")] = r.value(QStringLiteral("change_date"));
        o[QStringLiteral("note")] = r.value(QStringLiteral("reason"));
        summary.append(o);
    }
    for (const QJsonValue &v : molds) {
        const QJsonObject r = v.toObject();
        QJsonObject o;
        o[QStringLiteral("kind")] = QStringLiteral("开模记录");
        o[QStringLiteral("part_no")] = r.value(QStringLiteral("part_no"));
        o[QStringLiteral("part_name")] = r.value(QStringLiteral("part_name"));
        o[QStringLiteral("code")] = r.value(QStringLiteral("mold_code"));
        o[QStringLiteral("version")] = r.value(QStringLiteral("drawing_version"));
        o[QStringLiteral("status")] = r.value(QStringLiteral("status"));
        o[QStringLiteral("change_date")] = r.value(QStringLiteral("plan_date"));
        o[QStringLiteral("note")] = r.value(QStringLiteral("reason"));
        summary.append(o);
    }
    fillTable(m_landingSummaryTable, summary,
              {QStringLiteral("kind"), QStringLiteral("part_no"), QStringLiteral("part_name"),
               QStringLiteral("code"), QStringLiteral("version"), QStringLiteral("status"),
               QStringLiteral("change_date"), QStringLiteral("note")},
              {QStringLiteral("类型"), QStringLiteral("零件号"), QStringLiteral("零件名称"),
               QStringLiteral("编号"), QStringLiteral("图纸版本"), QStringLiteral("状态"),
               QStringLiteral("日期"), QStringLiteral("说明")});

    showLandingPartChildren();
    showLandingReviewDetail();
    showLandingDocDetail();
    showLandingChangeDetail();

    if (!m_landingStatus) return;
    QJsonObject project;
    for (const QJsonValue &v : m_landingProjects) {
        if (v.toObject().value(QStringLiteral("id")).toInt() == m_landingProjectId) {
            project = v.toObject();
            break;
        }
    }
    if (project.isEmpty()) {
        m_landingStatus->setHtml(QStringLiteral(
            "<div style='color:#8a90a6;padding:18px;'>左侧还没有项目，点「新增项目」开始建立。</div>"));
        return;
    }
    int openChanges = 0;
    for (const QJsonValue &v : changes) {
        const QString s = v.toObject().value(QStringLiteral("status")).toString();
        if (s != QStringLiteral("已解决") && s != QStringLiteral("已关闭")) ++openChanges;
    }
    m_landingStatus->setHtml(QStringLiteral(
        "<div style='color:#43CF7C;font-weight:bold;font-size:16px;'>%1（%2）</div>"
        "<div style='color:#8fa0bc;font-size:12px;margin-top:4px;'>"
        "客户：%3　产品型号：%4　关联产品：%18　当前评审版本：%5</div>"
        "<table style='width:100%;border-collapse:collapse;font-size:13px;margin-top:12px;'>"
        "<tr><td style='color:#8fa0bc;width:110px;padding:5px 8px;'>项目状态</td>"
        "<td style='padding:5px 8px;font-weight:bold;'>%6</td>"
        "<td style='color:#8fa0bc;width:110px;padding:5px 8px;'>评审结论</td>"
        "<td style='padding:5px 8px;'>%7</td></tr>"
        "<tr><td style='color:#8fa0bc;padding:5px 8px;'>生产状态</td>"
        "<td style='padding:5px 8px;font-weight:bold;'>%8</td>"
        "<td style='color:#8fa0bc;padding:5px 8px;'>质量状态</td>"
        "<td style='padding:5px 8px;'>%9</td></tr>"
        "<tr><td style='color:#8fa0bc;padding:5px 8px;'>采购状态</td>"
        "<td style='padding:5px 8px;font-weight:bold;'>%10</td>"
        "<td style='color:#8fa0bc;padding:5px 8px;'>资料 / 零件 / 评审</td>"
        "<td style='padding:5px 8px;'>%11 / %12 / %13</td></tr></table>"
        "<div style='margin-top:10px;color:#43CF7C;font-weight:bold;'>临时方案</div>"
        "<div style='font-size:13px;line-height:1.7;'>%14</div>"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>采购说明</div>"
        "<div style='font-size:13px;line-height:1.7;'>%15</div>"
        "<div style='margin-top:8px;color:#43CF7C;font-weight:bold;'>备注</div>"
        "<div style='font-size:13px;line-height:1.7;'>%16</div>"
        "<div style='margin-top:10px;color:#E5C07B;font-size:12px;'>"
        "当前未关闭更改记录：%17 条。以上状态由技术部发布，网页端只读。</div>")
        .arg(jsonText(project.value(QStringLiteral("project_name"))).toHtmlEscaped(),
             jsonText(project.value(QStringLiteral("project_code"))).toHtmlEscaped(),
             jsonText(project.value(QStringLiteral("customer"))).toHtmlEscaped(),
             jsonText(project.value(QStringLiteral("product_model"))).toHtmlEscaped(),
             jsonText(project.value(QStringLiteral("current_review")), QStringLiteral("A0")).toHtmlEscaped(),
             jsonText(project.value(QStringLiteral("project_status"))).toHtmlEscaped(),
             jsonText(project.value(QStringLiteral("review_result"))).toHtmlEscaped(),
             jsonText(project.value(QStringLiteral("produce_status"))).toHtmlEscaped(),
             jsonText(project.value(QStringLiteral("quality_status"))).toHtmlEscaped(),
             jsonText(project.value(QStringLiteral("purchase_status"))).toHtmlEscaped(),
             QString::number(docs.size()), QString::number(parts.size()),
             QString::number(reviews.size()),
             landingRich(jsonText(project.value(QStringLiteral("temp_plan")))),
             landingRich(jsonText(project.value(QStringLiteral("purchase_note")))),
             landingRich(jsonText(project.value(QStringLiteral("notes")))),
             QString::number(openChanges),
             jsonText(project.value(QStringLiteral("product_text"))).toHtmlEscaped()));
}
