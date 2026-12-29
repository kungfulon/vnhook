# Protocol (v2)

Newline-delimited JSON (UTF-8) over TCP.

Hook → clients:

```json
{"type":"hello","protocol":2,"engine":"SiglusEngine","module":"SiglusEngine.exe","hooks":["text@0x0105A643",...,"overlay"],"errors":[]}
{"type":"text","seq":12,"scene":3,"line":1094,"name":"六花","text":"「明日はさっそく行ってみようと思います」"}
{"type":"choice","seq":13,"index":0,"text":"..."}
{"type":"text","seq":10,"scene":-1,"line":1000,"storage":"ep01","name":"葵","text":"「あと５秒！　４、３、２、１……！」","official":{"lang":"en","name":"Aoi","text":"Five seconds left! Four, three, two, one...!"}}
```

Client → hook (shown in the overlay if `seq` is still on screen):

```json
{"type":"translation","seq":12,"name":"Rikka","text":"\"I think I'll head there tomorrow.\"","done":true}
```

* `text` is a whole message. Lines the engine prints in pieces are joined, and
  furigana appears inline after its base text: `速川麦《ティアーズブラッド》`.
* `"update":true` marks a later, longer version of the previous message, e.g.
  after an inline pause. It replaces that message rather than following it.
* `name` is the speaker set just before the line, or `""` for narration.
* `scene`/`line` identify the message (scene number and read-flag index) and
  are stable across playthroughs. They are `-1` if unavailable. KiriKiri has
  no scene numbers: there `scene` is `-1`, `line` is the line in the scenario
  file and `storage` names the file (`"storage":"script/1_5.ks"`). Koi x Shin
  Ai Kanojo has `scene` -1 and `line` the message's number in its string
  table (`TEXT.DAT`).
* `index` counts options within one choice menu.
* `official` is the game's own translation, for games that ship one (Aokana,
  Senren＊Banka, Riddle Joker, OPPAI Academy, Summer Pockets REFLECTION BLUE): `text` and
  `name` stay Japanese, and `official` holds the English (`name` only on text
  lines). The hooks for Aokana and Summer Pockets REFLECTION BLUE show it in
  the overlay; the KiriKiri games show it themselves. `vnhook-translate` doesn't translate these
  lines again. It writes them to its transcript and keeps them as context.
* A client that connects mid-game first gets `hello`, then the last `text` line.
