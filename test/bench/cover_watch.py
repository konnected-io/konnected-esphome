#!/usr/bin/env python3
"""Watch a GDO's cover over the native API, the way Home Assistant sees it.

Prints every cover state the device publishes, plus the Synced sensor, and
reconnects after a reboot. Bench aid for the cover publish rules (issue #157,
PR #158):

  * After a reboot with the door closed: if this connected before the opener
    synced, the cover must go to CLOSED once Synced turns on. Ten seconds after
    sync it prints a VERDICT line with what the cover reads.
  * After each move: how many cover updates the move produced. Builds with an
    mqtt: component should give 2 per move (start + stop); builds without one
    give one per gdolib position tick (about 2 a second).

Run it with ESPHome's own Python, which ships aioesphomeapi:

  "$(brew --prefix esphome)/libexec/bin/python" test/bench/cover_watch.py 10.0.1.45 --expect closed

The config must have `api:` without encryption (the bench configs do).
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
    ReconnectLogic,
)

T0 = time.monotonic()


def log(msg: str) -> None:
    print(f"[{time.strftime('%H:%M:%S')} +{time.monotonic() - T0:7.1f}s] {msg}", flush=True)


def describe(s: CoverState) -> str:
    op = CoverOperation(s.current_operation).name
    if s.position >= 0.999 and op == "IDLE":
        name = "OPEN"
    elif s.position <= 0.001 and op == "IDLE":
        name = "CLOSED"
    else:
        name = op if op != "IDLE" else "STOPPED"
    return f"{name:8s} position={s.position * 100:5.1f}% operation={op}"


class Watch:
    def __init__(self, host: str, cover_name: str, sync_name: str, expect: str | None) -> None:
        self.client = APIClient(host, 6053, None, client_info="cover_watch")
        self.cover_name = cover_name
        self.sync_name = sync_name
        self.expect = expect
        self.cover_key: int | None = None
        self.sync_key: int | None = None
        self.reset_session()

    def reset_session(self) -> None:
        self.synced: bool | None = None
        self.connected_before_sync = False
        self.last_cover: CoverState | None = None
        self.updates_in_move = 0
        self.verdict_task: asyncio.Task | None = None

    async def on_connect(self) -> None:
        self.reset_session()
        entities, _ = await self.client.list_entities_services()
        for e in entities:
            if isinstance(e, CoverInfo) and e.name == self.cover_name:
                self.cover_key = e.key
            if isinstance(e, BinarySensorInfo) and e.name == self.sync_name:
                self.sync_key = e.key
        if self.cover_key is None:
            log(f"no cover named {self.cover_name!r} on this device")
        log("connected; the states below up to the first change are the connect replay")
        self.client.subscribe_states(self.on_state)

    async def on_disconnect(self, expected: bool) -> None:
        log("disconnected (reboot?); reconnecting")
        if self.verdict_task:
            self.verdict_task.cancel()

    def on_state(self, s) -> None:
        if isinstance(s, BinarySensorState) and s.key == self.sync_key:
            was = self.synced
            self.synced = bool(s.state)
            log(f"Synced: {'ON' if self.synced else 'OFF'}")
            if was is None and not self.synced:
                self.connected_before_sync = True
                log("connected before sync: this run can show the boot bug")
            if was is False and self.synced and self.connected_before_sync:
                self.verdict_task = asyncio.get_running_loop().create_task(self.verdict())
            return

        if isinstance(s, CoverState) and s.key == self.cover_key:
            moving = s.current_operation != CoverOperation.IDLE
            if moving or (self.last_cover and self.last_cover.current_operation != CoverOperation.IDLE):
                self.updates_in_move += 1
            log(f"cover: {describe(s)}")
            if not moving and self.updates_in_move:
                log(f"  move ended: {self.updates_in_move} cover updates for this move")
                self.updates_in_move = 0
            self.last_cover = s

    async def verdict(self) -> None:
        await asyncio.sleep(10)
        state = describe(self.last_cover).split()[0] if self.last_cover else "nothing"
        line = f"VERDICT: 10s after sync the cover reads {state}"
        if self.expect:
            ok = state.lower() == self.expect
            line += f" (door is {self.expect.upper()}): {'PASS' if ok else 'FAIL, stale state'}"
        log(line)


async def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("host")
    p.add_argument("--cover", default="Garage Door")
    p.add_argument("--synced", default="Synced")
    p.add_argument("--expect", choices=["open", "closed"], help="the door's real state, for the post-boot verdict")
    a = p.parse_args()

    w = Watch(a.host, a.cover, a.synced, a.expect)
    rl = ReconnectLogic(client=w.client, on_connect=w.on_connect, on_disconnect=w.on_disconnect, name=a.host)
    await rl.start()
    log(f"watching {a.host}; Ctrl-C to stop")
    try:
        await asyncio.Event().wait()
    finally:
        await rl.stop()
        await w.client.disconnect()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
