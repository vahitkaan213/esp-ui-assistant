#!/bin/bash
# ESP UI Asistan v1 başlatıcı. Ağır bağımlılıklar vault dışında: $HOME/esp-ui-assistant/.venv
cd "$(dirname "$0")"
export HSA_OVERRIDE_GFX_VERSION=11.0.0 MIOPEN_FIND_MODE=FAST
# esp-dashboard köprüsü web panelinden seri porta yazabilir; asistan çalışırken durdur.
systemctl --user stop esp-dashboard.service 2>/dev/null
exec $HOME/esp-ui-assistant/.venv/bin/python -u assistant.py "$@"
