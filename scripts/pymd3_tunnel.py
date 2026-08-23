#!/usr/bin/env python3
"""Tunnel RSD persistente via pymobiledevice3.

Uso: pymd3_tunnel.py [--udid UDID]
Avvia il tunnel CoreDevice e resta in attesa. Premere Ctrl-C per terminare.
"""
import argparse
import asyncio
import logging
import sys

from pymobiledevice3.remote.remote_service_discovery import RemoteServiceDiscoveryService
from pymobiledevice3.remote.tunnel_service import (
    CoreDeviceTunnelService,
    get_core_device_tunnel_services,
    get_remote_pairing_tunnel_services,
    start_tunnel,
)
# Bypass stop/resume remoted (richiedono sudo): sul Mac il tunnel Xcode/devicectl
# mantiene già remoted attivo, pymobiledevice3 vuole solo fermarlo per prendere
# controllo esclusivo del bonjour discovery — non serve nel nostro caso.
from pymobiledevice3.remote import utils as _utils
from contextlib import contextmanager
@contextmanager
def _noop_remoted():
    yield
_utils.stop_remoted = _noop_remoted
_utils.stop_remoted_if_required = lambda: None
_utils.resume_remoted_if_required = lambda: None
# Patch anche in tunnel_service che lo importa via `from pymobiledevice3.remote.utils import stop_remoted_if_required`:
from pymobiledevice3.remote import tunnel_service as _ts
_ts.stop_remoted_if_required = lambda: None
_ts.resume_remoted_if_required = lambda: None

logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
log = logging.getLogger("mosaic-tunnel")


async def find_device(udid: str | None) -> tuple:
    core_devices = await get_core_device_tunnel_services(udid=udid, bonjour_timeout=5.0)
    remote_pairings = await get_remote_pairing_tunnel_services(udid=udid, bonjour_timeout=5.0)
    log.info("core devices: %d, remote pairings: %d", len(core_devices), len(remote_pairings))
    candidates = core_devices + remote_pairings
    if candidates:
        c = candidates[0]
        return c, getattr(c, "identifier", None) or getattr(c, "udid", None) or "?"
    raise SystemExit("nessun device trovato via CoreDevice")


async def main(udid: str | None) -> None:
    candidate, ident = await find_device(udid)
    log.info("device selezionato: %s", ident)
    async with start_tunnel(candidate) as tunnel:
        log.info("TUNNEL ATTIVO")
        log.info("  interface : %s", tunnel.interface)
        log.info("  protocol  : %s", tunnel.protocol)
        log.info("  address   : %s", tunnel.address)
        log.info("  port      : %s", tunnel.port)
        print("READY", flush=True)
        try:
            while True:
                await asyncio.sleep(5.0)
        except asyncio.CancelledError:
            pass


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--udid")
    args = p.parse_args()
    try:
        asyncio.run(main(args.udid))
    except KeyboardInterrupt:
        log.info("terminato")
