#!/usr/bin/env python3
"""Look up words and phrases at random places in many books, and list what went wrong.

    python3 tools_local/simulator/stress.py books/*.epub --card card --lookups 50 --readers 6

Works on copies of the card, like bad_wifi.py. Each book gets --lookups selections, a few on each of
many pages, from chapters chosen by --seed. Every selection is checked against the words on the page,
the log line it leaves, and the page that comes back when the panel closes.
"""

import argparse
import collections
import concurrent.futures
import json
import pathlib
import random
import re
import shutil
import struct
import tempfile
import threading
import time

from PIL import ImageChops

from gateway import Gateway
from reader import PROGRAM, Reader
from replay import Session, model_says, plain, prepare

ANSWER = "An answer with “quotes”, *stars*, naïve café, and a second sentence. "
RULES = [{"match": "generativelanguage", "body": model_says(ANSWER * 12)},
         {"match": "/page/summary/", "body": {"type": "standard", "title": "Example", "extract": ANSWER * 12}}]


def lines_of(words):
    lines = collections.defaultdict(list)
    for n, word in enumerate(words):
        lines[word[2]].append(n)
    return [lines[y] for y in sorted(lines)]


def choose(words, dice):
    """A kind of selection, with its first and last word."""
    usable = [n for n, word in enumerate(words) if plain(word[0])]
    if not usable:
        return None
    first = dice.choice(usable)
    kind = dice.choices(["word", "phrase", "long", "online"], [6, 3, 1, 2])[0]
    if kind in ("word", "online"):
        return kind, first, first
    last = min(first + dice.randint(1, 5 if kind == "phrase" else 45), len(words) - 1)
    return kind, first, last


class Stress:
    def __init__(self, book, card, count, seed, program):
        self.book, self.source, self.count, self.program = book, card, count, program
        self.dice = random.Random(f"{seed}{book.name}")
        self.findings, self.done, self.seconds = [], collections.Counter(), []

    def note(self, kind, **details):
        self.findings.append({"book": self.book.stem, "kind": kind, **details})

    def run(self):
        folder = pathlib.Path(tempfile.mkdtemp(prefix="stress-"))
        card = folder / "card"
        card.mkdir()
        for entry in self.source.iterdir():
            if entry.name in ("dictionaries", "fonts", "languages"):
                (card / entry.name).symlink_to(entry.resolve())
        (card / ".crosspoint").mkdir()
        shutil.copy(self.source / ".crosspoint/settings.json", card / ".crosspoint")
        place = "/books/" + self.book.name
        (card / "books").mkdir()
        shutil.copy(self.book, card / "books")
        prepare(card, [{"book": self.book.stem}], place)
        gateway = Gateway(RULES)
        threading.Thread(target=gateway.serve_forever, daemon=True).start()
        opens = 0
        try:
            while sum(self.done.values()) < self.count and opens < self.count:
                opens += 1
                log = folder / f"{opens}.log"
                try:
                    self.visit(card, gateway, log, opens)
                except Exception as error:
                    tail = log.read_text(errors="replace") if log.exists() else ""
                    fault = re.search(r"ERROR: AddressSanitizer.*?(?=\nShadow|\Z)|Assertion.*", tail, re.S)
                    self.note("stopped" if fault or "stopped" in str(error) else "stuck", error=str(error)[:200],
                              trace=(fault[0] if fault else tail)[-2500:])
        finally:
            gateway.shutdown()
            shutil.rmtree(folder)
        return self

    def visit(self, card, gateway, log, opens):
        caches = list((card / ".crosspoint").glob("epub_*"))
        if caches:
            chapter = self.dice.randrange(self.chapters(caches[0]))
            (caches[0] / "progress.bin").write_bytes(struct.pack("<HH", chapter, 0))
        with Reader(card, gateway, log=log, program=self.program) as reader:
            session = Session(reader, card / "lookup-log.jsonl")
            reader.wait("Entering activity: Home")
            time.sleep(0.3)
            if not session.page(lambda: reader.tap(240, 250)):
                return self.note("no page", chapter=opens)
            for _ in range(self.dice.randint(1, 6)):
                for _ in range(self.dice.randint(0, 4)):
                    if not session.page(lambda: reader.tap(440, 420)):
                        return None
                for _ in range(self.dice.randint(1, 3)):
                    if sum(self.done.values()) >= self.count:
                        return None
                    if picked := choose(session.words, self.dice):
                        self.look_up(session, *picked)
        return None

    @staticmethod
    def chapters(cache):
        data = (cache / "book.bin").read_bytes()
        return max(1, struct.unpack_from("<H", data, 5)[0])

    def look_up(self, session, kind, first, last):
        before, page = session.reader.shot(), list(session.words)
        wanted = " ".join(word[0] for word in page[first : last + 1])
        began = time.time()
        entry = session.select(first, last, settle=0.6)
        self.seconds.append(time.time() - began)
        self.done[kind] += 1
        if entry["outcome"] == "nothing logged":
            self.note("nothing logged", wanted=wanted, where=page[first][1:])
            raise RuntimeError("No panel")
        details = {"wanted": wanted, "got": entry["query"], "sentence": entry["sentence"], "outcome": entry["outcome"],
                   "title": entry["title"]}
        if plain(wanted) != plain(entry["query"]):
            self.note("other words", **details)
        if plain(entry["query"]) not in plain(entry["sentence"]):
            self.note("not in its sentence", **details)
        if entry["outcome"] not in ("ok", "no match"):
            self.note("dictionary failed", **details)
        self.note("lookup", **details)
        time.sleep(0.25)
        if kind == "online":
            for source in self.dice.sample(["wikipedia", "explain"], 2):
                answer = session.online(source, 20)
                if answer["outcome"] not in ("ok", "no match", "book only"):
                    self.note("online failed", source=source, **(details | {"outcome": answer["outcome"]}))
                time.sleep(0.25)
                break
        shown = session.close_panel()
        if not shown:
            self.note("no page after closing", **details)
        after = session.reader.shot()
        changed = ImageChops.difference(before, after).getbbox()
        if changed and changed[1] < 770:
            self.note("page changed", box=changed, **details)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("books", type=pathlib.Path, nargs="+")
    parser.add_argument("--card", type=pathlib.Path, required=True)
    parser.add_argument("--lookups", type=int, default=20, help="for each book")
    parser.add_argument("--readers", type=int, default=4, help="how many simulators run at once")
    parser.add_argument("--seed", default="1")
    parser.add_argument("--program", type=pathlib.Path, default=PROGRAM, help="another build of the simulator")
    parser.add_argument("--report", type=pathlib.Path, help="every lookup and finding, as JSON lines")
    options = parser.parse_args()
    totals, kinds = collections.Counter(), collections.Counter()
    with concurrent.futures.ThreadPoolExecutor(options.readers) as pool:
        runs = [pool.submit(Stress(book, options.card, options.lookups, options.seed, options.program).run)
                for book in options.books]
        for run in concurrent.futures.as_completed(runs):
            result = run.result()
            found = collections.Counter(finding["kind"] for finding in result.findings if finding["kind"] != "lookup")
            totals += result.done
            kinds += found
            slow = max(result.seconds, default=0)
            print(f"{result.book.stem[:50]:50} {sum(result.done.values()):5} lookups, slowest {slow:4.1f} s  {dict(found)}",
                  flush=True)
            if options.report:
                with open(options.report, "a") as report:
                    report.writelines(json.dumps(finding, ensure_ascii=False) + "\n" for finding in result.findings)
    print(f"{sum(totals.values())} lookups {dict(totals)}; {dict(kinds)}")


if __name__ == "__main__":
    main()
