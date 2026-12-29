<h1 align="center"><img src="assets/logo.png" alt="Halo: Co Op Evolved" width="760"></h1>

[Español](README.es.md) · **English**

**Halo: Combat Evolved** campaign (Halo: The Master Chief Collection, Steam) for **4 players**,
each on their own PC with their own full screen, connected through **Radmin VPN** to the host's PC.

The game runs only once, on the host's PC, with the screen split between the players (2, 3 or 4). Co Op Evolved
sends each friend only their part of the screen plus the game sound, and receives their controls back. During
cutscenes everyone sees the whole screen.

<p align="center">
  <img src="assets/screenshots/how-it-works.gif" alt="The split screen on the host PC and the part each friend receives" width="640">
  <br><em>The split screen on the host's PC, and the part each friend gets in full screen</em>
</p>

It is a single program, `CoOpEvolved.exe`, for everyone: the host chooses **Host a game** and the friends
**Join a game** with the tabs at the top right. It is in **English** by default; switch to **Español** with the
**EN | ES** tabs next to them.

## Features

- **The Halo CE campaign with 2, 3 or 4 players**, each on their own screen, with controller or keyboard and mouse.
- **Friends do not need Halo, Steam or MCC**: only `CoOpEvolved.exe` and Radmin VPN.
- **Low delay**: video encoded and decoded on the NVIDIA GPU, at 30, 60 or 120 FPS.
- **Armor colors, skins and names** over every player.
- **In-game menu (F2)** to reappear, suicide or go to another player when someone gets stuck. The host can also
  kill, teleport or kick a friend, and decides whether friends can teleport.
- **Friendly fire per player**: the host chooses who can hurt the other players.
- **Cutscenes and subtitles** for every player.
- In **English and Spanish**.

<table>
  <tr>
    <td width="50%"><img src="assets/screenshots/four-players-pillar-of-autumn.jpg" alt="Four players in The Pillar of Autumn"></td>
    <td width="50%"><img src="assets/screenshots/riding-in-the-pelican.jpg" alt="One player in full screen, riding in the Pelican"></td>
  </tr>
  <tr>
    <td align="center"><em>Four players in The Pillar of Autumn</em></td>
    <td align="center"><em>One player in full screen, riding in the Pelican</em></td>
  </tr>
</table>

## Download

**[Download the latest version](https://github.com/koratsolutions-code/Halo-Co-Op-Evolved/releases/latest)**: under *Assets* download `HaloCoOpEvolved-vX.Y.Z.zip`.
You do **not** need to build or install any programming tools.

1. Unzip it (right-click → *Extract All...*).
2. Everyone (host and friends) uses the `CoOpEvolved/` folder. Copy it anywhere you like.
3. There is no separate installer: on the host, `CoOpEvolved.exe` installs the mod into the game by itself.

| File in `CoOpEvolved/` | What it is |
|------------------------|------------|
| `CoOpEvolved.exe` | The program: host panel or client, chosen at the top right |
| `VERSION.dll` | The mod inside the game. Only the host needs it: the program installs it by itself |
| `README.txt` / `LEEME.txt` | Short instructions |
| `LICENSE.txt` / `THIRD-PARTY-NOTICES.txt` | Licences of Co Op Evolved and of the libraries it includes |

---

## Requirements

**Host**
- Halo: The Master Chief Collection on **Steam** (version 1.3528.0.0).
- NVIDIA GPU (GTX 900 or newer) with up-to-date drivers: video is encoded with NVENC.
- About **10 Mbps of upload per friend at 60 FPS** (30 Mbps for 3 friends).
- [Radmin VPN](https://www.radmin-vpn.com/) installed and joined to the same network as your friends.
- Windows 10 version 2004 or newer (to capture only the game's sound).

**Each friend**
- Windows 10/11 with an NVIDIA GPU and up-to-date drivers (video is decoded with NVDEC).
- Radmin VPN joined to the same network as the host.
- Xbox controller, or keyboard and mouse.
- They do **not** need Halo, Steam or MCC.

Nothing else needs installing: the 4 local players are built into the mod, with no extra drivers.

---

## How to play (host)

<p align="center">
  <img src="assets/screenshots/host-panel-en.png" alt="Host panel" width="860">
  <br><em>The host panel with two friends connected</em>
</p>

1. Open `CoOpEvolved.exe` and choose **Host a game** at the top right (it opens in that mode from then on).
   With MCC closed, it finds the game in your Steam libraries and **installs or updates `VERSION.dll` by
   itself** in the game's `mcc\binaries\win64` folder. **Do not close it while you play.**
2. At the top it shows your **Radmin IP**: give it to your friends (button *Copy*).
3. Type your name in **Nickname** and pick your **Armor** color and **Skin** (player 1 card).
4. Press **Open MCC** and choose **"Play Halo: MCC (Anti-Cheat Disabled)"** in the Steam window.
5. Start a Halo CE campaign mission: it has **as many players as are connected**, no extra menu needed (see
   *Players and late arrivals*).
6. Turn on **classic graphics** (**Tab** key in game): with the new graphics only 2 players are shown.
7. Keep the game window **active** (in the foreground) while you play: if you switch to another
   window, MCC stops reading the controllers.

Player 1 (you) plays with **keyboard and mouse**.

### Players and late arrivals
- When a mission starts **from the MCC menu**, it gets player 1 plus every friend up to the highest connected
  player number: with player 2 connected there are 2 players, with players 2 and 3 there are 3. Each friend keeps
  their number, so if players 2 and 4 are connected there are 4 and player 3 stands still. Ask your friends to use
  2, 3 and 4 in that order.
- The screen is split accordingly: **2 players** = top and bottom halves; **3 players** = player 1 on the top
  half, player 2 bottom left, player 3 bottom right; **4 players** = quarters.
- A friend who connects **after the mission started** watches the whole screen with a notice, and you see
  *"1 friend(s) waiting to join"* at the top of your screen. To let them in, open the host menu (**F2**) and press
  **Reload Mission**: the mission starts again from the beginning with everyone connected. Restarting from MCC's
  pause menu keeps the same players. *Reload Mission* is only available while someone is waiting.

### Players 3 and 4 in the campaign
The original missions only have places for 2 players. With 3 or 4 players the mod takes care of the rest:
- **Start of a mission:** player 3 appears next to player 1 and player 4 next to player 2, on a spot where one of
  them just stood (so nobody ends up inside a wall). If players 1 and 2 have not moved yet, they wait a moment
  until one of them takes a few steps.
- **Pelicans and other vehicles:** when the mission puts players 1 and 2 in a vehicle (for example the Pelican at
  the start of *The Silent Cartographer*), players 3 and 4 sit in a free seat next to them. If there is no free
  seat they travel hidden with them and appear at their side when they get out.
- **Scripted moves:** what a mission does to player 1 (sit them in a Pelican, take them out, move or freeze them for
  a cutscene) also happens to player 3, and player 4 copies player 2 the same way.
- **Respawn:** a dead player comes back in about 3 seconds, even during combat.
- **Extra vehicles:** in *Halo*, with 4 players, a second Warthog appears next to the one the Pelican drops. In
  *Two Betrayals* there is one extra Banshee for each player beyond 2, everywhere the mission leaves a pair.

### Game folder
To find the game's `mcc\binaries\win64` folder: in Steam, right-click
**Halo: The Master Chief Collection → Manage → Browse local files**, then open `mcc` → `binaries` → `win64`.

### Video
The panel shows the **Video** line: a few seconds after MCC opens it says *Video ready* with the game
resolution, and each player card shows the FPS and Mbps that friend receives. The **Video at 30/60/120 FPS**
selector sets how much to send: more FPS = less delay, but more upload bandwidth. Each friend receives their part
of the game resolution (with the game at 2560x1440 and 4 players, each sees 1280x720; with 2 players, player 2
gets a wide 2560x720 strip).

### Cutscenes
Halo draws cutscenes once over the whole screen. While one plays, each friend receives **the whole screen**
(scaled to their size) instead of their quarter, and gets their quarter back when it ends. **Full-screen
cutscenes for friends** turns it off.

### Subtitles
MCC draws subtitles once, centred on the whole split screen, so with 3-4 players they land cut between the bottom
parts and the top ones do not see them. **Subtitles for each player** (on by default) copies the subtitle line into
every player's part, including player 1 with F6, over a dark band so it reads well. Each friend can turn their copy
off with **Subtitles** in F2.

**Hide MCC subtitles** hides them for everyone (it takes effect when a mission starts); then friends cannot turn them
on either. Your MCC settings are not changed: untick it to get them back. If subtitles are off in MCC's own
settings, there is nothing to copy.

### Audio
Co Op Evolved captures **only MCC's sound** (not Discord, music or other apps) and sends the same mix
to every friend (~0.1 Mbps each). The panel shows *Audio active* while MCC is open.

### Names over players
The game mod draws each player's name over their character, on your screen and in every friend's video.
Names stay visible through walls and get smaller and fainter with distance. Player 1's name is the
**Nickname** in the panel; players 2-4 use the name they typed in their client.
- **Show names over players** turns them on or off.
- If the names do not sit right over the characters, set **Game FOV** to the game's field of view.
- The names show up a few seconds after each level loads.

### Player 1 full screen
By default you see the whole split screen. With **Player 1 full screen (F6 in game)** ticked, you see only
your part (top left) stretched to your whole monitor; your friends still get their own part.
- **F6** switches between full screen and split screen while you play (the game must be the active window).
  The panel box only chooses how it starts.
- MCC's pause menus are drawn for the whole screen, so in full screen they look cut off: press **F6** to
  use them in split screen. Cutscenes are shown whole.
- Your image is your part of the game resolution stretched, so a higher game resolution looks sharper
  (at 2560x1440 with 4 players your part is 1280x720). With 2 or 3 players your part is a wide strip: it is
  shown without stretching, with black bars above and below.

### Host menu in game (F2)
While you play, press **F2** (with the game as the active window) or hold **View/Back** on your controller for
1 second to open the Co Op Evolved menu over the game, without leaving MCC. It has your armor color and skin,
player 1 full screen (same as F6), names over players, full-screen cutscenes, the subtitle options (including
**Also in my part**, the subtitle copy in your part with F6) and who is connected. Changes are saved in the panel as if
you had made them there.

<p align="center">
  <img src="assets/screenshots/host-menu-en.png" alt="Host F2 menu in the game" width="420">
  <br><em>The host's F2 menu</em>
</p>

- **Friendly fire**, one checkbox per player (P1 to P4): untick it and that player can no longer hurt the other players. It is
  the same setting as the button in the panel (see *Host panel*).
- Next to each friend: **Reappear** (puts them back on the map), **Teleport** (brings them next to you), **Kill** (their
  character dies and comes back, for someone who is stuck) and **Kick** (it asks first). **Reload Mission** lets in the
  friends who connected late.
- Mouse, arrows + Enter, or the controller's D-pad + A. **F2**, **Esc** or **B** closes it (Esc also opens MCC's pause
  menu, as always); Backspace closes an open list.
- Only you see it: it is not in your friends' video. Your character stands still while it is open.

### Go to a player, Reappear and Suicide (F2)
Every player has them in their F2 menu (the host in the game's F2, friends in their client's F2):
- **Go to P1…P4**: your character appears next to that player. If they are in a vehicle with a free seat,
  you sit beside them; if you are in a vehicle, you get out first. Use it when someone is stuck, falls behind or
  ends up outside the map. Only the host can use it, unless **Friends can teleport** is ticked in the host's panel
  or F2 menu (off by default).
- **Reappear**: puts your character back on the map where it stands (or next to a teammate if it is in the void).
  Use it when the others cannot see you or you take no damage: the game thinks you are outside the map.
- **Suicide** (it asks first): your character dies and comes back like after any death. If everyone else is dead
  too, the game goes back to the last checkpoint, as in normal co-op.
- **Suicide** and the host's **Kill** work at any moment, even in a cutscene or with the character frozen. The others
  wait until the cutscene ends.
- Friends need v1.0.2 or newer; an older client simply does not show them.

### Armor colors
MCC's armor customization only applies to multiplayer, so the game mod paints each player's armor in the
campaign. Player 1 picks it in **Armor** (player 1 card); players 2-4 in **Armor color** in their client
(also in F2 while playing). There are the 18 Halo CE colors plus **Default** (the usual olive green),
**More colors...** to pick any color, and **Rainbow (Gaylo)**, which cycles through every color. The color comes
back by itself when a player respawns or a new level loads, and every player card shows it. It only paints
Master Chief: a player with another skin keeps that character's own colors (their color comes back when they
return to Master Chief).

### Skins
Each player can look like another Halo CE character and still be Master Chief in everything else (hitbox,
speed, jump). Player 1 picks it in **Skin** (player 1 card); players 2-4 in **Skin** in their client (also in
F2 while playing). Every player card shows each friend's skin.

Skins: Master Chief, Marine, Armored marine, Crewman, Captain Keyes (fatigues), Captain Keyes (dress), Jenkins,
Flood marine, Elite and Sergeant Johnson (the armored marine with Johnson's face and arms).
- A skin only exists in the missions that have that character. Once a mission is loaded, the selector greys
  out the ones it does not have; if yours is not there, you are Master Chief in that mission.
- A new skin shows **the next time you respawn**: the body you have keeps its look until it dies.
- Missions that start with a cutscene that places the players (for example *Halo*, with the drop pod) start
  everyone as Master Chief; each player gets their skin on their first respawn.
- Only the look changes: shots still hit where Master Chief's body would be.

### Testing the controllers
Each player's **Move** button makes their character walk forward, back, sideways, turn and jump (about
10 seconds). Afterwards the game is brought back to the foreground.

### Playing as a client on the same PC
To test, you can open `CoOpEvolved.exe` a second time while the host is open: that window opens as
**Join a game** by itself (connect to `127.0.0.1`). Only one host can run on a PC: a second host window opens
greyed out and does nothing.

### First time: firewall
The first time you host, Windows asks whether to allow network access. Tick **private and public networks**
(Radmin VPN is usually a public network) and accept. If it does not appear and your friends cannot connect,
allow `CoOpEvolved.exe` in *Windows Firewall → Allow an app*.

### Security
- The host only answers **Radmin VPN** (26.x.x.x), your **local network** and your own PC. Packets from
  the internet are ignored, even if the port is open in the firewall or forwarded on your router. You do not
  need to (and should not) forward any port.
- Anyone in your Radmin network can take a free player slot: protect the Radmin network with a password and
  only share it with your friends. **Kick** removes someone at any time.
- The game mod changes the game only while it runs: the 4 local players, the controls of players 2-4, armor
  colors, skins and cutscenes. It does not touch your files, your Steam account or your MCC profile.
- `coopevolved-host.log` and `coopevolved-cliente.log` record your friends' names and Radmin IPs. They stay on
  your PC: do not post them publicly.

### Host panel
At the top: the **Host a game | Join a game** tabs and the language. Then **Connection** (your Radmin IP, status,
Open MCC, video FPS), **Options** and the **Admin panel**, laid out like the split screen: one card per player. Each connected friend shows their name, IP,
how many control updates per second arrive (about 250 is normal) and the video they receive.
**Kick** disconnects them (they can reconnect after a minute).

**Disable friendly fire**, on each player's card (yours too): that player's shots, grenades, melee and vehicles no longer hurt
the other players. They still hurt enemies, marines and themselves, and the others can still hurt them. Press it again
to go back. It works at once, also mid-mission, and you can change it in your F2 menu too. It belongs to the player number, not to the person: it stays if someone else takes
that place, and for the next time you play.

The panel remembers your nickname, armor color, skin, language,
FPS and name settings in `coopevolved-host.ini`, next to `CoOpEvolved.exe`.

### Common problems
- **"Game mod: another mod's VERSION.dll":** the game folder has a `VERSION.dll` from another mod, so Co Op Evolved
  did not overwrite it. Press **Install mod** to replace it (that other mod stops working).
- **Normal MCC does not start (error 0xc000007b, Easy Anti-Cheat "untrusted system file"):** the mod is still in
  the game. Press **Remove mod** in the host panel with MCC closed (see *Playing normal MCC*).
- **The game does not have the players it should:** the number is set when the mission starts from the MCC
  menu (see *Players and late arrivals*). Check that the panel shows a green *4 players: built in* dot and that
  `VERSION.dll` is installed (*Game mod* dot). It only works with MCC 1.3528 on Steam.
- **Video: game not responding:** wait about 10 seconds after opening MCC. If it persists, check that
  the panel shows a green *Game mod* dot and look at `coopevolved-juego.log` in the `mcc\binaries\win64`
  folder.
- **No names over the players:** check that *Show names over players* is on and wait a few seconds after
  the level loads. The names only work with MCC version 1.3528.

### Known issues with 4 players
- Someone is left outside the map, frozen or invisible to the others, usually after a cutscene → **Reappear** in F2. If
  that is not enough, the host can press **Teleport** next to their name.
- With remastered graphics only players 1 and 2 are shown → use classic graphics (Tab).
- Finishing a level with 4 players used to freeze the game; the mod includes a fix, but if it still happens,
  save and restart the mission.

---

## How to play (friends)

For players 2, 3 and 4. You do **not** need Halo, Steam or MCC: the game runs on the host's PC.

### Before the first time
1. **Radmin VPN:** install [Radmin VPN](https://www.radmin-vpn.com/) and join the host's network
   (*Network → Join an existing network*, with the network name and password the host gives you).
2. **NVIDIA drivers:** update your NVIDIA GPU drivers (GeForce Experience / NVIDIA App, or nvidia.com).
3. **The program:** download the [latest version](https://github.com/koratsolutions-code/Halo-Co-Op-Evolved/releases/latest) (*Download*), unzip it and copy the `CoOpEvolved/` folder anywhere you
   like. Nothing else needs installing.

### Every time you play
1. Check that Radmin VPN is **on** and that the host shows as connected in your Radmin network.
2. Open `CoOpEvolved.exe`. The first time Windows may show "Windows protected your PC":
   *More info → Run anyway*. If it opens the host panel, choose **Join a game** at the top right.
3. Fill in the menu (it is all remembered for next time):
   - **Host's Radmin IP:** the host sees it at the top of their Co Op Evolved (button *Copy*).
   - **Your name:** shown over your character to everyone.
   - **Armor color:** your color in the campaign.
   - **Skin:** the character you look like (see *Skins* in the host section).
   - **Player:** **2** (top right), **3** (bottom left) or **4** (bottom right). Each friend a different
     one; keep the same one every time.
   - **Controller** or **Keyboard and mouse**.
4. Press **Connect**. When the host opens the game, the client switches to **full screen** with your part
   of the screen and the game sound. If you connect **after the host started the mission** you watch the whole
   screen until the host reloads it (F2 → *Reload Mission*).
5. To leave: **F2 → Disconnect**, or close the window.

### Keys
<p align="center">
  <img src="assets/screenshots/friend-menu-en.jpg" alt="Friend's F2 menu over the game" width="560">
  <br><em>A friend's F2 menu</em>
</p>

| Key | What it does |
|-----|--------------|
| **F2** | Menu: go to a player, reappear, suicide, armor color, skin, volume, subtitles, sensitivity, controls, disconnect |
| **F1** | Stats: ping, video FPS, Mbps, lost frames |
| **F3** | Mute / unmute the game sound |
| **F11** or **Alt+Enter** | Full screen / window |
| **Esc** | Release the mouse (keyboard and mouse) |
| **+ / -** | Mouse sensitivity (0.1x to 99x) |

- With a **controller** nothing else is needed (Xbox controller recommended).
- Only the host (player 1) can pause: MCC's pause menu only answers to them.
- With **keyboard and mouse** click the video to capture the mouse. The full key list is in
  `CoOpEvolved/README.txt` and in F2 → *Keyboard controls*. The keys are the same as player 1's default keyboard
  (R reloads, E is action, 1 or Up is the flashlight), whatever controller layout the host picked in MCC.
- With a **controller**, players 2-4 use the standard layout: A jump, B melee, X reload, Y switch weapon,
  RB action, LB switch grenade, LT grenade, RT fire, d-pad up flashlight.
- **Direct Mouse Aim (Mouse Support)** (keyboard and mouse, in the menu or F2): the mouse turns your camera directly,
  like Halo on PC, instead of moving the controller's right stick (no dead zone or stick acceleration). Next to
  it, *active* means it is working; if the host's game cannot use it yet, the stick is used as before. The host's
  panel shows *mouse aim* on your card. Adjust it with **+ / -**. It turns on as soon as your character appears,
  with the message *"Mouse enabled: you can aim with the mouse"*.
- **Subtitles** (F2): MCC's subtitle line copied into your part of the screen. Untick it if you do not want it; it
  is greyed out when the host turned subtitles off.
- If the video freezes for a moment after packet loss, it recovers by itself in under half a second.
- **Game volume** is set with the slider in the main menu or in F2 (it is saved); **F3** mutes.

### Common problems (friends)
- **"The host is not responding":** check the IP, that Radmin VPN is connected (ping the host from Radmin)
  and that the host has Co Op Evolved open in **Host a game**.
- **"Waiting for video...":** the host has not opened MCC yet, or their panel shows the game mod missing.
- **You hear the game but the video does not arrive:** ask the host to look at your card in their panel. If it shows
  more than 0 fps, the firewall on your PC is blocking the video: allow `CoOpEvolved.exe` in *Windows Firewall → Allow
  an app*, with private and public networks ticked.
- **"That player is already taken":** another friend picked your number; pick another one.
- **"You joined with the mission already started":** you are watching; you will play when the host reloads the
  mission (F2 → *Reload Mission*).
- **"Your client and the host's are different versions":** you and the host must use the same version of Co Op Evolved; download it again.
- **Black screen or NVIDIA error on a laptop:** *Windows Settings → Display → Graphics* → set
  `CoOpEvolved.exe` to **High performance**.
- **Your character does not move:** the game must be the active window on the host's PC; tell the host.
- If something fails, send the host your `coopevolved-cliente.log` (next to `CoOpEvolved.exe`) privately.

---

## Building from source (optional)

**Only if you want to change the code.** To play, use the files that already come in `CoOpEvolved/`
(see *Download*).

1. **Install Visual Studio** (free):
   1. Go to <https://visualstudio.microsoft.com/downloads/> and download **Visual Studio Community**.
   2. Open the installer. On the **Workloads** tab tick **Desktop development with C++** and press
      **Install**. It downloads several GB and takes a while; you do not need to change anything else.
   3. When it finishes you can close Visual Studio: it does not need to stay open.
2. **Download the code**: green **Code** button → **Download ZIP**, then unzip it.
3. **Build**: in the unzipped folder, double-click **`build.cmd`**.
   - If Windows shows "Windows protected your PC": *More info → Run anyway*.
   - A black window opens. The first time it takes a few minutes; then it is much faster.
   - It ends with **`DONE: ...`** and *Press any key*: the new files are already in `CoOpEvolved/`.
   - If it ends with **`BUILD FAILED`**, read the messages above it. The most common causes: Visual Studio
     was installed without *Desktop development with C++* (open *Visual Studio Installer* →
     **Modify** and tick it), or `CoOpEvolved.exe` was open while building.

The build also creates a `build/` folder with temporary files; you can delete it.

---

## Playing normal MCC (with the anti-cheat)

While the mod is in the game folder, MCC does not start with the anti-cheat on (error `0xc000007b` and an Easy
Anti-Cheat "untrusted system file" notice). To play normal MCC or online matchmaking, close MCC and press
**Remove mod** in the host panel. To play Co Op Evolved again press **Install mod**, or just open Co Op Evolved
as host: it installs the mod by itself when MCC is closed.

## Uninstall

Press **Remove mod** in the host panel (with MCC closed). It deletes `VERSION.dll`, `coopevolved-juego.ini` and
`coopevolved-juego.log` (and the logs of the last 3 games, `-1` to `-3`) from the game's `mcc\binaries\win64` folder; you can also delete them by hand.
Then in Steam: right-click MCC → Properties → Installed Files → **Verify integrity**.
Finally delete the `CoOpEvolved` folder: its `.ini` and `.log` files are the only other place where Co Op Evolved
keeps anything (your settings, and the names and Radmin IPs of the players who connected). It writes nothing to
the registry or anywhere else.

## Privacy

Co Op Evolved has no accounts, no ads, no analytics and no servers of its own. Video, sound, controls, names,
armor colors and skins only travel between the host's PC and the friends' PCs, through your own Radmin VPN
network. Nothing is sent to the authors or to anyone else.

## Thanks

Thanks to MrSpearAttic, Red, Faxtron and Lordsbel for the testing <3

## Legal

Halo: Co Op Evolved is a free fan project. It is not made, affiliated with or endorsed by Microsoft, Xbox Game
Studios or Halo Studios. Halo and Halo: The Master Chief Collection are trademarks of Microsoft. The host needs
their own copy of Halo: The Master Chief Collection on Steam; the mod contains no game files.
The mod only works with MCC's anti-cheat disabled (campaign only, no online matchmaking). It is provided "as
is", without warranty: use it at your own risk.

The code is released under the [MIT licence](LICENSE); the libraries in `deps/` keep their own licences
(see [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)).
