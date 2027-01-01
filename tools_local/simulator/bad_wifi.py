#!/usr/bin/env python3
"""Look one word up on slow, broken and refused Wi-Fi, and say what the reader did and how soon.

    python3 tools_local/simulator/bad_wifi.py --card card

Takes the same kind of card as replay.py, and works on copies of it.
"""

import argparse
import concurrent.futures
import pathlib
import shutil
import tempfile
import threading
import time

from gateway import Gateway
from replay import Session, model_says, prepare
from reader import Reader

WORD = {"book": "Replay", "chapter": "I", "query": "Croesus", "sentence": "They were as rich as Croesus."}
ANSWER = {"match": "generativelanguage", "body": model_says("Croesus was a king of Lydia. " * 20)}
NAMED = {"match": "generativelanguage", "body": model_says("Croesus")}
ARTICLE = {"match": "/page/summary/", "body": {"type": "standard", "title": "Croesus", "extract": "Croesus was a king."}}
CASES = {
    "good": [ANSWER],
    "slow answer, 8 s": [ANSWER | {"delay_ms": 8000}],
    "answer never starts": [ANSWER | {"delay_ms": 120000}],
    "answer crawls": [ANSWER | {"trickle_ms": 4000}],
    "answer cut off": [ANSWER | {"cut_after": 100}],
    "first connection stalls": [{"match": "generativelanguage", "handshake_ms": 120000, "times": 1}, ANSWER],
    "every connection stalls": [{"match": "generativelanguage", "handshake_ms": 120000}],
    "refused": [{"match": "generativelanguage", "refuse": True}],
    "too many requests": [{"match": "generativelanguage", "status": 429, "body": "{}"}],
    "server error": [{"match": "generativelanguage", "status": 503, "body": "{}"}],
    "no Wi-Fi": {"CROSSPOINT_SIM_WIFI_CONNECT": "timeout"},
    "little memory": {"CROSSPOINT_SIM_FREE_HEAP": "40000", "CROSSPOINT_SIM_MAX_ALLOC_HEAP": "15000"},
    "closed while waiting": [ANSWER | {"delay_ms": 120000}],
    "Wikipedia": [NAMED, ARTICLE],
    "Wikipedia, no key": [ARTICLE],
    "Wikipedia, AI refuses the key": [NAMED | {"status": 403, "body": "{}"}, ARTICLE],
    "Wikipedia, AI model gone": [NAMED | {"status": 404, "body": "{}"}, ARTICLE],
    "Wikipedia, AI busy": [NAMED | {"status": 429, "body": "{}"}, ARTICLE],
    "Wikipedia, AI answer garbled": [NAMED | {"body": "<html>"}, ARTICLE],
    "Wikipedia, AI never answers": [NAMED | {"delay_ms": 120000}, ARTICLE],
    "Wikipedia, AI unreachable": [NAMED | {"handshake_ms": 120000}, ARTICLE],
    "Wikipedia busy": [NAMED, ARTICLE | {"status": 429, "body": ""}],
    "Wikipedia has no page": [NAMED, ARTICLE | {"status": 404, "body": ""}],
}


def run(name, source, shots):
    case = CASES[name]
    rules, environment = ([ANSWER], case) if isinstance(case, dict) else (case, {})
    folder = pathlib.Path(tempfile.mkdtemp(prefix="bad-wifi-"))
    card = folder / "card"
    shutil.copytree(source, card)
    prepare(card, [WORD], None)
    if "no key" in name:
        (card / ".crosspoint/ai.json").unlink()
    gateway = Gateway(rules)
    threading.Thread(target=gateway.serve_forever, daemon=True).start()
    try:
        with Reader(card, gateway, **environment) as reader:
            session = Session(reader, card / "lookup-log.jsonl")
            reader.wait("Entering activity: Home")
            time.sleep(0.3)
            session.page(lambda: reader.tap(240, 250))
            session.select(*session.go_to(WORD))
            time.sleep(0.3)
            if name == "closed while waiting":
                threading.Timer(3, reader.press, ("BACK",)).start()
            start = time.time()
            if name == "no Wi-Fi":
                session.ask("explain")
                reader.wait("Could not join saved Wi-Fi")
                outcome = "not connected"
            else:
                outcome = session.online("wikipedia" if "Wikipedia" in name else "explain", 40)["outcome"]
            seconds = time.time() - start
            time.sleep(0.3)
            if shots:
                shots.mkdir(parents=True, exist_ok=True)
                reader.shot(shots / f"{name.replace(' ', '-').replace(',', '')}.png")
    finally:
        gateway.shutdown()
        shutil.rmtree(folder)
    return outcome, seconds, len(gateway.requests)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--card", type=pathlib.Path, required=True)
    parser.add_argument("--only", help="only cases whose name contains this")
    parser.add_argument("--shots", type=pathlib.Path, help="folder for a picture of each result")
    options = parser.parse_args()
    names = [name for name in CASES if (options.only or "") in name]
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        for name, result in zip(names, pool.map(lambda name: run(name, options.card, options.shots), names)):
            print(f"{name:30} {result[0]:15} {result[1]:5.1f} s  {result[2]} requests", flush=True)


if __name__ == "__main__":
    main()
