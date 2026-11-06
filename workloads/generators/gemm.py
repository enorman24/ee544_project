"""Synthetic tiled GEMM access pattern, C = A * B (row-major, access pattern only).

The CPU writes A (m x k) and B (k x n) and publishes them. For each C tile the
accelerator reads, for every k-tile, the A tile and the B tile once each (a
scratchpad-load model), accumulates in registers, then writes the C tile once.
It publishes C, and the CPU reads it. Later iterations model a new batch: the
CPU rewrites and republishes A, while B stays read-only. Values are random,
not products.
"""

from dgtrace import GenerationError

VERSION = 2  # 2: Python's random instead of an in-repo splitmix64
DESCRIPTION = ("Synthetic tiled GEMM access pattern: CPU writes A and B, accelerator "
               "loads A/B tiles once per k-tile and writes each C element once, CPU "
               "reads C; A is rewritten per iteration. Values are random, not products.")
PARAMS = ("m", "n", "k", "elem_bytes", "tile_m", "tile_n", "tile_k", "iterations")

CPU, ACC = 0, 1


def generate(b, layout, p, seed):
    del seed  # only write values (drawn by the builder) depend on the seed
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
    base = {name: layout.alloc(name, size) for name, size in sizes.items()}

    def addr(name, row, col, cols):
        return base[name] + (row * cols + col) * e

    def write_all(agent, name):
        for a in range(base[name], base[name] + sizes[name], e):
            b.write(agent, a, e)

    write_all(CPU, "B")
    for it in range(p["iterations"]):
        write_all(CPU, "A")
        if it == 0:
            b.handoff(CPU, ACC, base["B"], sizes["B"])
        b.handoff(CPU, ACC, base["A"], sizes["A"])
        for i0 in range(0, m, tm):
            for j0 in range(0, n, tn):
                for k0 in range(0, k, tk):
                    for i in range(i0, i0 + tm):
                        for kk in range(k0, k0 + tk):
                            b.read(ACC, addr("A", i, kk, k), e)
                    for kk in range(k0, k0 + tk):
                        for j in range(j0, j0 + tn):
                            b.read(ACC, addr("B", kk, j, n), e)
                for i in range(i0, i0 + tm):
                    for j in range(j0, j0 + tn):
                        b.write(ACC, addr("C", i, j, n), e)
        b.handoff(ACC, CPU, base["C"], sizes["C"])
        for a in range(base["C"], base["C"] + sizes["C"], e):
            b.read(CPU, a, e)
