"""Run the simulated X4 Pro from a script: open a book, tap words, read the log, take pictures."""

import os
import pathlib
import re
import subprocess
import tempfile
import time

from PIL import Image

REPO = pathlib.Path(__file__).resolve().parents[2]
PROGRAM = REPO / ".pio/build/simulator_x4_pro/program"


class Reader:
    def __init__(self, card, gateway=None, log=None, program=PROGRAM, **environment):
        self.folder = pathlib.Path(tempfile.mkdtemp(prefix="reader-"))
        self.log = pathlib.Path(log) if log else self.folder / "sim.log"
        control = self.folder / "control"
        os.mkfifo(control)
        env = {
            **os.environ,
            "CROSSPOINT_SIM_SD": str(pathlib.Path(card).resolve()),
            "CROSSPOINT_SIM_CONTROL": str(control),
            "CROSSPOINT_SIM_HIDDEN": "1",
            "SDL_VIDEODRIVER": "dummy",
            "SDL_RENDER_DRIVER": "software",
            **environment,
        }
        if gateway:
            env["CROSSPOINT_SIM_GATEWAY"] = gateway.address
        self.output = open(self.log, "wb")
        self.process = subprocess.Popen([program], cwd=self.folder, env=env, stdout=self.output, stderr=self.output)
        self.control = os.open(control, os.O_RDWR)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def close(self):
        if self.process.poll() is None:
            self.send("QUIT")
            try:
                self.process.wait(5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        os.close(self.control)
        self.output.close()

    def send(self, action):
        os.write(self.control, (action + "\n").encode())

    def text(self, since=0):
        with open(self.log, "rb") as log:
            log.seek(since)
            return log.read().decode("utf-8", "replace")

    def mark(self):
        return self.log.stat().st_size

    def wait(self, pattern, since=0, timeout=20):
        end = time.time() + timeout
        while time.time() < end:
            if found := re.search(pattern, self.text(since)):
                return found
            if self.process.poll() is not None:
                raise RuntimeError(f"The simulator stopped ({self.process.returncode}); see {self.log}")
            time.sleep(0.05)
        raise TimeoutError(f"{pattern!r} not in {self.log} after {timeout} s")

    def tap(self, x, y, hold_ms=100):
        self.send(f"TAP:{int(x)},{int(y)},{hold_ms}")

    def swipe(self, x1, y1, x2, y2, ms=250):
        self.send(f"SWIPE:{int(x1)},{int(y1)},{int(x2)},{int(y2)},{ms}")

    def drag(self, *points, step_ms=120):
        """Touch the first point, pass through the others and lift at the last."""
        for n, (x, y) in enumerate(points):
            self.send(f"{'MOVE' if n else 'TOUCH'}:{int(x)},{int(y)}")
            time.sleep(step_ms / 1000)
        self.send(f"LIFT:{int(points[-1][0])},{int(points[-1][1])}")

    def press(self, button, hold_ms=80):
        self.send(f"{button}:{hold_ms}")

    def words(self, since=0, timeout=20):
        """The words of the newest page drawn after `since`, each with its box."""
        self.wait(r"\[SIM\] page end", since, timeout)
        page = self.text(since).rsplit("[SIM] page end", 1)[0].rsplit("[SIM] page\n", 1)[-1]
        return [(word, int(x), int(y), int(w), int(h))
                for x, y, w, h, word in re.findall(r"\[SIM\] word (-?\d+) (-?\d+) (\d+) (\d+) (.*)", page)]

    def shot(self, path=None):
        """What the panel shows, at its own 480x800."""
        since = self.mark()
        bitmap = self.folder / "shot.bmp"
        self.send(f"SHOT:{bitmap}")
        self.wait(r"Saved screenshot", since)
        image = Image.open(bitmap).convert("L")
        image = image.resize((480, 800), Image.NEAREST) if image.height > image.width else image
        if path:
            image.save(path)
        return image
