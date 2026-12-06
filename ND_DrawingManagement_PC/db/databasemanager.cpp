#include "databasemanager.h"
#include "server/remoteapiclient.h"
#include <QSqlQuery>
#include <QSqlRecord>
#include <QSqlError>
#include <QThread>
#include <QVariant>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <algorithm>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QSettings>
#include <QDateTime>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QMutex>
#include <QMap>
#include "util/xlsreader.h"
#include "util/moldtypes.h"
#include "util/cuttypes.h"

// 操作日志明细：一行「字段 / 修改前 / 修改后」，打包成 JSON 供设置页弹窗渲染表格
static QJsonObject opRow(const QString &field, const QString &before, const QString &after)
{
    QJsonObject o;
    o[QStringLiteral("field")] = field;
    o[QStringLiteral("before")] = before;
    o[QStringLiteral("after")] = after;
    return o;
}

static QString opRowsJson(const QJsonArray &rows)
{
    return QString::fromUtf8(QJsonDocument(rows).toJson(QJsonDocument::Compact));
}

// 项目资料「关联产品」可能来自表单数组、JSON 字符串或旧版逗号文本，统一解析成 id 列表。
static QList<int> landingProductIds(const QJsonValue &v)
{
    QList<int> ids;
    const auto add = [&ids](int id) {
        if (id > 0 && !ids.contains(id)) ids.append(id);
    };
    if (v.isArray()) {
        for (const QJsonValue &x : v.toArray()) add(x.toInt());
        return ids;
    }
    QString s = v.toString();
    if (s.isEmpty()) return ids;
    s.remove(QLatin1Char('[')).remove(QLatin1Char(']'));
    s.replace(QLatin1Char(';'), QLatin1Char(','))
     .replace(QLatin1Char('/'), QLatin1Char(','))
     .replace(QLatin1Char(' '), QLatin1Char(','));
    const QStringList parts = s.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &part : parts) add(part.trimmed().toInt());
    return ids;
}

DatabaseManager &DatabaseManager::instance()
{
    static DatabaseManager inst;
    return inst;
}

DatabaseManager::DatabaseManager(QObject *parent) : QObject(parent) {}

QStringList DatabaseManager::categories()
{
    return {QStringLiteral("控制器"), QStringLiteral("电器盒"), QStringLiteral("开关"),
            QStringLiteral("传感器"), QStringLiteral("仪表"),   QStringLiteral("线束"),
            QStringLiteral("方向盘")};
}

QString DatabaseManager::defaultStorageRoot()
{
    return QStringLiteral("E:/HouYawei/0000图纸");
}

QString DatabaseManager::readStorageRoot()
{
    QSettings s;
    const QString v = s.value(QStringLiteral("storage/root"), defaultStorageRoot())
                          .toString().trimmed();
    return QDir::cleanPath(v.isEmpty() ? defaultStorageRoot() : v);
}

void DatabaseManager::writeStorageRoot(const QString &root)
{
    QSettings s;
    s.setValue(QStringLiteral("storage/root"), QDir::cleanPath(root));
    s.sync();
}

bool DatabaseManager::localDatabaseReady(QString *err)
{
    if (!isServer())
        return true;

    const auto fail = [err](const QString &text) {
        if (err) *err = text;
        return false;
    };

    QString root = readStorageRoot();
    if (!QDir().mkpath(root) || !QFileInfo(root).isWritable())
        root = defaultStorageRoot();
    if (!QDir().mkpath(root) || !QFileInfo(root).isWritable())
        return fail(QStringLiteral("工作路径不可创建或不可写：%1").arg(root));

    const QString dbDir = QDir::cleanPath(root + QStringLiteral("/数据库"));
    if (!QDir().mkpath(dbDir) || !QFileInfo(dbDir).isWritable())
        return fail(QStringLiteral("数据库目录不可创建或不可写：%1").arg(dbDir));

    const QString dbPath = QDir::cleanPath(dbDir + QStringLiteral("/nd_drawings.db"));
    if (QFileInfo::exists(dbPath) && !QFileInfo(dbPath).isWritable())
        return fail(QStringLiteral("数据库文件不可写：%1").arg(dbPath));
    // 已保存为服务器但没有明确工作路径、默认位置也没有数据库时，通常是新电脑误选了服务器。
    if (!QSettings().contains(QStringLiteral("storage/root")) && !QFileInfo::exists(dbPath))
        return fail(QStringLiteral("尚未配置服务器工作路径，默认位置也没有数据库；请确认本机角色。"));
    return true;
}

// ---- 服务器 / 客户端角色（本机 QSettings 配置）----
QString DatabaseManager::systemRole()
{
    const QString r = QSettings().value(QStringLiteral("system/role"),
                                        QStringLiteral("server")).toString();
    return r == QLatin1String("client") ? QStringLiteral("client") : QStringLiteral("server");
}

void DatabaseManager::setSystemRole(const QString &role)
{
    QSettings s;
    s.setValue(QStringLiteral("system/role"),
               role == QLatin1String("client") ? QStringLiteral("client") : QStringLiteral("server"));
    s.sync();
}

bool DatabaseManager::isServer()
{
    return systemRole() == QLatin1String("server");
}

QString DatabaseManager::serverHost()
{
    // 客户端模式默认连接 192.168.1.233；用户仍可在「设置 → 本机角色 / 服务器连接」修改
    return QSettings().value(QStringLiteral("server/host"),
                             QStringLiteral("192.168.1.233")).toString().trimmed();
}

void DatabaseManager::setServerHost(const QString &host)
{
    QSettings s;
    s.setValue(QStringLiteral("server/host"), host.trimmed());
    s.sync();
}

int DatabaseManager::serverPort()
{
    return QSettings().value(QStringLiteral("server/port"), 8080).toInt();
}

void DatabaseManager::setServerPort(int port)
{
    QSettings s;
    s.setValue(QStringLiteral("server/port"), port > 0 ? port : 8080);
    s.sync();
}

QString DatabaseManager::storageRoot() const { return m_storageRoot; }

QSqlDatabase DatabaseManager::database() const { return m_db; }

QString DatabaseManager::dbDirectory() const { return m_dbDir; }

QString DatabaseManager::databaseFilePath() const
{
    return m_dbDir.isEmpty() ? QString()
        : QDir::cleanPath(m_dbDir + QStringLiteral("/nd_drawings.db"));
}

QString DatabaseManager::backupDirectory() const
{
    return m_dbDir.isEmpty() ? QString()
        : QDir::cleanPath(m_dbDir + QStringLiteral("/备份"));
}

bool DatabaseManager::init()
{
    // 客户端：本机不创建、不打开 SQLite，也不建图纸目录，全部数据通过服务器主机读写
    if (!isServer()) {
        m_storageRoot.clear();
        m_dbDir.clear();
        RemoteApiClient::instance().configure(serverHost(), serverPort());
        // 不要在这里 ping：init() 在 MainWindow show 之前执行，同步 QEventLoop 会卡住首帧。
        // 首轮探测统一由 MainWindow::startInitialLoad() 在窗口首帧绘制后执行。
        return true;
    }

    // 工作路径可在「设置 → 工作路径」选择，保存在 QSettings；
    // 目录不可写或盘符失效时自动回退默认路径，避免程序启动即失败。
    QString root = readStorageRoot();
    if (!QDir().mkpath(root) || !QFileInfo(root).isWritable())
        root = defaultStorageRoot();
    m_storageRoot = QDir::cleanPath(root);
    QDir().mkpath(m_storageRoot);

    // 数据库统一存放在「图纸根目录/数据库」下
    m_dbDir = QDir::cleanPath(m_storageRoot + QStringLiteral("/数据库"));
    QDir().mkpath(m_dbDir);
    const QString newDb = m_dbDir + QStringLiteral("/nd_drawings.db");

    // 历史兼容：原库在程序目录 data/nd_drawings.db，首次启动自动迁移到新位置（含 WAL/SHM）
    const QString oldDb = QDir::cleanPath(
        QCoreApplication::applicationDirPath() + QStringLiteral("/data/nd_drawings.db"));
    if (!QFile::exists(newDb) && QFile::exists(oldDb)) {
        const auto migrateOne = [&](const QString &src, const QString &dst) {
            if (QFile::exists(src) && QFile::copy(src, dst)) QFile::remove(src);
        };
        migrateOne(oldDb, newDb);
        migrateOne(oldDb + QStringLiteral("-wal"), newDb + QStringLiteral("-wal"));
        migrateOne(oldDb + QStringLiteral("-shm"), newDb + QStringLiteral("-shm"));
        QDir().rmdir(QCoreApplication::applicationDirPath() + QStringLiteral("/data"));
    }

    // 启动失败后可能重新选择角色再初始化：先释放旧的默认连接，避免重复连接名。
    const QString connName = QLatin1String(QSqlDatabase::defaultConnection);
    if (QSqlDatabase::contains(connName))
        QSqlDatabase::removeDatabase(connName);

    m_db = QSqlDatabase::addDatabase("QSQLITE");
    m_db.setDatabaseName(newDb);
    if (!m_db.open()) {
        qWarning() << "open db failed:" << m_db.lastError().text();
        return false;
    }
    createTables();
    // 整个根目录被搬到新位置后，按库里记录的上次根目录重写图纸绝对路径，
    // 避免 pruneMissingDrawings() 把有效记录当成孤儿删掉
    QSqlQuery rootQ(m_db);
    QString oldRoot;
    if (rootQ.exec(QStringLiteral("SELECT value FROM app_meta WHERE key='storage_root'"))
        && rootQ.next())
        oldRoot = rootQ.value(0).toString();
    if (!oldRoot.isEmpty() && oldRoot != QDir::fromNativeSeparators(m_storageRoot))
        relocateDrawingPaths(oldRoot);
    syncStoredRoot();

    migrateLegacyProductTable();
    // 旧的两段改名迁移已合并：只修正目录、保留原文件名，收敛后幂等，
    // 不再每次启动用「当前时间戳」重算目标名导致反复重命名。
    renameDrawingsByNameModel();
    dedupeDrawings();
    dedupeQtyLogsByDay(); // 同一产品同一天只保留一条数量记录（历史重复清理 + 唯一约束）
    pruneMissingDrawings(); // 清理文件已丢失的孤儿记录（放在重命名之后，先尽量修复路径）
    seedDefaults();
    seedChipData(); // 首次启动把 Excel 数据（已转成 JSON 资源）灌入 chip_item
    migrateHwSwToExt();
    return true;
}

// 整个根目录搬到新路径时，把 drawing.file_path 的旧根前缀换成新根
void DatabaseManager::relocateDrawingPaths(const QString &oldRoot)
{
    const QString oldPrefix = QDir::fromNativeSeparators(QDir::cleanPath(oldRoot));
    const QString newPrefix = QDir::fromNativeSeparators(m_storageRoot);
    if (oldPrefix.isEmpty() || oldPrefix == newPrefix)
        return;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "UPDATE drawing SET file_path=? || substr(file_path, length(?) + 1) "
        "WHERE instr(file_path, ?)=1"));
    q.addBindValue(newPrefix);
    q.addBindValue(oldPrefix);
    q.addBindValue(oldPrefix);
    if (q.exec())
        qInfo() << "工作路径变更，已重定位图纸记录" << q.numRowsAffected()
                << "条：" << oldPrefix << "→" << newPrefix;
}

// 把当前工作路径记进数据库（随库一起复制，搬迁后才知道旧根是什么）
void DatabaseManager::syncStoredRoot()
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "INSERT INTO app_meta(key,value) VALUES('storage_root',?) "
        "ON CONFLICT(key) DO UPDATE SET value=excluded.value"));
    q.addBindValue(QDir::fromNativeSeparators(m_storageRoot));
    q.exec();
}

// 用 SQLite 自身的 VACUUM INTO 生成一致性快照；旧版本 SQLite 不支持时回退为文件复制
QJsonArray DatabaseManager::techQuery(const QString &kind, const QJsonObject &args,
                                      QString *err)
{
    if (err) err->clear();
    if (!isServer())
        return RemoteApiClient::instance().techQuery(kind, args, err);
    if (!m_db.isOpen()) {
        if (err) *err = QStringLiteral("数据库未打开");
        return QJsonArray();
    }

    const auto rowJson = [](const QSqlQuery &q) {
        QJsonObject o;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            o[rec.fieldName(i)] = QJsonValue::fromVariant(q.value(i));
        return o;
    };

    QString sql;
    int projectId = args.value(QStringLiteral("project_id")).toInt(-1);

    // 网页端项目落地看板：一次请求返回项目、当前评审、生效零件版本、快照、资料、更改、开模。
    // 只读汇总，不做任何写入；生产 / 质量 / 采购在网页上无审批入口。
    if (kind == QLatin1String("landing_status")) {
        const auto fetch = [&](const QString &sqlText, const QVariant &bind = QVariant()) {
            QJsonArray rows;
            QSqlQuery q(m_db);
            q.prepare(sqlText);
            if (bind.isValid()) q.addBindValue(bind);
            if (q.exec()) {
                while (q.next()) rows.append(rowJson(q));
            }
            return rows;
        };
        const QJsonArray projects = fetch(QStringLiteral(
            "SELECT * FROM tech_landing_project ORDER BY id DESC"));
        int pid = projectId;
        if (pid <= 0 && !projects.isEmpty())
            pid = projects.first().toObject().value(QStringLiteral("id")).toInt();
        QJsonObject out;
        out[QStringLiteral("projects")] = projects;
        QJsonObject project;
        for (const QJsonValue &v : projects) {
            if (v.toObject().value(QStringLiteral("id")).toInt() == pid) {
                project = v.toObject();
                break;
            }
        }
        out[QStringLiteral("project")] = project;
        const QJsonArray reviews = fetch(QStringLiteral(
            "SELECT * FROM tech_landing_review WHERE project_id=? "
            "ORDER BY review_date DESC,id DESC"), pid);
        QJsonObject currentReview;
        for (const QJsonValue &v : reviews) {
            const QJsonObject r = v.toObject();
            if (r.value(QStringLiteral("is_current")).toInt() == 1) {
                currentReview = r;
                break;
            }
        }
        out[QStringLiteral("reviews")] = reviews;
        out[QStringLiteral("current_review")] = currentReview;
        out[QStringLiteral("snapshot")] = fetch(QStringLiteral(
            "SELECT * FROM tech_landing_review_part WHERE review_id=? ORDER BY id"),
            currentReview.value(QStringLiteral("id")).toInt(-1));
        // 电子评审单明细：本项目全部评审轮次的「物料 → 问题 → 改进要求」，
        // 网页端按计划/型号 + 图纸版本 + 物料号分组展示，不复制零件主数据。
        out[QStringLiteral("review_findings")] = fetch(QStringLiteral(
            "SELECT * FROM tech_landing_review_finding WHERE project_id=? ORDER BY part_no,id"), pid);
        out[QStringLiteral("parts")] = fetch(QStringLiteral(
            "SELECT * FROM tech_landing_part WHERE project_id=? ORDER BY part_no,id"), pid);
        // 网页端要能看全部项目资料（含历史版本），是否当前生效由页面自己标记。
        out[QStringLiteral("docs")] = fetch(QStringLiteral(
            "SELECT * FROM tech_landing_doc WHERE project_id=? ORDER BY doc_type,id DESC"), pid);
        // 项目主表与「产品图纸」资料都可关联产品库：一次取回这些产品已有的图纸，网页只读展示，
        // 不复制图纸文件，也不在项目资料里另存一份图纸版本。
        QJsonArray linkedDrawings;
        QList<int> seenProducts;
        const auto appendProductDrawings = [&](int productId, const QString &source) {
            if (productId <= 0 || seenProducts.contains(productId)) return;
            seenProducts.append(productId);
            QSqlQuery pq(m_db);
            pq.prepare(QStringLiteral("SELECT category,model,name FROM product WHERE id=?"));
            pq.addBindValue(productId);
            if (!pq.exec() || !pq.next()) return;
            const QString category = pq.value(QStringLiteral("category")).toString();
            const QString model = pq.value(QStringLiteral("model")).toString();
            const QString productName = pq.value(QStringLiteral("name")).toString();
            QSqlQuery dq(m_db);
            dq.prepare(QStringLiteral(
                "SELECT id,dtype,format,drawing_date FROM drawing WHERE product_id=? "
                "ORDER BY drawing_date DESC,id DESC"));
            dq.addBindValue(productId);
            if (!dq.exec()) return;
            while (dq.next()) {
                const int drawingId = dq.value(QStringLiteral("id")).toInt();
                QJsonObject x;
                x[QStringLiteral("product_id")] = productId;
                x[QStringLiteral("category")] = category;
                x[QStringLiteral("model")] = model;
                x[QStringLiteral("product_name")] = productName;
                x[QStringLiteral("source")] = source;
                x[QStringLiteral("id")] = drawingId;
                x[QStringLiteral("type")] =
                    dq.value(QStringLiteral("dtype")).toInt() == 0
                        ? QStringLiteral("下发图") : QStringLiteral("会签图");
                x[QStringLiteral("format")] = dq.value(QStringLiteral("format")).toString();
                x[QStringLiteral("drawing_date")] =
                    dq.value(QStringLiteral("drawing_date")).toString().left(10);
                x[QStringLiteral("url")] = QStringLiteral("/drawing?id=%1").arg(drawingId);
                linkedDrawings.append(x);
            }
        };
        for (int productId : landingProductIds(project.value(QStringLiteral("product_ids"))))
            appendProductDrawings(productId, QStringLiteral("项目关联"));
        for (const QJsonValue &dv : out.value(QStringLiteral("docs")).toArray()) {
            const QJsonObject doc = dv.toObject();
            if (doc.value(QStringLiteral("doc_type")).toString() != QStringLiteral("产品图纸"))
                continue;
            for (int productId : landingProductIds(doc.value(QStringLiteral("product_ids"))))
                appendProductDrawings(productId, QStringLiteral("资料关联"));
        }
        out[QStringLiteral("linked_drawings")] = linkedDrawings;
        out[QStringLiteral("changes")] = fetch(QStringLiteral(
            "SELECT * FROM tech_landing_change WHERE project_id=? ORDER BY id DESC"), pid);
        out[QStringLiteral("molds")] = fetch(QStringLiteral(
            "SELECT m.*,p.part_name FROM tech_landing_mold m "
            "LEFT JOIN tech_landing_part p ON p.id=m.part_id "
            "WHERE m.project_id=? ORDER BY m.id DESC"), pid);
        out[QStringLiteral("part_changes")] = fetch(QStringLiteral(
            "SELECT r.*,p.part_name,p.current_version FROM tech_landing_part_rev r "
            "LEFT JOIN tech_landing_part p ON p.id=r.part_id "
            "WHERE r.project_id=? ORDER BY r.change_date DESC,r.id DESC"), pid);
        QJsonArray result;
        result.append(out);
        return result;
    }

    if (kind == QLatin1String("list_confirms")) {
        sql = QStringLiteral("SELECT * FROM tech_confirm ORDER BY record_date DESC,id DESC");
    } else if (kind == QLatin1String("list_notices")) {
        sql = QStringLiteral("SELECT * FROM tech_notice ORDER BY record_date DESC,id DESC");
    } else if (kind == QLatin1String("list_projects")) {
        // plan_count / last_item_date 供项目列表区分「有计划 / 无计划」并按近期工作日志排序。
        sql = QStringLiteral(
            "SELECT p.*,"
            "(SELECT COUNT(*) FROM tech_project_plan WHERE project_id=p.id) AS plan_count,"
            "(SELECT MAX(item_date) FROM tech_project_item WHERE project_id=p.id) AS last_item_date "
            "FROM tech_project p ORDER BY p.id DESC");
    } else if (kind == QLatin1String("list_items")) {
        sql = QStringLiteral("SELECT * FROM tech_project_item WHERE project_id=? ORDER BY item_date DESC,id DESC");
    } else if (kind == QLatin1String("list_issues")) {
        sql = QStringLiteral("SELECT * FROM tech_project_issue WHERE project_id=? ORDER BY found_date DESC,id DESC");
    } else if (kind == QLatin1String("list_plans")) {
        sql = QStringLiteral("SELECT * FROM tech_project_plan WHERE project_id=? ORDER BY sort_no,id");
    } else if (kind == QLatin1String("list_plan_logs")) {
        sql = QStringLiteral("SELECT * FROM tech_project_plan_log WHERE plan_id=? ORDER BY id DESC");
    } else if (kind == QLatin1String("list_due_plans")) {
        sql = QStringLiteral(
            "SELECT p.*,pr.project_name FROM tech_project_plan p "
            "JOIN tech_project pr ON pr.id=p.project_id "
            "WHERE p.status<>'完成' AND p.planned_date<>'' AND date(p.planned_date)<=date('now') "
            "ORDER BY p.planned_date,pr.project_name");
    } else if (kind == QLatin1String("list_due_issues")) {
        sql = QStringLiteral(
            "SELECT i.*,pr.project_name FROM tech_project_issue i "
            "JOIN tech_project pr ON pr.id=i.project_id "
            "WHERE i.status NOT IN ('已解决','关闭') AND i.due_date<>'' "
            "AND date(i.due_date)<=date('now') ORDER BY i.due_date,pr.project_name");
    } else if (kind == QLatin1String("list_landing_projects")) {
        sql = QStringLiteral("SELECT * FROM tech_landing_project ORDER BY id DESC");
    } else if (kind == QLatin1String("list_landing_docs")) {
        sql = QStringLiteral("SELECT * FROM tech_landing_doc WHERE project_id=? "
                             "ORDER BY doc_type,id DESC");
    } else if (kind == QLatin1String("list_landing_parts")) {
        sql = QStringLiteral("SELECT * FROM tech_landing_part WHERE project_id=? "
                             "ORDER BY part_no,id");
    } else if (kind == QLatin1String("list_landing_part_revs")) {
        sql = QStringLiteral("SELECT * FROM tech_landing_part_rev WHERE part_id=? "
                             "ORDER BY change_date DESC,id DESC");
    } else if (kind == QLatin1String("list_landing_part_changes")) {
        sql = QStringLiteral(
            "SELECT r.*,p.part_name,p.current_version FROM tech_landing_part_rev r "
            "LEFT JOIN tech_landing_part p ON p.id=r.part_id "
            "WHERE r.project_id=? ORDER BY r.change_date DESC,r.id DESC");
    } else if (kind == QLatin1String("list_landing_molds")) {
        sql = QStringLiteral("SELECT m.*,p.part_name FROM tech_landing_mold m "
                             "LEFT JOIN tech_landing_part p ON p.id=m.part_id "
                             "WHERE m.part_id=? ORDER BY m.id DESC");
    } else if (kind == QLatin1String("list_landing_mold_all")) {
        sql = QStringLiteral("SELECT m.*,p.part_name FROM tech_landing_mold m "
                             "LEFT JOIN tech_landing_part p ON p.id=m.part_id "
                             "WHERE m.project_id=? ORDER BY m.id DESC");
    } else if (kind == QLatin1String("list_landing_reviews")) {
        sql = QStringLiteral("SELECT * FROM tech_landing_review WHERE project_id=? "
                             "ORDER BY review_date DESC,id DESC");
    } else if (kind == QLatin1String("list_landing_review_parts")) {
        sql = QStringLiteral("SELECT * FROM tech_landing_review_part WHERE review_id=? ORDER BY id");
    } else if (kind == QLatin1String("list_landing_review_findings")) {
        sql = QStringLiteral("SELECT * FROM tech_landing_review_finding WHERE review_id=? "
                             "ORDER BY part_no,id");
    } else if (kind == QLatin1String("list_landing_changes")) {
        sql = QStringLiteral("SELECT * FROM tech_landing_change WHERE project_id=? ORDER BY id DESC");
    } else {
        if (err) *err = QStringLiteral("未知技术查询：%1").arg(kind);
        return QJsonArray();
    }

    QSqlQuery q(m_db);
    q.prepare(sql);
    static const QSet<QString> byProjectKinds = {
        QStringLiteral("list_items"), QStringLiteral("list_issues"),
        QStringLiteral("list_plans"), QStringLiteral("list_landing_docs"),
        QStringLiteral("list_landing_parts"), QStringLiteral("list_landing_part_changes"),
        QStringLiteral("list_landing_mold_all"), QStringLiteral("list_landing_reviews"),
        QStringLiteral("list_landing_changes")};
    if (byProjectKinds.contains(kind))
        q.addBindValue(projectId);
    else if (kind == QLatin1String("list_plan_logs"))
        q.addBindValue(args.value(QStringLiteral("plan_id")).toInt(-1));
    else if (kind == QLatin1String("list_landing_part_revs")
             || kind == QLatin1String("list_landing_molds"))
        q.addBindValue(args.value(QStringLiteral("part_id")).toInt(-1));
    else if (kind == QLatin1String("list_landing_review_parts")
             || kind == QLatin1String("list_landing_review_findings"))
        q.addBindValue(args.value(QStringLiteral("review_id")).toInt(-1));
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return QJsonArray();
    }
    QJsonArray out;
    while (q.next())
        out.append(rowJson(q));
    return out;
}

bool DatabaseManager::techWrite(const QString &kind, const QJsonObject &args, QString *err)
{
    if (err) err->clear();
    if (!isServer())
        return RemoteApiClient::instance().techWrite(kind, args, err);
    if (!m_db.isOpen()) {
        if (err) *err = QStringLiteral("数据库未打开");
        return false;
    }

    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    const auto str = [&args](const QString &key, const QString &def = QString()) {
        const QJsonValue v = args.value(key);
        return (v.isUndefined() || v.isNull()) ? def : v.toString();
    };
    const auto num = [&args](const QString &key, int def = 0) {
        return args.value(key).toInt(def);
    };
    const auto fail = [err](const QString &text) {
        if (err) *err = text;
        return false;
    };

    auto saveRow = [&](const QString &table, const QStringList &cols,
                       const QString &action, const QString &name, int *outId = nullptr) -> bool {
        const int id = num(QStringLiteral("id"));
        QStringList fields;
        QVariantList vals;
        for (const QString &c : cols) {
            fields << c + QStringLiteral("=?");
            const QJsonValue jv = args.value(c);
            // QJsonArray / QJsonObject 直接绑到 SQLite 会变成空值；统一存成紧凑 JSON 文本。
            if (jv.isArray())
                vals << QString::fromUtf8(QJsonDocument(jv.toArray()).toJson(QJsonDocument::Compact));
            else if (jv.isObject())
                vals << QString::fromUtf8(QJsonDocument(jv.toObject()).toJson(QJsonDocument::Compact));
            else
                vals << jv.toVariant();
        }
        QSqlQuery q(m_db);
        bool ok = false;
        if (id > 0) {
            QString sql = QStringLiteral("UPDATE %1 SET ").arg(table)
                + fields.join(QStringLiteral(",")) + QStringLiteral(",updated_at=? WHERE id=?");
            q.prepare(sql);
            for (const QVariant &v : vals) q.addBindValue(v);
            q.addBindValue(now);
            q.addBindValue(id);
            ok = q.exec();
        } else {
            QStringList placeholders;
            for (int i = 0; i < cols.size(); ++i)
                placeholders << QStringLiteral("?");
            QString sql = QStringLiteral("INSERT INTO %1(").arg(table)
                + cols.join(QStringLiteral(",")) + QStringLiteral(",created_at,updated_at) VALUES(")
                + placeholders.join(QStringLiteral(","))
                + QStringLiteral(",?,?)");
            q.prepare(sql);
            for (const QVariant &v : vals) q.addBindValue(v);
            q.addBindValue(now);
            q.addBindValue(now);
            ok = q.exec();
        }
        if (!ok)
            return fail(q.lastError().text());
        if (outId)
            *outId = (id > 0) ? id : q.lastInsertId().toInt();

        QJsonArray rows;
        rows.append(opRow(QStringLiteral("记录"),
                          id > 0 ? QString::number(id) : QStringLiteral("（新增）"),
                          id > 0 ? QString::number(id) : QString::number(q.lastInsertId().toInt())));
        addOpLog(action, QString(), name, opRowsJson(rows));
        return true;
    };

    auto deleteRow = [&](const QString &table, const QString &action, const QString &name) -> bool {
        const int id = num(QStringLiteral("id"));
        if (id <= 0) return fail(QStringLiteral("缺少记录 id"));
        QSqlQuery q(m_db);
        q.prepare(QStringLiteral("DELETE FROM %1 WHERE id=?").arg(table));
        q.addBindValue(id);
        if (!q.exec()) return fail(q.lastError().text());
        QJsonArray rows;
        rows.append(opRow(QStringLiteral("记录"), QString::number(id), QStringLiteral("（已删除）")));
        addOpLog(action, QString(), name, opRowsJson(rows));
        return true;
    };

    // 项目落地：删除父记录时连带清理子表，避免留下孤儿数据。
    auto deleteLandingChildren = [&](const QString &table, const QString &field, int value) {
        QSqlQuery q(m_db);
        q.prepare(QStringLiteral("DELETE FROM %1 WHERE %2=?").arg(table, field));
        q.addBindValue(value);
        return q.exec();
    };

    // 评审快照：从「采购图纸 → 零件号」的当前版本生成「本次评审采用的零件版本清单」。
    // 与上一轮快照逐零件对比，只有本次真正改过图纸版本的零件标记「是」。
    auto buildLandingSnapshot = [&](int reviewId, int landingProjectId, bool force) -> bool {
        if (reviewId <= 0) return fail(QStringLiteral("缺少评审记录 id"));
        QSqlQuery exist(m_db);
        exist.prepare(QStringLiteral(
            "SELECT COUNT(*) FROM tech_landing_review_part WHERE review_id=?"));
        exist.addBindValue(reviewId);
        if (!exist.exec()) return fail(exist.lastError().text());
        if (exist.next() && exist.value(0).toInt() > 0 && !force)
            return true; // 已生成过就不覆盖人工核对结果

        QHash<QString, QString> prevVersions;
        bool hasPrev = false;
        QSqlQuery prev(m_db);
        prev.prepare(QStringLiteral(
            "SELECT id FROM tech_landing_review WHERE project_id=? AND id<>? "
            "ORDER BY review_date DESC,id DESC LIMIT 1"));
        prev.addBindValue(landingProjectId);
        prev.addBindValue(reviewId);
        if (prev.exec() && prev.next()) {
            const int prevId = prev.value(0).toInt();
            QSqlQuery lines(m_db);
            lines.prepare(QStringLiteral(
                "SELECT part_no,drawing_version FROM tech_landing_review_part WHERE review_id=?"));
            lines.addBindValue(prevId);
            if (lines.exec()) {
                while (lines.next())
                    prevVersions.insert(lines.value(0).toString(), lines.value(1).toString());
            }
            hasPrev = true;
        }

        QSqlQuery parts(m_db);
        parts.prepare(QStringLiteral(
            "SELECT id,part_no,part_name,current_version FROM tech_landing_part "
            "WHERE project_id=? ORDER BY part_no,id"));
        parts.addBindValue(landingProjectId);
        if (!parts.exec()) return fail(parts.lastError().text());
        if (!deleteLandingChildren(QStringLiteral("tech_landing_review_part"),
                                   QStringLiteral("review_id"), reviewId))
            return fail(QStringLiteral("清理旧评审快照失败"));

        int count = 0;
        while (parts.next()) {
            const QString partNo = parts.value(1).toString();
            const QString version = parts.value(3).toString();
            const bool changed = !hasPrev || !prevVersions.contains(partNo)
                                 || prevVersions.value(partNo) != version;
            QSqlQuery ins(m_db);
            ins.prepare(QStringLiteral(
                "INSERT INTO tech_landing_review_part("
                "review_id,project_id,part_id,part_no,part_name,drawing_version,changed,remark,created_at)"
                " VALUES(?,?,?,?,?,?,?,?,?)"));
            ins.addBindValue(reviewId);
            ins.addBindValue(landingProjectId);
            ins.addBindValue(parts.value(0).toInt());
            ins.addBindValue(partNo);
            ins.addBindValue(parts.value(2).toString());
            ins.addBindValue(version);
            ins.addBindValue(changed ? QStringLiteral("是") : QStringLiteral("否"));
            ins.addBindValue(changed ? QString() : QStringLiteral("沿用上一轮版本"));
            ins.addBindValue(now);
            if (!ins.exec()) return fail(ins.lastError().text());
            ++count;
        }
        QJsonArray rows;
        rows.append(opRow(QStringLiteral("评审记录"), QString(), QString::number(reviewId)));
        rows.append(opRow(QStringLiteral("采用零件版本数"), QString(), QString::number(count)));
        addOpLog(QStringLiteral("生成评审零件版本快照"), QString(),
                 QStringLiteral("评审 %1").arg(reviewId), opRowsJson(rows));
        return true;
    };

    if (kind == QLatin1String("save_confirm")) {
        args[QStringLiteral("due_date")] = str(QStringLiteral("due_date"));
        // 创建人只在首次保存时确定，后续修改沿用原值；老记录缺值时补当前账号。
        if (str(QStringLiteral("created_by")).isEmpty())
            args[QStringLiteral("created_by")] = currentOperator();
        return saveRow(QStringLiteral("tech_confirm"),
                       {QStringLiteral("record_date"), QStringLiteral("person_name"),
                        QStringLiteral("summary"), QStringLiteral("details"),
                        QStringLiteral("our_reply"), QStringLiteral("status"),
                        QStringLiteral("due_date"), QStringLiteral("created_by")},
                       num(QStringLiteral("id")) > 0 ? QStringLiteral("修改技术确认")
                                                     : QStringLiteral("新增技术确认"),
                       str(QStringLiteral("person_name")));
    }
    if (kind == QLatin1String("delete_confirm"))
        return deleteRow(QStringLiteral("tech_confirm"), QStringLiteral("删除技术确认"),
                         str(QStringLiteral("person_name")));
    if (kind == QLatin1String("save_notice"))
        return saveRow(QStringLiteral("tech_notice"),
                       {QStringLiteral("record_date"), QStringLiteral("person_name"),
                        QStringLiteral("product_ids"), QStringLiteral("product_text"),
                        QStringLiteral("summary"), QStringLiteral("details")},
                       num(QStringLiteral("id")) > 0 ? QStringLiteral("修改技术通知")
                                                     : QStringLiteral("新增技术通知"),
                       str(QStringLiteral("product_text")));
    if (kind == QLatin1String("delete_notice"))
        return deleteRow(QStringLiteral("tech_notice"), QStringLiteral("删除技术通知"),
                         str(QStringLiteral("product_text")));
    if (kind == QLatin1String("save_project")) {
        QJsonObject a = args;
        const QString noPlan = a.value(QStringLiteral("no_plan")).toString();
        if (noPlan == QStringLiteral("是"))
            a[QStringLiteral("no_plan")] = true;
        else if (noPlan == QStringLiteral("否"))
            a[QStringLiteral("no_plan")] = false;
        return saveRow(QStringLiteral("tech_project"),
                       {QStringLiteral("project_name"), QStringLiteral("project_code"),
                        QStringLiteral("category"), QStringLiteral("owner"),
                        QStringLiteral("customer"), QStringLiteral("status"),
                        QStringLiteral("target_date"),
                        QStringLiteral("no_plan"), QStringLiteral("description")},
                       num(QStringLiteral("id")) > 0 ? QStringLiteral("修改项目")
                                                     : QStringLiteral("新增项目"),
                       str(QStringLiteral("project_name")));
    }
    if (kind == QLatin1String("set_project_fold")) {
        // 只改折叠偏好，不刷 updated_at：手动折叠不算项目动态，不能重置“两个月未更新”计时。
        const int id = num(QStringLiteral("id"));
        if (id <= 0) return fail(QStringLiteral("缺少项目 id"));
        const int state = qBound(0, num(QStringLiteral("fold_state")), 2);
        QSqlQuery q(m_db);
        q.prepare(QStringLiteral("UPDATE tech_project SET fold_state=? WHERE id=?"));
        q.addBindValue(state);
        q.addBindValue(id);
        if (!q.exec()) return fail(q.lastError().text());
        const QString label = state == 1 ? QStringLiteral("归类到折叠")
                            : state == 2 ? QStringLiteral("移出分组")
                                         : QStringLiteral("自动归类");
        QJsonArray rows;
        rows.append(opRow(QStringLiteral("折叠状态"), QString(), label));
        addOpLog(QStringLiteral("项目折叠"), str(QStringLiteral("project_name")),
                 QStringLiteral("项目 %1").arg(id), opRowsJson(rows));
        return true;
    }
    if (kind == QLatin1String("delete_project")) {
        const int id = num(QStringLiteral("id"));
        if (id <= 0) return fail(QStringLiteral("缺少项目 id"));
        QStringList tables = {QStringLiteral("tech_project_plan_log"),
                              QStringLiteral("tech_project_plan"),
                              QStringLiteral("tech_project_issue"),
                              QStringLiteral("tech_project_item")};
        for (const QString &t : tables) {
            QSqlQuery q(m_db);
            q.prepare(QStringLiteral("DELETE FROM %1 WHERE project_id=?").arg(t));
            q.addBindValue(id);
            if (t == QLatin1String("tech_project_plan_log"))
                q.prepare(QStringLiteral(
                    "DELETE FROM tech_project_plan_log WHERE plan_id IN "
                    "(SELECT id FROM tech_project_plan WHERE project_id=?)"));
            q.addBindValue(id);
            q.exec();
        }
        QSqlQuery q(m_db);
        q.prepare(QStringLiteral("DELETE FROM tech_project WHERE id=?"));
        q.addBindValue(id);
        if (!q.exec()) return fail(q.lastError().text());
        QJsonArray rows;
        rows.append(opRow(QStringLiteral("项目"), QString::number(id), QStringLiteral("（已删除）")));
        addOpLog(QStringLiteral("删除项目"), QString(), str(QStringLiteral("project_name")),
                 opRowsJson(rows));
        return true;
    }
    if (kind == QLatin1String("save_item"))
        return saveRow(QStringLiteral("tech_project_item"),
                       {QStringLiteral("project_id"), QStringLiteral("category"),
                        QStringLiteral("title"), QStringLiteral("content"),
                        QStringLiteral("status"), QStringLiteral("owner"),
                        QStringLiteral("item_date")},
                       num(QStringLiteral("id")) > 0 ? QStringLiteral("修改项目工作日志")
                                                     : QStringLiteral("新增项目工作日志"),
                       str(QStringLiteral("title")));
    if (kind == QLatin1String("delete_item"))
        return deleteRow(QStringLiteral("tech_project_item"), QStringLiteral("删除项目工作日志"),
                         str(QStringLiteral("title")));
    if (kind == QLatin1String("save_issue"))
        return saveRow(QStringLiteral("tech_project_issue"),
                       {QStringLiteral("project_id"), QStringLiteral("issue_type"),
                        QStringLiteral("title"), QStringLiteral("description"),
                        QStringLiteral("severity"), QStringLiteral("status"),
                        QStringLiteral("assignee"), QStringLiteral("found_date"),
                        QStringLiteral("due_date"), QStringLiteral("solution")},
                       num(QStringLiteral("id")) > 0 ? QStringLiteral("修改项目问题")
                                                     : QStringLiteral("新增项目问题"),
                       str(QStringLiteral("title")));
    if (kind == QLatin1String("delete_issue"))
        return deleteRow(QStringLiteral("tech_project_issue"), QStringLiteral("删除项目问题"),
                         str(QStringLiteral("title")));
    if (kind == QLatin1String("save_plan")) {
        const int id = num(QStringLiteral("id"));
        const int projectId = num(QStringLiteral("project_id"));
        const QString planned = str(QStringLiteral("planned_date"));
        QSqlQuery q(m_db);
        if (id > 0) {
            q.prepare(QStringLiteral(
                "UPDATE tech_project_plan SET node_name=?,planned_date=?,planned_progress=?,"
                "status=?,delay_days=?,delay_reason=?,sort_no=?,updated_at=? WHERE id=?"));
            q.addBindValue(str(QStringLiteral("node_name")));
            q.addBindValue(planned);
            q.addBindValue(num(QStringLiteral("planned_progress")));
            q.addBindValue(str(QStringLiteral("status"), QStringLiteral("待办")));
            q.addBindValue(num(QStringLiteral("delay_days")));
            q.addBindValue(str(QStringLiteral("delay_reason")));
            q.addBindValue(num(QStringLiteral("sort_no")));
            q.addBindValue(now);
            q.addBindValue(id);
        } else {
            QSqlQuery maxQ(m_db);
            int sortNo = 1;
            if (maxQ.exec(QStringLiteral(
                    "SELECT COALESCE(MAX(sort_no),0)+1 FROM tech_project_plan WHERE project_id=?")
                          .arg(projectId))) {
                maxQ.addBindValue(projectId);
                if (maxQ.next()) sortNo = maxQ.value(0).toInt();
            }
            q.prepare(QStringLiteral(
                "INSERT INTO tech_project_plan(project_id,node_name,original_date,planned_date,"
                "planned_progress,status,sort_no,created_at,updated_at) VALUES(?,?,?,?,?,?,?,?,?)"));
            q.addBindValue(projectId);
            q.addBindValue(str(QStringLiteral("node_name")));
            q.addBindValue(planned);
            q.addBindValue(planned);
            q.addBindValue(num(QStringLiteral("planned_progress")));
            q.addBindValue(str(QStringLiteral("status"), QStringLiteral("待办")));
            q.addBindValue(sortNo);
            q.addBindValue(now);
            q.addBindValue(now);
        }
        if (!q.exec()) return fail(q.lastError().text());
        QJsonArray rows;
        rows.append(opRow(QStringLiteral("节点"), QString(), str(QStringLiteral("node_name"))));
        rows.append(opRow(QStringLiteral("计划日期"), QString(), planned));
        addOpLog(id > 0 ? QStringLiteral("修改项目计划") : QStringLiteral("新增项目计划"),
                 QString(), QString::number(projectId), opRowsJson(rows));
        renumberTechProjectPlans(projectId);
        recalcTechProjectProgress(projectId, now);
        return true;
    }
    if (kind == QLatin1String("reorder_plan")) {
        // 把节点与同项目中相邻节点交换顺序（上移/下移），完成节点同样参与。
        const int id = num(QStringLiteral("id"));
        const bool up = str(QStringLiteral("direction")) != QStringLiteral("down");
        QSqlQuery cur(m_db);
        cur.prepare(QStringLiteral("SELECT project_id,sort_no,node_name FROM tech_project_plan WHERE id=?"));
        cur.addBindValue(id);
        if (!cur.exec() || !cur.next()) return fail(QStringLiteral("未找到该计划节点"));
        const int projectId = cur.value(0).toInt();
        const int sortNo = cur.value(1).toInt();
        const QString nodeName = cur.value(2).toString();
        QSqlQuery other(m_db);
        if (up) {
            other.prepare(QStringLiteral(
                "SELECT id,sort_no,node_name FROM tech_project_plan "
                "WHERE project_id=? AND (sort_no<? OR (sort_no=? AND id<?)) "
                "ORDER BY sort_no DESC,id DESC LIMIT 1"));
        } else {
            other.prepare(QStringLiteral(
                "SELECT id,sort_no,node_name FROM tech_project_plan "
                "WHERE project_id=? AND (sort_no>? OR (sort_no=? AND id>?)) "
                "ORDER BY sort_no,id LIMIT 1"));
        }
        other.addBindValue(projectId);
        other.addBindValue(sortNo);
        other.addBindValue(sortNo);
        other.addBindValue(id);
        if (!other.exec() || !other.next())
            return true;   // 已在首/末，无需调整，不报错
        const int otherId = other.value(0).toInt();
        const int otherSort = other.value(1).toInt();
        const QString otherName = other.value(2).toString();
        // 用临时值避免唯一约束冲突（sort_no 无唯一索引，但仍分步更新更安全）
        QSqlQuery u1(m_db), u2(m_db);
        u1.prepare(QStringLiteral("UPDATE tech_project_plan SET sort_no=?,updated_at=? WHERE id=?"));
        u1.addBindValue(-1); u1.addBindValue(now); u1.addBindValue(id);
        if (!u1.exec()) return fail(u1.lastError().text());
        u2.prepare(QStringLiteral("UPDATE tech_project_plan SET sort_no=?,updated_at=? WHERE id=?"));
        u2.addBindValue(sortNo); u2.addBindValue(now); u2.addBindValue(otherId);
        if (!u2.exec()) return fail(u2.lastError().text());
        u1.prepare(QStringLiteral("UPDATE tech_project_plan SET sort_no=?,updated_at=? WHERE id=?"));
        u1.addBindValue(otherSort); u1.addBindValue(now); u1.addBindValue(id);
        if (!u1.exec()) return fail(u1.lastError().text());
        QJsonArray rows;
        rows.append(opRow(QStringLiteral("节点"), nodeName, otherName));
        rows.append(opRow(QStringLiteral("调整"), up ? QStringLiteral("上移") : QStringLiteral("下移"),
                          QStringLiteral("与相邻节点交换顺序")));
        addOpLog(QStringLiteral("调整计划节点顺序"), QString(), QString::number(projectId),
                 opRowsJson(rows));
        renumberTechProjectPlans(projectId);
        recalcTechProjectProgress(projectId, now);
        return true;
    }
    if (kind == QLatin1String("delete_plan")) {
        const int id = num(QStringLiteral("id"));
        int projectId = 0;
        QSqlQuery cur(m_db);
        cur.prepare(QStringLiteral("SELECT project_id FROM tech_project_plan WHERE id=?"));
        cur.addBindValue(id);
        if (cur.exec() && cur.next()) projectId = cur.value(0).toInt();
        QSqlQuery log(m_db);
        log.prepare(QStringLiteral("DELETE FROM tech_project_plan_log WHERE plan_id=?"));
        log.addBindValue(id);
        log.exec();
        if (!deleteRow(QStringLiteral("tech_project_plan"), QStringLiteral("删除项目计划"),
                       str(QStringLiteral("node_name"))))
            return false;
        renumberTechProjectPlans(projectId);
        recalcTechProjectProgress(projectId, now);
        return true;
    }
    if (kind == QLatin1String("complete_plan")) {
        const int id = num(QStringLiteral("id"));
        const QString done = str(QStringLiteral("completed_date"), QDate::currentDate().toString(Qt::ISODate));
        int projectId = 0;
        QSqlQuery cur(m_db);
        cur.prepare(QStringLiteral("SELECT project_id FROM tech_project_plan WHERE id=?"));
        cur.addBindValue(id);
        if (cur.exec() && cur.next()) projectId = cur.value(0).toInt();
        QSqlQuery q(m_db);
        q.prepare(QStringLiteral(
            "UPDATE tech_project_plan SET status='完成',completed_date=?,updated_at=? WHERE id=?"));
        q.addBindValue(done);
        q.addBindValue(now);
        q.addBindValue(id);
        if (!q.exec()) return fail(q.lastError().text());
        QSqlQuery log(m_db);
        log.prepare(QStringLiteral(
            "INSERT INTO tech_project_plan_log(plan_id,change_type,old_date,new_date,delay_days,reason,changed_at,operator)"
            " VALUES(?,?,?,?,?,?,?,?)"));
        log.addBindValue(id);
        log.addBindValue(QStringLiteral("完成"));
        log.addBindValue(str(QStringLiteral("planned_date")));
        log.addBindValue(done);
        log.addBindValue(0);
        log.addBindValue(QString());
        log.addBindValue(now);
        log.addBindValue(currentOperator());
        log.exec();
        QJsonArray rows;
        rows.append(opRow(QStringLiteral("节点"), QString(), str(QStringLiteral("node_name"))));
        rows.append(opRow(QStringLiteral("完成日期"), QString(), done));
        addOpLog(QStringLiteral("项目计划完成"), QString(), str(QStringLiteral("node_name")),
                 opRowsJson(rows));
        renumberTechProjectPlans(projectId);
        recalcTechProjectProgress(projectId, now);
        return true;
    }
    if (kind == QLatin1String("delay_plan")) {
        const int id = num(QStringLiteral("id"));
        const int projectId = num(QStringLiteral("project_id"));
        const int days = num(QStringLiteral("delay_days"));
        const QString reason = str(QStringLiteral("delay_reason")).trimmed();
        if (days <= 0) return fail(QStringLiteral("推迟天数必须大于 0"));
        if (reason.isEmpty()) return fail(QStringLiteral("推迟原因必填"));

        QSqlQuery cur(m_db);
        cur.prepare(QStringLiteral(
            "SELECT planned_date,sort_no,node_name FROM tech_project_plan WHERE id=?"));
        cur.addBindValue(id);
        if (!cur.exec() || !cur.next()) return fail(QStringLiteral("未找到计划节点"));
        const QString oldDate = cur.value(0).toString();
        const int sortNo = cur.value(1).toInt();
        const QString nodeName = cur.value(2).toString();
        const QDate planned = QDate::fromString(oldDate, Qt::ISODate);
        const QString newDate = (planned.isValid() ? planned.addDays(days) : QDate::currentDate().addDays(days))
                                    .toString(Qt::ISODate);

        m_db.transaction();
        QSqlQuery q(m_db);
        q.prepare(QStringLiteral(
            "UPDATE tech_project_plan SET planned_date=?,status='延期',delay_days=delay_days+?,"
            "delay_reason=?,updated_at=? WHERE id=?"));
        q.addBindValue(newDate);
        q.addBindValue(days);
        q.addBindValue(reason);
        q.addBindValue(now);
        q.addBindValue(id);
        if (!q.exec()) { m_db.rollback(); return fail(q.lastError().text()); }

        QSqlQuery later(m_db);
        later.prepare(QStringLiteral(
            "SELECT id,planned_date,node_name FROM tech_project_plan "
            "WHERE project_id=? AND status<>'完成' AND (sort_no>? OR (sort_no=? AND id>?)) "
            "ORDER BY sort_no,id"));
        later.addBindValue(projectId);
        later.addBindValue(sortNo);
        later.addBindValue(sortNo);
        later.addBindValue(id);
        if (!later.exec()) { m_db.rollback(); return fail(later.lastError().text()); }
        struct Later { int id; QString date; QString name; };
        QList<Later> laterRows;
        while (later.next())
            laterRows.append({later.value(0).toInt(), later.value(1).toString(), later.value(2).toString()});
        for (const Later &l : laterRows) {
            const QDate d = QDate::fromString(l.date, Qt::ISODate);
            const QString shifted = (d.isValid() ? d.addDays(days) : QDate::currentDate().addDays(days))
                                        .toString(Qt::ISODate);
            QSqlQuery u(m_db);
            u.prepare(QStringLiteral(
                "UPDATE tech_project_plan SET planned_date=?,status='延期',delay_days=delay_days+?,"
                "delay_reason=?,updated_at=? WHERE id=?"));
            u.addBindValue(shifted);
            u.addBindValue(days);
            u.addBindValue(QStringLiteral("随前序节点 %1 顺延 %2 天").arg(nodeName).arg(days));
            u.addBindValue(now);
            u.addBindValue(l.id);
            u.exec();
            QSqlQuery lg(m_db);
            lg.prepare(QStringLiteral(
                "INSERT INTO tech_project_plan_log(plan_id,change_type,old_date,new_date,delay_days,reason,changed_at,operator)"
                " VALUES(?,?,?,?,?,?,?,?)"));
            lg.addBindValue(l.id);
            lg.addBindValue(QStringLiteral("顺延"));
            lg.addBindValue(l.date);
            lg.addBindValue(shifted);
            lg.addBindValue(days);
            lg.addBindValue(QStringLiteral("随前序节点顺延"));
            lg.addBindValue(now);
            lg.addBindValue(currentOperator());
            lg.exec();
        }
        QSqlQuery lg(m_db);
        lg.prepare(QStringLiteral(
            "INSERT INTO tech_project_plan_log(plan_id,change_type,old_date,new_date,delay_days,reason,changed_at,operator)"
            " VALUES(?,?,?,?,?,?,?,?)"));
        lg.addBindValue(id);
        lg.addBindValue(QStringLiteral("推迟"));
        lg.addBindValue(oldDate);
        lg.addBindValue(newDate);
        lg.addBindValue(days);
        lg.addBindValue(reason);
        lg.addBindValue(now);
        lg.addBindValue(currentOperator());
        lg.exec();
        m_db.commit();

        QJsonArray rows;
        rows.append(opRow(QStringLiteral("节点"), QString(), nodeName));
        rows.append(opRow(QStringLiteral("原计划"), oldDate, newDate));
        rows.append(opRow(QStringLiteral("推迟天数"), QString(), QString::number(days)));
        rows.append(opRow(QStringLiteral("后续顺延"), QString(), QString::number(laterRows.size())));
        rows.append(opRow(QStringLiteral("原因"), QString(), reason));
        addOpLog(QStringLiteral("项目计划推迟"), QString(), nodeName, opRowsJson(rows));
        renumberTechProjectPlans(projectId);
        recalcTechProjectProgress(projectId, now);
        return true;
    }

    // ===== 项目落地 / 量产导入：全部由技术部在 PC 端维护 =====
    if (kind == QLatin1String("save_landing_project")) {
        int newId = 0;
        if (!saveRow(QStringLiteral("tech_landing_project"),
                     {QStringLiteral("project_name"), QStringLiteral("project_code"),
                      QStringLiteral("customer"), QStringLiteral("product_model"),
                      QStringLiteral("product_ids"), QStringLiteral("product_text"),
                      QStringLiteral("current_review"),
                      QStringLiteral("project_status"), QStringLiteral("review_result"),
                      QStringLiteral("produce_status"), QStringLiteral("purchase_status"),
                      QStringLiteral("quality_status"), QStringLiteral("temp_plan"),
                      QStringLiteral("purchase_note"), QStringLiteral("notes")},
                     num(QStringLiteral("id")) > 0 ? QStringLiteral("修改项目落地")
                                                   : QStringLiteral("新增项目落地"),
                     str(QStringLiteral("project_name")), &newId))
            return false;
        // 新建项目落地时自动补一条默认评审记录（当前评审版本、结论「未评审」）。
        // 否则「评审记录」页签是空表，无法修改、无法设为当前评审、也无法生成版本快照。
        if (newId > 0) {
            const QString ver = str(QStringLiteral("current_review"), QStringLiteral("A0"));
            QSqlQuery r(m_db);
            r.prepare(QStringLiteral(
                "INSERT INTO tech_landing_review(project_id,review_version,review_date,"
                "conclusion,produce_allowed,purchase_allowed,is_current,created_at,updated_at)"
                " VALUES(?,?,?,?,?,?,?,?,?)"));
            r.addBindValue(newId);
            r.addBindValue(ver.isEmpty() ? QStringLiteral("A0") : ver);
            r.addBindValue(QDate::currentDate().toString(Qt::ISODate));
            r.addBindValue(QStringLiteral("未评审"));
            r.addBindValue(QStringLiteral("否"));
            r.addBindValue(QStringLiteral("否"));
            r.addBindValue(1);
            r.addBindValue(now);
            r.addBindValue(now);
            if (!r.exec()) return fail(r.lastError().text());
        }
        return true;
    }
    if (kind == QLatin1String("delete_landing_project")) {
        const int id = num(QStringLiteral("id"));
        if (id <= 0) return fail(QStringLiteral("缺少项目 id"));
        const QStringList tables = {
            QStringLiteral("tech_landing_review_finding"),
            QStringLiteral("tech_landing_review_part"), QStringLiteral("tech_landing_review"),
            QStringLiteral("tech_landing_part_rev"), QStringLiteral("tech_landing_mold"),
            QStringLiteral("tech_landing_part"), QStringLiteral("tech_landing_doc"),
            QStringLiteral("tech_landing_change")};
        for (const QString &t : tables)
            deleteLandingChildren(t, QStringLiteral("project_id"), id);
        return deleteRow(QStringLiteral("tech_landing_project"),
                         QStringLiteral("删除项目落地"), str(QStringLiteral("project_name")));
    }
    if (kind == QLatin1String("save_landing_doc"))
        return saveRow(QStringLiteral("tech_landing_doc"),
                       {QStringLiteral("project_id"), QStringLiteral("doc_type"),
                        QStringLiteral("doc_name"), QStringLiteral("doc_version"),
                        QStringLiteral("is_current"), QStringLiteral("review_version"),
                        QStringLiteral("upload_date"), QStringLiteral("uploader"),
                        QStringLiteral("product_ids"), QStringLiteral("product_text"),
                        QStringLiteral("remark"), QStringLiteral("attachment"),
                        QStringLiteral("file_path"), QStringLiteral("stored_name"),
                        QStringLiteral("orig_name")},
                       num(QStringLiteral("id")) > 0 ? QStringLiteral("修改项目资料")
                                                     : QStringLiteral("新增项目资料"),
                       str(QStringLiteral("doc_name")));
    if (kind == QLatin1String("delete_landing_doc"))
        return deleteRow(QStringLiteral("tech_landing_doc"), QStringLiteral("删除项目资料"),
                         str(QStringLiteral("doc_name")));
    if (kind == QLatin1String("save_landing_part"))
        return saveRow(QStringLiteral("tech_landing_part"),
                       {QStringLiteral("project_id"), QStringLiteral("part_no"),
                        QStringLiteral("part_name"), QStringLiteral("current_version"),
                        QStringLiteral("version_status"), QStringLiteral("supplier"),
                        QStringLiteral("effective_date"), QStringLiteral("remark"),
                        QStringLiteral("attachment"), QStringLiteral("drawing_file"),
                        QStringLiteral("drawing_name")},
                       num(QStringLiteral("id")) > 0 ? QStringLiteral("修改采购图纸零件")
                                                     : QStringLiteral("新增采购图纸零件"),
                       str(QStringLiteral("part_no")));
    if (kind == QLatin1String("import_landing_parts_from_bom")) {
        const int projectId = num(QStringLiteral("project_id"));
        if (projectId <= 0) return fail(QStringLiteral("缺少项目 id"));
        const QJsonArray partRows = args.value(QStringLiteral("parts")).toArray();
        if (partRows.isEmpty()) return fail(QStringLiteral("未解析到可同步的零件"));
        if (!m_db.transaction()) return fail(m_db.lastError().text());
        const auto failImport = [&](const QString &why) {
            m_db.rollback();
            return fail(why.isEmpty() ? QStringLiteral("同步总BOM零件失败") : why);
        };
        QSqlQuery exists(m_db);
        exists.prepare(QStringLiteral(
            "SELECT id,part_name,supplier,remark FROM tech_landing_part "
            "WHERE project_id=? AND part_no=? LIMIT 1"));
        QSqlQuery upd(m_db);
        upd.prepare(QStringLiteral(
            "UPDATE tech_landing_part SET part_name=?,supplier=?,remark=?,updated_at=? WHERE id=?"));
        QSqlQuery ins(m_db);
        ins.prepare(QStringLiteral(
            "INSERT INTO tech_landing_part(project_id,part_no,part_name,version_status,supplier,"
            "effective_date,remark,attachment,drawing_file,drawing_name,created_at,updated_at) "
            "VALUES(?,?,?,?,?,?,?,?,?,?,?,?)"));
        QStringList seen;
        int inserted = 0;
        int updated = 0;
        int skipped = 0;
        for (const QJsonValue &v : partRows) {
            const QJsonObject p = v.toObject();
            const QString partNo = p.value(QStringLiteral("part_no")).toString().trimmed();
            if (partNo.isEmpty() || seen.contains(partNo)) { ++skipped; continue; }
            seen << partNo;
            exists.addBindValue(projectId);
            exists.addBindValue(partNo);
            if (!exists.exec()) return failImport(exists.lastError().text());
            if (exists.next()) {
                const int id = exists.value(0).toInt();
                QString name = p.value(QStringLiteral("part_name")).toString();
                QString supplier = p.value(QStringLiteral("supplier")).toString();
                QString remark = p.value(QStringLiteral("remark")).toString();
                if (name.isEmpty()) name = exists.value(1).toString();
                if (supplier.isEmpty()) supplier = exists.value(2).toString();
                if (remark.isEmpty()) remark = exists.value(3).toString();
                const bool changed = name != exists.value(1).toString()
                    || supplier != exists.value(2).toString()
                    || remark != exists.value(3).toString();
                exists.finish();
                if (changed) {
                    upd.addBindValue(name);
                    upd.addBindValue(supplier);
                    upd.addBindValue(remark);
                    upd.addBindValue(now);
                    upd.addBindValue(id);
                    if (!upd.exec()) return failImport(upd.lastError().text());
                    ++updated;
                }
                continue;
            }
            exists.finish();
            ins.addBindValue(projectId);
            ins.addBindValue(partNo);
            ins.addBindValue(p.value(QStringLiteral("part_name")).toString());
            ins.addBindValue(QStringLiteral("已生效"));
            ins.addBindValue(p.value(QStringLiteral("supplier")).toString());
            ins.addBindValue(QString());
            ins.addBindValue(p.value(QStringLiteral("remark")).toString());
            ins.addBindValue(QString());
            ins.addBindValue(QString());
            ins.addBindValue(QString());
            ins.addBindValue(now);
            ins.addBindValue(now);
            if (!ins.exec()) return failImport(ins.lastError().text());
            ++inserted;
        }
        if (!m_db.commit()) return failImport(m_db.lastError().text());
        QJsonArray logRows;
        logRows.append(opRow(QStringLiteral("新增零件"), QString(), QString::number(inserted)));
        logRows.append(opRow(QStringLiteral("更新零件"), QString(), QString::number(updated)));
        logRows.append(opRow(QStringLiteral("跳过重复"), QString(), QString::number(skipped)));
        addOpLog(QStringLiteral("总BOM更新采购图纸"), QString(),
                 QStringLiteral("同步新增 %1 个、更新 %2 个零件").arg(inserted).arg(updated),
                 opRowsJson(logRows));
        return true;
    }
    if (kind == QLatin1String("delete_landing_part")) {
        const int id = num(QStringLiteral("id"));
        if (id <= 0) return fail(QStringLiteral("缺少零件 id"));
        deleteLandingChildren(QStringLiteral("tech_landing_part_rev"),
                              QStringLiteral("part_id"), id);
        deleteLandingChildren(QStringLiteral("tech_landing_mold"),
                              QStringLiteral("part_id"), id);
        return deleteRow(QStringLiteral("tech_landing_part"),
                         QStringLiteral("删除采购图纸零件"), str(QStringLiteral("part_no")));
    }
    if (kind == QLatin1String("save_landing_part_rev")) {
        if (!saveRow(QStringLiteral("tech_landing_part_rev"),
                     {QStringLiteral("project_id"), QStringLiteral("part_id"),
                      QStringLiteral("part_no"), QStringLiteral("change_no"),
                      QStringLiteral("old_version"), QStringLiteral("new_version"),
                      QStringLiteral("review_version"), QStringLiteral("change_date"),
                      QStringLiteral("reason"), QStringLiteral("solution"),
                      QStringLiteral("temp_plan"), QStringLiteral("impact"),
                      QStringLiteral("status"), QStringLiteral("owner"),
                      QStringLiteral("attachment")},
                     num(QStringLiteral("id")) > 0 ? QStringLiteral("修改零件图纸版本")
                                                   : QStringLiteral("新增零件图纸版本"),
                     str(QStringLiteral("part_no"))))
            return false;
        // 只有本次变更明确「设为当前版本」时，才把零件的当前生效图纸版本推进到新版本；
        // 未改动的零件不会被评审轮次带着一起改版。
        if (str(QStringLiteral("apply_current")) == QStringLiteral("是")
            && !str(QStringLiteral("new_version")).isEmpty()) {
            QSqlQuery u(m_db);
            u.prepare(QStringLiteral(
                "UPDATE tech_landing_part SET current_version=?,version_status=?,updated_at=? WHERE id=?"));
            u.addBindValue(str(QStringLiteral("new_version")));
            u.addBindValue(str(QStringLiteral("version_status"), QStringLiteral("已生效")));
            u.addBindValue(now);
            u.addBindValue(num(QStringLiteral("part_id")));
            if (!u.exec()) return fail(u.lastError().text());
        }
        return true;
    }
    if (kind == QLatin1String("delete_landing_part_rev"))
        return deleteRow(QStringLiteral("tech_landing_part_rev"),
                         QStringLiteral("删除零件图纸版本"), str(QStringLiteral("part_no")));
    if (kind == QLatin1String("save_landing_mold"))
        return saveRow(QStringLiteral("tech_landing_mold"),
                       {QStringLiteral("project_id"), QStringLiteral("part_id"),
                        QStringLiteral("part_no"), QStringLiteral("mold_code"),
                        QStringLiteral("supplier"), QStringLiteral("reason"),
                        QStringLiteral("status"), QStringLiteral("drawing_version"),
                        QStringLiteral("plan_date"), QStringLiteral("finish_date"),
                        QStringLiteral("cost"), QStringLiteral("attachment")},
                       num(QStringLiteral("id")) > 0 ? QStringLiteral("修改开模记录")
                                                     : QStringLiteral("新增开模记录"),
                       str(QStringLiteral("mold_code")));
    if (kind == QLatin1String("delete_landing_mold"))
        return deleteRow(QStringLiteral("tech_landing_mold"),
                         QStringLiteral("删除开模记录"), str(QStringLiteral("mold_code")));
    if (kind == QLatin1String("save_landing_review"))
        // is_current 不参与表单写入：新增时由数据库默认 0，生效轮次只能由「设为当前评审」发布。
        // 字段顺序与纸质《新品评审单》一致：抬头（型号/日期/数量/评审人员）→ 四部门意见及结论 + 签名/日期 → 结论与放行。
        return saveRow(QStringLiteral("tech_landing_review"),
                       {QStringLiteral("project_id"), QStringLiteral("review_version"),
                        QStringLiteral("review_date"), QStringLiteral("quantity"),
                        QStringLiteral("attendees"),
                        QStringLiteral("tech_opinion"), QStringLiteral("tech_signer"),
                        QStringLiteral("tech_sign_date"),
                        QStringLiteral("produce_opinion"), QStringLiteral("produce_signer"),
                        QStringLiteral("produce_sign_date"),
                        QStringLiteral("quality_opinion"), QStringLiteral("quality_signer"),
                        QStringLiteral("quality_sign_date"),
                        QStringLiteral("purchase_opinion"), QStringLiteral("purchase_signer"),
                        QStringLiteral("purchase_sign_date"),
                        QStringLiteral("conclusion"), QStringLiteral("produce_allowed"),
                        QStringLiteral("purchase_allowed"), QStringLiteral("temp_plan"),
                        QStringLiteral("problems"), QStringLiteral("solutions"),
                        QStringLiteral("attachment"), QStringLiteral("attachment_file"),
                        QStringLiteral("attachment_name")},
                       num(QStringLiteral("id")) > 0 ? QStringLiteral("修改评审会议记录")
                                                     : QStringLiteral("新增评审会议记录"),
                       str(QStringLiteral("review_version")));
    if (kind == QLatin1String("save_landing_review_finding"))
        return saveRow(QStringLiteral("tech_landing_review_finding"),
                       {QStringLiteral("project_id"), QStringLiteral("review_id"),
                        QStringLiteral("review_version"), QStringLiteral("part_id"),
                        QStringLiteral("part_no"), QStringLiteral("part_name"),
                        QStringLiteral("drawing_version"),
                        QStringLiteral("problem"), QStringLiteral("improvement"),
                        QStringLiteral("status"), QStringLiteral("remark")},
                       num(QStringLiteral("id")) > 0 ? QStringLiteral("修改评审单物料问题")
                                                     : QStringLiteral("新增评审单物料问题"),
                       str(QStringLiteral("part_no")));
    if (kind == QLatin1String("delete_landing_review_finding"))
        return deleteRow(QStringLiteral("tech_landing_review_finding"),
                         QStringLiteral("删除评审单物料问题"),
                         str(QStringLiteral("part_no")));
    if (kind == QLatin1String("delete_landing_review")) {
        const int id = num(QStringLiteral("id"));
        if (id <= 0) return fail(QStringLiteral("缺少评审记录 id"));
        deleteLandingChildren(QStringLiteral("tech_landing_review_part"),
                              QStringLiteral("review_id"), id);
        deleteLandingChildren(QStringLiteral("tech_landing_review_finding"),
                              QStringLiteral("review_id"), id);
        return deleteRow(QStringLiteral("tech_landing_review"),
                         QStringLiteral("删除评审会议记录"), str(QStringLiteral("review_version")));
    }
    if (kind == QLatin1String("snapshot_landing_review"))
        return buildLandingSnapshot(num(QStringLiteral("id")),
                                    num(QStringLiteral("project_id")), true);
    if (kind == QLatin1String("set_landing_current_review")) {
        const int id = num(QStringLiteral("id"));
        const int pid = num(QStringLiteral("project_id"));
        if (id <= 0 || pid <= 0) return fail(QStringLiteral("缺少评审记录或项目 id"));
        QSqlQuery r(m_db);
        r.prepare(QStringLiteral(
            "SELECT review_version,conclusion,produce_allowed,purchase_allowed,temp_plan "
            "FROM tech_landing_review WHERE id=? AND project_id=?"));
        r.addBindValue(id);
        r.addBindValue(pid);
        if (!r.exec()) return fail(r.lastError().text());
        if (!r.next()) return fail(QStringLiteral("评审记录不存在"));
        const QString version = r.value(0).toString();
        const QString conclusion = r.value(1).toString();

        QSqlQuery clear(m_db);
        clear.prepare(QStringLiteral(
            "UPDATE tech_landing_review SET is_current=0 WHERE project_id=?"));
        clear.addBindValue(pid);
        if (!clear.exec()) return fail(clear.lastError().text());
        QSqlQuery set(m_db);
        set.prepare(QStringLiteral("UPDATE tech_landing_review SET is_current=1 WHERE id=?"));
        set.addBindValue(id);
        if (!set.exec()) return fail(set.lastError().text());

        // 技术部发布状态：网页端展示的四个状态全部来自本次评审结论，部门不参与在线填写。
        QSqlQuery u(m_db);
        u.prepare(QStringLiteral(
            "UPDATE tech_landing_project SET current_review=?,review_result=?,"
            "produce_status=?,purchase_status=?,quality_status=?,temp_plan=?,updated_at=? WHERE id=?"));
        u.addBindValue(version);
        u.addBindValue(conclusion);
        u.addBindValue(r.value(2).toString());
        u.addBindValue(r.value(3).toString());
        u.addBindValue(conclusion);
        u.addBindValue(r.value(4).toString());
        u.addBindValue(now);
        u.addBindValue(pid);
        if (!u.exec()) return fail(u.lastError().text());
        if (!buildLandingSnapshot(id, pid, false)) return false;
        QJsonArray rows;
        rows.append(opRow(QStringLiteral("当前评审版本"), QString(), version));
        rows.append(opRow(QStringLiteral("评审结论"), QString(), conclusion));
        rows.append(opRow(QStringLiteral("生产状态"), QString(), r.value(2).toString()));
        rows.append(opRow(QStringLiteral("采购状态"), QString(), r.value(3).toString()));
        addOpLog(QStringLiteral("发布项目状态"), QString(),
                 QStringLiteral("项目 %1").arg(pid), opRowsJson(rows));
        return true;
    }
    if (kind == QLatin1String("save_landing_change"))
        return saveRow(QStringLiteral("tech_landing_change"),
                       {QStringLiteral("project_id"), QStringLiteral("change_no"),
                        QStringLiteral("source"), QStringLiteral("review_version"),
                        QStringLiteral("part_no"), QStringLiteral("title"),
                        QStringLiteral("problem"), QStringLiteral("temp_plan"),
                        QStringLiteral("solution"), QStringLiteral("impact"),
                        QStringLiteral("owner"), QStringLiteral("plan_date"),
                        QStringLiteral("finish_date"), QStringLiteral("status"),
                        QStringLiteral("attachment")},
                       num(QStringLiteral("id")) > 0 ? QStringLiteral("修改更改记录")
                                                     : QStringLiteral("新增更改记录"),
                       str(QStringLiteral("title")));
    if (kind == QLatin1String("delete_landing_change"))
        return deleteRow(QStringLiteral("tech_landing_change"),
                         QStringLiteral("删除更改记录"), str(QStringLiteral("title")));

    return fail(QStringLiteral("未知技术写操作：%1").arg(kind));
}

bool DatabaseManager::backupDatabase(const QString &dstPath, QString *err) const
{
    const QString src = databaseFilePath();
    if (src.isEmpty() || !QFileInfo::exists(src)) {
        if (err) *err = QStringLiteral("当前数据库文件不存在");
        return false;
    }
    const QString dst = QDir::cleanPath(dstPath);
    if (!QDir().mkpath(QFileInfo(dst).absolutePath())) {
        if (err) *err = QStringLiteral("无法创建备份目录");
        return false;
    }
    if (QFile::exists(dst) && !QFile::remove(dst)) {
        if (err) *err = QStringLiteral("无法覆盖同名备份文件");
        return false;
    }
    // 先让 WAL（若启用）落盘；再尝试 VACUUM INTO 生成一致性快照。
    // 连接上还有其它未结束的语句时 VACUUM INTO 会失败
    // （SQLite: cannot VACUUM - SQL statements in progress），此时回退为直接复制主库文件。
    QSqlQuery cp(m_db);
    cp.exec(QStringLiteral("PRAGMA wal_checkpoint(TRUNCATE)"));
    cp.finish();
    QString sqlPath = QDir::fromNativeSeparators(dst);
    sqlPath.replace(QLatin1Char('\''), QStringLiteral("''"));
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral("VACUUM INTO '%1'").arg(sqlPath))) {
        const QString sqlErr = q.lastError().text();
        q.finish();
        QFile::remove(dst);
        if (!QFile::copy(src, dst)) {
            if (err) *err = QStringLiteral("备份失败：%1").arg(sqlErr);
            return false;
        }
    }
    if (!QFileInfo::exists(dst) || QFileInfo(dst).size() == 0) {
        if (err) *err = QStringLiteral("备份文件生成失败");
        return false;
    }
    return true;
}

// 还原：先校验备份库、给当前库留一份安全备份，再替换文件并重开连接
bool DatabaseManager::restoreDatabase(const QString &srcPath, QString *err)
{
    const QString src = QDir::cleanPath(srcPath);
    const QString cur = databaseFilePath();
    if (src.isEmpty() || !QFileInfo::exists(src) || cur.isEmpty()) {
        if (err) *err = QStringLiteral("备份文件或当前数据库不存在");
        return false;
    }
    if (QFileInfo(src).canonicalFilePath() == QFileInfo(cur).canonicalFilePath()) {
        if (err) *err = QStringLiteral("不能选择当前正在使用的数据库文件");
        return false;
    }

    const QString connName = QStringLiteral("nd_restore_check");
    bool valid = false;
    QString checkErr;
    {
        QSqlDatabase chk = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
        chk.setDatabaseName(src);
        if (chk.open()) {
            QSqlQuery q(chk);
            valid = q.exec(QStringLiteral(
                        "SELECT count(*) FROM sqlite_master WHERE type='table' AND name='product'"))
                    && q.next() && q.value(0).toInt() > 0;
            if (!valid)
                checkErr = QStringLiteral("所选文件缺少 product 表，不是图纸数据库");
        } else {
            checkErr = QStringLiteral("所选文件无法打开：") + chk.lastError().text();
        }
        chk.close();
    }
    QSqlDatabase::removeDatabase(connName);
    if (!valid) {
        if (err) *err = checkErr;
        return false;
    }

    QDir().mkpath(backupDirectory());
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    const QString safety = backupDirectory()
        + QStringLiteral("/nd_drawings_还原前_") + stamp + QStringLiteral(".db");
    QString backupErr;
    if (!backupDatabase(safety, &backupErr)) {
        if (err) *err = QStringLiteral("还原前自动备份失败，已取消还原：%1").arg(backupErr);
        return false;
    }

    const QString tmp = cur + QStringLiteral(".restore_tmp");
    QFile::remove(tmp);
    if (!QFile::copy(cur, tmp)) {
        if (err) *err = QStringLiteral("无法暂存当前数据库，已取消还原");
        return false;
    }

    bool ok = false;
    m_db.close();
    QFile::remove(cur + QStringLiteral("-wal"));
    QFile::remove(cur + QStringLiteral("-shm"));
    if (QFile::remove(cur) && QFile::copy(src, cur))
        ok = m_db.open();
    if (!ok) {
        m_db.close();
        QFile::remove(cur);
        QFile::copy(tmp, cur); // 回滚到还原前的库
        m_db.open();
        QFile::remove(tmp);
        if (err) *err = QStringLiteral("还原失败，已恢复原数据库");
        return false;
    }
    QFile::remove(tmp);
    createTables(); // 幂等，补齐可能缺失的表
    seedChipData(); // 旧备份里没有芯片台账时补入初始数据（有数据则不动）
    // 还原进来的库可能记着另一个工作路径，同样重定位后再写回当前根
    QSqlQuery rq(m_db);
    QString restoredRoot;
    if (rq.exec(QStringLiteral("SELECT value FROM app_meta WHERE key='storage_root'"))
        && rq.next())
        restoredRoot = rq.value(0).toString();
    if (!restoredRoot.isEmpty() && restoredRoot != QDir::fromNativeSeparators(m_storageRoot))
        relocateDrawingPaths(restoredRoot);
    syncStoredRoot();
    return true;
}

void DatabaseManager::createTables()
{
    QSqlQuery q(m_db);
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS product("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " category TEXT NOT NULL,"
        " material_code TEXT NOT NULL,"
        " name TEXT, model TEXT,"
        " hw_version TEXT, sw_version TEXT,"
        " remark TEXT,"
        " creator TEXT,"
        " created_at TEXT, updated_at TEXT,"
        " qty INTEGER NOT NULL DEFAULT 0,"
        " min_qty INTEGER NOT NULL DEFAULT 0,"
        " max_qty INTEGER NOT NULL DEFAULT 0,"
        " UNIQUE(category, model))"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS drawing("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " product_id INTEGER NOT NULL,"
        " dtype INTEGER NOT NULL,"          // 0 下发图 1 会签图
        " format TEXT,"
        " file_path TEXT,"
        " drawing_date TEXT,"               // 图纸时间
        " created_at TEXT)"));              // 录入时间
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS product_ext("
        " product_id INTEGER NOT NULL,"
        " field_key TEXT NOT NULL,"
        " field_value TEXT,"
        " UNIQUE(product_id, field_key))"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS field_config("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " category TEXT NOT NULL,"
        " field_key TEXT NOT NULL,"
        " field_label TEXT NOT NULL,"
        " sort INTEGER DEFAULT 0,"
        " enabled INTEGER DEFAULT 1)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS change_log("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " product_id INTEGER NOT NULL,"
        " content TEXT, oper TEXT, created_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS user("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " username TEXT UNIQUE, password TEXT, role TEXT)"));
    // 记录数据库当前所属的工作路径根目录（随库一起复制，供整体搬迁时重定位图纸路径）
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS app_meta("
        " key TEXT PRIMARY KEY, value TEXT)"));
    // 数量录入记录：每次录入都带日期落一条，后续按日/周/月/年统计用量
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS product_qty_log("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " product_id INTEGER NOT NULL,"
        " qty INTEGER NOT NULL,"
        " record_date TEXT NOT NULL,"   // 录入日期 yyyy-MM-dd
        " created_at TEXT)"));
    // 用户操作日志：谁在什么时候把哪个型号的什么字段从什么改成了什么
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS op_log("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " oper TEXT, action TEXT, model TEXT, name TEXT,"
        " detail TEXT, created_at TEXT)"));
    // ERP 库存档案：批次信息 + 明细，存在主库里，随备份一起走
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS stock_batch("
        " key TEXT PRIMARY KEY, file_name TEXT, label TEXT,"
        " rows INTEGER, imported_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS stock_archive("
        " batch TEXT NOT NULL, ord INTEGER NOT NULL,"
        " row_no TEXT, code TEXT, name TEXT, model TEXT, spec TEXT,"
        " origin TEXT, supplier TEXT, safe_qty TEXT,"
        " creator TEXT, created_at TEXT, modifier TEXT, modified_at TEXT,"
        " package TEXT, search TEXT)"));
    q.exec(QStringLiteral(
        "CREATE INDEX IF NOT EXISTS idx_stock_batch ON stock_archive(batch)"));
    // 重要芯片台账：工具 → 芯片查询专用，与 product 表完全解耦（没有图纸、不参与产品搜索）
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS chip_item("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " hardware TEXT NOT NULL,"          // 硬件版本 ← 物资小类
        " category TEXT,"                   // 类型     ← 零部件中使用进口芯片名称
        " model TEXT NOT NULL,"             // 型号     ← 芯片型号
        " qty INTEGER NOT NULL DEFAULT 0,"  // 数量     ← 使用数量
        " function TEXT,"                   // 功能
        " country TEXT,"                    // 国家
        " brand TEXT,"                      // 品牌
        " remark TEXT,"                     // 备注（预留为空）
        " creator TEXT, created_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE INDEX IF NOT EXISTS idx_chip_hardware ON chip_item(hardware)"));
    q.exec(QStringLiteral(
        "CREATE INDEX IF NOT EXISTS idx_chip_model ON chip_item(model)"));
    // 端子机模具台账：模具号可空（老模具/刀片无编号），status 标记待完善。
    // terminals 存适用端子（多个用「、」连接），便于老模具无编号时按端子反查。
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS mold_item("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " mold_code TEXT,"
        " machine_type TEXT,"
        " terminals TEXT,"
        " press_wire TEXT,"
        " terminal_info TEXT,"
        " seal_info TEXT,"
        " machine_no TEXT,"
        " seal_image TEXT,"
        " terminal_image TEXT,"
        " harness TEXT,"
        " orientation TEXT,"
        " department TEXT,"
        " area TEXT,"
        " keeper TEXT,"
        " vendor TEXT,"
        " remark TEXT,"
        " status INTEGER NOT NULL DEFAULT 0,"
        " creator TEXT, created_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE INDEX IF NOT EXISTS idx_mold_code ON mold_item(mold_code)"));
    ensureMoldColumns();
    // 线束下线：线束 → 明细 → 任务 → 机器，派工规则可配置。
    // 物理表已从 cut_batch 改名为 cut_harness；name 列存放表格型号，batch_no 存放表格批次号。
    // HTTP/AutoIt 仍使用 batchName/batchNo 字段名，避免跨端协议变动。
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS cut_harness("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " name TEXT, batch_no TEXT, file_name TEXT, quantity TEXT, total_rows INTEGER DEFAULT 0,"
        " creator TEXT, created_at TEXT)"));
    {
        // 旧库把 cut_batch 改名为 cut_harness，只迁移一次。
        // 坑：查询结果集不关闭时（oldTable 仍 active）SQLite 会锁住 cut_batch，
        // 导致后面的 DROP TABLE 静默失败；旧表留在库里，每次启动又把已删除的线束
        // 回填进 cut_harness，表现为「删除后重开软件线束又回来了」。
        QSqlQuery probe(m_db);
        bool hasOldTable = probe.exec(QStringLiteral(
                "SELECT name FROM sqlite_master WHERE type='table' AND name='cut_batch'"))
            && probe.next();
        probe.finish();               // 必须先关游标释放读锁，否则 DROP 会被锁住
        if (hasOldTable) {
            QSqlQuery mark(m_db);
            const bool migrated = mark.exec(QStringLiteral(
                    "SELECT value FROM app_meta WHERE key='cut_harness_migrated'"))
                && mark.next() && mark.value(0).toString() == QLatin1String("1");
            mark.finish();
            if (!migrated) {
                // 旧库可能缺少 batch_no 列；列已存在时 ALTER 会失败，忽略即可
                QSqlQuery alter(m_db);
                alter.exec(QStringLiteral("ALTER TABLE cut_batch ADD COLUMN batch_no TEXT"));
                alter.finish();
                QSqlQuery copy(m_db);
                copy.exec(QStringLiteral(
                    "INSERT INTO cut_harness(id,name,batch_no,file_name,quantity,total_rows,creator,created_at) "
                    "SELECT id,name,batch_no,file_name,quantity,total_rows,creator,created_at FROM cut_batch "
                    "WHERE NOT EXISTS (SELECT 1 FROM cut_harness WHERE cut_harness.id=cut_batch.id)"));
                copy.finish();
                QSqlQuery flag(m_db);
                flag.exec(QStringLiteral(
                    "INSERT OR REPLACE INTO app_meta(key,value) VALUES('cut_harness_migrated','1')"));
                flag.finish();
            }
            // 旧表必须清掉；失败时记日志并重试，绝不能留着反复回填
            QSqlQuery dropQ(m_db);
            for (int attempt = 0; attempt < 3; ++attempt) {
                if (dropQ.exec(QStringLiteral("DROP TABLE IF EXISTS cut_batch")))
                    break;
                qWarning() << "DROP TABLE cut_batch failed:" << dropQ.lastError().text();
                dropQ.finish();
                QThread::msleep(50);
            }
            dropQ.finish();
            QSqlQuery seqOld(m_db);
            seqOld.exec(QStringLiteral("DELETE FROM sqlite_sequence WHERE name='cut_batch'"));
            seqOld.finish();
        }
    }
    // 空库时同步清掉自增计数，避免外部删行后新线束仍从旧 ID 继续
    {
        QSqlQuery seq(m_db);
        if (seq.exec(QStringLiteral("SELECT COUNT(*) FROM cut_harness")) && seq.next()
            && seq.value(0).toInt() == 0)
            seq.exec(QStringLiteral("DELETE FROM sqlite_sequence WHERE name='cut_harness'"));
    }
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS cut_item("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " batch_id INTEGER NOT NULL, seq INTEGER, circuit TEXT,"
        " material TEXT, section TEXT, color TEXT, wire_length TEXT,"
        " strip_left TEXT, strip_right TEXT, terminal_left TEXT, terminal_right TEXT,"
        " work_left TEXT, work_right TEXT,"
        " created_at TEXT)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_cut_item_batch ON cut_item(batch_id)"));
    // machine_no（下线表原表里的机台号）已彻底废弃：派工只看规则 + 线径能力 + 均衡。
    // 老库升级时把这列删掉，避免历史数据误导。
    {
        QSqlQuery ti(m_db);
        bool hasMachineNo = false;
        if (ti.exec(QStringLiteral("PRAGMA table_info(cut_item)")))
            while (ti.next())
                if (ti.value(1).toString() == QLatin1String("machine_no")) { hasMachineNo = true; break; }
        ti.finish();
        if (hasMachineNo) {
            QSqlQuery dropCol(m_db);
            if (!dropCol.exec(QStringLiteral("ALTER TABLE cut_item DROP COLUMN machine_no")))
                qWarning() << "drop cut_item.machine_no failed:" << dropCol.lastError().text();
        }
    }
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS cut_task("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " batch_id INTEGER NOT NULL, item_id INTEGER NOT NULL, machine_id INTEGER NOT NULL,"
        " quantity INTEGER DEFAULT 1, done_qty INTEGER DEFAULT 0, status INTEGER DEFAULT 0,"
        " operator TEXT, created_at TEXT, finished_at TEXT)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_cut_task_machine ON cut_task(machine_id,status)"));
    // 老库补列：任务归属计划（0=计划表功能前的旧任务）
    {
        QSqlQuery col(m_db);
        if (col.exec(QStringLiteral("SELECT plan_id FROM cut_task LIMIT 1"))) {
            // 已存在
        } else {
            QSqlQuery alter(m_db);
            alter.exec(QStringLiteral("ALTER TABLE cut_task ADD COLUMN plan_id INTEGER DEFAULT 0"));
        }
        col.finish();
    }
    // 生产计划：由已导入线束（母版）创建，型号+日期标识；多个可同时派工中
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS cut_plan("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " harness_id INTEGER NOT NULL, name TEXT, plan_date TEXT,"
        " dispatching INTEGER DEFAULT 0, creator TEXT, created_at TEXT,"
        " total_rows INTEGER DEFAULT 0, quantity INTEGER DEFAULT 1)"));
    // 已存在的库补列：每条任务数量（默认 1 根）
    {
        QSqlQuery col(m_db);
        if (!col.exec(QStringLiteral("SELECT quantity FROM cut_plan LIMIT 1"))) {
            QSqlQuery alter(m_db);
            alter.exec(QStringLiteral("ALTER TABLE cut_plan ADD COLUMN quantity INTEGER DEFAULT 1"));
        }
        col.finish();
    }
    // 任务组 A/B/C/D：仅派工中计划有值；旧库已有派工中计划补默认 A 组
    {
        QSqlQuery col(m_db);
        if (!col.exec(QStringLiteral("SELECT task_group FROM cut_plan LIMIT 1"))) {
            QSqlQuery alter(m_db);
            alter.exec(QStringLiteral("ALTER TABLE cut_plan ADD COLUMN task_group TEXT DEFAULT ''"));
        }
        col.finish();
        QSqlQuery backfill(m_db);
        backfill.exec(QStringLiteral(
            "UPDATE cut_plan SET task_group='A' WHERE dispatching=1 AND (task_group IS NULL OR task_group='')"));
    }
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_cut_plan_dispatch ON cut_plan(dispatching,task_group)"));
    // 压接图：按线束型号绑定 PDF，网页端按型号展示
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS crimp_drawing("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " model TEXT, file_name TEXT, file_path TEXT, uploaded_at TEXT)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_crimp_model ON crimp_drawing(model)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS cut_machine("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " code TEXT UNIQUE, name TEXT, capabilities TEXT, active INTEGER DEFAULT 1)"));
    // 首次启动播种 5 台机器（名称：一号机~五号机）
    if (!q.exec(QStringLiteral("SELECT COUNT(*) FROM cut_machine)"))
        || !q.next() || q.value(0).toInt() == 0) {
        const QStringList names = { QStringLiteral("一号机"), QStringLiteral("二号机"),
            QStringLiteral("三号机"), QStringLiteral("四号机"), QStringLiteral("五号机") };
        for (int i = 0; i < names.size(); ++i) {
            QSqlQuery ins(m_db);
            ins.prepare(QStringLiteral("INSERT INTO cut_machine(code,name,capabilities,active) VALUES(?,?,?,1)"));
            ins.addBindValue(QStringLiteral("M%1").arg(i + 1));
            ins.addBindValue(names.at(i));
            ins.addBindValue(QStringLiteral("{}"));
            ins.exec();
        }
    }
    // 「其他」= 手动/人工下线，不参与智能分配，只供人工派工时选择（老库也能补上）
    {
        QSqlQuery chk(m_db);
        if (chk.exec(QStringLiteral("SELECT id FROM cut_machine WHERE code='OTHER'")) && !chk.next()) {
            QSqlQuery ins(m_db);
            ins.exec(QStringLiteral(
                "INSERT INTO cut_machine(code,name,capabilities,active) VALUES('OTHER','其他','{}',1)"));
        }
    }
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS cut_rule("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " field TEXT, match_type TEXT, match_value TEXT,"
        " target_machine TEXT, enabled INTEGER DEFAULT 1)"));
    // 下线机设备端：设备授权、当前任务、打印日志
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS cut_device("
        " machine_id INTEGER PRIMARY KEY,"
        " machine_name TEXT, device_key TEXT, active INTEGER DEFAULT 1)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS cut_device_state("
        " machine_id INTEGER PRIMARY KEY,"
        " current_task_id INTEGER DEFAULT 0,"
        " last_start_at TEXT, last_confirm_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS cut_print_log("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " task_id INTEGER, machine_id INTEGER, operator TEXT,"
        " label_no TEXT, copies INTEGER, result TEXT, created_at TEXT)"));
    {
        const QStringList names = { QStringLiteral("一号机"), QStringLiteral("二号机"),
            QStringLiteral("三号机"), QStringLiteral("四号机"), QStringLiteral("五号机") };
        for (int i = 0; i < names.size(); ++i) {
            QSqlQuery ins(m_db);
            ins.prepare(QStringLiteral(
                "INSERT OR IGNORE INTO cut_device(machine_id,machine_name,device_key,active)"
                " VALUES(?,?,?,1)"));
            ins.addBindValue(i + 1);
            ins.addBindValue(names.at(i));
            ins.addBindValue(QStringLiteral("ND-M%1").arg(i + 1));
            ins.exec();
        }
    }
    // ===== 技术板块：技术确认 / 技术通知 / 项目管理 =====
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_confirm("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, record_date TEXT, person_name TEXT,"
        " summary TEXT, details TEXT, our_reply TEXT, status TEXT,"
        " due_date TEXT, created_by TEXT,"
        " created_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_notice("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, record_date TEXT, person_name TEXT,"
        " product_ids TEXT, product_text TEXT, summary TEXT, details TEXT,"
        " created_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_project("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, project_name TEXT, project_code TEXT,"
        " category TEXT, owner TEXT, customer TEXT, status TEXT, progress INTEGER DEFAULT 0,"
        " target_date TEXT, no_plan INTEGER DEFAULT 0, description TEXT,"
        " created_at TEXT, updated_at TEXT, fold_state INTEGER NOT NULL DEFAULT 0)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_project_item("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER, category TEXT,"
        " title TEXT, content TEXT, status TEXT, owner TEXT, item_date TEXT,"
        " progress INTEGER DEFAULT 0, created_at TEXT, updated_at TEXT)"));
    // 旧的手填进度表已废弃：总进度改为按计划节点自动回算，历史进度记录不再保留。
    q.exec(QStringLiteral("DROP INDEX IF EXISTS idx_tech_progress_project"));
    q.exec(QStringLiteral("DROP TABLE IF EXISTS tech_project_progress"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_project_issue("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER, issue_type TEXT,"
        " title TEXT, description TEXT, severity TEXT, status TEXT, assignee TEXT,"
        " found_date TEXT, due_date TEXT, solution TEXT, created_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_project_plan("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER, node_name TEXT,"
        " original_date TEXT, planned_date TEXT, planned_progress INTEGER DEFAULT 0,"
        " status TEXT, completed_date TEXT, delay_days INTEGER DEFAULT 0,"
        " delay_reason TEXT, sort_no INTEGER DEFAULT 0, created_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_project_plan_log("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, plan_id INTEGER, change_type TEXT,"
        " old_date TEXT, new_date TEXT, delay_days INTEGER DEFAULT 0, reason TEXT,"
        " changed_at TEXT, operator TEXT)"));

    // ===== 项目落地 / 量产导入 =====
    // 与研发过程用的 tech_project 完全独立：这里管资料、评审放行、零件图纸版本和生产采购状态。
    // A1/A2/A3 是项目评审轮次，零件图纸版本按零件号单独维护，不随评审轮次整体改版。
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_landing_project("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, project_name TEXT, project_code TEXT,"
        " customer TEXT, product_model TEXT, product_ids TEXT, product_text TEXT,"
        " owner TEXT, current_review TEXT DEFAULT 'A0',"
        " project_status TEXT, review_result TEXT, produce_status TEXT, purchase_status TEXT,"
        " quality_status TEXT, temp_plan TEXT, purchase_note TEXT, notes TEXT,"
        " created_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_landing_doc("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER, doc_type TEXT,"
        " doc_name TEXT, doc_version TEXT, is_current TEXT DEFAULT '是',"
        " review_version TEXT, upload_date TEXT, uploader TEXT,"
        " product_ids TEXT, product_text TEXT, remark TEXT, attachment TEXT,"
        " file_path TEXT, stored_name TEXT, orig_name TEXT,"
        " created_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_landing_part("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER, part_no TEXT,"
        " part_name TEXT, current_version TEXT, version_status TEXT, supplier TEXT,"
        " effective_date TEXT, remark TEXT, attachment TEXT,"
        " drawing_file TEXT, drawing_name TEXT,"
        " created_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_landing_part_rev("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER, part_id INTEGER,"
        " part_no TEXT, change_no TEXT, old_version TEXT, new_version TEXT,"
        " review_version TEXT, change_date TEXT, reason TEXT, solution TEXT, temp_plan TEXT,"
        " impact TEXT, status TEXT, owner TEXT, attachment TEXT,"
        " created_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_landing_mold("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER, part_id INTEGER,"
        " part_no TEXT, mold_code TEXT, supplier TEXT, reason TEXT, status TEXT,"
        " drawing_version TEXT, plan_date TEXT, finish_date TEXT, cost TEXT, attachment TEXT,"
        " created_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_landing_review("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER, review_version TEXT,"
        " review_date TEXT, quantity TEXT, attendees TEXT, conclusion TEXT, tech_opinion TEXT,"
        " produce_opinion TEXT, quality_opinion TEXT, purchase_opinion TEXT,"
        " tech_signer TEXT, tech_sign_date TEXT, produce_signer TEXT, produce_sign_date TEXT,"
        " quality_signer TEXT, quality_sign_date TEXT, purchase_signer TEXT, purchase_sign_date TEXT,"
        " produce_allowed TEXT, purchase_allowed TEXT, temp_plan TEXT, problems TEXT,"
        " solutions TEXT, attachment TEXT, attachment_file TEXT, attachment_name TEXT,"
        " is_current INTEGER DEFAULT 0,"
        " created_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_landing_review_part("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, review_id INTEGER, project_id INTEGER,"
        " part_id INTEGER, part_no TEXT, part_name TEXT, drawing_version TEXT,"
        " changed TEXT DEFAULT '否', remark TEXT, created_at TEXT)"));
    // 电子评审单明细：评审版本 + 具体物料（零件号/图纸版本）+ 问题 + 改进要求。
    // 每个评审轮次一份，可逐条挂在采购图纸零件上，便于按物料回看历史问题。
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_landing_review_finding("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER, review_id INTEGER,"
        " review_version TEXT, part_id INTEGER, part_no TEXT, part_name TEXT,"
        " drawing_version TEXT, dept TEXT, problem TEXT, improvement TEXT,"
        " owner TEXT, plan_date TEXT, status TEXT, remark TEXT,"
        " created_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral(
        "CREATE INDEX IF NOT EXISTS idx_landing_finding_review ON tech_landing_review_finding(review_id)"));
    q.exec(QStringLiteral(
        "CREATE INDEX IF NOT EXISTS idx_landing_finding_part ON tech_landing_review_finding(part_no)"));
    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tech_landing_change("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER, change_no TEXT,"
        " source TEXT, review_version TEXT, part_no TEXT, title TEXT, problem TEXT,"
        " temp_plan TEXT, solution TEXT, impact TEXT, owner TEXT, plan_date TEXT,"
        " finish_date TEXT, status TEXT, attachment TEXT,"
        " created_at TEXT, updated_at TEXT)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_landing_doc_project ON tech_landing_doc(project_id)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_landing_part_project ON tech_landing_part(project_id)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_landing_rev_part ON tech_landing_part_rev(part_id)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_landing_mold_part ON tech_landing_mold(part_id)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_landing_review_project ON tech_landing_review(project_id)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_landing_snapshot_review ON tech_landing_review_part(review_id)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_landing_change_project ON tech_landing_change(project_id)"));

    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_tech_item_project ON tech_project_item(project_id)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_tech_issue_project ON tech_project_issue(project_id)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_tech_plan_project ON tech_project_plan(project_id)"));

    ensureProductColumns();
    ensureTechProjectColumns();
    ensureTechConfirmColumns();
    ensureLandingPartColumns();
    ensureLandingDocColumns();
    ensureLandingProjectColumns();
    ensureLandingReviewColumns();
    normalizeLandingStatuses();

    // 手填进度停用后，启动时统一按计划节点校正一次；不刷新 updated_at，避免误判项目有动态。
    QSqlQuery ids(m_db);
    if (ids.exec(QStringLiteral("SELECT id FROM tech_project"))) {
        QList<int> projectIds;
        while (ids.next()) projectIds << ids.value(0).toInt();
        const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
        for (int id : projectIds) {
            renumberTechProjectPlans(id);
            recalcTechProjectProgress(id, now, false);
        }
    }
}

// ==================== ERP 库存档案 ====================
namespace {
// 存货档案数据-2026_11_07-16_40_38.xls → 管家婆20261107 16:40数据
QString stockBatchLabel(const QString &fileName)
{
    static const QRegularExpression re(QStringLiteral(
        "(\\d{4})[_-](\\d{2})[_-](\\d{2})[-_ T]*(\\d{2})[_-](\\d{2})[_-](\\d{2})"));
    const QRegularExpressionMatch m = re.match(fileName);
    if (m.hasMatch())
        return QStringLiteral("管家婆%1%2%3 %4:%5数据")
            .arg(m.captured(1), m.captured(2), m.captured(3),
                 m.captured(4), m.captured(5));
    return QFileInfo(fileName).completeBaseName();
}

// 从存货全名/型号里提取常见贴片封装，方便一眼看到 0603、0805 这类信息
QString stockPackageOf(const QString &name, const QString &model)
{
    static const QRegularExpression re(QStringLiteral(
        "C?(0201|0402|0603|0805|1206|1210|1812|2010|2512)"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = re.match(name + QChar(' ') + model);
    return m.hasMatch() ? m.captured(1) : QString();
}

QString stockRowText(const QStringList &c)
{
    return c.join(QChar(' ')).toLower();
}
} // namespace

QList<StockBatch> DatabaseManager::stockBatches(QString *err) const
{
    if (!isServer())
        return RemoteApiClient::instance().stockBatches(err);
    QList<StockBatch> out;
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral(
            "SELECT key,file_name,label,rows,imported_at FROM stock_batch "
            "ORDER BY imported_at DESC"))) {
        if (err) *err = q.lastError().text();
        return out;
    }
    while (q.next()) {
        StockBatch b;
        b.key = q.value(0).toString();
        b.fileName = q.value(1).toString();
        b.label = q.value(2).toString();
        b.rows = q.value(3).toInt();
        b.importedAt = q.value(4).toString();
        out.append(b);
    }
    return out;
}

QList<QStringList> DatabaseManager::stockSearch(const QString &batchKey,
                                                const QString &keyword, int limit,
                                                int *total, QString *err) const
{
    if (total) *total = 0;
    if (!isServer())
        return RemoteApiClient::instance().stockSearch(batchKey, keyword, limit, total, err);
    QList<QStringList> out;
    if (batchKey.isEmpty() || keyword.trimmed().isEmpty())
        return out;
    // instr 是纯子串匹配，用户输入的 %、_ 不会被当成 LIKE 通配符；两边统一小写
    const QString kw = keyword.trimmed().toLower();
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT COUNT(*) FROM stock_archive WHERE batch=? AND instr(search, ?) > 0"));
    q.addBindValue(batchKey);
    q.addBindValue(kw);
    if (q.exec() && q.next() && total)
        *total = q.value(0).toInt();
    q.prepare(QStringLiteral(
        "SELECT row_no,code,name,model,spec,origin,supplier,safe_qty,"
        "creator,created_at,modifier,modified_at,package "
        "FROM stock_archive WHERE batch=? AND instr(search, ?) > 0 "
        "ORDER BY ord LIMIT ?"));
    q.addBindValue(batchKey);
    q.addBindValue(kw);
    q.addBindValue(qMax(1, limit));
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return out;
    }
    while (q.next()) {
        QStringList row;
        row.reserve(13);
        for (int i = 0; i < 13; ++i)
            row.append(q.value(i).toString());
        out.append(row);
    }
    return out;
}

bool DatabaseManager::importStockFile(const QString &srcPath,
                                      const QString &originalName, QString *err)
{
    if (!isServer())
        return RemoteApiClient::instance().importStockFile(srcPath, originalName, err);

    // 归档到服务器工作目录的「数据库」文件夹，保留 ERP 原始文件名
    const QString fileName = QFileInfo(originalName.isEmpty() ? srcPath : originalName).fileName();
    if (fileName.isEmpty()) {
        if (err) *err = QStringLiteral("文件名无效");
        return false;
    }
    const QString dir = dbDirectory();
    if (dir.isEmpty()) {
        if (err) *err = QStringLiteral("服务器工作目录未配置");
        return false;
    }
    if (!QDir().mkpath(dir)) {
        if (err) *err = QStringLiteral("无法创建数据库文件夹：%1").arg(dir);
        return false;
    }
    const QString target = QDir(dir).filePath(fileName);
    const QFileInfo srcInfo(srcPath);
    if (srcInfo.absoluteFilePath().compare(QFileInfo(target).absoluteFilePath(),
                                           Qt::CaseInsensitive) != 0) {
        if (QFile::exists(target) && !QFile::remove(target)) {
            if (err) *err = QStringLiteral("无法覆盖同名表格文件");
            return false;
        }
        if (!QFile::copy(srcPath, target)) {
            if (err) *err = QStringLiteral("复制表格到数据库文件夹失败：%1").arg(target);
            return false;
        }
    }

    QList<QStringList> rows;
    QString perr;
    if (!XlsReader::read(target, rows, &perr)) {
        if (err) *err = perr;
        return false;
    }

    // 表头按列名定位，兼容 ERP 导出的列顺序变化；前 20 行内找
    int header = -1;
    for (int i = 0; i < qMin(rows.size(), 20); ++i) {
        if (rows.at(i).contains(QStringLiteral("存货编号"))
            && (rows.at(i).contains(QStringLiteral("存货全名"))
                || rows.at(i).contains(QStringLiteral("存货型号")))) {
            header = i;
            break;
        }
    }
    if (header < 0) {
        if (err) *err = QStringLiteral("未识别到表头（需包含「存货编号」「存货全名」）");
        return false;
    }
    QHash<QString, int> idx;
    const QStringList &head = rows.at(header);
    for (int c = 0; c < head.size(); ++c)
        idx.insert(head.at(c).trimmed(), c);
    const auto col = [&idx](const QStringList &line, const QString &key) {
        const int c = idx.value(key, -1);
        return (c >= 0 && c < line.size()) ? line.at(c).trimmed() : QString();
    };

    const QString key = QFileInfo(fileName).completeBaseName();
    const QString label = stockBatchLabel(fileName);
    const QString now = QDateTime::currentDateTime().toString(
        QStringLiteral("yyyy-MM-dd HH:mm:ss"));

    if (!m_db.transaction()) {
        if (err) *err = m_db.lastError().text();
        return false;
    }
    QSqlQuery q(m_db);
    const auto fail = [&](const QString &why) {
        m_db.rollback();
        if (err) *err = why.isEmpty() ? q.lastError().text() : why;
        return false;
    };
    q.prepare(QStringLiteral("DELETE FROM stock_archive WHERE batch=?"));
    q.addBindValue(key);
    if (!q.exec()) return fail(QString());
    q.prepare(QStringLiteral(
        "INSERT INTO stock_archive(batch,ord,row_no,code,name,model,spec,origin,supplier,"
        "safe_qty,creator,created_at,modifier,modified_at,package,search) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
    int count = 0;
    for (int i = header + 1; i < rows.size(); ++i) {
        const QStringList &line = rows.at(i);
        QStringList c;
        c.reserve(13);
        c << col(line, QStringLiteral("行号"))
          << col(line, QStringLiteral("存货编号"))
          << col(line, QStringLiteral("存货全名"))
          << col(line, QStringLiteral("存货型号"))
          << col(line, QStringLiteral("存货规格"))
          << col(line, QStringLiteral("存货产地"))
          << col(line, QStringLiteral("缺省供应商"))
          << col(line, QStringLiteral("安全库存数量"))
          << col(line, QStringLiteral("建档人"))
          << col(line, QStringLiteral("建档时间"))
          << col(line, QStringLiteral("修改人"))
          << col(line, QStringLiteral("修改时间"));
        c << stockPackageOf(c.at(2), c.at(3));
        bool empty = true;
        for (const QString &v : c) {
            if (!v.isEmpty()) { empty = false; break; }
        }
        if (empty) continue;
        q.addBindValue(key);
        q.addBindValue(count);
        for (int k = 0; k < 12; ++k) q.addBindValue(c.at(k));
        q.addBindValue(c.at(12));
        q.addBindValue(stockRowText(c));
        if (!q.exec()) return fail(QString());
        ++count;
    }
    q.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO stock_batch(key,file_name,label,rows,imported_at) "
        "VALUES(?,?,?,?,?)"));
    q.addBindValue(key);
    q.addBindValue(fileName);
    q.addBindValue(label);
    q.addBindValue(count);
    q.addBindValue(now);
    if (!q.exec()) return fail(QString());
    if (!m_db.commit()) return fail(QString());
    return true;
}

bool DatabaseManager::deleteStockBatch(const QString &key, QString *err)
{
    if (!isServer())
        return RemoteApiClient::instance().deleteStockBatch(key, err);
    if (key.isEmpty()) {
        if (err) *err = QStringLiteral("批次为空");
        return false;
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT file_name FROM stock_batch WHERE key=?"));
    q.addBindValue(key);
    const QString fileName = (q.exec() && q.next()) ? q.value(0).toString() : QString();
    if (!m_db.transaction()) {
        if (err) *err = m_db.lastError().text();
        return false;
    }
    q.prepare(QStringLiteral("DELETE FROM stock_archive WHERE batch=?"));
    q.addBindValue(key);
    if (!q.exec()) { m_db.rollback(); if (err) *err = q.lastError().text(); return false; }
    q.prepare(QStringLiteral("DELETE FROM stock_batch WHERE key=?"));
    q.addBindValue(key);
    if (!q.exec()) { m_db.rollback(); if (err) *err = q.lastError().text(); return false; }
    if (!m_db.commit()) { if (err) *err = m_db.lastError().text(); return false; }
    if (!fileName.isEmpty()) {
        const QString path = QDir(dbDirectory()).filePath(fileName);
        if (QFile::exists(path)) QFile::remove(path);
    }
    return true;
}

// ==================== 用户操作日志 ====================
void DatabaseManager::setCurrentOperator(const QString &name)
{
    m_currentOperator = name.trimmed();
}

QString DatabaseManager::currentOperator() const
{
    return m_currentOperator.isEmpty() ? QStringLiteral("本机") : m_currentOperator;
}

QString DatabaseManager::currentOperatorRaw() const
{
    return m_currentOperator;
}

bool DatabaseManager::addOpLog(const QString &action, const QString &model,
                               const QString &name, const QString &detail)
{
    if (!m_db.isOpen())
        return false;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "INSERT INTO op_log(oper,action,model,name,detail,created_at) VALUES(?,?,?,?,?,?)"));
    q.addBindValue(currentOperator());
    q.addBindValue(action);
    q.addBindValue(model);
    q.addBindValue(name);
    q.addBindValue(detail);
    q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    return q.exec();
}

bool DatabaseManager::addOpLogOncePerDay(const QString &action, const QString &name,
                                         const QString &oper, const QString &detail)
{
    if (!m_db.isOpen())
        return false;

    const QDate today = QDate::currentDate();
    const QString dayStart = today.toString(Qt::ISODate);
    const QString dayEnd = today.addDays(1).toString(Qt::ISODate);

    static QMutex dailyLogMutex;
    // 每类每天仍只保留一条连接日志，但用最新一次的连接信息刷新该行，
    // 这样列表里能直接看到当前 IP / 账号，同时不会按 IP 拆成多条。
    static QHash<QString, QString> loggedToday;
    QMutexLocker lock(&dailyLogMutex);
    const QString key = dayStart + QStringLiteral("|") + action + QStringLiteral("|") + name;
    if (loggedToday.value(key) == detail)
        return false;

    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT id FROM op_log WHERE action=? AND name=? "
        "AND created_at>=? AND created_at<? ORDER BY id DESC LIMIT 1"));
    q.addBindValue(action);
    q.addBindValue(name);
    q.addBindValue(dayStart);
    q.addBindValue(dayEnd);
    if (!q.exec())
        return false;
    if (q.next()) {
        const int id = q.value(0).toInt();
        q.prepare(QStringLiteral("UPDATE op_log SET detail=?,created_at=? WHERE id=?"));
        q.addBindValue(detail);
        q.addBindValue(now);
        q.addBindValue(id);
        const bool ok = q.exec();
        if (ok)
            loggedToday.insert(key, detail);
        return ok;
    }

    q.prepare(QStringLiteral(
        "INSERT INTO op_log(oper,action,model,name,detail,created_at) VALUES(?,?,?,?,?,?)"));
    q.addBindValue(oper.isEmpty() ? QStringLiteral("系统") : oper);
    q.addBindValue(action);
    q.addBindValue(QString());
    q.addBindValue(name);
    q.addBindValue(detail);
    q.addBindValue(now);
    const bool ok = q.exec();
    if (ok)
        loggedToday.insert(key, detail);
    return ok;
}

void DatabaseManager::appendDeviceLog(const QString &line)
{
    if (m_dbDir.isEmpty()) return;
    const QString path = QDir(m_dbDir).filePath(QStringLiteral("设备日志.txt"));
    QDir().mkpath(m_dbDir);
    static const qint64 kMaxBytes = 10 * 1024 * 1024; // 10MB 上限，超过裁掉旧的一半
    QFileInfo fi(path);
    if (fi.exists() && fi.size() > kMaxBytes) {
        QFile src(path);
        if (src.open(QIODevice::ReadOnly)) {
            const QByteArray all = src.readAll();
            src.close();
            QFile dst(path);
            if (dst.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                dst.write(all.mid(all.size() / 2)); // 保留较新的一半
                dst.close();
            }
        }
    }
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append)) return;
    f.write((QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd hh:mm:ss"))
             + QStringLiteral("  ") + line + QLatin1Char('\n')).toUtf8());
    f.close();
}

QList<OpLog> DatabaseManager::opLogs(const QDateTime &since, const QString &keyword, int limit) const
{
    // 客户端本机没有 op_log 表，所有账号的操作都由服务器统一记录，这里转发只读查询
    if (!isServer()) return RemoteApiClient::instance().opLogs(since, keyword, limit);
    QList<OpLog> list;
    QSqlQuery q(m_db);
    const QString kw = keyword.trimmed();
    const QStringList words = kw.isEmpty()
        ? QStringList()
        : kw.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    QString sql = QStringLiteral(
        "SELECT id,oper,action,model,name,detail,created_at FROM op_log");
    if (!words.isEmpty()) {
        // 搜索时查全表：每个词在可搜索列中任一命中，词与词之间 AND。
        // 用 instr(upper(...)) 而不是 LIKE：% / _ 不会被当通配符，且大小写不敏感。
        QStringList andGroups;
        for (int i = 0; i < words.size(); ++i) {
            andGroups << QStringLiteral(
                "(instr(upper(coalesce(oper,'')),upper(?))>0"
                " OR instr(upper(coalesce(action,'')),upper(?))>0"
                " OR instr(upper(coalesce(model,'')),upper(?))>0"
                " OR instr(upper(coalesce(name,'')),upper(?))>0"
                " OR instr(upper(coalesce(detail,'')),upper(?))>0"
                " OR instr(upper(replace(coalesce(created_at,''),'T',' ')),upper(?))>0)");
        }
        sql += QStringLiteral(" WHERE ") + andGroups.join(QStringLiteral(" AND "));
    } else {
        sql += QStringLiteral(" WHERE created_at>=?");
    }
    sql += QStringLiteral(" ORDER BY id DESC");
    if (limit >= 0) sql += QStringLiteral(" LIMIT %1").arg(limit);
    q.prepare(sql);
    if (!words.isEmpty()) {
        for (const QString &w : words)
            for (int c = 0; c < 6; ++c) q.addBindValue(w);
    } else {
        q.addBindValue(since.toString(Qt::ISODate));
    }
    if (!q.exec())
        return list;
    while (q.next()) {
        OpLog l;
        l.id = q.value(0).toInt();
        l.oper = q.value(1).toString();
        l.action = q.value(2).toString();
        l.model = q.value(3).toString();
        l.name = q.value(4).toString();
        l.detail = q.value(5).toString();
        l.createdAt = QDateTime::fromString(q.value(6).toString(), Qt::ISODate);
        list << l;
    }
    return list;
}

bool DatabaseManager::deleteOpLog(int id)
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("DELETE FROM op_log WHERE id=?"));
    q.addBindValue(id);
    return q.exec();
}

bool DatabaseManager::clearOpLogs()
{
    QSqlQuery q(m_db);
    return q.exec(QStringLiteral("DELETE FROM op_log"));
}

// 为已存在（已迁移过）的库补齐新增列；建表时 CREATE 已含这些列，这里只处理旧库
void DatabaseManager::ensureProductColumns()
{
    QSqlQuery q(m_db);
    q.exec(QStringLiteral("PRAGMA table_info(product)"));
    QStringList have;
    while (q.next())
        have << q.value(1).toString();
    const QList<QPair<QString, QString>> cols = {
        {QStringLiteral("qty"), QStringLiteral("INTEGER NOT NULL DEFAULT 0")},
        {QStringLiteral("min_qty"), QStringLiteral("INTEGER NOT NULL DEFAULT 0")},
        {QStringLiteral("max_qty"), QStringLiteral("INTEGER NOT NULL DEFAULT 0")}};
    for (const auto &c : cols) {
        if (have.contains(c.first))
            continue;
        QSqlQuery a(m_db);
        a.exec(QStringLiteral("ALTER TABLE product ADD COLUMN %1 %2").arg(c.first, c.second));
    }
}

// 项目总进度由计划节点自动回算：取已完成节点中的最大目标进度；全部完成时强制 100%。
void DatabaseManager::recalcTechProjectProgress(int projectId, const QString &now,
                                                bool touchUpdatedAt)
{
    if (projectId <= 0 || !m_db.isOpen()) return;

    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT COALESCE(MAX(CASE WHEN status='完成' THEN planned_progress END),0),COUNT(*),"
        "SUM(CASE WHEN status='完成' THEN 1 ELSE 0 END) "
        "FROM tech_project_plan WHERE project_id=?"));
    q.addBindValue(projectId);
    int progress = 0;
    int total = 0;
    int done = 0;
    if (q.exec() && q.next()) {
        progress = qBound(0, q.value(0).toInt(), 100);
        total = q.value(1).toInt();
        done = q.value(2).toInt();
    }
    if (total > 0 && done >= total) progress = 100;

    QSqlQuery u(m_db);
    if (touchUpdatedAt) {
        u.prepare(QStringLiteral("UPDATE tech_project SET progress=?,updated_at=? WHERE id=?"));
        u.addBindValue(progress);
        u.addBindValue(now);
        u.addBindValue(projectId);
    } else {
        u.prepare(QStringLiteral("UPDATE tech_project SET progress=? WHERE id=?"));
        u.addBindValue(progress);
        u.addBindValue(projectId);
    }
    u.exec();
}

// 计划顺序按当前 sort_no,id 重新排出连续 1..N，修复历史重复/跳号。
void DatabaseManager::renumberTechProjectPlans(int projectId)
{
    if (projectId <= 0 || !m_db.isOpen()) return;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT id FROM tech_project_plan WHERE project_id=? ORDER BY sort_no,id"));
    q.addBindValue(projectId);
    if (!q.exec()) return;
    QList<int> ids;
    while (q.next()) ids << q.value(0).toInt();
    QSqlQuery u(m_db);
    u.prepare(QStringLiteral("UPDATE tech_project_plan SET sort_no=? WHERE id=? AND sort_no<>?"));
    for (int i = 0; i < ids.size(); ++i) {
        u.addBindValue(i + 1);
        u.addBindValue(ids.at(i));
        u.addBindValue(i + 1);
        u.exec();
    }
}

// 旧库的技术项目表没有 fold_state：0=自动归类，1=手动折叠，2=手动移出
void DatabaseManager::ensureTechProjectColumns()
{
    QSqlQuery q(m_db);
    q.exec(QStringLiteral("PRAGMA table_info(tech_project)"));
    QStringList have;
    while (q.next())
        have << q.value(1).toString();
    if (have.contains(QStringLiteral("fold_state")))
        return;
    QSqlQuery a(m_db);
    a.exec(QStringLiteral("ALTER TABLE tech_project ADD COLUMN fold_state INTEGER NOT NULL DEFAULT 0"));
}

// 旧库技术确认表补齐：要求确认日期、创建人，并统一状态文案
void DatabaseManager::ensureTechConfirmColumns()
{
    QSqlQuery q(m_db);
    q.exec(QStringLiteral("PRAGMA table_info(tech_confirm)"));
    QStringList have;
    while (q.next())
        have << q.value(1).toString();
    QSqlQuery a(m_db);
    if (!have.contains(QStringLiteral("due_date")))
        a.exec(QStringLiteral("ALTER TABLE tech_confirm ADD COLUMN due_date TEXT"));
    if (!have.contains(QStringLiteral("created_by")))
        a.exec(QStringLiteral("ALTER TABLE tech_confirm ADD COLUMN created_by TEXT"));
    a.exec(QStringLiteral("UPDATE tech_confirm SET status='待确认' WHERE status='待验证'"));
}

// 项目落地：零件号下的示意图直接挂零件记录，不再回资料中心建通用文档。
// 老库已有 tech_landing_part 表，CREATE TABLE IF NOT EXISTS 不会加列，这里按 PRAGMA 补齐。
void DatabaseManager::ensureLandingPartColumns()
{
    QSqlQuery q(m_db);
    q.exec(QStringLiteral("PRAGMA table_info(tech_landing_part)"));
    QStringList have;
    while (q.next())
        have << q.value(1).toString();
    QSqlQuery a(m_db);
    if (!have.contains(QStringLiteral("attachment")))
        a.exec(QStringLiteral("ALTER TABLE tech_landing_part ADD COLUMN attachment TEXT"));
    if (!have.contains(QStringLiteral("drawing_file")))
        a.exec(QStringLiteral("ALTER TABLE tech_landing_part ADD COLUMN drawing_file TEXT"));
    if (!have.contains(QStringLiteral("drawing_name")))
        a.exec(QStringLiteral("ALTER TABLE tech_landing_part ADD COLUMN drawing_name TEXT"));
}

// 项目落地资料增加「关联产品」：老库按 PRAGMA 补列，供产品图纸直接关联图纸板块。
void DatabaseManager::ensureLandingDocColumns()
{
    QSqlQuery q(m_db);
    q.exec(QStringLiteral("PRAGMA table_info(tech_landing_doc)"));
    QStringList have;
    while (q.next())
        have << q.value(1).toString();
    QSqlQuery a(m_db);
    if (!have.contains(QStringLiteral("product_ids")))
        a.exec(QStringLiteral("ALTER TABLE tech_landing_doc ADD COLUMN product_ids TEXT"));
    if (!have.contains(QStringLiteral("product_text")))
        a.exec(QStringLiteral("ALTER TABLE tech_landing_doc ADD COLUMN product_text TEXT"));
    // 2026-12-04：项目资料支持真实文件存储到磁盘目录
    if (!have.contains(QStringLiteral("file_path")))
        a.exec(QStringLiteral("ALTER TABLE tech_landing_doc ADD COLUMN file_path TEXT"));
    if (!have.contains(QStringLiteral("stored_name")))
        a.exec(QStringLiteral("ALTER TABLE tech_landing_doc ADD COLUMN stored_name TEXT"));
    if (!have.contains(QStringLiteral("orig_name")))
        a.exec(QStringLiteral("ALTER TABLE tech_landing_doc ADD COLUMN orig_name TEXT"));
}

// 项目落地主表也支持直接关联图纸板块产品，老库按 PRAGMA 补列。
void DatabaseManager::ensureLandingProjectColumns()
{
    QSqlQuery q(m_db);
    q.exec(QStringLiteral("PRAGMA table_info(tech_landing_project)"));
    QStringList have;
    while (q.next())
        have << q.value(1).toString();
    QSqlQuery a(m_db);
    if (!have.contains(QStringLiteral("product_ids")))
        a.exec(QStringLiteral("ALTER TABLE tech_landing_project ADD COLUMN product_ids TEXT"));
    if (!have.contains(QStringLiteral("product_text")))
        a.exec(QStringLiteral("ALTER TABLE tech_landing_project ADD COLUMN product_text TEXT"));
}

// 评审记录按纸质《新品评审单》补列：数量、四部门签名与签名日期。
// 老库靠 PRAGMA 补列，已有数据不受影响。
void DatabaseManager::ensureLandingReviewColumns()
{
    QSqlQuery q(m_db);
    q.exec(QStringLiteral("PRAGMA table_info(tech_landing_review)"));
    QStringList have;
    while (q.next())
        have << q.value(1).toString();
    const QStringList cols = {
        QStringLiteral("quantity"), QStringLiteral("tech_signer"), QStringLiteral("tech_sign_date"),
        QStringLiteral("produce_signer"), QStringLiteral("produce_sign_date"),
        QStringLiteral("quality_signer"), QStringLiteral("quality_sign_date"),
        QStringLiteral("purchase_signer"), QStringLiteral("purchase_sign_date"),
        QStringLiteral("attachment_file"), QStringLiteral("attachment_name")};
    for (const QString &c : cols) {
        if (have.contains(c)) continue;
        QSqlQuery a(m_db);
        a.exec(QStringLiteral("ALTER TABLE tech_landing_review ADD COLUMN %1 TEXT").arg(c));
    }
}

// 项目落地状态收敛为四个口径；旧库中的细分状态在启动时一次性归并，界面只给新选项。
void DatabaseManager::normalizeLandingStatuses()
{
    QSqlQuery q(m_db);
    q.exec(QStringLiteral(
        "UPDATE tech_landing_project SET project_status='待评审' "
        "WHERE project_status IN ('资料准备中','评审中')"));
    q.exec(QStringLiteral(
        "UPDATE tech_landing_project SET project_status='有条件通过' "
        "WHERE project_status='临时方案生产'"));
    q.exec(QStringLiteral(
        "UPDATE tech_landing_project SET project_status='评审通过' "
        "WHERE project_status='已量产'"));
    q.exec(QStringLiteral(
        "UPDATE tech_landing_project SET review_result='未评审' "
        "WHERE review_result='需重新评审'"));
    q.exec(QStringLiteral(
        "UPDATE tech_landing_project SET quality_status='未评审' "
        "WHERE quality_status='需重新评审'"));
    q.exec(QStringLiteral(
        "UPDATE tech_landing_review SET conclusion='未评审' "
        "WHERE conclusion='需重新评审'"));
    // 老项目落地可能只有当前评审版本、没有评审记录行，导致「评审记录」页签空表、
    // 无法修改 / 设为当前评审 / 生成快照；这里按项目补一条默认评审记录（A0、未评审、当前）。
    q.exec(QStringLiteral(
        "INSERT INTO tech_landing_review(project_id,review_version,review_date,conclusion,"
        "produce_allowed,purchase_allowed,is_current,created_at,updated_at) "
        "SELECT p.id, CASE WHEN IFNULL(p.current_review,'')='' THEN 'A0' ELSE p.current_review END,"
        " date('now','localtime'), '未评审', '否', '否', 1,"
        " datetime('now','localtime'), datetime('now','localtime') "
        "FROM tech_landing_project p "
        "WHERE NOT EXISTS (SELECT 1 FROM tech_landing_review r WHERE r.project_id=p.id)"));
}

// 旧版 mold_item 表字段较少，CREATE TABLE IF NOT EXISTS 不会改动已存在的表；
// 这里按 PRAGMA 补齐新增列，保证升级后不丢数据。
void DatabaseManager::ensureMoldColumns()
{
    QSqlQuery q(m_db);
    q.exec(QStringLiteral("PRAGMA table_info(mold_item)"));
    QStringList have;
    while (q.next())
        have << q.value(1).toString();
    const QList<QPair<QString, QString>> cols = {
        {QStringLiteral("machine_type"), QStringLiteral("TEXT")},
        {QStringLiteral("terminal_info"), QStringLiteral("TEXT")},
        {QStringLiteral("machine_no"), QStringLiteral("TEXT")},
        {QStringLiteral("seal_image"), QStringLiteral("TEXT")},
        {QStringLiteral("terminal_image"), QStringLiteral("TEXT")},
        {QStringLiteral("orientation"), QStringLiteral("TEXT")},
        {QStringLiteral("department"), QStringLiteral("TEXT")},
        {QStringLiteral("area"), QStringLiteral("TEXT")},
        {QStringLiteral("keeper"), QStringLiteral("TEXT")},
        {QStringLiteral("vendor"), QStringLiteral("TEXT")}};
    for (const auto &c : cols) {
        if (have.contains(c.first))
            continue;
        QSqlQuery a(m_db);
        a.exec(QStringLiteral("ALTER TABLE mold_item ADD COLUMN %1 %2").arg(c.first, c.second));
    }
}

// 早期版本的 product 表唯一约束为 UNIQUE(category, material_code)，
// 现行逻辑按 UNIQUE(category, model) 查重。CREATE TABLE IF NOT EXISTS 不会
// 修改已存在的表，这里检测到旧约束时重建该表，避免保存时报 UNIQUE 冲突。
// 注意：旧表的列集可能与当前代码不一致（早期版本可能缺列），
// 因此按 PRAGMA table_info 的实际列迁移，缺的列迁移后补齐。
void DatabaseManager::migrateLegacyProductTable()
{
    QSqlQuery q(m_db);
    q.exec(QStringLiteral(
        "SELECT sql FROM sqlite_master WHERE type='table' AND name='product'"));
    if (!q.next())
        return; // 表不存在，交给 createTables
    QString compact;
    const QString sql = q.value(0).toString();
    for (const QChar &c : sql)
        if (!c.isSpace())
            compact += c;
    if (compact.contains(QStringLiteral("UNIQUE(category,model)")))
        return; // 已是最新结构

    // 旧表实际拥有的列
    QStringList oldCols;
    q.exec(QStringLiteral("PRAGMA table_info(product)"));
    while (q.next()) oldCols << q.value(1).toString();

    // 新表列定义（与 createTables 保持一致）
    const QStringList want = {
        QStringLiteral("id"), QStringLiteral("category"),
        QStringLiteral("material_code"), QStringLiteral("name"),
        QStringLiteral("model"), QStringLiteral("hw_version"),
        QStringLiteral("sw_version"), QStringLiteral("remark"),
        QStringLiteral("creator"), QStringLiteral("created_at"),
        QStringLiteral("updated_at"), QStringLiteral("qty"),
        QStringLiteral("min_qty"), QStringLiteral("max_qty")};
    QStringList common; // 新旧都有的列，按新表顺序
    for (const QString &c : want)
        if (oldCols.contains(c)) common << c;
    if (!common.contains(QStringLiteral("category")))
        return; // 连分类列都没有的表无法迁移

    q.exec(QStringLiteral("BEGIN"));
    QSqlQuery n(m_db);
    bool ok = n.exec(QStringLiteral(
        "CREATE TABLE product_new("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " category TEXT NOT NULL,"
        " material_code TEXT NOT NULL,"
        " name TEXT, model TEXT,"
        " hw_version TEXT, sw_version TEXT,"
        " remark TEXT,"
        " creator TEXT,"
        " created_at TEXT, updated_at TEXT,"
        " qty INTEGER NOT NULL DEFAULT 0,"
        " min_qty INTEGER NOT NULL DEFAULT 0,"
        " max_qty INTEGER NOT NULL DEFAULT 0,"
        " UNIQUE(category, model))"));
    if (ok) {
        const QString cols = common.join(QStringLiteral(","));
        ok = n.exec(QStringLiteral(
            "INSERT OR IGNORE INTO product_new(%1) SELECT %1 FROM product ORDER BY id")
            .arg(cols));
    }
    ok = ok && n.exec(QStringLiteral(
        // 旧库可能存在 (category,model) 相同但物料编码不同的重复记录，
        // 未迁入的关联数据并到保留记录上（找不到对应记录时保持原值）
        "UPDATE drawing SET product_id=COALESCE("
        " (SELECT n.id FROM product_new n WHERE n.category="
        "  (SELECT category FROM product WHERE id=drawing.product_id)"
        "  AND n.model=(SELECT model FROM product WHERE id=drawing.product_id)),"
        " product_id)"
        " WHERE product_id NOT IN (SELECT id FROM product_new)"))
        && n.exec(QStringLiteral(
        "UPDATE product_ext SET product_id=COALESCE("
        " (SELECT n.id FROM product_new n WHERE n.category="
        "  (SELECT category FROM product WHERE id=product_ext.product_id)"
        "  AND n.model=(SELECT model FROM product WHERE id=product_ext.product_id)),"
        " product_id)"
        " WHERE product_id NOT IN (SELECT id FROM product_new)"))
        && n.exec(QStringLiteral(
        "UPDATE change_log SET product_id=COALESCE("
        " (SELECT n.id FROM product_new n WHERE n.category="
        "  (SELECT category FROM product WHERE id=change_log.product_id)"
        "  AND n.model=(SELECT model FROM product WHERE id=change_log.product_id)),"
        " product_id)"
        " WHERE product_id NOT IN (SELECT id FROM product_new)"))
        && n.exec(QStringLiteral("DROP TABLE product"))
        && n.exec(QStringLiteral("ALTER TABLE product_new RENAME TO product"));
    if (!ok) {
        n.exec(QStringLiteral("ROLLBACK"));
        qWarning() << "product 表迁移失败:" << n.lastError().text();
        return;
    }
    n.exec(QStringLiteral("COMMIT"));
    // 补齐旧表缺失的列（新代码会读写它们）
    for (const QString &c : want) {
        if (oldCols.contains(c)) continue;
        QSqlQuery a(m_db);
        if (c == QStringLiteral("material_code"))
            a.exec(QStringLiteral(
                "ALTER TABLE product ADD COLUMN material_code TEXT NOT NULL DEFAULT ''"));
        else if (c == QStringLiteral("qty") || c == QStringLiteral("min_qty")
                 || c == QStringLiteral("max_qty"))
            a.exec(QStringLiteral(
                "ALTER TABLE product ADD COLUMN %1 INTEGER NOT NULL DEFAULT 0").arg(c));
        else
            a.exec(QStringLiteral("ALTER TABLE product ADD COLUMN %1 TEXT").arg(c));
    }
    qInfo() << "product 表已迁移为 UNIQUE(category, model)";
}

void DatabaseManager::seedDefaults()
{
    QSqlQuery q(m_db);
    q.exec(QStringLiteral("SELECT COUNT(*) FROM field_config"));
    if (q.next() && q.value(0).toInt() == 0) {
        // 控制器默认特有字段：护套针数、硬件版本号、软件版本号（走 ext 机制，不再对所有分类显示）
        // 每次插入新建 QSqlQuery，避免复用同一查询导致绑定值累积
        auto addField = [&](const QString &key, const QString &label, int sort) {
            QSqlQuery ins(m_db);
            ins.prepare(QStringLiteral(
                "INSERT INTO field_config(category,field_key,field_label,sort) VALUES(?,?,?,?)"));
            ins.addBindValue(QStringLiteral("控制器"));
            ins.addBindValue(key);
            ins.addBindValue(label);
            ins.addBindValue(sort);
            ins.exec();
        };
        addField(QStringLiteral("护套针数"), QStringLiteral("护套针数"), 0);
        addField(QStringLiteral("hw_version"), QStringLiteral("硬件版本号"), 10);
        addField(QStringLiteral("sw_version"), QStringLiteral("软件版本号"), 11);
    }
    q.exec(QStringLiteral("SELECT COUNT(*) FROM user"));
    if (q.next() && q.value(0).toInt() == 0) {
        q.prepare(QStringLiteral("INSERT INTO user(username,password,role) VALUES(?,?,?)"));
        q.addBindValue(QStringLiteral("admin"));
        q.addBindValue(QStringLiteral("123456")); // 框架阶段明文，后续改哈希
        q.addBindValue(QStringLiteral("admin"));
        q.exec();
    }
}

// ==================== 芯片查询（重要芯片台账） ====================
namespace {
ChipItem chipFromQuery(const QSqlQuery &q)
{
    ChipItem c;
    c.id       = q.value(0).toInt();
    c.hardware = q.value(1).toString();
    c.category = q.value(2).toString();
    c.model    = q.value(3).toString();
    c.qty      = q.value(4).toInt();
    c.function = q.value(5).toString();
    c.country  = q.value(6).toString();
    c.brand    = q.value(7).toString();
    c.remark   = q.value(8).toString();
    return c;
}
} // namespace

// 初始 Excel 把恩智浦（NXP）的产地误填成「德国」，实际它是荷兰公司。
// 已经灌进库的旧数据不会被 seedChipData() 重灌，所以这里单独做一次性订正；
// 用 app_meta 打标记，只跑一次，避免日后反复覆盖管理员手工修改的国家。
void DatabaseManager::fixChipBrandCountry()
{
    if (!m_db.isOpen())
        return;
    QSqlQuery q(m_db);
    if (q.exec(QStringLiteral("SELECT value FROM app_meta WHERE key='chip_nxp_country_fixed'"))
        && q.next() && q.value(0).toString() == QLatin1String("1"))
        return;
    const QString brand = QStringLiteral("恩智浦（NXP）");
    const QString country = QStringLiteral("荷兰");
    QSqlQuery up(m_db);
    up.prepare(QStringLiteral(
        "UPDATE chip_item SET country=?, updated_at=? "
        "WHERE brand=? AND (country IS NULL OR country<>?)"));
    up.addBindValue(country);
    up.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    up.addBindValue(brand);
    up.addBindValue(country);
    if (!up.exec()) {
        qWarning() << "fix chip brand country failed:" << up.lastError().text();
        return;
    }
    q.exec(QStringLiteral(
        "INSERT OR REPLACE INTO app_meta(key,value) VALUES('chip_nxp_country_fixed','1')"));
}

// 表格只作初始数据来源：首次启动把 :/data/chip_seed.json 灌进来，
// 之后系统内的增删改就是唯一数据源，任何时候都不覆盖用户数据。
void DatabaseManager::seedChipData()
{
    if (!m_db.isOpen())
        return;
    fixChipBrandCountry(); // 旧库产地填错的先订正，再判断是否需要灌初始数据
    QSqlQuery q(m_db);
    if (q.exec(QStringLiteral("SELECT value FROM app_meta WHERE key='chip_seeded'"))
        && q.next() && q.value(0).toString() == QLatin1String("1"))
        return;
    if (q.exec(QStringLiteral("SELECT COUNT(*) FROM chip_item"))
        && q.next() && q.value(0).toInt() > 0) {
        q.exec(QStringLiteral(
            "INSERT OR REPLACE INTO app_meta(key,value) VALUES('chip_seeded','1')"));
        return;
    }
    QFile f(QStringLiteral(":/data/chip_seed.json"));
    if (!f.open(QIODevice::ReadOnly)) {
        qWarning() << "chip seed resource missing";
        return;
    }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isArray()) {
        qWarning() << "chip seed json invalid:" << pe.errorString();
        return;
    }
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    m_db.transaction();
    QSqlQuery ins(m_db);
    ins.prepare(QStringLiteral(
        "INSERT INTO chip_item(hardware,category,model,qty,function,country,brand,remark,"
        "creator,created_at,updated_at) VALUES(?,?,?,?,?,?,?,?,?,?,?)"));
    for (const QJsonValue &v : doc.array()) {
        const QJsonObject o = v.toObject();
        ins.addBindValue(o.value(QStringLiteral("hardware")).toString());
        ins.addBindValue(o.value(QStringLiteral("type")).toString());
        ins.addBindValue(o.value(QStringLiteral("model")).toString());
        ins.addBindValue(o.value(QStringLiteral("qty")).toInt());
        ins.addBindValue(o.value(QStringLiteral("function")).toString());
        ins.addBindValue(o.value(QStringLiteral("country")).toString());
        ins.addBindValue(o.value(QStringLiteral("brand")).toString());
        ins.addBindValue(QString());                 // 备注预留为空
        ins.addBindValue(QStringLiteral("system"));  // 初始导入
        ins.addBindValue(now);
        ins.addBindValue(now);
        ins.exec();
    }
    m_db.commit();
    q.exec(QStringLiteral(
        "INSERT OR REPLACE INTO app_meta(key,value) VALUES('chip_seeded','1')"));
}

QStringList DatabaseManager::chipHardwares(QString *err) const
{
    if (err) err->clear();
    if (!isServer())
        return RemoteApiClient::instance().chipHardwares(err);
    QStringList out;
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral(
            "SELECT DISTINCT hardware FROM chip_item WHERE hardware<>'' ORDER BY hardware"))) {
        if (err) *err = q.lastError().text();
        return out;
    }
    while (q.next())
        out << q.value(0).toString();
    return out;
}

QList<ChipItem> DatabaseManager::chipModelDict(QString *err) const
{
    if (err) err->clear();
    if (!isServer())
        return RemoteApiClient::instance().chipModelDict(err);
    QList<ChipItem> out;
    QStringList seen;
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral(
            "SELECT id,hardware,category,model,qty,function,country,brand,remark "
            "FROM chip_item ORDER BY model, id"))) {
        if (err) *err = q.lastError().text();
        return out;
    }
    while (q.next()) {
        const QString key = q.value(3).toString().trimmed().toUpper();
        if (seen.contains(key))
            continue;
        seen.append(key);
        out.append(chipFromQuery(q));
    }
    return out;
}

QList<ChipItem> DatabaseManager::chipSearch(const QString &mode, const QString &keyword,
                                            int limit, int *total, QString *err) const
{
    if (total) *total = 0;
    if (err) err->clear();
    if (!isServer())
        return RemoteApiClient::instance().chipSearch(mode, keyword, limit, total, err);

    QList<ChipItem> out;
    const QString kw = keyword.trimmed();
    const bool byHardware = (mode != QLatin1String("model"));
    const QString col = byHardware ? QStringLiteral("hardware") : QStringLiteral("model");
    const QString where = kw.isEmpty()
        ? QString()
        : QStringLiteral(" WHERE instr(upper(%1), upper(?)) > 0").arg(col);

    QSqlQuery cnt(m_db);
    cnt.prepare(QStringLiteral("SELECT COUNT(*) FROM chip_item") + where);
    if (!kw.isEmpty())
        cnt.addBindValue(kw);
    if (cnt.exec() && cnt.next() && total)
        *total = cnt.value(0).toInt();

    QString sql = QStringLiteral(
        "SELECT id,hardware,category,model,qty,function,country,brand,remark "
        "FROM chip_item") + where
        + QStringLiteral(" ORDER BY %1, category, model, id").arg(col);
    if (limit > 0)
        sql += QStringLiteral(" LIMIT %1").arg(limit);
    QSqlQuery q(m_db);
    q.prepare(sql);
    if (!kw.isEmpty())
        q.addBindValue(kw);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return out;
    }
    while (q.next())
        out.append(chipFromQuery(q));
    return out;
}

bool DatabaseManager::chipSave(ChipItem *item, QString *err)
{
    if (err) err->clear();
    if (!item)
        return false;
    if (!isServer())
        return RemoteApiClient::instance().chipSave(item, err);
    if (item->hardware.trimmed().isEmpty() || item->model.trimmed().isEmpty()) {
        if (err) *err = QStringLiteral("硬件版本和型号不能为空");
        return false;
    }
    const bool isNew = (item->id <= 0);
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    QSqlQuery q(m_db);
    bool ok = false;
    if (!isNew) {
        q.prepare(QStringLiteral(
            "UPDATE chip_item SET hardware=?,category=?,model=?,qty=?,function=?,"
            "country=?,brand=?,remark=?,updated_at=? WHERE id=?"));
        q.addBindValue(item->hardware);
        q.addBindValue(item->category);
        q.addBindValue(item->model);
        q.addBindValue(item->qty);
        q.addBindValue(item->function);
        q.addBindValue(item->country);
        q.addBindValue(item->brand);
        q.addBindValue(item->remark);
        q.addBindValue(now);
        q.addBindValue(item->id);
        ok = q.exec();
    } else {
        q.prepare(QStringLiteral(
            "INSERT INTO chip_item(hardware,category,model,qty,function,country,brand,remark,"
            "creator,created_at,updated_at) VALUES(?,?,?,?,?,?,?,?,?,?,?)"));
        q.addBindValue(item->hardware);
        q.addBindValue(item->category);
        q.addBindValue(item->model);
        q.addBindValue(item->qty);
        q.addBindValue(item->function);
        q.addBindValue(item->country);
        q.addBindValue(item->brand);
        q.addBindValue(item->remark);
        q.addBindValue(currentOperator());
        q.addBindValue(now);
        q.addBindValue(now);
        ok = q.exec();
        if (ok)
            item->id = q.lastInsertId().toInt();
    }
    if (!ok) {
        if (err) *err = q.lastError().text();
        return false;
    }
    addOpLog(isNew ? QStringLiteral("新增芯片") : QStringLiteral("修改芯片"),
             item->model, item->hardware,
             QStringLiteral("%1 · %2 颗").arg(item->model).arg(item->qty));
    return true;
}

bool DatabaseManager::chipDelete(int id, QString *err)
{
    if (err) err->clear();
    if (id <= 0)
        return false;
    if (!isServer())
        return RemoteApiClient::instance().chipDelete(id, err);
    QString oldModel, oldHardware;
    QSqlQuery g(m_db);
    g.prepare(QStringLiteral("SELECT model,hardware FROM chip_item WHERE id=?"));
    g.addBindValue(id);
    if (g.exec() && g.next()) {
        oldModel = g.value(0).toString();
        oldHardware = g.value(1).toString();
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("DELETE FROM chip_item WHERE id=?"));
    q.addBindValue(id);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    addOpLog(QStringLiteral("删除芯片"), oldModel, oldHardware,
             QStringLiteral("id=%1").arg(id));
    return true;
}

// ==================== 端子机模具台账 ====================
namespace {
MoldItem moldFromQuery(const QSqlQuery &q)
{
    // 列顺序：id,mold_code,type,machine_type,terminals,press_wire,terminal_info,
    // seal_info,seal_image,terminal_image,harness,orientation,department,area,
    // keeper,vendor,remark,status,creator,created_at,updated_at
    MoldItem m;
    m.id = q.value(0).toInt();
    m.moldCode = q.value(1).toString();
    m.type = q.value(2).toString();
    m.machineType = q.value(3).toString();
    m.terminals = q.value(4).toString();
    m.pressWire = q.value(5).toString();
    m.terminalInfo = q.value(6).toString();
    m.sealInfo = q.value(7).toString();
    m.machineNo = q.value(8).toString();
    m.sealImage = q.value(9).toString();
    m.terminalImage = q.value(10).toString();
    m.harness = q.value(11).toString();
    m.orientation = q.value(12).toString();
    m.department = q.value(13).toString();
    m.area = q.value(14).toString();
    m.keeper = q.value(15).toString();
    m.vendor = q.value(16).toString();
    m.remark = q.value(17).toString();
    m.status = q.value(18).toInt();
    m.creator = q.value(19).toString();
    m.createdAt = q.value(20).toString();
    m.updatedAt = q.value(21).toString();
    return m;
}
const QString kMoldColumns = QStringLiteral(
    "id,mold_code,type,machine_type,terminals,press_wire,terminal_info,seal_info,"
    "machine_no,seal_image,terminal_image,harness,orientation,department,area,keeper,"
    "vendor,remark,status,creator,created_at,updated_at");
} // namespace

QList<MoldItem> DatabaseManager::moldSearch(const QString &keyword, const QString &status,
                                            int limit, int *total, QString *err) const
{
    if (total) *total = 0;
    if (err) err->clear();
    if (!isServer())
        return RemoteApiClient::instance().moldSearch(keyword, status, limit, total, err);

    QList<MoldItem> out;
    const QString kw = keyword.trimmed();
    QStringList cond;
    QVariantList binds;
    if (!kw.isEmpty()) {
        cond << QStringLiteral("(instr(upper(coalesce(mold_code,'')),upper(?))>0"
                               " OR instr(upper(coalesce(terminals,'')),upper(?))>0"
                               " OR instr(upper(coalesce(harness,'')),upper(?))>0"
                               " OR instr(upper(coalesce(press_wire,'')),upper(?))>0"
                               " OR instr(upper(coalesce(terminal_info,'')),upper(?))>0"
                               " OR instr(upper(coalesce(keeper,'')),upper(?))>0)");
        binds << kw << kw << kw << kw << kw << kw;
    }
    if (status == QLatin1String("incomplete"))
        cond << QStringLiteral("status=0");
    else if (status == QLatin1String("complete"))
        cond << QStringLiteral("status=1");
    else if (status == QLatin1String("checked"))
        cond << QStringLiteral("status=2");
    const QString where = cond.isEmpty() ? QString() : QStringLiteral(" WHERE ") + cond.join(QStringLiteral(" AND "));

    QSqlQuery cnt(m_db);
    cnt.prepare(QStringLiteral("SELECT COUNT(*) FROM mold_item") + where);
    for (const QVariant &v : binds) cnt.addBindValue(v);
    if (cnt.exec() && cnt.next() && total) *total = cnt.value(0).toInt();

    QString sql = QStringLiteral("SELECT ") + kMoldColumns
        + QStringLiteral(" FROM mold_item") + where
        + QStringLiteral(" ORDER BY status, mold_code, id");
    if (limit > 0) sql += QStringLiteral(" LIMIT %1").arg(limit);
    QSqlQuery q(m_db);
    q.prepare(sql);
    for (const QVariant &v : binds) q.addBindValue(v);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return out;
    }
    while (q.next()) out.append(moldFromQuery(q));
    return out;
}

bool DatabaseManager::moldSave(MoldItem *item, QString *err)
{
    if (err) err->clear();
    if (!item) return false;
    if (!isServer()) return RemoteApiClient::instance().moldSave(item, err);
    const bool isNew = (item->id <= 0);
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    QSqlQuery q(m_db);
    bool ok = false;
    if (!isNew) {
        q.prepare(QStringLiteral(
            "UPDATE mold_item SET mold_code=?,type=?,machine_type=?,terminals=?,press_wire=?,"
            "terminal_info=?,seal_info=?,machine_no=?,seal_image=?,terminal_image=?,harness=?,"
            "orientation=?,department=?,area=?,keeper=?,vendor=?,remark=?,status=?,updated_at=? "
            "WHERE id=?"));
    } else {
        q.prepare(QStringLiteral(
            "INSERT INTO mold_item(mold_code,type,machine_type,terminals,press_wire,terminal_info,"
            "seal_info,machine_no,seal_image,terminal_image,harness,orientation,department,area,"
            "keeper,vendor,remark,status,creator,created_at,updated_at) "
            "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
    }
    q.addBindValue(item->moldCode);
    q.addBindValue(item->type);
    q.addBindValue(item->machineType);
    q.addBindValue(item->terminals);
    q.addBindValue(item->pressWire);
    q.addBindValue(item->terminalInfo);
    q.addBindValue(item->sealInfo);
    q.addBindValue(item->machineNo);
    q.addBindValue(item->sealImage);
    q.addBindValue(item->terminalImage);
    q.addBindValue(item->harness);
    q.addBindValue(item->orientation);
    q.addBindValue(item->department);
    q.addBindValue(item->area);
    q.addBindValue(item->keeper);
    q.addBindValue(item->vendor);
    q.addBindValue(item->remark);
    q.addBindValue(item->status);
    if (isNew) {
        q.addBindValue(currentOperator());
        q.addBindValue(now);
        q.addBindValue(now);
    } else {
        q.addBindValue(now);
        q.addBindValue(item->id);
    }
    ok = q.exec();
    if (ok && isNew) item->id = q.lastInsertId().toInt();
    if (!ok) {
        if (err) *err = q.lastError().text();
        return false;
    }
    addOpLog(isNew ? QStringLiteral("新增模具") : QStringLiteral("修改模具"),
             item->moldCode.isEmpty() ? item->terminals : item->moldCode,
             item->machineType, item->terminals);
    return true;
}

bool DatabaseManager::moldDelete(int id, QString *err)
{
    if (err) err->clear();
    if (id <= 0) return false;
    if (!isServer()) return RemoteApiClient::instance().moldDelete(id, err);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("DELETE FROM mold_item WHERE id=?"));
    q.addBindValue(id);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    addOpLog(QStringLiteral("删除模具"), QString(), QString(), QStringLiteral("id=%1").arg(id));
    return true;
}

// ==================== 线束下线 ====================
namespace {
CutItem cutItemFromQuery(const QSqlQuery &q)
{
    CutItem it;
    it.id = q.value(0).toInt();
    it.batchId = q.value(1).toInt();
    it.seq = q.value(2).toInt();
    it.circuit = q.value(3).toString();
    it.material = q.value(4).toString();
    it.section = q.value(5).toString();
    it.color = q.value(6).toString();
    it.wireLength = q.value(7).toString();
    it.stripLeft = q.value(8).toString();
    it.stripRight = q.value(9).toString();
    it.terminalLeft = q.value(10).toString();
    it.terminalRight = q.value(11).toString();
    it.workLeft = q.value(12).toString();
    it.workRight = q.value(13).toString();
    return it;
}
CutTask cutTaskFromQuery(const QSqlQuery &q)
{
    CutTask t;
    t.id = q.value(0).toInt();
    t.batchId = q.value(1).toInt();
    t.itemId = q.value(2).toInt();
    t.machineId = q.value(3).toInt();
    t.quantity = q.value(4).toInt();
    t.doneQty = q.value(5).toInt();
    t.status = q.value(6).toInt();
    t.operName = q.value(7).toString();
    t.createdAt = q.value(8).toString();
    t.finishedAt = q.value(9).toString();
    t.seq = q.value(10).toInt();
    t.circuit = q.value(11).toString();
    t.color = q.value(12).toString();
    t.wireLength = q.value(13).toString();
    t.section = q.value(14).toString();
    t.workLeft = q.value(15).toString();
    t.workRight = q.value(16).toString();
    t.batchCreatedAt = q.value(17).toString();
    t.material = q.value(18).toString();
    t.stripLeft = q.value(19).toString();
    t.stripRight = q.value(20).toString();
    t.terminalLeft = q.value(21).toString();
    t.terminalRight = q.value(22).toString();
    t.batchName = q.value(23).toString();
    t.batchNo = q.value(24).toString();
    return t;
}
} // namespace

QList<CutBatch> DatabaseManager::cutBatches(QString *err) const
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutBatches(err);
    QList<CutBatch> out;
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral("SELECT id,name,file_name,quantity,total_rows,creator,created_at,batch_no "
                               "FROM cut_harness ORDER BY id DESC"))) {
        if (err) *err = q.lastError().text();
        return out;
    }
    while (q.next()) {
        CutBatch b;
        b.id = q.value(0).toInt();
        b.name = q.value(1).toString();
        b.fileName = q.value(2).toString();
        b.quantity = q.value(3).toString();
        b.totalRows = q.value(4).toInt();
        b.creator = q.value(5).toString();
        b.createdAt = q.value(6).toString();
        b.batchNo = q.value(7).toString();
        out.append(b);
    }
    return out;
}

QList<CutPlan> DatabaseManager::cutPlans(QString *err) const
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutPlans(err);
    QList<CutPlan> out;
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral(
            "SELECT p.id,p.harness_id,p.name,p.plan_date,p.dispatching,p.creator,p.created_at,"
            "p.total_rows,p.quantity,p.task_group,"
            " (SELECT COUNT(*) FROM cut_task t WHERE t.plan_id=p.id AND t.status>0) "
            "FROM cut_plan p ORDER BY p.plan_date DESC,p.id DESC"))) {
        if (err) *err = q.lastError().text();
        return out;
    }
    while (q.next()) {
        CutPlan p;
        p.id = q.value(0).toInt();
        p.harnessId = q.value(1).toInt();
        p.name = q.value(2).toString();
        p.planDate = q.value(3).toString();
        p.dispatching = q.value(4).toInt();
        p.creator = q.value(5).toString();
        p.createdAt = q.value(6).toString();
        p.totalRows = q.value(7).toInt();
        p.quantity = q.value(8).toInt() > 0 ? q.value(8).toInt() : 1;
        p.taskGroup = q.value(9).toString().trimmed().toUpper();
        p.taskCount = q.value(10).toInt();
        out.append(p);
    }
    return out;
}

int DatabaseManager::cutCreatePlan(int harnessId, const QString &planDate, const QString &creator,
                                   QString *err, int quantity)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutCreatePlan(harnessId, planDate, creator, err, quantity);
    if (quantity <= 0) quantity = 1;
    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral("SELECT name,total_rows FROM cut_harness WHERE id=?"))) {
        if (err) *err = q.lastError().text();
        return -1;
    }
    q.addBindValue(harnessId);
    if (!q.exec() || !q.next()) {
        if (err) *err = QStringLiteral("来源线束不存在");
        return -1;
    }
    const QString name = q.value(0).toString();
    const int rows = q.value(1).toInt();
    q.finish();
    // 同一线束同一天只允许建一个计划：重复建计划会让同批明细出现两份任务副本，
    // 设备做了副本、派工页却只显示派工中的那份，状态长期对不上（历史上的 59/67、62/66 就是这样产生的）。
    {
        QSqlQuery dup(m_db);
        dup.prepare(QStringLiteral(
            "SELECT total_rows,quantity,created_at FROM cut_plan"
            " WHERE harness_id=? AND plan_date=? ORDER BY id DESC LIMIT 1"));
        dup.addBindValue(harnessId);
        dup.addBindValue(planDate);
        if (dup.exec() && dup.next()) {
            if (err) *err = QStringLiteral(
                "该线束在 %1 已有计划（明细 %2 条，每条数量 %3，创建于 %4）。\n"
                "同一天同一线束只能建一个计划；如需调整数量，"
                "请到「生产计划」页双击该计划的「每条数量」修改。")
                .arg(planDate).arg(dup.value(0).toInt())
                .arg(dup.value(1).toInt()).arg(dup.value(2).toString());
            return -1;
        }
    }
    m_db.transaction();
    QSqlQuery ins(m_db);
    ins.prepare(QStringLiteral(
        "INSERT INTO cut_plan(harness_id,name,plan_date,dispatching,creator,created_at,total_rows,quantity) "
        "VALUES(?,?,?,0,?,?,?,?)"));
    ins.addBindValue(harnessId);
    ins.addBindValue(name);
    ins.addBindValue(planDate);
    ins.addBindValue(creator);
    ins.addBindValue(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
    ins.addBindValue(rows);
    ins.addBindValue(quantity);
    if (!ins.exec() || ins.numRowsAffected() <= 0) {
        if (err) *err = ins.lastError().text();
        m_db.rollback();
        return -1;
    }
    const int id = ins.lastInsertId().toInt();
    addOpLog(QStringLiteral("创建计划"), name, planDate, QStringLiteral("%1 条明细").arg(rows));
    m_db.commit();
    return id;
}

bool DatabaseManager::cutDeletePlan(int planId, QString *err)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutDeletePlan(planId, err);
    if (planId <= 0) {
        if (err) *err = QStringLiteral("计划 ID 无效");
        return false;
    }
    m_db.transaction();
    QSqlQuery q(m_db);
    // 只删除该计划派出的任务，不影响母版线束明细和其它计划
    q.prepare(QStringLiteral("DELETE FROM cut_task WHERE plan_id=?"));
    q.addBindValue(planId);
    bool ok = q.exec();
    q.prepare(QStringLiteral("DELETE FROM cut_plan WHERE id=?"));
    q.addBindValue(planId);
    ok &= q.exec();
    const int n = q.numRowsAffected();
    if (!ok) {
        if (err) *err = q.lastError().text();
        m_db.rollback();
        return false;
    }
    m_db.commit();
    if (n <= 0) {
        if (err) *err = QStringLiteral("计划不存在或已被删除");
        return false;
    }
    addOpLog(QStringLiteral("删除计划"), QString::number(planId), QString(), QString());
    return true;
}

bool DatabaseManager::cutSetPlanDispatching(int planId, bool on, QString *err)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutSetPlanDispatching(planId, on, err);
    // 设为派工中时的进组规则：
    //  - 取当前「最大组」；若该最大组尚未确认派工（组里没有 status>0 的正式任务），
    //    新计划继续进这个组（B 没确认派工前，再新建的计划仍进 B）。
    //  - 若最大组已确认派工，才进下一组；A→B→C→D，四组都占用则拒绝。
    //  - 取消派工中清空该计划的组。
    QString group;
    if (on) {
        QSqlQuery gq(m_db);
        QString maxGroup;
        if (gq.exec(QStringLiteral(
                "SELECT task_group FROM cut_plan WHERE dispatching=1 "
                "AND task_group IN ('A','B','C','D') ORDER BY task_group DESC LIMIT 1"))
            && gq.next())
            maxGroup = gq.value(0).toString().trimmed().toUpper();
        gq.finish();
        const QString order = QStringLiteral("ABCD");
        const int idx = maxGroup.isEmpty() ? -1 : order.indexOf(maxGroup.at(0));
        if (idx < 0) {
            group = QStringLiteral("A");
        } else {
            // 最大组是否已确认派工：该组任一计划下有 status>0 的任务
            QSqlQuery cq(m_db);
            cq.prepare(QStringLiteral(
                "SELECT 1 FROM cut_plan p JOIN cut_task t ON t.plan_id=p.id "
                "WHERE p.dispatching=1 AND p.task_group=? AND t.status>0 LIMIT 1"));
            cq.addBindValue(maxGroup);
            const bool committed = cq.exec() && cq.next();
            cq.finish();
            if (!committed) {
                group = maxGroup;   // 还没确认派工，继续用当前最大组
            } else if (idx + 1 >= order.size()) {
                if (err) *err = QStringLiteral("组已满（A/B/C/D 都已分配），请先完成前面的组再添加新计划");
                return false;
            } else {
                group = QString(order.at(idx + 1));
            }
        }
    }
    m_db.transaction();
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE cut_plan SET dispatching=?,task_group=? WHERE id=?"));
    q.addBindValue(on ? 1 : 0);
    q.addBindValue(group);
    q.addBindValue(planId);
    if (!q.exec() || q.numRowsAffected() <= 0) {
        if (err) *err = q.lastError().text().isEmpty() ? QStringLiteral("计划不存在") : q.lastError().text();
        m_db.rollback();
        return false;
    }
    // 设为派工中：计划下每条明细先落一条「待分配」任务（status=0，machine_id=0）。
    // 智能分配只做预演，确认派工时才把机台写进这些行，状态从 待分配 → 待确认 → 待生产。
    // 取消派工中：清掉尚未确认的待分配行，已派工的任务不受影响。
    QSqlQuery tq(m_db);
    if (on) {
        tq.prepare(QStringLiteral(
            "INSERT INTO cut_task(batch_id,plan_id,item_id,machine_id,quantity,done_qty,status,created_at) "
            "SELECT p.harness_id,p.id,i.id,0,"
            " CASE WHEN p.quantity>0 THEN p.quantity ELSE 1 END,0,0,? "
            "FROM cut_plan p JOIN cut_item i ON i.batch_id=p.harness_id "
            "WHERE p.id=? AND NOT EXISTS("
            " SELECT 1 FROM cut_task t WHERE t.plan_id=p.id AND t.item_id=i.id)"));
        tq.addBindValue(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
        tq.addBindValue(planId);
    } else {
        tq.prepare(QStringLiteral("DELETE FROM cut_task WHERE plan_id=? AND status=0"));
        tq.addBindValue(planId);
    }
    if (!tq.exec()) {
        if (err) *err = tq.lastError().text();
        m_db.rollback();
        return false;
    }
    m_db.commit();
    addOpLog(on ? QStringLiteral("计划设为派工中") : QStringLiteral("计划取消派工中"),
             QString::number(planId), QString(),
             on ? QStringLiteral("任务组 %1").arg(group) : QString());
    return true;
}

bool DatabaseManager::cutSetPlanQuantity(int planId, int quantity, QString *err)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutSetPlanQuantity(planId, quantity, err);
    if (planId <= 0 || quantity <= 0) {
        if (err) *err = QStringLiteral("计划或数量无效");
        return false;
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE cut_plan SET quantity=? WHERE id=?"));
    q.addBindValue(quantity);
    q.addBindValue(planId);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    if (q.numRowsAffected() <= 0) {
        if (err) *err = QStringLiteral("计划不存在");
        return false;
    }
    // 待分配任务的数量跟随计划，避免确认派工后数量还是旧值
    QSqlQuery uq(m_db);
    uq.prepare(QStringLiteral("UPDATE cut_task SET quantity=? WHERE plan_id=? AND status=0"));
    uq.addBindValue(quantity);
    uq.addBindValue(planId);
    uq.exec();
    addOpLog(QStringLiteral("设置计划数量"), QString::number(planId), QString(),
             QStringLiteral("每条任务 %1 根").arg(quantity));
    return true;
}

bool DatabaseManager::cutSetPlanGroup(int planId, const QString &group, QString *err)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutSetPlanGroup(planId, group, err);
    const QString g = group.trimmed().toUpper();
    if (planId <= 0 || !QStringLiteral("ABCD").contains(g)) {
        if (err) *err = QStringLiteral("任务组无效（只能是 A/B/C/D）");
        return false;
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE cut_plan SET task_group=? WHERE id=? AND dispatching=1"));
    q.addBindValue(g);
    q.addBindValue(planId);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    if (q.numRowsAffected() <= 0) {
        if (err) *err = QStringLiteral("计划不存在或未派工中，不能调整任务组");
        return false;
    }
    addOpLog(QStringLiteral("调整计划任务组"), QString::number(planId), QString(),
             QStringLiteral("任务组 %1").arg(g));
    return true;
}

bool DatabaseManager::cutPromoteTaskGroup(const QString &from, const QString &to, QString *err)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutPromoteTaskGroup(from, to, err);
    const QString f = from.trimmed().toUpper();
    const QString t = to.trimmed().toUpper();
    const QString order = QStringLiteral("ABCD");
    if (f.size() != 1 || t.size() != 1 || !order.contains(f) || !order.contains(t)
        || order.indexOf(f) - 1 != order.indexOf(t)) {
        if (err) *err = QStringLiteral("只能将任务组 B→A、C→B、D→C");
        return false;
    }

    QSqlQuery check(m_db);
    check.prepare(QStringLiteral(
        "SELECT COUNT(*) FROM cut_plan WHERE dispatching=1 AND task_group=?"));
    check.addBindValue(t);
    if (check.exec() && check.next() && check.value(0).toInt() > 0) {
        if (err) *err = QStringLiteral("上一任务组仍在派工中，无法提高任务组优先级。");
        return false;
    }

    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE cut_plan SET task_group=? WHERE dispatching=1 AND task_group=?"));
    q.addBindValue(t);
    q.addBindValue(f);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    const int affected = q.numRowsAffected();
    if (affected <= 0) {
        if (err) *err = QStringLiteral("当前任务组没有派工中的计划，无法提高优先级。");
        return false;
    }
    addOpLog(QStringLiteral("提高任务组优先级"), f, t,
             QStringLiteral("任务组 %1 移动至 %2，共 %3 个计划").arg(f, t).arg(affected));
    return true;
}

QList<CutItem> DatabaseManager::cutItems(int batchId, QString *err) const
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutItems(batchId, err);
    QList<CutItem> out;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT id,batch_id,seq,circuit,material,section,color,wire_length,"
                             "strip_left,strip_right,terminal_left,terminal_right,work_left,work_right "
                             "FROM cut_item WHERE batch_id=? ORDER BY seq,id"));
    q.addBindValue(batchId);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return out;
    }
    while (q.next()) out.append(cutItemFromQuery(q));
    return out;
}

int DatabaseManager::cutImportBatch(const CutBatch &batch, const QList<CutItem> &items, QString *err)
{
    if (err) err->clear();
    if (!isServer()) {
        int id = RemoteApiClient::instance().cutImportBatch(batch, items, err);
        return id;
    }
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    m_db.transaction();
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("INSERT INTO cut_harness(name,batch_no,file_name,quantity,total_rows,creator,created_at) "
                             "VALUES(?,?,?,?,?,?,?)"));
    q.addBindValue(batch.name);
    q.addBindValue(batch.batchNo.isEmpty() ? batch.name : batch.batchNo);
    q.addBindValue(batch.fileName);
    q.addBindValue(batch.quantity);
    q.addBindValue(items.size());
    q.addBindValue(batch.creator.isEmpty() ? currentOperator() : batch.creator);
    q.addBindValue(now);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        m_db.rollback();
        return -1;
    }
    const int batchId = q.lastInsertId().toInt();
    QSqlQuery ins(m_db);
    ins.prepare(QStringLiteral("INSERT INTO cut_item(batch_id,seq,circuit,material,section,color,wire_length,"
                               "strip_left,strip_right,terminal_left,terminal_right,work_left,work_right,"
                               "created_at) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
    for (const CutItem &it : items) {
        ins.addBindValue(batchId);
        ins.addBindValue(it.seq);
        ins.addBindValue(it.circuit);
        ins.addBindValue(it.material);
        ins.addBindValue(it.section);
        ins.addBindValue(it.color);
        ins.addBindValue(it.wireLength);
        ins.addBindValue(it.stripLeft);
        ins.addBindValue(it.stripRight);
        ins.addBindValue(it.terminalLeft);
        ins.addBindValue(it.terminalRight);
        ins.addBindValue(it.workLeft);
        ins.addBindValue(it.workRight);
        ins.addBindValue(now);
        if (!ins.exec()) {
            if (err) *err = ins.lastError().text();
            m_db.rollback();
            return -1;
        }
    }
    m_db.commit();
    addOpLog(QStringLiteral("导入下线表"), batch.name, batch.fileName,
             QStringLiteral("%1 条明细").arg(items.size()));
    return batchId;
}

bool DatabaseManager::cutDeleteBatch(int batchId, QString *err)
{
    if (err) err->clear();
    // ID 非法时直接失败：否则三条 DELETE 都是 0 行，却会被当成「删除成功」
    if (batchId <= 0) {
        if (err) *err = QStringLiteral("线束 ID 无效，请刷新列表后重新选择要删除的线束。");
        return false;
    }
    if (!isServer()) return RemoteApiClient::instance().cutDeleteBatch(batchId, err);
    m_db.transaction();
    QSqlQuery q(m_db);
    bool ok = true;
    q.prepare(QStringLiteral("DELETE FROM cut_task WHERE batch_id=?")); q.addBindValue(batchId);
    ok &= q.exec();
    q.prepare(QStringLiteral("DELETE FROM cut_item WHERE batch_id=?")); q.addBindValue(batchId);
    ok &= q.exec();
    q.prepare(QStringLiteral("DELETE FROM cut_harness WHERE id=?")); q.addBindValue(batchId);
    ok &= q.exec();
    const int harnessDeleted = ok ? q.numRowsAffected() : 0;
    if (!ok) {
        if (err) *err = q.lastError().text();
        m_db.rollback();
        return false;
    }
    // 线束主记录必须真的被删掉，否则不能报成功（防止「删除完成」但记录还在）
    if (harnessDeleted <= 0) {
        m_db.rollback();
        if (err) *err = QStringLiteral("线束不存在或已被删除，请刷新列表后重试。");
        return false;
    }
    m_db.commit();
    // 最后一条线束被删除后重置自增序列，下次导入从 ID=1 重新开始
    {
        QSqlQuery seq(m_db);
        if (seq.exec(QStringLiteral("SELECT COUNT(*) FROM cut_harness")) && seq.next()
            && seq.value(0).toInt() == 0) {
            const QStringList tables = { QStringLiteral("cut_harness"), QStringLiteral("cut_item"),
                                         QStringLiteral("cut_task"), QStringLiteral("cut_print_log") };
            for (const QString &table : tables)
                seq.exec(QStringLiteral("DELETE FROM sqlite_sequence WHERE name='%1'").arg(table));
        }
    }
    return true;
}

QList<CutMachine> DatabaseManager::cutMachines(QString *err) const
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutMachines(err);
    QList<CutMachine> out;
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral("SELECT id,code,name,capabilities,active FROM cut_machine ORDER BY id"))) {
        if (err) *err = q.lastError().text();
        return out;
    }
    while (q.next()) {
        CutMachine m;
        m.id = q.value(0).toInt();
        m.code = q.value(1).toString();
        m.name = q.value(2).toString();
        m.capabilities = q.value(3).toString();
        m.active = q.value(4).toInt();
        out.append(m);
    }
    return out;
}

bool DatabaseManager::cutSaveMachine(CutMachine *m, QString *err)
{
    if (err) err->clear();
    if (!m) return false;
    if (!isServer()) return RemoteApiClient::instance().cutSaveMachine(m, err);
    QSqlQuery q(m_db);
    if (m->id > 0) {
        q.prepare(QStringLiteral("UPDATE cut_machine SET code=?,name=?,capabilities=?,active=? WHERE id=?"));
        q.addBindValue(m->code); q.addBindValue(m->name); q.addBindValue(m->capabilities);
        q.addBindValue(m->active); q.addBindValue(m->id);
    } else {
        q.prepare(QStringLiteral("INSERT INTO cut_machine(code,name,capabilities,active) VALUES(?,?,?,?)"));
        q.addBindValue(m->code); q.addBindValue(m->name); q.addBindValue(m->capabilities);
        q.addBindValue(m->active);
    }
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    if (m->id <= 0) m->id = q.lastInsertId().toInt();
    return true;
}

QList<CutRule> DatabaseManager::cutRules(QString *err) const
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutRules(err);
    QList<CutRule> out;
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral("SELECT id,field,match_type,match_value,target_machine,enabled "
                               "FROM cut_rule ORDER BY id"))) {
        if (err) *err = q.lastError().text();
        return out;
    }
    while (q.next()) {
        CutRule r;
        r.id = q.value(0).toInt();
        r.field = q.value(1).toString();
        r.matchType = q.value(2).toString();
        r.matchValue = q.value(3).toString();
        r.machineId = q.value(4).toString().toInt();
        r.enabled = q.value(5).toInt();
        out.append(r);
    }
    // 命中多条时：专用件（端子/防水栓）优先于线径范围
    std::stable_sort(out.begin(), out.end(), [](const CutRule &a, const CutRule &b) {
        return cutRuleSpecificity(a) < cutRuleSpecificity(b);
    });
    return out;
}

bool DatabaseManager::cutSaveRule(CutRule *r, QString *err)
{
    if (err) err->clear();
    if (!r) return false;
    if (!isServer()) return RemoteApiClient::instance().cutSaveRule(r, err);
    if (r->machineId <= 0) {
        if (err) *err = QStringLiteral("请选择目标机台");
        return false;
    }
    if (r->field.isEmpty()) r->field = QStringLiteral("section");
    if (r->isRange()) {
        // 线径规则：匹配值统一存成 "最小-最大"
        double lo = 0.0, hi = 0.0;
        if (!cutRuleParseRange(r->matchValue, &lo, &hi)) {
            if (err) *err = QStringLiteral("线径范围格式不对，应形如 0.5-1.5");
            return false;
        }
        r->matchType = QStringLiteral("range");
        r->matchValue = QStringLiteral("%1-%2")
            .arg(QString::number(lo, 'g', 10), QString::number(hi, 'g', 10));
    } else {
        if (r->matchValue.trimmed().isEmpty()) {
            if (err) *err = QStringLiteral("请填写匹配值（如 PP2011101）");
            return false;
        }
        r->matchValue = r->matchValue.trimmed();
        if (r->matchType.isEmpty()) r->matchType = QStringLiteral("contains");
    }
    // 每台机器的「线径(截面)」范围规则只允许一条。
    // 新增时直接改写到已有规则上；编辑其它规则为线径时，删掉该机器旧的范围规则。
    if (r->isRange()) {
        QSqlQuery old(m_db);
        old.prepare(QStringLiteral(
            "SELECT id FROM cut_rule WHERE field=? AND target_machine=? AND id<>? LIMIT 1"));
        old.addBindValue(QStringLiteral("section"));
        old.addBindValue(QString::number(r->machineId));
        old.addBindValue(r->id);
        if (old.exec() && old.next()) {
            const int oldId = old.value(0).toInt();
            if (r->id <= 0) {
                r->id = oldId;
            } else {
                QSqlQuery del(m_db);
                del.prepare(QStringLiteral("DELETE FROM cut_rule WHERE id=?"));
                del.addBindValue(oldId);
                del.exec();
            }
        }
    }
    // 去重：同字段 + 同匹配方式 + 同匹配值（忽略大小写/首尾空格）+ 同目标机台视为重复
    {
        QSqlQuery dup(m_db);
        dup.prepare(QStringLiteral(
            "SELECT id FROM cut_rule WHERE field=? AND match_type=? "
            "AND LOWER(TRIM(match_value))=LOWER(TRIM(?)) "
            "AND target_machine=? AND id<>? LIMIT 1"));
        dup.addBindValue(r->field);
        dup.addBindValue(r->matchType);
        dup.addBindValue(r->matchValue);
        dup.addBindValue(QString::number(r->machineId));
        dup.addBindValue(r->id);
        if (dup.exec() && dup.next()) {
            if (err) {
                *err = QStringLiteral("已存在相同规则：%1「%2」→ 同一台机台（规则 #%3）。\n"
                                      "请直接修改原规则，或换一个匹配值。")
                           .arg(CutRule::fieldText(r->field), r->matchValue)
                           .arg(dup.value(0).toInt());
            }
            return false;
        }
    }
    QSqlQuery q(m_db);
    if (r->id > 0) {
        q.prepare(QStringLiteral("UPDATE cut_rule SET field=?,match_type=?,match_value=?,"
                                 "target_machine=?,enabled=? WHERE id=?"));
    } else {
        q.prepare(QStringLiteral("INSERT INTO cut_rule(field,match_type,match_value,"
                                 "target_machine,enabled) VALUES(?,?,?,?,?)"));
    }
    q.addBindValue(r->field);
    q.addBindValue(r->matchType);
    q.addBindValue(r->matchValue);
    q.addBindValue(QString::number(r->machineId));
    q.addBindValue(r->enabled);
    if (r->id > 0) q.addBindValue(r->id);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    if (r->id <= 0) r->id = q.lastInsertId().toInt();
    QString machineName = QStringLiteral("机台%1").arg(r->machineId);
    for (const CutMachine &m : cutMachines(nullptr)) {
        if (m.id == r->machineId) { machineName = m.name; break; }
    }
    QJsonArray rows;
    rows.append(opRow(QStringLiteral("规则字段"), CutRule::fieldText(r->field), QString()));
    rows.append(opRow(QStringLiteral("匹配方式"), CutRule::matchText(r->matchType), QString()));
    rows.append(opRow(QStringLiteral("匹配值"), QString(), r->valueText()));
    rows.append(opRow(QStringLiteral("目标机台"), QString(), machineName));
    addOpLog(QStringLiteral("保存派单规则"), CutRule::fieldText(r->field),
             QStringLiteral("%1 → %2").arg(r->valueText(), machineName), opRowsJson(rows));
    return true;
}

bool DatabaseManager::cutDeleteRule(int id, QString *err)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutDeleteRule(id, err);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("DELETE FROM cut_rule WHERE id=?"));
    q.addBindValue(id);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    return true;
}

QString DatabaseManager::cutCodeSeparators() const
{
    if (!isServer()) return RemoteApiClient::instance().cutCodeSeparators();
    QSqlQuery q(m_db);
    if (q.exec(QStringLiteral("SELECT value FROM app_meta WHERE key='cut_code_separators'"))
        && q.next()) {
        const QString v = q.value(0).toString().trimmed();
        if (!v.isEmpty()) return v;
    }
    return QStringLiteral("改为|换为|改|换");
}

bool DatabaseManager::setCutCodeSeparators(const QString &sep, QString *err)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().setCutCodeSeparators(sep, err);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO app_meta(key,value) VALUES('cut_code_separators',?)"));
    q.addBindValue(sep.trimmed());
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    return true;
}

bool DatabaseManager::cutDispatch(int batchId, int machineId, const QList<int> &itemIds,
                                  int quantity, QString *err)
{
    if (err) err->clear();
    if (!isServer())
        return RemoteApiClient::instance().cutDispatch(batchId, machineId, itemIds, quantity, err);
    if (machineId <= 0) {
        if (err) *err = QStringLiteral("请选择目标机台");
        return false;
    }
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    m_db.transaction();
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("INSERT INTO cut_task(batch_id,item_id,machine_id,quantity,done_qty,status,created_at) "
                             "VALUES(?,?,?,?,0,1,?)"));
    for (int itemId : itemIds) {
        q.addBindValue(batchId);
        q.addBindValue(itemId);
        q.addBindValue(machineId);
        q.addBindValue(quantity > 0 ? quantity : 1);
        q.addBindValue(now);
        if (!q.exec()) {
            if (err) *err = q.lastError().text();
            m_db.rollback();
            return false;
        }
    }
    m_db.commit();
    addOpLog(QStringLiteral("派工"), QString(), QString(),
             QStringLiteral("批次%1 → 机台%2，%3 条").arg(batchId).arg(machineId).arg(itemIds.size()));
    return true;
}

// 智能分配的公共计算部分：规则/Excel 指定机台 + 线径线色归组。
// 只算出「明细 → 机台」建议，不写库；预览与正式派工共用同一套逻辑。
bool DatabaseManager::cutComputeAssignments(int batchId, QList<CutAssign> *out,
                                            int *fixedCount, int *balancedCount, QString *err,
                                            const QList<CutPlan> &plans,
                                            const QList<int> &allowedMachineIds,
                                            const QStringList &enabledFields,
                                            bool groupByMaterial,
                                            const QSet<int> &onlyPlanIds) const
{
    if (out) out->clear();
    if (fixedCount) *fixedCount = 0;
    if (balancedCount) *balancedCount = 0;
    // 本次参与匹配的规则字段；空列表表示所有规则字段都不参与。
    const QSet<QString> enabledFieldSet(enabledFields.begin(), enabledFields.end());
    const bool sectionFieldEnabled = enabledFieldSet.contains(QLatin1String("section"));
    // 多计划模式：plans 为所有派工中的计划；把所有来源线束的明细合并，
    // 用 itemId → planId 映射保证跨计划负载均衡，输出时带回各自 planId。
    const bool planMode = !plans.isEmpty();
    QHash<int, int> itemPlan;      // itemId → planId
    QHash<int, int> itemBatch;     // itemId → harnessId（用于任务 batch_id）
    QHash<QString, QString> planDateById;  // planId → planDate
    for (const CutPlan &p : plans) planDateById.insert(QString::number(p.id), p.planDate);

    const QList<CutMachine> machines = cutMachines(err);
    // 分隔词可配置（防水栓/端子里 "A改B" 取 B）；竖线分隔、长优先匹配
    QString codeSep = QStringLiteral("改为|换为|改|换");
    {
        QSqlQuery sq(m_db);
        if (sq.exec(QStringLiteral("SELECT value FROM app_meta WHERE key='cut_code_separators'"))
            && sq.next()) {
            const QString v = sq.value(0).toString().trimmed();
            if (!v.isEmpty()) codeSep = v;
        }
    }
    QList<CutMachine> active;
    int otherMachineId = 0;   // 「其他」= 人工/手动下线，未匹配线径规则的任务直接归它
    for (const CutMachine &m : machines) {
        if (m.code == QLatin1String("OTHER")) { otherMachineId = m.id; continue; }
        if (!m.active) continue;
        // 用户在「智能分配」弹窗里勾选的机台才参与分配；「其他」始终可用
        if (!allowedMachineIds.isEmpty() && !allowedMachineIds.contains(m.id)) continue;
        active.append(m);
    }
    if (active.isEmpty()) {
        if (err) *err = allowedMachineIds.isEmpty()
                            ? QStringLiteral("没有可用的下线机")
                            : QStringLiteral("请至少勾选一台机台参与智能分配");
        return false;
    }
    // 已派工数量（用于均衡）：单批次按 batch_id，多计划按 plan_id
    QMap<int, int> load;
    for (const CutMachine &m : active) load[m.id] = 0;
    {
        QSqlQuery q(m_db);
        if (planMode) {
            QStringList ph;
            QList<int> pids;
            for (const CutPlan &p : plans) { ph << QStringLiteral("?"); pids << p.id; }
            q.prepare(QStringLiteral("SELECT machine_id,COUNT(*) FROM cut_task WHERE plan_id IN (")
                      + ph.join(QLatin1Char(',')) + QStringLiteral(") AND status>0 GROUP BY machine_id"));
            for (int pid : pids) q.addBindValue(pid);
        } else {
            q.prepare(QStringLiteral("SELECT machine_id,COUNT(*) FROM cut_task WHERE batch_id=? AND status>0 GROUP BY machine_id"));
            q.addBindValue(batchId);
        }
        if (q.exec())
            while (q.next()) load[q.value(0).toInt()] += q.value(1).toInt();
    }

    QList<CutItem> allItems;
    if (planMode) {
        for (const CutPlan &p : plans) {
            // 任务组模式：负载统计仍用全部派工中计划，但只给目标组的计划生成预览
            if (!onlyPlanIds.isEmpty() && !onlyPlanIds.contains(p.id)) continue;
            const QList<CutItem> its = cutItems(p.harnessId, err);
            for (const CutItem &it : its) {
                itemPlan.insert(it.id, p.id);
                itemBatch.insert(it.id, p.harnessId);
                allItems.append(it);
            }
        }
    } else {
        allItems = cutItems(batchId, err);
    }
    // 只处理尚未派工的明细。
    // 多计划模式必须按「计划 + 明细」判断：同一线束可能在前一天建过计划，
    // 明细 item_id 完全相同（例如 12-04 的计划 67 与 12-05 的计划 73 都是线束 45）。
    // 若只按 item_id 记录，前一天计划的已完成任务会把今天这条计划的全部明细
    // 都当成「已派工」跳过，表现为整条线束一直待分配、智能分配也生成不出建议。
    QSet<QString> dispatched;
    auto dispatchKey = [planMode, &itemPlan](const CutItem &it) {
        const int planId = planMode ? itemPlan.value(it.id, 0) : 0;
        return QString::number(planId) + QLatin1Char(':') + QString::number(it.id);
    };
    {
        QSqlQuery q(m_db);
        if (planMode) {
            QStringList ph;
            QList<int> pids;
            for (const CutPlan &p : plans) { ph << QStringLiteral("?"); pids << p.id; }
            q.prepare(QStringLiteral("SELECT DISTINCT plan_id,item_id FROM cut_task WHERE plan_id IN (")
                      + ph.join(QLatin1Char(',')) + QStringLiteral(") AND status>0"));
            for (int pid : pids) q.addBindValue(pid);
            if (q.exec())
                while (q.next())
                    dispatched.insert(QString::number(q.value(0).toInt()) + QLatin1Char(':')
                                      + QString::number(q.value(1).toInt()));
        } else {
            q.prepare(QStringLiteral("SELECT DISTINCT item_id FROM cut_task WHERE batch_id=? AND status>0"));
            q.addBindValue(batchId);
            if (q.exec())
                while (q.next())
                    dispatched.insert(QStringLiteral("0:") + QString::number(q.value(0).toInt()));
        }
    }

    struct Assign { int itemId; int machineId; int planId = 0; };
    QList<Assign> assigns;
    QSet<int> assignedItems;
    QHash<int, int> itemMachine;   // itemId → 已确定机台，供材料归组参照
    int nFixed = 0;

    // 派单规则分两类：
    //  ① 专用件（防水栓/端子/颜色/材质）——硬约束，命中即锁定机台；
    //  ② 线径范围——只表示「该机台适合这个线径」，是候选机台而非锁定。
    // 这样避免大量明细被线径规则一次性锁到同一台机，剩余任务再按候选机台均衡。
    QList<CutRule> rules = cutRules(err);
    QList<CutRule> hardRules;
    QList<CutRule> sectionRules;
    QList<CutRule> skippedRules;   // 字段未勾选或目标机台未勾选而本次跳过的规则
    auto machineActive = [&active](int mid) {
        for (const CutMachine &m : active) if (m.id == mid) return true;
        return false;
    };
    // 「其他」是人工/手动机台，不参与均衡，但允许作为硬规则目标（如屏蔽件）
    auto ruleTargetValid = [&active, otherMachineId](int mid) {
        if (mid == otherMachineId) return true;
        for (const CutMachine &m : active) if (m.id == mid) return true;
        return false;
    };
    for (const CutRule &r : rules) {
        if (!r.enabled || r.machineId <= 0) continue;
        // 取消勾选的规则字段、未勾选的目标机台，本次都不参与匹配。
        // 记录被跳过的规则：命中这些规则的明细改为按线材和任务量均衡分配。
        if (!enabledFieldSet.contains(r.field) || !ruleTargetValid(r.machineId)) {
            skippedRules.append(r);
            continue;
        }
        if (r.isRange()) sectionRules.append(r);
        else hardRules.append(r);
    }
    QList<int> activeIds;
    for (const CutMachine &m : active) activeIds.append(m.id);
    QHash<int, CutItem> itemById;
    for (const CutItem &it : allItems) itemById.insert(it.id, it);
    QSet<int> relaxedItems;
    for (const CutRule &r : skippedRules)
        for (const CutItem &it : allItems)
            if (cutRuleMatches(r, it, codeSep)) relaxedItems.insert(it.id);

    auto ruleMatch = [&hardRules, &codeSep](const CutItem &it) -> int {
        for (const CutRule &r : hardRules)
            if (cutRuleMatches(r, it, codeSep)) return r.machineId;
        return 0;
    };
    // 某条明细适合的机台：命中线径规则的并集。
    // 线径字段被取消勾选，或明细命中了被跳过的规则时，所有已勾选机台都可作为候选，
    // 由后续按线材归组 + 负载均衡决定；否则无线径规则覆盖仍归「其他」人工下线。
    auto sectionCandidates = [&sectionRules, &activeIds, &sectionFieldEnabled,
                              &relaxedItems, &codeSep](const CutItem &it) -> QList<int> {
        if (!sectionFieldEnabled) return activeIds;
        QList<int> opts;
        for (const CutRule &r : sectionRules)
            if (cutRuleMatches(r, it, codeSep) && !opts.contains(r.machineId)) opts.append(r.machineId);
        if (opts.isEmpty() && relaxedItems.contains(it.id)) return activeIds;
        return opts;
    };

    // 第一遍：屏蔽件（端子/防水栓/材质含「屏蔽」）→「其他」人工下线，
    // 五台自动机都不接这类工艺，优先于任何用户规则。
    if (otherMachineId > 0) {
        for (const CutItem &it : allItems) {
            if (dispatched.contains(dispatchKey(it)) || !cutItemHasShield(it, codeSep)) continue;
            assigns.append({it.id, otherMachineId});
            assignedItems.insert(it.id);
            itemMachine.insert(it.id, otherMachineId);
            ++nFixed;
        }
    }
    // 第二遍：防水栓/端子等硬约束规则
    for (const CutItem &it : allItems) {
        if (dispatched.contains(dispatchKey(it)) || assignedItems.contains(it.id)) continue;
        const int mid = ruleMatch(it);
        if (mid > 0) {
            assigns.append({it.id, mid});
            load[mid] += 1;
            assignedItems.insert(it.id);
            itemMachine.insert(it.id, mid);
            ++nFixed;
        }
    }
    // 第三遍：不再使用下线表 Excel 的「机台」列。
    // 该列只是随表带过来的历史填写，实测与派单规则并不一致
    // （如 828904-1 在 Excel 里写 1，但没有任何规则要求它上一号机），
    // 当作硬约束会让某一台机台任务量暴涨。机台一律由规则 + 线径能力 + 均衡决定。
    // 第四遍：剩余任务两种模式
    int nBalanced = 0;
    if (groupByMaterial) {
        // 【线材相同优先】按「截面 + 颜色」归组，同组整体派给同一台机，减少换线
        // 已被硬约束分配的材料组，剩余明细优先跟随同一机台；「其他」不参与跟随
        QHash<QString, int> groupPreferred;
        for (const CutItem &it : allItems) {
            const QHash<int, int>::const_iterator mit = itemMachine.constFind(it.id);
            if (mit == itemMachine.constEnd()) continue;
            if (otherMachineId > 0 && mit.value() == otherMachineId) continue;
            const QString key = cutMaterialKey(it);
            QHash<QString, int>::iterator pit = groupPreferred.find(key);
            if (pit == groupPreferred.end())
                groupPreferred.insert(key, mit.value());
            else if (load.value(mit.value(), 0) < load.value(pit.value(), 0))
                pit.value() = mit.value();
        }

        QStringList groupOrder;
        QHash<QString, QList<int>> groups;
        for (const CutItem &it : allItems) {
            if (dispatched.contains(dispatchKey(it)) || assignedItems.contains(it.id)) continue;
            const QString key = cutMaterialKey(it);
            if (!groups.contains(key)) {
                groups.insert(key, QList<int>());
                groupOrder << key;
            }
            groups[key].append(it.id);
        }
        std::stable_sort(groupOrder.begin(), groupOrder.end(),
                         [&groups](const QString &a, const QString &b) {
                             return groups.value(a).size() > groups.value(b).size();
                         });
        for (const QString &key : groupOrder) {
            const QList<int> ids = groups.value(key);
            int target = groupPreferred.value(key, 0);
            if (!machineActive(target)) {
                QList<int> opts = ids.isEmpty() ? activeIds
                                                : sectionCandidates(itemById.value(ids.first()));
                if (opts.isEmpty()) {
                    for (int id : ids) assigns.append({id, otherMachineId});
                    continue;
                }
                target = opts.first();
                int minLoad = load.value(target, 0);
                for (int mid : opts) {
                    const int l = load.value(mid, 0);
                    if (l < minLoad) { minLoad = l; target = mid; }
                }
            }
            for (int id : ids) assigns.append({id, target});
            load[target] += ids.size();
            nBalanced += ids.size();
        }
    } else {
        // 【任务均衡】每条明细独立挑选当前最闲的候选机台，不跨线材归组
        for (const CutItem &it : allItems) {
            if (dispatched.contains(dispatchKey(it)) || assignedItems.contains(it.id)) continue;
            QList<int> opts = sectionCandidates(it);
            if (opts.isEmpty()) {
                assigns.append({it.id, otherMachineId});
                continue;
            }
            int target = opts.first();
            int minLoad = load.value(target, 0);
            for (int mid : opts) {
                const int l = load.value(mid, 0);
                if (l < minLoad) { minLoad = l; target = mid; }
            }
            assigns.append({it.id, target});
            load[target] += 1;
            ++nBalanced;
        }
    }

    if (assigns.isEmpty()) {
        if (err) *err = QStringLiteral("没有需要分配的任务（可能已全部派工）");
        return false;
    }
    // 输出前按「截面数值 + 线色」排序：同一种材料连续显示，且 2.5 < 3 < 3.5 < 4 < 35
    // （不能按字符串排，否则 35 会落到 3 之前）
    std::stable_sort(assigns.begin(), assigns.end(), [&itemById](const Assign &a, const Assign &b) {
        const CutItem ia = itemById.value(a.itemId);
        const CutItem ib = itemById.value(b.itemId);
        const double sa = cutSectionNumber(ia.section);
        const double sb = cutSectionNumber(ib.section);
        if (sa >= 0.0 && sb >= 0.0 && qAbs(sa - sb) > 1e-9) return sa < sb;
        const int colorCmp = ia.color.trimmed().compare(ib.color.trimmed(), Qt::CaseInsensitive);
        if (colorCmp != 0) return colorCmp < 0;
        return cutMaterialKey(ia) < cutMaterialKey(ib);
    });
    for (const Assign &a : assigns)
        out->append({a.itemId, a.machineId, planMode ? itemPlan.value(a.itemId, 0) : 0});
    if (fixedCount) *fixedCount = nFixed;
    if (balancedCount) *balancedCount = nBalanced;
    return true;
}

// 保留原有「智能分配并直接派工」接口（供其它调用方兼容）
bool DatabaseManager::cutAutoDispatch(int batchId, int quantity, int *fixedCount,
                                      int *balancedCount, QString *err)
{
    if (err) err->clear();
    if (!isServer())
        return RemoteApiClient::instance().cutAutoDispatch(batchId, quantity, fixedCount,
                                                           balancedCount, err);
    QList<CutAssign> assigns;
    if (!cutComputeAssignments(batchId, &assigns, fixedCount, balancedCount, err))
        return false;
    const int nF = fixedCount ? *fixedCount : 0;
    const int nB = balancedCount ? *balancedCount : 0;
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    m_db.transaction();
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("INSERT INTO cut_task(batch_id,item_id,machine_id,quantity,done_qty,status,created_at) "
                             "VALUES(?,?,?,?,0,1,?)"));
    for (const CutAssign &a : assigns) {
        if (a.machineId <= 0) continue;   // 未分配机台的行不写任务，留给人工指定
        q.addBindValue(batchId);
        q.addBindValue(a.itemId);
        q.addBindValue(a.machineId);
        q.addBindValue(quantity > 0 ? quantity : 1);
        q.addBindValue(now);
        if (!q.exec()) {
            if (err) *err = q.lastError().text();
            m_db.rollback();
            return false;
        }
    }
    m_db.commit();
    addOpLog(QStringLiteral("智能派工"), QString(), QString(),
             QStringLiteral("批次%1：固定%2 条 + 均衡%3 条").arg(batchId).arg(nF).arg(nB));
    return true;
}

// 智能分配预览：只返回建议机台（以虚拟任务行形式），不写数据库
bool DatabaseManager::cutAutoDispatchPreview(int batchId, QList<CutTask> *tasks,
                                             int *fixedCount, int *balancedCount, QString *err) const
{
    if (err) err->clear();
    if (tasks) tasks->clear();
    if (!isServer())
        return RemoteApiClient::instance().cutAutoDispatchPreview(batchId, tasks, fixedCount,
                                                                  balancedCount, err);
    QList<CutAssign> assigns;
    if (!cutComputeAssignments(batchId, &assigns, fixedCount, balancedCount, err))
        return false;
    QHash<int, CutItem> itemsById;
    for (const CutItem &it : cutItems(batchId, err)) itemsById.insert(it.id, it);
    QString batchCreatedAt;
    for (const CutBatch &b : cutBatches(err))
        if (b.id == batchId) { batchCreatedAt = b.createdAt; break; }
    for (const CutAssign &a : assigns) {
        const CutItem it = itemsById.value(a.itemId);
        if (it.id <= 0) continue;
        CutTask t;
        t.id = 0;                 // 0 = 尚未派工（预览行）
        t.batchId = batchId;
        t.itemId = it.id;
        t.machineId = a.machineId;
        t.quantity = 1;
        t.status = 0;
        t.seq = it.seq;
        t.circuit = it.circuit;
        t.color = it.color;
        t.wireLength = it.wireLength;
        t.section = it.section;
        t.workLeft = it.workLeft;
        t.workRight = it.workRight;
        t.batchCreatedAt = batchCreatedAt;
        if (tasks) tasks->append(t);
    }
    return true;
}

// 确认派工：把预览中（可能已被用户调整机台的）建议正式写成任务
bool DatabaseManager::cutCommitDispatch(int batchId, const QList<CutAssign> &assigns,
                                        int quantity, QString *err)
{
    if (err) err->clear();
    if (!isServer())
        return RemoteApiClient::instance().cutCommitDispatch(batchId, assigns, quantity, err);
    if (assigns.isEmpty()) {
        if (err) *err = QStringLiteral("没有需要派工的任务");
        return false;
    }
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    m_db.transaction();
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("INSERT INTO cut_task(batch_id,item_id,machine_id,quantity,done_qty,status,created_at) "
                             "VALUES(?,?,?,?,0,1,?)"));
    for (const CutAssign &a : assigns) {
        if (a.machineId <= 0) continue;   // 未分配机台的行不写任务，留给人工指定
        q.addBindValue(batchId);
        q.addBindValue(a.itemId);
        q.addBindValue(a.machineId);
        q.addBindValue(quantity > 0 ? quantity : 1);
        q.addBindValue(now);
        if (!q.exec()) {
            if (err) *err = q.lastError().text();
            m_db.rollback();
            return false;
        }
    }
    m_db.commit();
    int committed = 0;
    for (const CutAssign &a : assigns) if (a.machineId > 0) ++committed;
    addOpLog(QStringLiteral("确认派工"), QString(), QString(),
             QStringLiteral("批次%1：正式派工 %2 条").arg(batchId).arg(committed));
    return true;
}

// 多计划智能分配预览：所有派工中计划合并计算，返回带 planId 的虚拟任务
bool DatabaseManager::cutPlanDispatchPreview(QList<CutTask> *tasks, int *fixedCount,
                                             int *balancedCount, QString *err,
                                             const QList<int> &allowedMachineIds,
                                             const QStringList &enabledFields,
                                             bool groupByMaterial,
                                             const QString &group) const
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutPlanDispatchPreview(
                             tasks, fixedCount, balancedCount, err,
                             allowedMachineIds, enabledFields, groupByMaterial, group);
    const QList<CutPlan> plans = cutPlans(err);
    QList<CutPlan> dispatching;
    for (const CutPlan &p : plans) if (p.dispatching) dispatching.append(p);
    if (dispatching.isEmpty()) {
        if (err) *err = QStringLiteral("没有派工中的计划，请先在「已导入线束」创建计划并设为派工中");
        return false;
    }
    // 任务组：只给该组的计划生成预览；负载仍按全部派工中计划统计（设备端按机台取任务）。
    const QString target = group.trimmed().toUpper();
    QSet<int> targetPlanIds;
    if (!target.isEmpty()) {
        for (const CutPlan &p : dispatching)
            if (p.taskGroup == target) targetPlanIds.insert(p.id);
        if (targetPlanIds.isEmpty()) {
            if (err) *err = QStringLiteral("任务组 %1 没有派工中的计划").arg(target);
            return false;
        }
    }
    QList<CutAssign> assigns;
    if (!cutComputeAssignments(0, &assigns, fixedCount, balancedCount, err, dispatching,
                               allowedMachineIds, enabledFields, groupByMaterial,
                               targetPlanIds))
        return false;

    QHash<int, CutItem> itemsById;
    QHash<int, CutPlan> planById;
    for (const CutPlan &p : dispatching) planById.insert(p.id, p);
    for (const CutPlan &p : dispatching)
        for (const CutItem &it : cutItems(p.harnessId, err)) itemsById.insert(it.id, it);
    if (tasks) tasks->clear();
    for (const CutAssign &a : assigns) {
        const CutItem it = itemsById.value(a.itemId);
        if (it.id <= 0) continue;
        CutTask t;
        t.id = 0;
        t.planId = a.planId;
        t.batchId = planById.value(a.planId).harnessId;
        t.planDate = planById.value(a.planId).planDate;
        t.itemId = it.id;
        t.machineId = a.machineId;
        t.quantity = planById.value(a.planId).quantity > 0
                     ? planById.value(a.planId).quantity : 1;
        t.status = 0;
        t.seq = it.seq;
        t.circuit = it.circuit;
        t.color = it.color;
        t.wireLength = it.wireLength;
        t.section = it.section;
        t.workLeft = it.workLeft;
        t.workRight = it.workRight;
        t.batchCreatedAt = t.planDate;      // 任务号用计划日期
        t.batchName = planById.value(a.planId).name;
        if (tasks) tasks->append(t);
    }
    return true;
}

bool DatabaseManager::cutCommitPlanDispatch(const QList<CutAssign> &assigns, QString *err)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutCommitPlanDispatch(assigns, err);
    if (assigns.isEmpty()) {
        if (err) *err = QStringLiteral("没有需要派工的任务");
        return false;
    }
    QHash<int, CutPlan> planById;
    for (const CutPlan &p : cutPlans(err)) planById.insert(p.id, p);
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    m_db.transaction();
    // 优先把「待分配」行（status=0）更新成正式任务（机台 + 待生产），
    // 保证一条明细只有一行任务，重复点「确认派工」也不会生成重复任务。
    QSqlQuery upd(m_db);
    QSqlQuery ins(m_db);
    for (const CutAssign &a : assigns) {
        if (a.machineId <= 0 || a.planId <= 0) continue;
        const CutPlan p = planById.value(a.planId);
        if (p.id <= 0) continue;
        // 优先用该条任务自己的数量（计划表设置），兼容旧调用回退到计划数量
        const int qty = a.quantity > 0 ? a.quantity : (p.quantity > 0 ? p.quantity : 1);
        upd.prepare(QStringLiteral("UPDATE cut_task SET machine_id=?,quantity=?,status=1 "
                                   "WHERE plan_id=? AND item_id=? AND status=0"));
        upd.addBindValue(a.machineId);
        upd.addBindValue(qty);
        upd.addBindValue(a.planId);
        upd.addBindValue(a.itemId);
        if (!upd.exec()) {
            if (err) *err = upd.lastError().text();
            m_db.rollback();
            return false;
        }
        if (upd.numRowsAffected() > 0) continue;   // 待分配行已升级为待生产
        // 兼容没有待分配行的旧数据：直接补插一条正式任务
        ins.prepare(QStringLiteral(
            "INSERT INTO cut_task(batch_id,plan_id,item_id,machine_id,quantity,done_qty,status,created_at) "
            "VALUES(?,?,?,?,?,0,1,?)"));
        ins.addBindValue(p.harnessId);
        ins.addBindValue(a.planId);
        ins.addBindValue(a.itemId);
        ins.addBindValue(a.machineId);
        ins.addBindValue(qty);
        ins.addBindValue(now);
        if (!ins.exec()) {
            if (err) *err = ins.lastError().text();
            m_db.rollback();
            return false;
        }
    }
    m_db.commit();
    int committed = 0;
    for (const CutAssign &a : assigns) if (a.machineId > 0 && a.planId > 0) ++committed;
    addOpLog(QStringLiteral("确认派工(计划)"), QString(), QString(),
             QStringLiteral("多计划正式派工 %1 条").arg(committed));
    return true;
}

// 撤回派工：把所有「待生产」任务（status=1）退回未分配状态
// 进行中/已完成/已作废的任务保留不动。返回撤回条数（0 表示没有可撤回的）。
int DatabaseManager::cutRollbackPlanDispatch(const QList<int> &planIds, QString *err)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutRollbackPlanDispatch(planIds, err);

    QList<int> targets = planIds;
    if (targets.isEmpty()) {
        // 空 planIds = 撤回所有「派工中」计划
        for (const CutPlan &p : cutPlans(err))
            if (p.dispatching) targets << p.id;
    }
    if (targets.isEmpty()) {
        if (err) *err = QStringLiteral("没有派工中的计划可撤回");
        return 0;
    }
    QString placeholders;
    for (int i = 0; i < targets.size(); ++i) {
        if (i > 0) placeholders += QLatin1Char(',');
        placeholders += QLatin1Char('?');
    }
    m_db.transaction();
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE cut_task SET machine_id=0,status=0,done_qty=0 "
                             "WHERE plan_id IN (%1) AND status=1").arg(placeholders));
    for (int id : targets) q.addBindValue(id);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        m_db.rollback();
        return 0;
    }
    const int n = q.numRowsAffected();
    m_db.commit();
    addOpLog(QStringLiteral("撤回派工(计划)"), QString(), QString(),
             QStringLiteral("计划 %1：撤回 %2 条待生产任务").arg(targets.size()).arg(n));
    return n;
}

// 用户日志里的任务号与下线任务页保持同一口径：
// 正式任务（有计划）用「计划日期-计划ID-序号」三段式；旧任务保留两段式，无计划日期退回数据库 ID。
static QString cutTaskNoForLog(const QString &planDate, int planId, int seq, int taskId)
{
    if (planDate.isEmpty()) return QString::number(taskId);
    const QString stamp = QString(planDate).remove(QLatin1Char('-'));
    if (planId > 0)
        return QStringLiteral("%1-%2-%3").arg(stamp).arg(planId).arg(seq);
    return QStringLiteral("%1-%2").arg(stamp).arg(seq);
}

// 只有数据库任务 ID 时，查出计划信息再拼用户任务号，供低频手动操作日志复用。
static QString cutTaskNoForLog(const QSqlDatabase &db, int taskId)
{
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "SELECT p.plan_date,t.plan_id,"
        "       (SELECT COUNT(*) FROM cut_task x WHERE x.plan_id=t.plan_id AND x.id<=t.id) "
        "FROM cut_task t LEFT JOIN cut_plan p ON p.id=t.plan_id WHERE t.id=?"));
    q.addBindValue(taskId);
    if (q.exec() && q.next())
        return cutTaskNoForLog(q.value(0).toString(), q.value(1).toInt(), q.value(2).toInt(), taskId);
    return QString::number(taskId);
}

// 待生产任务改派机台：只改 machine_id，不动批次/明细/数量/状态
bool DatabaseManager::cutRetask(int taskId, int machineId, QString *err)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutRetask(taskId, machineId, err);
    if (taskId <= 0 || machineId <= 0) {
        if (err) *err = QStringLiteral("任务或目标机台无效");
        return false;
    }
    // 改派前先取旧机台、型号、计划日期、计划ID和任务序号；历史日志必须留下可追溯的 from/to
    QString oldMachineName, newMachineName, modelText, taskNoText;
    QSqlQuery info(m_db);
    info.prepare(QStringLiteral(
        "SELECT t.machine_id, om.name, op.name, p.plan_date, p.name, t.plan_id, "
        "       (SELECT COUNT(*) FROM cut_task x WHERE x.plan_id=t.plan_id AND x.id<=t.id) "
        "FROM cut_task t "
        "LEFT JOIN cut_machine om ON om.id=t.machine_id "
        "LEFT JOIN cut_machine op ON op.id=? "
        "LEFT JOIN cut_plan p ON p.id=t.plan_id "
        "WHERE t.id=? AND t.status=1"));
    info.addBindValue(machineId);
    info.addBindValue(taskId);
    if (info.exec() && info.next()) {
        oldMachineName = info.value(1).toString();
        newMachineName = info.value(2).toString();
        const QString planDate = info.value(3).toString();
        modelText = info.value(4).toString();
        const int planId = info.value(5).toInt();
        const int seq = info.value(6).toInt();
        taskNoText = cutTaskNoForLog(planDate, planId, seq, taskId);
    }
    if (oldMachineName.isEmpty()) oldMachineName = QStringLiteral("原机台");
    if (newMachineName.isEmpty()) newMachineName = QStringLiteral("机台%1").arg(machineId);
    // 老任务没有计划日期时，退化成数据库任务 ID，至少保证日志名称不为空
    if (taskNoText.isEmpty()) taskNoText = QString::number(taskId);
    if (modelText.isEmpty()) modelText = taskNoText;

    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE cut_task SET machine_id=? WHERE id=? AND status=1"));
    q.addBindValue(machineId);
    q.addBindValue(taskId);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    if (q.numRowsAffected() <= 0) {
        if (err) *err = QStringLiteral("任务不存在，或已不在「待生产」状态（只有待生产任务可改派）");
        return false;
    }

    QJsonArray rows;
    rows.append(opRow(QStringLiteral("任务 %1 的机台").arg(taskNoText), oldMachineName, newMachineName));
    addOpLog(QStringLiteral("任务改派"), modelText, taskNoText, opRowsJson(rows));
    return true;
}

QList<CutTask> DatabaseManager::cutTasks(int batchId, int machineId, const QString &status,
                                         QString *err, int planId) const
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutTasks(batchId, machineId, status, err, planId);
    QList<CutTask> out;
    QStringList cond;
    QVariantList binds;
    if (batchId > 0) { cond << QStringLiteral("t.batch_id=?"); binds << batchId; }
    if (planId > 0) { cond << QStringLiteral("t.plan_id=?"); binds << planId; }
    if (machineId > 0) { cond << QStringLiteral("t.machine_id=?"); binds << machineId; }
    if (status == QLatin1String("pending")) cond << QStringLiteral("t.status=0");
    else if (status == QLatin1String("confirming")) cond << QStringLiteral("1=0");  // 待确认只来自智能分配预览，没有落库行
    else if (status == QLatin1String("assigned")) cond << QStringLiteral("t.status=1");
    else if (status == QLatin1String("doing")) cond << QStringLiteral("t.status=2");
    else if (status == QLatin1String("done")) cond << QStringLiteral("t.status=3");
    const QString where = cond.isEmpty() ? QString() : QStringLiteral(" WHERE ") + cond.join(QStringLiteral(" AND "));
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT t.id,t.batch_id,t.item_id,t.machine_id,t.quantity,t.done_qty,"
                             "t.status,t.operator,t.created_at,t.finished_at,"
                             "i.seq,i.circuit,i.color,i.wire_length,i.section,"
                             "i.work_left,i.work_right,b.created_at,"
                             "i.material,i.strip_left,i.strip_right,i.terminal_left,i.terminal_right,"
                             "b.name,b.batch_no,t.plan_id,p.task_group "
                             "FROM cut_task t LEFT JOIN cut_item i ON i.id=t.item_id "
                             "LEFT JOIN cut_harness b ON b.id=t.batch_id "
                             "LEFT JOIN cut_plan p ON p.id=t.plan_id") + where
              + QStringLiteral(" ORDER BY p.task_group,t.id"));
    for (const QVariant &v : binds) q.addBindValue(v);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return out;
    }
    while (q.next()) {
        CutTask t = cutTaskFromQuery(q);
        t.planId = q.value(25).toInt();   // 主查询已带，避免下面逐行再查一次
        t.taskGroup = q.value(26).toString().trimmed().toUpper();
        out.append(t);
    }
    if (!out.isEmpty()) {
        // 计划信息：planId → planDate / 型号
        QHash<int, QString> planDateById;
        QHash<int, QString> planNameById;
        QSqlQuery pq(m_db);
        if (pq.exec(QStringLiteral("SELECT id,plan_date,name FROM cut_plan")))
            while (pq.next()) {
                planDateById.insert(pq.value(0).toInt(), pq.value(1).toString());
                planNameById.insert(pq.value(0).toInt(), pq.value(2).toString());
            }
        // 任务号：正式任务带「计划日期-计划ID-序号」，跨计划不再共享序号。
        QHash<int, int> seqByKey;
        QHash<int, QString> taskNoById;
        QSqlQuery nq(m_db);
        nq.exec(QStringLiteral("SELECT id,plan_id FROM cut_task ORDER BY id"));
        while (nq.next()) {
            const int id = nq.value(0).toInt();
            const int pid = nq.value(1).toInt();
            const int key = pid > 0 ? pid : -id;   // 旧任务各自独立分组，保持原编号行为
            const int no = ++seqByKey[key];
            QString stamp;
            if (pid > 0) {
                stamp = QString(planDateById.value(pid)).remove(QLatin1Char('-'))
                      + QLatin1Char('-') + QString::number(pid);
            } else {
                stamp = QStringLiteral("000000000000");
            }
            taskNoById.insert(id, QStringLiteral("%1-%2").arg(stamp).arg(no));
        }
        for (CutTask &t : out) {
            // planId 已由主查询带入，不再逐行 SELECT（原来 63 行 = 63 次 SQL）
            t.planDate = planDateById.value(t.planId);
            t.planName = planNameById.value(t.planId);
            if (t.planId > 0 && t.batchName.isEmpty()) t.batchName = planNameById.value(t.planId);
            t.taskNo = taskNoById.value(t.id);
        }
    }
    // 任务列表按「截面数值由小到大 + 线色 + 材料组」排序，同线材连续显示：
    // 不能只按 t.id（派工写入顺序）：多次派工/不同型号混在一起时截面会乱序
    // （如 2.5→1.0→0.5）。用数值排序保证 0.5 < 0.75 < 1.0 < 2.0 < 2.5 < 4.0。
    // 任务号 taskNo 已在上面按 id 算好，排序不影响编号。
    std::stable_sort(out.begin(), out.end(), [](const CutTask &a, const CutTask &b) {
        const double sa = cutSectionNumber(a.section);
        const double sb = cutSectionNumber(b.section);
        if (sa >= 0.0 && sb >= 0.0 && qAbs(sa - sb) > 1e-9) return sa < sb;
        const int cc = a.color.trimmed().compare(b.color.trimmed(), Qt::CaseInsensitive);
        if (cc != 0) return cc < 0;
        return a.id < b.id;
    });
    return out;
}

QList<CutTask> DatabaseManager::cutDeviceTasks(int machineId, QString *err) const
{
    if (err) err->clear();
    if (!isServer())
        return RemoteApiClient::instance().cutTasks(0, machineId, QString(), err, 0);
    // 取该机台所有已派工任务（status>0，排除 machine_id=0 的未分配行）
    QList<CutTask> all = cutTasks(0, machineId, QString(), err, 0);
    // 只下发「派工中」计划的任务，与「任务与派工」页(dispatchingPlanIds)口径一致。
    // 取消派工/重复导入的遗留计划(dispatching=0)任务不能再下发给设备：否则设备去做了
    // 这些计划里的任务，表现为「用户日志有下线任务完成，但派工页对应计划仍是待生产」。
    // plan_id=0 的历史任务保持原行为（旧库没有计划概念）。
    QString planErr;
    const QList<CutPlan> plansForFilter = cutPlans(&planErr);
    if (planErr.isEmpty()) {
        QSet<int> dispatchingPlans;
        for (const CutPlan &p : plansForFilter)
            if (p.dispatching) dispatchingPlans.insert(p.id);
        QList<CutTask> filtered;
        filtered.reserve(all.size());
        for (const CutTask &t : all) {
            if (t.planId > 0 && !dispatchingPlans.contains(t.planId)) continue;
            filtered.append(t);
        }
        all = filtered;
    }
    // 找字母序最小、且仍有未完成（status=1 或 2）任务的组；只有它对本机台「可开工」。
    // 空组（旧库遗留、已撤销、task_group 未设）跳过——空串字母序最小，会吞掉 A/B/C/D 全部组。
    // 已作废(status=4)也应跳过，它们不应阻塞后续组开工。
    bool hasActive = false;
    QString active;
    for (const CutTask &t : all) {
        // task_group 字段可能是全空格填充（如 "      "），也可能是空串，都视为"没有分配组"。
        // 这些旧任务字母序排最前（空格 < 'A' < 'B' ...），会吞掉 A~D 全部正式组。
        if (t.taskGroup.trimmed().isEmpty()) continue;
        if (t.status >= 3 || t.status <= 0 || t.status == 4) continue;
        if (!hasActive || t.taskGroup < active) { active = t.taskGroup; hasActive = true; }
    }
    if (!hasActive)
        return all;   // 没有未完成组：全部返回（设备端只会看到已完成的，不误开工）
    QList<CutTask> out;
    for (const CutTask &t : all)
        if (t.taskGroup == active) out.append(t);
    return out;
}

QString DatabaseManager::crimpDrawingDirectory() const
{
    if (m_storageRoot.isEmpty()) return QString();
    return QDir::cleanPath(m_storageRoot + QStringLiteral("/压接图"));
}

// 安全清洗路径段：去掉所有 / \ : * ? " < > | 和控制字符，避免目录穿越和 Windows 非法文件名。
// 清洗后为空则返回 "_" 占位，保证一定能建目录。
QString DatabaseManager::sanitizePathSegment(const QString &s)
{
    QString t = s;
    t.remove(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]")));
    t = t.trimmed();
    // Windows 文件名不能以空格或点结尾
    while (t.endsWith(QLatin1Char(' ')) || t.endsWith(QLatin1Char('.')))
        t.chop(1);
    if (t.isEmpty() || t.compare(QLatin1String("con"), Qt::CaseInsensitive) == 0
        || t.compare(QLatin1String("prn"), Qt::CaseInsensitive) == 0
        || t.compare(QLatin1String("aux"), Qt::CaseInsensitive) == 0)
        return QStringLiteral("_");
    return t;
}

// 项目资料根目录：{storageRoot}/项目管理
QString DatabaseManager::landingDocDirectory() const
{
    if (m_storageRoot.isEmpty()) return QString();
    return QDir::cleanPath(m_storageRoot + QStringLiteral("/项目管理"));
}

// 项目资料子目录：{landingDocDirectory()}/{项目名称清洗}
QString DatabaseManager::landingDocProjectDir(const QString &projectName) const
{
    const QString root = landingDocDirectory();
    if (root.isEmpty()) return QString();
    return QDir::cleanPath(root + QLatin1Char('/') + sanitizePathSegment(projectName));
}

// 项目资料文件完整路径：{landingDocProjectDir}/{docType清洗}/{fileName清洗}
QString DatabaseManager::landingDocFullPath(const QString &projectName, const QString &docType,
                                            const QString &fileName) const
{
    const QString projDir = landingDocProjectDir(projectName);
    if (projDir.isEmpty()) return QString();
    const QString typeDir = sanitizePathSegment(docType);
    const QString safeFile = sanitizePathSegment(fileName);
    return QDir::cleanPath(projDir + QLatin1Char('/') + typeDir + QLatin1Char('/') + safeFile);
}

QList<CutWorkloadRow> DatabaseManager::cutWorkload(const QString &startDate,
                                                   const QString &endDate,
                                                   bool byOperator, QString *err) const
{
    if (err) err->clear();
    QList<CutWorkloadRow> out;
    if (!isServer())
        return RemoteApiClient::instance().cutWorkload(startDate, endDate, byOperator, err);
    // 只统计已完成、在日期范围内的任务；线材种类=section+color 去重，回路数=任务数，
    // 下线总长=SUM(线长 * 完成数量)。wire_length 存的是 mm（生产表线长即 mm），
    // 汇总后除以 1000 换算成 m，与界面表头「下线总长(m)」一致。
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT CASE WHEN ?=1 THEN COALESCE(NULLIF(TRIM(t.operator),''),'未记录')"
        "            ELSE COALESCE(NULLIF(m.name,''),'未分配机台') END AS grp,"
        " COUNT(*),"
        " COUNT(DISTINCT UPPER(TRIM(COALESCE(i.section,'')))||'|'||UPPER(TRIM(COALESCE(i.color,'')))),"
        " SUM(CAST(i.wire_length AS REAL) * CASE WHEN t.done_qty>0 THEN t.done_qty ELSE 1 END)/1000.0"
        " FROM cut_task t"
        " LEFT JOIN cut_item i ON i.id=t.item_id"
        " LEFT JOIN cut_machine m ON m.id=t.machine_id"
        " WHERE t.status=3 AND date(t.finished_at)>=date(?) AND date(t.finished_at)<=date(?)"
        " GROUP BY grp ORDER BY grp"));
    q.addBindValue(byOperator ? 1 : 0);
    q.addBindValue(startDate);
    q.addBindValue(endDate);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return out;
    }
    while (q.next()) {
        CutWorkloadRow r;
        r.name = q.value(0).toString();
        r.circuitCount = q.value(1).toInt();
        r.wireKinds = q.value(2).toInt();
        r.totalLength = q.value(3).toDouble();
        out.append(r);
    }
    return out;
}

QList<CrimpDrawing> DatabaseManager::cutCrimpDrawings(const QString &model, QString *err) const
{
    if (err) err->clear();
    QList<CrimpDrawing> out;
    if (!isServer()) return RemoteApiClient::instance().cutCrimpDrawings(model, err);
    QSqlQuery q(m_db);
    if (model.isEmpty()) {
        q.exec(QStringLiteral("SELECT id,model,file_name,file_path,uploaded_at "
                              "FROM crimp_drawing ORDER BY model,uploaded_at DESC,id DESC"));
    } else {
        q.prepare(QStringLiteral("SELECT id,model,file_name,file_path,uploaded_at "
                                 "FROM crimp_drawing WHERE model=? "
                                 "ORDER BY uploaded_at DESC,id DESC"));
        q.addBindValue(model);
        q.exec();
    }
    while (q.next()) {
        CrimpDrawing d;
        d.id = q.value(0).toInt();
        d.model = q.value(1).toString();
        d.fileName = q.value(2).toString();
        d.filePath = q.value(3).toString();
        d.uploadedAt = q.value(4).toString();
        out.append(d);
    }
    return out;
}

int DatabaseManager::cutSaveCrimpDrawing(const QString &model, const QString &fileName,
                                         const QByteArray &data, QString *err)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutSaveCrimpDrawing(model, fileName, data, err);
    const QString dir = crimpDrawingDirectory();
    if (dir.isEmpty() || !QDir().mkpath(dir)) {
        if (err) *err = QStringLiteral("无法创建压接图目录");
        return -1;
    }
    const QString safeName = QFileInfo(fileName).fileName();
    if (safeName.isEmpty() || !safeName.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)
        || data.isEmpty()) {
        if (err) *err = QStringLiteral("压接图必须是非空 PDF 文件");
        return -1;
    }
    // 文件名：型号 + 时间戳 + 序号，避免同名覆盖；型号只保留安全字符
    QString modelTag = model;
    modelTag.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9\\-_()（）]")), QStringLiteral("_"));
    while (modelTag.contains(QStringLiteral("__"))) modelTag.replace(QStringLiteral("__"), QStringLiteral("_"));
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMddHHmmss"));
    QString rel = modelTag + QStringLiteral("_") + stamp + QStringLiteral(".pdf");
    QString abs = QDir::cleanPath(dir + QLatin1Char('/') + rel);
    int seq = 1;
    while (QFile::exists(abs)) {
        rel = modelTag + QStringLiteral("_") + stamp + QStringLiteral("_") + QString::number(seq++) + QStringLiteral(".pdf");
        abs = QDir::cleanPath(dir + QLatin1Char('/') + rel);
    }
    QFile f(abs);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) {
        if (err) *err = QStringLiteral("写入压接图失败");
        return -1;
    }
    f.close();
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("INSERT INTO crimp_drawing(model,file_name,file_path,uploaded_at) "
                             "VALUES(?,?,?,?)"));
    q.addBindValue(model.trimmed());
    q.addBindValue(safeName);
    q.addBindValue(rel);
    q.addBindValue(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
    if (!q.exec()) {
        QFile::remove(abs);
        if (err) *err = q.lastError().text();
        return -1;
    }
    const int id = q.lastInsertId().toInt();
    addOpLog(QStringLiteral("上传压接图"), model.trimmed(), safeName, QString());
    return id;
}

bool DatabaseManager::cutDeleteCrimpDrawing(int id, QString *err)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutDeleteCrimpDrawing(id, err);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT file_path FROM crimp_drawing WHERE id=?"));
    q.addBindValue(id);
    if (!q.exec() || !q.next()) {
        if (err) *err = QStringLiteral("压接图不存在");
        return false;
    }
    const QString rel = q.value(0).toString();
    q.prepare(QStringLiteral("DELETE FROM crimp_drawing WHERE id=?"));
    q.addBindValue(id);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    if (!rel.isEmpty()) {
        const QString dir = crimpDrawingDirectory();
        if (!dir.isEmpty()) QFile::remove(QDir::cleanPath(dir + QLatin1Char('/') + QFileInfo(rel).fileName()));
    }
    addOpLog(QStringLiteral("删除压接图"), QString::number(id), QString(), QString());
    return true;
}

bool DatabaseManager::cutFinishTask(int taskId, int doneQty, const QString &operatorName, QString *err)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutFinishTask(taskId, doneQty, operatorName, err);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE cut_task SET done_qty=?,status=3,operator=?,finished_at=? WHERE id=?"));
    q.addBindValue(doneQty);
    q.addBindValue(operatorName);
    q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    q.addBindValue(taskId);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    addOpLog(QStringLiteral("完成下线任务"), QString(), operatorName,
             QStringLiteral("任务%1，完成 %2 条").arg(cutTaskNoForLog(m_db, taskId)).arg(doneQty));
    return true;
}

bool DatabaseManager::cutReopenTask(int taskId, QString *err)
{
    if (err) err->clear();
    if (!isServer()) return RemoteApiClient::instance().cutReopenTask(taskId, err);
    QSqlQuery q(m_db);
    // 进行中(2) / 已完成(3) 都允许回退为待生产，机台端刷新后重新开工
    q.prepare(QStringLiteral("UPDATE cut_task SET status=1,done_qty=0,finished_at=NULL WHERE id=? AND status IN (2,3)"));
    q.addBindValue(taskId);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    if (q.numRowsAffected() <= 0) {
        if (err) *err = QStringLiteral("只有进行中或已完成任务才能回退为待生产");
        return false;
    }
    addOpLog(QStringLiteral("任务回退待生产"), QString(), cutTaskNoForLog(m_db, taskId), QString());
    return true;
}

bool DatabaseManager::cutDeviceAuth(int machineNo, const QString &deviceKey,
                                    int *machineId, QString *machineName, QString *err) const
{
    if (err) err->clear();
    if (!isServer()) {
        if (err) *err = QStringLiteral("设备认证只能在服务器主机执行");
        return false;
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT machine_id,machine_name FROM cut_device"
        " WHERE machine_id=? AND device_key=? AND active=1"));
    q.addBindValue(machineNo);
    q.addBindValue(deviceKey);
    if (!q.exec() || !q.next()) {
        if (err) *err = q.lastError().type() == QSqlError::NoError
                ? QStringLiteral("机台号或设备密钥错误") : q.lastError().text();
        return false;
    }
    if (machineId) *machineId = q.value(0).toInt();
    if (machineName) *machineName = q.value(1).toString();
    return true;
}

bool DatabaseManager::cutStartTask(int taskId, int machineId, QString *err)
{
    if (err) err->clear();
    if (!isServer()) {
        if (err) *err = QStringLiteral("设备任务只能在服务器主机更新");
        return false;
    }
    QSqlDatabase db = QSqlDatabase::database();
    if (!db.transaction()) {
        if (err) *err = db.lastError().text();
        return false;
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT status FROM cut_task WHERE id=? AND machine_id=?"));
    q.addBindValue(taskId);
    q.addBindValue(machineId);
    if (!q.exec() || !q.next()) {
        db.rollback();
        if (err) *err = QStringLiteral("任务不存在或不属于当前机台");
        return false;
    }
    const int status = q.value(0).toInt();
    if (status == 3 || status == 4) {
        db.rollback();
        if (err) *err = QStringLiteral("任务已结束，不能开始");
        return false;
    }
    // 所属计划已取消派工中：拒绝开工。设备端可能还留着旧任务列表，
    // 不拦住就会出现设备做了非派工中计划的任务、派工页状态却不变的情况。
    {
        QSqlQuery pq(m_db);
        pq.prepare(QStringLiteral(
            "SELECT p.id,p.dispatching FROM cut_task t LEFT JOIN cut_plan p ON p.id=t.plan_id"
            " WHERE t.id=?"));
        pq.addBindValue(taskId);
        if (pq.exec() && pq.next() && !pq.value(0).isNull() && pq.value(1).toInt() != 1) {
            db.rollback();
            if (err) *err = QStringLiteral("该任务所属计划已取消派工中，不能开始");
            return false;
        }
    }
    q.prepare(QStringLiteral("UPDATE cut_task SET status=2 WHERE id=?"));
    q.addBindValue(taskId);
    if (!q.exec()) {
        db.rollback();
        if (err) *err = q.lastError().text();
        return false;
    }
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    q.prepare(QStringLiteral(
        "INSERT INTO cut_device_state(machine_id,current_task_id,last_start_at,updated_at)"
        " VALUES(?,?,?,?) ON CONFLICT(machine_id) DO UPDATE SET"
        " current_task_id=excluded.current_task_id,"
        " last_start_at=excluded.last_start_at, updated_at=excluded.updated_at"));
    q.addBindValue(machineId);
    q.addBindValue(taskId);
    q.addBindValue(now);
    q.addBindValue(now);
    if (!q.exec()) {
        db.rollback();
        if (err) *err = q.lastError().text();
        return false;
    }
    db.commit();
    // 名称列用派工设备名（一号机/三号机），与「派单规则」「任务与派工」里显示的设备名一致
    QString machineName;
    {
        QSqlQuery mq(m_db);
        mq.prepare(QStringLiteral("SELECT name FROM cut_machine WHERE id=?"));
        mq.addBindValue(machineId);
        if (mq.exec() && mq.next()) machineName = mq.value(0).toString();
    }
    if (machineName.isEmpty()) machineName = QStringLiteral("设备%1").arg(machineId);
    // 设备日志只写服务器数据库目录的滚动文件，不进 op_log（QT 用户日志页不展示、避免崩溃）
    appendDeviceLog(QStringLiteral("[%1][%2] 下线任务开始 任务%3")
                    .arg(machineName, currentOperator()).arg(taskId));
    return true;
}

bool DatabaseManager::cutConfirmTask(int taskId, int machineId, const QString &operatorName,
                                     int *doneQty, int *quantity, int *status, bool *finished,
                                     QString *err, int step)
{
    if (err) err->clear();
    if (!isServer()) {
        if (err) *err = QStringLiteral("设备任务只能在服务器主机更新");
        return false;
    }
    QSqlDatabase db = QSqlDatabase::database();
    if (!db.transaction()) {
        if (err) *err = db.lastError().text();
        return false;
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT quantity,done_qty,status FROM cut_task WHERE id=? AND machine_id=?"));
    q.addBindValue(taskId);
    q.addBindValue(machineId);
    if (!q.exec() || !q.next()) {
        db.rollback();
        if (err) *err = QStringLiteral("任务不存在或不属于当前机台");
        return false;
    }
    const int total = q.value(0).toInt();
    const int done = q.value(1).toInt();
    const int oldStatus = q.value(2).toInt();

    // 用户日志显示真实型号 + 用户任务号（与下线任务页一致的三段式），而不是空白型号 + 数据库任务 ID
    QString modelText, taskNoText;
    QSqlQuery meta(m_db);
    meta.prepare(QStringLiteral(
        "SELECT p.plan_date,p.name,t.plan_id,"
        "       (SELECT COUNT(*) FROM cut_task x WHERE x.plan_id=t.plan_id AND x.id<=t.id) "
        "FROM cut_task t LEFT JOIN cut_plan p ON p.id=t.plan_id WHERE t.id=?"));
    meta.addBindValue(taskId);
    if (meta.exec() && meta.next()) {
        modelText = meta.value(1).toString();
        const QString planDate = meta.value(0).toString();
        const int planId = meta.value(2).toInt();
        const int seq = meta.value(3).toInt();
        taskNoText = cutTaskNoForLog(planDate, planId, seq, taskId);
    }
    if (modelText.isEmpty()) modelText = taskNoText;
    if (taskNoText.isEmpty()) taskNoText = QString::number(taskId);

    if (oldStatus == 3 || oldStatus == 4) {
        db.rollback();
        if (err) *err = QStringLiteral("任务已结束，不能确认");
        return false;
    }
    const int nextDone = qMin(total, done + qMax(1, step));
    const bool isFinished = (nextDone >= total);
    const int nextStatus = isFinished ? 3 : 2;
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);

    q.prepare(QStringLiteral(
        "UPDATE cut_task SET done_qty=?,status=?,operator=?,"
        "finished_at=CASE WHEN ? THEN ? ELSE finished_at END WHERE id=?"));
    q.addBindValue(nextDone);
    q.addBindValue(nextStatus);
    q.addBindValue(operatorName);
    q.addBindValue(isFinished);
    q.addBindValue(isFinished ? now : QString());
    q.addBindValue(taskId);
    if (!q.exec()) {
        db.rollback();
        if (err) *err = q.lastError().text();
        return false;
    }
    q.prepare(QStringLiteral(
        "INSERT INTO cut_device_state(machine_id,current_task_id,last_confirm_at,updated_at)"
        " VALUES(?,?,?,?) ON CONFLICT(machine_id) DO UPDATE SET"
        " current_task_id=excluded.current_task_id,"
        " last_confirm_at=excluded.last_confirm_at, updated_at=excluded.updated_at"));
    q.addBindValue(machineId);
    q.addBindValue(taskId);
    q.addBindValue(now);
    q.addBindValue(now);
    if (!q.exec()) {
        db.rollback();
        if (err) *err = q.lastError().text();
        return false;
    }
    db.commit();
    if (doneQty) *doneQty = nextDone;
    if (quantity) *quantity = total;
    if (status) *status = nextStatus;
    if (finished) *finished = isFinished;
    auto statusText = [](int s) -> QString {
        if (s == 3) return QStringLiteral("已完成");
        if (s == 2) return QStringLiteral("进行中");
        if (s == 1) return QStringLiteral("待生产");
        return QStringLiteral("状态%1").arg(s);
    };
    QJsonArray rows;
    rows.append(opRow(QStringLiteral("完成数量"),
                      QStringLiteral("%1/%2").arg(done).arg(total),
                      QStringLiteral("%1/%2").arg(nextDone).arg(total)));
    rows.append(opRow(QStringLiteral("任务状态"), statusText(oldStatus), statusText(nextStatus)));
    addOpLog(isFinished ? QStringLiteral("下线任务完成") : QStringLiteral("下线任务报产"),
             modelText, taskNoText, opRowsJson(rows));
    return true;
}

bool DatabaseManager::cutLogPrint(int taskId, int machineId, const QString &operatorName,
                                  const QString &labelNo, int copies, const QString &result,
                                  QString *err)
{
    if (err) err->clear();
    if (!isServer()) {
        if (err) *err = QStringLiteral("打印日志只能在服务器主机写入");
        return false;
    }
    // 归属校验：任务已被改派到别的机台时，旧机台不能再打印并写入记录。
    // 与 cutStartTask 同一口径，避免改派后本地缓存未刷新的设备继续打旧标签。
    QSqlQuery chk(m_db);
    chk.prepare(QStringLiteral("SELECT machine_id FROM cut_task WHERE id=?"));
    chk.addBindValue(taskId);
    if (!chk.exec() || !chk.next()) {
        if (err) *err = QStringLiteral("任务不存在，无法记录打印");
        return false;
    }
    const int ownerMachine = chk.value(0).toInt();
    if (ownerMachine != machineId) {
        QString ownerName;
        QSqlQuery mq(m_db);
        mq.prepare(QStringLiteral("SELECT name FROM cut_machine WHERE id=?"));
        mq.addBindValue(ownerMachine);
        if (mq.exec() && mq.next()) ownerName = mq.value(0).toString();
        if (err) *err = QStringLiteral("任务已改派到%1，当前机台不能打印，请刷新任务列表")
            .arg(ownerName.isEmpty() ? QString::number(ownerMachine) : ownerName);
        return false;
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "INSERT INTO cut_print_log(task_id,machine_id,operator,label_no,copies,result,created_at)"
        " VALUES(?,?,?,?,?,?,?)"));
    q.addBindValue(taskId);
    q.addBindValue(machineId);
    q.addBindValue(operatorName);
    q.addBindValue(labelNo);
    q.addBindValue(copies);
    q.addBindValue(result);
    q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    return true;
}

QList<CutPrintLog> DatabaseManager::cutPrintLogs(const QString &keyword, int limit) const
{
    if (!isServer()) return RemoteApiClient::instance().cutPrintLogs(keyword, limit);
    QList<CutPrintLog> out;
    // 任务号口径与 cutTasks() 一致：计划日期去横线-计划ID-按计划分组的 id 序号
    QHash<int, QString> planDateById;
    QSqlQuery pq(m_db);
    if (pq.exec(QStringLiteral("SELECT id,plan_date FROM cut_plan")))
        while (pq.next()) planDateById.insert(pq.value(0).toInt(), pq.value(1).toString());
    QHash<int, int> seqByKey;
    QHash<int, QString> taskNoById;
    QHash<int, QString> modelById;
    QSqlQuery nq(m_db);
    nq.exec(QStringLiteral(
        "SELECT t.id,t.plan_id,p.name FROM cut_task t LEFT JOIN cut_plan p ON p.id=t.plan_id ORDER BY t.id"));
    while (nq.next()) {
        const int id = nq.value(0).toInt();
        const int pid = nq.value(1).toInt();
        modelById.insert(id, nq.value(2).toString());
        const int key = pid > 0 ? pid : -id;
        const int no = ++seqByKey[key];
        const QString stamp = pid > 0
            ? QString(planDateById.value(pid)).remove(QLatin1Char('-'))
              + QLatin1Char('-') + QString::number(pid)
            : QStringLiteral("000000000000");
        taskNoById.insert(id, QStringLiteral("%1-%2").arg(stamp).arg(no));
    }
    QHash<int, QString> machineNameById;
    QSqlQuery mq(m_db);
    if (mq.exec(QStringLiteral("SELECT id,name FROM cut_machine")))
        while (mq.next()) machineNameById.insert(mq.value(0).toInt(), mq.value(1).toString());

    // 打印记录总量很小（几千条），先全量取出，再在内存里按完整文本（含三段式任务号）过滤。
    // 任务号是查询时算出来的，SQL 层无法直接匹配，放在 C++ 层统一处理避免漏筛。
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT id,task_id,machine_id,operator,label_no,copies,result,created_at "
        "FROM cut_print_log ORDER BY id DESC"));
    if (!q.exec()) return out;
    const QString kw = keyword.trimmed();
    const QStringList words = kw.isEmpty()
        ? QStringList()
        : kw.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    while (q.next()) {
        CutPrintLog p;
        p.id = q.value(0).toInt();
        p.taskId = q.value(1).toInt();
        p.machineId = q.value(2).toInt();
        p.operatorName = q.value(3).toString();
        p.labelNo = q.value(4).toString();
        p.copies = q.value(5).toInt();
        p.result = q.value(6).toString();
        p.createdAt = q.value(7).toString();
        p.taskNo = taskNoById.value(p.taskId);
        p.model = modelById.value(p.taskId);
        p.machineName = machineNameById.value(p.machineId);
        if (!words.isEmpty()) {
            const QString text = QStringList{p.taskNo, p.model, p.machineName, p.operatorName, p.labelNo,
                                             p.result, p.createdAt, QString::number(p.taskId)}
                                     .join(QLatin1Char(' '));
            bool ok = true;
            for (const QString &w : words)
                if (!text.contains(w, Qt::CaseInsensitive)) { ok = false; break; }
            if (!ok) continue;
        }
        out << p;
        if (limit >= 0 && out.size() >= limit) break;
    }
    return out;
}

// 历史数据迁移：把控制器 product 表的硬件版本号/软件版本号列搬入 product_ext
// （字段键 hw_version/sw_version），搬完后版本号即作为控制器“可配置特有字段”存在，不再对所有分类显示。
void DatabaseManager::migrateHwSwToExt()
{
    // 确保“控制器”的硬件/软件版本两个特有字段配置存在（老库可能只有“护套针数”，
    // seedDefaults 只在表为空时播种，无法覆盖已有库，故在此幂等补齐）
    {
        const auto ensureCfg = [&](const QString &key, const QString &label, int sort) {
            QSqlQuery chk(m_db);
            chk.prepare(QStringLiteral(
                "SELECT COUNT(*) FROM field_config WHERE category=? AND field_key=?"));
            chk.addBindValue(QStringLiteral("控制器"));
            chk.addBindValue(key);
            if (chk.exec() && chk.next() && chk.value(0).toInt() == 0) {
                QSqlQuery ins(m_db);
                ins.prepare(QStringLiteral(
                    "INSERT INTO field_config(category,field_key,field_label,sort) VALUES(?,?,?,?)"));
                ins.addBindValue(QStringLiteral("控制器"));
                ins.addBindValue(key);
                ins.addBindValue(label);
                ins.addBindValue(sort);
                ins.exec();
            }
        };
        ensureCfg(QStringLiteral("hw_version"), QStringLiteral("硬件版本号"), 10);
        ensureCfg(QStringLiteral("sw_version"), QStringLiteral("软件版本号"), 11);
    }

    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT id,hw_version,sw_version FROM product"
        " WHERE category=? AND (hw_version<>'' OR sw_version<>'')"));
    q.addBindValue(QStringLiteral("控制器"));
    if (!q.exec()) return;

    const auto ensure = [&](int id, const QString &key, const QString &val) {
        if (val.isEmpty()) return;
        QSqlQuery chk(m_db);
        chk.prepare(QStringLiteral(
            "SELECT 1 FROM product_ext WHERE product_id=? AND field_key=?"));
        chk.addBindValue(id); chk.addBindValue(key);
        if (chk.exec() && chk.next()) return;
        QSqlQuery ins(m_db);
        ins.prepare(QStringLiteral(
            "INSERT OR IGNORE INTO product_ext(product_id,field_key,field_value) VALUES(?,?,?)"));
        ins.addBindValue(id); ins.addBindValue(key); ins.addBindValue(val);
        ins.exec();
    };
    while (q.next()) {
        const int id = q.value(0).toInt();
        ensure(id, QStringLiteral("hw_version"), q.value(1).toString());
        ensure(id, QStringLiteral("sw_version"), q.value(2).toString());
    }
}

QList<FieldConfig> DatabaseManager::fieldConfigs(const QString &category) const
{
    if (!isServer()) return RemoteApiClient::instance().fieldConfigs(category);
    QList<FieldConfig> list;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT id,category,field_key,field_label,sort,enabled FROM field_config"
        " WHERE category=? AND enabled=1 ORDER BY sort,id"));
    q.addBindValue(category);
    q.exec();
    while (q.next()) {
        FieldConfig f;
        f.id = q.value(0).toInt();
        f.category = q.value(1).toString();
        f.fieldKey = q.value(2).toString();
        f.fieldLabel = q.value(3).toString();
        f.sort = q.value(4).toInt();
        f.enabled = q.value(5).toInt() != 0;
        list << f;
    }
    return list;
}

QList<Product> DatabaseManager::searchProducts(const QString &category, const QString &keyword,
                                               int drawingType) const
{
    if (!isServer()) return RemoteApiClient::instance().searchProducts(category, keyword, drawingType);
    QList<Product> list;
    // 全位置占位符，避免 arg() 与命名占位符混用的兼容问题
    QString sql = QStringLiteral(
        "SELECT p.id,p.category,p.material_code,p.name,p.model,p.hw_version,p.sw_version,"
        " p.remark,p.creator,p.created_at,p.updated_at,p.qty,p.min_qty,p.max_qty,"
        " (SELECT MAX(d.drawing_date) FROM drawing d WHERE d.product_id=p.id");
    if (drawingType >= 0)
        sql += QStringLiteral(" AND d.dtype=?");
    sql += QStringLiteral(
        ") AS ddate,"
        " (SELECT COUNT(*) FROM drawing d2 WHERE d2.product_id=p.id) AS dcount"
        " FROM product p WHERE 1=1");
    if (!category.isEmpty()) // 分类为空表示跨全部分类搜索
        sql += QStringLiteral(" AND p.category=?");
    if (drawingType >= 0)
        sql += QStringLiteral(
            " AND EXISTS(SELECT 1 FROM drawing d3 WHERE d3.product_id=p.id AND d3.dtype=?)");
    const QString kw = keyword.trimmed();
    if (!kw.isEmpty())
        sql += QStringLiteral(
            " AND (p.model LIKE ? OR p.material_code LIKE ? OR p.name LIKE ? OR p.remark LIKE ?"
            " OR EXISTS(SELECT 1 FROM product_ext e WHERE e.product_id=p.id"
            " AND e.field_value LIKE ?))"); // 同时匹配各产品的分类特有字段
    sql += QStringLiteral(" ORDER BY ddate DESC, p.created_at DESC"); // 图纸时间优先

    QSqlQuery q(m_db);
    q.prepare(sql);
    if (drawingType >= 0)
        q.addBindValue(drawingType);
    if (!category.isEmpty())
        q.addBindValue(category);
    if (drawingType >= 0)
        q.addBindValue(drawingType);
    if (!kw.isEmpty()) {
        const QString like = QStringLiteral("%%1%").arg(kw);
        q.addBindValue(like);
        q.addBindValue(like);
        q.addBindValue(like);
        q.addBindValue(like);
        q.addBindValue(like); // 特有字段 field_value 的 LIKE
    }
    if (!q.exec())
        qWarning() << "searchProducts failed:" << q.lastError().text();
    while (q.next()) {
        Product p;
        p.id = q.value(0).toInt();
        p.category = q.value(1).toString();
        p.materialCode = q.value(2).toString();
        p.name = q.value(3).toString();
        p.model = q.value(4).toString();
        p.hwVersion = q.value(5).toString();
        p.swVersion = q.value(6).toString();
        p.remark = q.value(7).toString();
        p.creator = q.value(8).toString();
        p.createdAt = QDateTime::fromString(q.value(9).toString(), Qt::ISODate);
        p.updatedAt = QDateTime::fromString(q.value(10).toString(), Qt::ISODate);
        p.qty = q.value(11).toInt();
        p.minQty = q.value(12).toInt();
        p.maxQty = q.value(13).toInt();
        p.drawingDate = QDate::fromString(q.value(14).toString(), Qt::ISODate);
        p.hasDrawing = q.value(15).toInt() > 0;
        loadExtFields(p);
        list << p;
    }
    return list;
}

void DatabaseManager::loadExtFields(Product &p) const
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT field_key,field_value FROM product_ext WHERE product_id=?"));
    q.addBindValue(p.id);
    q.exec();
    while (q.next())
        p.extFields.insert(q.value(0).toString(), q.value(1).toString());
}

Product DatabaseManager::productById(int id) const
{
    if (!isServer()) return RemoteApiClient::instance().productById(id);
    Product p;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT id,category,material_code,name,model,hw_version,sw_version,remark,creator,"
        "created_at,updated_at,qty,min_qty,max_qty FROM product WHERE id=?"));
    q.addBindValue(id);
    if (q.exec() && q.next()) {
        p.id = q.value(0).toInt();
        p.category = q.value(1).toString();
        p.materialCode = q.value(2).toString();
        p.name = q.value(3).toString();
        p.model = q.value(4).toString();
        p.hwVersion = q.value(5).toString();
        p.swVersion = q.value(6).toString();
        p.remark = q.value(7).toString();
        p.creator = q.value(8).toString();
        p.createdAt = QDateTime::fromString(q.value(9).toString(), Qt::ISODate);
        p.updatedAt = QDateTime::fromString(q.value(10).toString(), Qt::ISODate);
        p.qty = q.value(11).toInt();
        p.minQty = q.value(12).toInt();
        p.maxQty = q.value(13).toInt();
        loadExtFields(p);
    }
    return p;
}

// 按型号精确查产品（忽略大小写，与 SQLite COLLATE NOCASE 一致）
int DatabaseManager::productIdByModel(const QString &model) const
{
    if (!isServer()) return RemoteApiClient::instance().productIdByModel(model);
    const QString m = model.trimmed();
    if (m.isEmpty())
        return -1;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT id FROM product WHERE model=? COLLATE NOCASE ORDER BY id LIMIT 1"));
    q.addBindValue(m);
    if (q.exec() && q.next())
        return q.value(0).toInt();
    return -1;
}

// 与 saveProduct 判重口径一致：分类+型号精确匹配（大小写敏感，与 UNIQUE(category,model) 一致）
int DatabaseManager::productIdByCategoryModel(const QString &category, const QString &model) const
{
    if (!isServer()) return RemoteApiClient::instance().productIdByCategoryModel(category, model);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT id FROM product WHERE category=? AND model=? ORDER BY id LIMIT 1"));
    q.addBindValue(category);
    q.addBindValue(model);
    if (q.exec() && q.next())
        return q.value(0).toInt();
    return -1;
}

bool DatabaseManager::updateMaterialCode(int productId, const QString &code, QString *err)
{
    if (!isServer()) return RemoteApiClient::instance().updateMaterialCode(productId, code, err);
    const Product old = productById(productId);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE product SET material_code=?, updated_at=? WHERE id=?"));
    q.addBindValue(code.trimmed());
    q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    q.addBindValue(productId);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    QJsonArray rows;
    rows.append(opRow(QStringLiteral("物料编码"), old.materialCode, code.trimmed()));
    addOpLog(QStringLiteral("补录物料编码"), old.model, old.name, opRowsJson(rows));
    return true;
}

bool DatabaseManager::updateQuantities(int productId, int qty, int minQty, int maxQty,
                                       QString *err, bool logOp)
{
    if (!isServer())
        return RemoteApiClient::instance().updateQuantities(
            productId, qty, minQty, maxQty, err, logOp);
    const Product old = productById(productId);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "UPDATE product SET qty=?,min_qty=?,max_qty=?,updated_at=? WHERE id=?"));
    q.addBindValue(qty);
    q.addBindValue(minQty);
    q.addBindValue(maxQty);
    q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    q.addBindValue(productId);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    if (logOp) {
        QJsonArray rows;
        rows.append(opRow(QStringLiteral("数量"), QString::number(old.qty), QString::number(qty)));
        rows.append(opRow(QStringLiteral("最小数量"), QString::number(old.minQty), QString::number(minQty)));
        rows.append(opRow(QStringLiteral("最大数量"), QString::number(old.maxQty), QString::number(maxQty)));
        addOpLog(QStringLiteral("修改库存数量"), old.model, old.name, opRowsJson(rows));
    }
    return true;
}

// 历史版本每次录入都 INSERT，导致同一产品同一天存在多条数量记录。
// 启动时清理：同一 (product_id, record_date) 只保留录入时间最新的一条，
// 并建唯一索引，从数据库层面保证「一天只对应一条数据」。
void DatabaseManager::dedupeQtyLogsByDay()
{
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral(
            "SELECT 1 FROM sqlite_master WHERE type='index' AND name='idx_qty_log_day'")))
        return;
    if (q.next())
        return; // 已迁移过
    if (!q.exec(QStringLiteral(
            "DELETE FROM product_qty_log WHERE id IN ("
            " SELECT l.id FROM product_qty_log l WHERE EXISTS ("
            "  SELECT 1 FROM product_qty_log b"
            "  WHERE b.product_id=l.product_id AND b.record_date=l.record_date"
            "  AND (b.created_at>l.created_at"
            "       OR (b.created_at=l.created_at AND b.id>l.id))))"))) {
        qWarning() << "dedupeQtyLogsByDay failed:" << q.lastError().text();
        return;
    }
    const int removed = q.numRowsAffected();
    if (!q.exec(QStringLiteral(
            "CREATE UNIQUE INDEX IF NOT EXISTS idx_qty_log_day"
            " ON product_qty_log(product_id,record_date)"))) {
        qWarning() << "create qty log unique index failed:" << q.lastError().text();
        return;
    }
    if (removed > 0)
        qInfo() << "已清理同日重复的数量记录" << removed << "条";
}

bool DatabaseManager::addQtyLog(int productId, int qty, const QDate &date, QString *err,
                                bool logOp)
{
    if (!isServer())
        return RemoteApiClient::instance().addQtyLog(productId, qty, date, err, logOp);
    const Product old = productById(productId);
    const QString day = (date.isValid() ? date : QDate::currentDate()).toString(Qt::ISODate);
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);

    // 一个产品一天只对应一条数量记录：当天再次录入视为「修改」，覆盖原值而不是追加一条
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT id,qty FROM product_qty_log WHERE product_id=? AND record_date=? "
        "ORDER BY created_at DESC,id DESC LIMIT 1"));
    q.addBindValue(productId);
    q.addBindValue(day);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    int existingId = -1, oldQty = 0;
    if (q.next()) {
        existingId = q.value(0).toInt();
        oldQty = q.value(1).toInt();
    }
    if (existingId >= 0) {
        q.prepare(QStringLiteral("UPDATE product_qty_log SET qty=?,created_at=? WHERE id=?"));
        q.addBindValue(qty);
        q.addBindValue(now);
        q.addBindValue(existingId);
    } else {
        q.prepare(QStringLiteral(
            "INSERT INTO product_qty_log(product_id,qty,record_date,created_at) VALUES(?,?,?,?)"));
        q.addBindValue(productId);
        q.addBindValue(qty);
        q.addBindValue(day);
        q.addBindValue(now);
    }
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    if (logOp) {
        const bool updated = (existingId >= 0);
        QJsonArray rows;
        rows.append(opRow(QStringLiteral("每日数量（%1）").arg(day),
                          updated ? QString::number(oldQty) : QStringLiteral("（无）"),
                          QString::number(qty)));
        addOpLog(updated ? QStringLiteral("修改每日数量") : QStringLiteral("录入每日数量"),
                 old.model, old.name, opRowsJson(rows));
    }
    return true;
}

bool DatabaseManager::addBatchQtyOpLog(const QDate &date, int qtyCount, int zeroCount,
                                       QString *err)
{
    if (err) err->clear();
    if (!isServer())
        return RemoteApiClient::instance().addBatchQtyOpLog(date, qtyCount, zeroCount, err);
    if (qtyCount <= 0 && zeroCount <= 0)
        return true;

    const QString day = (date.isValid() ? date : QDate::currentDate())
                            .toString(QStringLiteral("yyyy-MM-dd"));
    QJsonArray rows;
    rows.append(opRow(QStringLiteral("导入日期"), QStringLiteral("（无）"), day));
    rows.append(opRow(QStringLiteral("录入数量"), QStringLiteral("0"), QString::number(qtyCount)));
    rows.append(opRow(QStringLiteral("其中确认归零"), QStringLiteral("0"), QString::number(zeroCount)));
    return addOpLog(QStringLiteral("批量录入数量"), QString(), QStringLiteral("批量"),
                    opRowsJson(rows));
}

QList<QtyLog> DatabaseManager::qtyLogsOf(int productId, QString *err)
{
    if (!isServer())
        return RemoteApiClient::instance().qtyLogsOf(productId, err);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT id, qty, record_date, created_at FROM product_qty_log "
        "WHERE product_id=? ORDER BY record_date DESC, created_at DESC"));
    q.addBindValue(productId);
    QList<QtyLog> list;
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return list;
    }
    while (q.next()) {
        QtyLog l;
        l.id = q.value(0).toInt();
        l.productId = productId;
        l.qty = q.value(1).toInt();
        l.recordDate = QDate::fromString(q.value(2).toString(), Qt::ISODate);
        l.createdAt = QDateTime::fromString(q.value(3).toString(), Qt::ISODate);
        list << l;
    }
    return list;
}

bool DatabaseManager::updateQtyLog(int logId, int qty, QString *err)
{
    if (!isServer())
        return RemoteApiClient::instance().updateQtyLog(logId, qty, err);
    QSqlQuery s(m_db);
    s.prepare(QStringLiteral(
        "SELECT product_id,qty,record_date FROM product_qty_log WHERE id=?"));
    s.addBindValue(logId);
    s.exec();
    int pid = -1, oldQty = 0;
    QString day;
    if (s.next()) {
        pid = s.value(0).toInt();
        oldQty = s.value(1).toInt();
        day = s.value(2).toString();
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE product_qty_log SET qty=? WHERE id=?"));
    q.addBindValue(qty);
    q.addBindValue(logId);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    const Product p = productById(pid);
    QJsonArray rows;
    rows.append(opRow(QStringLiteral("每日数量（%1）").arg(day), QString::number(oldQty),
                      QString::number(qty)));
    addOpLog(QStringLiteral("修改每日数量"), p.model, p.name, opRowsJson(rows));
    return true;
}

bool DatabaseManager::deleteQtyLog(int logId, QString *err)
{
    if (!isServer())
        return RemoteApiClient::instance().deleteQtyLog(logId, err);
    QSqlQuery s(m_db);
    s.prepare(QStringLiteral(
        "SELECT product_id,qty,record_date FROM product_qty_log WHERE id=?"));
    s.addBindValue(logId);
    s.exec();
    int pid = -1, oldQty = 0;
    QString day;
    if (s.next()) {
        pid = s.value(0).toInt();
        oldQty = s.value(1).toInt();
        day = s.value(2).toString();
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("DELETE FROM product_qty_log WHERE id=?"));
    q.addBindValue(logId);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    const Product p = productById(pid);
    QJsonArray rows;
    rows.append(opRow(QStringLiteral("每日数量（%1）").arg(day), QString::number(oldQty),
                      QStringLiteral("（已删除）")));
    addOpLog(QStringLiteral("删除每日数量"), p.model, p.name, opRowsJson(rows));
    return true;
}

bool DatabaseManager::setBatchQtyDate(const QDate &date, QString *err)
{
    if (!isServer())
        return RemoteApiClient::instance().setBatchQtyDate(date, err);
    if (!date.isValid()) {
        if (err) *err = QStringLiteral("批量数量导入日期无效");
        return false;
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "INSERT INTO app_meta(key,value) VALUES('qty_batch_import_date',?) "
        "ON CONFLICT(key) DO UPDATE SET value=excluded.value"));
    q.addBindValue(date.toString(Qt::ISODate));
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    return true;
}

QString DatabaseManager::batchQtyDate() const
{
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral("SELECT value FROM app_meta WHERE key='qty_batch_import_date'")))
        return QString();
    return q.next() ? q.value(0).toString() : QString();
}

QList<Product> DatabaseManager::qtyProductsMissingForDate(const QDate &date,
                                                          const QList<int> &presentIds) const
{
    if (!isServer())
        return RemoteApiClient::instance().qtyProductsMissingForDate(date, presentIds);
    QList<Product> out;
    if (!date.isValid()) return out;
    QString sql = QStringLiteral(
        "SELECT p.id,p.category,p.material_code,p.name,p.model,p.qty,p.min_qty,p.max_qty "
        "FROM product p "
        "WHERE EXISTS (SELECT 1 FROM product_qty_log l WHERE l.product_id=p.id) "
        "AND NOT EXISTS (SELECT 1 FROM product_qty_log l WHERE l.product_id=p.id AND l.record_date=?)");
    // 本次 OCR 已识别到的产品不参与缺失检查；逐项绑定，避免拼接用户输入
    if (!presentIds.isEmpty()) {
        sql += QStringLiteral(" AND p.id NOT IN (");
        for (int i = 0; i < presentIds.size(); ++i) {
            if (i) sql += QLatin1Char(',');
            sql += QLatin1Char('?');
        }
        sql += QLatin1Char(')');
    }
    sql += QStringLiteral(" ORDER BY p.material_code,p.model");
    QSqlQuery q(m_db);
    q.prepare(sql);
    q.addBindValue(date.toString(Qt::ISODate));
    for (int id : presentIds) q.addBindValue(id);
    if (!q.exec()) return out;
    while (q.next()) {
        Product p;
        p.id = q.value(0).toInt();
        p.category = q.value(1).toString();
        p.materialCode = q.value(2).toString();
        p.name = q.value(3).toString();
        p.model = q.value(4).toString();
        p.qty = q.value(5).toInt();
        p.minQty = q.value(6).toInt();
        p.maxQty = q.value(7).toInt();
        out.append(p);
    }
    // 连续两天都写入数量 0 的产品，视为现场已确认确实停产/无库存，不再每天弹窗追问
    QSet<int> confirmedZero;
    {
        QSqlQuery z(m_db);
        if (z.exec(QStringLiteral(
                "SELECT product_id,qty,record_date FROM ("
                "SELECT product_id,qty,record_date,"
                "ROW_NUMBER() OVER (PARTITION BY product_id ORDER BY record_date DESC) rn "
                "FROM product_qty_log) WHERE rn<=2 ORDER BY product_id,record_date DESC"))) {
            QHash<int, QList<QPair<int, QDate>>> lastTwo;
            while (z.next()) {
                const int pid = z.value(0).toInt();
                const int qty = z.value(1).toInt();
                const QDate d = QDate::fromString(z.value(2).toString(), Qt::ISODate);
                lastTwo[pid].append(qMakePair(qty, d));
            }
            for (auto it = lastTwo.constBegin(); it != lastTwo.constEnd(); ++it) {
                const QList<QPair<int, QDate>> &v = it.value();
                if (v.size() == 2 && v.at(0).first == 0 && v.at(1).first == 0
                    && v.at(1).second.daysTo(v.at(0).second) == 1)
                    confirmedZero.insert(it.key());
            }
        }
    }
    if (!confirmedZero.isEmpty()) {
        for (int i = out.size() - 1; i >= 0; --i) {
            if (confirmedZero.contains(out.at(i).id))
                out.removeAt(i);
        }
    }
    return out;
}

int DatabaseManager::qtyLogForDate(int productId, const QDate &date, QString *err)
{
    if (!isServer())
        return RemoteApiClient::instance().qtyLogForDate(productId, date);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT qty FROM product_qty_log WHERE product_id=? AND record_date=? "
        "ORDER BY created_at DESC, id DESC LIMIT 1"));
    q.addBindValue(productId);
    q.addBindValue(date.toString(Qt::ISODate));
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return -1;
    }
    if (!q.next())
        return -1; // 该日期尚未录入
    return q.value(0).toInt();
}

QList<Drawing> DatabaseManager::drawingsOf(int productId, int drawingType) const
{
    if (!isServer()) return RemoteApiClient::instance().drawingsOf(productId, drawingType);
    QList<Drawing> list;
    QSqlQuery q(m_db);
    QString sql = QStringLiteral(
        "SELECT id,product_id,dtype,format,file_path,drawing_date,created_at"
        " FROM drawing WHERE product_id=?");
    if (drawingType >= 0)
        sql += QStringLiteral(" AND dtype=%1").arg(drawingType);
    sql += QStringLiteral(" ORDER BY drawing_date DESC");
    q.prepare(sql);
    q.addBindValue(productId);
    q.exec();
    while (q.next()) {
        Drawing d;
        d.id = q.value(0).toInt();
        d.productId = q.value(1).toInt();
        d.dtype = q.value(2).toInt();
        d.format = q.value(3).toString();
        d.filePath = q.value(4).toString();
        d.drawingDate = QDate::fromString(q.value(5).toString(), Qt::ISODate);
        d.createdAt = QDateTime::fromString(q.value(6).toString(), Qt::ISODate);
        list << d;
    }
    return list;
}

Drawing DatabaseManager::drawingById(int id) const
{
    if (!isServer()) return RemoteApiClient::instance().drawingById(id);
    Drawing d;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT id,product_id,dtype,format,file_path,drawing_date,created_at"
        " FROM drawing WHERE id=?"));
    q.addBindValue(id);
    if (q.exec() && q.next()) {
        d.id = q.value(0).toInt();
        d.productId = q.value(1).toInt();
        d.dtype = q.value(2).toInt();
        d.format = q.value(3).toString();
        d.filePath = q.value(4).toString();
        d.drawingDate = QDate::fromString(q.value(5).toString(), Qt::ISODate);
        d.createdAt = QDateTime::fromString(q.value(6).toString(), Qt::ISODate);
    }
    return d;
}

// 手机端离线同步：每日结存数量日志。按记录日期升序，手机端可直接按相邻日期算用量。
QList<QtyLog> DatabaseManager::qtyLogsChangedSince(const QDateTime &since) const
{
    QList<QtyLog> list;
    QSqlQuery q(m_db);
    QString sql = QStringLiteral(
        "SELECT id,product_id,qty,record_date,created_at FROM product_qty_log");
    if (since.isValid())
        sql += QStringLiteral(" WHERE created_at > ?");
    sql += QStringLiteral(" ORDER BY record_date ASC, id ASC");
    q.prepare(sql);
    if (since.isValid())
        q.addBindValue(since.toString(Qt::ISODate));
    if (!q.exec()) {
        qWarning() << "qtyLogsChangedSince failed:" << q.lastError().text();
        return list;
    }
    while (q.next()) {
        QtyLog l;
        l.id = q.value(0).toInt();
        l.productId = q.value(1).toInt();
        l.qty = q.value(2).toInt();
        l.recordDate = QDate::fromString(q.value(3).toString(), Qt::ISODate);
        l.createdAt = QDateTime::fromString(q.value(4).toString(), Qt::ISODate);
        list << l;
    }
    return list;
}

QList<Product> DatabaseManager::productsChangedSince(const QDateTime &since) const
{
    QList<Product> list;
    QSqlQuery q(m_db);
    QString sql = QStringLiteral(
        "SELECT id,category,material_code,name,model,hw_version,sw_version,remark,creator,"
        "created_at,updated_at,qty,min_qty,max_qty FROM product");
    if (since.isValid())
        sql += QStringLiteral(" WHERE updated_at > ?");
    sql += QStringLiteral(" ORDER BY updated_at DESC, id");
    q.prepare(sql);
    if (since.isValid())
        q.addBindValue(since.toString(Qt::ISODate));
    if (!q.exec())
        qWarning() << "productsChangedSince failed:" << q.lastError().text();
    while (q.next()) {
        Product p;
        p.id = q.value(0).toInt();
        p.category = q.value(1).toString();
        p.materialCode = q.value(2).toString();
        p.name = q.value(3).toString();
        p.model = q.value(4).toString();
        p.hwVersion = q.value(5).toString();
        p.swVersion = q.value(6).toString();
        p.remark = q.value(7).toString();
        p.creator = q.value(8).toString();
        p.createdAt = QDateTime::fromString(q.value(9).toString(), Qt::ISODate);
        p.updatedAt = QDateTime::fromString(q.value(10).toString(), Qt::ISODate);
        p.qty = q.value(11).toInt();
        p.minQty = q.value(12).toInt();
        p.maxQty = q.value(13).toInt();
        loadExtFields(p);
        list << p;
    }
    return list;
}

QList<Drawing> DatabaseManager::drawingsChangedSince(const QDateTime &since) const
{
    QList<Drawing> list;
    QSqlQuery q(m_db);
    QString sql = QStringLiteral(
        "SELECT id,product_id,dtype,format,file_path,drawing_date,created_at FROM drawing");
    if (since.isValid())
        sql += QStringLiteral(" WHERE created_at > ?");
    sql += QStringLiteral(" ORDER BY id");
    q.prepare(sql);
    if (since.isValid())
        q.addBindValue(since.toString(Qt::ISODate));
    if (!q.exec())
        qWarning() << "drawingsChangedSince failed:" << q.lastError().text();
    while (q.next()) {
        Drawing d;
        d.id = q.value(0).toInt();
        d.productId = q.value(1).toInt();
        d.dtype = q.value(2).toInt();
        d.format = q.value(3).toString();
        d.filePath = q.value(4).toString();
        d.drawingDate = QDate::fromString(q.value(5).toString(), Qt::ISODate);
        d.createdAt = QDateTime::fromString(q.value(6).toString(), Qt::ISODate);
        list << d;
    }
    return list;
}

QList<ChangeLog> DatabaseManager::changeLogsOf(int productId) const
{
    if (!isServer()) return RemoteApiClient::instance().changeLogsOf(productId);
    QList<ChangeLog> list;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT id,product_id,content,oper,created_at FROM change_log"
        " WHERE product_id=? ORDER BY id DESC"));
    q.addBindValue(productId);
    q.exec();
    while (q.next()) {
        ChangeLog c;
        c.id = q.value(0).toInt();
        c.productId = q.value(1).toInt();
        c.content = q.value(2).toString();
        c.oper = q.value(3).toString();
        c.createdAt = QDateTime::fromString(q.value(4).toString(), Qt::ISODate);
        list << c;
    }
    return list;
}

int DatabaseManager::saveProduct(Product &p, const QString &changeNote, QString *err,
                                 bool keepExistingOnEmpty)
{
    if (!isServer()) return RemoteApiClient::instance().saveProduct(p, changeNote, err, keepExistingOnEmpty);

    // 整个保存放进事务：改分类时先删 product_ext、再改 product，中途任一步失败都要回滚，
    // 否则会留下「特有字段被删、记录却没改」的半更新状态
    const bool tx = m_db.transaction();
    auto fail = [&](const QString &msg) {
        if (tx) m_db.rollback();
        if (err) *err = msg;
        return -1;
    };

    // 生成「字段 / 修改前 / 修改后」明细（JSON 数组），供设置页用户日志查看
    auto makeDetail = [this](const Product &before, const Product &after, bool created) {
        QJsonArray arr;
        auto add = [&](const QString &field, const QString &b, const QString &a) {
            if (!created && b == a)
                return;
            QJsonObject o;
            o[QStringLiteral("field")] = field;
            o[QStringLiteral("before")] = b;
            o[QStringLiteral("after")] = a;
            arr.append(o);
        };
        add(QStringLiteral("分类"), before.category, after.category);
        add(QStringLiteral("物料编码"), before.materialCode, after.materialCode);
        add(QStringLiteral("名称"), before.name, after.name);
        add(QStringLiteral("型号"), before.model, after.model);
        add(QStringLiteral("备注"), before.remark, after.remark);
        add(QStringLiteral("数量"), QString::number(before.qty), QString::number(after.qty));
        add(QStringLiteral("最小数量"), QString::number(before.minQty), QString::number(after.minQty));
        add(QStringLiteral("最大数量"), QString::number(before.maxQty), QString::number(after.maxQty));
        // 特有字段用中文标签显示
        QMap<QString, QString> labels;
        for (const FieldConfig &f : fieldConfigs(before.category))
            labels.insert(f.fieldKey, f.fieldLabel);
        for (const FieldConfig &f : fieldConfigs(after.category))
            labels.insert(f.fieldKey, f.fieldLabel);
        QMap<QString, QString> merged = before.extFields;
        for (auto it = after.extFields.constBegin(); it != after.extFields.constEnd(); ++it)
            merged.insert(it.key(), it.value());
        for (auto it = merged.constBegin(); it != merged.constEnd(); ++it) {
            add(labels.value(it.key(), it.key()), before.extFields.value(it.key()),
                after.extFields.value(it.key()));
        }
        return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    };

    // 判重：编辑模式（p.id 有效）按 id 更新，允许改分类——否则改分类后会另建一条、
    // 原记录留在旧分类；新增模式仍按「分类+型号」判重（型号唯一；物料编码可能后补，不做判重依据）
    const int byCatModel = productIdByCategoryModel(p.category, p.model);
    int existId = byCatModel;
    if (p.id >= 0) {
        if (productById(p.id).id >= 0) {
            existId = p.id;
            // 改到新分类后，若该分类下已有同型号的其它记录，属于冲突
            if (byCatModel >= 0 && byCatModel != p.id) {
                return fail(QStringLiteral("「%1」分类下已存在型号「%2」，请先修改型号")
                                .arg(p.category, p.model));
            }
        } else {
            p.id = -1; // 库中已无此记录（被删除），按新增处理
        }
    }
    const bool exists = existId >= 0;
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    Product old; // 修改前的产品，用于生成操作日志明细

    if (exists) {
        p.id = existId;
        old = productById(p.id);
        // 改了分类：原分类的特有字段（如控制器的护套针数/版本号）在新分类下没有对应项，
        // 必须整体清掉，否则会一直残留、在详情里显示成不该有的字段
        const bool categoryChanged = !old.category.isEmpty() && old.category != p.category;
        if (categoryChanged) {
            QSqlQuery delExt(m_db);
            delExt.prepare(QStringLiteral("DELETE FROM product_ext WHERE product_id=?"));
            delExt.addBindValue(p.id);
            delExt.exec();
        }
        // 补充式更新：本次没填 / OCR 没识别到的字段保留库中已有值。
        // 例如没读出物料编码时，不能把之前已补录的编码覆盖成空串。
        // 编辑模式（keepExistingOnEmpty=false）才允许主动清空字段。
        if (keepExistingOnEmpty) {
            if (p.materialCode.trimmed().isEmpty()) p.materialCode = old.materialCode;
            if (p.name.trimmed().isEmpty()) p.name = old.name;
            if (p.model.trimmed().isEmpty()) p.model = old.model;
            if (p.hwVersion.trimmed().isEmpty()) p.hwVersion = old.hwVersion;
            if (p.swVersion.trimmed().isEmpty()) p.swVersion = old.swVersion;
            if (p.remark.trimmed().isEmpty()) p.remark = old.remark;
            if (p.creator.trimmed().isEmpty()) p.creator = old.creator;
            // 数量三字段：补充式更新时，本次未给定（<=0）则保留库中已有值
            if (p.qty <= 0 && old.qty > 0) p.qty = old.qty;
            if (p.minQty <= 0 && old.minQty > 0) p.minQty = old.minQty;
            if (p.maxQty <= 0 && old.maxQty > 0) p.maxQty = old.maxQty;
            // 分类没变时才沿用旧特有字段；变了就只认本次新分类填写的值
            if (!categoryChanged) {
                for (auto it = old.extFields.constBegin(); it != old.extFields.constEnd(); ++it) {
                    if (!p.extFields.contains(it.key()) || p.extFields.value(it.key()).trimmed().isEmpty())
                        p.extFields.insert(it.key(), it.value());
                }
            }
        }
        if (p.materialCode.isNull())
            p.materialCode = QStringLiteral(""); // 列是 NOT NULL
        // 录入页「补充信息 / 修改」会带上本次操作时间，据此刷新 created_at；
        // Excel 批量导入等未指定时间的入口仍沿用首次录入时间
        if (!p.createdAt.isValid()) p.createdAt = old.createdAt;
        const QString createdAt = p.createdAt.isValid()
            ? p.createdAt.toString(Qt::ISODate) : now;
        QSqlQuery u(m_db);
        u.prepare(QStringLiteral(
            "UPDATE product SET category=?,material_code=?,name=?,model=?,hw_version=?,sw_version=?,"
            "remark=?,creator=?,created_at=?,updated_at=?,qty=?,min_qty=?,max_qty=? WHERE id=?"));
        u.addBindValue(p.category);
        u.addBindValue(p.materialCode);
        u.addBindValue(p.name);
        u.addBindValue(p.model);
        u.addBindValue(p.hwVersion);
        u.addBindValue(p.swVersion);
        u.addBindValue(p.remark);
        u.addBindValue(p.creator);
        u.addBindValue(createdAt);
        u.addBindValue(now); // updated_at
        u.addBindValue(p.qty);
        u.addBindValue(p.minQty);
        u.addBindValue(p.maxQty);
        u.addBindValue(p.id);
        if (!u.exec())
            return fail(u.lastError().text());
    } else {
        p.createdAt = QDateTime::currentDateTime();
        if (p.materialCode.isNull())
            p.materialCode = QStringLiteral(""); // 列为 NOT NULL，空值写空串不写 NULL
        QSqlQuery ins(m_db);
        ins.prepare(QStringLiteral(
            "INSERT INTO product(category,material_code,name,model,hw_version,sw_version,"
            "remark,creator,created_at,updated_at,qty,min_qty,max_qty)"
            " VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)"));
        ins.addBindValue(p.category);
        ins.addBindValue(p.materialCode); // 空值写空串，material_code 为 NOT NULL
        ins.addBindValue(p.name);
        ins.addBindValue(p.model);
        ins.addBindValue(p.hwVersion);
        ins.addBindValue(p.swVersion);
        ins.addBindValue(p.remark);
        ins.addBindValue(p.creator);
        ins.addBindValue(now);
        ins.addBindValue(now);
        ins.addBindValue(p.qty);
        ins.addBindValue(p.minQty);
        ins.addBindValue(p.maxQty);
        if (!ins.exec())
            return fail(ins.lastError().text());
        p.id = ins.lastInsertId().toInt();
    }

    // 特有字段：先清掉不属于当前分类配置的历史残留（含以前存错分类留下的字段），
    // 这样打开旧记录直接保存一次也能把多余字段删干净
    if (exists) {
        QStringList validKeys;
        for (const FieldConfig &f : fieldConfigs(p.category))
            validKeys << f.fieldKey;
        QSqlQuery sel(m_db);
        sel.prepare(QStringLiteral("SELECT field_key FROM product_ext WHERE product_id=?"));
        sel.addBindValue(p.id);
        if (sel.exec()) {
            QStringList stale;
            while (sel.next()) {
                const QString k = sel.value(0).toString();
                if (!validKeys.contains(k))
                    stale << k;
            }
            for (const QString &k : stale) {
                // 每次新建查询，避免多条删除时绑定值累积导致 Parameter count mismatch
                QSqlQuery del(m_db);
                del.prepare(QStringLiteral(
                    "DELETE FROM product_ext WHERE product_id=? AND field_key=?"));
                del.addBindValue(p.id);
                del.addBindValue(k);
                del.exec();
            }
        }
    }

    QSqlQuery ext(m_db);
    ext.prepare(QStringLiteral(
        "INSERT INTO product_ext(product_id,field_key,field_value) VALUES(?,?,?)"
        " ON CONFLICT(product_id,field_key) DO UPDATE SET field_value=excluded.field_value"));
    for (auto it = p.extFields.constBegin(); it != p.extFields.constEnd(); ++it) {
        // 补充式更新时，留空的特有字段既不写入、也不删除已有值
        if (exists && keepExistingOnEmpty && it.value().trimmed().isEmpty())
            continue;
        ext.addBindValue(p.id);
        ext.addBindValue(it.key());
        ext.addBindValue(it.value());
        ext.exec();
        ext.finish();
    }

    // 更改说明
    if (!changeNote.trimmed().isEmpty()) {
        QSqlQuery log(m_db);
        log.prepare(QStringLiteral(
            "INSERT INTO change_log(product_id,content,oper,created_at) VALUES(?,?,?,?)"));
        log.addBindValue(p.id);
        log.addBindValue(changeNote.trimmed());
        log.addBindValue(p.creator);
        log.addBindValue(now);
        log.exec();
    }
    if (tx) m_db.commit();

    // 事务提交后再记日志，日志写失败不影响主流程
    addOpLog(exists ? QStringLiteral("修改产品") : QStringLiteral("新增产品"),
             p.model, p.name, makeDetail(old, p, !exists));
    return p.id;
}

// 去掉文件名中不允许的字符（型号里可能带 / 等符号）
static QString safeFileName(const QString &s)
{
    QString r;
    r.reserve(s.size());
    for (const QChar &c : s) {
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|')
            r += QLatin1Char('_');
        else
            r += c;
    }
    return r.trimmed();
}

// 图纸存储目录/文件名的叶子：优先“名称 型号”，缺哪边用另一边，都为空回退“未命名”
static QString drawingLeaf(const QString &name, const QString &model)
{
    const QString n = safeFileName(name).trimmed();
    const QString m = safeFileName(model).trimmed();
    if (n.isEmpty() && m.isEmpty()) return QStringLiteral("未命名");
    if (n.isEmpty()) return m;
    if (m.isEmpty()) return n;
    return n + QStringLiteral(" ") + m;
}

// 图纸文件名：一个产品常有多张子图纸，必须能按各自的名字区分。
// 1) 原始文件名有效（拖入 / 选择 / 批量导入的真实文件）→ 用它的主干，
//    如 "1.1 电源总开关及熔断器盒HB2204-48A-022"；重名追加 _2、_3…
// 2) 程序生成的临时文件（粘贴 nd_paste_、HEIC 转码 nd_heif_、客户端上传 nd_upload_）
//    或没传名字（存量迁移）→ 沿用旧规则 "<名称 型号>" + 图纸类型 / 时间戳，
//    保证历史迁移行为不变。
static QString buildDrawingPath(const QString &dirPath, const QString &name,
                                const QString &model, const QString &suffix,
                                int dtype, const QString &srcName)
{
    QString base = drawingLeaf(name, model);
    if (base.isEmpty()) base = QStringLiteral("未命名");

    QString origin = safeFileName(QFileInfo(srcName).completeBaseName()).trimmed();
    const bool generated = origin.isEmpty() || origin.startsWith(QStringLiteral("nd_"));
    if (!generated) {
        origin = origin.left(120).trimmed(); // 限制长度，避免 Windows 路径超长
        while (origin.endsWith(QLatin1Char('.')) || origin.endsWith(QLatin1Char(' ')))
            origin.chop(1);
        if (!origin.isEmpty()) base = origin;
    }

    if (generated) {
        const QString type = (dtype == TypeCountersign) ? QStringLiteral("会签")
                                                       : QStringLiteral("下发");
        const QString stamp = QDateTime::currentDateTime()
                                  .toString(QStringLiteral("yyyyMMddhhmmsszzz"));
        const QStringList cands = {
            QStringLiteral("%1/%2.%3").arg(dirPath, base, suffix),
            QStringLiteral("%1/%2_%3.%4").arg(dirPath, base, type, suffix),
            QStringLiteral("%1/%2_%3_%4.%5").arg(dirPath, base, type, stamp, suffix)};
        for (const QString &c : cands)
            if (!QFile::exists(c)) return c;
        return cands.last();
    }

    const QString first = QStringLiteral("%1/%2.%3").arg(dirPath, base, suffix);
    if (!QFile::exists(first)) return first;
    for (int i = 2; i <= 999; ++i) {
        const QString c = QStringLiteral("%1/%2_%3.%4")
                              .arg(dirPath, base, QString::number(i), suffix);
        if (!QFile::exists(c)) return c;
    }
    return QStringLiteral("%1/%2_%3.%4")
        .arg(dirPath, base,
             QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMddhhmmsszzz")),
             suffix);
}

// 文件内容 MD5（用于图纸去重比对）
static QByteArray fileMd5(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return QByteArray();
    QCryptographicHash h(QCryptographicHash::Md5);
    h.addData(&f);
    return h.result();
}

bool DatabaseManager::addDrawing(int productId, const QString &srcFile, int dtype,
                                 const QDate &drawingDate, QString *err,
                                 const QString &srcName)
{
    if (!isServer()) return RemoteApiClient::instance().addDrawing(productId, srcFile, dtype, drawingDate, err);
    Product p = productById(productId);
    if (p.id < 0) {
        if (err) *err = QStringLiteral("产品不存在");
        return false;
    }
    // 内容去重：同一类型下已有内容完全相同的图纸（重复粘贴/重选同一文件再保存），
    // 不新增记录，只刷新该记录的日期/类型
    const QByteArray srcHash = fileMd5(srcFile);
    if (!srcHash.isEmpty()) {
        const QList<Drawing> olds = drawingsOf(productId, dtype);
        for (const Drawing &d : olds) {
            if (!QFile::exists(d.filePath) || fileMd5(d.filePath) != srcHash)
                continue;
            QSqlQuery u(m_db);
            u.prepare(QStringLiteral("UPDATE drawing SET dtype=?, drawing_date=? WHERE id=?"));
            u.addBindValue(dtype);
            u.addBindValue(drawingDate.isValid() ? drawingDate.toString(Qt::ISODate) : QString());
            u.addBindValue(d.id);
            u.exec();
            return true;
        }
    }
    QFileInfo fi(srcFile);
    const QString suffix = fi.suffix().toLower();
    // 存储目录：<图纸根目录>/<分类>/<名称 型号>/；文件按各自原名归档（重名追加 _2、_3…）
    const QString dirPath = QStringLiteral("%1/%2/%3")
                                .arg(m_storageRoot, p.category, drawingLeaf(p.name, p.model));
    QDir().mkpath(dirPath);
    // 未显式传原名时取源文件自己的文件名：PC 本机拖入/选择/批量导入都是原始文件
    const QString origin = srcName.isEmpty() ? QFileInfo(srcFile).fileName() : srcName;
    const QString dstPath = buildDrawingPath(dirPath, p.name, p.model, suffix, dtype, origin);
    if (!QFile::copy(srcFile, dstPath)) {
        if (err) *err = QStringLiteral("文件拷贝失败");
        return false;
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "INSERT INTO drawing(product_id,dtype,format,file_path,drawing_date,created_at)"
        " VALUES(?,?,?,?,?,?)"));
    q.addBindValue(productId);
    q.addBindValue(dtype);
    q.addBindValue(suffix);
    q.addBindValue(dstPath);
    q.addBindValue(drawingDate.isValid() ? drawingDate.toString(Qt::ISODate) : QString());
    q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    QJsonArray rows;
    rows.append(opRow(QStringLiteral("图纸文件"), QStringLiteral("（无）"), QFileInfo(dstPath).fileName()));
    rows.append(opRow(QStringLiteral("图纸类型"), QStringLiteral("（无）"),
                      dtype == TypeCountersign ? QStringLiteral("会签图") : QStringLiteral("下发图")));
    rows.append(opRow(QStringLiteral("图纸时间"), QStringLiteral("（无）"),
                      drawingDate.isValid() ? drawingDate.toString(Qt::ISODate) : QStringLiteral("-")));
    addOpLog(QStringLiteral("新增图纸"), p.model, p.name, opRowsJson(rows));
    return true;
}

bool DatabaseManager::updateDrawingMeta(int drawingId, int dtype, const QDate &drawingDate,
                                        QString *err)
{
    if (!isServer()) return RemoteApiClient::instance().updateDrawingMeta(drawingId, dtype, drawingDate, err);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE drawing SET dtype=?, drawing_date=? WHERE id=?"));
    q.addBindValue(dtype);
    q.addBindValue(drawingDate.isValid() ? drawingDate.toString(Qt::ISODate) : QString());
    q.addBindValue(drawingId);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    return true;
}

// 删除单张误录图纸：先删记录，再删归档文件；客户端由服务器代删，本机只清预览缓存。
// 与 deleteProducts 的区别是只作用于 drawing 表的一行，产品及其它图纸保持不变。
bool DatabaseManager::deleteDrawing(int drawingId, QString *err)
{
    if (!isServer()) return RemoteApiClient::instance().deleteDrawing(drawingId, err);
    const Drawing d = drawingById(drawingId);
    if (d.id < 0) {
        if (err) *err = QStringLiteral("图纸记录不存在或已被删除");
        return false;
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("DELETE FROM drawing WHERE id=?"));
    q.addBindValue(drawingId);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    if (!d.filePath.isEmpty())
        QFile::remove(d.filePath);
    const Product p = productById(d.productId);
    QJsonArray rows;
    rows.append(opRow(QStringLiteral("图纸文件"), QFileInfo(d.filePath).fileName(),
                      QStringLiteral("（已删除）")));
    addOpLog(QStringLiteral("删除图纸"), p.model, p.name, opRowsJson(rows));
    return true;
}

// 清理历史重复图纸：同一产品、同一类型、文件内容完全相同的记录只保留最早一条，
// 其余删除记录及多余文件（文件路径相同则只删记录）
void DatabaseManager::dedupeDrawings()
{
    QSqlQuery pq(m_db);
    pq.exec(QStringLiteral("SELECT DISTINCT product_id FROM drawing"));
    QList<int> pids;
    while (pq.next()) pids << pq.value(0).toInt();

    QSqlQuery del(m_db);
    del.prepare(QStringLiteral("DELETE FROM drawing WHERE id=?"));
    for (const int pid : pids) {
        QList<Drawing> ds = drawingsOf(pid);
        std::sort(ds.begin(), ds.end(),
                  [](const Drawing &a, const Drawing &b) { return a.id < b.id; });
        for (int i = 1; i < ds.size(); ++i) {
            if (!QFile::exists(ds[i].filePath)) continue;
            for (int j = 0; j < i; ++j) {
                if (ds[j].dtype != ds[i].dtype || !QFile::exists(ds[j].filePath)) continue;
                if (QFileInfo(ds[j].filePath).size() != QFileInfo(ds[i].filePath).size()) continue;
                if (fileMd5(ds[j].filePath) != fileMd5(ds[i].filePath)) continue;
                del.addBindValue(ds[i].id);
                if (!del.exec())
                    qWarning() << "删除重复图纸记录失败:" << del.lastError().text();
                del.finish();
                if (ds[i].filePath.compare(ds[j].filePath, Qt::CaseInsensitive) != 0)
                    QFile::remove(ds[i].filePath); // 指向同一文件时保留文件本体
                qInfo() << "已清理重复图纸记录 id=" << ds[i].id << ds[i].filePath;
                break;
            }
        }
    }
}

// 清理“文件已不存在”的孤儿图纸记录：例如在资源管理器里手动删掉了重复/多余的图片，
// 或重命名迁移中断导致路径失效。这些记录若不清掉，会出现在列表和手机同步清单里
// （手机端表现为“图片未下载或文件缺失”的幽灵条目）。
// 仅当存储根目录确实存在时才执行，避免磁盘未挂载/离线时误删全部记录。
void DatabaseManager::pruneMissingDrawings()
{
    if (!QFileInfo::exists(m_storageRoot)) {
        qWarning() << "存储根目录不可用，跳过孤儿图纸清理:" << m_storageRoot;
        return;
    }
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral("SELECT id,file_path FROM drawing")))
        return;
    QList<int> stale;
    while (q.next()) {
        const QString path = q.value(1).toString();
        if (path.isEmpty() || !QFileInfo::exists(path))
            stale << q.value(0).toInt();
    }
    if (stale.isEmpty())
        return;
    QSqlQuery del(m_db);
    del.prepare(QStringLiteral("DELETE FROM drawing WHERE id=?"));
    for (const int id : stale) {
        del.addBindValue(id);
        if (del.exec()) qInfo() << "已清理孤儿图纸记录 id=" << id;
        else qWarning() << "清理孤儿图纸失败:" << del.lastError().text();
        del.finish();
    }
}

// 存量图纸归档目录修正：把历史文件（含旧「分类/型号」结构）移动到
// <根>/<分类>/<名称 型号>/ 下，文件名保持不变，并回写 file_path 与 created_at。
// 幂等：第一次移动后 cur == target，之后启动直接跳过，不会反复重命名。
void DatabaseManager::renameDrawingsByNameModel()
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT d.id,d.file_path,d.dtype,p.category,p.name,p.model FROM drawing d"
        " JOIN product p ON p.id=d.product_id ORDER BY d.id"));
    if (!q.exec()) return;

    struct Item { int id; QString path; int dtype; QString dir; QString name; QString model; };
    QList<Item> items;
    while (q.next()) {
        const QString category = q.value(3).toString();
        const QString name = q.value(4).toString();
        const QString model = q.value(5).toString();
        items.append({q.value(0).toInt(), q.value(1).toString(), q.value(2).toInt(),
                      QStringLiteral("%1/%2/%3").arg(m_storageRoot, category,
                                                    drawingLeaf(name, model)),
                      name, model});
    }

    QSqlQuery u(m_db);
    u.prepare(QStringLiteral(
        "UPDATE drawing SET file_path=?, created_at=? WHERE id=?"));
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    for (const Item &it : items) {
        if (it.path.isEmpty() || !QFile::exists(it.path)) continue; // 文件已丢失，跳过
        QDir().mkpath(it.dir);
        // 只修正目录（分类/名称 型号），文件名原样保留：
        // 下发/会签图纸文件名里的时间戳是区分同产品多张图纸的依据，
        // 绝不能用「当前时间」重算目标名，否则每次启动目标都不同、会反复重命名。
        const QString target = QDir(it.dir).filePath(QFileInfo(it.path).fileName());
        const QString cur = QFileInfo(it.path).absoluteFilePath();
        if (cur.compare(target, Qt::CaseInsensitive) == 0) continue; // 已归档到规范目录
        if (QFile::exists(target)) continue;                         // 目标已有同名文件，保持原样
        QFile f(it.path);
        if (!f.rename(target)) {
            qWarning() << "图纸重命名失败:" << it.path << "->" << target
                       << "原因:" << f.errorString();
            continue;
        }
        u.addBindValue(target);
        u.addBindValue(now);          // 刷新 created_at，触发手机端按新路径重新同步
        u.addBindValue(it.id);
        if (!u.exec()) qWarning() << "图纸路径回写失败:" << u.lastError().text();
        u.finish();
    }
}

bool DatabaseManager::verifyUser(const QString &name, const QString &password) const
{
    if (!isServer()) return RemoteApiClient::instance().verifyUser(name, password);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT COUNT(*) FROM user WHERE username=? AND password=?"));
    q.addBindValue(name);
    q.addBindValue(password);
    q.exec();
    return q.next() && q.value(0).toInt() > 0;
}

// 验证并返回角色（admin / editor），失败返回空串
QString DatabaseManager::userRole(const QString &name, const QString &password) const
{
    if (!isServer()) return RemoteApiClient::instance().login(name, password);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT role FROM user WHERE username=? AND password=?"));
    q.addBindValue(name);
    q.addBindValue(password);
    if (q.exec() && q.next())
        return q.value(0).toString();
    return QString();
}

// ---------- 字段配置管理 ----------
bool DatabaseManager::addFieldConfig(const QString &category, const QString &key,
                                     const QString &label, QString *err)
{
    if (!isServer()) return RemoteApiClient::instance().addFieldConfig(category, key, label, err);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "INSERT INTO field_config(category,field_key,field_label,sort) VALUES(?,?,?,"
        "(SELECT IFNULL(MAX(sort),0)+1 FROM field_config WHERE category=?))"));
    q.addBindValue(category);
    q.addBindValue(key);
    q.addBindValue(label);
    q.addBindValue(category);
    if (!q.exec()) {
        if (err) *err = q.lastError().text();
        return false;
    }
    return true;
}

bool DatabaseManager::deleteFieldConfig(int id)
{
    if (!isServer()) return RemoteApiClient::instance().deleteFieldConfig(id);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("DELETE FROM field_config WHERE id=?"));
    q.addBindValue(id);
    return q.exec() && q.numRowsAffected() > 0;
}

// ---------- 账号管理 ----------
QList<QPair<int, QString>> DatabaseManager::listUsers() const
{
    if (!isServer()) return RemoteApiClient::instance().listUsers();
    QList<QPair<int, QString>> list;
    QSqlQuery q(m_db);
    q.exec(QStringLiteral("SELECT id,username FROM user ORDER BY id"));
    while (q.next())
        list.append({q.value(0).toInt(), q.value(1).toString()});
    return list;
}

bool DatabaseManager::addUser(const QString &name, const QString &password, QString *err)
{
    if (!isServer()) return RemoteApiClient::instance().addUser(name, password, err);
    if (name.trimmed().isEmpty() || password.isEmpty()) {
        if (err) *err = QStringLiteral("用户名和密码不能为空");
        return false;
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("INSERT INTO user(username,password,role) VALUES(?,?,'editor')"));
    q.addBindValue(name.trimmed());
    q.addBindValue(password);
    if (!q.exec()) {
        if (err) *err = QStringLiteral("添加失败（用户名可能已存在）：%1").arg(q.lastError().text());
        return false;
    }
    return true;
}

bool DatabaseManager::deleteUser(int id, QString *err)
{
    if (!isServer()) return RemoteApiClient::instance().deleteUser(id, err);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT username FROM user WHERE id=?"));
    q.addBindValue(id);
    if (q.exec() && q.next() && q.value(0).toString() == QStringLiteral("admin")) {
        if (err) *err = QStringLiteral("admin 账号不可删除");
        return false;
    }
    QSqlQuery d(m_db);
    d.prepare(QStringLiteral("DELETE FROM user WHERE id=?"));
    d.addBindValue(id);
    if (!d.exec() || d.numRowsAffected() == 0) {
        if (err) *err = d.lastError().text();
        return false;
    }
    return true;
}

bool DatabaseManager::changeUserPassword(int id, const QString &newPassword, QString *err)
{
    if (!isServer()) return RemoteApiClient::instance().changeUserPassword(id, newPassword, err);
    if (newPassword.isEmpty()) {
        if (err) *err = QStringLiteral("密码不能为空");
        return false;
    }
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE user SET password=? WHERE id=?"));
    q.addBindValue(newPassword);
    q.addBindValue(id);
    if (!q.exec() || q.numRowsAffected() == 0) {
        if (err) *err = q.lastError().text();
        return false;
    }
    return true;
}

// ---------- 产品删除 / 更改记录管理 ----------
bool DatabaseManager::deleteProducts(const QList<int> &ids, QString *err)
{
    if (!isServer()) return RemoteApiClient::instance().deleteProducts(ids, err);
    if (ids.isEmpty()) return true;
    m_db.transaction();
    QList<Product> removed;
    for (int id : ids) {
        removed << productById(id); // 删除前留一份，供操作日志显示
        // 删除归档的图纸文件
        QSqlQuery dq(m_db);
        dq.prepare(QStringLiteral("SELECT file_path FROM drawing WHERE product_id=?"));
        dq.addBindValue(id);
        if (dq.exec())
            while (dq.next()) {
                const QString fp = dq.value(0).toString();
                if (!fp.isEmpty()) QFile::remove(fp);
            }
        const QStringList tables = {QStringLiteral("product_ext"), QStringLiteral("drawing"),
                                    QStringLiteral("change_log"), QStringLiteral("product")};
        for (const QString &t : tables) {
            QSqlQuery q(m_db);
            q.prepare(QStringLiteral("DELETE FROM %1 WHERE %2").arg(
                t, t == QStringLiteral("product") ? QStringLiteral("id=?")
                                                  : QStringLiteral("product_id=?")));
            q.addBindValue(id);
            if (!q.exec()) {
                m_db.rollback();
                if (err) *err = q.lastError().text();
                return false;
            }
        }
    }
    m_db.commit();
    for (const Product &old : removed) {
        if (old.id < 0) continue;
        QJsonArray rows;
        rows.append(opRow(QStringLiteral("产品记录"), QStringLiteral("存在"), QStringLiteral("（已删除）")));
        rows.append(opRow(QStringLiteral("分类"), old.category, QStringLiteral("（已删除）")));
        rows.append(opRow(QStringLiteral("物料编码"), old.materialCode, QStringLiteral("（已删除）")));
        rows.append(opRow(QStringLiteral("名称"), old.name, QStringLiteral("（已删除）")));
        addOpLog(QStringLiteral("删除产品"), old.model, old.name, opRowsJson(rows));
    }
    return true;
}

bool DatabaseManager::updateChangeLog(int id, const QString &content, QString *err)
{
    if (!isServer()) return RemoteApiClient::instance().updateChangeLog(id, content, err);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE change_log SET content=? WHERE id=?"));
    q.addBindValue(content);
    q.addBindValue(id);
    if (!q.exec() || q.numRowsAffected() == 0) {
        if (err) *err = q.lastError().text();
        return false;
    }
    return true;
}

bool DatabaseManager::deleteChangeLog(int id)
{
    if (!isServer()) return RemoteApiClient::instance().deleteChangeLog(id);
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("DELETE FROM change_log WHERE id=?"));
    q.addBindValue(id);
    return q.exec() && q.numRowsAffected() > 0;
}

