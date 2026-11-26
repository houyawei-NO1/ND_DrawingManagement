#include "cuttaskpage.h"
#include "ndmessagebox.h"
#include "ndinputdialog.h"
#include "db/databasemanager.h"
#include "util/xlsreader.h"
#include "util/ndcheckbox.h"

#include <QDate>
#include <QSet>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QSplitter>
#include <QTabWidget>
#include <QLineEdit>
#include <QPushButton>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QHeaderView>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QLabel>
#include <QTextEdit>
#include <QFileDialog>
#include <QFileInfo>
#include <QHash>
#include <QDateTime>
#include <QColor>
#include <QEvent>
#include <QEventLoop>
#include <QSignalBlocker>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QCheckBox>
#include <QDateEdit>
#include <QSpinBox>
#include <QFormLayout>

namespace {
// 与「图纸查询」表格一致：表头与单元格文字居中、浅灰
void setCenteredHeaders(QTableWidget *table, const QStringList &headers)
{
    table->setColumnCount(headers.size());
    for (int i = 0; i < headers.size(); ++i) {
        QTableWidgetItem *h = new QTableWidgetItem(headers.at(i));
        h->setTextAlignment(Qt::AlignCenter);
        table->setHorizontalHeaderItem(i, h);
    }
}
QTableWidgetItem *centeredItem(const QString &text)
{
    QTableWidgetItem *it = new QTableWidgetItem(text);
    it->setTextAlignment(Qt::AlignCenter);
    it->setForeground(QColor(QStringLiteral("#FFFFFF")));
    return it;
}

// 预览行机台列的编辑器：双击直接弹出一号机～五号机选择。
// 用委托临时创建 QComboBox，不用 setCellWidget，避免反复刷新累积控件导致卡死。
class MachineComboDelegate : public QStyledItemDelegate
{
public:
    explicit MachineComboDelegate(QObject *parent = nullptr) : QStyledItemDelegate(parent) {}
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &,
                          const QModelIndex &index) const override
    {
        if (!index.isValid()) return nullptr;
        const QModelIndex idIndex = index.model()->index(index.row(), 0);
        const bool preview = idIndex.data(Qt::UserRole).toInt() > 0;
        const int taskId = idIndex.data(Qt::UserRole + 1).toInt();
        const QString state = index.model()->index(index.row(), 14).data(Qt::DisplayRole).toString();
        if (!preview && !(taskId > 0 && state == QStringLiteral("待生产")))
            return nullptr;
        QComboBox *cmb = new QComboBox(parent);
        for (const CutMachine &m : DatabaseManager::instance().cutMachines())
            cmb->addItem(m.name, m.id);
        QTimer::singleShot(0, cmb, [cmb]() { cmb->showPopup(); });
        return cmb;
    }
    void setEditorData(QWidget *editor, const QModelIndex &index) const override
    {
        if (QComboBox *cmb = qobject_cast<QComboBox *>(editor))
            cmb->setCurrentText(index.data(Qt::DisplayRole).toString());
    }
    void setModelData(QWidget *editor, QAbstractItemModel *model,
                      const QModelIndex &index) const override
    {
        if (QComboBox *cmb = qobject_cast<QComboBox *>(editor))
            model->setData(index, cmb->currentText(), Qt::EditRole);
    }
};

// 正式任务状态列的编辑器：只允许把「待生产 / 进行中」标记为已完成
class StatusComboDelegate : public QStyledItemDelegate
{
public:
    explicit StatusComboDelegate(QObject *parent = nullptr) : QStyledItemDelegate(parent) {}
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &,
                          const QModelIndex &index) const override
    {
        const QModelIndex idIndex = index.model()->index(index.row(), 0);
        if (idIndex.data(Qt::UserRole + 1).toInt() <= 0) return nullptr;  // 只针对正式任务
        const QString state = index.data(Qt::DisplayRole).toString();
        // 待生产/进行中可标记完成；已完成可回退为待生产；待分配未指定机台不允许改状态
        if (state != QStringLiteral("待生产") && state != QStringLiteral("进行中")
            && state != QStringLiteral("已完成"))
            return nullptr;
        QComboBox *cmb = new QComboBox(parent);
        cmb->addItem(QStringLiteral("待生产"));
        cmb->addItem(QStringLiteral("已完成"));
        QTimer::singleShot(0, cmb, [cmb]() { cmb->showPopup(); });
        return cmb;
    }
    void setEditorData(QWidget *editor, const QModelIndex &index) const override
    {
        if (QComboBox *cmb = qobject_cast<QComboBox *>(editor))
            cmb->setCurrentText(index.data(Qt::DisplayRole).toString());
    }
    void setModelData(QWidget *editor, QAbstractItemModel *model,
                      const QModelIndex &index) const override
    {
        if (QComboBox *cmb = qobject_cast<QComboBox *>(editor))
            model->setData(index, cmb->currentText(), Qt::EditRole);
    }
};

// 悬停提示：解释这一行为什么派给当前机台（尤其「其他」），便于核对派工是否合理。
QString explainMachineReason(const CutTask &t, const QList<CutMachine> &machines,
                             const QList<CutRule> &rules)
{
    CutItem it;
    it.section = t.section;
    it.color = t.color;
    it.material = t.material;
    it.terminalLeft = t.terminalLeft;
    it.terminalRight = t.terminalRight;
    it.workLeft = t.workLeft;
    it.workRight = t.workRight;

    QString machineName = QStringLiteral("未分配");
    int otherId = 0;
    for (const CutMachine &m : machines) {
        if (m.id == t.machineId) machineName = m.name;
        if (m.code == QLatin1String("OTHER") || m.name == QStringLiteral("其他"))
            otherId = m.id;
    }

    const auto orDash = [](const QString &v) {
        return v.isEmpty() ? QStringLiteral("-") : v;
    };
    QStringList lines;
    lines << QStringLiteral("机台：%1").arg(machineName);
    lines << QStringLiteral("截面 %1　颜色 %2　材质 %3")
                 .arg(orDash(t.section), orDash(t.color), orDash(t.material));
    lines << QStringLiteral("端子：%1 / %2")
                 .arg(orDash(t.terminalLeft), orDash(t.terminalRight));
    lines << QStringLiteral("压前作业：%1 / %2")
                 .arg(orDash(t.workLeft), orDash(t.workRight));

    if (cutItemHasShield(it)) {
        QStringList hits;
        if (t.material.contains(QStringLiteral("屏蔽"))) hits << QStringLiteral("材质「%1」").arg(t.material);
        if ((t.terminalLeft + t.terminalRight).contains(QStringLiteral("屏蔽"))) hits << QStringLiteral("端子含「屏蔽」");
        if ((t.workLeft + t.workRight).contains(QStringLiteral("屏蔽"))) hits << QStringLiteral("压前作业含「屏蔽」");
        lines << QStringLiteral("原因：屏蔽件（%1）→ 内置规则直接转「其他」人工/手动下线，优先于其它规则")
                     .arg(hits.join(QStringLiteral("、")));
        return lines.join(QLatin1Char('\n'));
    }

    // 命中当前机台的硬规则（端子 / 防水栓 / 颜色 / 材质）
    for (const CutRule &r : rules) {
        if (!r.enabled || r.machineId != t.machineId || r.isRange()) continue;
        if (!cutRuleMatches(r, it)) continue;
        lines << QStringLiteral("原因：命中规则「%1 %2 %3」→ %4")
                     .arg(CutRule::fieldText(r.field), CutRule::matchText(r.matchType),
                          r.matchValue, machineName);
        return lines.join(QLatin1Char('\n'));
    }

    // 当前截面能上的机台（线径范围规则）
    QList<int> cands;
    for (const CutRule &r : rules) {
        if (!r.enabled || !r.isRange() || r.machineId <= 0) continue;
        if (cutRuleMatches(r, it) && !cands.contains(r.machineId)) cands << r.machineId;
    }
    if (cands.isEmpty()) {
        lines << QStringLiteral("原因：截面「%1」没有任何机台规则覆盖（超出现有自动机能力）→ 归「其他」人工下线")
                     .arg(orDash(t.section));
    } else if (otherId > 0 && t.machineId == otherId) {
        lines << QStringLiteral("原因：人工指定为「其他」（人工/手动下线）");
    } else {
        QStringList names;
        for (int id : cands)
            for (const CutMachine &m : machines)
                if (m.id == id) names << m.name;
        lines << QStringLiteral("原因：截面 %1 可上 %2，按线径+线色归组后分给当时最闲的机台")
                     .arg(orDash(t.section), names.join(QStringLiteral("、")));
    }
    return lines.join(QLatin1Char('\n'));
}

// 工程统一弹窗风格（半透明黑遮罩 + #22293C 深色卡片 + 绿色确定 / 红色取消），
// 与 NdMessageBox / NdInputDialog 完全一致。多字段弹窗（创建计划、机台勾选）
// 一律复用本类，禁止再用原生 QDialog / QDialogButtonBox，避免出现系统浅色弹窗。
class NdFormCard : public OverlayMask
{
public:
    NdFormCard(QWidget *parent, const QString &title, int width = 420)
        : OverlayMask(parent ? parent->window() : nullptr)
    {
        setObjectName(QStringLiteral("ndFormMask"));
        setFocusPolicy(Qt::StrongFocus);
        enableOverlay();
        setStyleSheet(QStringLiteral(
            "QWidget#ndFormCard{background:#22293C;border:1px solid rgba(255,255,255,0.12);"
            "border-radius:12px;}"
            "QWidget#ndFormCard QLabel{background:transparent;color:rgba(255,255,255,0.85);"
            "font-size:13px;}"
            "QDateEdit,QSpinBox,QComboBox{background:#1B2133;"
            "border:1px solid rgba(255,255,255,0.18);border-radius:6px;color:#ffffff;"
            "padding:6px 8px;font-size:14px;}"
            "QDateEdit:focus,QSpinBox:focus{border:1px solid #43CF7C;}"
            "QCheckBox{color:rgba(255,255,255,0.92);font-size:14px;spacing:8px;}"
            "QCheckBox:disabled{color:rgba(255,255,255,0.45);}"
            "QCheckBox::indicator{width:16px;height:16px;border-radius:3px;"
            "border:1px solid rgba(255,255,255,0.35);background:#1B2133;}"
            "QCheckBox::indicator:checked{background:#43CF7C;border:1px solid #43CF7C;}"
            "QCheckBox::indicator:disabled{background:#2B3046;"
            "border:1px solid rgba(255,255,255,0.18);}"
            "QPushButton#ndFormOk{background:#43CF7C;color:#0B1F14;border:none;"
            "border-radius:6px;padding:7px 26px;font-weight:bold;}"
            "QPushButton#ndFormOk:hover{background:#5CE0A0;}"
            "QPushButton#ndFormCancel{background:rgba(224,108,117,0.85);color:#fff;"
            "border:none;border-radius:6px;padding:7px 22px;}"
            "QPushButton#ndFormCancel:hover{background:rgba(232,130,138,0.95);}"
            "QCalendarWidget QWidget{background:#22293C;color:#ffffff;}"
            "QCalendarWidget QAbstractItemView{background:#1B2133;color:#ffffff;"
            "selection-background-color:#43CF7C;selection-color:#0B1F14;}"
            "QCalendarWidget QToolButton{color:#ffffff;background:transparent;}"
            "QCalendarWidget QMenu{background:#2B3046;color:#ffffff;}"));

        QGridLayout *outer = new QGridLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);

        m_card = new QWidget(this);
        m_card->setObjectName(QStringLiteral("ndFormCard"));
        m_card->setFixedWidth(width);
        QVBoxLayout *cl = new QVBoxLayout(m_card);
        cl->setContentsMargins(26, 20, 26, 18);
        cl->setSpacing(14);

        QLabel *titleLb = new QLabel(title, m_card);
        titleLb->setStyleSheet(QStringLiteral(
            "font-size:17px;font-weight:bold;color:#FFFFFF;"));
        m_content = new QVBoxLayout();
        m_content->setSpacing(10);
        m_content->setContentsMargins(0, 0, 0, 0);

        QHBoxLayout *btns = new QHBoxLayout();
        btns->addStretch();
        QPushButton *cancel = new QPushButton(QStringLiteral("取 消"), m_card);
        cancel->setObjectName(QStringLiteral("ndFormCancel"));
        cancel->setCursor(Qt::PointingHandCursor);
        connect(cancel, &QPushButton::clicked, this, [this] { finish(false); });
        btns->addWidget(cancel);
        QPushButton *ok = new QPushButton(QStringLiteral("确 定"), m_card);
        ok->setObjectName(QStringLiteral("ndFormOk"));
        ok->setCursor(Qt::PointingHandCursor);
        ok->setDefault(true);
        connect(ok, &QPushButton::clicked, this, [this] { finish(true); });
        btns->addWidget(ok);

        cl->addWidget(titleLb);
        cl->addLayout(m_content, 1);
        cl->addLayout(btns);
        outer->addWidget(m_card, 0, 0, Qt::AlignCenter);

        installEventFilter(this);
    }

    QVBoxLayout *content() const { return m_content; }

    // 表单区（标签右对齐），首次调用时创建
    QFormLayout *form()
    {
        if (!m_form) {
            m_form = new QFormLayout();
            m_form->setHorizontalSpacing(14);
            m_form->setVerticalSpacing(12);
            m_form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
            m_content->addLayout(m_form);
        }
        return m_form;
    }

    void setFocusWidget(QWidget *w) { m_focus = w; }

    bool run()
    {
        showOverlay();
        // 表单控件（日期/数字/勾选）自己会吃掉回车和 Esc，统一在这里拦：
        // 回车=确定、Esc=取消，行为与 NdMessageBox / NdInputDialog 一致
        for (QWidget *w : m_card->findChildren<QWidget *>())
            w->installEventFilter(this);
        if (m_focus)
            m_focus->setFocus();
        else
            setFocus();
        QEventLoop loop;
        m_loop = &loop;
        loop.exec();
        m_loop = nullptr;
        return m_ok;
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::KeyPress) {
            auto *ke = static_cast<QKeyEvent *>(event);
            if (ke->key() == Qt::Key_Escape) {
                finish(false);
                return true;
            }
            if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
                finish(true);
                return true;
            }
        }
        if (watched == this && event->type() == QEvent::MouseButtonRelease) {
            auto *me = static_cast<QMouseEvent *>(event);
            if (m_card && !m_card->geometry().contains(me->pos())) {
                finish(false);
                return true;
            }
        }
        return QWidget::eventFilter(watched, event);
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Escape)
            finish(false);
        else if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
            finish(true);
        else
            QWidget::keyPressEvent(event);
    }

private:
    void finish(bool ok)
    {
        m_ok = ok;
        hide();
        if (m_loop)
            m_loop->quit();
    }

    QWidget *m_card = nullptr;
    QVBoxLayout *m_content = nullptr;
    QFormLayout *m_form = nullptr;
    QWidget *m_focus = nullptr;
    QEventLoop *m_loop = nullptr;
    bool m_ok = false;
};

// 智能分配前的机台勾选弹窗：只有这里能决定本次参与分配的机台，
// 页面顶部的「机台」筛选框只是查看条件，不影响分配范围。
// 「其他」（人工/手动下线）固定参与，不可取消。
bool chooseDispatchMachines(QWidget *parent, QList<int> *outIds, QStringList *outFields)
{
    NdFormCard card(parent, QStringLiteral("智能分配 - 选择机台"), 360);
    QLabel *tip = new QLabel(QStringLiteral("勾选本次参与智能分配的机台（「其他」固定参与）："));
    tip->setWordWrap(true);
    card.content()->addWidget(tip);

    const QString cbQss = QStringLiteral(
        "QCheckBox{color:rgba(255,255,255,0.9);font-size:13px;spacing:8px;background:transparent;}"
        "QCheckBox::indicator{width:18px;height:18px;border:1px solid #4A5468;"
        "border-radius:4px;background:#22293C;}"
        "QCheckBox::indicator:checked{background:#43CF7C;border-color:#43CF7C;}"
        "QCheckBox::indicator:disabled{background:#3A4256;border-color:#4A5468;}");
    QList<NdCheckBox *> boxes;
    QList<int> ids;
    for (const CutMachine &m : DatabaseManager::instance().cutMachines()) {
        if (!m.active) continue;
        NdCheckBox *cb = new NdCheckBox(m.name);
        cb->setStyleSheet(cbQss);
        if (m.code == QLatin1String("OTHER")) {
            cb->setChecked(true);
            cb->setEnabled(false);   // 「其他」= 人工/手动下线，始终参与
            cb->setToolTip(QStringLiteral("「其他」为人工/手动下线，固定参与分配"));
        } else {
            cb->setChecked(true);
            boxes << cb;
            ids << m.id;
        }
        card.content()->addWidget(cb);
    }

    QLabel *ruleTip = new QLabel(QStringLiteral(
        "派单规则字段（默认全部参与；取消勾选后该类规则本次不生效）："));
    ruleTip->setWordWrap(true);
    card.content()->addWidget(ruleTip);
    const QList<QPair<QString, QString>> ruleFields = {
        {QStringLiteral("线径(截面)"), QStringLiteral("section")},
        {QStringLiteral("端子"), QStringLiteral("terminal")},
        {QStringLiteral("防水栓(压前作业)"), QStringLiteral("seal")},
        {QStringLiteral("颜色"), QStringLiteral("color")},
        {QStringLiteral("材质"), QStringLiteral("material")}
    };
    QList<QPair<QString, NdCheckBox *>> fieldBoxes;
    for (const auto &f : ruleFields) {
        NdCheckBox *cb = new NdCheckBox(f.first);
        cb->setStyleSheet(cbQss);
        cb->setChecked(true);
        card.content()->addWidget(cb);
        fieldBoxes.append({f.second, cb});
    }

    if (!card.run()) return false;
    outIds->clear();
    for (int i = 0; i < boxes.size(); ++i)
        if (boxes.at(i)->isChecked()) outIds->append(ids.at(i));
    if (outFields) {
        outFields->clear();
        for (const auto &f : fieldBoxes)
            if (f.second->isChecked()) outFields->append(f.first);
    }
    return true;
}
// 当前处于「派工中」的计划集合：任务与派工页只统计这些计划的任务。
// 历史计划/已完成计划的任务留在「历史计划」页看，不混进本页左下角数量。
QSet<int> dispatchingPlanIds()
{
    QSet<int> ids;
    for (const CutPlan &p : DatabaseManager::instance().cutPlans())
        if (p.dispatching) ids.insert(p.id);
    return ids;
}

// 派工数据发生变动（改机台 / 改状态 / 删除派工）后统一提醒：机台端缓存的任务需要刷新
void notifyDispatchChanged(QWidget *parent)
{
    NdMessageBox::information(parent, QStringLiteral("派工变动提醒"),
        QStringLiteral("派单任务有变动，请到机台端进入主界面进行数据更新。"));
}
} // namespace

CutTaskPage::CutTaskPage(QWidget *parent) : QWidget(parent)
{
    // 线束页所有表格统一为「图纸查询」风格：细边框、圆角、白色文字
    setStyleSheet(QStringLiteral(
        "#productTable{background:#2B3046;border:1px solid rgba(255,255,255,0.08);"
        "border-radius:4px;gridline-color:rgba(255,255,255,0.06);"
        "color:#FFFFFF;font-size:12px;}"
        "#productTable::item{color:#FFFFFF;}"
        "#productTable::item:selected{background:rgba(67,207,124,0.18);color:#fff;}"
        "QHeaderView::section{background:#22293C;color:#FFFFFF;"
        "border:none;border-bottom:1px solid rgba(255,255,255,0.10);"
        "font-size:11px;font-weight:normal;height:28px;}"));

    QVBoxLayout *root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);

    m_tabs = new QTabWidget(this);
    m_tabs->addTab(buildImportTab(), QStringLiteral("下线表导入"));
    m_tabs->addTab(buildTaskTab(), QStringLiteral("任务与派工"));
    m_tabs->addTab(buildRuleTab(), QStringLiteral("派单规则"));
    m_tabs->addTab(buildHarnessViewTab(), QStringLiteral("已导入线束"));
    m_tabs->addTab(buildHistoryPlanTab(), QStringLiteral("历史计划"));
    root->addWidget(m_tabs, 1);
    // 两个新页数据量大，切到对应页时才查询，避免进下线任务页多发 HTTP 造成卡顿
    connect(m_tabs, &QTabWidget::currentChanged, this, &CutTaskPage::onTabChanged);
}

bool CutTaskPage::eventFilter(QObject *obj, QEvent *event)
{
    if (event->type() == QEvent::MouseButtonPress
        && obj->property("clearRuleSelectionOnClick").toBool()) {
        onRuleReset();
    }
    return QWidget::eventFilter(obj, event);
}

QWidget *CutTaskPage::buildImportTab()
{
    QWidget *page = new QWidget(this);
    QVBoxLayout *lay = new QVBoxLayout(page);
    lay->setContentsMargins(10, 12, 10, 10);
    lay->setSpacing(10);

    QGridLayout *grid = new QGridLayout();
    grid->addWidget(new QLabel(QStringLiteral("下线表文件："), page), 0, 0);
    m_edtExcelPath = new QLineEdit(page);
    m_edtExcelPath->setReadOnly(true);
    m_edtExcelPath->setPlaceholderText(QStringLiteral("选择导出的下线表 .xls / .xlsx"));
    grid->addWidget(m_edtExcelPath, 0, 1);
    m_btnPick = new QPushButton(QStringLiteral("选择文件"), page);
    m_btnPick->setObjectName(QStringLiteral("btnEntry"));
    grid->addWidget(m_btnPick, 0, 2);
    m_btnImport = new QPushButton(QStringLiteral("导入"), page);
    m_btnImport->setObjectName(QStringLiteral("btnEntry"));
    m_btnImport->setEnabled(false);   // 未成功解析文件前不可点，避免客户端空数据导入崩溃
    grid->addWidget(m_btnImport, 0, 3);
    lay->addLayout(grid);

    m_lblImportInfo = new QLabel(QStringLiteral(""), page);
    m_lblImportInfo->setWordWrap(true);
    lay->addWidget(m_lblImportInfo);

    // ---- Excel 解析预览：紧跟导入区，固定高度，不再挤占下方两个管理模块 ----
    m_previewTable = new QTableWidget(page);
    m_previewTable->setObjectName(QStringLiteral("productTable"));
    m_previewTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_previewTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_previewTable->verticalHeader()->hide();
    m_previewTable->setWordWrap(true);
    m_previewTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_previewTable->verticalHeader()->setDefaultSectionSize(76);
    m_previewTable->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_previewTable->setMinimumHeight(160);
    m_previewTable->setMaximumHeight(200);
    lay->addWidget(m_previewTable, 0);

    // ---- 已导入线束 / 生产计划：上下平分剩余空间，均可拖动调整 ----
    QSplitter *splitter = new QSplitter(Qt::Vertical, page);
    splitter->setChildrenCollapsible(false);

    QWidget *batchPane = new QWidget(splitter);
    QVBoxLayout *batchLay = new QVBoxLayout(batchPane);
    batchLay->setContentsMargins(0, 0, 0, 0);
    batchLay->setSpacing(8);

    QHBoxLayout *batchBar = new QHBoxLayout();
    batchBar->setSpacing(8);
    batchBar->addWidget(new QLabel(QStringLiteral("已导入线束："), batchPane));
    m_lblBatchInfo = new QLabel(QStringLiteral("共 0 套线束"), batchPane);
    batchBar->addWidget(m_lblBatchInfo);
    batchBar->addStretch(1);
    // 搜索框（图纸查询风格）
    m_edtBatchSearch = new QLineEdit(batchPane);
    m_edtBatchSearch->setPlaceholderText(QStringLiteral("型号 / 批次号 / 来源文件…"));
    m_edtBatchSearch->setFixedWidth(220);
    batchBar->addWidget(m_edtBatchSearch);
    QPushButton *btnBatchSearch = new QPushButton(QStringLiteral("搜 索"), batchPane);
    btnBatchSearch->setObjectName(QStringLiteral("btnSearch"));
    btnBatchSearch->setCursor(Qt::PointingHandCursor);
    batchBar->addWidget(btnBatchSearch);
    m_btnCreatePlan = new QPushButton(QStringLiteral("创建计划"), batchPane);
    m_btnCreatePlan->setObjectName(QStringLiteral("btnEntry"));
    m_btnCreatePlan->setCursor(Qt::PointingHandCursor);
    m_btnCreatePlan->setToolTip(QStringLiteral("选中一个已导入线束，按型号+日期创建生产计划"));
    batchBar->addWidget(m_btnCreatePlan);
    m_btnBatchRefresh = new QPushButton(QStringLiteral("刷新列表"), batchPane);
    m_btnBatchRefresh->setObjectName(QStringLiteral("btnEntry"));
    batchBar->addWidget(m_btnBatchRefresh);
    m_btnBatchDelete = new QPushButton(QStringLiteral("删除线束"), batchPane);
    m_btnBatchDelete->setObjectName(QStringLiteral("btnDanger"));
    m_btnBatchDelete->setCursor(Qt::PointingHandCursor);
    m_btnBatchDelete->setToolTip(QStringLiteral("删除该线束及其全部明细、已生成的派工任务"));
    batchBar->addWidget(m_btnBatchDelete);
    batchLay->addLayout(batchBar);

    m_batchTable = new QTableWidget(batchPane);
    m_batchTable->setObjectName(QStringLiteral("productTable"));
    m_batchTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_batchTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_batchTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_batchTable->verticalHeader()->hide();
    batchLay->addWidget(m_batchTable, 1);
    splitter->addWidget(batchPane);

    QWidget *planPane = new QWidget(splitter);
    QVBoxLayout *planLay = new QVBoxLayout(planPane);
    planLay->setContentsMargins(0, 0, 0, 0);
    planLay->setSpacing(8);

    QHBoxLayout *planBar = new QHBoxLayout();
    planBar->setSpacing(8);
    planBar->addWidget(new QLabel(QStringLiteral("生产计划："), planPane));
    m_lblPlanInfo = new QLabel(QStringLiteral("共 0 个计划"), planPane);
    planBar->addWidget(m_lblPlanInfo);
    planBar->addStretch(1);
    m_edtPlanSearch = new QLineEdit(planPane);
    m_edtPlanSearch->setPlaceholderText(QStringLiteral("型号 / 计划日期…"));
    m_edtPlanSearch->setFixedWidth(220);
    planBar->addWidget(m_edtPlanSearch);
    QPushButton *btnPlanSearch = new QPushButton(QStringLiteral("搜 索"), planPane);
    btnPlanSearch->setObjectName(QStringLiteral("btnSearch"));
    btnPlanSearch->setCursor(Qt::PointingHandCursor);
    planBar->addWidget(btnPlanSearch);
    m_btnPlanToggle = new QPushButton(QStringLiteral("设为派工中 / 取消"), planPane);
    m_btnPlanToggle->setObjectName(QStringLiteral("btnEntry"));
    planBar->addWidget(m_btnPlanToggle);
    m_btnPlanDelete = new QPushButton(QStringLiteral("删除计划"), planPane);
    m_btnPlanDelete->setObjectName(QStringLiteral("btnDanger"));
    planBar->addWidget(m_btnPlanDelete);
    planLay->addLayout(planBar);

    m_planTable = new QTableWidget(planPane);
    m_planTable->setObjectName(QStringLiteral("productTable"));
    m_planTable->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_planTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_planTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_planTable->verticalHeader()->hide();
    m_planTable->setToolTip(QStringLiteral("双击「每条数量」单元格可修改该计划的生产数量（根）"));
    planLay->addWidget(m_planTable, 1);
    splitter->addWidget(planPane);

    QList<int> splitterSizes;
    splitterSizes << 10000 << 10000;
    splitter->setSizes(splitterSizes);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    lay->addWidget(splitter, 1);

    connect(m_btnPick, &QPushButton::clicked, this, &CutTaskPage::onPickExcel);
    connect(m_btnImport, &QPushButton::clicked, this, &CutTaskPage::onImport);
    connect(m_btnBatchDelete, &QPushButton::clicked, this, &CutTaskPage::onDeleteBatch);
    connect(m_btnBatchRefresh, &QPushButton::clicked, this, &CutTaskPage::refreshBatchTable);
    connect(m_btnCreatePlan, &QPushButton::clicked, this, &CutTaskPage::onCreatePlan);
    connect(m_edtBatchSearch, &QLineEdit::returnPressed, this, &CutTaskPage::onBatchSearch);
    connect(btnBatchSearch, &QPushButton::clicked, this, &CutTaskPage::onBatchSearch);
    connect(m_edtPlanSearch, &QLineEdit::returnPressed, this, &CutTaskPage::onPlanSearch);
    connect(btnPlanSearch, &QPushButton::clicked, this, &CutTaskPage::onPlanSearch);
    connect(m_planTable, &QTableWidget::cellClicked, this, &CutTaskPage::onPlanTableClicked);
    connect(m_planTable, &QTableWidget::cellChanged, this, &CutTaskPage::onPlanCellChanged);
    connect(m_btnPlanToggle, &QPushButton::clicked, this, &CutTaskPage::onPlanToggleDispatching);
    connect(m_btnPlanDelete, &QPushButton::clicked, this, &CutTaskPage::onPlanDelete);
    return page;
}

QWidget *CutTaskPage::buildTaskTab()
{
    QWidget *page = new QWidget(this);
    QVBoxLayout *lay = new QVBoxLayout(page);
    lay->setContentsMargins(10, 12, 10, 10);
    lay->setSpacing(10);

    QHBoxLayout *bar = new QHBoxLayout();
    bar->setSpacing(8);
    bar->addWidget(new QLabel(QStringLiteral("计划："), page));
    m_cmbPlan = new QComboBox(page);
    m_cmbPlan->addItem(QStringLiteral("全部计划"), 0);
    bar->addWidget(m_cmbPlan, 2);
    bar->addWidget(new QLabel(QStringLiteral("型号："), page));
    m_cmbBatch = new QComboBox(page);
    bar->addWidget(m_cmbBatch, 2);
    bar->addWidget(new QLabel(QStringLiteral("机台："), page));
    m_cmbMachine = new QComboBox(page);
    m_cmbMachine->addItem(QStringLiteral("全部机台"), QStringLiteral("all"));
    bar->addWidget(m_cmbMachine, 1);
    bar->addWidget(new QLabel(QStringLiteral("状态："), page));
    m_cmbStatus = new QComboBox(page);
    m_cmbStatus->addItem(QStringLiteral("全部"), QStringLiteral("all"));
    m_cmbStatus->addItem(QStringLiteral("待分配"), QStringLiteral("pending"));
    m_cmbStatus->addItem(QStringLiteral("待确认"), QStringLiteral("confirming"));
    m_cmbStatus->addItem(QStringLiteral("待生产"), QStringLiteral("assigned"));
    m_cmbStatus->addItem(QStringLiteral("进行中"), QStringLiteral("doing"));
    m_cmbStatus->addItem(QStringLiteral("已完成"), QStringLiteral("done"));
    bar->addWidget(m_cmbStatus, 1);
    m_btnRefresh = new QPushButton(QStringLiteral("刷新"), page);
    m_btnRefresh->setObjectName(QStringLiteral("btnEntry"));
    bar->addWidget(m_btnRefresh);
    m_btnAutoDispatch = new QPushButton(QStringLiteral("智能分配"), page);
    m_btnAutoDispatch->setObjectName(QStringLiteral("btnEntry"));
    m_btnAutoDispatch->setToolTip(QStringLiteral(
        "① 防水栓/端子等规则锁定机台；② 线径规则限定各机台适合的材料；"
        "③ 剩余任务按线径+线色归组，在适合的机台间挑最闲的，尽量均衡。\n"
        "下线表 Excel 自带的「机台」列不参与派工。\n"
        "只生成预览，可改少量任务的机台，确认后再派工。"));
    bar->addWidget(m_btnAutoDispatch);
    m_btnCommit = new QPushButton(QStringLiteral("确认派工"), page);
    m_btnCommit->setObjectName(QStringLiteral("btnEntry"));
    m_btnCommit->setToolTip(QStringLiteral("把表格中待确认的预览任务正式派到各机台"));
    m_btnCommit->setEnabled(false);
    bar->addWidget(m_btnCommit);
    lay->addLayout(bar);

    m_taskTable = new QTableWidget(page);
    m_taskTable->setObjectName(QStringLiteral("productTable"));
    // 仅「待确认」预览行的机台格可编辑，其余行通过 item flags 禁止编辑
    m_taskTable->setEditTriggers(QAbstractItemView::DoubleClicked
                                 | QAbstractItemView::EditKeyPressed);
    m_taskTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_taskTable->verticalHeader()->hide();   // 去掉白色行号列，与其它表格统一
    m_taskTable->setWordWrap(true);          // 单元格/表头文字自动换行，长内容折行显示
    m_taskTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // 彻底禁止横向滚动
    m_taskTable->verticalHeader()->setDefaultSectionSize(84);
    m_taskTable->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_taskTable->setItemDelegateForColumn(11, new MachineComboDelegate(m_taskTable));
    m_taskTable->setItemDelegateForColumn(14, new StatusComboDelegate(m_taskTable));
    m_taskTable->setToolTip(QStringLiteral(
        "双击「机台」可改派；双击已派工任务的「状态」可标记为已完成"));
    lay->addWidget(m_taskTable, 1);

    m_lblTaskInfo = new QLabel(QStringLiteral("共 0 条任务"), page);
    m_lblTaskInfo->setWordWrap(true);
    lay->addWidget(m_lblTaskInfo);

    connect(m_cmbPlan, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int) { refreshBatches(); refreshTasks(); });
    connect(m_btnRefresh, &QPushButton::clicked, this, &CutTaskPage::onRefresh);
    connect(m_btnAutoDispatch, &QPushButton::clicked, this, &CutTaskPage::onAutoDispatch);
    connect(m_btnCommit, &QPushButton::clicked, this, &CutTaskPage::onCommitDispatch);
    connect(m_taskTable, &QTableWidget::cellChanged, this, &CutTaskPage::onTaskCellChanged);
    connect(m_taskTable, &QTableWidget::cellChanged, this, &CutTaskPage::onTaskStatusChanged);
    // 筛选条件变化立即刷新表格
    connect(m_cmbBatch, &QComboBox::currentIndexChanged, this, &CutTaskPage::refreshTasks);
    connect(m_cmbMachine, &QComboBox::currentIndexChanged, this, &CutTaskPage::refreshTasks);
    connect(m_cmbStatus, &QComboBox::currentIndexChanged, this, &CutTaskPage::refreshTasks);
    return page;
}

// 派单规则：约束某类线径 / 端子 / 防水栓 只能发到指定机台。
// 命中规则的明细在「智能分配」时优先按规则锁定机台，其余再走 Excel 指定与均衡。
QWidget *CutTaskPage::buildRuleTab()
{
    QWidget *page = new QWidget(this);
    QVBoxLayout *rootLay = new QVBoxLayout(page);
    rootLay->setContentsMargins(10, 12, 10, 10);
    rootLay->setSpacing(10);

    // 左：规则设置表单；右：规则表格
    QHBoxLayout *panes = new QHBoxLayout();
    panes->setSpacing(14);
    QWidget *leftPane = new QWidget(page);
    leftPane->setObjectName(QStringLiteral("ruleFormPane"));
    leftPane->setProperty("clearRuleSelectionOnClick", true);
    leftPane->installEventFilter(this);
    leftPane->setMinimumWidth(420);
    QVBoxLayout *lay = new QVBoxLayout(leftPane);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(10);
    panes->addWidget(leftPane, 0);
    rootLay->addLayout(panes, 1);

    QGridLayout *grid = new QGridLayout();
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(8);
    grid->addWidget(new QLabel(QStringLiteral("匹配字段："), page), 0, 0);
    m_cmbRuleField = new QComboBox(page);
    m_cmbRuleField->addItem(QStringLiteral("线径(截面)"), QStringLiteral("section"));
    m_cmbRuleField->addItem(QStringLiteral("端子"), QStringLiteral("terminal"));
    m_cmbRuleField->addItem(QStringLiteral("防水栓(压前作业)"), QStringLiteral("seal"));
    m_cmbRuleField->addItem(QStringLiteral("颜色"), QStringLiteral("color"));
    m_cmbRuleField->addItem(QStringLiteral("材质"), QStringLiteral("material"));
    grid->addWidget(m_cmbRuleField, 0, 1);

    grid->addWidget(new QLabel(QStringLiteral("发给机台："), page), 0, 2);
    m_cmbRuleMachine = new QComboBox(page);
    grid->addWidget(m_cmbRuleMachine, 0, 3);

    // 第二行按字段类型二选一显示：线径 → 范围输入；其它字段 → 匹配方式+匹配值
    m_widgetRuleRange = new QWidget(page);
    QHBoxLayout *rangeLay = new QHBoxLayout(m_widgetRuleRange);
    rangeLay->setContentsMargins(0, 0, 0, 0);
    rangeLay->setSpacing(8);
    rangeLay->addWidget(new QLabel(QStringLiteral("线径范围："), m_widgetRuleRange));
    m_spinRuleMin = new QDoubleSpinBox(m_widgetRuleRange);
    m_spinRuleMin->setDecimals(2);
    m_spinRuleMin->setRange(0.05, 100.0);
    m_spinRuleMin->setSingleStep(0.25);
    m_spinRuleMin->setValue(0.5);
    m_spinRuleMax = new QDoubleSpinBox(m_widgetRuleRange);
    m_spinRuleMax->setDecimals(2);
    m_spinRuleMax->setRange(0.05, 100.0);
    m_spinRuleMax->setSingleStep(0.25);
    m_spinRuleMax->setValue(1.5);
    rangeLay->addWidget(m_spinRuleMin);
    rangeLay->addWidget(new QLabel(QStringLiteral("～"), m_widgetRuleRange));
    rangeLay->addWidget(m_spinRuleMax);
    rangeLay->addStretch(1);
    grid->addWidget(m_widgetRuleRange, 1, 0, 1, 4);

    m_widgetRuleMatch = new QWidget(page);
    QHBoxLayout *matchLay = new QHBoxLayout(m_widgetRuleMatch);
    matchLay->setContentsMargins(0, 0, 0, 0);
    matchLay->setSpacing(8);
    matchLay->addWidget(new QLabel(QStringLiteral("匹配方式："), m_widgetRuleMatch));
    m_cmbRuleMatch = new QComboBox(m_widgetRuleMatch);
    m_cmbRuleMatch->addItem(QStringLiteral("精确等于"), QStringLiteral("exact"));
    m_cmbRuleMatch->addItem(QStringLiteral("包含"), QStringLiteral("contains"));
    m_cmbRuleMatch->addItem(QStringLiteral("开头是"), QStringLiteral("prefix"));
    matchLay->addWidget(m_cmbRuleMatch);
    matchLay->addSpacing(18);
    matchLay->addWidget(new QLabel(QStringLiteral("匹配值："), m_widgetRuleMatch));
    m_edtRuleValue = new QLineEdit(m_widgetRuleMatch);
    m_edtRuleValue->setPlaceholderText(QStringLiteral("如 PP2011101"));
    matchLay->addWidget(m_edtRuleValue, 1);
    grid->addWidget(m_widgetRuleMatch, 1, 0, 1, 4);

    lay->addLayout(grid);

    // 规则操作按钮：新增 / 保存修改 分开，另加启用-禁用
    QHBoxLayout *btns = new QHBoxLayout();
    btns->setSpacing(8);
    btns->addWidget(new QLabel(QStringLiteral("表单操作："), page));
    m_btnRuleAdd = new QPushButton(QStringLiteral("新增规则"), page);
    m_btnRuleAdd->setObjectName(QStringLiteral("btnEntry"));
    m_btnRuleAdd->setToolTip(QStringLiteral("把表单内容添加为一条新规则"));
    btns->addWidget(m_btnRuleAdd);
    m_btnRuleSave = new QPushButton(QStringLiteral("保存修改"), page);
    m_btnRuleSave->setObjectName(QStringLiteral("btnEntry"));
    m_btnRuleSave->setToolTip(QStringLiteral("把表单内容保存到表格中选中的规则上"));
    btns->addWidget(m_btnRuleSave);
    btns->addSpacing(18);
    btns->addWidget(new QLabel(QStringLiteral("选中规则："), page));
    m_btnRuleToggle = new QPushButton(QStringLiteral("禁用规则"), page);
    m_btnRuleToggle->setObjectName(QStringLiteral("btnDanger"));  // 红色：停用规则
    m_btnRuleToggle->setCursor(Qt::PointingHandCursor);
    m_btnRuleToggle->setToolTip(QStringLiteral("切换选中规则的启用状态，停用后不参与智能分配"));
    btns->addWidget(m_btnRuleToggle);
    m_btnRuleDelete = new QPushButton(QStringLiteral("删除规则"), page);
    m_btnRuleDelete->setObjectName(QStringLiteral("btnDanger"));  // 红色：不可恢复的删除
    m_btnRuleDelete->setCursor(Qt::PointingHandCursor);
    btns->addWidget(m_btnRuleDelete);
    btns->addStretch(1);
    lay->addLayout(btns);

    // 左侧下方留白：派单规则速查（按字段逐条说明，避免顶部一长段文字看不清）
    QTextEdit *ruleHelp = new QTextEdit(leftPane);
    ruleHelp->setReadOnly(true);
    ruleHelp->setFrameShape(QFrame::NoFrame);
    ruleHelp->setStyleSheet(QStringLiteral(
        "QTextEdit { background: transparent; color: #C9D6E8; border: none; }"));
    ruleHelp->setHtml(QStringLiteral(
        "<div style='line-height:140%;'>"
        "<b style='color:#5CE0A0;'>派单规则</b><br>"
        "1. 线径范围设置：字段选「线径(截面)」，填范围如 0.50～1.50；只限定该截面能派给哪些机台，超出所有范围归「其他」人工下线。<br>"
        "2. 端子 / 防水栓：字段选「端子」或「防水栓(压前作业)」，按编号匹配，如 PP2011101 只发一号机；命中即锁定机台，不参与均衡。<br>"
        "3. 颜色：字段选「颜色」，按线色匹配（如 W、R、B），派给指定机台。<br>"
        "4. 材质：字段选「材质」，按导线材质匹配（如 FLRY-B），派给指定机台。<br>"
        "5. 屏蔽件自动归「其他」：端子 / 防水栓 / 材质含「屏蔽」一律人工/手动下线，优先于其它规则，无需建规则。<br>"
        "6. xx改xx / xx改为xx：规则只认「改」后面的文字，如「JX10.67改DJ454A」按 DJ454A 匹配；「A改为B」按 B 匹配，前面内容忽略。<br>"
        "<b style='color:#5CE0A0;'>智能分配规则</b><br>"
        "① 防水栓 / 端子规则锁定机台；② 线径规则限定各机台适合的材料；③ 剩余任务按线径+线色归组，在适合的机台间挑最闲的，尽量均衡。<br>"
        "④ 下线表 Excel 自带的「机台」列不参与派工；⑤ 只生成预览，可改少量任务的机台，确认后再派工。"
        "</div>"));
    lay->addWidget(ruleHelp, 1);

    QWidget *rightPane = new QWidget(page);
    rightPane->setProperty("clearRuleSelectionOnClick", true);
    rightPane->installEventFilter(this);
    QVBoxLayout *rightLay = new QVBoxLayout(rightPane);
    rightLay->setContentsMargins(0, 0, 0, 0);
    rightLay->setSpacing(8);
    m_ruleTable = new QTableWidget(rightPane);
    m_ruleTable->setObjectName(QStringLiteral("productTable"));
    m_ruleTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_ruleTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_ruleTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_ruleTable->verticalHeader()->hide();
    rightLay->addWidget(m_ruleTable, 1);

    m_lblRuleInfo = new QLabel(QStringLiteral("共 0 条规则（点击表格行可载入编辑）"), rightPane);
    rightLay->addWidget(m_lblRuleInfo);
    panes->addWidget(rightPane, 1);

    connect(m_btnRuleAdd, &QPushButton::clicked, this, &CutTaskPage::onRuleAdd);
    connect(m_btnRuleSave, &QPushButton::clicked, this, &CutTaskPage::onRuleSave);
    connect(m_btnRuleToggle, &QPushButton::clicked, this, &CutTaskPage::onRuleToggle);
    connect(m_btnRuleDelete, &QPushButton::clicked, this, &CutTaskPage::onRuleDelete);
    connect(m_edtRuleValue, &QLineEdit::returnPressed, this, &CutTaskPage::onRuleAdd);
    connect(m_ruleTable, &QTableWidget::cellClicked, this, &CutTaskPage::onRuleRowClicked);
    connect(m_ruleTable, &QTableWidget::clicked, this, [this](const QModelIndex &idx) {
        if (!idx.isValid() || !m_ruleTable->item(idx.row(), 0))
            onRuleReset();   // 点击表格空白处清空左侧表单
    });
    connect(m_cmbRuleField, &QComboBox::currentIndexChanged, this, &CutTaskPage::updateRuleInputs);
    updateRuleInputs();
    updateRuleButtons();
    return page;
}

// ==================== 已导入线束：左侧型号列表 + 右侧明细 ====================
QWidget *CutTaskPage::buildHarnessViewTab()
{
    QWidget *page = new QWidget(this);
    QVBoxLayout *lay = new QVBoxLayout(page);
    lay->setContentsMargins(10, 12, 10, 10);
    lay->setSpacing(8);

    QHBoxLayout *bar = new QHBoxLayout();
    bar->setSpacing(8);
    bar->addWidget(new QLabel(QStringLiteral("线束型号："), page));
    m_edtHarnessViewSearch = new QLineEdit(page);
    m_edtHarnessViewSearch->setPlaceholderText(QStringLiteral("型号 / 批次号 / 来源文件…"));
    m_edtHarnessViewSearch->setFixedWidth(260);
    bar->addWidget(m_edtHarnessViewSearch);
    QPushButton *btnSearch = new QPushButton(QStringLiteral("搜 索"), page);
    btnSearch->setObjectName(QStringLiteral("btnSearch"));
    btnSearch->setCursor(Qt::PointingHandCursor);
    bar->addWidget(btnSearch);
    QPushButton *btnRefresh = new QPushButton(QStringLiteral("刷新"), page);
    btnRefresh->setObjectName(QStringLiteral("btnEntry"));
    bar->addWidget(btnRefresh);
    bar->addStretch(1);
    lay->addLayout(bar);

    QSplitter *split = new QSplitter(Qt::Horizontal, page);
    split->setChildrenCollapsible(false);

    QWidget *leftPane = new QWidget(split);
    QVBoxLayout *leftLay = new QVBoxLayout(leftPane);
    leftLay->setContentsMargins(0, 0, 0, 0);
    leftLay->setSpacing(6);
    m_harnessListTable = new QTableWidget(leftPane);
    m_harnessListTable->setObjectName(QStringLiteral("productTable"));
    m_harnessListTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_harnessListTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_harnessListTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_harnessListTable->verticalHeader()->hide();
    m_harnessListTable->setWordWrap(true);
    leftLay->addWidget(m_harnessListTable, 1);
    m_lblHarnessViewInfo = new QLabel(QStringLiteral("共 0 套线束"), leftPane);
    leftLay->addWidget(m_lblHarnessViewInfo);
    split->addWidget(leftPane);

    QWidget *rightPane = new QWidget(split);
    QVBoxLayout *rightLay = new QVBoxLayout(rightPane);
    rightLay->setContentsMargins(0, 0, 0, 0);
    rightLay->setSpacing(6);
    QLabel *hint = new QLabel(QStringLiteral("线束明细：选中左侧型号后显示该线束的全部明细行"), rightPane);
    hint->setWordWrap(true);
    rightLay->addWidget(hint);
    m_harnessDetailTable = new QTableWidget(rightPane);
    m_harnessDetailTable->setObjectName(QStringLiteral("productTable"));
    m_harnessDetailTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_harnessDetailTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_harnessDetailTable->verticalHeader()->hide();
    m_harnessDetailTable->setWordWrap(true);
    rightLay->addWidget(m_harnessDetailTable, 1);
    split->addWidget(rightPane);

    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->setSizes(QList<int>() << 360 << 900);
    lay->addWidget(split, 1);

    connect(btnSearch, &QPushButton::clicked, this, &CutTaskPage::onHarnessViewSearch);
    connect(m_edtHarnessViewSearch, &QLineEdit::returnPressed, this, &CutTaskPage::onHarnessViewSearch);
    connect(btnRefresh, &QPushButton::clicked, this, [this]() {
        refreshHarnessList();
        refreshHarnessDetail();
    });
    connect(m_harnessListTable, &QTableWidget::cellClicked, this, &CutTaskPage::onHarnessListClicked);
    return page;
}

// ==================== 历史计划：左侧计划列表 + 右侧计划内容 ====================
QWidget *CutTaskPage::buildHistoryPlanTab()
{
    QWidget *page = new QWidget(this);
    QVBoxLayout *lay = new QVBoxLayout(page);
    lay->setContentsMargins(10, 12, 10, 10);
    lay->setSpacing(8);

    QHBoxLayout *bar = new QHBoxLayout();
    bar->setSpacing(8);
    bar->addWidget(new QLabel(QStringLiteral("历史计划："), page));
    m_edtHistorySearch = new QLineEdit(page);
    m_edtHistorySearch->setPlaceholderText(QStringLiteral("型号 / 计划日期…"));
    m_edtHistorySearch->setFixedWidth(260);
    bar->addWidget(m_edtHistorySearch);
    QPushButton *btnSearch = new QPushButton(QStringLiteral("搜 索"), page);
    btnSearch->setObjectName(QStringLiteral("btnSearch"));
    btnSearch->setCursor(Qt::PointingHandCursor);
    bar->addWidget(btnSearch);
    QPushButton *btnRefresh = new QPushButton(QStringLiteral("刷新"), page);
    btnRefresh->setObjectName(QStringLiteral("btnEntry"));
    bar->addWidget(btnRefresh);
    bar->addStretch(1);
    lay->addLayout(bar);

    QSplitter *split = new QSplitter(Qt::Horizontal, page);
    split->setChildrenCollapsible(false);

    QWidget *leftPane = new QWidget(split);
    QVBoxLayout *leftLay = new QVBoxLayout(leftPane);
    leftLay->setContentsMargins(0, 0, 0, 0);
    leftLay->setSpacing(6);
    m_historyPlanTable = new QTableWidget(leftPane);
    m_historyPlanTable->setObjectName(QStringLiteral("productTable"));
    m_historyPlanTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_historyPlanTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_historyPlanTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_historyPlanTable->verticalHeader()->hide();
    m_historyPlanTable->setWordWrap(true);
    m_historyPlanTable->setToolTip(QStringLiteral(
        "这里列出不在派工中、或已全部完成的计划；派工中的计划请到「任务与派工」页查看"));
    leftLay->addWidget(m_historyPlanTable, 1);
    m_lblHistoryInfo = new QLabel(QStringLiteral("共 0 个历史计划"), leftPane);
    leftLay->addWidget(m_lblHistoryInfo);
    split->addWidget(leftPane);

    QWidget *rightPane = new QWidget(split);
    QVBoxLayout *rightLay = new QVBoxLayout(rightPane);
    rightLay->setContentsMargins(0, 0, 0, 0);
    rightLay->setSpacing(6);
    QLabel *hint = new QLabel(QStringLiteral("计划内容：有派工任务时显示任务明细，未派工则显示来源线束明细"), rightPane);
    hint->setWordWrap(true);
    rightLay->addWidget(hint);
    m_historyDetailTable = new QTableWidget(rightPane);
    m_historyDetailTable->setObjectName(QStringLiteral("productTable"));
    m_historyDetailTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_historyDetailTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_historyDetailTable->verticalHeader()->hide();
    m_historyDetailTable->setWordWrap(true);
    rightLay->addWidget(m_historyDetailTable, 1);
    split->addWidget(rightPane);

    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->setSizes(QList<int>() << 440 << 900);
    lay->addWidget(split, 1);

    connect(btnSearch, &QPushButton::clicked, this, &CutTaskPage::onHistorySearch);
    connect(m_edtHistorySearch, &QLineEdit::returnPressed, this, &CutTaskPage::onHistorySearch);
    connect(btnRefresh, &QPushButton::clicked, this, [this]() {
        refreshHistoryPlanList();
        refreshHistoryDetail();
    });
    connect(m_historyPlanTable, &QTableWidget::cellClicked, this, &CutTaskPage::onHistoryPlanClicked);
    return page;
}

// 线径规则只显示范围输入，其余字段只显示匹配方式 + 匹配值（互斥隐藏，避免干扰）
void CutTaskPage::updateRuleInputs()
{
    const bool range = (m_cmbRuleField->currentData().toString() == QLatin1String("section"));
    m_widgetRuleRange->setVisible(range);
    m_widgetRuleMatch->setVisible(!range);
}

// 按钮可用状态：新增只看是否登录；保存/启用/删除必须先在表格里选中规则
void CutTaskPage::updateRuleButtons()
{
    const bool editing = (m_editingRuleId > 0);
    m_btnRuleAdd->setEnabled(m_ruleEditable);
    m_btnRuleSave->setEnabled(m_ruleEditable && editing);
    m_btnRuleToggle->setEnabled(m_ruleEditable && editing);
    m_btnRuleDelete->setEnabled(m_ruleEditable && editing);
    m_btnRuleToggle->setText(m_editingRuleEnabled ? QStringLiteral("禁用规则")
                                                  : QStringLiteral("启用规则"));
}

// 读取表单内容（不含 id / enabled），校验失败时弹提示
bool CutTaskPage::collectRuleForm(CutRule *rule)
{
    if (!rule) return false;
    rule->field = m_cmbRuleField->currentData().toString();
    rule->machineId = m_cmbRuleMachine->currentData().toInt();
    if (rule->machineId <= 0) {
        NdMessageBox::information(this, QStringLiteral("派单规则"),
            QStringLiteral("请选择目标机台。"));
        return false;
    }
    if (rule->isRange()) {
        double lo = m_spinRuleMin->value();
        double hi = m_spinRuleMax->value();
        if (lo > hi) qSwap(lo, hi);
        rule->matchType = QStringLiteral("range");
        rule->matchValue = QStringLiteral("%1-%2")
            .arg(QString::number(lo, 'g', 10), QString::number(hi, 'g', 10));
    } else {
        rule->matchType = m_cmbRuleMatch->currentData().toString();
        rule->matchValue = m_edtRuleValue->text().trimmed();
        if (rule->matchValue.isEmpty()) {
            NdMessageBox::information(this, QStringLiteral("派单规则"),
                QStringLiteral("请填写匹配值，如 PP2011101。"));
            return false;
        }
    }
    return true;
}

void CutTaskPage::onPageShown()
{
    refreshBatches();
    refreshBatchTable();
    refreshPlanTable();
    refreshTasks();
    refreshRules();
}

void CutTaskPage::setLoggedIn(const QString &user)
{
    m_currentUser = user;
    const bool editable = !user.isEmpty();
    // 导入按钮同时要求「已登录」和「已成功解析文件」，防止客户端空数据导入崩溃
    m_btnImport->setEnabled(editable && !m_parsedItems.isEmpty());
    m_btnAutoDispatch->setEnabled(editable);
    m_btnCommit->setEnabled(editable && !m_previewTasks.isEmpty());
    m_btnBatchDelete->setEnabled(editable);
    m_ruleEditable = editable;
    updateRuleButtons();
}

void CutTaskPage::onPickExcel()
{
    const QString path = QFileDialog::getOpenFileName(this,
        QStringLiteral("选择下线表"), QString(),
        QStringLiteral("Excel 文件 (*.xls);;所有文件 (*.*)"));
    if (path.isEmpty())
        return;
    m_excelPath = path;
    m_edtExcelPath->setText(path);

    // 立即解析预览
    QString model, batchNo, err;
    QList<CutItem> items;
    QStringList warnings;
    if (!parseExcel(path, &model, &batchNo, &items, &err, &warnings)) {
        m_lblImportInfo->setText(QStringLiteral("解析失败：%1").arg(err));
        m_previewTable->setRowCount(0);
        m_parsedItems.clear();
        m_btnImport->setEnabled(false);
        return;
    }
    m_btnImport->setEnabled(true);
    m_parsedItems = items;
    m_parsedModel = model;
    m_parsedBatchNo = batchNo;
    // 关键列空值检查：序号/回路/材质/截面/颜色/长度/左剥皮/右剥皮
    {
        struct Col { const char *name; bool empty; };
        QStringList empties;
        for (int i = 0; i < items.size(); ++i) {
            const CutItem &it = items.at(i);
            const Col cols[] = {
                { "序号", it.seq <= 0 },
                { "回路", it.circuit.isEmpty() },
                { "材质", it.material.isEmpty() },
                { "横截面积", it.section.isEmpty() },
                { "颜色", it.color.isEmpty() },
                { "长度", it.wireLength.isEmpty() || it.wireLength == QLatin1String("0") },
                { "左剥皮", it.stripLeft.isEmpty() },
                { "右剥皮", it.stripRight.isEmpty() }
            };
            QStringList rowEmpty;
            for (const Col &c : cols)
                if (c.empty) rowEmpty << QString::fromUtf8(c.name);
            if (!rowEmpty.isEmpty())
                empties << QStringLiteral("原表行 %1：%2 为空").arg(i + 1).arg(rowEmpty.join(QStringLiteral("、")));
        }
        if (!empties.isEmpty()) {
            const QString preview = empties.mid(0, 20).join(QLatin1Char('\n'));
            NdMessageBox::warning(this, QStringLiteral("下线表空数据检查"),
                QStringLiteral("以下明细的关键列为空，导入后可能影响派单规则匹配，请先在表格里核对：\n\n%1%2")
                    .arg(preview, empties.size() > 20
                         ? QStringLiteral("\n\n……另有 %1 行，共 %2 行存在空值。")
                             .arg(empties.size() - 20).arg(empties.size())
                         : QString()));
        }
    }
    QString info = QStringLiteral("线束型号：%1　批次号：%2　共解析 %3 条明细，确认无误后点「导入」。")
                       .arg(model).arg(batchNo).arg(items.size());
    if (!warnings.isEmpty())
        info += QStringLiteral("　⚠ 原表有 %1 处数据异常，已按提示替代，序号未错位。")
                    .arg(warnings.size());
    m_lblImportInfo->setText(info);
    showPreview(items);
    if (!warnings.isEmpty()) {
        NdMessageBox::warning(this, QStringLiteral("原表数据异常"),
            QStringLiteral("检测到原表有数据被改动，为避免后面的行整体错位，导入时按以下方式替代：\n\n%1\n\n"
                           "这些行已保留并参与导入，请在预览表格里核对。")
                .arg(warnings.join(QLatin1Char('\n'))));
    }
}

bool CutTaskPage::parseExcel(const QString &path, QString *modelName, QString *batchNo,
                             QList<CutItem> *items, QString *err, QStringList *warnings) const
{
    QList<QStringList> rows;
    if (!XlsReader::read(path, rows, err))
        return false;

    // 标题区按「标签 + 同行右侧最近的非空单元格」提取。
    // 生产表有合并单元格，XlsReader 可能丢掉前置空格，不能假定标签固定在 B 列、值固定在 C 列。
    auto labeledValue = [&rows](const QString &label, const QStringList &stopLabels,
                                int maxRows) -> QString {
        for (int r = 0; r < qMin(maxRows, rows.size()); ++r) {
            const QStringList &row = rows.at(r);
            for (int c = 0; c < row.size(); ++c) {
                const QString v = row.at(c).trimmed();
                const int pos = v.indexOf(label);
                if (pos < 0) continue;
                int at = pos + label.size();
                while (at < v.size() &&
                       (v.at(at) == QLatin1Char(':') || v.mid(at, 1) == QStringLiteral("：")))
                    ++at;
                const QString sameCell = v.mid(at).trimmed();
                if (!sameCell.isEmpty())
                    return sameCell;
                for (int nc = c + 1; nc < row.size(); ++nc) {
                    const QString val = row.at(nc).trimmed();
                    if (val.isEmpty())
                        continue;
                    bool isNextLabel = false;
                    for (const QString &stop : stopLabels) {
                        if (val.contains(stop)) { isNextLabel = true; break; }
                    }
                    if (isNextLabel)
                        break;
                    return val;
                }
            }
        }
        return QString();
    };
    const QStringList titleStops = {
        QStringLiteral("型号"), QStringLiteral("批次号"), QStringLiteral("数量"),
        QStringLiteral("打印份数"), QStringLiteral("打印到"), QStringLiteral("只打印"),
        QStringLiteral("从")
    };

    // 线束型号：一律取表格标题区「型号：」的值（HRC-…/034-1/111111/ND-… 都可以），
    // 导入后的「已导入线束.型号」和任务表「型号」都直接用这个值，保证三者一致。
    // 只有「型号：」标签根本不存在时才回退到文件名。
    if (modelName) {
        *modelName = labeledValue(QStringLiteral("型号"), titleStops, 3);
        if (modelName->isEmpty())
            *modelName = QFileInfo(path).baseName();
    }

    // 批次号：优先取「批次号：」右侧单元格，例如「样品」；不允许被「从/打印到」等标签带偏
    if (batchNo) {
        *batchNo = labeledValue(QStringLiteral("批次号"), titleStops, 30);
        if (batchNo->isEmpty()) {
            for (int r = 0; r < qMin(30, rows.size()) && batchNo->isEmpty(); ++r) {
                for (int c = 0; c < rows.at(r).size(); ++c) {
                    const QString v = rows.at(r).at(c).trimmed();
                    if (!v.contains(QStringLiteral("批次号"))) continue;
                    const int pos = v.indexOf(QStringLiteral("批次号")) + 4;
                    int at = pos;
                    while (at < v.size() &&
                           (v.at(at) == QLatin1Char(':') || v.mid(at, 1) == QStringLiteral("：")))
                        ++at;
                    const QString same = v.mid(at).trimmed();
                    if (!same.isEmpty()) { *batchNo = same; break; }
                    for (int nc = c + 1; nc < rows.at(r).size(); ++nc) {
                        const QString val = rows.at(r).at(nc).trimmed();
                        if (val.isEmpty()) continue;
                        bool isNextLabel = false;
                        for (const QString &stop : titleStops) {
                            if (val.contains(stop)) { isNextLabel = true; break; }
                        }
                        if (isNextLabel) break;
                        *batchNo = val;
                        break;
                    }
                }
            }
        }
        if (batchNo->isEmpty()) *batchNo = modelName ? *modelName : QString();
    }

    // 实际生产 Excel 有合并单元格，XlsReader 读出来列会错位：
    //   C0 是标签模板残留垃圾列；真正的回路编号在 C1，材质 C2，截面 C3，
    //   颜色 C4，长度 C5，左/右剥皮 C6/C7，左/右端子 C8/C9，压前作业 C10/C11。
    // 用「长度列(C5)是数字 且 左端子列(C8)非空 且 回路列(C1)非空」识别数据行，
    // 跳过标题/参数/表头/「列N」说明行。
    auto cell = [&rows](int r, int c) -> QString {
        if (r < 0 || r >= rows.size() || c < 0 || c >= rows.at(r).size()) return QString();
        return rows.at(r).at(c).trimmed();
    };
    const int C_CIRCUIT = 1, C_MAT = 2, C_SEC = 3, C_COLOR = 4, C_LEN = 5;
    const int C_SL = 6, C_SR = 7, C_TL = 8, C_TR = 9, C_WL = 10, C_WR = 11;
    auto usableMaterial = [](const QString &v) {
        return !v.isEmpty() && !v.contains(QStringLiteral("剥皮"))
            && !v.contains(QStringLiteral("端子")) && !v.contains(QStringLiteral("材质"))
            && !v.contains(QStringLiteral("作业"));
    };

    // 序号列：本表 A 列（C0）就是「序号」，若表头出现在别的列则以表头为准。
    // 数据行的序号直接取原值，保证「原表序号」与 Excel 完全一致；此前按检测到的
    // 数据行自动计数，中途漏掉/多算一行就会整体错位（如 Excel 184 行是 K06，导入后显示 K07）。
    int seqCol = 0;
    for (int r = 0; r < qMin(40, rows.size()); ++r) {
        bool found = false;
        for (int c = 0; c < qMin(4, rows.at(r).size()); ++c) {
            if (rows.at(r).at(c).trimmed().contains(QStringLiteral("序号"))) {
                seqCol = c;
                found = true;
                break;
            }
        }
        if (found) break;
    }

    int autoSeq = 0;
    for (int r = 0; r < rows.size(); ++r) {
        const QString circuit = cell(r, C_CIRCUIT);
        const QString terminalLeft = cell(r, C_TL);
        if (circuit.isEmpty() || terminalLeft.isEmpty()) continue;

        bool seqOk = false;
        const int excelSeq = cell(r, seqCol).toInt(&seqOk);
        const bool hasSeq = seqOk && excelSeq > 0;

        const QString len = cell(r, C_LEN);
        bool lenOk = false;
        len.toDouble(&lenOk);
        bool secOk = false;
        cell(r, C_SEC).toDouble(&secOk);

        // 数据行判定：回路 + 左端子非空，且长度或截面积至少有一个是数字。
        // 表尾「不下料 / 卡给压接」的汇总行这些列全空，仍会被跳过。
        if (!lenOk && !secOk) continue;

        // 原表被手工改过（长度写成「取消」或留空）时不能直接丢掉这一行：
        // 少一行会让后面的「原表序号 → 明细」整体错位。保留该行，长度用 0 占位并给出提示。
        const bool firstDataRow = (autoSeq == 0);
        CutItem it;
        ++autoSeq;
        it.seq = hasSeq ? excelSeq : autoSeq;
        if (!lenOk && warnings) {
            const QString where = hasSeq
                ? QStringLiteral("原表序号 %1").arg(excelSeq)
                : QStringLiteral("原表第 %1 行").arg(r + 1);
            warnings->append(QStringLiteral("%1（回路 %2）：长度「%3」不是数字，已用 0 替代")
                                 .arg(where, circuit,
                                      len.isEmpty() ? QStringLiteral("空") : len));
        }
        it.circuit = circuit;
        QString mat = cell(r, C_MAT);
        // 合并单元格导致个别行材质列读到表头残留（如「右剥皮」），这些值不是材质，置空待补
        if (!usableMaterial(mat)) mat.clear();
        // 首条明细的材质单元格偶尔被 Excel 合并单元格读空：用下一条明细的材质补齐
        if (mat.isEmpty() && firstDataRow) {
            for (int nr = r + 1; nr < rows.size(); ++nr) {
                const QString next = cell(nr, C_MAT);
                if (!usableMaterial(next)) continue;
                mat = next;
                break;
            }
        }
        it.material = mat;
        it.section = cell(r, C_SEC);
        it.color = cell(r, C_COLOR);
        it.wireLength = lenOk ? len : QStringLiteral("0");
        it.stripLeft = cell(r, C_SL);
        it.stripRight = cell(r, C_SR);
        it.terminalLeft = cell(r, C_TL);
        it.terminalRight = cell(r, C_TR);
        it.workLeft = cell(r, C_WL);
        it.workRight = cell(r, C_WR);
        // 原表末尾的「机台」列不再导入：机台一律由派单规则 + 线径能力 + 均衡决定
        items->append(it);
    }
    if (items->isEmpty()) {
        if (err) *err = QStringLiteral("未解析到数据行（需包含回路编号、长度、左端子）");
        return false;
    }
    return true;
}

void CutTaskPage::showPreview(const QList<CutItem> &items)
{
    const QStringList headers = { QStringLiteral("序号"), QStringLiteral("回路编号"),
        QStringLiteral("材质"), QStringLiteral("截面"), QStringLiteral("颜色"),
        QStringLiteral("长度"), QStringLiteral("左剥"), QStringLiteral("右剥"),
        QStringLiteral("左端子"), QStringLiteral("右端子"),
        QStringLiteral("左压前作业"), QStringLiteral("右压前作业") };
    m_previewTable->clear();
    setCenteredHeaders(m_previewTable, headers);
    m_previewTable->setRowCount(items.size());
    for (int r = 0; r < items.size(); ++r) {
        const CutItem &it = items.at(r);
        const QStringList row = { QString::number(it.seq), it.circuit, it.material,
            it.section, it.color, it.wireLength, it.stripLeft, it.stripRight,
            it.terminalLeft, it.terminalRight, it.workLeft, it.workRight };
        for (int c = 0; c < row.size(); ++c)
            m_previewTable->setItem(r, c, centeredItem(row.at(c)));
    }
    // 列宽填满表格可视区：所有列一屏显示；文字过长自动换行；彻底禁止横向滚动
    QHeaderView *hh = m_previewTable->horizontalHeader();
    hh->setMinimumSectionSize(100);                     // 全局最小列宽，避免被挤坏
    // 先设固定宽度（确保表头文字完整），再把几列改 Stretch 吸收剩余空间
    const int fixedWidths[] = { 50, 115, 80, 60, 55, 80, 55, 55, 120, 120, 130, 130 };
    for (int c = 0; c < headers.size(); ++c) {
        m_previewTable->setColumnWidth(c, fixedWidths[c]);
        if (c == 10 || c == 11)
            hh->setSectionResizeMode(c, QHeaderView::Stretch);  // 左/右压前作业列吸收剩余
        else
            hh->setSectionResizeMode(c, QHeaderView::Fixed);
    }
    for (int r = 0; r < m_previewTable->rowCount(); ++r)
        m_previewTable->setRowHeight(r, 76);
    m_previewTable->horizontalScrollBar()->setValue(0);
}

void CutTaskPage::onImport()
{
    if (m_excelPath.isEmpty() || m_parsedItems.isEmpty()) {
        NdMessageBox::information(this, QStringLiteral("下线表导入"),
            QStringLiteral("请先选择并成功解析下线表文件，再点「导入」。"));
        return;
    }
    // 批次名称统一取表格中的型号，不再弹窗允许改写，避免和任务表「型号」列不一致
    const QString model = m_parsedModel.trimmed();
    if (model.isEmpty()) {
        NdMessageBox::information(this, QStringLiteral("下线表导入"),
            QStringLiteral("未解析到表格中的型号，请确认线下表标题区「型号：」有值。"));
        return;
    }

    CutBatch batch;
    batch.name = model;
    batch.batchNo = m_parsedBatchNo.trimmed().isEmpty() ? batch.name : m_parsedBatchNo.trimmed();
    batch.fileName = QFileInfo(m_excelPath).fileName();
    batch.creator = m_currentUser;
    QString err;
    const int id = DatabaseManager::instance().cutImportBatch(batch, m_parsedItems, &err);
    if (id < 0) {
        NdMessageBox::information(this, QStringLiteral("导入失败"),
            err.isEmpty() ? QStringLiteral("导入失败。") : err);
        return;
    }
    refreshBatches();
    refreshBatchTable();
    const int batchIdx = m_cmbBatch->findData(id);
    if (batchIdx >= 0) m_cmbBatch->setCurrentIndex(batchIdx);
    refreshTasks();
    NdMessageBox::information(this, QStringLiteral("导入完成"),
        QStringLiteral("已建立线束「%1」，共 %2 条明细。请在「已导入线束」中选中该线束并创建计划。")
        .arg(batch.name).arg(m_parsedItems.size()));
}

void CutTaskPage::onRefresh()
{
    refreshBatches();
    refreshPlanTable();
    refreshTasks();
}

// 智能分配：只生成建议（预览），不写任务表；确认后才正式派工
// 多计划模式：合并所有「派工中」计划的明细，跨计划负载均衡
void CutTaskPage::onAutoDispatch()
{
    if (!m_previewTasks.isEmpty()
        && !NdMessageBox::question(this, QStringLiteral("智能分配"),
               QStringLiteral("已有未确认的预览分配，重新生成会丢弃上次调整。继续吗？"))) {
        return;
    }
    // 先让用户勾选本次参与分配的机台和规则字段（筛选框只是查看条件，不参与分配）
    QList<int> allowed;
    QStringList enabledFields;
    if (!chooseDispatchMachines(this, &allowed, &enabledFields)) return;
    if (allowed.isEmpty()) {
        NdMessageBox::information(this, QStringLiteral("智能分配"),
            QStringLiteral("请至少勾选一台机台参与智能分配。"));
        return;
    }
    QList<CutTask> preview;
    int fixed = 0, balanced = 0;
    QString err;
    if (!DatabaseManager::instance().cutPlanDispatchPreview(&preview, &fixed, &balanced, &err,
                                                           allowed, enabledFields)) {
        NdMessageBox::information(this, QStringLiteral("智能分配失败"),
            err.isEmpty() ? QStringLiteral("智能分配失败。") : err);
        return;
    }
    if (preview.isEmpty()) {
        NdMessageBox::information(this, QStringLiteral("智能分配"),
            QStringLiteral("派工中的计划没有需要分配的明细（可能已全部派工）。"));
        return;
    }
    m_previewTasks = preview;
    m_previewBatchId = 0;   // 多计划模式不用单批次 ID
    m_btnCommit->setEnabled(true);
    refreshTasks();
    int unassigned = 0;
    for (const CutTask &t : preview) if (t.machineId <= 0) ++unassigned;
    QString msg = QStringLiteral("已生成 %1 条建议：防水栓/端子等规则锁定 %2 条，"
                                 "按线径能力+线色归组并均衡分配 %3 条。\n"
                                 "表格顶部「待确认」行的机台格双击可修改；核对后点「确认派工」"
                                 "才会正式写入任务。")
        .arg(preview.size()).arg(fixed).arg(balanced);
    if (unassigned > 0)
        msg += QStringLiteral("\n其中 %1 条没有匹配的线径规则，已分给「其他」（人工/手动下线）。")
            .arg(unassigned);
    int otherId = 0, otherCount = 0;
    for (const CutMachine &m : DatabaseManager::instance().cutMachines())
        if (m.code == QLatin1String("OTHER")) { otherId = m.id; break; }
    for (const CutTask &t : preview)
        if (otherId > 0 && t.machineId == otherId) ++otherCount;
    if (otherCount > 0)
        msg += QStringLiteral("\n共 %1 条归「其他」（人工/手动，含屏蔽件及无线径匹配的明细）。")
            .arg(otherCount);
    msg += QStringLiteral("\n每条任务数量取各生产计划中设置的「每条数量」，可在「下线表导入」页双击修改。");
    NdMessageBox::information(this, QStringLiteral("智能分配预览"), msg);
}

// 确认派工：把预览中（可能已调整机台）的建议一次性写成正式任务
void CutTaskPage::onCommitDispatch()
{
    if (m_previewTasks.isEmpty()) {
        NdMessageBox::information(this, QStringLiteral("确认派工"),
            QStringLiteral("请先点「智能分配」生成预览，再确认派工。"));
        return;
    }
    int unassigned = 0;
    for (const CutTask &t : m_previewTasks) if (t.machineId <= 0) ++unassigned;
    if (unassigned > 0) {
        NdMessageBox::information(this, QStringLiteral("确认派工"),
            QStringLiteral("还有 %1 条任务未指定机台（状态为「未分配」，通常是没有匹配的线径规则）。\n"
                           "请双击这些行的机台格指定机台后，再确认派工。").arg(unassigned));
        return;
    }
    if (!NdMessageBox::question(this, QStringLiteral("确认派工"),
            QStringLiteral("确定把 %1 条待确认任务正式派到各机台吗？\n派工后将出现在对应机台的任务列表中。")
            .arg(m_previewTasks.size()))) {
        return;
    }
    QList<CutAssign> assigns;
    for (const CutTask &t : m_previewTasks)
        assigns.append({t.itemId, t.machineId, t.planId, t.quantity});
    QString err;
    if (!DatabaseManager::instance().cutCommitPlanDispatch(assigns, &err)) {
        NdMessageBox::information(this, QStringLiteral("派工失败"),
            err.isEmpty() ? QStringLiteral("确认派工失败。") : err);
        return;
    }
    m_previewTasks.clear();
    m_previewBatchId = 0;
    m_btnCommit->setEnabled(false);
    refreshPlanTable();
    refreshTasks();
    NdMessageBox::information(this, QStringLiteral("派工完成"),
        QStringLiteral("已确认派工 %1 条任务。").arg(assigns.size()));
}

void CutTaskPage::refreshBatches()
{
    // 关键性能修复：重建下拉框会触发 currentIndexChanged → refreshTasks()，
    // 三个下拉框 clear/addItem/setCurrentIndex 累计触发十几次，每次都整表重查，
    // 客户端每次都要走 HTTP，导致进页面卡 4~5 秒。这里先屏蔽信号，最后手动刷一次。
    QSignalBlocker blockPlan(m_cmbPlan);
    QSignalBlocker blockBatch(m_cmbBatch);
    QSignalBlocker blockMachine(m_cmbMachine);

    // 计划下拉（只列派工中的计划，便于按计划查看已派工任务）
    if (m_cmbPlan) {
        const int prevPlan = m_cmbPlan->currentData().toInt();
        m_cmbPlan->clear();
        m_cmbPlan->addItem(QStringLiteral("全部派工中计划"), 0);
        const QList<CutPlan> plans = DatabaseManager::instance().cutPlans();
        for (const CutPlan &p : plans) {
            if (!p.dispatching) continue;
            m_cmbPlan->addItem(p.label(), p.id);
        }
        if (prevPlan > 0) {
            const int idx = m_cmbPlan->findData(prevPlan);
            if (idx >= 0) m_cmbPlan->setCurrentIndex(idx);
        }
    }
    const int prev = m_cmbBatch->currentData().toInt();
    m_cmbBatch->clear();
    m_cmbBatch->addItem(QStringLiteral("全部型号"), 0);
    // 型号筛选只显示派工中计划里已有任务的型号；历史/已完成计划不进入列表
    QSet<int> batchIdsWithTasks;
    const int planFilterId = m_cmbPlan ? m_cmbPlan->currentData().toInt() : 0;
    const QSet<int> dispatchingIds = dispatchingPlanIds();
    for (const CutTask &t : DatabaseManager::instance().cutTasks(
             0, 0, QString(), nullptr, planFilterId))
        if (dispatchingIds.contains(t.planId) && t.batchId > 0)
            batchIdsWithTasks.insert(t.batchId);
    for (const CutBatch &b : DatabaseManager::instance().cutBatches()) {
        if (!batchIdsWithTasks.contains(b.id)) continue;
        m_cmbBatch->addItem(b.name, b.id);
    }
    if (prev > 0) {
        const int idx = m_cmbBatch->findData(prev);
        if (idx >= 0) m_cmbBatch->setCurrentIndex(idx);
    }
    // 机台
    const int prevM = m_cmbMachine->currentData().toInt();
    m_cmbMachine->clear();
    m_cmbMachine->addItem(QStringLiteral("全部机台"), 0);
    for (const CutMachine &m : DatabaseManager::instance().cutMachines())
        m_cmbMachine->addItem(m.name, m.id);
    if (prevM > 0) {
        const int idx = m_cmbMachine->findData(prevM);
        if (idx >= 0) m_cmbMachine->setCurrentIndex(idx);
    }
}

void CutTaskPage::refreshTasks()
{
    const int batchId = m_cmbBatch->currentData().toInt();
    const int machineId = m_cmbMachine->currentData().toInt();
    const QString status = m_cmbStatus->currentData().toString();
    const int planId = m_cmbPlan ? m_cmbPlan->currentData().toInt() : 0;
    // 本页只统计/展示派工中计划的任务；历史计划的任务去「历史计划」页看。
    const QSet<int> dispatchingIds = dispatchingPlanIds();
    QList<CutTask> tasks;
    for (const CutTask &t : DatabaseManager::instance().cutTasks(
             batchId, machineId, status, nullptr, planId))
        if (dispatchingIds.contains(t.planId)) tasks.append(t);
    // 任务号由数据库层统一生成（计划用日期、旧任务用导入时间），此处不再重算

    const QStringList headers = { QStringLiteral("序号"), QStringLiteral("任务号"),
        QStringLiteral("型号"), QStringLiteral("批次号"), QStringLiteral("原表序号"),
        QStringLiteral("回路"), QStringLiteral("截面"), QStringLiteral("颜色"),
        QStringLiteral("长度"), QStringLiteral("左压前"), QStringLiteral("右压前"),
        QStringLiteral("机台"), QStringLiteral("数量"), QStringLiteral("完成"),
        QStringLiteral("状态"), QStringLiteral("操作员") };
    m_taskTable->clear();
    // QTableWidget::clear() 只清内容不重置行数：必须显式归零，
    // 否则反复刷新会在旧空行后面继续追加，表现为「表格空白且越刷越卡」
    m_taskTable->setRowCount(0);
    setCenteredHeaders(m_taskTable, headers);

    // 型号 / 批次号 / 机台名映射
    QHash<int, QString> batchNames;
    QHash<int, QString> batchNos;
    QList<CutMachine> machines = DatabaseManager::instance().cutMachines();
    // 悬停提示用到的派单规则只查一次（原来每行查一次，63 行 = 63 次 HTTP）
    const QList<CutRule> tipRules = DatabaseManager::instance().cutRules();
    for (const CutBatch &b : DatabaseManager::instance().cutBatches()) {
        batchNames[b.id] = b.name;
        batchNos[b.id] = b.batchNo;
    }
    QHash<int, QString> machineNames;
    for (const CutMachine &m : machines) machineNames[m.id] = m.name;

    // 任务号：正式任务用数据库生成的 t.taskNo（计划用日期、旧任务用导入时间）；
    // 预览行（t.id=0）用计划日期或批次导入时间 + 预览序号临时显示。
    auto taskNo = [](const CutTask &t, int index) {
        if (t.id > 0 && !t.taskNo.isEmpty()) return t.taskNo;
        const QDateTime dt = QDateTime::fromString(t.batchCreatedAt, Qt::ISODate);
        QString stamp = dt.isValid() ? dt.toString(QStringLiteral("yyyyMMddHHmm"))
                                     : QStringLiteral("000000000000");
        if (t.planId > 0 && !t.planDate.isEmpty())
            stamp = QString(t.planDate).remove(QLatin1Char('-'));
        return QStringLiteral("%1-%2").arg(stamp).arg(index);
    };
    // previewIndex=0 为正式任务，>0 为预览行在 m_previewTasks 中的序号（1 起）
    auto fillRow = [this](int row, const QStringList &rowData, int previewIndex) {
        for (int c = 0; c < rowData.size(); ++c) {
            QTableWidgetItem *cell = centeredItem(rowData.at(c));
            cell->setFlags(cell->flags() & ~Qt::ItemIsEditable);
            // 左压前 / 右压前：长文本手动折行（Qt 6 的 Alignment 已不支持 TextWordWrap）
            if (c == 9 || c == 10) {
                const QString txt = rowData.at(c);
                QString wrapped;
                for (int i = 0; i < txt.size(); i += 9) {
                    if (!wrapped.isEmpty()) wrapped += QLatin1Char('\n');
                    wrapped += txt.mid(i, 9);
                }
                cell->setText(wrapped);
                cell->setTextAlignment(Qt::AlignCenter);
            }
            if (previewIndex > 0) {
                if (c == 0) cell->setData(Qt::UserRole, previewIndex);
                if (c == 11) cell->setFlags(cell->flags() | Qt::ItemIsEditable);
            } else if (rowData.size() > 14) {
                const QString state = rowData.at(14);   // 状态列（15=操作员）
                if (c == 11 && state == QStringLiteral("待生产")) {
                    // 已派工但待生产的任务也允许改派机台
                    cell->setFlags(cell->flags() | Qt::ItemIsEditable);
                } else if (c == 14 && (state == QStringLiteral("待生产")
                                       || state == QStringLiteral("进行中"))) {
                    cell->setFlags(cell->flags() | Qt::ItemIsEditable);
                }
            }
            m_taskTable->setItem(row, c, cell);
        }
    };

    // 悬停任意单元格都显示整行的派工依据（为什么分到这台机台/为什么归「其他」）
    auto setRowTip = [this, &machines, &tipRules](int row, const CutTask &t) {
        const QString tip = explainMachineReason(t, machines, tipRules);
        for (int c = 0; c < m_taskTable->columnCount(); ++c) {
            if (QTableWidgetItem *cell = m_taskTable->item(row, c))
                cell->setToolTip(tip);
        }
    };

    // 待确认的预览行放在最前面；机台列双击可输入机台名/编号。
    // 注意：QTableWidget::clear() 不会删除 setCellWidget 的控件，
    // 244 条预览反复刷新会累积大量控件导致界面卡死，因此这里只用单元格文本。
    int previewCount = 0;
    QList<CutTask> visiblePreviews;   // 当前筛选下真正显示的预览行，统计栏只按它计算
    // 多计划模式下 m_previewBatchId 恒为 0，不能用它判断预览是否显示；
    // 预览任务与正式任务一样，按每条任务自身的型号/计划/机台筛选。
    const bool showPreview = !m_previewTasks.isEmpty()
        && (status == QLatin1String("all") || status == QLatin1String("confirming"));
    if (showPreview) {
        for (int i = 0; i < m_previewTasks.size(); ++i) {
            const CutTask &t = m_previewTasks.at(i);
            if (!dispatchingIds.contains(t.planId)) continue;   // 计划已退出派工中时旧预览不再显示
            if (batchId > 0 && t.batchId != batchId) continue;
            if (planId > 0 && t.planId != planId) continue;
            if (machineId > 0 && t.machineId != machineId) continue;
            visiblePreviews.append(t);
            const int r = m_taskTable->rowCount();
            m_taskTable->insertRow(r);
            QString stampNo = taskNo(t, i + 1);
            const bool unassigned = (t.machineId <= 0);
            fillRow(r, { QString::number(r + 1), QStringLiteral("待确认 %1").arg(stampNo),
                batchNames.value(t.batchId), batchNos.value(t.batchId),
                QString::number(t.seq), t.circuit,
                t.section, t.color, t.wireLength, t.workLeft, t.workRight,
                unassigned ? QString() : machineNames.value(t.machineId),
                QString::number(t.quantity), QStringLiteral("0"),
                unassigned ? QStringLiteral("未分配") : QStringLiteral("待确认"),
                QString() }, i + 1);
            setRowTip(r, t);
            ++previewCount;
        }
    }

    int done = 0;
    for (const CutTask &t : tasks) {
        if (t.status == 3) ++done;
        const int r = m_taskTable->rowCount();
        m_taskTable->insertRow(r);
        fillRow(r, { QString::number(r + 1), taskNo(t, 0),
            batchNames.value(t.batchId), batchNos.value(t.batchId),
            QString::number(t.seq), t.circuit,
            t.section, t.color, t.wireLength, t.workLeft, t.workRight,
            machineNames.value(t.machineId), QString::number(t.quantity),
            QString::number(t.doneQty), CutTask::statusText(t.status), t.operName }, 0);
        setRowTip(r, t);
        m_taskTable->item(r, 0)->setData(Qt::UserRole + 1, t.id);
    }
    // 列宽填满表格可视区：所有列一屏显示；文字过长自动换行；彻底禁止横向滚动
    QHeaderView *hh = m_taskTable->horizontalHeader();
    hh->setMinimumSectionSize(60);                     // 全局最小列宽，允许更窄
    // 先设固定宽度（缩小总和让小窗口也能容下）
    const int fixedWidths[] = { 48, 130, 100, 70, 60, 64, 56, 54, 64, 110, 110, 72, 54, 54, 72, 72 };
    for (int c = 0; c < headers.size(); ++c) {
        m_taskTable->setColumnWidth(c, fixedWidths[c]);
        // Stretch 列：型号(2)、左压前作业(9)、右压前作业(10) 吸收剩余空间
        // 固定列：序号(0)、任务号(1)、批次号(3)、原表序号(4)、回路(5)、截面(6)、颜色(7)、长度(8)、机台(11)、状态(14)、操作员(15)
        if (c == 2 || c == 9 || c == 10)
            hh->setSectionResizeMode(c, QHeaderView::Stretch);
        else
            hh->setSectionResizeMode(c, QHeaderView::Fixed);
    }
    hh->setStretchLastSection(true);  // 最后一列也自动拉伸填充
    // 行高统一加高，配合 setWordWrap 让长内容折行显示
    for (int r = 0; r < m_taskTable->rowCount(); ++r)
        m_taskTable->setRowHeight(r, 84);
    m_taskTable->horizontalScrollBar()->setValue(0);

    QString info;
    if (tasks.isEmpty()) {
        info = previewCount > 0
            ? QStringLiteral("当前筛选无派工中任务；预览 %1 条待确认分配").arg(previewCount)
            : QStringLiteral("当前筛选暂无派工中任务");
    } else {
        info = QStringLiteral("派工中任务共 %1 条，已完成 %2 条")
            .arg(tasks.size()).arg(done);
        if (previewCount > 0)
            info += QStringLiteral("；另有 %1 条待确认分配").arg(previewCount);
    }
    // 预览分布只统计当前筛选下真正显示的行，不能拿全局 m_previewTasks 冒充当前计划的任务数
    if (!visiblePreviews.isEmpty()) {
        QHash<int, int> load;
        for (const CutTask &t : visiblePreviews) ++load[t.machineId];
        int otherId = 0;
        for (const CutMachine &m : machines) {
            if (m.code == QLatin1String("OTHER") || m.name == QStringLiteral("其他")) {
                otherId = m.id;
                break;
            }
        }
        // 未分配(0)统一并入「其他」，并放到最后显示
        if (otherId > 0 && load.contains(0)) {
            load[otherId] += load.value(0);
            load.remove(0);
        }
        QList<int> order;
        for (const CutMachine &m : machines) {
            if (m.id != otherId) order << m.id;   // cutMachines() 已按 id 排序：一号机~五号机
        }
        if (otherId > 0) order << otherId;
        else if (load.contains(0)) order << 0;
        for (int id : load.keys()) if (!order.contains(id)) order << id;

        QStringList dist;
        for (int id : order) {
            if (!load.contains(id)) continue;
            const QString name = (id == 0 || id == otherId)
                ? QStringLiteral("其他")
                : machineNames.value(id, QStringLiteral("机台%1").arg(id));
            dist << QStringLiteral("%1 %2条").arg(name).arg(load.value(id));
        }
        info += QStringLiteral("；预览机台分布：%1").arg(dist.join(QStringLiteral("、")));
    }
    m_lblTaskInfo->setText(info);
    m_btnCommit->setEnabled(m_ruleEditable && !m_previewTasks.isEmpty());
}

// 预览行的机台格被用户修改：校验机台并写回 m_previewTasks
void CutTaskPage::onTaskCellChanged(int row, int column)
{
    if (column != 11 || row < 0 || row >= m_taskTable->rowCount()) return;
    QTableWidgetItem *idCell = m_taskTable->item(row, 0);
    QTableWidgetItem *machineCell = m_taskTable->item(row, column);
    if (!idCell || !machineCell) return;
    const int idx = idCell->data(Qt::UserRole).toInt();       // >0 = 预览行序号
    const int taskId = idCell->data(Qt::UserRole + 1).toInt(); // >0 = 已派工任务 id
    if (idx <= 0 && taskId <= 0) return;
    const QString oldMachineText = machineCell->text().trimmed();

    const QList<CutMachine> machines = DatabaseManager::instance().cutMachines();
    QHash<int, QString> names;
    const QString text = machineCell->text().trimmed();
    int mid = 0;
    for (const CutMachine &m : machines) {
        names[m.id] = m.name;
        if (m.name == text || m.code == text) mid = m.id;
    }
    if (mid <= 0) {
        bool ok = false;
        const int n = text.toInt(&ok);
        if (ok && n >= 1 && n <= machines.size()) mid = machines.at(n - 1).id;
    }
    auto restore = [this, machineCell, &oldMachineText]() {
        m_taskTable->blockSignals(true);
        machineCell->setText(oldMachineText);
        m_taskTable->blockSignals(false);
    };
    if (mid <= 0) {
        NdMessageBox::information(this, QStringLiteral("机台无效"),
            QStringLiteral("请选择有效机台（一号机～五号机）。"));
        restore();
        return;
    }
    if (idx > 0 && idx <= m_previewTasks.size()) {
        m_previewTasks[idx - 1].machineId = mid;
        restore();   // 用机台标准名覆盖显示
        m_taskTable->blockSignals(true);
        machineCell->setText(names.value(mid));
        if (QTableWidgetItem *stateCell = m_taskTable->item(row, 14)) {
            if (stateCell->text() == QStringLiteral("未分配"))
                stateCell->setText(QStringLiteral("待确认"));
        }
        m_taskTable->blockSignals(false);
        return;
    }

    // 已派工任务：确认后直接改派数据库
    if (!m_ruleEditable) {
        NdMessageBox::information(this, QStringLiteral("任务改派"),
            QStringLiteral("请先登录，再改派已派工的任务。"));
        restore();
        return;
    }
    if (!NdMessageBox::question(this, QStringLiteral("任务改派"),
            QStringLiteral("确定把该任务从「%1」改派到「%2」吗？\n任务数量与状态保持不变。")
            .arg(oldMachineText, names.value(mid)))) {
        restore();
        return;
    }
    QString err;
    if (!DatabaseManager::instance().cutRetask(taskId, mid, &err)) {
        NdMessageBox::information(this, QStringLiteral("改派失败"),
            err.isEmpty() ? QStringLiteral("任务改派失败。") : err);
        restore();
        return;
    }
    refreshTasks();
    NdMessageBox::information(this, QStringLiteral("任务改派"),
        QStringLiteral("任务已改派到「%1」。").arg(names.value(mid)));
    notifyDispatchChanged(this);
}

// 正式任务状态被手动改为「已完成」：走原有完成回传接口写库
void CutTaskPage::onTaskStatusChanged(int row, int column)
{
    if (column != 14 || row < 0 || row >= m_taskTable->rowCount()) return;
    QTableWidgetItem *idCell = m_taskTable->item(row, 0);
    QTableWidgetItem *stateCell = m_taskTable->item(row, column);
    if (!idCell || !stateCell) return;
    const int taskId = idCell->data(Qt::UserRole + 1).toInt();
    if (taskId <= 0) return;   // 预览行的状态不允许手动改

    const QString newState = stateCell->text().trimmed();
    if (newState == QStringLiteral("待生产")) {
        // 已完成 → 待生产：回退后机台端可重新开工
        if (!m_ruleEditable) {
            NdMessageBox::information(this, QStringLiteral("回退待生产"),
                QStringLiteral("请先登录，再把任务回退为待生产。"));
            refreshTasks();
            return;
        }
        if (!NdMessageBox::question(this, QStringLiteral("回退待生产"),
                QStringLiteral("确定把该任务从「已完成」回退为「待生产」吗？\n完成数量将清零，机台端可重新开工。"))) {
            refreshTasks();
            return;
        }
        QString err;
        if (!DatabaseManager::instance().cutReopenTask(taskId, &err)) {
            NdMessageBox::information(this, QStringLiteral("回退失败"),
                err.isEmpty() ? QStringLiteral("回退待生产失败，只有已完成任务可以回退。") : err);
            refreshTasks();
            return;
        }
        refreshTasks();
        notifyDispatchChanged(this);
        return;
    }
    if (newState != QStringLiteral("已完成")) {
        refreshTasks();   // 其它值按数据库原值恢复
        return;
    }
    if (!m_ruleEditable) {
        NdMessageBox::information(this, QStringLiteral("任务完成"),
            QStringLiteral("请先登录，再标记任务已完成。"));
        refreshTasks();
        return;
    }
    if (!NdMessageBox::question(this, QStringLiteral("任务完成"),
            QStringLiteral("确定把该任务标记为「已完成」吗？\n完成后该任务不能再改派机台。"))) {
        refreshTasks();
        return;
    }
    QTableWidgetItem *qtyCell = m_taskTable->item(row, 12);
    int qty = qtyCell ? qtyCell->text().toInt() : 1;
    if (qty <= 0) qty = 1;
    QString err;
    if (!DatabaseManager::instance().cutFinishTask(taskId, qty, m_currentUser, &err)) {
        NdMessageBox::information(this, QStringLiteral("操作失败"),
            err.isEmpty() ? QStringLiteral("标记任务完成失败。") : err);
        refreshTasks();
        return;
    }
    refreshTasks();
    NdMessageBox::information(this, QStringLiteral("任务完成"),
        QStringLiteral("任务已标记为已完成。"));
    notifyDispatchChanged(this);
}

// ==================== 线束管理 ====================
void CutTaskPage::refreshBatchTable()
{
    const QList<CutBatch> batches = DatabaseManager::instance().cutBatches();
    const QStringList headers = { QStringLiteral("线束ID"), QStringLiteral("型号"),
        QStringLiteral("批次号"), QStringLiteral("来源文件"), QStringLiteral("明细数"),
        QStringLiteral("导入人"), QStringLiteral("导入时间") };
    m_batchTable->clear();
    setCenteredHeaders(m_batchTable, headers);
    m_batchTable->setRowCount(batches.size());
    for (int r = 0; r < batches.size(); ++r) {
        const CutBatch &b = batches.at(r);
        QTableWidgetItem *idItem = centeredItem(QString::number(b.id));
        idItem->setData(Qt::UserRole, b.id);
        m_batchTable->setItem(r, 0, idItem);
        const QStringList row = { QString(), b.name, b.batchNo, b.fileName,
            QString::number(b.totalRows), b.creator, b.createdAt };
        for (int c = 1; c < row.size(); ++c)
            m_batchTable->setItem(r, c, centeredItem(row.at(c)));
    }
    // 列宽填满窗口：型号(1)、来源文件(3) 吸收剩余空间，其余按内容定宽
    QHeaderView *hh = m_batchTable->horizontalHeader();
    hh->setMinimumSectionSize(60);
    const int fixedWidths[] = { 76, 0, 100, 0, 80, 90, 170 };
    for (int c = 0; c < headers.size(); ++c) {
        if (fixedWidths[c] > 0) {
            m_batchTable->setColumnWidth(c, fixedWidths[c]);
            hh->setSectionResizeMode(c, QHeaderView::Fixed);
        } else {
            hh->setSectionResizeMode(c, QHeaderView::Stretch);
        }
    }
    // 按搜索词过滤：型号 / 批次号 / 来源文件
    const QString kw = m_edtBatchSearch ? m_edtBatchSearch->text().trimmed() : QString();
    for (int r = 0; r < m_batchTable->rowCount(); ++r) {
        bool show = kw.isEmpty();
        if (!show) {
            for (int c = 1; c <= 3; ++c) {
                QTableWidgetItem *it = m_batchTable->item(r, c);
                if (it && it->text().contains(kw, Qt::CaseInsensitive)) { show = true; break; }
            }
        }
        m_batchTable->setRowHidden(r, !show);
    }
    m_lblBatchInfo->setText(QStringLiteral("共 %1 套线束").arg(batches.size()));
}

void CutTaskPage::onBatchSearch()
{
    refreshBatchTable();
}

// ==================== 生产计划管理 ====================
void CutTaskPage::refreshPlanTable()
{
    m_plans = DatabaseManager::instance().cutPlans();
    const QStringList headers = { QStringLiteral("计划ID"), QStringLiteral("型号"),
        QStringLiteral("计划日期"), QStringLiteral("派工中"), QStringLiteral("明细数"),
        QStringLiteral("已派工数"), QStringLiteral("每条数量"), QStringLiteral("创建人"),
        QStringLiteral("创建时间") };
    const int qtyCol = 6;
    m_planTable->blockSignals(true);   // 填表不触发 cellChanged，避免反复写库
    m_planTable->clear();
    setCenteredHeaders(m_planTable, headers);
    m_planTable->setRowCount(m_plans.size());
    int dispatchingCount = 0;
    for (int r = 0; r < m_plans.size(); ++r) {
        const CutPlan &p = m_plans.at(r);
        // 计划ID 显示成连续序号（与「已导入线束」一致）：删除任一计划后刷新，
        // 序号自动重排为 1..N，不再出现 21/20/19 这类删除后的空档。
        // 真实数据库 id 存 UserRole 供选择/删除/派工使用，避免改动主键破坏外键关联；
        // tooltip 里保留真实 ID 便于核对。
        const int displayId = m_plans.size() - r;   // m_plans 按 id 倒序，最新的序号最大
        QTableWidgetItem *idItem = centeredItem(QString::number(displayId));
        idItem->setData(Qt::UserRole, p.id);
        idItem->setFlags(idItem->flags() & ~Qt::ItemIsEditable);
        idItem->setToolTip(QStringLiteral("数据库计划ID：%1（显示序号随删除自动重排）").arg(p.id));
        m_planTable->setItem(r, 0, idItem);
        const QStringList row = { QString(), p.name, p.planDate,
            p.dispatching ? QStringLiteral("是") : QStringLiteral("否"),
            QString::number(p.totalRows), QString::number(p.taskCount),
            QString::number(p.quantity), p.creator, p.createdAt };
        for (int c = 1; c < row.size(); ++c) {
            QTableWidgetItem *it = centeredItem(row.at(c));
            if (c == 3 && p.dispatching) it->setForeground(QColor(QStringLiteral("#5FD08A")));
            if (c == qtyCol) {
                it->setFlags(it->flags() | Qt::ItemIsEditable);
                it->setForeground(QColor(QStringLiteral("#FFD479")));
                it->setToolTip(QStringLiteral("双击修改：该计划每条任务的生产数量（根）"));
            } else {
                it->setFlags(it->flags() & ~Qt::ItemIsEditable);
            }
            m_planTable->setItem(r, c, it);
        }
        if (p.dispatching) ++dispatchingCount;
    }
    m_planTable->blockSignals(false);
    // 列宽填满窗口：型号(1)、创建时间(8) 吸收剩余空间，其余按内容定宽
    QHeaderView *hh = m_planTable->horizontalHeader();
    hh->setMinimumSectionSize(60);
    const int fixedWidths[] = { 80, 0, 110, 80, 80, 90, 90, 90, 0 };
    for (int c = 0; c < headers.size(); ++c) {
        if (fixedWidths[c] > 0) {
            m_planTable->setColumnWidth(c, fixedWidths[c]);
            hh->setSectionResizeMode(c, QHeaderView::Fixed);
        } else {
            hh->setSectionResizeMode(c, QHeaderView::Stretch);
        }
    }
    // 按搜索词过滤：型号 / 计划日期
    const QString kw = m_edtPlanSearch ? m_edtPlanSearch->text().trimmed() : QString();
    for (int r = 0; r < m_planTable->rowCount(); ++r) {
        bool show = kw.isEmpty();
        if (!show) {
            for (int c : {1, 2}) {
                QTableWidgetItem *it = m_planTable->item(r, c);
                if (it && it->text().contains(kw, Qt::CaseInsensitive)) { show = true; break; }
            }
        }
        m_planTable->setRowHidden(r, !show);
    }
    m_lblPlanInfo->setText(QStringLiteral("共 %1 个计划，%2 个派工中（双击「每条数量」可修改）")
                           .arg(m_plans.size()).arg(dispatchingCount));
}

void CutTaskPage::onPlanSearch()
{
    refreshPlanTable();
}

void CutTaskPage::onPlanCellChanged(int row, int column)
{
    const int qtyCol = 6;
    if (row < 0 || column != qtyCol) return;
    QTableWidgetItem *idItem = m_planTable->item(row, 0);
    QTableWidgetItem *qtyItem = m_planTable->item(row, qtyCol);
    if (!idItem || !qtyItem) return;
    const int planId = idItem->data(Qt::UserRole).toInt();
    if (planId <= 0) return;
    bool ok = false;
    const int qty = qtyItem->text().trimmed().toInt(&ok);
    if (!ok || qty <= 0) {
        NdMessageBox::information(this, QStringLiteral("计划数量"),
            QStringLiteral("每条数量必须是大于 0 的整数。"));
        refreshPlanTable();
        return;
    }
    for (const CutPlan &p : m_plans)
        if (p.id == planId && p.quantity == qty) return;   // 值没变
    QString err;
    if (!DatabaseManager::instance().cutSetPlanQuantity(planId, qty, &err)) {
        NdMessageBox::information(this, QStringLiteral("修改失败"),
            err.isEmpty() ? QStringLiteral("修改计划数量失败。") : err);
        refreshPlanTable();
        return;
    }
    refreshPlanTable();
    refreshTasks();   // 已有的预览行数量随之更新
}

void CutTaskPage::onPlanTableClicked(int row, int column)
{
    Q_UNUSED(column);
    m_selectedPlanId = 0;
    if (row >= 0 && m_planTable->item(row, 0))
        m_selectedPlanId = m_planTable->item(row, 0)->data(Qt::UserRole).toInt();
}

void CutTaskPage::onPlanToggleDispatching()
{
    if (m_selectedPlanId <= 0) {
        NdMessageBox::information(this, QStringLiteral("设置派工状态"),
            QStringLiteral("请先选中一个计划。"));
        return;
    }
    CutPlan cur;
    for (const CutPlan &p : m_plans) if (p.id == m_selectedPlanId) { cur = p; break; }
    QString err;
    if (!DatabaseManager::instance().cutSetPlanDispatching(m_selectedPlanId, cur.dispatching ? 0 : 1, &err)) {
        NdMessageBox::information(this, QStringLiteral("操作失败"),
            err.isEmpty() ? QStringLiteral("设置派工状态失败。") : err);
        return;
    }
    refreshPlanTable();
    refreshBatches();
    refreshTasks();   // 设为/取消派工中会生成或清除「待分配」任务，任务列表同步刷新
}

void CutTaskPage::onPlanDelete()
{
    if (m_selectedPlanId <= 0) {
        NdMessageBox::information(this, QStringLiteral("删除计划"),
            QStringLiteral("请先选中一个计划。"));
        return;
    }
    CutPlan cur;
    for (const CutPlan &p : m_plans) if (p.id == m_selectedPlanId) { cur = p; break; }
    if (!NdMessageBox::question(this, QStringLiteral("删除计划"),
            QStringLiteral("确定删除计划「%1」吗？\n该计划派出的任务会被删除，但已导入线束（母版明细）和其它计划不受影响。")
            .arg(cur.label()))) {
        return;
    }
    QString err;
    if (!DatabaseManager::instance().cutDeletePlan(m_selectedPlanId, &err)) {
        NdMessageBox::information(this, QStringLiteral("删除失败"),
            err.isEmpty() ? QStringLiteral("删除计划失败。") : err);
        return;
    }
    m_selectedPlanId = 0;
    refreshPlanTable();
    refreshBatches();
    refreshTasks();
    notifyDispatchChanged(this);
}

void CutTaskPage::onCreatePlan()
{
    const int row = m_batchTable->currentRow();
    if (row < 0 || !m_batchTable->item(row, 0)) {
        NdMessageBox::information(this, QStringLiteral("创建计划"),
            QStringLiteral("请先在上方「已导入线束」中选中一个线束（母版）。"));
        return;
    }
    const int harnessId = m_batchTable->item(row, 0)->data(Qt::UserRole).toInt();
    const QString model = row >= 0 && m_batchTable->item(row, 1)
        ? m_batchTable->item(row, 1)->text() : QString();
    // 计划日期 + 每条数量：创建时一次填好，智能分配/确认派工直接沿用
    NdFormCard card(this, QStringLiteral("创建计划"), 400);
    QFormLayout *form = card.form();
    form->addRow(QStringLiteral("型号："), new QLabel(model));
    QDateEdit *dateEdit = new QDateEdit(QDate::currentDate());
    dateEdit->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
    dateEdit->setCalendarPopup(true);
    form->addRow(QStringLiteral("计划日期："), dateEdit);
    QSpinBox *qtyEdit = new QSpinBox();
    qtyEdit->setRange(1, 999999);
    qtyEdit->setValue(1);
    qtyEdit->setToolTip(QStringLiteral("该计划每条任务的生产数量，派工后可在计划表双击修改"));
    form->addRow(QStringLiteral("每条数量："), qtyEdit);
    card.setFocusWidget(qtyEdit);
    if (!card.run()) return;

    const QString dateStr = dateEdit->date().toString(QStringLiteral("yyyy-MM-dd"));
    const int qty = qtyEdit->value();
    QString err;
    const int id = DatabaseManager::instance().cutCreatePlan(harnessId, dateStr, m_currentUser, &err, qty);
    if (id <= 0) {
        NdMessageBox::information(this, QStringLiteral("创建失败"),
            err.isEmpty() ? QStringLiteral("创建计划失败。") : err);
        return;
    }
    refreshPlanTable();
    refreshBatches();
    refreshTasks();
    NdMessageBox::information(this, QStringLiteral("创建完成"),
        QStringLiteral("计划「%1 / %2」已创建，每条任务 %3 根。\n在计划列表中选中它并点「设为派工中」，即可参与智能分配。")
        .arg(model, dateStr, QString::number(qty)));
}

void CutTaskPage::onDeleteBatch()
{
    const int row = m_batchTable->currentRow();
    if (row < 0 || !m_batchTable->item(row, 0)) {
        NdMessageBox::information(this, QStringLiteral("线束管理"),
            QStringLiteral("请先在下方列表中选中要删除的线束。"));
        return;
    }
    // UserRole 是首选；旧列表/异常刷新丢失 UserRole 时退回第 0 列文本，避免把 0 当 ID 传下去
    int batchId = m_batchTable->item(row, 0)->data(Qt::UserRole).toInt();
    if (batchId <= 0) batchId = m_batchTable->item(row, 0)->text().trimmed().toInt();
    const QString name = m_batchTable->item(row, 1) ? m_batchTable->item(row, 1)->text() : QString();
    if (batchId <= 0) {
        refreshBatchTable();
        NdMessageBox::information(this, QStringLiteral("删除线束"),
            QStringLiteral("没有读到有效的线束 ID，列表已刷新，请重新选中后再删除。"));
        return;
    }
    if (!NdMessageBox::question(this, QStringLiteral("删除线束"),
            QStringLiteral("确定删除线束「%1」吗？\n该线束的全部明细和已生成的派工任务都会被删除，且不可恢复。")
            .arg(name))) {
        return;
    }
    QString err;
    if (!DatabaseManager::instance().cutDeleteBatch(batchId, &err)) {
        NdMessageBox::information(this, QStringLiteral("删除失败"),
            err.isEmpty() ? QStringLiteral("删除线束失败。") : err);
        return;
    }
    // 删除后回查确认：数据库里确实没有这个 ID 才算成功，否则提示而不是假装删掉了
    for (const CutBatch &b : DatabaseManager::instance().cutBatches()) {
        if (b.id == batchId) {
            refreshBatches();
            refreshBatchTable();
            refreshTasks();
            NdMessageBox::information(this, QStringLiteral("删除未生效"),
                QStringLiteral("线束「%1」仍在数据库中，可能是旧数据被自动回填，请重启软件后再删除一次。")
                .arg(name));
            return;
        }
    }
    if (m_previewBatchId == batchId) {
        m_previewTasks.clear();
        m_previewBatchId = 0;
    }
    refreshBatches();
    refreshBatchTable();
    refreshTasks();
    NdMessageBox::information(this, QStringLiteral("删除完成"),
        QStringLiteral("线束「%1」已删除。").arg(name));
    notifyDispatchChanged(this);
}

// ==================== 派单规则 ====================
void CutTaskPage::refreshRules()
{
    // 机台下拉（保留当前选择）
    const int prevM = m_cmbRuleMachine->currentData().toInt();
    m_cmbRuleMachine->clear();
    // 「其他」=人工/手动下线，也允许作为规则目标；它按 id 排在五台机之后
    for (const CutMachine &m : DatabaseManager::instance().cutMachines())
        m_cmbRuleMachine->addItem(m.name, m.id);
    if (prevM > 0) {
        const int idx = m_cmbRuleMachine->findData(prevM);
        if (idx >= 0) m_cmbRuleMachine->setCurrentIndex(idx);
    }

    QHash<int, QString> machineNames;
    for (const CutMachine &m : DatabaseManager::instance().cutMachines())
        machineNames[m.id] = m.name;

    const QList<CutRule> rules = DatabaseManager::instance().cutRules();
    const QStringList headers = { QStringLiteral("状态"), QStringLiteral("匹配字段"),
        QStringLiteral("匹配方式"), QStringLiteral("匹配值"), QStringLiteral("目标机台") };
    m_ruleTable->clear();
    setCenteredHeaders(m_ruleTable, headers);
    m_ruleTable->setRowCount(rules.size());
    int enabledCount = 0;
    for (int r = 0; r < rules.size(); ++r) {
        const CutRule &rule = rules.at(r);
        if (rule.enabled) ++enabledCount;
        QTableWidgetItem *stateItem = centeredItem(rule.enabled ? QStringLiteral("启用")
                                                               : QStringLiteral("停用"));
        stateItem->setData(Qt::UserRole, rule.id);
        m_ruleTable->setItem(r, 0, stateItem);
        const QString mName = machineNames.value(rule.machineId,
            QStringLiteral("机台%1").arg(rule.machineId));
        const QStringList row = { CutRule::fieldText(rule.field),
            CutRule::matchText(rule.isRange() ? QStringLiteral("range") : rule.matchType),
            rule.valueText(), mName };
        for (int c = 0; c < row.size(); ++c)
            m_ruleTable->setItem(r, c + 1, centeredItem(row.at(c)));
    }
    m_ruleTable->resizeColumnsToContents();
    // 匹配值与目标机台两列吸收剩余宽度，让右侧表格列占满可视区
    QHeaderView *ruleHeader = m_ruleTable->horizontalHeader();
    ruleHeader->setSectionResizeMode(3, QHeaderView::Stretch);
    ruleHeader->setSectionResizeMode(4, QHeaderView::Stretch);
    m_lblRuleInfo->setText(QStringLiteral("共 %1 条规则（启用 %2 条），点击表格行可载入编辑")
                           .arg(rules.size()).arg(enabledCount));
}

void CutTaskPage::onRuleRowClicked(int row, int column)
{
    Q_UNUSED(column)
    if (row < 0 || !m_ruleTable->item(row, 0)) return;
    m_editingRuleId = m_ruleTable->item(row, 0)->data(Qt::UserRole).toInt();
    // 按显示文本反查字段/匹配方式 key
    const QString fieldText = m_ruleTable->item(row, 1) ? m_ruleTable->item(row, 1)->text() : QString();
    const QString matchText = m_ruleTable->item(row, 2) ? m_ruleTable->item(row, 2)->text() : QString();
    const QString valueText = m_ruleTable->item(row, 3) ? m_ruleTable->item(row, 3)->text() : QString();
    const QString mName = m_ruleTable->item(row, 4) ? m_ruleTable->item(row, 4)->text() : QString();
    for (int i = 0; i < m_cmbRuleField->count(); ++i)
        if (CutRule::fieldText(m_cmbRuleField->itemData(i).toString()) == fieldText)
            m_cmbRuleField->setCurrentIndex(i);
    updateRuleInputs();   // 索引没变化时信号不会触发，这里显式同步一次
    if (m_cmbRuleField->currentData().toString() == QLatin1String("section")) {
        double lo = 0.0, hi = 0.0;
        if (cutRuleParseRange(valueText, &lo, &hi)) {
            m_spinRuleMin->setValue(lo);
            m_spinRuleMax->setValue(hi);
        }
    } else {
        for (int i = 0; i < m_cmbRuleMatch->count(); ++i)
            if (CutRule::matchText(m_cmbRuleMatch->itemData(i).toString()) == matchText)
                m_cmbRuleMatch->setCurrentIndex(i);
        m_edtRuleValue->setText(valueText);
    }
    const int mi = m_cmbRuleMachine->findText(mName);
    if (mi >= 0) m_cmbRuleMachine->setCurrentIndex(mi);
    m_editingRuleEnabled = (m_ruleTable->item(row, 0)->text() == QStringLiteral("启用")) ? 1 : 0;
    updateRuleButtons();
}

void CutTaskPage::onRuleReset()
{
    m_editingRuleId = 0;
    m_editingRuleEnabled = 1;
    m_edtRuleValue->clear();
    m_spinRuleMin->setValue(0.50);
    m_spinRuleMax->setValue(1.50);
    m_ruleTable->clearSelection();
    updateRuleButtons();
}

// 新增：把表单内容作为一条新规则插入
void CutTaskPage::onRuleAdd()
{
    CutRule rule;            // id = 0 → 新增
    rule.enabled = 1;
    if (!collectRuleForm(&rule)) return;
    QString err;
    if (!DatabaseManager::instance().cutSaveRule(&rule, &err)) {
        NdMessageBox::information(this, QStringLiteral("保存失败"),
            err.isEmpty() ? QStringLiteral("新增派单规则失败。") : err);
        return;
    }
    const QString machineName = m_cmbRuleMachine->currentText();
    onRuleReset();
    refreshRules();
    NdMessageBox::information(this, QStringLiteral("派单规则"),
        QStringLiteral("规则已新增：%1 %2 → %3")
        .arg(CutRule::fieldText(rule.field), rule.valueText(), machineName));
}

// 保存修改：把表单内容写回表格中选中的那条规则
void CutTaskPage::onRuleSave()
{
    if (m_editingRuleId <= 0) {
        NdMessageBox::information(this, QStringLiteral("派单规则"),
            QStringLiteral("「保存修改」用于修改已有规则。\n"
                           "请先在下方表格中点击要修改的规则；新增规则请点「新增规则」。"));
        return;
    }
    CutRule rule;
    rule.id = m_editingRuleId;
    rule.enabled = m_editingRuleEnabled;   // 保持原有启用状态
    if (!collectRuleForm(&rule)) return;
    QString err;
    if (!DatabaseManager::instance().cutSaveRule(&rule, &err)) {
        NdMessageBox::information(this, QStringLiteral("保存失败"),
            err.isEmpty() ? QStringLiteral("保存派单规则失败。") : err);
        return;
    }
    const QString machineName = m_cmbRuleMachine->currentText();
    onRuleReset();
    refreshRules();
    NdMessageBox::information(this, QStringLiteral("派单规则"),
        QStringLiteral("规则已修改：%1 %2 → %3")
        .arg(CutRule::fieldText(rule.field), rule.valueText(), machineName));
}

// 启用 / 禁用选中的规则
void CutTaskPage::onRuleToggle()
{
    if (m_editingRuleId <= 0) {
        NdMessageBox::information(this, QStringLiteral("派单规则"),
            QStringLiteral("请先在表格中选中要启用或禁用的规则。"));
        return;
    }
    CutRule target;
    bool found = false;
    for (const CutRule &r : DatabaseManager::instance().cutRules()) {
        if (r.id == m_editingRuleId) { target = r; found = true; break; }
    }
    if (!found) {
        onRuleReset();
        refreshRules();
        NdMessageBox::information(this, QStringLiteral("派单规则"),
            QStringLiteral("这条规则已不存在，列表已刷新。"));
        return;
    }
    target.enabled = target.enabled ? 0 : 1;
    QString err;
    if (!DatabaseManager::instance().cutSaveRule(&target, &err)) {
        NdMessageBox::information(this, QStringLiteral("操作失败"),
            err.isEmpty() ? QStringLiteral("修改规则状态失败。") : err);
        return;
    }
    m_editingRuleEnabled = target.enabled;
    refreshRules();
    updateRuleButtons();
    const int mi = m_cmbRuleMachine->findData(target.machineId);
    const QString machineName = (mi >= 0) ? m_cmbRuleMachine->itemText(mi)
                                          : QStringLiteral("机台%1").arg(target.machineId);
    NdMessageBox::information(this, QStringLiteral("派单规则"),
        QStringLiteral("规则已%1：%2 %3 → %4")
        .arg(target.enabled ? QStringLiteral("启用") : QStringLiteral("禁用"),
             CutRule::fieldText(target.field), target.valueText(), machineName));
}

void CutTaskPage::onRuleDelete()
{
    if (m_editingRuleId <= 0) {
        NdMessageBox::information(this, QStringLiteral("派单规则"),
            QStringLiteral("请先在表格中选中要删除的规则。"));
        return;
    }
    if (!NdMessageBox::question(this, QStringLiteral("删除规则"),
            QStringLiteral("确定删除这条派单规则吗？"))) {
        return;
    }
    QString err;
    if (!DatabaseManager::instance().cutDeleteRule(m_editingRuleId, &err)) {
        NdMessageBox::information(this, QStringLiteral("删除失败"),
            err.isEmpty() ? QStringLiteral("删除规则失败。") : err);
        return;
    }
    onRuleReset();
    refreshRules();
}

// ==================== 已导入线束 / 历史计划 ====================
void CutTaskPage::onTabChanged(int index)
{
    // Tab 顺序：0 下线表导入 / 1 任务与派工 / 2 派单规则 / 3 已导入线束 / 4 历史计划
    // 只有切到新页才查数据，避免进下线任务页时多发 HTTP 拖慢界面
    if (index == 3) {
        refreshHarnessList();
        refreshHarnessDetail();
    } else if (index == 4) {
        refreshHistoryPlanList();
        refreshHistoryDetail();
    }
}

void CutTaskPage::refreshHarnessList()
{
    if (!m_harnessListTable) return;
    const QList<CutBatch> batches = DatabaseManager::instance().cutBatches();
    const QStringList headers = { QStringLiteral("型号"), QStringLiteral("明细数"),
                                  QStringLiteral("导入时间") };
    m_harnessListTable->clear();
    m_harnessListTable->setRowCount(0);
    setCenteredHeaders(m_harnessListTable, headers);
    m_harnessListTable->setRowCount(batches.size());
    for (int r = 0; r < batches.size(); ++r) {
        const CutBatch &b = batches.at(r);
        QTableWidgetItem *name = centeredItem(b.name);
        name->setData(Qt::UserRole, b.id);
        name->setToolTip(QStringLiteral("批次号：%1\n来源文件：%2")
                         .arg(b.batchNo, b.fileName));
        m_harnessListTable->setItem(r, 0, name);
        m_harnessListTable->setItem(r, 1, centeredItem(QString::number(b.totalRows)));
        m_harnessListTable->setItem(r, 2, centeredItem(b.createdAt));
    }
    QHeaderView *hh = m_harnessListTable->horizontalHeader();
    hh->setMinimumSectionSize(60);
    m_harnessListTable->setColumnWidth(1, 70);
    m_harnessListTable->setColumnWidth(2, 150);
    for (int c = 0; c < headers.size(); ++c)
        hh->setSectionResizeMode(c, c == 0 ? QHeaderView::Stretch : QHeaderView::Fixed);

    // 搜索：型号 / 批次号 / 来源文件（与「图纸查询」一致：回车或点搜索才过滤）
    const QString kw = m_edtHarnessViewSearch ? m_edtHarnessViewSearch->text().trimmed() : QString();
    int shown = 0;
    for (int r = 0; r < batches.size(); ++r) {
        const CutBatch &b = batches.at(r);
        const bool visible = kw.isEmpty()
            || b.name.contains(kw, Qt::CaseInsensitive)
            || b.batchNo.contains(kw, Qt::CaseInsensitive)
            || b.fileName.contains(kw, Qt::CaseInsensitive);
        m_harnessListTable->setRowHidden(r, !visible);
        if (visible) ++shown;
    }
    m_lblHarnessViewInfo->setText(QStringLiteral("共 %1 套线束，当前显示 %2 套")
                                  .arg(batches.size()).arg(shown));

    // 保持之前选中的型号；没有则自动选第一个可见行
    int selectRow = -1;
    for (int r = 0; r < batches.size(); ++r) {
        QTableWidgetItem *it = m_harnessListTable->item(r, 0);
        if (it && it->data(Qt::UserRole).toInt() == m_selectedHarnessId
            && !m_harnessListTable->isRowHidden(r)) { selectRow = r; break; }
    }
    if (selectRow < 0) {
        for (int r = 0; r < batches.size(); ++r) {
            if (!m_harnessListTable->isRowHidden(r)) { selectRow = r; break; }
        }
    }
    if (selectRow >= 0) {
        m_harnessListTable->selectRow(selectRow);
        m_selectedHarnessId = m_harnessListTable->item(selectRow, 0)->data(Qt::UserRole).toInt();
    } else {
        m_selectedHarnessId = 0;
    }
}

void CutTaskPage::refreshHarnessDetail()
{
    if (!m_harnessDetailTable) return;
    const QStringList headers = { QStringLiteral("序号"), QStringLiteral("回路"),
        QStringLiteral("导线材质"), QStringLiteral("横截面积"), QStringLiteral("颜色"),
        QStringLiteral("长度"), QStringLiteral("左剥皮"), QStringLiteral("右剥皮"),
        QStringLiteral("左端子"), QStringLiteral("右端子"),
        QStringLiteral("左压前作业"), QStringLiteral("右压前作业") };
    m_harnessDetailTable->clear();
    m_harnessDetailTable->setRowCount(0);
    setCenteredHeaders(m_harnessDetailTable, headers);
    if (m_selectedHarnessId <= 0) return;

    QString err;
    const QList<CutItem> items = DatabaseManager::instance().cutItems(m_selectedHarnessId, &err);
    if (!err.isEmpty())
        m_lblHarnessViewInfo->setText(m_lblHarnessViewInfo->text()
                                      + QStringLiteral("（明细读取失败：%1）").arg(err));
    m_harnessDetailTable->setRowCount(items.size());
    for (int r = 0; r < items.size(); ++r) {
        const CutItem &it = items.at(r);
        const QStringList row = { QString::number(it.seq), it.circuit, it.material,
            it.section, it.color, it.wireLength, it.stripLeft, it.stripRight,
            it.terminalLeft, it.terminalRight, it.workLeft, it.workRight };
        for (int c = 0; c < row.size(); ++c)
            m_harnessDetailTable->setItem(r, c, centeredItem(row.at(c)));
        m_harnessDetailTable->setRowHeight(r, 40);
    }
    QHeaderView *hh = m_harnessDetailTable->horizontalHeader();
    hh->setMinimumSectionSize(50);
    const int fixedWidths[] = { 56, 70, 0, 84, 64, 72, 72, 72, 0, 0, 0, 0 };
    for (int c = 0; c < headers.size(); ++c) {
        if (fixedWidths[c] > 0) {
            m_harnessDetailTable->setColumnWidth(c, fixedWidths[c]);
            hh->setSectionResizeMode(c, QHeaderView::Fixed);
        } else {
            hh->setSectionResizeMode(c, QHeaderView::Stretch);
        }
    }
}

void CutTaskPage::onHarnessViewSearch()
{
    refreshHarnessList();
    refreshHarnessDetail();
}

void CutTaskPage::onHarnessListClicked(int row, int column)
{
    Q_UNUSED(column);
    if (row < 0 || !m_harnessListTable->item(row, 0)) return;
    const int id = m_harnessListTable->item(row, 0)->data(Qt::UserRole).toInt();
    if (id <= 0 || id == m_selectedHarnessId) return;
    m_selectedHarnessId = id;
    refreshHarnessDetail();
}

void CutTaskPage::refreshHistoryPlanList()
{
    if (!m_historyPlanTable) return;
    const QList<CutPlan> plans = DatabaseManager::instance().cutPlans();
    // 一次性取全部任务统计完成情况，避免逐计划查询（客户端每次都是一次 HTTP）
    const QList<CutTask> allTasks = DatabaseManager::instance().cutTasks(0, 0, QStringLiteral("all"));
    QHash<int, int> totalByPlan;
    QHash<int, int> doneByPlan;
    for (const CutTask &t : allTasks) {
        if (t.planId <= 0) continue;
        ++totalByPlan[t.planId];
        if (t.status == 3) ++doneByPlan[t.planId];
    }
    m_historyPlans.clear();
    for (const CutPlan &p : plans) {
        const int total = totalByPlan.value(p.id, 0);
        const int done = doneByPlan.value(p.id, 0);
        const bool finished = (total > 0 && done == total);
        // 派工中且未全部完成 → 属于「任务与派工」页；其余进历史计划
        if (p.dispatching && !finished) continue;
        m_historyPlans.append(p);
    }

    const QStringList headers = { QStringLiteral("型号"), QStringLiteral("计划日期"),
        QStringLiteral("每条数量"), QStringLiteral("明细数"), QStringLiteral("已派工"),
        QStringLiteral("完成情况"), QStringLiteral("创建人"), QStringLiteral("创建时间") };
    m_historyPlanTable->clear();
    m_historyPlanTable->setRowCount(0);
    setCenteredHeaders(m_historyPlanTable, headers);
    m_historyPlanTable->setRowCount(m_historyPlans.size());
    for (int r = 0; r < m_historyPlans.size(); ++r) {
        const CutPlan &p = m_historyPlans.at(r);
        QTableWidgetItem *name = centeredItem(p.name);
        name->setData(Qt::UserRole, p.id);
        name->setToolTip(QStringLiteral("计划ID：%1\n来源线束ID：%2").arg(p.id).arg(p.harnessId));
        const int total = totalByPlan.value(p.id, 0);
        const int done = doneByPlan.value(p.id, 0);
        QString state;
        if (total <= 0) state = QStringLiteral("未派工");
        else if (done == total) state = QStringLiteral("已完成 %1/%2").arg(done).arg(total);
        else state = QStringLiteral("未完成 %1/%2").arg(done).arg(total);
        const QStringList row = { p.name, p.planDate, QString::number(p.quantity),
            QString::number(p.totalRows), QString::number(p.taskCount), state,
            p.creator, p.createdAt };
        m_historyPlanTable->setItem(r, 0, name);
        for (int c = 1; c < row.size(); ++c)
            m_historyPlanTable->setItem(r, c, centeredItem(row.at(c)));
    }
    QHeaderView *hh = m_historyPlanTable->horizontalHeader();
    hh->setMinimumSectionSize(50);
    const int fixedWidths[] = { 0, 100, 80, 64, 70, 96, 80, 150 };
    for (int c = 0; c < headers.size(); ++c) {
        if (fixedWidths[c] > 0) {
            m_historyPlanTable->setColumnWidth(c, fixedWidths[c]);
            hh->setSectionResizeMode(c, QHeaderView::Fixed);
        } else {
            hh->setSectionResizeMode(c, QHeaderView::Stretch);
        }
    }

    const QString kw = m_edtHistorySearch ? m_edtHistorySearch->text().trimmed() : QString();
    int shown = 0;
    for (int r = 0; r < m_historyPlans.size(); ++r) {
        const CutPlan &p = m_historyPlans.at(r);
        const bool visible = kw.isEmpty()
            || p.name.contains(kw, Qt::CaseInsensitive)
            || p.planDate.contains(kw, Qt::CaseInsensitive);
        m_historyPlanTable->setRowHidden(r, !visible);
        if (visible) ++shown;
    }
    m_lblHistoryInfo->setText(QStringLiteral("共 %1 个历史计划，当前显示 %2 个")
                              .arg(m_historyPlans.size()).arg(shown));

    int selectRow = -1;
    for (int r = 0; r < m_historyPlans.size(); ++r) {
        QTableWidgetItem *it = m_historyPlanTable->item(r, 0);
        if (it && it->data(Qt::UserRole).toInt() == m_selectedHistoryPlanId
            && !m_historyPlanTable->isRowHidden(r)) { selectRow = r; break; }
    }
    if (selectRow < 0) {
        for (int r = 0; r < m_historyPlans.size(); ++r) {
            if (!m_historyPlanTable->isRowHidden(r)) { selectRow = r; break; }
        }
    }
    if (selectRow >= 0) {
        m_historyPlanTable->selectRow(selectRow);
        m_selectedHistoryPlanId =
            m_historyPlanTable->item(selectRow, 0)->data(Qt::UserRole).toInt();
    } else {
        m_selectedHistoryPlanId = 0;
    }
}

void CutTaskPage::refreshHistoryDetail()
{
    if (!m_historyDetailTable) return;
    m_historyDetailTable->clear();
    m_historyDetailTable->setRowCount(0);
    const CutPlan *plan = nullptr;
    for (const CutPlan &p : m_historyPlans) {
        if (p.id == m_selectedHistoryPlanId) { plan = &p; break; }
    }
    if (!plan) {
        setCenteredHeaders(m_historyDetailTable, { QStringLiteral("提示") });
        m_historyDetailTable->setRowCount(1);
        m_historyDetailTable->setItem(0, 0,
            centeredItem(QStringLiteral("请先在左侧选中一个历史计划")));
        return;
    }

    QString err;
    const QList<CutTask> tasks = DatabaseManager::instance()
        .cutTasks(0, 0, QStringLiteral("all"), &err, plan->id);
    QStringList headers;
    QList<QStringList> rows;
    if (!tasks.isEmpty()) {
        // 有派工任务：显示任务明细（含机台 / 数量 / 完成情况）
        headers = { QStringLiteral("序号"), QStringLiteral("任务号"),
            QStringLiteral("型号"), QStringLiteral("回路"), QStringLiteral("截面"),
            QStringLiteral("颜色"), QStringLiteral("长度"), QStringLiteral("机台"),
            QStringLiteral("数量"), QStringLiteral("完成"), QStringLiteral("状态"),
            QStringLiteral("操作员") };
        QHash<int, QString> machineNames;
        for (const CutMachine &m : DatabaseManager::instance().cutMachines())
            machineNames[m.id] = m.name;
        for (int r = 0; r < tasks.size(); ++r) {
            const CutTask &t = tasks.at(r);
            rows.append({ QString::number(r + 1), t.taskNo, t.batchName, t.circuit,
                t.section, t.color, t.wireLength,
                machineNames.value(t.machineId, t.machineId > 0
                    ? QStringLiteral("机台%1").arg(t.machineId) : QStringLiteral("其他")),
                QString::number(t.quantity), QString::number(t.doneQty),
                CutTask::statusText(t.status), t.operName });
        }
    } else {
        // 未派工的历史计划：显示来源线束明细
        headers = { QStringLiteral("序号"), QStringLiteral("回路"),
            QStringLiteral("导线材质"), QStringLiteral("横截面积"), QStringLiteral("颜色"),
            QStringLiteral("长度"), QStringLiteral("左剥皮"), QStringLiteral("右剥皮"),
            QStringLiteral("左端子"), QStringLiteral("右端子"),
            QStringLiteral("左压前作业"), QStringLiteral("右压前作业") };
        const QList<CutItem> items = DatabaseManager::instance().cutItems(plan->harnessId, &err);
        for (const CutItem &it : items) {
            rows.append({ QString::number(it.seq), it.circuit, it.material,
                it.section, it.color, it.wireLength, it.stripLeft, it.stripRight,
                it.terminalLeft, it.terminalRight, it.workLeft, it.workRight });
        }
    }
    setCenteredHeaders(m_historyDetailTable, headers);
    m_historyDetailTable->setRowCount(rows.size());
    for (int r = 0; r < rows.size(); ++r) {
        const QStringList &row = rows.at(r);
        for (int c = 0; c < row.size() && c < headers.size(); ++c)
            m_historyDetailTable->setItem(r, c, centeredItem(row.at(c)));
        m_historyDetailTable->setRowHeight(r, 40);
    }
    QHeaderView *hh = m_historyDetailTable->horizontalHeader();
    hh->setMinimumSectionSize(50);
    for (int c = 0; c < headers.size(); ++c)
        hh->setSectionResizeMode(c, QHeaderView::Stretch);
}

void CutTaskPage::onHistorySearch()
{
    refreshHistoryPlanList();
    refreshHistoryDetail();
}

void CutTaskPage::onHistoryPlanClicked(int row, int column)
{
    Q_UNUSED(column);
    if (row < 0 || !m_historyPlanTable->item(row, 0)) return;
    const int id = m_historyPlanTable->item(row, 0)->data(Qt::UserRole).toInt();
    if (id <= 0 || id == m_selectedHistoryPlanId) return;
    m_selectedHistoryPlanId = id;
    refreshHistoryDetail();
}
