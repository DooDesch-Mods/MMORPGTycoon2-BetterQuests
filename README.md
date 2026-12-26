# Better Quests

> 🛟 **Need help or found a bug?** Get support at [support.doodesch.de/mmorpgtycoon2-betterquests](https://support.doodesch.de/mmorpgtycoon2-betterquests).

![MT2 Better Quests - Quests that fit your world](assets/brand/banner.jpg)

[Download on Nexus Mods](https://www.nexusmods.com/mmorpgtycoon2/mods/42) - [GitHub releases](https://github.com/DooDesch-Mods/MMORPGTycoon2-BetterQuests/releases)

You built a whole world, and your new quest giver sends visitors to an inn to "Locate a moldy plum". The game rolls the target and the title of a random quest separately, and it looks at neither your world nor the quests that are already there. Better Quests picks both from your world.

## What it does

- **Targets that suit the quest giver:** monsters nearby, elite monsters as a finale, inns, shops, sights and other characters in the region. A giver does not send visitors to the same target twice, and new quests prefer places that no quest uses yet.
- **Titles that suit the target:** "Crocodiles ate my lunch" for a hunt, "Rumours at the tavern" for a tavern, "A letter for Queen Ricker" for a character. Names of regions, characters, elite monsters and your own building names appear in titles.
- **A new title with a new target:** when you change the target of a random quest, its title changes with it. A title that you wrote stays. Without this mod, the game replaces it.
- **Old quests, too:** replace the random quests of a giver or of the whole world with one click, and put them back if you liked them better.

Quests with a title of your own stay as they are. Rewards and the number of monsters stay with the game.

## Install

Requires Windows x64, the Steam version of MMORPG Tycoon 2 and [MT2 Mod Framework](https://www.nexusmods.com/mmorpgtycoon2/mods/25) 0.9.4 or later.

1. Install MT2 Mod Framework.
2. Install the ZIP of Better Quests with the [Vortex extension](https://www.nexusmods.com/site/mods/2465), or put the folder `doodesch.better-quests` into `mods` in your Framework profile.
3. Start the game and load a world.

## Use it

New random quests are better right away: place a quest giver, or add a quest in its **Quests** tab.

**One quest giver:** click it, open the **Quests** tab and choose **Replace random quests** below the list. Choose it again until you like the result.

**The whole world:** open **Mods...**, select **Better Quests** and choose **Open Better Quests**. The window counts the quests that still have a random title from the game.

- **New titles** keeps the targets. Take this if you chose the targets yourself.
- **New targets and titles** changes both. It leaves out quests that lead to another region.
- **Put back** restores the quests as they were. This works until you leave the world.

The settings of Better Quests in the Mods window have one value: the share of hunts among new random quests. The default is 50 percent.

## Good to know

- Titles are in English, like the random titles of the game.
- A quest with a changed reward counts as your own quest, even with a random title.
- Works together with [Quest Chains](https://www.nexusmods.com/mmorpgtycoon2/mods/34): a chain stays when the quest gets a new title or target.
- Better Quests works in singleplayer worlds. It switches itself off in a co-op session.
- To remove the mod, close the game and delete the folder `doodesch.better-quests`. Your world still loads and keeps the quests.

## Build

Needs Visual Studio 2022 with C++, CMake and the [Framework source](https://github.com/DooDesch-Mods/MMORPGTycoon2-ModFramework).

```powershell
cmake -S . -B build -A x64 -DMT2FW_SOURCE=../MMORPGTycoon2-ModFramework
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

`src/rules.h` holds all titles and the choice of targets.

## License

[Better Quests License](LICENSE.md). Parts by other authors keep their own licenses, listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
