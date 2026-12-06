#include "remoteapiclient.h"
#include "db/databasemanager.h"

#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QUrl>
#include <QEventLoop>
#include <QTimer>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonParseError>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QStandardPaths>
#include <QDateTime>

RemoteApiClient &RemoteApiClient::instance()
{
    static RemoteApiClient inst;
    return inst;
}

RemoteApiClient::RemoteApiClient(QObject *parent) : QObject(parent)
{
    m_nam = new QNetworkAccessManager(this);
}

void RemoteApiClient::configure(const QString &host, int port)
{
    m_host = host.trimmed();
    m_port = port > 0 ? port : 8080;
    m_token.clear();
    m_reachable = false;
    m_lastError.clear();
}

QString RemoteApiClient::baseUrl() const
{
    QString h = m_host.trimmed();
    if (h.startsWith(QLatin1String("http://"))) h = h.mid(7);
    else if (h.startsWith(QLatin1String("https://"))) h = h.mid(8);
    const int slash = h.indexOf(QLatin1Char('/'));
    if (slash >= 0) h.truncate(slash);
    return QStringLiteral("http://%1:%2").arg(h).arg(m_port);
}

// 设置页改了服务器地址/端口后，不必重启也能立刻连到新的服务器主机
void RemoteApiClient::syncEndpoint() const
{
    const QString h = DatabaseManager::serverHost().trimmed();
    const int p = DatabaseManager::serverPort();
    if (h != m_host || p != m_port)
        m_token.clear(); // 换了服务器，原 token 不再有效，需重新登录
    m_host = h;
    m_port = p > 0 ? p : 8080;
}

// ---- 同步 HTTP 基础方法 ----
QJsonObject RemoteApiClient::post(const QString &path, const QJsonObject &payload,
                                 QString *err, int timeoutMs) const
{
    syncEndpoint();
    auto fail = [this, err](const QString &msg) -> QJsonObject {
        m_lastError = msg;
        if (err) *err = msg;
        return QJsonObject();
    };
    if (m_host.trimmed().isEmpty())
        return fail(QStringLiteral("未配置服务器地址，请到「设置 → 本机角色」填写"));

    QNetworkRequest req(QUrl(baseUrl() + path));
    req.setHeader(QNetworkRequest::ContentTypeHeader,
                  QByteArray("application/json; charset=utf-8"));
    QNetworkReply *reply = m_nam->post(req,
        QJsonDocument(payload).toJson(QJsonDocument::Compact));

    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(timeoutMs);
    loop.exec();
    timer.stop();

    if (!reply->isFinished()) {
        reply->abort();
        reply->deleteLater();
        m_reachable = false;
        return fail(QStringLiteral("服务器响应超时：%1").arg(baseUrl()));
    }
    const QByteArray data = reply->readAll();
    const QNetworkReply::NetworkError netErr = reply->error();
    const QString netErrText = reply->errorString();
    reply->deleteLater();
    if (netErr != QNetworkReply::NoError) {
        m_reachable = false;
        return fail(QStringLiteral("无法连接服务器 %1（%2）").arg(baseUrl(), netErrText));
    }

    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        m_reachable = false;
        return fail(QStringLiteral("服务器返回数据格式错误（请确认地址指向服务器主机）"));
    }
    m_reachable = true;
    m_lastError.clear();
    return doc.object();
}

QByteArray RemoteApiClient::get(const QString &path, const QString &query,
                                QString *err, int timeoutMs) const
{
    syncEndpoint();
    if (m_host.trimmed().isEmpty()) {
        m_lastError = QStringLiteral("未配置服务器地址");
        if (err) *err = m_lastError;
        return QByteArray();
    }
    QUrl url(baseUrl() + path);
    url.setQuery(query);
    QNetworkReply *reply = m_nam->get(QNetworkRequest(url));

    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(timeoutMs);
    loop.exec();
    timer.stop();

    if (!reply->isFinished()) {
        reply->abort();
        reply->deleteLater();
        m_lastError = QStringLiteral("图纸下载超时");
        if (err) *err = m_lastError;
        return QByteArray();
    }
    const QByteArray data = reply->readAll();
    const QNetworkReply::NetworkError netErr = reply->error();
    const QString netErrText = reply->errorString();
    reply->deleteLater();
    if (netErr != QNetworkReply::NoError || data.isEmpty()) {
        m_lastError = QStringLiteral("图纸下载失败：%1").arg(netErrText);
        if (err) *err = m_lastError;
        return QByteArray();
    }
    return data;
}

QJsonObject RemoteApiClient::readAction(const QString &action,
                                        const QJsonObject &args, QString *err) const
{
    QJsonObject payload = args;
    payload[QStringLiteral("action")] = action;
    // 标记来源：PC 客户端请求。服务端据此把「客户端连接」和「网页端连接」分开统计，
    // 否则浏览器打开网页端也会被记成客户端连接。
    payload[QStringLiteral("_pc")] = 1;
    const QJsonObject res = post(QStringLiteral("/api/data"), payload, err, 8000);
    if (res.isEmpty()) return QJsonObject();
    if (!res.value(QStringLiteral("ok")).toBool()) {
        const QString e = res.value(QStringLiteral("error"))
                              .toString(QStringLiteral("服务器拒绝了查询"));
        m_lastError = e;
        if (err) *err = e;
        return QJsonObject();
    }
    return res;
}

QJsonObject RemoteApiClient::writeAction(const QString &action,
                                         const QJsonObject &args, QString *err,
                                         int timeoutMs) const
{
    if (m_token.isEmpty()) {
        const QString e = QStringLiteral("登录已失效，请重新登录后再修改数据");
        m_lastError = e;
        if (err) *err = e;
        return QJsonObject();
    }
    QJsonObject payload = args;
    payload[QStringLiteral("action")] = action;
    payload[QStringLiteral("token")] = m_token;
    const QJsonObject res = post(QStringLiteral("/api/write"), payload, err, timeoutMs);
    if (res.isEmpty()) return QJsonObject();
    if (!res.value(QStringLiteral("ok")).toBool()) {
        const QString e = res.value(QStringLiteral("error"))
                              .toString(QStringLiteral("服务器拒绝了本次修改"));
        m_lastError = e;
        if (err) *err = e;
        if (e.contains(QStringLiteral("登录"))) m_token.clear();
        return QJsonObject();
    }
    return res;
}

bool RemoteApiClient::ping(QString *err)
{
    // 启动时只做一次快速探测：服务器没开机时最多等 3 秒，避免启动卡顿
    QJsonObject payload;
    payload[QStringLiteral("action")] = QStringLiteral("ping");
    payload[QStringLiteral("_pc")] = 1;
    const QJsonObject res = post(QStringLiteral("/api/data"), payload, err, 3000);
    m_reachable = !res.isEmpty() && res.value(QStringLiteral("ok")).toBool()
                  && res.value(QStringLiteral("server")).toBool();
    if (!m_reachable && err && err->isEmpty())
        *err = QStringLiteral("服务器未响应，请确认服务器主机程序已启动、地址与端口正确");
    return m_reachable;
}

QString RemoteApiClient::login(const QString &user, const QString &pwd, QString *err) const
{
    QJsonObject p;
    p[QStringLiteral("user")] = user;
    p[QStringLiteral("pwd")] = pwd;
    const QJsonObject res = post(QStringLiteral("/api/auth/login"), p, err);
    if (res.isEmpty() || !res.value(QStringLiteral("ok")).toBool()) {
        m_token.clear();
        const QString e = res.value(QStringLiteral("error"))
                              .toString(QStringLiteral("无法连接服务器或账号密码错误"));
        m_lastError = e;
        if (err) *err = e;
        return QString();
    }
    m_token = res.value(QStringLiteral("token")).toString();
    return res.value(QStringLiteral("role")).toString();
}

// ---- JSON ↔ 数据模型 ----
QJsonObject RemoteApiClient::productToJson(const Product &p)
{
    QJsonObject o;
    o[QStringLiteral("id")] = p.id;
    o[QStringLiteral("category")] = p.category;
    o[QStringLiteral("material_code")] = p.materialCode;
    o[QStringLiteral("name")] = p.name;
    o[QStringLiteral("model")] = p.model;
    o[QStringLiteral("hw_version")] = p.hwVersion;
    o[QStringLiteral("sw_version")] = p.swVersion;
    o[QStringLiteral("remark")] = p.remark;
    o[QStringLiteral("creator")] = p.creator;
    o[QStringLiteral("created_at")] = p.createdAt.toString(Qt::ISODate);
    o[QStringLiteral("updated_at")] = p.updatedAt.toString(Qt::ISODate);
    o[QStringLiteral("drawing_date")] = p.drawingDate.toString(Qt::ISODate);
    o[QStringLiteral("has_drawing")] = p.hasDrawing;
    QJsonObject ext;
    for (auto it = p.extFields.constBegin(); it != p.extFields.constEnd(); ++it)
        ext[it.key()] = it.value();
    o[QStringLiteral("ext")] = ext;
    return o;
}

Product RemoteApiClient::productFromJson(const QJsonObject &o)
{
    Product p;
    p.id = o.value(QStringLiteral("id")).toInt(-1);
    p.category = o.value(QStringLiteral("category")).toString();
    p.materialCode = o.value(QStringLiteral("material_code")).toString();
    p.name = o.value(QStringLiteral("name")).toString();
    p.model = o.value(QStringLiteral("model")).toString();
    p.hwVersion = o.value(QStringLiteral("hw_version")).toString();
    p.swVersion = o.value(QStringLiteral("sw_version")).toString();
    p.remark = o.value(QStringLiteral("remark")).toString();
    p.creator = o.value(QStringLiteral("creator")).toString();
    p.qty = o.value(QStringLiteral("qty")).toInt();
    p.minQty = o.value(QStringLiteral("min_qty")).toInt();
    p.maxQty = o.value(QStringLiteral("max_qty")).toInt();
    p.createdAt = QDateTime::fromString(o.value(QStringLiteral("created_at")).toString(), Qt::ISODate);
    p.updatedAt = QDateTime::fromString(o.value(QStringLiteral("updated_at")).toString(), Qt::ISODate);
    p.drawingDate = QDate::fromString(o.value(QStringLiteral("drawing_date")).toString(), Qt::ISODate);
    p.hasDrawing = o.value(QStringLiteral("has_drawing")).toBool();
    const QJsonObject ext = o.value(QStringLiteral("ext")).toObject();
    for (auto it = ext.constBegin(); it != ext.constEnd(); ++it)
        p.extFields.insert(it.key(), it.value().toString());
    return p;
}

Drawing RemoteApiClient::drawingFromJson(const QJsonObject &o)
{
    Drawing d;
    d.id = o.value(QStringLiteral("id")).toInt(-1);
    d.productId = o.value(QStringLiteral("product_id")).toInt(-1);
    d.dtype = o.value(QStringLiteral("dtype")).toInt(0);
    d.format = o.value(QStringLiteral("format")).toString();
    d.filePath = o.value(QStringLiteral("file_path")).toString();
    d.drawingDate = QDate::fromString(o.value(QStringLiteral("drawing_date")).toString(), Qt::ISODate);
    d.createdAt = QDateTime::fromString(o.value(QStringLiteral("created_at")).toString(), Qt::ISODate);
    return d;
}

ChangeLog RemoteApiClient::changeLogFromJson(const QJsonObject &o)
{
    ChangeLog c;
    c.id = o.value(QStringLiteral("id")).toInt(-1);
    c.productId = o.value(QStringLiteral("product_id")).toInt(-1);
    c.content = o.value(QStringLiteral("content")).toString();
    c.oper = o.value(QStringLiteral("oper")).toString();
    c.createdAt = QDateTime::fromString(o.value(QStringLiteral("created_at")).toString(), Qt::ISODate);
    return c;
}

QString RemoteApiClient::cacheDirPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
           + QStringLiteral("/drawing_cache");
}

QString RemoteApiClient::cacheDir()
{
    const QString dir = cacheDirPath();
    return QDir().mkpath(dir) ? dir : QString();
}

// 清理本机预览缓存：图纸文件只在服务器主机保存，这里都是临时下载件
int RemoteApiClient::clearDrawingCache(QString *err, qint64 *freedBytes)
{
    if (err) err->clear();
    if (freedBytes) *freedBytes = 0;

    QDir dir(cacheDirPath());
    if (!dir.exists())
        return 0; // 还没产生缓存

    int removed = 0;
    qint64 bytes = 0;
    const QFileInfoList files = dir.entryInfoList(QDir::Files | QDir::Hidden | QDir::System);
    for (const QFileInfo &fi : files) {
        bytes += fi.size();
        if (QFile::remove(fi.absoluteFilePath()))
            ++removed;
    }
    // 残留子目录一并清掉（正常情况下没有）
    const QFileInfoList subDirs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot
                                                    | QDir::Hidden);
    for (const QFileInfo &fi : subDirs)
        QDir(fi.absoluteFilePath()).removeRecursively();

    if (freedBytes) *freedBytes = bytes;
    if (err && removed < files.size())
        *err = QStringLiteral("有 %1 个文件正被占用，关闭外部查看器后再试")
                   .arg(files.size() - removed);
    return removed;
}

// 图纸文件只保存在服务器主机，客户端按需下载到本机缓存供预览/打开
QString RemoteApiClient::ensureDrawingCached(const Drawing &d) const
{
    if (d.id < 0) return QString();
    const QString dir = cacheDir();
    if (dir.isEmpty()) return QString();
    const QString suffix = d.format.isEmpty() ? QStringLiteral("bin") : d.format;
    const QString path = QStringLiteral("%1/d%2_%3.%4")
        .arg(dir).arg(d.id)
        .arg(d.createdAt.isValid() ? d.createdAt.toMSecsSinceEpoch() : 0)
        .arg(suffix);
    if (QFileInfo::exists(path) && QFileInfo(path).size() > 0) return path;

    QString err;
    const QByteArray bytes = get(QStringLiteral("/drawing"),
                                 QStringLiteral("id=%1").arg(d.id), &err, 30000);
    if (bytes.isEmpty()) return QString();
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return QString();
    f.write(bytes);
    f.close();
    return path;
}

// ---- 只读 ----
QList<FieldConfig> RemoteApiClient::fieldConfigs(const QString &category) const
{
    QJsonObject args;
    args[QStringLiteral("category")] = category;
    const QJsonObject res = readAction(QStringLiteral("field_configs"), args, nullptr);
    QList<FieldConfig> list;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray()) {
        const QJsonObject o = v.toObject();
        FieldConfig f;
        f.id = o.value(QStringLiteral("id")).toInt(-1);
        f.category = o.value(QStringLiteral("category")).toString();
        f.fieldKey = o.value(QStringLiteral("field_key")).toString();
        f.fieldLabel = o.value(QStringLiteral("field_label")).toString();
        f.sort = o.value(QStringLiteral("sort")).toInt();
        f.enabled = o.value(QStringLiteral("enabled")).toBool(true);
        list << f;
    }
    return list;
}

QList<OpLog> RemoteApiClient::opLogs(const QDateTime &since, const QString &keyword, int limit) const
{
    QJsonObject args;
    args[QStringLiteral("since")] = since.toString(Qt::ISODate);
    args[QStringLiteral("kw")] = keyword;
    args[QStringLiteral("limit")] = limit;
    const QJsonObject res = readAction(QStringLiteral("list_op_logs"), args, nullptr);
    QList<OpLog> list;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray()) {
        const QJsonObject o = v.toObject();
        OpLog l;
        l.id = o.value(QStringLiteral("id")).toInt(-1);
        l.oper = o.value(QStringLiteral("oper")).toString();
        l.action = o.value(QStringLiteral("action")).toString();
        l.model = o.value(QStringLiteral("model")).toString();
        l.name = o.value(QStringLiteral("name")).toString();
        l.detail = o.value(QStringLiteral("detail")).toString();
        l.createdAt = QDateTime::fromString(
            o.value(QStringLiteral("created_at")).toString(), Qt::ISODate);
        list << l;
    }
    return list;
}

QList<Product> RemoteApiClient::searchProducts(const QString &category,
                                               const QString &keyword, int drawingType) const
{
    QJsonObject args;
    args[QStringLiteral("category")] = category;
    args[QStringLiteral("kw")] = keyword;
    args[QStringLiteral("dtype")] = drawingType;
    const QJsonObject res = readAction(QStringLiteral("search_products"), args, nullptr);
    QList<Product> list;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        list << productFromJson(v.toObject());
    return list;
}

Product RemoteApiClient::productById(int id) const
{
    QJsonObject args;
    args[QStringLiteral("id")] = id;
    const QJsonObject res = readAction(QStringLiteral("product_by_id"), args, nullptr);
    if (res.isEmpty()) return Product();
    return productFromJson(res.value(QStringLiteral("item")).toObject());
}

int RemoteApiClient::productIdByModel(const QString &model) const
{
    QJsonObject args;
    args[QStringLiteral("model")] = model;
    const QJsonObject res = readAction(QStringLiteral("product_id_by_model"), args, nullptr);
    return res.isEmpty() ? -1 : res.value(QStringLiteral("id")).toInt(-1);
}

int RemoteApiClient::productIdByCategoryModel(const QString &category,
                                              const QString &model) const
{
    QJsonObject args;
    args[QStringLiteral("category")] = category;
    args[QStringLiteral("model")] = model;
    const QJsonObject res = readAction(QStringLiteral("product_id_by_category_model"), args, nullptr);
    return res.isEmpty() ? -1 : res.value(QStringLiteral("id")).toInt(-1);
}

QList<Drawing> RemoteApiClient::drawingsOf(int productId, int drawingType) const
{
    QJsonObject args;
    args[QStringLiteral("product_id")] = productId;
    args[QStringLiteral("dtype")] = drawingType;
    const QJsonObject res = readAction(QStringLiteral("drawings_of"), args, nullptr);
    QList<Drawing> list;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray()) {
        Drawing d = drawingFromJson(v.toObject());
        d.filePath = ensureDrawingCached(d); // 换成本机缓存路径，预览/双击打开照常可用
        list << d;
    }
    return list;
}

Drawing RemoteApiClient::drawingById(int id) const
{
    QJsonObject args;
    args[QStringLiteral("id")] = id;
    const QJsonObject res = readAction(QStringLiteral("drawing_by_id"), args, nullptr);
    if (res.isEmpty()) return Drawing();
    Drawing d = drawingFromJson(res.value(QStringLiteral("item")).toObject());
    if (d.id >= 0) d.filePath = ensureDrawingCached(d);
    return d;
}

QList<ChangeLog> RemoteApiClient::changeLogsOf(int productId) const
{
    QJsonObject args;
    args[QStringLiteral("product_id")] = productId;
    const QJsonObject res = readAction(QStringLiteral("change_logs_of"), args, nullptr);
    QList<ChangeLog> list;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        list << changeLogFromJson(v.toObject());
    return list;
}

QList<QPair<int, QString>> RemoteApiClient::listUsers() const
{
    const QJsonObject res = readAction(QStringLiteral("list_users"), QJsonObject(), nullptr);
    QList<QPair<int, QString>> list;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray()) {
        const QJsonObject o = v.toObject();
        list.append({o.value(QStringLiteral("id")).toInt(-1),
                     o.value(QStringLiteral("name")).toString()});
    }
    return list;
}

bool RemoteApiClient::verifyUser(const QString &name, const QString &password) const
{
    return !login(name, password).isEmpty();
}

// ---- 写入 ----
int RemoteApiClient::saveProduct(Product &p, const QString &changeNote, QString *err,
                                 bool keepExistingOnEmpty)
{
    QJsonObject args;
    args[QStringLiteral("product")] = productToJson(p);
    args[QStringLiteral("change_note")] = changeNote;
    args[QStringLiteral("keep_existing_on_empty")] = keepExistingOnEmpty;
    const QJsonObject res = writeAction(QStringLiteral("save_product"), args, err);
    if (res.isEmpty()) return -1;
    const int id = res.value(QStringLiteral("id")).toInt(-1);
    p.id = id;
    return id;
}

bool RemoteApiClient::deleteProducts(const QList<int> &ids, QString *err)
{
    QJsonArray arr;
    for (int id : ids) arr.append(id);
    QJsonObject args;
    args[QStringLiteral("ids")] = arr;
    return !writeAction(QStringLiteral("delete_products"), args, err).isEmpty();
}

bool RemoteApiClient::updateMaterialCode(int productId, const QString &code, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("id")] = productId;
    args[QStringLiteral("code")] = code;
    return !writeAction(QStringLiteral("update_material_code"), args, err).isEmpty();
}

bool RemoteApiClient::updateQuantities(int productId, int qty, int minQty, int maxQty,
                                       QString *err, bool logOp)
{
    QJsonObject args;
    args[QStringLiteral("id")] = productId;
    args[QStringLiteral("qty")] = qty;
    args[QStringLiteral("min_qty")] = minQty;
    args[QStringLiteral("max_qty")] = maxQty;
    args[QStringLiteral("log_op")] = logOp;
    return !writeAction(QStringLiteral("update_quantities"), args, err).isEmpty();
}

bool RemoteApiClient::addQtyLog(int productId, int qty, const QDate &date, QString *err,
                                bool logOp)
{
    QJsonObject args;
    args[QStringLiteral("id")] = productId;
    args[QStringLiteral("qty")] = qty;
    args[QStringLiteral("date")] = date.toString(Qt::ISODate);
    args[QStringLiteral("log_op")] = logOp;
    return !writeAction(QStringLiteral("add_qty_log"), args, err).isEmpty();
}

bool RemoteApiClient::addBatchQtyOpLog(const QDate &date, int qtyCount, int zeroCount,
                                       QString *err)
{
    QJsonObject args;
    args[QStringLiteral("date")] = date.toString(Qt::ISODate);
    args[QStringLiteral("qty_count")] = qtyCount;
    args[QStringLiteral("zero_count")] = zeroCount;
    return !writeAction(QStringLiteral("add_batch_qty_log"), args, err).isEmpty();
}

QList<QtyLog> RemoteApiClient::qtyLogsOf(int productId, QString *err) const
{
    QJsonObject args;
    args[QStringLiteral("product_id")] = productId;
    const QJsonObject res = readAction(QStringLiteral("list_qty_logs"), args, err);
    QList<QtyLog> list;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray()) {
        const QJsonObject o = v.toObject();
        QtyLog l;
        l.id = o.value(QStringLiteral("id")).toInt(-1);
        l.productId = o.value(QStringLiteral("product_id")).toInt(-1);
        l.qty = o.value(QStringLiteral("qty")).toInt();
        l.recordDate = QDate::fromString(o.value(QStringLiteral("record_date")).toString(), Qt::ISODate);
        l.createdAt = QDateTime::fromString(o.value(QStringLiteral("created_at")).toString(), Qt::ISODate);
        list << l;
    }
    return list;
}

bool RemoteApiClient::updateQtyLog(int logId, int qty, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("id")] = logId;
    args[QStringLiteral("qty")] = qty;
    return !writeAction(QStringLiteral("update_qty_log"), args, err).isEmpty();
}

bool RemoteApiClient::deleteQtyLog(int logId, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("id")] = logId;
    return !writeAction(QStringLiteral("delete_qty_log"), args, err).isEmpty();
}

int RemoteApiClient::qtyLogForDate(int productId, const QDate &date) const
{
    QJsonObject args;
    args[QStringLiteral("product_id")] = productId;
    args[QStringLiteral("date")] = date.toString(Qt::ISODate);
    const QJsonObject res = readAction(QStringLiteral("qty_log_for_date"), args, nullptr);
    if (res.isEmpty())
        return -1;
    return res.value(QStringLiteral("qty")).toInt(-1);
}

bool RemoteApiClient::setBatchQtyDate(const QDate &date, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("date")] = date.toString(Qt::ISODate);
    return !writeAction(QStringLiteral("set_batch_qty_date"), args, err).isEmpty();
}

QList<Product> RemoteApiClient::qtyProductsMissingForDate(const QDate &date,
                                                          const QList<int> &presentIds) const
{
    QJsonObject args;
    args[QStringLiteral("date")] = date.toString(Qt::ISODate);
    QJsonArray ids;
    for (int id : presentIds) ids.append(id);
    args[QStringLiteral("present_ids")] = ids;
    const QJsonObject res = readAction(QStringLiteral("list_missing_qty_products"), args, nullptr);
    QList<Product> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray()) {
        const QJsonObject o = v.toObject();
        Product p;
        p.id = o.value(QStringLiteral("id")).toInt(-1);
        p.category = o.value(QStringLiteral("category")).toString();
        p.materialCode = o.value(QStringLiteral("material_code")).toString();
        p.name = o.value(QStringLiteral("name")).toString();
        p.model = o.value(QStringLiteral("model")).toString();
        p.qty = o.value(QStringLiteral("qty")).toInt();
        p.minQty = o.value(QStringLiteral("min_qty")).toInt();
        p.maxQty = o.value(QStringLiteral("max_qty")).toInt();
        out.append(p);
    }
    return out;
}

QJsonArray RemoteApiClient::techQuery(const QString &kind, const QJsonObject &args,
                                      QString *err) const
{
    QJsonObject request;
    request[QStringLiteral("kind")] = kind;
    request[QStringLiteral("args")] = args;
    const QJsonObject res = readAction(QStringLiteral("tech_query"), request, err);
    return res.value(QStringLiteral("items")).toArray();
}

bool RemoteApiClient::techWrite(const QString &kind, const QJsonObject &args, QString *err)
{
    QJsonObject request;
    request[QStringLiteral("kind")] = kind;
    request[QStringLiteral("args")] = args;
    return !writeAction(QStringLiteral("tech_write"), request, err).isEmpty();
}

bool RemoteApiClient::addDrawing(int productId, const QString &srcFile, int dtype,
                                 const QDate &drawingDate, QString *err)
{
    QFile f(srcFile);
    if (!f.open(QIODevice::ReadOnly)) {
        const QString e = QStringLiteral("无法读取图纸文件：%1").arg(srcFile);
        if (err) *err = e;
        return false;
    }
    const QByteArray bytes = f.readAll();
    f.close();
    if (bytes.isEmpty()) {
        if (err) *err = QStringLiteral("图纸文件为空");
        return false;
    }
    QJsonObject args;
    args[QStringLiteral("product_id")] = productId;
    args[QStringLiteral("dtype")] = dtype;
    args[QStringLiteral("drawing_date")] =
        drawingDate.isValid() ? drawingDate.toString(Qt::ISODate) : QString();
    args[QStringLiteral("filename")] = QFileInfo(srcFile).fileName();
    args[QStringLiteral("data")] = QString::fromLatin1(bytes.toBase64());
    return !writeAction(QStringLiteral("add_drawing"), args, err, 60000).isEmpty();
}

bool RemoteApiClient::updateDrawingMeta(int drawingId, int dtype,
                                        const QDate &drawingDate, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("id")] = drawingId;
    args[QStringLiteral("dtype")] = dtype;
    args[QStringLiteral("drawing_date")] =
        drawingDate.isValid() ? drawingDate.toString(Qt::ISODate) : QString();
    return !writeAction(QStringLiteral("update_drawing_meta"), args, err).isEmpty();
}

bool RemoteApiClient::deleteDrawing(int drawingId, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("id")] = drawingId;
    const bool ok = !writeAction(QStringLiteral("delete_drawing"), args, err).isEmpty();
    if (ok) {
        // 服务器上的归档文件已删除，顺手清掉本机这张图纸的预览缓存副本
        QDir dir(cacheDirPath());
        if (dir.exists()) {
            const QStringList hits = dir.entryList(
                QStringList{QStringLiteral("d%1_*").arg(drawingId)}, QDir::Files);
            for (const QString &f : hits)
                QFile::remove(dir.filePath(f));
        }
    }
    return ok;
}

bool RemoteApiClient::updateChangeLog(int id, const QString &content, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("id")] = id;
    args[QStringLiteral("content")] = content;
    return !writeAction(QStringLiteral("update_change_log"), args, err).isEmpty();
}

bool RemoteApiClient::deleteChangeLog(int id)
{
    QJsonObject args;
    args[QStringLiteral("id")] = id;
    return !writeAction(QStringLiteral("delete_change_log"), args, nullptr).isEmpty();
}

bool RemoteApiClient::addFieldConfig(const QString &category, const QString &key,
                                     const QString &label, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("category")] = category;
    args[QStringLiteral("key")] = key;
    args[QStringLiteral("label")] = label;
    return !writeAction(QStringLiteral("add_field_config"), args, err).isEmpty();
}

bool RemoteApiClient::deleteFieldConfig(int id)
{
    QJsonObject args;
    args[QStringLiteral("id")] = id;
    return !writeAction(QStringLiteral("delete_field_config"), args, nullptr).isEmpty();
}

bool RemoteApiClient::addUser(const QString &name, const QString &password, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("name")] = name;
    args[QStringLiteral("password")] = password;
    return !writeAction(QStringLiteral("add_user"), args, err).isEmpty();
}

bool RemoteApiClient::deleteUser(int id, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("id")] = id;
    return !writeAction(QStringLiteral("delete_user"), args, err).isEmpty();
}

bool RemoteApiClient::changeUserPassword(int id, const QString &newPassword, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("id")] = id;
    args[QStringLiteral("password")] = newPassword;
    return !writeAction(QStringLiteral("change_user_password"), args, err).isEmpty();
}

// ==================== ERP 库存档案 ====================
QList<StockBatch> RemoteApiClient::stockBatches(QString *err) const
{
    const QJsonObject res = readAction(QStringLiteral("list_stock_batches"),
                                       QJsonObject(), err);
    QList<StockBatch> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray()) {
        const QJsonObject o = v.toObject();
        StockBatch b;
        b.key = o.value(QStringLiteral("key")).toString();
        b.fileName = o.value(QStringLiteral("file_name")).toString();
        b.label = o.value(QStringLiteral("label")).toString();
        b.rows = o.value(QStringLiteral("rows")).toInt();
        b.importedAt = o.value(QStringLiteral("imported_at")).toString();
        out.append(b);
    }
    return out;
}

QList<QStringList> RemoteApiClient::stockSearch(const QString &batchKey,
                                                const QString &keyword, int limit,
                                                int *total, QString *err) const
{
    if (total) *total = 0;
    QJsonObject args;
    args[QStringLiteral("batch")] = batchKey;
    args[QStringLiteral("keyword")] = keyword;
    args[QStringLiteral("limit")] = limit;
    const QJsonObject res = readAction(QStringLiteral("search_stock_archive"), args, err);
    if (total) *total = res.value(QStringLiteral("total")).toInt();
    QList<QStringList> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray()) {
        QStringList row;
        for (const QJsonValue &c : v.toArray())
            row.append(c.toString());
        out.append(row);
    }
    return out;
}

bool RemoteApiClient::importStockFile(const QString &srcPath,
                                      const QString &originalName, QString *err)
{
    QFile f(srcPath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (err) *err = QStringLiteral("无法读取表格文件：%1").arg(srcPath);
        return false;
    }
    const QByteArray bytes = f.readAll();
    f.close();
    const QString fileName = QFileInfo(originalName.isEmpty() ? srcPath : originalName).fileName();
    QJsonObject args;
    args[QStringLiteral("data")] = QString::fromLatin1(bytes.toBase64());
    args[QStringLiteral("filename")] = fileName;
    // 表格几 MB，base64 后更大，超时放宽到 120 秒
    return !writeAction(QStringLiteral("import_stock_archive"), args, err, 120000).isEmpty();
}

bool RemoteApiClient::deleteStockBatch(const QString &key, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("key")] = key;
    return !writeAction(QStringLiteral("delete_stock_archive"), args, err).isEmpty();
}

// ==================== 芯片查询 ====================
QStringList RemoteApiClient::chipHardwares(QString *err) const
{
    QJsonObject args;
    args[QStringLiteral("what")] = QStringLiteral("hardwares");
    const QJsonObject res = readAction(QStringLiteral("chip_query"), args, err);
    QStringList out;
    for (const QJsonValue &v : res.value(QStringLiteral("hardwares")).toArray())
        out << v.toString();
    return out;
}

QList<ChipItem> RemoteApiClient::chipModelDict(QString *err) const
{
    QJsonObject args;
    args[QStringLiteral("what")] = QStringLiteral("models");
    const QJsonObject res = readAction(QStringLiteral("chip_query"), args, err);
    QList<ChipItem> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        out.append(ChipItem::fromJson(v.toObject()));
    return out;
}

QList<ChipItem> RemoteApiClient::chipSearch(const QString &mode, const QString &keyword,
                                            int limit, int *total, QString *err) const
{
    if (total) *total = 0;
    QJsonObject args;
    args[QStringLiteral("what")] = QStringLiteral("search");
    args[QStringLiteral("mode")] = mode;
    args[QStringLiteral("keyword")] = keyword;
    args[QStringLiteral("limit")] = limit;
    const QJsonObject res = readAction(QStringLiteral("chip_query"), args, err);
    if (total) *total = res.value(QStringLiteral("total")).toInt();
    QList<ChipItem> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        out.append(ChipItem::fromJson(v.toObject()));
    return out;
}

bool RemoteApiClient::chipSave(ChipItem *item, QString *err)
{
    if (!item)
        return false;
    QJsonObject args = item->toJson();
    args[QStringLiteral("op")] = QStringLiteral("save");
    const QJsonObject res = writeAction(QStringLiteral("chip_write"), args, err);
    if (res.isEmpty())
        return false;
    if (item->id <= 0)
        item->id = res.value(QStringLiteral("id")).toInt();
    return true;
}

bool RemoteApiClient::chipDelete(int id, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("delete");
    args[QStringLiteral("id")] = id;
    return !writeAction(QStringLiteral("chip_write"), args, err).isEmpty();
}

// ==================== 端子机模具台账 ====================
QList<MoldItem> RemoteApiClient::moldSearch(const QString &keyword, const QString &status,
                                            int limit, int *total, QString *err) const
{
    if (total) *total = 0;
    QJsonObject args;
    args[QStringLiteral("keyword")] = keyword;
    args[QStringLiteral("status")] = status;
    args[QStringLiteral("limit")] = limit;
    const QJsonObject res = readAction(QStringLiteral("mold_query"), args, err);
    if (total) *total = res.value(QStringLiteral("total")).toInt();
    QList<MoldItem> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        out.append(MoldItem::fromJson(v.toObject()));
    return out;
}

bool RemoteApiClient::moldSave(MoldItem *item, QString *err)
{
    if (!item)
        return false;
    QJsonObject args = item->toJson();
    args[QStringLiteral("op")] = QStringLiteral("save");
    const QJsonObject res = writeAction(QStringLiteral("mold_write"), args, err);
    if (res.isEmpty())
        return false;
    if (item->id <= 0)
        item->id = res.value(QStringLiteral("id")).toInt();
    return true;
}

bool RemoteApiClient::moldDelete(int id, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("delete");
    args[QStringLiteral("id")] = id;
    return !writeAction(QStringLiteral("mold_write"), args, err).isEmpty();
}

// ==================== 线束下线 ====================
QList<CutBatch> RemoteApiClient::cutBatches(QString *err) const
{
    const QJsonObject res = readAction(QStringLiteral("cut_query"),
        QJsonObject{{QStringLiteral("what"), QStringLiteral("batches")}}, err);
    QList<CutBatch> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        out.append(CutBatch::fromJson(v.toObject()));
    return out;
}

QList<CutPlan> RemoteApiClient::cutPlans(QString *err) const
{
    const QJsonObject res = readAction(QStringLiteral("cut_query"),
        QJsonObject{{QStringLiteral("what"), QStringLiteral("plans")}}, err);
    QList<CutPlan> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        out.append(CutPlan::fromJson(v.toObject()));
    return out;
}

int RemoteApiClient::cutCreatePlan(int harnessId, const QString &planDate, const QString &creator,
                                   QString *err, int quantity)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("create_plan");
    args[QStringLiteral("harnessId")] = harnessId;
    args[QStringLiteral("planDate")] = planDate;
    args[QStringLiteral("creator")] = creator;
    args[QStringLiteral("quantity")] = quantity > 0 ? quantity : 1;
    const QJsonObject res = writeAction(QStringLiteral("cut_write"), args, err);
    if (res.isEmpty()) return -1;
    return res.value(QStringLiteral("id")).toInt(-1);
}

bool RemoteApiClient::cutDeletePlan(int planId, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("delete_plan");
    args[QStringLiteral("planId")] = planId;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}

bool RemoteApiClient::cutSetPlanDispatching(int planId, bool on, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("set_plan_dispatching");
    args[QStringLiteral("planId")] = planId;
    args[QStringLiteral("on")] = on;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}

bool RemoteApiClient::cutSetPlanQuantity(int planId, int quantity, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("set_plan_quantity");
    args[QStringLiteral("planId")] = planId;
    args[QStringLiteral("quantity")] = quantity;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}

bool RemoteApiClient::cutSetPlanGroup(int planId, const QString &group, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("set_plan_group");
    args[QStringLiteral("planId")] = planId;
    args[QStringLiteral("group")] = group;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}

bool RemoteApiClient::cutPromoteTaskGroup(const QString &from, const QString &to, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("promote_task_group");
    args[QStringLiteral("from")] = from;
    args[QStringLiteral("to")] = to;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}

QList<CutWorkloadRow> RemoteApiClient::cutWorkload(const QString &startDate,
                                                   const QString &endDate,
                                                   bool byOperator, QString *err) const
{
    const QJsonObject res = readAction(QStringLiteral("cut_query"),
        QJsonObject{{QStringLiteral("what"), QStringLiteral("workload")},
                    {QStringLiteral("startDate"), startDate},
                    {QStringLiteral("endDate"), endDate},
                    {QStringLiteral("byOperator"), byOperator}}, err);
    QList<CutWorkloadRow> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        out.append(CutWorkloadRow::fromJson(v.toObject()));
    return out;
}

QList<CrimpDrawing> RemoteApiClient::cutCrimpDrawings(const QString &model, QString *err) const
{
    const QJsonObject res = readAction(QStringLiteral("cut_query"),
        QJsonObject{{QStringLiteral("what"), QStringLiteral("crimp_drawings")},
                    {QStringLiteral("model"), model}}, err);
    QList<CrimpDrawing> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        out.append(CrimpDrawing::fromJson(v.toObject()));
    return out;
}

int RemoteApiClient::cutSaveCrimpDrawing(const QString &model, const QString &fileName,
                                         const QByteArray &data, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("crimp_upload");
    args[QStringLiteral("model")] = model;
    args[QStringLiteral("name")] = fileName;
    args[QStringLiteral("data")] = QString::fromLatin1(data.toBase64());
    const QJsonObject res = writeAction(QStringLiteral("cut_write"), args, err);
    if (res.isEmpty()) return -1;
    return res.value(QStringLiteral("id")).toInt(-1);
}

bool RemoteApiClient::cutDeleteCrimpDrawing(int id, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("crimp_delete");
    args[QStringLiteral("id")] = id;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}

bool RemoteApiClient::cutPlanDispatchPreview(QList<CutTask> *tasks, int *fixedCount,
                                             int *balancedCount, QString *err,
                                             const QList<int> &allowedMachineIds,
                                             const QStringList &enabledFields,
                                             bool groupByMaterial,
                                             const QString &group)
{
    QJsonArray mids;
    for (int id : allowedMachineIds) mids.append(id);
    QJsonArray fields;
    for (const QString &f : enabledFields) fields.append(f);
    const QJsonObject res = readAction(QStringLiteral("cut_query"),
        QJsonObject{{QStringLiteral("what"), QStringLiteral("plan_preview_dispatch")},
                    {QStringLiteral("machineIds"), mids},
                    {QStringLiteral("ruleFields"), fields},
                    {QStringLiteral("groupByMaterial"), groupByMaterial},
                    {QStringLiteral("group"), group}}, err);
    if (res.isEmpty()) return false;
    if (fixedCount) *fixedCount = res.value(QStringLiteral("fixedCount")).toInt();
    if (balancedCount) *balancedCount = res.value(QStringLiteral("balancedCount")).toInt();
    if (tasks) tasks->clear();
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        if (tasks) tasks->append(CutTask::fromJson(v.toObject()));
    return true;
}

bool RemoteApiClient::cutCommitPlanDispatch(const QList<CutAssign> &assigns, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("commit_plan_dispatch");
    QJsonArray arr;
    for (const CutAssign &a : assigns) arr.append(a.toJson());
    args[QStringLiteral("assigns")] = arr;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}

int RemoteApiClient::cutRollbackPlanDispatch(const QList<int> &planIds, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("rollback_plan_dispatch");
    QJsonArray arr;
    for (int id : planIds) arr.append(id);
    args[QStringLiteral("planIds")] = arr;
    const QJsonObject res = writeAction(QStringLiteral("cut_write"), args, err);
    if (res.isEmpty()) return 0;
    return res.value(QStringLiteral("count")).toInt();
}

QList<CutItem> RemoteApiClient::cutItems(int batchId, QString *err) const
{
    QJsonObject args;
    args[QStringLiteral("what")] = QStringLiteral("items");
    args[QStringLiteral("batchId")] = batchId;
    const QJsonObject res = readAction(QStringLiteral("cut_query"), args, err);
    QList<CutItem> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        out.append(CutItem::fromJson(v.toObject()));
    return out;
}

int RemoteApiClient::cutImportBatch(const CutBatch &batch, const QList<CutItem> &items, QString *err)
{
    QJsonObject args = batch.toJson();
    args[QStringLiteral("op")] = QStringLiteral("import_batch");
    QJsonArray arr;
    for (const CutItem &it : items) arr.append(it.toJson());
    args[QStringLiteral("items")] = arr;
    const QJsonObject res = writeAction(QStringLiteral("cut_write"), args, err);
    if (res.isEmpty()) return -1;
    return res.value(QStringLiteral("id")).toInt(-1);
}

bool RemoteApiClient::cutDeleteBatch(int batchId, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("delete_batch");
    args[QStringLiteral("batchId")] = batchId;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}

QList<CutMachine> RemoteApiClient::cutMachines(QString *err) const
{
    const QJsonObject res = readAction(QStringLiteral("cut_query"),
        QJsonObject{{QStringLiteral("what"), QStringLiteral("machines")}}, err);
    QList<CutMachine> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        out.append(CutMachine::fromJson(v.toObject()));
    return out;
}

QList<CutPrintLog> RemoteApiClient::cutPrintLogs(const QString &keyword, int limit) const
{
    QJsonObject args;
    args[QStringLiteral("what")] = QStringLiteral("print_logs");
    args[QStringLiteral("kw")] = keyword;
    args[QStringLiteral("limit")] = limit;
    const QJsonObject res = readAction(QStringLiteral("cut_query"), args, nullptr);
    QList<CutPrintLog> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        out.append(CutPrintLog::fromJson(v.toObject()));
    return out;
}

bool RemoteApiClient::cutSaveMachine(CutMachine *m, QString *err)
{
    if (!m) return false;
    QJsonObject args = m->toJson();
    args[QStringLiteral("op")] = QStringLiteral("save_machine");
    const QJsonObject res = writeAction(QStringLiteral("cut_write"), args, err);
    if (res.isEmpty()) return false;
    if (m->id <= 0) m->id = res.value(QStringLiteral("id")).toInt();
    return true;
}

QList<CutRule> RemoteApiClient::cutRules(QString *err) const
{
    const QJsonObject res = readAction(QStringLiteral("cut_query"),
        QJsonObject{{QStringLiteral("what"), QStringLiteral("rules")}}, err);
    QList<CutRule> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        out.append(CutRule::fromJson(v.toObject()));
    return out;
}

bool RemoteApiClient::cutSaveRule(CutRule *r, QString *err)
{
    if (!r) return false;
    QJsonObject args = r->toJson();
    args[QStringLiteral("op")] = QStringLiteral("save_rule");
    const QJsonObject res = writeAction(QStringLiteral("cut_write"), args, err);
    if (res.isEmpty()) return false;
    if (r->id <= 0) r->id = res.value(QStringLiteral("id")).toInt();
    return true;
}

bool RemoteApiClient::cutDeleteRule(int id, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("delete_rule");
    args[QStringLiteral("id")] = id;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}

QString RemoteApiClient::cutCodeSeparators()
{
    const QJsonObject res = readAction(QStringLiteral("cut_query"),
        QJsonObject{{QStringLiteral("what"), QStringLiteral("cut_code_separators")}}, nullptr);
    return res.value(QStringLiteral("separators")).toString(
        QStringLiteral("改为|换为|改|换"));
}

bool RemoteApiClient::setCutCodeSeparators(const QString &sep, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("set_code_separators");
    args[QStringLiteral("separators")] = sep;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}

bool RemoteApiClient::cutDispatch(int batchId, int machineId, const QList<int> &itemIds,
                                  int quantity, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("dispatch");
    args[QStringLiteral("batchId")] = batchId;
    args[QStringLiteral("machineId")] = machineId;
    args[QStringLiteral("quantity")] = quantity;
    QJsonArray arr;
    for (int id : itemIds) arr.append(id);
    args[QStringLiteral("itemIds")] = arr;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}

bool RemoteApiClient::cutAutoDispatch(int batchId, int quantity, int *fixedCount,
                                      int *balancedCount, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("auto_dispatch");
    args[QStringLiteral("batchId")] = batchId;
    args[QStringLiteral("quantity")] = quantity;
    const QJsonObject res = writeAction(QStringLiteral("cut_write"), args, err);
    if (res.isEmpty()) return false;
    if (fixedCount) *fixedCount = res.value(QStringLiteral("fixedCount")).toInt();
    if (balancedCount) *balancedCount = res.value(QStringLiteral("balancedCount")).toInt();
    return true;
}

bool RemoteApiClient::cutAutoDispatchPreview(int batchId, QList<CutTask> *tasks,
                                             int *fixedCount, int *balancedCount, QString *err) const
{
    QJsonObject args;
    args[QStringLiteral("what")] = QStringLiteral("preview_dispatch");
    args[QStringLiteral("batchId")] = batchId;
    const QJsonObject res = readAction(QStringLiteral("cut_query"), args, err);
    if (res.isEmpty()) return false;
    if (tasks) {
        tasks->clear();
        for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
            tasks->append(CutTask::fromJson(v.toObject()));
    }
    if (fixedCount) *fixedCount = res.value(QStringLiteral("fixedCount")).toInt();
    if (balancedCount) *balancedCount = res.value(QStringLiteral("balancedCount")).toInt();
    return true;
}

bool RemoteApiClient::cutCommitDispatch(int batchId, const QList<CutAssign> &assigns,
                                        int quantity, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("commit_dispatch");
    args[QStringLiteral("batchId")] = batchId;
    args[QStringLiteral("quantity")] = quantity;
    QJsonArray arr;
    for (const CutAssign &a : assigns) arr.append(a.toJson());
    args[QStringLiteral("assigns")] = arr;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}

bool RemoteApiClient::cutRetask(int taskId, int machineId, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("retask");
    args[QStringLiteral("taskId")] = taskId;
    args[QStringLiteral("machineId")] = machineId;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}

bool RemoteApiClient::cutReopenTask(int taskId, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("reopen_task");
    args[QStringLiteral("taskId")] = taskId;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}

QList<CutTask> RemoteApiClient::cutTasks(int batchId, int machineId, const QString &status,
                                         QString *err, int planId) const
{
    QJsonObject args;
    args[QStringLiteral("what")] = QStringLiteral("tasks");
    args[QStringLiteral("batchId")] = batchId;
    args[QStringLiteral("machineId")] = machineId;
    args[QStringLiteral("status")] = status;
    args[QStringLiteral("planId")] = planId;
    const QJsonObject res = readAction(QStringLiteral("cut_query"), args, err);
    QList<CutTask> out;
    for (const QJsonValue &v : res.value(QStringLiteral("items")).toArray())
        out.append(CutTask::fromJson(v.toObject()));
    return out;
}

bool RemoteApiClient::cutFinishTask(int taskId, int doneQty, const QString &operatorName, QString *err)
{
    QJsonObject args;
    args[QStringLiteral("op")] = QStringLiteral("finish_task");
    args[QStringLiteral("taskId")] = taskId;
    args[QStringLiteral("doneQty")] = doneQty;
    args[QStringLiteral("operator")] = operatorName;
    return !writeAction(QStringLiteral("cut_write"), args, err).isEmpty();
}
