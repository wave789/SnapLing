#include "SecretStore.h"
#ifdef Q_OS_WIN
#include <windows.h>
#include <wincred.h>
#include <memory>
#else
#include <QProcess>
#include <QStandardPaths>
#endif

namespace SnapLing::SecretStore {
#ifdef Q_OS_WIN
namespace {
std::wstring targetName(const QString &name) {
    return ("SnapLing/" + name).toStdWString();
}
}
bool available() { return true; }
QString load(const QString &name) {
    PCREDENTIALW raw = nullptr;
    if (!CredReadW(targetName(name).c_str(), CRED_TYPE_GENERIC, 0, &raw))
        return {};
    std::unique_ptr<CREDENTIALW, decltype(&CredFree)> credential(raw, CredFree);
    return QString::fromUtf8(reinterpret_cast<const char *>(credential->CredentialBlob),
                             credential->CredentialBlobSize);
}
bool store(const QString &name, const QString &secret, QString *error) {
    if (error)
        error->clear();
    if (secret.isEmpty())
        return remove(name);
    auto target = targetName(name);
    auto bytes = secret.toUtf8();
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = target.data();
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(bytes.data());
    credential.CredentialBlobSize = static_cast<DWORD>(bytes.size());
    const bool saved = CredWriteW(&credential, 0);
    const auto code = saved ? ERROR_SUCCESS : GetLastError();
    SecureZeroMemory(bytes.data(), bytes.size());
    if (!saved && error)
        *error = QString("Windows 凭据管理器保存失败（%1），请检查当前登录账户。").arg(code);
    return saved;
}
bool remove(const QString &name) {
    return CredDeleteW(targetName(name).c_str(), CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND;
}
#else
namespace {
QString executable() {
    return QStandardPaths::findExecutable("secret-tool");
}

QStringList attributes(const QString &name) {
    return {"application", "snapling", "credential", name};
}

bool run(const QStringList &arguments, const QByteArray &input, QByteArray *output = nullptr,
         QString *error = nullptr) {
    const auto tool = executable();
    if (tool.isEmpty()) {
        if (error)
            *error = "找不到系统密钥环工具，请安装 libsecret-tools 后重新保存。";
        return false;
    }
    QProcess process;
    process.setProgram(tool);
    process.setArguments(arguments);
    process.start();
    if (!process.waitForStarted(1000)) {
        if (error)
            *error = "无法启动系统密钥环工具，请检查 libsecret-tools 安装。";
        return false;
    }
    if (!input.isNull())
        process.write(input);
    process.closeWriteChannel();
    if (!process.waitForFinished(5000)) {
        process.kill();
        process.waitForFinished(1000);
        if (error)
            *error = "保存密钥超时，请解锁登录密钥环后重新保存。";
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        if (error)
            *error = "系统密钥环未保存密钥，请确认 gnome-keyring 正在运行并已解锁，然后重新保存。";
        return false;
    }
    if (output)
        *output = process.readAllStandardOutput();
    return true;
}
} // namespace

bool available() {
    return !executable().isEmpty();
}

QString load(const QString &name) {
    QStringList arguments{"lookup"};
    arguments << attributes(name);
    QByteArray output;
    if (!run(arguments, {}, &output))
        return {};
    return QString::fromUtf8(output).trimmed();
}

bool store(const QString &name, const QString &secret, QString *error) {
    if (error)
        error->clear();
    if (secret.isEmpty())
        return remove(name);
    QStringList arguments{"store", "--label=SnapLing translation credential"};
    arguments << attributes(name);
    return run(arguments, secret.toUtf8(), nullptr, error);
}

bool remove(const QString &name) {
    QStringList arguments{"clear"};
    arguments << attributes(name);
    return run(arguments, {});
}
#endif

QString baiduTranslationCredential(const QString &appId) {
    const auto id = appId.trimmed();
    return id.isEmpty() ? QStringLiteral("baidu-general-secret") : "baidu-general-secret:" + id;
}

QString loadBaiduTranslationSecret(const QString &appId) {
    if (appId.trimmed().isEmpty())
        return {};
    return load(baiduTranslationCredential(appId));
}
} // namespace SnapLing::SecretStore
