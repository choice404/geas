"""Holds the editor syntax files to the words geas dump-keywords prints

Every hard keyword the lexer reads must be a keyword in syntax/geas.vim and
in the keywords rule of the TextMate grammar, neither may hold a keyword the
compiler does not read, and every builtin word in the later sections must
appear in both files. Prints the counts on success, every miss on failure

Usage: vocabulary.py DUMP VIM_SYNTAX TM_GRAMMAR
"""
import json
import re
import sys

WORD = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
# Vim syntax groups whose words are not language words
VIM_SKIPPED_GROUPS = {"geasTodo"}


def read_dump(path):
    hard, sections, current = [], {}, None
    with open(path, encoding="utf-8") as handle:
        for line in handle.read().splitlines():
            if line.startswith("# "):
                current = line[2:]
                sections[current] = []
            elif current is None:
                hard.append(line)
            else:
                sections[current].append(line)
    return hard, sections


def vim_keywords(text):
    words = set()
    for line in text.splitlines():
        parts = line.split()
        if len(parts) < 3 or parts[0] not in ("syntax", "syn") or parts[1] != "keyword":
            continue
        if parts[2] in VIM_SKIPPED_GROUPS:
            continue
        words.update(word for word in parts[3:] if not word.startswith(("contained", "nextgroup")))
    return words


def tm_keywords(grammar):
    words = set()
    for pattern in grammar["repository"]["keywords"]["patterns"]:
        source = re.sub(r"\\[A-Za-z]|\(\?:", " ", pattern["match"])
        words.update(WORD.findall(source))
    return words


def compare(name, found, hard, known, errors):
    for word in sorted(set(hard) - found):
        errors.append(f"{name}: the lexer keyword '{word}' is not a keyword here")
    for word in sorted(found - known):
        errors.append(f"{name}: '{word}' is a keyword here but the compiler reads no such word")


def strings_of(node):
    if isinstance(node, str):
        return [node]
    if isinstance(node, dict):
        node = list(node.values())
    if isinstance(node, list):
        return [text for item in node for text in strings_of(item)]
    return []


def mentions(name, text, sections, errors):
    # A regex escape such as \b or \h is not part of the word after it
    present = set(WORD.findall(re.sub(r"\\[A-Za-z]", " ", text)))
    for section, words in sections.items():
        for word in words:
            if word not in present:
                errors.append(f"{name}: the {section} word '{word}' is missing")


def main():
    dump, vim_path, tm_path = sys.argv[1:4]
    hard, sections = read_dump(dump)
    known = set(hard).union(*sections.values())
    with open(vim_path, encoding="utf-8") as handle:
        vim_text = handle.read()
    with open(tm_path, encoding="utf-8") as handle:
        tm_text = handle.read()
    errors = []
    compare("syntax/geas.vim", vim_keywords(vim_text), hard, known, errors)
    compare("geas.tmLanguage.json", tm_keywords(json.loads(tm_text)), hard, known, errors)
    mentions("syntax/geas.vim", vim_text, sections, errors)
    tm_strings = "\n".join(strings_of(json.loads(tm_text)))
    mentions("geas.tmLanguage.json", tm_strings, sections, errors)
    for error in errors:
        print(f"FAIL {error}")
    builtins = sum(len(words) for words in sections.values())
    print(f"{len(hard)} {builtins}")
    sys.exit(1 if errors else 0)


if __name__ == "__main__":
    main()
