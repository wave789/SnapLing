#pragma once
#include "core/Types.h"
#include "settings/Settings.h"
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QTimer>
namespace SnapLing {
class ITranslationProvider : public QObject {
    Q_OBJECT
  public:
    using QObject::QObject;
    virtual void translate(QVector<TranslationUnit> units, ProviderConfig config) = 0;
    virtual void cancel() = 0;
  signals:
    void completed(QVector<SnapLing::TranslationUnit> units, qint64 elapsedMs);
    void failed(QString message);
};
class OpenAiTranslationProvider final : public ITranslationProvider {
    Q_OBJECT
  public:
    explicit OpenAiTranslationProvider(QObject *parent = nullptr);
    void translate(QVector<TranslationUnit>, ProviderConfig) override;
    void cancel() override;
    static bool parse(QString content, QVector<TranslationUnit> &units, QString &error);

  private:
    QNetworkAccessManager network;
    QPointer<QNetworkReply> reply;
    QTimer timeout;
    bool cancelled = false;
};
class BaiduTranslationProvider final : public ITranslationProvider {
    Q_OBJECT
  public:
    explicit BaiduTranslationProvider(QObject *parent = nullptr);
    void translate(QVector<TranslationUnit>, ProviderConfig) override;
    void cancel() override;
    static QString languageCode(QString language);
    static bool parseResponse(const QByteArray &data, QVector<TranslationUnit> &units,
                              QString &error, bool *splitBatch = nullptr);

  private:
    void sendNext();
    void fail(QString error);
    QNetworkAccessManager network;
    QPointer<QNetworkReply> reply;
    QTimer timeout, retryDelay;
    bool cancelled = false, requestFailed = false, usedSplitRetry = false;
    QElapsedTimer elapsed;
    QVector<TranslationUnit> allUnits, translated;
    QList<QVector<TranslationUnit>> retryBatches;
    ProviderConfig activeConfig;
    int offset = 0;
    qint64 lastRequestMs = 0;
};
QVector<TranslationUnit> translationUnits(const QVector<OcrLine> &lines, QString language,
                                         bool automatic = false);
} // namespace SnapLing
Q_DECLARE_METATYPE(SnapLing::TranslationUnit)
Q_DECLARE_METATYPE(QVector<SnapLing::TranslationUnit>)
