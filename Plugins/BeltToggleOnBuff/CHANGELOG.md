# Changelog

## 1.0.9

- Built with the plugin SDK headers of POEFixer 438. Nothing changes in what the plugin does.

## 1.0.8

- The first swap in a new area starts reliably, and a belt that stayed on the cursor is clicked back on.
- "Block my input" can no longer leave the mouse and keyboard blocked.
- No swap while POEFixer itself trades, stashes or crafts. A trigger that was dropped for this is shown on the screen.
- Holding the test key toggles the belt once.
- An old stolen modifier is no longer taken for a new one after a single missed reading.
- A damaged settings file is reported and kept instead of being replaced.

## 1.0.7

- Built with the current plugin SDK headers (desktop 398: Path of Exile 2 1.0). Nothing changes in what the plugin does.

## 1.0.6

- Built with the current plugin SDK headers (desktop 396: the Well of Souls offers; desktop 395: merchant tab listings and item granted skills). Nothing changes in what the plugin does.

## 1.0.5

- Built with the current plugin SDK: a controller that is not XInput reports no port (-1) even when ready.

## 1.0.4

- Follows the program language (ten languages).
- A long text typed in another alphabet (Cyrillic, Thai, Chinese) is no longer cut in the middle of a letter.

## 1.0.3

- Works with the separate menu window (POEFixer 366): the host hands the plugin the right drawing context for its settings tab and for its overlay.

## 1.0.2

- Rebuilt with the updated plugin SDK headers (POEFixer 365 adds optional calls for UI control names, stash objects and tabs, wider entity scans and the host automation flag). No change in what the plugin does.

## 1.0.1

- Diagnostics now looks the same as in the other POEFixer plugins.
- The bottom of the settings tab names the plugin's original author, as in the other plugins maintained by POEFixer.

## 1.0.0

- First POEFixer release of Belt Toggle On Buff, with your settings from the original plugin imported automatically.
- Clicks land on the belt slot in windowed mode too, and an inventory that was already open is no longer closed by the swap.
- The belt is checked after the swap and clicked back on if it stayed on the cursor; otherwise you get a clear warning.
- The swap stops at once if the game loses focus, the POEFixer menu opens or you press Esc, and never sends input to another window.
- The stolen-modifier trigger fires once per new buff instead of every few seconds, and clearing a Walker name no longer matches every monster.
- Inventory key and test key can be changed; the belt position is picked with a 3-second countdown.
- Much lighter on the game: monsters are scanned only at the chosen interval and their modifiers are read once.
- New settings layout with tooltips, a test button and short on-screen messages.
