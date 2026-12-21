# Maatje pet firmware (Sticky)

A separate firmware image for the Sticky that turns it into a hatch-and-raise
pet for a young child. It boots straight into the pet; the reader, the apps
menu and the CrossMux settings are never shown. It is built from this repo
(env `sticky-maatje`, flag `MAATJE_PET`) so it shares the Sticky's display,
touch, microphone, buzzer, Wi-Fi and TLS code, and Maatje's Gemini screens.

```
pio run -e sticky-maatje -t upload
powershell -ExecutionPolicy Bypass -File tools\sticky\build-windows.ps1 -Env sticky-maatje -Upload -Port COM12
```

## The pet

- **Egg**: tap it (or click the AI button) eight times; it cracks, hatches,
  and asks for a name (on-screen keyboard; empty gives "Maatje").
- **Needs**: food, fun and energy, 0 to 100, shown as bars. They drift with
  real time, also while the device sleeps: on screen it gets hungrier and
  more tired, asleep it refills energy. Gaps longer than 36 hours count as 36,
  so a holiday never starves it. Every 3 to 5 hours it may poo (up to three);
  tap a poo to clean it. The pet never dies or leaves: at 0 it looks sad and
  asks for help.
- **Eat**: Maths, German, Football or Fun facts (Maatje's quizzes). Each star
  earned is 8 food.
- **Play**: Penalties (five kicks each; the pet keeps goal, then shoots and
  the child dives), Story (Maatje's choose-your-own adventure), Joke, Riddle.
- **Chat**: Maatje's chat, as the pet: Gemini is told the pet's name, stage
  and mood. Hold the AI button to talk to it from the room. The pet itself
  (its name, the dragon) answers: it thinks with a thought cloud, listens
  with its excited pose. **Wissen** (top right, tap twice) clears the
  conversation; what the pet remembers about the child (`profiel.txt`, facts)
  stays.
- **Sleep**: puts the device to sleep. The panel shows the pet asleep; the AI
  button wakes it. The normal auto-sleep timeout does the same.
- **Growing**: Baby, Pupil (25 XP and 1 day), Junior (90 XP, 4 days),
  Champion (220 XP, 10 days). XP comes from stars, chats, stories, clean-ups
  and penalty goals and saves. Each stage looks different (sprout, football
  antenna, ears and sweatband, crown, cape and medal).
- After 20:00 and before 06:00 it is sleepy and suggests bedtime.

## Parents

Hold **Up**, then also the **AI button**, for 5 seconds: the parent screen.

- **Wi-Fi network**: pick or join a network.
- **Phone page**: File Transfer. Its `/applab` page takes the Gemini key; the
  SD card holds `/.crosspoint/maatje/profiel.txt` (what the pet knows about
  the child).
- **Firmware from SD card**: install a `.bin` copied to the card (use this to
  go back to normal CrossMux too).
- **Sound** on/off, **New egg** (tap twice), and the key, Wi-Fi, XP and
  battery status.

Recovery: the usual Up + power at boot opens the SD firmware picker.

## Files

`/.crosspoint/maatje/pet.json` (the pet) next to Maatje's `state.json`,
`profiel.txt` and App Lab's Gemini key. Deleting `pet.json` gives a new egg.

## Serial test hooks

`CMD:PET_TAP x y` (room, menus, penalties), `CMD:PARENT_TAP x y`,
`CMD:PET_PARENT`, `CMD:PET_RESET`, `CMD:GEMINI_MODEL [id]` (set or show the model), plus Maatje's `CMD:MAATJE_TAP`,
`CMD:MAATJE_SAY` and `CMD:SCREENSHOT` (see [maatje.md](maatje.md)).
`PET_TAP -1 -1` and `MAATJE_TAP -1 -1` log the buttons on the current screen
(`BTN screen=… id=… x=… y=…`), and `CMD:CRASH_REPORT` prints
`/crash_report.txt` from the card.

`python tools/sticky/pet_soak.py --rounds 3` uses these to go through every
screen (jokes, riddles, the four quizzes, penalties, a story, chat, the parent
screen) round after round, times each step, and on a crash waits for the
reboot and saves the crash report next to the serial log and screenshots.
`--crash-report` only prints the report.

Code: `src/activities/pet/` (PetModel is plain logic with host tests in
`test/pet_model`).

## Artwork

The pet is Maatje, a little dragon that hatches from a spotted egg and grows
from a baby with an eggshell hat to a kid with a football scarf, a junior in
a number 8 shirt and sweatband, and a champion with a crown, cape and medal.
Each stage has six poses (happy, excited, sad, sleepy, eating, asleep). The
room, the night scene, the egg in its nest and the icons are illustrated too.

The sources in `tools/sticky/pet_art/src/` were drawn with Gemini
(`gemini-3-pro-image`) as black line art and stored as 1-bit PNGs.
`tools/sticky/pet_art/pet_art.py` scales them, thresholds them, adds a mask
(the inside of the pet is opaque, with a thin white halo, so it covers the
room) and writes `src/activities/pet/PetSprites.cpp/.h` as run-length data
(about 170 KB of flash). Run it after changing a source or a size;
`--mockup DIR` also renders previews of the room and sleep screens.
