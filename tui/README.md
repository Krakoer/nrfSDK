# nrflog

Viewer for the nRF52840 CDC-ACM port, with auto-reconnect. Decodes the
sniffer's binary record stream, and still shows plain ASCII from the
advertiser build on the same port.

```
uv run main.py
```

## What you see

```
 Address             Kind         Type              RSSI  Pkts  Age  Name / Vendor
 26:CB:23:7B:8B:E3   non-resolv   ADV_NONCONN_IND   -78   7     0s   Microsoft
 4A:B4:3E:D8:69:35   resolvable   ADV_IND           -76   3     0s   Apple
 22:22:7C:F3:02:AB   public       ADV_IND           -85   1     0s   Google
────────────────────────────────────────────────────────────────────────────────
 21:53:19.306 ch37  -70 ADV_IND  4A:B4:3E:D8:69:35 Flags(GeneralDisc|…) TxPower(+7dBm) Mfg(Apple, 7B)
 21:53:19.307 ch37  -85 ADV_IND  22:22:7C:F3:02:AB Flags(GeneralDisc|NoBREDR) UUID16(Google) SvcData(Google, 20B)
 CONNECTED  /dev/ttyACM0   hw 1200  built 1157  lost 43 (3.6%)  ring-full 3  invalid 40   5 devices   37 pkt/s
```

The status bar carries the firmware's own counters, which is the point of
them: `hw` is the hardware packet count (PPI → TIMER, independent of
anything software managed to do), `built` is records actually produced, and
the gap between them is honest loss. `ring-full` means the consumer fell
behind; `invalid` means the length byte was implausible, which is mostly
weak signal rather than a defect.

## Why not `cat /dev/ttyACM0`

- **Replug changes nothing.** The device is located by USB **VID:PID**, not by
  path, so it is found again even if it comes back as `ttyACM1`.
- **Raw mode.** `cat` leaves the tty in canonical mode, where the kernel
  buffers until it sees a newline. Output without a trailing `\n` is invisible.
- **Unterminated output is still shown**, in yellow with a `⋯`, after 300 ms of
  silence or 160 bytes. Firmware that truncates before its own newline is a bug
  you want to *see*, not one that looks like silence.
- **The stream is binary now.** `cat` would give you noise.

## Keys

| Key | Does |
|-----|------|
| `q` | quit |
| `c` | clear the table, log and counters |
| `s` | save the device summary and scrollback to `nrflog-YYYYmmdd-HHMMSS.log` |
| `f` | toggle follow (auto-scroll) |
| `p` | freeze the display — the port is still drained, but packets arriving while paused are *not* recorded, so the table resumes with a gap. Use `--raw` if you need every byte regardless. |
| `b` | show or hide CRC-failed packets |
| `x` | append the raw PDU hex to each log line |

## Options

```
--vid 1209      USB vendor ID, hex without 0x   (pid.codes test VID)
--pid 0001      USB product ID                  (matches usb.c descriptor)
--device PATH   pin to one path, skipping VID:PID discovery
--baud 115200   set on the tty; CDC ignores it, the line discipline does not
--raw FILE      append every received byte to FILE, for offline replay
```

## Layout

Three layers, matching the firmware's own split: transport, framing, meaning.

| Piece | Does |
|-------|------|
| `serial_port.py` | device discovery, raw termios, non-blocking reads, `Disconnected` on unplug. No Textual dependency. |
| `protocol.py` | record framing: magic, type, length. Resync, and counters for everything discarded. Mirrors `mysdk/app/app.h`. |
| `ble.py` | advertising PDU and AD-structure decoding. Knows nothing about the wire format. |
| `main.py` | the Textual UI and a threaded worker that reconnects forever. |

Standard library only below the UI; no pyserial.

## The framing, and why it resyncs

`protocol.py` mirrors the wire format in `mysdk/app/app.h`:

```
common header (4 bytes)
  0  2  magic
  2  1  type
  3  1  len     payload bytes that follow
```

Opening the port almost never lands on a record boundary, so the parser
hunts for the magic and only believes a candidate when it correctly predicts
where the next two records start. A two-byte magic appears in random payload
data about once every 65 kB; the length chain is what turns a weak marker
into a reliable one.

Two properties do real work:

- **`len` covers the whole payload whatever the type**, so an unknown record
  type is skipped by advancing `4 + len` and counted — not treated as a
  desync. This parser keeps working against firmware that learns new tricks.
- **Non-record bytes come back as text** rather than being dropped. That is
  what lets the advertiser build's `usb_print` output appear here unchanged,
  and it means anything discarded during a resync is visible as evidence.

If the firmware's record layout changes, bump the magic on both sides. An old
reader against a new stream otherwise parses a shifted layout into plausible
garbage, which is much worse than failing to sync.

## Addresses

`Kind` distinguishes `public` from the three random sub-types, read from the
top two bits of the address's most significant byte. **`resolvable` addresses
rotate**, typically every 15 minutes, so the same physical phone reappears as
a new row and you cannot link them without its IRK. That is the privacy
feature working, not a bug in the table. The table evicts the
least-recently-seen entry past 300 devices for exactly this reason.

## Notes

The firmware gates `usb_write` on DTR, set from `SET_CONTROL_LINE_STATE`.
Opening the port raises DTR on Linux anyway, but `serial_port.py` asserts it
explicitly so the dependency is visible rather than inherited from tty
defaults. Closing drops it, which stops the firmware transmitting — so the
ring fills and `ring-full` climbs while nobody is listening, which is the
designed behaviour rather than silent loss.

`ble.py` is bounds-checked throughout and never raises on malformed input:
it is parsing attacker-controllable radio traffic, so a truncated or hostile
advertisement must produce a partial decode, not a traceback.
