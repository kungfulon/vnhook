#!/bin/sh
# Starts vnlearn and opens it in the browser. First run: see docs/vnlearn/guide.md (setup).
cd "$(dirname "$0")" || exit 1
exec .venv/bin/python -m vnlearn --open "$@"
