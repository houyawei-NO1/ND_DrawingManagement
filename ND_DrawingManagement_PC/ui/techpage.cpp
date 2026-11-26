#include "techpage.h"
#include "db/databasemanager.h"
#include "model/product.h"
#include "ndmessagebox.h"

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
#include <QDateEdit>
#include <QSpinBox>
#include <QComboBox>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QTextBrowser>
#include <QTextDocument>
#include <QMimeData>
#include <QImage>
#include <QBuffer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QDate>
#include <QDateTime>
#include <QInputDialog>
#include <QSplitter>
#include <QFrame>
#include <QSizePolicy>
#include <QStyledItemDelegate>
#include <QMenu>
#include <QAction>
#include <QPainter>
#include <QStyle>
#include <QFontMetrics>
#include <QScrollBar>

namespace {

// 超过两个月没有任何动态的项目自动进入「折叠」。
static const int kStaleProjectMonths = 2;

static QString techProjectGroup(const QJsonObject &project)
{
    // fold_state：0=自动，1=手动折叠，2=手动移出（覆盖自动归类）
    const int foldState = project.value(QStringLiteral("fold_state")).toInt();
    if (foldState == 1)
        return QStringLiteral("折叠");

    const QString status = project.value(QStringLiteral("status")).toString();
    if (status == QStringLiteral("完成") || project.value(QStringLiteral("progress")).toInt() >= 100)
        return QStringLiteral("已完成");
    if (foldState == 2)
        return QString();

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
    FCombo,
    FInt,
    FRich,
    FProducts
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
        "QDialog,QWidget{background:#22293C;color:rgba(255,255,255,0.9);font-size:14px;}"
        "QLabel{background:transparent;color:rgba(255,255,255,0.86);}"
        "QLineEdit,QDateEdit,QSpinBox,QComboBox{background:#242B3E;border:1px solid #4A5468;"
        "border-radius:6px;padding:6px 8px;color:#FFFFFF;}"
        "QPlainTextEdit,QTextEdit,QTextBrowser{background:#242B3E;border:1px solid #4A5468;"
        "border-radius:6px;color:#FFFFFF;padding:6px;}"
        "QPushButton#btnEntry{background:#43CF7C;color:#0B1F14;border:none;border-radius:8px;"
        "padding:8px 20px;font-weight:bold;}"
        "QPushButton#btnSearch,QPushButton#btnGhost{background:#2C344A;color:#FFFFFF;"
        "border:1px solid #4A5468;border-radius:8px;padding:8px 18px;}"
        "QPushButton#btnDanger{background:rgba(224,108,117,0.85);color:#FFFFFF;border:none;"
        "border-radius:8px;padding:8px 18px;}");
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

class TechRichTextEdit : public QTextEdit
{
public:
    explicit TechRichTextEdit(QWidget *parent = nullptr) : QTextEdit(parent) {}

protected:
    void insertFromMimeData(const QMimeData *source) override
    {
        if (source && source->hasImage()) {
            const QImage img = qvariant_cast<QImage>(source->imageData());
            if (!img.isNull()) {
                QByteArray bytes;
                QBuffer buffer(&bytes);
                buffer.open(QIODevice::WriteOnly);
                img.save(&buffer, "PNG");
                insertHtml(QStringLiteral("<img src=\"data:image/png;base64,%1\">")
                               .arg(QString::fromLatin1(bytes.toBase64())));
                return;
            }
        }
        QTextEdit::insertFromMimeData(source);
    }
};

static const int TechProjectGroupRole = Qt::UserRole + 5;
static const int TechProjectGroupCountRole = Qt::UserRole + 6;
static const int TechProjectGroupExpandedRole = Qt::UserRole + 7;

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
        const QString second = QStringLiteral("%1　进度 %2%")
            .arg(status.isEmpty() ? QStringLiteral("未设置状态") : status)
            .arg(progress);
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

QJsonObject showFieldsDialog(QWidget *parent, const QString &title,
                             const QList<FieldDef> &fields, const QJsonObject &initial)
{
    QDialog dlg(parent);
    dlg.setWindowTitle(title);
    dlg.setStyleSheet(techDialogStyle());
    dlg.resize(760, 620);
    QVBoxLayout *root = new QVBoxLayout(&dlg);
    QFormLayout *form = new QFormLayout();
    root->addLayout(form, 1);

    QHash<QString, QWidget *> widgets;
    for (const FieldDef &f : fields) {
        QWidget *w = nullptr;
        const QJsonValue init = initial.value(f.key);
        if (f.type == FText) {
            QLineEdit *e = new QLineEdit(&dlg);
            e->setText(jsonText(init, f.def));
            w = e;
        } else if (f.type == FMulti) {
            QPlainTextEdit *e = new QPlainTextEdit(&dlg);
            e->setPlainText(jsonText(init, f.def));
            e->setMinimumHeight(90);
            w = e;
        } else if (f.type == FDate) {
            QDateEdit *e = new QDateEdit(&dlg);
            e->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
            e->setCalendarPopup(true);
            const QString s = dateText(init);
            e->setDate(s.isEmpty() ? QDate::currentDate() : QDate::fromString(s, Qt::ISODate));
            w = e;
        } else if (f.type == FCombo) {
            QComboBox *e = new QComboBox(&dlg);
            e->addItems(f.options);
            const QString s = jsonText(init, f.def);
            const int idx = e->findText(s);
            if (idx >= 0) e->setCurrentIndex(idx);
            w = e;
        } else if (f.type == FInt) {
            QSpinBox *e = new QSpinBox(&dlg);
            e->setRange(0, 100000000);
            e->setValue(init.toInt(f.def.toInt()));
            w = e;
        } else if (f.type == FRich) {
            TechRichTextEdit *e = new TechRichTextEdit(&dlg);
            e->setHtml(jsonText(init, f.def));
            e->setMinimumHeight(150);
            w = e;
        } else {
            QWidget *box = new QWidget(&dlg);
            QHBoxLayout *bl = new QHBoxLayout(box);
            bl->setContentsMargins(0, 0, 0, 0);
            QLabel *l = new QLabel(box);
            QPushButton *btn = new QPushButton(QStringLiteral("选择产品"), box);
            btn->setObjectName(QStringLiteral("btnSearch"));
            bl->addWidget(l, 1);
            bl->addWidget(btn);
            l->setText(jsonText(init, f.def));
            const QJsonArray ids = initial.value(QStringLiteral("product_ids")).toArray();
            QList<int> idList;
            for (const QJsonValue &v : ids) idList.append(v.toInt());
            box->setProperty("productIds", QVariant::fromValue(idList));
            QObject::connect(btn, &QPushButton::clicked, parent, [&] {
                QJsonObject cur;
                cur[QStringLiteral("product_ids")] = box->property("productIds").toList().isEmpty()
                    ? QJsonArray() : QJsonArray::fromVariantList(box->property("productIds").toList());
                const QJsonObject r = chooseProducts(&dlg, cur);
                if (r.isEmpty()) return;
                box->setProperty("productIds", r.value(QStringLiteral("product_ids")).toArray().toVariantList());
                l->setText(r.value(QStringLiteral("product_text")).toString());
            });
            w = box;
        }
        widgets.insert(f.key, w);
        form->addRow(f.label, w);
    }

    QHBoxLayout *btns = new QHBoxLayout();
    btns->addStretch();
    QPushButton *cancel = new QPushButton(QStringLiteral("取消"), &dlg);
    cancel->setObjectName(QStringLiteral("btnGhost"));
    QPushButton *ok = new QPushButton(QStringLiteral("保存"), &dlg);
    ok->setObjectName(QStringLiteral("btnEntry"));
    btns->addWidget(cancel);
    btns->addWidget(ok);
    root->addLayout(btns);
    QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
    QObject::connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
    if (dlg.exec() != QDialog::Accepted)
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
        else if (f.type == FCombo)
            out[f.key] = qobject_cast<QComboBox *>(w)->currentText();
        else if (f.type == FInt)
            out[f.key] = qobject_cast<QSpinBox *>(w)->value();
        else if (f.type == FRich)
            out[f.key] = static_cast<TechRichTextEdit *>(w)->toHtml();
        else {
            out[f.key] = w->findChild<QLabel *>()->text();
            const QVariant idsVar = w->property("productIds");
            QJsonArray ids;
            for (const QVariant &v : idsVar.toList()) ids.append(v.toInt());
            out[QStringLiteral("product_ids")] = ids;
        }
    }
    return out;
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
        "QPushButton#btnEntry{background:#43CF7C;color:#0B1F14;border:none;border-radius:8px;"
        "padding:8px 20px;font-weight:bold;min-height:28px;}"
        "QPushButton#btnEntry:hover{background:#5BE08F;}"
        "QPushButton#btnDanger{background:#E06C75;color:#FFFFFF;border:none;border-radius:8px;"
        "padding:8px 18px;font-weight:bold;min-height:28px;}"
        "QPushButton#btnDanger:hover{background:#EE8189;}"
        "QPushButton#btnGhost{background:#2C344A;color:#FFFFFF;border:1px solid #4A5468;"
        "border-radius:8px;padding:8px 18px;min-height:28px;}"));
    QVBoxLayout *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);

    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("darkMenuTabs"));
    m_tabs->setAttribute(Qt::WA_StyledBackground, true);
    m_tabs->tabBar()->setAttribute(Qt::WA_StyledBackground, true);

    m_projectPage = buildProjectPage();
    m_confirmPage = buildConfirmPage();
    m_noticePage = buildNoticePage();
    m_tabs->addTab(m_projectPage, QStringLiteral("项目管理"));
    m_tabs->addTab(m_confirmPage, QStringLiteral("技术确认"));
    m_tabs->addTab(m_noticePage, QStringLiteral("技术通知"));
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

    m_confirmTable = new QTableWidget(0, 5, page);
    m_confirmTable->setObjectName(QStringLiteral("techTable"));
    m_confirmTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_confirmTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    l->addWidget(m_confirmTable, 1);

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
    m_projectInfo = new QLabel(QStringLiteral("请从左侧选择项目"), right);
    m_projectInfo->setWordWrap(true);
    m_projectInfo->setTextFormat(Qt::RichText);
    m_projectInfo->setObjectName(QStringLiteral("techProjectTitle"));
    rl->addWidget(m_projectInfo);

    QTabWidget *tabs = new QTabWidget(right);
    tabs->setObjectName(QStringLiteral("techInnerTabs"));
    tabs->setAttribute(Qt::WA_StyledBackground, true);
    tabs->tabBar()->setAttribute(Qt::WA_StyledBackground, true);

    QWidget *progressPage = new QWidget(tabs);
    QVBoxLayout *pl = new QVBoxLayout(progressPage);
    QHBoxLayout *pb = new QHBoxLayout();
    QPushButton *btnProgressAdd = new QPushButton(QStringLiteral("新增进度"), progressPage);
    QPushButton *btnProgressDel = new QPushButton(QStringLiteral("删除"), progressPage);
    btnProgressAdd->setObjectName(QStringLiteral("btnEntry"));
    btnProgressDel->setObjectName(QStringLiteral("btnDanger"));
    pb->addWidget(btnProgressAdd);
    pb->addWidget(btnProgressDel);
    pb->addStretch();
    pl->addLayout(pb);
    m_progressTable = new QTableWidget(0, 7, progressPage);
    m_progressTable->setObjectName(QStringLiteral("techTable"));
    pl->addWidget(m_progressTable, 1);

    QWidget *itemPage = new QWidget(tabs);
    QVBoxLayout *il = new QVBoxLayout(itemPage);
    QHBoxLayout *ib = new QHBoxLayout();
    QPushButton *btnItemAdd = new QPushButton(QStringLiteral("新增工作项"), itemPage);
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
    m_itemTable = new QTableWidget(0, 7, itemPage);
    m_itemTable->setObjectName(QStringLiteral("techTable"));
    il->addWidget(m_itemTable, 1);

    QWidget *issuePage = new QWidget(tabs);
    QVBoxLayout *isl = new QVBoxLayout(issuePage);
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
    QHBoxLayout *pbb = new QHBoxLayout();
    QPushButton *btnPlanAdd = new QPushButton(QStringLiteral("新增节点"), planPage);
    QPushButton *btnPlanEdit = new QPushButton(QStringLiteral("修改"), planPage);
    QPushButton *btnPlanDone = new QPushButton(QStringLiteral("完成"), planPage);
    QPushButton *btnPlanDelay = new QPushButton(QStringLiteral("推迟"), planPage);
    QPushButton *btnPlanDel = new QPushButton(QStringLiteral("删除"), planPage);
    btnPlanAdd->setObjectName(QStringLiteral("btnEntry"));
    btnPlanEdit->setObjectName(QStringLiteral("btnEntry"));
    btnPlanDone->setObjectName(QStringLiteral("btnEntry"));
    btnPlanDelay->setObjectName(QStringLiteral("btnEntry"));
    btnPlanDel->setObjectName(QStringLiteral("btnDanger"));
    pbb->addWidget(btnPlanAdd);
    pbb->addWidget(btnPlanEdit);
    pbb->addWidget(btnPlanDone);
    pbb->addWidget(btnPlanDelay);
    pbb->addWidget(btnPlanDel);
    pbb->addStretch();
    ppl->addLayout(pbb);
    m_planTable = new QTableWidget(0, 9, planPage);
    m_planTable->setObjectName(QStringLiteral("techTable"));
    ppl->addWidget(m_planTable, 1);

    tabs->addTab(progressPage, QStringLiteral("进度"));
    tabs->addTab(itemPage, QStringLiteral("工作项"));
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
                           btnProgressAdd, btnProgressDel, btnItemAdd, btnItemEdit, btnItemDel,
                           btnIssueAdd, btnIssueEdit, btnIssueDel, btnPlanAdd, btnPlanEdit,
                           btnPlanDone, btnPlanDelay, btnPlanDel})
        m_writeButtons << b;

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
        const bool folded = techProjectGroup(row) == QStringLiteral("折叠");
        QMenu menu(m_projectList);
        QAction *act = menu.addAction(folded ? QStringLiteral("移出折叠")
                                             : QStringLiteral("归类到折叠"));
        if (menu.exec(m_projectList->viewport()->mapToGlobal(pos)) != act) return;
        QJsonObject args;
        args[QStringLiteral("id")] = id;
        args[QStringLiteral("fold_state")] = folded ? 2 : 1;
        args[QStringLiteral("project_name")] = item->data(Qt::UserRole + 2).toString();
        if (write(QStringLiteral("set_project_fold"), args)) reloadProjects();
    });
    connect(m_btnProjectAdd, &QPushButton::clicked, this, &TechPage::addProject);
    connect(m_btnProjectEdit, &QPushButton::clicked, this, &TechPage::editProject);
    connect(m_btnProjectDelete, &QPushButton::clicked, this, &TechPage::deleteProject);
    connect(btnProgressAdd, &QPushButton::clicked, this, &TechPage::addProgress);
    connect(btnProgressDel, &QPushButton::clicked, this, &TechPage::deleteProgress);
    connect(btnItemAdd, &QPushButton::clicked, this, &TechPage::addItem);
    connect(btnItemEdit, &QPushButton::clicked, this, &TechPage::editItem);
    connect(btnItemDel, &QPushButton::clicked, this, &TechPage::deleteItem);
    connect(btnIssueAdd, &QPushButton::clicked, this, &TechPage::addIssue);
    connect(btnIssueEdit, &QPushButton::clicked, this, &TechPage::editIssue);
    connect(btnIssueDel, &QPushButton::clicked, this, &TechPage::deleteIssue);
    connect(btnPlanAdd, &QPushButton::clicked, this, &TechPage::addPlan);
    connect(btnPlanEdit, &QPushButton::clicked, this, &TechPage::editPlan);
    connect(btnPlanDone, &QPushButton::clicked, this, &TechPage::completePlan);
    connect(btnPlanDelay, &QPushButton::clicked, this, &TechPage::delayPlan);
    connect(btnPlanDel, &QPushButton::clicked, this, &TechPage::deletePlan);
    return page;
}

void TechPage::reloadConfirm()
{
    fillTable(m_confirmTable, query(QStringLiteral("list_confirms")),
              {QStringLiteral("record_date"), QStringLiteral("person_name"),
               QStringLiteral("summary"), QStringLiteral("our_reply"), QStringLiteral("status")},
              {QStringLiteral("日期"), QStringLiteral("名字"), QStringLiteral("简要描述"),
               QStringLiteral("我方回复摘要"), QStringLiteral("状态")});
    m_confirmTable->setColumnWidth(0, 110);
    m_confirmTable->setColumnWidth(1, 110);
    m_confirmTable->setColumnWidth(2, 260);
    m_confirmTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_confirmTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Fixed);
    m_confirmTable->setColumnWidth(4, 90);
}

void TechPage::addConfirm()
{
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("新增技术确认"), {
        {QStringLiteral("record_date"), QStringLiteral("日期"), FDate, QString(), {}},
        {QStringLiteral("person_name"), QStringLiteral("名字"), FText, QString(), {}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("待验证"),
         {QStringLiteral("待验证"), QStringLiteral("已回复"), QStringLiteral("已关闭")}},
        {QStringLiteral("summary"), QStringLiteral("简要描述"), FText, QString(), {}},
        {QStringLiteral("details"), QStringLiteral("具体细节（可粘贴图片）"), FRich, QString(), {}},
        {QStringLiteral("our_reply"), QStringLiteral("我方验证及回复（可粘贴图片）"), FRich, QString(), {}}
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
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("待验证"),
         {QStringLiteral("待验证"), QStringLiteral("已回复"), QStringLiteral("已关闭")}},
        {QStringLiteral("summary"), QStringLiteral("简要描述"), FText, QString(), {}},
        {QStringLiteral("details"), QStringLiteral("具体细节（可粘贴图片）"), FRich, QString(), {}},
        {QStringLiteral("our_reply"), QStringLiteral("我方验证及回复（可粘贴图片）"), FRich, QString(), {}}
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
    struct Item { QString priority; QJsonObject row; };
    QList<Item> active;
    QList<Item> finished;
    QList<Item> stale;
    for (const QJsonValue &v : m_projectRows) {
        const QJsonObject p = v.toObject();
        const Item it{projectPriority(p), p};
        const QString group = techProjectGroup(p);
        if (group == QStringLiteral("已完成")) finished.append(it);
        else if (group == QStringLiteral("折叠")) stale.append(it);
        else active.append(it);
    }
    const QStringList order = {QStringLiteral("紧急"), QStringLiteral("高"),
                               QStringLiteral("中"), QStringLiteral("低"), QStringLiteral("完成")};
    auto byPriority = [&order](const Item &a, const Item &b) {
        return order.indexOf(a.priority) < order.indexOf(b.priority);
    };
    std::sort(active.begin(), active.end(), byPriority);
    std::sort(finished.begin(), finished.end(), byPriority);
    std::sort(stale.begin(), stale.end(), byPriority);

    m_projectList->clear();
    auto addProjectItem = [this](const Item &it) {
        const QString name = it.row.value(QStringLiteral("project_name")).toString();
        const QString status = it.row.value(QStringLiteral("status")).toString();
        const int progress = it.row.value(QStringLiteral("progress")).toInt();
        QListWidgetItem *w = new QListWidgetItem(name, m_projectList);
        w->setSizeHint(QSize(230, 58));
        w->setData(Qt::UserRole, it.row.value(QStringLiteral("id")).toInt());
        w->setData(Qt::UserRole + 1, it.priority);
        w->setData(Qt::UserRole + 2, name);
        w->setData(Qt::UserRole + 3, status);
        w->setData(Qt::UserRole + 4, progress);
        w->setToolTip(QStringLiteral("%1\n优先级：%2\n状态：%3\n进度：%4%")
                          .arg(name, it.priority,
                               status.isEmpty() ? QStringLiteral("未设置状态") : status)
                          .arg(progress));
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
        {QStringLiteral("progress"), QStringLiteral("总进度"), FInt, QStringLiteral("0"), {}},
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
        {QStringLiteral("progress"), QStringLiteral("总进度"), FInt, QStringLiteral("0"), {}},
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
                                QStringLiteral("删除该项目及其全部进度、问题、计划和工作项？")))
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
        m_projectInfo->setText(QStringLiteral(
            "<div style='color:#8B98B0;padding:8px 0;'>请从左侧选择项目</div>"));
        m_progressTable->setRowCount(0);
        m_itemTable->setRowCount(0);
        m_issueTable->setRowCount(0);
        m_planTable->setRowCount(0);
        return;
    }
    const QString target = dateText(project.value(QStringLiteral("target_date"))).isEmpty()
        ? QStringLiteral("无固定节点")
        : dateText(project.value(QStringLiteral("target_date")));
    const QString name = project.value(QStringLiteral("project_name")).toString().toHtmlEscaped();
    const QString code = project.value(QStringLiteral("project_code")).toString().toHtmlEscaped();
    const QString category = project.value(QStringLiteral("category")).toString().toHtmlEscaped();
    const QString owner = project.value(QStringLiteral("owner")).toString().toHtmlEscaped();
    const QString status = project.value(QStringLiteral("status")).toString().toHtmlEscaped();
    m_projectInfo->setText(QStringLiteral(
        "<div>"
        "<div style='font-size:16px;font-weight:bold;color:#43CF7C;'>%1</div>"
        "<div style='margin-top:7px;color:#9AA7C0;'>"
        "编号：%2　分类：%3　负责人：%4　状态：%5　总进度：%6%　目标：%7"
        "</div></div>")
        .arg(name, code.isEmpty() ? QStringLiteral("—") : code,
             category.isEmpty() ? QStringLiteral("—") : category,
             owner.isEmpty() ? QStringLiteral("—") : owner,
             status.isEmpty() ? QStringLiteral("—") : status)
        .arg(project.value(QStringLiteral("progress")).toInt())
        .arg(target));

    QJsonObject arg;
    arg[QStringLiteral("project_id")] = pid;
    fillTable(m_progressTable, query(QStringLiteral("list_progress"), arg),
              {QStringLiteral("record_date"), QStringLiteral("category"),
               QStringLiteral("progress_before"), QStringLiteral("progress_after"),
               QStringLiteral("content"), QStringLiteral("next_action"), QStringLiteral("author")},
              {QStringLiteral("日期"), QStringLiteral("分类"), QStringLiteral("原进度"),
               QStringLiteral("新进度"), QStringLiteral("本次内容"), QStringLiteral("下一步"),
               QStringLiteral("记录人")});
    m_progressTable->setColumnWidth(0, 105);
    m_progressTable->setColumnWidth(1, 90);
    m_progressTable->setColumnWidth(2, 70);
    m_progressTable->setColumnWidth(3, 70);
    m_progressTable->setColumnWidth(4, 300);
    m_progressTable->setColumnWidth(5, 220);
    m_progressTable->horizontalHeader()->setSectionResizeMode(6, QHeaderView::Stretch);
    fillTable(m_itemTable, query(QStringLiteral("list_items"), arg),
              {QStringLiteral("item_date"), QStringLiteral("category"), QStringLiteral("title"),
               QStringLiteral("status"), QStringLiteral("owner"), QStringLiteral("progress"),
               QStringLiteral("content")},
              {QStringLiteral("日期"), QStringLiteral("分类"), QStringLiteral("标题"),
               QStringLiteral("状态"), QStringLiteral("负责人"), QStringLiteral("进度"),
               QStringLiteral("内容")});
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
               QStringLiteral("预计进度"), QStringLiteral("状态"), QStringLiteral("完成日期"),
               QStringLiteral("延期天数"), QStringLiteral("原因"), QStringLiteral("顺序")});
}

void TechPage::addProgress()
{
    const int pid = currentProjectId();
    if (pid <= 0) return;
    QJsonObject projects;
    const QJsonArray arr = query(QStringLiteral("list_projects"));
    int before = 0;
    for (const QJsonValue &v : arr) {
        const QJsonObject p = v.toObject();
        if (p.value(QStringLiteral("id")).toInt() == pid) {
            before = p.value(QStringLiteral("progress")).toInt();
            break;
        }
    }
    QJsonObject initial;
    initial[QStringLiteral("project_id")] = pid;
    initial[QStringLiteral("progress_before")] = before;
    initial[QStringLiteral("progress_after")] = before;
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("新增项目进度"), {
        {QStringLiteral("record_date"), QStringLiteral("日期"), FDate, QString(), {}},
        {QStringLiteral("category"), QStringLiteral("分类"), FCombo, QStringLiteral("综合"),
         {QStringLiteral("结构"), QStringLiteral("软件"), QStringLiteral("硬件"),
          QStringLiteral("工艺"), QStringLiteral("测试"), QStringLiteral("综合")}},
        {QStringLiteral("progress_after"), QStringLiteral("本次进度"), FInt, QString::number(before), {}},
        {QStringLiteral("content"), QStringLiteral("本次内容"), FMulti, QString(), {}},
        {QStringLiteral("next_action"), QStringLiteral("下一步"), FText, QString(), {}}
    }, initial);
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_progress"), args)) {
        reloadProjects();
        reloadProjectData();
    }
}

void TechPage::deleteProgress()
{
    const QJsonObject row = currentRow(m_progressTable, m_progressTable->currentRow());
    if (row.isEmpty()) return;
    if (!NdMessageBox::question(this, QStringLiteral("确认"), QStringLiteral("删除这条进度记录？")))
        return;
    if (write(QStringLiteral("delete_progress"), row))
        reloadProjectData();
}

void TechPage::addItem()
{
    QJsonObject initial;
    initial[QStringLiteral("project_id")] = currentProjectId();
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("新增工作项"), {
        {QStringLiteral("item_date"), QStringLiteral("日期"), FDate, QString(), {}},
        {QStringLiteral("category"), QStringLiteral("分类"), FCombo, QStringLiteral("软件"),
         {QStringLiteral("结构"), QStringLiteral("软件"), QStringLiteral("硬件"),
          QStringLiteral("工艺"), QStringLiteral("测试"), QStringLiteral("其他")}},
        {QStringLiteral("title"), QStringLiteral("标题"), FText, QString(), {}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("待处理"),
         {QStringLiteral("待处理"), QStringLiteral("进行中"), QStringLiteral("已完成"), QStringLiteral("取消")}},
        {QStringLiteral("owner"), QStringLiteral("负责人"), FText, QString(), {}},
        {QStringLiteral("progress"), QStringLiteral("进度"), FInt, QStringLiteral("0"), {}},
        {QStringLiteral("content"), QStringLiteral("内容"), FMulti, QString(), {}}
    }, initial);
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_item"), args)) reloadProjectData();
}

void TechPage::editItem()
{
    const QJsonObject row = currentRow(m_itemTable, m_itemTable->currentRow());
    if (row.isEmpty()) return;
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("修改工作项"), {
        {QStringLiteral("item_date"), QStringLiteral("日期"), FDate, QString(), {}},
        {QStringLiteral("category"), QStringLiteral("分类"), FCombo, QStringLiteral("软件"),
         {QStringLiteral("结构"), QStringLiteral("软件"), QStringLiteral("硬件"),
          QStringLiteral("工艺"), QStringLiteral("测试"), QStringLiteral("其他")}},
        {QStringLiteral("title"), QStringLiteral("标题"), FText, QString(), {}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("待处理"),
         {QStringLiteral("待处理"), QStringLiteral("进行中"), QStringLiteral("已完成"), QStringLiteral("取消")}},
        {QStringLiteral("owner"), QStringLiteral("负责人"), FText, QString(), {}},
        {QStringLiteral("progress"), QStringLiteral("进度"), FInt, QStringLiteral("0"), {}},
        {QStringLiteral("content"), QStringLiteral("内容"), FMulti, QString(), {}}
    }, row);
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_item"), args)) reloadProjectData();
}

void TechPage::deleteItem()
{
    const QJsonObject row = currentRow(m_itemTable, m_itemTable->currentRow());
    if (row.isEmpty()) return;
    if (!NdMessageBox::question(this, QStringLiteral("确认"), QStringLiteral("删除该工作项？")))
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
        {QStringLiteral("planned_progress"), QStringLiteral("预计完成进度"), FInt, QStringLiteral("0"), {}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("待办"),
         {QStringLiteral("待办"), QStringLiteral("延期"), QStringLiteral("完成"), QStringLiteral("取消")}}
    }, initial);
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_plan"), args))
        reloadProjectData();
}

void TechPage::editPlan()
{
    const QJsonObject row = currentRow(m_planTable, m_planTable->currentRow());
    if (row.isEmpty()) return;
    const QJsonObject args = showFieldsDialog(this, QStringLiteral("修改项目计划节点"), {
        {QStringLiteral("node_name"), QStringLiteral("节点名称"), FText, QString(), {}},
        {QStringLiteral("planned_date"), QStringLiteral("计划日期"), FDate, QString(), {}},
        {QStringLiteral("planned_progress"), QStringLiteral("预计完成进度"), FInt, QStringLiteral("0"), {}},
        {QStringLiteral("status"), QStringLiteral("状态"), FCombo, QStringLiteral("待办"),
         {QStringLiteral("待办"), QStringLiteral("延期"), QStringLiteral("完成"), QStringLiteral("取消")}}
    }, row);
    if (args.isEmpty()) return;
    if (write(QStringLiteral("save_plan"), args))
        reloadProjectData();
}

void TechPage::deletePlan()
{
    const QJsonObject row = currentRow(m_planTable, m_planTable->currentRow());
    if (row.isEmpty()) return;
    if (!NdMessageBox::question(this, QStringLiteral("确认"), QStringLiteral("删除该计划节点及其变更记录？")))
        return;
    if (write(QStringLiteral("delete_plan"), row))
        reloadProjectData();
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
