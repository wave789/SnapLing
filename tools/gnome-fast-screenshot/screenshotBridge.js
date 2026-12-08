import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';
import St from 'gi://St';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {RegionSelector} from './regionSelector.js';

const PATH = '/io/snapling/Screenshot';
const IFACE = 'io.snapling.Screenshot1';
const XML = `<node>
  <interface name="${IFACE}">
    <method name="GetVersion"><arg type="u" direction="out"/></method>
    <method name="RegisterShortcut">
      <arg name="accelerator" type="s" direction="in"/>
      <arg name="action" type="u" direction="out"/>
    </method>
    <method name="UnregisterShortcut"/>
    <signal name="ShortcutActivated">
      <arg name="action" type="u"/><arg name="token" type="s"/>
    </signal>
    <signal name="ShortcutLost"><arg name="action" type="u"/></signal>
    <method name="SelectRegion">
      <arg name="png" type="h" direction="out"/>
      <arg name="monitor_x" type="i" direction="out"/>
      <arg name="monitor_y" type="i" direction="out"/>
      <arg name="monitor_width" type="i" direction="out"/>
      <arg name="monitor_height" type="i" direction="out"/>
      <arg name="selection_x" type="i" direction="out"/>
      <arg name="selection_y" type="i" direction="out"/>
      <arg name="selection_width" type="i" direction="out"/>
      <arg name="selection_height" type="i" direction="out"/>
    </method>
    <method name="PrepareMonitor">
      <arg type="h" direction="out"/>
      <arg type="i" direction="out"/><arg type="i" direction="out"/>
      <arg type="i" direction="out"/><arg type="i" direction="out"/>
    </method>
    <method name="EditorReady"/>
    <method name="EditorReadyWithClipboard">
      <arg name="copy" type="b" direction="in"/>
    </method>
    <method name="Cancel"/>
    <signal name="Cancelled"/>
  </interface>
</node>`;

function callerPid(invocation) {
    return new Promise((resolve, reject) => {
        invocation.get_connection().call(
            'org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus',
            'GetConnectionUnixProcessID', new GLib.Variant('(s)', [invocation.get_sender()]),
            new GLib.VariantType('(u)'), Gio.DBusCallFlags.NONE, 2000, null,
            (connection, result) => {
                try {
                    resolve(connection.call_finish(result).deep_unpack()[0]);
                } catch (error) {
                    reject(error);
                }
            });
    });
}

/**
 * 从会话总线查出实际调用进程，避免使用调用方自行声明的身份。
 * @param {Gio.DBusMethodInvocation} invocation 会话总线调用。
 * @returns {Promise<object>} 调用方 PID 和可执行路径，查找失败时返回空对象。
 */
async function callerExecutable(invocation) {
    try {
        const pid = await callerPid(invocation);
        return {pid, executable: GLib.file_read_link(`/proc/${pid}/exe`)};
    } catch {
        return {};
    }
}

function allowedExecutables(extensionPath) {
    const prefix = GLib.canonicalize_filename('../../../..', extensionPath);
    return new Set([
        GLib.build_filenamev([prefix, 'bin', 'snapling']),
        '/usr/bin/snapling',
        GLib.build_filenamev([GLib.get_home_dir(), '.local', 'snapling', 'bin', 'snapling']),
    ]);
}

function isUserOwnedSnapLingBuild(executable) {
    if (GLib.path_get_basename(executable) !== 'snapling' ||
        !executable.startsWith(`${GLib.get_home_dir()}/`))
        return false;
    try {
        const info = Gio.File.new_for_path(executable).query_info(
            'owner::user,access::can-execute', Gio.FileQueryInfoFlags.NONE, null);
        return info.get_attribute_boolean('access::can-execute') &&
            info.get_attribute_string('owner::user') === GLib.get_user_name();
    } catch {
        return false;
    }
}

function canCapture() {
    return !Main.sessionMode.isLocked && !Main.sessionMode.isGreeter &&
        typeof Shell.Screenshot.prototype.screenshot_stage_to_content === 'function' &&
        typeof Shell.Screenshot.composite_to_stream === 'function';
}

/**
 * 计算显示器在冻结纹理中的像素位置，供编辑图和剪贴板使用同一坐标基准。
 * @param {object} snapshot 冻结纹理、舞台范围及缩放比例。
 * @param {object} monitor 当前显示器在舞台中的矩形。
 * @returns {object} 纹理及可安全导出的显示器像素范围，范围无效时抛错。
 */
function monitorPixels({bounds: source, content, scale}, monitor) {
    if (![monitor.x, monitor.y, monitor.width, monitor.height].every(Number.isInteger))
        throw new Error('invalid monitor bounds');
    if (!Number.isFinite(scale) || scale <= 0)
        throw new Error('invalid scale');
    const texture = content.get_texture();
    const x = Math.round((monitor.x - source.x) * scale);
    const y = Math.round((monitor.y - source.y) * scale);
    const w = Math.round((monitor.x + monitor.width - source.x) * scale) - x;
    const h = Math.round((monitor.y + monitor.height - source.y) * scale) - y;
    if (x < 0 || y < 0 || w <= 0 || h <= 0 || w * h > 100_000_000 ||
        x + w > texture.get_width() || y + h > texture.get_height())
        throw new Error('invalid selection bounds');
    return {texture, x, y, w, h, scale};
}

/**
 * 导入整块冻结显示器，让编辑器可继续移动或放大选区。
 * @param {object} selection 目标显示器及其快照。
 * @param {Gio.OutputStream} stream 用于交接图像的可写流。
 */
async function writeMonitor({snapshot, monitor}, stream) {
    const {texture, x, y, w, h, scale} = monitorPixels(snapshot, monitor);
    await Shell.Screenshot.composite_to_stream(texture, x, y, w, h, scale,
        null, 0, 0, 1, stream);
    stream.flush(null);
}

/**
 * 将确认的选区裁成 PNG，供 Shell 在原生菜单仍占用焦点时发布。
 * @param {object} selection 已确认的选区、显示器和同一张快照。
 * @returns {Promise<GLib.Bytes>} 可写入剪贴板的 PNG 字节。
 */
async function encodeSelection({snapshot, monitor, area}) {
    const {texture, x, y, w, h, scale} = monitorPixels(snapshot, monitor);
    const sx = w / monitor.width;
    const sy = h / monitor.height;
    // 与 Qt 的 pixelRect 一致，向外取整以保留选区边缘的原始像素。
    const left = Math.max(0, Math.floor((area.x - monitor.x) * sx));
    const top = Math.max(0, Math.floor((area.y - monitor.y) * sy));
    const right = Math.min(w, Math.ceil((area.x + area.width - monitor.x) * sx));
    const bottom = Math.min(h, Math.ceil((area.y + area.height - monitor.y) * sy));
    const stream = Gio.MemoryOutputStream.new_resizable();
    try {
        await Shell.Screenshot.composite_to_stream(texture,
            x + left, y + top, right - left, bottom - top, scale, null, 0, 0, 1, stream);
    } finally {
        stream.close(null);
    }
    return stream.steal_as_bytes();
}

/** @returns {boolean} 当前是否映射了可能占用 Wayland 输入的应用菜单。 */
function hasApplicationPopup() {
    const types = [Meta.WindowType.MENU, Meta.WindowType.DROPDOWN_MENU,
        Meta.WindowType.POPUP_MENU, Meta.WindowType.COMBO];
    return global.get_window_actors().some(actor =>
        actor.mapped && types.includes(actor.meta_window?.get_window_type()));
}

export class ScreenshotBridge {
    /**
     * 导出截图接口，并监听分配给 SnapLing 的快捷键。
     * @param {string} extensionPath 已加载扩展的安装路径。
     */
    constructor(extensionPath) {
        this._allowed = allowedExecutables(extensionPath);
        this._pending = null;
        this._shortcuts = new Map();
        this._shortcutRequests = new Map();
        this._dbus = Gio.DBusExportedObject.wrapJSObject(XML, this);
        this._dbus.export(Gio.DBus.session, PATH);
        this._accelerator = global.display.connect('accelerator-activated',
            (_display, action) => this._shortcutActivated(action));
        this._sessionChanged = Main.sessionMode.connect('updated', () => {
            if (!canCapture()) {
                this._cancel(this._pending);
                this._clearHandoff();
            }
        });
        this._monitorsChanged = Main.layoutManager.connect('monitors-changed', () => {
            this._cancel(this._pending);
            this._clearHandoff();
        });
        this._windowMapped = global.window_manager.connect('map', (_manager, actor) => this._editorMapped(actor));
        this._windowMoved = global.display.connect('window-entered-monitor', (_display, _index, window) =>
            this._editorMapped(window.get_compositor_private()));
    }

    /** @returns {number} 扩展支持的截图协议版本。 */
    GetVersion() {
        return 6;
    }

    /**
     * 判断调用者能否使用截图接口和注册截图键。
     * @param {?string} executable 总线调用进程的实际可执行路径。
     * @returns {boolean} 是否属于已安装或当前用户构建的 SnapLing。
     */
    _isAllowed(executable) {
        return Boolean(executable &&
            (this._allowed.has(executable) || isUserOwnedSnapLingBuild(executable)));
    }

    /**
     * 注册一个在桌面及 GNOME 弹出菜单中工作的快捷键。
     * @param {string[]} params 包含一个 GNOME 格式的按键组合。
     * @param {Gio.DBusMethodInvocation} invocation 返回动作 ID，零表示注册失败。
     */
    async RegisterShortcutAsync([accelerator], invocation) {
        const sender = invocation.get_sender();
        const request = {};
        this._shortcutRequests.set(sender, request);
        try {
            const {executable} = await callerExecutable(invocation);
            // 等待身份查询期间，设置可能已保存了新按键，或调用方已要求解绑。
            let action = Meta.KeyBindingAction.NONE;
            if (this._dbus && this._shortcutRequests.get(sender) === request &&
                this._isAllowed(executable)) {
                this._clearShortcut(sender);
                action = global.display.grab_accelerator(
                    accelerator, Meta.KeyBindingFlags.IGNORE_AUTOREPEAT);
                if (action !== Meta.KeyBindingAction.NONE) {
                    const name = Meta.external_binding_name_for_action(action);
                    Main.wm.allowKeybinding(name,
                        Shell.ActionMode.NORMAL | Shell.ActionMode.OVERVIEW | Shell.ActionMode.POPUP);
                    const watch = Gio.bus_watch_name_on_connection(invocation.get_connection(),
                        sender, Gio.BusNameWatcherFlags.NONE, null, () => this._clearShortcut(sender));
                    this._shortcuts.set(sender, {action, name, watch});
                }
            }
            invocation.return_value(new GLib.Variant('(u)', [action]));
        } finally {
            if (this._shortcutRequests.get(sender) === request)
                this._shortcutRequests.delete(sender);
        }
    }

    /**
     * 释放当前调用方的快捷键，取消尚未结束的注册。
     * @param {unknown[]} _params 此方法没有输入参数。
     * @param {Gio.DBusMethodInvocation} invocation 返回空结果。
     */
    UnregisterShortcutAsync(_params, invocation) {
        const sender = invocation.get_sender();
        this._shortcutRequests.delete(sender);
        this._clearShortcut(sender);
        invocation.return_value(new GLib.Variant('()', []));
    }

    /**
     * 只通知该动作的注册方，并给 Qt 编辑器提供窗口激活令牌。
     * @param {number} action GNOME 返回的动作 ID。
     */
    _shortcutActivated(action) {
        if (!canCapture() || this._pending || this._handoff)
            return;
        for (const [sender, shortcut] of this._shortcuts) {
            if (shortcut.action !== action)
                continue;
            const context = global.create_app_launch_context(0, -1);
            const token = context.get_startup_notify_id(null, []) ?? '';
            Gio.DBus.session.emit_signal(sender, PATH, IFACE, 'ShortcutActivated',
                new GLib.Variant('(us)', [action, token]));
            return;
        }
    }

    /**
     * 清理一个注册方的动作和总线监视，便于其他应用接管原按键。
     * @param {string} sender 该注册方的唯一总线名称。
     */
    _clearShortcut(sender) {
        const shortcut = this._shortcuts.get(sender);
        if (!shortcut)
            return;
        this._shortcuts.delete(sender);
        Gio.bus_unwatch_name(shortcut.watch);
        Main.wm.allowKeybinding(shortcut.name, Shell.ActionMode.NONE);
        global.display.ungrab_accelerator(shortcut.action);
    }

    /**
     * 启动截图选区，并通过文件描述符交接冻结的显示器和选区位置。
     * @param {unknown[]} _params 此方法没有输入参数。
     * @param {Gio.DBusMethodInvocation} invocation 返回选区，或报告身份和取消错误。
     */
    async SelectRegionAsync(_params, invocation) {
        if (!this._dbus || !canCapture()) {
            invocation.return_dbus_error(`${IFACE}.Unsupported`, 'Screenshot selection is unavailable in this session');
            return;
        }
        if (this._pending || this._handoff) {
            invocation.return_dbus_error(`${IFACE}.Busy`, 'A selection is already in progress');
            return;
        }

        const request = {sender: invocation.get_sender(), selector: null, cancelled: false, images: new Map()};
        request.previewReady = new Promise(resolve => { request.resolvePreview = resolve; });
        this._pending = request;
        try {
            const {pid, executable} = await callerExecutable(invocation);
            if (request.cancelled) {
                this._replyCancelled(invocation);
                return;
            }
            // Compare exact paths obtained from the bus sender's process, not a client-supplied ID.
            if (!this._isAllowed(executable)) {
                invocation.return_dbus_error(`${IFACE}.NotAllowed`,
                    `SnapLing executable identity rejected: ${executable ?? 'unknown'}`);
                return;
            }

            request.watch = Gio.bus_watch_name_on_connection(invocation.get_connection(),
                request.sender, Gio.BusNameWatcherFlags.NONE, null, () => this._cancel(request));
            request.timeout = GLib.timeout_add_seconds(GLib.PRIORITY_DEFAULT, 90, () => {
                request.timeout = 0;
                this._cancel(request);
                return GLib.SOURCE_REMOVE;
            });
            request.selector = new RegionSelector(pid,
                (snapshot, monitor) => this._prepareImage(request, snapshot, monitor),
                () => {
                    Gio.DBus.session.emit_signal(request.sender, PATH, IFACE, 'Cancelled', null);
                    this._cancel(request);
                });
            const selection = await request.selector.select();
            if (!selection || request.cancelled) {
                this._replyCancelled(invocation);
                return;
            }

            const image = this._prepareImage(request, selection.snapshot, selection.monitor);
            const waitStart = GLib.get_monotonic_time();
            await image.ready;
            const {monitor, area} = selection;
            const bounds = [monitor.x, monitor.y, monitor.width, monitor.height,
                area.x - monitor.x, area.y - monitor.y, area.width, area.height];
            console.log(`SnapLing release handoff wait ${((GLib.get_monotonic_time() - waitStart) / 1000).toFixed(1)} ms`);
            if (request.cancelled) {
                this._replyCancelled(invocation);
                return;
            }
            this._startHandoff(request, pid, selection);
            invocation.return_value_with_unix_fd_list(
                new GLib.Variant('(hiiiiiiii)', [0, ...bounds]), image.fds);
        } catch (error) {
            this._clearHandoff();
            if (request.cancelled) {
                this._replyCancelled(invocation);
            } else {
                console.warn(`SnapLing selection failed: ${error.message}`);
                invocation.return_dbus_error(`${IFACE}.Failed`, 'Could not prepare the monitor image');
            }
        } finally {
            if (this._handoff?.request !== request) {
                request.selector?.cancel();
                this._unwatch(request);
            }
            if (request.timeout)
                GLib.Source.remove(request.timeout);
            this._pending = null;
            request.resolvePreview(null);
            for (const image of request.images.values())
                image.ready.finally(() => image.stream?.close(null)).catch(() => {});

        }
    }

    _prepareImage(request, snapshot, monitor) {
        const cached = request.images.get(monitor);
        if (cached)
            return cached;
        const image = {stream: null, ready: null};
        request.images.set(monitor, image);
        // Start after the selector can display its frozen frame. Native PNG encoding
        // runs in GLib's worker pool while the user moves and drags the selection.
        image.ready = new Promise(resolve => {
            GLib.idle_add(GLib.PRIORITY_DEFAULT_IDLE, () => {
                resolve();
                return GLib.SOURCE_REMOVE;
            });
        }).then(async () => {
            if (request.cancelled)
                return;
            const [file, stream] = Gio.File.new_tmp('snapling-monitor-XXXXXX');
            image.stream = stream;
            file.delete(null);
            await writeMonitor({snapshot, monitor}, stream.get_output_stream());
            stream.seek(0, GLib.SeekType.SET, null);
            image.fds = Gio.UnixFDList.new();
            image.fds.append(stream.get_input_stream().get_fd());
            request.resolvePreview({image, monitor});
        });
        // A prepared image may fail before the user releases the mouse.
        image.ready.catch(() => {});
        return image;
    }

    async PrepareMonitorAsync(_params, invocation) {
        const request = this._pending;
        if (!request || request.sender !== invocation.get_sender()) {
            invocation.return_dbus_error(`${IFACE}.NotAllowed`, 'No selection belongs to this connection');
            return;
        }
        request.prefetchRequested = true;
        const preview = await request.previewReady;
        if (!preview || request.cancelled) {
            this._replyCancelled(invocation);
            return;
        }
        const {image, monitor} = preview;
        invocation.return_value_with_unix_fd_list(new GLib.Variant('(hiiii)',
            [0, monitor.x, monitor.y, monitor.width, monitor.height]), image.fds);
    }

    /**
     * 即时编辑器首帧完成后交还输入，冻结画面仍显示在编辑器中。
     * @param {unknown[]} _params 此方法没有输入参数。
     * @param {Gio.DBusMethodInvocation} invocation 仅接受当前截图发起方的确认。
     */
    EditorReadyAsync(_params, invocation) {
        if (this._handoff?.request.sender === invocation.get_sender())
            this._clearHandoff(true);
        invocation.return_value(new GLib.Variant('()', []));
    }

    /**
     * 在应用菜单占用键盘焦点时通过合成器完成自动复制，再交还输入。
     * @param {boolean[]} params 包含应用端的自动复制设置。
     * @param {Gio.DBusMethodInvocation} invocation 仅接受本次截图发起方的确认。
     */
    async EditorReadyWithClipboardAsync([copy], invocation) {
        const handoff = this._handoff;
        if (handoff?.request.sender === invocation.get_sender()) {
            if (copy && hasApplicationPopup()) {
                try {
                    const png = await encodeSelection(handoff.selection);
                    if (this._handoff === handoff)
                        St.Clipboard.get_default().set_content(St.ClipboardType.CLIPBOARD, 'image/png', png);
                } catch (error) {
                    console.warn(`SnapLing could not copy the frozen selection: ${error.message}`);
                }
            }
            if (this._handoff === handoff)
                this._clearHandoff(true);
        }
        invocation.return_value(new GLib.Variant('()', []));
    }

    CancelAsync(_params, invocation) {
        if (this._pending?.sender === invocation.get_sender())
            this._cancel(this._pending);
        if (this._handoff?.request.sender === invocation.get_sender())
            this._clearHandoff();
        invocation.return_value(new GLib.Variant('()', []));
    }

    _replyCancelled(invocation) {
        invocation.return_dbus_error(`${IFACE}.Cancelled`, 'Screenshot selection was cancelled');
    }

    _cancel(request) {
        if (!request)
            return;
        request.cancelled = true;
        request.resolvePreview(null);
        if (this._handoff?.request === request)
            this._clearHandoff();
        else
            request.selector?.cancel();
    }

    /**
     * 保留选区和冻结图直至编辑器确认接管，超时则回收。
     * @param {object} request 当前总线截图请求。
     * @param {number} pid 截图发起进程。
     * @param {object} selection 已完成的选区结果。
     */
    _startHandoff(request, pid, selection) {
        const handoff = {request, pid, selection, monitor: selection.monitor, timeout: 0};
        this._handoff = handoff;
        handoff.timeout = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 5000, () => {
            handoff.timeout = 0;
            this._clearHandoff();
            return GLib.SOURCE_REMOVE;
        });
    }

    /**
     * 识别本次请求进程的即时编辑窗口，避免激活同进程的普通窗口。
     * @param {?Meta.Window} window 合成器中的窗口。
     * @param {number} pid 发起截图的进程 ID。
     * @returns {boolean} 是否为目标即时编辑窗口。
     */
    _isEditorWindow(window, pid) {
        return window?.get_pid() === pid &&
            window.get_wm_class() === 'io.snapling.SnapLing' &&
            window.get_title() === 'SnapLing · 即时截图编辑' && window.is_fullscreen();
    }

    /**
     * 在正确输出上为编辑器挂接冻结背景，兼容直接映射窗口的旧客户端。
     * @param {Clutter.Actor} actor 新映射或切换输出的窗口 actor。
     */
    _editorMapped(actor) {
        const handoff = this._handoff;
        const window = actor?.meta_window;
        if (!handoff || !actor?.mapped || !this._isEditorWindow(window, handoff.pid))
            return;

        // A fullscreen Wayland window may map on the primary output before moving to its requested output.
        const {monitor, request} = handoff;
        const output = Main.layoutManager.monitors[window.get_monitor()];
        if (!output || output.x !== monitor.x || output.y !== monitor.y ||
            output.width !== monitor.width || output.height !== monitor.height)
            return;

        this._backdrop?.destroy();
        const backdrop = request.selector.setEditorBackdrop(actor, monitor);
        this._backdrop = backdrop;
        backdrop?.connect('destroy', () => {
            if (this._backdrop === backdrop)
                this._backdrop = null;
        });
        if (!request.prefetchRequested)
            this._clearHandoff(true);
    }

    /**
     * 释放交接遮罩和输入抓取。
     * @param {boolean} editorReady 确认接管时才释放系统菜单的输入抓取。
     */
    _clearHandoff(editorReady = false) {
        const handoff = this._handoff;
        if (!handoff)
            return;
        this._handoff = null;
        if (handoff.timeout)
            GLib.Source.remove(handoff.timeout);
        // Qt 首帧已用冻结菜单覆盖桌面，此时可以释放真实菜单的抓取。
        if (editorReady)
            Main.layoutManager.emit('system-modal-opened');
        handoff.request.selector.cancel();
        if (editorReady) {
            // 原应用的弹出菜单可能仍有 Wayland 焦点，由 Shell 激活已确认的编辑器。
            const editor = global.get_window_actors().find(actor =>
                actor.mapped && this._isEditorWindow(actor.meta_window, handoff.pid));
            editor?.meta_window.activate(global.get_current_time());
        }
        this._unwatch(handoff.request);
    }

    _unwatch(request) {
        if (request.watch) {
            Gio.bus_unwatch_name(request.watch);
            request.watch = 0;
        }
    }

    /** 停用扩展时释放输入和快捷键，并通知应用回退到系统快捷键。 */
    destroy() {
        this._cancel(this._pending);
        this._clearHandoff();
        this._backdrop?.destroy();
        Main.sessionMode.disconnect(this._sessionChanged);
        Main.layoutManager.disconnect(this._monitorsChanged);
        global.window_manager.disconnect(this._windowMapped);
        global.display.disconnect(this._windowMoved);
        global.display.disconnect(this._accelerator);
        this._shortcutRequests.clear();
        for (const [sender, shortcut] of this._shortcuts) {
            this._clearShortcut(sender);
            Gio.DBus.session.emit_signal(sender, PATH, IFACE, 'ShortcutLost',
                new GLib.Variant('(u)', [shortcut.action]));
        }
        this._dbus.unexport();
        this._dbus = null;
    }
}
