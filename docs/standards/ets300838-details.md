# ETS 300 838: technical details

This page gives the main requirements of profile B of ETS 300 838
(CAPI 2.0) and the compliance of D-Modem. For a summary, refer to
[ETS 300 838](ets300838.md). For the full description of
`dmodem-capid`, refer to [the ISDN details](../isdn-details.md).

## The requirements

| Item | Requirement |
|---|---|
| Registration | CAPI_REGISTER with maxLogicalConnection, maxBDataBlocks (7 at most) and maxBDataLen. CAPI_GET_PROFILE gives the number of controllers and B-channels, and the B protocols. |
| LISTEN_REQ | The CIP mask of the application. CONNECT_IND for each call that the mask accepts. |
| CONNECT_REQ, CONNECT_RESP | Make or answer a call with a CIP value and a B protocol. The first CONNECT_RESP that accepts the call gets it. The other applications get DISCONNECT_IND. |
| CONNECT_B3 | The logical connection on the B-channel (NCCI) |
| DATA_B3 | Data in blocks, each confirmed. The controller keeps the maxBDataBlocks of the application. |
| DISCONNECT | DISCONNECT_B3 then DISCONNECT, with a reason. Reason 0x34xx carries a cause value of Q.850. |
| FACILITY | Supplementary services. GetSupportedServices is mandatory when FACILITY is supported. |
| Info values | 0x0000 success. 0x300x "B protocol not supported". 0x1xxx and 0x2xxx message and resource errors. |

## ETS 300 838 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Item | D-Modem | Status |
|---|---|---|
| Profile B (CAPI 2.0) | `frontend/capi/capi_msg.cpp`, `capi_controller.cpp` | Obeys |
| Profiles A and C | Not supported | Not applicable (optional) |
| Profile | One controller, one B-channel | Obeys |
| LISTEN, CIP | CIP 2 for a clear channel call. CIP 4, 16 or 1 for other calls. | Obeys |
| CONNECT, CONNECT_B3, DATA_B3, DISCONNECT | As in [the ISDN details](../isdn-details.md#messages). maxBDataBlocks up to 7. | Obeys |
| Reasons | 0x3490, 0x3491, 0x3493 from the result code of the modem. Not the real cause value. | Partly |
| B protocols | B1 0, 2, 3, 7, 8. B2 0, 1, 7, 9. B3 0, 7. | Obeys (the others refused with 0x300x) |
| Fax (B1 4, B3 4), X.25 (B3 2) | Not supported | Gap |
| FACILITY | GetSupportedServices gives none. Other facilities refused. | Obeys |
| SELECT_B_PROTOCOL, RESET_B3 | Refused | Partly |
| Called number (MSN) | Not given in CONNECT_IND | Gap |
| Transport | Remote CAPI (`rcapi`) on TCP. No `capi2032.dll`, no `/dev/capi20`. | Obeys (rcapi) |
