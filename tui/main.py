"""nrflog -- viewer for the nRF52840 CDC-ACM port, with auto-reconnect.

Reads the sniffer's binary record stream (see protocol.py) and shows two
views: a table of devices seen, and a live log of packets. Plain ASCII on
the same port still appears in the log, so the advertiser build of the
firmware works here unchanged -- anything the record parser skips is
surfaced as text rather than dropped.

Finds the dongle by USB VID:PID rather than a fixed device path, so
replugging is a no-op even when it comes back as a different ttyACM number.
"""

from __future__ import annotations

import argparse
import time
from collections import deque
from dataclasses import dataclass, field
from datetime import datetime

from rich.text import Text
from textual import work
from textual.app import App, ComposeResult
from textual.binding import Binding
from textual.widgets import DataTable, Footer, Header, RichLog, Static
from textual.worker import get_current_worker

import ble
from protocol import (BCMATCH_BITS, PacketRecord, RecordParser, StatsRecord,
                      UnknownRecord)
from serial_port import DEFAULT_PID, DEFAULT_VID, LineAssembler, SerialPort, find_devices

RECONNECT_DELAY = 0.5
PARTIAL_FLUSH_AFTER = 0.3   # seconds of silence before showing an unterminated line
PARTIAL_FLUSH_BYTES = 160   # ...or this many bytes with still no newline in sight
MAX_DEVICES = 300           # evict least-recently-seen beyond this
# PCNF1.MAXLEN in the firmware: sizeof(snif.buf[0]) - 2.
RADIO_MAXLEN = 62

RATE_WINDOW = 5.0           # seconds, for the packets/s readout


def rssi_style(rssi: int) -> str:
    """Colour by signal strength, using the sensitivity curve measured in
    module 10: CRC failures start appearing around -80 and dominate by -90."""
    if rssi >= -60:
        return "green"
    if rssi >= -75:
        return "yellow"
    if rssi >= -88:
        return "dark_orange"
    return "red"


@dataclass
class Device:
    address: str
    kind: str
    first_seen: float
    last_seen: float
    count: int = 0
    bad_crc: int = 0
    last_rssi: int = 0
    best_rssi: int = -127
    name: str | None = None
    vendor: str | None = None
    pdu_types: set[str] = field(default_factory=set)

    def label(self) -> str:
        bits = [b for b in (self.name, self.vendor) if b]
        return " / ".join(bits) if bits else ""


@dataclass
class ChannelStat:
    """Per-channel totals, for comparing the three advertising channels.

    Counted before any display filter, so toggling `b` cannot change the
    measurement -- a readout that moves when you change the view is not a
    measurement.
    """

    packets: int = 0
    bad_crc: int = 0
    rssi_sum: int = 0

    @property
    def bad_fraction(self) -> float:
        return self.bad_crc / self.packets if self.packets else 0.0

    @property
    def mean_rssi(self) -> float:
        return self.rssi_sum / self.packets if self.packets else 0.0


class ChannelBar(Static):
    """One line comparing channels 37 / 38 / 39.

    The three sit in the gaps between WiFi 1/6/11, but 2402 clips the bottom
    of WiFi channel 1 and 2480 clips channel 13 where it is in use. Which is
    cleanest is a property of the room, not of the spec, so it has to be
    measured rather than assumed.
    """

    def render_channels(self, chans: dict[int, ChannelStat], current: int | None) -> None:
        text = Text()
        if not chans:
            text.append("no packets yet", style="dim")
            self.update(text)
            return
        for ch in sorted(chans):
            st = chans[ch]
            head = f"ch{ch}"
            text.append(
                head, style="bold reverse" if ch == current else "bold cyan"
            )
            text.append(f" {st.packets} pkt ", style="dim")
            bad = st.bad_fraction
            bad_style = "green" if bad < 0.05 else "yellow" if bad < 0.15 else "red"
            text.append(f"{bad * 100:.1f}% bad ", style=bad_style)
            text.append(f"{st.mean_rssi:.0f} dBm", style=rssi_style(int(st.mean_rssi)))
            text.append("    ")
        self.update(text)


class StatusBar(Static):
    """Connection state, firmware counters, and what the parser made of them."""

    def render_state(
        self,
        *,
        connected: bool,
        detail: str,
        stats: StatsRecord | None,
        devices: int,
        rate: float,
        resyncs: int,
        paused: bool,
    ) -> None:
        text = Text()
        if paused:
            text.append(" PAUSED    ", style="bold black on yellow")
        elif connected:
            text.append(" CONNECTED ", style="bold white on dark_green")
        else:
            text.append(" WAITING   ", style="bold white on dark_red")
        text.append("  ")
        text.append(detail, style="bold" if connected else "dim")

        if stats is not None:
            # Three different things, never added together: packets that
            # existed, records we produced, and the two reasons the rest did
            # not make it. Filtering weak garbage and failing to keep up are
            # not the same event and must not share a number.
            text.append(f"   hw {stats.hw}", style="cyan")
            text.append(f"  rec {stats.built}", style="cyan")
            text.append(
                f"  clamped {stats.clamped} ({stats.clamped_fraction * 100:.0f}%)",
                style="dim",
            )
            drop_style = "bold red" if stats.dropped else "dim"
            text.append(f"  dropped {stats.dropped}", style=drop_style)
            if stats.tx:
                text.append(f"  tx {stats.tx}", style="cyan")
            if stats.unaccounted:
                # Near 0 in normal running. The counters are snapshotted inside
                # one interrupt-masked window, so this is not a torn read; it
                # is an END the PPI counted and the handler never serviced,
                # which is what a channel hop at the wrong moment produces.
                text.append(f" (unaccounted {stats.unaccounted})", style="bold red")

        text.append(f"   {devices} devices", style="magenta")
        text.append(f"   {rate:.0f} pkt/s", style="magenta")
        if resyncs:
            text.append(f"   resyncs {resyncs}", style="bold red")
        self.update(text)


class NrfLogApp(App):
    CSS = """
    Screen { layout: vertical; }
    DataTable { height: 40%; border-bottom: solid $accent; }
    RichLog { height: 1fr; border: none; padding: 0 1; }
    ChannelBar { height: 1; background: $boost; padding: 0 1; }
    StatusBar { height: 1; background: $panel; padding: 0 1; }
    """

    BINDINGS = [
        Binding("q", "quit", "Quit"),
        Binding("c", "clear", "Clear"),
        Binding("s", "save", "Save"),
        Binding("f", "toggle_follow", "Follow"),
        Binding("p", "toggle_pause", "Pause"),
        Binding("b", "toggle_bad_crc", "BadCRC"),
        Binding("x", "toggle_hex", "Hex"),
        Binding("w", "windows", "Windows"),
    ]

    COLUMNS = [
        ("Address", "address", 18),
        ("Kind", "kind", 11),
        ("Type", "type", 16),
        ("RSSI", "rssi", 6),
        ("Pkts", "count", 7),
        ("Age", "age", 6),
        ("Name / Vendor", "label", 40),
    ]

    def __init__(
        self, vid: str, pid: str, baud: int, device: str | None, raw_path: str | None
    ) -> None:
        super().__init__()
        self.vid = vid
        self.pid = pid
        self.baud = baud
        self.device = device
        self.raw_path = raw_path
        self.follow = True
        self.paused = False
        self.show_bad_crc = True
        self.show_hex = False

        self.devices: dict[str, Device] = {}
        self.channels: dict[int, ChannelStat] = {}
        self._current_channel: int | None = None
        self._rows: dict[str, object] = {}
        self._history: list[str] = []
        self._recent: deque[float] = deque()
        # (payload_len, ADDRESS->END, BCMATCH->END, ADDRESS->BCMATCH)
        self._windows: deque[tuple[int, int, int | None, int | None]] = deque(maxlen=20000)
        self._last_stats: StatsRecord | None = None
        self._connected = False
        self._detail = "searching…"
        self._resyncs = 0
        self._raw_file = None

    # ----------------------------------------------------------------- setup

    def compose(self) -> ComposeResult:
        yield Header(show_clock=True)
        yield DataTable(cursor_type="row", zebra_stripes=True)
        yield RichLog(highlight=False, markup=False, wrap=False, auto_scroll=True)
        yield ChannelBar()
        yield StatusBar()
        yield Footer()

    def on_mount(self) -> None:
        self.title = "nrflog"
        self.sub_title = f"{self.vid}:{self.pid}"
        table = self.query_one(DataTable)
        for label, key, width in self.COLUMNS:
            table.add_column(label, key=key, width=width)
        if self.raw_path:
            try:
                self._raw_file = open(self.raw_path, "ab")
            except OSError as exc:
                self.append_notice(f"raw capture disabled: {exc}", "bold red")
        self._refresh_status()
        self.set_interval(1.0, self._tick)
        self.reader()

    def on_unmount(self) -> None:
        if self._raw_file:
            self._raw_file.close()

    # -------------------------------------------------------------------- ui

    def _tick(self) -> None:
        """Once a second: age the table and refresh the rate readout."""
        now = time.monotonic()
        table = self.query_one(DataTable)
        for addr, dev in self.devices.items():
            row = self._rows.get(addr)
            if row is not None:
                table.update_cell(row, "age", self._age_text(now - dev.last_seen))
        self._refresh_status()

    @staticmethod
    def _age_text(seconds: float) -> Text:
        if seconds < 10:
            return Text(f"{seconds:.0f}s", style="green")
        if seconds < 60:
            return Text(f"{seconds:.0f}s", style="yellow")
        return Text(f"{seconds / 60:.0f}m", style="dim")

    def _rate(self) -> float:
        now = time.monotonic()
        while self._recent and now - self._recent[0] > RATE_WINDOW:
            self._recent.popleft()
        return len(self._recent) / RATE_WINDOW

    def _refresh_status(self) -> None:
        self.query_one(ChannelBar).render_channels(self.channels, self._current_channel)
        self.query_one(StatusBar).render_state(
            connected=self._connected,
            detail=self._detail,
            stats=self._last_stats,
            devices=len(self.devices),
            rate=self._rate(),
            resyncs=self._resyncs,
            paused=self.paused,
        )

    def _stamp(self) -> Text:
        return Text(datetime.now().strftime("%H:%M:%S.%f")[:-3] + " ", style="dim cyan")

    def append_notice(self, message: str, style: str) -> None:
        text = self._stamp()
        text.append(f"── {message}", style=style)
        self.query_one(RichLog).write(text)
        # Notices belong in the saved log too: a resync or a reconnect is
        # exactly the thing you want to find when reading a capture back.
        self._history.append(text.plain)

    def append_line(self, line: str, partial: bool = False) -> None:
        """Plain text from the device, e.g. the advertiser build's output."""
        self._history.append(line)
        text = self._stamp()
        if partial:
            text.append(line, style="yellow")
            text.append(" ⋯", style="dim yellow")
        else:
            text.append(line, style="white")
        self.query_one(RichLog).write(text)

    def set_connected(self, path: str) -> None:
        self._connected = True
        self._detail = path
        self._refresh_status()
        self.append_notice(f"connected to {path}", "bold green")

    def set_waiting(self, reason: str) -> None:
        self._connected = False
        self._detail = reason
        self._refresh_status()

    # --------------------------------------------------------------- records

    def ingest(self, records: list, text_lines: list[str]) -> None:
        """One batch per serial read, so the UI is touched once per chunk
        rather than once per packet."""
        for line in text_lines:
            self.append_line(line)
        for record in records:
            if isinstance(record, PacketRecord):
                self._on_packet(record)
            elif isinstance(record, StatsRecord):
                self._last_stats = record
            elif isinstance(record, UnknownRecord):
                self.append_notice(
                    f"unknown record type {record.type} ({len(record.payload)}B) — "
                    "firmware is newer than this parser",
                    "yellow",
                )
        self._refresh_status()

    def _on_packet(self, rec: PacketRecord) -> None:
        self._recent.append(time.monotonic())
        # Channel totals are counted first, before any decode or display
        # filter can drop the packet. The comparison between 37/38/39 has to
        # be over everything that arrived, not over what we chose to show.
        st = self.channels.get(rec.channel)
        if st is None:
            st = self.channels[rec.channel] = ChannelStat()
        st.packets += 1
        st.rssi_sum += rec.rssi
        if not rec.crc_ok:
            st.bad_crc += 1
        self._current_channel = rec.channel
        if rec.end_ts:
            # Predict from the on-air LENGTH byte, not from how many bytes
            # survived: a clamped record was truncated by the firmware long
            # after the radio had finished staying on the air for the real
            # length. The radio does stop receiving at MAXLEN, so cap there.
            raw_len = rec.pdu[1] if len(rec.pdu) > 1 else 0
            self._windows.append(
                (min(raw_len, RADIO_MAXLEN), rec.air_time,
                 rec.decision_window, rec.bcmatch_offset)
            )

        pdu = ble.parse_pdu(rec.pdu)
        if pdu is None:
            return
        if not rec.crc_ok and not self.show_bad_crc:
            return
        self._update_device(rec, pdu)
        self._log_packet(rec, pdu)

    def _update_device(self, rec: PacketRecord, pdu: ble.AdvPdu) -> None:
        addr = pdu.address
        if addr is None:
            return
        now = time.monotonic()
        dev = self.devices.get(addr)
        if dev is None:
            dev = Device(
                address=addr, kind=pdu.address_kind, first_seen=now, last_seen=now
            )
            self.devices[addr] = dev
        dev.last_seen = now
        dev.count += 1
        dev.last_rssi = rec.rssi
        dev.best_rssi = max(dev.best_rssi, rec.rssi)
        dev.pdu_types.add(pdu.type_name)
        if not rec.crc_ok:
            dev.bad_crc += 1
        if (name := pdu.name()) is not None:
            dev.name = name
        if (vendor := pdu.vendor()) is not None:
            dev.vendor = vendor
        self._render_device(dev)
        self._evict_if_needed()

    def _render_device(self, dev: Device) -> None:
        table = self.query_one(DataTable)
        cells = [
            Text(dev.address, style="bold"),
            Text(dev.kind, style="dim"),
            Text(",".join(sorted(dev.pdu_types))[:16]),
            Text(f"{dev.last_rssi}", style=rssi_style(dev.last_rssi)),
            Text(str(dev.count), style="cyan"),
            self._age_text(time.monotonic() - dev.last_seen),
            Text(dev.label()),
        ]
        row = self._rows.get(dev.address)
        if row is None:
            self._rows[dev.address] = table.add_row(*cells, key=dev.address)
            return
        for (_, key, _), value in zip(self.COLUMNS, cells):
            table.update_cell(row, key, value)

    def _evict_if_needed(self) -> None:
        """Resolvable private addresses rotate, so a busy room grows this table
        without bound. Drop whatever has been silent longest."""
        if len(self.devices) <= MAX_DEVICES:
            return
        table = self.query_one(DataTable)
        victims = sorted(self.devices.values(), key=lambda d: d.last_seen)
        for dev in victims[: len(self.devices) - MAX_DEVICES]:
            row = self._rows.pop(dev.address, None)
            self.devices.pop(dev.address, None)
            if row is not None:
                try:
                    table.remove_row(row)
                except Exception:
                    pass

    def _log_packet(self, rec: PacketRecord, pdu: ble.AdvPdu) -> None:
        text = self._stamp()
        text.append(f"ch{rec.channel} ", style="dim")
        text.append(f"{rec.rssi:4d} ", style=rssi_style(rec.rssi))
        if not rec.crc_ok:
            text.append("CRC! ", style="bold red")
        text.append(f"{pdu.type_name:<16s}", style="bold cyan")
        text.append(f"{pdu.address or '-':<18s}")
        summary = pdu.summary()
        if summary:
            text.append(summary, style="white")
        if self.show_hex:
            text.append("  " + rec.pdu.hex(" "), style="dim")
        self._history.append(text.plain)
        self.query_one(RichLog).write(text)

    # ----------------------------------------------------------- user actions

    def action_clear(self) -> None:
        self.query_one(RichLog).clear()
        table = self.query_one(DataTable)
        table.clear()
        self._history.clear()
        self.devices.clear()
        self.channels.clear()
        self._current_channel = None
        self._windows.clear()
        self._rows.clear()
        self._recent.clear()
        self._last_stats = None
        self._resyncs = 0
        self._refresh_status()

    def action_toggle_follow(self) -> None:
        self.follow = not self.follow
        log = self.query_one(RichLog)
        log.auto_scroll = self.follow
        if self.follow:
            log.scroll_end(animate=False)
        self.append_notice(f"follow {'on' if self.follow else 'off'}", "bold yellow")

    def action_toggle_pause(self) -> None:
        """Freeze the views.

        The port keeps being drained -- the firmware's ring never backs up --
        but packets arriving while paused are not recorded anywhere, so the
        table and counters resume with a gap. Use --raw if you need every byte
        regardless of what the display is doing.
        """
        self.paused = not self.paused
        self.append_notice(
            "display paused — arriving packets are not recorded"
            if self.paused
            else "display resumed",
            "bold yellow",
        )
        self._refresh_status()

    def action_toggle_bad_crc(self) -> None:
        self.show_bad_crc = not self.show_bad_crc
        self.append_notice(
            f"CRC-failed packets {'shown' if self.show_bad_crc else 'hidden'}",
            "bold yellow",
        )

    def action_windows(self) -> None:
        """Exercise A's deliverable: how long the firmware has to decide.

        Two independent checks ride along. ADDRESS->BCMATCH is fixed by
        construction at 64 us, so anything else means BCSTART is not where
        it is believed to be. And ADDRESS->END should be 40 + 8L exactly,
        which validates the timer and the length byte against each other.
        """
        log = self.query_one(RichLog)
        if not self._windows:
            self.append_notice("no timed packets yet")
            return

        buckets: dict[int, list[tuple[int, int | None, int | None]]] = {}
        for plen, air, win, off in self._windows:
            buckets.setdefault(plen, []).append((air, win, off))

        t = Text()
        t.append("decision window by payload length\n", style="bold")
        t.append(f"{'payload':>8} {'n':>6} {'ADDR-END':>9} {'predict':>8} "
                 f"{'BC-END':>8} {'predict':>8} {'off':>5}\n", style="dim")
        air_bad = off_bad = off_n = 0
        for plen in sorted(buckets):
            rows = buckets[plen]
            airs = [a for a, _, _ in rows]
            wins = [w for _, w, _ in rows if w is not None]
            offs = [o for _, _, o in rows if o is not None]
            air_pred = 40 + 8 * plen
            win_pred = 8 * plen - 24
            # Median, not mean: these values are deterministic, so one torn
            # capture of -900 us would move a mean far enough to hide what
            # every other packet in the bucket agrees on.
            def mid(xs: list[int]) -> float:
                v = sorted(xs)
                h = len(v) // 2
                return v[h] if len(v) % 2 else (v[h - 1] + v[h]) / 2

            bad_here = sum(1 for a in airs if a != air_pred)
            bad_here += sum(1 for o in offs if o != BCMATCH_BITS)
            air_bad += sum(1 for a in airs if a != air_pred)
            off_bad += sum(1 for o in offs if o != BCMATCH_BITS)
            off_n += len(offs)
            style = "" if not bad_here else "yellow"
            t.append(f"{plen:>8} {len(rows):>6} {mid(airs):>9.0f} {air_pred:>8} ",
                     style=style)
            if wins:
                t.append(f"{mid(wins):>8.0f} {win_pred:>8} {bad_here:>5}\n",
                         style=style)
            else:
                t.append(f"{'-':>8} {'-':>8} {bad_here:>5}\n", style="dim")

        n = len(self._windows)
        t.append("\n")
        style = "green" if not air_bad else "bold red"
        t.append(f"ADDRESS->END == 40+8L on {n - air_bad}/{n} packets\n", style=style)
        if off_n:
            style = "green" if not off_bad else "bold red"
            t.append(f"ADDRESS->BCMATCH == {BCMATCH_BITS}us on {off_n - off_bad}"
                     f"/{off_n} packets\n", style=style)
        else:
            t.append("ADDRESS->BCMATCH not timestamped by this firmware "
                     f"(measured flat at {BCMATCH_BITS}us in exercise A)\n",
                     style="dim")

        # A count cannot tell a one-microsecond rounding error from a torn
        # capture, and those need completely different fixes. Show the errors.
        def outliers(label: str, errs: list[int]) -> None:
            if not errs:
                return
            hist: dict[int, int] = {}
            for e in errs:
                hist[e] = hist.get(e, 0) + 1
            top = sorted(hist.items(), key=lambda kv: -kv[1])[:6]
            t.append(f"  {label}: ", style="dim")
            t.append(", ".join(f"{e:+d}us x{c}" for e, c in top), style="yellow")
            if len(hist) > 6:
                t.append(f"  (+{len(hist) - 6} more values)", style="dim")
            t.append("\n")

        outliers("ADDR-END error",
                 [a - (40 + 8 * pl) for pl, a, _, _ in self._windows
                  if a != 40 + 8 * pl])
        outliers("ADDR-BCMATCH error",
                 [o - BCMATCH_BITS for _, _, _, o in self._windows
                  if o is not None and o != BCMATCH_BITS])
        both = sum(1 for pl, a, _, o in self._windows
                   if a != 40 + 8 * pl and o is not None and o != BCMATCH_BITS)
        if both:
            t.append(f"  {both} packets fail both checks "
                     f"(suggests a torn capture, not arithmetic)\n", style="dim")
        if self._last_stats is not None:
            st = self._last_stats
            ok = st.bit_counter_agrees
            t.append(
                f"no-BCMATCH {st.short_pdus} (built+slow {st.isr_entries} "
                f"- bcmatch {st.bcmatch}) "
                f"{'within' if ok else 'OUTSIDE'} [-1, too_short {st.too_short}]"
                f"  -- these are the L<=3 packets"
                + ("  (-1: one packet was in flight at snapshot time)"
                   if st.short_pdus == -1 else "")
                + "\n",
                style="green" if ok else "bold red",
            )
        log.write(t)
        self._history.append(t.plain)

    def action_toggle_hex(self) -> None:
        self.show_hex = not self.show_hex
        self.append_notice(f"hex {'on' if self.show_hex else 'off'}", "bold yellow")

    def action_save(self) -> None:
        name = datetime.now().strftime("nrflog-%Y%m%d-%H%M%S.log")
        try:
            with open(name, "w", encoding="utf-8") as handle:
                handle.write(f"# {len(self.devices)} devices\n")
                for ch in sorted(self.channels):
                    st = self.channels[ch]
                    handle.write(
                        f"# ch{ch} {st.packets:6d} pkts  {st.bad_fraction * 100:5.1f}% bad"
                        f"  {st.mean_rssi:6.1f} dBm mean\n"
                    )
                for dev in sorted(self.devices.values(), key=lambda d: -d.count):
                    handle.write(
                        f"# {dev.address} {dev.kind:11s} {dev.count:6d} pkts "
                        f"{dev.last_rssi:4d}dBm {dev.label()}\n"
                    )
                handle.write("\n")
                handle.write("\n".join(self._history))
                handle.write("\n")
        except OSError as exc:
            self.append_notice(f"save failed: {exc}", "bold red")
        else:
            self.append_notice(
                f"saved {len(self._history)} lines to {name}", "bold green"
            )

    # ------------------------------------------------------------- the reader

    @work(thread=True, exclusive=True, group="serial")
    def reader(self) -> None:
        """Connect, read until the device goes away, repeat.

        Runs on a worker thread, so every touch of the UI goes through
        call_from_thread.
        """
        worker = get_current_worker()
        parser = RecordParser()
        assembler = LineAssembler()
        announced_wait = False

        while not worker.is_cancelled:
            path = self.device
            if path is None:
                devices = find_devices(self.vid, self.pid)
                path = devices[0].path if devices else None

            if path is None:
                if not announced_wait:
                    self.call_from_thread(
                        self.set_waiting, f"no {self.vid}:{self.pid} device"
                    )
                    announced_wait = True
                time.sleep(RECONNECT_DELAY)
                continue

            port = SerialPort(path, self.baud)
            try:
                port.open()
            except OSError as exc:
                # Typically a race with udev: the node exists but permissions
                # or the driver are not ready yet. Retrying is the whole point.
                if not announced_wait:
                    self.call_from_thread(self.set_waiting, f"{path}: {exc.strerror}")
                    announced_wait = True
                time.sleep(RECONNECT_DELAY)
                continue

            announced_wait = False
            self.call_from_thread(self.set_connected, path)

            last_data = time.monotonic()
            try:
                while not worker.is_cancelled:
                    try:
                        chunk = port.read(timeout=0.1)
                    except SerialPort.Disconnected as exc:
                        self._flush_text(assembler, force=True)
                        self.call_from_thread(
                            self.append_notice, f"disconnected ({exc})", "bold red"
                        )
                        self.call_from_thread(self.set_waiting, "reconnecting…")
                        break

                    if chunk:
                        last_data = time.monotonic()
                        if self._raw_file:
                            # Flush per chunk: a capture that loses its tail
                            # because the app was killed is worse than useless.
                            self._raw_file.write(chunk)
                            self._raw_file.flush()
                        records, leftover = parser.feed(chunk)
                        lines = assembler.feed(leftover) if leftover else []
                        if parser.stats.resyncs != self._resyncs:
                            self._resyncs = parser.stats.resyncs
                        if (records or lines) and not self.paused:
                            self.call_from_thread(self.ingest, records, lines)

                    # Show unterminated text rather than holding it hostage the
                    # way cat does. Two triggers, because a device can be quiet
                    # (idle) or chatty but newline-free (over length).
                    idle = time.monotonic() - last_data > PARTIAL_FLUSH_AFTER
                    too_long = assembler.pending_len() >= PARTIAL_FLUSH_BYTES
                    if assembler.has_pending() and (idle or too_long):
                        self._flush_text(assembler)
            finally:
                port.close()

            time.sleep(RECONNECT_DELAY)

    def _flush_text(self, assembler: LineAssembler, force: bool = False) -> None:
        tail = assembler.flush()
        if tail and not (self.paused and not force):
            self.call_from_thread(self.append_line, tail, True)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="nRF52840 BLE sniffer viewer with auto-reconnect"
    )
    parser.add_argument("--vid", default=DEFAULT_VID, help="USB vendor ID (hex, no 0x)")
    parser.add_argument("--pid", default=DEFAULT_PID, help="USB product ID (hex, no 0x)")
    parser.add_argument("--baud", type=int, default=115200, help="ignored by CDC, set anyway")
    parser.add_argument(
        "--device",
        default=None,
        help="pin to one path (e.g. /dev/ttyACM0) instead of matching on VID:PID",
    )
    parser.add_argument(
        "--raw",
        default=None,
        metavar="FILE",
        help="append every byte received to FILE, for offline replay",
    )
    return parser.parse_args()


if __name__ == "__main__":
    args = parse_args()
    NrfLogApp(
        vid=args.vid, pid=args.pid, baud=args.baud, device=args.device, raw_path=args.raw
    ).run()
