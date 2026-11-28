#!/usr/bin/env bash
set -eu

helper="$(dirname "$0")/pull_image_with_fallback.sh"
test_root="$(mktemp -d)"
trap 'rm -rf "${test_root}"' EXIT

export FAKE_DOCKER_LOG="${test_root}/docker.log"
cat > "${test_root}/docker" <<'DOCKER'
#!/bin/sh
test "$#" -eq 2 && test "$1" = pull || exit 98
printf '%s\n' "$2" >> "$FAKE_DOCKER_LOG"
printf 'Docker output for %s\n' "$2"
if test -n "${FAKE_DOCKER_SUCCEED_ON_CALL:-}"; then
  call_count="$(wc -l < "$FAKE_DOCKER_LOG")"
  test "$call_count" -eq "$FAKE_DOCKER_SUCCEED_ON_CALL" && exit 0
fi
test "$2" = "$FAKE_DOCKER_SUCCESS_REF" && exit 0
exit 42
DOCKER
chmod +x "${test_root}/docker"
export PATH="${test_root}:${PATH}"

export POSTGIS_CI_IMAGE_REGISTRY=primary.example
export POSTGIS_CI_IMAGE_FALLBACK_REGISTRY=fallback.example
export POSTGIS_CI_IMAGE_PULL_ATTEMPTS=2
export POSTGIS_CI_IMAGE_PULL_DELAY=0
export POSTGIS_CI_IMAGE_PULL_MAX_DELAY=0

primary="primary.example/postgis-build-env:test"
fallback="fallback.example/postgis-build-env:test"

assert_equal() {
  local expected="$1" actual="$2" label="$3"
  if test "$actual" != "$expected"; then
    printf 'FAIL: %s\nexpected: %s\nactual:   %s\n' \
      "$label" "$expected" "$actual" >&2
    exit 1
  fi
}

check_pull_args() {
  local label="$1" expected_status="$2" expected_output="$3" arg_count="$4"
  shift 4
  local -a helper_args=()
  while test "$arg_count" -gt 0; do
    helper_args+=("$1")
    shift
    arg_count=$((arg_count - 1))
  done
  local status=0 output expected_pulls=""
  : > "$FAKE_DOCKER_LOG"
  output="$("$helper" "${helper_args[@]}" 2> "${test_root}/pull.err")" || status=$?
  assert_equal "$expected_status" "$status" "$label exit status"
  assert_equal "$expected_output" "$output" "$label stdout"
  if test "$#" -gt 0; then
    expected_pulls="$(printf '%s\n' "$@")"
    grep -Fq "Docker output for $1" "${test_root}/pull.err"
  fi
  assert_equal "$expected_pulls" "$(cat "$FAKE_DOCKER_LOG")" "$label pull order"
  printf 'PASS: %s\n' "$label"
}

check_pull() {
  local label="$1" expected_status="$2" expected_output="$3"
  shift 3
  check_pull_args "$label" "$expected_status" "$expected_output" \
    2 postgis-build-env test "$@"
}

FAKE_DOCKER_SUCCESS_REF="$primary" \
  check_pull "primary success" 0 "$primary" "$primary"
FAKE_DOCKER_SUCCESS_REF='' FAKE_DOCKER_SUCCEED_ON_CALL=2 \
  check_pull "attempt-2 recovery within primary registry" 0 "$primary" "$primary" "$primary"
FAKE_DOCKER_SUCCESS_REF="$fallback" \
  check_pull "fallback after primary retries" 0 "$fallback" "$primary" "$primary" "$fallback"
FAKE_DOCKER_SUCCESS_REF='' POSTGIS_CI_IMAGE_FALLBACK_REGISTRY=primary.example \
  check_pull "identical image tried once per retry" 42 "" "$primary" "$primary"
FAKE_DOCKER_SUCCESS_REF='' \
  check_pull "both registries exhaust retry budget" 42 "" "$primary" "$primary" "$fallback" "$fallback"
FAKE_DOCKER_SUCCESS_REF='' POSTGIS_CI_IMAGE_REGISTRY='primary.example/' \
  POSTGIS_CI_IMAGE_FALLBACK_REGISTRY='primary.example' \
  check_pull "trailing slash deduplication" 42 "" "$primary" "$primary"
FAKE_DOCKER_SUCCESS_REF="$fallback" POSTGIS_CI_IMAGE_REGISTRY='primary.example/' \
  POSTGIS_CI_IMAGE_FALLBACK_REGISTRY='fallback.example//' \
  check_pull "trailing slashes stripped on both registries" 0 "$fallback" "$primary" "$primary" "$fallback"
FAKE_DOCKER_SUCCESS_REF='' POSTGIS_CI_IMAGE_PULL_DELAY=30 \
  POSTGIS_CI_IMAGE_PULL_MAX_DELAY=0 \
  check_pull "initial delay clamped to max_delay" 42 "" "$primary" "$primary" "$fallback" "$fallback"
grep -Fq "retrying in 0s" "${test_root}/pull.err"

FAKE_DOCKER_SUCCESS_REF="$primary" POSTGIS_CI_IMAGE_PULL_ATTEMPTS=0 \
  check_pull "attempts=0 rejected" 2 ""
FAKE_DOCKER_SUCCESS_REF="$primary" POSTGIS_CI_IMAGE_PULL_ATTEMPTS=-1 \
  check_pull "attempts=-1 rejected" 2 ""
FAKE_DOCKER_SUCCESS_REF="$primary" POSTGIS_CI_IMAGE_PULL_ATTEMPTS=abc \
  check_pull "attempts=abc rejected" 2 ""
FAKE_DOCKER_SUCCESS_REF="$primary" POSTGIS_CI_IMAGE_PULL_DELAY=abc \
  check_pull "delay=abc rejected" 2 ""
FAKE_DOCKER_SUCCESS_REF="$primary" POSTGIS_CI_IMAGE_PULL_MAX_DELAY=abc \
  check_pull "max_delay=abc rejected" 2 ""
FAKE_DOCKER_SUCCESS_REF="$primary" \
  check_pull_args "empty image name rejected" 2 "" 2 "" test
FAKE_DOCKER_SUCCESS_REF="$primary" \
  check_pull_args "empty image tag rejected" 2 "" 2 postgis-build-env ""
(
  unset POSTGIS_CI_IMAGE_REGISTRY
  FAKE_DOCKER_SUCCESS_REF="$primary" \
    check_pull "unset primary registry rejected" 2 ""
)
(
  unset POSTGIS_CI_IMAGE_FALLBACK_REGISTRY
  FAKE_DOCKER_SUCCESS_REF="$primary" \
    check_pull "unset fallback registry rejected" 2 ""
)
FAKE_DOCKER_SUCCESS_REF="$primary" POSTGIS_CI_IMAGE_REGISTRY="/" \
  check_pull "slash-only primary registry rejected" 2 ""
