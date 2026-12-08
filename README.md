# vnhook

Read Japanese visual novels in the original. A DLL loaded into the game captures
every line, speaker and choice it shows. A translator sends them to an LLM and
draws the English inside the game window, just above the message box. vnlearn,
a study companion, follows along in a web page with furigana, a dictionary and
an AI tutor.

| Game | Engine | English in the game |
|---|---|---|
| anemoi | SiglusEngine | LLM translation |
| Re:LieF 〜親愛なるあなたへ〜 | KiriKiri Z (KAG) | LLM translation |
| Aokana - Four Rhythms Across the Blue (Steam) | Unity (Mono) | the game's official translation, beside the Japanese |

Start with [Getting started](docs/getting-started.md); the rest is in
[docs](docs/README.md).

## License

vnhook is free software, released under the [GNU General Public License v3.0](LICENSE).
