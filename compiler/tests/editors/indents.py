"""Holds the indents gg=G gave the fmt golden inputs to their goldens

The goldens are the text geas fmt makes of each input, so where fmt only
moved indents, spaces, and blank lines, every line that is not blank must
carry the same indent in both. An input fmt folded has lines the reindented
text does not, and is counted apart. Each line of NAMES reads "INPUT GOLDEN",
the reindented input beside it as INPUT.vim. Prints the held and folded
counts, and every input whose indents differ

Usage: indents.py NAMES
"""
import sys


def indents(path):
    with open(path, encoding="utf-8") as handle:
        lines = [line for line in handle.read().split("\n") if line.strip()]
    return [len(line) - len(line.lstrip(" ")) for line in lines]


def main():
    held, folded, failed = 0, 0, 0
    with open(sys.argv[1], encoding="utf-8") as handle:
        entries = [line.split(" ") for line in handle.read().splitlines()]
    for source, golden in entries:
        got, want = indents(source + ".vim"), indents(golden)
        if len(got) != len(want):
            folded += 1
        elif got == want:
            held += 1
        else:
            failed += 1
            print(f"FAIL {source}: gg=G gives other indents than geas fmt")
    print(f"{held} {folded}")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
