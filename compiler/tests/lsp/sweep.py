"""Every tracked source geas parse accepts, opened in geas lsp one at a time,
must publish as many diagnostics, over every URI its check reaches, as
geas check prints faults for it. JOBS servers run side by side over
their own share of the files. Usage: sweep.py GEAS ROOT JOBS. Prints one
FAIL line per file that differs and a count line last.
"""

import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

from lspclient import Client, published
from faults import check_faults

GEAS, ROOT, JOBS = sys.argv[1], sys.argv[2], int(sys.argv[3])


def parses(path):
    run = subprocess.run([GEAS, "parse", path], capture_output=True, cwd=ROOT)
    return run.returncode == 0


def sweep(paths):
    """Opens each path and counts what it publishes, then closes it."""
    lines = []
    faulted = 0
    client = Client(GEAS, cwd=ROOT)
    client.initialize()
    for path in paths:
        full = os.path.join(ROOT, path)
        uri = client.open(full)
        found = published(client.barrier())
        count = sum(len(diagnostics) for diagnostics in found.values())
        want = len(check_faults(GEAS, ROOT, full))
        faulted += 1 if want else 0
        if count != want:
            lines.append(f"FAIL {path}: {count} diagnostics, geas check printed {want}")
        client.close_document(uri)
        client.barrier()
    if client.stop() != 0:
        lines.append("FAIL sweep: a server did not exit cleanly")
    return lines, faulted


def main():
    tracked = subprocess.run(["git", "-C", ROOT, "ls-files", "*.geas"], capture_output=True,
                             text=True).stdout.split()
    with ThreadPoolExecutor(max_workers=JOBS) as pool:
        sources = [path for path, ok in zip(tracked, pool.map(parses, tracked)) if ok]
        shares = [sources[i::JOBS] for i in range(JOBS)]
        results = list(pool.map(sweep, shares))
    failures = [line for lines, _ in results for line in lines]
    for line in failures:
        print(line)
    faulted = sum(count for _, count in results)
    print(f"{len(sources)} {faulted} {len(failures)}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
