"""Synthetic image histogram: private partial histograms merged into shared bins.

The shape of Chai's HSTI (Gómez-Luna et al., ISPASS 2017; input partitioning): the
image is cut into chunks, CPU threads and accelerator work-groups each count their
chunks' pixels into a private histogram, and each merges its histogram into the
global bins with atomic adds at the end. Chai gives no sizes; the presets' are ours.

Frame by frame (`frames`):

- The CPUs write the image, 4-byte pixels in chunks of `chunk_bytes`. The
  accelerators take `accel_percent` of the chunks, spread evenly, and the CPUs the
  rest; within a role the chunks go round-robin. A CPU writes its own chunks, and
  CPU a mod C writes the accelerators' a-th chunk and hands it to its accelerator.
- Each agent reads its chunks' pixels. A CPU adds each pixel to its private
  histogram in memory (a read and a write of the bin). An accelerator counts in
  on-chip memory, as a GPU work-group does in local memory, which the trace does not
  see.
- In agent order, each agent merges: for every bin its partial count is nonzero, it
  takes the bin's line from the agent that wrote it last (the atomic add's acquire)
  and reads and writes the bin. A CPU reads every private bin and zeroes the nonzero
  ones for the next frame.
- CPU (frame mod C) reads every global bin and zeroes the nonzero ones.

So the image chunks change hands in bulk, once per frame, and the global bins'
lines pass from agent to agent at the merge.

A pixel's bin is its value mod `bins`. Pixel values are the builder's random writes,
so the seed picks which bins each agent updates (addresses), not only the values.
Simplifications: merges run one agent after another, not interleaved bin by bin;
chunks are assigned statically, not taken from Chai's atomic worklist.
"""

from dgtrace import GenerationError, indexed_name, require_accelerators

VERSION = 1
DESCRIPTION = ("Synthetic image histogram (Chai HSTI shape): CPUs and the accelerator count "
               "image chunks into private histograms and merge them into shared bins with "
               "atomic adds; a CPU reads and clears the result each frame.")
PARAMS = ("image_bytes", "chunk_bytes", "bins", "accel_percent", "frames")

PIXEL = 4
BIN = 4
WRITE = 8  # the CPUs write the image 8 bytes at a time


def owners(count, accel_percent, cpus, accels):
    """Agent of each of `count` items: the accelerators take `accel_percent` of them,
    spread evenly, the CPUs the rest; round-robin within a role."""
    out, taken = [], {True: 0, False: 0}
    for k in range(count):
        accel = (k + 1) * accel_percent // 100 > k * accel_percent // 100
        group = accels if accel else cpus
        out.append(group[taken[accel] % len(group)])
        taken[accel] += 1
    return out


def generate(b, layout, p, seed):
    del seed  # the seed reaches the trace through the pixel values the builder draws
    require_accelerators(b, "histogram_merge")
    line, chunk = b.line_bytes, p["chunk_bytes"]
    if chunk <= 0 or chunk % line:
        raise GenerationError("chunk_bytes must be a positive multiple of line_bytes")
    if p["image_bytes"] <= 0 or p["image_bytes"] % chunk:
        raise GenerationError("image_bytes must be a positive multiple of chunk_bytes")
    if p["bins"] < 1:
        raise GenerationError("bins must be at least 1")
    if p["accel_percent"] > 100:
        raise GenerationError("accel_percent must be at most 100")
    if p["frames"] < 1:
        raise GenerationError("frames must be at least 1")

    cpus, accels = b.cpus, b.accels
    chunks = p["image_bytes"] // chunk
    image = layout.alloc("image", p["image_bytes"], role="data")
    bins_bytes = b.round_to_lines(p["bins"] * BIN)
    # Counters every agent's merge rewrites, their lines passed from agent to agent.
    shared = layout.alloc("bins", bins_bytes, role="control")
    private = {cpu: layout.alloc(indexed_name("private", i, len(cpus)), bins_bytes, role="private")
               for i, cpu in enumerate(cpus)}
    owner = owners(chunks, p["accel_percent"], cpus, accels)
    writer, accel_chunks = [], 0
    for agent in owner:
        if agent in accels:
            writer.append(cpus[accel_chunks % len(cpus)])
            accel_chunks += 1
        else:
            writer.append(agent)

    def bin_addr(base, i):
        return base + BIN * i

    for frame in range(p["frames"]):
        for k in range(chunks):
            for a in range(image + k * chunk, image + (k + 1) * chunk, WRITE):
                b.write(writer[k], a, WRITE)
        for k in range(chunks):
            if owner[k] in accels:
                b.handoff(writer[k], owner[k], image + k * chunk, chunk)

        counts = {agent: [0] * p["bins"] for agent in cpus + accels}
        for k in range(chunks):
            agent = owner[k]
            for a in range(image + k * chunk, image + (k + 1) * chunk, PIXEL):
                i = b.read(agent, a, PIXEL) % p["bins"]
                counts[agent][i] += 1
                if agent in private:
                    bin_ = bin_addr(private[agent], i)
                    b.write(agent, bin_, BIN, b.read(agent, bin_, BIN) + 1)

        for agent in cpus + accels:
            for i in range(p["bins"]):
                if agent in private:
                    b.read(agent, bin_addr(private[agent], i), BIN)
                n = counts[agent][i]
                if n == 0:
                    continue
                a = bin_addr(shared, i)
                b.acquire(agent, a)
                b.write(agent, a, BIN, b.read(agent, a, BIN) + n)
                if agent in private:
                    b.write(agent, bin_addr(private[agent], i), BIN, 0)

        reader = cpus[frame % len(cpus)]
        for i in range(p["bins"]):
            a = bin_addr(shared, i)
            b.acquire(reader, a)
            if b.read(reader, a, BIN):
                b.write(reader, a, BIN, 0)
