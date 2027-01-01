# Simulated X4 Pro

Runs the firmware's own code on a computer, so a lookup, a page or a bad connection can be tried
without installing a build.

    pio run -e simulator_x4_pro

Needs SDL2, OpenSSL and curl headers, Python with Pillow, and a folder that stands for the microSD card.

- `reader.py`: open a book, tap, drag, read the log and take 480x800 pictures from a script.
- `replay.py`: repeat the lookups of a `/lookup-log.jsonl` and list what differs.
- `bad_wifi.py`: one lookup on slow, broken and refused Wi-Fi, with the time each took.
- `stress.py`: words and phrases picked at random from many books, checked against the page and the log.
- `gateway.py`: the stand-in for the internet that the others use.

All but the first explain themselves with `--help`. Give them a copy of a card: they replace its book list, Wi-Fi,
AI key and lookup log.

## What it shows

Page layout, menus, selection, the dictionary, and what the firmware does with answers from the internet,
including its time limits.

## What it cannot show

- Memory running out. It reports as much as `CROSSPOINT_SIM_FREE_HEAP` and `CROSSPOINT_SIM_MAX_ALLOC_HEAP`
  say, and pointers are twice the size.
- Real Wi-Fi and https: connections are plain sockets, and only as slow as the gateway makes them.
- The speed of the chip and card, sleep, battery, ghosting and the touch panel's own quirks.
- The installed `.bin`. It is the same source, built for a computer.
- Page folders copied from a card: their names differ here, so books are laid out again.

Some justified lines stand one pixel off from the reader's.
