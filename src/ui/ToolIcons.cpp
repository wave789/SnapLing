#include "ToolIcons.h"
#include <QApplication>
#include <QIconEngine>
#include <QPainter>
#include <optional>
#include <QPainterPath>
#include <QToolBar>
#include <QToolButton>

namespace SnapLing {
/**
 * @brief 在统一的 24 像素坐标系内绘制操作图标。
 * @param p 已配置颜色和缩放的画笔。
 * @param icon 要绘制的操作图标。
 * @details 例如线宽图标先用同样长的三道笔画对齐，再逐道加粗，
 * 放到小按钮上也能一眼看出它是调粗细的。
 */
static void drawIcon(QPainter &p, ToolIcon icon) {
    auto line = [&](qreal x1, qreal y1, qreal x2, qreal y2) { p.drawLine(QPointF(x1, y1), QPointF(x2, y2)); };
    switch (icon) {
    case ToolIcon::Select:
        p.drawPolygon(QPolygonF{{5, 3}, {18, 12}, {12, 13}, {9, 20}});
        break;
    case ToolIcon::Rectangle: p.drawRoundedRect(QRectF(4, 5, 16, 14), 1.5, 1.5); break;
    case ToolIcon::Ellipse: p.drawEllipse(QRectF(4, 4, 16, 16)); break;
    case ToolIcon::Line: line(5, 19, 19, 5); break;
    case ToolIcon::Arrow:
        line(5, 19, 19, 5); p.drawPolyline(QPolygonF{{10, 5}, {19, 5}, {19, 14}}); break;
    case ToolIcon::Pen:
    case ToolIcon::Highlighter:
        p.drawPolygon(QPolygonF{{5, 15}, {15, 5}, {19, 9}, {9, 19}, {4, 20}});
        line(13, 7, 17, 11);
        if (icon == ToolIcon::Highlighter) line(12, 20, 21, 20);
        break;
    case ToolIcon::Text:
        p.drawRoundedRect(QRectF(3.5, 3.5, 17, 17), 2, 2);
        line(8, 8, 16, 8); line(12, 8, 12, 17); line(10, 17, 14, 17); break;
    case ToolIcon::Number:
        p.drawEllipse(QRectF(3, 3, 18, 18));
        p.drawPolyline(QPolygonF{{10, 9}, {12, 7}, {12, 17}}); line(9, 17, 15, 17); break;
    case ToolIcon::Mosaic:
        p.drawRoundedRect(QRectF(4, 4, 16, 16), 1.5, 1.5);
        for (int y = 6; y < 19; y += 4)
            for (int x = 6; x < 19; x += 4)
                if ((x + y) % 8 == 4) p.fillRect(QRectF(x, y, 3, 3), p.pen().color());
        break;
    case ToolIcon::Blur:
        for (int y = 5; y <= 19; y += 7)
            for (int x = 5; x <= 19; x += 7) p.drawEllipse(QPointF(x, y), x == 12 && y == 12 ? 2.4 : 1.1, 1.1);
        break;
    case ToolIcon::Crop:
        p.drawPolyline(QPolygonF{{3, 7}, {17, 7}, {17, 21}});
        p.drawPolyline(QPolygonF{{7, 3}, {7, 17}, {21, 17}}); break;
    case ToolIcon::Picker:
        p.drawPolygon(QPolygonF{{5, 15}, {14, 6}, {18, 10}, {9, 19}, {4, 20}});
        line(12, 4, 20, 12); line(16, 4, 20, 8); break;
    case ToolIcon::Style:
        line(5, 7, 19, 7); line(5, 12, 19, 12); line(5, 17, 19, 17);
        p.drawEllipse(QPointF(10, 7), 2, 2); p.drawEllipse(QPointF(16, 12), 2, 2);
        p.drawEllipse(QPointF(8, 17), 2, 2); break;
    case ToolIcon::Palette: {
        QPainterPath outline;
        outline.moveTo(12, 3.5);
        outline.cubicTo(17.5, 3.5, 21, 6.9, 21, 11.4);
        outline.cubicTo(21, 14.2, 19.4, 15.6, 17, 15.6);
        outline.cubicTo(14.6, 15.6, 13.1, 15.6, 13.1, 17.2);
        outline.cubicTo(13.1, 18.1, 14.2, 18.7, 13.5, 19.8);
        outline.cubicTo(12.7, 21.1, 10.6, 20.8, 9.3, 20.2);
        outline.cubicTo(5.4, 18.8, 3, 15.7, 3, 11.4);
        outline.cubicTo(3, 7, 6.9, 3.5, 12, 3.5);
        p.drawPath(outline);
        p.setBrush(p.pen().color());
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(7.4, 11.6), 1.35, 1.35);
        p.drawEllipse(QPointF(10.2, 7.6), 1.35, 1.35);
        p.drawEllipse(QPointF(15.3, 8), 1.35, 1.35);
        break;
    }
    case ToolIcon::StrokeWidth: {
        auto pen = p.pen();
        for (int i = 0; i < 3; ++i) {
            pen.setWidthF(1.5 + i);
            p.setPen(pen);
            line(4, 5 + i * 6, 20, 5 + i * 6);
        }
        break;
    }
    case ToolIcon::Opacity: {
        const QRectF circle(4, 4, 16, 16);
        p.drawEllipse(circle);
        p.setBrush(p.pen().color());
        p.setPen(Qt::NoPen);
        p.drawPie(circle, 90 * 16, 180 * 16);
        break;
    }
    case ToolIcon::ChevronDown:
        p.drawPolyline(QPolygonF{{5, 9}, {12, 16}, {19, 9}});
        break;
    case ToolIcon::Plus:
        line(12, 5, 12, 19);
        [[fallthrough]];
    case ToolIcon::Minus:
        line(5, 12, 19, 12);
        break;
    case ToolIcon::Ocr:
    case ToolIcon::SelectText:
        p.drawPolyline(QPolygonF{{8, 4}, {4, 4}, {4, 9}});
        p.drawPolyline(QPolygonF{{16, 4}, {20, 4}, {20, 9}});
        p.drawPolyline(QPolygonF{{4, 15}, {4, 20}, {8, 20}});
        p.drawPolyline(QPolygonF{{20, 15}, {20, 20}, {16, 20}});
        line(8, 9, 16, 9); line(12, 9, 12, 16);
        if (icon == ToolIcon::SelectText) line(8, 18, 16, 18);
        break;
    case ToolIcon::Translate:
    case ToolIcon::CopyTranslation:
        p.drawRoundedRect(QRectF(3, 3, 12, 12), 2, 2);
        p.drawPolyline(QPolygonF{{17, 9}, {21, 9}, {21, 21}, {9, 21}, {9, 17}});
        p.drawPolyline(QPolygonF{{6, 12}, {9, 6}, {12, 12}}); line(7, 10, 11, 10);
        line(14, 14, 18, 14); p.drawPolyline(QPolygonF{{16, 12}, {16, 16}, {18, 18}});
        if (icon == ToolIcon::CopyTranslation) line(12, 19, 14, 17);
        break;
    case ToolIcon::Copy:
    case ToolIcon::CopyText:
        p.drawRoundedRect(QRectF(8, 8, 12, 13), 2, 2);
        p.drawPolyline(QPolygonF{{15, 5}, {15, 3}, {3, 3}, {3, 16}, {5, 16}});
        if (icon == ToolIcon::CopyText) { line(11, 12, 17, 12); line(14, 12, 14, 17); }
        break;
    case ToolIcon::Save:
        p.drawPolyline(QPolygonF{{4, 14}, {4, 20}, {20, 20}, {20, 14}});
        line(12, 3, 12, 15); p.drawPolyline(QPolygonF{{8, 11}, {12, 15}, {16, 11}}); break;
    case ToolIcon::Undo:
    case ToolIcon::Redo: {
        if (icon == ToolIcon::Redo) { p.translate(24, 0); p.scale(-1, 1); }
        QPainterPath path; path.moveTo(5, 9); path.cubicTo(18, 5, 23, 18, 13, 20); p.drawPath(path);
        p.drawPolyline(QPolygonF{{9, 4}, {5, 9}, {11, 12}}); break;
    }
    case ToolIcon::Rotate:
        // 顺时针开口圆弧的切线与箭头方向一致。
        p.drawArc(QRectF(4, 4, 16, 16), -40 * 16, -287 * 16);
        p.drawPolyline(QPolygonF{{14.2, 8.0}, {19.1, 8.0}, {19.1, 3.1}});
        break;
    case ToolIcon::View:
        p.drawRoundedRect(QRectF(3, 5, 18, 14), 2, 2); line(12, 5, 12, 19);
        p.drawEllipse(QPointF(7.5, 12), 1.8, 1.8); line(15, 10, 18, 10); line(15, 14, 18, 14); break;
    case ToolIcon::Stop: p.drawRoundedRect(QRectF(6, 6, 12, 12), 2, 2); break;
    case ToolIcon::Confirm: p.drawPolyline(QPolygonF{{5, 12}, {10, 17}, {20, 6}}); break;
    case ToolIcon::Cancel: line(6, 6, 18, 18); line(18, 6, 6, 18); break;
    case ToolIcon::Pin:
        // 针尖指向左下方，便于和相邻的线段或保存图标区分。
        p.drawPolygon(QPolygonF{{14, 3}, {21, 10}, {17, 11}, {15, 13},
                                 {15, 16}, {12, 18}, {6, 12}, {8, 9},
                                 {11, 9}, {13, 7}});
        line(9, 15, 4, 20);
        break;
    }
}
// 按当前按钮的实际尺寸绘制，选区首次显示时无需预生成所有尺寸和状态。
class ToolIconEngine final : public QIconEngine {
  public:
    ToolIconEngine(ToolIcon icon, std::optional<bool> dark) : icon(icon), fixedDark(dark) {}
    QIconEngine *clone() const override { return new ToolIconEngine(icon, fixedDark); }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        if (size.isEmpty())
            return {};
        QPixmap result(size);
        // 图标只绘制笔画。工具按钮请求位图时，笔画外的像素必须透明。
        result.fill(Qt::transparent);
        QPainter painter(&result);
        paint(&painter, result.rect(), mode, state);
        painter.end();
        return result;
    }
    void paint(QPainter *p, const QRect &rect, QIcon::Mode mode, QIcon::State state) override {
        const auto palette = QApplication::palette();
        const bool dark = fixedDark.value_or(palette.window().color().lightness() < 128);
        QColor color = dark ? QColor("#bec5cf") : QColor("#4b5563");
        if (mode == QIcon::Active)
            color = dark ? QColor("#f3f6fa") : QColor("#111827");
        if (state == QIcon::On || icon == ToolIcon::Confirm)
            color = dark ? QColor("#0bd18b") : QColor("#047857");
        if (state == QIcon::On && icon == ToolIcon::Translate && dark)
            color = Qt::white;
        if (icon == ToolIcon::Cancel)
            color = dark ? QColor("#ff6675") : QColor("#dc2626");
        if (mode == QIcon::Disabled)
            color = dark ? QColor("#707986") : QColor("#929aa5");
        p->save();
        const auto side = qMin(rect.width(), rect.height());
        p->translate(rect.x() + (rect.width() - side) / 2., rect.y() + (rect.height() - side) / 2.);
        p->scale(side / 24., side / 24.);
        p->setRenderHint(QPainter::Antialiasing);
        p->setPen(QPen(color, 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->setBrush(Qt::NoBrush);
        drawIcon(*p, icon);
        p->restore();
    }

  private:
    ToolIcon icon;
    std::optional<bool> fixedDark;
};
QIcon toolIcon(ToolIcon icon) {
    return QIcon(new ToolIconEngine(icon, std::nullopt));
}
QIcon toolIcon(ToolIcon icon, bool dark) {
    return QIcon(new ToolIconEngine(icon, dark));
}
/**
 * @brief 统一图标按钮的外观，同时保留提示和辅助功能名称。
 * @param toolbar 已放入 QAction 的工具栏。
 * @param dark 为真时使用截图上的紧凑深色样式。
 * @details 例如即时工具栏用较小的图标和边距，最后把「撤销」等动作名
 * 交给提示和读屏，使图标按钮仍然容易辨认。
 */
void configureIconToolbar(QToolBar *toolbar, bool dark) {
    toolbar->setMovable(false);
    toolbar->setFloatable(false);
    toolbar->setIconSize(dark ? QSize(18, 18) : QSize(20, 20));
    toolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    if (dark)
        toolbar->setStyleSheet(
            "QToolBar{background:#202328;border:0;spacing:1px;padding:0}"
            "QToolButton{background:transparent;border:1px solid transparent;"
            "border-radius:5px;padding:4px;color:#d3d9e1}"
            "QToolButton:hover{background:#343a43}"
            "QToolButton:checked{background:#153e32;border-color:#24604b}"
            "QToolButton[translationActive=\"true\"]{background:#08b783;border-color:#08b783}"
            "QToolButton[translationActive=\"true\"]:hover{background:#09c58d}"
            "QToolBar::separator{background:#454b54;width:1px;margin:5px 3px}"
            "QSpinBox,QComboBox{background:#2c323b;color:#d3d9e1;"
            "border:1px solid #49525e;border-radius:4px;padding:2px}");
    else
        toolbar->setStyleSheet({});
    for (auto *action : toolbar->actions())
        if (auto *button = qobject_cast<QToolButton *>(toolbar->widgetForAction(action))) {
            button->setAccessibleName(action->text());
            button->setToolTip(action->toolTip());
        }
}
}
