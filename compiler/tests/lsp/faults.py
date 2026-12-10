"""What geas check prints for a file, read back as faults, and the
character a scalar column is in a position encoding, shared by the
protocol cases and the sweep.
"""

import subprocess


def check_faults(geas, root, path):
    """Every fault geas check prints for path, as (path, line, column, message),
    line and column None for a fault printed with no location."""
    run = subprocess.run([geas, "check", path], capture_output=True, text=True, cwd=root)
    faults = []
    for line in run.stderr.splitlines():
        head, sep, message = line.partition(": error: ")
        where = head.rsplit(": ", 1)
        if sep and len(where) == 2 and where[1].count(":") == 1:
            number, column = where[1].split(":")
            if number.isdigit() and column.isdigit():
                faults.append((where[0], int(number), int(column), message))
                continue
        if line.startswith("geas: "):
            faults.append((path, None, None, line))
    return faults


def character(text, line, column, encoding):
    """The character a 1 based line and scalar column is in the encoding."""
    lines = text.split("\n")
    prefix = lines[line - 1][:column - 1] if line - 1 < len(lines) else ""
    if encoding == "utf-8":
        return len(prefix.encode())
    return sum(2 if ord(c) > 0xFFFF else 1 for c in prefix)
