# iCUE LINK System Hub protocol

This page describes the USB HID protocol of the Corsair iCUE LINK System Hub
(`1B1C:0C3F`) as observed on the device. The client in [`../src/`](../src/)
implements it. Names of commands and blocks are descriptive and chosen by this
project.

## Contents

- [1. Overview](#1-overview)
- [2. Transport](#2-transport)
- [3. Frame format](#3-frame-format)
- [4. Commands](#4-commands)
- [5. Initialization sequence](#5-initialization-sequence)
- [6. Pump speed control](#6-pump-speed-control)

## 1. Overview

The hub reports two values:

| Value | Encoding | Unit | Reply kind | Channel |
|---|---|---|---|---|
| Coolant temperature | `u16 LE` at offset 47, divided by 10 | °C | `0x1A` | `0x10` |
| Pump speed | `u16 LE` at offset 47 | RPM | `0x1A` | `0x25` |

The host polls. A request selects a value or reads it, and the hub answers each
request with one reply.

### Poll cycle

```text
select temperature  0x0d  arg 0x01  arg2 0x17
read A              0x09  arg 0x01  arg2 0x00
read B              0x08  arg 0x01  arg2 0x00
read C              0x05  arg 0x01  arg2 0x01
select speed        0x0d  arg 0x01  arg2 0x21
read A              0x09  arg 0x01  arg2 0x00
read B              0x08  arg 0x01  arg2 0x00
read C              0x05  arg 0x01  arg2 0x01
```

The client keeps at least 125 ms between poll requests, about 8 per second,
which gives a full update once a second. A client that sends the next request
as soon as a reply arrives can exceed 1000 requests per second.

Replies are not ordered. The hub queues them, so match a reply by its channel
byte and not by the request that preceded it.

## 2. Transport

```text
USB\VID_1B1C&PID_0C3F   USB composite device
  MI_00  HID, usage page 0xFF42, usage 1   commands and data
  MI_01  HID, usage page 0xFF42, usage 2   second vendor channel
```

- Use interface 0. Interface 1 does not answer sensor requests.
- A request is 513 bytes in the HID API: the report ID `0x00` and 512 bytes.
  libusb sends only the 512 bytes to the interrupt OUT endpoint.
- A reply is 512 bytes and starts with two zero bytes. With some USB backends
  one of them is missing. Restore it before you parse the reply.
- Unused bytes are `0x00`.

## 3. Frame format

### 3.1 Request

Offsets count from the start of the 513-byte buffer, including the report ID.

| Offset | Value | Meaning |
|---|---|---|
| 0 | `0x00` | HID report ID. |
| 1 | `0x00` | Prefix. |
| 2 | `0x01` | Request. |
| 3 | command | See [section 4](#4-commands). |
| 4 | `arg` | Route. |
| 5 | `arg2` | Second argument, for `0x0d` the selector. |
| 6 to 512 | | Payload, zero for reads. |

`arg` selects the route: `0x00` is the hub, `0x01` the cooler. The measured
firmware delivers live values on route `0x01`. On route `0x00` it replies with a
valid looking frame that holds a frozen value.

`arg2` selects the value. If the selector is placed in `arg` by mistake, the hub
still replies and ignores it.

### 3.2 Reply

Offsets count from the start of the 512-byte reply.

| Offset | Value | Meaning |
|---|---|---|
| 0, 1 | `0x00` | Prefix. |
| 2 | command | Echo of a request command. |
| 3 | status | See below. |
| 4 | channel | Value channel. |
| 5 | `0x00` or `0x08` | Depends on the channel. |
| 6 | kind | `0x1A`, `0x51` or `0x0C`. |
| 7 | | Depends on the channel. |
| 47, 48 | `u16 LE` | Value. |

A frame holds a usable value if it is at least 49 bytes long, starts with two
zero bytes, has kind `0x1A` or `0x51`, and has status `0x00` or `0x03`.

| Status | Meaning |
|---|---|
| `0x00` | OK. |
| `0x03` | Also OK. About 8% of healthy replies carry it. |
| `0x01` | Not served. Seen together with kind `0x0C`. |

The client accepts temperatures from 2.5 to 90.0 °C and speeds from 1 to 6000
RPM and ignores everything else.

The command echo does not tell which value a frame holds. The kind is also not
tied to the request. Over 25 seconds:

| Command | Reply kinds |
|---|---|
| `0x09` | Mostly `0x51` (2932 of 3015). |
| `0x08` | Mostly `0x1A` (2926 of 3136). |
| `0x0d` | Mostly `0x1A` (2735 of 3121). |
| `0x05` | Mixed (2767 `0x1A`, 408 `0x51`). |

### 3.3 The second route

Kind `0x51` repeats a value of the numbered channels without saying which one.
Its header is fixed: channel `0x01`, byte 5 `0x08`, byte 7 `0x00`. The value is
at offset 47. The client ignores these frames.

A value range cannot identify them, because temperature (25 to 900) and speed
(0 to 6000) overlap. A client that wants to use them can compare with the last
value of each numbered channel. Over 4837 frames, 51.7% matched the
temperature, 48.3% the speed and one frame neither. With a tolerance of 3.0 °C
and 60 RPM, 6 of 6417 frames stayed unmatched.

## 4. Commands

The client sends only these commands.

| ID | Purpose |
|---|---|
| `0x01` | Configuration query. Used during startup. |
| `0x02` | Status query. Used during startup. |
| `0x05` | Read C. Also prepares a block for writing. |
| `0x06` | Write a block with a payload. |
| `0x08` | Read B. |
| `0x09` | Read A. |
| `0x0d` | Select a block, `arg2` is the selector. |
| `0x15` | Sent once during full startup. Purpose unverified. |

> **Warning:** command IDs `0x0e` and `0x14` start firmware updates. Never send
> them, and never scan command IDs.

### 4.1 Blocks

| Block | Contents |
|---|---|
| `0x07` | Fixed pump speed. |
| `0x17` | Temperature. |
| `0x18` | Operating mode. |
| `0x1F` | Fan curve. |
| `0x21` | Speed. |

### 4.2 Write payload

```text
00 00 00 <block> 00 <count> <target> 00 <u16 LE value> ...
```

| Field | Meaning |
|---|---|
| `<block>` | Block ID. |
| `<count>` | Number of entries. |
| `<target>` | Subdevice ID. The iCUE LINK TITAN 360 is `13`. |
| `<u16 LE value>` | Value. |

## 5. Initialization sequence

A hub can answer every request and still deliver no measurements. The full
startup sequence of 89 commands brings it back.

### 5.1 When to run it

A hub is healthy only if both channel `0x10` and channel `0x25` are current.
Counting replies or frames is not enough:

| Symptom | State |
|---|---|
| Kind `0x51` only, value frozen | Not initialized. |
| Kind `0x0C`, no channel, value static | Idle. |
| Kind `0x4B`, channel `0x03`, value 0, then `0x03E8` 14 times | Configuration block mirrored back. |
| Channel `0x25` frozen, channel `0x10` missing | Partly awake. |

The last two look alive and are not. The mirrored block looks like this:

```text
00 00 0d 03 03 04 4b 02 00 00 03 e8 03 e8 03 e8 ...
```

### 5.2 What the sequence does

The sequence walks the configuration blocks one by one: select, read A, read B,
read C. It also:

- selects seven blocks (`0x61`, `0x60`, `0x66`, `0x63`, `0x64`, `0x65`,
  `0x62`) with a payload byte `0x6d`;
- writes 14 entries of 1000 to the fan curve block `0x1F`;
- sends command `0x15` once.

The exact bytes are in `startupSequence()` in
[`../src/protocol.cpp`](../src/protocol.cpp), and a unit test fixes them.

> **Warning:** the sequence writes settings and sets the pump to 100%. Run it
> only when a probe finds a value missing.

The sequence is also safe for a healthy hub: it kept streaming during the test.

### 5.3 Read first

A shorter initialization with 34 status and read commands exists. Do not send
it. On a hub that had been idle for 55 seconds, two measurements each gave:

| Sent after the pause | Usable frames |
|---|---|
| Nothing, then a normal poll | 1667 |
| The short form, then a poll | 0 |
| The full sequence, then a poll | 1653 |

So poll first. Run the full sequence only if values are missing. The client
does this in `Hub::ensureStreaming()`.

## 6. Pump speed control

The hub takes the pump speed as a percentage.

### 6.1 Prelude

A block write to `0x07` on its own is accepted but has no effect. The client
sends ten commands first:

```text
0x0d arg 0x01 arg2 0x17    select temperature
0x09 arg 0x01 arg2 0x00
0x08 arg 0x01 arg2 0x00
0x05 arg 0x01 arg2 0x01
0x0d arg 0x01 arg2 0x21    select speed
0x09 arg 0x01 arg2 0x00
0x08 arg 0x01 arg2 0x00
0x05 arg 0x01 arg2 0x01
0x0d arg 0x01 arg2 0x18    select mode
0x09 arg 0x01 arg2 0x00
0x06 arg 0x01 arg2 0x07    write the speed
```

The hub occasionally does not apply a write, so the client sends the whole
sequence twice, 250 ms apart.

### 6.2 Payload

```text
00 00 00 07 00 01 0d 00 <u16 LE percent>
```

One entry for block `0x07`, subdevice 13.

### 6.3 Ramp time

The pump moves to the new speed at a roughly constant rate, about 0.5 seconds
per percentage point after a short delay. Measured from a settled speed:

| Step | Time to settle |
|---|---|
| 32% to 100% | 32 s |
| 100% to 32% | 35 s |
| 100% to 60% | 20 s |
| 100% to 45% | About 30 s. |

The client waits 3 seconds plus 0.5 seconds per point and measures afterwards.
An average taken during the ramp is wrong: on a step from 100% to 50% it read
2096 RPM instead of 1960 RPM.

The hub does not report the configured percentage. A client can only estimate
it from the speed.

### 6.4 Measured curve

| Set | 32% | 35% | 40% | 50% | 60% | 70% | 80% | 90% | 100% |
|---|---|---|---|---|---|---|---|---|---|
| RPM | 1452 | 1560 | 1709 | 1987 | 2240 | 2461 | 2659 | 2835 | 2991 |

The curve is not linear: 40% already gives 57% of the maximum speed.

### 6.5 Lowest speed

The pump does not run slower than about 1430 RPM. Lower settings are accepted
but all give that speed.

| Set | 31% | 30% | 29% | 28% |
|---|---|---|---|---|
| RPM | 1428 | 1429 | 1430 | 1432 |

32% is the lowest setting with a distinct speed.

### 6.6 Persistence

The setting stays after the program that wrote it exits. iCUE replaces it with
its own profile when it starts.
