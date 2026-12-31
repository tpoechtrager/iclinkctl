# AGENTS.md

Rules for AI agents and contributors. Code conventions are in
[CODING_STYLE.md](CODING_STYLE.md), build steps in
[docs/building.md](docs/building.md).

## Language

Write all prose, comments, commit messages and identifiers in US English, for
example `initialize`, `behavior`, `color`, `analyze`, `center` and `license`.

## Writing style

- Describe what the device does, not how the knowledge was obtained.
- Use plain words. No marketing language and no em dashes.
- Use sentence case for headings.
- Give measured numbers with their unit. Mark estimates and unverified claims.
- Keep documentation current when behavior changes.
- Keep source files ASCII where possible.

## Hardware safety

The pump is the only part that moves the coolant of a running machine. The
protocol also has commands for firmware updates and power management, so a
blind sweep over command IDs or arguments can reach one of them.

1. Send only the commands documented in [docs/protocol.md](docs/protocol.md).
2. Never scan command IDs or argument ranges.
3. Do not write while iCUE is running.
4. Wait for the ramp before you verify a speed. It takes about 0.5 seconds per
   percentage point.
5. Restore 100% when a test fails or is aborted.
6. Stop on unusual pump noise and restore a known good speed.

The pump does not run slower than about 1430 RPM, which is reached at about
31%.

### Guards in the clients

Keep these when you change the code:

| Guard | Behavior |
|---|---|
| Range | Speeds outside 0 to 100% are rejected. |
| Repeat | A speed write is sent twice, 250 ms apart. |
| Verify | The speed is measured after the ramp. A value out of range restores 100%. |
| Recovery | The startup sequence runs only if a probe finds a value missing. |
| Hold mode | It stops writing after a failed write. |
| Coolant emergency | At 55 °C the GUI writes 100% and retries every 30 s. |

The GUI writes without a click when hold mode or timed mode is enabled, or the
coolant reaches 55 °C.

### Recovery

If the hub stops reporting values:

1. Run `bin\iclinkctl.exe recover`. It reads first. Only if values are missing,
   it replays the startup sequence, which sets the pump to 100%.
2. If that does not help, start iCUE once so that it detects the device, then
   close it.
3. If that does not help either, shut down the machine and switch off the power
   supply for about 30 seconds.

Do not send the short initialization to an idle hub. See
[protocol section 5](docs/protocol.md#5-initialization-sequence).

## Making changes

- Run `make test`, and for Windows changes `make windows windows-gui`.
- After a change to device access, check that `bin\iclinkctl.exe watch 5` still
  reports values. `info` does not access the device.
- Look at the GUI after a change to its layout.
