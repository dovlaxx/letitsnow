/*
 * Linux Snow KWin 6 Bridge
 * Streams lightweight throttled cursor coordinates, active window state,
 * dock/panel rects, and visible window geometries over Session D-Bus to org.linuxsnow.Overlay.
 */

const DBUS_SERVICE = "org.linuxsnow.Overlay";
const DBUS_PATH = "/Bridge";
const DBUS_INTERFACE = "org.linuxsnow.Bridge";

const CURSOR_THROTTLE_MS = 8;
const WINDOW_THROTTLE_MS = 8;
const RESYNC_INTERVAL_MS = 30000;

let lastCursorSentMs = 0;
let lastCursorX = -99999;
let lastCursorY = -99999;
let lastWindowSentMs = 0;
let lastWindowsJson = "";
let lastDocksJson = "";
let lastActiveKey = "";
let cursorTimerPending = false;
let windowTimerPending = false;
const trackedWindows = new Set();

function getWindowList() {
    try {
        if (typeof workspace.windowList === "function") {
            return workspace.windowList();
        }
        if (Array.isArray(workspace.windows)) {
            return workspace.windows;
        }
    } catch (e) {
        // Ignore transient compositor state errors
    }
    return [];
}

function makeTimer(singleShot, intervalMs, callback) {
    let t = null;
    try {
        if (typeof QTimer !== "undefined") {
            t = new QTimer();
        } else if (typeof ScriptTimer !== "undefined") {
            t = new ScriptTimer();
        }
    } catch (e) {
        t = null;
    }
    if (!t) {
        return null;
    }
    try {
        t.singleShot = singleShot;
        t.interval = intervalMs;
        t.timeout.connect(callback);
        return t;
    } catch (e2) {
        return null;
    }
}

const cursorTrailingTimer = makeTimer(true, CURSOR_THROTTLE_MS, sendCursorNow);
const windowTrailingTimer = makeTimer(true, WINDOW_THROTTLE_MS, sendWindowsNow);

function sendCursorNow() {
    cursorTimerPending = false;
    const pos = workspace.cursorPos;
    if (!pos) {
        return;
    }
    const dx = Math.abs(pos.x - lastCursorX);
    const dy = Math.abs(pos.y - lastCursorY);
    const now = Date.now();
    if (dx < 1.0 && dy < 1.0 && (now - lastCursorSentMs) < 120) {
        return;
    }
    lastCursorX = pos.x;
    lastCursorY = pos.y;
    lastCursorSentMs = now;
    callDBus(DBUS_SERVICE, DBUS_PATH, DBUS_INTERFACE, "updateCursorPos", pos.x + "," + pos.y);
}

function onCursorMoved() {
    if (cursorTimerPending) {
        return;
    }
    const now = Date.now();
    const elapsed = now - lastCursorSentMs;
    if (elapsed >= CURSOR_THROTTLE_MS || (!cursorTrailingTimer && elapsed > 0)) {
        sendCursorNow();
    } else if (cursorTrailingTimer) {
        cursorTimerPending = true;
        cursorTrailingTimer.interval = Math.max(1, CURSOR_THROTTLE_MS - elapsed);
        cursorTrailingTimer.start();
    }
}

function isOwnOverlayWindow(w) {
    try {
        const cls = w.resourceClass ? w.resourceClass.toString().toLowerCase() : "";
        return cls === "linux-snow";
    } catch (e) {
        return false;
    }
}

function isTrackableWindow(w) {
    if (!w || w.deleted) {
        return false;
    }
    if (isOwnOverlayWindow(w)) {
        try {
            const cap = w.caption ? w.caption.toString() : "";
            const isOwnDialog = Boolean(w.dialog || cap.indexOf("Linux Snow Settings") !== -1);
            if (!isOwnDialog) {
                try { w.skipsCloseAnimation = true; } catch (e) {}
                return false;
            }
        } catch (e) {
            return false;
        }
    }
    if (w.desktopWindow || w.popupWindow || w.tooltip ||
        w.notification || w.onScreenDisplay || w.criticalNotification ||
        w.appletPopup || w.dropdownMenu || w.popupMenu || w.menu || w.splash) {
        return false;
    }
    return Boolean(w.dock || w.normalWindow || w.dialog);
}

function isWindowVisibleEnough(w) {
    if (!w || w.deleted || w.shaded) {
        return false;
    }
    if (typeof w.opacity === "number" && w.opacity <= 0.05) {
        return false;
    }
    return true;
}

function isOnCurrentDesktopAndActivity(w) {
    let onDesktop = true;
    try {
        const desktops = w.desktops;
        if (desktops && desktops.length > 0 && !w.onAllDesktops) {
            onDesktop = desktops.includes(workspace.currentDesktop);
            if (!onDesktop && w.output && typeof workspace.currentDesktopForScreen === "function") {
                onDesktop = desktops.includes(workspace.currentDesktopForScreen(w.output));
            }
        }
    } catch (e) {
        onDesktop = true;
    }

    let onActivity = true;
    try {
        const acts = w.activities;
        if (acts && acts.length > 0) {
            onActivity = acts.includes(workspace.currentActivity);
        }
    } catch (e) {
        onActivity = true;
    }

    return onDesktop && onActivity;
}

function isWindowRelevant(w) {
    if (!w || w.deleted || w.minimized || w.hidden || w.fullScreen || w.dock) {
        return false;
    }
    if (!isTrackableWindow(w) || !isWindowVisibleEnough(w)) {
        return false;
    }
    return isOnCurrentDesktopAndActivity(w);
}

function isLikelyCsdClass(cls) {
    if (!cls) {
        return false;
    }
    return cls.indexOf("firefox") !== -1 ||
           cls.indexOf("chromium") !== -1 ||
           cls.indexOf("chrome") !== -1 ||
           cls.indexOf("brave") !== -1 ||
           cls.indexOf("vivaldi") !== -1 ||
           cls.indexOf("librewolf") !== -1 ||
           cls.indexOf("zen") !== -1 ||
           cls.indexOf("thunderbird") !== -1 ||
           cls.indexOf("code") !== -1 ||
           cls.indexOf("discord") !== -1 ||
           cls.indexOf("vesktop") !== -1 ||
           cls.indexOf("obsidian") !== -1 ||
           cls.indexOf("spotify") !== -1 ||
           cls.indexOf("slack") !== -1 ||
           cls.indexOf("telegram") !== -1 ||
           cls.indexOf("steam") !== -1 ||
           cls.indexOf("gnome") !== -1 ||
           cls.indexOf("nautilus") !== -1 ||
           cls.indexOf("gimp") !== -1;
}

function windowTitlebarMask(w, safeCls, frameG) {
    let hasSsd = false;
    try {
        const cg = w.clientGeometry;
        hasSsd = !Boolean(w.noBorder) && Boolean(cg) && ((cg.y - frameG.y) > 4);
    } catch (e) {
        hasSsd = !Boolean(w.noBorder);
    }
    const hasCsd = !hasSsd && Boolean(w.noBorder) && isLikelyCsdClass(safeCls);
    if (!hasSsd && !hasCsd) {
        return 0;
    }
    let mask = hasSsd ? 1 : 16;
    try { if (w.closeable !== false) mask |= 2; } catch (e) { mask |= 2; }
    try { if (Boolean(w.minimizable)) mask |= 4; } catch (e) {}
    try { if (Boolean(w.maximizable)) mask |= 8; } catch (e) {}
    try { if (hasSsd && Boolean(w.providesContextHelp)) mask |= 32; } catch (e) {}
    return mask;
}

function isDockRelevant(w) {
    if (!w || w.deleted || !w.dock || w.hidden || !isWindowVisibleEnough(w)) {
        return false;
    }
    return isOnCurrentDesktopAndActivity(w);
}

function sendActiveWindowNow(listOpt) {
    let cls = "";
    let fs = false;
    let fx = 0, fy = 0, fw = 0, fh = 0;

    try {
        let target = workspace.activeWindow;
        if (!target || !Boolean(target.fullScreen)) {
            const list = listOpt || getWindowList();
            for (let i = 0; i < list.length; ++i) {
                const cand = list[i];
                if (!cand || cand.deleted || cand.minimized || cand.hidden || cand.dock) {
                    continue;
                }
                if (Boolean(cand.fullScreen) && isOnCurrentDesktopAndActivity(cand) && !isOwnOverlayWindow(cand)) {
                    target = cand;
                    break;
                }
            }
        }
        if (target && !target.deleted) {
            cls = target.resourceClass ? target.resourceClass.toString().toLowerCase() : "";
            fs = Boolean(target.fullScreen);
            if (target.frameGeometry) {
                const g = target.frameGeometry;
                fx = Math.round(g.x);
                fy = Math.round(g.y);
                fw = Math.round(g.width);
                fh = Math.round(g.height);
            }
        }
    } catch (e) {}

    const key = cls + "|" + (fs ? "1" : "0") + "|" + fx + "," + fy + "," + fw + "," + fh;
    if (key === lastActiveKey) {
        return;
    }
    lastActiveKey = key;
    callDBus(DBUS_SERVICE, DBUS_PATH, DBUS_INTERFACE, "updateActiveWindowRect", cls, fs, fx, fy, fw, fh);
}

function sendWindowsNow() {
    windowTimerPending = false;
    lastWindowSentMs = Date.now();
    const list = getWindowList();
    sendActiveWindowNow(list);

    let activeWin = null;
    try { activeWin = workspace.activeWindow; } catch (eAct) {}

    const winLines = [];
    const docks = [];

    for (let i = 0; i < list.length; ++i) {
        try {
            const w = list[i];
            const g = w ? w.frameGeometry : null;
            if (!g) {
                continue;
            }

            if (isDockRelevant(w)) {
                if (g.width >= 40 && g.height >= 8) {
                    docks.push({
                        x: Math.round(g.x),
                        y: Math.round(g.y),
                        w: Math.round(g.width),
                        h: Math.round(g.height)
                    });
                }
                continue;
            }

            if (!isWindowRelevant(w)) {
                continue;
            }
            if (g.width < 60 || g.height < 40) {
                continue;
            }
            const rawId = w.internalId ? w.internalId.toString() : ("win-" + i);
            const safeId = rawId.replace(/[\t\r\n]/g, "_");
            const rawCls = w.resourceClass ? w.resourceClass.toString().toLowerCase() : "";
            const safeCls = rawCls.replace(/[\t\r\n]/g, " ");
            const stack = Math.round(typeof w.stackingOrder === "number" ? w.stackingOrder : i);
            const isAct = (activeWin && w === activeWin && !w.fullScreen) ? 1 : 0;
            const btnMask = windowTitlebarMask(w, safeCls, g);
            winLines.push(
                safeId + "\t" + safeCls + "\t" +
                Math.round(g.x) + "\t" + Math.round(g.y) + "\t" +
                Math.round(g.width) + "\t" + Math.round(g.height) + "\t" + stack + "\t" + isAct + "\t" + btnMask);
        } catch (eWin) {
            // Skip transient invalid window wrapper without stalling remaining updates
        }
    }

    const winPayload = winLines.join("\n");
    if (winPayload !== lastWindowsJson) {
        lastWindowsJson = winPayload;
        callDBus(DBUS_SERVICE, DBUS_PATH, DBUS_INTERFACE, "updateWindowsCompact", winPayload);
    }

    const docksJson = JSON.stringify(docks);
    if (docksJson !== lastDocksJson) {
        lastDocksJson = docksJson;
        callDBus(DBUS_SERVICE, DBUS_PATH, DBUS_INTERFACE, "updateDocksJson", docksJson);
    }
}

function scheduleWindowsSync(force) {
    if (force) {
        if (windowTrailingTimer && windowTimerPending) {
            try { windowTrailingTimer.stop(); } catch (e) {}
        }
        sendWindowsNow();
        return;
    }
    if (windowTimerPending) {
        return;
    }
    const now = Date.now();
    const elapsed = now - lastWindowSentMs;
    if (elapsed >= WINDOW_THROTTLE_MS || (!windowTrailingTimer && elapsed > 0)) {
        sendWindowsNow();
    } else if (windowTrailingTimer) {
        windowTimerPending = true;
        windowTrailingTimer.interval = Math.max(1, WINDOW_THROTTLE_MS - elapsed);
        windowTrailingTimer.start();
    }
}

function forceResync() {
    lastWindowsJson = "";
    lastDocksJson = "";
    lastActiveKey = "";
    lastCursorX = -99999;
    lastCursorY = -99999;
    sendWindowsNow();
    sendCursorNow();
}

function safeConnect(sig, fn) {
    try {
        if (sig && typeof sig.connect === "function") {
            sig.connect(fn);
        }
    } catch (e) {
        // Optional signal unavailable on this KWin version
    }
}

function attachWindow(w) {
    if (!w || w.deleted) {
        return;
    }
    if (!isTrackableWindow(w)) {
        if (isOwnOverlayWindow(w)) {
            try {
                if (!w._lsCaptionWatched) {
                    w._lsCaptionWatched = true;
                    safeConnect(w.captionChanged, function () {
                        if (isTrackableWindow(w)) {
                            attachWindow(w);
                            scheduleWindowsSync(true);
                        }
                    });
                }
            } catch (e) {}
        }
        return;
    }
    if (trackedWindows.has(w)) {
        return;
    }
    trackedWindows.add(w);

    const onMoveStep = function () { scheduleWindowsSync(false); };
    const onStateChange = function () { scheduleWindowsSync(true); };

    safeConnect(w.frameGeometryChanged, onMoveStep);
    safeConnect(w.bufferGeometryChanged, onMoveStep);
    safeConnect(w.interactiveMoveResizeStepped, onMoveStep);
    safeConnect(w.moveResizedChanged, onStateChange);
    safeConnect(w.interactiveMoveResizeFinished, onStateChange);
    safeConnect(w.minimizedChanged, onStateChange);
    safeConnect(w.hiddenChanged, onStateChange);
    safeConnect(w.fullScreenChanged, onStateChange);
    safeConnect(w.opacityChanged, onStateChange);
    safeConnect(w.shadedChanged, onStateChange);
    safeConnect(w.desktopsChanged, onStateChange);
    safeConnect(w.activitiesChanged, onStateChange);
    safeConnect(w.stackingOrderChanged, onStateChange);
    safeConnect(w.closeableChanged, onStateChange);
    safeConnect(w.decorationPolicyChanged, onStateChange);
    safeConnect(w.clientGeometryChanged, onStateChange);
}

function detachWindow(w) {
    if (!trackedWindows.delete(w)) {
        return;
    }
    scheduleWindowsSync(true);
}

safeConnect(workspace.cursorPosChanged, onCursorMoved);
safeConnect(workspace.windowAdded, function (w) {
    attachWindow(w);
    if (trackedWindows.has(w)) {
        scheduleWindowsSync(true);
    }
});
safeConnect(workspace.windowRemoved, detachWindow);
safeConnect(workspace.windowActivated, function () { scheduleWindowsSync(true); });
safeConnect(workspace.activeWindowChanged, function () { scheduleWindowsSync(true); });
safeConnect(workspace.currentDesktopChanged, function () { scheduleWindowsSync(true); });
safeConnect(workspace.currentActivityChanged, function () { scheduleWindowsSync(true); });
safeConnect(workspace.screensChanged, function () { scheduleWindowsSync(true); });

getWindowList().forEach(attachWindow);
sendWindowsNow();
sendCursorNow();

const keepAliveTimer = makeTimer(false, RESYNC_INTERVAL_MS, forceResync);
if (keepAliveTimer) {
    keepAliveTimer.start();
}
if (typeof console !== "undefined" && console.info) {
    console.info("linux-snow-bridge: active");
}