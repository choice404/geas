"""Strips the indent off every line of a Geas source that does not open
inside a block comment, the input the vim indent check reindents. Each line
of NAMES reads "NUMBER PATH", and the stripped PATH is written to
OUTDIR/NUMBER.geas

Usage: strip_indent.py NAMES OUTDIR
"""
import re
import sys

TOKEN = re.compile(r'"(?:[^"\\]|\\.)*"?|\'(?:\\u\{[^}]*\}|\\.|[^\'\\])\'?|//|/\*|\*/|.', re.S)


def strip(text):
    lines = []
    in_comment = False
    for line in text.split("\n"):
        lines.append(line if in_comment else line.lstrip(" \t"))
        in_comment = comment_open_after(line, in_comment)
    return "\n".join(lines)


def comment_open_after(line, in_comment):
    for token in TOKEN.findall(line):
        if in_comment:
            in_comment = token != "*/"
        elif token == "//":
            return False
        elif token == "/*":
            in_comment = True
    return in_comment


def main():
    names, outdir = sys.argv[1], sys.argv[2]
    with open(names, encoding="utf-8") as handle:
        entries = [line.split(" ", 1) for line in handle.read().splitlines()]
    for number, path in entries:
        with open(path, encoding="utf-8") as handle:
            text = handle.read()
        with open(f"{outdir}/{number}.geas", "w", encoding="utf-8") as handle:
            handle.write(strip(text))


if __name__ == "__main__":
    main()
