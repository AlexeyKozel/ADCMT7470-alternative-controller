"""Generate the native S9 vocabulary using the project's exact SCPI aliases."""
import re

from .scpi_parser import INDEX, canonical
from .scpi_spec import SPEC


def native_headers():
    cfg = SPEC["s9"]
    supported = set(cfg["supported"])
    rejected = set(cfg["rejected"])
    if supported & rejected:
        raise ValueError("Conflicting S9 command status")
    keys = {}
    for alias, (command, arity) in cfg["extra"].items():
        if alias in INDEX or arity not in (0, 1, 2) or not command:
            raise ValueError(alias)
        keys[alias] = (command, arity)
    seen = set()
    for alias, row in INDEX.items():
        name = canonical(row["header"])
        if name in supported:
            seen.add(name)
            arg = row["argument"]
            keys[alias] = (name, 0 if arg == "-" else 2 if arg.startswith("[") else 1)
        elif name in rejected:
            seen.add(name)
            keys[alias] = ("", 2)
    if seen != supported | rejected:
        raise ValueError((supported | rejected) - seen)
    for alias, (command, arity) in cfg["bindings"].items():
        if alias not in INDEX or alias in keys or arity not in (0, 1, 2) or not command:
            raise ValueError(alias)
        keys[alias] = (command, arity)
    for alias, (command, arity) in keys.items():
        if not all(re.fullmatch(r"\*?[A-Z0-9]+(?::[A-Z0-9]+)*\??", token)
                   for token in (alias, command or alias)) or type(arity) is not int:
            raise ValueError(alias)
    return keys


def generate():
    keys = native_headers()
    for alias, (name, param) in sorted(keys.items()):
        yield f'    {{"{alias}","{name}",{param}}},'


if __name__ == "__main__":
    print("\n".join(generate()))
