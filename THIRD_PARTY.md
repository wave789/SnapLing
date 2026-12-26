# 第三方依赖

本项目自身源码 MIT。下表是依赖及开发环境版本；依赖许可证独立于本项目许可证。Linux 动态库的发行版版权说明由便携打包脚本收集至 share/licenses，OCR 模型版权随源码提供。

| 组件 | 当前主机版本 | 用途 | 上游 / 许可证 |
|---|---|---|---|
| Qt Base / Widgets / Network / Concurrent / DBus / Test | 6.10.2；最低 6.4 | GUI、网络、线程、测试 | https://code.qt.io/cgit/qt/qtbase.git/ · LGPL-3.0/GPL 或商业；测试构建见 Qt 各组件条款 |
| Qt SVG | 6.10.2 | 图标插件、开发图标工具 | https://code.qt.io/cgit/qt/qtsvg.git/ · LGPL-3.0/GPL 或商业 |
| Qt Wayland | 6.10.2 | Wayland 平台插件 | https://code.qt.io/cgit/qt/qtwayland.git/ · 依组件 LGPL/GPL 或商业 |
| PaddleOCR PP-OCRv6 Small | 项目内置 | 中英文检测、方向与识别模型 | 项目 `src/assets/models/PaddleOCR`；模型许可随模型文件提供 |
| RapidOCR | 3.10.0 | 固定 ONNX 推理工作层 | https://github.com/RapidAI/RapidOCR · Apache-2.0 |
| ONNX Runtime | 1.26.0 | CPU 模型推理 | https://github.com/microsoft/onnxruntime · MIT |
| Python 嵌入版 | Windows x64 3.13.12 | 独立 OCR 工作进程 | https://www.python.org/downloads/release/python-31312/ · PSF License |
| OpenCV Python headless / NumPy | 随运行时固定 | 图像预处理与后处理 | OpenCV Apache-2.0；NumPy BSD-3-Clause |
| Xlib / XRandR / XCB | 发行版 | X11 捕获、热键 | https://gitlab.freedesktop.org/xorg/lib · MIT/X11 |
| PipeWire / SPA | 1.6.2 | 授权后的帧读取 | https://gitlab.freedesktop.org/pipewire/pipewire · MIT |
| ZXing-C++ | 2.3.0 | 二维码解码（Windows 内置；Linux 随构建依赖启用） | https://github.com/zxing-cpp/zxing-cpp · Apache-2.0 |

正式 Linux DEB 包含固定的 PaddleOCR CPU 运行时及其 Python 依赖，安装用户不需要从 PyPI 下载。Tesseract、Leptonica 和 tessdata 仅在显式启用历史回归选项时参与开发构建，不属于默认 DEB。编译器、平台库、字体和 OpenSSL 等传递依赖由构建系统和发行版提供。发布包须保留实际所含组件的完整许可证，允许接收者替换 LGPL 动态库。

Windows x64 包提供 Qt 6.8.3 动态库与可替换插件。Qt 组件清单和 MinGW 运行库许可位于 `share/licenses`，Python 和轮子包的许可随运行时提供，微软 Visual C++ 运行库 DLL 以应用本地方式部署。[Qt 6.8.3 源码归档](https://download.qt.io/archive/qt/6.8/6.8.3/submodules/)
