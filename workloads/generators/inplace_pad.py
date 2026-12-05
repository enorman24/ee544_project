"""Synthetic in-place padding: CPUs and accelerators shift the rows of one array.

The shape of Chai's PAD (Gómez-Luna et al., ISPASS 2017): a matrix of `rows` rows of
`row_bytes` is padded in place to rows of `padded_row_bytes`, so row r moves from
r * row_bytes to r * padded_row_bytes. Each row goes to one worker, a CPU thread or
an accelerator work-group; a worker loads its row, sets its flag (safe to overwrite
what it loaded), waits for the flags of the later rows whose old place its row's new
place overlaps, and stores its row. Chai gives no sizes; the presets' are ours.

Iteration by iteration (`iterations`):

- CPU 0 clears the flags (after the first iteration), and the CPUs write the unpadded
  matrix in contiguous blocks of rows.
- Rows run from the last to the first, so every row that row r's store overlaps has
  already loaded. The accelerators take `accel_percent` of the rows, spread evenly,
  and the CPUs the rest; within a role the rows go round-robin. The worker reads its
  row (8-byte accesses), sets its 4-byte flag to 1, reads the flags it waits for, and
  writes the row's values at the new place. Row 0 does not move, so it is not
  rewritten.

Before every access a worker takes the line from the agent that wrote it last
(`TraceBuilder.acquire`), as the flag's acquire makes it visible, so HANDOFFs are
exact lines. Rows that are not a whole number of lines share their boundary lines
with the neighboring rows' workers, and the packed flags share lines too.
Simplifications: rows are assigned statically, not taken from Chai's atomic row
counter, and nothing reads the padded matrix between iterations. Addresses do not
depend on the seed.
"""

from dgtrace import GenerationError, block_owner, require_accelerators
from histogram_merge import owners

VERSION = 1
DESCRIPTION = ("Synthetic in-place padding (Chai PAD shape): CPUs and the accelerator shift "
               "the rows of one matrix to wider rows in place, last row first, with a flag "
               "per row between neighboring workers.")
PARAMS = ("rows", "row_bytes", "padded_row_bytes", "accel_percent", "iterations")

ACCESS = 8
FLAG = 4


def generate(b, layout, p, seed):
    del seed  # only write values (drawn by the builder) depend on the seed
    require_accelerators(b, "inplace_pad")
    rows, old, new = p["rows"], p["row_bytes"], p["padded_row_bytes"]
    if rows < 2:
        raise GenerationError("rows must be at least 2")
    if old <= 0 or old % ACCESS or new % ACCESS:
        raise GenerationError(f"row_bytes and padded_row_bytes must be positive multiples of {ACCESS}")
    if new <= old:
        raise GenerationError("padded_row_bytes must exceed row_bytes")
    if p["accel_percent"] > 100:
        raise GenerationError("accel_percent must be at most 100")
    if p["iterations"] < 1:
        raise GenerationError("iterations must be at least 1")

    cpus = b.cpus
    # A bulk matrix, though rows not a whole number of lines share their boundary lines.
    matrix = layout.alloc("matrix", b.round_to_lines(rows * new), role="data")
    flags = layout.alloc("flags", b.round_to_lines(rows * FLAG), role="control")
    worker = owners(rows, p["accel_percent"], cpus, b.accels)

    def read(agent, addr, size):
        b.acquire(agent, addr)
        return b.read(agent, addr, size)

    def write(agent, addr, size, value=None):
        b.acquire(agent, addr)
        b.write(agent, addr, size, value)

    for iteration in range(p["iterations"]):
        if iteration:
            for r in range(rows):
                write(cpus[0], flags + FLAG * r, FLAG, 0)
        for r in range(rows):
            cpu = cpus[block_owner(r, rows, len(cpus))]
            for a in range(matrix + r * old, matrix + (r + 1) * old, ACCESS):
                write(cpu, a, ACCESS)

        for r in reversed(range(rows)):
            agent = worker[r]
            values = [read(agent, matrix + r * old + i, ACCESS) for i in range(0, old, ACCESS)]
            write(agent, flags + FLAG * r, FLAG, 1)
            # Later rows whose old place [s * old, (s + 1) * old) overlaps the new place
            # [r * new, r * new + old).
            for s in range(max(r + 1, r * new // old), min(rows, -(-(r * new + old) // old))):
                read(agent, flags + FLAG * s, FLAG)
            if r:
                for i, v in enumerate(values):
                    write(agent, matrix + r * new + ACCESS * i, ACCESS, v)
