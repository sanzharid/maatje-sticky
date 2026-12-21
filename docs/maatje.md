# Maatje

A friendly assistant for a young child, on Gemini. Apps → **Maatje** (first in
the list).

| Tile | What it does |
|---|---|
| **Kletsen** (Chat) | Talk or type to Maatje. Hold the AI button to talk (when *AI button: hold* is "Talk to Maatje"), or tap **Praat** and tap again to stop. **Mop!** and **Raadsel** ask for a joke or a riddle. |
| **Duits** | Five German questions for a beginner, with the word's article and a mini sentence after each answer. |
| **Voetbal** | Five football questions: rules, positions, clubs, Oranje. |
| **Rekenen** | Five sums made on the device (no Wi-Fi needed): + to 20, ± to 100, the times tables, then divisions. |
| **Weetjes** | Five fun-fact questions: animals, space, the body, the Netherlands, games. |
| **Verhaal** | A choose-your-own adventure with the child as the hero; about six pages, then a happy ending. |

Each right answer earns a star, a perfect round two more and a finished story
three. Stars climb through ranks (Rookie, Talent, Basisspeler, Aanvoerder,
Topscorer, Legende). Each quiz topic has a level from 1 to 5 that goes up after
4/5 or better and down after 2/5 or worse. The buzzer plays a short tune for
right and wrong answers; **Geluid** on the home screen turns it off.

## Setup

1. **Gemini key**: Maatje uses App Lab's key (App Lab → settings, or the phone
   page `/applab` in File Transfer). Over USB, send `CMD:GEMINI_KEY <key>` on
   the serial console. Model: App Lab's model (default `gemini-4-hydrogen`).
2. **Wi-Fi**: the device's saved network. With none saved, the first request
   opens the Wi-Fi picker.
3. **AI button**: Settings → Controls → *AI button: hold* → **Talk to Maatje**
   (or `CMD:MAATJE_HOLD` over USB).
4. **About the child**: edit `/.crosspoint/maatje/profiel.txt` on the SD card
   (File Transfer). It is written on first start with a default; everything in
   it goes into every Gemini request, so keep it to what Maatje should know.
   UI labels follow the device language; set it to Nederlands for a Dutch child.

## What is stored

`/.crosspoint/maatje/state.json`: the child's name (when they tell Maatje),
up to 12 short facts Maatje was asked to remember, the last 10 chat turns,
stars, levels and the last 15 questions per topic (so they are not repeated).
Delete the file to start over.

## Privacy and safety

- Requests go straight from the device to `generativelanguage.googleapis.com`
  over HTTPS with certificate and hostname checks (App Lab's `GeminiJob`).
- Sent: the profile, name, remembered facts, recent chat, and the child's
  voice clip for a spoken turn (Gemini transcribes it; nothing else does).
  Use a key from a billed project: Google does not use paid-tier API data to
  train its models.
- The system instruction (`MaatjeProtocol.cpp`) keeps replies short, plain,
  kind and age-appropriate, sends worries (bullying, danger, illness, secrets)
  to a parent or teacher, and never asks for addresses, passwords or photos.
  Gemini's own safety filters apply on top; a blocked reply shows a "ask Mum
  or Dad" line.

## Serial test hooks

`CMD:MAATJE` opens the app, `CMD:MAATJE_TAP <x> <y>` taps at logical
coordinates, `CMD:MAATJE_SAY <text>` sends a chat line, `CMD:SCREENSHOT` dumps
the frame buffer (panel orientation: rotate −90° for the portrait view),
`CMD:MAATJE_RESET` clears stars, levels, name, facts and chat (send it with
Maatje closed; the profile stays). On the Sticky these commands are read from
UART0 (the USB-C serial bridge), where its logs go.
