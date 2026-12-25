# Belt Toggle On Buff

Current version: 1.0.8

Requires POE2Fixer 364 or newer.

Takes your belt off and puts it straight back on for you: it opens the
inventory, clicks the belt slot twice and closes the inventory again. It can do
this automatically when a Walker monster (Shroud Walker or Shade Walker) dies
near you, or when a new stolen-modifier buff appears on your character, so a
build that relies on re-equipping the belt at that moment does not have to do
it by hand.

## Using it

1. Install **Belt Toggle On Buff** from the Plugin Manager (the first tab of
   the Plugins window), then tick **Enabled** on its tab. Updates are offered
   in the Plugin Manager too.
2. Check **Belt slot**: with your inventory open, **Detection** should say the
   belt was found. If your inventory key is not I, set **Inventory key**.
3. Try it once: press **Run test in 3 s**, close the POEFixer menu and click
   into the game. (Or turn on **Test key** and press F6 in game.)
4. Turn on **Automatic toggle** and choose the **Trigger**.

The plugin only sends input while you are in an area, the game window is in
front, the POEFixer menu is closed and POEFixer itself is not using the mouse
and keyboard (trade, stash or crafting). Press **Esc** at any time to cancel a
running swap.

## Settings

### Automatic toggle
- **Automatic toggle**: on/off for both triggers.
- **Trigger**: *Walker monster dies* (a rare or unique monster with a Walker
  modifier dies near you) or *Stolen-modifier buff* (a buff named like
  `stolen_mods_buff_3` newly appears on you).
- **Buff base name**: the stolen-modifier buff's name without the trailing
  `_number`.

### Walker detection
- **Rare and unique only**: ignore normal and magic monsters.
- **Read monster modifiers**: recognise Walkers by their modifiers (recommended).
- **Read monster buffs**: also look at monster buffs (slower; only if modifiers
  miss them).
- **Vanished Walkers**: count a tracked Walker that disappears while alive as
  killed. Can fire on a monster that despawns, so keep it off unless kills are
  missed.
- **Scan every** and **Scan distance**: how often and how far monsters are
  checked. A Walker that is already tracked is followed at any distance.
- **Walker name 1 / 2**: text found in the modifier's name or id (any case).
  Empty fields are ignored; the game ids of both Walker modifiers are always
  recognised.

### Belt slot
- **Find automatically**: finds the belt slot on screen from the open inventory,
  leaves an inventory that was already open as it was, and checks that the belt
  is back on afterwards; a belt that stayed on the cursor is clicked back on
  (recommended).
- **Manual position**: **Pick (3 s)**, then hover your belt slot within three
  seconds. Used when automatic detection is off, or when the game gives no belt
  slot information; never clicked while the game reports the inventory closed.
- **Inventory key**: the key that opens your inventory in the game. Click the
  field, then press the key (Esc cancels); mouse buttons and a lone Ctrl, Shift
  or Alt are not accepted.

### Safety and timing
- **Not in town or hideout**: never swap there.
- **Block my input**: ignores your own mouse and keyboard during the swap (well
  under a second by default). Esc always works.
- **Step delay**: pause after opening the inventory, before each click and
  before closing it. Raise it with a high ping.
- **Cooldown**: shortest time between two automatic swaps. A trigger during the
  cooldown waits for it, up to 10 seconds.

### Test
- **Test key** and **Key**: a key that swaps the belt once in game (with the
  POEFixer menu closed). Set it the same way as the inventory key.
- **Run test in 3 s** / **Stop**.
- **On-screen messages**: a small note at the top of the screen during
  countdowns and swaps, and for a moment after.

### Diagnostics
Collapsed by default: the sequence state, where the belt was found, the last
Walker seen, the settings folder, and **Write my buffs to the log** to check the
stolen-modifier buff name.

## Known limits

- The plugin cannot see whether the chat box or another full-screen panel is
  open; avoid triggers while typing in chat.
- If the swap is interrupted after the first click (Esc, focus lost), the belt
  can stay on the cursor: the plugin says so, and you put it back by hand.
- Detection depends on the game data POEFixer reads; a game patch can require a
  POEFixer update first.

## Settings file

`config/settings.json` in the plugin folder. Settings from the original plugin's
`config/settings.txt` are imported automatically the first time; the old file is
then renamed to `settings.txt.imported`.

## Install

Install it from POE2Fixer → Plugins → Plugin Manager (one click, updates included), or download `BeltToggleOnBuff.zip` from [Releases](https://github.com/POEFixer/BeltToggleOnBuff/releases/latest) and extract it into the POE2Fixer folder (it creates `Plugins\BeltToggleOnBuff\`). Then enable the plugin in the Plugins tab.

## Build from source

This repository is the plugin folder from the POE2Fixer source tree (`Plugins/BeltToggleOnBuff/`) together with the host files it compiles against, kept at the same relative paths:

- `POEFixer/plugin_sdk/` - the POE2Fixer Plugin SDK v6 headers (`PluginAbi.h`, `PluginSDK.h`)
- `POEFixer/imgui/` - the Dear ImGui sources the DLL compiles against
- `tools/plugin_i18n/gen.py` - the translation tool: after editing `Plugins/BeltToggleOnBuff/lang/en.json` run `python tools/plugin_i18n/gen.py Plugins/BeltToggleOnBuff` (it rewrites the embedded English header); `--gate` checks every language file and the keys the sources use

1. Install Visual Studio 2022 with the "Desktop development with C++" workload (MSVC v143, Windows 10/11 SDK).
2. Open `BeltToggleOnBuff.sln`, select **Release | x64** and build the solution.
3. The plugin is written to `x64\Release\Plugins\BeltToggleOnBuff\BeltToggleOnBuff.dll` (Release builds carry no debug information, see `Directory.Build.targets`).
4. Copy `BeltToggleOnBuff.dll` into `Plugins\BeltToggleOnBuff\` next to the POE2Fixer executable, together with `Plugins\BeltToggleOnBuff\lang` from this repository (same folder names).

## Credits

Originally created by 1k4ru5g3 (https://github.com/1k4ru5g3/BeltToggleOnBuff).
Maintained by POEFixer since October 2026.
