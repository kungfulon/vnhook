"""Settings, persisted as JSON in the data directory. API keys stay on the
server side; the browser only ever sees them masked."""
from __future__ import annotations

import json
import os
from dataclasses import asdict, dataclass, fields
from pathlib import Path

DATA_DIR = Path(os.environ.get("VNLEARN_DATA", Path(__file__).resolve().parent.parent / "data"))

BACKENDS = ("claude-code", "codex", "anthropic", "openai")
SECRET_FIELDS = ("anthropic_api_key", "openai_api_key")


@dataclass
class Settings:
    # Where vnhook.dll serves the text feed.
    hook_host: str = "127.0.0.1"
    hook_port: int = 47100

    # LLM backend: claude-code | codex | anthropic | openai (any OpenAI-compatible server).
    backend: str = "claude-code"
    claude_model: str = "sonnet"          # `claude --model`; aliases like sonnet/opus/haiku work
    codex_model: str = ""                 # `codex exec -m`; empty = Codex's configured default
    anthropic_model: str = "claude-opus-5-5"
    anthropic_effort: str = "medium"      # low | medium | high | xhigh | max
    anthropic_api_key: str = ""           # empty: the SDK's own lookup ($ANTHROPIC_API_KEY, `ant auth login`)
    openai_base_url: str = "https://api.openai.com/v1"
    openai_model: str = "gpt-5-mini"
    openai_api_key: str = ""              # falls back to $OPENAI_API_KEY
    timeout_s: int = 180

    # Dictionary display.
    show_hanviet: bool = True             # Sino-Vietnamese (Hán-Việt) readings for kanji entries

    # Tutoring.
    auto_explain: bool = False            # explain every new line automatically
    learner_level: str = "JLPT N4"
    explain_language: str = "English"
    context_lines: int = 4                # previous lines sent along for context
    game_title: str = "anemoi"
    game_notes: str = (
        "Slice-of-life drama by Key set in a windy town in Hokkaido. Protagonist and narrator: "
        "Hayakawa Mugi (麦). His polite younger sister: Rikka (六花)."
    )

    def api_key(self, provider: str) -> str:
        if provider == "anthropic":
            return self.anthropic_api_key or os.environ.get("ANTHROPIC_API_KEY", "")
        return self.openai_api_key or os.environ.get("OPENAI_API_KEY", "")

    def public(self) -> dict:
        """Settings for the browser, with secrets masked."""
        d = asdict(self)
        for k in SECRET_FIELDS:
            v = d[k]
            d[k] = ("•" * 8 + v[-4:]) if len(v) > 8 else ("•" * len(v))
        d["anthropic_api_key_env"] = bool(os.environ.get("ANTHROPIC_API_KEY"))
        d["openai_api_key_env"] = bool(os.environ.get("OPENAI_API_KEY"))
        return d

    def update(self, changes: dict) -> None:
        """Applies browser edits; masked secrets mean 'unchanged'."""
        valid = {f.name: f for f in fields(self)}
        for k, v in changes.items():
            if k not in valid:
                continue
            if k in SECRET_FIELDS and isinstance(v, str) and "•" in v:
                continue
            current = getattr(self, k)
            if isinstance(current, bool):
                v = bool(v)
            elif isinstance(current, int):
                v = int(v)
            else:
                v = str(v)
            setattr(self, k, v)
        if self.backend not in BACKENDS:
            raise ValueError(f"unknown backend {self.backend!r}")


def settings_path() -> Path:
    return DATA_DIR / "settings.json"


def load_settings() -> Settings:
    s = Settings()
    p = settings_path()
    if p.exists():
        s.update(json.loads(p.read_text(encoding="utf-8")))
    return s


def save_settings(s: Settings) -> None:
    DATA_DIR.mkdir(parents=True, exist_ok=True)
    p = settings_path()
    tmp = p.with_suffix(".tmp")
    tmp.write_text(json.dumps(asdict(s), ensure_ascii=False, indent=2), encoding="utf-8")
    tmp.replace(p)
