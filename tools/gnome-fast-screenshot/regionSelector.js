import Clutter from 'gi://Clutter';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as PopupMenu from 'resource:///org/gnome/shell/ui/popupMenu.js';
import {freezeDesktop, snapshotActor, snapshotAt} from './desktopSnapshot.js';

const DRAG_DISTANCE = 4;
const SHADE = 'background-color: rgba(0, 0, 0, 0.45);';

function monitorAt(monitors, x, y) {
    return monitors.find(monitor => x >= monitor.x && y >= monitor.y &&
        x < monitor.x + monitor.width && y < monitor.y + monitor.height) ?? null;
}

function dragArea(monitor, start, x, y) {
    // A drag stays on the output where it began, even when the pointer crosses an edge.
    const endX = Math.min(Math.max(x, monitor.x), monitor.x + monitor.width);
    const endY = Math.min(Math.max(y, monitor.y), monitor.y + monitor.height);
    const left = Math.floor(Math.min(start.x, endX));
    const top = Math.floor(Math.min(start.y, endY));
    const right = Math.max(left + 1, Math.ceil(Math.max(start.x, endX)));
    const bottom = Math.max(top + 1, Math.ceil(Math.max(start.y, endY)));
    return {x: left, y: top, width: right - left, height: bottom - top};
}

function place(actor, x, y, width, height) {
    actor.set_position(x, y);
    actor.set_size(Math.max(0, width), Math.max(0, height));
}

function sameArea(a, b) {
    return a === b || (a && b && a.x === b.x && a.y === b.y &&
        a.width === b.width && a.height === b.height);
}

/**
 * 移除框选层并归还输入，在这期间保留原来的系统菜单。
 * @param {object} selection 当前框选操作或等待交接的预览。
 */
function closeSelector(selection) {
    const menus = PopupMenu.PopupMenuManager.prototype;
    const changeMenu = menus._changeMenu;
    const preservePopup = selection.preservePopup && typeof changeMenu === 'function';
    // 移除覆盖层会同步分派指针进入事件，菜单管理器会误以为用户移动到了其他菜单。
    // 只在归还期间暂停自动切换，实际的下一次指针移动仍按 GNOME 原逻辑处理。
    if (preservePopup)
        menus._changeMenu = () => {};
    try {
        if (selection.grab)
            Main.popModal(selection.grab);
        if (selection.displayCursorChanged)
            global.display.set_cursor(Meta.Cursor.DEFAULT);
        selection.overlay?.destroy();
    } finally {
        if (preservePopup)
            menus._changeMenu = changeMenu;
    }
}

export class RegionSelector {
    constructor(ownerPid = null, prepareMonitor = null, cancelled = null) {
        this._ownerPid = ownerPid;
        this._prepareMonitor = prepareMonitor;
        this._cancelled = cancelled;
    }

    select() {
        if (this._operation)
            return Promise.reject(new Error('A SnapLing selection is already open'));

        if (Main.sessionMode.isLocked || Main.sessionMode.isGreeter || Main.screenshotUI.visible)
            return Promise.reject(new Error('The desktop is not available for SnapLing selection'));

        return new Promise((resolve, reject) => {
            const operation = {resolve, reject, start: null, dragged: false, cancelled: false};
            this._operation = operation;
            this._freeze(operation);
        });
    }

    /** 结束当前框选或交接预览，并归还尚未释放的输入抓取。 */
    cancel() {
        if (this._operation)
            this._finish(this._operation, null);
        if (this._preview)
            closeSelector(this._preview);
        this._preview = null;
    }

    setEditorBackdrop(actor, monitor) {
        const snapshot = this._preview?.snapshot;
        if (!snapshot || !actor.get_last_child())
            return null;

        // Mutter supplies a black backdrop to translucent fullscreen surfaces.
        // Keep the frozen pixels on the compositor instead of sending another image.
        const transform = actor.get_child_transform();
        const backdrop = new Clutter.Actor({clip_to_allocation: true,
            width: monitor.width, height: monitor.height,
            scale_x: 1 / transform.get_value(0, 0), scale_y: 1 / transform.get_value(1, 1),
        });
        backdrop.add_child(snapshotActor(snapshot, monitor.x, monitor.y));
        actor.insert_child_below(backdrop, actor.get_last_child());
        return backdrop;
    }

    /**
     * 冻结各屏后才接管输入，保留失去焦点时可能关闭的菜单。
     * @param {object} operation 当前框选操作，同时记录屏幕和冻结画面。
     */
    async _freeze(operation) {
        try {
            operation.monitors = Main.layoutManager.monitors.map(({x, y, width, height}) => ({x, y, width, height}));
            if (operation.monitors.length === 0)
                throw new Error('No monitor is available for SnapLing selection');
            const startedAt = GLib.get_monotonic_time();
            // Qt 窗口隐藏可能仍在过渡，先遮掉请求进程的窗口以免截入画面。
            operation.hiddenActors = this._hideOwnerActors();
            operation.snapshots = await freezeDesktop(operation.monitors);
            if (this._operation !== operation || operation.cancelled)
                return;
            this._show(operation);
            const [x, y] = global.get_pointer();
            this._paint(operation, monitorAt(operation.monitors, x, y));
            const elapsedMs = (GLib.get_monotonic_time() - startedAt) / 1000;
            console.log(`SnapLing frozen desktop in ${elapsedMs.toFixed(1)} ms`);
        } catch (error) {
            this._finish(operation, null, error);
        }
    }

    _hideOwnerActors() {
        if (this._ownerPid === null)
            return [];
        const hidden = [];
        for (const actor of global.get_window_actors()) {
            const window = actor.meta_window;
            if (!window || window.get_pid() !== this._ownerPid || !actor.visible)
                continue;
            hidden.push(actor);
            actor.hide();
        }
        return hidden;
    }

    _restoreOwnerActors(operation) {
        for (const actor of operation.hiddenActors ?? []) {
            try {
                // Qt may have completed its own hide while the selector was open. Only
                // restore actors whose window is still logically shown.
                if (actor.meta_window?.showing_on_its_workspace?.())
                    actor.show();
            } catch {
                // The actor can be destroyed when the owning Wayland surface unmaps.
            }
        }
        operation.hiddenActors = [];
    }

    /**
     * 显示冻结画面并在现有 GNOME 菜单抓取之上接收框选事件。
     * @param {object} operation 已取得冻结画面的当前操作。
     */
    _show(operation) {
        if (Main.screenshotUI.visible)
            throw new Error('The desktop is not available for SnapLing selection');

        const overlay = new St.Widget({
            name: 'snapling-region-selector',
            reactive: true,
            can_focus: true,
        });
        overlay.set_size(global.stage.width, global.stage.height);
        operation.overlay = overlay;
        operation.snapshotLayer = new Clutter.Actor({
            width: global.stage.width,
            height: global.stage.height,
        });
        overlay.add_child(operation.snapshotLayer);
        for (const snapshot of operation.snapshots)
            operation.snapshotLayer.add_child(snapshotActor(snapshot));

        operation.dim = new St.Widget({style: SHADE});
        operation.dim.set_size(global.stage.width, global.stage.height);
        operation.selectionPatch = new Clutter.Actor({clip_to_allocation: true});
        operation.border = new St.Widget({style: 'border: 2px solid #0bd18b;'});
        operation.handles = Array.from({length: 8}, () => new St.Widget({
            style: 'background-color:#0bd18b; border:1px solid #123c30;',
        }));
        for (const actor of [operation.dim, operation.selectionPatch, operation.border, ...operation.handles]) {
            actor.hide();
            overlay.add_child(actor);
        }

        overlay.connect('captured-event', (_actor, event) => this._event(operation, event));

        // 嵌套抓取允许菜单在框选和取消期间保持展开。
        const group = Main.layoutManager.screenshotUIGroup;
        group.get_parent().set_child_above_sibling(group, null);
        group.add_child(overlay);
        operation.preservePopup = Main.actionMode === Shell.ActionMode.POPUP;
        operation.grab = Main.pushModal(overlay, {actionMode: Shell.ActionMode.POPUP});
        if (operation.grab.get_seat_state && operation.grab.get_seat_state() !== Clutter.GrabState.ALL)
            throw new Error('GNOME could not grab input for SnapLing selection');

        if (typeof overlay.set_cursor_type === 'function') {
            overlay.set_cursor_type(Clutter.CursorType.CROSSHAIR);
        } else {
            global.display.set_cursor(Meta.Cursor.CROSSHAIR);
            operation.displayCursorChanged = true;
        }
    }

    /**
     * 在冻结画面上绘制选区，并为当前输出预取交接图像。
     * @param {object} operation 当前框选操作。
     * @param {?object} area 舞台坐标中的选区，空值会清除高亮。
     */
    _paint(operation, area) {
        if (sameArea(operation.paintedArea, area))
            return;
        operation.paintedArea = area;
        const {width, height} = operation.overlay;
        operation.dim.show();
        if (!area) {
            operation.selectionPatch.hide();
            operation.border.hide();
            return;
        }
        const monitor = monitorAt(operation.monitors, area.x + 1, area.y + 1);
        const snapshot = monitor ? snapshotAt(operation.snapshots, monitor) : null;
        if (snapshot) {
            this._prepareMonitor?.(snapshot, monitor);
            place(operation.selectionPatch, area.x, area.y, area.width, area.height);
            if (operation.patchSnapshot !== snapshot) {
                operation.selectionPatch.destroy_all_children();
                operation.patchContent = snapshotActor(snapshot);
                operation.selectionPatch.add_child(operation.patchContent);
                operation.patchSnapshot = snapshot;
            }
            operation.patchContent.set_position(snapshot.bounds.x - area.x, snapshot.bounds.y - area.y);
            operation.selectionPatch.show();
        } else {
            operation.selectionPatch.hide();
        }
        place(operation.border, area.x, area.y, area.width, area.height);
        operation.border.show();
    }

    _paintFinalSelection(operation, area) {
        const left = Math.max(1, area.x - 1);
        const top = Math.max(1, area.y - 1);
        const right = Math.min(operation.overlay.width - 1, area.x + area.width + 1);
        const bottom = Math.min(operation.overlay.height - 1, area.y + area.height + 1);
        place(operation.border, left, top, right - left, bottom - top);
        const cx = area.x + area.width / 2;
        const cy = area.y + area.height / 2;
        const rightEdge = area.x + area.width;
        const bottomEdge = area.y + area.height;
        const points = [[area.x, area.y], [cx, area.y], [rightEdge, area.y],
            [area.x, cy], [rightEdge, cy], [area.x, bottomEdge], [cx, bottomEdge], [rightEdge, bottomEdge]];
        operation.handles.forEach((handle, index) => {
            place(handle, points[index][0] - 4, points[index][1] - 4, 8, 8);
            handle.show();
        });
    }

    _queuePaint(operation, area) {
        operation.nextArea = area;
        if (operation.paintLater || sameArea(operation.paintedArea, area))
            return;
        operation.paintLater = global.compositor.get_laters().add(Meta.LaterType.BEFORE_REDRAW, () => {
            operation.paintLater = 0;
            this._paint(operation, operation.nextArea);
            return false;
        });
    }

    /**
     * 在框选层内处理指针和取消事件，避免点击穿透到底下的菜单。
     * @param {object} operation 当前框选操作。
     * @param {Clutter.Event} event GNOME 传入的输入事件。
     * @returns {boolean} 是否停止传播事件。
     */
    _event(operation, event) {
        const type = event.type();
        const escape = (type === Clutter.EventType.KEY_PRESS ||
            type === Clutter.EventType.KEY_RELEASE) && event.get_key_symbol() === Clutter.KEY_Escape;
        const secondary = (type === Clutter.EventType.BUTTON_PRESS ||
            type === Clutter.EventType.BUTTON_RELEASE) && event.get_button() === Clutter.BUTTON_SECONDARY;
        if (escape || secondary) {
            // 吞掉完整的取消手势，再归还抓取，避免 Esc 或右键传给底下的菜单。
            if (type === Clutter.EventType.KEY_RELEASE || type === Clutter.EventType.BUTTON_RELEASE) {
                GLib.idle_add(GLib.PRIORITY_DEFAULT_IDLE, () => {
                    if (this._operation === operation)
                        this._finish(operation, null);
                    else if (this._preview?.overlay === operation.overlay)
                        this._cancelled?.();
                    return GLib.SOURCE_REMOVE;
                });
            }
            return Clutter.EVENT_STOP;
        }
        if (operation.cancelled) {
            return type === Clutter.EventType.ENTER || type === Clutter.EventType.LEAVE
                ? Clutter.EVENT_PROPAGATE : Clutter.EVENT_STOP;
        }
        switch (type) {
        case Clutter.EventType.ENTER:
        case Clutter.EventType.LEAVE:
            return Clutter.EVENT_PROPAGATE;
        case Clutter.EventType.BUTTON_PRESS: {
            if (event.get_button() !== Clutter.BUTTON_PRIMARY || operation.start)
                break;
            const [x, y] = event.get_coords();
            operation.monitor = monitorAt(operation.monitors, x, y);
            if (operation.monitor)
                operation.start = {x, y};
            break;
        }
        case Clutter.EventType.MOTION: {
            const [x, y] = event.get_coords();
            this._queuePaint(operation, this._areaAt(operation, x, y));
            break;
        }
        case Clutter.EventType.BUTTON_RELEASE: {
            if (event.get_button() !== Clutter.BUTTON_PRIMARY || !operation.start)
                break;
            const [x, y] = event.get_coords();
            const area = this._areaAt(operation, x, y);
            const snapshot = snapshotAt(operation.snapshots, operation.monitor);
            if (snapshot)
                this._finish(operation, {snapshot, area, monitor: operation.monitor});
            else
                this._finish(operation, null, new Error('Selected monitor is unavailable'));
            break;
        }
        }
        return Clutter.EVENT_STOP;
    }

    _areaAt(operation, x, y) {
        if (!operation.start)
            return monitorAt(operation.monitors, x, y);
        const {start, monitor} = operation;
        operation.dragged ||= Math.hypot(x - start.x, y - start.y) >= DRAG_DISTANCE;
        return operation.dragged ? dragArea(monitor, start, x, y) : monitor;
    }

    /**
     * 结束当前框选，成功时保留预览直到编辑器接管。
     * @param {object} operation 被结束的框选操作。
     * @param {?object} result 有效选区和对应的快照，取消时为空。
     * @param {?Error} error 截图失败时用来拒绝框选请求。
     */
    _finish(operation, result, error = null) {
        if (this._operation !== operation)
            return;
        this._operation = null;
        operation.cancelled = true;
        this._restoreOwnerActors(operation);

        if (result) {
            this._paint(operation, result.area);
            this._paintFinalSelection(operation, result.area);
        }
        if (operation.paintLater)
            global.compositor.get_laters().remove(operation.paintLater);
        if (result) {
            this._preview = {overlay: operation.overlay, snapshot: result.snapshot,
                grab: operation.grab, preservePopup: operation.preservePopup,
                displayCursorChanged: operation.displayCursorChanged};
        } else {
            closeSelector(operation);
        }
        if (error)
            operation.reject(error);
        else
            operation.resolve(result);
    }
}
