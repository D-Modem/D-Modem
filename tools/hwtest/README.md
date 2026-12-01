# Hardware test harness

These programs test D-Modem against a physical modem on a different
machine. `hwtest.py` operates dmodemd. `modem-agent.py` operates the
physical modem on the other machine (Windows XP or later, or Linux). An
ATA connects SIP to the telephone line of the modem. The harness calls in
the two directions for each modulation (V.92, V.90, K56flex, V.34,
V.32bis, V.22bis, V.21), sends test data, and writes a report.

For the setup and the procedure, refer to
[docs/hwtest.md](../../docs/hwtest.md). For the protocol and the file
formats, refer to [docs/hwtest-details.md](../../docs/hwtest-details.md).
