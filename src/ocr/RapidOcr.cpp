#include "RapidOcr.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtConcurrent>
#include <cmath>

namespace SnapLing {
namespace {
constexpr qsizetype outputLimit = 8 * 1024 * 1024;
constexpr qsizetype diagnosticLimit = 4096;

bool parseLines(const QByteArray &output, QSize imageSize, QVector<OcrLine> &lines) {
    const auto document = QJsonDocument::fromJson(output);
    const auto results = document.array();
    if (!document.isArray() || results.size() > 10000)
        return false;
    lines.reserve(results.size());
    for (const auto &value : results) {
        const auto result = value.toObject();
        const auto text = result.value("text");
        const auto points = result.value("box").toArray();
        const auto score = result.value("confidence").toDouble(-1);
        if (!text.isString() || points.size() != 4 || !std::isfinite(score) || score < 0 || score > 1)
            return false;

        OcrLine line;
        for (const auto &point : points) {
            const auto xy = point.toArray();
            if (xy.size() != 2 || !xy.at(0).isDouble() || !xy.at(1).isDouble())
                return false;
            const double x = xy.at(0).toDouble();
            const double y = xy.at(1).toDouble();
            if (!std::isfinite(x) || !std::isfinite(y))
                return false;
            line.polygon.append(QPointF(qBound(0.0, x, double(imageSize.width())),
                                        qBound(0.0, y, double(imageSize.height()))));
        }
        line.text = text.toString().trimmed();
        line.box = line.polygon.boundingRect();
        if (line.text.isEmpty() || line.box.isEmpty())
            continue;
        line.order = static_cast<int>(lines.size());
        line.paragraph = line.order;
        line.id = QString("line_%1").arg(line.order);
        line.confidence = score;
        lines.push_back(std::move(line));
    }
    return true;
}
} // namespace

/**
 * @brief 查找随程序部署的本地 OCR 启动程序。
 * @param profile 识别配置，Linux 使用对应脚本，Windows 共用解释器。
 * @return 启动程序绝对路径。缺失时返回预期安装路径供调用方报告错误。
 */
QString RapidOcr::launcher(Profile profile) {
    const auto configured = qEnvironmentVariable("SNAPLING_PADDLE_RUNTIME");
    if (!configured.isEmpty()) {
        const QFileInfo file(configured);
        if (file.isFile() && file.isExecutable())
            return file.absoluteFilePath();
    }
    const auto binary = QCoreApplication::applicationDirPath();
    const auto installed =
        QDir::cleanPath(binary + "/../share/snapling/paddleocr-runtime");
#ifdef Q_OS_WIN
    Q_UNUSED(profile)
    // 直接启动解释器，使含空格或中文的路径无需经过批处理脚本解析。
    const QString executable = "python.exe";
    const QStringList candidates{installed + '/' + executable,
                                 binary + "/paddleocr-runtime/" + executable};
#else
    const QString executable = profile == Profile::Paddle ? "run-paddle-ocr" : "run-ocr";
    const QStringList candidates{
        binary + "/paddleocr-runtime/" + executable,
        installed + '/' + executable,
        "/usr/share/snapling/paddleocr-runtime/" + executable,
        QDir::homePath() + "/.local/snapling/share/snapling/paddleocr-runtime/" +
            executable
    };
#endif
    for (const auto &path : candidates) {
        const QFileInfo file(path);
        if (file.isFile() && file.isExecutable())
            return file.absoluteFilePath();
    }
    return installed + '/' + executable;
}
/**
 * @brief 检查 PaddleOCR 推理需要的三个模型及对应配置。
 * @param directory 待检查的模型根目录，空路径视为缺失。
 * @return 所有必需文件都存在时返回真。
 */
bool RapidOcr::paddleModelsAvailable(const QString &directory) {
    if (directory.isEmpty())
        return false;
    const QDir root(directory);
    return QFileInfo(root.filePath("det/PP-OCRv6_small_det.onnx")).isFile() &&
           QFileInfo(root.filePath("det/inference.yml")).isFile() &&
           QFileInfo(root.filePath("cls/PP-OCR_text_angle.onnx")).isFile() &&
           QFileInfo(root.filePath("cls/inference.yml")).isFile() &&
           QFileInfo(root.filePath("rec/PP-OCRv6_small_rec.onnx")).isFile() &&
           QFileInfo(root.filePath("rec/inference.yml")).isFile();
}

/**
 * @brief 查找配套模型，在安装目录和开发目录之间选择可用的完整模型。
 * @param profile 识别引擎配置。Rapid 模型与该引擎启动程序同目录部署。
 * @return 模型根目录的绝对路径。缺失时返回预期的安装路径。
 */
QString RapidOcr::modelDirectory(Profile profile) {
    if (profile == Profile::Paddle) {
        const auto configured = qEnvironmentVariable("SNAPLING_PADDLE_MODELS");
        const auto binary = QCoreApplication::applicationDirPath();
        const auto installed =
            QDir::cleanPath(binary + "/../share/snapling/models/paddleocr");
        QStringList candidates{configured, installed,
                               binary + "/../src/assets/models/PaddleOCR"};
#ifndef Q_OS_WIN
        const auto userShare = QDir::homePath() + "/.local/snapling/share";
        candidates << "/usr/share/snapling/models/paddleocr"
                   << userShare + "/snapling/models/paddleocr";
#endif
        for (const auto &path : candidates) {
            if (paddleModelsAvailable(path))
                return QDir(path).absolutePath();
        }
        return installed;
    }
    return QFileInfo(launcher(profile)).dir().absoluteFilePath("models");
}

RapidOcr::RapidOcr(Profile selected, QObject *parent)
    : IOcrEngine(parent), profile(selected), engineName(selected == Profile::Paddle ? "PaddleOCR" : "RapidOCR") {
    deadline.setSingleShot(true);
    deadline.setInterval(45000);
    connect(&deadline, &QTimer::timeout, this, [this] { abort(engineName + " 识别超过 45 秒"); });
    connect(&process, &QProcess::readyReadStandardOutput, this, [this] {
        const auto chunk = process.readAllStandardOutput();
        if (!abortReason.isEmpty())
            return;
        if (chunk.size() > outputLimit - output.size()) {
            abort(engineName + " 返回的识别结果过大");
            return;
        }
        output.append(chunk);
    });
    connect(&process, &QProcess::readyReadStandardError, this, [this] {
        const auto chunk = process.readAllStandardError();
        diagnostics.append(chunk.first(qMin(chunk.size(), diagnosticLimit - diagnostics.size())));
    });
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish({}, abortReason.isEmpty() ? "无法启动内置 " + engineName + "，请重新安装 SnapLing。" : abortReason);
    });
    connect(&process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (!abortReason.isEmpty()) {
            finish({}, abortReason);
            return;
        }
        if (status != QProcess::NormalExit || code != 0) {
            auto detail = QString::fromUtf8(diagnostics).simplified().left(300);
            finish({}, detail.isEmpty() ? engineName + " 识别失败，请检查运行环境和模型。" : engineName + "：" + detail);
            return;
        }
        QVector<OcrLine> lines;
        if (!parseLines(output, imageSize, lines)) {
            finish({}, "内置 " + engineName + " 返回了无法读取的识别结果，请重新安装 SnapLing。");
            return;
        }
        finish(std::move(lines), {});
    });
}

RapidOcr::~RapidOcr() {
    disconnect(&process, nullptr, this, nullptr);
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished(1000);
    }
}

void RapidOcr::recognize(QImage image, QString, QString, bool) {
    if (input) {
        emit failed("OCR 正在运行，请先取消或等待完成");
        return;
    }
    if (image.isNull()) {
        emit failed("没有可识别的图像");
        return;
    }
    const auto helper = launcher(profile);
    const QFileInfo file(helper);
    if (!file.isFile() || !file.isExecutable()) {
        emit failed("未找到内置 " + engineName + " 运行环境。请使用包含 OCR 运行时的 SnapLing 安装包重新安装。");
        return;
    }

    auto workspace = std::make_shared<QTemporaryDir>(QDir::temp().filePath("SnapLing-OCR-XXXXXX"));
    if (!workspace->isValid()) {
        emit failed("无法创建 " + engineName + " 临时目录");
        return;
    }
    input = workspace;
    imageSize = image.size();
    elapsed.start();
    deadline.start();
    const auto imagePath = workspace->filePath("input.png");
    auto *writer = new QFutureWatcher<bool>(this);
    connect(writer, &QFutureWatcher<bool>::finished, this, [this, writer, workspace, helper, imagePath] {
        const bool wroteImage = writer->result();
        writer->deleteLater();
        if (input != workspace)
            return;
        if (!wroteImage) {
            finish({}, "无法写入 " + engineName + " 临时图片");
            return;
        }
        startProcess(helper, imagePath);
    });
    writer->setFuture(QtConcurrent::run([image = std::move(image), workspace, imagePath] {
        return image.save(imagePath, "PNG");
    }));
}

/**
 * @brief 启动离线推理并通过进程管道接收 UTF-8 JSON。
 * @param helper 私有解释器或 Linux 启动脚本的绝对路径。
 * @param imagePath 已写入当前任务临时目录的 PNG 绝对路径。
 * @details 启动失败由已连接的 QProcess 错误信号处理。
 */
void RapidOcr::startProcess(const QString &helper, const QString &imagePath) {
    process.setStandardInputFile(QProcess::nullDevice());
    QStringList arguments;
#ifdef Q_OS_WIN
    // Windows 的重定向输出可能使用系统代码页，强制 UTF-8 保留识别出的中文。
    arguments << "-I" << "-X" << "utf8" << "-B"
              << QFileInfo(helper).dir().filePath("rapidocr-worker.py");
    if (profile == Profile::Paddle)
        arguments << "--paddleocr";
#endif
    if (profile == Profile::Paddle)
        arguments << modelDirectory(profile);
    arguments << imagePath;
    process.start(helper, arguments);
}

void RapidOcr::cancel() {
    if (input)
        abort("OCR 已取消");
}

void RapidOcr::abort(QString reason) {
    if (!abortReason.isEmpty())
        return;
    if (process.state() == QProcess::NotRunning) {
        finish({}, std::move(reason));
        return;
    }
    abortReason = std::move(reason);
    process.kill();
}

void RapidOcr::finish(QVector<OcrLine> lines, QString error) {
    deadline.stop();
    input.reset();
    output.clear();
    diagnostics.clear();
    abortReason.clear();
    if (error.isEmpty())
        emit completed(std::move(lines), elapsed.elapsed(), true);
    else
        emit failed(std::move(error));
}
} // namespace SnapLing
