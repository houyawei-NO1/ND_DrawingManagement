#include "lanhttpserver.h"
#include "db/databasemanager.h"
#include "updatemanager.h"

#include <QSqlQuery>
#include <QHttpServer>
#include <QHttpServerRequest>
#include <QHttpServerResponse>
#include <QTcpServer>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QFileInfo>
#include <QDir>
#include <QUrl>
#include <QHttpHeaders>
#include <QNetworkInterface>
#include <QNetworkAddressEntry>
#include <QAbstractSocket>
#include <QSysInfo>
#include <QUuid>
#include <QMutexLocker>
#include <QJsonParseError>
#include <QFile>
#include <QIODevice>
#include <QDate>
#include <QDateTime>
#include <QMap>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QPainter>
#include <QPen>
#include <QColor>
#include <QImage>
#include <QBuffer>
#include <QRegularExpression>

// Content-Disposition 前向声明（定义在文件后半段，HTTP 路由先用到）
static QByteArray attachmentDispositionWithName(QString name);

// 同步数据格式版本：手机端据此判断是否需整体重建本地库
static const int kSyncSchemaVersion = 1;

namespace {
// 只在一次客户端写请求期间切换操作人，函数返回（含所有 return 分支）时自动还原。
// 否则最后一个客户端账号会常驻 DatabaseManager 单例，把服务器本机登录用户
// 之后的操作日志也记成那个客户端账号。
class OperatorScope
{
public:
    OperatorScope(DatabaseManager &db, const QString &who)
        : m_db(db), m_prev(db.currentOperatorRaw())
    {
        m_db.setCurrentOperator(who);
    }
    ~OperatorScope() { m_db.setCurrentOperator(m_prev); }

private:
    DatabaseManager &m_db;
    QString m_prev;
};

// 客户端接口统一返回 {"ok":true/false, ...}，便于客户端按 ok 判断而不依赖 HTTP 状态码
QHttpServerResponse jsonOk(const QJsonObject &extra = QJsonObject())
{
    QJsonObject o = extra;
    o[QStringLiteral("ok")] = true;
    return QHttpServerResponse("application/json; charset=utf-8",
                               QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QHttpServerResponse jsonErr(const QString &msg)
{
    QJsonObject o;
    o[QStringLiteral("ok")] = false;
    o[QStringLiteral("error")] = msg;
    return QHttpServerResponse("application/json; charset=utf-8",
                               QJsonDocument(o).toJson(QJsonDocument::Compact));
}

bool parseBody(const QHttpServerRequest &req, QJsonObject *out)
{
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(req.body(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject())
        return false;
    *out = doc.object();
    return true;
}

QJsonObject productJson(const Product &p)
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
    o[QStringLiteral("qty")] = p.qty;
    o[QStringLiteral("min_qty")] = p.minQty;
    o[QStringLiteral("max_qty")] = p.maxQty;
    QJsonObject ext;
    for (auto it = p.extFields.constBegin(); it != p.extFields.constEnd(); ++it)
        ext[it.key()] = it.value();
    o[QStringLiteral("ext")] = ext;
    return o;
}

Product productFromJson(const QJsonObject &o)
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
    // 客户端「补充信息 / 修改」带的本次录入时间，服务端需接收才能刷新 created_at
    p.createdAt = QDateTime::fromString(
        o.value(QStringLiteral("created_at")).toString(), Qt::ISODate);
    p.qty = o.value(QStringLiteral("qty")).toInt();
    p.minQty = o.value(QStringLiteral("min_qty")).toInt();
    p.maxQty = o.value(QStringLiteral("max_qty")).toInt();
    const QJsonObject ext = o.value(QStringLiteral("ext")).toObject();
    for (auto it = ext.constBegin(); it != ext.constEnd(); ++it)
        p.extFields.insert(it.key(), it.value().toString());
    return p;
}

QJsonObject drawingJson(const Drawing &d)
{
    QJsonObject o;
    o[QStringLiteral("id")] = d.id;
    o[QStringLiteral("product_id")] = d.productId;
    o[QStringLiteral("dtype")] = d.dtype;
    o[QStringLiteral("format")] = d.format;
    o[QStringLiteral("file_path")] = d.filePath;
    o[QStringLiteral("drawing_date")] = d.drawingDate.toString(Qt::ISODate);
    o[QStringLiteral("created_at")] = d.createdAt.toString(Qt::ISODate);
    return o;
}

QJsonObject changeLogJson(const ChangeLog &c)
{
    QJsonObject o;
    o[QStringLiteral("id")] = c.id;
    o[QStringLiteral("product_id")] = c.productId;
    o[QStringLiteral("content")] = c.content;
    o[QStringLiteral("oper")] = c.oper;
    o[QStringLiteral("created_at")] = c.createdAt.toString(Qt::ISODate);
    return o;
}

QJsonObject qtyLogJson(const QtyLog &l)
{
    QJsonObject o;
    o[QStringLiteral("id")] = l.id;
    o[QStringLiteral("product_id")] = l.productId;
    o[QStringLiteral("qty")] = l.qty;
    o[QStringLiteral("record_date")] = l.recordDate.isValid()
        ? l.recordDate.toString(Qt::ISODate) : QString();
    o[QStringLiteral("created_at")] = l.createdAt.isValid()
        ? l.createdAt.toString(Qt::ISODate) : QString();
    return o;
}

QJsonObject fieldJson(const FieldConfig &f)
{
    QJsonObject o;
    o[QStringLiteral("id")] = f.id;
    o[QStringLiteral("category")] = f.category;
    o[QStringLiteral("field_key")] = f.fieldKey;
    o[QStringLiteral("field_label")] = f.fieldLabel;
    o[QStringLiteral("sort")] = f.sort;
    o[QStringLiteral("enabled")] = f.enabled;
    return o;
}
} // namespace

LanHttpServer::LanHttpServer(QObject *parent) : QObject(parent)
{
    m_http = new QHttpServer(this);
    m_tcp = new QTcpServer(this);

    // 首页：内嵌只读查询网页
    m_http->route(QStringLiteral("/"), [this](const QHttpServerRequest &req) {
        recordWebClient(req.remoteAddress().toString());
        return QHttpServerResponse("text/html; charset=utf-8", buildIndexPage());
    });

    // 压接图 PDF：按 id 从数据库取相对路径，限制在压接图目录内，供网页 iframe 显示
    m_http->route(QStringLiteral("/api/crimp/pdf"), [this](const QHttpServerRequest &req) {
        const QString idStr = req.query().queryItemValue(QStringLiteral("id"));
        bool ok = false;
        const int id = idStr.toInt(&ok);
        if (!ok || id <= 0) return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        const QList<CrimpDrawing> list = DatabaseManager::instance().cutCrimpDrawings();
        QString rel;
        for (const CrimpDrawing &d : list) if (d.id == id) { rel = d.filePath; break; }
        if (rel.isEmpty()) return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        const QString dir = DatabaseManager::instance().crimpDrawingDirectory();
        if (dir.isEmpty()) return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        // QDir::cleanPath 统一把分隔符规范成 '/'，因此前缀校验也必须用 '/'。
        // 之前用 QDir::separator()（Windows 是 '\'）拼接，导致 abs 永远不以该前缀开头 → 全部 404。
        const QString base = QDir::cleanPath(dir);
        const QString abs = QDir::cleanPath(base + QLatin1Char('/') + QFileInfo(rel).fileName());
        if (!abs.startsWith(base + QLatin1Char('/')))
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        if (!QFileInfo::exists(abs)) return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        return QHttpServerResponse::fromFile(abs);
    });

    // 项目资料文件下载：按 id 查 tech_landing_doc.file_path，校验在 storageRoot 内后返回文件
    m_http->route(QStringLiteral("/api/landing/doc"), [this](const QHttpServerRequest &req) {
        recordWebClient(req.remoteAddress().toString());
        const QString idStr = req.query().queryItemValue(QStringLiteral("id"));
        bool ok = false;
        const int id = idStr.toInt(&ok);
        if (!ok || id <= 0)
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        QSqlQuery q(DatabaseManager::instance().database());
        q.prepare(QStringLiteral("SELECT file_path, orig_name FROM tech_landing_doc WHERE id=?"));
        q.addBindValue(id);
        if (!q.exec() || !q.next())
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        const QString rel = q.value(0).toString();
        const QString origName = q.value(1).toString();
        if (rel.isEmpty())
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        // 安全：路径必须在 storageRoot 下
        const QString root = QDir::cleanPath(DatabaseManager::instance().storageRoot());
        const QString abs = QDir::cleanPath(root + QLatin1Char('/') + rel);
        if (!abs.startsWith(root + QLatin1Char('/')))
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        if (!QFileInfo::exists(abs))
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        // fromFile 已带 Content-Length / Content-Type，补附件文件名
        QHttpServerResponse resp = QHttpServerResponse::fromFile(abs);
        QHttpHeaders hdr = resp.headers();
        // 优先用原始文件名做下载名，否则用磁盘文件名
        const QString displayName = origName.isEmpty() ? QFileInfo(abs).fileName() : origName;
        hdr.append(QHttpHeaders::WellKnownHeader::ContentDisposition,
                   attachmentDispositionWithName(displayName));
        resp.setHeaders(hdr);
        return resp;
    });

    // 评审单附件下载：评审记录里直接拖入/选择的扫描件、签字页
    m_http->route(QStringLiteral("/api/landing/review_file"), [this](const QHttpServerRequest &req) {
        recordWebClient(req.remoteAddress().toString());
        bool ok = false;
        const int id = req.query().queryItemValue(QStringLiteral("id")).toInt(&ok);
        if (!ok || id <= 0)
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        QSqlQuery q(DatabaseManager::instance().database());
        q.prepare(QStringLiteral("SELECT attachment_file, attachment_name FROM tech_landing_review WHERE id=?"));
        q.addBindValue(id);
        if (!q.exec() || !q.next())
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        const QString rel = q.value(0).toString();
        const QString origName = q.value(1).toString();
        if (rel.isEmpty())
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        const QString root = QDir::cleanPath(DatabaseManager::instance().storageRoot());
        const QString abs = QDir::cleanPath(root + QLatin1Char('/') + rel);
        if (!abs.startsWith(root + QLatin1Char('/')) || !QFileInfo::exists(abs))
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        QHttpServerResponse resp = QHttpServerResponse::fromFile(abs);
        QHttpHeaders hdr = resp.headers();
        const QString displayName = origName.isEmpty() ? QFileInfo(abs).fileName() : origName;
        hdr.append(QHttpHeaders::WellKnownHeader::ContentDisposition,
                   attachmentDispositionWithName(displayName));
        resp.setHeaders(hdr);
        return resp;
    });

    // 压接图关键词定位：返回该 PDF 中包含关键词的页码（1 起），
    // 网页端据此把内置 PDF 查看器跳到对应页并高亮关键词（#page=N&search=kw）。
    m_http->route(QStringLiteral("/api/crimp/search"), [this](const QHttpServerRequest &req) {
        recordWebClient(req.remoteAddress().toString());
        const auto q = req.query();
        bool ok = false;
        const int id = q.queryItemValue(QStringLiteral("id")).toInt(&ok);
        const QString kwRaw = q.queryItemValue(QStringLiteral("kw")).trimmed();
        if (!ok || id <= 0 || kwRaw.isEmpty())
            return QHttpServerResponse("application/json; charset=utf-8",
                                       QByteArray("{\"ok\":false,\"pages\":[]}"));
        QList<CrimpDrawing> list = DatabaseManager::instance().cutCrimpDrawings();
        QString rel;
        for (const CrimpDrawing &d : list) if (d.id == id) { rel = d.filePath; break; }
        const QString dir = DatabaseManager::instance().crimpDrawingDirectory();
        const QString base = QDir::cleanPath(dir);
        const QString abs = QDir::cleanPath(base + QLatin1Char('/') + QFileInfo(rel).fileName());
        if (rel.isEmpty() || dir.isEmpty() || !abs.startsWith(base + QLatin1Char('/'))
            || !QFileInfo::exists(abs))
            return QHttpServerResponse("application/json; charset=utf-8",
                                       QByteArray("{\"ok\":false,\"pages\":[]}"));

        QPdfDocument doc;
        if (doc.load(abs) != QPdfDocument::Error::None)
            return QHttpServerResponse("application/json; charset=utf-8",
                                       QByteArray("{\"ok\":false,\"pages\":[]}"));
        // 图纸 PDF 的文字经常被拆成「B 01」「B-01」等，比较前先去掉所有空白再匹配
        auto squash = [](const QString &s) {
            QString t = s;
            t.remove(QRegularExpression(QStringLiteral("\\s+")));
            return t;
        };
        const QString kw = squash(kwRaw).toUpper();
        QJsonArray pages;
        int textPages = 0;
        const int pageCount = doc.pageCount();
        for (int i = 0; i < pageCount; ++i) {
            const QString txt = doc.getAllText(i).text();
            if (txt.trimmed().isEmpty()) continue;   // 扫描件没有文字层
            ++textPages;
            if (pages.size() >= 20) continue;        // 命中页过多时只取前 20 页
            if (squash(txt).toUpper().contains(kw)) pages.append(i + 1);
        }
        QJsonObject res;
        res[QStringLiteral("ok")] = true;
        res[QStringLiteral("pages")] = pages;
        res[QStringLiteral("pageCount")] = pageCount;
        res[QStringLiteral("hasText")] = (textPages > 0);   // false = 扫描件，无法定位
        return QHttpServerResponse("application/json; charset=utf-8",
                                   QJsonDocument(res).toJson(QJsonDocument::Compact));
    });

    // 压接图关键词局部放大：返回命中关键词周围一小块区域的高清 PNG（红框标出关键词），
    // 供网页右侧直接放大显示，避免浏览器内置 PDF 查看器只能整页缩放、看不清细节。
    m_http->route(QStringLiteral("/api/crimp/locate"), [this](const QHttpServerRequest &req) {
        recordWebClient(req.remoteAddress().toString());
        const auto q = req.query();
        bool ok = false;
        const int id = q.queryItemValue(QStringLiteral("id")).toInt(&ok);
        const QString kwRaw = q.queryItemValue(QStringLiteral("kw")).trimmed();
        if (!ok || id <= 0 || kwRaw.isEmpty())
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        const QList<CrimpDrawing> list = DatabaseManager::instance().cutCrimpDrawings();
        QString rel;
        for (const CrimpDrawing &d : list) if (d.id == id) { rel = d.filePath; break; }
        const QString dir = DatabaseManager::instance().crimpDrawingDirectory();
        const QString base = QDir::cleanPath(dir);
        const QString abs = QDir::cleanPath(base + QLatin1Char('/') + QFileInfo(rel).fileName());
        if (rel.isEmpty() || dir.isEmpty() || !abs.startsWith(base + QLatin1Char('/'))
            || !QFileInfo::exists(abs))
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);

        QPdfDocument doc;
        if (doc.load(abs) != QPdfDocument::Error::None)
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);

        // 文字常被拆成「B 01」「B-01」，比较前去掉空白；同时记录每个非空白字符在原文中的下标，
        // 用于把「压接后」的命中位置映射回 getSelectionAtIndex 需要的原始字符下标。
        const QString kw = kwRaw;
        QString kwSq = kw;
        kwSq.remove(QRegularExpression(QStringLiteral("\\s+")));
        if (kwSq.isEmpty()) return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);

        // 收集整页所有命中位置：一份压接图里同一前缀常出现多处（描述区 + 回路图区），
        // 只取第一处会定位到页面左上角的文字描述，错过右侧的回路图块。
        QList<QRectF> hits;
        int hitPage = -1;
        for (int p = 0; p < doc.pageCount(); ++p) {
            const QPdfSelection all = doc.getAllText(p);
            const QString text = all.text();
            QString sq;
            QList<int> map;
            for (int i = 0; i < text.size(); ++i) {
                if (text.at(i).isSpace()) continue;
                sq.append(text.at(i).toUpper());
                map.append(i);
            }
            int from = 0;
            while ((from = sq.indexOf(kwSq.toUpper(), from)) >= 0
                   && from + kwSq.size() <= map.size()) {
                const int start = map.at(from);
                // 短选区只返回基线（高度可能为负），往后取一段得到正常矩形
                const int maxLen = qMin(20, text.size() - start);
                const QPdfSelection sel = doc.getSelectionAtIndex(p, start, maxLen);
                QRectF r = sel.boundingRectangle();
                // 短选区只给基线，boundingRectangle 高度为负；normalized() 会交换 top/bottom
                if (r.height() < 0) r = r.normalized();
                if (sel.isValid() && !r.isEmpty() && r.height() >= 1) {
                    r.setWidth(qMax(r.width() * double(kwSq.size()) / double(maxLen), 4.0));
                    hits.append(r);
                }
                from += kwSq.size();
            }
            if (!hits.isEmpty()) { hitPage = p; break; }
        }
        if (hits.isEmpty() || hitPage < 0)
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);

        // 所有命中位置的并集作为定位区域；再向外扩一圈包含周围回路图。
        QRectF hit = hits.first();
        for (const QRectF &r : hits) hit = hit.united(r);

        // 裁剪范围：压接图一页通常排 3列×5行的小格子，每格约 280×119pt；
        // 以命中位置为中心裁一个格子大小（至少覆盖所有命中点并留少量边距），
        // 这样放大后能看清回路细节，而不是整页缩略图。
        const QSizeF ps = doc.pagePointSize(hitPage);
        const double cellW = ps.width() / 3.0;
        const double cellH = ps.height() / 5.0;
        double cropW = qMax(cellW, hit.width() + 60.0);
        double cropH = qMax(cellH, hit.height() + 40.0);
        QRectF crop(hit.center().x() - cropW / 2.0, hit.center().y() - cropH / 2.0, cropW, cropH);
        crop = crop.intersected(QRectF(QPointF(0, 0), ps));
        if (crop.isEmpty())
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);

        // 按 2000px 输出宽度放大渲染，红框细一些以免盖住原图
        const double scale = qMin(8.0, 2000.0 / qMax(crop.width(), 1.0));
        const QImage full = doc.render(hitPage,
            QSize(qMax(1, qCeil(ps.width() * scale)), qMax(1, qCeil(ps.height() * scale))));
        if (full.isNull())
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        QImage out = full.copy(QRect(qRound(crop.x() * scale), qRound(crop.y() * scale),
                                     qRound(crop.width() * scale), qRound(crop.height() * scale)));
        {
            QPainter painter(&out);
            QColor markColor(QStringLiteral("#5FD89A"));
            markColor.setAlpha(130);   // 浅绿虚线：虚线弱化视觉影响，但要保证看得清
            QPen markPen(markColor, 2, Qt::DashLine);
            painter.setPen(markPen);
            painter.setBrush(Qt::NoBrush);
            for (const QRectF &r : hits) {
                const QRect mark(qRound((r.x() - crop.x()) * scale) - 4,
                                 qRound((r.y() - crop.y()) * scale) - 4,
                                 qCeil(r.width() * scale) + 8,
                                 qCeil(r.height() * scale) + 8);
                painter.drawRect(mark);
            }
            painter.end();
        }
        QByteArray png;
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        out.save(&buf, "PNG");
        return QHttpServerResponse("image/png", png);
    });

    // 网页端 logo / 浏览器图标：直接输出 Qt 资源里的图片（与 PC 端同一份文件）
    m_http->route(QStringLiteral("/logo.png"), [] {
        QFile f(QStringLiteral(":/image/logo.png"));
        if (!f.open(QIODevice::ReadOnly))
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        return QHttpServerResponse("image/png", f.readAll());
    });

    // 关于页手机端下载二维码：静态图片，内容固定为
    // http://192.168.1.233:8080/api/update/android/package
    // 图片由管理员生成后放入 res.qrc（:/image/apkqr.png）；未放入时前端显示占位提示。
    m_http->route(QStringLiteral("/apkqr.png"), [] {
        QFile f(QStringLiteral(":/image/apkqr.png"));
        if (!f.open(QIODevice::ReadOnly))
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        return QHttpServerResponse("image/png", f.readAll());
    });
    m_http->route(QStringLiteral("/logo.ico"), [] {
        QFile f(QStringLiteral(":/image/logo.ico"));
        if (!f.open(QIODevice::ReadOnly))
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        return QHttpServerResponse("image/x-icon", f.readAll());
    });
    m_http->route(QStringLiteral("/favicon.ico"), [] {
        QFile f(QStringLiteral(":/image/logo.ico"));
        if (!f.open(QIODevice::ReadOnly))
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        return QHttpServerResponse("image/x-icon", f.readAll());
    });

    // 产品列表
    m_http->route(QStringLiteral("/api/products"), [this](const QHttpServerRequest &req) {
        recordWebClient(req.remoteAddress().toString());
        const auto q = req.query();
        return QHttpServerResponse("application/json; charset=utf-8",
                                   apiProducts(q.queryItemValue(QStringLiteral("category")),
                                               q.queryItemValue(QStringLiteral("kw")),
                                               q.queryItemValue(QStringLiteral("dtype")).toInt()));
    });

    // 分类特有字段列定义（网页端据此动态生成表头；「所有类别」即分类为空时返回空）
    m_http->route(QStringLiteral("/api/fields"), [this](const QHttpServerRequest &req) {
        recordWebClient(req.remoteAddress().toString());
        return QHttpServerResponse("application/json; charset=utf-8",
                                   apiFields(req.query().queryItemValue(QStringLiteral("category"))));
    });

    // 产品详情
    m_http->route(QStringLiteral("/api/product"), [this](const QHttpServerRequest &req) {
        recordWebClient(req.remoteAddress().toString());
        const int id = req.query().queryItemValue(QStringLiteral("id")).toInt();
        return QHttpServerResponse("application/json; charset=utf-8", apiProductDetail(id));
    });

    // 网页端库存页：全部产品的库存与预警阈值、单个产品的每日数量记录
    m_http->route(QStringLiteral("/api/stock"), [this](const QHttpServerRequest &req) {
        recordWebClient(req.remoteAddress().toString());
        return QHttpServerResponse("application/json; charset=utf-8", apiStock());
    });
    m_http->route(QStringLiteral("/api/qty_logs"), [this](const QHttpServerRequest &req) {
        recordWebClient(req.remoteAddress().toString());
        const int id = req.query().queryItemValue(QStringLiteral("id")).toInt();
        return QHttpServerResponse("application/json; charset=utf-8", apiQtyLogs(id));
    });

    // 图纸文件（图片/PDF 原样输出）
    m_http->route(QStringLiteral("/drawing"), [this](const QHttpServerRequest &req) {
        recordWebClient(req.remoteAddress().toString());
        const int id = req.query().queryItemValue(QStringLiteral("id")).toInt();
        const Drawing d = DatabaseManager::instance().drawingById(id);
        if (d.id < 0 || !QFileInfo::exists(d.filePath))
            return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        return QHttpServerResponse::fromFile(d.filePath);
    });

    // ===== 同步接口（手机端离线同步拉取） =====
    m_http->route(QStringLiteral("/api/sync/schema"), [this](const QHttpServerRequest &req) {
        recordMobileSync(req, QStringLiteral("schema"));
        return QHttpServerResponse("application/json; charset=utf-8", apiSyncSchema());
    });
    m_http->route(QStringLiteral("/api/sync/meta"), [this](const QHttpServerRequest &req) {
        recordMobileSync(req, QStringLiteral("meta"));
        return QHttpServerResponse("application/json; charset=utf-8", apiSyncMeta());
    });
    m_http->route(QStringLiteral("/api/sync/products"), [this](const QHttpServerRequest &req) {
        const QDateTime since = parseSince(req.query().queryItemValue(QStringLiteral("since")));
        recordMobileSync(req, QStringLiteral("products"));
        recordActivity(req.remoteAddress().toString(), QStringLiteral("拉取产品列表"));
        appendLog(QStringLiteral("手机(IP=%1) 拉取产品列表（since=%2）")
                  .arg(req.remoteAddress().toString(),
                       since.isValid() ? since.toString(Qt::ISODate) : QStringLiteral("全量")));
        return QHttpServerResponse("application/json; charset=utf-8", apiSyncProducts(since));
    });
    m_http->route(QStringLiteral("/api/sync/drawings"), [this](const QHttpServerRequest &req) {
        const QDateTime since = parseSince(req.query().queryItemValue(QStringLiteral("since")));
        recordMobileSync(req, QStringLiteral("drawings"));
        recordActivity(req.remoteAddress().toString(), QStringLiteral("拉取图纸清单"));
        appendLog(QStringLiteral("手机(IP=%1) 拉取图纸清单（since=%2）")
                  .arg(req.remoteAddress().toString(),
                       since.isValid() ? since.toString(Qt::ISODate) : QStringLiteral("全量")));
        return QHttpServerResponse("application/json; charset=utf-8", apiSyncDrawings(since));
    });
    // 手机端库存页：每日结存数量日志（离线算今日/周/月/年用量与趋势图）
    m_http->route(QStringLiteral("/api/sync/qty_logs"), [this](const QHttpServerRequest &req) {
        const QDateTime since = parseSince(req.query().queryItemValue(QStringLiteral("since")));
        recordMobileSync(req, QStringLiteral("qty_logs"));
        recordActivity(req.remoteAddress().toString(), QStringLiteral("拉取每日数量"));
        appendLog(QStringLiteral("手机(IP=%1) 拉取每日数量日志（since=%2）")
                  .arg(req.remoteAddress().toString(),
                       since.isValid() ? since.toString(Qt::ISODate) : QStringLiteral("全量")));
        return QHttpServerResponse("application/json; charset=utf-8", apiSyncQtyLogs(since));
    });
    m_http->route(QStringLiteral("/api/sync/categories"), [this](const QHttpServerRequest &req) {
        recordMobileSync(req, QStringLiteral("categories"));
        return QHttpServerResponse("application/json; charset=utf-8", apiSyncCategories());
    });
    // 手机端特有字段定义：中文标签 + 显示顺序 + 所属分类，避免把 hw_version 等英文 key 直接显示出来
    m_http->route(QStringLiteral("/api/sync/fields"), [this](const QHttpServerRequest &req) {
        recordMobileSync(req, QStringLiteral("fields"));
        return QHttpServerResponse("application/json; charset=utf-8", apiSyncFields());
    });
    // 手机端同步握手：上报设备名，标记设备上线（设置页「离线同步」据此显示）
    m_http->route(QStringLiteral("/api/sync/hello"), [this](const QHttpServerRequest &req) {
        const QString dev = req.query().queryItemValue(QStringLiteral("device"));
        const QString ip = req.remoteAddress().toString();
        recordActivity(ip, QStringLiteral("设备上线"));
        if (!dev.isEmpty())
            recordDevice(dev);
        appendLog(QStringLiteral("手机连接：%1（IP=%2）")
                  .arg(dev.isEmpty() ? QStringLiteral("未知设备") : dev, ip));
        QJsonObject fields;
        fields[QStringLiteral("设备")] = dev.isEmpty() ? QStringLiteral("未知设备") : dev;
        fields[QStringLiteral("IP")] = ip;
        logDailyOp(QStringLiteral("手机端登录"), QStringLiteral("手机端"),
                   QStringLiteral("系统"), fields);
        QJsonObject o;
        o["ok"] = true;
        return QHttpServerResponse("application/json; charset=utf-8",
                                   QJsonDocument(o).toJson(QJsonDocument::Compact));
    });
    m_http->route(QStringLiteral("/api/sync/file"), [this](const QHttpServerRequest &req) {
        recordMobileSync(req, QStringLiteral("file"));
        return syncFile(req.query().queryItemValue(QStringLiteral("path")), req);
    });

    // ===== PC 客户端接口：服务器主机是唯一写入点 =====
    // 登录：账号密码由服务器的 user 表校验，通过后发 token
    m_http->route(QStringLiteral("/api/auth/login"),
                  QHttpServerRequest::Method::Post,
                  [this](const QHttpServerRequest &req) { return handleLogin(req); });
    // 下线机设备端：按机台号 + 设备密钥自动换 token，不做人工登录
    m_http->route(QStringLiteral("/api/device/auth"),
                  QHttpServerRequest::Method::Post,
                  [this](const QHttpServerRequest &req) { return handleDeviceAuth(req); });
    // 只读查询：网页端 / 手机端 / 客户端共用同一份数据，无需登录
    m_http->route(QStringLiteral("/api/data"),
                  QHttpServerRequest::Method::Post,
                  [this](const QHttpServerRequest &req) { return handleData(req); });
    // 写操作：必须携带登录 token，图纸文件也由服务器统一落盘
    m_http->route(QStringLiteral("/api/write"),
                  QHttpServerRequest::Method::Post,
                  [this](const QHttpServerRequest &req) { return handleWrite(req); });

    // ===== 版本管理：安装包只保存在服务器工作路径，PC / 手机 APK / 下线机 Device 各一份 =====
    m_http->route(QStringLiteral("/api/update/info"),
                  QHttpServerRequest::Method::Post,
                  [this](const QHttpServerRequest &req) { return handleUpdateInfo(req); });
    m_http->route(QStringLiteral("/api/update/upload"),
                  QHttpServerRequest::Method::Post,
                  [this](const QHttpServerRequest &req) { return handleUpdateUpload(req); });
    m_http->route(QStringLiteral("/api/update/package"),
                  [this](const QHttpServerRequest &req) { return handleUpdatePackage(req); });
    // 手机 APP 检查更新/下载 APK：同一局域网内免登录
    m_http->route(QStringLiteral("/api/update/android/info"),
                  [this] { return handleAndroidInfo(); });
    m_http->route(QStringLiteral("/api/update/android/package"),
                  [this] { return handleAndroidPackage(); });
    // 下线机 Device 检查更新/下载 exe：同一局域网内免登录，按 arch=x86|x64 区分
    m_http->route(QStringLiteral("/api/update/device/info"),
                  [this](const QHttpServerRequest &req) { return handleDeviceInfo(req); });
    m_http->route(QStringLiteral("/api/update/device/package"),
                  [this](const QHttpServerRequest &req) { return handleDevicePackage(req); });
}

QDateTime LanHttpServer::parseSince(const QString &s)
{
    if (s.isEmpty())
        return QDateTime();
    QDateTime dt = QDateTime::fromString(s, Qt::ISODate);
    if (!dt.isValid())
        dt = QDateTime::fromString(s, Qt::ISODateWithMs);
    return dt;
}

// ==================== PC 客户端接口 ====================
// 账号密码只在服务器主机的 user 表里校验，客户端拿到 token 后才能调用写接口。
// token 仅保存在内存中：服务器程序重启、或超过 12 小时后，客户端需重新登录。
QHttpServerResponse LanHttpServer::handleLogin(const QHttpServerRequest &req)
{
    QJsonObject b;
    if (!parseBody(req, &b))
        return jsonErr(QStringLiteral("请求格式错误"));
    const QString user = b.value(QStringLiteral("user")).toString().trimmed();
    const QString pwd = b.value(QStringLiteral("pwd")).toString();
    const QString role = DatabaseManager::instance().userRole(user, pwd);
    const QString ip = req.remoteAddress().toString();
    if (role.isEmpty()) {
        appendLog(QStringLiteral("客户端登录失败：%1（IP=%2）").arg(user, ip));
        return jsonErr(QStringLiteral("账号或密码错误"));
    }

    const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    {
        QMutexLocker lk(&m_tokenMutex);
        const QDateTime now = QDateTime::currentDateTime();
        for (auto it = m_tokens.begin(); it != m_tokens.end();) {
            if (it.value().second <= now)
                it = m_tokens.erase(it);
            else
                ++it;
        }
        m_tokens.insert(token, qMakePair(user, now.addSecs(12 * 3600)));
    }
    appendLog(QStringLiteral("客户端登录成功：%1（IP=%2）").arg(user, ip));
    recordClient(ip, user, QStringLiteral("登录"));

    QJsonObject extra;
    extra[QStringLiteral("token")] = token;
    extra[QStringLiteral("role")] = role;
    extra[QStringLiteral("user")] = user;
    return jsonOk(extra);
}

QHttpServerResponse LanHttpServer::handleDeviceAuth(const QHttpServerRequest &req)
{
    QJsonObject b;
    if (!parseBody(req, &b))
        return jsonErr(QStringLiteral("请求格式错误"));
    const int machineNo = b.value(QStringLiteral("machineNo")).toInt(-1);
    const QString deviceKey = b.value(QStringLiteral("deviceKey")).toString().trimmed();
    int machineId = 0;
    QString machineName;
    QString err;
    if (!DatabaseManager::instance().cutDeviceAuth(machineNo, deviceKey,
                                                   &machineId, &machineName, &err))
        return jsonErr(err.isEmpty() ? QStringLiteral("设备认证失败") : err);

    const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString account = QStringLiteral("设备:%1").arg(machineName);
    {
        QMutexLocker lk(&m_tokenMutex);
        const QDateTime now = QDateTime::currentDateTime();
        for (auto it = m_tokens.begin(); it != m_tokens.end();) {
            if (it.value().second <= now)
                it = m_tokens.erase(it);
            else
                ++it;
        }
        m_tokens.insert(token, qMakePair(account, now.addSecs(12 * 3600)));
    }
    const QString ip = req.remoteAddress().toString();
    appendLog(QStringLiteral("设备认证成功：%1（IP=%2）").arg(machineName, ip));
    recordClient(ip, account, QStringLiteral("设备认证"));

    QJsonObject extra;
    extra[QStringLiteral("token")] = token;
    extra[QStringLiteral("machineId")] = machineId;
    extra[QStringLiteral("machineNo")] = machineNo;
    extra[QStringLiteral("machineName")] = machineName;
    return jsonOk(extra);
}

bool LanHttpServer::validToken(const QString &token) const
{
    if (token.isEmpty()) return false;
    QMutexLocker lk(&m_tokenMutex);
    const auto it = m_tokens.constFind(token);
    return it != m_tokens.constEnd()
        && it.value().second > QDateTime::currentDateTime();
}

// 只读查询：未登录的客户端、网页端、手机端都从这里取同一份数据
QHttpServerResponse LanHttpServer::handleData(const QHttpServerRequest &req)
{
    QJsonObject b;
    if (!parseBody(req, &b))
        return jsonErr(QStringLiteral("请求格式错误"));
    const QString action = b.value(QStringLiteral("action")).toString();
    // /api/data 同时服务三类来源，必须分开记账，否则状态栏会串台：
    //   ① PC 客户端：带 _pc 标记 → 「客户端连接」
    //   ② 下线机设备：cut_query + what=tasks 且只带 machineId（不带 status/batchId/planId）
    //                 → 「下线机端连接」，不能算网页端
    //   ③ 浏览器网页：其余情况 → 「网页端连接」
    const QString reqIp = req.remoteAddress().toString();
    const QString reqWhat = b.value(QStringLiteral("what")).toString();
    const bool devicePoll = (action == QLatin1String("cut_query")
                             && reqWhat == QLatin1String("tasks")
                             && b.contains(QStringLiteral("machineId"))
                             && !b.contains(QStringLiteral("status"))
                             && !b.contains(QStringLiteral("batchId"))
                             && !b.contains(QStringLiteral("planId")));
    if (b.value(QStringLiteral("_pc")).toInt() != 0) {
        recordClient(reqIp, accountFromToken(b.value(QStringLiteral("token")).toString()), action);
    } else if (devicePoll) {
        // 设备轮询按 machineId 反查机台名；查不到时传空，保留上次认证写入的「设备:机台名」
        QString devAccount;
        const int mid = b.value(QStringLiteral("machineId")).toInt();
        if (mid > 0) {
            for (const CutMachine &m : DatabaseManager::instance().cutMachines())
                if (m.id == mid) { devAccount = QStringLiteral("设备:%1").arg(m.name); break; }
        }
        recordClient(reqIp, devAccount, action);
    } else {
        recordWebClient(reqIp);
    }
    DatabaseManager &db = DatabaseManager::instance();
    QJsonObject extra;

    if (action == QLatin1String("ping")) {
        extra[QStringLiteral("server")] = true;
        extra[QStringLiteral("server_time")] = QDateTime::currentDateTime().toString(Qt::ISODate);
        extra[QStringLiteral("storage_root")] = db.storageRoot();
        return jsonOk(extra);
    }
    if (action == QLatin1String("categories")) {
        QJsonArray arr;
        const QStringList cats = DatabaseManager::categories();
        for (const QString &c : cats) arr.append(c);
        extra[QStringLiteral("items")] = arr;
        return jsonOk(extra);
    }
    if (action == QLatin1String("field_configs")) {
        QJsonArray arr;
        const QList<FieldConfig> fields = db.fieldConfigs(b.value(QStringLiteral("category")).toString());
        for (const FieldConfig &f : fields) arr.append(fieldJson(f));
        extra[QStringLiteral("items")] = arr;
        return jsonOk(extra);
    }
    if (action == QLatin1String("search_products")) {
        QJsonArray arr;
        const QList<Product> list = db.searchProducts(
            b.value(QStringLiteral("category")).toString(),
            b.value(QStringLiteral("kw")).toString(),
            b.value(QStringLiteral("dtype")).toInt(-1));
        for (const Product &p : list) arr.append(productJson(p));
        extra[QStringLiteral("items")] = arr;
        return jsonOk(extra);
    }
    if (action == QLatin1String("product_by_id")) {
        extra[QStringLiteral("item")] = productJson(db.productById(b.value(QStringLiteral("id")).toInt(-1)));
        return jsonOk(extra);
    }
    if (action == QLatin1String("product_id_by_model")) {
        extra[QStringLiteral("id")] = db.productIdByModel(b.value(QStringLiteral("model")).toString());
        return jsonOk(extra);
    }
    if (action == QLatin1String("product_id_by_category_model")) {
        extra[QStringLiteral("id")] = db.productIdByCategoryModel(
            b.value(QStringLiteral("category")).toString(),
            b.value(QStringLiteral("model")).toString());
        return jsonOk(extra);
    }
    if (action == QLatin1String("drawings_of")) {
        QJsonArray arr;
        const QList<Drawing> list = db.drawingsOf(
            b.value(QStringLiteral("product_id")).toInt(-1),
            b.value(QStringLiteral("dtype")).toInt(-1));
        for (const Drawing &d : list) arr.append(drawingJson(d));
        extra[QStringLiteral("items")] = arr;
        return jsonOk(extra);
    }
    if (action == QLatin1String("drawing_by_id")) {
        extra[QStringLiteral("item")] = drawingJson(db.drawingById(b.value(QStringLiteral("id")).toInt(-1)));
        return jsonOk(extra);
    }
    if (action == QLatin1String("change_logs_of")) {
        QJsonArray arr;
        const QList<ChangeLog> list = db.changeLogsOf(b.value(QStringLiteral("product_id")).toInt(-1));
        for (const ChangeLog &c : list) arr.append(changeLogJson(c));
        extra[QStringLiteral("items")] = arr;
        return jsonOk(extra);
    }
    if (action == QLatin1String("qty_log_for_date")) {
        extra[QStringLiteral("qty")] = db.qtyLogForDate(
            b.value(QStringLiteral("product_id")).toInt(-1),
            QDate::fromString(b.value(QStringLiteral("date")).toString(), Qt::ISODate));
        return jsonOk(extra);
    }
    // 批量数量导入：列出历史有数量、但本次日期未录入且不在截图结果里的产品
    if (action == QLatin1String("list_missing_qty_products")) {
        QList<int> present;
        for (const QJsonValue &v : b.value(QStringLiteral("present_ids")).toArray())
            present.append(v.toInt());
        QJsonArray arr;
        const QList<Product> list = db.qtyProductsMissingForDate(
            QDate::fromString(b.value(QStringLiteral("date")).toString(), Qt::ISODate), present);
        for (const Product &p : list) {
            QJsonObject o;
            o[QStringLiteral("id")] = p.id;
            o[QStringLiteral("category")] = p.category;
            o[QStringLiteral("material_code")] = p.materialCode;
            o[QStringLiteral("name")] = p.name;
            o[QStringLiteral("model")] = p.model;
            o[QStringLiteral("qty")] = p.qty;
            o[QStringLiteral("min_qty")] = p.minQty;
            o[QStringLiteral("max_qty")] = p.maxQty;
            arr.append(o);
        }
        extra[QStringLiteral("items")] = arr;
        return jsonOk(extra);
    }
    // 客户端「数量管理」的每日录入列表是只读查询，走 /api/data（readAction）。
    // 之前只挂在 /api/write 下，客户端会被回「未知的查询操作」而显示空表。
    if (action == QLatin1String("list_qty_logs")) {
        QJsonArray arr;
        const QList<QtyLog> list = db.qtyLogsOf(b.value(QStringLiteral("product_id")).toInt(-1));
        for (const QtyLog &l : list) arr.append(qtyLogJson(l));
        extra[QStringLiteral("items")] = arr;
        return jsonOk(extra);
    }
    // ERP 库存档案：只读查询，服务器本机与 PC 客户端共用
    if (action == QLatin1String("list_stock_batches")) {
        QJsonArray arr;
        for (const StockBatch &s : db.stockBatches()) {
            QJsonObject o;
            o[QStringLiteral("key")] = s.key;
            o[QStringLiteral("file_name")] = s.fileName;
            o[QStringLiteral("label")] = s.label;
            o[QStringLiteral("rows")] = s.rows;
            o[QStringLiteral("imported_at")] = s.importedAt;
            arr.append(o);
        }
        extra[QStringLiteral("items")] = arr;
        return jsonOk(extra);
    }
    if (action == QLatin1String("search_stock_archive")) {
        int total = 0;
        const QList<QStringList> rows = db.stockSearch(
            b.value(QStringLiteral("batch")).toString(),
            b.value(QStringLiteral("keyword")).toString(),
            b.value(QStringLiteral("limit")).toInt(300), &total);
        QJsonArray arr;
        for (const QStringList &row : rows) {
            QJsonArray line;
            for (const QString &c : row) line.append(c);
            arr.append(line);
        }
        extra[QStringLiteral("items")] = arr;
        extra[QStringLiteral("total")] = total;
        return jsonOk(extra);
    }
    // 工具 → 芯片查询：只读查询（未登录客户端也能查），写操作在 handleWrite 里带 token
    if (action == QLatin1String("chip_query")) {
        const QString what = b.value(QStringLiteral("what")).toString();
        if (what == QLatin1String("hardwares")) {
            QJsonArray arr;
            for (const QString &s : db.chipHardwares())
                arr.append(s);
            extra[QStringLiteral("hardwares")] = arr;
            return jsonOk(extra);
        }
        if (what == QLatin1String("models")) {
            QJsonArray arr;
            for (const ChipItem &c : db.chipModelDict())
                arr.append(c.toJson());
            extra[QStringLiteral("items")] = arr;
            return jsonOk(extra);
        }
        int total = 0;
        const QList<ChipItem> list = db.chipSearch(
            b.value(QStringLiteral("mode")).toString(),
            b.value(QStringLiteral("keyword")).toString(),
            b.value(QStringLiteral("limit")).toInt(1000), &total);
        QJsonArray arr;
        for (const ChipItem &c : list)
            arr.append(c.toJson());
        extra[QStringLiteral("items")] = arr;
        extra[QStringLiteral("total")] = total;
        return jsonOk(extra);
    }
    // 线束 → 模具端子：只读查询（未登录也能查），写操作在 handleWrite 带 token
    if (action == QLatin1String("mold_query")) {
        int total = 0;
        const QList<MoldItem> list = db.moldSearch(
            b.value(QStringLiteral("keyword")).toString(),
            b.value(QStringLiteral("status")).toString(),
            b.value(QStringLiteral("limit")).toInt(1000), &total);
        QJsonArray arr;
        for (const MoldItem &m : list)
            arr.append(m.toJson());
        extra[QStringLiteral("items")] = arr;
        extra[QStringLiteral("total")] = total;
        return jsonOk(extra);
    }
    // 线束下线：只读查询（批次/明细/机器/任务）
    if (action == QLatin1String("cut_query")) {
        const QString what = b.value(QStringLiteral("what")).toString();
        QJsonArray arr;
        if (what == QLatin1String("batches")) {
            for (const CutBatch &x : db.cutBatches()) arr.append(x.toJson());
        } else if (what == QLatin1String("plans")) {
            for (const CutPlan &x : db.cutPlans()) arr.append(x.toJson());
        } else if (what == QLatin1String("items")) {
            for (const CutItem &x : db.cutItems(b.value(QStringLiteral("batchId")).toInt()))
                arr.append(x.toJson());
        } else if (what == QLatin1String("machines")) {
            for (const CutMachine &x : db.cutMachines()) arr.append(x.toJson());
        } else if (what == QLatin1String("rules")) {
            for (const CutRule &x : db.cutRules()) arr.append(x.toJson());
        } else if (what == QLatin1String("tasks")) {
            // 设备端 _ApiTasks 只带 machineId（不带 status/batchId/planId）：
            // 按任务组优先级只返回该机台当前应做的组，A 没做完不会看到 B。
            // PC 端远程查询带 status/batchId/planId 字段，仍走原逻辑看全部组。
            const bool deviceStyleRequest = b.contains(QStringLiteral("machineId"))
                && !b.contains(QStringLiteral("status"))
                && !b.contains(QStringLiteral("batchId"))
                && !b.contains(QStringLiteral("planId"));
            const QList<CutTask> list = deviceStyleRequest
                ? db.cutDeviceTasks(b.value(QStringLiteral("machineId")).toInt())
                : db.cutTasks(b.value(QStringLiteral("batchId")).toInt(),
                              b.value(QStringLiteral("machineId")).toInt(),
                              b.value(QStringLiteral("status")).toString(),
                              nullptr, b.value(QStringLiteral("planId")).toInt());
            for (const CutTask &x : list) arr.append(x.toJson());
        } else if (what == QLatin1String("print_logs")) {
            // 标签打印记录：客户端「设置 → 打印记录」只读查询，服务端算三段式任务号
            const QString kw = b.value(QStringLiteral("kw")).toString().trimmed();
            const int plimit = b.value(QStringLiteral("limit")).toInt(1000);
            for (const CutPrintLog &p : db.cutPrintLogs(kw, plimit)) arr.append(p.toJson());
            extra[QStringLiteral("items")] = arr;
            return jsonOk(extra);
        } else if (what == QLatin1String("workload")) {
            const QString sd = b.value(QStringLiteral("startDate")).toString();
            const QString ed = b.value(QStringLiteral("endDate")).toString();
            const bool byOp = b.value(QStringLiteral("byOperator")).toBool();
            for (const CutWorkloadRow &w : db.cutWorkload(sd, ed, byOp))
                arr.append(w.toJson());
            extra[QStringLiteral("items")] = arr;
            return jsonOk(extra);
        } else if (what == QLatin1String("crimp_drawings")) {
            for (const CrimpDrawing &d : db.cutCrimpDrawings(b.value(QStringLiteral("model")).toString()))
                arr.append(d.toJson());
            extra[QStringLiteral("items")] = arr;
            return jsonOk(extra);
        } else if (what == QLatin1String("crimp_progress")) {
            // 压接进度：按型号 + 回路前缀查任务组 A/B/C/D 的任务
            const QString model = b.value(QStringLiteral("model")).toString().trimmed();
            const QString prefix = b.value(QStringLiteral("prefix")).toString().trimmed().toUpper();
            // 型号可选：只填前缀时列出所有线束型号中匹配该前缀的分支，
            // 便于员工先看出「哪个型号有 B01」。
            if (prefix.isEmpty()) {
                extra[QStringLiteral("items")] = arr;
                return jsonOk(extra);
            }
            const QList<CutTask> all = db.cutTasks(0, 0, QStringLiteral("all"));
            for (const CutTask &t : all) {
                if (!model.isEmpty() && !t.planName.contains(model, Qt::CaseInsensitive)
                    && !t.batchName.contains(model, Qt::CaseInsensitive)) continue;
                if (!t.circuit.trimmed().toUpper().startsWith(prefix)) continue;
                arr.append(t.toJson());
            }
            extra[QStringLiteral("items")] = arr;
            return jsonOk(extra);
        } else if (what == QLatin1String("crimp_plans")) {
            // 压接页首屏数据：按线束计划（型号 / 计划时间）分组，组内是全部回路。
            // 派工中的计划带进度（待生产/进行中/已完成 + 机台/操作员/完成时间），
            // 历史计划只给回路清单用于查图，不带进度。
            const QList<CutPlan> plans = db.cutPlans();
            const QList<CutTask> allTasks = db.cutTasks(0, 0, QStringLiteral("all"));
            // planId → (回路大写作 key → 该回路汇总任务)
            QHash<int, QMap<QString, QJsonObject>> byPlan;
            // 计划任务总数/已完成数，用于判断「派工中但已全部完成」→ 历史计划
            QHash<int, int> taskTotalByPlan, taskDoneByPlan;
            for (const CutTask &t : allTasks) {
                if (t.planId > 0) {
                    ++taskTotalByPlan[t.planId];
                    if (t.status == 3) ++taskDoneByPlan[t.planId];
                }
                const QString ck = t.circuit.trimmed().toUpper();
                if (ck.isEmpty()) continue;
                QMap<QString, QJsonObject> &m = byPlan[t.planId];
                if (m.contains(ck)) {
                    QJsonObject o = m.value(ck);
                    o[QStringLiteral("count")] = o.value(QStringLiteral("count")).toInt() + 1;
                    // 同一回路多条任务时取最靠后的状态展示
                    if (t.status > o.value(QStringLiteral("status")).toInt()) {
                        o[QStringLiteral("status")] = t.status;
                        o[QStringLiteral("statusText")] = CutTask::statusText(t.status);
                        o[QStringLiteral("machineId")] = t.machineId;
                        o[QStringLiteral("operator")] = t.operName;
                        o[QStringLiteral("finishedAt")] = t.finishedAt;
                    }
                    // 明细字段取第一条任务即可（同一回路的截面/端子等来自同一条 cut_item）
                    for (const QString &key : { QStringLiteral("section"), QStringLiteral("color"),
                         QStringLiteral("wireLength"), QStringLiteral("terminalLeft"),
                         QStringLiteral("terminalRight"), QStringLiteral("workLeft"),
                         QStringLiteral("workRight"), QStringLiteral("material") }) {
                        if (!o.contains(key)) o[key] = t.toJson().value(key);
                    }
                    m[ck] = o;
                } else {
                    QJsonObject o = t.toJson();   // 带出截面/颜色/长度/端子/压前作业等明细
                    o[QStringLiteral("circuit")] = t.circuit.trimmed();
                    o[QStringLiteral("status")] = t.status;
                    o[QStringLiteral("statusText")] = CutTask::statusText(t.status);
                    o[QStringLiteral("machineId")] = t.machineId;
                    o[QStringLiteral("operator")] = t.operName;
                    o[QStringLiteral("finishedAt")] = t.finishedAt;
                    o[QStringLiteral("count")] = 1;
                    m[ck] = o;
                }
            }
            for (const CutPlan &p : plans) {
                QJsonObject o = p.toJson();
                o[QStringLiteral("label")] = p.label();
                QJsonArray cs;
                int done = 0, total = 0;
                const QMap<QString, QJsonObject> m = byPlan.value(p.id);
                if (!m.isEmpty()) {
                    for (auto it = m.constBegin(); it != m.constEnd(); ++it) {
                        if (cs.size() >= 1000) break;   // 单计划回路过多时截断，避免网页卡顿
                        const int st = it.value().value(QStringLiteral("status")).toInt();
                        cs.append(it.value());
                        ++total;
                        if (st == 3) ++done;
                    }
                } else if (p.harnessId > 0) {
                    // 从未派工/已撤回的历史计划：回路取线束母版明细（按导入顺序），不带进度
                    QHash<QString, bool> seen;
                    for (const CutItem &it : db.cutItems(p.harnessId)) {
                        if (cs.size() >= 1000) break;
                        const QString c = it.circuit.trimmed();
                        if (c.isEmpty() || seen.contains(c.toUpper())) continue;
                        seen[c.toUpper()] = true;
                        QJsonObject cj = it.toJson();
                        cj[QStringLiteral("circuit")] = c;
                        cj[QStringLiteral("status")] = -1;
                        cj[QStringLiteral("statusText")] = QStringLiteral("未派工");
                        cs.append(cj);
                        ++total;
                    }
                }
                if (cs.isEmpty()) continue;   // 没有任何回路明细的空计划不在压接页展示
                // 派工中判定与 PC 端「历史计划」页保持一致：
                //   计划处于派工中（cut_plan.dispatching）且任务未全部完成 → 派工中；
                //   撤回派工后任务全部回到 status=0，或任务已全部完成 → 历史计划，不再展示进度
                const int planTasks = taskTotalByPlan.value(p.id, 0);
                const int planDoneTasks = taskDoneByPlan.value(p.id, 0);
                const bool finished = (planTasks > 0 && planDoneTasks == planTasks);
                const bool active = (p.dispatching != 0) && !finished;
                // 网页端压接页分三组：active 派工中（未完成）、pending 待派工（未派工且未完成）、
                // history 历史计划（任务全部完成，无论派工中是否勾过）。
                const QString category = finished ? QStringLiteral("history")
                    : (active ? QStringLiteral("active") : QStringLiteral("pending"));
                o[QStringLiteral("category")] = category;
                o[QStringLiteral("circuits")] = cs;
                o[QStringLiteral("circuitCount")] = total;
                o[QStringLiteral("doneCount")] = done;
                o[QStringLiteral("dispatching")] = active ? 1 : 0;
                o[QStringLiteral("hasProgress")] = active;
                arr.append(o);
            }
            extra[QStringLiteral("items")] = arr;
            return jsonOk(extra);
        } else if (what == QLatin1String("preview_dispatch")) {
            QList<CutTask> preview;
            int fixed = 0, balanced = 0;
            QString previewErr;
            if (!db.cutAutoDispatchPreview(b.value(QStringLiteral("batchId")).toInt(),
                                           &preview, &fixed, &balanced, &previewErr))
                return jsonErr(previewErr.isEmpty() ? QStringLiteral("智能分配预览失败") : previewErr);
            for (const CutTask &x : preview) arr.append(x.toJson());
            extra[QStringLiteral("fixedCount")] = fixed;
            extra[QStringLiteral("balancedCount")] = balanced;
        } else if (what == QLatin1String("plan_preview_dispatch")) {
            QList<CutTask> preview;
            int fixed = 0, balanced = 0;
            QString previewErr;
            // 客户端在「智能分配」弹窗里勾选的机台；为空表示不限制
            QList<int> allowed;
            for (const QJsonValue &v : b.value(QStringLiteral("machineIds")).toArray())
                allowed.append(v.toInt());
            // 本次参与匹配的派单规则字段；空数组表示全部规则字段都不参与。
            // 老客户端不带该参数时仍按全部字段处理。
            QStringList enabledFields;
            if (b.contains(QStringLiteral("ruleFields"))) {
                for (const QJsonValue &v : b.value(QStringLiteral("ruleFields")).toArray())
                    enabledFields.append(v.toString());
            } else {
                enabledFields = CutRule::allFields();
            }
            if (!db.cutPlanDispatchPreview(&preview, &fixed, &balanced, &previewErr,
                                           allowed, enabledFields,
                                           b.value(QStringLiteral("groupByMaterial")).toBool(true),
                                           b.value(QStringLiteral("group")).toString().trimmed().toUpper()))
                return jsonErr(previewErr.isEmpty() ? QStringLiteral("多计划分配预览失败") : previewErr);
            for (const CutTask &x : preview) arr.append(x.toJson());
            extra[QStringLiteral("fixedCount")] = fixed;
            extra[QStringLiteral("balancedCount")] = balanced;
        } else if (what == QLatin1String("cut_code_separators")) {
            extra[QStringLiteral("separators")] = db.cutCodeSeparators();
        }
        extra[QStringLiteral("items")] = arr;
        return jsonOk(extra);
    }
    if (action == QLatin1String("list_users")) {
        QJsonArray arr;
        const auto users = db.listUsers();
        for (const auto &u : users) {
            QJsonObject o;
            o[QStringLiteral("id")] = u.first;
            o[QStringLiteral("name")] = u.second;
            arr.append(o);
        }
        extra[QStringLiteral("items")] = arr;
        return jsonOk(extra);
    }
    // 用户操作日志只在服务器落库，客户端「设置 → 用户日志」通过这里只读查看
    if (action == QLatin1String("list_op_logs")) {
        const QDateTime since = QDateTime::fromString(
            b.value(QStringLiteral("since")).toString(), Qt::ISODate);
        const QString kw = b.value(QStringLiteral("kw")).toString().trimmed();
        const int limit = b.value(QStringLiteral("limit")).toInt(1000);
        QJsonArray arr;
        // 有关键字时查全表，忽略近一周与 1000 条限制
        const QDateTime effectiveSince = kw.isEmpty()
            ? (since.isValid() ? since : QDateTime::currentDateTime().addDays(-7))
            : QDateTime();
        const QList<OpLog> logs = db.opLogs(effectiveSince, kw, limit);
        for (const OpLog &l : logs) {
            QJsonObject o;
            o[QStringLiteral("id")] = l.id;
            o[QStringLiteral("oper")] = l.oper;
            o[QStringLiteral("action")] = l.action;
            o[QStringLiteral("model")] = l.model;
            o[QStringLiteral("name")] = l.name;
            o[QStringLiteral("detail")] = l.detail;
            o[QStringLiteral("created_at")] = l.createdAt.toString(Qt::ISODate);
            arr.append(o);
        }
        extra[QStringLiteral("items")] = arr;
        return jsonOk(extra);
    }
    if (action == QLatin1String("tech_query")) {
        QString err;
        const QJsonArray items = db.techQuery(b.value(QStringLiteral("kind")).toString(),
                                              b.value(QStringLiteral("args")).toObject(), &err);
        if (!err.isEmpty())
            return jsonErr(err);
        extra[QStringLiteral("items")] = items;
        return jsonOk(extra);
    }
    return jsonErr(QStringLiteral("未知的查询操作：%1").arg(action));
}

// 写操作：全部在服务器进程内执行，落到服务器工作路径下的 SQLite 与图纸目录。
// Qt HTTP Server 在主线程串行处理请求，SQLite 连接也在主线程，天然避免并发写冲突。
QHttpServerResponse LanHttpServer::handleWrite(const QHttpServerRequest &req)
{
    QJsonObject b;
    if (!parseBody(req, &b))
        return jsonErr(QStringLiteral("请求格式错误"));
    if (!validToken(b.value(QStringLiteral("token")).toString()))
        return jsonErr(QStringLiteral("登录已失效，请重新登录后再修改数据"));

    const QString action = b.value(QStringLiteral("action")).toString();
    const QString who = accountFromToken(b.value(QStringLiteral("token")).toString());
    recordClient(req.remoteAddress().toString(), who, action);
    DatabaseManager &db = DatabaseManager::instance();
    // 仅本次请求按客户端登录账号记日志；返回时自动还原为服务器本机登录账号
    const OperatorScope opScope(db, who);
    QString err;
    appendLog(QStringLiteral("客户端修改：%1（IP=%2）")
                  .arg(action, req.remoteAddress().toString()));

    if (action == QLatin1String("save_product")) {
        Product p = productFromJson(b.value(QStringLiteral("product")).toObject());
        const int id = db.saveProduct(p, b.value(QStringLiteral("change_note")).toString(),
                                      &err, b.value(QStringLiteral("keep_existing_on_empty")).toBool(true));
        if (id < 0)
            return jsonErr(err.isEmpty() ? QStringLiteral("产品保存失败") : err);
        QJsonObject extra;
        extra[QStringLiteral("id")] = id;
        return jsonOk(extra);
    }
    if (action == QLatin1String("delete_products")) {
        QList<int> ids;
        for (const QJsonValue &v : b.value(QStringLiteral("ids")).toArray())
            ids << v.toInt();
        if (!db.deleteProducts(ids, &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("删除失败") : err);
        return jsonOk();
    }
    if (action == QLatin1String("update_material_code")) {
        if (!db.updateMaterialCode(b.value(QStringLiteral("id")).toInt(-1),
                                   b.value(QStringLiteral("code")).toString(), &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("物料编码更新失败") : err);
        return jsonOk();
    }
    if (action == QLatin1String("set_batch_qty_date")) {
        if (!db.setBatchQtyDate(
                QDate::fromString(b.value(QStringLiteral("date")).toString(), Qt::ISODate), &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("记录批量导入日期失败") : err);
        return jsonOk();
    }
    if (action == QLatin1String("update_quantities")) {
        // 旧客户端不带 log_op，默认仍记日志；批量导入传 false，避免同一型号出现两条日志
        const bool logOp = b.value(QStringLiteral("log_op")).toBool(true);
        if (!db.updateQuantities(b.value(QStringLiteral("id")).toInt(-1),
                                 b.value(QStringLiteral("qty")).toInt(),
                                 b.value(QStringLiteral("min_qty")).toInt(),
                                 b.value(QStringLiteral("max_qty")).toInt(), &err, logOp))
            return jsonErr(err.isEmpty() ? QStringLiteral("数量更新失败") : err);
        return jsonOk();
    }
    if (action == QLatin1String("add_qty_log")) {
        if (!db.addQtyLog(b.value(QStringLiteral("id")).toInt(-1),
                          b.value(QStringLiteral("qty")).toInt(),
                          QDate::fromString(b.value(QStringLiteral("date")).toString(), Qt::ISODate),
                          &err, b.value(QStringLiteral("log_op")).toBool(true)))
            return jsonErr(err.isEmpty() ? QStringLiteral("数量记录失败") : err);
        return jsonOk();
    }
    if (action == QLatin1String("add_batch_qty_log")) {
        if (!db.addBatchQtyOpLog(
                QDate::fromString(b.value(QStringLiteral("date")).toString(), Qt::ISODate),
                b.value(QStringLiteral("qty_count")).toInt(),
                b.value(QStringLiteral("zero_count")).toInt(), &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("批量数量日志失败") : err);
        return jsonOk();
    }
    // 兼容旧版客户端：新版客户端已从只读 /api/data 取列表，此处保留以免旧包读不到数据
    if (action == QLatin1String("list_qty_logs")) {
        QJsonArray arr;
        const QList<QtyLog> list = db.qtyLogsOf(b.value(QStringLiteral("product_id")).toInt(-1));
        for (const QtyLog &l : list) arr.append(qtyLogJson(l));
        QJsonObject extra;
        extra[QStringLiteral("items")] = arr;
        return jsonOk(extra);
    }
    if (action == QLatin1String("update_qty_log")) {
        if (!db.updateQtyLog(b.value(QStringLiteral("id")).toInt(-1),
                             b.value(QStringLiteral("qty")).toInt(), &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("数量日志更新失败") : err);
        return jsonOk();
    }
    if (action == QLatin1String("delete_qty_log")) {
        if (!db.deleteQtyLog(b.value(QStringLiteral("id")).toInt(-1), &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("数量日志删除失败") : err);
        return jsonOk();
    }
    if (action == QLatin1String("add_drawing")) {
        const QByteArray data = QByteArray::fromBase64(
            b.value(QStringLiteral("data")).toString().toLatin1());
        if (data.isEmpty())
            return jsonErr(QStringLiteral("图纸内容为空"));
        const QString upName = b.value(QStringLiteral("filename")).toString();
        QString suffix = QFileInfo(upName).suffix().toLower();
        static const QStringList allowed = {QStringLiteral("jpg"), QStringLiteral("jpeg"),
                                            QStringLiteral("png"), QStringLiteral("bmp"),
                                            QStringLiteral("pdf")};
        if (!allowed.contains(suffix)) suffix = QStringLiteral("jpg");
        // 先写成临时文件，再复用服务端原有的 addDrawing（含去重、命名归档、数据库记录）
        const QString tmp = QDir::tempPath() + QStringLiteral("/nd_upload_%1.%2")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces), suffix);
        QFile f(tmp);
        if (!f.open(QIODevice::WriteOnly))
            return jsonErr(QStringLiteral("服务器无法写入临时文件"));
        f.write(data);
        f.close();
        const QDate date = QDate::fromString(b.value(QStringLiteral("drawing_date")).toString(),
                                             Qt::ISODate);
        const bool ok = db.addDrawing(b.value(QStringLiteral("product_id")).toInt(-1), tmp,
                                      b.value(QStringLiteral("dtype")).toInt(0), date, &err,
                                      upName); // 客户端上传：用客户端那边的原文件名归档
        QFile::remove(tmp);
        if (!ok)
            return jsonErr(err.isEmpty() ? QStringLiteral("图纸保存失败") : err);
        return jsonOk();
    }
    // ERP 库存档案导入：客户端把整份 .xls 以 base64 传上来，服务器落到数据库文件夹
    if (action == QLatin1String("import_stock_archive")) {
        const QByteArray data = QByteArray::fromBase64(
            b.value(QStringLiteral("data")).toString().toLatin1());
        if (data.isEmpty())
            return jsonErr(QStringLiteral("表格内容为空"));
        const QString upName = QFileInfo(
            b.value(QStringLiteral("filename")).toString()).fileName();
        if (upName.isEmpty())
            return jsonErr(QStringLiteral("表格文件名无效"));
        if (QFileInfo(upName).suffix().compare(QStringLiteral("xls"), Qt::CaseInsensitive) != 0)
            return jsonErr(QStringLiteral("仅支持 Excel 97-2003 的 .xls 文件"));
        const QString tmp = QDir::tempPath() + QStringLiteral("/nd_stock_%1.xls")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        QFile f(tmp);
        if (!f.open(QIODevice::WriteOnly))
            return jsonErr(QStringLiteral("服务器无法写入临时文件"));
        const bool written = f.write(data) == data.size();
        f.close();
        if (!written) {
            QFile::remove(tmp);
            return jsonErr(QStringLiteral("服务器写入临时文件失败"));
        }
        const bool ok = db.importStockFile(tmp, upName, &err);
        QFile::remove(tmp);
        if (!ok)
            return jsonErr(err.isEmpty() ? QStringLiteral("库存档案导入失败") : err);
        QJsonObject res;
        res[QStringLiteral("key")] = QFileInfo(upName).completeBaseName();
        return jsonOk(res);
    }
    if (action == QLatin1String("delete_stock_archive")) {
        if (!db.deleteStockBatch(b.value(QStringLiteral("key")).toString(), &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("删除库存档案失败") : err);
        return jsonOk();
    }
    // 工具 → 芯片查询：客户端写操作，validToken 已在 handleWrite 入口统一校验
    if (action == QLatin1String("chip_write")) {
        const QString op = b.value(QStringLiteral("op")).toString();
        if (op == QLatin1String("save")) {
            ChipItem c = ChipItem::fromJson(b);
            if (!db.chipSave(&c, &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("芯片信息保存失败") : err);
            QJsonObject res;
            res[QStringLiteral("id")] = c.id;
            return jsonOk(res);
        }
        if (op == QLatin1String("delete")) {
            if (!db.chipDelete(b.value(QStringLiteral("id")).toInt(-1), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("芯片信息删除失败") : err);
            return jsonOk();
        }
        return jsonErr(QStringLiteral("未知的芯片操作"));
    }
    // 线束 → 模具端子：客户端写操作，validToken 已在 handleWrite 入口统一校验
    if (action == QLatin1String("mold_write")) {
        const QString op = b.value(QStringLiteral("op")).toString();
        if (op == QLatin1String("save")) {
            MoldItem m = MoldItem::fromJson(b);
            if (!db.moldSave(&m, &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("模具信息保存失败") : err);
            QJsonObject res;
            res[QStringLiteral("id")] = m.id;
            return jsonOk(res);
        }
        if (op == QLatin1String("delete")) {
            if (!db.moldDelete(b.value(QStringLiteral("id")).toInt(-1), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("模具信息删除失败") : err);
            return jsonOk();
        }
        return jsonErr(QStringLiteral("未知的模具操作"));
    }
    // 线束下线：客户端写操作，validToken 已在 handleWrite 入口统一校验
    if (action == QLatin1String("cut_write")) {
        const QString op = b.value(QStringLiteral("op")).toString();
        // 设备端自动化日志：逐条追加到服务器「工作路径/数据库/设备日志.txt」，
        // 不写 op_log 表，防止 QT 用户日志页加载大量设备记录卡顿/崩溃。
        if (op == QLatin1String("device_log")) {
            const QString line = b.value(QStringLiteral("line")).toString().trimmed();
            if (!line.isEmpty()) db.appendDeviceLog(line);
            return jsonOk();
        }
        if (op == QLatin1String("import_batch")) {
            CutBatch batch = CutBatch::fromJson(b);
            batch.creator = b.value(QStringLiteral("creator")).toString();
            QList<CutItem> items;
            for (const QJsonValue &v : b.value(QStringLiteral("items")).toArray())
                items.append(CutItem::fromJson(v.toObject()));
            const int id = db.cutImportBatch(batch, items, &err);
            if (id < 0) return jsonErr(err.isEmpty() ? QStringLiteral("下线表导入失败") : err);
            QJsonObject res; res[QStringLiteral("id")] = id;
            return jsonOk(res);
        }
        if (op == QLatin1String("delete_batch")) {
            if (!db.cutDeleteBatch(b.value(QStringLiteral("batchId")).toInt(), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("删除批次失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("create_plan")) {
            const int id = db.cutCreatePlan(b.value(QStringLiteral("harnessId")).toInt(),
                b.value(QStringLiteral("planDate")).toString(),
                b.value(QStringLiteral("creator")).toString(), &err,
                b.value(QStringLiteral("quantity")).toInt(1));
            if (id < 0) return jsonErr(err.isEmpty() ? QStringLiteral("创建计划失败") : err);
            QJsonObject res; res[QStringLiteral("id")] = id;
            return jsonOk(res);
        }
        if (op == QLatin1String("delete_plan")) {
            if (!db.cutDeletePlan(b.value(QStringLiteral("planId")).toInt(), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("删除计划失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("set_plan_dispatching")) {
            if (!db.cutSetPlanDispatching(b.value(QStringLiteral("planId")).toInt(),
                                          b.value(QStringLiteral("on")).toBool(), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("设置派工状态失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("set_plan_quantity")) {
            if (!db.cutSetPlanQuantity(b.value(QStringLiteral("planId")).toInt(),
                                       b.value(QStringLiteral("quantity")).toInt(), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("设置计划数量失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("crimp_upload")) {
            const QByteArray data = QByteArray::fromBase64(
                b.value(QStringLiteral("data")).toString().toLatin1());
            const int id = db.cutSaveCrimpDrawing(b.value(QStringLiteral("model")).toString(),
                                                  b.value(QStringLiteral("name")).toString(),
                                                  data, &err);
            if (id < 0) return jsonErr(err.isEmpty() ? QStringLiteral("上传压接图失败") : err);
            QJsonObject res; res[QStringLiteral("id")] = id;
            return jsonOk(res);
        }
        if (op == QLatin1String("crimp_delete")) {
            if (!db.cutDeleteCrimpDrawing(b.value(QStringLiteral("id")).toInt(), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("删除压接图失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("set_plan_group")) {
            if (!db.cutSetPlanGroup(b.value(QStringLiteral("planId")).toInt(),
                                    b.value(QStringLiteral("group")).toString(), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("调整任务组失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("promote_task_group")) {
            if (!db.cutPromoteTaskGroup(b.value(QStringLiteral("from")).toString(),
                                        b.value(QStringLiteral("to")).toString(), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("提高任务组优先级失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("commit_plan_dispatch")) {
            QList<CutAssign> assigns;
            for (const QJsonValue &v : b.value(QStringLiteral("assigns")).toArray())
                assigns.append(CutAssign::fromJson(v.toObject()));
            if (!db.cutCommitPlanDispatch(assigns, &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("多计划派工失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("rollback_plan_dispatch")) {
            QList<int> planIds;
            for (const QJsonValue &v : b.value(QStringLiteral("planIds")).toArray())
                planIds << v.toInt();
            const int n = db.cutRollbackPlanDispatch(planIds, &err);
            if (!err.isEmpty() && n == 0) return jsonErr(err);
            QJsonObject res; res[QStringLiteral("count")] = n;
            return jsonOk(res);
        }
        if (op == QLatin1String("save_machine")) {
            CutMachine m = CutMachine::fromJson(b);
            if (!db.cutSaveMachine(&m, &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("机器保存失败") : err);
            QJsonObject res; res[QStringLiteral("id")] = m.id;
            return jsonOk(res);
        }
        if (op == QLatin1String("save_rule")) {
            CutRule r = CutRule::fromJson(b);
            if (!db.cutSaveRule(&r, &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("派单规则保存失败") : err);
            QJsonObject res; res[QStringLiteral("id")] = r.id;
            return jsonOk(res);
        }
        if (op == QLatin1String("delete_rule")) {
            if (!db.cutDeleteRule(b.value(QStringLiteral("id")).toInt(-1), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("派单规则删除失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("set_code_separators")) {
            if (!db.setCutCodeSeparators(b.value(QStringLiteral("separators")).toString(), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("分隔词保存失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("dispatch")) {
            QList<int> ids;
            for (const QJsonValue &v : b.value(QStringLiteral("itemIds")).toArray())
                ids.append(v.toInt());
            if (!db.cutDispatch(b.value(QStringLiteral("batchId")).toInt(),
                                b.value(QStringLiteral("machineId")).toInt(), ids,
                                b.value(QStringLiteral("quantity")).toInt(1), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("派工失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("auto_dispatch")) {
            int fixed = 0, balanced = 0;
            if (!db.cutAutoDispatch(b.value(QStringLiteral("batchId")).toInt(),
                                    b.value(QStringLiteral("quantity")).toInt(1),
                                    &fixed, &balanced, &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("智能派工失败") : err);
            QJsonObject res;
            res[QStringLiteral("fixedCount")] = fixed;
            res[QStringLiteral("balancedCount")] = balanced;
            return jsonOk(res);
        }
        if (op == QLatin1String("commit_dispatch")) {
            QList<CutAssign> assigns;
            for (const QJsonValue &v : b.value(QStringLiteral("assigns")).toArray())
                assigns.append(CutAssign::fromJson(v.toObject()));
            if (!db.cutCommitDispatch(b.value(QStringLiteral("batchId")).toInt(), assigns,
                                      b.value(QStringLiteral("quantity")).toInt(1), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("确认派工失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("retask")) {
            if (!db.cutRetask(b.value(QStringLiteral("taskId")).toInt(),
                              b.value(QStringLiteral("machineId")).toInt(), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("任务改派失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("reopen_task")) {
            if (!db.cutReopenTask(b.value(QStringLiteral("taskId")).toInt(), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("任务回退失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("finish_task")) {
            if (!db.cutFinishTask(b.value(QStringLiteral("taskId")).toInt(),
                                  b.value(QStringLiteral("doneQty")).toInt(),
                                  b.value(QStringLiteral("operator")).toString(), &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("任务完成回传失败") : err);
            return jsonOk();
        }
        if (op == QLatin1String("start_task")) {
            const int taskId = b.value(QStringLiteral("taskId")).toInt(-1);
            const int machineId = b.value(QStringLiteral("machineId")).toInt(-1);
            // 设备端把主界面填写的操作员带上来，供「下线任务开始」日志以操作员身份落盘。
            // 该日志已不写 op_log（避免 QT 用户日志页堆设备记录卡死），改由 cutStartTask
            // 追加到「工作路径/数据库/设备日志.txt」，机器名取派工设备名（一号机/三号机）。
            const QString oper = b.value(QStringLiteral("operator")).toString().trimmed();
            OperatorScope deviceOpScope(db, oper.isEmpty() ? who : oper);
            if (!db.cutStartTask(taskId, machineId, &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("任务开始失败") : err);
            QJsonObject res;
            res[QStringLiteral("taskId")] = taskId;
            res[QStringLiteral("status")] = 2;
            return jsonOk(res);
        }
        if (op == QLatin1String("confirm_task")) {
            const int taskId = b.value(QStringLiteral("taskId")).toInt(-1);
            const int machineId = b.value(QStringLiteral("machineId")).toInt(-1);
            const QString oper = b.value(QStringLiteral("operator")).toString().trimmed().isEmpty()
                ? who : b.value(QStringLiteral("operator")).toString().trimmed();
            int doneQty = 0, quantity = 0, status = 0;
            bool finished = false;
            // qty：本次报产条数；设备端点「已完成」传整条剩余数量，一次完成整条任务
            int step = b.value(QStringLiteral("qty")).toInt(1);
            if (step < 1) step = 1;
            if (!db.cutConfirmTask(taskId, machineId, oper, &doneQty, &quantity,
                                   &status, &finished, &err, step))
                return jsonErr(err.isEmpty() ? QStringLiteral("任务确认失败") : err);
            QJsonObject res;
            res[QStringLiteral("taskId")] = taskId;
            res[QStringLiteral("doneQty")] = doneQty;
            res[QStringLiteral("quantity")] = quantity;
            res[QStringLiteral("status")] = status;
            res[QStringLiteral("finished")] = finished;
            return jsonOk(res);
        }
        if (op == QLatin1String("log_print")) {
            if (!db.cutLogPrint(b.value(QStringLiteral("taskId")).toInt(),
                                b.value(QStringLiteral("machineId")).toInt(),
                                b.value(QStringLiteral("operator")).toString(),
                                b.value(QStringLiteral("labelNo")).toString(),
                                b.value(QStringLiteral("copies")).toInt(1),
                                b.value(QStringLiteral("result")).toString(QStringLiteral("success")),
                                &err))
                return jsonErr(err.isEmpty() ? QStringLiteral("打印日志写入失败") : err);
            return jsonOk();
        }
        return jsonErr(QStringLiteral("未知的下线操作"));
    }
    if (action == QLatin1String("update_drawing_meta")) {
        const QDate date = QDate::fromString(b.value(QStringLiteral("drawing_date")).toString(),
                                             Qt::ISODate);
        if (!db.updateDrawingMeta(b.value(QStringLiteral("id")).toInt(-1),
                                  b.value(QStringLiteral("dtype")).toInt(0), date, &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("图纸信息更新失败") : err);
        return jsonOk();
    }
    if (action == QLatin1String("delete_drawing")) {
        if (!db.deleteDrawing(b.value(QStringLiteral("id")).toInt(-1), &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("图纸删除失败") : err);
        return jsonOk();
    }
    if (action == QLatin1String("update_change_log")) {
        if (!db.updateChangeLog(b.value(QStringLiteral("id")).toInt(-1),
                                b.value(QStringLiteral("content")).toString(), &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("更改记录更新失败") : err);
        return jsonOk();
    }
    if (action == QLatin1String("delete_change_log")) {
        if (!db.deleteChangeLog(b.value(QStringLiteral("id")).toInt(-1)))
            return jsonErr(QStringLiteral("更改记录删除失败"));
        return jsonOk();
    }
    if (action == QLatin1String("add_field_config")) {
        if (!db.addFieldConfig(b.value(QStringLiteral("category")).toString(),
                               b.value(QStringLiteral("key")).toString(),
                               b.value(QStringLiteral("label")).toString(), &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("字段添加失败") : err);
        return jsonOk();
    }
    if (action == QLatin1String("delete_field_config")) {
        if (!db.deleteFieldConfig(b.value(QStringLiteral("id")).toInt(-1)))
            return jsonErr(QStringLiteral("字段删除失败"));
        return jsonOk();
    }
    if (action == QLatin1String("add_user")) {
        if (!db.addUser(b.value(QStringLiteral("name")).toString(),
                        b.value(QStringLiteral("password")).toString(), &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("账号添加失败") : err);
        return jsonOk();
    }
    if (action == QLatin1String("delete_user")) {
        if (!db.deleteUser(b.value(QStringLiteral("id")).toInt(-1), &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("账号删除失败") : err);
        return jsonOk();
    }
    if (action == QLatin1String("change_user_password")) {
        if (!db.changeUserPassword(b.value(QStringLiteral("id")).toInt(-1),
                                   b.value(QStringLiteral("password")).toString(), &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("密码修改失败") : err);
        return jsonOk();
    }
    if (action == QLatin1String("tech_write")) {
        if (!db.techWrite(b.value(QStringLiteral("kind")).toString(),
                          b.value(QStringLiteral("args")).toObject(), &err))
            return jsonErr(err.isEmpty() ? QStringLiteral("技术数据写入失败") : err);
        return jsonOk();
    }
    return jsonErr(QStringLiteral("未知的修改操作：%1").arg(action));
}

QByteArray LanHttpServer::apiSyncSchema() const
{
    QJsonObject o;
    o["schema"] = kSyncSchemaVersion;
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

QByteArray LanHttpServer::apiSyncMeta() const
{
    QJsonObject o;
    o["schema"] = kSyncSchemaVersion;
    o["server_time"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    o["storage_root"] = DatabaseManager::instance().storageRoot();
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

// 手机端离线库存页：一次性下发每日结存数量日志，手机端本地按日期算
// 今日/周/月/年用量与趋势图，断网时也能查看；旧版手机不请求该接口，互不影响。
QByteArray LanHttpServer::apiSyncQtyLogs(const QDateTime &since) const
{
    QJsonArray arr;
    for (const QtyLog &l : DatabaseManager::instance().qtyLogsChangedSince(since))
        arr.append(qtyLogJson(l));
    QJsonObject root;
    root[QStringLiteral("schema")] = kSyncSchemaVersion;
    root[QStringLiteral("items")] = arr;
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QByteArray LanHttpServer::apiSyncProducts(const QDateTime &since) const
{
    DatabaseManager &db = DatabaseManager::instance();
    QJsonArray arr;
    for (const Product &p : db.productsChangedSince(since)) {
        QJsonObject o;
        o["id"] = p.id;
        o["category"] = p.category;
        o["material_code"] = p.materialCode;
        o["name"] = p.name;
        o["model"] = p.model;
        o["hw_version"] = p.hwVersion;
        o["sw_version"] = p.swVersion;
        o["remark"] = p.remark;
        o["creator"] = p.creator;
        o["created_at"] = p.createdAt.toString(Qt::ISODate);
        o["updated_at"] = p.updatedAt.toString(Qt::ISODate);
        o["qty"] = p.qty;
        o["min_qty"] = p.minQty;
        o["max_qty"] = p.maxQty;
        QJsonObject ext;
        for (auto it = p.extFields.constBegin(); it != p.extFields.constEnd(); ++it)
            ext[it.key()] = it.value();
        o["ext"] = ext;
        arr.append(o);
    }
    QJsonObject root;
    root["schema"] = kSyncSchemaVersion;
    root["items"] = arr;
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QByteArray LanHttpServer::apiSyncDrawings(const QDateTime &since) const
{
    DatabaseManager &db = DatabaseManager::instance();
    const QString root = QDir::cleanPath(db.storageRoot());
    QJsonArray arr;
    for (const Drawing &d : db.drawingsChangedSince(since)) {
        // 文件已丢失的记录不下发，避免手机端出现“图片未下载或文件缺失”的幽灵条目
        if (!QFileInfo::exists(d.filePath)) continue;
        QJsonObject o;
        o["id"] = d.id;
        o["product_id"] = d.productId;
        o["dtype"] = d.dtype;
        o["format"] = d.format;
        o["drawing_date"] = d.drawingDate.isValid()
                                ? d.drawingDate.toString(Qt::ISODate) : QString();
        o["created_at"] = d.createdAt.toString(Qt::ISODate);
        // 相对 storageRoot 的路径，供 /api/sync/file?path= 拉取，手机端再按自身存储根拼接
        const QString rel = QDir(root).relativeFilePath(QDir::cleanPath(d.filePath));
        o["rel_path"] = rel;
        o["file_name"] = QFileInfo(d.filePath).fileName();
        arr.append(o);
    }
    QJsonObject rootObj;
    rootObj["schema"] = kSyncSchemaVersion;
    rootObj["items"] = arr;
    return QJsonDocument(rootObj).toJson(QJsonDocument::Compact);
}

QByteArray LanHttpServer::apiSyncCategories() const
{
    QJsonArray arr;
    for (const QString &c : DatabaseManager::categories())
        arr.append(c);
    QJsonObject root;
    root["schema"] = kSyncSchemaVersion;
    root["categories"] = arr;
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

// 分类特有字段定义：与网页端 /api/fields 同源（field_config）。
// 手机端据此把 product_ext 里的 field_key 显示成中文标签，并按分类、按 PC 设置的顺序渲染；
// 硬件/软件版本号只属于「控制器」，其它分类不会拿到这两项。
QByteArray LanHttpServer::apiSyncFields() const
{
    QJsonArray arr;
    DatabaseManager &db = DatabaseManager::instance();
    for (const QString &cat : DatabaseManager::categories()) {
        for (const FieldConfig &f : db.fieldConfigs(cat)) {
            QJsonObject o;
            o["category"] = cat;
            o["key"] = f.fieldKey;
            o["label"] = f.fieldLabel;
            o["sort"] = f.sort;
            arr.append(o);
        }
    }
    QJsonObject root;
    root["schema"] = kSyncSchemaVersion;
    root["fields"] = arr;
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QHttpServerResponse LanHttpServer::syncFile(const QString &relPath, const QHttpServerRequest &req) const
{
    if (relPath.isEmpty())
        return QHttpServerResponse(QHttpServerResponder::StatusCode::BadRequest);
    // 手机端用 URLEncoder(application/x-www-form-urlencoded) 编码查询参数：
    //   空格 -> '+'，'/' -> %2F，中文 -> %XX。
    // Qt 的 QUrlQuery::queryItemValue 只解码了中文，'+' 与 %2F 仍原样保留，
    // 因此这里先把 '+' 还原为空格，再做百分号解码（%2F -> '/'）。
    // 否则含空格的路径会变成 "TCU控制器+LNM..."，磁盘上找不到文件，返回 404
    // （表现为：手机端建好了空文件夹，但图纸下载全部失败）。
    QString raw = relPath;
    raw.replace(QLatin1Char('+'), QLatin1Char(' '));
    // 先还原 percent 编码（含 %2F 形式的路径分隔符），再规范化
    const QString relRaw = QUrl::fromPercentEncoding(raw.toUtf8());
    // 规范化相对路径，禁止任何形式的目录回退（含 %2F 编码的 ../）
    const QString rel = QDir::cleanPath(relRaw);
    if (rel.startsWith(QLatin1String("..")) || rel.contains(QLatin1String("/..")))
        return QHttpServerResponse(QHttpServerResponder::StatusCode::Forbidden);
    const QString root = QDir::cleanPath(DatabaseManager::instance().storageRoot());
    const QString abs = QDir::cleanPath(QDir(root).absoluteFilePath(rel));
    // 二次校验：最终绝对路径必须仍在 storageRoot 内部
    if (!abs.startsWith(root))
        return QHttpServerResponse(QHttpServerResponder::StatusCode::Forbidden);
    // 数据库目录位于 storageRoot 内，禁止通过同步接口暴露
    const QString dbDir = QDir::cleanPath(DatabaseManager::instance().dbDirectory());
    if (!dbDir.isEmpty() && abs.startsWith(dbDir))
        return QHttpServerResponse(QHttpServerResponder::StatusCode::Forbidden);
    if (!QFileInfo::exists(abs))
        return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);

    const QString ip = req.remoteAddress().toString();
    const int idx = req.query().queryItemValue(QStringLiteral("i")).toInt();
    const int total = req.query().queryItemValue(QStringLiteral("total")).toInt();
    const QString fname = QFileInfo(abs).fileName();
    recordActivity(ip, total > 0
        ? QStringLiteral("下载图纸 %1/%2：%3").arg(idx).arg(total).arg(fname)
        : QStringLiteral("下载图纸：%3").arg(fname));
    // 仅在真正下发数据（GET）时记录，避免 HEAD 探测也计一行
    if (req.method() != QHttpServerRequest::Method::Head) {
        appendLog(QStringLiteral("正在给手机传输：%1（%2/%3，IP=%4）")
                  .arg(fname).arg(idx).arg(total).arg(ip));
    }

    // HEAD：仅返回大小，供客户端判断是否需下载（不必每次都重传）
    if (req.method() == QHttpServerRequest::Method::Head) {
        const qint64 size = QFileInfo(abs).size();
        QHttpHeaders hdr;
        hdr.append(QHttpHeaders::WellKnownHeader::ContentLength, QByteArray::number(size));
        const QByteArray mime = abs.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive)
            ? QByteArrayLiteral("application/pdf") : QByteArrayLiteral("image/*");
        hdr.append(QHttpHeaders::WellKnownHeader::ContentType, mime);
        // 关闭持久连接：避免 QHttpServer 在同一连接上处理后续请求时的卡死
        hdr.append(QHttpHeaders::WellKnownHeader::Connection, QByteArrayLiteral("close"));
        QHttpServerResponse resp(QHttpServerResponder::StatusCode::Ok);
        resp.setHeaders(hdr);
        return resp;
    }
    // GET：同样关闭持久连接，确保每张图都是独立连接
    QHttpServerResponse resp = QHttpServerResponse::fromFile(abs);
    QHttpHeaders hdr = resp.headers();
    hdr.append(QHttpHeaders::WellKnownHeader::Connection, QByteArrayLiteral("close"));
    resp.setHeaders(hdr);
    return resp;
}

// ===== 版本管理：安装包分发 =====
// 下线机旧客户端不带 arch，默认按 32 位处理（现场 4 台 WinXP 都是 32 位）
static PackageArch archFromRequest(const QHttpServerRequest &req, PackageKind kind)
{
    PackageArch arch = UpdateManager::archFromTag(
        req.query().queryItemValue(QStringLiteral("arch")));
    if (kind == PackageKind::Device && arch == PackageArch::Unknown)
        arch = PackageArch::X86;
    return arch;
}

QHttpServerResponse LanHttpServer::handleUpdateInfo(const QHttpServerRequest &req)
{
    // 兼容旧客户端的空 body；kind=android 走手机 APK，kind=device 走下线机 exe
    QJsonObject b;
    parseBody(req, &b);
    const QString kindStr = b.value(QStringLiteral("kind")).toString();
    PackageKind kind = PackageKind::Pc;
    if (kindStr == QLatin1String("android"))
        kind = PackageKind::Android;
    else if (kindStr == QLatin1String("device"))
        kind = PackageKind::Device;
    PackageArch arch = UpdateManager::archFromTag(b.value(QStringLiteral("arch")).toString());
    if (kind == PackageKind::Device && arch == PackageArch::Unknown)
        arch = PackageArch::X86;
    const UpdateInfo info = UpdateManager::readLocalMeta(kind, arch);
    QJsonObject o;
    o[QStringLiteral("available")] = info.available;
    o[QStringLiteral("version")] = info.version;
    o[QStringLiteral("build_stamp")] = info.buildStamp;
    if (!UpdateManager::archTag(arch).isEmpty())
        o[QStringLiteral("arch")] = UpdateManager::archTag(arch);
    if (!info.arch.isEmpty())
        o[QStringLiteral("arch")] = info.arch;
    o[QStringLiteral("file")] = info.fileName;
    o[QStringLiteral("size")] = info.size;
    o[QStringLiteral("uploaded_at")] = info.uploadedAt;
    o[QStringLiteral("changelog")] = info.changeLog;
    o[QStringLiteral("changelog_web")] = info.webChangeLog;
    o[QStringLiteral("history")] = info.history;
    return jsonOk(o);
}

QHttpServerResponse LanHttpServer::handleUpdateUpload(const QHttpServerRequest &req)
{
    QJsonObject b;
    if (!parseBody(req, &b))
        return jsonErr(QStringLiteral("请求格式错误"));
    const QString token = b.value(QStringLiteral("token")).toString();
    if (!validToken(token))
        return jsonErr(QStringLiteral("登录已失效，请重新登录后再上传安装包"));
    const QString uploader = accountFromToken(token);

    // kind=android 走手机 APK，kind=device 走下线机 exe，其余（含旧客户端未带 kind）按 PC 安装包处理
    const QString kindTag = b.value(QStringLiteral("kind")).toString(QStringLiteral("pc"));
    PackageKind kind = PackageKind::Pc;
    QString ext = QStringLiteral(".exe");
    if (kindTag == QLatin1String("android")) {
        kind = PackageKind::Android;
        ext = QStringLiteral(".apk");
    } else if (kindTag == QLatin1String("device")) {
        kind = PackageKind::Device;
        ext = QStringLiteral(".exe");
    }
    const QString kindLabel = kind == PackageKind::Android ? QStringLiteral("手机安装包")
                            : kind == PackageKind::Device  ? QStringLiteral("下线机安装包")
                                                           : QStringLiteral("PC 安装包");
    const PackageArch arch = UpdateManager::archFromTag(b.value(QStringLiteral("arch")).toString());
    const QString archStr = UpdateManager::archTag(arch);
    if (kind == PackageKind::Device && arch == PackageArch::Unknown)
        return jsonErr(QStringLiteral("下线机安装包必须指定 arch=x86 或 arch=x64"));

    // 只取文件名，杜绝 ../ 之类的路径穿越；必须是对应格式的安装包
    const QString name = QFileInfo(b.value(QStringLiteral("name")).toString()).fileName();
    if (name.isEmpty() || !name.endsWith(ext, Qt::CaseInsensitive))
        return jsonErr(QStringLiteral("安装包文件名不合法"));
    if (kind == PackageKind::Device
        && !UpdateManager::isDevicePackageName(name, arch)) {
        return jsonErr(QStringLiteral("下线机 %1 位安装包文件名须以 -%1.exe 结尾，"
                                      "例如：下线机设备20261120-%1.exe").arg(archStr));
    }
    const qint64 size = static_cast<qint64>(b.value(QStringLiteral("size")).toDouble());
    const qint64 offset = static_cast<qint64>(b.value(QStringLiteral("offset")).toDouble());
    const QByteArray chunk = QByteArray::fromBase64(
        b.value(QStringLiteral("chunk")).toString().toLatin1());
    const bool final = b.value(QStringLiteral("final")).toBool();
    if (size <= 0 || offset < 0 || chunk.isEmpty())
        return jsonErr(QStringLiteral("上传数据不完整"));

    const QString dir = UpdateManager::packageDirectory();
    if (dir.isEmpty() || !QDir().mkpath(dir))
        return jsonErr(QStringLiteral("无法创建服务器安装包目录"));
    const QString part = UpdateManager::partFilePath(kind, arch);

    // 先写 .uploading.part，最后一块成功才替换正式包：上传中断不会破坏现有安装包
    if (offset == 0) {
        QFile::remove(part);
        m_uploadOffset = 0;
        m_uploadName = name;
        m_uploadKind = kindTag;
        m_uploadArch = archStr;
        m_uploadVersion = b.value(QStringLiteral("version")).toString();
        m_uploadStamp = b.value(QStringLiteral("build_stamp")).toString();
        m_uploadChangeLog = b.value(QStringLiteral("changelog")).toString();
        m_uploadWebChangeLog = b.value(QStringLiteral("changelog_web")).toString();
        m_uploadSize = size;
    } else if (offset != m_uploadOffset || name != m_uploadName
               || kindTag != m_uploadKind || archStr != m_uploadArch) {
        return jsonErr(QStringLiteral("上传分块不连续，请重新上传"));
    }

    QFile f(part);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append))
        return jsonErr(QStringLiteral("无法写入上传临时文件"));
    const bool written = f.write(chunk) == chunk.size();
    f.close();
    if (!written) {
        QFile::remove(part);
        m_uploadOffset = 0;
        return jsonErr(QStringLiteral("写入失败，服务器磁盘空间可能不足"));
    }
    m_uploadOffset += chunk.size();

    if (!final) {
        QJsonObject o;
        o[QStringLiteral("offset")] = m_uploadOffset;
        return jsonOk(o);
    }

    const QString target = QDir(dir).filePath(m_uploadName);
    if (m_uploadOffset != m_uploadSize || !QFileInfo::exists(part)) {
        QFile::remove(part);
        m_uploadOffset = 0;
        return jsonErr(QStringLiteral("安装包大小不一致，请重新上传"));
    }
    if (QFile::exists(target) && !QFile::remove(target)) {
        QFile::remove(part);
        m_uploadOffset = 0;
        return jsonErr(QStringLiteral("旧安装包正在被占用，请稍后重试"));
    }
    if (!QFile::rename(part, target)) {
        QFile::remove(part);
        m_uploadOffset = 0;
        return jsonErr(QStringLiteral("安装包保存失败"));
    }
    // 同类型 + 同位数只保留一份；PC 与 Device、x86 与 x64 互不清理
    const QFileInfoList others = QDir(dir).entryInfoList(
        UpdateManager::packageGlobs(kind, arch), QDir::Files);
    for (const QFileInfo &fi : others) {
        if (fi.absoluteFilePath() != target)
            QFile::remove(fi.absoluteFilePath());
    }
    QString err;
    if (!UpdateManager::writeLocalMeta(m_uploadName, m_uploadVersion, m_uploadStamp,
                                       m_uploadSize, &err, kind, arch,
                                       m_uploadChangeLog, m_uploadWebChangeLog)) {
        m_uploadOffset = 0;
        return jsonErr(err.isEmpty() ? QStringLiteral("版本信息写入失败") : err);
    }
    // 安装包上传属于写操作，写入用户日志；更新日志取最终落库值（留空时已自动沿用上次）
    const UpdateInfo finalInfo = UpdateManager::readLocalMeta(kind, arch);
    const QString finalLog = finalInfo.changeLog;
    QJsonArray rows;
    auto addRow = [&rows](const QString &field, const QString &after) {
        QJsonObject r;
        r[QStringLiteral("field")] = field;
        r[QStringLiteral("before")] = QString();
        r[QStringLiteral("after")] = after;
        rows.append(r);
    };
    addRow(QStringLiteral("安装包类型"), kindLabel);
    addRow(QStringLiteral("安装包"), m_uploadName);
    addRow(QStringLiteral("版本"), m_uploadVersion);
    if (!m_uploadStamp.isEmpty()) addRow(QStringLiteral("构建戳"), m_uploadStamp);
    addRow(kind == PackageKind::Pc ? QStringLiteral("PC端更新日志") : QStringLiteral("更新日志"),
           finalLog);
    if (kind == PackageKind::Pc)
        addRow(QStringLiteral("网页端更新日志"), finalInfo.webChangeLog);
    const QString detail = QString::fromUtf8(QJsonDocument(rows).toJson(QJsonDocument::Compact));
    const OperatorScope opScope(DatabaseManager::instance(),
                                uploader.isEmpty() ? QStringLiteral("系统") : uploader);
    DatabaseManager::instance().addOpLog(QStringLiteral("上传安装包"), kindLabel,
                                         m_uploadName, detail);
    m_uploadOffset = 0;
    m_uploadChangeLog.clear();
    m_uploadWebChangeLog.clear();
    return jsonOk();
}

// 浏览器直接打开 /api/update/*/package 时，若没有 Content-Disposition 会把文件保存成
// URL 末段的 "package"（二维码扫码下载就是这种入口）。这里统一声明为附件并带上服务器上的
// 原文件名（含版本号），网页按钮、二维码、浏览器地址栏下载都能得到正确文件名。
// 文件名可能含中文：filename 给纯 ASCII 回退，filename* 按 RFC 5987 传 UTF-8。
static QByteArray attachmentDisposition(const QString &path)
{
    return attachmentDispositionWithName(QFileInfo(path).fileName());
}

// 直接用给定文件名构造 Content-Disposition（RFC 5987 编码中文）
static QByteArray attachmentDispositionWithName(QString name)
{
    name.remove(QLatin1Char('\r')).remove(QLatin1Char('\n'));
    name.replace(QLatin1Char('"'), QLatin1String("'"));
    name.replace(QLatin1Char('\\'), QLatin1String("_"));
    QString fallback = name;
    for (qsizetype i = 0; i < fallback.size(); ++i) {
        if (fallback.at(i).unicode() > 127)
            fallback[i] = QLatin1Char('_');
    }
    return QStringLiteral("attachment; filename=\"%1\"; filename*=UTF-8''%2")
        .arg(fallback, QString::fromLatin1(QUrl::toPercentEncoding(name)))
        .toUtf8();
}

QHttpServerResponse LanHttpServer::handleUpdatePackage(const QHttpServerRequest &req) const
{
    Q_UNUSED(req);
    const QString abs = UpdateManager::localPackagePath();
    if (abs.isEmpty() || !QFileInfo::exists(abs))
        return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
    // fromFile 已带 Content-Length / Content-Type，这里补附件文件名与 Connection
    QHttpServerResponse resp = QHttpServerResponse::fromFile(abs);
    QHttpHeaders hdr = resp.headers();
    hdr.append(QHttpHeaders::WellKnownHeader::ContentDisposition,
               attachmentDisposition(abs));
    hdr.append(QHttpHeaders::WellKnownHeader::Connection, QByteArrayLiteral("close"));
    resp.setHeaders(hdr);
    return resp;
}

// ===== 手机 APK：版本查询与下载（同一局域网内免登录） =====
QHttpServerResponse LanHttpServer::handleAndroidInfo() const
{
    const UpdateInfo info = UpdateManager::readLocalMeta(PackageKind::Android);
    QJsonObject o;
    o[QStringLiteral("available")] = info.available;
    o[QStringLiteral("version")] = info.version;
    o[QStringLiteral("build_stamp")] = info.buildStamp;
    o[QStringLiteral("file")] = info.fileName;
    o[QStringLiteral("size")] = info.size;
    o[QStringLiteral("uploaded_at")] = info.uploadedAt;
    o[QStringLiteral("changelog")] = info.changeLog;
    o[QStringLiteral("history")] = info.history;
    return jsonOk(o);
}

QHttpServerResponse LanHttpServer::handleAndroidPackage() const
{
    const QString abs = UpdateManager::localPackagePath(PackageKind::Android);
    if (abs.isEmpty() || !QFileInfo::exists(abs))
        return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
    // 二维码扫码 / 直接打开下载地址时同样保留原 APK 文件名（含版本号）
    QHttpServerResponse resp = QHttpServerResponse::fromFile(abs);
    QHttpHeaders hdr = resp.headers();
    hdr.append(QHttpHeaders::WellKnownHeader::ContentDisposition,
               attachmentDisposition(abs));
    hdr.append(QHttpHeaders::WellKnownHeader::Connection, QByteArrayLiteral("close"));
    resp.setHeaders(hdr);
    return resp;
}

// 下线机 Device 检查更新：免登录 GET，按 arch=x86|x64 区分
QHttpServerResponse LanHttpServer::handleDeviceInfo(const QHttpServerRequest &req) const
{
    const PackageArch arch = archFromRequest(req, PackageKind::Device);
    const UpdateInfo info = UpdateManager::readLocalMeta(PackageKind::Device, arch);
    QJsonObject o;
    o[QStringLiteral("available")] = info.available;
    o[QStringLiteral("version")] = info.version;
    o[QStringLiteral("build_stamp")] = info.buildStamp;
    o[QStringLiteral("arch")] = UpdateManager::archTag(arch);
    o[QStringLiteral("file")] = info.fileName;
    o[QStringLiteral("size")] = info.size;
    o[QStringLiteral("uploaded_at")] = info.uploadedAt;
    o[QStringLiteral("changelog")] = info.changeLog;
    o[QStringLiteral("history")] = info.history;
    return jsonOk(o);
}

// 下线机 Device 下载安装包：免登录 GET，按 arch=x86|x64 区分
QHttpServerResponse LanHttpServer::handleDevicePackage(const QHttpServerRequest &req) const
{
    const PackageArch arch = archFromRequest(req, PackageKind::Device);
    const QString abs = UpdateManager::localPackagePath(PackageKind::Device, arch);
    if (abs.isEmpty() || !QFileInfo::exists(abs))
        return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
    QHttpServerResponse resp = QHttpServerResponse::fromFile(abs);
    QHttpHeaders hdr = resp.headers();
    hdr.append(QHttpHeaders::WellKnownHeader::ContentDisposition,
               attachmentDisposition(abs));
    hdr.append(QHttpHeaders::WellKnownHeader::Connection, QByteArrayLiteral("close"));
    resp.setHeaders(hdr);
    return resp;
}

bool LanHttpServer::start(quint16 port)
{
    // 监听所有网卡，局域网可访问
    if (!m_tcp->listen(QHostAddress::AnyIPv4, port) || !m_http->bind(m_tcp))
        return false;
    return true;
}

LanHttpServer::SyncActivity LanHttpServer::activity() const
{
    QMutexLocker lock(&m_actMutex);
    return m_activity;
}

void LanHttpServer::recordActivity(const QString &ip, const QString &action) const
{
    QMutexLocker lock(&m_actMutex);
    m_activity.clientIp = ip;
    m_activity.lastSeen = QDateTime::currentDateTime();
    m_activity.action = action;
    m_activity.active = true;
}

void LanHttpServer::recordDevice(const QString &device) const
{
    QMutexLocker lock(&m_actMutex);
    m_activity.deviceName = device;
}

void LanHttpServer::logDailyOp(const QString &action, const QString &name, const QString &oper,
                               const QJsonObject &fields) const
{
    QJsonArray rows;
    for (auto it = fields.constBegin(); it != fields.constEnd(); ++it) {
        QJsonObject row;
        row[QStringLiteral("field")] = it.key();
        row[QStringLiteral("before")] = QString();
        row[QStringLiteral("after")] = it.value().toString();
        rows.append(row);
    }
    const QString detail = QString::fromUtf8(
        QJsonDocument(rows).toJson(QJsonDocument::Compact));
    DatabaseManager::instance().addOpLogOncePerDay(action, name, oper, detail);
}

void LanHttpServer::recordMobileSync(const QHttpServerRequest &req, const QString &api) const
{
    const QString rawIp = req.remoteAddress().toString();
    const QString ip = rawIp.startsWith(QStringLiteral("::ffff:")) ? rawIp.mid(7) : rawIp;
    QJsonObject fields;
    fields[QStringLiteral("IP")] = ip;
    fields[QStringLiteral("接口")] = api;
    fields[QStringLiteral("状态")] = QStringLiteral("已同步");
    logDailyOp(QStringLiteral("手机端同步"), QStringLiteral("手机端同步"),
               QStringLiteral("系统"), fields);
}

void LanHttpServer::recordClient(const QString &ip, const QString &account, const QString &action) const
{
    // 归一化 IPv4-mapped IPv6 地址（::ffff:192.168.x.x → 192.168.x.x）
    const QString k = ip.startsWith(QStringLiteral("::ffff:")) ? ip.mid(7) : ip;
    {
        QMutexLocker lock(&m_clientMutex);
        ClientConn &c = m_clients[k];
        c.ip = k;
        if (!account.isEmpty())
            c.account = account;
        c.lastSeen = QDateTime::currentDateTime();
        c.lastAction = action;
    }

    QJsonObject fields;
    fields[QStringLiteral("IP")] = k;
    fields[QStringLiteral("账号/设备")] = account.isEmpty() ? QStringLiteral("（未登录）") : account;
    fields[QStringLiteral("动作")] = action;
    // 有设备名/账号时只写名称，不写 IP；确实拿不到名称才回退到 IP
    const bool isDevice = account.startsWith(QStringLiteral("设备:"));
    const QString devName = isDevice ? account.mid(3).trimmed() : QString();
    fields[QStringLiteral("状态")] = isDevice
        ? (devName.isEmpty()
            ? QStringLiteral("下线机设备 %1 已连接").arg(k)
            : QStringLiteral("下线机 %1 已连接").arg(devName))
        : account.isEmpty()
            ? QStringLiteral("客户端 %1 已连接（未登录）").arg(k)
            : QStringLiteral("客户端 %1 已连接").arg(account);
    if (isDevice)
        logDailyOp(QStringLiteral("下线机端连接"), QStringLiteral("下线机设备端"),
                   QStringLiteral("系统"), fields);
    else
        logDailyOp(QStringLiteral("客户机端连接"), QStringLiteral("客户机端"),
                   QStringLiteral("系统"), fields);
}

QString LanHttpServer::accountFromToken(const QString &token) const
{
    if (token.isEmpty())
        return QString();
    QMutexLocker lk(&m_tokenMutex);
    auto it = m_tokens.constFind(token);
    return it != m_tokens.constEnd() ? it.value().first : QString();
}

QList<LanHttpServer::ClientConn> LanHttpServer::clients() const
{
    QMutexLocker lock(&m_clientMutex);
    QList<ClientConn> out;
    const QDateTime now = QDateTime::currentDateTime();
    for (auto it = m_clients.begin(); it != m_clients.end(); ++it) {
        if (it.value().lastSeen.isValid() && it.value().lastSeen.secsTo(now) <= 120)
            out.append(it.value());
    }
    return out;
}

// 网页端（浏览器）来访 IP：单独一套记录，不与手机同步 / PC 客户端混用
void LanHttpServer::recordWebClient(const QString &ip) const
{
    // 归一化 IPv4-mapped IPv6 地址（::ffff:192.168.x.x → 192.168.x.x）
    const QString k = ip.startsWith(QStringLiteral("::ffff:")) ? ip.mid(7) : ip;
    if (k.isEmpty())
        return;
    {
        QMutexLocker lock(&m_webMutex);
        m_webClients.insert(k, QDateTime::currentDateTime());
    }

    QJsonObject fields;
    fields[QStringLiteral("IP")] = k;
    fields[QStringLiteral("状态")] = QStringLiteral("网页端 %1 已连接").arg(k);
    logDailyOp(QStringLiteral("网页端连接"), QStringLiteral("网页端"),
               QStringLiteral("系统"), fields);
}

QStringList LanHttpServer::webClients() const
{
    QMutexLocker lock(&m_webMutex);
    const QDateTime now = QDateTime::currentDateTime();
    QStringList out;
    for (auto it = m_webClients.begin(); it != m_webClients.end(); ) {
        if (!it.value().isValid() || it.value().secsTo(now) > 120)
            it = m_webClients.erase(it);   // 顺手清掉过期记录，避免长期运行无限累积
        else {
            out.append(it.key());
            ++it;
        }
    }
    out.sort();
    return out;
}

void LanHttpServer::appendLog(const QString &line) const
{
    QMutexLocker lock(&m_actMutex);
    const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("hh:mm:ss"));
    m_transferLog.append(QStringLiteral("[%1] %2").arg(ts, line));
    // 限制长度，避免长期运行无限增长
    while (m_transferLog.size() > 500)
        m_transferLog.removeFirst();
}

QString LanHttpServer::transferLog() const
{
    QMutexLocker lock(&m_actMutex);
    return m_transferLog.join(QLatin1Char('\n'));
}

QString LanHttpServer::localHostName() const
{
    return QSysInfo::machineHostName();
}

QList<QPair<QString, QString>> LanHttpServer::localInterfaces() const
{
    QList<QPair<QString, QString>> out;
    for (const QNetworkInterface &iface : QNetworkInterface::allInterfaces()) {
        if (iface.flags() & QNetworkInterface::IsLoopBack)
            continue;
        if (!(iface.flags() & QNetworkInterface::IsUp))
            continue;
        if (iface.addressEntries().isEmpty())
            continue;
        const QString name = iface.humanReadableName();
        for (const QNetworkAddressEntry &e : iface.addressEntries()) {
            const QHostAddress a = e.ip();
            if (a.protocol() == QAbstractSocket::IPv4Protocol)
                out.append({name, a.toString()});
        }
    }
    return out;
}

QByteArray LanHttpServer::apiProducts(const QString &category, const QString &kw, int dtype) const
{
    QJsonArray arr;
    QStringList cats = category.isEmpty() ? DatabaseManager::categories()
                                          : QStringList{category};
    for (const QString &cat : cats) {
        const QList<Product> ps = DatabaseManager::instance().searchProducts(cat, kw, dtype);
        const QList<FieldConfig> extCols = DatabaseManager::instance().fieldConfigs(cat);
        for (const Product &p : ps) {
            QJsonObject o;
            o["id"] = p.id;
            o["category"] = p.category;
            o["material_code"] = p.materialCode;
            o["name"] = p.name;
            o["model"] = p.model;
            o["hw_version"] = p.hwVersion;
            o["sw_version"] = p.swVersion;
            o["remark"] = p.remark;
            o["has_drawing"] = p.hasDrawing;
            // 图纸时间优先，无图纸显示录入日期
            o["drawing_date"] = p.drawingDate.isValid()
                                    ? p.drawingDate.toString(QStringLiteral("yyyy-MM-dd"))
                                    : p.createdAt.toString(QStringLiteral("yyyy-MM-dd"));
            o["created_at"] = p.createdAt.toString(QStringLiteral("yyyy-MM-dd hh:mm"));
            QJsonObject ext;
            for (const FieldConfig &f : extCols)
                ext[f.fieldLabel] = p.extFields.value(f.fieldKey);
            o["ext"] = ext;
            arr.append(o);
        }
    }
    return QJsonDocument(arr).toJson(QJsonDocument::Compact);
}

// 分类特有字段列：「所有类别」（category 为空）不返回任何字段，具体分类返回其已启用字段
QByteArray LanHttpServer::apiFields(const QString &category) const
{
    QJsonArray arr;
    if (!category.isEmpty()) {
        for (const FieldConfig &f : DatabaseManager::instance().fieldConfigs(category)) {
            QJsonObject o;
            o["key"] = f.fieldKey;
            o["label"] = f.fieldLabel;
            arr.append(o);
        }
    }
    QJsonObject root;
    root["fields"] = arr;
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

// 库存页列表：按分类遍历全部产品，带出库存数量、预警阈值与今日/周/年用量。
// 最新数量优先取最近的每日数量记录，没有记录时用产品表里的数量。
QByteArray LanHttpServer::apiStock() const
{
    DatabaseManager &db = DatabaseManager::instance();
    const QDate today = QDate::currentDate();
    const QString todayStr = today.toString(Qt::ISODate);
    const QString weekStr = today.addDays(-6).toString(Qt::ISODate); // 近 7 天（含今天）
    const QString monthStr = today.toString(QStringLiteral("yyyy-MM"));
    const QString yearStr = today.toString(QStringLiteral("yyyy"));
    const QString batchDate = db.batchQtyDate();
    QJsonArray arr;
    for (const QString &cat : DatabaseManager::categories()) {
        const QList<Product> ps = db.searchProducts(cat, QString(), -1);
        for (const Product &p : ps) {
            const QList<QtyLog> logs = db.qtyLogsOf(p.id, nullptr);
            int latest = p.qty;
            if (!logs.isEmpty())
                latest = logs.first().qty; // qtyLogsOf 按日期倒序，首条即最新

            // 与 apiQtyLogs / 网页端 usageOf 完全一致：同一天多条只取最新一条，
            // 按日期升序后用「上一条结存 − 当日结存」推用量（数量上升按 0 计），
            // 差值归属当日，再汇总今日 / 周 / 年用量。
            QMap<QString, int> byDay;
            for (const QtyLog &l : logs) {
                const QString day = l.recordDate.toString(Qt::ISODate);
                if (!day.isEmpty() && !byDay.contains(day))
                    byDay.insert(day, l.qty);
            }
            int prev = -1, dayUse = 0, weekUse = 0, monthUse = 0, yearUse = 0;
            for (auto it = byDay.constBegin(); it != byDay.constEnd(); ++it) {
                if (prev >= 0) {
                    const int use = qMax(0, prev - it.value());
                    const QString &day = it.key();
                    if (day == todayStr) dayUse += use;
                    if (day >= weekStr) weekUse += use;
                    if (day.left(7) == monthStr) monthUse += use;
                    if (day.left(4) == yearStr) yearUse += use;
                }
                prev = it.value();
            }

            QJsonObject o;
            o[QStringLiteral("id")] = p.id;
            o[QStringLiteral("material_code")] = p.materialCode;
            o[QStringLiteral("name")] = p.name;
            o[QStringLiteral("model")] = p.model;
            o[QStringLiteral("category")] = p.category;
            o[QStringLiteral("qty")] = latest;
            o[QStringLiteral("batch_date")] = batchDate;
            o[QStringLiteral("latest_qty_date")] = logs.isEmpty()
                ? QString() : logs.first().recordDate.toString(Qt::ISODate);
            o[QStringLiteral("min_qty")] = p.minQty;
            o[QStringLiteral("max_qty")] = p.maxQty;
            o[QStringLiteral("day_use")] = dayUse;
            o[QStringLiteral("week_use")] = weekUse;
            o[QStringLiteral("month_use")] = monthUse;
            o[QStringLiteral("year_use")] = yearUse;
            arr.append(o);
        }
    }
    return QJsonDocument(arr).toJson(QJsonDocument::Compact);
}

// 每日数量记录：同一天多条只取最新一条，按日期升序返回，供网页端画趋势图与用量统计
QByteArray LanHttpServer::apiQtyLogs(int productId) const
{
    DatabaseManager &db = DatabaseManager::instance();
    const Product p = db.productById(productId);
    QMap<QString, int> byDay;
    const QList<QtyLog> logs = db.qtyLogsOf(productId, nullptr);
    for (const QtyLog &l : logs) {
        const QString day = l.recordDate.toString(Qt::ISODate);
        if (!day.isEmpty() && !byDay.contains(day))
            byDay.insert(day, l.qty);
    }
    QJsonArray arr;
    for (auto it = byDay.constBegin(); it != byDay.constEnd(); ++it) {
        QJsonObject o;
        o[QStringLiteral("date")] = it.key();
        o[QStringLiteral("qty")] = it.value();
        arr.append(o);
    }
    QJsonObject root;
    root[QStringLiteral("id")] = p.id;
    root[QStringLiteral("model")] = p.model;
    root[QStringLiteral("name")] = p.name;
    root[QStringLiteral("qty")] = p.qty;
    root[QStringLiteral("min_qty")] = p.minQty;
    root[QStringLiteral("max_qty")] = p.maxQty;
    root[QStringLiteral("logs")] = arr;
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QByteArray LanHttpServer::apiProductDetail(int id) const
{
    DatabaseManager &db = DatabaseManager::instance();
    const Product p = db.productById(id);
    QJsonObject o;
    o["id"] = p.id;
    o["category"] = p.category;
    o["material_code"] = p.materialCode;
    o["name"] = p.name;
    o["model"] = p.model;
    o["hw_version"] = p.hwVersion;
    o["sw_version"] = p.swVersion;
    o["remark"] = p.remark;
    o["creator"] = p.creator;
    o["created_at"] = p.createdAt.toString(QStringLiteral("yyyy-MM-dd hh:mm"));
    // 特有字段（按该分类配置的字段标签；硬件/软件版本号已归入 ext 机制）
    const QList<FieldConfig> extCols = db.fieldConfigs(p.category);
    QJsonObject ext;
    for (const FieldConfig &f : extCols)
        ext[f.fieldLabel] = p.extFields.value(f.fieldKey);
    o["ext"] = ext;

    QJsonArray drawings;
    for (const Drawing &d : db.drawingsOf(id)) {
        QJsonObject dj;
        dj["id"] = d.id;
        dj["type"] = d.dtype == TypeIssued ? QStringLiteral("下发图") : QStringLiteral("会签图");
        dj["format"] = d.format;
        dj["drawing_date"] = d.drawingDate.toString(QStringLiteral("yyyy-MM-dd"));
        dj["url"] = QStringLiteral("/drawing?id=%1").arg(d.id);
        drawings.append(dj);
    }
    o["drawings"] = drawings;

    QJsonArray logs;
    for (const ChangeLog &c : db.changeLogsOf(id)) {
        QJsonObject cj;
        cj["content"] = c.content;
        cj["oper"] = c.oper;
        cj["time"] = c.createdAt.toString(QStringLiteral("yyyy-MM-dd"));
        logs.append(cj);
    }
    o["change_logs"] = logs;
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

QByteArray LanHttpServer::buildIndexPage() const
{
    // 内嵌只读查询页：分类 + 关键词搜索 + 列表 + 详情/图纸
    // 整页 HTML 拆成两段运行时拼接：MSVC 对单个字符串字面量有长度上限(C2026)
    QByteArray page;
    page += R"HTML(<!DOCTYPE html>
<html lang="zh">
<head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>南都图纸查询</title><link rel="icon" type="image/png" href="/logo.png">
<style>
html,body{height:100%}
/* 页面固定一个显示窗口：header 固定，section 占满剩余高度，左右栏各自内部滚动 */
body{margin:0;background:#2B3046;color:#fff;font-family:"Microsoft YaHei",sans-serif;font-size:14px;display:flex;flex-direction:column;overflow:hidden}
header.hd{display:flex;align-items:center;gap:14px;background:#22293C;padding:10px 18px;border-bottom:1px solid rgba(255,255,255,.08);flex:none}
section{flex:1;min-height:0;display:flex;flex-direction:column}
::-webkit-scrollbar{width:8px;height:8px}
::-webkit-scrollbar-track{background:transparent}
::-webkit-scrollbar-thumb{background:rgba(255,255,255,.2);border-radius:6px}
::-webkit-scrollbar-thumb:hover{background:rgba(255,255,255,.34)}
.logo{width:46px;height:46px;flex:none;object-fit:contain;background:transparent}
.brand{font-size:21px;font-weight:bold;white-space:nowrap}
.hd .logo,.hd .brand{cursor:pointer}
.hd .logo:hover,.hd .brand:hover{opacity:.82}
/* 关于页：隐藏入口（点页头 logo / 标题），不出现在导航里 */
#pageAbout{overflow:auto;padding:26px 30px}
.page-opt{display:inline-flex;align-items:center;gap:6px;margin:0 18px 8px 0;font-size:13px;cursor:pointer}
.page-opt input{width:15px;height:15px;accent-color:#43CF7C;cursor:pointer}
.page-opt-hint{font-size:12px;color:#43CF7C;margin-top:4px}
.about-wrap{max-width:1240px;margin:0 auto;display:grid;grid-template-columns:minmax(0,1.35fr) minmax(320px,0.75fr);gap:16px;align-items:start}
.about-left{display:flex;flex-direction:column;gap:16px;min-width:0}
.about-card{background:#22293C;border:1px solid rgba(255,255,255,.07);border-radius:12px;padding:20px 22px;box-shadow:0 8px 24px rgba(0,0,0,.18)}
.about-logs{background:#20283A;border-color:rgba(67,207,124,.24);max-height:calc(100vh - 60px);overflow:auto;position:sticky;top:4px}
.log-item{border-top:1px solid rgba(255,255,255,.07);padding:12px 0}
.log-item:first-of-type{border-top:none;padding-top:4px}
.log-head{display:flex;align-items:center;justify-content:space-between;gap:10px;margin-bottom:6px}
.log-name{font-size:13px;color:#43CF7C;font-weight:bold}
.log-date{font-size:11px;color:rgba(255,255,255,.45);display:flex;align-items:center;gap:8px;flex-wrap:wrap}
.log-ver{color:rgba(255,255,255,.62)}
.log-badge{background:rgba(67,207,124,.16);color:#43CF7C;border-radius:6px;padding:1px 6px;font-size:10px}
.log-entry{border-top:1px dashed rgba(255,255,255,.08);padding:9px 0}
.log-entry:first-child{border-top:none;padding-top:2px}
.log-body{font-size:12.5px;line-height:1.75;color:rgba(255,255,255,.78);white-space:pre-wrap;word-break:break-word;margin-top:4px}
.log-empty{color:rgba(255,255,255,.38);font-size:12px}
.about-card h2{margin:0 0 12px;font-size:16px;color:#43CF7C}
.about-card h3{margin:0 0 10px;font-size:14px;color:#fff}
.about-card p,.about-card li{color:rgba(255,255,255,.78);font-size:13px;line-height:1.9;margin:0}
.about-card ul{margin:0;padding-left:20px}
.about-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(260px,1fr));gap:16px}
.about-row{display:flex;gap:18px;align-items:flex-start}
.about-meta{color:rgba(255,255,255,.55);font-size:12px;line-height:1.9;min-height:76px;word-break:break-all}
.about-btn{display:inline-block;background:#43CF7C;color:#0B1F14;border:none;border-radius:8px;padding:9px 18px;font-weight:bold;font-size:13px;text-decoration:none;text-align:center;cursor:pointer}
.about-btn:hover{filter:brightness(1.08)}
.about-btn.ghost{background:rgba(255,255,255,.12);color:#fff;font-weight:normal}
.about-btn.off{background:rgba(255,255,255,.09);color:rgba(255,255,255,.4);pointer-events:none}
.about-qr{width:140px;height:140px;flex:none;border-radius:10px;display:flex;align-items:center;justify-content:center;font-size:12px;line-height:1.8;text-align:center}
.about-qr[hidden]{display:none}
.about-qr.ph{background:rgba(255,255,255,.05);border:1px dashed rgba(255,255,255,.22);color:rgba(255,255,255,.45)}
.about-qr.img{background:#fff;border:1px solid rgba(255,255,255,.22);object-fit:contain}
.about-note{color:rgba(255,255,255,.45);font-size:11.5px;line-height:1.7;margin-top:8px;word-break:break-all}
.about-center{text-align:center}
.about-center .about-logo{width:60px;height:60px;object-fit:contain;margin-bottom:10px;background:transparent}
.about-center .about-name{font-size:20px;font-weight:bold;color:#fff}
.about-center .about-ver{margin-top:6px;font-size:14px;color:rgba(255,255,255,.8)}
.about-center .about-contact{margin-top:6px;font-size:13px;line-height:1.9;color:rgba(255,255,255,.72)}
.about-card h3{margin:12px 0 6px}
.about-fn{margin:0;padding-left:0;list-style:none;color:rgba(255,255,255,.78);font-size:13px;line-height:1.9}
.about-fn b,.about-card p b{color:#43CF7C}
@media(max-width:980px){.about-wrap{grid-template-columns:1fr}}
@media(max-width:760px){.about-grid{grid-template-columns:1fr}.about-row{flex-direction:column}}
button.btn-ghost{background:rgba(255,255,255,.12);color:#fff;font-weight:normal}
button.btn-ghost:hover{background:rgba(255,255,255,.2)}
#stockKw{min-width:260px}
.nav{display:flex;gap:6px;margin-left:24px}
.nav div{padding:9px 22px;color:rgba(255,255,255,.6);cursor:pointer;border-bottom:2px solid transparent;font-size:15px}
.nav div.on{color:#fff;border-bottom-color:#1673db;background:rgba(22,115,219,.14)}
.nav div:hover{color:#fff}
.hd-tip{margin-left:auto;color:rgba(255,255,255,.4);font-size:12px}
.bar{display:flex;gap:8px;padding:10px 16px;flex-wrap:wrap;align-items:center;flex:none}
input,select{background:#22293C;border:1px solid rgba(255,255,255,.2);border-radius:8px;color:#fff;padding:7px 10px}
button{background:#43CF7C;border:none;border-radius:8px;color:#0B1F14;padding:8px 18px;font-weight:bold;cursor:pointer}
.tabs{display:flex;gap:4px;padding:0 16px;flex-wrap:wrap;flex:none}
.tabs div{padding:7px 14px;color:rgba(255,255,255,.6);cursor:pointer;border-bottom:2px solid transparent}
.tabs div.on{color:#fff;border-bottom-color:#43CF7C}
main{display:grid;grid-template-columns:1fr 1fr;gap:10px;padding:10px 16px;flex:1;min-height:0;overflow:hidden}
main > div{min-height:0;overflow:auto}
main > div:first-child th{position:sticky;top:0;background:#2B3046;z-index:1}
table{width:100%;border-collapse:collapse;font-size:13px}
th,td{padding:6px 8px;border-bottom:1px solid rgba(255,255,255,.08);text-align:left;white-space:nowrap}
th{color:rgba(255,255,255,.5);font-weight:normal}
tr.sel td{background:rgba(67,207,124,.16)}
tbody tr{cursor:pointer}
#detail{background:#22293C;border-radius:8px;padding:12px;min-height:0}
#detail img{max-width:100%;border-radius:4px;background:#fff}
#detail iframe{width:100%;height:420px;border:none;background:#fff;border-radius:4px}
.muted{color:rgba(255,255,255,.5)}
#detail img{cursor:zoom-in}
.ovl{position:fixed;inset:0;background:rgba(0,0,0,.85);display:none;align-items:center;justify-content:center;z-index:99;cursor:zoom-out}
.ovl img{max-width:96%;max-height:94%;border-radius:4px;background:#fff}
section[hidden]{display:none}
.stock-wrap{display:grid;grid-template-columns:minmax(520px,56%) 1fr;gap:12px;padding:12px 16px;align-items:stretch;flex:1;min-height:0}
.panel{background:#22293C;border:1px solid rgba(255,255,255,.07);border-radius:12px;overflow:hidden;box-shadow:0 8px 24px rgba(0,0,0,.18)}
.panel-head{padding:12px 14px;font-weight:bold;border-bottom:1px solid rgba(255,255,255,.08);display:flex;justify-content:space-between;align-items:center}
.stock-left{display:flex;flex-direction:column;min-height:0}
.panel-body{flex:1;min-height:0;overflow:auto}
#stockTbl th{position:sticky;top:0;background:#22293C;z-index:1}
#stockTbl tbody tr{cursor:pointer}
#stockTbl tbody tr td:first-child{border-left:3px solid transparent}
#stockTbl tr.row-none td{background:rgba(255,255,255,.045);color:#fff}
#stockTbl tr.row-ok td{background:rgba(67,207,124,.14);color:#8ef0bb}
#stockTbl tr.row-ok td:first-child{border-left-color:#43CF7C}
#stockTbl tr.row-low td{background:rgba(224,108,117,.16);color:#ff9aa3}
#stockTbl tr.row-low td:first-child{border-left-color:#E06C75}
#stockTbl tr.row-stale td{background:rgba(199,155,255,.16);color:#dcc6ff}
#stockTbl tr.row-stale td:first-child{border-left-color:#C79BFF}
#stockTbl tr.row-over td{background:rgba(229,192,123,.16);color:#f5d18a}
#stockTbl tr.row-over td:first-child{border-left-color:#E5C07B}
#stockTbl tr.sel td{outline:1px solid rgba(255,255,255,.3);outline-offset:-1px}
.qty-num{font-size:16px;font-weight:bold}
#stockTbl{font-size:12.5px}
#stockTbl th,#stockTbl td{padding:6px 6px}
/* 库存清单：数值列右对齐；表头可点击切换从小到大 / 从大到小 */
#stockTbl th.num,#stockTbl td.num{text-align:right}
#stockTbl th.sortable{cursor:pointer;user-select:none}
#stockTbl th.sortable:hover{color:rgba(255,255,255,.9)}
#stockTbl th.sortable.on{color:#43CF7C}
#stockTbl th .sarr{font-size:11px;margin-left:5px;color:rgba(255,255,255,.32)}
#stockTbl th.sortable.on .sarr{color:#43CF7C}
#stockTbl td.use-day{font-weight:bold}
.head-tools{display:flex;align-items:center;gap:12px}
button.sort-reset{background:rgba(255,255,255,.09);color:rgba(255,255,255,.65);padding:4px 11px;font-size:12px;font-weight:normal;border-radius:6px}
button.sort-reset:hover{background:rgba(255,255,255,.16);color:#fff}
button.sort-reset.on{background:rgba(67,207,124,.18);color:#8ef0bb}
.stock-right{padding:14px;min-height:0;overflow:auto}
.empty{color:rgba(255,255,255,.45);padding:70px 10px;text-align:center;line-height:1.8}
.stock-title{font-size:18px;font-weight:bold}
.stock-sub{color:rgba(255,255,255,.5);font-size:12px;margin-top:5px}
.badge{display:inline-block;padding:3px 11px;border-radius:20px;font-size:12px;margin-left:10px;vertical-align:middle}
.kpis{display:grid;grid-template-columns:repeat(auto-fit,minmax(118px,1fr));gap:10px;margin:16px 0}
.kpi{background:linear-gradient(160deg,rgba(255,255,255,.075),rgba(255,255,255,.02));border:1px solid rgba(255,255,255,.07);border-radius:10px;padding:12px 10px}
.kpi .lab{color:rgba(255,255,255,.55);font-size:12px}
.kpi .val{font-size:25px;font-weight:bold;margin-top:6px;letter-spacing:.5px}
.kpi .sub{color:rgba(255,255,255,.35);font-size:11px;margin-top:3px}
.kpi.g .val{color:#43CF7C}.kpi.b .val{color:#5aa9ff}.kpi.o .val{color:#E5C07B}.kpi.p .val{color:#c79bff}
.chart{background:rgba(0,0,0,.14);border:1px solid rgba(255,255,255,.06);border-radius:10px;padding:12px;margin-top:12px}
.chart h3{margin:0 0 8px;font-size:14px;font-weight:bold;color:rgba(255,255,255,.85)}
.chart svg{width:100%;height:auto;display:block}
.chart .none{color:rgba(255,255,255,.4);text-align:center;padding:40px 0}
.legend{display:flex;gap:16px;flex-wrap:wrap;color:rgba(255,255,255,.45);font-size:11px;margin-top:8px}
/* 图表：整列命中区域 + 自定义数据卡片（替代浏览器原生 title 小黄条） */
.plot{position:relative}
.chart .hit{fill:transparent;pointer-events:all;cursor:crosshair}
.chart .hit:hover{fill:rgba(255,255,255,.045)}
.ctip{position:absolute;z-index:5;display:none;pointer-events:none;min-width:150px;
 background:rgba(30,37,56,.97);border:1px solid rgba(255,255,255,.16);border-radius:10px;
 padding:10px 12px;box-shadow:0 12px 30px rgba(0,0,0,.5)}
.ctip .d{color:rgba(255,255,255,.55);font-size:11px;letter-spacing:.4px;margin-bottom:6px}
.ctip .v{font-size:20px;font-weight:bold;line-height:1.15;white-space:nowrap}
.ctip .v + .v{margin-top:5px}
.ctip .v small{font-size:11px;font-weight:normal;color:rgba(255,255,255,.55);margin-left:8px}
.ctip .s{color:rgba(255,255,255,.62);font-size:11px;margin-top:6px;white-space:nowrap}
.ctip .dot{display:inline-block;width:8px;height:8px;border-radius:50%;margin-right:7px;vertical-align:middle}
@media(max-width:900px){.stock-wrap{grid-template-columns:1fr;grid-template-rows:minmax(0,1fr) minmax(0,1fr)}main{grid-template-columns:1fr;grid-template-rows:minmax(0,1fr) minmax(0,1fr)}.kpis{grid-template-columns:repeat(2,1fr)}}
/* 压接页：左侧回路前缀分支进度，右侧在线查看压接图 PDF */
.crimp-tree{padding:8px 10px;overflow:auto}
.crimp-cat{border:1px solid rgba(255,255,255,.08);border-radius:10px;margin-bottom:10px;background:rgba(255,255,255,.02)}
.crimp-cat-head{display:flex;align-items:center;gap:8px;padding:9px 12px;cursor:pointer;flex-wrap:wrap}
.crimp-cat-head:hover{background:rgba(255,255,255,.045);border-radius:10px}
.crimp-cat-title{font-weight:bold;font-size:13px;color:#43CF7C}
.crimp-cat .caret{color:rgba(255,255,255,.45);font-size:11px;transition:transform .15s;display:inline-block}
.crimp-cat.open>.crimp-cat-head>.caret{transform:rotate(90deg)}
.crimp-cat-body{display:none;padding:0 8px 2px}
.crimp-cat.open>.crimp-cat-body{display:block}
.crimp-plan{border:1px solid rgba(255,255,255,.08);border-radius:10px;margin-bottom:8px;background:rgba(255,255,255,.02)}
.crimp-plan-head{display:flex;align-items:center;gap:8px;padding:9px 12px;cursor:pointer;flex-wrap:wrap}
.crimp-plan-head:hover{background:rgba(255,255,255,.045);border-radius:10px}
.crimp-plan-title{font-weight:600;font-size:13px}
.crimp-plan-meta{color:rgba(255,255,255,.5);font-size:12px}
.crimp-plan .caret,.crimp-prefix .caret{color:rgba(255,255,255,.45);font-size:11px;transition:transform .15s;display:inline-block}
.crimp-plan.open>.crimp-plan-head>.caret,.crimp-prefix.open>.crimp-prefix-head>.caret{transform:rotate(90deg)}
.crimp-circles{display:none;padding:0 10px 10px 24px}
.crimp-plan.open>.crimp-circles{display:block}
.crimp-prefix{border:1px solid rgba(255,255,255,.07);border-radius:8px;margin:4px 0;background:rgba(255,255,255,.018)}
.crimp-prefix-head{display:flex;align-items:center;gap:8px;padding:6px 9px;cursor:pointer;flex-wrap:wrap}
.crimp-prefix-head:hover{background:rgba(255,255,255,.04);border-radius:8px}
.crimp-prefix-title{font-family:Consolas,monospace;font-weight:600;font-size:12px}
.crimp-prefix-circles,.crimp-direct-circles{display:none;grid-template-columns:repeat(auto-fill,minmax(300px,1fr));gap:2px 12px}
.crimp-prefix.open>.crimp-prefix-circles{display:grid;padding:2px 8px 8px 28px}
.crimp-direct-circles{display:grid;padding:2px 0}
.crimp-circle{display:flex;align-items:center;gap:8px;padding:3px 6px;border-radius:6px;cursor:pointer;font-size:12px;white-space:nowrap;overflow:hidden}
.crimp-circle:hover{background:rgba(96,165,250,.14)}
.crimp-circle .c{font-family:Consolas,monospace}
.crimp-tag{font-size:11px;padding:1px 6px;border-radius:999px;background:rgba(255,255,255,.08);color:rgba(255,255,255,.7)}
.crimp-tag.done{background:rgba(52,211,153,.18);color:#8ef0bb}
.crimp-tag.doing{background:rgba(96,165,250,.2);color:#9dd0ff}
.crimp-tag.wait{background:rgba(251,191,36,.16);color:#f5d68a}
.crimp-empty{padding:36px;text-align:center;color:rgba(255,255,255,.45)}
.crimp-pdf{width:100%;height:100%;border:none;background:#fff;border-radius:6px}
.crimp-tools{display:flex;gap:8px;align-items:center;flex-wrap:wrap;margin-bottom:8px}
.crimp-locate{display:block;max-width:100%;height:auto;background:#fff;border-radius:6px;cursor:zoom-in}
#crimpPdfSel{max-width:220px}
#pageCrimp .panel-head{gap:8px}
.crimp-btn{background:#43CF7C;color:#0B1F14;border:none;border-radius:8px;padding:5px 12px;font-size:12px;font-weight:bold;cursor:pointer;white-space:nowrap}
.crimp-btn:hover{filter:brightness(1.08)}
#crimpDetail .detail-title{font-weight:bold;color:#43CF7C;margin-bottom:8px;font-size:12.5px}
#crimpDetail .detail-card{border:1px solid rgba(255,255,255,.07);border-radius:8px;padding:6px 9px;margin-bottom:6px;background:rgba(0,0,0,.12);font-size:12px}
#crimpDetail .detail-card.done{color:#8ef0bb}
#crimpDetail .detail-card.doing{color:#9dd0ff}
#crimpDetail .detail-card.wait{color:#f5d68a}
#crimpDetail .detail-card-head{display:flex;align-items:center;gap:8px;flex-wrap:wrap;margin-bottom:4px}
#crimpDetail .detail-circuit{font-weight:bold;font-size:13px}
#crimpDetail .detail-machine{color:rgba(255,255,255,.75)}
#crimpDetail .detail-card-body{display:flex;flex-wrap:wrap;gap:3px 10px;line-height:1.55;word-break:break-all}
#crimpDetail .detail-field{color:rgba(255,255,255,.82)}
#crimpDetail .detail-field b{color:rgba(255,255,255,.5);font-weight:normal;margin-right:4px}
/* 项目只读状态页 */
#pageLanding{overflow:auto;padding:0 16px 16px}
/* 项目落地页：最左落地项目列表，中间状态/评审，右侧完整项目资料树；窄屏自动退回单栏 */
.land-wrap{width:100%;max-width:1600px;margin:0 auto;box-sizing:border-box;
 display:grid;grid-template-columns:220px minmax(0,1fr) minmax(360px,38%);gap:12px;align-items:start}
.land-head{grid-column:1/-1;background:#22293C;border:1px solid rgba(255,255,255,.07);
 border-radius:12px;padding:12px 14px}
.land-col{display:flex;flex-direction:column;gap:12px;min-width:0}
.land-col-projects{position:sticky;top:8px;max-height:calc(100vh - 90px);overflow:auto}
.land-col-right{min-width:0}
.land-project-item{padding:9px 10px;border-radius:8px;margin-bottom:6px;cursor:pointer;
 background:rgba(255,255,255,.035);border:1px solid rgba(255,255,255,.07)}
.land-project-item:hover{background:rgba(67,207,124,.10);border-color:rgba(67,207,124,.35)}
.land-project-item.active{background:rgba(67,207,124,.16);border-color:#43CF7C}
.land-project-name{font-weight:bold;font-size:13px;color:#E6EDF5;word-break:break-word}
.land-project-meta{font-size:11px;color:rgba(255,255,255,.45);margin-top:3px}
.land-project-status{font-size:11px;color:#8ef0bb;margin-top:3px}
@media(max-width:1100px){.land-wrap{grid-template-columns:1fr}
 .land-col-projects{position:static;max-height:none;overflow:visible}}
.land-title{font-size:18px;font-weight:bold}
.land-sub{color:rgba(255,255,255,.5);font-size:12px;margin-top:4px;line-height:1.8}
.land-cards{display:grid;grid-template-columns:repeat(auto-fit,minmax(210px,1fr));gap:10px}
.land-card{background:#22293C;border:1px solid rgba(255,255,255,.07);border-radius:12px;padding:12px 14px}
.land-card .lab{color:rgba(255,255,255,.5);font-size:12px}
.land-card .val{font-size:16px;font-weight:bold;margin-top:6px;word-break:break-word}
.land-card .val.ok{color:#8ef0bb}.land-card .val.warn{color:#E5C07B}.land-card .val.bad{color:#ff9aa3}
.land-panel{background:#22293C;border:1px solid rgba(255,255,255,.07);border-radius:12px;overflow:hidden}
.land-panel .panel-head{padding:10px 14px;font-weight:bold;border-bottom:1px solid rgba(255,255,255,.08)}
.land-panel .panel-body{padding:8px 12px;overflow:auto}
#pageLanding table{font-size:13px}
#pageLanding th,#pageLanding td{white-space:normal;vertical-align:top}
.land-rich{font-size:13px;line-height:1.8;color:rgba(255,255,255,.82);padding:8px 2px}
.land-rich img{max-width:100%;border-radius:4px;background:#fff}
.land-muted{color:rgba(255,255,255,.45);font-size:12px}
/* 项目资料树：按原目录结构分组，全部只读 */
.land-tree details{background:rgba(255,255,255,.035);border:1px solid rgba(255,255,255,.07);
 border-radius:8px;margin-bottom:6px}
.land-tree summary{cursor:pointer;padding:9px 12px;font-weight:bold;color:#8ef0bb;list-style:none}
.land-tree summary::-webkit-details-marker{display:none}
.land-tree summary:before{content:"▸ ";color:#43CF7C}
.land-tree details[open]>summary:before{content:"▾ "}
.land-tree .land-node{padding:0 12px 10px 24px}
.land-tree .land-sub{border-left:1px solid rgba(255,255,255,.1);padding-left:12px;margin-top:8px}
.land-tree .land-sub-title{color:#43CF7C;font-size:12px;margin-bottom:2px}
.land-tree .land-item{padding:6px 0;border-bottom:1px dashed rgba(255,255,255,.06);
 font-size:13px;line-height:1.7}
.land-tree .land-item:last-child{border-bottom:none}
.land-tree .land-tag{display:inline-block;background:rgba(67,207,124,.16);color:#8ef0bb;
 border-radius:5px;padding:0 6px;font-size:11px;margin-left:6px}
.land-tree .land-tag.off{background:rgba(255,255,255,.08);color:rgba(255,255,255,.5)}
</style></head>
<body>
<div class="ovl" id="ovl" onclick="this.style.display='none'"><img src="" alt=""></div>
<header class="hd">
  <img class="logo" src="/logo.png" alt="南都" onclick="toggleAbout()" title="关于 / 客户端下载">
  <div class="brand" id="brand" onclick="toggleAbout()" title="关于 / 客户端下载">南都图纸查询</div>
  <nav class="nav">
    <div id="navQuery" class="on" onclick="go('query')">查询</div>
    <div id="navStock" onclick="go('stock')">库存</div>
    <div id="navCrimp" onclick="go('crimp')">压接</div>
    <div id="navLanding" onclick="go('landing')">项目</div>
  </nav>
  <span class="hd-tip">只读</span>
</header>
<section id="pageQuery">
<div class="bar">
  <input id="kw" placeholder="型号 / 物料编码 / 名称…" size="30">
  <button onclick="loadList()">搜 索</button>
  <select id="dtype"><option value="-1">图纸：全部</option><option value="0">下发图</option><option value="1">会签图</option></select>
</div>
<div class="tabs" id="tabs"></div>
<main>
  <div><table id="tbl"></table></div>
  <div id="detail"><span class="muted">点击左侧行查看详情与图纸</span></div>
</main>
</section>
<section id="pageStock" hidden>
  <div class="bar">
    <input id="stockKw" placeholder="物料编码 / 名称 / 型号 / 分类…" size="34">
    <button onclick="applyStockFilter()">搜 索</button>
    <button class="btn-ghost" onclick="clearStockFilter()">重 置</button>
    <span class="muted" id="stockHint">输入关键词可快速定位产品并查看数量统计</span>
  </div>
  <div class="stock-wrap">
    <div class="panel stock-left">
      <div class="panel-head"><span>库存清单</span>
        <span class="head-tools"><span class="muted" id="stockCount"></span>
          <button class="sort-reset on" id="btnSortReset" onclick="resetStockSort()">规则排序</button>
        </span></div>
      <div class="panel-body"><table id="stockTbl"></table></div>
    </div>
    <div class="panel stock-right" id="stockRight">
      <div class="empty">点击左侧任意产品<br>查看库存趋势与用量统计</div>
    </div>
  </div>
</section>
<section id="pageCrimp" hidden>
  <div class="bar">
    <input id="crimpModel" list="crimpModelList" placeholder="线束型号（可留空）" size="30">
    <datalist id="crimpModelList"></datalist>
    <input id="crimpPrefix" placeholder="回路或前缀，如 B01" size="16">
    <button onclick="renderCrimpTree()">筛 选</button>
    <button onclick="refreshCrimpStatus()">刷 新</button>
    <span class="muted" id="crimpHint">按线束计划列出全部回路；输入回路/前缀筛选并自动定位 PDF</span>
  </div>
  <div class="stock-wrap">
    <div class="panel stock-left">
      <div class="panel-head"><span>线束计划 / 回路 <span class="badge" id="crimpBadge"></span></span>
        <span class="muted" id="crimpCount"></span></div>
      <div class="panel-body crimp-tree" id="crimpTree"></div>
    </div>
    <div class="panel stock-right" style="display:flex;flex-direction:column;padding:0">
      <div class="panel-head"><span>压接图 PDF</span>
        <span class="head-tools">
          <select id="crimpPdfSel" onchange="onCrimpPdfChange()"><option value="">选择压接图…</option></select>
          <button class="crimp-btn" onclick="openCrimpPdfNewWindow()">新窗口打开</button>
        </span></div>
      <div id="crimpPdfBody" style="padding:10px;flex:1;min-height:0;overflow:auto">
        <div class="empty">选择左侧线束计划或回路<br>自动打开对应压接图并定位</div>
      </div>
      <div id="crimpDetail" style="flex:none;border-top:1px solid rgba(255,255,255,.08);padding:10px 12px;height:42%;overflow:auto">
        <div class="muted">点击左侧前缀或回路，这里显示下线明细</div>
      </div>
    </div>
  </div>
</section>
<section id="pageLanding" hidden>
  <div class="bar">
    <button onclick="loadLanding()">刷 新</button>
    <span class="muted">项目 / 量产导入状态：本页只读，状态由技术部在 PC 端发布，无在线评审或审批入口</span>
  </div>
  <div class="land-wrap" id="landingBody"><div class="empty">正在加载项目状态…</div></div>
</section>
<!-- 隐藏的关于页：只能从页头 logo / 标题进入，导航中不出现 -->
<section id="pageAbout" hidden>
 <div class="about-wrap">
  <div class="about-left">
  <!-- ① 公司信息：与 PC 端「关于」页首同款居中排版 -->
  <div class="about-card about-center">
   <img class="about-logo" src="/logo.png" alt="南都">
   <div class="about-name">南都工作平台</div>
   <div class="about-ver">版本号：__BUILD_DATE__（构建日期）</div>
   <div class="about-contact">河南南都汽车电子有限公司<br>
      河南省南阳市卧龙区天佑产业园 24 号楼 2 楼 / 3 楼 / 4 楼<br>
      开发：侯亚威　18337356560</div>
  </div>

  <!-- ② 网页端怎么用 -->
  <div class="about-card">
   <h2>网页端怎么用</h2>
   <ul>
    <li>「查询」页：按分类浏览，输入型号 / 物料编码 / 名称搜索，可按下发图 / 会签图筛选图纸。</li>
    <li>点击左侧任意一行，右侧显示产品详情、更改记录与图纸；点击图纸可放大预览。</li>
    <li>「库存」页：查看最新数量、今日 / 周 / 月 / 年用量与库存预警；点击表头切换升序 / 降序，点产品看趋势图与用量统计。</li>
    <li>「压接」页：输入回路前缀（如 B01，型号可留空）查看各线束型号下分支是否完成及完成机台；右侧在线查看压接图 PDF。</li>
    <li>「项目」页：只读查看项目状态、评审结论、生产 / 采购 / 质量放行状态，以及全部项目资料——BOM、按零件号的采购图纸与示意图、产品图纸、作业指导书、更改记录、产品评审记录及会后照片；所有内容由技术部在 PC 端维护。</li>
    <li>图表把鼠标移到某一列，即可查看该日期的结存、用量与入库数据。</li>
    <li>本网页为只读查询，数据由服务器主机统一维护；手机端无服务器时也可离线查看，有服务器时同步。</li>
   </ul>
  </div>

  <!-- ③ 页面显示设置：勾选框控制导航页，设置存在本浏览器 localStorage -->
  <div class="about-card">
   <h2>页面显示设置</h2>
   <p class="muted" style="margin:0 0 10px;font-size:12px">勾选需要显示的页面，设置保存在本浏览器（每台电脑可单独设置）。至少保留一个页面。</p>
   <label class="page-opt"><input type="checkbox" id="optQuery" checked onchange="savePagePrefs()"> 图纸查询</label>
   <label class="page-opt"><input type="checkbox" id="optStock" checked onchange="savePagePrefs()"> 库存查询</label>
   <label class="page-opt"><input type="checkbox" id="optCrimp" checked onchange="savePagePrefs()"> 线束压接</label>
   <label class="page-opt"><input type="checkbox" id="optLanding" checked onchange="savePagePrefs()"> 项目</label>
   <div class="page-opt-hint" id="pagePrefsHint">当前显示：全部页面</div>
  </div>

  <!-- ④ 客户端下载 -->
  <div class="about-card">
   <h2>客户端下载（服务器当前版本）</h2>
   <div class="about-grid">
    <div>
     <h3>PC 客户端</h3>
     <div class="about-meta" id="pcMeta">正在读取版本信息…</div>
     <a class="about-btn" id="pcDl" href="/api/update/package" download>下载 PC 客户端</a>
     <div class="about-note">安装包由服务器统一上传，始终指向当前最新 PC 版本。</div>
    </div>
    <div>
     <h3>手机客户端（Android）</h3>
     <div class="about-row">
      <div>
       <div class="about-qr ph" id="apkQr">二维码图片<br>待放置</div>
       <img class="about-qr img" id="apkQrImg" src="/apkqr.png" alt="手机客户端下载二维码" hidden
            onload="this.hidden=false;document.getElementById('apkQr').hidden=true"
            onerror="this.hidden=true;document.getElementById('apkQr').hidden=false">
      </div>
      <div>
       <div class="about-meta" id="apkMeta">正在读取版本信息…</div>
       <a class="about-btn ghost" id="apkDl" href="/api/update/android/package" download>直接下载 APK</a>
      </div>
     </div>
     <div class="about-note" id="apkUrl">扫码地址：—</div>
    </div>
    <div>
     <h3>下线机设备端（AutoIt）</h3>
     <div class="about-meta" id="devMeta">正在读取版本信息…</div>
     <a class="about-btn" id="devDl" href="/api/update/device/package?arch=x86" download>下载设备端</a>
     <div class="about-note">WinXP / Win10 共用一套 x86 包；设备端主界面也可点「检查更新」覆盖安装。</div>
    </div>
   </div>
  </div>

  <!-- ④ 客户端软件功能：与 PC 端「关于」一致 -->
  <div class="about-card">
   <h2>客户端软件功能</h2>
   <h3>未登录用户 · 免登录即可使用</h3>
   <ol class="about-fn">
    <li><b>01</b>　主界面 · 图纸检索：按图号、型号或物料编码快速查找图纸及物料编码。</li>
    <li><b>02</b>　主界面 · 右键复制：右击任意单元格可复制该列数据或整行信息；型号列支持一键复制按中小拖规则转换后的编码型号。</li>
    <li><b>03</b>　主界面 · 订单识别：拖入或粘贴线束订单图片，离线 OCR 识别多个型号并批量查询。</li>
    <li><b>04</b>　工具 · 库存查询：管理员导入最新管家婆存货档案后，可快速检索物料名称、规格及存货编号。</li>
    <li><b>05</b>　工具 · 芯片查询：管理员维护重点芯片资料，可随时查询型号参数及相关信息。</li>
    <li><b>06</b>　工具 · 编码转换：按中小拖编码规则转换型号，页面内附规则说明与转换示例。</li>
    <li><b>07</b>　标题栏 · 快捷入口：点击服务器 IP 打开局域网网页端，点击版本号检查程序更新。</li>
   </ol>
   <h3>已登录用户 · 客户端 / 服务器</h3>
   <p><b>客户端</b>　可进行产品录入、数量录入及数据库相关操作。</p>
   <p><b>服务器</b>　除客户端功能外，还可进行账号管理、Excel 批量导入、手机同步、工作路径设置、备份还原等系统配置。</p>
   <h3>手机端 / 网页端</h3>
   <p>手机端：离线同步数据库，随时在手机上查看产品信息；扫码识别物料号后，直接展示对应产品详情。</p>
   <p>网页端：局域网内在线查看产品详情与图纸，并统计产品库存。</p>
   <h3>下线机设备端</h3>
   <ol class="about-fn">
    <li><b>01</b>　派工执行：从服务器拉取下线任务，按机台执行开始、填数、打印和完成上报。</li>
    <li><b>02</b>　自动操作：对接现场下线软件自动填写数据；运行中居中提示，可按 ESC 中断。</li>
    <li><b>03</b>　标签打印：TSPL 打印 40mm × 100mm 标签，字体最小 24 号，端子值支持两行显示，按线径分捆打印。</li>
    <li><b>04</b>　自更新与日志：按机台号和设备密钥鉴权，上报打印与设备日志，可检查服务器新版本并覆盖安装。</li>
   </ol>
  </div>

  <!-- ⑤ 技术信息：与 PC 端「关于」一致 -->
  <div class="about-card">
   <h2>技术信息</h2>
   <h3>开发与运行环境</h3>
   <p>Qt 6.8.3 / C++17（MSVC 2022 · MinGW-w64 13.1）<br>
      Qt 组件：Core · Gui · Widgets · Sql · Network · HttpServer · Pdf · PdfWidgets · Svg</p>
   <h3>功能组件</h3>
   <p>数据与服务：SQLite · Qt HttpServer（内嵌网页 + REST API）<br>
      离线 OCR：PaddleOCR-json（PP-OCRv3 中文模型）<br>
      HEIC 解码：libheif 1.23.7 + libde265 1.1.3（QLibrary 动态加载）<br>
      图纸浏览：Qt Pdf / Qt PdfWidgets / Qt Svg<br>
      安装包：Qt Installer Framework 4.11（binarycreator / windeployqt）</p>
   <h3>下线机设备端</h3>
   <p>脚本与编译：AutoIt 3.3.16.1 / Aut2Exe，统一编译为 x86 exe，WinXP 与 Win10 共用<br>
      通信方式：HTTP REST（/api/device/auth、/api/data、/api/write、/api/update/device/*）<br>
      标签打印：TSPL · Deli DL-720C · 40mm × 100mm · 203dpi；Win32 Raw Printer 主链路<br>
      自更新：build_stamp 识别同日重编，校验 HTTP 200 / 文件大小 / PE 头后提权覆盖</p>
  </div>
  </div>
  <!-- 右侧：用户上传安装包时填写的更新日志（PC / 网页 / 手机 / 下线机，含全部历史） -->
  <div class="about-card about-logs">
   <h2>版本更新日志（全部历史）</h2>
   <div class="log-item">
    <div class="log-head"><span class="log-name">PC 客户端</span></div>
    <div class="log-list" id="logPcList">正在读取…</div>
   </div>
   <div class="log-item">
    <div class="log-head"><span class="log-name">网页端</span></div>
    <div class="log-list" id="logWebList">正在读取…</div>
   </div>
   <div class="log-item">
    <div class="log-head"><span class="log-name">手机端（Android）</span></div>
    <div class="log-list" id="logApkList">正在读取…</div>
   </div>
   <div class="log-item">
    <div class="log-head"><span class="log-name">下线机设备端</span></div>
    <div class="log-list" id="logDevList">正在读取…</div>
   </div>
  </div>
 </div>
</section>
<script>
// 直达库存页 / 关于页时先改标题，避免 init 异步取数期间闪一下图纸标题
if(location.search.indexOf("stock")>=0){
 document.getElementById("brand").textContent="南都库存查询";
 document.title="南都库存查询";
}else if(location.search.indexOf("about")>=0){
 document.getElementById("brand").textContent="南都工作平台";
 document.title="南都工作平台";
}
// 与 PC / 手机端一致：搜索行在上、分类行在下；分类首位「所有类别」= 不限分类；
// 搜索范围由当前页签决定，「所有类别」下不显示各分类的特有字段。
const FALLBACK=["控制器","电器盒","开关","传感器","仪表","线束","方向盘"];
let cats=[],curCat="",cols=[];
const tabs=document.getElementById("tabs");
function buildTabs(){
 tabs.innerHTML="";
 const labels=["所有类别"].concat(cats);
 labels.forEach((lb,idx)=>{
  const val=idx===0?"":cats[idx-1];
  const d=document.createElement("div");
  d.textContent=lb;
  if(val===curCat)d.className="on";
  d.onclick=()=>{curCat=val;loadList();buildTabs();};
  tabs.appendChild(d);
 });
}
async function loadList(){
 const kw=document.getElementById("kw").value,dt=document.getElementById("dtype").value;
 const r=await fetch(`/api/products?category=${encodeURIComponent(curCat)}&kw=${encodeURIComponent(kw)}&dtype=${dt}`);
 const list=await r.json();
 // 「所有类别」不返回任何特有字段；具体分类返回该分类配置的字段
 const f=await(await fetch(`/api/fields?category=${encodeURIComponent(curCat)}`)).json();
 cols=(f.fields||[]).map(x=>x.label);
 const all=!curCat;
 const t=document.getElementById("tbl");
 let h="<tr><th>序号</th><th>物料编码</th><th>名称</th><th>型号</th>";
 if(all)h+="<th>分类</th>";
 cols.forEach(c=>h+=`<th>${c}</th>`);
 h+="<th>图纸时间</th><th>备注</th></tr>";
 list.forEach((p,i)=>{
  h+=`<tr data-id="${p.id}" onclick="loadDetail(${p.id},this)"><td>${i+1}</td><td>${p.material_code}</td><td>${p.name}</td><td>${p.model}</td>`;
  if(all)h+=`<td>${p.category||""}</td>`;
  cols.forEach(c=>h+=`<td>${(p.ext||{})[c]||""}</td>`);
  h+=`<td>${p.drawing_date||""}</td><td>${p.remark||""}</td></tr>`;
 });
 t.innerHTML=h;
}
async function loadDetail(id,tr){
 document.querySelectorAll("tr").forEach(x=>x.classList.remove("sel"));tr.classList.add("sel");
 const p=await(await fetch(`/api/product?id=${id}`)).json();
 let h=`<b>${p.name}　${p.model}</b><br><span class="muted">物料编码：${p.material_code}　分类：${p.category||"-"}</span>`;
 const ext=p.ext||{},ek=Object.keys(ext);
 if(ek.length)h+="<br><br><b>特有字段</b><br>"+ek.map(k=>`${k}：${ext[k]||"-"}`).join("<br>");
 h+=`<br><br><b>备注</b><br>${p.remark||"-"}<br><br><b>更改记录</b><br>`;
 (p.change_logs||[]).forEach(c=>h+=`${c.time}　${c.content} —— ${c.oper}<br>`);
 if(!p.change_logs||!p.change_logs.length)h+="<span class='muted'>暂无</span>";
 h+="<br><b>图纸</b>（点击图片可放大查看）<br>";
 (p.drawings||[]).forEach((d,idx)=>{h+=`<div style="margin:6px 0">${d.type} ${d.drawing_date}　`;
  h+=`<button onclick="printDrawing('${d.format}','${d.url}','${idx}')"
       style="background:rgba(67,207,124,0.15);border:1px solid #43CF7C;color:#43CF7C;
              border-radius:4px;padding:2px 8px;font-size:11px;cursor:pointer;margin-left:6px">🖨️ 打印</button>`;
  if(d.format==="pdf")h+=`<a style="color:#43CF7C" href="${d.url}" target="_blank">新窗口打开PDF</a>
    <iframe id="pdfView${idx}" src="${d.url}" style="width:100%;height:480px;border:1px solid #3A4156;border-radius:6px;margin-top:4px"></iframe>`;
  else h+=`<img src="${d.url}" style="max-width:100%;border:1px solid #3A4156;border-radius:6px;margin-top:4px;cursor:zoom-in"
    onclick="document.getElementById('ovl').querySelector('img').src='${d.url}';document.getElementById('ovl').style.display='flex'">`;
  h+="</div>"});
 document.getElementById("detail").innerHTML=h;
 // 详情面板自身滚动，加载后回到顶部
 document.getElementById("detail").scrollTop=0;}

// 网页端打印图纸：
// - PDF：让 iframe 内容执行 print()（浏览器内置 PDF 查看器已带这个能力）
// - 图片：新开空白页 → 注入图片 → window.print()
function printDrawing(format,url,idx){
 if(format==="pdf"){
  const iframe=document.getElementById("pdfView"+idx);
  if(iframe && iframe.contentWindow){
   // iframe 还没加载完 PDF 时等一下
   try{ iframe.contentWindow.focus(); iframe.contentWindow.print(); }catch(e){
    // 跨域时改用新窗口打开
    window.open(url,"_blank").print();
   }
  }else{
   // 找不到 iframe，新窗口打开让浏览器自己打印
   const w=window.open(url,"_blank");
   setTimeout(()=>w && w.print(), 1500);
  }
 }else{
  // 图片：开新窗口放图片 → window.print()
  const img=new Image();
  img.crossOrigin="anonymous";
  img.onload=()=>{
   const w=window.open("","_blank","width=1200,height=900");
   if(!w){ alert("浏览器阻止了弹出窗口，请允许后再试"); return; }
   w.document.write(`
    <html><head><title>打印图纸</title>
    <style>
     @page { margin: 8mm; }
     body  { margin: 0; background: white; }
     img   { max-width: 100%; max-height: 95vh; display: block;
             margin: 0 auto; object-fit: contain; }
    </style></head><body><img src="${url}"></body></html>`);
   w.document.close();
   setTimeout(()=>w.print(), 400);
  };
  img.onerror=()=>{
   // 图片加载失败，降级为新窗口打开原图让用户自己 Ctrl+P
   window.open(url,"_blank");
  };
  img.src=url;
 }
}

document.getElementById("kw").addEventListener("keydown",e=>{if(e.key==="Enter")loadList();});

// ==================== 库存页 ====================
let stockRows=[];
// key=null 为默认「规则排序」（预警等级优先）；否则按数值列排序，dir 1 小→大、-1 大→小
let stockSort={key:null,dir:1};
const SORT_LABEL={qty:"最新数量",day_use:"今日用量",week_use:"周用量",month_use:"月用量",year_use:"年用量"};
let curPage="query",lastPage="query";
// ===== 页面显示设置：本浏览器 localStorage，默认全部显示；至少保留一个 =====
// 新增「项目」页，键版本升到 v2：旧的本机设置不带 landing，避免新页默认被隐藏
const PAGE_PREFS_KEY="nd_page_prefs_v2";
const PAGE_DEFS=[{key:"query",opt:"optQuery",nav:"navQuery"},
                 {key:"stock",opt:"optStock",nav:"navStock"},
                 {key:"crimp",opt:"optCrimp",nav:"navCrimp"},
                 {key:"landing",opt:"optLanding",nav:"navLanding"}];
function loadPagePrefs(){
 let pref=null;
 try{pref=JSON.parse(localStorage.getItem(PAGE_PREFS_KEY));}catch(e){}
 // 未设置过则三个都开；已设置则至少保留一个
 const on={};
 PAGE_DEFS.forEach(d=>{on[d.key]=pref?!!pref[d.key]:true;});
 if(!PAGE_DEFS.some(d=>on[d.key])) on.crimp=true;
 PAGE_DEFS.forEach(d=>{
  const el=document.getElementById(d.opt); if(el)el.checked=on[d.key];
 });
 return on;
}
function applyPagePrefs(){
 const on=loadPagePrefs();
 PAGE_DEFS.forEach(d=>{
  const nav=document.getElementById(d.nav); if(nav)nav.style.display=on[d.key]?"":"none";
 });
 const names=PAGE_DEFS.filter(d=>on[d.key]).map(d=>({query:"图纸查询",stock:"库存查询",crimp:"线束压接",landing:"项目"})[d.key]);
 const hint=document.getElementById("pagePrefsHint");
 if(hint)hint.textContent="当前显示："+(names.length===PAGE_DEFS.length?"全部页面":names.join(" / "));
 return on;
}
function savePagePrefs(){
 const pref={};
 PAGE_DEFS.forEach(d=>{pref[d.key]=document.getElementById(d.opt).checked;});
 // 至少保留一个：取消最后一个勾选时恢复它并提示
 if(!PAGE_DEFS.some(d=>pref[d.key])){
  const last=document.getElementById("optCrimp");
  last.checked=true; pref.crimp=true;
 }
 localStorage.setItem(PAGE_PREFS_KEY,JSON.stringify(pref));
 const on=applyPagePrefs();
 // 若当前页被隐藏，跳到第一个仍显示的页面
 if(curPage!=="about"&&!on[curPage]){
  const first=PAGE_DEFS.find(d=>on[d.key]);
  if(first)go(first.key);
 }
}
function go(pg){
 // 被隐藏的页面不允许进入（关于页除外，设置入口需可达）
 if(pg!=="about"&&pg!=="query"&&pg!=="stock"&&pg!=="crimp"&&pg!=="landing")return;
 // 若目标页被隐藏（设置里取消勾选 / URL 直达已隐藏页），改到第一个仍显示的页面
 if(pg!=="about"){
  const on=loadPagePrefs();
  if(!on[pg]){
   const first=PAGE_DEFS.find(d=>on[d.key]);
   pg=first?first.key:"crimp";
  }
 }
 const q=pg==="query",s=pg==="stock",c=pg==="crimp",a=pg==="about",l=pg==="landing";
 if(!a)lastPage=pg;
 curPage=pg;
 document.getElementById("pageQuery").hidden=!q;
 document.getElementById("pageStock").hidden=!s;
 document.getElementById("pageCrimp").hidden=!c;
 document.getElementById("pageLanding").hidden=!l;
 document.getElementById("pageAbout").hidden=!a;
 document.getElementById("navQuery").className=q?"on":"";
 document.getElementById("navStock").className=s?"on":"";
 document.getElementById("navCrimp").className=c?"on":"";
 document.getElementById("navLanding").className=l?"on":"";
 const title=a?"南都工作平台":(q?"南都图纸查询":(s?"南都库存查询":(l?"南都项目评审":"南都压接查询")));
 document.getElementById("brand").textContent=title;
 document.title=title; // 浏览器标签标题同步切换
 if(s)loadStock(); // 每次切到库存页都重新取数
 if(c)loadCrimpPlans(); // 切到压接页即按线束计划列出全部回路
 if(l)loadLanding(); // 项目只读状态：每次切换重新取数
 if(a)loadAbout();
}
function toggleAbout(){ go(curPage==="about"?lastPage:"about"); }

// ===== 关于页：读取服务器最新版本信息，未上传时禁用下载 =====
function sizeText(n){n=Number(n)||0;return n>1048576?(n/1048576).toFixed(1)+" MB":(n/1024).toFixed(0)+" KB";}
function setPkgUi(prefix,o,fallbackName){
 const ok=!!(o&&o.available);
 const meta=document.getElementById(prefix+"Meta"),dl=document.getElementById(prefix+"Dl");
 const urls={pc:"/api/update/package",apk:"/api/update/android/package",dev:"/api/update/device/package?arch=x86"};
 if(!ok){
  meta.textContent="尚未上传安装包，请联系管理员在服务器上传后再下载。";
  dl.classList.add("off");
  dl.removeAttribute("href");
  return false;
 }
 meta.innerHTML="版本："+esc(o.version||"—")+"<br>文件："+esc(o.file||"—")
  +"<br>大小："+sizeText(o.size)+(o.uploaded_at?"<br>上传："+esc(o.uploaded_at):"");
 dl.classList.remove("off");
 dl.setAttribute("href",urls[prefix]||"#");
 dl.setAttribute("download",o.file||fallbackName);
 return true;
}
// 右侧更新日志：当前版本 + history 数组，按上传时间倒序列出所有版本
function renderLogList(id,o,key){
 const box=document.getElementById(id);
 if(!box)return;
 const field=key||"changelog";
 const entries=[];
 if(o&&(String(o[field]||"").trim()||o.uploaded_at))
  entries.push({uploaded_at:o.uploaded_at||"",version:o.version||"",changelog:o.changelog||"",changelog_web:o.changelog_web||"",current:true});
 if(o&&Array.isArray(o.history)) for(const h of o.history) entries.push(h);
 if(!entries.length){box.innerHTML='<div class="log-empty">暂无更新日志（上传安装包时可填写）</div>';return;}
 // 同一天多次上传只显示当天最新一条：先按上传时间倒序，再按日期（前 10 位）去重
 const sorted=entries.slice().sort((a,b)=>{
  const x=String(a.uploaded_at||""),y=String(b.uploaded_at||"");
  return x<y?1:(x>y?-1:0);
 });
 const seenDays={},daily=[];
 for(const e of sorted){
  const d=String(e.uploaded_at||"").slice(0,10);
  if(d){ if(seenDays[d])continue; seenDays[d]=1; }
  daily.push(e);
 }
 box.innerHTML=daily.map(e=>{
  const text=String(e[field]||e.changelog||"").trim()||"暂无更新日志";
  const date=e.uploaded_at?("更新："+esc(e.uploaded_at)):"更新日期：—";
  const ver=e.version?('<span class="log-ver">'+esc(e.version)+'</span>'):"";
  const badge=e.current?'<span class="log-badge">当前版本</span>':"";
  return '<div class="log-entry"><div class="log-date">'+date+ver+badge+'</div><div class="log-body">'+esc(text)+'</div></div>';
 }).join("");
}
// 静态二维码：内容固定，不随访问地址变化；二维码图片由管理员生成后作为资源打包
const APK_QR_URL="http://192.168.1.233:8080/api/update/android/package";
async function loadAbout(){
 document.getElementById("apkUrl").innerHTML="扫码地址："+esc(APK_QR_URL)
  +"<br>手机与电脑需处于同一局域网；服务器 IP 或端口变更时，请重新生成二维码。";
 try{
  const r=await fetch("/api/update/info",{method:"POST",headers:{"Content-Type":"application/json"},body:"{}"});
  const info=await r.json();
  setPkgUi("pc",info,"南都工作平台_Setup.exe");
  renderLogList("logPcList",info,"changelog");
  renderLogList("logWebList",info,"changelog_web");
 }catch(e){
  document.getElementById("pcMeta").textContent="版本信息读取失败："+e.message;
  renderLogList("logPcList",null);renderLogList("logWebList",null);
 }
 try{
  const info=await(await fetch("/api/update/android/info")).json();
  setPkgUi("apk",info,"ND_DrawingManagement.apk");
  renderLogList("logApkList",info,"changelog");
 }catch(e){
  document.getElementById("apkMeta").textContent="版本信息读取失败："+e.message;
  renderLogList("logApkList",null);
 }
 try{
  const info=await(await fetch("/api/update/device/info?arch=x86")).json();
  setPkgUi("dev",info,"下线机设备x86.exe");
  renderLogList("logDevList",info,"changelog");
 }catch(e){
  document.getElementById("devMeta").textContent="版本信息读取失败："+e.message;
  renderLogList("logDevList",null);
 }
}
function esc(s){return String(s==null?"":s).replace(/[&<>"]/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;"}[c]));}
function fmt(d){return d.getFullYear()+"-"+String(d.getMonth()+1).padStart(2,"0")+"-"+String(d.getDate()).padStart(2,"0");}
function dayOffset(n){const d=new Date();d.setDate(d.getDate()-n);return fmt(d);}
function isStaleQty(p){const b=p.batch_date,l=p.latest_qty_date,q=Number(p.qty)||0;return !!(b&&l&&l<b&&q!==0);}
function staleQtyDays(p){const b=new Date((p.batch_date||"")+"T00:00:00"),l=new Date((p.latest_qty_date||"")+"T00:00:00");return Math.max(1,Math.round((b-l)/86400000));}

// 库存清单顺序：数量陈旧(紫) → 低于下限(红) → 高于上限(黄) → 安全区间内(绿) → 有数量但未设预警 → 其余；
// 组内保持接口返回的原始顺序（分类 / 物料编码）。
function stockRank(p){
 const q=Number(p.qty)||0,mn=Number(p.min_qty)||0,mx=Number(p.max_qty)||0;
 const warn=(mn!==0||mx!==0);
 if(isStaleQty(p))return 0; // 非 0 且批量导入日之后未更新的旧数量，置顶并标紫
 if(warn&&q<mn)return 1;
 if(warn&&q>mx)return 2;
 if(warn)return 3;   // 已设预警且数量在安全区间内（绿色）
 if(q>0)return 4;    // 有数量但未设预警
 return 5;           // 无数量且未设预警
}
)HTML";
    page += R"PAGE2(// ===== 线束压接：按回路前缀查看分支完成进度，右侧查看压接图 =====
const CRIMP_ST={0:"待分配",1:"待生产",2:"进行中",3:"已完成",4:"已作废"};
async function crimpQuery(extra){
 try{
  const body=Object.assign({action:"cut_query"},extra||{});
  const r=await fetch("/api/data",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(body)});
  const j=await r.json();
  return (j&&j.ok&&Array.isArray(j.items))?j.items:[];
 }catch(e){return [];}
}
// ===== 压接页主视图：一级折叠=线束计划（型号/计划时间），二级=该计划全部回路 =====
let crimpPlans=[];      // 服务端 crimp_plans 返回的计划+回路
let crimpDocs=[];        // 压接图列表
let crimpMachineName={}; // machineId → 机台名
let crimpOpen={};        // planId → 是否展开
let crimpGroupOpen={};   // planId:前缀 → 是否展开
// 计划分组：派工中默认展开，待派工/历史计划默认折叠，用户可自行展开
let crimpCatOpen={active:true,pending:false,history:false};
let crimpLoaded=false;
async function loadCrimpPlans(){
 const hint=document.getElementById("crimpHint");
 hint.textContent="正在加载派工中与历史计划的回路…";
 const [plans,docs,machines]=await Promise.all([
  crimpQuery({what:"crimp_plans"}),
  crimpQuery({what:"crimp_drawings"}),
  crimpQuery({what:"machines"})
 ]);
 crimpPlans=plans; crimpDocs=docs; crimpLoaded=true;
 crimpMachineName={}; machines.forEach(m=>{crimpMachineName[m.id]=m.name||m.code;});
 document.getElementById("crimpModelList").innerHTML=
  [...new Set(docs.map(d=>d.model).filter(Boolean))].map(m=>`<option value="${esc(m)}"></option>`).join("");
 hint.textContent="按线束计划列出全部回路；输入回路/前缀筛选并自动定位 PDF";
 renderCrimpTree();
}
// 刷新按钮：只更新「下线完成状态」，不动筛选/展开/PDF/压接图列表。
// 仅重新取 crimp_plans，把每个回路的状态字段合并进现有数据后原位重绘树。
async function refreshCrimpStatus(){
 const hint=document.getElementById("crimpHint");
 hint.textContent="正在刷新下线完成状态…";
 const plans=await crimpQuery({what:"crimp_plans"});
 if(!plans||!plans.length){ hint.textContent="刷新失败，请稍后重试"; return; }
 const byId={}; plans.forEach(p=>{byId[Number(p.id)]=p;});
 crimpPlans.forEach(p=>{
  const np=byId[Number(p.id)];
  if(!np)return;
  p.dispatching=np.dispatching; p.taskGroup=np.taskGroup;
  p.category=np.category;
  p.doneCount=np.doneCount; p.circuitCount=np.circuitCount;
  const fresh={}; (np.circuits||[]).forEach(c=>{fresh[String(c.circuit||"").toUpperCase()]=c;});
  (p.circuits||[]).forEach(c=>{
   const nc=fresh[String(c.circuit||"").toUpperCase()];
   if(!nc)return;
   c.status=nc.status; c.statusText=nc.statusText; c.machineId=nc.machineId;
   c.operator=nc.operator; c.finishedAt=nc.finishedAt; c.count=nc.count;
  });
 });
 const box=document.getElementById("crimpTree");
 const scrollTop=box?box.scrollTop:0;
 renderCrimpTree(true);          // keepOpen：不重新自动筛选/定位 PDF
 if(box)box.scrollTop=scrollTop;
 if(crimpDetailKey.pid) showCrimpDetail(crimpDetailKey.pid,crimpDetailKey.kw);
 hint.textContent="下线完成状态已刷新";
}
let crimpDetailKey={pid:0,kw:""};
// 过滤后的计划列表：派工中在前，同组按计划日期倒序
function crimpFiltered(){
 const model=(document.getElementById("crimpModel").value||"").trim().toUpperCase();
 const kw=(document.getElementById("crimpPrefix").value||"").trim().toUpperCase();
 const plans=[];
 for(const p of crimpPlans){
  if(model&&String(p.name||"").toUpperCase().indexOf(model)<0) continue;
  const cs=(p.circuits||[]).filter(c=>!kw||String(c.circuit||"").toUpperCase().indexOf(kw)>=0);
  if(kw&&!cs.length) continue;
  plans.push({plan:p,circuits:cs,filtering:!!kw});
 }
 const catOrder={active:0,pending:1,history:2};
 plans.sort((a,b)=>((catOrder[a.plan.category]??2)-(catOrder[b.plan.category]??2))
  ||String(b.plan.planDate||"").localeCompare(String(a.plan.planDate||""))
  ||String(a.plan.name||"").localeCompare(String(b.plan.name||"")));
 return {plans:plans,kw:kw};
}
// 回路主干前缀：A01.A → A01；没有分隔符的回路不额外增加折叠层
function crimpCircuitPrefix(circuit){
 const m=String(circuit||"").trim().match(/^(.+?)[.\-_\/]/);
 return m?m[1]:"";
}
// 保持服务端回路顺序，把有前缀的回路与独立回路穿插分组
function crimpCircuitEntries(cs){
 const entries=[],groups={};
 for(const c of cs){
  const prefix=crimpCircuitPrefix(c.circuit);
  if(!prefix){
   let last=entries[entries.length-1];
   if(!last||last.type!=="direct"){ last={type:"direct",circuits:[]}; entries.push(last); }
   last.circuits.push(c);
   continue;
  }
  const key=prefix.toUpperCase();
  if(!groups[key]){ groups[key]={type:"prefix",prefix:prefix,circuits:[]}; entries.push(groups[key]); }
  groups[key].circuits.push(c);
 }
 return entries;
}
function crimpCircuitHtml(p,c,prog){
 const st=Number(c.status);
 const tagCls=st===3?"done":(st===2?"doing":"wait");
 let h=`<span class="crimp-circle" data-pid="${p.id}" data-kw="${esc(c.circuit)}" title="点击在压接图中定位">
  <span class="c">${esc(c.circuit)}</span>`;
 if(prog&&st>=0){
  h+=`<span class="crimp-tag ${tagCls}">${esc(c.statusText||CRIMP_ST[st]||"")}</span>`;
  if(c.machineId) h+=`<span class="crimp-tag">${esc(crimpMachineName[c.machineId]||("机台"+c.machineId))}</span>`;
  if(c.operator) h+=`<span class="crimp-plan-meta">${esc(c.operator)}</span>`;
  if(st===3&&c.finishedAt) h+=`<span class="crimp-plan-meta">${esc(String(c.finishedAt).slice(5,16))}</span>`;
 }
 return h+"</span>";
}
// 右下角回路明细：前缀=该前缀全部子回路，回路=单根
function showCrimpDetail(pid,kw){
 const box=document.getElementById("crimpDetail");
 if(!box)return;
 crimpDetailKey={pid:Number(pid),kw:String(kw||"")};
 const p=crimpPlans.find(x=>Number(x.id)===Number(pid));
 if(!p){box.innerHTML='<div class="muted">未找到该计划</div>';return;}
 const key=String(kw||"").trim().toUpperCase();
 let list=(p.circuits||[]);
 if(key){
  const prefix=crimpCircuitPrefix(key).toUpperCase();
  list=list.filter(c=>{
   const ck=String(c.circuit||"").toUpperCase();
   return ck===key||ck.indexOf(key+".")===0||(prefix&&ck.indexOf(prefix+".")===0);
  });
 }
 const label=key?(list.length>1?`${key} · ${list.length} 条子回路`:`${key} · 回路明细`):"回路明细";
 let h=`<div class="detail-title">${esc(p.label||p.name||"")} — ${esc(label)}</div>`;
 if(!list.length) h+='<div class="muted" style="padding:20px;text-align:center">暂无明细</div>';
 list.forEach(c=>{
  const st=Number(c.status);
  const cls=st===3?"done":(st===2?"doing":"wait");
  const machine=c.machineId?crimpMachineName[c.machineId]||("机台"+c.machineId):"";
  // 卡片式：字段 flex-wrap 自动换行，全部列都在面板宽度内，内容长时自动加高行
  h+=`<div class="detail-card ${cls}">`;
  h+=`<div class="detail-card-head">`;
  h+=`<span class="detail-circuit">${esc(c.circuit)}</span>`;
  h+=`<span class="crimp-tag ${cls}">${esc(c.statusText||CRIMP_ST[st]||"")}</span>`;
  h+=`<span class="detail-machine">${esc(machine)}</span>`;
  h+=`<span>${esc(c.operator||"")}</span>`;
  h+=`<span>${esc(c.finishedAt?String(c.finishedAt).slice(5,16):"")}</span>`;
  h+=`</div><div class="detail-card-body">`;
  const fields=[["截面",c.section],["颜色",c.color],["长度",c.wireLength],
    ["左端子",c.terminalLeft],["右端子",c.terminalRight],
    ["左压前",c.workLeft],["右压前",c.workRight]];
  fields.forEach(f=>{ if(f[1]) h+=`<span class="detail-field"><b>${esc(f[0])}</b>${esc(f[1])}</span>`; });
  h+=`</div></div>`;
 });
 box.innerHTML=h;
}
function renderCrimpTree(keepOpen){
 const kw=(document.getElementById("crimpPrefix").value||"").trim();
 if(kw&&!keepOpen){
  // 输入了回路/前缀：用输入的关键词（前缀）定位，而不是第一条子回路，
  // 这样搜 B01 时定位到 B01 本体，展开后能看到它的全部子回路。
  const f=crimpFiltered();
  if(f.plans.length){
   const p=f.plans[0];
   crimpOpen[p.plan.id]=true;
   showCrimpDetail(p.plan.id,kw);
   openCrimpPlanPdf(p.plan.id,kw);
  }
 }
 const {plans}=crimpFiltered();
 const box=document.getElementById("crimpTree");
 // 有筛选时自动展开含命中结果的分组，避免看不到搜索结果
 if(kw){
  const cats={}; plans.forEach(x=>{cats[x.plan.category||"pending"]=true;});
  Object.keys(cats).forEach(c=>{crimpCatOpen[c]=true;});
 }
 const badge=document.getElementById("crimpBadge");
 const doing=plans.filter(x=>Number(x.plan.dispatching)===1).length;
 const totalCircuits=plans.reduce((s,x)=>s+x.circuits.length,0);
 badge.className="badge "+(doing?"crimp-no":"");
 badge.textContent=doing?`派工中 ${doing} 个计划`:"暂无派工中计划";
 document.getElementById("crimpCount").textContent=`共 ${plans.length} 个计划 / ${totalCircuits} 条回路`;
 if(!plans.length){
  box.innerHTML='<div class="crimp-empty">'+(crimpLoaded?"没有匹配的线束计划，请调整型号或回路前缀":"正在加载…")+'</div>';
  return;
 }
 let h="";
 const CAT_META={active:"派工中",pending:"待派工",history:"历史计划"};
 let curCat="";
 for(const {plan:p,circuits:cs,filtering} of plans){
  const cat=CAT_META[p.category]?p.category:"pending";
  if(cat!==curCat){
   if(curCat) h+=`</div></div>`;
   curCat=cat;
   // 有筛选时自动展开命中的分组；否则按用户上次展开状态（active 默认开）
   const catOpen=Object.prototype.hasOwnProperty.call(crimpCatOpen,cat)
     ?!!crimpCatOpen[cat]:(cat==="active");
   h+=`<div class="crimp-cat${catOpen?" open":""}" data-cat="${cat}">
    <div class="crimp-cat-head" onclick="toggleCrimpCategory('${cat}')">
     <span class="caret">▶</span><span class="crimp-cat-title">${CAT_META[cat]}</span>
     <span class="crimp-plan-meta">${plans.filter(x=>(CAT_META[x.plan.category]?x.plan.category:"pending")===cat).length} 个计划</span>
    </div><div class="crimp-cat-body">`;
  }
  // 只要回路带有真实任务状态（含历史计划），就把状态/机台/操作员一并显示出来
  const prog=(p.circuits||[]).some(c=>Number(c.status)>=0);
  const open=!!crimpOpen[p.id]||(filtering&&cs.length>0);
  const stat=prog?`已完成 ${Number(p.doneCount)}/${Number(p.circuitCount)}`:"历史计划";
  h+=`<div class="crimp-plan${open?" open":""}" data-pid="${p.id}">
   <div class="crimp-plan-head" onclick="toggleCrimpPlan(${p.id})">
    <span class="caret">▶</span>
    <span class="crimp-plan-title">${esc(p.label||p.name)}</span>
    <span class="crimp-plan-meta">${cat==="active"?("派工中"+(p.taskGroup?" · "+esc(p.taskGroup)+" 组":"")):(cat==="pending"?"待派工":"历史")}</span>
    <span class="crimp-plan-meta">${cs.length} 条回路 · ${stat}</span>
    <span style="flex:1"></span>
    <button onclick="event.stopPropagation();openCrimpPlanPdf(${p.id},document.getElementById('crimpPrefix').value)">查看压接图</button>
   </div>
   <div class="crimp-circles">`;
  if(open){
  if(!cs.length) h+=`<span class="crimp-plan-meta">该计划暂无回路明细</span>`;
  // 前缀是否可压接必须依据该前缀的全部子回路，不能只依据筛选后可见的几条
  const allByPrefix={};
  for(const c of (p.circuits||[])){
   const prefix=crimpCircuitPrefix(c.circuit);
   if(!prefix) continue;
   const key=prefix.toUpperCase();
   if(!allByPrefix[key]) allByPrefix[key]=[];
   allByPrefix[key].push(c);
  }
  for(const entry of crimpCircuitEntries(cs)){
   if(entry.type==="direct"){
    h+=`<div class="crimp-direct-circles">${entry.circuits.map(c=>crimpCircuitHtml(p,c,prog)).join("")}</div>`;
    continue;
   }
   const key=entry.prefix.toUpperCase();
   const all=allByPrefix[key]||entry.circuits;
   const done=all.filter(c=>Number(c.status)===3).length;
   const ready=all.length>0&&done===all.length;
   const groupKey=`${p.id}:${key}`;
   const searchKw=kw.toUpperCase();
   const autoOpen=filtering&&(key===searchKw||crimpCircuitPrefix(kw).toUpperCase()===key);
   const groupOpen=Object.prototype.hasOwnProperty.call(crimpGroupOpen,groupKey)
    ?!!crimpGroupOpen[groupKey]:autoOpen;
   const countText=filtering&&entry.circuits.length!==all.length
    ?`${entry.circuits.length}/${all.length} 条子回路`:`${all.length} 条子回路`;
   h+=`<div class="crimp-prefix${groupOpen?" open":""}" data-pid="${p.id}" data-prefix="${esc(entry.prefix)}">
    <div class="crimp-prefix-head" title="点击展开/收起子回路">
     <span class="caret">▶</span>
     <span class="crimp-prefix-title">${esc(entry.prefix)}</span>
     <span class="crimp-plan-meta">${countText}</span>`;
   if(prog){
    h+=`<span class="crimp-plan-meta">已完成 ${done}/${all.length}</span>
     <span class="crimp-tag ${ready?"done":"wait"}">${ready?"压接已就绪":"下线未完成"}</span>`;
   }
   h+=`</div><div class="crimp-prefix-circles">${groupOpen?entry.circuits.map(c=>crimpCircuitHtml(p,c,prog)).join(""):""}</div></div>`;
  }
  }
  h+=`</div></div>`;
 }
 if(curCat) h+=`</div></div>`;
 box.innerHTML=h;
 // 点击前缀/子回路：先刷新一次下线完成状态（会重绘树），再执行展开/详情/PDF 定位。
 // 注意 refreshCrimpStatus 内部会 renderCrimpTree 重建 DOM，所以先取好参数再 await。
 box.querySelectorAll(".crimp-prefix-head").forEach(el=>{
  el.addEventListener("click",async ()=>{
   const group=el.parentElement;
   const pid=Number(group.getAttribute("data-pid"));
   const prefix=group.getAttribute("data-prefix");
   await refreshCrimpStatus();          // 点击时先刷新状态（只刷状态，不动筛选/PDF列表）
   toggleCrimpGroup(pid,prefix);        // 展开/收起该前缀的全部子回路
   showCrimpDetail(pid,prefix);         // 右下角显示该前缀全部子回路明细
   openCrimpPlanPdf(pid,prefix);        // 右侧打开该计划压接图并定位到前缀
  });
 });
 box.querySelectorAll(".crimp-circle[data-kw]").forEach(el=>{
  el.addEventListener("click",async ()=>{
   const pid=Number(el.getAttribute("data-pid"));
   const kw=el.getAttribute("data-kw");
   await refreshCrimpStatus();          // 点击时先刷新状态
   showCrimpDetail(pid,kw);             // 右下角只显示该回路明细
   openCrimpPlanPdf(pid,kw);
  });
 });
}
function toggleCrimpCategory(cat){
 crimpCatOpen[cat]=!crimpCatOpen[cat];
 renderCrimpTree(true);
}
function toggleCrimpPlan(pid){
 crimpOpen[pid]=!crimpOpen[pid];
 renderCrimpTree(true);
}
function toggleCrimpGroup(pid,prefix){
 const key=`${pid}:${String(prefix||"").toUpperCase()}`;
 crimpGroupOpen[key]=!crimpGroupOpen[key];
 renderCrimpTree(true);
}
// 打开某计划的压接图；kw 非空时定位到该回路/前缀
async function openCrimpPlanPdf(pid,kw){
 const p=crimpPlans.find(x=>Number(x.id)===Number(pid));
 if(!p)return;
 const hint=document.getElementById("crimpHint");
 const sel=document.getElementById("crimpPdfSel");
 const model=String(p.name||"").trim();
 const docs=crimpDocs.filter(d=>String(d.model||"").trim().toUpperCase()===model.toUpperCase());
 if(!docs.length){
  sel.innerHTML='<option value="">未绑定压接图</option>';
  document.getElementById("crimpPdfBody").innerHTML=
   `<div class="empty">型号 ${esc(model)} 还没有绑定压接图<br>请在 PC 端「线束压接」上传后再试</div>`;
  hint.textContent=`未找到型号 ${model} 的压接图`;
  return;
 }
 sel.innerHTML=docs.map(d=>`<option value="${d.id}">${esc(d.fileName)}</option>`).join("");
 sel.value=String(docs[0].id);
 const key=String(kw||"").trim();
 // 回退前缀：优先用搜索框的值，否则取回路编号「.」前的主干（B01.A → B01）
 const boxKw=(document.getElementById("crimpPrefix").value||"").trim();
 crimpPrefixKw=boxKw||key.split(/[.\-_\/]/)[0];
 await jumpCrimp(key);
}
// 当前定位用的回路/前缀（PDF 未定位到时回退用）
let crimpPrefixKw="";
function onCrimpPdfChange(){ jumpCrimp(crimpPrefixKw); }
async function crimpSearchPages(id,kw){
 try{
  const r=await fetch(`/api/crimp/search?id=${encodeURIComponent(id)}&kw=${encodeURIComponent(kw)}`,{cache:"no-store"});
  return await r.json();
 }catch(e){return {ok:false,pages:[]};}
}
// 打开 iframe；page>0 时带上 #page=N，kw 非空时带 #search=kw（Chromium 内置 PDF 查看器支持跳页与高亮）
function showCrimpPdf(page,kw){
 const id=document.getElementById("crimpPdfSel").value;
 const body=document.getElementById("crimpPdfBody");
 if(!id){
  body.innerHTML='<div class="empty">选择压接图后在线查看<br>搜索回路前缀会自动定位到对应页</div>';
  return;
 }
 const kwKey=(kw||"").trim();
 if(kwKey){
  // 优先显示服务端渲染的局部放大图（红框标出关键词），点击图片/按钮用新窗口查看
  const loc=`/api/crimp/locate?id=${encodeURIComponent(id)}&kw=${encodeURIComponent(kwKey)}`;
  body.innerHTML=`<div class="crimp-tools"><button class="crimp-btn" onclick="showCrimpFullPdf(${page||1})">查看完整 PDF</button>`
   +`<span class="muted">绿框为「${esc(kwKey)}」位置，点击图片可放大</span></div>`
   +`<img class="crimp-locate" src="${loc}" alt="定位图" onclick="zoomCrimpLocate(this.src)" onerror="this.outerHTML='<div class=crimp-empty>该回路未能在压接图中定位，请查看完整 PDF</div>'">`;
 }else{
  body.innerHTML='<iframe class="crimp-pdf" src="/api/crimp/pdf?id='+encodeURIComponent(id)+'"></iframe>';
 }
}
function showCrimpFullPdf(page){
 const id=document.getElementById("crimpPdfSel").value;
 if(!id)return;
 window.open(`/api/crimp/pdf?id=${encodeURIComponent(id)}#page=${page||1}&zoom=page-width`,"_blank");
}
function openCrimpPdfNewWindow(){
 const id=document.getElementById("crimpPdfSel").value;
 if(!id){ document.getElementById("crimpHint").textContent="请先选择压接图"; return; }
 window.open(`/api/crimp/pdf?id=${encodeURIComponent(id)}`,"_blank");
}
function zoomCrimpLocate(src){
 const ovl=document.getElementById("ovl");
 ovl.querySelector("img").src=src;
 ovl.style.display="flex";
}
// 在 PDF 中定位关键词：先按传入关键词找页码，找不到再回退到查询前缀
async function jumpCrimp(kw){
 const hint=document.getElementById("crimpHint");
 const id=document.getElementById("crimpPdfSel").value;
 if(!id){ hint.textContent="请先在右上角选择压接图，再点左侧回路定位"; return; }
 const key=(kw||"").trim();
 if(!key){ showCrimpPdf(1,""); return; }
 let r=await crimpSearchPages(id,key);
 if((!r.ok||!r.pages||!r.pages.length)&&crimpPrefixKw&&key!==crimpPrefixKw){
  const r2=await crimpSearchPages(id,crimpPrefixKw);
  if(r2.ok&&r2.pages&&r2.pages.length){ r=r2; kw=crimpPrefixKw; }
 }
 if(!r.ok){ hint.textContent="定位失败，请重试"; return; }
 if(!r.hasText){
  hint.textContent="该 PDF 为扫描件（无文字层），无法自动定位，请手动翻页查看";
  showCrimpPdf(0,""); return;
 }
 if(!r.pages||!r.pages.length){
  hint.textContent=`压接图中未包含「${key}」（该回路可能无需压接），已打开完整 PDF`;
  showCrimpPdf(1,"");
  // 在 PDF 上方给出明确提示，避免用户误以为定位失败
  const body=document.getElementById("crimpPdfBody");
  if(body){
   const tip=document.createElement("div");
   tip.className="muted";
   tip.style.cssText="margin-bottom:8px;font-size:12px;color:#43CF7C";
   tip.textContent=`压接图中未找到「${key}」，该回路可能不需压接；已显示完整 PDF，请人工查看。`;
   body.insertBefore(tip,body.firstChild);
  }
  return;
 }
 showCrimpPdf(r.pages[0],kw);
 hint.textContent=`已定位「${kw}」→ 第 ${r.pages[0]} 页，右侧已放大显示（红框为关键词，点击图片可再放大）`
  +(r.pages.length>1?`（共 ${r.pages.length} 页含该关键词：${r.pages.join("、")}）`:"");
}
async function loadStock(){
 let list=[];
 try{list=await(await fetch("/api/stock",{cache:"no-store"})).json();}catch(e){}
 stockRows=Array.isArray(list)?list:[];
 stockRows.sort((a,b)=>stockRank(a)-stockRank(b));
 renderStockTable();
}
function getStockKw(){return (document.getElementById("stockKw").value||"").trim();}
function stockFiltered(){
 const kw=getStockKw().toLowerCase();
 if(!kw)return stockRows.slice();
 return stockRows.filter(p=>[p.material_code,p.name,p.model,p.category]
  .some(v=>String(v==null?"":v).toLowerCase().indexOf(kw)>=0));
}
function sortHead(key,label){
 const on=stockSort.key===key;
 const arrow=on?(stockSort.dir>0?"↑":"↓"):"↕";
 return `<th class="num sortable${on?" on":""}" onclick="onSort('${key}')" title="点击切换从小到大 / 从大到小">${label}<span class="sarr">${arrow}</span></th>`;
}
function onSort(key){
 if(stockSort.key===key)stockSort.dir=-stockSort.dir;
 else{stockSort.key=key;stockSort.dir=1;}
 renderStockTable();
}
function resetStockSort(){
 stockSort={key:null,dir:1};
 renderStockTable();
}
function renderStockTable(){
 const kw=getStockKw(),rows=stockFiltered();
 if(stockSort.key){
  const k=stockSort.key,dir=stockSort.dir;
  rows.sort((a,b)=>((Number(a[k])||0)-(Number(b[k])||0))*dir);
 }
 const alarm=stockRows.filter(p=>stockRank(p)<=1).length; // 陈旧 + 低于下限
 const state=stockSort.key?`按${SORT_LABEL[stockSort.key]}${stockSort.dir>0?"从小到大":"从大到小"}`:"规则排序";
 document.getElementById("stockCount").textContent=(kw?`匹配 ${rows.length} / 共 ${stockRows.length} 项`:`共 ${stockRows.length} 项 · 报警 ${alarm} 项`)+` · ${state}`;
 document.getElementById("btnSortReset").className="sort-reset"+(stockSort.key?"":" on");
 document.getElementById("stockHint").textContent=kw?`已筛出 ${rows.length} 项，点击行查看数量统计`:"输入关键词可快速定位产品并查看数量统计";
 let h="<thead><tr><th>物料编码</th><th>名称</th><th>型号</th>"
  +sortHead("qty","最新数量")+sortHead("day_use","今日用量")
  +sortHead("week_use","周用量")+sortHead("month_use","月用量")
  +sortHead("year_use","年用量")+"</tr></thead><tbody>";
 if(!rows.length)
  h+="<tr><td colspan='8' style='text-align:center;padding:36px;color:rgba(255,255,255,.45)'>"+(kw?"没有匹配的产品":"暂无产品数据")+"</td></tr>";
 rows.forEach(p=>{
  let cls="row-none",qtyText=String(p.qty),stale=isStaleQty(p);
  const mn=Number(p.min_qty)||0,mx=Number(p.max_qty)||0,q=Number(p.qty)||0;
  if(stale){
   cls="row-stale";
   qtyText=`${p.qty}（${staleQtyDays(p)}天前）`;
  }else if(mn!==0||mx!==0){
   if(q<mn)cls="row-low";
   else if(q>mx)cls="row-over";
   else cls="row-ok";
  }
  h+=`<tr data-id="${p.id}" class="${cls}" onclick="loadStockDetail(${p.id},this)"><td>${esc(p.material_code)}</td><td>${esc(p.name)}</td><td>${esc(p.model)}</td><td class="qty-num num">${qtyText}</td><td class="num use-day">${p.day_use||0}</td><td class="num">${p.week_use||0}</td><td class="num">${p.month_use||0}</td><td class="num">${p.year_use||0}</td></tr>`;
 });
 document.getElementById("stockTbl").innerHTML=h+"</tbody>";
}
function applyStockFilter(){
 renderStockTable();
 const rows=[...document.querySelectorAll("#stockTbl tbody tr[data-id]")];
 if(rows.length===1)loadStockDetail(Number(rows[0].dataset.id),rows[0]);
}
function clearStockFilter(){
 document.getElementById("stockKw").value="";
 renderStockTable();
}
document.getElementById("stockKw").addEventListener("keydown",e=>{if(e.key==="Enter")applyStockFilter();});

async function loadStockDetail(id,tr){
 document.querySelectorAll("#stockTbl tr").forEach(x=>x.classList.remove("sel"));
 tr.classList.add("sel");
 const p=stockRows.find(x=>x.id===id)||{};
 let d={logs:[]};
 try{d=await(await fetch("/api/qty_logs?id="+id)).json();}catch(e){}
 renderStock(p,d);
 document.getElementById("stockRight").scrollTop=0; // 切换产品时右侧图表回到顶部
}

// 数据库只存「每日实际结存数量」，用量只能由相邻两次结存推导：
// 用量 = 上一条数量 − 当日数量（减少算消耗）；若数量上升，说明当日有入库/补货，
// 记为 inc，用量按 0 计，不产生负用量、也不冲抵其它日期的用量。
// 差值归属到「当日录入日」，今日/周/月/年用量按该日期汇总。
// 首条记录口径：按记录日期（不是录入时间）2026-11-01 起，第一次录入的结存视为「从 0 入库」；
// 此前的第一次录入属于建立库存（期初建账），既不算用量也不算入库，避免历史补录虚增入库。
const INBOUND_FROM="2026-11-01";
function usageOf(logs){
 const u=[];
 if(logs.length){
  const f=logs[0],q=Number(f.qty)||0;
  if(q>0 && f.date>=INBOUND_FROM) u.push({date:f.date,val:0,inc:q});
 }
 for(let i=1;i<logs.length;i++){
  const diff=(Number(logs[i-1].qty)||0)-(Number(logs[i].qty)||0);
  u.push({date:logs[i].date,val:Math.max(0,diff),inc:Math.max(0,-diff)});
 }
 return u;
}

// 图表悬停：整列命中 + 自定义数据卡片，鼠标不必精确压在圆点/柱子上
document.addEventListener("mousemove",e=>{
 const hit=e.target&&e.target.closest?e.target.closest(".hit"):null;
 document.querySelectorAll(".ctip").forEach(t=>{if(t.style.display==="block")t.style.display="none";});
 if(!hit)return;
 const plot=hit.closest(".plot"),tip=plot?plot.querySelector(".ctip"):null;
 if(!tip)return;
 const c=hit.getAttribute("data-color")||"#43CF7C",sub=hit.getAttribute("data-sub")||"";
 const val=hit.getAttribute("data-val")||"0",unit=hit.getAttribute("data-unit")||"";
 const date=hit.getAttribute("data-date")||"",inc=hit.getAttribute("data-inc");
 let html="<div class='d'>"+date+"</div>";
 if(inc!==null){ // 用量 / 入库柱状图：两项都是主数值，值为 0 的一项自动弱化
  const ic=hit.getAttribute("data-inc-color")||"#43CF7C";
  const row=(color,num,label)=>"<div class='v' style='color:"+color+";opacity:"+(Number(num)>0?1:.45)+"'><span class='dot' style='background:"+color+"'></span>"+num+"<small>"+label+"</small></div>";
  html+=row(c,val,unit)+row(ic,inc,hit.getAttribute("data-inc-unit")||"入库 / 补货");
 }else{ // 折线图：保持单行主数值 + 副标题
  html+="<div class='v' style='color:"+c+"'><span class='dot' style='background:"+c+"'></span>"
   +val+"<small>"+unit+"</small></div>"+(sub?"<div class='s'>"+sub+"</div>":"");
 }
 tip.innerHTML=html;
 tip.style.display="block";
 const r=plot.getBoundingClientRect();
 let left=e.clientX-r.left+16,top=e.clientY-r.top-12;
 const tw=tip.offsetWidth,th=tip.offsetHeight;
 if(left+tw>r.width-6)left=e.clientX-r.left-tw-16;
 if(left<6)left=6;
 if(top+th>r.height-6)top=r.height-th-6;
 if(top<6)top=6;
 tip.style.left=left+"px";tip.style.top=top+"px";
});

// 通用折线图：data=[{date,qty}]，opt 指定颜色/渐变 id/月度标签/取值条数
function lineChart(logs,opt){
 opt=opt||{};
 const data=logs.slice(-(opt.limit||60));
 if(!data.length)return "<div class='none'>"+(opt.empty||"暂无每日数量记录")+"</div>";
 const color=opt.color||"#43CF7C",gid=opt.gid||"ga",unit=opt.unit||"结存数量";
 const lab=x=>opt.monthly?x.date.slice(2):x.date.slice(5);
 const W=640,H=220,L=46,R=14,T=16,B=30;
 const vals=data.map(x=>Number(x.qty)||0);
 let mx=Math.max(...vals),mn=Math.min(...vals);
 if(mx===mn){mx=mx+1;mn=Math.max(0,mn-1);}
 const px=i=>L+(data.length===1?0:i*(W-L-R)/(data.length-1));
 const py=v=>T+(mx-v)*(H-T-B)/(mx-mn);
 const pts=data.map((x,i)=>`${px(i).toFixed(1)},${py(Number(x.qty)||0).toFixed(1)}`).join(" ");
 const area=`${L},${H-B} ${pts} ${px(data.length-1).toFixed(1)},${H-B}`;
 let grid="",xlab="",hits="";
 for(let k=0;k<=4;k++){
  const gy=T+k*(H-T-B)/4,raw=mx-(mx-mn)*k/4,v=(mx-mn<5)?raw.toFixed(1):Math.round(raw);
  grid+=`<line x1="${L}" y1="${gy}" x2="${W-R}" y2="${gy}" stroke="rgba(255,255,255,.08)"/>`;
  grid+=`<text x="${L-8}" y="${gy+4}" fill="rgba(255,255,255,.45)" font-size="10" text-anchor="end">${v}</text>`;
 }
 const step=Math.max(1,Math.ceil(data.length/6));
 data.forEach((x,i)=>{if(i%step===0||i===data.length-1)
  xlab+=`<text x="${px(i).toFixed(1)}" y="${H-8}" fill="rgba(255,255,255,.4)" font-size="10" text-anchor="middle">${lab(x)}</text>`;});
 const dots=data.map((x,i)=>`<circle cx="${px(i).toFixed(1)}" cy="${py(Number(x.qty)||0).toFixed(1)}" r="3" fill="${color}"/>`).join("");
 // 每个点一个透明竖列：左右边界取相邻点中点，覆盖图表全高
 data.forEach((x,i)=>{
  const left=i===0?L:(px(i-1)+px(i))/2;
  const right=i===data.length-1?W-R:(px(i)+px(i+1))/2;
  hits+=`<rect class="hit" x="${left.toFixed(1)}" y="0" width="${(right-left).toFixed(1)}" height="${H}" data-date="${x.date}" data-val="${x.qty}" data-unit="${unit}" data-color="${color}" data-sub="${opt.monthly?"月度记录":"按日记录"}"/>`;
 });
 return `<div class="plot"><svg viewBox="0 0 ${W} ${H}" xmlns="http://www.w3.org/2000/svg">
 <defs><linearGradient id="${gid}" x1="0" y1="0" x2="0" y2="1"><stop offset="0%" stop-color="${color}" stop-opacity=".4"/><stop offset="100%" stop-color="${color}" stop-opacity="0"/></linearGradient></defs>
 ${grid}<polygon points="${area}" fill="url(#${gid})"/><polyline points="${pts}" fill="none" stroke="${color}" stroke-width="2.5" stroke-linejoin="round" stroke-linecap="round"/>${dots}${xlab}${hits}</svg><div class="ctip"></div></div>`;
}

// 每月数量趋势：每月取最后一次录入的结存数量（月末库存）
function monthlyQty(logs){
 const m=new Map();
 logs.forEach(x=>m.set(x.date.slice(0,7),Number(x.qty)||0));
 return [...m.entries()].map(e=>({date:e[0],qty:e[1]}));
}
// 每月用量趋势：按日期所属月份累加每日用量（入库/补货不计入）
function monthlyUsage(usage){
 const m=new Map();
 usage.forEach(x=>{const k=x.date.slice(0,7);m.set(k,(m.get(k)||0)+(x.val||0));});
 return [...m.entries()].map(e=>({date:e[0],qty:e[1]}));
}

function barChart(usage){
 const data=usage.slice(-30);
 if(!data.length)return "<div class='none'>暂无每日用量记录（至少需要两天的数量）</div>";
 const W=640,H=180,L=46,R=14,T=16,B=28;
 const mx=Math.max(1,...data.map(x=>Math.max(x.val||0,x.inc||0)));
 const slot=(W-L-R)/data.length,bw=Math.max(2,slot*.34);
 const bx=i=>L+i*slot+(slot-bw*2-2)/2;
 let grid="",bars="",xlab="",hits="";
 for(let k=0;k<=3;k++){
  const gy=T+k*(H-T-B)/3,raw=mx*(1-k/3),v=(mx<5)?raw.toFixed(1):Math.round(raw);
  grid+=`<line x1="${L}" y1="${gy}" x2="${W-R}" y2="${gy}" stroke="rgba(255,255,255,.08)"/>`;
  grid+=`<text x="${L-8}" y="${gy+4}" fill="rgba(255,255,255,.45)" font-size="10" text-anchor="end">${v}</text>`;
 }
 const step=Math.max(1,Math.ceil(data.length/6));
 data.forEach((u,i)=>{
  const h1=(u.val||0)/mx*(H-T-B),h2=(u.inc||0)/mx*(H-T-B);
  if(h1>0)
   bars+=`<rect x="${bx(i).toFixed(1)}" y="${(H-B-h1).toFixed(1)}" width="${bw.toFixed(1)}" height="${h1.toFixed(1)}" rx="2" fill="url(#gb)"/>`;
  if(h2>0)
   bars+=`<rect x="${(bx(i)+bw+2).toFixed(1)}" y="${(H-B-h2).toFixed(1)}" width="${bw.toFixed(1)}" height="${h2.toFixed(1)}" rx="2" fill="#43CF7C"/>`;
  if(i%step===0||i===data.length-1)
   xlab+=`<text x="${(L+i*slot+slot/2).toFixed(1)}" y="${H-8}" fill="rgba(255,255,255,.4)" font-size="10" text-anchor="middle">${u.date.slice(5)}</text>`;
  // 整列命中：用量与入库都作为主数值写进浮窗，不再把入库塞进小字副标题
  hits+=`<rect class="hit" x="${(L+i*slot).toFixed(1)}" y="0" width="${slot.toFixed(1)}" height="${H}" data-date="${u.date}" data-val="${u.val||0}" data-unit="用量" data-color="#5aa9ff" data-inc="${u.inc||0}" data-inc-unit="入库 / 补货" data-inc-color="#43CF7C"/>`;
 });
 return `<div class="plot"><svg viewBox="0 0 ${W} ${H}" xmlns="http://www.w3.org/2000/svg">
 <defs><linearGradient id="gb" x1="0" y1="0" x2="0" y2="1"><stop offset="0%" stop-color="#5aa9ff"/><stop offset="100%" stop-color="#1673db" stop-opacity=".55"/></linearGradient></defs>
 ${grid}${bars}${xlab}${hits}</svg><div class="ctip"></div></div>`;
}

function renderStock(p,d){
 const logs=(Array.isArray(d.logs)?d.logs:[]).slice().sort((a,b)=>a.date<b.date?-1:1);
 const usage=usageOf(logs);
 const today=fmt(new Date()),week=dayOffset(6),month=today.slice(0,7),year=today.slice(0,4);
 const sum=f=>usage.reduce((s,u)=>s+(f(u.date)?u.val:0),0);
 const dayUse=sum(dt=>dt===today),weekUse=sum(dt=>dt>=week);
 const monthUse=sum(dt=>dt.slice(0,7)===month),yearUse=sum(dt=>dt.slice(0,4)===year);
 const lastDay=logs.length?logs[logs.length-1].date:"暂无记录";
 const inTotal=usage.slice(-30).reduce((s,u)=>s+(u.inc||0),0);
 // 详情接口用 productById 取数，安全值始终准确；列表可能是旧缓存，优先用详情值兜底
 const mn=Number(d.min_qty!=null?d.min_qty:p.min_qty)||0;
 const mx=Number(d.max_qty!=null?d.max_qty:p.max_qty)||0;
 const q=Number(p.qty)||0;
 const noWarn=(mn===0&&mx===0);
 let state="未设预警",color="rgba(255,255,255,.65)";
 if(isStaleQty(p)){state=`数量 ${staleQtyDays(p)} 天未更新`;color="#c79bff";}
 else if(!noWarn){
  if(q<mn){state="低于下限";color="#ff9aa3";}
  else if(q>mx){state="高于上限";color="#f5d18a";}
  else{state="库存正常";color="#8ef0bb";}
 }
 // 状态徽标里直接带出安全区间，低于下限/高于上限时一眼能看出差多少
 const rangeText=noWarn?"":"<span style='font-weight:400;opacity:.85'> · 安全区间 "+mn+"~"+mx+"</span>";
 const kpis=`<div class="kpis">
  <div class="kpi g"><div class="lab">最新数量</div><div class="val">${q}</div><div class="sub">${lastDay} 结存　${noWarn?"未设预警":"安全区间 "+mn+"~"+mx}</div></div>
  <div class="kpi b"><div class="lab">今日用量</div><div class="val">${dayUse}</div><div class="sub">${today} 录入差值</div></div>
  <div class="kpi o"><div class="lab">周用量</div><div class="val">${weekUse}</div><div class="sub">近 7 天累计（${week} 起）</div></div>
  <div class="kpi p"><div class="lab">月用量</div><div class="val">${monthUse}</div><div class="sub">${month} 累计</div></div>
  <div class="kpi"><div class="lab">年用量</div><div class="val">${yearUse}</div><div class="sub">${year} 年累计</div></div>
 </div>`;
 document.getElementById("stockRight").innerHTML=`
  <div class="stock-title">${esc(p.name)} <span class="muted">${esc(p.model)}</span>
   <span class="badge" style="background:${color}26;color:${color}">${state}${rangeText}</span></div>
  <div class="stock-sub">物料编码：${esc(p.material_code)}　分类：${esc(p.category||"-")}　数量记录：${logs.length} 天</div>
  ${kpis}
  <div class="chart"><h3>每日数量趋势</h3>${lineChart(logs,{unit:"结存数量"})}
   <div class="legend"><span>数据库每天只存实际结存数量</span><span>最近 60 条记录</span><span>鼠标移到图上任意位置即可查看数据</span></div></div>
  <div class="chart"><h3>每月数量趋势</h3>${lineChart(monthlyQty(logs),{color:"#5aa9ff",gid:"gmq",unit:"月末结存",monthly:true,limit:120,empty:"暂无每月数量记录"})}
   <div class="legend"><span>每月最后一次录入的结存数量（月末库存）</span><span>最多展示 120 个月</span><span>鼠标移到图上任意位置即可查看数据</span></div></div>
  <div class="chart"><h3>每日用量 / 入库</h3>${barChart(usage)}
   <div class="legend"><span>蓝：用量 = 上一条数量 − 当日数量</span><span>绿：数量增加按入库/补货计，不算用量</span><span>悬停整列可看当日用量与入库</span><span>2026-11 前的首次录入按建立库存计，不计入库</span><span>近 30 天入库合计 ${inTotal}</span></div></div>
  <div class="chart"><h3>每月用量趋势</h3>${lineChart(monthlyUsage(usage),{color:"#c79bff",gid:"gmu",unit:"用量",monthly:true,limit:120,empty:"暂无每月用量记录"})}
   <div class="legend"><span>当月每日用量合计</span><span>入库/补货不计入用量</span><span>最多展示 120 个月</span><span>鼠标移到图上任意位置即可查看数据</span></div></div>`;
}

// ===== 项目只读状态页 =====
// 只调用 /api/data 的 tech_query；本页没有写入、审批或电子签核入口。
async function techQuery(kind,args){
 try{
  const r=await fetch("/api/data",{method:"POST",headers:{"Content-Type":"application/json"},
   body:JSON.stringify({action:"tech_query",kind:kind,args:args||{}})});
  const j=await r.json();
  return (j&&j.ok&&Array.isArray(j.items))?j.items:[];
 }catch(e){return [];}
}
function landRich(s){
 let t=String(s==null?"":s);
 t=t.replace(/<script[\s\S]*?<\/script>/gi,"")
    .replace(/\son\w+\s*=\s*"[^"]*"/gi,"")
    .replace(/\son\w+\s*=\s*'[^']*'/gi,"");
 const m=t.match(/<body[^>]*>([\s\S]*?)<\/body>/i);
 if(m)t=m[1];
 return t;
}
function landText(s){
 const t=String(s==null?"":s).trim();
 if(!t)return "<span class='land-muted'>无</span>";
 return t.charAt(0)==="<"?landRich(t):esc(t).replace(/\n/g,"<br>");
}
function landTable(headers,rows,cols){
 if(!rows||!rows.length)return "<div class='empty'>暂无记录</div>";
 let h="<table><thead><tr>"+headers.map(x=>"<th>"+esc(x)+"</th>").join("")+"</tr></thead><tbody>";
 rows.forEach(r=>{
  h+="<tr>"+cols.map(c=>"<td>"+esc(r[c]==null?"":r[c])+"</td>").join("")+"</tr>";
 });
 return h+"</tbody></table>";
}
function landStateClass(v){
 const s=String(v||"");
 if(/不可|冻结|不通过|暂停|停用|待重新评审/.test(s))return "bad";
 if(/临时|待|有条件|评审中|准备/.test(s))return "warn";
 return "ok";
}
function landPanel(title,inner){
 return "<div class='land-panel'><div class='panel-head'>"+esc(title)+
        "</div><div class='panel-body'>"+inner+"</div></div>";
}
let landingPid=0;
async function loadLanding(pid){
 const target=Number(pid)||landingPid||0;
 const items=await techQuery("landing_status",{project_id:target});
 const d=items[0]||{};
 const cur=d.project||{};
 if(cur.id)landingPid=Number(cur.id);
 renderLanding(d);
}
function selectLandingProject(pid){ landingPid=Number(pid)||0; loadLanding(landingPid); }
// 项目资料树：与 PC 端目录一致，全部只读展示（含历史版本和附件）
function landDocItem(d){
 if(!d)return "";
 const tag=d.is_current==="是"
  ? "<span class='land-tag'>当前生效</span>"
  : "<span class='land-tag off'>历史版本</span>";
 // 磁盘文件下载链接（file_path 非空才显示）
 const downloadLink=d.id && d.file_path
  ? "　<a href='/api/landing/doc?id="+Number(d.id)+"' target='_blank'>下载文件</a>"
  : "";
 return "<div class='land-item'><b>"+esc(d.doc_name||"未命名资料")+"</b>"+tag+
   "<br><span class='land-muted'>版本："+esc(d.doc_version||"—")+
   "　关联评审："+esc(d.review_version||"—")+
   "　上传："+esc(d.upload_date||"—")+" / "+esc(d.uploader||"—")+
   downloadLink+"</span>"+
   (d.remark?"<div>"+landText(d.remark)+"</div>":"")+
   (d.attachment?"<div>"+landText(d.attachment)+"</div>":"")+"</div>";
}
function landTreeGroup(title,inner,open){
 return "<details"+(open?" open":"")+"><summary>"+esc(title)+
        "</summary><div class='land-node'>"+
        (inner||"<div class='land-muted'>暂无资料</div>")+"</div></details>";
}
function landSub(title,inner){
 return "<div class='land-sub'><div class='land-sub-title'>"+esc(title)+"</div>"+
        (inner||"<div class='land-muted'>无</div>")+"</div>";
}
function landProjectTree(d){
 const docs=d.docs||[],parts=d.parts||[],revs=d.part_changes||[],molds=d.molds||[],
       changes=d.changes||[],reviews=d.reviews||[],
       findings=(d.review_findings||[]);
 const BOM=["产品BOM","电子BOM","物料BOM","总产品BOM"];
 const bomDocs=docs.filter(x=>BOM.indexOf(x.doc_type)>=0);
 // 产品图纸已不在资料中心录入（改为图纸板块关联只读），legacy 筛掉
 const special=["采购图纸","更改记录","产品评审记录"].concat(BOM,["产品图纸","作业指导书"]);
 const otherDocs=docs.filter(x=>special.indexOf(x.doc_type)<0);
 const guideDocs=docs.filter(x=>x.doc_type==="作业指导书");
 const partNodes=parts.map(p=>{
  const pRevs=revs.filter(x=>x.part_no===p.part_no);
  const pMolds=molds.filter(x=>x.part_no===p.part_no);
  const drawings="<div class='land-item'><b>当前图纸版本："+esc(p.current_version||"—")+
   "</b><span class='land-tag'>"+esc(p.version_status||"—")+"</span></div>"+
   pRevs.map(x=>"<div class='land-item'><b>"+esc(x.change_no||"图纸变更")+"</b>："+
    esc(x.old_version||"—")+" → "+esc(x.new_version||"—")+
    " <span class='land-muted'>"+esc(x.review_version||"")+" "+esc(x.change_date||"")+
    " "+esc(x.status||"")+"</span>"+
    (x.reason?"<div>"+landText(x.reason)+"</div>":"")+
    (x.attachment?"<div>"+landText(x.attachment)+"</div>":"")+"</div>").join("");
  const moldItems=pMolds.map(x=>"<div class='land-item'><b>"+esc(x.mold_code||"模具")+
   "</b> <span class='land-muted'>"+esc(x.status||"")+"　对应图纸："+esc(x.drawing_version||"—")+
   "　供应商："+esc(x.supplier||"—")+"</span>"+
   (x.reason?"<div>"+landText(x.reason)+"</div>":"")+
   (x.attachment?"<div>"+landText(x.attachment)+"</div>":"")+"</div>").join("");
  const inner=landSub("物料图纸 / 版本记录",drawings)+
   landSub("示意图",p.attachment?landText(p.attachment):"")+
   landSub("开模记录",moldItems);
  return "<details><summary>"+esc(p.part_no||"")+" "+esc(p.part_name||"")+
   " <span class='land-tag'>"+esc(p.current_version||"—")+"</span></summary>"+
   "<div class='land-node'>"+inner+"</div></details>";
 }).join("");
 // 更改记录 / 评审记录 由结构化 Tab 展示，资料树不再重复渲染 legacy 资料行
 // 产品图纸可关联产品库：这里直接列出这些产品在图纸板块已有图纸，不复制版本。
 const linked=d.linked_drawings||[],productGroups={};
 linked.forEach(x=>{
  const key=String(x.product_id||0);
  if(!productGroups[key])productGroups[key]={product_id:x.product_id,category:x.category,
   model:x.model,name:x.product_name,items:[]};
  productGroups[key].items.push(x);
 });
 const linkedNodes=Object.keys(productGroups).map(k=>{
  const g=productGroups[k];
  const sources=Array.from(new Set(g.items.map(x=>x.source).filter(Boolean))).join(" / ");
  const label=(g.category?g.category+" / ":"")+(g.model||g.name||"产品")+
   (g.name?"　"+g.name:"")+"（图纸板块"+(sources?" · "+sources:"")+"）";
  return landSub(label,g.items.map(x=>
   "<div class='land-item'><b>"+esc(x.type||"图纸")+"</b>　"+esc(x.drawing_date||"—")+
   " <span class='land-muted'>"+esc(x.format||"")+"</span>"+
   " <a href='"+esc(x.url||"#")+"' target='_blank'>打开图纸</a>　"+
   "<a href='/?page=query&id="+Number(g.product_id||0)+"' target='_blank'>在图纸板块查看</a>"+
   "</div>").join(""));
 }).join("");
 return landTreeGroup("产品BOM",bomDocs.map(landDocItem).join(""),true)+
  landTreeGroup("采购图纸（按零件号）",partNodes,true)+
  landTreeGroup("图纸板块关联产品图纸",linkedNodes,!!linked.length)+
  landTreeGroup("作业指导书",guideDocs.map(landDocItem).join(""))+
  landTreeGroup("其他资料",otherDocs.map(landDocItem).join(""));
}
function landProjectList(projects,currentId){
 const list=(projects||[]).map(p=>{
  const id=Number(p.id||0);
  return "<div class='land-project-item"+(id===Number(currentId)?" active":"")+
   "' onclick='selectLandingProject("+id+")'>"+
   "<div class='land-project-name'>"+esc(p.project_name||"未命名项目")+"</div>"+
   "<div class='land-project-meta'>"+esc(p.project_code||"")+"　"+esc(p.current_review||"A0")+"</div>"+
   "<div class='land-project-status'>"+esc(p.project_status||"待评审")+"</div></div>";
 }).join("");
 return "<div class='land-col land-col-projects'><div class='land-panel'>"+
   "<div class='panel-head'>落地项目</div><div class='panel-body'>"+
   (list||"<div class='empty'>暂无项目</div>")+"</div></div></div>";
}
function renderLanding(d){
 const body=document.getElementById("landingBody");
 if(!body)return;
 const p=d.project||{};
 if(!p.id){
  body.innerHTML=landProjectList(d.projects||[],0)+
   "<div class='empty' style='grid-column:2/-1'>技术部尚未建立项目<br>请在 PC 端「技术 → 项目落地」新增项目并发布状态</div>";
  return;
 }
 const r=d.current_review||{},parts=d.parts||[],snap=d.snapshot||[],
       docs=d.docs||[],changes=d.changes||[],reviews=d.reviews||[],
       molds=d.molds||[],partChanges=d.part_changes||[];
 const cards=[["当前项目状态",p.project_status],["当前评审版本",p.current_review||"A0"],
  ["评审结论",p.review_result],["生产状态",p.produce_status],["采购状态",p.purchase_status],
  ["质量状态",p.quality_status]];
 const cardsHtml=cards.map(c=>"<div class='land-card'><div class='lab'>"+esc(c[0])+
  "</div><div class='val "+landStateClass(c[1])+"'>"+esc(c[1]||"未设置")+"</div></div>").join("");
 const open=changes.filter(x=>x.status!=="已解决"&&x.status!=="已关闭").length;
 const head="<div class='land-head'>"+
   "<div class='land-title'>"+esc(p.project_name||"未命名项目")+
   " <span class='land-muted'>"+esc(p.project_code||"")+"</span></div>"+
   "<div class='land-sub'>客户："+esc(p.customer||"—")+"　产品型号："+esc(p.product_model||"—")+
   (p.product_text?"　关联产品："+esc(p.product_text):"")+
   "　当前生效评审："+esc(r.review_version||"未发布")+
   "　未关闭更改记录："+open+" 条<br>本页由技术部在 PC 端发布，生产 / 质量 / 采购只读查看。</div>"+
   "<div class='land-cards'>"+cardsHtml+"</div></div>";
 let left="<div class='land-col land-col-left'>";
 left+=landPanel("临时方案与采购说明",
   "<div class='land-rich'><b>临时方案：</b>"+landText(p.temp_plan)+
   "<br><b>采购说明：</b>"+landText(p.purchase_note)+"</div>");
 const partRows=snap.length?snap:parts;
 const partInner=partRows.length
   ? landTable(["零件号","零件名称","当前生效图纸版本","本次评审是否变更","状态 / 说明"],partRows,
       snap.length?["part_no","part_name","drawing_version","changed","remark"]
                  :["part_no","part_name","current_version","version_status","remark"])
   : "<div class='empty'>尚未录入采购图纸零件号</div>";
 left+=landPanel("当前生效采购图纸（按零件号，不随评审轮次整体改版）",
   "<div class='land-muted' style='padding:2px 0 8px'>"+
   (snap.length?"依据 "+esc(r.review_version||"当前评审")+" 评审快照；未变更零件沿用原版本。"
               :"尚未生成评审快照，显示零件当前登记版本。")+"</div>"+partInner);
 // 示意图挂在零件号下，不回资料中心建通用文档
 const partImages=parts.filter(x=>x.attachment&&String(x.attachment).trim());
 if(partImages.length){
  left+=landPanel("零件示意图（按零件号归档）",partImages.map(x=>
    "<div class='land-rich'><b>"+esc(x.part_no||"")+" "+esc(x.part_name||"")+"</b><br>"+
    landText(x.attachment)+"</div>").join(""));
 }
 const reviewRows=reviews.map(x=>Object.assign({},x,
   {is_current:Number(x.is_current)===1?"当前生效":"历史"}));
 left+=landPanel("评审会议记录（办公室评审，会后归档）",
   landTable(["评审版本","日期","数量","是否当前","结论","生产放行","采购放行","参会人员"],reviewRows,
     ["review_version","review_date","quantity","is_current","conclusion","produce_allowed",
      "purchase_allowed","attendees"]));
 if(r.id){
  const deptFoot=(sign,date)=>("<span class='land-muted'>　签名："+esc(sign||"—")+
    "　日期："+esc(date||"—")+"</span>");
  left+=landPanel("当前评审："+esc(r.review_version||"")+" · 结论与会后附件",
    "<div class='land-rich'><b>会议结论：</b>"+esc(r.conclusion||"—")+
    "<br><b>技术部意见及结论：</b>"+landText(r.tech_opinion)+deptFoot(r.tech_signer,r.tech_sign_date)+
    "<br><b>生产部意见及结论：</b>"+landText(r.produce_opinion)+deptFoot(r.produce_signer,r.produce_sign_date)+
    "<br><b>质量部意见及结论：</b>"+landText(r.quality_opinion)+deptFoot(r.quality_signer,r.quality_sign_date)+
    "<br><b>采购部意见及结论：</b>"+landText(r.purchase_opinion)+deptFoot(r.purchase_signer,r.purchase_sign_date)+
    "<br><b>问题清单：</b>"+landText(r.problems)+
    "<br><b>解决方案：</b>"+landText(r.solutions)+
    "<br><b>临时方案：</b>"+landText(r.temp_plan)+"</div>"+
    (r.attachment_file
      ? "<div class='land-rich'>📎 <a href='/api/landing/review_file?id="+Number(r.id)+
        "' target='_blank'>下载评审单附件"+(r.attachment_name?"（"+esc(r.attachment_name)+"）":"")+"</a></div>"
      : "")+
    "<div class='land-rich'><b>会后照片 / 白板</b><br>"+
    landText(r.attachment)+"</div>");
 }
 // 电子评审单：按评审版本 + 物料（零件号/图纸版本）列出问题与改进要求
 if(findings.length){
  left+=landPanel("电子评审单 · 本版物料问题及改进要求",
    landTable(["评审版本","零件号","零件名称","图纸版本","问题","改进要求","状态"],
      findings,["review_version","part_no","part_name","drawing_version",
                "problem","improvement","status"]));
 }
 left+=landPanel("更改记录（问题 / 临时方案 / 最终解决方案）",
   landTable(["变更编号","来源","评审版本","零件号","问题标题","状态","责任人","计划完成"],changes,
     ["change_no","source","review_version","part_no","title","status","owner","plan_date"]));
 // 采购图纸有专门页签展示零件/版本变更/开模，资料清单不再重复这一类。
 const staticDocs=docs.filter(x=>x.is_current==="是"&&x.doc_type!=="采购图纸");
 left+=landPanel("当前生效资料清单（BOM / 作业指导书 / 其他）",
   landTable(["资料类型","名称","版本","关联评审","上传日期","录入人","备注"],staticDocs,
     ["doc_type","doc_name","doc_version","review_version","upload_date","uploader","remark"]));
 const summary=partChanges.map(x=>({kind:"零件变更",part_no:x.part_no,part_name:x.part_name,
   code:x.change_no,version:(x.old_version||"")+" → "+(x.new_version||""),
   status:x.status,date:x.change_date,reason:x.reason}))
   .concat(molds.map(x=>({kind:"开模记录",part_no:x.part_no,part_name:x.part_name,
   code:x.mold_code,version:x.drawing_version,status:x.status,date:x.plan_date,reason:x.reason})));
 left+=landPanel("零件变更 / 开模记录汇总（来自采购图纸，不重复录入）",
   landTable(["类型","零件号","零件名称","编号","图纸版本","状态","日期","说明"],summary,
     ["kind","part_no","part_name","code","version","status","date","reason"]));
 left+="</div>";
 const right="<div class='land-col land-col-right'>"+
   landPanel("项目资料（全部资料 / 附件，按原目录树归档）",
     "<div class='land-tree'>"+landProjectTree(d)+"</div>")+"</div>";
 body.innerHTML=head+landProjectList(d.projects||[],p.id)+left+right;
}

(async function init(){
 applyPagePrefs();   // 先应用页面显示设置（本浏览器保存）
 try{const o=await(await fetch("/api/sync/categories")).json();
  cats=(o.categories&&o.categories.length)?o.categories:FALLBACK;}catch(e){cats=FALLBACK;}
 buildTabs();
 await loadList();
 // 默认页若被隐藏，跳到第一个仍显示的页面
 {const on=loadPagePrefs();if(!on[curPage]){const first=PAGE_DEFS.find(d=>on[d.key]);if(first)go(first.key);}}
 // 支持直达库存页与指定产品：/?page=stock&id=产品ID；项目资料里的图纸板块链接用 /?page=query&id=产品ID
 const qs=location.search;
 const params=new URLSearchParams(qs);
 const directId=Number(params.get("id")||0);
 if(params.get("page")==="query"&&directId>0){
  go("query");
  const tr=document.querySelector(`#tbl tr[data-id="${directId}"]`);
  loadDetail(directId,tr||document.createElement("tr"));
 }else if(qs.indexOf("stock")>=0){
  go("stock");
  const m=qs.match(/id=(\d+)/);
  if(m){
   const id=Number(m[1]);
   setTimeout(()=>{
    const tr=document.querySelector(`#stockTbl tbody tr[data-id="${id}"]`);
    if(tr)loadStockDetail(id,tr);
   },900);
  }
 }else if(qs.indexOf("landing")>=0){
  go("landing"); // 可选直达：/?page=landing
 }else if(qs.indexOf("about")>=0){
  go("about"); // 可选直达：/?page=about
 }
})();
</script>
</body></html>)PAGE2";
    // 与 PC 端「关于」一致：版本号即构建日期（安装包内 version.txt 优先）
    page.replace("__BUILD_DATE__", UpdateManager::instance().localVersion().toUtf8());
    return page;
}
