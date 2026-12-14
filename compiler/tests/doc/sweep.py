"""Every tracked source through geas doc. A source that checks must document
in both forms, the JSON parse, each form come out the same bytes twice,
and every shape hash, course hash, mangled name, and contract descriptor
the JSON names agree with what geas dump-shape and geas dump-course print
for the same program. A source that does not check must print nothing on
standard output, exit 1, and print the very standard error geas check
prints. JOBS sources run side by side. Usage: sweep.py GEAS ROOT JOBS.
Prints one FAIL line per fault and the count line
"documented faulted matched failures" last.
"""

import json
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

GEAS, ROOT, JOBS = sys.argv[1], sys.argv[2], int(sys.argv[3])

HASH = re.compile(r"^#define GEAS_HASH_(\w+) (0x[0-9a-f]{16})ULL$")
MANGLED = re.compile(r'^#define GEAS_MANGLED_(\w+) "([^"]+)"$')
SHAPE = re.compile(r"^// shape (\w+) v\d+: ")
COURSE = re.compile(r'^\s*Course "(\w+)" \{$')
COURSE_HASH = re.compile(r"^\s*hash: (0x[0-9a-f]{16}),$")


def run(*args):
    return subprocess.run([GEAS, *args], capture_output=True, cwd=ROOT)


def shapes_of(path):
    """The shape hashes and mangled names geas dump-shape prints."""
    hashes, mangled, contract = {}, {}, ""
    for line in run("dump-shape", path).stdout.decode().splitlines():
        if match := SHAPE.match(line):
            contract = match.group(1)
        elif match := HASH.match(line):
            hashes[match.group(1)] = match.group(2)
        elif (match := MANGLED.match(line)) and match.group(1).startswith(contract + "_"):
            mangled[(contract, match.group(1)[len(contract) + 1:])] = match.group(2)
    return hashes, mangled


def courses_of(path):
    """The course hash of every contract geas dump-course prints."""
    found, name = {}, None
    for line in run("dump-course", path).stdout.decode().splitlines():
        if match := COURSE.match(line):
            name = match.group(1)
        elif (match := COURSE_HASH.match(line)) and name:
            found[name], name = match.group(1), None
    return found


def descriptor(name, shape_hash, version):
    return f"__geas_ash_{len(name)}{name}_0_{shape_hash[2:]}_v{version}"


def match_contract(contract, hashes, mangled, courses):
    """The names of one contract that differ from the dumps, and how many agreed."""
    name, host, faults, agreed = contract["name"], contract["host"], [], 0
    wanted = [(f"shape hash of {name}", host["shapeHash"], hashes.get(name)),
              (f"descriptor of {name}", host["descriptor"],
               descriptor(name, hashes.get(name, "0x"), contract["version"]))]
    if contract["course"] is not None:
        wanted.append((f"course hash of {name}", host["courseHash"], courses.get(name)))
    for item in contract["pledges"] + contract["remedies"]:
        wanted.append((f"mangled {name}.{item['name']}", item["mangled"],
                       mangled.get((name, item["name"]))))
    for what, got, want in wanted:
        if got != want:
            faults.append(f"{what}: doc says {got}, the dump says {want}")
        agreed += 1 if got == want else 0
    return faults, agreed


def faulted(path, first):
    """A source that does not check, held to geas check."""
    faults, check = [], run("check", path)
    if check.returncode == 0:
        faults.append("doc failed on a source geas check accepts")
    if first.stdout or first.returncode != 1:
        faults.append(f"a faulted source printed {len(first.stdout)} bytes, exit {first.returncode}")
    if first.stderr != check.stderr:
        faults.append("the faults differ from the ones geas check prints")
    return faults


def sweep(path):
    """(state, faults, agreed) for one source."""
    first = run("doc", "--format", "json", path)
    if first.returncode != 0:
        return "faulted", faulted(path, first), 0
    faults, agreed = [], 0
    if run("doc", "--format", "json", path).stdout != first.stdout:
        faults.append("two JSON runs differ")
    markdown = [run("doc", path) for _ in range(2)]
    if markdown[0].returncode != 0 or not markdown[0].stdout.endswith(b"\n"):
        faults.append("the Markdown form failed")
    if markdown[0].stdout != markdown[1].stdout:
        faults.append("two Markdown runs differ")
    try:
        document = json.loads(first.stdout)
    except ValueError as error:
        return "documented", faults + [f"the JSON does not parse: {error}"], 0
    public = [c for c in document["contracts"] if not c["internal"]]
    if public:
        hashes, mangled = shapes_of(path)
        courses = courses_of(path) if any(c["course"] for c in public) else {}
        for contract in public:
            found, count = match_contract(contract, hashes, mangled, courses)
            faults, agreed = faults + found, agreed + count
    return "documented", faults, agreed


def main():
    tracked = subprocess.run(["git", "-C", ROOT, "ls-files", "*.geas"], capture_output=True,
                             text=True).stdout.split()
    with ThreadPoolExecutor(max_workers=JOBS) as pool:
        results = list(pool.map(sweep, tracked))
    failures = [f"FAIL {path}: {fault}" for path, (_, faults, _) in zip(tracked, results)
                for fault in faults]
    for line in failures:
        print(line)
    documented = sum(1 for state, _, _ in results if state == "documented")
    agreed = sum(count for _, _, count in results)
    print(f"{documented} {len(results) - documented} {agreed} {len(failures)}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
