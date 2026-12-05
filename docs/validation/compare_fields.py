"""Compare Pomelo's reference and migrated float32 field dumps."""
import argparse
from array import array
import math
from pathlib import Path
import sys


FIELDS = {"density": 1, "temperature": 1, "velocity": 4, "pressure": 1, "divergence": 1}


def read_field(prefix, field, count):
    path = Path(f"{prefix}.{field}.f32")
    values = array("f")
    if values.itemsize != 4:
        raise ValueError("this Python build does not use 32-bit array floats")
    with path.open("rb") as source:
        if path.stat().st_size != count * 4:
            raise ValueError(f"{path}: expected {count * 4} bytes")
        values.fromfile(source, count)
    if sys.byteorder != "little":
        values.byteswap()
    return values


def compare(reference, migrated, field, dimensions, absolute, relative):
    channels = FIELDS[field]
    nx, ny, nz = dimensions
    count = nx * ny * nz * channels
    old_values = read_field(reference, field, count)
    new_values = read_field(migrated, field, count)
    sum_squares = old_aggregate = new_aggregate = maximum = 0.0
    worst = failures = 0
    for i, (old, new) in enumerate(zip(old_values, new_values, strict=True)):
        if not (math.isfinite(old) and math.isfinite(new)):
            raise ValueError(f"{field}: nonfinite number at element {i}: {old}, {new}")
        if field == "velocity" and i % 4 == 3 and (old != 0 or new != 0):
            raise ValueError(f"{field}: reserved w component is nonzero at cell {i // 4}")
        delta = abs(new - old)
        sum_squares += delta * delta
        if field in ("velocity", "divergence"):
            old_aggregate += old * old
            new_aggregate += new * new
        else:
            old_aggregate += old
            new_aggregate += new
        if delta > maximum:
            maximum, worst = delta, i
        if delta > absolute + relative * abs(old):
            failures += 1
    cell, component = divmod(worst, channels)
    xyz = cell % nx, (cell // nx) % ny, cell // (nx * ny)
    cells = nx * ny * nz
    if field == "velocity":
        summary = "speed RMS", math.sqrt(old_aggregate / cells), math.sqrt(new_aggregate / cells)
    elif field == "divergence":
        summary = "RMS", math.sqrt(old_aggregate / cells), math.sqrt(new_aggregate / cells)
    else:
        summary = "mean", old_aggregate / cells, new_aggregate / cells
    label, old, new = summary
    print(f"{field}: max={maximum:.6g} at {xyz} channel {component}; "
          f"RMS error={math.sqrt(sum_squares / count):.6g}; "
          f"{label} old={old:.6g}, new={new:.6g}; "
          f"out of tolerance={failures}/{count}")
    return failures == 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", help="prefix before .<field>.f32 on the reference")
    parser.add_argument("migrated", help="prefix before .<field>.f32 on the migration")
    parser.add_argument("--dims", type=int, nargs=3, default=(64, 64, 64))
    parser.add_argument("--abs", type=float, required=True, help="absolute error tolerance")
    parser.add_argument("--rel", type=float, required=True, help="relative to abs(reference)")
    args = parser.parse_args()
    if min(args.dims) < 1:
        parser.error("dimensions must be positive")
    if not all(math.isfinite(x) and x >= 0 for x in (args.abs, args.rel)):
        parser.error("tolerances must be finite and nonnegative")
    try:
        passed = [compare(args.reference, args.migrated, field, args.dims, args.abs, args.rel)
                  for field in FIELDS]
    except (OSError, ValueError, EOFError) as error:
        print(error, file=sys.stderr)
        return 2
    return 0 if all(passed) else 1


if __name__ == "__main__":
    sys.exit(main())
