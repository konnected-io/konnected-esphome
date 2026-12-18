#!/usr/bin/env python3
"""Follow a device's firmware update entity over the native API, as Home Assistant does.

Bench aid for issue #156 (packages/firmware-update.yaml). Prints the device's project version
and every state of the http_request update entity: installed/latest version, title, release URL
and install progress. With --install it presses Install once an update is offered, follows the
download, reconnects after the reboot, and prints a VERDICT once the device runs the offered
version and reports no further update.

Run it with ESPHome's own Python, which ships aioesphomeapi:

  "$(brew --prefix esphome)/libexec/bin/python" test/bench/update_watch.py 192.168.6.192 --install

To test an install without a release, serve a manifest written by
scripts/update-espwebtools-manifests.rb (ota.path pointing at a local .ota.bin) with
`python3 -m http.server` and build the device with update_manifest_url pointing at it.
The config must have `api:` without encryption (the bench configs do).
"""

import argparse
import asyncio
import time

from aioesphomeapi import APIClient, ReconnectLogic, UpdateCommand, UpdateInfo, UpdateState

T0 = time.monotonic()


def log(msg: str) -> None:
    print(f"[{time.strftime('%H:%M:%S')} +{time.monotonic() - T0:7.1f}s] {msg}", flush=True)


async def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("host")
    ap.add_argument("--install", action="store_true", help="press Install when an update is offered")
    ap.add_argument("--timeout", type=float, default=600, help="give up after this many seconds")
    args = ap.parse_args()

    cli = APIClient(args.host, 6053, None)
    done = asyncio.get_running_loop().create_future()
    st = {"key": None, "pressed": False, "offered": None, "last": None}

    def on_state(s) -> None:
        if not isinstance(s, UpdateState) or s.key != st["key"]:
            return
        line = (f"update: installed={s.current_version!r} latest={s.latest_version!r} "
                f"in_progress={s.in_progress}"
                + (f" progress={s.progress:.0f}%" if s.has_progress else "")
                + (f" title={s.title!r} release_url={s.release_url!r} summary={s.release_summary!r}"
                   if not s.in_progress else ""))
        if line != st["last"]:
            log(line)
            st["last"] = line
        available = s.latest_version and s.latest_version != s.current_version
        if args.install and available and not s.in_progress and not st["pressed"]:
            st["pressed"], st["offered"] = True, s.latest_version
            log(f"pressing Install ({s.current_version} -> {s.latest_version})")
            cli.update_command(st["key"], UpdateCommand.INSTALL)
        if (st["offered"] and s.current_version == st["offered"] and not s.in_progress
                and s.latest_version == s.current_version and not done.done()):
            done.set_result(f"PASS: installed {st['offered']} and no further update is offered")

    async def on_connect() -> None:
        info = await cli.device_info()
        entities, _ = await cli.list_entities_services()
        upd = [e for e in entities if isinstance(e, UpdateInfo)]
        log(f"connected: {info.name} project={info.project_name} {info.project_version} "
            f"esphome={info.esphome_version}; update entities: {[e.name for e in upd]}")
        if not upd:
            if not done.done():
                done.set_result("FAIL: no update entity")
            return
        st["key"] = upd[0].key
        cli.subscribe_states(on_state)

    async def on_disconnect(expected: bool) -> None:
        log("disconnected" + (" (expected)" if expected else ""))

    rl = ReconnectLogic(client=cli, on_connect=on_connect, on_disconnect=on_disconnect, name=args.host)
    await rl.start()
    try:
        verdict = await asyncio.wait_for(done, args.timeout)
    except asyncio.TimeoutError:
        verdict = "FAIL: timed out" if args.install else "done (timeout)"
    log(f"VERDICT {verdict}")
    await rl.stop()
    await cli.disconnect()
    return 0 if verdict.startswith(("PASS", "done")) else 1


if __name__ == "__main__":
    raise SystemExit(asyncio.run(main()))
