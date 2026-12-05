## Security

Report human-written security findings to openrinse@hermel.ing. No bug bounty, slop will be ignored.

openrinse expects a home network with limited trust:
- Default: Firmware updates require physical confirmation
- Default: Remote start is off, network actions are limited
- update_repo, update_url, mqtt_uri cannot be changed without physical confirmation
- Password protection possible, but transport is HTTP
- Web UI does not prevent DNS rebind

In-scope: Device takeover & remote control at default settings.  
Out-of-scope: Discussing design and tradeoffs. Open an issue instead.
