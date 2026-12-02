#pragma once
#include "editor/Canvas.h"
#include "editor/Document.h"
#include "editor/EditorSession.h"
#include "settings/Settings.h"
#include "translation/TranslationProvider.h"
#include <QMainWindow>
class QToolBar;
namespace SnapLing {
class EditorWindow final : public QMainWindow {
    Q_OBJECT
  public:
    EditorWindow(QImage image, Settings &settings, ProviderConfig &config);
    explicit EditorWindow(std::shared_ptr<EditorSession> session);
    ~EditorWindow() override;
    Document *document() {
        return &doc;
    }
    Canvas *canvasWidget() {
        return canvas;
    }
    void runOcr(bool thenTranslate = false);
    void translate();
    void copy();
    bool loadProject(QString path);
  signals:
    void settingsRequested();

  protected:
    void changeEvent(QEvent *event) override;

  private:
    void updateCommandBarColors();
    void saveImage();
    void saveProject();
    void sensitive();
    void requestTranslationApproval(QString endpoint);
    std::shared_ptr<EditorSession> editing;
    Settings &settings;
    Document &doc;
    Canvas *canvas;
    QToolBar *actions = nullptr, *output = nullptr;
    QString savedPath;
    QAction *cancelAction;
};
} // namespace SnapLing
