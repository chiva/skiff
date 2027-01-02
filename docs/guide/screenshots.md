# A screenshot tour of Skiff

[Setup](#connect-to-romm) · [Home](#explore-home) · [Library](#choose-a-library-view) · [Play](#play-without-wi-fi) · [Downloads](#install-a-game) · [Saves](#compare-saves) · [Settings](#adjust-skiff) · [Game details](#game-details) · [Spanish](#skiff-in-spanish)

These 480 × 272 screenshots show Skiff in PPSSPP. The gallery uses
synthetic games, cover art, transfers and saves. The setup, browser and settings examples
use Skiff's application screens. The illustrated examples use sample data in the same PSP
renderer. Select an image to inspect it at full size.

## Connect to RomM

| 1. Enter your server address | 2. Approve the PSP |
| --- | --- |
| ![First launch with the Edit prompt](../development/home/app-welcome.png) | ![Pairing instructions with an inactive example QR code](../development/home/app-pair.png) |

Choose **Edit** and enter your RomM address. Once Wi-Fi connects, scan the code
**on your PSP** or open the address it shows. Check the code before approving the request
in RomM. The example above uses an inactive address.

[Connection and pairing instructions](04-connect-to-romm.md)

## Explore Home

| Recently installed | Systems |
| --- | --- |
| ![Recent installations with system badges and a preview of the next shelf](../development/home/home.png) | ![The NES system card and its library count](../development/home/systems.png) |

Use **Up** and **Down** to switch shelves, then **Left** and **Right** to select a card.
The row stays in place until you reach its edge. Confirm opens the item.
Depending on your PSP, Confirm is Cross or Circle.

| Systems at the start of the shelf | Systems at the end of the shelf |
| --- | --- |
| ![PSP, PlayStation, NES, SNES and Game Boy](../development/home/app-systems.png) | ![NES, SNES, Game Boy, Game Boy Color and Game Boy Advance](../development/home/app-handhelds.png) |

**Recently installed** shows up to 12 games from Skiff's local records. Press **Triangle**
to see all recorded installations. With no installations, Home starts on **Systems**.
Press **START** anywhere on Home to jump there and open a system's library.

| Favourites | Collections |
| --- | --- |
| ![Favourites with badges for PSP, PS1, NES, SNES and GB](../development/home/favourites.png) | ![Regular and smart collections with a cover mosaic](../development/home/collections.png) |

Mark favourites and create collections in RomM. The badge on a game identifies its
platform. A plus marks smart collections. A collection can show a mosaic when its covers
are already in memory. Counts can include systems Skiff doesn't support.

| Quick menu | Browser options |
| --- | --- |
| ![The quick menu open over Favourites](../development/home/menu.png) | ![View, Prefetch, System and Source in browser options](../development/home/app-options.png) |

**SELECT** opens the quick menu on Home, in a browser or on a game's details.
Press **Back** to close it without losing your place. **Triangle** expands a Home shelf.
In a browser it opens options, where you can change the view, prefetch setting, system
filter or source.

## Choose a library view

| Cards | Detailed |
| --- | --- |
| ![Solstice selected in the middle of a horizontal row of covers](../development/home/cards.png) | ![The same game with a large cover and nine nearby titles](../development/home/detailed.png) |

**Cards** opens by default. Move horizontally to browse covers. **Detailed** keeps
the cover beside a list you navigate vertically. Press **Triangle**, then confirm **View**
to cycle through the presentations. Skiff remembers the view across launches.

| List | Missing artwork |
| --- | --- |
| ![Compact titles and system badges in List](../development/home/list.png) | ![Game 101 of 10,000 with PSP illustrations in place of covers](../development/home/app-library.png) |

**List** fits up to 15 titles and skips speculative cover loading. Hold a direction to
scroll faster or use **L** and **R** to move by a page. A title and system illustration
keep each card identifiable while artwork loads or when a cover is missing.

## Choose a game details layout

| Classic | Showcase | Compact |
| --- | --- | --- |
| ![Cover on the left, status at the bottom](../development/home/details-classic-installed.png) | ![Cover on the right, status above the summary](../development/home/details-showcase-installed.png) | ![Small cover above a full-width summary](../development/home/details-compact-installed.png) |

Press **Triangle → Layout** on a game or use **Settings → Appearance → Game details**.
Press **Confirm** to cycle through all three. Classic is the default. The choice applies
to every game, independently of your library view.
[Compare all six examples](../development/home.md#game-details-layouts).

## Play without Wi-Fi

| Installed offline | Game details |
| --- | --- |
| ![Installed games with local covers](../development/home/app-offline.png) | ![Play an installed PSP game](../development/home/app-play.png) |

Press **Square** at startup. Open a title and confirm **Play**. **Square** from Installed
connects to RomM again. [Offline controls and requirements](04-connect-to-romm.md#play-installed-games)

## Install a game

| Game details | Downloads |
| --- | --- |
| ![Game details, cover, description and Download prompt](../development/home/details.png) | ![Nightfall downloading with the progress bar, speed and time remaining](../development/home/downloads.png) |

Open a game to check its size, description and installation status. Scroll longer descriptions
with **Up** and **Down**. Confirm **Download** to queue the game. A check mark on a cover
means installed, and an orange bar shows a transfer in progress.

Press **Square** while browsing to open **Downloads**. Select a failed transfer to retry
it. In the expanded Favourites browser or an open collection, **START** checks which games
fit before you confirm **Download all**. The system filter applies to the batch.

[Download formats and recovery](04-connect-to-romm.md#download-games) · [PlayStation](07-ps1-games.md) · [Retro systems](08-retro-games.md)

## Compare saves

![PSP and RomM save timestamps side by side](../development/home/saves.png)

Open **SELECT → PSP Saves**. If both copies changed, compare their dates and the
device shown for RomM. Keeping the PSP copy uploads it. Choosing RomM restores the
server copy to the PSP. Choose **Back** to decide later. These controls cover PSP saves only.

[Save sync and backup history](06-sync-saves.md)

## Adjust Skiff

![Settings grouped into connection, saves, downloads, library, appearance and storage](../development/home/app-settings.png)

Open **SELECT → Settings**. Turn off **Prefetch** to load only the focused cover,
disable **Dynamic colour** for a steady background or enable **Reduce motion** for
instant transitions. **Clear artwork cache** removes cached artwork and leaves games
and saves intact.

### Game details

Under **Appearance → Game details**, press **Confirm** to cycle through the layouts.
**Classic** (the default) puts the cover on the left. **Showcase** puts it on the right.
**Compact** uses a smaller cover so the description can span the screen. Skiff remembers
your choice for all games, even offline, and keeps your library view unchanged.

## Skiff in Spanish

Skiff follows the console language. These captures keep game 101 selected while switching
views in a 10,000-game test library.

| Tarjetas | Lista |
| --- | --- |
| ![Tarjetas with Harbor 101 selected](../development/home/app-cards-es.png) | ![Lista with 15 visible games](../development/home/app-list-es.png) |
| **Detalles** | **Ajustes** |
| ![Detalles with the selected game's size](../development/home/app-detailed-es.png) | ![Spanish settings and artwork cache controls](../development/home/app-settings-es.png) |

| Jugar | Aviso |
| --- | --- |
| ![Play from Spanish game details](../development/home/app-play-es.png) | ![Warning that the installed file changed or is damaged](../development/home/app-damaged-es.png) |

If Skiff shows this warning, it stopped before launching the game. Check
the installed file or reconnect to RomM to download a fresh copy.

[Back to the user guide](README.md) · [Before and after](../development/home.md#before-and-after) · [Regenerate screenshots](../development/home.md#reproduce)
