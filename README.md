# SnapLing

C++20 / Qt6 Widgets 截图工具。提供真实桌面捕获、非破坏性标注、图片上的离线 OCR 文字选择，以及兼容 Ollama 和 OpenAI Chat Completions 的原地翻译。

当前版本为 **0.7.6**。本仓库包含可执行实现、内置 PaddleOCR 模型与运行时、自动化测试和打包工具。Windows 与 Wayland 屏幕访问仍需要交互式实机验收，具体执行记录见 [TESTING.md](TESTING.md)，缺项见 [LIMITATIONS.md](LIMITATIONS.md)。

## 已实现

- Windows GDI / Linux X11 XCB+RandR / Wayland 单次 Screenshot Portal 后端；先获取静态桌面，再显示选区。
- 主屏幕、指定显示器、整个桌面；矩形、窗口边界选择、椭圆、多边形、自由曲线；延时及倒计时取消。鼠标进入屏幕高亮整屏，单击选整屏、拖动选区域；松开后立即显示即时编辑工具栏，同时保留八向手柄，可反复移动、缩放选区，工具栏实时跟随。
- 原生或 Portal 全局快捷键、冲突提示、单实例命令转发、托盘和独立启动器入口。
- 矩形、椭圆、直线、箭头、画笔、荧光笔、文字、序号、马赛克、裁剪、旋转、翻转；标注颜色、线宽、字体、透明度、移动、修改和删除；撤销/重做。
- `.snapling` 版本化工程保存原图、编辑指令、OCR 和翻译布局；PNG 透明导出、JPG 背景色；异步保存图片。
- 本地 OCR 固定使用 PaddleOCR PP-OCRv6 Small，检测、识别、方向模型和推理运行环境随安装包提供。识别后可在原图上拖选文字，Ctrl+A 全选，Ctrl+C 复制文字或图片。
- 支持 Ollama、OpenAI 兼容接口（含 DeepSeek 预设）、百度通用和大模型文本翻译。提供供应商配置、连接测试、异步翻译、取消、超时、原地译文渲染和图片导出。
- 简单背景估色覆盖、复杂背景底板、字号自适应；容纳不了的文字阻止图片导出，工程仍保留完整内容。
- 钉在桌面、HEX 取色、ZXing 二维码识别、需确认的敏感信息打码建议、可关闭历史、主题与用户登录自动启动。
- Ubuntu GNOME Wayland 默认在合成器内冻结桌面并立即显示选区，扩展不可用时自动回退到系统单次截图。设置中保留系统单次截图和 ScreenCast 兼容模式，取图后关闭临时共享。

## Windows x64 安装

双击 `SnapLing-Windows-x64-Setup.exe`，安装完成后从开始菜单打开 SnapLing。也可以完整解压 `SnapLing-Windows-x64.zip` 并双击其中的 `bin/snapling.exe`。两种包都自带 Qt、OCR 模型和推理运行时。默认截图快捷键为 **Ctrl+Alt+A**。需要原地翻译时，在设置中配置所用的翻译服务。

## Linux 构建和运行

Ubuntu 24.04 / 26.04：

```bash
sudo apt install build-essential cmake ninja-build pkg-config python3-venv libxkbcommon-dev qt6-base-dev qt6-wayland qt6-gtk-platformtheme qt6-svg-dev libsecret-tools gnome-keyring \
  libpipewire-0.3-dev libx11-dev libxrandr-dev libxcb1-dev \
  libzxing-dev xvfb xauth xdotool fonts-noto-cjk
./tools/build.sh
./tools/run.sh
```

没有 sudo 的开发机可执行 `python3 tools/bootstrap-local.py`，将经 apt SHA256 校验的依赖提取至 `.deps`。构建机首次打包需要联网生成内置 PaddleOCR 运行环境；安装后的用户不需要 Python 配置或联网下载。详细配置与 Windows 构建见 [BUILD.md](BUILD.md)。

源码运行使用 `tools/run.sh`：加载项目内开发依赖，并在启动程序前准备当前用户的桌面入口，供 Wayland Portal 识别 SnapLing。便携包入口为 `dist/SnapLing/snapling`，不需要 `.deps`。

编译后运行 `./tools/install.sh`，即可把程序安装到 `~/.local/snapling`，并从 Ubuntu 应用菜单启动。用户目录安装无需 sudo。[Linux 安装说明](BUILD.md#linux-安装)

```bash
snapling --capture        # 矩形选区
snapling --full           # 全屏，显示器可在主界面选择
snapling --window         # 窗口边界选区；Wayland 在冻结屏幕上框选窗口内容
snapling --ocr
snapling --translate
snapling --delay 3
snapling --open picture.png
snapling --clipboard
snapling --background
snapling --quit
snapling --cancel-capture # 取消尚未完成的截图
```

重复启动会把命令传给已有实例。默认 **Ctrl+Alt+A**；全屏、窗口、延时、OCR、翻译的额外快捷键可在设置中配置。主界面单独显示快捷键状态，提供重新注册和「复制系统快捷键命令」。未注册成功时，把复制的绝对路径命令绑定到 Ubuntu「设置 → 键盘 → 自定义快捷键」。GNOME 没有托盘图标时，重新从启动器打开即可访问主界面。

## 截图与编辑

1. 按快捷键或点击「开始截图」，主窗口随即隐藏。完成或取消截图后，SnapLing 在后台继续运行。点击托盘菜单的「打开 SnapLing」可恢复主窗口。
2. 鼠标进入屏幕时绿色边框高亮整屏；单击选择该屏，或按住左键拖动选择区域。松开后立即显示深色即时编辑工具栏，同时选区保留八个绿色手柄：可反复拖动框内移动选区，或拖动边缘、角点调整宽高，工具栏跟随选区移动。点击标注工具或按 Enter 进入即时编辑，点击 ✅ 打开高级编辑器。悬停可查看图标名称。选中绘图或文字工具后，在工具栏下方直接调整颜色、线宽或字号。窄屏时主工具自动排成两行。多边形逐点单击，双击闭合后开始即时编辑。
3. 在当前选区直接使用矩形、椭圆、直线、箭头、画笔、文字、序号和马赛克。画完后单击标注即可选中，拖动标注可移动，拖动图形角点或线条端点可调整范围。点空白处可完成文字输入，双击文字可修改内容。序号可连续点击放置，点已有序号可调整。Delete 删除，Ctrl+Z / Ctrl+Shift+Z 撤销与重做。开启自动复制时，提交标注、撤销或重做会更新剪贴板中的截图。
4. 文字输入框透明，初始显示一行，输入换行时按内容增高。Enter 换行，Ctrl+Enter 或点击输入框外完成输入，Esc 取消本次文字输入。
5. 点击 OCR 后直接拖选图中文字。Ctrl+A 全选文字，Ctrl+C 复制所选原文；译文显示时复制对应译文，没有文字选区时复制图片。点击翻译图标后按钮变绿，译文叠加到当前文字位置；再次点击取消未完成任务并恢复原图，标注和已有译文图层保留。
6. 按 Enter 或点击 ✅ 打开独立高级编辑器，同一份文档保留全部标注、OCR、翻译、撤销与重做历史，可继续裁剪、旋转、翻转、精调译文、保存可编辑副本或将图片钉在桌面。复制和保存会保留即时编辑界面，❌ 或 Esc 取消截图。

Ubuntu GNOME Wayland 默认使用随 `.deb` 安装的合成器扩展。系统快捷设置、日历或其他弹出菜单展开时，也可以用 SnapLing 配置的截图键。扩展在接管鼠标前冻结各屏画面，让菜单保留在选区和导出的图像中。单击任一屏幕选择整屏，拖动选择局部。松手后把目标显示器的完整冻结图交给 SnapLing，用户可继续移动或缩放初始选区。扩展缺失、被停用或版本不匹配时，会自动回退到非交互式 Screenshot Portal，不建议依赖该回退路径的响应速度。

安装新版 `.deb` 后，SnapLing 会尝试自动启用随包的 GNOME 49/50 扩展。选择「整个桌面」和矩形模式即可使用即时框选。首次安装或升级扩展后仍需注销并重新登录一次，GNOME 才会加载新扩展代码。[启用步骤和模式范围](docs/GNOME_FLASH.md)

即时编辑与高级编辑共享 `Document`、`Canvas` 和 `EditorSession`。OCR、翻译和图片保存异步运行，可在任务执行中继续标注、撤销、复制或进入高级编辑器。错误显示在当前界面的状态提示中。远程翻译通过非阻塞确认控件显示发送目的地。

## 多显示器（Ubuntu Wayland）

1. 主界面的屏幕选项默认是「整个桌面（全部屏幕）」。只截某块外接屏时，可在下拉框选择对应的 HDMI/DP 显示器，列表同时显示尺寸和缩放比例。
2. 默认截图方式为「GNOME 即时框选」。只有扩展不可用或需要其他截图形状时，才改为「系统单次截图」；后者首次使用如有截图权限提示，请按系统提示授权。
3. 按 Ctrl+Alt+A，各屏分别显示冻结画面；鼠标移到哪块屏幕就高亮哪块，单击选整屏、拖动选区域。松开后立即显示工具栏；可继续反复移动或缩放，工具栏实时跟随。选择工具、按 Enter 或 ✅ 后显示 Canvas 编辑层。Esc 取消整个截图。
4. 单击整块屏幕后，所选屏幕外围会保留绿色边框，和局部框选一致。使用「全屏」模式和「整个桌面」可得到按屏幕布局排列的完整图片，在一个选区中按比例预览。系统单次截图保留 Portal 返回的像素比例；兼容模式按最高像素密度拼接。

若系统不支持单次完整桌面截图，可主动切换「兼容截图」；仅该模式需要系统选择共享屏幕，主界面可「重置兼容截图授权」。拒绝单次截图不会自动改用共享或系统框选。区域框选目前在一块屏幕内完成，跨屏连续拖动框选尚未实现。三台物理屏幕的 GNOME 授权与覆盖层仍需实机验证，自动化范围见 [TESTING.md](TESTING.md)，原理及上游接口依据见 [截图设计](docs/CAPTURE_DESIGN.md)。

若终端显示 `portal_screenshot_response code=2 has_uri=0`，表示系统没有交付图片，还没有进入多屏选区阶段。响应码 2 也可能来自截图服务错误，不能单凭此码断言权限被拒绝。新版会读取权限库并打印 `screenshot_permission app=... unidentified_host=...`；主界面的「重新请求截图授权」只清空 `io.snapling.SnapLing` 自己的截图授权决定，然后由系统重新询问，不直接写入允许，也不修改其他应用或未识别主机应用的记录。

**Ubuntu GNOME 首次使用系统单次截图**时，SnapLing 会临时显示单独的「截图授权」窗口。如果桌面提示窗口已就绪，请点击「截图授权」窗口，再在系统弹窗中允许 SnapLing 截图。授权后该窗口关闭，SnapLing 重新截取桌面并进入原先选择的截图模式。GNOME 可能将首次授权产生的图片也放进系统「图片」目录。系统记住允许后，后续快捷键直接截取当前桌面。

从源码运行时，`tools/run.sh` 会在启动 Qt 前自动准备 `io.snapling.SnapLing.desktop`，无需 sudo 或先安装整个项目：

```bash
./tools/run.sh
```

源码入口写入 `${XDG_DATA_HOME:-$HOME/.local/share}/applications`，指向当前源码目录中的 `tools/run.sh`。有效的用户安装入口优先使用。已有失效入口会更新，准备失败时会显示具体路径并停止启动。`--quit`、`--help` 和 `--version` 不写入口。也可单独运行 `./tools/install-desktop.sh` 准备入口。

`desktop_entry_installed=1` 只说明身份文件存在，不代表截图连接已经注册成功。新版为单次截图建立独立 D-Bus 连接，先等待 `Register(io.snapling.SnapLing)` 成功，再在同一连接请求 Screenshot；正常会打印 `portal_identity=registered app_id=io.snapling.SnapLing connection=dedicated`。这样不会沿用 Qt 共享连接被缓存的“未识别应用”身份，也不需要修改那条共用拒绝记录。

`./tools/install.sh` 会把 `~/.local/snapling` 中的桌面入口链接到用户的 XDG 应用目录。桌面入口使用已安装程序的绝对路径，Portal 可以直接找到它。可用 `./tools/install.sh --prefix /绝对路径` 指定其他用户安装目录。

退出旧进程后重新运行，按截图快捷键或点击「开始截图」，在系统询问时允许 SnapLing 截图。只有 SnapLing 自己保存了拒绝记录时，才需点击「重新请求截图授权」。不支持 Registry 的旧 Portal 明确打印 `portal_identity=legacy_unverified`，仍使用系统推断的身份；此时可从已安装的应用启动器运行。注册失败会显示原因并停止本次截图，不悄悄切回未识别身份或开启共享。仍有错误时请保留 `portal_identity`、权限状态及服务日志；程序不会自动清空共用权限或重启桌面服务。

## 离线 OCR

OCR 固定使用 PaddleOCR PP-OCRv6 Small。正式 Linux 和 Windows 包包含以下文件。

- `share/snapling/models/paddleocr/{det,rec,cls}` 下的三份 ONNX 模型和各自的 `inference.yml`。
- `share/snapling/paddleocr-runtime` 下固定的 CPU 推理环境、启动器和本地工作脚本。

安装后直接在设置中查看内置状态即可，不需要选择模型目录、执行初始化脚本或下载模型。识别在本机完成。设置页只显示模型与运行环境是否完整。当前截图已有识别结果时，再次点击 OCR 会重新识别。

识别后直接拖动图中文字；双击选择连续字词，Ctrl+双击选择整行。按 Ctrl+A 再按 Ctrl+C 可复制全文并保留换行。行框来自引擎，字符位置依据字宽估算，不代表精准字符检测。OCR 高亮不会写入导出的图片。

截图 OCR 使用分散文本模式，预处理深色画面和小字号，并将识别坐标还原到原图像素。相距较远的文字分成独立文字框，避免把弹窗菜单与背景内容拼成一行。

## 翻译服务配置

默认本机 Ollama：Base URL `http://127.0.0.1:11434/v1`，模型 `qwen3.5:4b`。模型须由用户在 Ollama 中预先安装；SnapLing 不启动、下载或常驻加载大模型。

在「设置 → 翻译服务」选择服务类型。可以添加、更新和删除已保存供应商。「测试连接」会向当前服务发送固定示例并显示译文。

- **百度大模型文本翻译**需要百度翻译开放平台的 AppID 和 API Key，也可设置 `BAIDU_TRANSLATE_API_KEY`。先开通大模型文本翻译服务，再在 API Key 管理页创建密钥。源语言自动检测，译文按 OCR 行回填。 [百度翻译产品页](https://fanyi-api.baidu.com/product/13) · [API Key 管理](https://fanyi-api.baidu.com/manage/apiKey)
- **OpenAI 兼容服务**填写 Base URL、模型和 API Key，可用服务根地址或完整的 `/chat/completions` 地址。可通过 `SNAPLING_API_KEY` 或自定义环境变量提供密钥。输出 token 上限和 Temperature 可设为「服务默认」。服务未实现 JSON 模式时，可关闭 `response_format`，模型仍需按提示返回带原文字块 ID 的 JSON。
- **DeepSeek**预设的 Base URL 为 `https://api.deepseek.com`，默认模型为 `deepseek-flash`，也可自行修改。API Key 可在设置中填写，或通过 `DEEPSEEK_API_KEY` 提供。 [DeepSeek API 文档](https://api-docs.deepseek.com/zh-cn/)

百度通用文本翻译需要填写百度翻译控制台的 AppID 和密钥。AppID 与供应商类型会随配置和已保存供应商保存；密钥按 AppID 保存，Linux 使用 GNOME Keyring，Windows 使用当前用户的凭据管理器，重新启动或重新选择百度供应商时自动取回。当前填写的密钥优先，其次使用已保存密钥，两者均为空时读取 `BAIDU_TRANSLATE_SECRET_KEY`。保存失败时设置窗口会显示原因并保留输入，解锁登录密钥环后可重新保存。升级时若已配置百度 AppID，首次读取时会把旧版公共密钥迁移到该账号。切换到其他 AppID 需填写该账号自己的密钥。SnapLing 按百度接口规范生成 MD5 签名，源语言使用自动检测，并按 OCR 行分批请求后映射回原文字框。

百度返回的分段可能跨越或拆开 OCR 文字框。SnapLing 按返回的原文合并属于同一框的片段，无法对齐的批次会拆小重试。

Ollama 和 DeepSeek 预设默认关闭思考模式，给译文留出输出 token。兼容服务不支持关闭思考的参数时，可取消勾选。生成被截断、仅返回思考过程或返回空内容时，应用会显示对应原因。

「保存」或「添加 / 更新供应商」会把填写的密钥写入系统密钥环。兼容服务按地址和供应商名称查找密钥，百度则按服务类型和 AppID 查找。当前输入优先，其次是已保存密钥，再读取环境变量。选中百度供应商并点击翻译即视为确认发送。远程 OpenAI 兼容服务会在发送前显示地址并等待确认。翻译请求只包含 OCR 文字。

自动翻译保留单独成行的路径、项目列表中路径上方的名称、技术日志键值、目标语言文字和低置信度内容。包含路径示例的说明仍可翻译。译文字号参考原图字形高度，优先利用同行空白，并以相邻 OCR 文字为边界。空间不足时允许小幅缩字号。需要单独处理时可先在 OCR 模式选择文字。 [排版限制](LIMITATIONS.md)

在高级编辑器中，点选绘图工具后可以直接选红、绿、蓝、黄、黑、白，或选自定义颜色。线宽提供四档，也可直接输入数值。文字工具显示字号和字体。绘图后可以随时点回笔迹、拖动标注或拖动图形手柄，双击文字即可改写。需要在已有笔迹上开始绘制时，按住 Alt 再拖动。右下角显示当前缩放百分比。

「保存图片」导出当前画面。「保存可编辑副本」生成 `.snapling` 文件，重新打开后仍可逐个修改标注。显示译文时，「译文背景」可选择自动取色覆盖或强制使用纯色底板。

框选完成后，点选框右下角的图钉即可结束截图，在选框原位显示带绿色边框的独立浮窗。开始或取消下一次截图时，已有钉图保持原位。拖动图片空白处或按住 Alt 拖动即可移动。拖窗口边缘、角点或滚动鼠标滚轮可等比缩放。拖选可见的 OCR 文字或译文，按 Ctrl+C 复制。没有识别结果时，浮窗会对当前画面运行一次本地 OCR。GNOME Wayland 的原位定位和置顶由启用的 SnapLing 截图加速扩展处理。

## 隐私与部署

历史默认关闭，仅启用后在图片导出时写入历史。OCR 和翻译不会自动运行；搜索、网络翻译均须主动触发。GNOME 即时框选只在截图期间持有冻结画面，空闲时没有取帧任务。工程保留原始图像，**打码后的工程仍含未打码原图**，对外分享请导出 PNG/JPG。

包构建：`tools/package-linux.sh`；AppImage：`packaging/linux/appimage.sh`；Windows 部署与安装脚本位于 `packaging/windows`。不同 Ubuntu 版本应在对应发行版或更老基线上构建，不能将 Ubuntu 26.04 编译的程序直接宣称兼容 24.04。
