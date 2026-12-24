#!/usr/bin/env bash
# cxx-wrapper-khaos.sh — C++ entry point for the Khaos baseline pipeline.
export WRAPPER_CXX=1
exec "$(cd "$(dirname "$0")" && pwd)/cc-wrapper-khaos.sh" "$@"
