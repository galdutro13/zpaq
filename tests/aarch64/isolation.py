"""Keep a complete matched comparison together if another benchmark appears."""

import json
import time


class Busy(Exception):
    pass


def measure_cell(dest, label, series, power, probe, collect, tolerance=300.0):
    """Do not reuse a single pair from an interrupted comparison.

    collect(name, append, check_now) may call check_now between complete pairs.
    The one mandatory check on each side of each series is owned here.
    """
    retry = 0
    budget = time.monotonic() + tolerance
    while True:
        rows, samples, diagnostic = {}, {}, {}
        try:
            for name in series:
                rows[name] = []
                samples[name] = []

                def guard(history=samples[name]):
                    m = probe()
                    history.append(m)
                    if m["power"] != power:
                        raise RuntimeError("power source changed")
                    if m["other"]:
                        raise Busy("other compiler or measurement process")

                guard()
                diagnostic[name] = collect(name, rows[name].append, guard)
                guard()
        except BaseException as exc:
            bad = dest / "interrupted"
            bad.mkdir(exist_ok=True)
            record = dict(reason=repr(exc), samples=samples, rows=rows, series=series)
            with (bad / f"{label}-{retry}.json").open("x") as f:
                json.dump(record, f, indent=1)
            if not isinstance(exc, Busy) or time.monotonic() >= budget:
                raise
            if retry == 0:
                print("busy", label, "discarding this attempt including its control", flush=True)
            retry += 1
            time.sleep(min(2.0, 0.25 * retry))
            continue
        return rows, samples, diagnostic, retry
