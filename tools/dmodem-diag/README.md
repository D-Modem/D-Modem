# dmodem-diag

`dmodem-diag` is the program of the D-Modem debug line. A modem calls the
debug line, and the program shows the statistics of the connection on
the terminal of the caller while the call continues: the codec, the
modulation, the rates, the SNR, the retrains, the symbols and the link
errors. The caller can start a retrain, change the rate, add noise, and
select a modulation for the next call. There are three screens: Turbo
Vision style, plain ANSI, and text for slow rates. The program also
makes the spoken report of the last call of a caller.

It needs a diagnostic engine of D-Modem (`app_dmodem_diag.so` or
`dmodem-ari-diag`). Build it with `go build`.

For the full documentation, refer to
[docs/debug-line.md](../../docs/debug-line.md).
