# Sticky Dragon (Maatje pet) changelog

Releases are published from tags `v<version>` (see `docs/releases.md`). The
section for a tag becomes its GitHub release notes.

## v1.0.0

First public release of the pet firmware.

- Online updates: the parents' screen checks this repository's GitHub Releases and installs the
  newest firmware over Wi-Fi, with GitHub's certificate checked.
- Works offline: German vocabulary from a built-in word list, maths, built-in jokes and riddles,
  and replays of earlier Football and Fun-facts quizzes when there is no internet.
- Phone hotspots: falls back to public DNS when the hotspot's DNS doesn't answer, keeps the radio
  awake during requests and retries a failed connection once.
- Saved networks: tries the last network first, then the others in turn.
