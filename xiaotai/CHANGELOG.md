# Changelog

## 0.1.0 (not released)

- Binding with a 6-digit code: the device reports its MAC, shows the code, receives its identity from the XiaoTai platform, stores it in NVS and only then acknowledges it.
- Login with the stored identity on every boot; the signaling connection with a heartbeat every 30 s, reconnection, and a new token before the old one expires.
- Removal in the mini program: the device shows a new code; binding it again keeps the device ID.
- `xiaotai_get_identity()` gives the device ID, secret key, client ID and TiRTC endpoint for `TiRtcStart()`.
- Example `bind_and_echo`: bind with a code, then go online in TiRTC and echo command messages.
- ESP-IDF 5.5, 6.0 and 6.1.
