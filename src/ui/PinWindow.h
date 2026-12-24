#pragma once
#include "ocr/TextLayout.h"
#include <QWidget>
namespace SnapLing {
class Document;
class PinWindow final : public QWidget {
    Q_OBJECT
  public:
    explicit PinWindow(const Document &document, QScreen *screen = nullptr,
                       QRect pinArea = {});

  protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;

  private:
    QTransform imageToWidget() const;
    QTransform textToWidget() const;
    void setZoom(qreal scale);
    Qt::Edges resizeEdgesAt(QPointF point) const;
    void resizeFrom(QPointF globalPosition);
    void recognizeText();
    void copySelection();
    QImage image;
    TextLayout textLayout;
    QTransform textToImage;
    TextPosition selectionStart, selectionEnd;
    QPoint dragOffset;
    QRect resizeStart;
    QPointF resizePress;
    Qt::Edges resizeEdges;
    Qt::MouseButton moveButton = Qt::NoButton;
    bool selecting = false;
    qreal zoom = 1;
};
} // namespace SnapLing
