"""Synthetic tiled GEMM access pattern, C = A * B (row-major, access pattern only).

The CPU writes A (m x k) and B (k x n) and publishes them. For each C tile the
accelerator reads, for every k-tile, the A tile and the B tile once each (a
scratchpad-load model), accumulates in registers, then writes the C tile once.
It publishes C, and the CPU reads it. Later iterations model a new batch: the
CPU rewrites and republishes A, while B stays read-only. Values are random,
not products.

With more agents the CPUs split the host work and the accelerators split the
tiles. Each CPU writes its slice of A and of B (nearly equal runs of lines) and
hands it to every accelerator. The C tiles, taken in order, go to the
accelerators in turn; each accelerator hands what it wrote to every CPU, and
each CPU reads the whole of C. A C line that holds elements of tiles from two
accelerators is handed from one to the other before the second writes it.
"""

from dgtrace import GenerationError, require_accelerators

VERSION = 2  # 2: Python's random instead of an in-repo splitmix64
DESCRIPTION = ("Synthetic tiled GEMM access pattern: CPU writes A and B, accelerator "
               "loads A/B tiles once per k-tile and writes each C element once, CPU "
               "reads C; A is rewritten per iteration. Values are random, not products.")
PARAMS = ("m", "n", "k", "elem_bytes", "tile_m", "tile_n", "tile_k", "iterations")


def generate(b, layout, p, seed):
    del seed  # only write values (drawn by the builder) depend on the seed
    require_accelerators(b, "gemm")
    e = p["elem_bytes"]
    if e not in (4, 8):
        raise GenerationError("elem_bytes must be 4 or 8")
    if p["iterations"] < 1:
        raise GenerationError("iterations must be at least 1")
    for dim, tile in (("m", "tile_m"), ("n", "tile_n"), ("k", "tile_k")):
        if p[dim] < 1 or p[tile] < 1 or p[dim] % p[tile]:
            raise GenerationError(f"{tile} must be positive and divide {dim}")
    m, n, k = p["m"], p["n"], p["k"]
    tm, tn, tk = p["tile_m"], p["tile_n"], p["tile_k"]
    sizes = {"A": m * k * e, "B": k * n * e, "C": m * n * e}
    for name, size in sizes.items():
        if size % b.line_bytes:
            raise GenerationError(f"matrix {name} ({size} B) must be a multiple of line_bytes")
    base = {name: layout.alloc(name, size, role="data") for name, size in sizes.items()}
    cpus, accels = b.cpus, b.accels

    def addr(name, row, col, cols):
        return base[name] + (row * cols + col) * e

    def write_all(name):
        """Every CPU writes its slice of the matrix, then hands it to the accelerators."""
        slices = b.partition(base[name], sizes[name], len(cpus))
        for cpu, (start, length) in zip(cpus, slices):
            for a in range(start, start + length, e):
                b.write(cpu, a, e)
        return slices

    def hand_to_accelerators(slices):
        for cpu, (start, length) in zip(cpus, slices):
            for acc in accels:
                if length:
                    b.handoff(cpu, acc, start, length)

    b_slices = write_all("B")
    for it in range(p["iterations"]):
        a_slices = write_all("A")
        if it == 0:
            hand_to_accelerators(b_slices)
        hand_to_accelerators(a_slices)
        tile = 0
        for i0 in range(0, m, tm):
            for j0 in range(0, n, tn):
                acc = accels[tile % len(accels)]
                tile += 1
                for k0 in range(0, k, tk):
                    for i in range(i0, i0 + tm):
                        for kk in range(k0, k0 + tk):
                            b.read(acc, addr("A", i, kk, k), e)
                    for kk in range(k0, k0 + tk):
                        for j in range(j0, j0 + tn):
                            b.read(acc, addr("B", kk, j, n), e)
                for i in range(i0, i0 + tm):
                    for j in range(j0, j0 + tn):
                        b.acquire(acc, addr("C", i, j, n))
                        b.write(acc, addr("C", i, j, n), e)
        for acc in accels:
            for cpu in cpus:
                b.handoff(acc, cpu, base["C"], sizes["C"])
        for cpu in cpus:
            for a in range(base["C"], base["C"] + sizes["C"], e):
                b.read(cpu, a, e)
