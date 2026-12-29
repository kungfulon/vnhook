import json

from vnlearn import config
from vnlearn.tutor import line_prompt, system_prompt


def test_builtin_profiles_name_the_cast_with_readings():
    profiles = config.game_profiles()
    anemoi, relief = profiles["anemoi"], profiles["relief"]
    assert anemoi["title"] == "anemoi" and relief["title"].startswith("Re:LieF")
    assert "淡雪 陽彩 (あわゆき ひいろ" in anemoi["notes"] and "速川 六花 (はやかわ りっか" in anemoi["notes"]
    for name in ("新田 司 (にった つかさ", "箒木 日向子 (ははきぎ ひなこ", "海蔵 もも", "大舘 流花", "ミリャ", "佐藤 理人"):
        assert name in relief["notes"]
    aokana = profiles["aokana"]
    assert aokana["title"].startswith("Aokana")
    for name in ("日向 晶也 (ひなた まさや", "倉科 明日香 (くらしな あすか", "鳶沢 みさき", "有坂 真白", "市ノ瀬 莉佳", "各務 葵"):
        assert name in aokana["notes"]
    senren = profiles["senren"]
    assert senren["title"].startswith("Senren")
    for name in ("有地 将臣 (ありち まさおみ", "朝武 芳乃 (ともたけ よしの", "常陸 茉子", "ムラサメ", "レナ・リヒテナウアー", "馬庭 芦花"):
        assert name in senren["notes"]
    riddlejoker = profiles["riddlejoker"]
    assert riddlejoker["title"].startswith("Riddle Joker")
    for name in ("在原 暁 (ありはら さとる", "在原 七海 (ありはら ななみ", "三司 あやせ", "式部 茉優", "二条院 羽月", "壬生 千咲"):
        assert name in riddlejoker["notes"]
    oppai = profiles["oppai"]
    assert oppai["title"].startswith("OPPAI Academy")
    for name in ("匠 炎厨矢 (たくみ かずや", "天使 英玲奈 (あまつか えれな", "雪乃小路 みぞれ", "カシュニア", "Phee Kissthermite"):
        assert name in oppai["notes"]
    sprb = profiles["sprb"]
    assert sprb["title"].startswith("Summer Pockets REFLECTION BLUE")
    for name in ("鷹原 羽依里 (たかはら はいり", "鳴瀬 しろは (なるせ しろは", "空門 蒼", "久島 鴎", "紬・ヴェンダース", "加藤 うみ"):
        assert name in sprb["notes"]
    spss = profiles["spss"]
    assert spss["title"].startswith("Summer Pockets Sunnyside Stories")
    for name in ("鷹原 羽依里 (たかはら はいり", "鳴瀬 小鳩 (なるせ こばと", "イナリ", "斑鳩 麗", "鳴瀬 瞳", "青龍", "朱雀"):
        assert name in spss["notes"]
    koikake = profiles["koikake"]
    assert koikake["title"].startswith("Koi x Shin Ai Kanojo")
    for name in ("國見 洸太郎 (くにみ こうたろう", "姫野 星奏 (ひめの せな", "新堂 彩音", "小鞠 ゆい", "四條 凛香", "小鞠 愛美 (こまり あゆみ"):
        assert name in koikake["notes"]


def test_selected_profile_or_custom_fields_reach_the_tutor(tmp_path, monkeypatch):
    monkeypatch.setattr(config, "DATA_DIR", tmp_path)
    s = config.Settings(game_profile="relief", game_title="Mine", game_notes="My notes")
    prompt = system_prompt(s)
    assert '"Re:LieF' in prompt and "箒木 日向子" in prompt and "My notes" not in prompt
    s.game_profile = "custom"
    assert s.game() == ("Mine", "My notes")
    s.game_profile = "gone"  # a user profile that was deleted
    assert s.game() == ("Mine", "My notes")


def test_user_profiles_add_and_replace(tmp_path, monkeypatch):
    monkeypatch.setattr(config, "DATA_DIR", tmp_path)
    folder = tmp_path / "profiles"
    folder.mkdir()
    (folder / "mine.toml").write_text('title = "My Game"\nnotes = """\nHero: 太郎\n"""\n', encoding="utf-8")
    (folder / "anemoi.toml").write_text('title = "anemoi (mine)"\nnotes = "x"\n', encoding="utf-8")
    (folder / "broken.toml").write_text('title = "unclosed\n', encoding="utf-8")
    (folder / "custom.toml").write_text('title = "clash"\n', encoding="utf-8")
    profiles = config.game_profiles()
    assert profiles["mine"] == {"id": "mine", "title": "My Game", "notes": "Hero: 太郎"}
    assert profiles["anemoi"]["title"] == "anemoi (mine)" and "relief" in profiles
    assert "broken" not in profiles and "custom" not in profiles


def test_narrators_follow_the_scene_and_line():
    s = config.Settings(game_profile="spss")
    line = {"kind": "text", "name": "", "text": "……", "scene": 2, "line_no": 562, "game": "spss"}
    assert s.narrator(line) == "しろは"
    assert s.narrator({**line, "line_no": 563}) == "羽依里"
    assert s.narrator({**line, "line_no": 3}) == ""  # before the first entry
    assert s.narrator({**line, "scene": 10, "line_no": 84}) == "third person"
    assert s.narrator({**line, "scene": 10, "line_no": 85}) == "小鳩"
    assert s.narrator({**line, "scene": -1, "line_no": -1}) == ""
    assert s.narrator({**line, "name": "蒼"}) == ""  # dialogue
    assert s.narrator({**line, "game": "anemoi"}) == ""  # filed under another game
    assert config.Settings(game_profile="anemoi").narrator(line) == ""
    line["narrator"] = "蒼"
    assert "(narration by 蒼) ……" in line_prompt(line, [])
    assert "(narration) ……" in line_prompt({**line, "narrator": ""}, [])


def test_narrators_match_the_translators_profile():
    path = config.PROFILES_DIR.parents[2] / "profiles" / "spss.ini"
    text = path.read_text(encoding="utf-8")
    pairs = lambda section: dict(
        (p.strip() for p in l.split("=", 1)) for l in text.split(f"[{section}]\n")[1].split("\n[")[0].splitlines()
        if "=" in l and not l.startswith("#"))
    names = pairs("names")
    tutor = config.game_profiles()["spss"]["narrators"]
    assert {k: names.get(v, v) for k, v in tutor.items()} == pairs("narrators")


def test_saved_settings_keep_edited_notes(tmp_path, monkeypatch):
    monkeypatch.setattr(config, "DATA_DIR", tmp_path)
    path = tmp_path / "settings.json"
    # Saved before profiles existed, with the notes vnlearn shipped: the anemoi profile.
    path.write_text(json.dumps({"game_title": "anemoi", "game_notes": config._OLD_DEFAULT_NOTES}), encoding="utf-8")
    assert config.load_settings().game_profile == "anemoi"
    # With notes the user wrote: those stay in use.
    path.write_text(json.dumps({"game_title": "Other", "game_notes": "My own notes"}), encoding="utf-8")
    s = config.load_settings()
    assert s.game_profile == "custom" and s.game() == ("Other", "My own notes")
    # Once a profile is chosen it is kept.
    path.write_text(json.dumps({"game_profile": "relief", "game_notes": "My own notes"}), encoding="utf-8")
    assert config.load_settings().game_profile == "relief"
