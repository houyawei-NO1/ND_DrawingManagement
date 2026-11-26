#pragma once

#include <QCheckBox>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QColor>
#include <QStyle>
#include <QStyleOptionButton>

// 带对勾的复选框：保留外部 QSS 定义的方框样式，选中后在方框内叠加一个对勾，
// 避免「绿色实心方块」与禁用态/普通按钮混淆（智能分配机台勾选、型号一致等处使用）。
class NdCheckBox : public QCheckBox
{
public:
    explicit NdCheckBox(const QString &text, QWidget *parent = nullptr)
        : QCheckBox(text, parent) {}
    explicit NdCheckBox(QWidget *parent = nullptr)
        : QCheckBox(parent) {}

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QCheckBox::paintEvent(event);
        if (!isChecked()) return;

        QStyleOptionButton opt;
        opt.initFrom(this);
        const QRect ir = style()->subElementRect(QStyle::SE_CheckBoxIndicator, &opt, this);
        if (ir.isEmpty()) return;

        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPen pen(isEnabled() ? QColor(QStringLiteral("#FFFFFF"))
                             : QColor(QStringLiteral("#B9C2D6")));
        pen.setWidthF(2.0);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        p.setPen(pen);
        QPainterPath path;
        path.moveTo(ir.left() + ir.width() * 0.24, ir.top() + ir.height() * 0.52);
        path.lineTo(ir.left() + ir.width() * 0.44, ir.top() + ir.height() * 0.72);
        path.lineTo(ir.left() + ir.width() * 0.78, ir.top() + ir.height() * 0.26);
        p.drawPath(path);
    }
};
