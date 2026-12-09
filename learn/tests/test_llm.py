import asyncio
import json
import subprocess
from types import SimpleNamespace

import httpx
import pytest

from vnlearn.llm import LLMError, parse_json
from vnlearn.llm import cli
from vnlearn.llm.anthropic_api import AnthropicAPI
from vnlearn.llm.openai_api import OpenAICompatible

SCHEMA = {"type": "object", "additionalProperties": False, "required": ["a"], "properties": {"a": {"type": "string"}}}


def test_parse_json_tolerates_fences_and_prose():
    assert parse_json('{"a": 1}') == {"a": 1}
    assert parse_json('```json\n{"a": 1}\n```') == {"a": 1}
    assert parse_json('Sure! {"a": 1} Hope that helps.') == {"a": 1}
    with pytest.raises(LLMError):
        parse_json("no json here")


@pytest.fixture
def fake_exe(monkeypatch):
    monkeypatch.setattr(cli.shutil, "which", lambda name: f"/bin/{name}")


def test_claude_code_command_and_result(fake_exe, monkeypatch, tmp_path):
    seen = {}

    async def run(args, stdin, cwd, timeout):
        seen.update(args=args, stdin=stdin, cwd=cwd)
        out = {"is_error": False, "result": '{"a":"x"}', "structured_output": {"a": "x"}, "total_cost_usd": 0.01}
        return subprocess.CompletedProcess(args, 0, json.dumps(out).encode(), b"")

    monkeypatch.setattr(cli, "_run", run)
    b = cli.ClaudeCode("sonnet", tmp_path, 60)
    res = asyncio.run(b.complete("SYS", "質問", SCHEMA))
    assert res.value == {"a": "x"} and "$0.010" in res.info
    args = seen["args"]
    assert args[:2] == ["/bin/claude", "-p"]
    assert "--restricted" in args and "--no-session-persistence" in args
    assert args[args.index("--system-prompt") + 1] == "SYS"
    assert json.loads(args[args.index("--json-schema") + 1]) == SCHEMA
    assert seen["stdin"] == "質問" and seen["cwd"] == tmp_path


def test_claude_code_error_is_reported(fake_exe, monkeypatch, tmp_path):
    async def run(args, stdin, cwd, timeout):
        return subprocess.CompletedProcess(args, 1, json.dumps({"is_error": True, "result": "Not logged in"}).encode(), b"")

    monkeypatch.setattr(cli, "_run", run)
    with pytest.raises(LLMError, match="Not logged in"):
        asyncio.run(cli.ClaudeCode("", tmp_path, 60).complete("s", "p", None))


def test_codex_uses_schema_file_and_last_message(fake_exe, monkeypatch, tmp_path):
    seen = {}

    async def run(args, stdin, cwd, timeout):
        seen["args"], seen["stdin"] = args, stdin
        schema_path = args[args.index("--output-schema") + 1]
        seen["schema"] = json.loads(open(schema_path, encoding="utf-8").read())
        out_path = args[args.index("-o") + 1]
        with open(out_path, "w", encoding="utf-8") as f:
            f.write('{"a": "y"}')
        return subprocess.CompletedProcess(args, 0, b"", b"")

    monkeypatch.setattr(cli, "_run", run)
    res = asyncio.run(cli.Codex("gpt-x", tmp_path, 60).complete("SYS", "PROMPT", SCHEMA))
    assert res.value == {"a": "y"}
    assert seen["schema"] == SCHEMA
    assert seen["args"][-1] == "-" and "--ephemeral" in seen["args"] and "read-only" in seen["args"]
    assert seen["args"][seen["args"].index("-m") + 1] == "gpt-x"
    assert seen["stdin"].startswith("SYS") and seen["stdin"].endswith("PROMPT")


def test_missing_cli_is_a_clear_error(monkeypatch, tmp_path):
    monkeypatch.setattr(cli.shutil, "which", lambda name: None)
    with pytest.raises(LLMError, match="not found"):
        asyncio.run(cli.Codex("", tmp_path, 60).complete("s", "p"))


def test_openai_compatible_sends_json_schema(monkeypatch):
    seen = {}

    def handler(request: httpx.Request):
        seen["body"] = json.loads(request.content)
        seen["auth"] = request.headers.get("authorization")
        return httpx.Response(200, json={"choices": [{"message": {"content": '<think>hm</think>{"a": "z"}'}}]})

    real = httpx.AsyncClient
    monkeypatch.setattr(httpx, "AsyncClient", lambda **kw: real(transport=httpx.MockTransport(handler), **kw))
    b = OpenAICompatible("http://localhost:1234/v1/", "m", "key", 30)
    res = asyncio.run(b.complete("SYS", "P", SCHEMA))
    assert res.value == {"a": "z"}
    assert seen["auth"] == "Bearer key"
    assert seen["body"]["response_format"]["json_schema"]["schema"] == SCHEMA
    assert seen["body"]["messages"][0] == {"role": "system", "content": "SYS"}
    assert "reasoning_effort" not in seen["body"]

    b = OpenAICompatible("http://localhost:1234/v1/", "m", "key", 30, "high")
    asyncio.run(b.complete("SYS", "P", SCHEMA))
    assert seen["body"]["reasoning_effort"] == "high"


def test_openai_compatible_error_message(monkeypatch):
    real = httpx.AsyncClient
    handler = lambda r: httpx.Response(401, json={"error": {"message": "bad key"}})
    monkeypatch.setattr(httpx, "AsyncClient", lambda **kw: real(transport=httpx.MockTransport(handler), **kw))
    with pytest.raises(LLMError, match="401: bad key"):
        asyncio.run(OpenAICompatible("http://x/v1", "m", "", 30).complete("s", "p"))


def _gemini_error(message):
    # The Gemini API wraps its errors in an array.
    return httpx.Response(400, json=[{"error": {"code": 400, "message": message, "status": "INVALID_ARGUMENT"}}])


def test_gemini_errors_are_read(monkeypatch):
    real = httpx.AsyncClient
    replies = [_gemini_error("Please pass a valid API key"), _gemini_error("Request contains an invalid argument."),
               _gemini_error("Thinking level MINIMAL is not supported for this model. Please retry with other thinking level."),
               _gemini_error("Thinking budget is not supported for this model."),
               httpx.Response(200, json={"choices": [{"message": {"content": "<thought>*  Input: 猫\n*  ...</thought>cat"}}]})]
    monkeypatch.setattr(httpx, "AsyncClient",
                        lambda **kw: real(transport=httpx.MockTransport(lambda r: replies.pop(0)), **kw))
    with pytest.raises(LLMError, match="^HTTP 400: Please pass a valid API key$"):
        asyncio.run(OpenAICompatible("http://x/v1", "m", "", 30).complete("s", "p"))
    with pytest.raises(LLMError, match="may not take reasoning effort 'none'"):
        asyncio.run(OpenAICompatible("http://x/v1", "m", "", 30, "none").complete("s", "p"))
    with pytest.raises(LLMError, match="MINIMAL is not supported.*may not take reasoning effort 'minimal'"):
        asyncio.run(OpenAICompatible("http://x/v1", "m", "", 30, "minimal").complete("s", "p"))
    # Gemma 4: "none" is a thinking budget it doesn't take; its thinking comes in <thought>.
    with pytest.raises(LLMError, match="budget is not supported.*may not take reasoning effort 'none'"):
        asyncio.run(OpenAICompatible("http://x/v1", "gemma-4-31b-it", "", 30, "none").complete("s", "p"))
    assert asyncio.run(OpenAICompatible("http://x/v1", "gemma-4-31b-it", "", 30).complete("s", "p")).value == "cat"


def test_gemini_backend_and_keys(monkeypatch, tmp_path):
    from vnlearn.config import Settings
    from vnlearn.llm import GEMINI_BASE_URL, make_backend

    monkeypatch.setenv("GEMINI_API_KEY", "gem-env")
    monkeypatch.setenv("OPENAI_API_KEY", "sk-env")
    s = Settings(backend="gemini", gemini_effort="low")
    b = make_backend(s, tmp_path / "sandbox")
    assert b.url == GEMINI_BASE_URL + "/chat/completions"
    assert (b.model, b.api_key, b.effort) == ("gemini-3.5-flash-lite", "gem-env", "low")
    assert b.label == "Gemini API (gemini-3.5-flash-lite)"
    s.gemini_api_key = "gem-own"
    assert make_backend(s, tmp_path / "sandbox").api_key == "gem-own"
    # The OpenAI-compatible backend pointed at Gemini takes Gemini's key, never OpenAI's.
    s = Settings(backend="openai", openai_base_url=GEMINI_BASE_URL + "/")
    assert s.api_key("openai") == "gem-env"
    monkeypatch.delenv("GEMINI_API_KEY")
    assert s.api_key("openai") == ""
    assert Settings().api_key("openai") == "sk-env"
    # The key is masked for the browser.
    s = Settings(gemini_api_key="AIzaSyExampleKey1234")
    assert s.public()["gemini_api_key"].endswith("1234") and "Example" not in s.public()["gemini_api_key"]


def _fake_response(text, stop="end_turn"):
    return SimpleNamespace(stop_reason=stop, content=[SimpleNamespace(type="text", text=text)],
                           usage=SimpleNamespace(input_tokens=10, output_tokens=5))


def test_anthropic_structured_output_and_fallbacks(monkeypatch):
    b = AnthropicAPI("claude-opus-5-5", "sk-test", "medium", 30)
    seen = {}

    async def create(**kwargs):
        seen.update(kwargs)
        return _fake_response('{"a": "w"}')

    monkeypatch.setattr(b.client.beta.messages, "create", create)
    res = asyncio.run(b.complete("SYS", "P", SCHEMA))
    assert res.value == {"a": "w"}
    assert seen["output_config"] == {"effort": "medium", "format": {"type": "json_schema", "schema": SCHEMA}}
    assert seen["fallbacks"] == "default" and seen["betas"] == ["server-side-fallback-2026-07-01"]
    assert seen["system"] == "SYS" and "temperature" not in seen


def test_anthropic_refusal_and_models_without_fallback(monkeypatch):
    b = AnthropicAPI("claude-haiku-5-5", "sk-test", "low", 30)
    seen = {}

    async def create(**kwargs):
        seen.update(kwargs)
        return _fake_response("", stop="refusal")

    monkeypatch.setattr(b.client.beta.messages, "create", create)
    with pytest.raises(LLMError, match="declined"):
        asyncio.run(b.complete("s", "p"))
    assert "fallbacks" not in seen
