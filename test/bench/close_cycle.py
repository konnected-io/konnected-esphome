#!/usr/bin/env python3
"""Close the door from the app side N times and check the cover never reads Open mid-close.

Bench aid for the close watchdog (issue #166). A close sent over the API, the way Home
Assistant or the app sends one, sets the cover to an optimistic CLOSING, runs the
pre-close warning, then sends the close. A watchdog later checks that the opener really
started. Each cycle:

  1. opens the door (if it isn't open) and waits for the cover to read OPEN,
  2. sends a close and logs every cover state with the time since the close,
  3. ends when the cover reads CLOSED, or reads OPEN again, or after --timeout.

Verdicts, per cycle:
  ok             closed, and never read Open on the way
  FALSE-OPEN     closed, but read Open after the close was sent (the #166 bug)
  reverted       read Open and stayed there: right for a refused close
  timeout        neither, within --timeout

On a unit flashed with garage-door-GDOv2-Q-I166-bench.yaml (or -head), --fault sets the
"Bench fault" select first, to lose CLOSING updates or make the opener "refuse" the close.
With --expect-revert the cycle waits for a revert and reports how long it took.

Run it with ESPHome's own Python, which ships aioesphomeapi:

  "$(brew --prefix esphome)/libexec/bin/python" test/bench/close_cycle.py 192.168.6.192 --cycles 5
"""

import argparse
import asyncio
import time

from aioesphomeapi import (
    APIClient,
    BinarySensorInfo,
    BinarySensorState,
    CoverInfo,
    CoverOperation,
    CoverState,
    SelectInfo,
)


def name_of(s: CoverState) -> str:
    op = CoverOperation(s.current_operation).name.removeprefix("IS_")
    if op == "IDLE" and s.position >= 0.999:
        return "OPEN"
    if op == "IDLE" and s.position <= 0.001:
        return "CLOSED"
    return op if op != "IDLE" else f"STOPPED@{s.position * 100:.0f}%"


class Rig:
    def __init__(self, host: str) -> None:
        self.client = APIClient(host, 6053, None, client_info="close_cycle")
        self.cover_key = self.motor_key = self.fault_key = None
        self.cover: CoverState | None = None
        self.changed = asyncio.Event()
        self.timeline: list[tuple[float, str]] | None = None
        self.t0 = 0.0

    async def connect(self, cover_name: str) -> None:
        await self.client.connect(login=True)
        entities, _ = await self.client.list_entities_services()
        for e in entities:
            if isinstance(e, CoverInfo) and e.name == cover_name:
                self.cover_key = e.key
            elif isinstance(e, BinarySensorInfo) and e.name == "Motor":
                self.motor_key = e.key
            elif isinstance(e, SelectInfo) and e.name == "Bench fault":
                self.fault_key = e.key
        if self.cover_key is None:
            raise SystemExit(f"no cover named {cover_name!r}")
        self.client.subscribe_states(self.on_state)

    def on_state(self, s) -> None:
        if isinstance(s, CoverState) and s.key == self.cover_key:
            if self.cover is None or name_of(s) != name_of(self.cover):
                self.mark(f"cover {name_of(s)}")
            self.cover = s
            self.changed.set()
        elif isinstance(s, BinarySensorState) and s.key == self.motor_key:
            self.mark(f"motor {'ON' if s.state else 'OFF'}")

    def mark(self, what: str) -> None:
        if self.timeline is not None:
            self.timeline.append((time.monotonic() - self.t0, what))

    async def wait_for(self, names: set[str], timeout: float) -> str | None:
        end = time.monotonic() + timeout
        while True:
            if self.cover and name_of(self.cover) in names:
                return name_of(self.cover)
            left = end - time.monotonic()
            if left <= 0:
                return None
            self.changed.clear()
            try:
                await asyncio.wait_for(self.changed.wait(), left)
            except asyncio.TimeoutError:
                pass


async def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("host")
    p.add_argument("--cycles", type=int, default=3)
    p.add_argument("--cover", default="Garage Door")
    p.add_argument("--fault", help='set the "Bench fault" select first, e.g. "drop CLOSING + motor"')
    p.add_argument("--expect-revert", action="store_true", help="the close should be refused and reverted")
    p.add_argument("--timeout", type=float, default=60.0, help="seconds to wait for a close to end")
    a = p.parse_args()

    rig = Rig(a.host)
    await rig.connect(a.cover)
    await asyncio.sleep(2)  # connect replay
    if a.fault is not None:
        if rig.fault_key is None:
            raise SystemExit('--fault given, but this firmware has no "Bench fault" select')
        rig.client.select_command(rig.fault_key, a.fault)
        print(f"bench fault: {a.fault}")
    elif rig.fault_key is not None:
        rig.client.select_command(rig.fault_key, "none")

    results = []
    for n in range(1, a.cycles + 1):
        if not rig.cover or name_of(rig.cover) != "OPEN":
            # The bench faults only touch closes, so the open goes through as normal.
            rig.client.cover_command(rig.cover_key, position=1.0)
            if await rig.wait_for({"OPEN"}, 60) is None:
                raise SystemExit(f"cycle {n}: door did not open")
            await asyncio.sleep(3)

        rig.timeline, rig.t0 = [], time.monotonic()
        rig.client.cover_command(rig.cover_key, position=0.0)
        rig.mark("close sent")
        # Wait for the optimistic CLOSING, then for the close to end one way or the other.
        await rig.wait_for({"CLOSING"}, 5)
        end = await rig.wait_for({"CLOSED", "OPEN"} if a.expect_revert else {"CLOSED"}, a.timeout)
        await asyncio.sleep(3)  # catch anything published right after
        tl = rig.timeline
        rig.timeline = None

        read_open = [t for t, w in tl if w == "cover OPEN"]
        closed = [t for t, w in tl if w == "cover CLOSED"]
        if closed and not read_open:
            verdict = "ok"
        elif closed:
            verdict = f"FALSE-OPEN (read Open at {read_open[0]:.1f}s, closed at {closed[0]:.1f}s)"
        elif read_open:
            verdict = f"reverted at {read_open[0]:.1f}s"
        else:
            verdict = "timeout"
        results.append(verdict)
        print(f"cycle {n}: {verdict}")
        for t, w in tl:
            print(f"    {t:6.1f}s  {w}")

        if end != "CLOSED":
            # Reverted or timed out. For a swallowed close the door never moved; otherwise
            # wait for whatever is still moving to finish before the next cycle opens it.
            await rig.wait_for({"CLOSED", "OPEN"}, a.timeout)
        await asyncio.sleep(3)

    if rig.fault_key is not None:
        rig.client.select_command(rig.fault_key, "none")
        await asyncio.sleep(0.5)
    await rig.client.disconnect()
    print("\nsummary:")
    for n, v in enumerate(results, 1):
        print(f"  cycle {n}: {v}")


if __name__ == "__main__":
    asyncio.run(main())
