#!/usr/bin/env bash
# CTL for the harness: drops the session argument and calls the throwaway test session (repo .test/).
shift; exec "$(cd "$(dirname "$0")/../.." && pwd)/.test/ctl.sh" -j "$@"
