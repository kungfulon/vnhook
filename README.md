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
| Senren＊Banka (Steam) | KiriKiri Z (Yuzusoft's scene files) | the game's own: it shows Japanese and English together; the hook hands both to vnlearn |
| Riddle Joker (Steam) | KiriKiri Z (Yuzusoft's scene files) | the same as Senren＊Banka |

Start with [Getting started](docs/getting-started.md); the rest is in
[docs](docs/README.md).

## Third-party data and software

vnhook includes no third-party code. vnlearn installs the packages below from
PyPI (`learn/requirements.txt`) and downloads the dictionaries during its setup;
neither is part of this repository.

**Dictionaries.** vnlearn uses the
[JMdict/EDICT](https://www.edrdg.org/wiki/index.php/JMdict-EDICT_Dictionary_Project)
and [KANJIDIC](https://www.edrdg.org/wiki/index.php/KANJIDIC_Project) dictionary
files. These files are the property of the
[Electronic Dictionary Research and Development Group](https://www.edrdg.org/),
and are used in conformance with the Group's
[licence](https://www.edrdg.org/edrdg/licence.html) (CC BY-SA 4.0). vnlearn
downloads them as converted by
[jmdict-simplified](https://github.com/scriptin/jmdict-simplified), and
`python -m vnlearn setup --force` updates them to the latest release.

**Game profiles.** The game notes in `profiles/` and `learn/vnlearn/profiles/`
contain information from [VNDB](https://vndb.org/), which is made available
under the [Open Database License](https://opendatacommons.org/licenses/odbl/1.0/);
its individual contents are under the
[Database Contents License](https://opendatacommons.org/licenses/dbcl/1.0/).

| Package | Used for | License |
|---|---|---|
| [fugashi](https://github.com/polm/fugashi) | tokenizing Japanese, with the [MeCab](https://taku910.github.io/mecab/) it includes | MIT; MeCab: BSD-3-Clause |
| [unidic-lite](https://github.com/polm/unidic-lite) | the UniDic 2.1.2 dictionary for MeCab | MIT; UniDic: BSD-3-Clause (or GPL/LGPL) |
| [FastAPI](https://github.com/fastapi/fastapi) | vnlearn's web server | MIT |
| [Uvicorn](https://github.com/Kludex/uvicorn) | running that server | BSD-3-Clause |
| [HTTPX](https://github.com/encode/httpx) | the OpenAI-compatible backend | BSD-3-Clause |
| [Anthropic Python SDK](https://github.com/anthropics/anthropic-sdk-python) | the Anthropic API backend | Apache-2.0 |
| [pytest](https://github.com/pytest-dev/pytest) | tests | MIT |

On Linux and macOS, `vnhook-translate` uses the system's
[libcurl](https://curl.se/) (curl license) for https:// APIs.

## License

vnhook is free software, released under the [GNU General Public License v3.0](LICENSE).
