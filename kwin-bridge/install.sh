#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PLUGIN_ID="linux-snow-bridge"

if ! command -v kpackagetool6 >/dev/null 2>&1; then
    echo "Error: kpackagetool6 not found. Please install KDE Plasma 6 / kpackage." >&2
    exit 1
fi

if [[ "${1:-}" == "--uninstall" ]]; then
    echo "Disabling and removing ${PLUGIN_ID}..."
    if command -v kwriteconfig6 >/dev/null 2>&1; then
        kwriteconfig6 --file kwinrc --group Plugins --key "${PLUGIN_ID}Enabled" false
    fi
    if command -v qdbus6 >/dev/null 2>&1; then
        qdbus6 org.kde.KWin /Scripting unloadScript "${PLUGIN_ID}" >/dev/null 2>&1 || true
        qdbus6 org.kde.KWin /KWin reconfigure >/dev/null 2>&1 || true
    fi
    kpackagetool6 -t KWin/Script -r "${PLUGIN_ID}" >/dev/null 2>&1 || true
    echo "Uninstalled ${PLUGIN_ID}."
    exit 0
fi

echo "Installing/upgrading KWin 6 script '${PLUGIN_ID}' from ${SCRIPT_DIR}..."
if kpackagetool6 -t KWin/Script -s "${PLUGIN_ID}" >/dev/null 2>&1; then
    kpackagetool6 -t KWin/Script -u "${SCRIPT_DIR}" || {
        kpackagetool6 -t KWin/Script -r "${PLUGIN_ID}" >/dev/null 2>&1 || true
        kpackagetool6 -t KWin/Script -i "${SCRIPT_DIR}"
    }
else
    kpackagetool6 -t KWin/Script -i "${SCRIPT_DIR}"
fi

if command -v kwriteconfig6 >/dev/null 2>&1; then
    kwriteconfig6 --file kwinrc --group Plugins --key "${PLUGIN_ID}Enabled" true
else
    echo "Warning: kwriteconfig6 not found; enable '${PLUGIN_ID}' in System Settings -> Window Management -> KWin Scripts."
fi

if command -v qdbus6 >/dev/null 2>&1; then
    # Unload first so updated JS is reloaded cleanly
    qdbus6 org.kde.KWin /Scripting unloadScript "${PLUGIN_ID}" >/dev/null 2>&1 || true
    qdbus6 org.kde.KWin /KWin reconfigure >/dev/null 2>&1 || true
    qdbus6 org.kde.KWin /Scripting start >/dev/null 2>&1 || true
    echo "KWin 6 script '${PLUGIN_ID}' enabled and reloaded."
else
    echo "Installed '${PLUGIN_ID}'. Log out or run 'qdbus6 org.kde.KWin /KWin reconfigure' to activate."
fi
