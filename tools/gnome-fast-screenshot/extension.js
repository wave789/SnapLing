import {Extension, InjectionManager} from 'resource:///org/gnome/shell/extensions/extension.js';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as Screenshot from 'resource:///org/gnome/shell/ui/screenshot.js';

import {ScreenshotBridge} from './screenshotBridge.js';

// 标记仅出现在需要原位显示的 SnapLing 钉图窗口标题中。
const pinPosition = /^SnapLing · 钉图 \[(-?\d{1,6}),(-?\d{1,6})\]$/;

export default class SkipScreenshotFlash extends Extension {
    /**
     * 安装截图加速及钉图置顶的合成器处理。
     */
    enable() {
        this._injections = new InjectionManager();
        this._bridge = new ScreenshotBridge(this.path);
        const placedPins = new WeakSet();
        // Wayland 普通客户端不能设置窗口层级，GNOME 为匹配的钉图设置置顶。
        this._pinMap = global.window_manager.connect('map', (_manager, actor) => {
            const window = actor.meta_window;
            if (window?.get_wm_class() !== 'io.snapling.SnapLing')
                return;
            const title = window.get_title();
            const position = pinPosition.exec(title);
            if (position && !placedPins.has(window)) {
                placedPins.add(window);
                const x = Number(position[1]);
                const y = Number(position[2]);
                // 只定位发出标记的钉图自身，且落点必须在当前的输出上。
                if (Main.layoutManager.monitors.some(m => x >= m.x && y >= m.y &&
                    x < m.x + m.width && y < m.y + m.height))
                    window.move_frame(true, x, y);
            }
            if (title === 'SnapLing · 钉图' || position)
                window.make_above();
            else if (title === 'SnapLing · 钉图（普通窗口）')
                window.unmake_above();
        });
        const prototype = Screenshot.Flashspot?.prototype;
        if (typeof prototype?.fire === 'function') {
            this._injections.overrideMethod(prototype, 'fire', original => function(done) {
                if (typeof done !== 'function')
                    return original.call(this, done);

                // Complete only the flash step. The shell awaits the screenshot file separately.
                try {
                    done();
                } finally {
                    this.destroy();
                }
            });
        }

        if (typeof Main.wm?._shouldAnimateActor === 'function') {
            this._injections.overrideMethod(Main.wm, '_shouldAnimateActor', original => function(actor, types) {
                // Preserve the window manager's own animation state before checking our overlay.
                if (!original.call(this, actor, types))
                    return false;
                const window = actor.meta_window;
                if (window?.get_wm_class() !== 'io.snapling.SnapLing')
                    return true;
                const title = window.get_title();
                // 原位钉图在绘制前已被定位，不应再从合成器的初始位置播放动画。
                return title !== 'SnapLing · 即时截图编辑' &&
                    title !== 'SnapLing · 智能截图' && !pinPosition.test(title);
            });
        }
    }

    /**
     * 撤销处理并释放扩展资源。
     */
    disable() {
        if (this._pinMap) {
            global.window_manager.disconnect(this._pinMap);
            this._pinMap = 0;
        }
        this._bridge?.destroy();
        this._bridge = null;
        this._injections?.clear();
        this._injections = null;
    }
}
