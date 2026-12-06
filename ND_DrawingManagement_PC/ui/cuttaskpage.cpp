#include "cuttaskpage.h"
#include "ndmessagebox.h"
#include "ndinputdialog.h"
#include "db/databasemanager.h"
#include "util/xlsreader.h"
#include "util/ndcheckbox.h"

#include <QDate>
#include <QSet>
#include <QButtonGroup>
#include <QRadioButton>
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
#include <QListWidget>
#include <QHeaderView>
#include <QScrollBar>
#include <QMenu>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QLabel>
#include <QTextEdit>
#include <QFileDialog>
#include <QFile>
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
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <functional>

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
        const QString state = index.model()->index(index.row(), 16).data(Qt::DisplayRole).toString();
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

// 生产计划「任务组」列的编辑器：派工中的行可下拉改 A/B/C/D
class PlanGroupComboDelegate : public QStyledItemDelegate
{
public:
    explicit PlanGroupComboDelegate(QObject *parent = nullptr) : QStyledItemDelegate(parent) {}
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &,
                          const QModelIndex &index) const override
    {
        const QModelIndex dispIndex = index.model()->index(index.row(), 3);
        if (dispIndex.data(Qt::DisplayRole).toString() != QStringLiteral("是"))
            return nullptr;   // 未派工中的计划不允许改组
        QComboBox *cmb = new QComboBox(parent);
        for (const QString &g : {QStringLiteral("A"), QStringLiteral("B"),
                                 QStringLiteral("C"), QStringLiteral("D")})
            cmb->addItem(g);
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
// outGroupByMaterial: true = 线材相同优先（同截面+颜色聚到同一台），false = 任务均衡
bool chooseDispatchMachines(QWidget *parent, QList<int> *outIds, QStringList *outFields,
                            bool *outGroupByMaterial)
{
    NdFormCard card(parent, QStringLiteral("智能分配 - 选择机台"), 520);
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

    // 均衡模式：线材相同优先 或 任务均衡
    QLabel *modeTip = new QLabel(QStringLiteral("分配模式："));
    modeTip->setStyleSheet(QStringLiteral("color:rgba(255,255,255,0.9);font-size:13px;margin-top:10px;"));
    card.content()->addWidget(modeTip);
    QButtonGroup *modeGroup = new QButtonGroup(card.content());
    auto *rbGroup = new QRadioButton(QStringLiteral("线材相同优先 — 同截面+颜色的线聚到同一台机，减少换线（推荐）"));
    rbGroup->setChecked(true);
    rbGroup->setStyleSheet(QStringLiteral(
        "QRadioButton{color:rgba(255,255,255,0.9);font-size:13px;spacing:6px;background:transparent;}"
        "QRadioButton::indicator{width:16px;height:16px;border:1px solid #4A5468;"
        "border-radius:9px;background:#22293C;}"
        "QRadioButton::indicator:checked{background:#43CF7C;border-color:#43CF7C;}"));
    auto *rbBalance = new QRadioButton(QStringLiteral("任务均衡 — 每条线独立挑当前最闲的机台，负载最匀"));
    rbBalance->setStyleSheet(rbGroup->styleSheet());
    modeGroup->addButton(rbGroup, 1);
    modeGroup->addButton(rbBalance, 2);
    card.content()->addWidget(rbGroup);
    card.content()->addWidget(rbBalance);

    QLabel *ruleTip = new QLabel(QStringLiteral(
        "派单规则字段（默认全部参与；取消勾选后该类规则本次不生效）："));
    ruleTip->setWordWrap(true);
    ruleTip->setStyleSheet(QStringLiteral("margin-top:10px;"));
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
    if (outGroupByMaterial) *outGroupByMaterial = (modeGroup->checkedId() == 1);
    return true;
}
// 当前处于「派工中」的计划集合：任务与派工页只统计这些计划的任务。
// group 非空时只取该任务组；历史计划/已完成计划不混进本页。
QSet<int> dispatchingPlanIds(const QString &group = QString())
{
    QSet<int> ids;
    const QString g = group.trimmed().toUpper();
    for (const CutPlan &p : DatabaseManager::instance().cutPlans()) {
        if (!p.dispatching) continue;
        if (!g.isEmpty() && p.taskGroup != g) continue;
        ids.insert(p.id);
    }
    return ids;
}

// 派工数据发生变动（改机台 / 改状态 / 删除派工）后统一提醒：机台端缓存的任务需要刷新
void notifyDispatchChanged(QWidget *parent)
{
    NdMessageBox::information(parent, QStringLiteral("派工变动提醒"),
        QStringLiteral("派单任务有变动，请到机台端进入主界面进行数据更新。"));
}
// 下线表导入区整块接受 .xls/.xlsx 拖入；悬停时提示框与区域边框同步变绿。
class ExcelDropArea : public QWidget
{
public:
    using DropHandler = std::function<void(const QString &)>;

    explicit ExcelDropArea(QWidget *parent = nullptr) : QWidget(parent)
    {
        setObjectName(QStringLiteral("excelDropArea"));
        setAcceptDrops(true);
        setAttribute(Qt::WA_StyledBackground, true);
        applyHover(false);
    }

    DropHandler onFileDropped;

protected:
    void dragEnterEvent(QDragEnterEvent *event) override
    {
        if (firstExcelPath(event->mimeData()).isEmpty()) return;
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
        const QString path = firstExcelPath(event->mimeData());
        if (path.isEmpty()) return;
        if (onFileDropped) onFileDropped(path);
        event->acceptProposedAction();
    }

private:
    static QString firstExcelPath(const QMimeData *mime)
    {
        if (!mime || !mime->hasUrls()) return QString();
        for (const QUrl &u : mime->urls()) {
            const QString p = u.toLocalFile();
            const QString suffix = QFileInfo(p).suffix().toLower();
            if ((suffix == QLatin1String("xls") || suffix == QLatin1String("xlsx"))
                && QFileInfo::exists(p))
                return p;
        }
        return QString();
    }

    void applyHover(bool on)
    {
        const QString border = on ? QStringLiteral("#43CF7C") : QStringLiteral("#4A5468");
        const QString color = on ? QStringLiteral("#43CF7C")
                                 : QStringLiteral("rgba(255,255,255,0.5)");
        const QString hint = QStringLiteral(
            "QLabel#excelDropHint{border:1px dashed %1;border-radius:6px;"
            "color:%2;background:rgba(0,0,0,0.15);padding:3px 16px;}")
            .arg(border, color);
        const QString area = on
            ? QStringLiteral("#excelDropArea{border:1px dashed #43CF7C;border-radius:6px;"
                             "background:rgba(67,207,124,0.06);}")
            : QStringLiteral("#excelDropArea{border:1px solid transparent;border-radius:6px;}");
        setStyleSheet(area + hint);
    }
};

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
    m_tabs->setObjectName(QStringLiteral("techInnerTabs"));
    m_tabs->addTab(buildImportTab(), QStringLiteral("下线表导入"));
    m_tabs->addTab(buildHarnessViewTab(), QStringLiteral("已导入线束"));
    m_tabs->addTab(buildPlanTab(), QStringLiteral("生产计划"));
    m_tabs->addTab(buildTaskTab(), QStringLiteral("任务与派工"));
    m_tabs->addTab(buildRuleTab(), QStringLiteral("派单规则"));
    m_tabs->addTab(buildHistoryPlanTab(), QStringLiteral("历史计划"));
    m_tabs->addTab(buildWorkloadTab(), QStringLiteral("任务查询"));
    m_tabs->addTab(buildCrimpTab(), QStringLiteral("线束压接"));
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
    ExcelDropArea *page = new ExcelDropArea(this);
    page->onFileDropped = [this](const QString &path) { loadExcelFile(path); };
    QVBoxLayout *lay = new QVBoxLayout(page);
    lay->setContentsMargins(10, 12, 10, 10);
    lay->setSpacing(10);

    QGridLayout *grid = new QGridLayout();
    grid->setColumnStretch(1, 1);
    grid->addWidget(new QLabel(QStringLiteral("下线表文件："), page), 0, 0);
    m_edtExcelPath = new QLineEdit(page);
    m_edtExcelPath->setReadOnly(true);
    m_edtExcelPath->setAcceptDrops(false);
    m_edtExcelPath->setPlaceholderText(QStringLiteral("选择导出的下线表 .xls / .xlsx"));
    grid->addWidget(m_edtExcelPath, 0, 1);
    QLabel *dropHint = new QLabel(QStringLiteral("支持表格拖入"), page);
    dropHint->setObjectName(QStringLiteral("excelDropHint"));
    dropHint->setAlignment(Qt::AlignCenter);
    dropHint->setFixedSize(160, 30);
    grid->addWidget(dropHint, 0, 2);
    m_btnPick = new QPushButton(QStringLiteral("选择文件"), page);
    m_btnPick->setObjectName(QStringLiteral("btnEntry"));
    grid->addWidget(m_btnPick, 0, 3);
    m_btnImport = new QPushButton(QStringLiteral("导入"), page);
    m_btnImport->setObjectName(QStringLiteral("btnEntry"));
    m_btnImport->setEnabled(false);   // 未成功解析文件前不可点，避免客户端空数据导入崩溃
    grid->addWidget(m_btnImport, 0, 4);
    lay->addLayout(grid);

    m_lblImportInfo = new QLabel(QStringLiteral(""), page);
    m_lblImportInfo->setWordWrap(true);
    lay->addWidget(m_lblImportInfo);

    // ---- Excel 解析预览：占满导入区下方的剩余空间 ----
    m_previewTable = new QTableWidget(page);
    m_previewTable->setObjectName(QStringLiteral("productTable"));
    m_previewTable->setAcceptDrops(false);
    m_previewTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_previewTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_previewTable->verticalHeader()->hide();
    m_previewTable->setWordWrap(true);
    m_previewTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_previewTable->verticalHeader()->setDefaultSectionSize(76);
    m_previewTable->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_previewTable->setMinimumHeight(260);
    lay->addWidget(m_previewTable, 1);

    // ---- 导入完成后到「已导入线束」页创建计划 ----
    QLabel *tip = new QLabel(QStringLiteral("导入线束后，请在已导入线束页面创建计划"), page);
    tip->setObjectName(QStringLiteral("techConfirmHint"));
    tip->setWordWrap(true);
    lay->addWidget(tip, 0, Qt::AlignBottom);

    connect(m_btnPick, &QPushButton::clicked, this, &CutTaskPage::onPickExcel);
    connect(m_btnImport, &QPushButton::clicked, this, &CutTaskPage::onImport);
    return page;
}

QWidget *CutTaskPage::buildTaskTab()
{
    QWidget *page = new QWidget(this);
    QVBoxLayout *lay = new QVBoxLayout(page);
    lay->setContentsMargins(10, 12, 10, 10);
    lay->setSpacing(10);

    // 四级 tab：任务组 A/B/C/D。智能分配 / 确认派工 / 撤回只作用于当前组。
    m_groupTabs = new QTabWidget(page);
    m_groupTabs->setObjectName(QStringLiteral("darkMenuTabsGreen"));
    for (const QString &g : {QStringLiteral("A"), QStringLiteral("B"),
                             QStringLiteral("C"), QStringLiteral("D")}) {
        QWidget *gp = new QWidget(m_groupTabs);   // 占位页，控件共用下方一套
        m_groupTabs->addTab(gp, QStringLiteral("任务组 %1").arg(g));
    }
    lay->addWidget(m_groupTabs);

    QHBoxLayout *bar = new QHBoxLayout();
    bar->setSpacing(8);
    bar->addWidget(new QLabel(QStringLiteral("计划："), page));
    m_cmbPlan = new QComboBox(page);
    m_cmbPlan->addItem(QStringLiteral("全部计划"), 0);
    m_cmbPlan->setMinimumHeight(44);
    m_cmbPlan->setStyleSheet(QStringLiteral(
        "QComboBox{min-height:40px;}"
        "QComboBox QAbstractItemView::item{min-height:52px;padding:4px 8px;}"));
    if (m_cmbPlan->view()) m_cmbPlan->view()->setTextElideMode(Qt::ElideNone);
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
    m_btnPromoteGroup = new QPushButton(QStringLiteral("提高任务组优先级"), page);
    m_btnPromoteGroup->setObjectName(QStringLiteral("btnEntry"));
    m_btnPromoteGroup->setCursor(Qt::PointingHandCursor);
    m_btnPromoteGroup->setToolTip(QStringLiteral("B→A / C→B / D→C；上一任务组仍有派工中计划时禁止"));
    m_btnPromoteGroup->setVisible(false); // 默认 A 组，没有更高优先级
    bar->addWidget(m_btnPromoteGroup);
    lay->addLayout(bar);

    m_taskTable = new QTableWidget(page);
    m_taskTable->setObjectName(QStringLiteral("productTable"));
    // 仅「待确认」预览行的机台格可编辑，其余行通过 item flags 禁止编辑
    m_taskTable->setEditTriggers(QAbstractItemView::DoubleClicked
                                 | QAbstractItemView::EditKeyPressed);
    m_taskTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_taskTable->setSelectionMode(QAbstractItemView::ExtendedSelection);  // 支持 Ctrl/Shift 多选行
    m_taskTable->verticalHeader()->hide();   // 去掉白色行号列，与其它表格统一
    m_taskTable->setWordWrap(true);          // 单元格/表头文字自动换行，长内容折行显示
    m_taskTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // 彻底禁止横向滚动
    m_taskTable->verticalHeader()->setDefaultSectionSize(84);
    m_taskTable->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_taskTable->setItemDelegateForColumn(13, new MachineComboDelegate(m_taskTable));
    m_taskTable->setItemDelegateForColumn(16, new StatusComboDelegate(m_taskTable));
    m_taskTable->setContextMenuPolicy(Qt::CustomContextMenu);
    m_taskTable->setToolTip(QStringLiteral(
        "双击「机台」可改派；双击已派工任务的「状态」可标记为已完成；"
        "选中多行右击「机台」列可批量改派，右击「状态」列可批量改状态"));
    lay->addWidget(m_taskTable, 1);

    m_lblTaskInfo = new QLabel(QStringLiteral("共 0 条任务"), page);
    m_lblTaskInfo->setWordWrap(true);
    lay->addWidget(m_lblTaskInfo);

    connect(m_groupTabs, &QTabWidget::currentChanged, this, &CutTaskPage::onGroupChanged);
    connect(m_cmbPlan, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int) { refreshBatches(); refreshTasks(); });
    connect(m_btnRefresh, &QPushButton::clicked, this, &CutTaskPage::onRefresh);
    connect(m_btnAutoDispatch, &QPushButton::clicked, this, &CutTaskPage::onAutoDispatch);
    connect(m_btnCommit, &QPushButton::clicked, this, &CutTaskPage::onCommitDispatch);
    connect(m_btnPromoteGroup, &QPushButton::clicked, this, &CutTaskPage::onPromoteGroup);
    connect(m_taskTable, &QTableWidget::cellChanged, this, &CutTaskPage::onTaskCellChanged);
    connect(m_taskTable, &QTableWidget::cellChanged, this, &CutTaskPage::onTaskStatusChanged);
    connect(m_taskTable, &QWidget::customContextMenuRequested, this, &CutTaskPage::onTaskContextMenu);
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

    // 分隔词配置（全局影响，所有规则匹配通用）：竖线分隔，长优先匹配
    grid->addWidget(new QLabel(QStringLiteral("分隔词："), page), 2, 0);
    m_edtCodeSeparators = new QLineEdit(page);
    m_edtCodeSeparators->setPlaceholderText(QStringLiteral("改为|换为|改|换（竖线分隔，长优先匹配）"));
    // 从 app_meta 读用户配置；没有则用默认
    const QString currentSep = DatabaseManager::instance().cutCodeSeparators();
    m_edtCodeSeparators->setText(currentSep);
    connect(m_edtCodeSeparators, &QLineEdit::editingFinished, this, [this]() {
        const QString v = m_edtCodeSeparators->text().trimmed();
        QStringList ks = v.split(QLatin1Char('|'), Qt::SkipEmptyParts);
        if (ks.isEmpty()) { ks = {QStringLiteral("改为"), QStringLiteral("换为"), QStringLiteral("改"), QStringLiteral("换")}; }
        const QString sep = ks.join(QLatin1Char('|'));
        DatabaseManager::instance().setCutCodeSeparators(sep);
        NdMessageBox::information(this, QStringLiteral("分隔词配置"),
            QStringLiteral("已保存分隔词：%1\n下次智能分配时生效。").arg(sep));
    });
    grid->addWidget(m_edtCodeSeparators, 2, 1, 1, 3);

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
        "6. 分隔词匹配：端子 / 防水栓含「改为 / 换为 / 改 / 换」这类连接词时，规则只认分隔词后面的编码。<br>"
        "   如「JX10.67改DJ454A」按 DJ454A 匹配；「90115油嘴换为828904-1」按 828904-1 匹配。<br>"
        "   分隔词可在「分隔词」输入框自定义（竖线分隔，长优先匹配），支持 改为|换为|改|换|代|替 等任意词汇。<br>"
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

    QSplitter *split = new QSplitter(Qt::Horizontal, page);
    split->setChildrenCollapsible(false);

    QWidget *leftPane = new QWidget(split);
    QVBoxLayout *leftLay = new QVBoxLayout(leftPane);
    leftLay->setContentsMargins(0, 0, 0, 0);
    leftLay->setSpacing(8);
    QHBoxLayout *batchBar = new QHBoxLayout();
    batchBar->setSpacing(8);
    batchBar->addWidget(new QLabel(QStringLiteral("已导入线束："), leftPane));
    m_lblBatchInfo = new QLabel(QStringLiteral("共 0 套线束"), leftPane);
    batchBar->addWidget(m_lblBatchInfo);
    batchBar->addSpacing(12);
    m_edtBatchSearch = new QLineEdit(leftPane);
    m_edtBatchSearch->setPlaceholderText(QStringLiteral("型号 / 批次号 / 来源文件…"));
    m_edtBatchSearch->setFixedWidth(200);
    batchBar->addWidget(m_edtBatchSearch);
    QPushButton *btnBatchSearch = new QPushButton(QStringLiteral("搜 索"), leftPane);
    btnBatchSearch->setObjectName(QStringLiteral("btnSearch"));
    btnBatchSearch->setCursor(Qt::PointingHandCursor);
    batchBar->addWidget(btnBatchSearch);
    m_btnCreatePlan = new QPushButton(QStringLiteral("创建计划"), leftPane);
    m_btnCreatePlan->setObjectName(QStringLiteral("btnEntry"));
    m_btnCreatePlan->setCursor(Qt::PointingHandCursor);
    m_btnCreatePlan->setToolTip(QStringLiteral("选中一个已导入线束，按型号+日期创建生产计划"));
    batchBar->addWidget(m_btnCreatePlan);
    m_btnBatchRefresh = new QPushButton(QStringLiteral("刷新列表"), leftPane);
    m_btnBatchRefresh->setObjectName(QStringLiteral("btnEntry"));
    batchBar->addWidget(m_btnBatchRefresh);
    m_btnBatchDelete = new QPushButton(QStringLiteral("删除线束"), leftPane);
    m_btnBatchDelete->setObjectName(QStringLiteral("btnDanger"));
    m_btnBatchDelete->setCursor(Qt::PointingHandCursor);
    m_btnBatchDelete->setToolTip(QStringLiteral("删除该线束及其全部明细、已生成的派工任务"));
    batchBar->addWidget(m_btnBatchDelete);
    batchBar->addStretch(1);
    m_batchTable = new QTableWidget(leftPane);
    m_batchTable->setObjectName(QStringLiteral("productTable"));
    m_batchTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_batchTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_batchTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_batchTable->verticalHeader()->hide();
    m_batchTable->setToolTip(QStringLiteral("选中线束后右侧显示全部明细；创建计划请先选中一行"));
    leftLay->addLayout(batchBar);
    leftLay->addWidget(m_batchTable, 1);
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

    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 1);
    split->setSizes(QList<int>() << 900 << 300);
    lay->addWidget(split, 1);
    QLabel *tip = new QLabel(QStringLiteral("创建计划后，请到「生产计划」页面设置派工单"), page);
    tip->setObjectName(QStringLiteral("techConfirmHint"));
    lay->addWidget(tip);

    connect(btnBatchSearch, &QPushButton::clicked, this, &CutTaskPage::onBatchSearch);
    connect(m_edtBatchSearch, &QLineEdit::returnPressed, this, &CutTaskPage::onBatchSearch);
    connect(m_edtBatchSearch, &QLineEdit::textChanged, this, &CutTaskPage::onBatchSearch);
    connect(m_btnBatchRefresh, &QPushButton::clicked, this, [this]() {
        refreshHarnessList();
        refreshHarnessDetail();
    });
    connect(m_btnCreatePlan, &QPushButton::clicked, this, &CutTaskPage::onCreatePlan);
    connect(m_btnBatchDelete, &QPushButton::clicked, this, &CutTaskPage::onDeleteBatch);
    connect(m_batchTable, &QTableWidget::cellClicked, this, &CutTaskPage::onHarnessListClicked);
    return page;
}

QWidget *CutTaskPage::buildPlanTab()
{
    QWidget *page = new QWidget(this);
    QVBoxLayout *lay = new QVBoxLayout(page);
    lay->setContentsMargins(10, 12, 10, 10);
    lay->setSpacing(8);

    QHBoxLayout *bar = new QHBoxLayout();
    bar->setSpacing(8);
    bar->addWidget(new QLabel(QStringLiteral("生产计划："), page));
    m_lblPlanInfo = new QLabel(QStringLiteral("共 0 个计划"), page);
    bar->addWidget(m_lblPlanInfo);
    bar->addStretch(1);
    m_edtPlanSearch = new QLineEdit(page);
    m_edtPlanSearch->setPlaceholderText(QStringLiteral("型号 / 计划日期…"));
    m_edtPlanSearch->setFixedWidth(220);
    bar->addWidget(m_edtPlanSearch);
    QPushButton *btnPlanSearch = new QPushButton(QStringLiteral("搜 索"), page);
    btnPlanSearch->setObjectName(QStringLiteral("btnSearch"));
    btnPlanSearch->setCursor(Qt::PointingHandCursor);
    bar->addWidget(btnPlanSearch);
    m_btnPlanToggle = new QPushButton(QStringLiteral("设为派工中 / 取消"), page);
    m_btnPlanToggle->setObjectName(QStringLiteral("btnEntry"));
    bar->addWidget(m_btnPlanToggle);
    m_btnPlanDelete = new QPushButton(QStringLiteral("删除计划"), page);
    m_btnPlanDelete->setObjectName(QStringLiteral("btnDanger"));
    bar->addWidget(m_btnPlanDelete);
    lay->addLayout(bar);

    m_planTable = new QTableWidget(page);
    m_planTable->setObjectName(QStringLiteral("productTable"));
    m_planTable->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_planTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_planTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_planTable->verticalHeader()->hide();
    m_planTable->setItemDelegateForColumn(5, new PlanGroupComboDelegate(m_planTable));   // 任务组列
    m_planTable->setToolTip(QStringLiteral("双击「任务组」更换派工中计划的组；双击「每条数量」修改生产数量（根）"));
    lay->addWidget(m_planTable, 1);
    QLabel *tip = new QLabel(QStringLiteral("设置派工单后，请到「任务与派工」页面分配下线机子任务"), page);
    tip->setObjectName(QStringLiteral("techConfirmHint"));
    lay->addWidget(tip);

    connect(m_edtPlanSearch, &QLineEdit::returnPressed, this, &CutTaskPage::onPlanSearch);
    connect(m_edtPlanSearch, &QLineEdit::textChanged, this, &CutTaskPage::onPlanSearch);
    connect(btnPlanSearch, &QPushButton::clicked, this, &CutTaskPage::onPlanSearch);
    connect(m_planTable, &QTableWidget::cellClicked, this, &CutTaskPage::onPlanTableClicked);
    connect(m_planTable, &QTableWidget::cellChanged, this, &CutTaskPage::onPlanCellChanged);
    connect(m_btnPlanToggle, &QPushButton::clicked, this, &CutTaskPage::onPlanToggleDispatching);
    connect(m_btnPlanDelete, &QPushButton::clicked, this, &CutTaskPage::onPlanDelete);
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
    // 状态列与其他表格一致：双击弹出「待生产 / 已完成」下拉（仅派工任务行可编辑）
    m_historyDetailTable->setItemDelegateForColumn(10, new StatusComboDelegate(m_historyDetailTable));
    m_historyDetailTable->setToolTip(QStringLiteral(
        "双击派工任务的「状态」可标记为已完成或回退为待生产"));
    rightLay->addWidget(m_historyDetailTable, 1);
    split->addWidget(rightPane);

    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->setSizes(QList<int>() << 440 << 900);
    lay->addWidget(split, 1);

    connect(btnSearch, &QPushButton::clicked, this, &CutTaskPage::onHistorySearch);
    connect(m_edtHistorySearch, &QLineEdit::returnPressed, this, &CutTaskPage::onHistorySearch);
    connect(m_edtHistorySearch, &QLineEdit::textChanged, this, &CutTaskPage::onHistorySearch);
    connect(btnRefresh, &QPushButton::clicked, this, [this]() {
        refreshHistoryPlanList();
        refreshHistoryDetail();
    });
    connect(m_historyPlanTable, &QTableWidget::cellClicked, this, &CutTaskPage::onHistoryPlanClicked);
    connect(m_historyDetailTable, &QTableWidget::cellChanged,
            this, &CutTaskPage::onHistoryTaskStatusChanged);
    return page;
}

// ==================== 任务查询：按机台/操作员统计工作量 ====================
QWidget *CutTaskPage::buildWorkloadTab()
{
    QWidget *page = new QWidget(this);
    QVBoxLayout *lay = new QVBoxLayout(page);
    lay->setContentsMargins(10, 12, 10, 10);
    lay->setSpacing(8);

    QHBoxLayout *bar = new QHBoxLayout();
    bar->setSpacing(8);
    bar->addWidget(new QLabel(QStringLiteral("完成日期："), page));
    const QDate today = QDate::currentDate();
    m_workloadStart = new QDateEdit(QDate(today.year(), today.month(), 1), page);
    m_workloadStart->setCalendarPopup(true);
    m_workloadStart->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
    m_workloadStart->setFixedWidth(120);
    bar->addWidget(m_workloadStart);
    bar->addWidget(new QLabel(QStringLiteral("至"), page));
    m_workloadEnd = new QDateEdit(today, page);
    m_workloadEnd->setCalendarPopup(true);
    m_workloadEnd->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
    m_workloadEnd->setFixedWidth(120);
    bar->addWidget(m_workloadEnd);
    bar->addSpacing(12);
    m_rbWorkloadMachine = new QRadioButton(QStringLiteral("按机台"), page);
    m_rbWorkloadMachine->setChecked(true);
    m_rbWorkloadOperator = new QRadioButton(QStringLiteral("按操作员"), page);
    QButtonGroup *modeGroup = new QButtonGroup(page);
    modeGroup->addButton(m_rbWorkloadMachine);
    modeGroup->addButton(m_rbWorkloadOperator);
    bar->addWidget(m_rbWorkloadMachine);
    bar->addWidget(m_rbWorkloadOperator);
    bar->addSpacing(12);
    QPushButton *btnSearch = new QPushButton(QStringLiteral("查 询"), page);
    btnSearch->setObjectName(QStringLiteral("btnSearch"));
    btnSearch->setCursor(Qt::PointingHandCursor);
    bar->addWidget(btnSearch);
    QPushButton *btnRefresh = new QPushButton(QStringLiteral("刷新"), page);
    btnRefresh->setObjectName(QStringLiteral("btnEntry"));
    bar->addWidget(btnRefresh);
    bar->addStretch(1);
    lay->addLayout(bar);

    QLabel *tip = new QLabel(QStringLiteral(
        "统计口径：已完成任务的完成日期落在所选范围内；线材种类按「截面+线色」去重，"
        "回路数按任务条数，下线总长按线长(mm)×完成数量累计后换算为米。"), page);
    tip->setWordWrap(true);
    lay->addWidget(tip);

    m_workloadTable = new QTableWidget(page);
    m_workloadTable->setObjectName(QStringLiteral("productTable"));
    m_workloadTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_workloadTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_workloadTable->verticalHeader()->hide();
    m_workloadTable->setWordWrap(true);
    setCenteredHeaders(m_workloadTable, { QStringLiteral("机台 / 操作员"),
        QStringLiteral("线材种类"), QStringLiteral("回路总数"), QStringLiteral("下线总长(m)") });
    lay->addWidget(m_workloadTable, 1);

    m_lblWorkloadInfo = new QLabel(QStringLiteral("共 0 条统计"), page);
    lay->addWidget(m_lblWorkloadInfo);

    connect(btnSearch, &QPushButton::clicked, this, &CutTaskPage::onWorkloadSearch);
    connect(btnRefresh, &QPushButton::clicked, this, &CutTaskPage::onWorkloadSearch);
    return page;
}

// ==================== 线束压接：压接图上传与管理 ====================
QWidget *CutTaskPage::buildCrimpTab()
{
    QWidget *page = new QWidget(this);
    QVBoxLayout *lay = new QVBoxLayout(page);
    lay->setContentsMargins(10, 12, 10, 10);
    lay->setSpacing(8);

    QHBoxLayout *bar = new QHBoxLayout();
    bar->setSpacing(8);
    bar->addWidget(new QLabel(QStringLiteral("线束型号："), page));
    m_cmbCrimpModel = new QComboBox(page);
    m_cmbCrimpModel->setEditable(true);
    m_cmbCrimpModel->setFixedWidth(300);
    m_cmbCrimpModel->addItem(QStringLiteral("全部型号"));
    bar->addWidget(m_cmbCrimpModel);
    QPushButton *btnPick = new QPushButton(QStringLiteral("选择 PDF"), page);
    btnPick->setObjectName(QStringLiteral("btnEntry"));
    bar->addWidget(btnPick);
    m_lblCrimpFile = new QLabel(QStringLiteral("未选择文件"), page);
    bar->addWidget(m_lblCrimpFile);
    bar->addSpacing(12);
    m_btnCrimpUpload = new QPushButton(QStringLiteral("上传压接图"), page);
    m_btnCrimpUpload->setObjectName(QStringLiteral("btnSearch"));
    m_btnCrimpUpload->setCursor(Qt::PointingHandCursor);
    bar->addWidget(m_btnCrimpUpload);
    m_btnCrimpDelete = new QPushButton(QStringLiteral("删除选中"), page);
    m_btnCrimpDelete->setObjectName(QStringLiteral("btnEntry"));
    bar->addWidget(m_btnCrimpDelete);
    QPushButton *btnRefresh = new QPushButton(QStringLiteral("刷新"), page);
    btnRefresh->setObjectName(QStringLiteral("btnEntry"));
    bar->addWidget(btnRefresh);
    bar->addStretch(1);
    lay->addLayout(bar);

    QLabel *tip = new QLabel(QStringLiteral(
        "压接图按线束型号绑定；网页端按型号 + 回路前缀查看分支完成进度，并在线查看 PDF。"), page);
    tip->setWordWrap(true);
    lay->addWidget(tip);

    m_crimpTable = new QTableWidget(page);
    m_crimpTable->setObjectName(QStringLiteral("productTable"));
    m_crimpTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_crimpTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_crimpTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_crimpTable->verticalHeader()->hide();
    m_crimpTable->setWordWrap(true);
    setCenteredHeaders(m_crimpTable, { QStringLiteral("线束型号"), QStringLiteral("文件名"),
        QStringLiteral("上传时间"), QStringLiteral("操作") });
    lay->addWidget(m_crimpTable, 1);

    m_lblCrimpInfo = new QLabel(QStringLiteral("共 0 个压接图"), page);
    lay->addWidget(m_lblCrimpInfo);

    connect(btnPick, &QPushButton::clicked, this, &CutTaskPage::onCrimpPickPdf);
    connect(btnRefresh, &QPushButton::clicked, this, &CutTaskPage::refreshCrimpList);
    connect(m_btnCrimpUpload, &QPushButton::clicked, this, &CutTaskPage::onCrimpUpload);
    connect(m_btnCrimpDelete, &QPushButton::clicked, this, &CutTaskPage::onCrimpDelete);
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
    m_btnBatchDelete->setEnabled(editable);
    if (m_btnCreatePlan) m_btnCreatePlan->setEnabled(editable);
    if (m_btnPlanToggle) m_btnPlanToggle->setEnabled(editable);
    if (m_btnPromoteGroup) m_btnPromoteGroup->setEnabled(editable);
    if (m_btnCrimpUpload) m_btnCrimpUpload->setEnabled(editable);
    if (m_btnCrimpDelete) m_btnCrimpDelete->setEnabled(editable);
    m_ruleEditable = editable;
    updatePlanDeleteButton();
    updateRuleButtons();
    // 按钮状态（确认派工/撤回派工/灰色）统一由 refreshTasks 根据 m_ruleEditable 刷新
    refreshTasks();
}

// 检测解析结果中相对 1..最大序号 的缺号。缺号可能来自原表跳号，也可能是原表行数被解析规则过滤。
QString CutTaskPage::seqGapText(const QList<CutItem> &items)
{
    QSet<int> seen;
    int maxSeq = 0;
    for (const CutItem &it : items) {
        if (it.seq <= 0) continue;
        maxSeq = qMax(maxSeq, it.seq);
        seen.insert(it.seq);
    }
    if (maxSeq <= 0 || seen.size() >= maxSeq) return QString();

    const int missing = maxSeq - seen.size();
    QStringList gaps;
    const int scanTo = qMin(maxSeq, 100000);
    for (int s = 1; s <= scanTo && gaps.size() < 40; ++s) {
        if (!seen.contains(s)) gaps << QString::number(s);
    }
    QString text = QStringLiteral("原表序号 1~%1 共 %2 处缺号：%3")
        .arg(maxSeq).arg(missing).arg(gaps.join(QStringLiteral("、")));
    if (gaps.size() < missing) text += QStringLiteral("……");
    return text;
}

void CutTaskPage::onPickExcel()
{
    const QString path = QFileDialog::getOpenFileName(this,
        QStringLiteral("选择下线表"), QString(),
        QStringLiteral("Excel 文件 (*.xls);;所有文件 (*.*)"));
    if (path.isEmpty())
        return;
    loadExcelFile(path);
}

void CutTaskPage::loadExcelFile(const QString &path)
{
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
        m_parsedSeqGapText.clear();
        m_btnImport->setEnabled(false);
        return;
    }
    m_btnImport->setEnabled(true);
    m_parsedItems = items;
    m_parsedModel = model;
    m_parsedBatchNo = batchNo;
    m_parsedSeqGapText = seqGapText(items);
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
        info += QStringLiteral("　⚠ 原表有 %1 类异常，已按提示处理，序号未错位。")
                    .arg(warnings.size());
    if (!m_parsedSeqGapText.isEmpty())
        info += QStringLiteral("　⚠ %1，请核对原表是否本来就跳号。")
                    .arg(m_parsedSeqGapText);
    m_lblImportInfo->setText(info);
    showPreview(items);
    if (!warnings.isEmpty()) {
        NdMessageBox::warning(this, QStringLiteral("原表数据异常"),
            QStringLiteral("检测到原表有以下异常情况，已按提示处理：\n\n%1\n\n"
                           "这些行已保留并参与导入，请在预览表格里核对。")
                .arg(warnings.join(QLatin1Char('\n'))));
    }
    if (!m_parsedSeqGapText.isEmpty()) {
        NdMessageBox::warning(this, QStringLiteral("原表序号缺号"),
            QStringLiteral("%1。\n\n这些序号当前文件中没有对应明细，导入后「明细数」会小于最大序号。请先在原表核对这些序号是否确实不需要；如果确实跳号，可继续导入。")
                .arg(m_parsedSeqGapText));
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
    // 用「回路列(C1)非空 且 长度/截面至少有一个是数字」识别数据行，
    // 跳过标题/参数/表头/「列N」说明行。左端子允许为空（原表确实存在空端子行），不能据此丢行。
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
    QStringList anomalyTypes;
    QHash<QString, int> anomalyCounts;
    QHash<QString, QStringList> anomalySamples;
    auto addAnomaly = [&](const QString &type, const QString &detail) {
        if (!anomalyCounts.contains(type)) anomalyTypes << type;
        ++anomalyCounts[type];
        if (anomalySamples[type].size() < 10)
            anomalySamples[type].append(detail);
    };
    auto isSeqHeaderText = [](const QString &v) {
        const QString t = v.trimmed();
        if (t.isEmpty() || t == QStringLiteral("序号")) return true;
        if (t.startsWith(QStringLiteral("列")) && t.size() > 1 && t.size() <= 4) {
            bool ok = false;
            t.mid(1).toInt(&ok);
            if (ok) return true;
        }
        return false;
    };

    for (int r = 0; r < rows.size(); ++r) {
        const QString seqText = cell(r, seqCol);
        const bool seqPresent = !isSeqHeaderText(seqText);
        bool seqOk = false;
        const int excelSeq = seqText.toInt(&seqOk);
        const bool hasSeq = seqOk && excelSeq > 0;

        const QString circuit = cell(r, C_CIRCUIT);
        const QString len = cell(r, C_LEN);
        bool lenOk = false;
        len.toDouble(&lenOk);
        const QString sec = cell(r, C_SEC);
        bool secOk = false;
        sec.toDouble(&secOk);

        // 序号列只要有数据即视为有效行；只有序号为空时才回退到旧规则保留。
        const bool fallbackRow = !seqPresent && !circuit.isEmpty() && (lenOk || secOk);
        if (!seqPresent && !fallbackRow) continue;

        const bool firstDataRow = (autoSeq == 0);
        CutItem it;
        ++autoSeq;
        it.seq = hasSeq ? excelSeq : autoSeq;

        const QString where = hasSeq
            ? QStringLiteral("原表序号 %1").arg(excelSeq)
            : QStringLiteral("原表第 %1 行（自动序号 %2）").arg(r + 1).arg(autoSeq);

        if (seqPresent && !hasSeq)
            addAnomaly(QStringLiteral("序号异常"),
                       QStringLiteral("%1：序号「%2」不是正整数，已用自动序号 %3")
                           .arg(where, seqText).arg(autoSeq));
        if (!seqPresent)
            addAnomaly(QStringLiteral("序号为空"),
                       QStringLiteral("%1：序号列为空，已用自动序号 %2").arg(where).arg(autoSeq));
        if (circuit.isEmpty())
            addAnomaly(QStringLiteral("回路编号为空"), where);
        if (!lenOk)
            addAnomaly(QStringLiteral("长度异常"),
                       QStringLiteral("%1：长度「%2」不是数字，已用 0 替代")
                           .arg(where, len.isEmpty() ? QStringLiteral("空") : len));
        if (!secOk)
            addAnomaly(QStringLiteral("截面异常"),
                       QStringLiteral("%1：截面「%2」不是数字，已用 0 替代")
                           .arg(where, sec.isEmpty() ? QStringLiteral("空") : sec));

        const QString color = cell(r, C_COLOR);
        const QString stripLeft = cell(r, C_SL);
        const QString stripRight = cell(r, C_SR);
        const QString terminalLeft = cell(r, C_TL);
        const QString terminalRight = cell(r, C_TR);
        if (color.isEmpty()) addAnomaly(QStringLiteral("颜色为空"), where);
        if (stripLeft.isEmpty()) addAnomaly(QStringLiteral("左剥皮为空"), where);
        if (stripRight.isEmpty()) addAnomaly(QStringLiteral("右剥皮为空"), where);
        if (terminalLeft.isEmpty()) addAnomaly(QStringLiteral("左端子为空"), where);
        if (terminalRight.isEmpty()) addAnomaly(QStringLiteral("右端子为空"), where);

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
        if (mat.isEmpty()) addAnomaly(QStringLiteral("材质为空"), where);
        it.material = mat;
        it.section = secOk ? sec : QStringLiteral("0");
        it.color = color;
        it.wireLength = lenOk ? len : QStringLiteral("0");
        it.stripLeft = stripLeft;
        it.stripRight = stripRight;
        it.terminalLeft = terminalLeft;
        it.terminalRight = terminalRight;
        it.workLeft = cell(r, C_WL);
        it.workRight = cell(r, C_WR);
        // 原表末尾的「机台」列不再导入：机台一律由派单规则 + 线径能力 + 均衡决定
        items->append(it);
    }
    if (warnings) {
        for (const QString &type : anomalyTypes) {
            const int count = anomalyCounts.value(type);
            QStringList samples = anomalySamples.value(type);
            if (count > samples.size()) samples << QStringLiteral("……");
            warnings->append(QStringLiteral("%1：%2 处（%3）")
                                 .arg(type).arg(count).arg(samples.join(QStringLiteral("；"))));
        }
    }
    if (items->isEmpty()) {
        if (err) *err = QStringLiteral("未解析到数据行（序号列有数据，或回路编号非空且长度/截面为数字）");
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
    if (!m_parsedSeqGapText.isEmpty()
        && !NdMessageBox::question(this, QStringLiteral("导入前确认：原表序号缺号"),
            QStringLiteral("%1。\n\n当前文件仍有缺号，是否仍按已解析的 %2 条明细继续导入？")
                .arg(m_parsedSeqGapText).arg(m_parsedItems.size()))) {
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
    if (NdMessageBox::question(this, QStringLiteral("导入完成"),
        QStringLiteral("已建立线束「%1」，共 %2 条明细。\n是否前往「已导入线束」页面创建计划？")
            .arg(batch.name).arg(m_parsedItems.size()))) {
        gotoHarnessBatch(id);
    }
}

void CutTaskPage::onRefresh()
{
    refreshBatches();
    refreshPlanTable();
    refreshTasks();
}

void CutTaskPage::onGroupChanged(int index)
{
    if (index < 0 || index > 3) return;
    m_taskGroup = QString(QChar('A' + index));
    if (m_btnPromoteGroup) m_btnPromoteGroup->setVisible(index > 0); // A 组没有更高优先级
    // 切换组时丢弃别组的未确认预览，避免把 A 组预览派到 B 组
    m_previewTasks.clear();
    m_previewBatchId = 0;
    m_dispatchCommitted = false;
    // 计划下拉只列本组派工中计划：refreshBatches 重建时旧计划 findData 失败会落到第 0 项
    refreshBatches();
    refreshTasks();
}

void CutTaskPage::onPromoteGroup()
{
    if (!m_groupTabs || m_groupTabs->currentIndex() <= 0) return;
    const int index = m_groupTabs->currentIndex();
    const QString from = QString(QChar('A' + index));
    const QString to = QString(QChar('A' + index - 1));

    if (!NdMessageBox::question(this, QStringLiteral("提高任务组优先级"),
            QStringLiteral("将会把当前任务组 %1 移动至任务组 %2，是否确认？")
                .arg(from, to))) {
        return;
    }

    QString err;
    if (!DatabaseManager::instance().cutPromoteTaskGroup(from, to, &err)) {
        NdMessageBox::information(this, QStringLiteral("提高任务组优先级失败"),
            err.isEmpty() ? QStringLiteral("提高任务组优先级失败。") : err);
        return;
    }

    NdMessageBox::information(this, QStringLiteral("提高任务组优先级"),
        QStringLiteral("已将任务组 %1 移动至任务组 %2。").arg(from, to));
    refreshPlanTable();
    refreshBatches();
    m_groupTabs->setCurrentIndex(index - 1); // 切到目标组查看已前移的任务
    refreshTasks();
}

// 智能分配：只生成建议（预览），不写任务表；确认后才正式派工
// 多计划模式：合并所有「派工中」计划的明细，跨计划负载均衡
void CutTaskPage::onAutoDispatch()
{
    if (m_dispatchCommitted) {
        NdMessageBox::information(this, QStringLiteral("智能分配"),
            QStringLiteral("任务组 %1 里有「待生产」任务。\n"
                           "请先点右侧的「撤回派工」把它们退回未分配状态，\n"
                           "然后再点智能分配重新派工。\n"
                           "进行中/已完成的任务不受影响，其它任务组也不受影响。")
            .arg(m_taskGroup));
        return;
    }
    if (!m_previewTasks.isEmpty()
        && !NdMessageBox::question(this, QStringLiteral("智能分配"),
               QStringLiteral("已有未确认的预览分配，重新生成会丢弃上次调整。继续吗？"))) {
        return;
    }
    // 先让用户勾选本次参与分配的机台、规则字段和分配模式（筛选框只是查看条件，不参与分配）
    QList<int> allowed;
    QStringList enabledFields;
    bool groupByMaterial = true;
    if (!chooseDispatchMachines(this, &allowed, &enabledFields, &groupByMaterial)) return;
    if (allowed.isEmpty()) {
        NdMessageBox::information(this, QStringLiteral("智能分配"),
            QStringLiteral("请至少勾选一台机台参与智能分配。"));
        return;
    }
    QList<CutTask> preview;
    int fixed = 0, balanced = 0;
    QString err;
    if (!DatabaseManager::instance().cutPlanDispatchPreview(&preview, &fixed, &balanced, &err,
                                                           allowed, enabledFields, groupByMaterial,
                                                           m_taskGroup)) {
        NdMessageBox::information(this, QStringLiteral("智能分配失败"),
            err.isEmpty() ? QStringLiteral("智能分配失败。") : err);
        return;
    }
    if (preview.isEmpty()) {
        NdMessageBox::information(this, QStringLiteral("智能分配"),
            QStringLiteral("任务组 %1 的计划没有需要分配的明细（可能已全部派工）。")
            .arg(m_taskGroup));
        return;
    }
    m_previewTasks = preview;
    m_previewBatchId = 0;   // 多计划模式不用单批次 ID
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

// 确认派工 / 撤回派工：同一个按钮根据 m_dispatchCommitted 显示不同文案与颜色
void CutTaskPage::onCommitDispatch()
{
    if (m_dispatchCommitted) {
        // === 撤回派工 ===
        if (!NdMessageBox::question(this, QStringLiteral("撤回派工"),
                QStringLiteral("将撤回任务组 %1 里「待生产」任务，"
                               "让它们回到未分配状态，之后可重新智能分配。\n"
                               "其它任务组、进行中/已完成/已作废的任务不会受影响。\n确定？")
                .arg(m_taskGroup)))
            return;
        QString err;
        const QList<int> groupPlanIds = dispatchingPlanIds(m_taskGroup).values();
        const int n = DatabaseManager::instance().cutRollbackPlanDispatch(groupPlanIds, &err);
        if (err.isEmpty() && n == 0) {
            NdMessageBox::information(this, QStringLiteral("撤回派工"),
                QStringLiteral("没有待生产的任务可撤回（进行中/已完成的任务不在撤回范围内）。"));
            m_dispatchCommitted = false;
            refreshTasks();
            refreshPlanTable();
            return;
        }
        if (!err.isEmpty() && n == 0) {
            NdMessageBox::information(this, QStringLiteral("撤回失败"),
                err);
            return;
        }
        m_previewTasks.clear();
        m_previewBatchId = 0;
        m_dispatchCommitted = false;
        refreshPlanTable();
        refreshTasks();
        NdMessageBox::information(this, QStringLiteral("撤回成功"),
            QStringLiteral("已撤回 %1 条待生产任务。现在可以点「智能分配」重新派工。").arg(n));
        notifyDispatchChanged(this);
        return;
    }

    // === 确认派工 ===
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
            QStringLiteral("确定把任务组 %1 的 %2 条待确认任务正式派到各机台吗？\n"
                           "派工后将出现在对应机台的任务列表中，其它任务组不受影响。")
            .arg(m_taskGroup).arg(m_previewTasks.size()))) {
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
    m_dispatchCommitted = true;
    refreshPlanTable();
    refreshTasks();
    NdMessageBox::information(this, QStringLiteral("派工完成"),
        QStringLiteral("已确认派工 %1 条任务。按钮已切换为「撤回派工」，需要重派时可点它撤回待生产任务。")
        .arg(assigns.size()));
    notifyDispatchChanged(this);
}

void CutTaskPage::gotoHarnessBatch(int batchId)
{
    if (batchId <= 0 || !m_tabs) return;
    m_selectedHarnessId = batchId;
    m_tabs->setCurrentIndex(1);
    refreshHarnessList();
    refreshHarnessDetail();
}

void CutTaskPage::gotoPlan(int planId)
{
    if (planId <= 0 || !m_tabs || !m_planTable) return;
    m_selectedPlanId = planId;
    m_tabs->setCurrentIndex(2);
    refreshPlanTable();
    for (int r = 0; r < m_planTable->rowCount(); ++r) {
        QTableWidgetItem *it = m_planTable->item(r, 0);
        if (it && it->data(Qt::UserRole).toInt() == planId) {
            m_planTable->selectRow(r);
            break;
        }
    }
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
        m_cmbPlan->addItem(QStringLiteral("全部 %1 组计划").arg(m_taskGroup), 0);
        const QList<CutPlan> plans = DatabaseManager::instance().cutPlans();
        for (const CutPlan &p : plans) {
            if (!p.dispatching) continue;
            if (p.taskGroup != m_taskGroup) continue;   // 只列当前任务组的计划
            m_cmbPlan->addItem(p.name + QStringLiteral("\n") + p.planDate, p.id);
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
    const QSet<int> dispatchingIds = dispatchingPlanIds(m_taskGroup);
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
    // 本页只统计/展示当前任务组、且派工中计划的任务；其它组/历史计划不混入。
    const QSet<int> dispatchingIds = dispatchingPlanIds(m_taskGroup);
    QList<CutTask> tasks;
    for (const CutTask &t : DatabaseManager::instance().cutTasks(
             batchId, machineId, status, nullptr, planId))
        if (dispatchingIds.contains(t.planId)) tasks.append(t);
    // 任务号由数据库层统一生成（计划用日期、旧任务用导入时间），此处不再重算

    const QStringList headers = { QStringLiteral("序号"), QStringLiteral("任务号"),
        QStringLiteral("型号"), QStringLiteral("批次号"), QStringLiteral("原表序号"),
        QStringLiteral("回路"), QStringLiteral("截面"), QStringLiteral("颜色"),
        QStringLiteral("长度"), QStringLiteral("左端子"), QStringLiteral("右端子"),
        QStringLiteral("左压前"), QStringLiteral("右压前"),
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

    // 任务号：正式任务优先用数据库生成的 t.taskNo；没有时（如待分配行）
    // 按「计划日期-计划ID-序号」生成，不同计划不再共享序号导致重复。
    auto taskNo = [](const CutTask &t, int index) {
        if (t.id > 0 && !t.taskNo.isEmpty()) return t.taskNo;
        const QDateTime dt = QDateTime::fromString(t.batchCreatedAt, Qt::ISODate);
        QString stamp = dt.isValid() ? dt.toString(QStringLiteral("yyyyMMddHHmm"))
                                     : QStringLiteral("000000000000");
        if (t.planId > 0 && !t.planDate.isEmpty()) {
            stamp = QString(t.planDate).remove(QLatin1Char('-'))
                  + QLatin1Char('-') + QString::number(t.planId);
        } else if (t.planId > 0) {
            stamp = QStringLiteral("plan") + QString::number(t.planId);
        }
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
                if (c == 13) cell->setFlags(cell->flags() | Qt::ItemIsEditable);
            } else if (rowData.size() > 17) {
                const QString state = rowData.at(16);   // 状态列（17=操作员）
                if (c == 13 && state == QStringLiteral("待生产")) {
                    // 已派工但待生产的任务也允许改派机台
                    cell->setFlags(cell->flags() | Qt::ItemIsEditable);
                } else if (c == 16 && (state == QStringLiteral("待生产")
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
                t.section, t.color, t.wireLength, t.terminalLeft, t.terminalRight,
                t.workLeft, t.workRight,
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
            t.section, t.color, t.wireLength, t.terminalLeft, t.terminalRight,
            t.workLeft, t.workRight,
            machineNames.value(t.machineId), QString::number(t.quantity),
            QString::number(t.doneQty), CutTask::statusText(t.status), t.operName }, 0);
        setRowTip(r, t);
        m_taskTable->item(r, 0)->setData(Qt::UserRole + 1, t.id);
    }
    // 列宽填满表格可视区：所有列一屏显示；文字过长自动换行；彻底禁止横向滚动
    QHeaderView *hh = m_taskTable->horizontalHeader();
    hh->setMinimumSectionSize(48);                     // 全局最小列宽，允许更窄
    // 先设固定宽度（缩小总和让小窗口也能容下）
    const int fixedWidths[] = { 44, 120, 84, 64, 52, 54, 50, 48, 56, 70, 70, 88, 88, 64, 48, 48, 64, 64 };
    for (int c = 0; c < headers.size(); ++c) {
        m_taskTable->setColumnWidth(c, fixedWidths[c]);
        // Stretch 列：型号(2)、左端子(9)、右端子(10)、左压前(11)、右压前(12) 吸收剩余空间
        if (c == 2 || c == 9 || c == 10 || c == 11 || c == 12)
            hh->setSectionResizeMode(c, QHeaderView::Stretch);
        else
            hh->setSectionResizeMode(c, QHeaderView::Fixed);
    }
    hh->setStretchLastSection(true);  // 最后一列也自动拉伸填充
    // 行高统一加高，配合 setWordWrap 让长内容折行显示
    for (int r = 0; r < m_taskTable->rowCount(); ++r)
        m_taskTable->setRowHeight(r, 84);
    m_taskTable->horizontalScrollBar()->setValue(0);

    // 左下角统计：全机台 → 各机台分布；选特定机台 → 只显示该机能任务
    const bool allMachines = (machineId <= 0);
    QHash<int, int> machineTaskCount;
    QHash<int, int> machineDoneCount;
    QSet<QString> wireKeys;   // 线材去重键：section|color
    int otherId = 0;
    for (const CutMachine &m : machines) {
        if (m.code == QLatin1String("OTHER") || m.name == QStringLiteral("其他")) otherId = m.id;
    }
    for (const CutTask &t : tasks) {
        int mid = t.machineId > 0 ? t.machineId : otherId;
        machineTaskCount[mid] += 1;
        if (t.status == 3) machineDoneCount[mid] += 1;
        wireKeys.insert(t.section + QLatin1Char('|') + t.color);
    }
    for (const CutTask &t : visiblePreviews)
        wireKeys.insert(t.section + QLatin1Char('|') + t.color);

    QString info;
    if (tasks.isEmpty()) {
        info = previewCount > 0
            ? QStringLiteral("当前筛选无派工中任务；预览 %1 条待确认分配").arg(previewCount)
            : QStringLiteral("当前筛选暂无派工中任务");
    } else if (allMachines) {
        info = QStringLiteral("总计任务 %1 条，已完成 %2 条")
            .arg(tasks.size()).arg(done);
        QStringList dist;
        for (const CutMachine &m : machines) {
            if (!machineTaskCount.contains(m.id)) continue;
            dist << QStringLiteral("%1 %2条（已完成%3）")
                .arg(m.name).arg(machineTaskCount[m.id]).arg(machineDoneCount.value(m.id, 0));
        }
        if (machineTaskCount.contains(0)) {
            dist << QStringLiteral("未分配 %1条").arg(machineTaskCount[0]);
        }
        info += QStringLiteral("；%1").arg(dist.join(QStringLiteral("、")));
    } else {
        // 选特定机台：显示该机能情况
        const int mc = machineTaskCount.value(machineId, 0);
        const int md = machineDoneCount.value(machineId, 0);
        info = QStringLiteral("%1 任务 %2 条，已完成 %3 条")
            .arg(machineNames.value(machineId))
            .arg(mc).arg(md);
    }
    if (previewCount > 0)
        info += QStringLiteral("；另有 %1 条待确认分配").arg(previewCount);

    // 预览分布只统计当前筛选下真正显示的行
    if (!visiblePreviews.isEmpty()) {
        QHash<int, int> load;
        for (const CutTask &t : visiblePreviews) ++load[t.machineId];
        if (otherId > 0 && load.contains(0)) {
            load[otherId] += load.value(0);
            load.remove(0);
        }
        QList<int> order;
        for (const CutMachine &m : machines) {
            if (m.id != otherId) order << m.id;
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
    if (!wireKeys.isEmpty())
        info += QStringLiteral("；线材 %1 条").arg(wireKeys.size());
    m_lblTaskInfo->setText(info);

    // 按钮状态机：只看当前任务组的待生产任务，撤回到 0 后能正确恢复「确认派工」
    bool hasPendingDispatched = false;
    for (const CutTask &t : tasks) {
        if (dispatchingIds.contains(t.planId) && t.id > 0 && t.status == 1) {
            hasPendingDispatched = true;
            break;
        }
    }
    m_dispatchCommitted = hasPendingDispatched;

    // 已确认派工后禁止再智能分配；撤回派工后自动恢复可用
    m_btnAutoDispatch->setEnabled(m_ruleEditable && !m_dispatchCommitted);
    if (m_dispatchCommitted) {
        m_btnCommit->setText(QStringLiteral("撤回派工"));
        m_btnCommit->setToolTip(QStringLiteral("撤回任务组 %1 里的「待生产」任务，让它们回到未分配状态，之后可重新智能分配。其它组、进行中/已完成不动。").arg(m_taskGroup));
        m_btnCommit->setObjectName(QStringLiteral("btnDanger"));
        m_btnCommit->setEnabled(m_ruleEditable);
        // 强制样式刷新
        m_btnCommit->style()->unpolish(m_btnCommit);
        m_btnCommit->style()->polish(m_btnCommit);
    } else {
        m_btnCommit->setText(QStringLiteral("确认派工"));
        m_btnCommit->setToolTip(QStringLiteral("把表格中待确认的预览任务正式派到各机台"));
        m_btnCommit->setObjectName(QStringLiteral("btnEntry"));
        m_btnCommit->setEnabled(m_ruleEditable && !m_previewTasks.isEmpty());
        m_btnCommit->style()->unpolish(m_btnCommit);
        m_btnCommit->style()->polish(m_btnCommit);
    }
}

// 预览行的机台格被用户修改：校验机台并写回 m_previewTasks
void CutTaskPage::onTaskCellChanged(int row, int column)
{
    if (column != 13 || row < 0 || row >= m_taskTable->rowCount()) return;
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
    if (column != 16 || row < 0 || row >= m_taskTable->rowCount()) return;
    QTableWidgetItem *idCell = m_taskTable->item(row, 0);
    QTableWidgetItem *stateCell = m_taskTable->item(row, column);
    if (!idCell || !stateCell) return;
    const int taskId = idCell->data(Qt::UserRole + 1).toInt();
    if (taskId <= 0) return;   // 预览行的状态不允许手动改

    const QString newState = stateCell->text().trimmed();
    if (newState == QStringLiteral("待生产")) {
        // 进行中/已完成 → 待生产：回退后机台端可重新开工
        if (!m_ruleEditable) {
            NdMessageBox::information(this, QStringLiteral("回退待生产"),
                QStringLiteral("请先登录，再把任务回退为待生产。"));
            refreshTasks();
            return;
        }
        if (!NdMessageBox::question(this, QStringLiteral("回退待生产"),
                QStringLiteral("确定把该任务从「进行中/已完成」回退为「待生产」吗？\n完成数量将清零，机台端需刷新后重新开工。"))) {
            refreshTasks();
            return;
        }
        QString err;
        if (!DatabaseManager::instance().cutReopenTask(taskId, &err)) {
            NdMessageBox::information(this, QStringLiteral("回退失败"),
                err.isEmpty() ? QStringLiteral("回退待生产失败，只有进行中或已完成任务可以回退。") : err);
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

void CutTaskPage::onTaskContextMenu(const QPoint &pos)
{
    // 取选中行（支持 Ctrl+点击多选）
    QSet<int> rows;
    for (QModelIndex &idx : m_taskTable->selectionModel()->selectedRows())
        rows.insert(idx.row());
    if (rows.isEmpty()) {
        const QModelIndex idx = m_taskTable->indexAt(pos);
        if (idx.isValid()) rows.insert(idx.row());
    }
    if (rows.isEmpty()) return;

    // 收集行信息：正式任务（taskId>0）+ 待确认预览行（previewIdx>0）都支持批量改机台
    struct RowInfo { int row; int taskId; int previewIdx; int machineId; QString state; };
    QList<RowInfo> infos;
    int dbCount = 0, previewCount = 0;
    for (int r : rows) {
        QTableWidgetItem *head = m_taskTable->item(r, 0);
        if (!head) continue;
        const int tid = head->data(Qt::UserRole + 1).toInt();
        const int pidx = head->data(Qt::UserRole).toInt();
        if (tid <= 0 && pidx <= 0) continue;
        const int mid = m_taskTable->item(r, 13) ? m_taskTable->item(r, 13)->data(Qt::UserRole).toInt() : 0;
        const QString st = m_taskTable->item(r, 16) ? m_taskTable->item(r, 16)->text() : QString();
        infos.append({r, tid, pidx, mid, st});
        if (tid > 0) ++dbCount; else ++previewCount;
    }
    if (infos.isEmpty()) return;

    const QList<CutMachine> machines = DatabaseManager::instance().cutMachines();
    const int col = m_taskTable->columnAt(pos.x());
    QMenu menu(m_taskTable);
    menu.setStyleSheet(QStringLiteral(
        "QMenu{background:#22293C;border:1px solid #3A4256;border-radius:6px;color:#E8EDF5;padding:4px 0;}"
        "QMenu::item{padding:6px 18px;}"
        "QMenu::item:selected{background:#2A3F5F;}"));

    // 菜单一：批量改派机台（所有行都支持）
    QMenu *mMachine = menu.addMenu(QStringLiteral("批量改派机台（%1 条）").arg(infos.size()));
    for (const CutMachine &m : machines) {
        QAction *a = mMachine->addAction(m.name);
        a->setData(m.id);
    }

    // 菜单二：批量改状态（仅对已派工的正式任务有效）
    QMenu *mState = nullptr;
    if (dbCount > 0) {
        mState = menu.addMenu(QStringLiteral("批量改状态（%1 条正式任务）").arg(dbCount));
        if (m_ruleEditable) {
            QAction *a1 = mState->addAction(QStringLiteral("→ 已完成"));
            a1->setData(QStringLiteral("done"));
            QAction *a2 = mState->addAction(QStringLiteral("→ 待生产（回退，完成数量清零）"));
            a2->setData(QStringLiteral("pending"));
        } else {
            mState->addAction(QStringLiteral("（请先登录再批量改状态）"))->setEnabled(false);
        }
    }

    // 右击机台列默认高亮改派菜单
    if (col == 13) mMachine->setActiveAction(mMachine->actions().first());

    QAction *chosen = menu.exec(m_taskTable->mapToGlobal(pos));
    if (!chosen) return;

    QString err;
    if (chosen->data().canConvert<int>()) {
        // 批量改派：预览行直接改 m_previewTasks，正式任务走 DB
        const int newMid = chosen->data().toInt();
        int dbOk = 0, dbFail = 0, previewOk = 0;
        for (const RowInfo &x : infos) {
            if (x.previewIdx > 0) {
                if (x.previewIdx - 1 >= 0 && x.previewIdx - 1 < m_previewTasks.size()) {
                    m_previewTasks[x.previewIdx - 1].machineId = newMid;
                    ++previewOk;
                }
            } else if (x.taskId > 0) {
                QString e;
                if (DatabaseManager::instance().cutRetask(x.taskId, newMid, &e)) ++dbOk;
                else { ++dbFail; if (err.isEmpty()) err = e; }
            }
        }
        refreshTasks();
        QStringList parts;
        if (previewOk > 0) parts << QStringLiteral("预览 %1 条").arg(previewOk);
        if (dbOk > 0) parts << QStringLiteral("正式 %1 条").arg(dbOk);
        if (dbFail > 0) {
            NdMessageBox::information(this, QStringLiteral("部分失败"),
                QStringLiteral("成功 %1，失败 %2 条：%3").arg(parts.join(QStringLiteral("、"))).arg(dbFail).arg(err));
        } else {
            NdMessageBox::information(this, QStringLiteral("批量改派完成"),
                QStringLiteral("已将 %1 改派到 %2。").arg(parts.join(QStringLiteral("、"))).arg(chosen->text()));
            notifyDispatchChanged(this);
        }
    } else if (chosen->data().toString() == QLatin1String("done")) {
        // 批量改已完成（仅正式任务）
        int ok = 0, fail = 0;
        for (const RowInfo &x : infos) {
            if (x.taskId <= 0) continue;   // 预览行跳过
            if (x.state == QStringLiteral("已完成")) { ++ok; continue; }
            QString e;
            int qty = 1;
            QTableWidgetItem *qtyCell = m_taskTable->item(x.row, 14);
            if (qtyCell) { bool ok2 = false; const int n = qtyCell->text().toInt(&ok2); if (ok2 && n > 0) qty = n; }
            if (DatabaseManager::instance().cutFinishTask(x.taskId, qty, m_currentUser, &e)) ++ok;
            else { ++fail; if (err.isEmpty()) err = e; }
        }
        refreshTasks();
        if (fail == 0) {
            NdMessageBox::information(this, QStringLiteral("批量标记完成"),
                QStringLiteral("已将 %1 条正式任务标记为已完成。").arg(ok));
            notifyDispatchChanged(this);
        } else {
            NdMessageBox::information(this, QStringLiteral("部分失败"),
                QStringLiteral("成功 %1 条，失败 %2 条：%3").arg(ok).arg(fail).arg(err));
        }
    } else if (chosen->data().toString() == QLatin1String("pending")) {
        // 批量回退待生产（进行中/已完成的正式任务）
        int ok = 0, fail = 0, skipped = 0;
        for (const RowInfo &x : infos) {
            if (x.taskId <= 0) continue;   // 预览行跳过
            if (x.state != QStringLiteral("进行中") && x.state != QStringLiteral("已完成")) { ++skipped; continue; }
            QString e;
            if (DatabaseManager::instance().cutReopenTask(x.taskId, &e)) ++ok;
            else { ++fail; if (err.isEmpty()) err = e; }
        }
        refreshTasks();
        if (fail == 0) {
            NdMessageBox::information(this, QStringLiteral("批量回退待生产"),
                QStringLiteral("已将 %1 条进行中/已完成任务回退为待生产。").arg(ok)
                + (skipped > 0 ? QStringLiteral("（%1 条当前不是进行中/已完成，已跳过）").arg(skipped) : QString()));
            notifyDispatchChanged(this);
        } else {
            NdMessageBox::information(this, QStringLiteral("部分失败"),
                QStringLiteral("成功 %1 条，失败 %2 条：%3").arg(ok).arg(fail).arg(err));
        }
    }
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
        // 线束ID显示连续序号（与「计划ID」一致）：删除后刷新自动重排 1..N，
        // 真实数据库 id 存 UserRole 供创建计划/删除使用，tooltip 里保留便于核对。
        const int displayId = batches.size() - r;   // batches 按 id 倒序，最新序号最大
        QTableWidgetItem *idItem = centeredItem(QString::number(displayId));
        idItem->setData(Qt::UserRole, b.id);
        idItem->setFlags(idItem->flags() & ~Qt::ItemIsEditable);
        idItem->setToolTip(QStringLiteral("数据库线束ID：%1（显示序号随删除自动重排）").arg(b.id));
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
// 只有非派工中的计划允许删除；派工中计划必须先取消派工中。
void CutTaskPage::updatePlanDeleteButton()
{
    if (!m_btnPlanDelete) return;
    bool canDelete = false;
    if (m_selectedPlanId > 0) {
        for (const CutPlan &p : m_plans) {
            if (p.id == m_selectedPlanId) {
                canDelete = !p.dispatching;
                break;
            }
        }
    }
    m_btnPlanDelete->setEnabled(m_ruleEditable && canDelete);
    m_btnPlanDelete->setToolTip(canDelete
        ? QStringLiteral("删除选中的非派工中计划")
        : QStringLiteral("派工中的计划不能删除，请先取消派工中"));
}

void CutTaskPage::refreshPlanTable()
{
    m_plans = DatabaseManager::instance().cutPlans();
    const QStringList headers = { QStringLiteral("计划ID"), QStringLiteral("计划号"),
        QStringLiteral("型号"),
        QStringLiteral("计划日期"), QStringLiteral("派工中"), QStringLiteral("任务组"),
        QStringLiteral("明细数"), QStringLiteral("已派工数"), QStringLiteral("每条数量"),
        QStringLiteral("创建人"), QStringLiteral("创建时间") };
    const int qtyCol = 8;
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
        // 计划号 = 计划日期(yyyyMMdd) + 真实计划ID，与任务号「计划号-原表序号」保持一致
        const QString planNo = p.planDate.isEmpty()
            ? QStringLiteral("计划%1").arg(p.id)
            : QString(p.planDate).remove(QLatin1Char('-'))
                  + QLatin1Char('-') + QString::number(p.id);
        const QStringList row = { QString(), planNo, p.name, p.planDate,
            p.dispatching ? QStringLiteral("是") : QStringLiteral("否"),
            p.dispatching ? p.taskGroup : QStringLiteral("—"),
            QString::number(p.totalRows), QString::number(p.taskCount),
            QString::number(p.quantity), p.creator, p.createdAt };
        for (int c = 1; c < row.size(); ++c) {
            QTableWidgetItem *it = centeredItem(row.at(c));
            if (c == 1) {
                it->setToolTip(QStringLiteral("任务号 = 计划号-原表序号，如 %1-12").arg(planNo));
            }
            if (c == 4 && p.dispatching) it->setForeground(QColor(QStringLiteral("#5FD08A")));
            if (c == 5 && p.dispatching) {
                it->setFlags(it->flags() | Qt::ItemIsEditable);
                it->setForeground(QColor(QStringLiteral("#7FB6F5")));
                it->setToolTip(QStringLiteral("双击下拉更换该计划所属任务组"));
            } else if (c == qtyCol) {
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
    // 列宽填满窗口：型号(2)、创建时间(10) 吸收剩余空间，其余按内容定宽
    QHeaderView *hh = m_planTable->horizontalHeader();
    hh->setMinimumSectionSize(60);
    const int fixedWidths[] = { 70, 110, 0, 100, 70, 70, 70, 80, 80, 80, 0 };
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
            for (int c : {1, 2, 3}) {   // 计划号 / 型号 / 计划日期
                QTableWidgetItem *it = m_planTable->item(r, c);
                if (it && it->text().contains(kw, Qt::CaseInsensitive)) { show = true; break; }
            }
        }
        m_planTable->setRowHidden(r, !show);
    }
    m_lblPlanInfo->setText(QStringLiteral("共 %1 个计划，%2 个派工中（双击「每条数量」可修改）")
                           .arg(m_plans.size()).arg(dispatchingCount));
    updatePlanDeleteButton();
}

void CutTaskPage::onPlanSearch()
{
    refreshPlanTable();
}

void CutTaskPage::onPlanCellChanged(int row, int column)
{
    const int qtyCol = 8;
    const int groupCol = 5;
    if (row < 0) return;
    QTableWidgetItem *idItem = m_planTable->item(row, 0);
    if (!idItem) return;
    const int planId = idItem->data(Qt::UserRole).toInt();
    if (planId <= 0) return;

    // 任务组下拉改组
    if (column == groupCol) {
        QTableWidgetItem *groupItem = m_planTable->item(row, groupCol);
        const QString g = groupItem ? groupItem->text().trimmed().toUpper() : QString();
        if (!QStringLiteral("ABCD").contains(g)) { refreshPlanTable(); return; }
        for (const CutPlan &p : m_plans)
            if (p.id == planId && p.taskGroup == g) return;   // 值没变
        QString err;
        if (!DatabaseManager::instance().cutSetPlanGroup(planId, g, &err)) {
            NdMessageBox::information(this, QStringLiteral("调整任务组失败"),
                err.isEmpty() ? QStringLiteral("调整任务组失败。") : err);
            refreshPlanTable();
            return;
        }
        refreshPlanTable();
        refreshBatches();
        refreshTasks();
        return;
    }
    if (column != qtyCol) return;
    QTableWidgetItem *qtyItem = m_planTable->item(row, qtyCol);
    if (!qtyItem) return;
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
    updatePlanDeleteButton();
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
    // 同一线束同一天只能建一个计划：先给出明确提示，避免建出重复任务副本
    for (const CutPlan &p : DatabaseManager::instance().cutPlans()) {
        if (p.harnessId != harnessId || p.planDate != dateStr) continue;
        NdMessageBox::information(this, QStringLiteral("不能重复创建计划"),
            QStringLiteral("该线束在 %1 已有计划：\n"
                           "明细 %2 条，每条数量 %3，创建于 %4。\n\n"
                           "同一天同一线束只能有一个计划；如需调整数量，"
                           "请在上方「生产计划」列表双击该计划的「每条数量」修改。")
                .arg(p.planDate).arg(p.totalRows).arg(p.quantity).arg(p.createdAt));
        return;
    }
    QString err;
    if (DatabaseManager::instance().cutCreatePlan(harnessId, dateStr, m_currentUser, &err, qty) <= 0) {
        NdMessageBox::information(this, QStringLiteral("创建失败"),
            err.isEmpty() ? QStringLiteral("创建计划失败。") : err);
        return;
    }
    refreshPlanTable();
    refreshBatches();
    refreshTasks();
}

void CutTaskPage::onDeleteBatch()
{
    const int row = m_batchTable->currentRow();
    if (row < 0 || !m_batchTable->item(row, 0)) {
        NdMessageBox::information(this, QStringLiteral("线束管理"),
            QStringLiteral("请先在下方列表中选中要删除的线束。"));
        return;
    }
    // 第 0 列现在显示的是连续序号，不是真实 ID；只能从 UserRole 取，
    // 不能退回读列文本，否则会删错线束。
    const int batchId = m_batchTable->item(row, 0)->data(Qt::UserRole).toInt();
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
    // Tab 顺序：0 下线表导入 / 1 已导入线束 / 2 生产计划 / 3 任务与派工
    //           4 派单规则 / 5 历史计划 / 6 任务查询 / 7 线束压接
    // 只有切到新页才查数据，避免进下线任务页时多发 HTTP 拖慢界面
    if (index == 1) {
        refreshHarnessList();
        refreshHarnessDetail();
    } else if (index == 2) {
        refreshPlanTable();
    } else if (index == 5) {
        refreshHistoryPlanList();
        refreshHistoryDetail();
    } else if (index == 6) {
        refreshWorkload();
    } else if (index == 7) {
        refreshCrimpList();
    }
}

// ==================== 任务查询：工作量统计 ====================
void CutTaskPage::onWorkloadSearch()
{
    refreshWorkload();
}

void CutTaskPage::refreshWorkload()
{
    if (!m_workloadTable) return;
    if (m_workloadStart && m_workloadEnd && m_workloadStart->date() > m_workloadEnd->date()) {
        NdMessageBox::information(this, QStringLiteral("任务查询"),
                                  QStringLiteral("开始日期不能晚于结束日期。"));
        return;
    }
    const QString start = m_workloadStart
        ? m_workloadStart->date().toString(QStringLiteral("yyyy-MM-dd")) : QString();
    const QString end = m_workloadEnd
        ? m_workloadEnd->date().toString(QStringLiteral("yyyy-MM-dd")) : QString();
    const bool byOperator = m_rbWorkloadOperator && m_rbWorkloadOperator->isChecked();

    QString err;
    const QList<CutWorkloadRow> rows =
        DatabaseManager::instance().cutWorkload(start, end, byOperator, &err);
    if (!err.isEmpty())
        NdMessageBox::warning(this, QStringLiteral("任务查询"), err);

    const QStringList headers = { QStringLiteral("机台 / 操作员"), QStringLiteral("线材种类"),
                                  QStringLiteral("回路总数"), QStringLiteral("下线总长(m)") };
    m_workloadTable->clear();
    m_workloadTable->setRowCount(0);
    setCenteredHeaders(m_workloadTable, headers);
    m_workloadTable->setRowCount(rows.size());
    int kinds = 0, circuits = 0;
    double total = 0;
    for (int r = 0; r < rows.size(); ++r) {
        const CutWorkloadRow &w = rows.at(r);
        m_workloadTable->setItem(r, 0, centeredItem(w.name));
        m_workloadTable->setItem(r, 1, centeredItem(QString::number(w.wireKinds)));
        m_workloadTable->setItem(r, 2, centeredItem(QString::number(w.circuitCount)));
        m_workloadTable->setItem(r, 3, centeredItem(QString::number(w.totalLength, 'f', 1)));
        kinds += w.wireKinds;
        circuits += w.circuitCount;
        total += w.totalLength;
    }
    QHeaderView *hh = m_workloadTable->horizontalHeader();
    hh->setMinimumSectionSize(80);
    m_workloadTable->setColumnWidth(0, 240);
    m_workloadTable->setColumnWidth(1, 110);
    m_workloadTable->setColumnWidth(2, 110);
    m_workloadTable->setColumnWidth(3, 140);
    for (int c = 0; c < headers.size(); ++c)
        hh->setSectionResizeMode(c, c == 0 ? QHeaderView::Stretch : QHeaderView::Fixed);
    if (m_lblWorkloadInfo) {
        m_lblWorkloadInfo->setText(QStringLiteral("共 %1 条统计 · 线材 %2 种 · 回路 %3 条 · 总长 %4 m")
            .arg(rows.size()).arg(kinds).arg(circuits).arg(QString::number(total, 'f', 1)));
    }
}

// ==================== 线束压接：压接图上传与管理 ====================
void CutTaskPage::onCrimpPickPdf()
{
    const QString path = QFileDialog::getOpenFileName(this,
        QStringLiteral("选择压接图"), QString(),
        QStringLiteral("PDF 文件 (*.pdf);;所有文件 (*.*)"));
    if (path.isEmpty()) return;
    m_crimpPdfPath = path;
    if (m_lblCrimpFile) m_lblCrimpFile->setText(QFileInfo(path).fileName());
}

void CutTaskPage::onCrimpUpload()
{
    if (m_currentUser.isEmpty()) {
        NdMessageBox::information(this, QStringLiteral("线束压接"),
                                  QStringLiteral("请先登录后再上传压接图。"));
        return;
    }
    const QString model = m_cmbCrimpModel ? m_cmbCrimpModel->currentText().trimmed() : QString();
    if (model.isEmpty() || model == QStringLiteral("全部型号")) {
        NdMessageBox::information(this, QStringLiteral("线束压接"),
                                  QStringLiteral("请选择或输入压接图对应的线束型号。"));
        return;
    }
    if (m_crimpPdfPath.isEmpty()) {
        NdMessageBox::information(this, QStringLiteral("线束压接"),
                                  QStringLiteral("请先选择要上传的 PDF 文件。"));
        return;
    }
    QFile f(m_crimpPdfPath);
    if (!f.open(QIODevice::ReadOnly)) {
        NdMessageBox::warning(this, QStringLiteral("线束压接"),
                              QStringLiteral("无法读取选中的 PDF 文件。"));
        return;
    }
    const QByteArray data = f.readAll();
    f.close();
    QString err;
    const int id = DatabaseManager::instance().cutSaveCrimpDrawing(
        model, QFileInfo(m_crimpPdfPath).fileName(), data, &err);
    if (id < 0) {
        NdMessageBox::warning(this, QStringLiteral("线束压接"),
            err.isEmpty() ? QStringLiteral("上传压接图失败。") : err);
        return;
    }
    m_crimpPdfPath.clear();
    if (m_lblCrimpFile) m_lblCrimpFile->setText(QStringLiteral("未选择文件"));
    refreshCrimpList();
    NdMessageBox::information(this, QStringLiteral("线束压接"), QStringLiteral("压接图已上传。"));
}

void CutTaskPage::onCrimpDelete()
{
    if (!m_crimpTable || m_crimpTable->currentRow() < 0) {
        NdMessageBox::information(this, QStringLiteral("线束压接"),
                                  QStringLiteral("请先选中要删除的压接图。"));
        return;
    }
    QTableWidgetItem *it = m_crimpTable->item(m_crimpTable->currentRow(), 0);
    const int id = it ? it->data(Qt::UserRole).toInt() : 0;
    if (id <= 0) return;
    if (!NdMessageBox::question(this, QStringLiteral("线束压接"),
                                QStringLiteral("确认删除选中的压接图？"), true))
        return;
    QString err;
    if (!DatabaseManager::instance().cutDeleteCrimpDrawing(id, &err)) {
        NdMessageBox::warning(this, QStringLiteral("线束压接"),
            err.isEmpty() ? QStringLiteral("删除压接图失败。") : err);
        return;
    }
    refreshCrimpList();
}

void CutTaskPage::refreshCrimpList()
{
    if (!m_crimpTable) return;

    // 型号下拉：已导入线束型号 + 已有压接图型号；可编辑，支持直接输入新型号
    if (m_cmbCrimpModel) {
        const QString current = m_cmbCrimpModel->currentText();
        QStringList models;
        for (const CutBatch &b : DatabaseManager::instance().cutBatches())
            if (!b.name.isEmpty() && !models.contains(b.name)) models << b.name;
        QString err;
        for (const CrimpDrawing &d : DatabaseManager::instance().cutCrimpDrawings(QString(), &err))
            if (!d.model.isEmpty() && !models.contains(d.model)) models << d.model;
        m_cmbCrimpModel->clear();
        m_cmbCrimpModel->addItem(QStringLiteral("全部型号"));
        m_cmbCrimpModel->addItems(models);
        if (!current.isEmpty()) m_cmbCrimpModel->setCurrentText(current);
    }

    const QString model = m_cmbCrimpModel ? m_cmbCrimpModel->currentText().trimmed() : QString();
    const QString filter = (model.isEmpty() || model == QStringLiteral("全部型号")) ? QString() : model;
    QString err;
    const QList<CrimpDrawing> list = DatabaseManager::instance().cutCrimpDrawings(filter, &err);
    if (!err.isEmpty())
        NdMessageBox::warning(this, QStringLiteral("线束压接"), err);

    const QStringList headers = { QStringLiteral("线束型号"), QStringLiteral("文件名"),
                                  QStringLiteral("上传时间"), QStringLiteral("操作") };
    m_crimpTable->clear();
    m_crimpTable->setRowCount(0);
    setCenteredHeaders(m_crimpTable, headers);
    m_crimpTable->setRowCount(list.size());
    for (int r = 0; r < list.size(); ++r) {
        const CrimpDrawing &d = list.at(r);
        QTableWidgetItem *name = centeredItem(d.model);
        name->setData(Qt::UserRole, d.id);
        m_crimpTable->setItem(r, 0, name);
        m_crimpTable->setItem(r, 1, centeredItem(d.fileName));
        m_crimpTable->setItem(r, 2, centeredItem(d.uploadedAt));
        m_crimpTable->setItem(r, 3, centeredItem(QStringLiteral("删除")));
    }
    QHeaderView *hh = m_crimpTable->horizontalHeader();
    hh->setMinimumSectionSize(70);
    m_crimpTable->setColumnWidth(0, 300);
    m_crimpTable->setColumnWidth(1, 280);
    m_crimpTable->setColumnWidth(2, 170);
    m_crimpTable->setColumnWidth(3, 80);
    for (int c = 0; c < headers.size(); ++c)
        hh->setSectionResizeMode(c, c == 0 || c == 1 ? QHeaderView::Stretch : QHeaderView::Fixed);
    if (m_lblCrimpInfo)
        m_lblCrimpInfo->setText(QStringLiteral("共 %1 个压接图").arg(list.size()));
    if (m_btnCrimpUpload) m_btnCrimpUpload->setEnabled(!m_currentUser.isEmpty());
    if (m_btnCrimpDelete) m_btnCrimpDelete->setEnabled(!m_currentUser.isEmpty() && list.size() > 0);
}

void CutTaskPage::refreshHarnessList()
{
    refreshBatchTable();
    if (!m_batchTable) return;

    int selectRow = -1;
    for (int r = 0; r < m_batchTable->rowCount(); ++r) {
        QTableWidgetItem *it = m_batchTable->item(r, 0);
        if (it && it->data(Qt::UserRole).toInt() == m_selectedHarnessId
            && !m_batchTable->isRowHidden(r)) { selectRow = r; break; }
    }
    if (selectRow < 0) {
        for (int r = 0; r < m_batchTable->rowCount(); ++r) {
            if (!m_batchTable->isRowHidden(r)) { selectRow = r; break; }
        }
    }
    if (selectRow >= 0) {
        m_batchTable->selectRow(selectRow);
        m_selectedHarnessId = m_batchTable->item(selectRow, 0)->data(Qt::UserRole).toInt();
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
    if (!err.isEmpty() && m_lblBatchInfo)
        m_lblBatchInfo->setText(m_lblBatchInfo->text()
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
    if (row < 0 || !m_batchTable || !m_batchTable->item(row, 0)) return;
    const int id = m_batchTable->item(row, 0)->data(Qt::UserRole).toInt();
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
    // 重填期间 setItem/setData 会触发 cellChanged，必须屏蔽，否则会被当成用户改状态弹窗
    m_fillingHistoryDetail = true;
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
        m_fillingHistoryDetail = false;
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
    const bool hasTasks = !tasks.isEmpty();
    // 只有派工任务视图允许改状态；未派工显示的是线束明细，保持只读
    m_historyDetailTable->setEditTriggers(hasTasks
        ? (QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed)
        : QAbstractItemView::NoEditTriggers);
    m_historyDetailTable->setRowCount(rows.size());
    for (int r = 0; r < rows.size(); ++r) {
        const QStringList &row = rows.at(r);
        for (int c = 0; c < row.size() && c < headers.size(); ++c) {
            QTableWidgetItem *cell = centeredItem(row.at(c));
            cell->setFlags(cell->flags() & ~Qt::ItemIsEditable);
            m_historyDetailTable->setItem(r, c, cell);
        }
        if (hasTasks) {
            const CutTask &t = tasks.at(r);
            if (QTableWidgetItem *idCell = m_historyDetailTable->item(r, 0))
                idCell->setData(Qt::UserRole + 1, t.id);
            const QString state = row.value(10);
            if (t.id > 0 && (state == QStringLiteral("待生产")
                             || state == QStringLiteral("进行中")
                             || state == QStringLiteral("已完成"))) {
                if (QTableWidgetItem *st = m_historyDetailTable->item(r, 10))
                    st->setFlags(st->flags() | Qt::ItemIsEditable);
            }
        }
        m_historyDetailTable->setRowHeight(r, 40);
    }
    QHeaderView *hh = m_historyDetailTable->horizontalHeader();
    hh->setMinimumSectionSize(50);
    for (int c = 0; c < headers.size(); ++c)
        hh->setSectionResizeMode(c, QHeaderView::Stretch);
    m_fillingHistoryDetail = false;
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

// 历史计划里的派工任务：双击状态列，行为与「任务与派工」页一致
// （已完成可直接标记；已完成的也可回退为待生产，完成数量清零）
void CutTaskPage::onHistoryTaskStatusChanged(int row, int column)
{
    if (m_fillingHistoryDetail) return;   // 刷新表格时的程序化改动，不是用户操作
    if (column != 10 || row < 0 || row >= m_historyDetailTable->rowCount()) return;
    QTableWidgetItem *idCell = m_historyDetailTable->item(row, 0);
    QTableWidgetItem *stateCell = m_historyDetailTable->item(row, column);
    if (!idCell || !stateCell) return;
    const int taskId = idCell->data(Qt::UserRole + 1).toInt();
    if (taskId <= 0) return;   // 未派工（线束明细）行不允许改

    const QString newState = stateCell->text().trimmed();
    if (newState == QStringLiteral("待生产")) {
        if (!m_ruleEditable) {
            NdMessageBox::information(this, QStringLiteral("回退待生产"),
                QStringLiteral("请先登录，再把任务回退为待生产。"));
            refreshHistoryDetail();
            return;
        }
        if (!NdMessageBox::question(this, QStringLiteral("回退待生产"),
                QStringLiteral("确定把该任务从「进行中/已完成」回退为「待生产」吗？\n完成数量将清零，机台端需刷新后重新开工。"))) {
            refreshHistoryDetail();
            return;
        }
        QString err;
        if (!DatabaseManager::instance().cutReopenTask(taskId, &err)) {
            NdMessageBox::information(this, QStringLiteral("回退失败"),
                err.isEmpty() ? QStringLiteral("回退待生产失败，只有进行中或已完成任务可以回退。") : err);
            refreshHistoryDetail();
            return;
        }
        refreshHistoryPlanList();
        refreshHistoryDetail();
        return;
    }
    if (newState != QStringLiteral("已完成")) {
        refreshHistoryDetail();   // 其它值按数据库原值恢复
        return;
    }
    if (!m_ruleEditable) {
        NdMessageBox::information(this, QStringLiteral("状态修订"),
            QStringLiteral("请先登录，再进行状态修订。"));
        refreshHistoryDetail();
        return;
    }
    if (!NdMessageBox::question(this, QStringLiteral("状态修订"),
            QStringLiteral("历史计划中，下线机操作员可能只点了「开始」而没有点「已完成」，任务会停留在「进行中」。\n"
                           "这里仅作管理人员的状态修订：确定把该任务修订为「已完成」吗？"))) {
        refreshHistoryDetail();
        return;
    }
    QTableWidgetItem *qtyCell = m_historyDetailTable->item(row, 8);   // 数量列
    int qty = qtyCell ? qtyCell->text().toInt() : 1;
    if (qty <= 0) qty = 1;
    QString err;
    if (!DatabaseManager::instance().cutFinishTask(taskId, qty, m_currentUser, &err)) {
        NdMessageBox::information(this, QStringLiteral("操作失败"),
            err.isEmpty() ? QStringLiteral("标记任务完成失败。") : err);
        refreshHistoryDetail();
        return;
    }
    refreshHistoryPlanList();
    refreshHistoryDetail();
}
