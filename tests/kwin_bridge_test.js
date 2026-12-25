'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const MAIN_JS = path.resolve(__dirname, '..', 'kwin-bridge', 'contents', 'code', 'main.js');
const MAIN_SOURCE = fs.readFileSync(MAIN_JS, 'utf8');

// Verified KWin 6.8.4 scripting API surface used by kwin-bridge/contents/code/main.js.
// Deliberately excludes dead names such as shaded/shadedChanged,
// decorationPolicyChanged, activeWindowChanged and the QML-only workspace.windows.
const WORKSPACE_SCHEMA = {
    properties: ['cursorPos', 'activeWindow', 'currentDesktop', 'currentActivity', 'screens'],
    methods: ['windowList', 'currentDesktopForScreen'],
    signals: [
        'cursorPosChanged',
        'windowAdded',
        'windowRemoved',
        'windowActivated',
        'currentDesktopChanged',
        'currentActivityChanged',
        'screensChanged',
        'desktopsChanged',
        'activitiesChanged',
        'virtualScreenGeometryChanged',
        'screenOrderChanged'
    ]
};

const WINDOW_SCHEMA = {
    properties: [
        'deleted', 'resourceClass', 'caption', 'dialog', 'normalWindow',
        'desktopWindow', 'popupWindow', 'tooltip', 'notification', 'onScreenDisplay',
        'criticalNotification', 'appletPopup', 'dropdownMenu', 'popupMenu', 'menu',
        'splash', 'dock', 'minimized', 'hidden', 'fullScreen', 'hiddenByShowDesktop',
        'shade', 'opacity', 'desktops', 'onAllDesktops', 'activities', 'output',
        'frameGeometry', 'clientGeometry', 'stackingOrder', 'internalId', 'noBorder',
        'closeable', 'minimizable', 'maximizable', 'providesContextHelp'
    ],
    signals: [
        'frameGeometryChanged', 'bufferGeometryChanged', 'interactiveMoveResizeStepped',
        'moveResizedChanged', 'interactiveMoveResizeFinished', 'minimizedChanged',
        'hiddenChanged', 'fullScreenChanged', 'opacityChanged', 'shadeChanged',
        'desktopsChanged', 'activitiesChanged', 'stackingOrderChanged',
        'closeableChanged', 'decorationChanged', 'noBorderChanged',
        'windowClassChanged', 'clientGeometryChanged', 'captionChanged'
    ]
};

const OUTPUT_SCHEMA = {
    properties: ['name', 'geometry', 'scale'],
    signals: ['geometryChanged', 'scaleChanged']
};

const ALLOWED_CUSTOM_WINDOW_PROPS = new Set(['_lsCaptionWatched', 'skipsCloseAnimation']);

function createSignal() {
    const listeners = [];
    return {
        connect(fn) {
            if (typeof fn === 'function') {
                listeners.push(fn);
            }
        },
        disconnect(fn) {
            const idx = listeners.indexOf(fn);
            if (idx >= 0) {
                listeners.splice(idx, 1);
            }
        },
        emit(...args) {
            for (const fn of listeners.slice()) {
                fn(...args);
            }
        }
    };
}

function createEnv() {
    const env = {
        now: 1000000,
        calls: [],
        violations: [],
        warnings: [],
        shortcuts: [],
        timers: [],
        windows: [],
        outputs: [],
        cursorPos: { x: 100, y: 100 },
        currentDesktop: 'D1',
        currentActivity: 'A1'
    };

    let nextSeq = 1;
    class MockQTimer {
        constructor() {
            this.singleShot = false;
            this.interval = 0;
            this._active = false;
            this._nextAt = 0;
            this._cb = null;
            this._seq = nextSeq++;
            this.timeout = {
                connect: (cb) => {
                    this._cb = cb;
                }
            };
            env.timers.push(this);
        }
        start(ms) {
            if (typeof ms === 'number') {
                this.interval = ms;
            }
            this._active = true;
            this._nextAt = env.now + Math.max(1, this.interval);
        }
        stop() {
            this._active = false;
        }
    }

    env.QTimer = MockQTimer;
    env.Date = { now: () => env.now };
    env.console = {
        info() {},
        warn(message) { env.warnings.push(String(message)); },
        log() {}
    };
    env.callDBus = (...args) => {
        env.calls.push(args);
    };
    env.registerShortcut = (title, description, keySequence, callback) => {
        env.shortcuts.push({ title, description, keySequence, callback });
        return true;
    };
    env.resetCalls = () => {
        env.calls.length = 0;
    };

    env.advance = (ms) => {
        const target = env.now + ms;
        let guard = 0;
        while (true) {
            let next = null;
            for (const timer of env.timers) {
                if (!timer._active || timer._nextAt > target) {
                    continue;
                }
                if (!next || timer._nextAt < next._nextAt ||
                    (timer._nextAt === next._nextAt && timer._seq < next._seq)) {
                    next = timer;
                }
            }
            if (!next) {
                break;
            }
            if (++guard > 10000) {
                throw new Error('Mock timer loop guard exceeded');
            }
            env.now = Math.max(env.now, next._nextAt);
            if (next.singleShot) {
                next._active = false;
            } else {
                next._nextAt = env.now + Math.max(1, next.interval);
            }
            if (typeof next._cb === 'function') {
                next._cb();
            }
        }
        env.now = target;
    };

    env.makeOutput = (opts = {}) => {
        const target = {
            name: opts.name || 'OUT',
            geometry: opts.geometry || { x: 0, y: 0, width: 1920, height: 1080 },
            scale: opts.scale || 1
        };
        for (const sig of OUTPUT_SCHEMA.signals) {
            target[sig] = createSignal();
        }
        const proxy = new Proxy(target, {
            get(t, prop, receiver) {
                if (typeof prop === 'symbol') {
                    return Reflect.get(t, prop, receiver);
                }
                if (prop in t || ALLOWED_CUSTOM_WINDOW_PROPS.has(prop)) {
                    return Reflect.get(t, prop, receiver);
                }
                env.violations.push(`output.${String(prop)}`);
                return undefined;
            },
            set(t, prop, value) {
                t[prop] = value;
                return true;
            }
        });
        env.outputs.push(proxy);
        return proxy;
    };

    env.makeWindow = (opts = {}) => {
        const target = {
            deleted: false,
            resourceClass: 'app',
            caption: '',
            dialog: false,
            normalWindow: true,
            desktopWindow: false,
            popupWindow: false,
            tooltip: false,
            notification: false,
            onScreenDisplay: false,
            criticalNotification: false,
            appletPopup: false,
            dropdownMenu: false,
            popupMenu: false,
            menu: false,
            splash: false,
            dock: false,
            minimized: false,
            hidden: false,
            fullScreen: false,
            hiddenByShowDesktop: false,
            shade: false,
            opacity: 1.0,
            desktops: [],
            onAllDesktops: false,
            activities: [],
            output: null,
            frameGeometry: { x: 0, y: 0, width: 800, height: 600 },
            clientGeometry: null,
            stackingOrder: 0,
            internalId: 'win',
            noBorder: false,
            closeable: true,
            minimizable: true,
            maximizable: true,
            providesContextHelp: false,
            ...opts
        };
        for (const sig of WINDOW_SCHEMA.signals) {
            target[sig] = createSignal();
        }
        const proxy = new Proxy(target, {
            get(t, prop, receiver) {
                if (typeof prop === 'symbol') {
                    return Reflect.get(t, prop, receiver);
                }
                if (prop in t || ALLOWED_CUSTOM_WINDOW_PROPS.has(prop)) {
                    return Reflect.get(t, prop, receiver);
                }
                env.violations.push(`window.${String(prop)}`);
                return undefined;
            },
            set(t, prop, value) {
                t[prop] = value;
                return true;
            }
        });
        env.windows.push(proxy);
        return proxy;
    };

    const workspaceTarget = {
        get cursorPos() {
            return env.cursorPos;
        },
        set cursorPos(value) {
            env.cursorPos = value;
        },
        activeWindow: null,
        get currentDesktop() {
            return env.currentDesktop;
        },
        set currentDesktop(value) {
            env.currentDesktop = value;
        },
        get currentActivity() {
            return env.currentActivity;
        },
        set currentActivity(value) {
            env.currentActivity = value;
        },
        get screens() {
            return env.outputs;
        },
        windowList() {
            return env.windows.slice();
        },
        currentDesktopForScreen(output) {
            if (typeof env.currentDesktopForScreen === 'function') {
                return env.currentDesktopForScreen(output);
            }
            return env.currentDesktop;
        }
    };
    for (const sig of WORKSPACE_SCHEMA.signals) {
        workspaceTarget[sig] = createSignal();
    }

    env.workspace = new Proxy(workspaceTarget, {
        get(t, prop, receiver) {
            if (typeof prop === 'symbol') {
                return Reflect.get(t, prop, receiver);
            }
            if (prop in t) {
                return Reflect.get(t, prop, receiver);
            }
            env.violations.push(`workspace.${String(prop)}`);
            return undefined;
        },
        set(t, prop, value) {
            t[prop] = value;
            return true;
        }
    });

    env.load = () => {
        const factory = new Function(
            'workspace', 'callDBus', 'QTimer', 'Date', 'console', 'registerShortcut',
            MAIN_SOURCE + '\n//# sourceURL=kwin-bridge-main.js');
        factory(env.workspace, env.callDBus, env.QTimer, env.Date, env.console, env.registerShortcut);
    };

    return env;
}

function callsByMethod(env, method) {
    return env.calls.filter((call) => call[3] === method);
}

function compactLines(env) {
    const calls = callsByMethod(env, 'updateWindowsCompact');
    if (calls.length === 0) {
        return [];
    }
    const payload = calls[calls.length - 1][4];
    return payload.split('\n').filter((line) => line.length > 0).map((line) => line.split('\t'));
}

test('(a) bridge only accesses verified KWin 6 API names', () => {
    const env = createEnv();
    const outA = env.makeOutput({ name: 'A', geometry: { x: 0, y: 0, width: 1920, height: 1080 } });
    const outB = env.makeOutput({ name: 'B', geometry: { x: 1920, y: 0, width: 1920, height: 1080 } });

    const normal = env.makeWindow({
        resourceClass: 'firefox',
        internalId: 'normal',
        noBorder: true,
        clientGeometry: { x: 0, y: 0, width: 800, height: 600 },
        frameGeometry: { x: 10, y: 20, width: 800, height: 600 },
        output: outA,
        closeable: true,
        minimizable: true,
        maximizable: true,
        providesContextHelp: true
    });
    const fullscreen = env.makeWindow({
        resourceClass: 'vlc',
        internalId: 'fullscreen',
        fullScreen: true,
        frameGeometry: { x: 1920, y: 0, width: 1920, height: 1080 },
        output: null,
        desktops: ['D1']
    });
    const dock = env.makeWindow({
        resourceClass: 'plasmashell',
        internalId: 'dock',
        dock: true,
        normalWindow: false,
        frameGeometry: { x: 0, y: 1040, width: 1920, height: 40 },
        output: outA
    });
    const ownOverlay = env.makeWindow({
        resourceClass: 'linux-snow',
        internalId: 'own-overlay',
        frameGeometry: { x: 0, y: 0, width: 1920, height: 1080 },
        output: outA
    });
    env.makeWindow({
        resourceClass: 'linux-snow',
        internalId: 'own-dialog',
        dialog: true,
        normalWindow: false,
        caption: 'Linux Snow Settings',
        frameGeometry: { x: 200, y: 200, width: 500, height: 400 },
        output: outA
    });
    env.makeWindow({
        resourceClass: 'kwin',
        internalId: 'hidden-desktop',
        hiddenByShowDesktop: true,
        frameGeometry: { x: 50, y: 50, width: 400, height: 300 },
        output: outB
    });
    env.makeWindow({
        resourceClass: 'kwin',
        internalId: 'shaded',
        shade: true,
        frameGeometry: { x: 60, y: 60, width: 400, height: 300 },
        output: outB
    });

    env.workspace.activeWindow = normal;
    env.load();
    env.workspace.windowAdded.emit(fullscreen);
    env.workspace.windowRemoved.emit(dock);
    env.workspace.windowActivated.emit();
    env.workspace.screensChanged.emit();
    env.workspace.desktopsChanged.emit();
    env.workspace.activitiesChanged.emit();
    env.workspace.virtualScreenGeometryChanged.emit();
    env.workspace.screenOrderChanged.emit();

    assert.deepEqual(env.violations, [],
        `main.js accessed unknown KWin API names: ${env.violations.join(', ')}`);
    // Sanity-check that the mock schema really rejects the historical dead names.
    assert.equal(WINDOW_SCHEMA.properties.includes('shaded'), false);
    assert.equal(WINDOW_SCHEMA.signals.includes('shadedChanged'), false);
    assert.equal(WINDOW_SCHEMA.signals.includes('decorationPolicyChanged'), false);
    assert.equal(WORKSPACE_SCHEMA.signals.includes('activeWindowChanged'), false);
    assert.equal(WORKSPACE_SCHEMA.properties.includes('windows'), false);
    assert.equal(ownOverlay.skipsCloseAnimation, true);
});

test('(b) active normal window on monitor A is not replaced by fullscreen window on monitor B', () => {
    const env = createEnv();
    const outA = env.makeOutput({ name: 'A', geometry: { x: 0, y: 0, width: 1920, height: 1080 } });
    const outB = env.makeOutput({ name: 'B', geometry: { x: 1920, y: 0, width: 1920, height: 1080 } });
    env.currentDesktop = 'D1';
    env.currentDesktopForScreen = (output) => (output === outB ? 'D2' : 'D1');

    const normal = env.makeWindow({
        resourceClass: 'konsole',
        internalId: 'normal-a',
        fullScreen: false,
        output: outA,
        desktops: ['D1'],
        activities: ['A1'],
        stackingOrder: 1,
        frameGeometry: { x: 100, y: 120, width: 800, height: 600 }
    });
    // No w.output: per-output mapping must fall back to geometry containment and
    // recognize that this fullscreen window lives on monitor B's desktop D2.
    const fullscreen = env.makeWindow({
        resourceClass: 'vlc',
        internalId: 'fullscreen-b',
        fullScreen: true,
        output: null,
        desktops: ['D2'],
        activities: ['A1'],
        stackingOrder: 2,
        frameGeometry: { x: 1920, y: 0, width: 1920, height: 1080 }
    });

    env.workspace.activeWindow = normal;
    env.load();

    const activeCalls = callsByMethod(env, 'updateActiveWindowRect');
    assert.equal(activeCalls.length, 1);
    assert.deepEqual(activeCalls[0].slice(4), ['konsole', false, 100, 120, 800, 600]);

    const lines = compactLines(env);
    assert.equal(lines.length, 2);
    for (const fields of lines) {
        assert.equal(fields.length, 10, `expected 10 compact fields, got ${fields.length}`);
    }
    const normalLine = lines.find((fields) => fields[0] === 'normal-a');
    const fullscreenLine = lines.find((fields) => fields[0] === 'fullscreen-b');
    assert.ok(normalLine, 'normal active window missing from compact payload');
    assert.ok(fullscreenLine, 'fullscreen window on monitor B missing from compact payload');
    assert.equal(normalLine[1], 'konsole');
    assert.equal(normalLine[7], '1', 'active window should have isActive=1');
    assert.equal(normalLine[9], '0', 'normal active window should have fs=0');
    assert.equal(fullscreenLine[1], 'vlc');
    assert.equal(fullscreenLine[2], '1920');
    assert.equal(fullscreenLine[7], '0');
    assert.equal(fullscreenLine[9], '1', 'fullscreen window should carry fs=1');

    // The real active window is still reported as active even if it is itself fullscreen.
    env.resetCalls();
    env.workspace.activeWindow = fullscreen;
    env.workspace.windowActivated.emit();
    const nextActive = callsByMethod(env, 'updateActiveWindowRect');
    assert.equal(nextActive.length, 1);
    assert.deepEqual(nextActive[0].slice(4), ['vlc', true, 1920, 0, 1920, 1080]);
});

test('(c) explicit clear is sent when activeWindow becomes null', () => {
    const env = createEnv();
    env.makeOutput({ name: 'A', geometry: { x: 0, y: 0, width: 1920, height: 1080 } });
    const normal = env.makeWindow({
        resourceClass: 'dolphin',
        internalId: 'dolphin',
        frameGeometry: { x: 20, y: 20, width: 700, height: 500 }
    });
    env.workspace.activeWindow = normal;
    env.load();

    const initialActive = callsByMethod(env, 'updateActiveWindowRect');
    assert.equal(initialActive.length, 1);
    assert.equal(initialActive[0][4], 'dolphin');

    env.resetCalls();
    env.workspace.activeWindow = null;
    env.workspace.windowActivated.emit();
    const clearCalls = callsByMethod(env, 'updateActiveWindowRect');
    assert.equal(clearCalls.length, 1);
    assert.deepEqual(clearCalls[0].slice(4), ['', false, 0, 0, 0, 0]);
});

test('(d) compact payload escapes tabs/newlines and keeps 10 fields per line', () => {
    const env = createEnv();
    env.makeOutput({ name: 'A', geometry: { x: 0, y: 0, width: 1920, height: 1080 } });
    const normal = env.makeWindow({
        resourceClass: 'My\tApp\nClass\r',
        internalId: 'id\t1\nx\r',
        frameGeometry: { x: 10, y: 20, width: 640, height: 480 },
        stackingOrder: 3
    });
    env.makeWindow({
        resourceClass: 'vlc',
        internalId: 'fs-1',
        fullScreen: true,
        frameGeometry: { x: 0, y: 0, width: 1920, height: 1080 },
        stackingOrder: 4
    });
    env.workspace.activeWindow = normal;
    env.load();

    const compactCalls = callsByMethod(env, 'updateWindowsCompact');
    assert.equal(compactCalls.length, 1);
    const payload = compactCalls[0][4];
    const lines = payload.split('\n');
    assert.equal(lines.length, 2, 'escaped payload must not contain embedded newlines');
    for (const line of lines) {
        const fields = line.split('\t');
        assert.equal(fields.length, 10, `line has ${fields.length} fields: ${JSON.stringify(line)}`);
    }
    const fields = lines[0].split('\t');
    assert.equal(fields[0], 'id_1_x_');
    assert.equal(fields[1], 'my app class ');
    assert.deepEqual(fields.slice(2, 6), ['10', '20', '640', '480']);
    assert.equal(fields[6], '3');
    assert.equal(fields[7], '1');
    assert.equal(fields[9], '0');
    const fsFields = lines[1].split('\t');
    assert.equal(fsFields[0], 'fs-1');
    assert.equal(fsFields[9], '1');
});

test('(e) throttled cursor and window sends coalesce', () => {
    const env = createEnv();
    env.makeOutput({ name: 'A', geometry: { x: 0, y: 0, width: 1920, height: 1080 } });
    const normal = env.makeWindow({
        resourceClass: 'konsole',
        internalId: 'win-1',
        frameGeometry: { x: 100, y: 100, width: 800, height: 600 }
    });
    env.workspace.activeWindow = normal;
    env.load();
    env.resetCalls();

    // Multiple geometry steps inside the 8 ms window coalesce into one trailing send.
    normal.frameGeometry.x = 101;
    normal.frameGeometryChanged.emit();
    normal.frameGeometry.x = 102;
    normal.frameGeometryChanged.emit();
    assert.equal(callsByMethod(env, 'updateWindowsCompact').length, 0);
    env.advance(8);
    const windowCalls = callsByMethod(env, 'updateWindowsCompact');
    assert.equal(windowCalls.length, 1);
    const payload = windowCalls[0][4];
    assert.ok(payload.split('\t').slice(2, 6).join(',') === '102,100,800,600' ||
              payload.includes('\t102\t100\t800\t600\t'));

    // Cursor movement coalesces similarly; the trailing timer sends the latest position.
    env.cursorPos = { x: 50, y: 50 };
    env.workspace.cursorPosChanged.emit();
    const firstCursorCalls = callsByMethod(env, 'updateCursorPos').length;
    assert.ok(firstCursorCalls >= 1);
    env.cursorPos = { x: 60, y: 60 };
    env.workspace.cursorPosChanged.emit();
    env.cursorPos = { x: 70, y: 70 };
    env.workspace.cursorPosChanged.emit();
    assert.equal(callsByMethod(env, 'updateCursorPos').length, firstCursorCalls,
        'cursor updates inside throttle window should be queued, not sent immediately');
    env.advance(8);
    const cursorCalls = callsByMethod(env, 'updateCursorPos');
    assert.equal(cursorCalls.length, firstCursorCalls + 1);
    assert.equal(cursorCalls[cursorCalls.length - 1][4], '70,70');
});

test('(f) screensChanged and virtualScreenGeometryChanged trigger window syncs', () => {
    const env = createEnv();
    env.makeOutput({ name: 'A', geometry: { x: 0, y: 0, width: 1920, height: 1080 } });
    const normal = env.makeWindow({
        resourceClass: 'dolphin',
        internalId: 'win-1',
        frameGeometry: { x: 100, y: 100, width: 800, height: 600 }
    });
    env.workspace.activeWindow = normal;
    env.load();
    env.resetCalls();

    normal.frameGeometry.x = 200;
    env.workspace.screensChanged.emit();
    assert.equal(callsByMethod(env, 'updateWindowsCompact').length, 1);

    normal.frameGeometry.x = 201;
    env.workspace.virtualScreenGeometryChanged.emit();
    assert.equal(callsByMethod(env, 'updateWindowsCompact').length, 2);

    normal.frameGeometry.x = 202;
    env.workspace.screenOrderChanged.emit();
    assert.equal(callsByMethod(env, 'updateWindowsCompact').length, 3);

    normal.frameGeometry.x = 203;
    env.workspace.desktopsChanged.emit();
    assert.equal(callsByMethod(env, 'updateWindowsCompact').length, 4);

    normal.frameGeometry.x = 204;
    env.workspace.activitiesChanged.emit();
    assert.equal(callsByMethod(env, 'updateWindowsCompact').length, 5);
});

test('(g) own linux-snow windows are excluded while its settings dialog is tracked', () => {
    const env = createEnv();
    env.makeOutput({ name: 'A', geometry: { x: 0, y: 0, width: 1920, height: 1080 } });
    env.makeWindow({
        resourceClass: 'linux-snow',
        internalId: 'own-overlay',
        frameGeometry: { x: 0, y: 0, width: 1920, height: 1080 }
    });
    env.makeWindow({
        resourceClass: 'linux-snow-helper',
        internalId: 'own-helper',
        frameGeometry: { x: 0, y: 0, width: 640, height: 480 }
    });
    env.makeWindow({
        resourceClass: 'linux-snow',
        internalId: 'own-dialog',
        dialog: true,
        normalWindow: false,
        caption: 'Linux Snow Settings',
        frameGeometry: { x: 200, y: 200, width: 500, height: 400 }
    });
    const normal = env.makeWindow({
        resourceClass: 'dolphin',
        internalId: 'dolphin',
        frameGeometry: { x: 50, y: 50, width: 700, height: 500 }
    });
    env.workspace.activeWindow = normal;
    env.load();

    const ids = compactLines(env).map((fields) => fields[0]);
    assert.ok(ids.includes('dolphin'));
    assert.ok(ids.includes('own-dialog'));
    assert.ok(!ids.includes('own-overlay'));
    assert.ok(!ids.includes('own-helper'));
});

test('(h) hiddenByShowDesktop and shaded windows are filtered out', () => {
    const env = createEnv();
    env.makeOutput({ name: 'A', geometry: { x: 0, y: 0, width: 1920, height: 1080 } });
    const visible = env.makeWindow({
        resourceClass: 'konsole',
        internalId: 'visible',
        frameGeometry: { x: 100, y: 100, width: 800, height: 600 }
    });
    env.makeWindow({
        resourceClass: 'dolphin',
        internalId: 'hidden-desktop',
        hiddenByShowDesktop: true,
        frameGeometry: { x: 120, y: 120, width: 800, height: 600 }
    });
    env.makeWindow({
        resourceClass: 'kate',
        internalId: 'shaded',
        shade: true,
        frameGeometry: { x: 140, y: 140, width: 800, height: 600 }
    });
    env.makeWindow({
        resourceClass: 'plasmashell',
        internalId: 'dock-visible',
        dock: true,
        normalWindow: false,
        frameGeometry: { x: 0, y: 1040, width: 1920, height: 40 }
    });
    env.makeWindow({
        resourceClass: 'plasmashell',
        internalId: 'dock-hidden',
        dock: true,
        normalWindow: false,
        hiddenByShowDesktop: true,
        frameGeometry: { x: 0, y: 0, width: 1920, height: 40 }
    });
    env.workspace.activeWindow = visible;
    env.load();

    const ids = compactLines(env).map((fields) => fields[0]);
    assert.deepEqual(ids, ['visible']);

    const dockCalls = callsByMethod(env, 'updateDocksJson');
    assert.equal(dockCalls.length, 1);
    const docks = JSON.parse(dockCalls[0][4]);
    assert.equal(docks.length, 1);
    assert.deepEqual(docks[0], { x: 0, y: 1040, w: 1920, h: 40 });
});

test('(i) four KWin global shortcuts register with empty defaults and route to D-Bus', () => {
    const env = createEnv();
    env.makeOutput({ name: 'A', geometry: { x: 0, y: 0, width: 1920, height: 1080 } });
    env.load();

    assert.equal(env.shortcuts.length, 4);
    const expected = [
        { title: 'Linux Snow: Toggle Pause', method: 'togglePause' },
        { title: 'Linux Snow: Trigger Gust', method: 'triggerGust' },
        { title: 'Linux Snow: Toggle Snowball Mode', method: 'toggleSnowballArm' },
        { title: 'Linux Snow: Trigger Reindeer Sleigh', method: 'triggerReindeer' }
    ];
    assert.deepEqual(env.shortcuts.map((s) => s.title), expected.map((e) => e.title));
    for (const shortcut of env.shortcuts) {
        assert.ok(shortcut.title.startsWith('Linux Snow:'));
        assert.equal(shortcut.keySequence, '', 'default key sequence must be empty');
        assert.equal(typeof shortcut.description, 'string');
        assert.ok(shortcut.description.length > 0);
        assert.equal(typeof shortcut.callback, 'function');
    }

    for (let i = 0; i < expected.length; ++i) {
        env.resetCalls();
        env.shortcuts[i].callback();
        assert.equal(env.calls.length, 1);
        assert.deepEqual(env.calls[0], [
            'org.linuxsnow.Overlay',
            '/Bridge',
            'org.linuxsnow.Bridge',
            expected[i].method
        ]);
    }
});

test('(j) missing registerShortcut logs once and bridge still streams', () => {
    const env = createEnv();
    env.makeOutput({ name: 'A', geometry: { x: 0, y: 0, width: 1920, height: 1080 } });
    const normal = env.makeWindow({
        resourceClass: 'konsole',
        internalId: 'win-1',
        frameGeometry: { x: 100, y: 100, width: 800, height: 600 }
    });
    env.workspace.activeWindow = normal;
    env.registerShortcut = undefined;
    env.load();

    assert.equal(env.shortcuts.length, 0);
    assert.equal(env.warnings.length, 1, 'registration failure should be logged only once');
    assert.match(env.warnings[0], /global shortcuts/i);

    const compactCalls = callsByMethod(env, 'updateWindowsCompact');
    assert.equal(compactCalls.length, 1);
    const cursorCalls = callsByMethod(env, 'updateCursorPos');
    assert.ok(cursorCalls.length >= 1);
});

test('(k) adding own overlay window forces immediate window resync', () => {
    const env = createEnv();
    env.makeOutput({ name: 'A', geometry: { x: 0, y: 0, width: 1920, height: 1080 } });
    const normal = env.makeWindow({
        resourceClass: 'konsole',
        internalId: 'win-1',
        frameGeometry: { x: 100, y: 100, width: 800, height: 600 }
    });
    env.workspace.activeWindow = normal;
    env.load();

    env.resetCalls();
    const overlay = env.makeWindow({
        resourceClass: 'linux-snow',
        internalId: 'own-overlay',
        frameGeometry: { x: 0, y: 0, width: 1920, height: 1080 }
    });
    env.workspace.windowAdded.emit(overlay);

    const compactCalls = callsByMethod(env, 'updateWindowsCompact');
    assert.equal(compactCalls.length, 1);
    assert.match(compactCalls[0][4], /win-1/);
});
