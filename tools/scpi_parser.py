"""SCPI 7470 program messages. No device side effects or transport dependencies."""
from dataclasses import dataclass
from decimal import Decimal
import re

from .scpi_spec import catalogue


class Error(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


def require(condition, code=-221, message="Settings conflict"):
    if not condition:
        raise Error(code, message)


@dataclass(frozen=True)
class Unit:
    name: str
    args: tuple


def canonical(pattern):
    return re.sub(r"\[[^]]+\]|[a-z]", "", pattern)


ROWS, INDEX = catalogue()


def resolve(header):
    row = INDEX.get(header.upper())
    require(row, -113, "Undefined header")
    return canonical(row["header"])


def split(text, delimiter):
    start = i = 0
    quote = None
    while i < len(text):
        c = text[i]
        if quote:
            if c == quote:
                if text[i+1:i+2] == quote:
                    i += 1
                else:
                    quote = None
        elif c in "\"'":
            quote = c
        elif c == delimiter:
            yield text[start:i].strip(" \t")
            start = i + 1
        i += 1
    require(not quote, -102, "Unterminated string")
    yield text[start:].strip(" \t")


def string(arg):
    require(len(arg) >= 2 and arg[0] in "\"'" and arg[-1] == arg[0], -104, "String expected")
    q = arg[0]
    require(q not in arg[1:-1].replace(q*2, ""), -102, "Invalid quote")
    return arg[1:-1].replace(q*2, q)


def parse(message):
    """Lazy execution preserves preceding successful units on a later error."""
    if isinstance(message, bytes):
        message = message.decode("ascii", "replace")
    if message.endswith("\n"):
        message = message[:-1].removesuffix("\r")
    require(len(message) <= 4096, -363, "Input buffer overrun")
    require(re.fullmatch(r"[ -~\t]*", message), -102, "Invalid character")
    parent = ""
    for i, part in enumerate(split(message, ";")):
        require(i < 64, -363, "Too many units")
        require(part, -102, "Empty command")
        fields = part.split(None, 1)
        header = fields[0].upper()
        if not header.startswith("*"):
            if header.startswith(":"):
                header = header[1:]
                require(not header.startswith("*"), -102, "Invalid root")
            else:
                header = parent + header
            parent = header[:header.rfind(":")+1]
        name = resolve(header)
        spec = INDEX[header]["argument"]
        args = tuple(split(fields[1], ",")) if len(fields) == 2 else ()
        require(not args or spec != "-", -108, "Parameter not allowed")
        require((args or spec == "-" or spec.startswith("[")) and all(args),
                -109, "Missing parameter")
        for arg in args:
            if '"' in arg or "'" in arg:
                string(arg)
        yield Unit(name, args)


def choice(value, options):
    for word in options.split():
        if value.upper() in (canonical(word), word.upper()):
            return canonical(word)
    raise Error(-224, "Illegal parameter value")


def boolean(value):
    return choice(value, "ON OFF 1 0") in ("ON", "1")


def integer(value, low, high):
    require(re.fullmatch(r"[+-]?[0-9]+", value), -104, "Integer expected")
    number = int(value)
    require(low <= number <= high, -222, "Data out of range")
    return number


def number(value, suffix=""):
    m = re.fullmatch(r"([+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:E[+-]?\d+)?)([A-Z]*)", value.upper())
    require(m, -104, "Numeric data expected")
    powers = {"": 0, "P": -12, "N": -9, "U": -6, "M": -3, "K": 3, "MA": 6}
    unit = m[2]
    if unit:
        require(suffix and unit.endswith(suffix) and unit[:-len(suffix)] in powers,
                -138, "Suffix not allowed")
    try:
        x = Decimal(m[1])
        require(-300 <= x.adjusted() <= 300, -222, "Data out of range")
        return x.scaleb(powers[unit[:-len(suffix)] if unit else ""])
    except ArithmeticError:
        raise Error(-222, "Data out of range") from None
