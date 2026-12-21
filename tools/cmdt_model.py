"""Offline ordinary CMDT model. No transport, reset, trigger or relay execution."""

MODES = ("DCV", "2W_OHM", "4W_OHM")


def descriptors(mode, index):
    """Zero-based U17 range index. Return (raw word, preserved bits)."""
    voltage = mode == "DCV"
    if mode not in MODES or type(index) is not int or not 0 <= index < (5 if voltage else 7):
        raise ValueError("unsupported ordinary route")
    rows = [(0x1200, 0xF8)]
    if voltage:
        divided = index >= 3
        gain = (1, 2, 4, 2, 4)[index]
        pin, route = (11, 2) if divided else (7, 1)
    else:
        decade = (4, 4, 3, 3, 2, 1, 0)[index]
        source, drive = current_pair(decade, 10)
        rows.extend([(source, 0), (drive, 0xC0)])
        gain = (1, 2, 2, 4, 4, 4, 4)[index]
        pin, route = (5, 5) if mode == "4W_OHM" else (7, 13)
    mux, bank = u1_fields(pin)
    rows.extend([(0x1000, 0), (0x1180, 0), (0x1000 | mux, 0),
                 (0x1100 | bank, 0x80), (0x1300 | gain, 0xF8),
                 (0x0A00 | route, 0xC0), (0x0900, 0x80)])
    return tuple(rows)


def configure(mode, index, shadow):
    """The input shadow maps family to low byte. Never mutate caller state."""
    state = dict(shadow)
    words = []
    for raw, mask in descriptors(mode, index):
        family = raw >> 8
        previous = state.get(family)
        if mask and (type(previous) is not int or not 0 <= previous <= 255):
            raise ValueError(f"unknown shadow {family:02X}")
        word = raw | ((previous & mask) if mask else 0)
        state[family] = word & 255
        words.append(word)
    return tuple(words), state


def integration_50hz(profile):
    """Compatibility for the 50 Hz archive."""
    return integration(profile, 50)


def integration(profile, mains_hz):
    """Ordinary A01 subset. 60 Hz derived from ROM, not captured."""
    if type(mains_hz) is not int or mains_hz not in (50, 60):
        raise ValueError("unsupported mains frequency")
    if profile == "ITS0.001":
        scale, count, groups = 0x5000 | (300 - 1), 10, 1
    elif profile in ("ITP1", "ITP5", "ITP10", "ITP100"):
        plc = int(profile[3:])
        scale = 0x3000 | (3_000_000 // (mains_hz * 100) - 1)
        count = min(plc, 10) * 100
        groups = plc // min(plc, 10)
    else:
        raise ValueError("unsupported timing profile")
    code = count - 1
    return (0x2000 | (scale & 255), 0x2100 | (scale >> 8),
            0x2200 | (code & 255), 0x2300 | (code >> 8)), groups


def u1_fields(pin):
    """Individual switch and bank bits, excluding the preserved 11.bit7."""
    if type(pin) is not int or not 1 <= pin <= 12:
        raise ValueError("invalid U1 input")
    one = 1 << (pin - 1)
    bank = 0x40 if pin in (1, 2, 3, 12) else 0x20 if pin in (4, 5, 6, 11) else 0x10
    return one & 255, bank | (one >> 8)


def family08(desired, action):
    """Known desired state only. The final wire word is not this state."""
    if desired not in (0x805, 0x80A, 0x815, 0x81A, 0x825, 0x82A):
        raise ValueError("unknown desired state")
    if action in ("FRONT", "REAR"):
        new = 0x805 if action == "FRONT" else 0x80A
        if new & 15 == desired & 15:
            return new, ()
        return new, (0x800 | (new & 12), new, 0x800 | (new & 3))
    if action not in ("LGU0", "LGU1"):
        raise ValueError("unsupported family08 change")
    pulse = 0x10 if action == "LGU0" else 0x20
    base = 0x800 | (desired & 3)
    new = (desired & ~0x30) | pulse
    return new, () if new == desired else (base | pulse, base)


def secondary_b_us(previous_us, quantum_us, count):
    """Hypothesis for normalized secondary B input, in integer microseconds."""
    if (quantum_us, count) not in ((100, 10), (100, 20), (200, 1000)):
        raise ValueError("outside evaluated transitions")
    if type(previous_us) is not int or previous_us <= 0:
        raise ValueError("unknown previous interval")
    target = max(previous_us, (count + 1) * quantum_us + 30)
    value = (2 * target - quantum_us) // (2 * quantum_us)
    if not 0 <= value <= 65535 or (value + 1) * quantum_us > 15_000_000:
        raise ValueError("out of range")
    return value


def current_pair(decade, multiplier):
    """Only the twelve documented enabled combinations. No interpolation."""
    if type(decade) is not int or decade not in range(5) or type(multiplier) is not int:
        raise ValueError("invalid current selection")
    if multiplier not in ((1, 2, 10, 20) if decade == 4 else (10, 20)):
        raise ValueError("unobserved current multiplier")
    drive = (0x27, 0x26, 0x25, 8, 0x10)[decade]
    return (0x0B01 | decade << 5 | (8 if multiplier >= 10 else 0)
            | (4 if multiplier in (2, 20) else 0)), 0x0C00 | drive


def artifact_words(pin, relay, ladder):
    """Bounded selector fields. Does not plan the rest of the measurement."""
    if type(ladder) is not bool or type(relay) is not int or relay not in range(13, 18):
        raise ValueError("unsupported selector")
    if ladder and (relay, pin) not in ((13, 3), (13, 2), (14, 2), (14, 1), (15, 1), (16, 1)):
        raise ValueError("unverified ladder combination")
    if not ladder and (pin != 7 or relay not in (13, 17)):
        raise ValueError("outside P7 model")
    low, high = u1_fields(pin)
    return 0x1000 | low, 0x1180 | high, 0x0902 | int(ladder) | (1 << (relay - 11))


def source_off(shadow):
    """Switch drive off, retaining 0B, K5 route, artifact and mux commands."""
    return (0x0C00,), {**shadow, 0x0C: 0}


def source_state(shadow):
    """Decode command state only. K5 is deliberately not consulted."""
    drive = shadow.get(0x0C)
    if drive == 0:
        return "OFF", 0
    pair = shadow.get(0x0B), drive
    for d in range(5):
        for factor in ((1, 2, 10, 20) if d == 4 else (10, 20)):
            a, b = current_pair(d, factor)
            if pair == (a & 255, b & 255):
                return f"{a:04X}/{b:04X}", 10**d * factor // 10  # nominal µA
    return "UNKNOWN", None


def u1_controls(low, high):
    """Decode retained low bytes into line labels. No multi-input command generation."""
    if any(type(x) is not int or not 0 <= x <= 255 for x in (low, high)):
        raise ValueError("unknown plane")
    mask = low | ((high & 0x7F) << 8)
    pins = (*range(26, 14, -1), 13, 14, 29)
    return {pin for bit, pin in enumerate(pins) if mask & (1 << bit)}
