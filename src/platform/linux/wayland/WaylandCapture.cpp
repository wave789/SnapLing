#include "WaylandCapture.h"
#include "Portal.h"
#include "PortalConnection.h"
#include "settings/Settings.h"
#ifdef SNAPLING_HAVE_PIPEWIRE
#include "PipeWireStream.h"
#endif
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusUnixFileDescriptor>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QBuffer>
#include <QImageReader>
#include <QScreen>
#include <QSettings>
#include <QSet>
#include <QUrl>
#include <QUuid>
#include <QtConcurrent>
#include <QtEndian>
#include <sys/stat.h>
#include <unistd.h>
namespace SnapLing {
static const QString iface = "org.freedesktop.portal.ScreenCast";
static const QString restoreKey = "wayland/multiScreenRestoreToken";
static const QString permissionService = "org.freedesktop.impl.portal.PermissionStore";
static const QString permissionPath = "/org/freedesktop/impl/portal/PermissionStore";
static const QString applicationId = "io.snapling.SnapLing";
static const QString compositorInterface = "io.snapling.Screenshot1";
static bool isGnomeDesktop() {
    const auto desktops = qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(':', Qt::SkipEmptyParts);
    if (desktops.contains("GNOME", Qt::CaseInsensitive))
        return true;
    const auto session = QFileInfo(qEnvironmentVariable("XDG_SESSION_DESKTOP")).completeBaseName().toLower();
    return session.startsWith("gnome") || session.startsWith("ubuntu");
}
static QDBusMessage compositorCall(const QString &method) {
    return QDBusMessage::createMethodCall("org.gnome.Shell", "/io/snapling/Screenshot", compositorInterface, method);
}
static QImage readCompositorImage(const QDBusUnixFileDescriptor &fd) {
    struct stat info {};
    if (fstat(fd.fileDescriptor(), &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size <= 0 || info.st_size > 512 * 1024 * 1024)
        return {};
    // A new open file description keeps prefetch reads independent from the sender's seeks.
    QFile file(QString("/proc/self/fd/%1").arg(fd.fileDescriptor()));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QString error;
    auto image = WaylandCapture::decodeCaptureImage(file, error);
    if (image.isNull())
        qWarning("gnome_handoff_decode_error=%s", qPrintable(error));
    return image;
}
QImage WaylandCapture::decodeCaptureImage(QIODevice &device, QString &error) {
    auto data = device.readAll();
    static const QByteArray magic("SNRAW1");
    if (data.startsWith(magic)) {
        if (data.size() < 32) {
            error = "原始纹理交接头不完整";
            return {};
        }
        const auto *bytes = reinterpret_cast<const uchar *>(data.constData());
        const auto version = qFromLittleEndian<quint16>(bytes + 6);
        const int width = qFromLittleEndian<qint32>(bytes + 8);
        const int height = qFromLittleEndian<qint32>(bytes + 12);
        const int stride = qFromLittleEndian<qint32>(bytes + 16);
        const auto format = qFromLittleEndian<quint32>(bytes + 20);
        const quint64 payloadSize = qFromLittleEndian<quint64>(bytes + 24);
        if (version != 1 || width <= 0 || height <= 0 || stride < width * 4 ||
            (format != 1 && format != 2) || payloadSize > quint64(data.size() - 32) ||
            payloadSize != quint64(stride) * quint64(height)) {
            error = QString("原始纹理交接参数无效：%1x%2 stride=%3 payload=%4")
                        .arg(width)
                        .arg(height)
                        .arg(stride)
                        .arg(payloadSize);
            return {};
        }
        // The compositor handoff is a screenshot, so its output is opaque. BGRX
        // avoids transparent-alpha loss; legacy premultiplied BGRA is interpreted
        // with the same opaque Qt layout for compatibility.
        QImage image(reinterpret_cast<uchar *>(data.data() + 32), width, height, stride,
                     QImage::Format_RGB32);
        if (image.isNull()) {
            error = "无法从原始 BGRA 纹理创建图像";
            return {};
        }
        return image.copy();
    }
    QBuffer buffer;
    buffer.setData(data);
    if (!buffer.open(QIODevice::ReadOnly)) {
        error = "无法打开截图图像数据";
        return {};
    }
    QImageReader reader(&buffer);
    const auto size = reader.size();
    if (size.isEmpty() || qint64(size.width()) * size.height() > 100000000) {
        error = "截图图像尺寸无效或超过 1 亿像素限制";
        return {};
    }
    auto image = reader.read();
    image.setDevicePixelRatio(1);
    if (image.isNull())
        error = reader.errorString();
    return image;
}
static bool sameLayout(const QVector<CaptureScreen> &a, const QVector<CaptureScreen> &b) {
    if (a.size() != b.size())
        return false;
    for (qsizetype i = 0; i < a.size(); ++i)
        if (a[i].name != b[i].name || a[i].desktop != b[i].desktop || a[i].devicePixelRatio != b[i].devicePixelRatio)
            return false;
    return true;
}
QVector<CaptureScreen> WaylandCapture::currentScreens() const {
    return screenProvider ? screenProvider() : captureScreenLayout();
}
WaylandCapture::WaylandCapture(QObject *p, StreamFactory factory, ScreenProvider screens)
    : ICaptureBackend(p), streamFactory(std::move(factory)), screenProvider(std::move(screens)) {
    const auto configured = Settings().value("capture/waylandMethod");
    method = methodFromSetting(configured.isValid()
                                   ? configured.toString()
                                   : (isGnomeDesktop() ? QStringLiteral("compositor") : QStringLiteral("screenshot")));
    frameTimer.setInterval(20);
    QDBusConnection::sessionBus().connect("org.gnome.Shell", "/io/snapling/Screenshot",
        compositorInterface, "Cancelled", this, SLOT(compositorCancelled()));
    connect(&frameTimer, &QTimer::timeout, this, &WaylandCapture::deliverFrame);
    auto changed = [this] {
        QSettings().remove(restoreKey);
        if (active || starting || capturePending)
            failSharing("显示器连接或布局已改变，请重新截图。");
    };
    auto watchScreen = [this, changed](QScreen *screen) {
        connect(screen, &QScreen::geometryChanged, this, [changed](const QRect &) { changed(); });
    };
    for (auto *screen : QGuiApplication::screens())
        watchScreen(screen);
    connect(qGuiApp, &QGuiApplication::screenAdded, this, [watchScreen, changed](QScreen *screen) {
        watchScreen(screen);
        changed();
    });
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, [changed](QScreen *) { changed(); });
}
WaylandCapture::~WaylandCapture() {
    resetSharing();
}
QString WaylandCapture::capabilities() const {
    return "默认一次捕获完整桌面，在各显示器上冻结画面并直接框选。首次使用可能需要系统截图授权。";
}
QString WaylandCapture::name() const {
    if (method == Method::Compositor)
        return "Wayland · GNOME 快速框选";
    return method == Method::Screenshot ? "Wayland · 单次桌面截图" : "Wayland · ScreenCast 兼容截图";
}
WaylandCapture::Method WaylandCapture::methodFromSetting(const QString &value) {
    if (value == "screencast")
        return Method::ScreenCast;
    if (value == "compositor")
        return Method::Compositor;
    return Method::Screenshot;
}
bool WaylandCapture::usesScreenshot(CaptureMode mode, int screen) const {
    return method == Method::Screenshot ||
           (method == Method::Compositor && (mode != CaptureMode::Region || screen != -1));
}
void WaylandCapture::setMethod(Method value) {
    if (method == value)
        return;
    resetSharing();
    method = value;
    compositorProtocol = -1;
}
void WaylandCapture::cancel() {
    if (temporarySharing || starting || request || resettingPermission || compositorPending || awaitingEditorReady)
        resetSharing();
    else {
        ++generation;
        capturePending = false;
        composing = false;
        frameTimer.stop();
#ifdef SNAPLING_HAVE_PIPEWIRE
        for (auto &source : sources)
            source.stream->setActive(false);
#endif
    }
}
void WaylandCapture::capture(CaptureMode mode, int screen) {
    if (capturePending || resettingPermission) {
        emit failed("已有截图请求，请先完成或取消");
        return;
    }
    const auto screens = currentScreens();
    if (screens.isEmpty() || screens.size() > 16 || screen >= screens.size()) {
        emit failed("所选显示器已断开，请重新选择显示器");
        return;
    }
    if ((active || starting) && !sameLayout(layout, screens)) {
        resetSharing();
        QSettings().remove(restoreKey);
    }
    layout = screens;
    allScreens = screen < 0;
    requestedScreen = allScreens ? QString() : screens[screen].name;
    capturePending = true;
    if (usesScreenshot(mode, screen)) {
        ++generation;
        frameWait.start();
        qInfo("capture_backend=screenshot screens=%lld target=%d", qlonglong(layout.size()), screen);
        portalCapture(ScreenshotPurpose::Capture);
        return;
    }
    if (method == Method::Compositor) {
        ++generation;
        frameWait.start();
        selectInCompositor();
        return;
    }
#ifdef SNAPLING_HAVE_PIPEWIRE
    if (active && !sources.empty()) {
        if (!requestedSourcesAvailable())
            return;
        waitForFrame();
        return;
    }
    if (!starting)
        beginSharing(true);
#else
    failSharing("此构建未启用 PipeWire，请在设置中使用系统单次截图。");
#endif
}
void WaylandCapture::checkScreenshotPermission(std::function<void(bool)> callback) {
    lookupScreenshotPermission([this, callback = std::move(callback)](QString own, QString, QString error) {
        if (own == "ask") {
            failSharing("系统设置为每次截图都询问。要在其他窗口上即时截图，请点击“重新请求截图授权”，并在系统询问是否允许随时截图时选择允许。");
            return;
        }
        // A missing entry or unreadable store can require a prompt. Ask with our window focused.
        // An explicit denial is left to the normal capture error / user-initiated reset flow.
        const bool needsConsent = own != "yes" && own != "no";
        qInfo("screenshot_permission_preflight app=%s foreground_consent=%d",
              error.isEmpty() ? qPrintable(own) : "unknown", needsConsent);
        callback(needsConsent);
    });
}
void WaylandCapture::authorizeScreenshot() {
    if (method == Method::ScreenCast || capturePending || resettingPermission || starting) {
        emit failed("当前无法请求截图授权，请先完成或取消正在进行的请求。");
        return;
    }
    ++generation;
    capturePending = true;
    portalCapture(ScreenshotPurpose::Authorize);
}
void WaylandCapture::portalCapture(ScreenshotPurpose purpose) {
    const auto job = generation;
    if (!screenshotConnection) {
        screenshotConnection = std::make_unique<PortalConnection>(applicationId);
        connect(screenshotConnection.get(), &PortalConnection::serviceRestarted, this, [this] {
            if (capturePending && method != Method::ScreenCast && !compositorPending)
                failSharing("系统截图服务已重启，请重新截图。");
        });
    }
    screenshotConnection->ensureRegistered(this, [this, job, purpose](QString error) {
        if (job != generation)
            return;
        if (!error.isEmpty()) {
            failSharing(error);
            return;
        }
        requestScreenshot(purpose);
    });
}
void WaylandCapture::requestScreenshot(ScreenshotPurpose purpose) {
    const auto job = generation;
    QElapsedTimer portalWait;
    portalWait.start();
    request = new PortalRequest(screenshotConnection->bus(), this);
    request->call("org.freedesktop.portal.Screenshot", "Screenshot", {QString()},
                  {{"interactive", false}, {"modal", false}},
                  [this, job, purpose, portalWait](uint code, QVariantMap data, QString error) {
        if (job != generation)
            return;
        request = nullptr;
        qInfo("portal_screenshot_response code=%u has_uri=%d portal_round_trip_ms=%lld",
              code, data.contains("uri"), portalWait.elapsed());
        if (code) {
            if (code == 2 && error.isEmpty())
                reportScreenshotFailure(purpose);
            else
                failSharing(error.isEmpty() ? QString("系统截图授权已取消（Portal 响应码 %1）。").arg(code)
                                            : "系统截图失败：" + error);
            return;
        }
        const QUrl uri(data["uri"].toString());
        if (!uri.isLocalFile()) {
            failSharing("系统未返回有效的本地截图文件");
            return;
        }
        if (purpose == ScreenshotPurpose::Authorize) {
            // The foreground authorization window may be in this image. Never hand it to an editor.
            capturePending = false;
            qInfo("portal_screenshot_consent=granted");
            emit screenshotAuthorized();
            return;
        }
        struct Result { CaptureFrame frame; QString error; QSize pixels; QRectF desktop; };
        QElapsedTimer imageWait;
        imageWait.start();
        auto *watcher = new QFutureWatcher<Result>(this);
        connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, job, imageWait] {
            auto result = watcher->result();
            watcher->deleteLater();
            if (job != generation)
                return;
            qInfo("portal_screenshot_pixels=%dx%d desktop=%.0f,%.0f,%.0fx%.0f image_prepare_ms=%lld",
                  result.pixels.width(), result.pixels.height(), result.desktop.x(), result.desktop.y(),
                  result.desktop.width(), result.desktop.height(), imageWait.elapsed());
            if (!sameLayout(layout, currentScreens())) {
                failSharing("截图期间显示器布局已改变，请重新截图。");
                return;
            }
            if (!result.error.isEmpty()) {
                failSharing(result.error);
                return;
            }
            result.frame.captureMs = frameWait.elapsed();
            capturePending = false;
            emit captured(result.frame);
        });
        watcher->setFuture(QtConcurrent::run(&workerPool, [path = uri.toLocalFile(), screens = layout,
                                                          target = requestedScreen, all = allScreens] {
            Result result;
            QImageReader reader(path);
            const auto size = reader.size();
            result.pixels = size;
            if (size.isEmpty() || qint64(size.width()) * size.height() > 100000000) {
                result.error = "系统截图尺寸无效或超过 1 亿像素限制";
                return result;
            }
            QImage image = reader.read();
            image.setDevicePixelRatio(1);
            if (image.isNull()) {
                result.error = "系统截图文件无法读取";
                return result;
            }
            CaptureFrame atlas;
            atlas.image = image;
            for (const auto &screen : screens) {
                if (screen.desktop.isEmpty()) {
                    result.error = "显示器布局无效，请重新截图";
                    return result;
                }
                atlas.desktop = atlas.desktop.united(screen.desktop);
            }
            result.desktop = atlas.desktop;
            // Mutter 的桌面截图使用统一的 stage 像素比例，不能把主屏图像误认为完整桌面。
            const qreal scale = image.width() / atlas.desktop.width();
            if (!qIsFinite(scale) || qAbs(image.height() - atlas.desktop.height() * scale) > 2) {
                result.error = "系统截图与显示器布局不匹配。请检查显示器缩放，或在设置中选择兼容截图。";
                return result;
            }
            for (auto screen : screens) {
                if (!all && screen.name != target)
                    continue;
                screen.image = image.copy(atlas.pixelRect(screen.desktop));
                screen.devicePixelRatio = scale;
                result.frame.screens << std::move(screen);
            }
            if (result.frame.screens.isEmpty()) {
                result.error = "所选显示器已断开，请重新截图";
                return result;
            }
            result.frame.screenName = result.frame.screens.first().name;
            result.frame.desktop = all ? atlas.desktop : result.frame.screens.first().desktop;
            result.frame.image = all ? image : result.frame.screens.first().image;
            return result;
        }));
    });
}
void WaylandCapture::selectInCompositor() {
    const auto job = generation;
    if (compositorProtocol >= 3) {
        openCompositorSelector();
        return;
    }
    if (compositorProtocol == 0) {
        qInfo("capture_fast_fallback=portal reason=cached_extension_protocol");
        portalCapture(ScreenshotPurpose::Capture);
        return;
    }
    compositorPending = true;
    qInfo("capture_backend=gnome_compositor_protocol screens=%lld", qlonglong(layout.size()));
    auto *version = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(compositorCall("GetVersion"), 1500), this);
    connect(version, &QDBusPendingCallWatcher::finished, this, [this, job, version] {
        const auto reply = version->reply();
        version->deleteLater();
        if (job != generation)
            return;
        const uint protocol = reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty()
                                  ? reply.arguments().first().toUInt()
                                  : 0;
        compositorProtocol = int(protocol);
        if (protocol < 3) {
            qInfo("capture_fast_fallback=portal reason=extension_protocol version=%u", protocol);
            compositorPending = false;
            portalCapture(ScreenshotPurpose::Capture);
            return;
        }
        openCompositorSelector();
    });
}
const CaptureScreen *WaylandCapture::compositorScreen(const QRectF &monitor) const {
    QRectF desktop;
    for (const auto &screen : layout)
        desktop = desktop.united(screen.desktop);
    for (const auto &screen : layout)
        if (screen.desktop == monitor)
            return &screen;
    for (const auto &screen : layout)
        if (screen.desktop.translated(-desktop.topLeft()) == monitor)
            return &screen;
    return nullptr;
}
void WaylandCapture::prepareCompositorMonitor() {
    const auto job = generation;
    auto *call = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(compositorCall("PrepareMonitor"), 100000), this);
    connect(call, &QDBusPendingCallWatcher::finished, this, [this, job, call] {
        const auto reply = call->reply();
        call->deleteLater();
        if (job != generation || reply.type() != QDBusMessage::ReplyMessage)
            return;
        const auto args = reply.arguments();
        if (reply.signature() != "hiiii" || args.size() != 5)
            return;
        const auto fd = qvariant_cast<QDBusUnixFileDescriptor>(args[0]);
        const QRectF monitor(args[1].toInt(), args[2].toInt(), args[3].toInt(), args[4].toInt());
        const auto *screen = compositorScreen(monitor);
        if (!fd.isValid() || !screen || !sameLayout(layout, currentScreens()))
            return;

        CaptureFrame frame;
        frame.desktop = screen->desktop;
        frame.screenName = screen->name;
        frame.fullMonitorImage = true;
        preparedMonitor = monitor;
        preparedPixels = QtConcurrent::run(&workerPool, [fd] { return readCompositorImage(fd); });
        auto *reader = new QFutureWatcher<QImage>(this);
        connect(reader, &QFutureWatcher<QImage>::finished, this, [this, job, reader, frame]() mutable {
            frame.image = reader->result();
            reader->deleteLater();
            if (job != generation || compositorFinalReceived || !capturePending || frame.image.isNull() ||
                !sameLayout(layout, currentScreens()))
                return;
            qInfo("gnome_monitor_prepared pixels=%dx%d screen=%s", frame.image.width(), frame.image.height(),
                  qPrintable(frame.screenName));
            emit monitorPrepared(std::move(frame));
        });
        reader->setFuture(preparedPixels);
    });
}
/**
 * @brief 通知合成器编辑器已准备好接管输入。
 * @details 新扩展可在应用弹出菜单抢占焦点时按用户设置复制选区。
 */
void WaylandCapture::compositorEditorReady() {
    if (!awaitingEditorReady)
        return;
    const auto job = generation;
    auto message = compositorCall(compositorProtocol >= 6 ? "EditorReadyWithClipboard"
                                                         : "EditorReady");
    if (compositorProtocol >= 6)
        message << Settings().value("general/autoCopy", true).toBool();
    auto *call = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(message, 2500), this);
    connect(call, &QDBusPendingCallWatcher::finished, this, [this, call, job] {
        call->deleteLater();
        if (job == generation) {
            awaitingEditorReady = false;
            emit compositorInputReady();
        }
    });
}
void WaylandCapture::compositorCancelled() {
    if (!compositorPending && !awaitingEditorReady)
        return;
    resetSharing();
    emit compositorSelectionCancelled();
}
void WaylandCapture::openCompositorSelector() {
    const auto job = generation;
    compositorPending = true;
    compositorFinalReceived = false;
    preparedMonitor = {};
    preparedPixels = {};
    qInfo("capture_backend=gnome_compositor screens=%lld", qlonglong(layout.size()));
    auto *call = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(compositorCall("SelectRegion"), 100000), this);
    connect(call, &QDBusPendingCallWatcher::finished, this, [this, job, call] {
        const auto reply = call->reply();
        call->deleteLater();
        if (job != generation)
            return;
        if (reply.type() == QDBusMessage::ErrorMessage) {
            const auto error = reply.errorName();
            if (error == compositorInterface + ".Cancelled") {
                compositorPending = false;
                resetSharing();
                emit compositorSelectionCancelled();
            } else if (error == compositorInterface + ".NotAllowed") {
                qWarning("capture_fast_rejected=not_allowed executable=%s",
                         qPrintable(QCoreApplication::applicationFilePath()));
                compositorPending = false;
                failSharing("GNOME 即时框选拒绝当前可执行文件身份：" +
                            QCoreApplication::applicationFilePath() +
                            "。请使用新版扩展，或从正式安装的 /usr/bin/snapling 启动。");
            } else if (error == compositorInterface + ".Busy") {
                failSharing("GNOME 正在进行其他截图或显示系统对话框。请完成后重试。");
            } else if (error == "org.freedesktop.DBus.Error.UnknownMethod" ||
                       error == "org.freedesktop.DBus.Error.UnknownObject" ||
                       error == "org.freedesktop.DBus.Error.UnknownInterface" ||
                       error == "org.freedesktop.DBus.Error.ServiceUnknown") {
                qInfo("capture_fast_fallback=portal reason=extension_unavailable");
                compositorPending = false;
                portalCapture(ScreenshotPurpose::Capture);
            } else {
                qInfo("capture_fast_fallback=portal reason=%s", qPrintable(error));
                compositorPending = false;
                portalCapture(ScreenshotPurpose::Capture);
            }
            return;
        }
        compositorFinalReceived = true;

        const auto args = reply.arguments();
        if (reply.signature() != "hiiiiiiii" || args.size() != 9) {
            failSharing("GNOME 返回的选区数据无效，请更新 SnapLing 和扩展。");
            return;
        }
        const auto fd = qvariant_cast<QDBusUnixFileDescriptor>(args[0]);
        const QRectF monitor(args[1].toInt(), args[2].toInt(), args[3].toInt(), args[4].toInt());
        const QRectF selected(args[5].toInt(), args[6].toInt(), args[7].toInt(), args[8].toInt());
        if (!fd.isValid() || monitor.isEmpty() || selected.isEmpty() ||
            !QRectF(QPointF(), monitor.size()).contains(selected) || !sameLayout(layout, currentScreens())) {
            failSharing("无法匹配 GNOME 返回的选区，请检查显示器连接并重新截图。");
            return;
        }
        const auto *output = compositorScreen(monitor);
        if (!output) {
            failSharing("GNOME 选区所在显示器与 SnapLing 的屏幕布局不匹配，请重新截图。");
            return;
        }

        CaptureFrame frame;
        frame.desktop = output->desktop;
        frame.screenName = output->name;
        frame.selectionComplete = true;
        frame.fullMonitorImage = true;
        frame.selectionViewport = selected;
        QElapsedTimer handoff;
        handoff.start();
        auto *reader = new QFutureWatcher<QImage>(this);
        const bool reusedPreparedImage = preparedMonitor == monitor && preparedPixels.isStarted();
        connect(reader, &QFutureWatcher<QImage>::finished, this,
                [this, job, reader, frame, handoff, fd, canRetry = reusedPreparedImage]() mutable {
            frame.image = reader->result();
            if (job != generation) {
                reader->deleteLater();
                return;
            }
            if (frame.image.isNull() && canRetry) {
                canRetry = false;
                reader->setFuture(QtConcurrent::run(&workerPool, [fd] { return readCompositorImage(fd); }));
                return;
            }
            reader->deleteLater();
            if (frame.image.isNull() || !sameLayout(layout, currentScreens())) {
                failSharing("无法读取 GNOME 选区，或显示器布局已改变，请重新截图。");
                return;
            }
            compositorPending = false;
            capturePending = false;
            awaitingEditorReady = compositorProtocol >= 5;
            frame.captureMs = frameWait.elapsed();
            qInfo("gnome_selection_ready pixels=%dx%d handoff_decode_ms=%lld screen=%s",
                  frame.image.width(), frame.image.height(), handoff.elapsed(), qPrintable(frame.screenName));
            emit captured(std::move(frame));
        });
        reader->setFuture(reusedPreparedImage ? preparedPixels
                                             : QtConcurrent::run(&workerPool, [fd] { return readCompositorImage(fd); }));
    });
    if (compositorProtocol >= 5)
        prepareCompositorMonitor();
}
void WaylandCapture::lookupScreenshotPermission(std::function<void(QString, QString, QString)> callback) {
    const auto job = generation;
    auto message = QDBusMessage::createMethodCall(permissionService, permissionPath, permissionService, "Lookup");
    message.setArguments({QString("screenshot"), QString("screenshot")});
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message, 2500), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, job, callback = std::move(callback)] {
        const auto reply = watcher->reply();
        watcher->deleteLater();
        if (job != generation)
            return;
        if (reply.errorName() == "org.freedesktop.portal.Error.NotFound") {
            callback("unset", "unset", {});
            return;
        }
        if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().isEmpty()) {
            qWarning("screenshot_permission_lookup_failed=%s", qPrintable(reply.errorName()));
            callback({}, {}, "无法读取系统权限记录。请查看系统截图服务日志，或点击“重新请求截图授权”后重试。");
            return;
        }
        const auto argument = qvariant_cast<QDBusArgument>(reply.arguments().first());
        if (argument.currentSignature() != "a{sas}") {
            callback({}, {}, "系统权限记录格式无效，请查看系统截图服务日志。");
            return;
        }
        QStringList own, host;
        argument.beginMap();
        while (!argument.atEnd()) {
            QString id;
            QStringList permissions;
            argument.beginMapEntry();
            argument >> id >> permissions;
            argument.endMapEntry();
            if (id == applicationId)
                own = permissions;
            else if (id.isEmpty())
                host = permissions;
        }
        argument.endMap();
        auto decision = [](const QStringList &values) -> QString {
            if (values.size() == 1 && (values.first() == "no" || values.first() == "yes" || values.first() == "ask"))
                return values.first();
            return "unset";
        };
        callback(decision(own), decision(host), {});
    });
}
void WaylandCapture::reportScreenshotFailure(ScreenshotPurpose purpose) {
    lookupScreenshotPermission([this, purpose](QString own, QString host, QString lookupError) {
        const QString error = "系统未提供截图（Portal 响应码 2）。";
        if (!lookupError.isEmpty()) {
            failSharing(error + lookupError);
            return;
        }
        qInfo("screenshot_permission app=%s unidentified_host=%s", qPrintable(own), qPrintable(host));
        if (own == "no")
            failSharing(error + "系统已记住对 SnapLing 截图权限的拒绝，不会再次弹窗。请点击“重新请求截图授权”，然后在系统弹窗中允许截图。");
        else if (host == "no" && !screenshotConnection->hasRegisteredIdentity())
            failSharing(error + "系统对未识别主机应用保存了拒绝记录。需检查 SnapLing 的桌面安装和应用身份；不会自动修改其他应用共用的权限。请复制终端日志排查。");
        else if (screenshotConnection->hasRegisteredIdentity() && own == "yes")
            failSharing(error + "截图连接已注册，系统记录为允许。请在终端查看本次截图服务错误：\n"
                        "journalctl --user -b -u xdg-desktop-portal -u xdg-desktop-portal-gnome -n 40 --no-pager");
        else if (purpose == ScreenshotPurpose::Authorize && own == "unset")
            failSharing(error + "系统尚未返回 SnapLing 的授权决定。请重新截图，并将 SnapLing 截图授权窗口置于前台。"
                        "如果仍无弹窗，请运行：\njournalctl --user -b -u xdg-desktop-portal -u xdg-desktop-portal-gnome -n 40 --no-pager");
        else if (screenshotConnection->hasRegisteredIdentity())
            failSharing(error + "本次截图连接已注册为 SnapLing，未发现 SnapLing 的已保存拒绝。请查看系统截图服务日志；未识别主机应用的拒绝记录不用于本次请求。");
        else
            failSharing(error + "未发现 SnapLing 或未识别主机应用的已保存拒绝记录。仍需检查实际应用身份及 xdg-desktop-portal、GNOME 截图服务日志；响应码 2 不能单独确定原因。");
    });
}
void WaylandCapture::resetScreenshotPermission() {
    if (capturePending || starting || resettingPermission) {
        emit failed("请先完成或取消当前请求，再重新请求截图授权。");
        return;
    }
    // 只清除本应用的授权决定，让系统再次询问；不写入 yes，不修改空 app ID 的共享记录。
    resettingPermission = true;
    const auto job = ++generation;
    auto message = QDBusMessage::createMethodCall(permissionService, permissionPath, permissionService, "SetPermission");
    message.setArguments({QString("screenshot"), true, QString("screenshot"), applicationId, QStringList{}});
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message, 2500), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, job] {
        const auto reply = watcher->reply();
        watcher->deleteLater();
        if (job != generation)
            return;
        resettingPermission = false;
        if (reply.type() == QDBusMessage::ErrorMessage) {
            failSharing("无法重新请求截图授权：" + reply.errorName() + "。请检查系统 PermissionStore 服务。");
            return;
        }
        qInfo("screenshot_permission_reset app=io.snapling.SnapLing decision=unset");
        emit screenshotPermissionReset();
    });
}
void WaylandCapture::startSharing() {
    if (!active && !starting) {
        layout = currentScreens();
        beginSharing(false);
    }
}
void WaylandCapture::resetScreenSelection() {
    const bool pending = capturePending;
    resetSharing();
    QSettings settings;
    settings.remove(restoreKey);
    settings.remove("wayland/restoreToken");
    if (pending)
        emit failed("已取消当前截图，请重新选择兼容截图的屏幕。");
}
void WaylandCapture::beginSharing(bool temporary) {
#ifndef SNAPLING_HAVE_PIPEWIRE
    Q_UNUSED(temporary)
    failSharing("此构建未启用 PipeWire，请安装 libpipewire-0.3-dev 并重新构建。");
#else
    starting = true;
    temporarySharing = temporary;
    const auto job = ++generation;
    PortalRequest::queryVersion(iface, this, [this, job](uint version, QString error) {
        if (job != generation)
            return;
        if (!version) {
            failSharing(error.isEmpty() ? "系统未提供兼容截图接口 ScreenCast" : error);
            return;
        }
        screenCastVersion = version;
        request = new PortalRequest(this);
        request->call(iface, "CreateSession", {},
                      {{"session_handle_token", "snapling_" + QUuid::createUuid().toString(QUuid::Id128)}},
                      [this, job](uint code, QVariantMap data, QString error) {
            if (job != generation)
                return;
            request = nullptr;
            if (code) {
                failSharing(error.isEmpty() ? "屏幕访问授权已取消" : error);
                return;
            }
            const auto handle = data.value("session_handle");
            session = handle.metaType() == QMetaType::fromType<QDBusObjectPath>()
                          ? qvariant_cast<QDBusObjectPath>(handle).path() : handle.toString();
            if (session.isEmpty()) {
                failSharing("Portal 未返回会话");
                return;
            }
            QDBusConnection::sessionBus().connect("org.freedesktop.portal.Desktop", session,
                "org.freedesktop.portal.Session", "Closed", this, SLOT(sessionClosed(QDBusMessage)));
            selectSources();
        });
    });
#endif
}
void WaylandCapture::waitForFrame() {
#ifdef SNAPLING_HAVE_PIPEWIRE
    for (auto &source : sources)
        source.stream->setActive(allScreens || source.screen.name == requestedScreen);
#endif
    frameWait.start();
    frameTimer.start();
    deliverFrame();
}
void WaylandCapture::deliverFrame() {
#ifdef SNAPLING_HAVE_PIPEWIRE
    if (!capturePending || !active || sources.empty() || composing)
        return;
    if (!sameLayout(layout, currentScreens())) {
        QSettings().remove(restoreKey);
        failSharing("显示器布局已改变，请重新截图并选择共享屏幕。");
        return;
    }
    QVector<CaptureScreen> frames;
    for (const auto &source : sources) {
        if (!allScreens && source.screen.name != requestedScreen)
            continue;
        auto frame = source.screen;
        frame.image = source.stream->latest();
        if (frame.image.isNull()) {
            if (frameWait.elapsed() >= 10000)
                failSharing("10 秒内未获得所有所选显示器的画面，请检查屏幕共享服务并重新选择屏幕。");
            return;
        }
        source.stream->setActive(false);
        frames << frame;
    }
    composing = true;
    frameTimer.stop();
    const auto job = generation;
    struct Result { CaptureFrame frame; QString error; };
    auto *watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, job] {
        auto result = watcher->result();
        watcher->deleteLater();
        if (job != generation)
            return;
        composing = false;
        if (!result.error.isEmpty()) {
            failSharing(result.error);
            return;
        }
        result.frame.captureMs = frameWait.elapsed();
        capturePending = false;
        if (temporarySharing)
            resetSharing();
        emit captured(result.frame);
    });
    watcher->setFuture(QtConcurrent::run(&workerPool, [frames = std::move(frames)]() mutable {
        Result result;
        result.frame = combineCaptureScreens(std::move(frames), result.error);
        return result;
    }));
#endif
}
bool WaylandCapture::requestedSourcesAvailable() {
#ifdef SNAPLING_HAVE_PIPEWIRE
    QSet<QString> names;
    for (const auto &source : sources)
        names.insert(source.screen.name);
    QStringList missing;
    if (allScreens) {
        for (const auto &screen : layout)
            if (!names.contains(screen.name))
                missing << screen.name;
    } else if (!names.contains(requestedScreen))
        missing << requestedScreen;
    if (!missing.isEmpty()) {
        QSettings().remove(restoreKey);
        failSharing("尚未授权这些显示器：" + missing.join("、") +
                    "。请点击“重置兼容截图授权”，在系统授权窗口中勾选需要的内置和外接屏幕。");
        return false;
    }
#endif
    return true;
}
void WaylandCapture::selectSources() {
    QVariantMap opts{{"types", uint(1)}, {"multiple", true}, {"cursor_mode", uint(1)}};
    if (screenCastVersion >= 4) {
        opts["persist_mode"] = uint(2);
        QString token = QSettings().value(restoreKey).toString();
        if (!token.isEmpty())
            opts["restore_token"] = token;
    }
    const auto job = generation;
    request = new PortalRequest(this);
    request->call(iface, "SelectSources", {QVariant::fromValue(QDBusObjectPath(session))}, opts,
                  [this, job](uint code, QVariantMap, QString error) {
                      if (job != generation)
                          return;
                      request = nullptr;
                      if (code) {
                          failSharing(error.isEmpty() ? "无法选择屏幕共享来源" : error);
                          return;
                      }
                      startSession();
                  });
}
void WaylandCapture::startSession() {
    const auto job = generation;
    request = new PortalRequest(this);
    request->call(iface, "Start", {QVariant::fromValue(QDBusObjectPath(session)), QString()}, {},
                  [this, job](uint code, QVariantMap data, QString error) {
                      if (job != generation)
                          return;
                      request = nullptr;
                      if (code) {
                          failSharing(error.isEmpty() ? "屏幕访问被拒绝" : error);
                          return;
                      }
                      openRemote(data);
                  });
}
void WaylandCapture::openRemote(const QVariantMap &data) {
#ifdef SNAPLING_HAVE_PIPEWIRE
    const auto arg = qvariant_cast<QDBusArgument>(data["streams"]);
    if (arg.currentSignature() != "a(ua{sv})") {
        failSharing("Portal 未返回有效的视频节点列表");
        return;
    }
    struct Node { uint id = 0; QVariantMap properties; };
    std::vector<Node> nodes;
    QSet<uint> ids;
    arg.beginArray();
    while (!arg.atEnd()) {
        Node node;
        arg.beginStructure();
        arg >> node.id >> node.properties;
        arg.endStructure();
        if (!node.id || ids.contains(node.id) || nodes.size() >= 16) {
            failSharing("Portal 返回的视频节点无效或重复");
            return;
        }
        ids.insert(node.id);
        nodes.push_back(std::move(node));
    }
    arg.endArray();
    if (nodes.empty()) {
        failSharing("Portal 未返回可用的视频节点");
        return;
    }
    auto pair = [](const QVariant &value, QPoint &point) {
        const auto argument = qvariant_cast<QDBusArgument>(value);
        if (argument.currentSignature() != "(ii)")
            return false;
        int x = 0, y = 0;
        argument.beginStructure();
        argument >> x >> y;
        argument.endStructure();
        point = {x, y};
        return true;
    };
    QSet<QString> used;
    for (const auto &node : nodes) {
        const auto &props = node.properties;
        if (props.contains("source_type") && props.value("source_type").toUInt() != 1) {
            failSharing("系统返回的来源不是显示器，请重新选择共享屏幕。");
            return;
        }
        QPoint position, size;
        const bool geometryKnown = pair(props.value("position"), position) && pair(props.value("size"), size) &&
                                   size.x() > 0 && size.y() > 0;
        const QRectF geometry(position, QSizeF(size.x(), size.y()));
        int match = -1;
        for (qsizetype i = 0; i < layout.size(); ++i) {
            if (used.contains(layout[i].name))
                continue;
            if (geometryKnown && qAbs(layout[i].desktop.x() - geometry.x()) <= 1 &&
                qAbs(layout[i].desktop.y() - geometry.y()) <= 1 &&
                qAbs(layout[i].desktop.width() - geometry.width()) <= 1 &&
                qAbs(layout[i].desktop.height() - geometry.height()) <= 1) {
                match = int(i);
                break;
            }
            if (!geometryKnown && !layout[i].name.isEmpty() &&
                (props.value("id").toString() == layout[i].name ||
                 props.value("mapping_id").toString() == layout[i].name))
                match = int(i);
        }
        if (match < 0 && layout.size() == 1 && nodes.size() == 1)
            match = 0;
        if (match < 0) {
            QSettings().remove(restoreKey);
            failSharing("无法将共享画面匹配到当前显示器。请重新选择共享屏幕；系统需要提供屏幕位置或名称。");
            return;
        }
        SharedSource source;
        source.node = node.id;
        source.serial = props.value("pipewire-serial").toString();
        source.screen = layout[match];
        if (geometryKnown)
            source.screen.desktop = geometry;
        used.insert(source.screen.name);
        sources.push_back(std::move(source));
    }
    if (capturePending && !requestedSourcesAvailable())
        return;
    if (temporarySharing && !allScreens)
        std::erase_if(sources, [this](const auto &source) { return source.screen.name != requestedScreen; });
    if (data.contains("restore_token"))
        QSettings().setValue(restoreKey, data["restore_token"]);
    const auto job = generation;
    opening = int(sources.size());
    for (size_t index = 0; index < sources.size(); ++index) {
        // 每一路流单独打开远程连接；不能让多个 PipeWire core 共享 dup 后的同一协议 socket。
        auto message = QDBusMessage::createMethodCall(
            "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", iface, "OpenPipeWireRemote");
        message.setArguments({QVariant::fromValue(QDBusObjectPath(session)), QVariantMap()});
        auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, index, job] {
            QDBusPendingReply<QDBusUnixFileDescriptor> reply = *watcher;
            watcher->deleteLater();
            if (job != generation || session.isEmpty())
                return;
            if (reply.isError()) {
                failSharing("无法连接 PipeWire 远程会话");
                return;
            }
            auto &source = sources[index];
            source.stream = streamFactory ? streamFactory() : std::make_unique<PipeWireStream>();
            if (!source.stream) {
                failSharing("无法创建 PipeWire 视频流");
                return;
            }
            const QPointer<PipeWireStream> stream(source.stream.get());
            connect(stream, &PipeWireStream::failed, this, [this, stream](QString error) {
                if (stream)
                    failSharing(error);
            });
            QString error;
            const int descriptor = reply.value().isValid() ? ::dup(reply.value().fileDescriptor()) : -1;
            if (descriptor < 0) {
                failSharing("Portal 未返回有效的 PipeWire 连接");
                return;
            }
            if (!source.stream->start(descriptor, source.node, source.serial, error)) {
                failSharing(error);
                return;
            }
            if (--opening == 0) {
                starting = false;
                active = true;
                emit sharingChanged(true);
                if (capturePending)
                    waitForFrame();
            }
        });
    }
#else
    Q_UNUSED(data)
#endif
}
void WaylandCapture::stopSharing() {
    const bool pending = capturePending;
    resetSharing();
    if (pending)
        emit failed("已停止屏幕访问，截图已取消。");
}
void WaylandCapture::failSharing(QString error) {
    qWarning("capture_failed backend=wayland reason=%s", qPrintable(error));
    resetSharing();
    emit failed(error);
}
void WaylandCapture::resetSharing() {
    resettingPermission = false;
    ++generation;
    if (compositorPending || awaitingEditorReady) {
        compositorPending = false;
        awaitingEditorReady = false;
        QDBusConnection::sessionBus().asyncCall(compositorCall("Cancel"), 2500);
    }
    preparedMonitor = {};
    preparedPixels = {};
    compositorFinalReceived = false;
    frameTimer.stop();
    starting = false;
    temporarySharing = false;
    capturePending = false;
    composing = false;
    layout.clear();
    if (request) {
        auto r = request;
        request = nullptr;
        r->cancel();
    }
#ifdef SNAPLING_HAVE_PIPEWIRE
    for (auto &source : sources)
        if (source.stream)
            source.stream->stop();
    sources.clear();
    opening = 0;
#endif
    if (!session.isEmpty()) {
        auto path = session;
        session.clear();
        QDBusConnection::sessionBus().disconnect("org.freedesktop.portal.Desktop", path,
                                                 "org.freedesktop.portal.Session", "Closed", this,
                                                 SLOT(sessionClosed(QDBusMessage)));
        auto m = QDBusMessage::createMethodCall("org.freedesktop.portal.Desktop", path,
                                                "org.freedesktop.portal.Session", "Close");
        QDBusConnection::sessionBus().asyncCall(m);
    }
    bool wasActive = active;
    active = false;
    if (wasActive)
        emit sharingChanged(false);
}
void WaylandCapture::sessionClosed(const QDBusMessage &message) {
    if (message.path() == session)
        stopSharing();
}
} // namespace SnapLing
