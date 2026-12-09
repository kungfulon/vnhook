"""LLM backends behind one interface.

Every backend takes a system prompt, a user prompt and an optional JSON
schema, and returns the parsed object (schema) or text (no schema). Prompts
are self-contained, so backends need no conversation state.
"""
from __future__ import annotations

import json
import re
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Protocol
from urllib.parse import urlparse

# Google's Gemini API, through its OpenAI-compatible endpoint.
GEMINI_BASE_URL = "https://generativelanguage.googleapis.com/v1beta/openai"


def is_gemini_url(url: str) -> bool:
    try:
        return (urlparse(url.strip()).hostname or "") == "generativelanguage.googleapis.com"
    except ValueError:
        return False


class LLMError(Exception):
    """A backend failed; the message is shown to the user as-is."""


@dataclass
class LLMResult:
    value: Any        # dict for schema requests, str otherwise
    info: str = ""    # e.g. "Claude Code · sonnet · 6.1 s · $0.012"


class Backend(Protocol):
    label: str

    async def complete(self, system: str, prompt: str, schema: dict | None = None) -> LLMResult: ...


def parse_json(text: str) -> Any:
    """JSON from a model reply, tolerating code fences or surrounding prose."""
    text = text.strip()
    fence = re.match(r"^```(?:json)?\s*(.*?)\s*```$", text, re.S)
    if fence:
        text = fence.group(1)
    try:
        return json.loads(text)
    except json.JSONDecodeError:
        start, end = text.find("{"), text.rfind("}")
        if start >= 0 and end > start:
            try:
                return json.loads(text[start:end + 1])
            except json.JSONDecodeError:
                pass
    raise LLMError("the model did not return valid JSON")


def make_backend(settings, sandbox: Path) -> Backend:
    """Backend for the current settings. `sandbox` is an empty working
    directory for the CLI agents, so they see no project files."""
    sandbox.mkdir(parents=True, exist_ok=True)
    if settings.backend == "claude-code":
        from .cli import ClaudeCode
        return ClaudeCode(settings.claude_model, sandbox, settings.timeout_s)
    if settings.backend == "codex":
        from .cli import Codex
        return Codex(settings.codex_model, sandbox, settings.timeout_s)
    if settings.backend == "anthropic":
        from .anthropic_api import AnthropicAPI
        return AnthropicAPI(settings.anthropic_model, settings.api_key("anthropic"), settings.anthropic_effort,
                            settings.timeout_s)
    if settings.backend == "openai":
        from .openai_api import OpenAICompatible
        return OpenAICompatible(settings.openai_base_url, settings.openai_model, settings.api_key("openai"),
                                settings.timeout_s, settings.openai_effort)
    if settings.backend == "gemini":
        from .openai_api import OpenAICompatible
        return OpenAICompatible(GEMINI_BASE_URL, settings.gemini_model, settings.api_key("gemini"),
                                settings.timeout_s, settings.gemini_effort, f"Gemini API ({settings.gemini_model})")
    raise LLMError(f"unknown backend {settings.backend!r}")
