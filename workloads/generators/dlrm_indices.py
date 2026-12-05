"""Real embedding-table lookups from Meta's dlrm_datasets for `embed_zipf`: convert and read.

The source is `fbgemm_t856_bs65536.pt.gz` from github.com/facebookresearch/dlrm_datasets
(856 tables, one batch of 65,536 samples; indices, offsets and lengths as PyTorch
tensors). It is used for research only, under the repository's MIT license, and neither
it nor anything converted from it is redistributed: both stay in workloads/data/
(ignored by git) or outside the repository.

The file needs `torch` to load, which this repository does not depend on. A one-time step
in a separate environment saves the three tensors unchanged as .npy files (README, "Real
DLRM indices"); `convert` then keeps the TABLES tables with the most lookups over the whole
batch (ties: lower table number), most lookups first, and the first SAMPLES samples of
each, and writes them as gzip text. Generation reads only that file, pinned by SHA-256;
the parser is strict because the input is downloaded data.

usage: dlrm_indices.py NPY_DIR   write workloads/data/DATA_FILE from indices.npy,
                                 offsets.npy and lengths.npy in NPY_DIR
"""

import gzip
import hashlib
import os
from pathlib import Path
import re
import sys
import zlib

from dgtrace import GenerationError

DATA_DIR = Path(__file__).resolve().parents[1] / "data"
SOURCE = {
    "file": "fbgemm_t856_bs65536.pt.gz",
    "url": "https://github.com/facebookresearch/dlrm_datasets/blob/main/embedding_bag/2021/"
           "fbgemm_t856_bs65536.pt.gz",
    "sha256": "1d4d3ca295fade795cbf973d9b29e721b7c76a2130684582d9f4ab579c95e772",
}
DATA_FILE = "dlrm-t856-top8.txt.gz"
DATA_SHA256 = "c3c8a1d2bbd8f6f03d6cfb1de12a9fa69585fca8957baa67384ace14c534a86a"
TABLES = 8
SAMPLES = 1024
FORMAT = "dlrm-indices 1"
MAX_TEXT_BYTES = 64 << 20
INDEX_LINE = re.compile(r"(\d{1,10}( \d{1,10})*)?")
TABLE_LINE = re.compile(r"table (\d{1,4}) lookups_all (\d{1,12}) lookups_kept (\d{1,12})")


def convert(npy_dir, out_path):
    """Write the selected tables and samples as gzip text; return its SHA-256."""
    import numpy as np  # only the conversion needs numpy

    load = lambda name: np.load(Path(npy_dir) / f"{name}.npy", mmap_mode="r", allow_pickle=False)
    indices, offsets, lengths = load("indices"), load("offsets"), load("lengths")
    tables, batch = lengths.shape
    if offsets.shape != (tables * batch + 1,) or int(offsets[-1]) != indices.shape[0]:
        raise GenerationError("offsets do not match lengths and indices")
    totals = lengths.sum(axis=1, dtype=np.int64)
    chosen = sorted(range(tables), key=lambda t: (-int(totals[t]), t))[:TABLES]
    lines = [FORMAT, f"source {SOURCE['file']} {SOURCE['sha256']}",
             f"samples {SAMPLES} of {batch}",
             f"tables {TABLES} of {tables}, most lookups over all samples first "
             f"(ties: lower table number)"]
    for t in chosen:
        first, last = int(offsets[t * batch]), int(offsets[t * batch + SAMPLES])
        values = np.asarray(indices[first:last])
        # The file stores indices as float32, exact only below 2^24.
        whole = values.astype(np.int64)
        if (whole != values).any() or (whole < 0).any() or (whole >= 1 << 24).any():
            raise GenerationError(f"table {t}: an index is negative, not a whole number, "
                                  "or too large for float32 to hold exactly")
        lines.append(f"table {t} lookups_all {int(totals[t])} lookups_kept {last - first}")
        row_starts = offsets[t * batch:t * batch + SAMPLES + 1] - first
        for s in range(SAMPLES):
            lines.append(" ".join(map(str, whole[row_starts[s]:row_starts[s + 1]].tolist())))
    data = gzip.compress(("\n".join(lines) + "\n").encode("ascii"), mtime=0)
    temporary = Path(str(out_path) + ".tmp")
    temporary.write_bytes(data)
    os.replace(temporary, out_path)
    return hashlib.sha256(data).hexdigest()


def parse(text):
    """Return [(table number, [[index, ...] per sample])] in file order."""
    lines = text.split("\n")
    if lines[-1] != "":
        raise GenerationError("dlrm indices: missing final newline")
    lines.pop()
    header = re.fullmatch(r"samples (\d{1,6}) of (\d{1,6})", lines[2] if len(lines) > 3 else "")
    if lines[:2] != [FORMAT, f"source {SOURCE['file']} {SOURCE['sha256']}"] or not header \
            or not re.fullmatch(r"tables (\d{1,3}) of \d{1,4}, .*", lines[3]):
        raise GenerationError("dlrm indices: bad header")
    samples, count = int(header.group(1)), int(lines[3].split()[1])
    if len(lines) != 4 + count * (samples + 1):
        raise GenerationError("dlrm indices: wrong number of lines")
    tables = []
    for k in range(count):
        at = 4 + k * (samples + 1)
        head = TABLE_LINE.fullmatch(lines[at])
        if not head:
            raise GenerationError(f"dlrm indices: bad table line {lines[at][:80]!r}")
        rows = []
        for line in lines[at + 1:at + 1 + samples]:
            if not INDEX_LINE.fullmatch(line):
                raise GenerationError(f"dlrm indices: bad index line {line[:80]!r}")
            rows.append([int(v) for v in line.split()])
        if sum(map(len, rows)) != int(head.group(3)):
            raise GenerationError(f"dlrm indices: table {head.group(1)} count mismatch")
        tables.append((int(head.group(1)), rows))
    return tables


def lookups(tables, count, directory=None):
    """The first `count` lookups of the first `tables` tables in sample order (sample s:
    the first table's lookups, then the second's, ...), as (table position, index), and
    the input details for the manifest. `directory` defaults to DATA_DIR."""
    path = (directory or DATA_DIR) / DATA_FILE
    try:
        data = path.read_bytes()
    except OSError:
        raise GenerationError(f"input data {path} is missing; see workloads/generators/"
                              "README.md, Real DLRM indices")
    digest = hashlib.sha256(data).hexdigest()
    if digest != DATA_SHA256:
        raise GenerationError(f"input data {path} has SHA-256 {digest}, not the pinned "
                              f"{DATA_SHA256}")
    try:
        raw = zlib.decompressobj(wbits=31).decompress(data, MAX_TEXT_BYTES + 1)
    except zlib.error as e:
        raise GenerationError(f"input data {path} is not valid gzip: {e}")
    if len(raw) > MAX_TEXT_BYTES:
        raise GenerationError(f"input data {path} expands past {MAX_TEXT_BYTES} bytes")
    try:
        parsed = parse(raw.decode("ascii"))
    except UnicodeDecodeError:
        raise GenerationError(f"input data {path} is not ASCII")
    if not 1 <= tables <= len(parsed):
        raise GenerationError(f"dlrm_tables must be between 1 and {len(parsed)}")
    used = parsed[:tables]
    stream = []
    for s in range(len(used[0][1])):
        for position, (_, rows) in enumerate(used):
            stream.extend((position, index) for index in rows[s])
        if len(stream) >= count:
            break
    if len(stream) < count:
        raise GenerationError(f"the first {tables} tables hold only {len(stream)} lookups, "
                              f"{count} needed")
    stream = stream[:count]
    details = {"dataset": "dlrm_datasets", "file": SOURCE["file"], "url": SOURCE["url"],
               "sha256": SOURCE["sha256"], "converted_file": DATA_FILE,
               "converted_sha256": DATA_SHA256, "tables": [number for number, _ in used],
               "selection": (f"the {tables} tables with the most lookups over all 65536 samples "
                             "(ties: lower table number), lookups in sample order "
                             "(within a sample, table order), first "
                             f"{count}; rows are the distinct indices used, compacted in "
                             "ascending index order, one segment per table"),
               "lookups": count}
    return stream, details


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__.split("usage: ")[1])
    DATA_DIR.mkdir(parents=True, exist_ok=True)
    try:
        print(convert(sys.argv[1], DATA_DIR / DATA_FILE), DATA_DIR / DATA_FILE)
    except (GenerationError, OSError, ValueError) as e:
        sys.exit(f"dlrm_indices: {e}")
