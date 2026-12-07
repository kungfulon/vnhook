"""Claude through the Anthropic API (official SDK), with schema-constrained
JSON via output_config.format."""
from __future__ import annotations

import json
import time

import anthropic

from . import LLMError, LLMResult

# Models that accept the server-side refusal fallback (`fallbacks: "default"`).
_FALLBACK_MODELS = ("claude-opus-5", "claude-sonnet-5-5", "claude-fable-5")


class AnthropicAPI:
    def __init__(self, model: str, api_key: str, effort: str, timeout: int):
        self.model = model
        self.effort = effort
        self.label = f"Claude API ({model})"
        # An empty key lets the SDK resolve credentials itself
        # (ANTHROPIC_API_KEY, ANTHROPIC_AUTH_TOKEN or an `ant auth login` profile).
        self.client = anthropic.AsyncAnthropic(api_key=api_key or None, timeout=timeout)

    async def complete(self, system: str, prompt: str, schema: dict | None = None) -> LLMResult:
        start = time.monotonic()
        output_config: dict = {"effort": self.effort}
        if schema:
            output_config["format"] = {"type": "json_schema", "schema": schema}
        kwargs: dict = {}
        if self.model.startswith(_FALLBACK_MODELS):
            # If a safety classifier declines, the API re-runs the request on
            # Anthropic's recommended fallback model instead of refusing.
            kwargs = {"betas": ["server-side-fallback-2026-07-01"], "fallbacks": "default"}
        try:
            resp = await self.client.beta.messages.create(
                model=self.model,
                max_tokens=16000,
                system=system,
                messages=[{"role": "user", "content": prompt}],
                output_config=output_config,
                **kwargs,
            )
        except anthropic.AuthenticationError:
            raise LLMError("the Anthropic API key was rejected") from None
        except anthropic.NotFoundError:
            raise LLMError(f"unknown model {self.model!r}") from None
        except anthropic.RateLimitError:
            raise LLMError("rate limited by the Anthropic API; try again shortly") from None
        except anthropic.APIStatusError as e:
            raise LLMError(f"Anthropic API error {e.status_code}: {e.message}") from None
        except anthropic.APIConnectionError:
            raise LLMError("cannot reach the Anthropic API") from None

        if resp.stop_reason == "refusal":
            raise LLMError("the model declined this request")
        text = "".join(b.text for b in resp.content if b.type == "text")
        if resp.stop_reason == "max_tokens":
            raise LLMError("the answer was cut off (max_tokens)")
        value = json.loads(text) if schema else text.strip()
        usage = resp.usage
        return LLMResult(value, f"{self.label} · {time.monotonic() - start:.1f} s · "
                                f"{usage.input_tokens}+{usage.output_tokens} tokens")
