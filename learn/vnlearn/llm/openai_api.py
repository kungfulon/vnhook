"""Any OpenAI-compatible chat completions server: OpenAI, OpenRouter,
LM Studio, llama.cpp, Ollama, vLLM, Google's Gemini API ..."""
from __future__ import annotations

import re
import time

import httpx

from . import LLMError, LLMResult, parse_json

# A reasoning block, or an unterminated one to the end.
_REASONING = re.compile(r"<(think|thought)>.*?(?:</\1>|\Z)", re.S)


def _error_message(resp: httpx.Response) -> str:
    """The message of an error response: {"error": {"message": ...}}, or
    Google's [{"error": {...}}], which the Gemini API sends."""
    try:
        data = resp.json()
    except ValueError:
        return resp.text[:200]
    if isinstance(data, list) and data:
        data = data[0]
    err = data.get("error") if isinstance(data, dict) else None
    if isinstance(err, dict):
        return str(err.get("message") or err)
    return str(err) if err else resp.text[:200]


class OpenAICompatible:
    def __init__(self, base_url: str, model: str, api_key: str, timeout: int, effort: str = "", label: str = ""):
        self.url = base_url.rstrip("/") + "/chat/completions"
        self.model = model
        self.api_key = api_key
        self.timeout = timeout
        self.effort = effort
        self.label = label or f"{model} @ {base_url}"

    async def complete(self, system: str, prompt: str, schema: dict | None = None) -> LLMResult:
        start = time.monotonic()
        body: dict = {
            "model": self.model,
            "messages": [{"role": "system", "content": system}, {"role": "user", "content": prompt}],
        }
        if self.effort:  # left out by default: servers without reasoning models may reject it
            body["reasoning_effort"] = self.effort
        if schema:
            body["response_format"] = {
                "type": "json_schema",
                "json_schema": {"name": "answer", "strict": True, "schema": schema},
            }
        headers = {"Authorization": f"Bearer {self.api_key}"} if self.api_key else {}
        try:
            async with httpx.AsyncClient(timeout=self.timeout) as client:
                resp = await client.post(self.url, json=body, headers=headers)
        except httpx.HTTPError as e:
            raise LLMError(f"cannot reach {self.url}: {e}") from None
        if resp.status_code != 200:
            msg = _error_message(resp)
            # Gemini refuses an effort its model doesn't take as "Thinking level
            # X is not supported", "Thinking budget is not supported" (Gemma 4),
            # or, for "none", with no detail at all.
            if self.effort and ("hinking level" in msg or "hinking budget" in msg
                                or msg == "Request contains an invalid argument."):
                msg += f" (this model may not take reasoning effort {self.effort!r})"
            raise LLMError(f"HTTP {resp.status_code}: {msg}")
        try:
            text = resp.json()["choices"][0]["message"]["content"] or ""
        except (ValueError, KeyError, IndexError):
            raise LLMError("unexpected response from the server") from None
        # Strip reasoning in the answer: <think> (some local models), <thought>
        # (Gemma 4 on the Gemini API).
        text = _REASONING.sub("", text)
        value = parse_json(text) if schema else text.strip()
        return LLMResult(value, f"{self.label} · {time.monotonic() - start:.1f} s")
