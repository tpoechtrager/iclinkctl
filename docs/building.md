# Building

## Contents

- [Linux](#linux)
- [Windows from WSL](#windows-from-wsl)
- [Tests](#tests)
- [Release archive](#release-archive)
- [Source layout](#source-layout)

All commands run in the project directory unless noted.

## Linux

Install a C++ compiler, GNU Make, `pkg-config` and the libusb-1.0 development
files.

```bash
sudo apt install g++ make pkg-config libusb-1.0-0-dev    # Debian, Ubuntu
sudo pacman -S base-devel libusb                         # Arch
```

Then build and run:

```bash
make
bin/iclinkctl watch 5
```

The GUI is Windows only.

### USB permissions

Your user needs access to the device. A udev rule such as this one in
`/etc/udev/rules.d/60-iclinkctl.rules` should grant it. It has not been tested
with this project.

```text
SUBSYSTEM=="usb", ATTR{idVendor}=="1b1c", ATTR{idProduct}=="0c3f", TAG+="uaccess"
```

Reconnect the device or reboot after adding the rule. The client asks libusb to
detach the kernel HID driver from the interface it uses.

## Windows from WSL

Install the MinGW-w64 x86_64 compiler. Then unpack the official libusb release
into the layout the Makefile expects:

```bash
curl -LO https://github.com/libusb/libusb/releases/download/v1.0.30/libusb-1.0.30.7z
7z x libusb-1.0.30.7z -olibusb include MinGW64/static
mkdir -p libusb-mingw/include/libusb-1.0 libusb-mingw/lib
cp libusb/include/libusb.h libusb-mingw/include/libusb-1.0/
cp libusb/MinGW64/static/libusb-1.0.a libusb-mingw/lib/
```

Build the command-line tool and the GUI:

```bash
export LIBUSB_ROOT="$PWD/libusb-mingw"
make windows windows-gui
```

This writes `bin/iclinkctl.exe` and `bin/iclinkctl-gui.exe`. libusb and the
compiler runtime are linked statically. The hub keeps its standard Windows HID
driver.

## Tests

The unit tests need no device and no libusb:

```bash
make test            # build and run on the host
make windows-test    # build build/windows/protocol_test.exe
```

`make windows-test` only builds the test. Run the executable on Windows.

`make clean` removes the `build/` directory and keeps `bin/`.

## Release archive

`sh scripts/release.sh v1.0` downloads libusb, builds both executables and
writes `dist/iclinkctl-v1.0-windows-x64.zip`. It needs the MinGW compiler,
`curl`, `7z` and network access.

The GitHub workflow in `.github/workflows/release.yml` runs this script. Pushing
a tag such as `v1.0` publishes a release with the archive:

```bash
git tag v1.0
git push origin v1.0
```

A manual run of the workflow builds the archive without publishing it.

## Source layout

| File | Contents |
|---|---|
| `src/protocol.*` | Request encoding, reply parsing, command sequences, pump curve. |
| `src/iclinkctl.*` | libusb transport, health probe, recovery and pump writes. |
| `src/main.cpp` | Command-line tool. |
| `src/gui_main.cpp` | Windows GUI. |
| `src/schedule.h` | Time window and time input of the timed mode. |
| `tests/` | Unit tests. |
| `assets/` | Application icon and resource script. |
