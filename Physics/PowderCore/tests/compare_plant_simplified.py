"""Compare discharge traces or same-time binary snapshots written by plant_simplified_comparison."""
import argparse
import json
from pathlib import Path
import struct

import numpy as np


def read_state(path):
    with path.open("rb") as stream:
        count, = struct.unpack("<I", stream.read(4))
        samples = np.fromfile(stream, dtype="<f4")
    if not count or samples.size != 2 * count * 4 or not np.isfinite(samples).all():
        raise ValueError(f"Invalid particle payload in {path}")
    return samples.reshape(2, count, 4).astype(np.float64)


def compare(reference, simplified):
    if reference.shape != simplified.shape or not np.array_equal(reference[0, :, 3], simplified[0, :, 3]):
        raise ValueError("Particle counts or material IDs differ")
    a, b = reference[0, :, :3], simplified[0, :, :3]
    distances_mm = np.linalg.norm(b - a, axis=1) * 1000
    # Use sparse, world-aligned voxels, including negative world coordinates.
    voxels = np.floor(np.concatenate([a, b]) / 0.02).astype(np.int64)
    _, inverse = np.unique(voxels, axis=0, return_inverse=True)
    inverse = inverse.ravel()
    bin_count = int(inverse.max()) + 1
    histograms = [np.bincount(ids, minlength=bin_count) for ids in np.split(inverse, 2)]
    velocity_delta = simplified[1, :, :3] - reference[1, :, :3]
    return dict(count=len(a),
                rms_mm=float(np.sqrt(np.mean(distances_mm**2))),
                p95_mm=float(np.quantile(distances_mm, 0.95)),
                mean_height_delta_mm=float(np.mean(b[:, 2]-a[:, 2])*1000),
                histogram_overlap_20mm=float(np.minimum(*histograms).sum()/len(a)),
                velocity_rms_m_s=float(np.sqrt(np.mean(np.sum(velocity_delta**2, axis=1)))))


def read_discharge(path):
    data = np.genfromtxt(path, names=True, delimiter=",")
    clock = data["sim_s"]
    if len(clock) != 361 or not np.allclose(clock, np.arange(361)*.04, atol=1.e-5, rtol=0):
        raise ValueError(f"Incomplete discharge cycle in {path}")
    if not all(np.isfinite(data[key]).all() for key in data.dtype.names):
        raise ValueError(f"Non-finite measurement in {path}")
    return data


def discharge_stats(data):
    out = data["a_cleared"]
    first = np.flatnonzero(out)
    closed = np.flatnonzero((np.arange(len(out)) > 180) & (data["closed"] == 1))
    return dict(first_discharge_interval_s=[round((int(first[0])-1)*.04, 2),
                                            round(int(first[0])*.04, 2)] if len(first) else None,
                physical_closure_s=round(int(closed[0])*.04, 2) if len(closed) else None,
                cleared_at_close_command=int(out[180]), final_cleared=int(out[-1]),
                additional_after_close_command=int(out[-1]-out[180]),
                additional_after_physical_closure=int(out[-1]-out[closed[0]]) if len(closed) else None,
                closed_b_cleared=int(data["b_cleared"][-1]), final_weighing_a=int(data["a_in_wh"][-1]),
                max_weighing_a=int(max(data["a_in_wh"])), off_bore=int(data["a_off_bore"][-1]+data["b_off_bore"][-1]),
                tripped=bool(np.any(data["tripped"])))


def compare_discharge(reference, simplified):
    a, b = reference["a_cleared"], simplified["a_cleared"]
    delta = b-a
    worst = int(np.argmax(np.abs(delta)))
    return dict(formal=discharge_stats(reference), simplified=discharge_stats(simplified),
                final_difference_particles=int(delta[-1]), final_relative_percent=100*delta[-1]/a[-1] if a[-1] else None,
                final_difference_weighing=int(simplified["a_in_wh"][-1]-reference["a_in_wh"][-1]),
                max_curve_difference_particles=int(abs(delta[worst])), max_curve_difference_at_s=round(worst*.04, 2),
                mean_absolute_curve_difference_particles=float(np.mean((np.abs(delta[1:])+np.abs(delta[:-1]))*.5)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("formal", type=Path, help="Formal .bin snapshot or discharge .csv")
    parser.add_argument("simplified", type=Path, help="Simplified .bin snapshot or discharge .csv")
    args = parser.parse_args()
    if args.formal.suffix != args.simplified.suffix:
        parser.error("Both inputs must use the same format")
    if args.formal.suffix == ".csv":
        result = compare_discharge(read_discharge(args.formal), read_discharge(args.simplified))
    else:
        times = [json.loads(p.with_suffix(".json").read_text())["sim_s"] for p in (args.formal, args.simplified)]
        if abs(times[0]-times[1]) > 1.e-6:
            parser.error(f"Different simulation times: {times}")
        result = compare(read_state(args.formal), read_state(args.simplified))
    print(json.dumps(result, indent=2))
