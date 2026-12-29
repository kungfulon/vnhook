"""Settings, persisted as JSON in the data directory. API keys stay on the
server side; the browser only ever sees them masked."""
from __future__ import annotations

import json
import os
import re
import tomllib
from dataclasses import asdict, dataclass, fields
from pathlib import Path

from .llm import is_gemini_url

DATA_DIR = Path(os.environ.get("VNLEARN_DATA", Path(__file__).resolve().parent.parent / "data"))
PROFILES_DIR = Path(__file__).resolve().parent / "profiles"
CUSTOM_PROFILE = "custom"

# The game notes vnlearn shipped with before profiles existed. Settings saved
# with other notes were edited by the user and become the custom profile.
_OLD_DEFAULT_NOTES = (
    "Slice-of-life drama by Key set in a windy town in Hokkaido. Protagonist and narrator: "
    "Hayakawa Mugi (麦). His polite younger sister: Rikka (六花)."
)

BACKENDS = ("claude-code", "codex", "anthropic", "openai", "gemini")
SECRET_FIELDS = ("anthropic_api_key", "openai_api_key", "gemini_api_key")


@dataclass
class Settings:
    # Where vnhook.dll serves the text feed.
    hook_host: str = "127.0.0.1"
    hook_port: int = 47100

    # LLM backend: claude-code | codex | anthropic | openai (any OpenAI-compatible server) | gemini.
    backend: str = "claude-code"
    claude_model: str = "sonnet"          # `claude --model`; aliases like sonnet/opus/haiku work
    codex_model: str = ""                 # `codex exec -m`; empty = Codex's configured default
    anthropic_model: str = "claude-opus-5-5"
    anthropic_effort: str = "medium"      # low | medium | high | xhigh | max
    anthropic_api_key: str = ""           # empty: the SDK's own lookup ($ANTHROPIC_API_KEY, `ant auth login`)
    openai_base_url: str = "https://api.openai.com/v1"
    openai_model: str = "gpt-5-mini"
    openai_api_key: str = ""              # falls back to $OPENAI_API_KEY ($GEMINI_API_KEY for Gemini's URL)
    openai_effort: str = ""               # `reasoning_effort`: none | minimal | low | medium | high | xhigh; empty = not sent
    gemini_model: str = "gemini-3.5-flash-lite"  # fast, and free on the Gemini API's free tier
    gemini_api_key: str = ""              # falls back to $GEMINI_API_KEY
    gemini_effort: str = ""               # `reasoning_effort` (which values work depends on the model); empty = its default
    timeout_s: int = 180

    # Dictionary display.
    show_hanviet: bool = True             # Sino-Vietnamese (Hán-Việt) readings for kanji entries

    # Tutoring.
    auto_explain: bool = False            # explain every new line automatically
    learner_level: str = "JLPT N4"
    explain_language: str = "English"
    context_lines: int = 4                # previous lines sent along for context
    game_profile: str = "anemoi"          # a game_profiles() id, or "custom" for the two fields below
    game_title: str = ""
    game_notes: str = ""

    def game(self) -> tuple[str, str]:
        """Title and notes the tutor is given: the selected profile's, or the custom fields."""
        profile = game_profiles().get(self.game_profile)
        if profile:
            return profile["title"], profile["notes"]
        return self.game_title, self.game_notes

    def narrator(self, line: dict) -> str:
        """Who tells a narration line, where the selected profile says so: its
        `narrators` table maps "SCENE", or "SCENE:LINE" from that line on, to a name."""
        if line.get("name") or line.get("kind") == "choice" or line.get("game") not in (None, "", self.game_id()):
            return ""
        best, name = -1, ""
        for key, who in game_profiles().get(self.game_profile, {}).get("narrators", {}).items():
            scene, _, start = key.partition(":")
            if scene == str(line.get("scene", -1)) and best < int(start or 0) <= max(line.get("line_no", -1), 0):
                best, name = int(start or 0), who
        return name

    def game_id(self) -> str:
        """The game new lines are filed under for the word counts: the
        selected profile's id, else "custom:<title>" (or "custom")."""
        if self.game_profile in game_profiles():
            return self.game_profile
        title = self.game_title.strip()
        return f"{CUSTOM_PROFILE}:{title}" if title else CUSTOM_PROFILE

    def api_key(self, provider: str) -> str:
        if provider == "anthropic":
            return self.anthropic_api_key or os.environ.get("ANTHROPIC_API_KEY", "")
        if provider == "gemini":
            return self.gemini_api_key or os.environ.get("GEMINI_API_KEY", "")
        # Never one service's key to the other's server.
        env = "GEMINI_API_KEY" if is_gemini_url(self.openai_base_url) else "OPENAI_API_KEY"
        return self.openai_api_key or os.environ.get(env, "")

    def public(self) -> dict:
        """Settings for the browser, with secrets masked."""
        d = asdict(self)
        for k in SECRET_FIELDS:
            v = d[k]
            d[k] = ("•" * 8 + v[-4:]) if len(v) > 8 else ("•" * len(v))
        d["anthropic_api_key_env"] = bool(os.environ.get("ANTHROPIC_API_KEY"))
        d["openai_api_key_env"] = bool(os.environ.get("OPENAI_API_KEY"))
        d["gemini_api_key_env"] = bool(os.environ.get("GEMINI_API_KEY"))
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


def game_profiles() -> dict[str, dict]:
    """Game profiles by id (the file name): the built-in ones, then the user's own
    in data/profiles/, which may replace them. A file holds `title`, `notes` and,
    for a game with several narrators, a `narrators` table (TOML; see
    Settings.narrator); one that doesn't parse is left out."""
    out = {}
    for folder in (PROFILES_DIR, DATA_DIR / "profiles"):
        for path in sorted(folder.glob("*.toml")):
            if path.stem == CUSTOM_PROFILE:
                continue
            try:
                data = tomllib.loads(path.read_text(encoding="utf-8"))
            except (OSError, UnicodeDecodeError, tomllib.TOMLDecodeError):
                continue
            out[path.stem] = {"id": path.stem, "title": str(data.get("title") or path.stem),
                              "notes": str(data.get("notes", "")).strip()}
            narrators = data.get("narrators")
            if isinstance(narrators, dict):
                out[path.stem]["narrators"] = {k: str(v) for k, v in narrators.items()
                                               if re.fullmatch(r"\d+(:\d+)?", k)}
    return out


def game_name(game_id: str, profiles: dict[str, dict] | None = None) -> str:
    """What to call a game that lines were filed under (Settings.game_id)."""
    profiles = game_profiles() if profiles is None else profiles
    if game_id in profiles:
        return profiles[game_id]["title"]
    if game_id.startswith(CUSTOM_PROFILE + ":"):
        return game_id[len(CUSTOM_PROFILE) + 1:]
    if game_id == CUSTOM_PROFILE:
        return "Custom game"
    return game_id or "Earlier lines (no game recorded)"


def settings_path() -> Path:
    return DATA_DIR / "settings.json"


def load_settings() -> Settings:
    s = Settings()
    p = settings_path()
    if p.exists():
        data = json.loads(p.read_text(encoding="utf-8"))
        if "game_profile" not in data and data.get("game_notes", _OLD_DEFAULT_NOTES) != _OLD_DEFAULT_NOTES:
            data["game_profile"] = CUSTOM_PROFILE
        s.update(data)
    return s


def save_settings(s: Settings) -> None:
    DATA_DIR.mkdir(parents=True, exist_ok=True)
    p = settings_path()
    tmp = p.with_suffix(".tmp")
    tmp.write_text(json.dumps(asdict(s), ensure_ascii=False, indent=2), encoding="utf-8")
    tmp.replace(p)
