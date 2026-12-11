"""The name tokens of a source as geas lex reads them, shared by the
navigation cases and the navigation sweep.
"""

import re
import subprocess

TOKEN = re.compile(r"^\s*(\d+)\.\.(\d+)\s+nl_before=\w+\s+Ident\(")


def name_tokens(geas, root, path, text):
    """Every identifier token of path as (string index, name), its byte
    offsets from geas lex turned into indexes into text."""
    run = subprocess.run([geas, "lex", path], capture_output=True, text=True, cwd=root)
    data = text.encode()
    found = []
    for line in run.stdout.splitlines():
        match = TOKEN.match(line)
        if not match:
            continue
        lo, hi = int(match.group(1)), int(match.group(2))
        index = len(data[:lo].decode(errors="replace"))
        found.append((index, data[lo:hi].decode()))
    return found
