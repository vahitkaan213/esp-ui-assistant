#pragma once
// Copy to bridge_config.h. BRIDGE_TOKEN must match the "token" in the bridge's config.json
// (created on first run of bridge/server.py, file mode 0600).
constexpr char BRIDGE_TOKEN[] = "PASTE_BRIDGE_TOKEN_HERE";
constexpr char BRIDGE_HOST[] = "192.168.1.10";  // PC running bridge/server.py
constexpr uint16_t BRIDGE_PORT = 8765;
