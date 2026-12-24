#include "Settings.h"
#include "platform/SecretStore.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
namespace SnapLing {
/**
 * @brief 提供稳定的供应商标识，避免配置依赖枚举顺序。
 * @param backend 要写入配置的服务类型。
 * @return 供应商标识，已有服务沿用原值。
 */
QString translationBackendId(TranslationBackend backend) {
    if (backend == TranslationBackend::BaiduGeneral)
        return "baidu";
    if (backend == TranslationBackend::BaiduLargeModel)
        return "baidu-llm";
    return "openai";
}
/**
 * @brief 还原配置中的服务类型。
 * @param id 配置文件或供应商预设中的标识。
 * @return 识别到的服务类型，未知标识按历史默认值处理。
 */
TranslationBackend translationBackendFromId(const QString &id) {
    if (id == "baidu")
        return TranslationBackend::BaiduGeneral;
    if (id == "baidu-llm")
        return TranslationBackend::BaiduLargeModel;
    return TranslationBackend::OpenAiCompatible;
}
/**
 * @brief 为百度服务选定与鉴权方式对应的端点。
 * @param backend 百度通用或大模型翻译类型。
 * @return 官方地址，也支持通过对应环境变量覆盖地址。
 */
QString baiduTranslationEndpoint(TranslationBackend backend) {
    if (backend == TranslationBackend::BaiduLargeModel) {
        constexpr auto api = "https://fanyi-api.baidu.com/ait/api/aiTextTranslate";
        return qEnvironmentVariable("SNAPLING_BAIDU_LLM_ENDPOINT", api);
    }
    return qEnvironmentVariable("SNAPLING_BAIDU_ENDPOINT",
                                "https://fanyi-api.baidu.com/api/trans/vip/translate");
}
/**
 * @brief 区分百度通用签名密钥和大模型 API Key 的环境变量。
 * @param backend 百度通用或大模型翻译类型。
 * @return 与服务对应的环境变量名。
 */
QString baiduTranslationKeyEnv(TranslationBackend backend) {
    if (backend == TranslationBackend::BaiduLargeModel)
        return "BAIDU_TRANSLATE_API_KEY";
    return "BAIDU_TRANSLATE_SECRET_KEY";
}
/**
 * @brief 判断是否使用百度翻译协议和固定的供应商设置。
 * @return 百度通用或大模型翻译返回 true。
 */
bool ProviderConfig::isBaidu() const {
    return backend == TranslationBackend::BaiduGeneral ||
           backend == TranslationBackend::BaiduLargeModel;
}
/**
 * @brief 接受服务根地址和完整的 Chat Completions 地址。
 * @return 保留查询参数的 HTTP(S) 端点，地址不合法时返回空 URL。
 */
QUrl ProviderConfig::openAiEndpoint() const {
    QUrl url(baseUrl.trimmed(), QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() ||
        (url.scheme() != "http" && url.scheme() != "https"))
        return {};
    auto path = url.path(QUrl::FullyEncoded);
    while (path.endsWith('/'))
        path.chop(1);
    if (!path.endsWith("/chat/completions"))
        path += "/chat/completions";
    url.setPath(path, QUrl::StrictMode);
    url.setFragment(QString());
    return url;
}
/**
 * @brief 生成系统凭据索引，隔离鉴权方式、账户和兼容服务。
 * @return 可传给 SecretStore 的名称，配置尚不完整时返回空字符串。
 */
QString ProviderConfig::credentialName() const {
    if (isBaidu()) {
        const auto id = appId.trimmed();
        if (id.isEmpty())
            return {};
        return backend == TranslationBackend::BaiduLargeModel
                   ? "baidu-llm-api-key:" + id
                   : SecretStore::baiduTranslationCredential(id);
    }
    const auto url = openAiEndpoint();
    if (url.isEmpty())
        return {};
    // 同一网关可保存多个供应商，用端点和配置名共同区分密钥。
    const auto account = url.toEncoded() + '\n' + name.trimmed().toUtf8();
    const auto hash = QCryptographicHash::hash(account, QCryptographicHash::Sha256);
    return "openai-translation:" + QString::fromLatin1(hash.toHex());
}
bool ProviderConfig::isLocal() const {
    if (backend != TranslationBackend::OpenAiCompatible)
        return false;
    auto h = QUrl(baseUrl).host().toLower();
    return h == "127.0.0.1" || h == "localhost" || h == "::1";
}
Settings::Settings(QString file)
    : store(file.isEmpty()
                ? QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/settings.ini"
                : file,
            QSettings::IniFormat) {
    QDir().mkpath(QFileInfo(store.fileName()).absolutePath());
    const int schema = store.value("schemaVersion", 0).toInt();
    if (schema < 2) {
        const auto desktops = qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(':', Qt::SkipEmptyParts);
        const bool gnomeWayland =
            (desktops.contains("GNOME", Qt::CaseInsensitive) ||
             qEnvironmentVariable("XDG_SESSION_DESKTOP").startsWith("gnome", Qt::CaseInsensitive) ||
             qEnvironmentVariable("XDG_SESSION_DESKTOP").startsWith("ubuntu", Qt::CaseInsensitive)) &&
            qEnvironmentVariable("XDG_SESSION_TYPE") == "wayland";
        if (gnomeWayland && store.value("capture/waylandMethod").toString() == "screenshot")
            store.setValue("capture/waylandMethod", "compositor");
        store.setValue("schemaVersion", 2);
        store.sync();
    }
    if (schema < 3) {
        // 旧版公共密钥没有账户标记，仅允许升级时已配置的百度 AppID 迁移它。
        if (store.value("ai/backend").toString() == "baidu")
            store.setValue("ai/legacyBaiduAppId", store.value("ai/appId").toString().trimmed());
        store.setValue("schemaVersion", 3);
        store.sync();
    }
}
QVariant Settings::value(QString key, QVariant fallback) const {
    return store.value(key, fallback);
}
bool Settings::contains(QString key) const {
    return store.contains(key);
}
void Settings::set(QString key, QVariant v) {
    store.setValue(key, v);
    store.sync();
}
QString Settings::baiduSecret(const QString &appId) const {
    const auto id = appId.trimmed();
    if (id.isEmpty())
        return {};
    auto secret = SecretStore::loadBaiduTranslationSecret(id);
    if (id != value("ai/legacyBaiduAppId").toString())
        return secret;
    if (secret.isEmpty()) {
        secret = SecretStore::load(SecretStore::baiduTranslationCredential());
        if (secret.isEmpty() || !SecretStore::store(SecretStore::baiduTranslationCredential(id), secret))
            return secret;
    }
    store.remove("ai/legacyBaiduAppId");
    store.sync();
    return secret;
}
/**
 * @brief 查找所选供应商保存的密钥，兼容旧版百度密钥迁移。
 * @param p 指定账户或端点的供应商配置。
 * @return 系统凭据中的密钥，找不到或无法读取时返回空字符串。
 */
QString Settings::translationSecret(const ProviderConfig &p) const {
    if (p.backend == TranslationBackend::BaiduGeneral)
        return baiduSecret(p.appId);
    const auto credential = p.credentialName();
    return credential.isEmpty() ? QString() : SecretStore::load(credential);
}
/**
 * @brief 读取当前供应商及参数，新旧百度配置采用各自的密钥环境变量。
 * @return 供设置页和翻译流程使用的配置，密钥单独读取。
 */
ProviderConfig Settings::provider() const {
    ProviderConfig p;
    p.backend = translationBackendFromId(value("ai/backend", "openai").toString());
    p.name = value("ai/name", p.name).toString();
    p.baseUrl = value("ai/url", p.isBaidu() ? baiduTranslationEndpoint(p.backend)
                                         : p.baseUrl).toString();
    p.model = value("ai/model", p.model).toString();
    p.keyEnv = value("ai/keyEnv", p.keyEnv).toString();
    if (p.isBaidu() && (p.keyEnv.isEmpty() || p.keyEnv == "SNAPLING_API_KEY"))
        p.keyEnv = baiduTranslationKeyEnv(p.backend);
    p.appId = value("ai/appId").toString().trimmed();
    p.targetLanguage = value("ai/language", p.targetLanguage).toString();
    p.timeoutSeconds = value("ai/timeout", 90).toInt();
    p.maxTokens = value("ai/maxTokens", 4096).toInt();
    p.temperature = value("ai/temperature", 0.1).toDouble();
    p.structuredJson = value("ai/json", true).toBool();
    p.disableThinking = value("ai/disableThinking", p.isLocal()).toBool();
    return p;
}
void Settings::saveProvider(const ProviderConfig &p) {
    set("ai/backend", translationBackendId(p.backend));
    set("ai/name", p.name);
    set("ai/url", p.baseUrl);
    set("ai/model", p.model);
    set("ai/keyEnv", p.keyEnv);
    set("ai/appId", p.appId);
    set("ai/language", p.targetLanguage);
    set("ai/timeout", p.timeoutSeconds);
    set("ai/maxTokens", p.maxTokens);
    set("ai/temperature", p.temperature);
    set("ai/json", p.structuredJson);
    set("ai/disableThinking", p.disableThinking);
}
} // namespace SnapLing
