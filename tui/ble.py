"""Decoding for BLE advertising PDUs.

Separate from protocol.py on purpose: that module owns the transport (how
records are framed on the wire), this one owns what the bytes inside a
record mean. The firmware has the same split -- app.h describes the frame,
and nothing in it knows what an AD structure is.

Everything here is best-effort and bounds-checked. The input is attacker-
controllable radio traffic, so a malformed advertisement must produce a
partial decode, never an exception.
"""

from __future__ import annotations

from dataclasses import dataclass, field

# ---------------------------------------------------------------- PDU types

ADV_IND = 0x0
ADV_DIRECT_IND = 0x1
ADV_NONCONN_IND = 0x2
SCAN_REQ = 0x3
SCAN_RSP = 0x4
CONNECT_IND = 0x5
ADV_SCAN_IND = 0x6
ADV_EXT_IND = 0x7

PDU_TYPE_NAMES = {
    ADV_IND: "ADV_IND",
    ADV_DIRECT_IND: "ADV_DIRECT_IND",
    ADV_NONCONN_IND: "ADV_NONCONN_IND",
    SCAN_REQ: "SCAN_REQ",
    SCAN_RSP: "SCAN_RSP",
    CONNECT_IND: "CONNECT_IND",
    ADV_SCAN_IND: "ADV_SCAN_IND",
    ADV_EXT_IND: "ADV_EXT_IND",
}

# PDUs whose payload is AdvA followed by AD structures.
_ADVA_THEN_AD = {ADV_IND, ADV_NONCONN_IND, ADV_SCAN_IND, SCAN_RSP}

# ------------------------------------------------------------- AD structures

AD_FLAGS = 0x01
AD_UUID16_INCOMPLETE = 0x02
AD_UUID16_COMPLETE = 0x03
AD_UUID32_INCOMPLETE = 0x04
AD_UUID32_COMPLETE = 0x05
AD_UUID128_INCOMPLETE = 0x06
AD_UUID128_COMPLETE = 0x07
AD_NAME_SHORT = 0x08
AD_NAME_COMPLETE = 0x09
AD_TX_POWER = 0x0A
AD_SOLICIT16 = 0x14
AD_SERVICE_DATA16 = 0x16
AD_APPEARANCE = 0x19
AD_ADV_INTERVAL = 0x1A
AD_LE_DEVICE_ADDRESS = 0x1B
AD_SERVICE_DATA32 = 0x20
AD_SERVICE_DATA128 = 0x21
AD_URI = 0x24
AD_MANUFACTURER = 0xFF

AD_TYPE_NAMES = {
    AD_FLAGS: "Flags",
    AD_UUID16_INCOMPLETE: "UUID16?",
    AD_UUID16_COMPLETE: "UUID16",
    AD_UUID32_INCOMPLETE: "UUID32?",
    AD_UUID32_COMPLETE: "UUID32",
    AD_UUID128_INCOMPLETE: "UUID128?",
    AD_UUID128_COMPLETE: "UUID128",
    AD_NAME_SHORT: "Name?",
    AD_NAME_COMPLETE: "Name",
    AD_TX_POWER: "TxPower",
    AD_SOLICIT16: "Solicit16",
    AD_SERVICE_DATA16: "SvcData",
    AD_APPEARANCE: "Appearance",
    AD_ADV_INTERVAL: "AdvInterval",
    AD_LE_DEVICE_ADDRESS: "DeviceAddr",
    AD_SERVICE_DATA32: "SvcData32",
    AD_SERVICE_DATA128: "SvcData128",
    AD_URI: "URI",
    AD_MANUFACTURER: "MfgData",
}

FLAG_BITS = [
    (0x01, "LimitedDisc"),
    (0x02, "GeneralDisc"),
    (0x04, "NoBREDR"),
    (0x08, "LE+BREDR-Ctrl"),
    (0x10, "LE+BREDR-Host"),
]

# A deliberately short table of the assignments you actually meet in a room.
# Anything missing prints as hex, which is honest and still greppable.
COMPANY_IDS = {
    0x0002: "Intel",
    0x0006: "Microsoft",
    0x000F: "Broadcom",
    0x001D: "Qualcomm",
    0x004C: "Apple",
    0x0059: "Nordic Semi",
    0x0075: "Samsung",
    0x0087: "Garmin",
    0x00E0: "Google",
    0x0157: "Huawei",
    0x0171: "Amazon",
    0x038F: "Xiaomi",
    0x05A7: "Sonos",
}

UUID16_NAMES = {
    0x1800: "Generic Access",
    0x1801: "Generic Attribute",
    0x180A: "Device Info",
    0x180D: "Heart Rate",
    0x180F: "Battery",
    0xFD6F: "Exposure Notification",
    0xFE07: "Microsoft",
    0xFE2C: "Google Fast Pair",
    0xFE9F: "Google",
    0xFEAA: "Eddystone",
    0xFEED: "Tile",
}


def company_name(cid: int) -> str:
    return COMPANY_IDS.get(cid, f"0x{cid:04X}")


def uuid16_name(uuid: int) -> str:
    return UUID16_NAMES.get(uuid, f"0x{uuid:04X}")


# ------------------------------------------------------------------ addresses


def format_address(raw: bytes) -> str:
    """BLE addresses go out least-significant byte first."""
    if len(raw) != 6:
        return raw.hex(":").upper() or "??"
    return ":".join(f"{b:02X}" for b in reversed(raw))


def address_kind(raw: bytes, tx_add: int) -> str:
    """Public, or which flavour of random.

    The top two bits of the most significant address byte distinguish the
    random sub-types; a resolvable private address is the one that rotates,
    which is why the same physical device keeps appearing as a new entry.
    """
    if not tx_add:
        return "public"
    if len(raw) != 6:
        return "random"
    top = raw[5] >> 6
    return {0b11: "static", 0b01: "resolvable", 0b00: "non-resolv"}.get(top, "random")


# --------------------------------------------------------------------- types


@dataclass(frozen=True)
class AdStructure:
    type: int
    data: bytes

    @property
    def name(self) -> str:
        return AD_TYPE_NAMES.get(self.type, f"AD:0x{self.type:02X}")

    def describe(self) -> str:
        t, d = self.type, self.data
        if t == AD_FLAGS and d:
            set_bits = [n for bit, n in FLAG_BITS if d[0] & bit]
            return "Flags(" + ("|".join(set_bits) or f"0x{d[0]:02X}") + ")"
        if t in (AD_NAME_COMPLETE, AD_NAME_SHORT):
            text = d.decode("utf-8", errors="replace")
            return f'Name("{text}")' if t == AD_NAME_COMPLETE else f'Name?("{text}")'
        if t == AD_TX_POWER and d:
            return f"TxPower({int.from_bytes(d[:1], 'little', signed=True):+d}dBm)"
        if t in (AD_UUID16_COMPLETE, AD_UUID16_INCOMPLETE, AD_SOLICIT16):
            uuids = [
                uuid16_name(int.from_bytes(d[i : i + 2], "little"))
                for i in range(0, len(d) - 1, 2)
            ]
            return f"{self.name}({', '.join(uuids)})"
        if t == AD_SERVICE_DATA16 and len(d) >= 2:
            uuid = int.from_bytes(d[:2], "little")
            return f"SvcData({uuid16_name(uuid)}, {len(d) - 2}B)"
        if t == AD_MANUFACTURER and len(d) >= 2:
            cid = int.from_bytes(d[:2], "little")
            return f"Mfg({company_name(cid)}, {len(d) - 2}B)"
        if t == AD_APPEARANCE and len(d) >= 2:
            return f"Appearance(0x{int.from_bytes(d[:2], 'little'):04X})"
        if t == AD_ADV_INTERVAL and len(d) >= 2:
            # Units of 0.625 ms.
            return f"AdvInterval({int.from_bytes(d[:2], 'little') * 0.625:.0f}ms)"
        if not d:
            return self.name
        return f"{self.name}({d.hex()})"


@dataclass
class AdvPdu:
    pdu_type: int
    tx_add: int
    rx_add: int
    ch_sel: int
    length: int
    adv_a: bytes | None = None
    target_a: bytes | None = None
    init_a: bytes | None = None
    ad: list[AdStructure] = field(default_factory=list)
    extra: bytes = b""
    truncated: bool = False

    # --------------------------------------------------------------- helpers

    @property
    def type_name(self) -> str:
        return PDU_TYPE_NAMES.get(self.pdu_type, f"TYPE_{self.pdu_type:X}")

    @property
    def address(self) -> str | None:
        raw = self.adv_a if self.adv_a is not None else self.init_a
        return format_address(raw) if raw else None

    @property
    def address_kind(self) -> str:
        raw = self.adv_a if self.adv_a is not None else self.init_a
        return address_kind(raw, self.tx_add) if raw else "?"

    def name(self) -> str | None:
        for s in self.ad:
            if s.type == AD_NAME_COMPLETE:
                return s.data.decode("utf-8", errors="replace")
        for s in self.ad:
            if s.type == AD_NAME_SHORT:
                return s.data.decode("utf-8", errors="replace")
        return None

    def vendor(self) -> str | None:
        """Best guess at who made this, from manufacturer data or a service UUID."""
        for s in self.ad:
            if s.type == AD_MANUFACTURER and len(s.data) >= 2:
                return company_name(int.from_bytes(s.data[:2], "little"))
        for s in self.ad:
            if s.type in (AD_UUID16_COMPLETE, AD_UUID16_INCOMPLETE, AD_SERVICE_DATA16):
                if len(s.data) >= 2:
                    return uuid16_name(int.from_bytes(s.data[:2], "little"))
        return None

    def tx_power(self) -> int | None:
        for s in self.ad:
            if s.type == AD_TX_POWER and s.data:
                return int.from_bytes(s.data[:1], "little", signed=True)
        return None

    def summary(self) -> str:
        parts = [s.describe() for s in self.ad]
        if self.truncated:
            parts.append("…truncated")
        return " ".join(parts)


# -------------------------------------------------------------------- parsing


def parse_ad_structures(data: bytes) -> tuple[list[AdStructure], bool]:
    """Walk the length-type-value chain.

    Returns (structures, truncated). A zero length is the defined end marker
    when an advertiser pads with zeros, and anything that runs off the end is
    reported rather than raising -- this is hostile input.
    """
    out: list[AdStructure] = []
    i = 0
    truncated = False
    while i < len(data):
        length = data[i]
        if length == 0:
            break  # padding; the rest is zeros by convention
        if i + 1 + length > len(data):
            truncated = True
            break
        out.append(AdStructure(type=data[i + 1], data=data[i + 2 : i + 1 + length]))
        i += 1 + length
    return out, truncated


def parse_pdu(pdu: bytes) -> AdvPdu | None:
    """Decode an advertising-channel PDU, header included.

    pdu[0] is the 8-bit header the radio delivers as S0, pdu[1] is LENGTH,
    and the rest is the payload.
    """
    if len(pdu) < 2:
        return None

    header = pdu[0]
    out = AdvPdu(
        pdu_type=header & 0x0F,
        ch_sel=(header >> 5) & 1,
        tx_add=(header >> 6) & 1,
        rx_add=(header >> 7) & 1,
        length=pdu[1],
    )

    body = pdu[2:]
    # The firmware clamps what it copies, so LENGTH can legitimately exceed
    # what we hold. Decode what is here and say so.
    if out.length > len(body):
        out.truncated = True
    body = body[: out.length]

    t = out.pdu_type
    if t in _ADVA_THEN_AD:
        if len(body) >= 6:
            out.adv_a = body[:6]
            out.ad, ad_trunc = parse_ad_structures(body[6:])
            out.truncated = out.truncated or ad_trunc
        else:
            out.truncated = True
    elif t == ADV_DIRECT_IND:
        if len(body) >= 12:
            out.adv_a, out.target_a = body[:6], body[6:12]
        else:
            out.truncated = True
    elif t == SCAN_REQ:
        if len(body) >= 12:
            out.init_a, out.adv_a = body[:6], body[6:12]
        else:
            out.truncated = True
    elif t == CONNECT_IND:
        if len(body) >= 12:
            out.init_a, out.adv_a = body[:6], body[6:12]
            out.extra = body[12:]
        else:
            out.truncated = True
    else:
        out.extra = body

    return out
