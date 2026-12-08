"""Any OpenAI-compatible chat completions server: OpenAI, OpenRouter,
LM Studio, llama.cpp, Ollama, vLLM ..."""
from __future__ import annotations

import time

import httpx

from . import LLMError, LLMResult, parse_json


class OpenAICompatible:
    def __init__(self, base_url: str, model: str, api_key: str, timeout: int, effort: str = ""):
        self.url = base_url.rstrip("/") + "/chat/completions"
        self.model = model
        self.api_key = api_key
        self.timeout = timeout
        self.effort = effort
        self.label = f"{model} @ {base_url}"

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
            try:
                err = resp.json().get("error")
                msg = err.get("message") if isinstance(err, dict) else err
            except ValueError:
                msg = resp.text[:200]
            raise LLMError(f"HTTP {resp.status_code}: {msg}")
        try:
            text = resp.json()["choices"][0]["message"]["content"] or ""
        except (ValueError, KeyError, IndexError):
            raise LLMError("unexpected response from the server") from None
        # Strip reasoning blocks some local models emit.
        while "<think>" in text:
            s, e = text.find("<think>"), text.find("</think>")
            text = text[:s] + (text[e + 8:] if e >= 0 else "")
        value = parse_json(text) if schema else text.strip()
        return LLMResult(value, f"{self.label} · {time.monotonic() - start:.1f} s")
