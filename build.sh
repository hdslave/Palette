#!/bin/sh
set -eu
cd "$(dirname "$0")"
helper="$HOME/Library/Application Support/hdslave-development/test-job.sh"
if [ -f "$helper" ]; then
    . "$helper"
    sp16_test_job "$PWD" --colima shared --docker-context "${DOCKER_CONTEXT:-colima}" -- "$PWD/build.sh" "$@"
fi
docker --context "${DOCKER_CONTEXT:-colima}" run --rm --cpus 2 -v "$PWD:/work" -w /work "${SP16_IMAGE:-sp16-toolchain:gcc11-egl}" sh tools/arm.sh "$@"
./package.sh "dist/Palette.clap" docs "dist/Palette-0.1.0-SP-16.zip"
