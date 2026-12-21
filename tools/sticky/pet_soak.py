"""Soak test for the Maatje pet firmware: drives every screen over USB serial.

  python tools/sticky/pet_soak.py [--port COM12] [--rounds 3] [--out DIR] [--hatch]
  python tools/sticky/pet_soak.py --crash-report     just print /crash_report.txt

Uses the serial test hooks (see docs/maatje-pet.md): PET_TAP -1 -1 and
MAATJE_TAP -1 -1 list the buttons on the current screen, so the script taps by
button id instead of by fixed coordinates. Every step is timed; a reboot or
panic stops the run, waits for the device to come back and saves the crash
report next to the full log. Needs pyserial and Pillow.

It plays with the pet on the card in the device (feeds it, earns XP), so use a
test card if the child's pet should stay untouched. It never sleeps the device
or resets the pet.
"""
import argparse
import os
import random
import re
import sys
import time

import serial

# PetActivity::Screen and ::Btn (src/activities/pet/PetActivity.h)
PET_ROOM, PET_FEED, PET_PLAY, PET_PENALTY = range(4)
(P_FEED, P_PLAY, P_CHAT, P_SLEEP, P_CREATURE, P_EGG, P_POOP0, P_POOP1, P_POOP2, P_MATH, P_GERMAN, P_FOOTBALL,
 P_FACTS, P_PENALTY, P_STORY, P_JOKE, P_RIDDLE, P_BACK, P_LEFT, P_MIDDLE, P_RIGHT, P_NEXT, P_AGAIN) = range(23)

# MaatjeActivity::Screen, ::Phase and ::Btn (src/activities/apps/maatje/MaatjeActivity.h)
M_HOME, M_CHAT, M_QUIZ, M_QUIZ_DONE, M_STORY_PICK, M_STORY = range(6)
M_IDLE = 0
M_CHOICE0, M_NEXT = 10, 14
M_THEME0 = 18

CRASH_MARKERS = ("Guru Meditation", "abort() was called", "Backtrace:", "rst:0x", "ESP-ROM:", "Stack canary",
                 "assert failed", "System Crash")


class Device:
    def __init__(self, port, log_path):
        self.port = port
        self.log = open(log_path, "a", encoding="utf-8")
        self.lines = []
        self.crashed = None
        self.min_heap = None
        self.s = self._open()

    def _open(self):
        s = serial.Serial()
        s.port = self.port
        s.baudrate = 115200
        s.timeout = 0.1
        s.dtr = False  # don't reset the board on open
        s.rts = False
        s.open()
        return s

    def reopen(self, seconds=30):
        """After a reboot the USB serial port disappears for a moment."""
        end = time.time() + seconds
        try:
            self.s.close()
        except Exception:
            pass
        while time.time() < end:
            try:
                self.s = self._open()
                return True
            except Exception:
                time.sleep(1)
        return False

    def note(self, text):
        line = f"[soak {time.strftime('%H:%M:%S')}] {text}"
        print(line, flush=True)
        self.log.write(line + "\n")
        self.log.flush()

    def pump(self, seconds, until=None):
        """Reads log lines for up to `seconds`; returns the line matching `until` (a regex) or None."""
        end = time.time() + seconds
        buf = b""
        while time.time() < end:
            try:
                chunk = self.s.read(4096)
            except serial.SerialException:
                self.crashed = self.crashed or "serial port lost (reboot?)"
                return None
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                line = raw.decode("utf-8", "replace").rstrip()
                self.lines.append(line)
                self.log.write(line + "\n")
                if any(m in line for m in CRASH_MARKERS) and not self.crashed:
                    self.crashed = line
                m = re.search(r"\[MEM\] Free: (\d+) bytes", line)
                if m:
                    free = int(m.group(1))
                    self.min_heap = free if self.min_heap is None else min(self.min_heap, free)
                if until and re.search(until, line):
                    self.log.flush()
                    return line
        self.log.flush()
        return None

    def cmd(self, text, settle=0.3):
        self.s.write(("CMD:" + text + "\n").encode())
        self.pump(settle)

    def buttons(self, who):
        """Lists the buttons of the pet ("PET") or Maatje ("MAATJE"); None if that screen isn't active."""
        start = len(self.lines)
        self.s.write(f"CMD:{who}_TAP -1 -1\n".encode())
        end_line = self.pump(2.5, until=rf"\[{who}\] BTN end")
        if end_line is None:
            return None
        out = {"screen": None, "phase": 0, "ids": {}}
        for line in self.lines[start:]:
            m = re.search(rf"\[{who}\] BTN screen=(\d+)(?: phase=(\d+))? id=(\d+) x=(-?\d+) y=(-?\d+)", line)
            if m:
                out["screen"] = int(m.group(1))
                out["phase"] = int(m.group(2) or 0)
                out["ids"][int(m.group(3))] = (int(m.group(4)), int(m.group(5)))
        m = re.search(r"BTN end screen=(\d+) phase=(\d+)", end_line)
        if m:
            out["screen"] = int(m.group(1))
            out["phase"] = int(m.group(2))
        return out

    def where(self):
        pet = self.buttons("PET")
        if pet is not None:
            return "pet", pet
        maatje = self.buttons("MAATJE")
        if maatje is not None:
            return "maatje", maatje
        return None, None

    def tap(self, who, xy, settle=1.0):
        self.cmd(f"{who}_TAP {xy[0]} {xy[1]}", settle)

    def key(self, name, settle=0.8):
        self.cmd(f"KEY {name}", settle)

    def wait_maatje_idle(self, timeout=100):
        """Waits until Maatje's request (Wi-Fi + Gemini) is done; returns (seconds, buttons)."""
        t0 = time.time()
        while time.time() - t0 < timeout and not self.crashed:
            self.pump(2.5)
            b = self.buttons("MAATJE")
            if b is not None and b["phase"] == M_IDLE:
                return time.time() - t0, b
        return time.time() - t0, None

    def shot(self, path):
        self.pump(0.3)
        self.s.reset_input_buffer()
        self.s.write(b"CMD:SCREENSHOT\n")
        data = b""
        end = time.time() + 15
        while time.time() < end and b"SCREENSHOT_START:" not in data:
            data += self.s.read(4096)
        if b"SCREENSHOT_START:" not in data:
            return False
        start = data.index(b"SCREENSHOT_START:")
        nl = data.index(b"\n", start)
        size = int(data[start + 17:nl])
        payload = data[nl + 1:]
        # Other tasks may log while the frame streams; read up to the end
        # marker and drop those lines, or the picture comes out shifted.
        while b"SCREENSHOT_END" not in payload and time.time() < end:
            payload += self.s.read(4096)
        if b"SCREENSHOT_END" in payload:
            payload = payload[:payload.rindex(b"SCREENSHOT_END")]
        payload = re.sub(rb"\[\d+\] \[(?:INF|WRN|ERR|DBG)\] \[[A-Z_]+\] [^\n]*\n", b"", payload)
        from PIL import Image

        width = 800
        img = Image.frombytes("1", (width, size * 8 // width), payload[:size])
        img.rotate(-90, expand=True).save(path)
        return True

    def crash_report(self):
        self.s.write(b"CMD:CRASH_REPORT\n")
        start = len(self.lines)
        if self.pump(6, until=r"CRASH_REPORT_END|CRASH_REPORT_NONE") is None:
            return None
        text = "\n".join(self.lines[start:])
        if "CRASH_REPORT_NONE" in text:
            return ""
        return text.split("CRASH_REPORT_START", 1)[-1].split("CRASH_REPORT_END", 1)[0].strip()


class Soak:
    def __init__(self, dev, out):
        self.dev = dev
        self.out = out
        self.results = []  # (step, seconds, status)
        self.step = ""
        self.shots = 0

    def shot(self, name):
        self.shots += 1
        self.dev.shot(os.path.join(self.out, f"{self.shots:03d}_{name}.png"))

    def check(self):
        if self.dev.crashed:
            raise RuntimeError(self.dev.crashed)

    def run_step(self, name, fn):
        self.step = name
        self.dev.note(f"--- {name}")
        t0 = time.time()
        status = fn() or "ok"
        self.check()
        self.results.append((name, time.time() - t0, status))
        self.dev.note(f"    {name}: {status} ({time.time() - t0:.0f} s)")

    def to_room(self):
        for _ in range(8):
            who, b = self.dev.where()
            if who == "pet" and b["screen"] == PET_ROOM:
                return b
            if who == "pet" and P_BACK in b["ids"]:
                self.dev.tap("PET", b["ids"][P_BACK])
            else:
                self.dev.key("BACK", 1.5)
            self.check()
        raise RuntimeError("could not get back to the room")

    def open_menu(self, menu_btn, item):
        b = self.to_room()
        self.dev.tap("PET", b["ids"][menu_btn])
        b = self.dev.buttons("PET")
        self.dev.tap("PET", b["ids"][item], 2.0)

    def maatje_error(self):
        """The last Maatje error in the log since the step began, if any."""
        for line in reversed(self.dev.lines[-200:]):
            if "Gemini reply not usable" in line or "OOM" in line:
                return line.split("]")[-1].strip()
        return None

    # --- steps ---

    def hatch(self):
        b = self.to_room()
        if P_EGG not in b["ids"]:
            return "already hatched"
        for _ in range(8):
            self.dev.tap("PET", b["ids"][P_EGG], 1.2)
        self.dev.pump(6)
        self.shot("hatch")
        self.dev.key("BACK", 3)  # name keyboard: cancel gives the default name
        return None

    def room(self):
        b = self.to_room()
        if P_EGG in b["ids"]:
            raise RuntimeError("still an egg: run with --hatch")
        self.dev.tap("PET", b["ids"][P_CREATURE], 1.5)
        for poop in (P_POOP2, P_POOP1, P_POOP0):
            b = self.dev.buttons("PET")
            if b and poop in b["ids"]:
                self.dev.tap("PET", b["ids"][poop], 1.5)
        self.shot("room")

    def quiz(self, item, name):
        self.open_menu(P_FEED, item)
        secs, b = self.dev.wait_maatje_idle()
        if b is None:
            return f"no quiz after {secs:.0f} s"
        answered = 0
        for _ in range(8):
            if b["screen"] != M_QUIZ:
                break
            if M_CHOICE0 not in b["ids"]:
                break
            self.dev.tap("MAATJE", b["ids"][random.choice([i for i in range(M_CHOICE0, M_CHOICE0 + 4)
                                                             if i in b["ids"]])], 1.5)
            answered += 1
            b = self.dev.buttons("MAATJE")
            if b and M_NEXT in b["ids"]:
                self.dev.tap("MAATJE", b["ids"][M_NEXT], 1.5)
            else:
                self.dev.key("CONFIRM", 1.5)
            secs2, b = self.dev.wait_maatje_idle()
            if b is None:
                return f"stuck after {answered} answers"
        self.shot(name)
        err = self.maatje_error()
        return f"{answered} answers, first reply {secs:.0f} s" + (f", ERROR {err}" if err else "")

    def penalties(self):
        self.open_menu(P_PLAY, P_PENALTY)
        kicks = 0
        for _ in range(30):
            b = self.dev.buttons("PET")
            if b is None or b["screen"] != PET_PENALTY:
                return f"left the game after {kicks} kicks"
            if P_LEFT in b["ids"]:
                self.dev.tap("PET", b["ids"][random.choice([P_LEFT, P_MIDDLE, P_RIGHT])], 2.5)
                kicks += 1
            elif P_NEXT in b["ids"]:
                self.dev.tap("PET", b["ids"][P_NEXT], 1.5)
            elif P_AGAIN in b["ids"]:
                break
        self.shot("penalties")
        return f"{kicks} kicks"

    def chatlike(self, item, name):
        self.open_menu(P_PLAY, item)
        secs, b = self.dev.wait_maatje_idle()
        self.shot(name)
        if b is None:
            return f"no reply after {secs:.0f} s"
        err = self.maatje_error()
        return f"reply in {secs:.0f} s" + (f", ERROR {err}" if err else "")

    def story(self):
        self.open_menu(P_PLAY, P_STORY)
        secs, b = self.dev.wait_maatje_idle()
        if b and b["screen"] == M_STORY_PICK and M_THEME0 in b["ids"]:
            self.dev.tap("MAATJE", b["ids"][M_THEME0], 1.5)
            secs, b = self.dev.wait_maatje_idle()
        pages = 0
        while b and b["screen"] == M_STORY and M_CHOICE0 in b["ids"] and pages < 4:
            self.dev.tap("MAATJE", b["ids"][M_CHOICE0], 1.5)
            secs, b = self.dev.wait_maatje_idle()
            pages += 1
        self.shot("story")
        err = self.maatje_error()
        return f"{pages} pages" + (f", ERROR {err}" if err else "")

    def chat(self):
        b = self.to_room()
        self.dev.tap("PET", b["ids"][P_CHAT], 2.0)
        self.dev.cmd("MAATJE_SAY Vertel een korte mop over een draak", 1.0)
        secs, b = self.dev.wait_maatje_idle()
        self.shot("chat")
        if b is None:
            return f"no reply after {secs:.0f} s"
        err = self.maatje_error()
        return f"reply in {secs:.0f} s" + (f", ERROR {err}" if err else "")

    def parent(self):
        self.to_room()
        self.dev.cmd("PET_PARENT", 2.0)
        self.shot("parent")
        self.dev.key("BACK", 2.0)

    def sleep_preview(self):
        self.to_room()
        self.dev.cmd("PET_SLEEP_PREVIEW", 4.0)
        self.shot("sleep")
        self.dev.key("BACK", 3.0)

    def run(self, rounds, hatch):
        if hatch:
            self.run_step("hatch", self.hatch)
        for r in range(1, rounds + 1):
            self.dev.note(f"=== round {r}/{rounds}")
            self.run_step("room", self.room)
            self.run_step("joke", lambda: self.chatlike(P_JOKE, "joke"))
            self.run_step("riddle", lambda: self.chatlike(P_RIDDLE, "riddle"))
            self.run_step("math", lambda: self.quiz(P_MATH, "math"))
            self.run_step("german", lambda: self.quiz(P_GERMAN, "german"))
            self.run_step("football", lambda: self.quiz(P_FOOTBALL, "football"))
            self.run_step("facts", lambda: self.quiz(P_FACTS, "facts"))
            self.run_step("penalties", self.penalties)
            self.run_step("story", self.story)
            self.run_step("chat", self.chat)
            self.run_step("parent", self.parent)
        self.run_step("back to room", lambda: self.to_room() and None)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=os.environ.get("STICKY_PORT", "COM12"))
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--out", default="soak-" + time.strftime("%Y%m%d-%H%M%S"))
    ap.add_argument("--hatch", action="store_true", help="hatch the egg first (name: default)")
    ap.add_argument("--crash-report", action="store_true", help="only print /crash_report.txt")
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    dev = Device(args.port, os.path.join(args.out, "serial.log"))

    if args.crash_report:
        report = dev.crash_report()
        print(report if report else "(no crash report on the card)")
        return 0

    soak = Soak(dev, args.out)
    t0 = time.time()
    failed = None
    try:
        soak.run(args.rounds, args.hatch)
    except (RuntimeError, KeyError) as e:
        failed = f"{soak.step}: {e}"
        dev.note(f"FAILED in {failed}")
        if dev.crashed:
            dev.note("waiting for the device to reboot, then reading the crash report")
            dev.reopen(30)
            dev.pump(12)
            report = dev.crash_report()
            if report:
                with open(os.path.join(args.out, "crash_report.txt"), "w", encoding="utf-8") as f:
                    f.write(report)
                dev.note("crash report saved")

    print("\nStep                 Seconds  Result")
    for name, secs, status in soak.results:
        print(f"{name:20s} {secs:7.0f}  {status}")
    print(f"\n{len(soak.results)} steps in {(time.time() - t0) / 60:.1f} min; lowest free heap seen: "
          f"{dev.min_heap if dev.min_heap is not None else 'n/a'} bytes")
    print(f"Log and screenshots: {os.path.abspath(args.out)}")
    if failed:
        print(f"FAILED: {failed}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
