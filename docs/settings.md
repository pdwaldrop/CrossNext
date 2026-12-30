# Settings and home appearance

Open Settings from Home. Eight illustrated categories keep settings on the device:
Display, Reading, Controls, Library, Connectivity, System, Device and Appearance.
Option names use regular text; their current values and help use a smaller regular face.
Framed and Carousel retain their framed category list, black screen header, and values beneath titles.
Carousel 2 and Bookshelf use a white header, natural-case titles and unboxed category rows with short descriptions.
Their short current values align on the right; longer values appear below the option. All themes retain
checkboxes for on/off settings and arrows for actions. Long labels wrap, and swipes or physical navigation
reach additional rows in either orientation.


Reading separates text, reading behaviour, dictionaries and the status bar.
**Statistics tracking** selects which file formats contribute reading statistics; it does not control which formats can be opened.
Library groups files, finished books and cache maintenance. Controls separates
buttons, touch, haptics where fitted, and keyboard layouts. Connectivity contains
Wi-Fi, Bluetooth, reading sync and OPDS. System contains Home, language, sleep and the clock
when the device has one. Device contains firmware, extensions, information and
developer mode. Hardware-specific options remain conditional on the device.
The settings registry, JSON keys and existing actions are unchanged. Firmware
identifies itself as CrossNext in About and on the boot screen; native S3 and
simulator builds take their version from the fork section in platformio.ini.

Appearance offers **Framed**, **Carousel**, **Carousel 2** and **Bookshelf**. Carousel 2 and
Bookshelf use white headers throughout the interface. The retired experimental
third layout migrates to Carousel only for settings without the current layout
version marker. See [Cover themes and Library](cover-themes-library.md).
Framed displays known reading progress in a small box at the cover's upper right.
Unknown progress has no percentage. The box is painted after the cached cover,
so moving selection does not erase it.

The existing activity owns the reusable row/value vectors and navigation state.
Reference icons are constant one-bit masks (15,431 bytes); no per-frame
image decoding, additional framebuffer or background task is introduced. Checked
boxes and vertically centred trailing controls are opt-in SDK list properties;
other lists retain their previous rendering.

## Verification

Host checks cover all eight main destinations, both Appearance choices, touch
regions, actual font metrics, both orientations, and separated Carousel title,
author and progress geometry. Browser verification uses the same firmware source
with an isolated SD image. Verify on the device before publishing: open every
category, scroll to its final row, activate an enum and checkbox, return from a
child activity, change language, and use physical navigation where available.
Rotate and change Home layouts with a long book title; the author must stay above
the progress bar. In Framed, selection changes must retain the percentage.
No device build, flashing or hardware verification is implied by browser checks.

## Quick settings shortcuts

The picker marks the assigned shortcut with a checkmark. An underline follows
navigation without making another shortcut look enabled.

Display > Quick settings assigns four shortcuts from Night mode, Refresh, Rotate, Light, Warm, Wi-Fi, Bluetooth, Lock screen, Sleep, Power off and Restart. Existing shortcut identifiers are preserved; the duplicate-assignment check covers all eleven choices. Lock screen keeps the existing sleep behavior and uses an outlined padlock. Sleep, Power off and Restart persist changed light preferences and use the shared power request flow, which flushes reader state and prepares storage before sleeping or restarting. They add no separate power owner or background task.

The leading light and warmth icons also toggle those controls directly. Light off displays 0% brightness; turning it on restores the preceding brightness. Warm off displays 0% warmth; turning it on restores the remembered positive warmth. The icons and checked state follow the active setting.

Display → Frontlight schedule uses the reader's local clock to turn on the light at a daily start time. Choose brightness and, on supported models, warmth. Set the end time earlier than the start time to cross midnight. Equal times disable the interval. The schedule applies while the reader is awake and when you wake it. At the end, the original light levels return for controls that still match the schedule.

The X4 Pro release enables the BLE HID host. Connectivity > Bluetooth opens scanning, pairing and remote-button mapping. The Bluetooth quick-settings tile toggles the saved opt-in; radio ownership still yields to Wi-Fi, exclusive storage and deep sleep. See [Bluetooth controls](bluetooth-controls.txt) for supported actions and device checks.

## Wi-Fi and clock

Open Connectivity → Wi-Fi to scan the available networks. Select a protected network, tap its password field to enter the password, and choose Connect. Show password controls visibility both on the review screen and while editing. Confirming the keyboard returns its chosen visibility with the password; cancelling preserves the previous password and visibility. A new password prompt starts hidden. Saved credentials retain their existing connection behavior.

While connected, select the current network to see its signal, protection, IP and MAC address. If an existing connection is absent from the scan, protection stays unknown (shown as “--” and a question mark) until it is observed; the UI does not assume an open network. Disconnect ends the current connection and keeps its saved password. Forget network asks for confirmation, removes that network's saved password and ends its current connection. Returning to Settings or closing the control center preserves the live Wi-Fi on/off state. An enabled radio continues using power and driver memory until switched off or an existing shutdown boundary applies. Sleep, restart and other network apps keep their existing connection lifecycle; enabling Wi-Fi does not add automatic connection on wake.

System → Clock → Timezone includes Punta Arenas (UTC−03:00 without seasonal daylight saving). It is the default when a zone has never been chosen and there is no older offset to migrate. Existing explicit zone choices and older nonzero offsets remain intact; select Punta Arenas there to replace a prior choice. These paths have simulator/host checks; real network association and device radio teardown still require hardware verification.

The timezone picker lists Punta Arenas directly after Santiago. Display order is mapped separately from the append-only stored zone IDs, preserving existing selections.

System → Clock → Manual date and time adjusts year (2020–2099), month, day, hour and minute without Wi-Fi or a required timezone-selection step. Confirm writes the hardware RTC in UTC using the currently configured zone, then updates system time; Back discards edits. Invalid dates and daylight-saving gaps are rejected. Manual time counts as a configured clock for reading statistics. RTC persistence and power-cycle behavior still require device checks.

The 12/24-hour setting applies to Home, the pull-down controls and shared pixel headers. Show in header controls the optional clock in those headers; Home keeps its dedicated clock. Reading → Manage fonts offers Installed fonts offline and Download fonts, which explicitly requires Wi-Fi. Reading sync and OPDS remain active features. English and Spanish UI languages select their corresponding initial keyboard even when an older saved mask omitted it. Wordle's English keyboard omits Ñ; Spanish includes it.

## BookOrbit

Open **Settings → Connectivity → BookOrbit** and enter the server address and the KOReader sync credentials created in your BookOrbit account under **Devices & Sync → KOReader**. Use **Authenticate** to verify the account and reveal the manual sync action in the EPUB menu. The existing KOReader Sync menu keeps its own account.

Open the same EPUB file on the reader and in BookOrbit. To resolve different positions manually, choose **Sync with BookOrbit** in the EPUB menu and select which position to keep. In the toolbar layout, find it under **More**.

In **Settings → Connectivity → BookOrbit → Sync Now**, **Reading** shows the current EPUB and books whose reading position changed on this device after authenticating. Use **Sync pending** to process the queued books over one Wi-Fi connection. Open **Recent** and choose **Sync book** for a manual sync of any listed EPUB, including a book with changes on the server. The device keeps a marker on the microSD for each pending book and reads its latest saved position when syncing.

When a book needs a decision, select the position to keep or choose **Skip** to continue. The summary shows how many books synced, were skipped, or had an error. Select a card to see the numbered EPUB filenames in that group. Matching positions can clear a pending entry without a transfer. An EPUB missing from the BookOrbit library stays pending if BookOrbit rejects the upload. Long queues run in batches of up to 30 books. Run **Sync pending** again to continue. With physical buttons, highlight a row and press Confirm to sync. Move the selection to the tab band and press Confirm to switch tabs. BookOrbit matches the file by its binary fingerprint, so a modified EPUB can be treated as a different book.

**Automatic sync** starts off. Tap it to step through **Off**, **On sleep**, **On wake** and **On sleep and wake**.

**On sleep** uses an active Wi-Fi connection or reconnects to a saved network with an EPUB open and battery at 10% or higher. The frontlight turns off and a notice appears over the sleep screen while BookOrbit connects and syncs. The notice clears before deep sleep. If BookOrbit has no position yet, CrossNext can upload the reader's first progress automatically. Matching positions let the reader start tracking changes. On later syncs, if only one side moved forward, CrossNext keeps that position. If the two sides have conflicting progress from different devices, choose a position with the manual action. Press Power again during the connection or transfer to cancel at the next input check and return to reading.

With **On wake**, when the device wakes into an EPUB and has at least 10% battery, CrossNext checks BookOrbit using an active or saved Wi-Fi network. A notice appears over the page while it checks. It opens a newer server position if the local position has stayed at the last synced point. Use the manual action to resolve conflicting positions. Press Back to cancel at the next input check and keep the saved page. Press Home to cancel and go to Home.

If the server IP changes, update the address in BookOrbit settings, keeping the protocol and port. CrossNext recognizes the same server and account by the instance ID so books can keep syncing. History saved by older firmware may need one manual sync if the two positions differ and the server's last position came from another device. Older servers without an instance ID use the saved URL and may require a manual sync after the address changes.

Use **Browse Catalog** to open the EPUBs available to the same BookOrbit account: books in progress, recently added, not started and finished, or by author, series, library, collection and SmartScope. Search looks inside the open list, or in all books from the first screen. Selecting a title offers **Read status** and **Rating**, which are saved in BookOrbit, and **Download or open**. This last one checks for a matching EPUB in **Download Folder** on the microSD. Choose **Open book** after a download or when the catalog finds a matching copy. If you delete that copy, selecting the title downloads it again. Leave the folder blank to use the card root.

**Reading stats** and **Highlights** start off. Tap a row to step through **Off**, **Send only** and **Both ways**.

With **Reading stats** on, CrossNext sends the reading sessions saved on this device to BookOrbit, where they feed its reading time, statistics and streaks. The first sync also sends earlier sessions, except those recorded by CrossNext 2.1.0 or older: they lack the start position BookOrbit needs to recognize a session a plugin already sent, so sending them could count them twice. A long history can take several syncs. Sessions go out during a manual sync, and before sleep when **Automatic sync** includes sleep. BookOrbit keeps sessions only for books in its library. After adding a book there, use **Authenticate** to send the whole history again. Sessions already received are not counted twice.

With **Reading stats** set to **Both ways**, the Sync button in Reading Stats brings in the books finished in BookOrbit, with their finish dates, the reading time of each day in the past year, and the best streak. Finished books appear even when they are not on the device. Sessions this device already sent are subtracted first, so they count once. BookOrbit does not share reading time per book, sessions or pages from other devices, or daily time older than about a year. Days brought in earlier are kept. **Automatic sync** also refreshes this about every 12 hours, before sleep or, with **On wake** alone, after waking into an EPUB. A refresh that fails or is cut short keeps the previous numbers and is tried again after an hour. Set the same time zone on the device and in BookOrbit so days line up. While set to **Both ways**, Reading Stats uses BookOrbit in place of CrossPoint Sync or imported CrossInk history. Turning it off shows the previous history again.

With **Highlights** on, quotes saved in EPUBs appear as highlights in BookOrbit. A book's quotes go out during its manual sync, and before sleep when **Automatic sync** includes sleep. Quotes for a book missing in BookOrbit are sent once it is there. With **Send only**, deleting a quote on the device keeps the highlight in BookOrbit.

With **Highlights** set to **Both ways**, the same syncs bring in the highlights made elsewhere, with later edits and deletions. Each one is placed by its text in the chapter, so it opens and shows on the right page at any font size. One whose text is not in the EPUB still appears in the list of quotes. Notes and colors stay in BookOrbit. It also works in the other direction: deleting a quote on the device also deletes the highlight in BookOrbit. If the quotes file is lost, BookOrbit sends its highlights again. Choosing **Both ways** never deletes anything: highlights sent earlier and removed here come back.

**Sync Behavior** controls single-book synchronization. **Ask Every Time** lets you choose the position. **Smart Sync** can apply or upload an unambiguous advance once the book has synced on this device. On a first sync or a conflict it asks you to choose. **Automatic sync** is a separate setting.

## Header clock and control shapes

Framed and Carousel use square controls in their menus and reader sheets. Older saved theme identifiers remain readable and cannot restore the retired rounded theme. Carousel 2 and Bookshelf use restrained rounding on cover badges and popup controls. Card illustrations and circular icons keep their intended shapes.

System → Clock → Show in header enables a fixed, larger clock in shared app headers, including Solitaire and Hearts. Titles, navigation buttons and battery status take precedence: the clock is omitted when its complete text cannot fit. It follows the selected 12/24-hour format and updates when that screen repaints; Home retains its dedicated clock and minute updates. Turning the optional clock or battery percentage off clears it on the next repaint.

The device and web settings lists omit legacy theme selection and touch-inapplicable power/menu controls. Their saved keys remain compatible with existing settings files. Appearance offers Framed, Carousel, Carousel 2 and Bookshelf; Home double-tap and long-press gestures are configured in Controls. A single Home tap is fixed to Home, including when older settings assigned it another action. Frontlight and tilt options depend on the hardware capabilities.

The reader's Contents and More lists both accept horizontal swipes between available list pages. Swiping at either end stays on that list page and does not turn the book underneath. A downward swipe closes the sheet.

In Carousel 2 and Bookshelf, Settings and option pickers use regular labels, fine separators and a solid black row for the stored choice. Long option sets page within a bounded popup instead of extending offscreen. Navigating within that popup does not change the setting until an option is selected. Appearance always retains all four themes, including after a live theme change.

Library uses Recent and Filter tabs, with title-only rows and a list/cover button. Filter offers metadata categories and values; it has no Library settings entry. Saved metadata and format preferences remain compatible and independent of Reading → Statistics tracking. See [Cover themes and Library](cover-themes-library.md).
