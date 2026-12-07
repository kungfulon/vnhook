"""Claude Code and Codex, driven through their non-interactive modes, so the
user's existing subscription/login is used instead of an API key."""
from __future__ import annotations

import asyncio
import json
import shutil
import subprocess
import tempfile
import time
from pathlib import Path

from . import LLMError, LLMResult, parse_json


def _which(name: str) -> str:
    exe = shutil.which(name)
    if not exe:
        raise LLMError(f"`{name}` was not found on PATH")
    return exe


def _tail(text: str, n: int = 400) -> str:
    text = text.strip()
    return text if len(text) <= n else "…" + text[-n:]


async def _run(args: list[str], stdin: str, cwd: Path, timeout: int) -> subprocess.CompletedProcess:
    # subprocess.run in a thread works with every asyncio event loop
    # (uvicorn may run a selector loop on Windows, which has no subprocesses).
    try:
        return await asyncio.to_thread(
            subprocess.run, args, input=stdin.encode("utf-8"), capture_output=True, cwd=cwd, timeout=timeout
        )
    except subprocess.TimeoutExpired:
        raise LLMError(f"{Path(args[0]).stem} did not answer within {timeout} s") from None


class ClaudeCode:
    """`claude -p` with structured output. Tools that run code are removed
    (--restricted), MCP servers and session files are skipped."""

    def __init__(self, model: str, sandbox: Path, timeout: int):
        self.model = model
        self.sandbox = sandbox
        self.timeout = timeout
        self.label = f"Claude Code ({model or 'default'})"

    def command(self, system: str, schema: dict | None) -> list[str]:
        args = [_which("claude"), "-p", "--output-format", "json", "--no-session-persistence",
                "--strict-mcp-config", "--restricted", "--system-prompt", system]
        if self.model:
            args += ["--model", self.model]
        if schema:
            args += ["--json-schema", json.dumps(schema)]
        return args

    async def complete(self, system: str, prompt: str, schema: dict | None = None) -> LLMResult:
        start = time.monotonic()
        proc = await _run(self.command(system, schema), prompt, self.sandbox, self.timeout)
        out = proc.stdout.decode("utf-8", "replace")
        try:
            data = json.loads(out)
        except json.JSONDecodeError:
            raise LLMError(f"claude failed: {_tail(proc.stderr.decode('utf-8', 'replace') or out)}") from None
        if data.get("is_error") or proc.returncode != 0:
            raise LLMError(f"claude: {_tail(str(data.get('result') or proc.stderr.decode('utf-8', 'replace')))}")
        if schema:
            value = data.get("structured_output")
            if value is None:
                value = parse_json(str(data.get("result", "")))
        else:
            value = str(data.get("result", ""))
        cost = data.get("total_cost_usd")
        info = f"{self.label} · {time.monotonic() - start:.1f} s" + (f" · ${cost:.3f}" if cost else "")
        return LLMResult(value, info)


class Codex:
    """`codex exec` in a read-only sandbox with an output schema."""

    def __init__(self, model: str, sandbox: Path, timeout: int):
        self.model = model
        self.sandbox = sandbox
        self.timeout = timeout
        self.label = f"Codex ({model or 'default'})"

    def command(self, out_path: Path, schema_path: Path | None) -> list[str]:
        args = [_which("codex"), "exec", "--skip-git-repo-check", "--ephemeral", "--sandbox", "read-only",
                "--color", "never", "-C", str(self.sandbox), "-o", str(out_path)]
        if self.model:
            args += ["-m", self.model]
        if schema_path:
            args += ["--output-schema", str(schema_path)]
        return args + ["-"]  # prompt on stdin

    async def complete(self, system: str, prompt: str, schema: dict | None = None) -> LLMResult:
        start = time.monotonic()
        with tempfile.TemporaryDirectory(prefix="vnlearn-codex-") as tmp:
            tmp_path = Path(tmp)
            out_path = tmp_path / "last_message.txt"
            schema_path = None
            if schema:
                schema_path = tmp_path / "schema.json"
                schema_path.write_text(json.dumps(schema), encoding="utf-8")
            # codex exec has no separate system prompt.
            proc = await _run(self.command(out_path, schema_path), f"{system}\n\n{prompt}", self.sandbox,
                              self.timeout)
            text = out_path.read_text(encoding="utf-8") if out_path.exists() else ""
        if proc.returncode != 0 or not text.strip():
            raise LLMError(f"codex failed: {_tail(proc.stderr.decode('utf-8', 'replace'))}")
        value = parse_json(text) if schema else text.strip()
        return LLMResult(value, f"{self.label} · {time.monotonic() - start:.1f} s")
