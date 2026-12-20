#!/usr/bin/env bash
set -eu

if test "$#" -ne 2 || test -z "$1" || test -z "$2"; then
  echo "usage: $0 IMAGE_NAME IMAGE_TAG" >&2
  exit 2
fi

strip_trailing_slashes() {
  local value="$1"
  while test "${value%/}" != "$value"; do
    value="${value%/}"
  done
  printf '%s' "$value"
}

validate_positive_int() {
  local name="$1" value="$2"
  if ! [[ "$value" =~ ^[1-9][0-9]*$ ]]; then
    printf '%s must be a positive integer, got: %s\n' "$name" "$value" >&2
    exit 2
  fi
}

validate_non_negative_int() {
  local name="$1" value="$2"
  if ! [[ "$value" =~ ^(0|[1-9][0-9]*)$ ]]; then
    printf '%s must be a non-negative integer, got: %s\n' "$name" "$value" >&2
    exit 2
  fi
}

primary_registry="$(strip_trailing_slashes "${POSTGIS_CI_IMAGE_REGISTRY:-}")"
fallback_registry="$(strip_trailing_slashes "${POSTGIS_CI_IMAGE_FALLBACK_REGISTRY:-}")"
if test -z "$primary_registry"; then
  echo "POSTGIS_CI_IMAGE_REGISTRY must be non-empty" >&2
  exit 2
fi
if test -z "$fallback_registry"; then
  echo "POSTGIS_CI_IMAGE_FALLBACK_REGISTRY must be non-empty" >&2
  exit 2
fi

attempts="${POSTGIS_CI_IMAGE_PULL_ATTEMPTS:-3}"
initial_delay="${POSTGIS_CI_IMAGE_PULL_DELAY:-15}"
max_delay="${POSTGIS_CI_IMAGE_PULL_MAX_DELAY:-${initial_delay}}"
validate_positive_int "POSTGIS_CI_IMAGE_PULL_ATTEMPTS" "$attempts"
validate_non_negative_int "POSTGIS_CI_IMAGE_PULL_DELAY" "$initial_delay"
validate_non_negative_int "POSTGIS_CI_IMAGE_PULL_MAX_DELAY" "$max_delay"

primary="${primary_registry}/$1:$2"
fallback="${fallback_registry}/$1:$2"

pull_image() {
  local image="$1" attempt status
  local delay="$initial_delay"
  if test "$delay" -gt "$max_delay"; then
    delay="$max_delay"
  fi

  printf 'Pulling CI image %s\n' "$image" >&2
  for ((attempt = 1; ; attempt++)); do
    if docker pull "$image" >&2; then
      return 0
    else
      status=$?
    fi
    if test "$attempt" -ge "$attempts"; then
      printf 'Pull failed for %s after %s attempts (exit %s)\n' \
        "$image" "$attempt" "$status" >&2
      return "$status"
    fi
    printf 'Pull failed (exit %s), retrying in %ss (%s/%s)\n' \
      "$status" "$delay" "$attempt" "$attempts" >&2
    sleep "$delay"
    delay=$((delay * 2))
    if test "$delay" -gt "$max_delay"; then
      delay="$max_delay"
    fi
  done
}

for image in "$primary" "$fallback"; do
  if pull_image "$image"; then
    printf '%s\n' "$image"
    exit 0
  else
    status=$?
  fi
  if test "$primary" = "$fallback"; then
    break
  fi
done
exit "$status"
