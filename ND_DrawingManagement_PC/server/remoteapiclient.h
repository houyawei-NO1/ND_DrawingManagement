#ifndef REMOTEAPICLIENT_H
#define REMOTEAPICLIENT_H

#include <QObject>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include "model/product.h"
#include "util/stocktypes.h"
#include "util/chiptypes.h"
#include "util/moldtypes.h"
#include "util/cuttypes.h"

class QNetworkAccessManager;
class QNetworkReply;

// 客户端数据访问层：所有读写都通过服务器主机的 HTTP 接口完成，本机不保存图纸和数据库。
// 方法签名与 DatabaseManager 对齐，DatabaseManager 在客户端模式下直接转发，
// 因此录入页 / 管理页 / 主界面 / 设置页的调用代码无需改动。
//
// 接口约定（均由 LanHttpServer 提供）：
//   POST /api/auth/login  → 校验服务器 user 表，返回 token 与角色
//   POST /api/data        → 只读查询（action 分发，无需 token）
//   POST /api/write       → 写操作（action 分发，必须带有效 token）
//   GET  /drawing?id=     → 下载图纸文件（复用网页/手机端已有路由）
class RemoteApiClient : public QObject
{
    Q_OBJECT
public:
    static RemoteApiClient &instance();

    void configure(const QString &host, int port);
    QString baseUrl() const;
    bool reachable() const { return m_reachable; }
    QString lastError() const { return m_lastError; }

    bool ping(QString *err = nullptr);                                  // 启动时探测服务器
    QString login(const QString &user, const QString &pwd, QString *err = nullptr) const;
    void logout() { m_token.clear(); }
    QString token() const { return m_token; }

    // ---- 本机预览缓存（仅客户端）：图纸只保存在服务器，本机缓存可随时清理 ----
    static QString cacheDirPath();
    // 删除本机缓存的全部图纸文件；返回删除的文件数，freedBytes 返回释放的字节数
    static int clearDrawingCache(QString *err = nullptr, qint64 *freedBytes = nullptr);

    // ---- 只读（对应 DatabaseManager 的同名方法）----
    QList<FieldConfig> fieldConfigs(const QString &category) const;
    QList<Product> searchProducts(const QString &category, const QString &keyword,
                                  int drawingType) const;
    Product productById(int id) const;
    int productIdByModel(const QString &model) const;
    int productIdByCategoryModel(const QString &category, const QString &model) const;
    QList<Drawing> drawingsOf(int productId, int drawingType) const;
    Drawing drawingById(int id) const;
    QList<ChangeLog> changeLogsOf(int productId) const;
    QList<QPair<int, QString>> listUsers() const;
    bool verifyUser(const QString &name, const QString &password) const;
    // 用户操作日志（日志只在服务器落库，客户端只读）
    QList<OpLog> opLogs(const QDateTime &since, const QString &keyword = QString(),
                        int limit = 1000) const;

    // ---- ERP 库存档案（只读查询）----
    QList<StockBatch> stockBatches(QString *err = nullptr) const;
    QList<QStringList> stockSearch(const QString &batchKey, const QString &keyword,
                                   int limit, int *total = nullptr,
                                   QString *err = nullptr) const;

    // ---- 写入（对应 DatabaseManager 的同名方法）----
    int saveProduct(Product &p, const QString &changeNote, QString *err,
                    bool keepExistingOnEmpty);
    bool deleteProducts(const QList<int> &ids, QString *err);
    bool updateMaterialCode(int productId, const QString &code, QString *err);
    bool updateQuantities(int productId, int qty, int minQty, int maxQty, QString *err,
                          bool logOp = true);
    bool addQtyLog(int productId, int qty, const QDate &date, QString *err,
                   bool logOp = true);
    bool addBatchQtyOpLog(const QDate &date, int qtyCount, int zeroCount, QString *err);
    QList<QtyLog> qtyLogsOf(int productId, QString *err = nullptr) const;
    bool updateQtyLog(int logId, int qty, QString *err);
    bool deleteQtyLog(int logId, QString *err);
    int qtyLogForDate(int productId, const QDate &date) const;
    bool setBatchQtyDate(const QDate &date, QString *err = nullptr);
    QList<Product> qtyProductsMissingForDate(const QDate &date,
                                             const QList<int> &presentIds) const;
    QJsonArray techQuery(const QString &kind, const QJsonObject &args,
                         QString *err = nullptr) const;
    bool techWrite(const QString &kind, const QJsonObject &args, QString *err = nullptr);
    bool addDrawing(int productId, const QString &srcFile, int dtype,
                    const QDate &drawingDate, QString *err);
    bool updateDrawingMeta(int drawingId, int dtype, const QDate &drawingDate, QString *err);
    bool deleteDrawing(int drawingId, QString *err);
    bool updateChangeLog(int id, const QString &content, QString *err);
    bool deleteChangeLog(int id);
    bool addFieldConfig(const QString &category, const QString &key,
                        const QString &label, QString *err);
    bool deleteFieldConfig(int id);
    bool addUser(const QString &name, const QString &password, QString *err);
    bool deleteUser(int id, QString *err);
    bool changeUserPassword(int id, const QString &newPassword, QString *err);

    // ---- ERP 库存档案（写入：整份表格 base64 上传到服务器）----
    bool importStockFile(const QString &srcPath, const QString &originalName, QString *err);
    bool deleteStockBatch(const QString &key, QString *err);

    // ---- 芯片查询（只读 / 写入，与 DatabaseManager 同名方法对齐）----
    QStringList chipHardwares(QString *err = nullptr) const;
    QList<ChipItem> chipModelDict(QString *err = nullptr) const;
    QList<ChipItem> chipSearch(const QString &mode, const QString &keyword,
                               int limit, int *total = nullptr,
                               QString *err = nullptr) const;
    bool chipSave(ChipItem *item, QString *err);
    bool chipDelete(int id, QString *err);

    // ---- 端子机模具台账（只读 / 写入，与 DatabaseManager 同名方法对齐）----
    QList<MoldItem> moldSearch(const QString &keyword, const QString &status,
                               int limit, int *total = nullptr, QString *err = nullptr) const;
    bool moldSave(MoldItem *item, QString *err);
    bool moldDelete(int id, QString *err);

    // ---- 线束下线（只读 / 写入，与 DatabaseManager 同名方法对齐）----
    QList<CutBatch> cutBatches(QString *err = nullptr) const;
    QList<CutPlan> cutPlans(QString *err = nullptr) const;
    int cutCreatePlan(int harnessId, const QString &planDate, const QString &creator,
                      QString *err, int quantity = 1);
    bool cutDeletePlan(int planId, QString *err);
    bool cutSetPlanDispatching(int planId, bool on, QString *err);
    bool cutSetPlanQuantity(int planId, int quantity, QString *err);
    bool cutSetPlanGroup(int planId, const QString &group, QString *err);
    bool cutPromoteTaskGroup(const QString &from, const QString &to, QString *err);
    QList<CutWorkloadRow> cutWorkload(const QString &startDate, const QString &endDate,
                                      bool byOperator, QString *err) const;
    QList<CrimpDrawing> cutCrimpDrawings(const QString &model, QString *err) const;
    int cutSaveCrimpDrawing(const QString &model, const QString &fileName,
                            const QByteArray &data, QString *err);
    bool cutDeleteCrimpDrawing(int id, QString *err);
    bool cutPlanDispatchPreview(QList<CutTask> *tasks, int *fixedCount, int *balancedCount,
                                QString *err, const QList<int> &allowedMachineIds = QList<int>(),
                                const QStringList &enabledFields = CutRule::allFields(),
                                bool groupByMaterial = true,
                                const QString &group = QString());
    bool cutCommitPlanDispatch(const QList<CutAssign> &assigns, QString *err);
    int  cutRollbackPlanDispatch(const QList<int> &planIds, QString *err);
    QList<CutItem> cutItems(int batchId, QString *err = nullptr) const;
    int cutImportBatch(const CutBatch &batch, const QList<CutItem> &items, QString *err);
    bool cutDeleteBatch(int batchId, QString *err);
    QList<CutMachine> cutMachines(QString *err = nullptr) const;
    QList<CutPrintLog> cutPrintLogs(const QString &keyword = QString(), int limit = 1000) const;
    bool cutSaveMachine(CutMachine *m, QString *err);
    QList<CutRule> cutRules(QString *err = nullptr) const;
    bool cutSaveRule(CutRule *r, QString *err);
    bool cutDeleteRule(int id, QString *err);
    QString cutCodeSeparators();
    bool setCutCodeSeparators(const QString &sep, QString *err = nullptr);
    bool cutDispatch(int batchId, int machineId, const QList<int> &itemIds,
                     int quantity, QString *err);
    bool cutAutoDispatch(int batchId, int quantity, int *fixedCount, int *balancedCount,
                         QString *err);
    bool cutAutoDispatchPreview(int batchId, QList<CutTask> *tasks,
                                int *fixedCount, int *balancedCount, QString *err) const;
    bool cutCommitDispatch(int batchId, const QList<CutAssign> &assigns,
                           int quantity, QString *err);
    bool cutRetask(int taskId, int machineId, QString *err);
    bool cutReopenTask(int taskId, QString *err);
    QList<CutTask> cutTasks(int batchId, int machineId, const QString &status,
                            QString *err = nullptr, int planId = 0) const;
    bool cutFinishTask(int taskId, int doneQty, const QString &operatorName, QString *err);

private:
    explicit RemoteApiClient(QObject *parent = nullptr);

    // 每次请求都从 QSettings 读取最新的服务器地址，设置页改地址后立即生效
    void syncEndpoint() const;

    // 同步 HTTP：局域网内延迟低，用嵌套事件循环保持与现有同步 UI 调用一致
    QJsonObject post(const QString &path, const QJsonObject &payload, QString *err,
                     int timeoutMs = 15000) const;
    QByteArray get(const QString &path, const QString &query, QString *err,
                   int timeoutMs = 30000) const;
    QJsonObject readAction(const QString &action, const QJsonObject &args, QString *err) const;
    QJsonObject writeAction(const QString &action, const QJsonObject &args, QString *err,
                            int timeoutMs = 15000) const;

    // 客户端预览：把服务器图纸下载到本机缓存目录，返回可直接打开的本地路径
    QString ensureDrawingCached(const Drawing &d) const;
    static QString cacheDir();

    static QJsonObject productToJson(const Product &p);
    static Product productFromJson(const QJsonObject &o);
    static Drawing drawingFromJson(const QJsonObject &o);
    static ChangeLog changeLogFromJson(const QJsonObject &o);

    QNetworkAccessManager *m_nam = nullptr;
    mutable QString m_host;
    mutable int m_port = 8080;
    mutable QString m_token;
    mutable bool m_reachable = false;
    mutable QString m_lastError;
};

#endif // REMOTEAPICLIENT_H
