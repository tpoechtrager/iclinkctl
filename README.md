# iclinkctl

Tired of running Corsair's iCUE background services just to monitor or adjust
your Corsair cooling pump?

`iclinkctl` talks to the iCUE LINK hub directly.

- Set the pump speed in percent. iCUE only offers fixed presets for it.
- Its GUI needs about 5 MB of RAM. iCUE needed more than 500 MB on the same
  machine, without its background services.
- No background services. iCUE adds several of its own, which cost CPU time.

It is a command-line tool and a Windows GUI, written in C++11 on top of libusb,
for the Corsair iCUE LINK System Hub (`1B1C:0C3F`). It shows the coolant
temperature and pump speed and sets the pump speed.

This is an unofficial project. It is not affiliated with Corsair.

![The iclinkctl window in dark mode](docs/gui.png)

## Contents

- [Status](#status)
- [Running on Windows](#running-on-windows)
- [GUI](#gui)
- [Commands](#commands)
- [Building](#building)
- [Documentation](#documentation)
- [Safety](#safety)
- [License](#license)

## Status

| Hardware | Status |
|---|---|
| iCUE LINK System Hub (`1B1C:0C3F`) | Tested. |
| iCUE LINK TITAN 360, subdevice `13` | Tested. |
| Other coolers on the same hub | Untested. |

| System | Status |
|---|---|
| Windows x64 | Command-line tool and GUI tested with a device. |
| Linux | Command-line tool builds and passes the unit tests. Not tested with a device. |
| macOS, BSD and others | Not tried. libusb supports them, so a port may work. |

The pump speed is written to subdevice `13`. Another cooler may use a different
ID, in which case the write does not reach its pump.

## Running on Windows

Download the ZIP from the
[releases page](https://github.com/tpoechtrager/iclinkctl/releases) and unpack
it. It holds both executables, which need no additional DLLs or drivers.

Close iCUE first. Only one program can use the hub at a time, so also close the
GUI before you run the command-line tool.

```powershell
.\iclinkctl.exe watch 5
```

```text
coolant 40.3 C  pump 2190 RPM
coolant 40.2 C  pump 2190 RPM
```

```powershell
.\iclinkctl.exe set-pump 60
```

```text
before 2939 RPM; waiting 22 seconds after the write
after 2174 RPM; expected 2240 RPM
pump set to 60% (verified)
```

`set-pump` waits for the pump to reach the new speed and then measures it. If
the measured speed is not within 150 RPM of the expected one, it restores 100%.

## GUI

Start `iclinkctl-gui.exe`. It follows the Windows light or dark mode.

- **Pump target**: move the slider and select **Apply pump speed**. The speed
  is verified after the ramp.
- **Hold target speed**: writes the target again if the pump speed stays off
  for 10 seconds, for example after another program changed it. On by default.
- **Timed mode**: runs the pump at a separate speed during a daily time window
  and restores the target afterwards. Select a time or the speed, type digits
  such as `2230`, and press Enter. The target is locked during the window.
- **Coolant emergency** (in Settings): at 55 °C the pump runs at 100%, and the
  previous speed returns below 50 °C. On by default. At 60 °C for 10 seconds,
  the GUI can shut Windows down or enter standby. Off by default. A shutdown
  closes all programs after 30 seconds, without saving; `shutdown /a` aborts
  it.
- **Settings** (gear icon): refresh rate, minimize to the notification area,
  always on top, start with Windows and the coolant emergency actions.

Hold mode, timed mode and the emergency actions only work while the GUI is
running and connected to the hub. They do not replace the protection of your
mainboard. Settings are stored per user in the registry.

## Commands

| Command | Description |
|---|---|
| `info` | Show the USB identity and report sizes. |
| `watch [seconds]` | Show temperature and pump speed, 5 seconds by default. |
| `recover` | Restart a hub that stopped reporting values. |
| `set-pump <0..100>` | Set and verify the pump speed. |

`watch` and `recover` write to the hub only if it reports no values. That
recovery sets the pump to 100%.

## Building

You need a C++11 compiler, GNU Make and libusb-1.0.

```bash
make                                          # Linux
make windows windows-gui LIBUSB_ROOT=/path    # Windows, from WSL with MinGW
```

See [Building](docs/building.md) for packages, USB permissions and how to set up
libusb for MinGW.

## Documentation

| Guide | Covers |
|---|---|
| [docs/building.md](docs/building.md) | Linux and MinGW builds, tests and source layout. |
| [docs/protocol.md](docs/protocol.md) | USB frames, commands, recovery and pump speed. |
| [CODING_STYLE.md](CODING_STYLE.md) | C++ conventions. |
| [AGENTS.md](AGENTS.md) | Rules for contributors, including hardware safety. |

## Safety

The pump cools a running machine. Read the
[hardware safety rules](AGENTS.md#hardware-safety) before you change its speed.

- The pump does not run slower than about 1430 RPM. Settings of 31% and below
  all give that speed.
- Watch the coolant temperature after lowering the speed.
- Restore a known good speed if the pump makes unusual noise.

## License

The source files are licensed under GPL-2.0-only, see [COPYING](COPYING).
The Windows executables link [libusb](https://libusb.info/) statically, which
is licensed under LGPL-2.1-or-later.
