"""Reads vnhook's JSON-lines feed (see the protocol in the main README) and
reconnects whenever the game or the hook goes away."""
from __future__ import annotations

import asyncio
import json
from typing import Awaitable, Callable

Handler = Callable[[dict], Awaitable[None]]
StatusHandler = Callable[[bool, str], Awaitable[None]]


async def run_feed(get_address: Callable[[], tuple[str, int]], on_event: Handler, on_status: StatusHandler,
                   retry_s: float = 2.0) -> None:
    connected = False
    while True:
        host, port = get_address()
        try:
            reader, writer = await asyncio.open_connection(host, port)
        except OSError:
            if connected:
                connected = False
                await on_status(False, "hook disconnected")
            await asyncio.sleep(retry_s)
            continue
        connected = True
        await on_status(True, f"connected to {host}:{port}")
        try:
            while line := await reader.readline():
                try:
                    event = json.loads(line)
                except json.JSONDecodeError:
                    continue
                if isinstance(event, dict):
                    await on_event(event)
        except (OSError, asyncio.IncompleteReadError):
            pass
        finally:
            writer.close()
        connected = False
        await on_status(False, "hook disconnected")
        await asyncio.sleep(retry_s)
