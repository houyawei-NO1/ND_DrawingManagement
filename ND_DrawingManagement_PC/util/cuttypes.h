#ifndef CUTTYPES_H
#define CUTTYPES_H

#include <QString>
#include <QStringList>
#include <QJsonObject>
#include <QRegularExpression>
#include <QtGlobal>

// 下线表明细：字段对应实际生产 Excel「下线表」一行。
// 序号=seq（A列），回路编号=circuit（B列），其余依次。
struct CutItem
{
    int id = 0;
    int batchId = 0;
    int seq = 0;              // 序号（A列）
    QString circuit;          // 回路编号
    QString material;         // 导线材质
    QString section;          // 横截面积
    QString color;            // 颜色
    QString wireLength;       // 长度
    QString stripLeft;        // 左剥皮
    QString stripRight;       // 右剥皮
    QString terminalLeft;     // 左端子
    QString terminalRight;    // 右端子
    QString workLeft;         // 左压前作业
    QString workRight;        // 右压前作业

    QJsonObject toJson() const
    {
        QJsonObject o;
        o[QStringLiteral("id")] = id;
        o[QStringLiteral("batchId")] = batchId;
        o[QStringLiteral("seq")] = seq;
        o[QStringLiteral("circuit")] = circuit;
        o[QStringLiteral("material")] = material;
        o[QStringLiteral("section")] = section;
        o[QStringLiteral("color")] = color;
        o[QStringLiteral("wireLength")] = wireLength;
        o[QStringLiteral("stripLeft")] = stripLeft;
        o[QStringLiteral("stripRight")] = stripRight;
        o[QStringLiteral("terminalLeft")] = terminalLeft;
        o[QStringLiteral("terminalRight")] = terminalRight;
        o[QStringLiteral("workLeft")] = workLeft;
        o[QStringLiteral("workRight")] = workRight;
        return o;
    }
    static CutItem fromJson(const QJsonObject &o)
    {
        CutItem it;
        it.id = o.value(QStringLiteral("id")).toInt();
        it.batchId = o.value(QStringLiteral("batchId")).toInt();
        it.seq = o.value(QStringLiteral("seq")).toInt();
        it.circuit = o.value(QStringLiteral("circuit")).toString();
        it.material = o.value(QStringLiteral("material")).toString();
        it.section = o.value(QStringLiteral("section")).toString();
        it.color = o.value(QStringLiteral("color")).toString();
        it.wireLength = o.value(QStringLiteral("wireLength")).toString();
        it.stripLeft = o.value(QStringLiteral("stripLeft")).toString();
        it.stripRight = o.value(QStringLiteral("stripRight")).toString();
        it.terminalLeft = o.value(QStringLiteral("terminalLeft")).toString();
        it.terminalRight = o.value(QStringLiteral("terminalRight")).toString();
        it.workLeft = o.value(QStringLiteral("workLeft")).toString();
        it.workRight = o.value(QStringLiteral("workRight")).toString();
        return it;
    }
};

// 派工后的一条任务：一条明细 → 一台机器。状态由 AutoIt 客户端回传推进。
// status: 0待派工 1已派工待做 2进行中 3已完成 4已作废
struct CutTask
{
    int id = 0;
    int batchId = 0;
    int planId = 0;           // 所属生产计划；0=旧任务（计划表功能前）
    QString planDate;         // 计划日期，用于任务号前段
    QString planName;         // 计划名称（cut_plan.name，如 ND-HY-FT-F008 (D000)），设备端显示「计划」
    QString taskGroup;        // 任务组 A/B/C/D（来自 cut_plan.task_group），设备端按此优先级取任务
    int itemId = 0;
    int machineId = 0;
    int quantity = 1;         // 任务数量
    int doneQty = 0;          // 已完成数量
    int status = 0;
    QString operName;         // 完成的操作员
    QString createdAt;
    QString finishedAt;
    // 明细冗余字段（仅用于看板展示，来自 cut_item；随 JSON 回传给客户端显示）
    int seq = 0;
    QString circuit;
    QString color;
    QString wireLength;
    QString section;
    QString workLeft;         // 左压前作业（防水栓），来自明细
    QString workRight;        // 右压前作业（防水栓），来自明细
    QString batchCreatedAt;   // 所属批次的导入时间，用于显示「导入时间+序号」任务号
    // 设备端标签打印所需字段
    QString material;         // 材质
    QString stripLeft;        // 左剥皮
    QString stripRight;       // 右剥皮
    QString terminalLeft;     // 左端子
    QString terminalRight;    // 右端子
    QString batchName;        // 批次名/型号
    QString batchNo;          // 标签批次号
    QString taskNo;           // 任务号：批次导入时间 + 批次内序号

    static QString statusText(int s)
    {
        switch (s) {
        case 1: return QStringLiteral("待生产");
        case 2: return QStringLiteral("进行中");
        case 3: return QStringLiteral("已完成");
        case 4: return QStringLiteral("已作废");
        default: return QStringLiteral("待分配");
        }
    }
    QJsonObject toJson() const
    {
        QJsonObject o;
        o[QStringLiteral("id")] = id;
        o[QStringLiteral("batchId")] = batchId;
        o[QStringLiteral("planId")] = planId;
        o[QStringLiteral("planDate")] = planDate;
        o[QStringLiteral("planName")] = planName;
        o[QStringLiteral("taskGroup")] = taskGroup;
        o[QStringLiteral("itemId")] = itemId;
        o[QStringLiteral("machineId")] = machineId;
        o[QStringLiteral("quantity")] = quantity;
        o[QStringLiteral("doneQty")] = doneQty;
        o[QStringLiteral("status")] = status;
        o[QStringLiteral("operator")] = operName;
        o[QStringLiteral("createdAt")] = createdAt;
        o[QStringLiteral("finishedAt")] = finishedAt;
        o[QStringLiteral("seq")] = seq;
        o[QStringLiteral("circuit")] = circuit;
        o[QStringLiteral("color")] = color;
        o[QStringLiteral("wireLength")] = wireLength;
        o[QStringLiteral("section")] = section;
        o[QStringLiteral("workLeft")] = workLeft;
        o[QStringLiteral("workRight")] = workRight;
        o[QStringLiteral("batchCreatedAt")] = batchCreatedAt;
        o[QStringLiteral("material")] = material;
        o[QStringLiteral("stripLeft")] = stripLeft;
        o[QStringLiteral("stripRight")] = stripRight;
        o[QStringLiteral("terminalLeft")] = terminalLeft;
        o[QStringLiteral("terminalRight")] = terminalRight;
        o[QStringLiteral("batchName")] = batchName;
        o[QStringLiteral("batchNo")] = batchNo;
        o[QStringLiteral("taskNo")] = taskNo;
        return o;
    }
    static CutTask fromJson(const QJsonObject &o)
    {
        CutTask t;
        t.id = o.value(QStringLiteral("id")).toInt();
        t.batchId = o.value(QStringLiteral("batchId")).toInt();
        t.planId = o.value(QStringLiteral("planId")).toInt();
        t.planDate = o.value(QStringLiteral("planDate")).toString();
        t.planName = o.value(QStringLiteral("planName")).toString();
        t.taskGroup = o.value(QStringLiteral("taskGroup")).toString().trimmed().toUpper();
        t.itemId = o.value(QStringLiteral("itemId")).toInt();
        t.machineId = o.value(QStringLiteral("machineId")).toInt();
        t.quantity = o.value(QStringLiteral("quantity")).toInt();
        t.doneQty = o.value(QStringLiteral("doneQty")).toInt();
        t.status = o.value(QStringLiteral("status")).toInt();
        t.operName = o.value(QStringLiteral("operator")).toString();
        t.createdAt = o.value(QStringLiteral("createdAt")).toString();
        t.finishedAt = o.value(QStringLiteral("finishedAt")).toString();
        t.seq = o.value(QStringLiteral("seq")).toInt();
        t.circuit = o.value(QStringLiteral("circuit")).toString();
        t.color = o.value(QStringLiteral("color")).toString();
        t.wireLength = o.value(QStringLiteral("wireLength")).toString();
        t.section = o.value(QStringLiteral("section")).toString();
        t.workLeft = o.value(QStringLiteral("workLeft")).toString();
        t.workRight = o.value(QStringLiteral("workRight")).toString();
        t.batchCreatedAt = o.value(QStringLiteral("batchCreatedAt")).toString();
        t.material = o.value(QStringLiteral("material")).toString();
        t.stripLeft = o.value(QStringLiteral("stripLeft")).toString();
        t.stripRight = o.value(QStringLiteral("stripRight")).toString();
        t.terminalLeft = o.value(QStringLiteral("terminalLeft")).toString();
        t.terminalRight = o.value(QStringLiteral("terminalRight")).toString();
        t.batchName = o.value(QStringLiteral("batchName")).toString();
        t.batchNo = o.value(QStringLiteral("batchNo")).toString();
        t.taskNo = o.value(QStringLiteral("taskNo")).toString();
        return t;
    }
};

// 生产计划：由「已导入线束」（母版）创建，型号+日期唯一标识一个计划。
// dispatching=1 的计划参与智能分配；多个可同时派工中（合并所有明细一起负载均衡）。
struct CutPlan
{
    int id = 0;
    int harnessId = 0;        // 来源线束 cut_harness.id（母版明细）
    QString name;             // 型号（冗余，来自线束）
    QString planDate;         // 计划日期 yyyy-MM-dd
    int dispatching = 0;      // 是否派工中
    QString taskGroup;        // 任务组 A/B/C/D；仅派工中计划有值，取消派工后置空
    QString creator;
    QString createdAt;
    int totalRows = 0;        // 明细条数
    int taskCount = 0;        // 已派工任务数（不是生产数量）
    int quantity = 1;         // 该计划每条任务的生产数量（根数），计划表可改

    QString label() const
    {
        return name + QStringLiteral(" / ") + planDate;
    }
    QJsonObject toJson() const
    {
        QJsonObject o;
        o[QStringLiteral("id")] = id;
        o[QStringLiteral("harnessId")] = harnessId;
        o[QStringLiteral("name")] = name;
        o[QStringLiteral("planDate")] = planDate;
        o[QStringLiteral("dispatching")] = dispatching;
        o[QStringLiteral("taskGroup")] = taskGroup;
        o[QStringLiteral("creator")] = creator;
        o[QStringLiteral("createdAt")] = createdAt;
        o[QStringLiteral("totalRows")] = totalRows;
        o[QStringLiteral("taskCount")] = taskCount;
        o[QStringLiteral("quantity")] = quantity;
        return o;
    }
    static CutPlan fromJson(const QJsonObject &o)
    {
        CutPlan p;
        p.id = o.value(QStringLiteral("id")).toInt();
        p.harnessId = o.value(QStringLiteral("harnessId")).toInt();
        p.name = o.value(QStringLiteral("name")).toString();
        p.planDate = o.value(QStringLiteral("planDate")).toString();
        p.dispatching = o.value(QStringLiteral("dispatching")).toInt();
        p.taskGroup = o.value(QStringLiteral("taskGroup")).toString().trimmed().toUpper();
        p.creator = o.value(QStringLiteral("creator")).toString();
        p.createdAt = o.value(QStringLiteral("createdAt")).toString();
        p.totalRows = o.value(QStringLiteral("totalRows")).toInt();
        p.taskCount = o.value(QStringLiteral("taskCount")).toInt();
        p.quantity = o.value(QStringLiteral("quantity")).toInt(1);
        return p;
    }
};

// 智能分配预览中的一条「明细 → 机台」建议；确认派工前可在界面上改机台
struct CutAssign
{
    int itemId = 0;
    int machineId = 0;
    int planId = 0;           // 所属计划；0=兼容旧的单线束派工
    int quantity = 0;         // 该条任务的生产数量（根数）；0=按所属计划的 quantity
    QJsonObject toJson() const
    {
        QJsonObject o;
        o[QStringLiteral("itemId")] = itemId;
        o[QStringLiteral("machineId")] = machineId;
        o[QStringLiteral("planId")] = planId;
        o[QStringLiteral("quantity")] = quantity;
        return o;
    }
    static CutAssign fromJson(const QJsonObject &o)
    {
        CutAssign a;
        a.itemId = o.value(QStringLiteral("itemId")).toInt();
        a.machineId = o.value(QStringLiteral("machineId")).toInt();
        a.planId = o.value(QStringLiteral("planId")).toInt();
        a.quantity = o.value(QStringLiteral("quantity")).toInt();
        return a;
    }
};

// 下线机：5 台机器，capabilities 存能力配置（密封堵/线色/线径/端子），JSON 文本。
struct CutMachine
{
    int id = 0;
    QString code;            // 机台编号，如 M1 / 1号机
    QString name;
    QString capabilities;    // JSON 文本，能力配置
    int active = 1;

    QJsonObject toJson() const
    {
        QJsonObject o;
        o[QStringLiteral("id")] = id;
        o[QStringLiteral("code")] = code;
        o[QStringLiteral("name")] = name;
        o[QStringLiteral("capabilities")] = capabilities;
        o[QStringLiteral("active")] = active;
        return o;
    }
    static CutMachine fromJson(const QJsonObject &o)
    {
        CutMachine m;
        m.id = o.value(QStringLiteral("id")).toInt();
        m.code = o.value(QStringLiteral("code")).toString();
        m.name = o.value(QStringLiteral("name")).toString();
        m.capabilities = o.value(QStringLiteral("capabilities")).toString();
        m.active = o.value(QStringLiteral("active")).toInt(1);
        return m;
    }
};

// 下线标签打印记录：每次设备打印一张标签写一条，存于 cut_print_log。
struct CutPrintLog
{
    int id = 0;
    int taskId = 0;
    QString taskNo;      // 三段式用户任务号（查询时计算，与下线任务页一致）
    QString model;       // 型号（查询时从关联任务取）
    int machineId = 0;
    QString machineName; // 机台名（一号机…），查询时关联
    QString operatorName;
    QString labelNo;
    int copies = 0;
    QString result;
    QString createdAt;   // ISO 时间字符串，Qt::ISODate

    QJsonObject toJson() const
    {
        QJsonObject o;
        o[QStringLiteral("id")] = id;
        o[QStringLiteral("task_id")] = taskId;
        o[QStringLiteral("task_no")] = taskNo;
        o[QStringLiteral("model")] = model;
        o[QStringLiteral("machine_id")] = machineId;
        o[QStringLiteral("machine_name")] = machineName;
        o[QStringLiteral("operator")] = operatorName;
        o[QStringLiteral("label_no")] = labelNo;
        o[QStringLiteral("copies")] = copies;
        o[QStringLiteral("result")] = result;
        o[QStringLiteral("created_at")] = createdAt;
        return o;
    }
    static CutPrintLog fromJson(const QJsonObject &o)
    {
        CutPrintLog p;
        p.id = o.value(QStringLiteral("id")).toInt();
        p.taskId = o.value(QStringLiteral("task_id")).toInt();
        p.taskNo = o.value(QStringLiteral("task_no")).toString();
        p.model = o.value(QStringLiteral("model")).toString();
        p.machineId = o.value(QStringLiteral("machine_id")).toInt();
        p.machineName = o.value(QStringLiteral("machine_name")).toString();
        p.operatorName = o.value(QStringLiteral("operator")).toString();
        p.labelNo = o.value(QStringLiteral("label_no")).toString();
        p.copies = o.value(QStringLiteral("copies")).toInt();
        p.result = o.value(QStringLiteral("result")).toString();
        p.createdAt = o.value(QStringLiteral("created_at")).toString();
        return p;
    }
};

// 派单规则：约束「某段线径 / 某类端子 / 某类防水栓 只能发到某台机器」。
// field：section 线径(截面) / terminal 端子(左右) / seal 防水栓(压前作业) /
//        color 颜色 / material 材质
// 线径用范围表达（matchValue 形如 "0.5-1.5"，matchType 固定 range）；
// 其余字段用 exact 精确 / contains 包含 / prefix 前缀（均忽略大小写）。
struct CutRule
{
    int id = 0;
    QString field;
    QString matchType;
    QString matchValue;       // 线径为 "0.5-1.5"；其它为 PP2011101 这类匹配值
    int machineId = 0;        // 目标机台 cut_machine.id
    int enabled = 1;

    // 线径规则一律按数值范围比对
    bool isRange() const { return field == QLatin1String("section"); }

    static QStringList allFields()
    {
        return QStringList{QStringLiteral("section"), QStringLiteral("terminal"),
                           QStringLiteral("seal"), QStringLiteral("color"),
                           QStringLiteral("material")};
    }
    static QString fieldText(const QString &f)
    {
        if (f == QLatin1String("section")) return QStringLiteral("线径(截面)");
        if (f == QLatin1String("terminal")) return QStringLiteral("端子");
        if (f == QLatin1String("seal")) return QStringLiteral("防水栓(压前作业)");
        if (f == QLatin1String("color")) return QStringLiteral("颜色");
        if (f == QLatin1String("material")) return QStringLiteral("材质");
        return f;
    }
    static QString matchText(const QString &t)
    {
        if (t == QLatin1String("range")) return QStringLiteral("范围");
        if (t == QLatin1String("exact")) return QStringLiteral("精确等于");
        if (t == QLatin1String("prefix")) return QStringLiteral("开头是");
        return QStringLiteral("包含");
    }

    // 表格/提示显示用文案
    QString valueText() const
    {
        if (!isRange()) return matchValue;
        QString t = matchValue;
        return t.replace(QLatin1Char('-'), QStringLiteral(" ~ ")).trimmed();
    }

    QJsonObject toJson() const
    {
        QJsonObject o;
        o[QStringLiteral("id")] = id;
        o[QStringLiteral("field")] = field;
        o[QStringLiteral("matchType")] = matchType;
        o[QStringLiteral("matchValue")] = matchValue;
        o[QStringLiteral("machineId")] = machineId;
        o[QStringLiteral("enabled")] = enabled;
        return o;
    }
    static CutRule fromJson(const QJsonObject &o)
    {
        CutRule r;
        r.id = o.value(QStringLiteral("id")).toInt();
        r.field = o.value(QStringLiteral("field")).toString();
        r.matchType = o.value(QStringLiteral("matchType")).toString();
        r.matchValue = o.value(QStringLiteral("matchValue")).toString();
        r.machineId = o.value(QStringLiteral("machineId")).toInt();
        r.enabled = o.value(QStringLiteral("enabled")).toInt(1);
        return r;
    }
};

// 从文本里取最后一个数字，兼容 "0.75" / "2X0.75" / "0.75mm²"；取不到返回 -1
inline double cutSectionNumber(const QString &text)
{
    static const QRegularExpression re(QStringLiteral("([0-9]+(?:[\\.,][0-9]+)?)"));
    double v = -1.0;
    QRegularExpressionMatchIterator it = re.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        bool ok = false;
        const double d = QString(m.captured(1)).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok);
        if (ok) v = d;
    }
    return v;
}

// 解析线径范围文本："0.5-1.5" / "0.5~1.5" / "0.5 — 1.5" 均可
inline bool cutRuleParseRange(const QString &text, double *lo, double *hi)
{
    QString t = text;
    t.replace(QChar(0xFF5E), QLatin1Char('~'));   // ～
    t.replace(QChar(0x2014), QLatin1Char('-'));   // —
    t.replace(QChar(0x2013), QLatin1Char('-'));   // –
    t.replace(QChar(0xFF0D), QLatin1Char('-'));   // －
    static const QRegularExpression re(QStringLiteral(
        "^\\s*([0-9]+(?:[\\.,][0-9]+)?)\\s*[-~]\\s*([0-9]+(?:[\\.,][0-9]+)?)\\s*$"));
    const QRegularExpressionMatch m = re.match(t);
    if (!m.hasMatch()) return false;
    bool ok1 = false, ok2 = false;
    double a = QString(m.captured(1)).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok1);
    double b = QString(m.captured(2)).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok2);
    if (!ok1 || !ok2) return false;
    if (a > b) qSwap(a, b);
    if (lo) *lo = a;
    if (hi) *hi = b;
    return true;
}

// 取分隔词之后的内容：分隔词由 keywords（竖线分隔）指定，长优先匹配。
// 默认 keywords="改为|换为|改|换" —— 支持「改为 B」「换为 B」「改 B」「换 B」四种写法。
// 没有命中任何分隔词时原样返回。表格显示仍用原始完整串，只有规则匹配用本函数结果。
inline QString cutEffectiveCode(const QString &text,
                                const QString &keywords = QStringLiteral("改为|换为|改|换"))
{
    if (text.isEmpty()) return text;
    const QStringList ks = keywords.split(QLatin1Char('|'), Qt::SkipEmptyParts);
    // 按长度降序：长词（改为/换为）先匹配，避免短词（改/换）抢了位置
    QStringList sorted = ks;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const QString &a, const QString &b) { return a.size() > b.size(); });
    int bestIdx = -1;
    int bestLen = 0;
    for (const QString &kw : sorted) {
        if (kw.isEmpty()) continue;
        const int idx = text.lastIndexOf(kw);
        if (idx > bestIdx || (idx == bestIdx && kw.size() > bestLen)) {
            bestIdx = idx;
            bestLen = kw.size();
        }
    }
    if (bestIdx < 0) return text;
    return text.mid(bestIdx + bestLen).trimmed();
}

// 规则待匹配文本：按 field 取出明细中参与比对的内容。
// 防水栓信息来自「左压前作业 / 右压前作业」两列，不掺入端子。
// 「A改B」格式按 B 匹配（见 cutEffectiveCode），显示层不受影响。
inline QString cutRuleHaystack(const CutItem &it, const QString &field,
                               const QString &keywords = QStringLiteral("改为|换为|改|换"))
{
    if (field == QLatin1String("section"))  return it.section;
    if (field == QLatin1String("terminal")) return cutEffectiveCode(it.terminalLeft, keywords) + QLatin1Char(' ') + cutEffectiveCode(it.terminalRight, keywords);
    if (field == QLatin1String("seal"))     return cutEffectiveCode(it.workLeft, keywords) + QLatin1Char(' ') + cutEffectiveCode(it.workRight, keywords);
    if (field == QLatin1String("color"))    return it.color;
    if (field == QLatin1String("material")) return it.material;
    return it.section + QLatin1Char(' ')
           + cutEffectiveCode(it.terminalLeft, keywords) + QLatin1Char(' ') + cutEffectiveCode(it.terminalRight, keywords);
}

// 屏蔽类线束：端子 / 防水栓（压前作业） / 材质任一列含「屏蔽」，
// 统一归「其他」机台由人工/手动下线，五台自动机都不接。
inline bool cutItemHasShield(const CutItem &it,
                             const QString &keywords = QStringLiteral("改为|换为|改|换"))
{
    const QString kw = QStringLiteral("屏蔽");
    return cutRuleHaystack(it, QLatin1String("terminal"), keywords).contains(kw)
        || cutRuleHaystack(it, QLatin1String("seal"), keywords).contains(kw)
        || cutRuleHaystack(it, QLatin1String("material")).contains(kw);
}

// 材料归组键：线径（截面）+ 线色都相同才算同一种材料，可放在同一台机上生产。
// 现实取舍：按「截面+颜色」归组会让各机台分线数量不均（如 90115 油堵规则把一组
// 明细带到五号机），但每台机只需换少量线材、少换线。不要为了数量均衡把防水栓/端子
// 也加进组键——那会让同一线材被拆散到多机，换线更频繁。
inline QString cutMaterialKey(const CutItem &it)
{
    return it.section.trimmed().toUpper() + QLatin1Char('|') + it.color.trimmed().toUpper();
}

// 工作量统计：按机台或操作员汇总（时间范围内已完成任务）
struct CutWorkloadRow
{
    QString name;             // 机台名 / 操作员名
    int wireKinds = 0;        // 线材种类数（同截面+同色去重）
    int circuitCount = 0;     // 回路总数（任务条数）
    double totalLength = 0;   // 下线总长 = wire_length * done_qty

    QJsonObject toJson() const
    {
        QJsonObject o;
        o[QStringLiteral("name")] = name;
        o[QStringLiteral("wireKinds")] = wireKinds;
        o[QStringLiteral("circuitCount")] = circuitCount;
        o[QStringLiteral("totalLength")] = totalLength;
        return o;
    }
    static CutWorkloadRow fromJson(const QJsonObject &o)
    {
        CutWorkloadRow r;
        r.name = o.value(QStringLiteral("name")).toString();
        r.wireKinds = o.value(QStringLiteral("wireKinds")).toInt();
        r.circuitCount = o.value(QStringLiteral("circuitCount")).toInt();
        r.totalLength = o.value(QStringLiteral("totalLength")).toDouble();
        return r;
    }
};

// 压接图：绑定线束型号，PDF 存服务器固定目录
struct CrimpDrawing
{
    int id = 0;
    QString model;            // 线束型号 / name，如 HRC-YPKLG-ZXS-091（S001）
    QString fileName;         // 原始文件名
    QString filePath;         // 相对路径（相对压接图目录）
    QString uploadedAt;

    QJsonObject toJson() const
    {
        QJsonObject o;
        o[QStringLiteral("id")] = id;
        o[QStringLiteral("model")] = model;
        o[QStringLiteral("fileName")] = fileName;
        o[QStringLiteral("filePath")] = filePath;
        o[QStringLiteral("uploadedAt")] = uploadedAt;
        return o;
    }
    static CrimpDrawing fromJson(const QJsonObject &o)
    {
        CrimpDrawing d;
        d.id = o.value(QStringLiteral("id")).toInt();
        d.model = o.value(QStringLiteral("model")).toString();
        d.fileName = o.value(QStringLiteral("fileName")).toString();
        d.filePath = o.value(QStringLiteral("filePath")).toString();
        d.uploadedAt = o.value(QStringLiteral("uploadedAt")).toString();
        return d;
    }
};

// 规则具体度：数值越小越具体。命中多条时先看专用件（端子/防水栓），再看线径范围。
inline int cutRuleSpecificity(const CutRule &r)
{
    if (r.isRange()) return 3;
    if (r.matchType == QLatin1String("exact")) return 0;
    if (r.matchType == QLatin1String("prefix")) return 1;
    return 2;
}

// 一条派单规则是否命中某条明细
inline bool cutRuleMatches(const CutRule &r, const CutItem &it,
                           const QString &keywords = QStringLiteral("改为|换为|改|换"))
{
    if (r.isRange()) {
        const double v = cutSectionNumber(it.section);
        if (v < 0.0) return false;
        double lo = 0.0, hi = 0.0;
        if (cutRuleParseRange(r.matchValue, &lo, &hi))
            return v >= lo - 1e-9 && v <= hi + 1e-9;
        // 兼容早期单值写法：0.75 视为只有该值
        const double single = cutSectionNumber(r.matchValue);
        return single >= 0.0 && qAbs(v - single) < 1e-6;
    }
    const QString needle = r.matchValue.trimmed();
    if (needle.isEmpty()) return false;
    const QString hay = cutRuleHaystack(it, r.field, keywords);
    if (r.matchType == QLatin1String("exact"))
        return hay.trimmed().compare(needle, Qt::CaseInsensitive) == 0;
    if (r.matchType == QLatin1String("prefix"))
        return hay.trimmed().startsWith(needle, Qt::CaseInsensitive);
    return hay.contains(needle, Qt::CaseInsensitive);
}

// 导入批次
struct CutBatch
{
    int id = 0;
    QString name;            // 批次名（型号）
    QString batchNo;         // 标签上的批次号
    QString fileName;        // 来源文件
    QString quantity;        // 数量（Excel 顶部）
    int totalRows = 0;
    QString creator;
    QString createdAt;

    QJsonObject toJson() const
    {
        QJsonObject o;
        o[QStringLiteral("id")] = id;
        o[QStringLiteral("name")] = name;
        o[QStringLiteral("batchNo")] = batchNo;
        o[QStringLiteral("fileName")] = fileName;
        o[QStringLiteral("quantity")] = quantity;
        o[QStringLiteral("totalRows")] = totalRows;
        o[QStringLiteral("creator")] = creator;
        o[QStringLiteral("createdAt")] = createdAt;
        return o;
    }
    static CutBatch fromJson(const QJsonObject &o)
    {
        CutBatch b;
        b.id = o.value(QStringLiteral("id")).toInt();
        b.name = o.value(QStringLiteral("name")).toString();
        b.batchNo = o.value(QStringLiteral("batchNo")).toString();
        b.fileName = o.value(QStringLiteral("fileName")).toString();
        b.quantity = o.value(QStringLiteral("quantity")).toString();
        b.totalRows = o.value(QStringLiteral("totalRows")).toInt();
        b.creator = o.value(QStringLiteral("creator")).toString();
        b.createdAt = o.value(QStringLiteral("createdAt")).toString();
        return b;
    }
};

#endif // CUTTYPES_H
