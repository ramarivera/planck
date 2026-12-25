# Blood `0.0.22` Gap — POSIX Signal Handling (`SIGINT` / `SIGTERM`)

## Summary

Blood `0.0.22` (`blood 0.0.22 (#22a8a91f)`) does not expose OS signal registration (`sigaction` / `signal.NotifyContext` / Ctrl-C handler) in `std.os` or `std.sys`.

Long-running CLI servers (`planck_host`) and headless clients (`planck_client`) must intercept `SIGINT` and `SIGTERM` so they can:

1. Exit their accept / session loops within `< 1 s` without leaking sockets or encoders.
2. Flush `PLANCK_TRACE_HOST` / `PLANCK_TRACE_CLIENT` CSV trace buffers to disk before exit.
3. Remove the `<config-dir>/host.ready` marker via `Host.stop()` and exit with status `0`.

## Shim & Workaround

`blood/pkg/session/signal_shim.c` provides a minimal C11 atomic-flag shim compiled cleanly under `-std=c11 -Wall -Wextra -Werror` with a non-POSIX `#else` fallback:

- `planck_sig_install()` registers `sigaction(SIGINT, ...)` and `sigaction(SIGTERM, ...)` (without `SA_RESTART`) storing `1` into an `_Atomic int` flag.
- `planck_sig_requested()` performs an acquire load on that flag.
- `planck.session.StopFlag.Signal` wires that flag into `Host.accept_and_serve_one_cancellable`, `Client.run_cancellable`, and `planck.calibrate.SessionDialer.run`, while `accept` loops poll with a 150 ms timeout so signals are observed promptly.

## Upstream Ask

Provide a standard `std.sys.Signal` (or `std.os.on_interrupt`) service in Blood's standard library so CLI tools do not require a per-repo C11 `sigaction` shim.
