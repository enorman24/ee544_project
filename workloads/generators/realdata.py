"""Real input data for the `spmv` and `bfs` generators: fetch, verify, parse, select.

The inputs are downloaded by `make workload-fetch` into workloads/data/ (not
committed), each pinned by URL and SHA-256. Generation never downloads: a
missing or modified file stops it with a message. Downloaded files are untrusted,
so the parsers are strict (fixed formats, regular expressions, size limits) and
never evaluate anything.

usage: realdata.py [NAME ...]   download and verify the named datasets (default: all)
"""

import hashlib
import math
import os
from pathlib import Path
import re
import sys
import urllib.request
import zlib

from dgtrace import GenerationError

DATA_DIR = Path(__file__).resolve().parents[1] / "data"
MAX_DOWNLOAD_BYTES = 4 << 20
MAX_TEXT_BYTES = 16 << 20
MAX_LINES = 1_000_000

# west0479 is Harwell-Boeing/chemwest/west0479, also published as SuiteSparse
# HB/west0479 (the same matrix). The SuiteSparse file host answered 403 from the
# lab network, so the original Matrix Market copy is used.
DATASETS = {
    "west0479": {
        "file": "west0479.mtx.gz",
        "url": "https://math.nist.gov/pub/MatrixMarket2/Harwell-Boeing/chemwest/west0479.mtx.gz",
        "sha256": "aa32caf765f8236338e4899ca8434fad56d524020b60a329671223e6c5d68027",
    },
    "ca-GrQc": {
        "file": "ca-GrQc.txt.gz",
        "url": "https://snap.stanford.edu/data/ca-GrQc.txt.gz",
        "sha256": "a254442cdf5d684712578b630c2e0d7543518ab154ef2341cabb607572ce7230",
    },
}


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def fetch(name, directory=DATA_DIR):
    """Download one dataset, check its hash, and move it into place."""
    entry = DATASETS[name]
    # Some hosts refuse urllib's default User-Agent.
    request = urllib.request.Request(entry["url"], headers={"User-Agent": "dgc-workload-fetch"})
    with urllib.request.urlopen(request, timeout=60) as response:
        data = response.read(MAX_DOWNLOAD_BYTES + 1)
    if len(data) > MAX_DOWNLOAD_BYTES:
        raise GenerationError(f"{name}: download exceeds {MAX_DOWNLOAD_BYTES} bytes")
    if sha256(data) != entry["sha256"]:
        raise GenerationError(f"{name}: downloaded SHA-256 {sha256(data)} does not match the "
                              f"pinned {entry['sha256']}; nothing was saved")
    directory.mkdir(parents=True, exist_ok=True)
    target = directory / entry["file"]
    temporary = target.with_name(target.name + ".tmp")
    temporary.write_bytes(data)
    os.replace(temporary, target)


def read_text(name, directory=DATA_DIR):
    """Return (text, input details) of a verified, size-limited decompressed dataset."""
    entry = DATASETS[name]
    path = directory / entry["file"]
    try:
        data = path.read_bytes()
    except OSError:
        raise GenerationError(f"input data {path} is missing; run `make workload-fetch`")
    if sha256(data) != entry["sha256"]:
        raise GenerationError(f"input data {path} has SHA-256 {sha256(data)}, not the pinned "
                              f"{entry['sha256']}; delete it and run `make workload-fetch`")
    inflater = zlib.decompressobj(wbits=31)  # gzip container
    try:
        raw = inflater.decompress(data, MAX_TEXT_BYTES + 1)
    except zlib.error as e:
        raise GenerationError(f"input data {path} is not valid gzip: {e}")
    if len(raw) > MAX_TEXT_BYTES:
        raise GenerationError(f"input data {path} expands past {MAX_TEXT_BYTES} bytes")
    try:
        text = raw.decode("ascii")
    except UnicodeDecodeError:
        raise GenerationError(f"input data {path} is not ASCII")
    return text, {"dataset": name, "file": entry["file"], "url": entry["url"],
                  "sha256": entry["sha256"]}


# -- Matrix Market ------------------------------------------------------------
REAL_NUMBER = re.compile(r"[+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?")


def parse_matrix_market(text):
    """Parse `matrix coordinate real general`; return (rows, cols, {(row, col): value}).

    Indices are converted to 0-based. Duplicates, out-of-range indices, a wrong
    entry count, and non-finite values are errors.
    """
    lines = text.splitlines()
    if len(lines) > MAX_LINES or not lines or lines[0].strip() != "%%MatrixMarket matrix coordinate real general":
        raise GenerationError("matrix: expected a `%%MatrixMarket matrix coordinate real general` file")
    body = [l for l in lines[1:] if l.strip() and not l.startswith("%")]
    size = body[0].split() if body else []
    if len(size) != 3 or not all(re.fullmatch(r"\d{1,7}", t) for t in size):
        raise GenerationError("matrix: bad size line")
    rows, cols, count = map(int, size)
    if len(body) != count + 1:
        raise GenerationError(f"matrix: size line promises {count} entries, found {len(body) - 1}")
    entries = {}
    for line in body[1:]:
        parts = line.split()
        if len(parts) != 3 or not all(re.fullmatch(r"\d{1,7}", t) for t in parts[:2]) \
                or not REAL_NUMBER.fullmatch(parts[2]):
            raise GenerationError(f"matrix: bad entry {line!r}")
        row, col, value = int(parts[0]) - 1, int(parts[1]) - 1, float(parts[2])
        if not (0 <= row < rows and 0 <= col < cols) or not math.isfinite(value):
            raise GenerationError(f"matrix: entry {line!r} out of range or not finite")
        if (row, col) in entries:
            raise GenerationError(f"matrix: duplicate entry at row {row + 1}, column {col + 1}")
        entries[(row, col)] = value
    return rows, cols, entries


def leading_block_csr(rows, cols, entries, size):
    """CSR of the leading size x size block: (row_ptr, col_idx, values), columns ascending."""
    if not 1 <= size <= min(rows, cols):
        raise GenerationError(f"rows must be between 1 and {min(rows, cols)} for this matrix")
    picked = sorted((r, c, v) for (r, c), v in entries.items() if r < size and c < size)
    row_ptr = [0] * (size + 1)
    for r, _, _ in picked:
        row_ptr[r + 1] += 1
    for r in range(size):
        row_ptr[r + 1] += row_ptr[r]
    return row_ptr, [c for _, c, _ in picked], [v for _, _, v in picked]


def load_matrix(name, size, directory=DATA_DIR):
    text, details = read_text(name, directory)
    rows, cols, entries = parse_matrix_market(text)
    csr = leading_block_csr(rows, cols, entries, size)
    details["selection"] = (f"leading {size}x{size} principal block of the {rows}x{cols} matrix "
                            f"({len(entries)} nonzeros); rows and columns keep their order")
    details["nonzeros"] = len(csr[1])
    return csr, details


# -- SNAP edge list -----------------------------------------------------------
def parse_edge_list(text):
    """Parse a SNAP edge list: `#` comments, then `<from>\\t<to>` lines. Returns pairs."""
    lines = text.splitlines()
    if len(lines) > MAX_LINES:
        raise GenerationError("graph: too many lines")
    edges = []
    for line in lines:
        if line.startswith("#"):
            continue
        if not re.fullmatch(r"\d{1,9}\t\d{1,9}", line):
            raise GenerationError(f"graph: bad edge line {line!r}")
        u, v = line.split("\t")
        edges.append((int(u), int(v)))
    return edges


def undirected_adjacency(edges):
    """Return (original ids ascending, adjacency lists of compact ids).

    Edges are made symmetric; self-loops and repeats are dropped. Neighbors are ascending.
    """
    ids = sorted({v for e in edges for v in e})
    compact = {v: i for i, v in enumerate(ids)}
    sets = [set() for _ in ids]
    for u, v in edges:
        if u != v:
            sets[compact[u]].add(compact[v])
            sets[compact[v]].add(compact[u])
    return ids, [sorted(s) for s in sets]


def bfs_prefix_csr(adjacency, size):
    """CSR of the subgraph induced by the first `size` vertices of a BFS, relabeled in BFS order.

    The BFS starts at the highest-degree vertex (ties: lowest id), which becomes
    vertex 0, and visits neighbors in ascending id. The subgraph is connected.
    Returns (row_ptr, col_idx, original ids of the kept vertices).
    """
    if not 1 <= size <= len(adjacency):
        raise GenerationError(f"vertices must be between 1 and {len(adjacency)} for this graph")
    root = max(range(len(adjacency)), key=lambda v: (len(adjacency[v]), -v))
    order, seen, head = [root], {root}, 0
    while head < len(order) and len(order) < size:
        for u in adjacency[order[head]]:
            if u not in seen and len(order) < size:
                seen.add(u)
                order.append(u)
        head += 1
    if len(order) < size:
        raise GenerationError(f"the root's component has only {len(order)} vertices")
    new_id = {v: i for i, v in enumerate(order)}
    row_ptr, col_idx = [0], []
    for v in order:
        col_idx.extend(sorted(new_id[u] for u in adjacency[v] if u in new_id))
        row_ptr.append(len(col_idx))
    return row_ptr, col_idx, order


def load_graph(name, size, directory=DATA_DIR):
    text, details = read_text(name, directory)
    ids, adjacency = undirected_adjacency(parse_edge_list(text))
    row_ptr, col_idx, order = bfs_prefix_csr(adjacency, size)
    details["selection"] = (f"first {size} vertices of a breadth-first search from the "
                            f"highest-degree vertex (original id {ids[order[0]]}; ties lowest id; "
                            f"neighbors ascending), induced subgraph, relabeled in search order; "
                            f"source graph {len(ids)} vertices, symmetrized, no self-loops")
    details["vertices"], details["directed_edges"] = size, len(col_idx)
    return (row_ptr, col_idx), details


if __name__ == "__main__":
    wanted = sys.argv[1:] or sorted(DATASETS)
    unknown = [n for n in wanted if n not in DATASETS]
    if unknown:
        sys.exit(f"realdata: unknown dataset {unknown}; choose from {sorted(DATASETS)}")
    try:
        for dataset in wanted:
            existing = DATA_DIR / DATASETS[dataset]["file"]
            if existing.is_file() and sha256(existing.read_bytes()) == DATASETS[dataset]["sha256"]:
                print(f"{dataset} already in {DATA_DIR}")
                continue
            fetch(dataset)
            print(f"fetched {dataset} into {DATA_DIR}")
    except (GenerationError, OSError) as e:
        sys.exit(f"realdata: {e}")
