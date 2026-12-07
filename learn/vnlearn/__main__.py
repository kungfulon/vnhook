"""Command line: `python -m vnlearn setup` once, then `python -m vnlearn`."""
from __future__ import annotations

import argparse
import sys
import webbrowser

from . import dictionary, hanviet
from .config import DATA_DIR


def setup(force: bool) -> int:
    """Builds whichever local databases are missing (or all with --force)."""
    DATA_DIR.mkdir(parents=True, exist_ok=True)

    def progress(done: int, total: int) -> None:
        if total:
            print(f"\r  {done * 100 // total:3d}% of {max(1, total // 1_000_000)} MB", end="", flush=True)

    for db, prefix, what, build in (
        (DATA_DIR / "jmdict.db", "jmdict-eng-", "JMdict (dictionary)", dictionary.build),
        (DATA_DIR / "kanji.db", "kanjidic2-en-", "KANJIDIC2 (Sino-Vietnamese readings)", hanviet.build),
    ):
        if db.exists() and not force:
            print(f"{what}: already built ({db})")
            continue
        url = dictionary.latest_release_url(prefix)
        print(f"{what}: downloading {url}")
        data = dictionary.download(url, progress)
        print("\n  building ...")
        try:
            print(f"  done: {build(data, db)} entries in {db}")
        except PermissionError:
            db.with_suffix(".tmp").unlink(missing_ok=True)
            print(f"  cannot replace {db}: it is in use. Stop vnlearn and run setup again.", file=sys.stderr)
            return 1
    return 0


def main(argv: list[str] | None = None) -> int:
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser(prog="vnlearn", description="Japanese study companion for vnhook")
    sub = ap.add_subparsers(dest="cmd")
    sp = sub.add_parser("setup", help="download and index the JMdict dictionary")
    sp.add_argument("--force", action="store_true")
    ap.add_argument("--host", default="127.0.0.1", help="address to serve on (default 127.0.0.1)")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--open", action="store_true", help="open the browser")
    args = ap.parse_args(argv)

    if args.cmd == "setup":
        return setup(args.force)

    if not (DATA_DIR / "jmdict.db").exists():
        print("The dictionary is missing; run `python -m vnlearn setup` first.", file=sys.stderr)
        return 1
    import uvicorn

    from .server import create_app

    url = f"http://{args.host}:{args.port}/"
    print(f"vnlearn on {url}")
    if args.open:
        webbrowser.open(url)
    # The page's /api/events stream never ends on its own, so without a
    # timeout a graceful shutdown (SIGTERM, first Ctrl-C) waits forever
    # while a browser tab is open.
    uvicorn.run(create_app(), host=args.host, port=args.port, log_level="warning", timeout_graceful_shutdown=2)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
