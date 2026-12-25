"""Record framing for the nRF52840 sniffer firmware.

Mirrors the wire format in mysdk/app/app.h:

    common header (4 bytes, little-endian)
        0  2  magic
        2  1  type
        3  1  len     payload bytes that follow

    type 0 - PACKET   len = 7 + pdu_len
        0  1  channel
        1  4  timestamp (microseconds)
        5  1  rssi      magnitude; dBm = -value
        6  1  crc_ok
        7  .  pdu

    type 1 - STATS    len = 16
        0  4  hw        packets counted in hardware (PPI -> TIMER)
        4  4  slow      dropped because the ring was full
        8  4  clamped   emitted with a length the firmware had to truncate
       12  4  built     records actually written

Two properties of the format are load-bearing here:

  * `len` covers the whole payload whatever the type, so an unknown type can
    be skipped by advancing 4 + len rather than treated as a desync.
  * the magic lets a reader that attaches mid-stream find a boundary, which
    is the normal case -- opening /dev/ttyACM0 almost never lands on one.

If the firmware's format changes, bump MAGIC on both sides. An old reader
against a new stream otherwise parses a shifted layout into plausible
garbage, which is far worse than failing to sync.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass, field

MAGIC = b"\x13\x12"
HEADER_LEN = 4

MSG_TYPE_PACKET = 0
MSG_TYPE_STATS = 1

# `len` is one byte, so 255 is the hard ceiling. For deciding whether a
# candidate magic is a real record we use a much tighter bound: the firmware
# caps the PDU at 41 bytes and the packet header is 7, so nothing legitimate
# exceeds this. A tight bound makes false sync candidates far rarer.
MAX_PAYLOAD = 255
MAX_PLAUSIBLE_PAYLOAD = 64

# How many chained records a candidate offset must predict correctly before we
# believe it. One link already makes a false positive unlikely; two makes it
# negligible, and costs only a little buffering at attach time.
SYNC_LINKS = 2

# channel, addr_ts, rssi, flags, end_ts
# BCMATCH is no longer timestamped: ADDRESS->BCMATCH was measured at a flat
# 64 us across every payload length, so the field carried no information.
PACKET_HEADER = struct.Struct("<BIBBI")
STATS_BODY = struct.Struct("<IIIIIII")   # hw, slow, clamped, built, bcmatch, too_short, tx

FLAG_CRC_OK = 1 << 0
FLAG_CLAMPED = 1 << 1
FLAG_BCMATCH = 1 << 2

# BCC = 64 bits after the ADDRESS event, at 1 bit/us on BLE 1M.
BCMATCH_BITS = 64


@dataclass(frozen=True)
class PacketRecord:
    channel: int
    timestamp: int          # microseconds since the sniffer started, at ADDRESS
    rssi: int               # dBm, negative
    crc_ok: bool
    pdu: bytes
    end_ts: int = 0
    bcmatch_ts: int = 0
    clamped: bool = False
    bcmatch: bool = False   # False means bcmatch_ts is stale, not zero

    @property
    def raw_len(self) -> int:
        return HEADER_LEN + PACKET_HEADER.size + len(self.pdu)

    @property
    def air_time(self) -> int:
        """ADDRESS to END, in microseconds. Should be 40 + 8*payload_len."""
        return self.end_ts - self.timestamp

    @property
    def decision_window(self) -> int | None:
        """BCMATCH to END: how long the firmware would have to decide
        whether to answer this packet. None when BCMATCH never fired."""
        if not self.bcmatch:
            return None
        return self.end_ts - self.bcmatch_ts

    @property
    def bcmatch_offset(self) -> int | None:
        """ADDRESS to BCMATCH. Fixed by construction at BCMATCH_BITS us, so
        this exists to be checked against that constant, not to be read."""
        if not self.bcmatch:
            return None
        return self.bcmatch_ts - self.timestamp


@dataclass(frozen=True)
class StatsRecord:
    hw: int
    slow: int
    clamped: int
    built: int
    bcmatch: int = 0
    too_short: int = 0
    tx: int = 0

    @property
    def isr_entries(self) -> int:
        """ENDs the handler actually serviced. Not hw: the channel hop
        discards ENDs the handler never sees."""
        return self.built + self.slow

    @property
    def short_pdus(self) -> int:
        """Receptions whose BCC never fired: payload length 3 or less.

        BCMATCH counts bits on air and runs on through the CRC, so with
        BCC=64 it fires whenever 40 + 8L > 64, i.e. for every L >= 4. The
        ones that produce no BCMATCH at all are exactly L <= 3.
        """
        return self.isr_entries - self.bcmatch

    @property
    def bit_counter_agrees(self) -> bool:
        """Bound the bit counter against the software length read.

        There is no exact identity available from these counters.
        too_short counts L < 6 (no complete AdvA); BCMATCH is absent only
        for L <= 3. The two overlap at L = 4 and L = 5, so all we can say
        is that the packets which produced no BCMATCH are a subset of the
        ones the software called too short:

            0 <= isr_entries - bcmatch <= too_short

        The lower bound is -1, not 0. The two counters are incremented at
        different points in one packet's life -- BCMATCH partway through,
        built/slow at the END -- so a packet in flight when the firmware
        snapshots its counters is already counted by one and not yet by
        the other. Exactly one packet can be in that state at a time.

        Below -1 means BCMATCH is genuinely running ahead of the ENDs,
        which is what a stale event surviving a channel hop looks like.
        """
        return -1 <= self.short_pdus <= self.too_short

    @property
    def accounted(self) -> int:
        # clamped is NOT a term here. It tags a subset of built -- those
        # records were emitted, not discarded -- so adding it would
        # double-count every truncated packet.
        #
        # tx IS a term: hw counts every END through PPI, and the radio's
        # own transmissions end too. Leaving it out would charge each
        # SCAN_REQ to 'unaccounted'.
        return self.built + self.slow + self.tx

    @property
    def unaccounted(self) -> int:
        """Packets the hardware saw that no software path explains.

        Should sit at or near zero. The counters are snapshotted inside the
        firmware's interrupt-masked window, so this is not expected to drift
        the way a torn read would.
        """
        return self.hw - self.accounted

    @property
    def clamped_fraction(self) -> float:
        """Share of receptions whose length byte was implausible.

        These are not lost -- they are forwarded with the payload truncated
        and crc_ok clear. On a BLE advertising channel an implausible LENGTH
        almost always means a packet received too weakly to survive its own
        CRC, so expect this to track the bad-CRC rate.
        """
        if self.hw <= 0:
            return 0.0
        return self.clamped / self.hw

    @property
    def dropped(self) -> int:
        """Packets genuinely lost -- the consumer could not keep up, or the
        hardware counted something no software path explains."""
        return self.slow + self.unaccounted


@dataclass(frozen=True)
class UnknownRecord:
    type: int
    payload: bytes


Record = PacketRecord | StatsRecord | UnknownRecord


@dataclass
class ParserStats:
    """Everything the parser throws away gets a number attached."""

    records: int = 0
    packets: int = 0
    stats: int = 0
    unknown: int = 0
    resyncs: int = 0
    skipped_bytes: int = 0

    def as_dict(self) -> dict[str, int]:
        return {
            "records": self.records,
            "packets": self.packets,
            "stats": self.stats,
            "unknown": self.unknown,
            "resyncs": self.resyncs,
            "skipped": self.skipped_bytes,
        }


class RecordParser:
    """Turns an arbitrary byte stream into records, resyncing as needed.

    Bytes that are not part of a record come back from feed() as `text`
    rather than being silently dropped. That matters for two reasons: the
    advertiser build of the firmware emits plain ASCII on the same port, and
    anything discarded during a resync is evidence about what went wrong.
    """

    def __init__(self, *, max_buffer: int = 1 << 16) -> None:
        self._buf = bytearray()
        self._synced = False
        self._max_buffer = max_buffer
        self.stats = ParserStats()

    # ------------------------------------------------------------------ api

    def feed(self, chunk: bytes) -> tuple[list[Record], bytes]:
        """Consume bytes; return (records, non-record bytes)."""
        self._buf.extend(chunk)
        if len(self._buf) > self._max_buffer:
            # A stream that never syncs must not grow without bound. Drop the
            # oldest bytes rather than the newest: the useful data is at the
            # end, and the discarded prefix is reported as text.
            overflow = len(self._buf) - self._max_buffer
            dropped = bytes(self._buf[:overflow])
            del self._buf[:overflow]
            self.stats.skipped_bytes += len(dropped)
            text = bytearray(dropped)
        else:
            text = bytearray()

        records: list[Record] = []

        while True:
            if not self._synced:
                offset, safe = self._scan()
                if offset is None:
                    if safe:
                        text += self._buf[:safe]
                        self.stats.skipped_bytes += safe
                        del self._buf[:safe]
                    break
                if offset:
                    text += self._buf[:offset]
                    self.stats.skipped_bytes += offset
                    del self._buf[:offset]
                self._synced = True

            taken = self._take_record()
            if taken is None:           # need more bytes
                break
            if taken is False:          # header stopped making sense
                self._synced = False
                self.stats.resyncs += 1
                text += self._buf[:1]
                self.stats.skipped_bytes += 1
                del self._buf[:1]
                continue
            records.append(taken)

        return records, bytes(text)

    @property
    def synced(self) -> bool:
        return self._synced

    @property
    def pending(self) -> int:
        return len(self._buf)

    # -------------------------------------------------------------- framing

    def _scan(self) -> tuple[int | None, int]:
        """Find a record boundary.

        Returns (offset, safe_to_discard). offset is None when no candidate
        validated; safe_to_discard is how many leading bytes are known not to
        start a record and can be surfaced as text.
        """
        buf = self._buf
        start = 0
        while True:
            i = buf.find(MAGIC, start)
            if i < 0:
                # Keep one byte: the magic may straddle this chunk and the next.
                return None, max(0, len(buf) - (len(MAGIC) - 1))
            verdict = self._chain_ok(i, SYNC_LINKS)
            if verdict is True:
                return i, 0
            if verdict is None:
                # Undecidable until more data arrives; everything before this
                # candidate is definitely not a record start.
                return None, i
            start = i + 1

    def _chain_ok(self, offset: int, links: int) -> bool | None:
        """Does `links` consecutive records start at offset?

        True  - yes
        False - no
        None  - not enough data to tell yet
        """
        buf = self._buf
        pos = offset
        for _ in range(links):
            if pos + HEADER_LEN > len(buf):
                return None
            if bytes(buf[pos : pos + len(MAGIC)]) != MAGIC:
                return False
            length = buf[pos + 3]
            if length > MAX_PLAUSIBLE_PAYLOAD:
                return False
            if not self._payload_plausible(buf[pos + 2], length):
                return False
            pos += HEADER_LEN + length
        # The last link only has to be *startable*, not complete.
        if pos + len(MAGIC) > len(buf):
            return None
        return bytes(buf[pos : pos + len(MAGIC)]) == MAGIC

    @staticmethod
    def _payload_plausible(msg_type: int, length: int) -> bool:
        """Cheap per-type sanity on the declared length.

        Only applied while hunting for sync. Once synced we trust the stream,
        because a wrong guess there should surface as a resync rather than as
        a silently skipped record.
        """
        if msg_type == MSG_TYPE_PACKET:
            # 7-byte packet header plus at least the PDU's own 2-byte header.
            return PACKET_HEADER.size + 2 <= length <= MAX_PLAUSIBLE_PAYLOAD
        if msg_type == MSG_TYPE_STATS:
            return length == STATS_BODY.size
        return length <= MAX_PLAUSIBLE_PAYLOAD

    def _take_record(self) -> Record | None | bool:
        """Parse one record off the front.

        Record - parsed
        None   - need more bytes
        False  - the header is not a header after all
        """
        buf = self._buf
        if len(buf) < HEADER_LEN:
            return None
        if bytes(buf[: len(MAGIC)]) != MAGIC:
            return False
        msg_type = buf[2]
        length = buf[3]
        if length > MAX_PAYLOAD:
            return False
        total = HEADER_LEN + length
        if len(buf) < total:
            return None

        payload = bytes(buf[HEADER_LEN:total])
        del buf[:total]

        self.stats.records += 1
        if msg_type == MSG_TYPE_PACKET:
            if len(payload) < PACKET_HEADER.size:
                self.stats.unknown += 1
                return UnknownRecord(msg_type, payload)
            (channel, addr_ts, rssi, flags,
             end_ts) = PACKET_HEADER.unpack_from(payload)
            self.stats.packets += 1
            return PacketRecord(
                channel=channel,
                timestamp=addr_ts,
                # The firmware stores RSSISAMPLE raw, which is a magnitude.
                rssi=-rssi,
                crc_ok=bool(flags & FLAG_CRC_OK),
                pdu=payload[PACKET_HEADER.size :],
                end_ts=end_ts,
                clamped=bool(flags & FLAG_CLAMPED),
                bcmatch=bool(flags & FLAG_BCMATCH),
            )
        if msg_type == MSG_TYPE_STATS and len(payload) >= STATS_BODY.size:
            (hw, slow, clamped, built,
             bcmatch, too_short, tx) = STATS_BODY.unpack_from(payload)
            self.stats.stats += 1
            return StatsRecord(hw=hw, slow=slow, clamped=clamped, built=built,
                               bcmatch=bcmatch, too_short=too_short, tx=tx)

        # Unknown type: skipped by length, counted, never a desync. This is
        # what makes today's reader survive tomorrow's firmware.
        self.stats.unknown += 1
        return UnknownRecord(msg_type, payload)
