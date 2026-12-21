# Source from tests that use the public DNGIO fixtures.
verify_fixtures() {
  local name checksum fixture
  for fixture in "$@"; do
    read -r checksum name < <(grep -F "  $fixture" "$root/tests/fixtures.sha256")
    if ! (cd "$fixtures" && printf '%s  %s\n' "$checksum" "$name" | sha256sum --check --quiet); then
      echo "Missing or invalid fixture $fixture. Run bash tests/fetch-fixtures.sh or supply a verified fixture directory." >&2
      return 1
    fi
  done
}
