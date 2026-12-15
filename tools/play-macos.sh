#!/bin/zsh
# Starts anemoi under Wine with vnhook, opens the vnlearn study page in the
# browser, then runs the translator in this terminal. Closing the game stops
# the translator and vnlearn; Ctrl-C stops them and leaves the game running.
#
#   tools/play-macos.sh                     OpenAI (gpt-6-luna), key from ~/.config/vnhook/openai_key
#   tools/play-macos.sh --model gpt-5.4-mini
#   tools/play-macos.sh --local             LM Studio, using build-mac/bin/vnhook-translate.ini
#   tools/play-macos.sh --no-translator     no translator (game, hook and vnlearn)
#   tools/play-macos.sh --no-learn          no vnlearn
#   tools/play-macos.sh --disc PATH.iso     mount a disc image first (only needed on a first run)
#
# Under Wine on Rosetta, 32-bit games can crash or hang at random (WineHQ bug
# 60494). The hook fixes that in the game's process once it loads (docs/wine.md);
# a start that still fails before then is retried automatically.
# Every path below can be overridden through the environment.
set -u

REPO=${VNHOOK_REPO:-${0:A:h:h}}
WINE_BIN=${WINE_BIN:-"$HOME/Applications/Wine Staging.app/Contents/Resources/wine/bin"}
export WINEPREFIX=${WINEPREFIX:-"$HOME/.wine"}
GAME_DIR=${GAME_DIR:-"$WINEPREFIX/drive_c/Games/anemoi"}
GAME_EXE=${GAME_EXE:-'C:\Games\anemoi\SiglusEngine.exe'}
HOOK_BIN=${HOOK_BIN:-"$REPO/build-win32/bin"}
TRANSLATE_BIN=${TRANSLATE_BIN:-"$REPO/build-mac/bin"}
OPENAI_CONFIG=${OPENAI_CONFIG:-"$TRANSLATE_BIN/vnhook-translate-openai.ini"}
KEY_FILE=${KEY_FILE:-"$HOME/.config/vnhook/openai_key"}
LEARN_DIR=${LEARN_DIR:-"$REPO/learn"}
LEARN_PORT=${LEARN_PORT:-8765}
LOG_DIR=${LOG_DIR:-"$HOME/Library/Logs/vnhook"}
ATTEMPTS=${ATTEMPTS:-5}

mode=openai model="" disc="" learn=1
while (( $# )); do
  case $1 in
    --model) model=$2; shift ;;
    --local) mode=local ;;
    --no-translator) mode=none ;;
    --no-learn) learn=0 ;;
    --disc) disc=$2; shift ;;
    -h|--help) sed -n '2,15p' $0 | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option: $1 (see --help)" >&2; exit 2 ;;
  esac
  shift
done

die() { echo "play: $*" >&2; exit 1; }
[[ -x $WINE_BIN/wine ]] || die "Wine not found at $WINE_BIN (set WINE_BIN)"
[[ -f $HOOK_BIN/vnhook-inject.exe && -f $HOOK_BIN/vnhook.dll ]] || die "hook not built in $HOOK_BIN"
[[ -d $GAME_DIR ]] || die "game not found at $GAME_DIR (set GAME_DIR)"
if [[ $mode != none ]]; then
  [[ -x $TRANSLATE_BIN/vnhook-translate ]] || die "translator not built in $TRANSLATE_BIN"
fi
if [[ $mode == openai && -z ${OPENAI_API_KEY:-} ]]; then
  [[ -r $KEY_FILE ]] || die "no OpenAI key: set OPENAI_API_KEY or put it in $KEY_FILE"
  export OPENAI_API_KEY="$(head -1 $KEY_FILE)"
fi

export PATH="$WINE_BIN:$PATH" LANG=ja_JP.UTF-8 LC_ALL=ja_JP.UTF-8 WINEDEBUG=${WINEDEBUG:-fixme-all}
mkdir -p $LOG_DIR
game_pid() { pgrep -f '^C:.Games.anemoi.SiglusEngine' ; }

if [[ -n $(game_pid) ]]; then
  echo "play: the game is already running; attaching the translator only"
else
  if [[ -n $disc ]]; then
    [[ -f $disc ]] || die "disc image not found: $disc"
    hdiutil attach -readonly -nobrowse "$disc" | tail -1
  fi
  healthy=0
  for attempt in $(seq 1 $ATTEMPTS); do
    log=$LOG_DIR/game-$attempt.log
    echo "play: starting the game (attempt $attempt/$ATTEMPTS)"
    # Own session, detached from this terminal: Ctrl-C here must not reach Wine,
    # which would pass it on to the game and close it.
    (cd $GAME_DIR && nohup /usr/bin/perl -MPOSIX -e 'POSIX::setsid(); exec @ARGV or die' \
       wine "$HOOK_BIN/vnhook-inject.exe" --launch "$GAME_EXE" < /dev/null > $log 2>&1 &)
    # Healthy: past ~300 MB within 30 s. A hung start stalls near 100 MB,
    # a crashed one prints "Unhandled" or disappears.
    for i in {1..30}; do
      sleep 1
      grep -a -q Unhandled $log && break
      pid=$(game_pid); [[ -z $pid ]] && continue
      rss=$(ps -o rss= -p $pid 2>/dev/null | tr -d ' ')
      if (( ${rss:-0} > 300000 )); then healthy=1; break; fi
    done
    (( healthy )) && break
    echo "play: startup failed (Wine on Rosetta); retrying"
    pid=$(game_pid); [[ -n $pid ]] && kill -9 $pid
    "$WINE_BIN/wineserver" -k 2>/dev/null
    sleep 2
  done
  (( healthy )) || die "the game did not start after $ATTEMPTS attempts; see $LOG_DIR"
  echo "play: game running (hook log: $HOOK_BIN/vnhook.log)"
fi

# vnlearn: one-time setup (venv, packages, dictionaries), then serve the page.
learn_pid=""
if (( learn )); then
  py=$LEARN_DIR/.venv/bin/python
  if [[ ! -x $py || ! -f $LEARN_DIR/data/jmdict.db ]]; then
    echo "play: setting up vnlearn (first run: packages and ~13 MB of dictionaries)"
    ( cd $LEARN_DIR || exit 1
      if command -v uv >/dev/null; then
        [[ -x $py ]] || uv venv -q .venv || exit 1
        uv pip install -q --python $py -r requirements.txt || exit 1
      else
        [[ -x $py ]] || python3 -m venv .venv || exit 1
        $py -m pip install -q -r requirements.txt || exit 1
      fi
      $py -m vnlearn setup ) > $LOG_DIR/vnlearn-setup.log 2>&1 \
      || die "vnlearn setup failed; see $LOG_DIR/vnlearn-setup.log"
  fi
  if curl -s -o /dev/null -m 2 http://127.0.0.1:$LEARN_PORT/; then
    echo "play: vnlearn is already running at http://127.0.0.1:$LEARN_PORT"
  else
    (cd $LEARN_DIR && nohup $py -m vnlearn --port $LEARN_PORT --open > $LOG_DIR/vnlearn.log 2>&1 &)
    for i in {1..20}; do
      sleep 0.5
      learn_pid=$(pgrep -f "$LEARN_DIR/.venv/bin/python -m vnlearn --port $LEARN_PORT")
      [[ -n $learn_pid ]] && curl -s -o /dev/null -m 1 http://127.0.0.1:$LEARN_PORT/ && break
    done
    [[ -n $learn_pid ]] && echo "play: vnlearn at http://127.0.0.1:$LEARN_PORT (log: $LOG_DIR/vnlearn.log)" \
                        || echo "play: vnlearn did not start; see $LOG_DIR/vnlearn.log"
  fi
fi

# Closing the game stops the translator and vnlearn; so does leaving this script.
stop_learn() {
  [[ -n $learn_pid ]] && kill -0 $learn_pid 2>/dev/null || return 0
  kill $learn_pid 2>/dev/null
  for i in {1..10}; do sleep 0.5; kill -0 $learn_pid 2>/dev/null || return 0; done
  kill -9 $learn_pid 2>/dev/null  # older vnlearn waits forever on an open page
}
( while [[ -n $(game_pid) ]]; do sleep 2; done
  pkill -f "$TRANSLATE_BIN/vnhook-translate"
  stop_learn ) &
watcher=$!
trap 'kill $watcher 2>/dev/null; stop_learn; pkill -f "$TRANSLATE_BIN/vnhook-translate"' EXIT
trap 'exit 130' INT TERM

if [[ $mode == none ]]; then
  [[ -z $learn_pid ]] && { trap - EXIT; kill $watcher 2>/dev/null; exit 0; }
  echo "play: vnlearn runs until the game closes (Ctrl-C stops it now)"
  while [[ -n $(game_pid) ]]; do sleep 2; done
  exit 0
fi

args=(--out "$LOG_DIR/transcript-$(date +%Y%m%d-%H%M%S).txt")
[[ $mode == openai ]] && args+=(--config "$OPENAI_CONFIG")
[[ -n $model ]] && args+=(--model "$model")
echo "play: translator starting (Ctrl-C stops it and vnlearn; closing the game stops both too)"
"$TRANSLATE_BIN/vnhook-translate" "${args[@]}"
echo "play: translator stopped"
