# TalNX2

A [kaiHEN](https://github.com/ouncebrew/kaihen) plugin for Switch 2 and a Windows program that works with it. Search and edit the memory of a running game, change its ASM, debug it, and turn what you find into a menu with switches that runs on the console without the PC.

**[Download the latest version](https://github.com/Talixme/TalNX2/releases/latest)** · [Cheats included](#cheats-included) · [Install](#install) · [Español](README.es.md)

![The TalNX2 menu on the console with cheats for Tears of the Kingdom](docs/console-menu.png)

*The menu on the console, with the cheats for Tears of the Kingdom, and its options. L and R change the tab. The color of the bar comes from the icon of the game. The game shows through a bit, and R3 moves it to the other side of the screen. Drawn on a PC with the plugin's own menu code, because the console's screenshots don't include overlays.*

![The Search tab of the Windows program](docs/search.png)

![A promo image with the title of a game, the names of its cheats in columns, and the icon melting into the background](docs/promo.jpg)

*A promo image, made by the program. This game doesn't exist.*

- **Cheats without the PC:** the menu gets the cheats for your game from this page by itself, if there are any. It has tabs, stands at the left or right side of the screen, and remembers what was on. If there are only cheats for another version or region of your game, it can try those, with a warning. See [the games](#cheats-included).
- **In nx2-imgui or Ultrahand:** new in 1.13. The same menu opens from [Ultrahand](https://github.com/ppkantorski/Ultrahand-Overlay)'s list too. See [With Ultrahand](#with-ultrahand).
- **Works with NUP and LayeredFS:** games that nx2-flow starts straight from the NUP (Game loader), and games with LayeredFS. Switch 1 games too, also 32-bit ones.
- **The helper needs no restart:** neither the console nor the game. With a NUP it goes into the game that is already open, and with LayeredFS it's there before the game starts.
- **Search:** exact, fuzzy, approximate and unknown values. The search runs on the console, so it doesn't depend on your network.
- **Code:** disassemble, edit instructions live, trace registers, set breakpoints, find what writes a value.
- **Trainer:** patches, hooks and frozen values, with switches and editable numbers. Saved on the SD card and used from the plugin's menu.
- **After an update of the game:** *Move To The Running Version* in the Trainer tab compares the code of both versions, and changes the places, patterns and jump targets of all cheats. It works for older versions too, and says which cheats to check. It needs 64-bit games, and the code of the version that the cheats are for, which TalNX2 keeps on your PC when you make cheats with the Code tab.
- **Promo images:** a picture of your trainer to share, with the icon of the game and the names of all cheats. See [Share your cheats](#share-your-cheats).
- **A paused game is no problem:** a cheat that you turn on behind the HOME menu waits, and starts when the game goes on.
- **Claude (optional):** an extension for Claude Desktop that uses the same window through MCP. It can search values, read code, make cheats and promo images, take pictures of the console's screen, press buttons with a virtual controller to try a cheat, and close a game that hangs.

## Cheats included

599 cheats for 19 games. Each file is for the version of the game that has this build ID, and the menu shows the ID of the one that is open.

| Game | Build ID | Cheats | Some of them |
| --- | --- | --- | --- |
| Bayonetta 3 (Switch 1 game) | `B47CC79B88B7091E` | 28 | Infinite Witch Time, Infinite Magic, One-Hit Kill, Unlock All Skills |
| Donkey Kong Bananza | `E25C90C1C1366388` | 11 | Inf HP, Multi Jump, Unlock All Skills, Inf Gold |
| Elden Ring Tarnished Edition | `AE47A0F46AFA8322` | 59 | Inf HP, Movement Speed, Give All Weapons, Full Map |
| Fire Emblem: Fortune's Weave | `DB93B0125F485060` | 36 | Act Again, Always Critical, EXP Multiplier, Free Shopping And Services |
| Hyrule Warriors: Age of Imprisonment | `659CB288B5C5B2B4` | 29 | One-Hit Kill, Infinite Special, Unlock All Characters, All Materials |
| Kirby and the Forgotten Land + Star-Crossed World | `395FC326C2E5B165` | 29 | Infinite Flight, Instant Charge, Star Coins, Unlock All Abilities And Evolutions |
| Mario Kart 8 Deluxe without updates (Switch 1 game, 32-bit) | `6A85262F21B90364` | 1 | Max Speed |
| Mario Kart 8 Deluxe 4.0.1 (Switch 1 game) | `158C0C7399AABD7B` | 1 | Max Speed |
| Mario Kart World 1.8.0 | `D00E4F399E411D06` | 20 | Choose Box Item, Infinite Items, Unlock Characters And Costumes, Multi Jump |
| Mario Kart World 1.9.0 | `F5D2AABBE31E639E` | 20 | The same ones |
| Mario Tennis Fever | `104BCE6874603701` | 30 | Infinite Fever Shots, Unlock All Characters, Shot Power, Game Speed |
| Pokémon Pokopia | `24B7F2793553D9D2` | 38 | Give Item, Complete Pokedex, Infinite PP, All Crafting Recipes |
| Splatoon Raiders | `663C2E087A083F05` | 28 | Infinite Ink, One-Hit Kill, Rapid Fire, Unlock All Gadgets |
| Star Fox | `A7730D0F74D168D9` | 25 | God Mode, Inf Boost, Instant Charge, First Person View |
| Stardew Valley 1.6.15 (Switch 2 Edition) | `574807D5DE936E91` | 60 | Freeze Time, Warp To, Instant Machines, Fish Never Escapes |
| Super Mario Bros. Wonder | `EC47E6F8846D2A7B` | 25 | Choose Power-Up, Moon Jump, Infinite Lives, Unlock All Badges |
| Super Smash Bros. Ultimate | `21450C647B8C5940` | 38 | God Mode, Inf Stocks, One-Hit KO, Unlock All Fighters |
| The Legend of Zelda: Breath of the Wild 1.9.0 (Switch 2 Edition) | `417ADA05F4C747CD` | 38 | Multi Jump, Unbreakable Equipment, Get Armor, No Champion Cooldown |
| The Legend of Zelda: Ocarina of Time | `33FA6C2C23848282` | 20 | Multi Jump, Inf Magic, Get Items, Get Masks |
| The Legend of Zelda: Ocarina of Time 1.1.1 | `E0F3CCFAF50065AE` | 20 | The same ones |
| The Legend of Zelda: Tears of the Kingdom | `6FC84352F8FF2990` | 23 | Unbreakable Equipment, Inf Battery, Multi Jump, Get Swords |
| Yoshi and the Mysterious Book | `893C30E75521AFB8` | 20 | Infinite Flutter, Yoshi Size, Infinite Eggs, Moon Jump |

**Another version or region?** If GitHub has none for yours, the menu offers those for another version of the same game. They find their place in the code with patterns, so many can still work, but nobody tested that: they may do nothing, or close the game. Save first. Cheats that need fixed addresses are left out.

Some of them have only been tried a little. If one doesn't work, [open an issue](https://github.com/Talixme/TalNX2/issues) with the game and the build ID.

## Before you install it

- **The plugin has no password.** While it runs, any device on your local network can read and change the running game, take screenshots, press buttons, and replace this plugin's own file. It refuses addresses from outside the local network. Only use it on a network you trust, and never forward its port.
- **Don't play online** with the helper or cheats on.
- Save your game first. *Watch* and *Break On Write/Access* have closed a game on a real console.
- For Switch 2 and Switch 1 games. So far, three Switch 1 games were tried: Bayonetta 3, Mario Kart 8 Deluxe and Super Smash Bros. Ultimate. In nx2-flow, use LayeredFS over another Switch 1 game for them. With the Game loader, Bayonetta 3 hung and Mario Kart 8 Deluxe closed at the start.
- 32-bit games are new in 1.10, and only tried with Mario Kart 8 Deluxe from the game card. Breakpoints, *Watch* and *Break On Write/Access* don't work in them, and the Game loader of nx2-flow can't run them.

## Update

The options of the menu (press +) and the title of the window show the version. From 1.9, both can update from [Releases](https://github.com/Talixme/TalNX2/releases):

- **Console:** when you open the menu, a blue button shows up if there is a new version. It gets the plugin, and the overlay for Ultrahand if you use that, and starts it. The game stays open, but cheats turn off. From 1.12 or older, copy `talnx2.ovl` yourself this once. It only looks with *Get cheats from GitHub* on, or when you press *Look for cheats on GitHub*. Both are in the options.
- **PC:** *Update To* shows up at the bottom. The program gets the zip, checks it and opens again. Your cheats and settings stay, and the old files go into `Old`. Click the versions next to it to look again. If the console is connected, its plugin is updated right after that. If not, press *Update Plugin* later.
- **Cheats on the PC:** from 1.12, a button shows up at the bottom when [Cheats](Cheats) has files that you don't have, or newer ones. They go into the `Cheats` folder. Files that you changed yourself stay as they are. On the console, the menu does this for the game that is open.

## You need

- kaiHEN from December 19, 2026 or later
- [nx2-imgui](https://github.com/capibawa/nx2-imgui/releases) 0.11.0 or later. Its `nx2-imgui.nso` draws the menu, and "Plugin details" there shows the version, author and page of TalNX2. With 0.9, use TalNX2 1.6.3
- Or [Ultrahand](https://github.com/ppkantorski/Ultrahand-Overlay) 2.7.0 or later in place of nx2-imgui, with kaiHEN 1.0.0 or later. See [With Ultrahand](#with-ultrahand)
- Python 3.10 or later from [python.org](https://www.python.org), on the PC

## Install

**Console**

1. Download the zip from Releases and extract it. Keep `PC` and `SD` next to each other, *Update Plugin* needs both.
2. Copy `SD/kaihen` to the root of the SD card. The plugin goes to `/kaihen/plugins/talnx2/talnx2.nso`.
3. Reload kaiHEN (kaiHEN Updater > Reload kaiHEN).
4. Start a game and open the menu: hold C, or press ZL + ZR + -. Press B to go back, + for the options, which show the console's IP, and R3 to move the menu to the other side.

### With Ultrahand

1. Copy `SD/switch` to the root of the SD card too, so `talnx2.ovl` is in `/switch/.overlays`. The plugin in `SD/kaihen` is still needed.
2. Only one of the two overlays can run at a time. If you have nx2-imgui, put an empty file with the name `manual.flag` in `/kaihen/plugins/nx2-imgui/flags`, so it doesn't start. Delete it to go back.
3. Reload kaiHEN, open Ultrahand and choose TalNX2 in its list of overlays. When you close it, Ultrahand is ready again. Cheats that are on stay on.

If a game has no helper yet, open TalNX2 from Ultrahand to add it. Until then, the PC program says that no game is running, because Ultrahand keeps the console's list of processes for itself.

**PC**

1. Open `PC/Start.bat`. The first time, it installs the Python packages it needs.
2. Type the IP and press **Connect**.

**The helper** is a small module that runs in the game. The plugin puts it there by itself:

- **NUP, with the Game loader of nx2-flow:** it goes into the open game by itself, without a restart. *Mods* and *Code mods* have to be on in the options of the game.
- **LayeredFS:** the plugin adds it to all games in nx2-flow's folder before you open them, so there's nothing to restart. You can turn this off with *Helper in all games* in the menu's options. It needs `attach = 1` under `[modules]` in `/kaihen/config/kaihen.ini`.
- **Only if the menu shows *Add helper to this game***, like in an installed game without a folder in nx2-flow, or one that was open before you installed the plugin: press it, then close the game and open it again. That's once for each game, and never a restart of the console.
- **Installed Switch 1 games and game cards:** the menu shows two buttons, because the console doesn't tell which kind of game it is. Most are 64-bit. With the wrong helper the game doesn't start: press *Remove helper from all games* in the menu's options while no game is open, turn *Helper in all games* on again if you use it, and take the other one. Mario Kart 8 Deluxe is 32-bit without updates and 64-bit in 4.0.1, so change the helper if you update it.

## Make a cheat

1. **Search** for the value, change it in the game and use *Next Scan*. Double click adds it to the list.
2. **Find What Writes**, and make the value change in the game. The instructions that write it show up in *Debugger*.
3. In **Code**, right click an instruction: *Turn Into NOP* or *Edit Instruction* to try it live, *Restore Original* to undo it, *Trace* to see the registers.
4. *Add Patch To Trainer* or *Add Hook To Trainer*, then name it in **Trainer**.
5. *Test On Console* to try it, *Send To Console* to keep it.

If there's no code to change, *Pointer Search* and *Add To Trainer* make a cheat that freezes the value.

In a hook, `original` is the replaced instruction, `return` goes back to the game, `ldr w8, {Name}` loads an editable value, and `bl main+0x1234` calls the game. In 32-bit games it's `ldr r0, {Name}` or `vldr s0, {Name}`, with `push {r4, lr}` and `pop {r4, lr}` around a `bl`.

## Use cheats without the PC

**From GitHub:** when you open the menu in a game that you have no cheats for, the plugin looks in [Cheats](Cheats) and gets the file for the version that is open. If GitHub has another one than your SD card, a blue button says *Update cheats from GitHub*. It never replaces yours before you press it, and the old one stays with `.bak` at the end. It looks at the names on GitHub, and only loads the file it needs. The console needs to reach `api.github.com` and `raw.githubusercontent.com`. It connects to nothing else. Turn off *Get cheats from GitHub* in the options if you don't want that.

**Your own:** put `.tnx` files in `/talnx2/cheats` on the SD card. The menu shows the one for the version of the game that is open. Everything starts off. Each one is for the build ID it was made for.

**Names:** `Title_BuildID.tnx`, like `Mario Kart World_D00E4F399E411D06.tnx`. The plugin gives files with another name theirs. If there are several for the same version, the newest stays, and the others get `.bak` at the end.

Before 1.8 the folder was `/talnx2/trainers`. The plugin moves what is there.

**In the menu**

- The cheats are in tabs by their group. L and R go to the next one, or tap it. A dot shows where something is on.
- + opens the options: the console's IP, if the helper and the PC program are there, the side of the screen, cheats from GitHub, the helper, and *Reload cheat files*. R3 moves the menu to the other side at any time, and it stays there.
- What changes your save for good is orange, and the menu asks before it turns on.
- The console remembers the values you changed and what was on, for each version of a game. After a new start everything is off, and *Turn on the last cheats* brings it back. That leaves out what changes your save.

## Share your cheats

Press *Publish...* in the Trainer tab:

- **Files And Text For A Post** makes a folder with the `.tnx` file, an archive and the text for a post.
- **Promo Image** makes a picture for it, like [the one at the top](#talnx2).
- **The version of the game** comes from nx2-flow on the console. If TalNX2 can't see it, it asks you before it makes any of them.

- The title, the groups and the names come from your trainer. An orange dot marks what changes the save for good.
- The icon comes from nx2-flow on the console, and stays in the `Icons` folder for the next time. If there is none, press *Choose Icon...*.
- You can add a picture of the game, or take one *From The Console*. Drag it to move it, and use the mouse wheel to make it larger.
- The main color comes from the picture, or from the icon without one. The background can be light or dark.
- The first time it installs Pillow. It doesn't need Claude.

For numbers that stand for something, write names in the value, like `1:Super;2:Fire`, and the menu shows a list. Tick *Changes the save forever* where that's the case.

## Claude

In Claude Desktop, open **Settings > Extensions**, drag in `PC/TalNX2.mcpb`, and choose the `PC` folder that you extracted. Open `Start.bat` once before. For pictures of the screen, the album of the console has to be saved on the SD card. The virtual controller is one more controller, so games for one player ask which one to use, before and after it. The program only takes commands from your own PC, with the key in `PC/mcp_key.txt`. It's made on the first start. Don't share it.

## Build

With git and Docker:

```sh
sh build.sh
```

It gets nx2-imgui 0.11.0, builds the plugin and the overlay for Ultrahand with its toolchain, and puts them in `SD`. `python extension/pack.py` makes the extension.

## Credits

By Talixme. Built on [nx2-imgui](https://github.com/capibawa/nx2-imgui) by capibawa. [Ultrahand](https://github.com/ppkantorski/Ultrahand-Overlay) is by ppkantorski. The interface of `.nxh` files is from [nx2-flow](https://github.com/Olmectron/nx2-flow) by Olmectron. Uses libounce and libkaihen by ouncebrew, and [Dear ImGui](https://github.com/ocornut/imgui) by Omar Cornut.

[MIT](LICENSE). The licenses of the libraries are in [licenses.txt](licenses.txt). Not affiliated with Nintendo. No game files are included.
