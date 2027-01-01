# Dictionary

Look up words and phrases while reading an EPUB using an offline StarDict dictionary stored on the SD card. The result panel can also show a Wikipedia summary or an AI explanation over Wi-Fi.

## Supported Format

The reader supports **StarDict** dictionaries. When searching for dictionaries online, look for "StarDict format" or files with `.dict`, `.idx`, and `.ifo` extensions.

A dictionary folder must contain:

- `.idx` — word index (required, **must be uncompressed** — a `.idx.gz` will not work; decompress it on your computer with `gzip -d` first)
- `.dict` or `.dict.dz` — definition data (`.dict.dz` is supported as-is; entries are decompressed on the fly during lookup)
- `.syn` — synonym index (optional; maps alternate spellings and irregular forms to their headword)
- `.ifo` — metadata (optional)

Not supported: dictionaries with 64-bit index offsets (`idxoffsetbits=64` in the `.ifo` — rare, and rejected with an error).

> [!NOTE]  
> If you use .dict.dz and Crosspoint failed to load your dictionary with error message "Not enough memory", try unzipping it.

## Setting Up a Dictionary

1. Copy your dictionary folder(s) to `/dictionaries/` on the SD card — one dictionary per folder, e.g. `/dictionaries/webster/webster.idx` + `webster.dict.dz`. A hidden `/.dictionaries/` folder (dot-prefixed) works the same way, for keeping it out of the file browser.
2. Open **Settings → Reading** on the device.
3. Choose **Define: monolingual dictionary** for definitions and **Translate: bilingual dictionary** for translations. Each selector can use a different dictionary, or **None** to disable that action.

The two selectors are always visible. If no usable dictionaries are installed, selecting either shows installation instructions. After copying a dictionary, reopen Reading settings to refresh the list. Folders containing more than one dictionary (multiple `.idx` stems) are skipped as ambiguous. Folder names must fit 31 UTF-8 bytes.

CrossNext fills an unassigned dictionary role from installed bundled resources.
An existing saved dictionary name is retained, including names saved with an old
automatic-selection flag. Explicit **None** remains disabled. Definitions and
translations are independent; changing the interface language never replaces an
assigned name. See [SD resources](sd-resources.md) for the available defaults.

A dictionary result does not automatically add a card. Choose **Save** to
keep its meaning, original sentence and book location in Words; **Undo** removes
that capture. Look up uses Learn words, while Translate uses Learn languages.
Failed lookups cannot create empty cards. An SD write failure is reported.

## Looking Up Words

Two ways to start a lookup while reading:

- Open the reader menu (**Confirm**) and choose **Look Up**.
- Or set **Settings → Controls → Long-press Menu** to "Dictionary", then hold **Confirm** (~0.4s) on the reading page.

### Selecting Text

**On button-driven devices:**

1. A selection cursor appears on a word. Use **Left/Right** to navigate between words in reading order, and the side **Up/Down** buttons to jump between lines or flip across nearby pages.
2. Press **Confirm** (**Select**) to anchor the start of the selection.
3. **Single word:** Press **Confirm** again to open the selection actions.
4. **Phrase / multiple words:** Use **Left/Right** or **Up/Down** to extend the selection, then press **Confirm** to open the actions.
5. A single word offers **Translate** and **Look up**. Two or more selected words also offer **Save quote**.
6. **Back** first clears an anchored selection; press it again to return to reading.

**On touchscreen devices:**

- Hold a word to show **Translate** and **Look up**. Extend the selection to two or more words to also show **Save quote**. The touch toolbar and physical-button popup use the same rule.

The Resources bundle includes ready-to-use lookup indexes. Keep the `.qidx` and `.sidx` files with their dictionary. If an index is missing or out of date, the reader shows *Indexing dictionary…* while it rebuilds it. A direct match only needs the primary index. The reader prepares a missing synonym index when a lookup needs it.

### How Lookup Works

1. **Direct match** — the selected word is searched as-is (case-insensitive) in the dictionary index. Leading and trailing punctuation and whitespace are stripped automatically, and a curly apostrophe also matches a straight one. In an English dictionary, a word in small letters that only matches a name opens its base form instead (`took` → `take`, not the surname `Took`).
2. **Base form** — on a miss, the English form of the word is looked for: irregular forms (`went` → `go`), possessives and plurals (`dogs` → `dog`, `stories` → `story`) and verb endings (`walked` → `walk`, `running` → `run`, `making` → `make`). If the dictionary ships a `.syn` file, it settles which base is meant.
3. **Synonyms** — still no match: alternate spellings recorded in the `.syn` file are resolved to their headword (e.g. `oxen` → `ox`, `colour` → `color`). If building the synonym index fails, direct matches are still available. The reader retries the build the next time a lookup needs it.
4. **Not found** — the panel says so and still offers **Wikipedia** and **Explain**.

## The Definition Screen

Definitions and translations opened from the reader appear over the book page. The panel shows the matched word and a page counter for longer results. Use **Save** beside **×** to keep the result in Words. Tap **×** or anywhere outside the panel to return to the same page.

### Wikipedia and Explain

Both buttons use a saved Wi-Fi network, connect only when pressed, and turn Wi-Fi off when the panel closes. The title bar names the source, and its button changes to **Dictionary**, which returns to the dictionary result. **Back** or a tap cancels a request, though it can take a few seconds while the reader is still connecting. A lookup gives up after about 20 seconds. On button-only devices, press **Confirm** in the panel to choose them.

- **Wikipedia** shows the introduction of the matching article in the interface language. It appears for selections of up to 100 bytes and needs no account. With a Gemini key saved, Gemini first reads the selection in its sentence and names the article, or says there is none; this sends Google the same details as **Explain**. If that article does not exist, the panel says nothing matches. Without a key, or if Gemini refuses the request or takes too long, it searches Wikipedia directly. If the only match is the article about the book you are reading, the panel says so instead of showing it. It also says so when nothing clearly matches, which is common for a first name or surname on its own, or for an ordinary word that is also the name of a game, band or town. For a name shared by many people, it looks for an article that also mentions the book and its author.
- **Explain** asks Google Gemini what the selection means in its sentence, and translates it first if it is in another language. It appears after a key is saved in **Settings → Reading → AI Explain**. It is told not to reveal anything later than your position: of characters and events it gives only what the recent pages say and what the story makes plain when it introduces them. The selection, its sentence, up to 4,000 bytes of the text just before it, the book title, author, chapter and your position in the book are sent to Google. Answers can be wrong.

Create a key in Google AI Studio. To paste it, open **File Transfer** on the reader, then the **Settings** page in a browser, and fill in **AI Explain**. The key is stored obfuscated on the SD card. **Model** defaults to `gemini-flash-lite-latest`.

### Lookup Log

To review lookup quality, create an empty file named `lookup-log.jsonl` in the root of the SD card. Each lookup then adds one JSON line with the query, its sentence, the book, the outcome and the result, including the title of a rejected Wikipedia article and the article Gemini named. It stops at 1 MB and never includes the API key. Delete the file to turn it off.

HTML dictionaries that declare `sametypesequence=h` use the EPUB text-layout engine for semantic formatting such as headings, bold, italics, lists, and line breaks. Images and CSS styling are ignored. Definitions that are too large or cannot be laid out within the available memory fall back to plain text.

Dictionary layout uses compact line spacing without the reader's extra paragraph spacing or focus-reading emphasis. These dictionary-specific choices do not change book typography.

The resource builder compacts all bundled HTML dictionaries in its generated copies. The monolingual dictionaries keep numbered meanings, lexical relations and examples supplied by the source. Web styling, pronunciation (including regional AFI transcriptions), syllabification, repeated headword/inflection rows and etymology metadata are omitted so the first meaning follows the word category. Examples and synonyms are never invented. Long entries can still require several pages. The bundled text renderer supplies the missing ♁ and 🜨 symbols without changing their meaning in the source.

The eight bundled WikDict translators show explicit target-language equivalents and localized word categories. Source-language usage contexts stay below the equivalents, in italics, to distinguish meanings, historical uses and regions. These contexts are not automatically translated or invented. The dictionary direction remains independent of the interface language. These are word dictionaries, not contextual sentence translators. Custom dictionaries retain their own content and language.

The default resource builder uses the pinned WikDict SQLite data for bilingual senses and source inflection pointers for alternate forms. Explicitly obsolete usages and proper names follow ordinary meanings; source importance and confidence order other senses. Unqualified reverse-generated alternatives are omitted when a forward lexeme exists. Exact duplicate monolingual meanings are merged while preserving their examples and qualifiers. Headwords and alternate forms use composed Unicode accents. Selected independently authored corrections replace known erroneous translations, including **lastly → por último; finalmente**, **actually → en realidad; de hecho**, numerical scale distinctions for **billion**, and regional meanings of Portuguese **propina**. Each folder lists the corrections that affect it.

The resource builder also refines redundant equivalents using pinned wordfreq 3.1.1 usage data (coverage through about 2021). Within an unqualified bilingual sense, a single-word alternative is omitted only when its Zipf frequency is below 1.5, another equivalent reaches 3.5, and the difference is at least 2.0. This does not remove headwords or sole translations. Compound expressions, parenthetically qualified senses, explicit usage registers, recognized technical domains, proper names and symbols are protected. Surviving equivalents retain their source order: frequency alone cannot choose a meaning or prefer a plural over a singular. Monolingual definition wording, synonym lists and examples are not rewritten by this process. Explicitly historical or uncommon senses follow ordinary senses, with a localized usage label; the original context remains available.

Independently authored corrections additionally separate common senses and fix known translation errors, such as **find → encontrar; hallar**, **found → fundar**, **realize → darse cuenta / hacer realidad**, and Portuguese **emprestar → lend**, according to context. The corrected headwords are listed in each folder. These conversion rules and regression checks improve fidelity; they do not certify every entry of the source datasets as linguistically error-free. Original notices, pinned source URLs, hashes and licenses accompany the generated adaptation, including the wordfreq attribution and its data-source credits. All preparation happens on the computer; the device continues using its existing offline index. No extra firmware memory or network lookup is required by this packaging change.

Install desktop-only dependencies with `python -m pip install -r tools_local/requirements-resources.txt`, then run `python tools_local/build_resources.py` to regenerate the microSD package. Source dictionaries remain unchanged; generated `.idx` offsets and `.ifo` sizes are rebuilt, and `.syn` pointers are remapped to the merged entry order. `SOURCES.json` records the source hash and the new output hash. With the reader powered off, replace only the ten bundled dictionary folders with their complete updated copies so old `.dict`, `.qidx` and `.sidx` files cannot remain alongside them. Preserve other custom dictionaries, `.crosspoint` and your saved words. Merge the app, font and language folders separately. The viewer spacing correction also applies to dictionaries already installed.

- **Left/Right** or side **Up/Down** — previous / next page
- **Back** — return to the previous definition or close the panel



## Where to find dictionaries

> credit to https://github.com/koreader/koreader/wiki/Dictionary-support for the list.

- The [reader.dict](https://www.reader-dict.com) (ex "BoboTiG/ebook-reader-dict") project provides StarDict version of daily dumps of [Wiktionary](https://www.wiktionary.org/) monolingual dictionaries for a variety of languages. It also provides [non-free multilingual](https://www.reader-dict.com) dictionaries.
- The [WikDict](https://www.wikdict.com) project provides free bilingual dictionaries based on [Wiktionary](https://www.wiktionary.org/) for a lot of language pairs. StarDict versions can be [downloaded from here](https://download.wikdict.com/dictionaries/stardict/).
- The [`Vuizur/Wiktionary-Dictionaries`](https://github.com/Vuizur/Wiktionary-Dictionaries) repository contains dictionaries based on [Wiktionary](https://www.wiktionary.org/) from many languages to English, including English-English.
- The [DictInfo](https://www.dictinfo.com/) website provides outdated monolingual dictionaries based on [Wiktionary](https://www.wiktionary.org/).
- The [Firedict site](https://tuxor1337.frama.io/firedict/dictionaries.html) contains a list of freely available dictionaries.
- [wiktionary_stardict](https://xxyzz.github.io/wiktionary_stardict/): update monthly.
- [Fictionaries](https://fictionary.gumroad.com/) provides dictionaries for various speculative fiction books and series.
- [World Factbooks Archive](https://github.com/MilkMp/CIA-World-Factbooks-Archive-1990-2025) provides 36 years of CIA's World Factbook dictionaries in StarDict format.
- [StarDict-Hebrew](https://github.com/Uri-Tauber/StarDict-Hebrew) Hebrew-English StarDict versions of Babylon dictionaries.

## Definition readability

StarDict can store several adjacent index records for the same headword, for
example adjective and noun entries for “country”. Lookup includes those records
in dictionary order, separated in the viewer, within a shared 64 KiB / 64-record
budget. This also applies through a synonym or English stemming fallback.

The definition viewer adapts HTML block boundaries before layout, so a gloss,
translation and example do not run into one another. Known WikDict and Wiktionary
pronunciation-only blocks are omitted to keep the result focused on meanings.
Meaning and example content is preserved, and saving to Words
uses this cleaned content. Original dictionary files are never rewritten.
This formatting applies to dictionary results, not EPUB chapter content.

Use the panel's page arrows or swipe horizontally to turn definition pages. The configured Home action
on the circular button closes this viewer; a lookup opened from a book returns
to that book. Holding the circular button also closes the viewer when its action
is Reader bottom sheet. Other configured shortcuts and emergency touch unlock
keep their normal behavior.

Noto Serif in Resources includes Greek, polytonic Greek, and phonetic characters at
all four reading sizes and styles. Copy its `fonts/Noto Serif/` folder to the microSD;
without those files the content uses resident Ubuntu, with more limited character coverage.
An entry uses the selected reading font when
it covers the text. Otherwise the viewer chooses the nearest installed Noto Serif
size when that supplies missing characters without losing characters supported
by the selected font. The book's font preference is not
changed. Characters absent from both fonts still use their normal replacement
glyph; this is not a universal font for every writing system.

## Consult a word inside a definition

In a definition opened from a book, hold a word to look it up in the same dictionary. This works with styled HTML and plain-text definitions. Use the physical Back button to return to the previous definition at its previous page. Tap **×** to close the panel from any definition. A missing word or read error leaves the current definition available.

The viewer keeps at most sixteen previous queries and page numbers, not sixteen copies of their definitions. Returning reopens the stored query from the same offline dictionary and rebuilds its layout. No network request or background task is involved. Saving to Words remains available on the original definition only, preserving its book/sentence context rather than assigning that context to an unrelated recursive lookup.
