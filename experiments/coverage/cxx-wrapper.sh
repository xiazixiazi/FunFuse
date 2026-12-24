#!/usr/bin/env bash
# cxx-wrapper.sh — C++ entry point for the same per-TU pipeline as cc-wrapper.sh.
export WRAPPER_CXX=1
exec "$(cd "$(dirname "$0")" && pwd)/cc-wrapper.sh" "$@"
