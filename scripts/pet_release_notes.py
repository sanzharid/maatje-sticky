"""Prints the release notes for a pet firmware tag from docs/CHANGELOG-pet.md.

    python scripts/pet_release_notes.py v1.0.0

Takes the section under the heading "## v1.0.0" up to the next "## " heading,
and appends how to install the release.
"""
import pathlib
import sys

INSTALL = """
### Install

- **Already running Sticky Dragon 1.0.0 or later:** hold the AI button and Up for 5 seconds to open the
  parents' screen, then tap *Online bijwerken*.
- **USB:** flash `sticky-dragon-full.bin` at `0x0`, for example with
  https://espressif.github.io/esptool-js/ or
  `python -m esptool --chip esp32s3 write-flash 0x0 sticky-dragon-full.bin`.

Checksums are in `SHA256SUMS.txt`.
"""


def notes_for(tag: str, changelog: str) -> str:
    lines = changelog.splitlines()
    out, inside = [], False
    for line in lines:
        if line.startswith('## '):
            if inside:
                break
            inside = line[3:].strip().split()[0] == tag
            continue
        if inside:
            out.append(line)
    return '\n'.join(out).strip()


def main() -> None:
    tag = sys.argv[1]
    path = pathlib.Path(__file__).resolve().parent.parent / 'docs' / 'CHANGELOG-pet.md'
    body = notes_for(tag, path.read_text(encoding='utf-8')) if path.exists() else ''
    print((body or f'Sticky Dragon {tag}.') + '\n' + INSTALL)


if __name__ == '__main__':
    main()
