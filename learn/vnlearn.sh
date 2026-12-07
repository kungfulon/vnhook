#!/bin/sh
# Starts vnlearn and opens it in the browser. First run: see README.md (setup).
cd "$(dirname "$0")" || exit 1
exec .venv/bin/python -m vnlearn --open "$@"
