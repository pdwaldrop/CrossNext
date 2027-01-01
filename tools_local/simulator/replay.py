#!/usr/bin/env python3
"""Repeat the lookups of a reader's /lookup-log.jsonl in the simulator and compare the outcomes.

    python3 tools_local/simulator/replay.py log.jsonl --card card --lines 409-468

The card folder needs /dictionaries, and a /.crosspoint/settings.json if the reader's own settings
should apply. The book is made from the log's sentences, unless --book names one on the card. The AI's
answers come from the log. Wikipedia's come from the log where the reader found an article and, with
--live, from Wikipedia where it did not. The card's own book list, Wi-Fi, key and log are replaced, so
give it a card made for this. A --book is searched from where the card left it, up to 60 pages on.
"""

import argparse
import html
import json
import pathlib
import re
import shutil
import threading
import time
import zipfile

from gateway import Gateway
from reader import Reader

PANEL_BUTTONS = {"wikipedia": 89, "explain": 390}


def plain(text):
    return re.sub(r"[^\w]+", "", text.replace("\u00ad", "")).lower()


def split(text):
    return [word for word in map(plain, re.split(r"\s+|(?<=[-\u2014\u2013])", text)) if word]


def model_says(text):
    return {"candidates": [{"content": {"parts": [{"text": text}]}}]}


def write_book(path, title, author, entries):
    """One chapter for each sentence, in the order of the log."""
    chapters = []
    for entry in entries:
        chapter = (entry.get("chapter") or "-", entry["sentence"] or entry["query"])
        if chapter not in chapters:
            chapters.append(chapter)
    ids = range(len(chapters))
    path.parent.mkdir(parents=True, exist_ok=True)
    page = '<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">{}</html>'
    with zipfile.ZipFile(path, "w") as book:
        book.writestr("mimetype", "application/epub+zip")
        book.writestr("META-INF/container.xml", '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
                      '<rootfiles><rootfile full-path="book.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
        book.writestr("book.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">'
                      '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="id">replay</dc:identifier>'
                      f"<dc:title>{html.escape(title)}</dc:title><dc:creator>{html.escape(author)}</dc:creator>"
                      "<dc:language>en</dc:language></metadata><manifest>"
                      '<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>'
                      + "".join(f'<item id="c{n}" href="{n}.xhtml" media-type="application/xhtml+xml"/>' for n in ids)
                      + "</manifest><spine>" + "".join(f'<itemref idref="c{n}"/>' for n in ids) + "</spine></package>")
        book.writestr("nav.xhtml", page.format('<body><nav epub:type="toc"><ol>' + "".join(
            f'<li><a href="{n}.xhtml">{html.escape(chapters[n][0])}</a></li>' for n in ids) + "</ol></nav></body>"))
        for n in ids:
            book.writestr(f"{n}.xhtml", page.format(f"<head><title>{n}</title></head><body><p>"
                                                    f"{html.escape(chapters[n][1])}</p></body>"))


def find(words, entry):
    """Where the selection stands on the page: the match whose surroundings fit the sentence best."""
    wanted, sentence = split(entry["query"]), split(entry["sentence"] or entry["query"])
    page = [(part, n) for n, word in enumerate(words) for part in split(word[0])
            if not part.isdigit() or part in sentence]
    parts = [part for part, _ in page]
    best = None
    for at in range(len(parts) - len(wanted) + 1):
        if parts[at : at + len(wanted)] != wanted:
            continue
        for start in range(len(sentence) - len(wanted) + 1):
            if sentence[start : start + len(wanted)] != wanted:
                continue
            fits = 1
            while fits <= start and fits <= at and sentence[start - fits] == parts[at - fits]:
                fits += 1
            for theirs, ours in zip(sentence[start:], parts[at:]):
                if theirs != ours:
                    break
                fits += 1
            enough = min(len(sentence), len(wanted) + 2)
            first, last = page[at][1], page[at + len(wanted) - 1][1]
            if entry["query"].split()[0] in words[first][0].replace("\u00ad", "") and (
                    fits > (best[0] if best else enough)):
                best = (fits, first, last)
    return best[1:] if best else None


class Session:
    def __init__(self, reader, log):
        self.reader, self.log = reader, log
        self.words = []

    def page(self, action):
        since = self.reader.mark()
        action()
        try:
            self.words = self.reader.words(since, 5)
        except TimeoutError:
            return False
        time.sleep(0.15)
        return True

    def go_to(self, entry, back=3, pages=60):
        """Look on this page, a few pages back, then forwards."""
        for x in [40] * back + [440] * pages:
            if found := find(self.words, entry):
                return found
            self.page(lambda: self.reader.tap(x, 420))
        return find(self.words, entry)

    def logged(self, count, timeout):
        end = time.time() + timeout
        while time.time() < end:
            lines = self.log.read_text().splitlines()
            if len(lines) > count:
                return json.loads(lines[count])
            time.sleep(0.05)
        return {"outcome": "nothing logged", "title": "", "text": "", "sentence": ""}

    def select(self, first, last, settle=1):
        """Hold the first word, pull the right handle to the last one and choose Look up."""
        count = len(self.log.read_text().splitlines())
        since = self.reader.mark()
        _, x, y, width, height = self.words[first]
        self.reader.tap(x + width / 2, y + height / 2, 800)
        self.reader.wait("Entering activity: ClipSelection", since)
        time.sleep(settle)
        if first != last:
            _, to_x, to_y, to_width, to_height = self.words[last]
            # A quick pull from the first line opens the quick settings instead.
            grip = min(x + width, 455) + 12, y + height + 21
            move = to_x + to_width / 2 - x - width / 2, to_y + to_height / 2 - y - height / 2
            self.reader.drag(grip, (grip[0] + move[0] / 2, grip[1] + move[1] / 2), (grip[0] + move[0], grip[1] + move[1]),
                             step_ms=900 if y < 60 else 120)
            time.sleep(0.3)
        x, y = look_up_button(self.reader.shot())
        self.reader.tap(x, y)
        return self.logged(count, 10)

    def ask(self, source):
        self.reader.tap(PANEL_BUTTONS[source], panel_bottom(self.reader.shot()) - 25)

    def online(self, source, timeout=60):
        count = len(self.log.read_text().splitlines())
        self.ask(source)
        return self.logged(count, timeout)

    def close_panel(self):
        shot = self.reader.shot()
        top = next(y for y in range(shot.height) if is_wide(shot, y))
        return self.page(lambda: self.reader.tap(432, top + 25))


def black_runs(line):
    """(start, length) of each run of black pixels."""
    runs, start = [], None
    for x, value in enumerate([*line, 255]):
        if value < 128 and start is None:
            start = x
        elif value >= 128 and start is not None:
            runs.append((start, x - start))
            start = None
    return runs


def look_up_button(shot):
    """The second of the boxes that appear over a selection: wide edges, one above the other, with a side between."""
    pixels = shot.load()
    edges = [[run for run in black_runs(shot.crop((0, y, shot.width, y + 1)).tobytes()) if run[1] >= 70]
             for y in range(shot.height)]
    for top, above in enumerate(edges[:-36]):
        for bottom, below in enumerate(edges[top + 36 : top + 80], top + 36):
            boxes = [(max(a, b), min(a + c, b + d)) for a, c in above for b, d in below
                     if min(a + c, b + d) - max(a, b) >= 70
                     and any(all(pixels[x, y] < 128 for y in range(top, bottom)) for x in (max(a, b), min(a + c, b + d) - 1))]
            if len(boxes) >= 2:
                return sum(boxes[1]) / 2, top + 20
    shot.save("/tmp/no-look-up-button.png")
    raise RuntimeError("No Look up button on the screen; see /tmp/no-look-up-button.png")


def is_wide(shot, y):
    return any(length > 440 for _, length in black_runs(shot.crop((0, y, shot.width, y + 1)).tobytes()))


def panel_bottom(shot):
    return next(y for y in range(shot.height - 1, 0, -1) if is_wide(shot, y))


def rules_for(entry, live, ai):
    """What the internet said when the reader asked."""
    model = "generativelanguage.googleapis.com"
    if ai:
        return [{"match": model, "live": True}, {"match": "wikipedia.org", "live": True}]
    if entry["source"] == "explain":
        return [{"match": model, "body": model_says(entry["text"])}]
    rules = [{"match": model, "body": model_says(entry.get("named", "NONE"))}]
    if entry["outcome"] == "ok":
        rules.append({"match": "/page/summary/", "body": {"type": "standard", "title": entry["title"],
                                                          "extract": entry["text"]}})
    elif live:
        rules.append({"match": "wikipedia.org", "live": True})
    return rules


def prepare(card, entries, book):
    folder = card / ".crosspoint"
    folder.mkdir(parents=True, exist_ok=True)
    if not book:
        book = "/books/Replay.epub"
        write_book(card / book[1:], entries[0]["book"], "-", entries)
        for cache in folder.glob("epub_*"):
            shutil.rmtree(cache)
    (folder / "recent.json").write_text(json.dumps({"books": [
        {"path": book, "title": entries[0]["book"], "author": "-", "coverBmpPath": ""}]}))
    (folder / "wifi.json").write_text(json.dumps({"lastConnectedSsid": "Simulator WiFi (fake)", "credentials": [
        {"ssid": "Simulator WiFi (fake)", "password": "simulator"}]}))
    (folder / "ai.json").write_text(json.dumps({"password": "simulator", "model": ""}))
    (card / "lookup-log.jsonl").write_text("")


def replay(card, entries, book=None, live=False, cache=None, shots=None, environment=None, ai=False):
    prepare(card, entries, book)
    results, previous, location = [], None, None
    gateway = Gateway(cache=cache)
    threading.Thread(target=gateway.serve_forever, daemon=True).start()
    with Reader(card, gateway, **(environment or {})) as reader:
        session = Session(reader, card / "lookup-log.jsonl")
        reader.wait("Entering activity: Home")
        time.sleep(0.3)
        session.page(lambda: reader.tap(240, 250))
        for entry in entries:
            place = (entry["sentence"], entry["query"])
            if entry["source"] == "dictionary" or place != previous:
                if location:
                    session.close_panel()
                location = session.go_to(entry)
                previous = place
                if not location:
                    results.append((entry, None))
                    continue
                answer = session.select(*location)
                time.sleep(0.3)
            if not location:
                results.append((entry, None))
                continue
            if entry["source"] != "dictionary":
                gateway.rules = rules_for(entry, live, ai)
                answer = session.online(entry["source"])
                time.sleep(0.3)
            results.append((entry, answer))
            if shots:
                shots.mkdir(parents=True, exist_ok=True)
                reader.shot(shots / f"{len(results):03}-{entry['source']}.png")
    gateway.shutdown()
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("log", type=pathlib.Path)
    parser.add_argument("--card", type=pathlib.Path, required=True)
    parser.add_argument("--lines", help="first-last, counted from 1")
    parser.add_argument("--only", help="only lookups from books whose title contains this")
    parser.add_argument("--book", help="an EPUB on the card, as the reader names it: /books/Title.epub")
    parser.add_argument("--live", action="store_true", help="ask Wikipedia where the log has no article")
    parser.add_argument("--ai", action="store_true",
                        help="ask the real Gemini and Wikipedia; the network has to put the key in x-goog-api-key")
    parser.add_argument("--cache", type=pathlib.Path, help="folder that keeps the real answers")
    parser.add_argument("--shots", type=pathlib.Path, help="folder for a picture of each answer")
    options = parser.parse_args()
    entries = [json.loads(line) for line in options.log.read_text().splitlines()]
    if options.lines:
        first, last = map(int, options.lines.split("-"))
        entries = entries[first - 1 : last]
    entries = [entry for entry in entries if (options.only or "") in entry["book"]
               and entry["source"] in ("dictionary", "wikipedia", "explain")]
    same = 0
    for logged, now in replay(options.card, entries, options.book, options.live, options.cache, options.shots,
                              ai=options.ai):
        differs = ["not found in the book"] if now is None else [
            f"{field}: {logged.get(field)!r} on the reader, {now.get(field)!r} here"
            for field in ("query", "outcome", "title", "named", "sentence", "text", "chapter")
            if logged.get(field) != now.get(field)]
        same += not differs
        print(f"{'same  ' if not differs else 'DIFFER'} {logged['source']:10} {logged['query'][:60]}")
        for difference in differs:
            print(f"         {difference[:300]}")
    print(f"{same} of {len(entries)} the same")


if __name__ == "__main__":
    main()
