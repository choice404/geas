"""Shards a sweep over worker processes, each running its own server, so
neither the servers nor the clients wait on one interpreter. The sources
go largest first, dealt round robin into four shards a worker, and a
worker that finishes early takes the next shard, so one long file does not
hold the rest back.
"""

import os
from concurrent.futures import ProcessPoolExecutor


def shards_of(sources, root, jobs):
    ordered = sorted(sources, key=lambda path: -os.path.getsize(os.path.join(root, path)))
    count = max(1, min(len(ordered), jobs * 4))
    return [ordered[i::count] for i in range(count)]


def run_sharded(sweep, sources, root, jobs):
    """The results of sweep over every shard, in shard order."""
    with ProcessPoolExecutor(max_workers=jobs) as pool:
        return list(pool.map(sweep, shards_of(sources, root, jobs)))
