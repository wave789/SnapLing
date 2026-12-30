#pragma once
#include "Document.h"
#include "ocr/TextLayout.h"
#include <QWidget>
#include <QPointer>
#include <QHash>
class QTextEdit;
namespace SnapLing {
class Canvas final : public QWidget {
    Q_OBJECT
  public:
    explicit Canvas(Document *document, QWidget *parent = nullptr);
    ~Canvas() override;
    void setOverlayMode(bool enabled);
    bool isEditingText() const { return !textEditor.isNull(); }
    void finishTextEdit(bool commit);
    void setTool(Tool tool);
    Tool tool() const {
        return activeTool;
    }
    void setColor(QColor color);
    void setWidth(qreal width);
    void setFont(QFont font);
    void setOpacity(qreal opacity);
    QString selectedText() const {
        return textLayout.selected(textStart, textEnd);
    }
    void selectAllText();
    QVector<OcrLine> selectedLines() const;
    const Annotation &currentStyle() const;
    QColor color() const { return currentStyle().color; }
    int zoomPercent() const;
    QSize sizeHint() const override;
    QTransform sourceToWidget() const;
  signals:
    /// 例如撤销画笔后发出重新合成的图片，供剪贴板使用。
    void imageCommitted(const QImage &image);
    void styleChanged();
    void zoomChanged(int percent);
    void copyRequested();
    void status(QString message);
    void confirmRequested();
    void toolChanged(SnapLing::Tool tool);

  protected:
    bool event(QEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    bool eventFilter(QObject *, QEvent *) override;

  private:
    QPointF sourcePoint(QPointF p) const;
    void rebuild();
    void changeStyle(std::function<void(Annotation &)> edit);
    int annotationAt(QPointF point, bool pickUnselected = false) const;
    int handleAt(QPointF point) const;
    qreal viewScale() const;
    void updateObjectDrag(QPointF point);
    void selectAnnotation(int index);
    void beginTextEdit(Annotation annotation, int index = -1);
    void fitTextEditor();
    Document *document;
    QImage cached;
    TextLayout textLayout;
    Tool activeTool = Tool::Select;
    QHash<Tool, Annotation> defaults;
    qreal zoom = 1;
    bool editingObject = false, previewingObject = false;
    int handle = -1;
    Annotation pending;
    bool dragging = false, selecting = false;
    int selected = -1;
    QPointF anchor;
    TextPosition textStart, textEnd;
    bool overlayMode = false;
    QPointer<QTextEdit> textEditor;
    QImage textEditBackground;
    Annotation textDraft;
    int textIndex = -1;
};
} // namespace SnapLing
