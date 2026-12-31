# C++ coding style

These rules apply to the C++ code and tests below this directory.

## Language and platforms

- Use C++11 only. Keep the native Linux and MinGW builds working.
- Build with `-Wall -Wextra -Wpedantic -Werror`.
- Do not use exceptions for ordinary error handling.
- Return errors with `bool` and a lowercase message. Omit the final period.

## Names

| Item | Style | Example |
|---|---|---|
| Type, class, struct, enum | PascalCase | `Frame`, `Hub` |
| Function or method | camelCase | `buildRequest()` |
| Variable, parameter, member | camelCase | `pollIndex` |
| `static const` with static storage | PascalCase | `PumpSubdevice` |
| Local `const` | camelCase | `payloadLength` |
| Enumerator | UPPER_CASE | `ROTATION` |
| Namespace | lowercase | `iclinkctl` |
| Macro | UPPER_CASE | `ICLINKCTL_SRC_PROTOCOL_H` |

Do not prefix members with `m_` or suffix them with `_`. Lowercase an
abbreviation at the start of a camelCase name, for example `rpm`, `usb`, and
`id`. Capitalize it later, for example `readPumpRPM()`.

## Formatting

- Indent with two spaces.
- Do not use tabs or trailing whitespace.
- Keep lines within 80 columns.
- Place `*` and `&` next to the variable name:
  `Frame *frame`, `const std::string &error`.
- Keep the pointer spacing after a type without a name:
  `bool run(Frame *, char **)`.
- Label unclear literal arguments at call sites where the parameter name would
  otherwise be ambiguous.
- Close namespaces with a label, for example `} // namespace iclinkctl`.
- Use the GPL-2.0-only header from the existing source files.

## Organization

- Keep protocol encoding and parsing in `src/protocol.*`.
- Keep libusb transport and device state in `src/iclinkctl.*`.
- Keep command-line parsing and output in `src/main.cpp`.
- Keep the optional Windows GUI in `src/gui_main.cpp`.
- Keep testable time window and input logic in `src/schedule.h`.
- Keep tests in `tests/`.
- Include local headers relative to `src/`.
- Group declarations and definitions in matching order.

## Comments

Comments explain invariants, wire formats, units, ownership, safety, or
non-obvious compatibility behavior. Do not describe code that is already
clear, record edit history, or repeat a function name.

Explain these cases in particular:

- fixed HID report lengths and transport-specific report-ID handling;
- protocol offsets, byte order, channels, and accepted status values;
- why polling is paced and why initialization must probe before recovery;
- why a startup sequence or pump write can change hardware state;
- measured tolerances and safety fallback behavior;
- GUI thread ownership, asynchronous message boundaries and registry
  persistence.

Public APIs should state relevant inputs, side effects, errors, and ownership.

## Errors and I/O

- Return `false` on failure and report a useful lowercase message.
- Do not silently turn invalid data, timeouts, or short transfers into success.
- Treat a timeout as an explicit state for callers that may continue polling.
- Check every write and read transfer length.
- Keep presentation code from hiding transport failures.

## GUI

- Draw every control in `src/gui_main.cpp` so that light and dark mode match.
  Native child controls do not follow the dark theme.
- Share each control rectangle between painting and hit testing.
- Draw shapes with antialiasing.
- Only the worker thread accesses the device.

## Hardware safety

- Send only commands documented in `docs/protocol.md`.
- Never scan command IDs or argument ranges.
- Probe both temperature and speed before replaying the startup sequence.
- Recovery writes configuration and ends at 100 %.
- Pump writes must be measured and verified before reporting success.
- Restore 100 % when verification fails or an aborted hardware test permits it.

## Tests and checks

Add focused tests for protocol byte layout, frame parsing, sequence identity,
timing calculations, and hardware-safety decisions. Validate builds with:

```bash
make test
make windows-test
```
