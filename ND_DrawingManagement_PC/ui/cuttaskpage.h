#ifndef CUTTASKPAGE_H
#define CUTTASKPAGE_H

#include <QWidget>
#include <QStringList>
#include "util/cuttypes.h"

class QPushButton;
class QComboBox;
class QTableWidget;
class QLabel;
class QTabWidget;
class QLineEdit;
class QListWidget;
class QDoubleSpinBox;
class QDateEdit;
class QRadioButton;
class QEvent;

// 线束 → 下线任务页：下线表导入、拆任务、派工、进度看板
// 服务器/客户端数据访问统一走 DatabaseManager（客户端自动转发 RemoteApiClient）。
class CutTaskPage : public QWidget
{
    Q_OBJECT
public:
    explicit CutTaskPage(QWidget *parent = nullptr);

    void onPageShown();
    void setLoggedIn(const QString &user);

protected:
    bool eventFilter(QObject *obj, QEvent *event) override;

private slots:
    void onPickExcel();
    void onImport();
    void onRefresh();
    void onAutoDispatch();     // 智能分配 → 生成可调整的预览（不写库）
    void onCommitDispatch();   // 确认派工 / 撤回派工（根据 m_dispatchCommitted 分流）
    void onPromoteGroup();     // 提高任务组优先级：B→A / C→B / D→C
    void onTaskCellChanged(int row, int column);  // 预览行的机台格可改
    void onTaskStatusChanged(int row, int column);  // 正式任务状态手动改为「已完成」
    void onTaskContextMenu(const QPoint &pos);  // 右键批量改机台号 / 批量改状态
    // 批次管理
    void onDeleteBatch();
    void refreshBatchTable();
    // 计划表管理
    void onCreatePlan();
    void onPlanTableClicked(int row, int column);
    void onPlanToggleDispatching();
    void onPlanDelete();
    void onPlanCellChanged(int row, int column);
    void refreshPlanTable();
    void updatePlanDeleteButton();
    void onBatchSearch();
    void onPlanSearch();
    void onGroupChanged(int index);   // 任务组 A/B/C/D 切换
    // 已导入线束 / 历史计划（左侧列表 + 右侧明细）
    void onTabChanged(int index);
    void onHarnessViewSearch();
    void onHarnessListClicked(int row, int column);
    void onHistorySearch();
    void onHistoryPlanClicked(int row, int column);
    void onHistoryTaskStatusChanged(int row, int column);  // 历史计划任务状态双击修改
    // 任务查询（工作量统计）
    void onWorkloadSearch();
    // 线束压接（压接图上传/管理）
    void onCrimpPickPdf();
    void onCrimpUpload();
    void onCrimpDelete();
    // 派单规则
    void onRuleAdd();      // 新增规则（始终插入一条新规则）
    void onRuleSave();     // 保存修改（仅对表格中选中的规则生效）
    void onRuleToggle();   // 启用 / 禁用选中的规则
    void onRuleDelete();
    void onRuleRowClicked(int row, int column);
    void onRuleReset();

private:
    QWidget *buildImportTab();
    QWidget *buildTaskTab();
    QWidget *buildRuleTab();
    QWidget *buildHarnessViewTab();   // 已导入线束：完整批次列表 + 右侧明细
    QWidget *buildPlanTab();          // 生产计划：独立管理页
    QWidget *buildHistoryPlanTab();   // 历史计划：左侧计划列表 + 右侧计划内容
    QWidget *buildWorkloadTab();      // 任务查询：按机台/操作员统计工作量
    QWidget *buildCrimpTab();         // 线束压接：压接图上传与管理
    void refreshBatches();
    void gotoHarnessBatch(int batchId);
    void gotoPlan(int planId);
    void refreshTasks();
    void refreshRules();
    void refreshHarnessList();
    void refreshHarnessDetail();
    void refreshHistoryPlanList();
    void refreshHistoryDetail();
    void refreshWorkload();
    void refreshCrimpList();
    void updateRuleInputs();   // 线径用范围输入，其余字段用匹配方式+匹配值
    void updateRuleButtons();  // 按「是否选中规则 / 是否登录」刷新按钮可用状态
    bool collectRuleForm(CutRule *rule);   // 读取表单，失败时弹提示并返回 false
    // 解析实际下线表 .xls：前几行是标题/参数，含「序号 回路编号 导线材质…」表头行，
    // 表头之后为数据行。warnings 返回原表数据被污染（如长度写成「取消」）的行的处理说明。
    bool parseExcel(const QString &path, QString *modelName, QString *batchNo,
                    QList<CutItem> *items, QString *err, QStringList *warnings) const;
    void loadExcelFile(const QString &path); // 选择文件 / 拖入文件统一解析入口
    static QString seqGapText(const QList<CutItem> &items); // 检测解析明细相对 1..最大序号 的缺号
    void showPreview(const QList<CutItem> &items);

    QTabWidget *m_tabs = nullptr;

    // 导入 Tab
    QLineEdit *m_edtExcelPath = nullptr;
    QPushButton *m_btnPick = nullptr;
    QPushButton *m_btnImport = nullptr;
    QLabel *m_lblImportInfo = nullptr;
    QTableWidget *m_previewTable = nullptr;
    // 已导入批次管理
    QTableWidget *m_batchTable = nullptr;
    QPushButton *m_btnBatchDelete = nullptr;
    QPushButton *m_btnBatchRefresh = nullptr;
    QLabel *m_lblBatchInfo = nullptr;
    QLineEdit *m_edtBatchSearch = nullptr;   // 已导入线束搜索（型号/批次号/来源文件）
    // 计划表管理（由已导入线束创建）
    QPushButton *m_btnCreatePlan = nullptr;
    QTableWidget *m_planTable = nullptr;
    QLineEdit *m_edtPlanSearch = nullptr;    // 生产计划搜索（型号/日期）
    QPushButton *m_btnPlanToggle = nullptr;
    QPushButton *m_btnPlanDelete = nullptr;
    QLabel *m_lblPlanInfo = nullptr;
    int m_selectedPlanId = 0;
    QList<CutPlan> m_plans;

    // 任务/派工 Tab
    QTabWidget *m_groupTabs = nullptr;    // 任务组 A/B/C/D 四级 tab
    QString m_taskGroup = QStringLiteral("A");  // 当前任务组
    QComboBox *m_cmbPlan = nullptr;       // 计划筛选：全部 / 按计划
    QComboBox *m_cmbBatch = nullptr;
    QComboBox *m_cmbMachine = nullptr;
    QComboBox *m_cmbStatus = nullptr;
    QPushButton *m_btnRefresh = nullptr;
    QPushButton *m_btnAutoDispatch = nullptr;  // 智能分配（生成预览）
    QPushButton *m_btnCommit = nullptr;        // 确认派工（把预览写成任务）
    QPushButton *m_btnPromoteGroup = nullptr;  // 提高任务组优先级（B/C/D 可见）
    QTableWidget *m_taskTable = nullptr;
    QLabel *m_lblTaskInfo = nullptr;
    // 智能分配预览：id=0 的虚拟任务行，机台列可改，确认后才写库
    QList<CutTask> m_previewTasks;
    int m_previewBatchId = 0;
    bool m_dispatchCommitted = false;   // 当前派工中计划是否已有已确认派工（控制按钮显示「确认派工」还是「撤回派工」）

    // 派单规则 Tab
    QWidget *m_widgetRuleRange = nullptr;    // 线径范围行（仅线径字段显示）
    QWidget *m_widgetRuleMatch = nullptr;    // 匹配方式+匹配值行（非线径字段显示）
    QComboBox *m_cmbRuleField = nullptr;     // 线径 / 端子 / 防水栓 …
    QComboBox *m_cmbRuleMatch = nullptr;     // 精确 / 包含 / 前缀（线径不适用）
    QLineEdit *m_edtRuleValue = nullptr;     // 匹配值，如 PP2011101
    QDoubleSpinBox *m_spinRuleMin = nullptr; // 线径范围下限
    QDoubleSpinBox *m_spinRuleMax = nullptr; // 线径范围上限
    QComboBox *m_cmbRuleMachine = nullptr;   // 目标机台
    QLineEdit *m_edtCodeSeparators = nullptr;// 分隔词配置，竖线分隔，如 改为|换为|改|换
    QPushButton *m_btnRuleAdd = nullptr;     // 新增规则
    QPushButton *m_btnRuleSave = nullptr;    // 保存修改
    QPushButton *m_btnRuleToggle = nullptr;  // 启用 / 禁用
    QPushButton *m_btnRuleDelete = nullptr;
    QTableWidget *m_ruleTable = nullptr;
    QLabel *m_lblRuleInfo = nullptr;
    int m_editingRuleId = 0;        // >0 表示正在编辑已有规则
    int m_editingRuleEnabled = 1;   // 正在编辑规则的启用状态，保存时原样带回
    bool m_ruleEditable = false;    // 已登录才允许增删改

    // 已导入线束查看 Tab（完整批次列表 + 右侧明细）
    QTableWidget *m_harnessDetailTable = nullptr;
    int m_selectedHarnessId = 0;

    // 历史计划 Tab（左侧非派工中/已完成计划 + 右侧计划内容）
    QTableWidget *m_historyPlanTable = nullptr;
    QTableWidget *m_historyDetailTable = nullptr;
    QLineEdit *m_edtHistorySearch = nullptr;
    QLabel *m_lblHistoryInfo = nullptr;
    int m_selectedHistoryPlanId = 0;
    bool m_fillingHistoryDetail = false;   // 正在重填历史明细，忽略程序化 cellChanged
    QList<CutPlan> m_historyPlans;

    // 任务查询 Tab（完成时间范围内，按机台或操作员汇总）
    QDateEdit *m_workloadStart = nullptr;
    QDateEdit *m_workloadEnd = nullptr;
    QRadioButton *m_rbWorkloadMachine = nullptr;
    QRadioButton *m_rbWorkloadOperator = nullptr;
    QTableWidget *m_workloadTable = nullptr;
    QLabel *m_lblWorkloadInfo = nullptr;

    // 线束压接 Tab（压接图按线束型号绑定）
    QComboBox *m_cmbCrimpModel = nullptr;
    QTableWidget *m_crimpTable = nullptr;
    QLabel *m_lblCrimpInfo = nullptr;
    QLabel *m_lblCrimpFile = nullptr;   // 已选择的本地 PDF 文件名
    QPushButton *m_btnCrimpUpload = nullptr;
    QPushButton *m_btnCrimpDelete = nullptr;
    QString m_crimpPdfPath;   // 待上传的本地 PDF 完整路径

    QString m_excelPath;
    QString m_currentUser;
    QString m_parsedModel;         // 从标题解析出的线束型号，用作批次名
    QString m_parsedBatchNo;       // 标签上的批次号
    QList<CutItem> m_parsedItems;  // 当前文件解析出的明细，导入时入库
    QString m_parsedSeqGapText;    // 当前文件解析出的序号缺号提示，导入时二次提醒
};

#endif // CUTTASKPAGE_H
